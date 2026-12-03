// Реализация комнаты (см. room.h).
#include "room.h"

#include <algorithm>

#include "log.h"
#include "maze/net.h"
#include "maze/version.h"

namespace srv {

bool send_frame_to(Connection* c, maze::Msg type, const maze::Buffer& payload) {
  maze::Buffer f = maze::frame(type, payload);
  std::string err;
  if (!maze::net::send_all(c->fd, f.data(), f.size(), err)) {
    slog("[warn] conn %u («%s»): отправка не удалась (%s) — отключаю",
         c->id, c->nick.c_str(), err.c_str());
    return false;
  }
  return true;
}

namespace {

// Цвет игрока по слоту (PLAYER_PALETTE).
maze::cfg::PlayerColor slot_color(size_t slot) {
  constexpr size_t kPalLen = sizeof(maze::cfg::PLAYER_PALETTE) / sizeof(maze::cfg::PLAYER_PALETTE[0]);
  return maze::cfg::PLAYER_PALETTE[slot % kPalLen];
}

} // namespace

uint32_t Room::round_seed(uint32_t room_id, uint32_t round_id) {
  // Детерминированная смесь пары (комната, раунд) на мультипликативных
  // константах Кнута; одинаковые пары всегда дают одинаковый лабиринт.
  uint32_t s = room_id * 0x9E3779B9u;
  s ^= round_id * 0x85EBCA6Bu + 0x27D4EB2Fu;
  s ^= s >> 15;
  return s;
}

Room::Room(uint32_t id, const std::string& name, int udp_fd)
    : id_(id), name_(name), udp_fd_(udp_fd) {}

std::vector<maze::PlayerInfo> Room::player_infos() const {
  std::vector<maze::PlayerInfo> out;
  out.reserve(players_.size());
  for (size_t slot = 0; slot < players_.size(); ++slot) {
    // sims_ параллелен players_; в WAITING симов нет — победы 0.
    uint16_t wins = (slot < sims_.size() && sims_[slot].id == players_[slot]->id)
                        ? sims_[slot].wins : 0;
    maze::PlayerInfo pi;
    pi.id = players_[slot]->id;
    pi.nick = players_[slot]->nick;
    maze::cfg::PlayerColor col = slot_color(slot);
    pi.r = col.r; pi.g = col.g; pi.b = col.b;
    pi.wins = wins;
    out.push_back(std::move(pi));
  }
  return out;
}

maze::RoomInfo Room::info() const {
  maze::RoomInfo ri;
  ri.id = id_;
  ri.name = name_;
  ri.state = state_code();
  ri.players = player_infos();
  ri.spectators = static_cast<uint8_t>(spectators_.size());
  return ri;
}

bool Room::in_room(const Connection* c) const {
  return is_player(c) ||
         std::find(spectators_.begin(), spectators_.end(), c) != spectators_.end();
}

bool Room::is_player(const Connection* c) const {
  return std::find(players_.begin(), players_.end(), c) != players_.end();
}

bool Room::can_join_player() const {
  return state_ == maze::RoomState::Waiting && players_.size() < maze::cfg::MAX_PLAYERS_ROOM;
}

uint8_t Room::state_code() const {
  return static_cast<uint8_t>(state_);
}

void Room::broadcast(maze::Msg type, const maze::Buffer& payload, RoomEvent& ev) {
  std::vector<Connection*> members = players_;
  members.insert(members.end(), spectators_.begin(), spectators_.end());
  for (Connection* c : members) {
    // Уже помеченное мёртвым соединение не дублируем в списке.
    if (std::find(ev.dead.begin(), ev.dead.end(), c) != ev.dead.end()) continue;
    if (!send_frame_to(c, type, payload)) ev.dead.push_back(c);
  }
}

RoomEvent Room::add_player(Connection* c, uint64_t now_ms) {
  RoomEvent ev;
  players_.push_back(c);                       // слот = позиция в players_
  c->room_id = static_cast<int>(id_);
  c->spectator = false;
  // ROOM_JOINED вошедшему (selfId = connId игрока).
  maze::MRoomJoined rj;
  rj.room = id_;
  rj.role = static_cast<uint8_t>(maze::Role::Player);
  rj.selfId = c->id;
  rj.players = player_infos();
  rj.spectators = static_cast<uint8_t>(spectators_.size());
  if (!send_msg_to(c, maze::Msg::RoomJoined, rj)) ev.dead.push_back(c);
  // Второй игрок — старт раунда (WAITING -> COUNTDOWN).
  if (state_ == maze::RoomState::Waiting && players_.size() >= maze::cfg::MAX_PLAYERS_ROOM) {
    start_round(now_ms, ev);
  }
  // ROOM_UPDATE всей комнате (включая вошедшего) — уже с новым составом.
  maze::MRoomUpdate upd;
  upd.room = id_;
  upd.state = state_code();
  upd.players = player_infos();
  upd.spectators = static_cast<uint8_t>(spectators_.size());
  broadcast(maze::Msg::RoomUpdate, maze::encode(upd), ev);
  ev.lobby_dirty = true;
  return ev;
}

RoomEvent Room::add_spectator(Connection* c) {
  RoomEvent ev;
  spectators_.push_back(c);
  c->room_id = static_cast<int>(id_);
  c->spectator = true;
  // Зрителю selfId = 0 (у него нет слота игрока).
  maze::MRoomJoined rj;
  rj.room = id_;
  rj.role = static_cast<uint8_t>(maze::Role::Spectator);
  rj.selfId = 0;
  rj.players = player_infos();
  rj.spectators = static_cast<uint8_t>(spectators_.size());
  if (!send_msg_to(c, maze::Msg::RoomJoined, rj)) ev.dead.push_back(c);
  maze::MRoomUpdate upd;
  upd.room = id_;
  upd.state = state_code();
  upd.players = player_infos();
  upd.spectators = static_cast<uint8_t>(spectators_.size());
  broadcast(maze::Msg::RoomUpdate, maze::encode(upd), ev);
  ev.lobby_dirty = true;
  return ev;
}

RoomEvent Room::remove(Connection* c, uint64_t now_ms) {
  RoomEvent ev;
  bool was_player = is_player(c);
  streak_.erase(c->id);  // серия побед теряется при выходе

  // 1. Раундные последствия ДО удаления (индексы слотов ещё валидны).
  if (was_player && state_ == maze::RoomState::Racing && players_.size() >= 2) {
    int leaver_slot = 0;
    for (size_t i = 0; i < players_.size(); ++i)
      if (players_[i] == c) leaver_slot = static_cast<int>(i);
    finish_round(1 - leaver_slot, now_ms, ev);  // победа сопернику
    ev.by_exit = false;                          // соперник ушёл, не дошёл
  }

  // 2. Убираем из списков (симы удаляем зеркально игрокам).
  players_.erase(std::remove(players_.begin(), players_.end(), c), players_.end());
  spectators_.erase(std::remove(spectators_.begin(), spectators_.end(), c),
                    spectators_.end());
  sims_.erase(std::remove_if(sims_.begin(), sims_.end(),
                             [c](const gamecore::PlayerSim& s) { return s.id == c->id; }),
              sims_.end());
  c->room_id = -1;
  c->spectator = false;

  // 3. ROOM_LEFT ушедшему (причата 0 — ушёл сам).
  maze::MRoomLeft rl;
  rl.room = id_;
  rl.reason = static_cast<uint8_t>(maze::LeaveReason::Self);
  send_msg_to(c, maze::Msg::RoomLeft, rl);  // ошибка не критична: связь и так уходит

  // 4. Пост-переходы после ухода игрока.
  if (was_player) {
    if (state_ == maze::RoomState::Countdown) {
      abort_round(ev);  // раунд прерван до старта гонки
    } else if (state_ == maze::RoomState::Finished && players_.size() < 2) {
      state_ = maze::RoomState::Waiting;  // новый раунд не начнётся — ждём
    }
  }

  if (players_.empty() && spectators_.empty()) {
    ev.empty = true;  // пустую комнату удалит сервер
  } else {
    maze::MRoomUpdate upd;
    upd.room = id_;
    upd.state = state_code();
    upd.players = player_infos();
    upd.spectators = static_cast<uint8_t>(spectators_.size());
    broadcast(maze::Msg::RoomUpdate, maze::encode(upd), ev);
  }
  ev.lobby_dirty = true;
  return ev;
}

RoomEvent Room::notify_update() {
  RoomEvent ev;
  maze::MRoomUpdate upd;
  upd.room = id_;
  upd.state = state_code();
  upd.players = player_infos();
  upd.spectators = static_cast<uint8_t>(spectators_.size());
  broadcast(maze::Msg::RoomUpdate, maze::encode(upd), ev);
  ev.lobby_dirty = true;
  return ev;
}

RoomEvent Room::chat_broadcast(const std::string& from, const std::string& text) {
  RoomEvent ev;
  maze::MChatMsg cm;
  cm.scope = static_cast<uint8_t>(maze::ChatScope::Room);
  cm.from = from;
  cm.text = text;
  broadcast(maze::Msg::ChatMsg, maze::encode(cm), ev);
  return ev;
}

RoomEvent Room::tick(uint64_t now_ms) {
  RoomEvent ev;
  const maze::RoomState state_before = state_;  // отслеживаем переходы
  switch (state_) {
    case maze::RoomState::Waiting:
      break;  // раунда нет — нечего симулировать
    case maze::RoomState::Countdown:
      if (now_ms - phase_start_ms_ >= maze::cfg::COUNTDOWN_MS) {
        state_ = maze::RoomState::Racing;
        phase_start_ms_ = now_ms;  // точка отсчёта времени гонки
        race_ms_ = 0;
        ev.lobby_dirty = true;     // состояние комнаты видно в лобби
        slog("[комната %u «%s»] раунд %u: гонка началась", id_, name_.c_str(), round_id_);
      }
      break;
    case maze::RoomState::Racing: {
      // Последний ввод соединений -> симы (движение только в этой фазе).
      for (size_t i = 0; i < players_.size() && i < sims_.size(); ++i) {
        sims_[i].dx = players_[i]->in_dx;
        sims_[i].dy = players_[i]->in_dy;
      }
      race_ms_ = static_cast<uint32_t>(now_ms - phase_start_ms_);
      int win_slot = gamecore::tick(maze_, sims_, maze::cfg::TICK_DT, maze::cfg::PLAYER_SPEED,
                                    maze::cfg::PLAYER_RADIUS, maze::cfg::WIN_RADIUS);
      if (win_slot >= 0) finish_round(win_slot, now_ms, ev);
      break;
    }
    case maze::RoomState::Finished:
      if (now_ms - phase_start_ms_ >= maze::cfg::FINISHED_MS) {
        if (players_.size() >= maze::cfg::MAX_PLAYERS_ROOM) {
          start_round(now_ms, ev);  // новый раунд с новым лабиринтом
        } else {
          state_ = maze::RoomState::Waiting;  // ждём второго игрока
          sims_.clear();
          ev.lobby_dirty = true;
        }
      }
      break;
  }
  // Изменение состояния комнаты (отсчёт -> гонка -> финиш -> ...) по контракту
  // сопровождается ROOM_UPDATE участникам (состав/состояние — см. PROTOCOL §4.3).
  if (state_ != state_before) {
    maze::MRoomUpdate upd;
    upd.room = id_;
    upd.state = state_code();
    upd.players = player_infos();
    upd.spectators = static_cast<uint8_t>(spectators_.size());
    broadcast(maze::Msg::RoomUpdate, maze::encode(upd), ev);
    ev.lobby_dirty = true;
  }
  if (state_ != maze::RoomState::Waiting) send_state(ev);
  return ev;
}

void Room::start_round(uint64_t now_ms, RoomEvent& ev) {
  ++round_id_;
  uint32_t seed = round_seed(id_, round_id_);
  maze_ = maze::Maze::generate(seed);  // 21x15 по умолчанию (maze::cfg::MAZE_W/H)
  // Пересборка симов: стартовые центры клеток, победы по слотам сохраняются.
  std::map<uint32_t, uint16_t> keep_wins;
  for (const auto& s : sims_) keep_wins[s.id] = s.wins;
  sims_.clear();
  for (size_t slot = 0; slot < players_.size(); ++slot) {
    gamecore::PlayerSim s;
    s.id = players_[slot]->id;
    maze::Cell st = (slot == 0) ? maze_.startA : maze_.startB;
    s.x = st.x + 0.5;
    s.y = st.y + 0.5;
    s.dx = 0; s.dy = 0;
    auto it = keep_wins.find(s.id);
    if (it != keep_wins.end()) s.wins = it->second;
    sims_.push_back(s);
  }
  state_ = maze::RoomState::Countdown;
  phase_start_ms_ = now_ms;
  race_ms_ = 0;
  // ROUND_START: карта, старты и выход в сантиметриках (центры клеток).
  maze::MRoundStart rs;
  rs.round = round_id_;
  rs.mw = static_cast<uint8_t>(maze_.w);
  rs.mh = static_cast<uint8_t>(maze_.h);
  rs.bits = maze_.bits;
  rs.countdownMs = maze::cfg::COUNTDOWN_MS;
  for (size_t slot = 0; slot < players_.size(); ++slot) {
    maze::RoundPlayerStart ps;
    ps.id = players_[slot]->id;
    maze::cfg::PlayerColor col = slot_color(slot);
    ps.r = col.r; ps.g = col.g; ps.b = col.b;
    maze::Cell st = (slot == 0) ? maze_.startA : maze_.startB;
    ps.x = static_cast<uint16_t>(gamecore::to_cm(st.x + 0.5));
    ps.y = static_cast<uint16_t>(gamecore::to_cm(st.y + 0.5));
    rs.players.push_back(ps);
  }
  rs.exitX = static_cast<uint16_t>(gamecore::to_cm(maze_.exit_.x + 0.5));
  rs.exitY = static_cast<uint16_t>(gamecore::to_cm(maze_.exit_.y + 0.5));
  broadcast(maze::Msg::RoundStart, maze::encode(rs), ev);
  ev.lobby_dirty = true;
  slog("[комната %u «%s»] раунд %u: карта сгенерирована (сид %u), отсчёт %u мс",
       id_, name_.c_str(), round_id_, seed, maze::cfg::COUNTDOWN_MS);
}

void Room::finish_round(int winner_slot, uint64_t now_ms, RoomEvent& ev) {
  if (winner_slot < 0 || static_cast<size_t>(winner_slot) >= players_.size()) return;
  Connection* winner = players_[winner_slot];
  gamecore::PlayerSim& sim = sims_[winner_slot];
  ++sim.wins;
  race_ms_ = (state_ == maze::RoomState::Racing)
                 ? static_cast<uint32_t>(now_ms - phase_start_ms_)
                 : race_ms_;
  // Серия побед подряд в комнате: победителю +1, остальным сброс.
  uint32_t& wstreak = streak_[winner->id];
  ++wstreak;
  for (const auto* p : players_)
    if (p != winner) streak_[p->id] = 0;
  // ROUND_END: winner = СЛОТ победителя (u8), список — по слотам.
  maze::MRoundEnd re;
  re.round = round_id_;
  re.winner = static_cast<uint8_t>(winner_slot);
  re.durationMs = race_ms_;
  for (const auto& s : sims_) re.rows.push_back({s.id, s.wins});
  broadcast(maze::Msg::RoundEnd, maze::encode(re), ev);
  state_ = maze::RoomState::Finished;
  phase_start_ms_ = now_ms;
  ev.round_ended = true;
  ev.winner = winner;
  ev.race_ms = race_ms_;
  ev.hat_trick = wstreak >= maze::cfg::HAT_TRICK;
  for (const auto* p : players_) ev.round_players.emplace_back(p->id, p->nick);
  ev.lobby_dirty = true;
  slog("[комната %u «%s»] раунд %u завершён: победил «%s» за %u мс",
       id_, name_.c_str(), round_id_, winner->nick.c_str(), race_ms_);
}

void Room::abort_round(RoomEvent& ev) {
  // Прерванный раунд (кто-то вышел до старта гонки): победителя нет.
  maze::MRoundEnd re;
  re.round = round_id_;
  re.winner = maze::NO_WINNER;
  re.durationMs = 0;
  for (const auto& s : sims_) re.rows.push_back({s.id, s.wins});
  broadcast(maze::Msg::RoundEnd, maze::encode(re), ev);
  state_ = maze::RoomState::Waiting;
  sims_.clear();
  ev.lobby_dirty = true;
  slog("[комната %u «%s»] раунд %u прерван (не хватило игроков)", id_, name_.c_str(), round_id_);
}

void Room::send_state(RoomEvent& ev) {
  maze::MState st;
  st.seq = ++seq_;  // номер снимка: +1 каждый тик комнаты
  st.round = round_id_;
  st.phase = (state_ == maze::RoomState::Countdown) ? 0
           : (state_ == maze::RoomState::Racing) ? 1 : 2;
  st.roundTimeMs = (state_ == maze::RoomState::Countdown) ? 0 : race_ms_;
  for (const auto& s : sims_) {
    maze::StatePlayer sp;
    sp.id = s.id;
    sp.x = gamecore::to_cm(s.x);
    sp.y = gamecore::to_cm(s.y);
    // «движется» = есть ввод направления и идёт гонка.
    sp.moving = (state_ == maze::RoomState::Racing && (s.dx != 0 || s.dy != 0)) ? 1 : 0;
    st.players.push_back(sp);
  }
  // Датаграмма одна на всех — рассылается на каждый привязанный endpoint.
  maze::Buffer dg = maze::dgram(maze::Msg::State, maze::encode(st));
  std::vector<Connection*> members = players_;
  members.insert(members.end(), spectators_.begin(), spectators_.end());
  for (Connection* c : members) {
    if (!c->udp_bound) continue;  // STATE только привязанным по UDP
    std::string err;              // UDP ненадёжен: ошибка не рвёт соединение
    maze::net::udp_send(udp_fd_, dg.data(), dg.size(), c->udp_host, c->udp_port, err);
  }
  (void)ev;  // события не порождает
}

} // namespace srv
