// Ядро бота maze_bot: управляющий TCP-канал, игровой UDP-канал, BFS-навигация.
#include "bot.hpp"

#include <cinttypes>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include <poll.h>

namespace bot {

namespace {

// u16 из ROUND_START может прийти и клеткой (1..20), и сантиметриками
// (100..2000). Приводим к индексу клетки: клетка = v/100, если v — сантиметки.
int coord_to_cell(int v) { return (v >= 100) ? v / 100 : v; }

// Ту же величину приводим к сантиметкам позиции (центр клетки, если дали клетку).
int coord_to_pos(int v) { return (v >= 100) ? v : v * 100 + 50; }

} // namespace

Bot::Bot(const Options& opts) : opt_(opts) {
  start_ = now();
  last_input_ = start_;
  last_replan_ = start_;
  last_state_log_ = start_;
  last_bind_ = start_;
  round_end_at_ = start_;
  leave_at_ = start_;
}

int64_t Bot::ms_since(Time t) {
  return std::chrono::duration_cast<std::chrono::milliseconds>(now() - t).count();
}

void Bot::logf(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  std::vprintf(fmt, ap);
  va_end(ap);
  std::fflush(stdout);   // интеграционный тест читает stdout бота в реальном времени
}

// ---------------- стадии запуска ----------------

int Bot::run() {
  if (!connect_and_hello()) {
    fprintf(stderr, "maze_bot: %s\n", fatal_.c_str());
    return 1;
  }
  if (!enter_room()) {
    fprintf(stderr, "maze_bot: %s\n", fatal_.c_str());
    return 1;
  }
  main_loop();
  finish();
  return exit_code_;
}

bool Bot::connect_and_hello() {
  std::string err;
  tcp_fd_ = maze::net::tcp_connect(opt_.host, opt_.port, 5000, err);
  if (tcp_fd_ < 0) {
    fatal_ = "tcp_connect " + opt_.host + ":" + std::to_string(opt_.port) + ": " + err;
    return false;
  }
  maze::net::set_nodelay(tcp_fd_);

  // HELLO {версия 1, ник}
  const maze::MHello hello{maze::cfg::PROTO_VERSION, opt_.nick};
  if (!send_frame(maze::Msg::Hello, maze::encode(hello))) return false;

  // Ждём WELCOME (LOBBY_SYNC может прийти следом — игнорируем).
  if (!pump_until([this] { return got_welcome_; }, 5000)) {
    if (fatal_.empty()) fatal_ = "WELCOME не получен за 5 с";
    return false;
  }
  return true;
}

bool Bot::enter_room() {
  uint32_t join_room = opt_.roomId;

  // Авто-режим: join без --room-id — первая комната из LOBBY_SYNC
  // со свободным слотом игрока (предпочитаем WAITING).
  if (opt_.action == Action::Join && join_room == 0) {
    if (!send_frame(maze::Msg::RefreshLobby, {})) return false;
    if (!pump_until([this] { return lobby_synced_; }, 3000)) {
      fatal_ = "LOBBY_SYNC не получен — не из чего выбирать комнату";
      return false;
    }
    const maze::RoomInfo* best = nullptr;
    for (const auto& r : lobby_rooms_) {
      if (r.players.size() >= maze::cfg::MAX_PLAYERS_ROOM) continue;
      if (best == nullptr) best = &r;
      if (r.state == static_cast<uint8_t>(maze::RoomState::Waiting)) {
        best = &r;
        break;   // WAITING-комната — идеальный вариант
      }
    }
    if (best == nullptr) {
      fatal_ = "авто-подбор: нет комнат со свободным слотом игрока";
      return false;
    }
    join_room = best->id;
  }

  if (opt_.action == Action::Create) {
    // Создание комнаты: название = ник + "-room" (в пределах лимита 32 байта).
    std::string name = opt_.nick + "-room";
    if (name.size() > maze::cfg::MAX_ROOM_NAME) name.resize(maze::cfg::MAX_ROOM_NAME);
    if (!send_frame(maze::Msg::CreateRoom, maze::encode(maze::MCreateRoom{name}))) return false;
  } else {
    const uint8_t role = opt_.spectator ? static_cast<uint8_t>(maze::Role::Spectator)
                                        : static_cast<uint8_t>(maze::Role::Player);
    if (!send_frame(maze::Msg::JoinRoom, maze::encode(maze::MJoinRoom{join_room, role})))
      return false;
  }

  // Ждём ROOM_JOINED (ошибку сервер присылает как ERROR).
  if (!pump_until([this] { return in_room_ || !fatal_.empty(); }, 5000)) {
    if (fatal_.empty()) fatal_ = "ROOM_JOINED не получен за 5 с";
    return false;
  }
  if (!fatal_.empty()) return false;

  // UDP-сокет и первая привязка; до первого STATE повторяем каждые 2 с.
  std::string err;
  udp_fd_ = maze::net::udp_socket(0, err);
  if (udp_fd_ < 0) {
    fatal_ = "udp_socket: " + err;
    return false;
  }
  send_udp_bind();
  return true;
}

void Bot::send_udp_bind() {
  last_bind_ = now();
  ++bind_attempts_;
  const maze::Buffer dg = maze::dgram(maze::Msg::UdpBind, maze::encode(maze::MUdpBind{token_}));
  std::string err;
  if (!maze::net::udp_send(udp_fd_, dg.data(), dg.size(), opt_.host, opt_.udpPort, err))
    fprintf(stderr, "maze_bot: UDP_BIND не отправлен: %s\n", err.c_str());
}

bool Bot::send_frame(maze::Msg type, const maze::Buffer& payload) {
  const maze::Buffer fr = maze::frame(type, payload);
  std::string err;
  if (!maze::net::send_all(tcp_fd_, fr.data(), fr.size(), err)) {
    fatal_ = "отправка " + std::to_string(static_cast<unsigned>(static_cast<uint8_t>(type))) +
             " не удалась: " + err;
    return false;
  }
  return true;
}

// ---------------- основной цикл ----------------

void Bot::main_loop() {
  while (true) {
    if (!fatal_.empty()) break;                                   // ошибка/обрыв
    if (bye_received_) break;                                     // сервер выключается
    if (finish_requested_ && got_room_left_) break;               // вышли сами
    if (finish_requested_ && leave_sent_ && ms_since(leave_at_) > 3000) break;
    if (ms_since(start_) > static_cast<int64_t>(opt_.timeoutSec) * 1000) {
      timed_out_ = true;
      break;
    }
    poll_once(10);
    periodic();
  }
}

void Bot::periodic() {
  // Повтор UDP_BIND, пока не пришёл первый STATE. Ограничиваем число попыток
  // (5 с момента ROUND_START), чтобы не спамить серверу, пока комната ждёт
  // второго игрока и STATE заведомо не придёт.
  if (!first_state_ && udp_fd_ >= 0 && bind_attempts_ < 5
      && ms_since(last_bind_) >= 2000) {
    send_udp_bind();
  }

  if (in_round_ && !opt_.spectator) {
    // INPUT 30 Гц — только в фазе «гонка».
    if (phase_ == 1 && own_x_ >= 0 && ms_since(last_input_) >= 33) send_input_tick();
    // Репланирование пути раз в 500 мс.
    if (own_x_ >= 0 && ms_since(last_replan_) >= 500) replan();
    // Собственная позиция в лог — раз в секунду.
    if (own_x_ >= 0 && ms_since(last_state_log_) >= 1000) {
      last_state_log_ = now();
      logf("STATE pos=%.2f,%.2f\n", own_x_ / 100.0, own_y_ / 100.0);
    }
  }

  // После последнего раунда: короткая пауза (ACHIEVEMENT/CHAT) и выход из комнаты.
  if (finish_requested_ && !leave_sent_ && ms_since(round_end_at_) >= 1500) {
    if (send_frame(maze::Msg::LeaveRoom, {})) {
      leave_sent_ = true;
      leave_at_ = now();
    }
  }
}

void Bot::finish() {
  if (!printed_bye_) {
    logf("BYE\n");
    printed_bye_ = true;
  }
  if (rounds_played_ >= opt_.rounds) {
    exit_code_ = 0;                       // сыграли запрошенное число раундов
  } else if (timed_out_ && rounds_played_ >= 1) {
    exit_code_ = 0;                       // таймаут после сыгранных раундов
  } else {
    exit_code_ = 1;                       // ошибка либо таймаут без раундов
  }
}

// ---------------- приём ----------------

void Bot::poll_once(int wait_ms) {
  struct pollfd fds[2];
  int n = 0;
  fds[n].fd = tcp_fd_;
  fds[n].events = POLLIN | POLLHUP | POLLERR;
  fds[n].revents = 0;
  ++n;
  if (udp_fd_ >= 0) {
    fds[n].fd = udp_fd_;
    fds[n].events = POLLIN;
    fds[n].revents = 0;
    ++n;
  }
  const int rc = ::poll(fds, static_cast<nfds_t>(n), wait_ms);
  if (rc <= 0) return;
  if (fds[0].revents != 0) drain_tcp();
  if (n == 2 && fds[1].revents != 0) drain_udp();
}

void Bot::drain_tcp() {
  uint8_t buf[4096];
  for (;;) {
    std::string err;
    const ssize_t k = maze::net::recv_some(tcp_fd_, buf, sizeof buf, err);
    if (k > 0) {
      acc_.feed(buf, static_cast<size_t>(k));
      maze::Frame f;
      while (acc_.next(f)) handle_frame(f);
      if (acc_.broken()) {
        fatal_ = "сервер прислал битый TCP-кадр";
        return;
      }
      continue;   // читаем, пока есть данные
    }
    if (k == 0) {  // обрыв соединения
      fatal_ = "соединение закрыто сервером";
      return;
    }
    if (!err.empty()) {
      fatal_ = "recv: " + err;
      return;
    }
    break;         // данных пока нет (EAGAIN)
  }
}

void Bot::drain_udp() {
  for (;;) {
    std::vector<uint8_t> data;
    maze::net::UdpPeer from;
    std::string err;
    const ssize_t k = maze::net::udp_recv(udp_fd_, data, from, err);
    if (k < 0) {
      if (!err.empty()) fprintf(stderr, "maze_bot: udp_recv: %s\n", err.c_str());
      break;
    }
    maze::Frame f;
    if (maze::parse_dgram(data.data(), data.size(), f) && f.type == maze::Msg::State) {
      maze::MState st;
      if (maze::decode(f.payload.data(), f.payload.size(), st)) on_state(st);
      else fprintf(stderr, "maze_bot: битая датаграмма STATE\n");
    }
    // Остальные UDP-сообщения протоколом не предусмотрены — игнорируем.
  }
}

bool Bot::pump_until(const std::function<bool()>& pred, int timeout_ms) {
  const Time deadline = now() + std::chrono::milliseconds(timeout_ms);
  while (!pred()) {
    if (!fatal_.empty()) return false;
    if (now() >= deadline) return false;
    poll_once(50);
  }
  return true;
}

void Bot::handle_frame(const maze::Frame& f) {
  const uint8_t* p = f.payload.data();
  const size_t n = f.payload.size();
  switch (f.type) {
    case maze::Msg::Welcome: {
      maze::MWelcome m;
      if (maze::decode(p, n, m)) on_welcome(m);
      else fatal_ = "битый WELCOME";
      break;
    }
    case maze::Msg::Error: {
      maze::MError m;
      if (maze::decode(p, n, m)) on_error(m);
      else fatal_ = "битый ERROR";
      break;
    }
    case maze::Msg::RoomJoined: {
      maze::MRoomJoined m;
      if (maze::decode(p, n, m)) on_room_joined(m);
      else fatal_ = "битый ROOM_JOINED";
      break;
    }
    case maze::Msg::RoomLeft: {
      maze::MRoomLeft m;
      if (maze::decode(p, n, m)) on_room_left(m);
      else fatal_ = "битый ROOM_LEFT";
      break;
    }
    case maze::Msg::RoomUpdate: {
      maze::MRoomUpdate m;
      if (maze::decode(p, n, m)) on_room_update(m);
      else fatal_ = "битый ROOM_UPDATE";
      break;
    }
    case maze::Msg::RoundStart: {
      maze::MRoundStart m;
      if (maze::decode(p, n, m)) on_round_start(m);
      else fatal_ = "битый ROUND_START";
      break;
    }
    case maze::Msg::RoundEnd: {
      maze::MRoundEnd m;
      if (maze::decode(p, n, m)) on_round_end(m);
      else fatal_ = "битый ROUND_END";
      break;
    }
    case maze::Msg::ChatMsg: {
      maze::MChatMsg m;
      if (maze::decode(p, n, m))
        fprintf(stderr, "maze_bot: чат [%s]: %s\n", m.from.c_str(), m.text.c_str());
      break;
    }
    case maze::Msg::Achievement: {
      maze::MAchievement m;
      if (maze::decode(p, n, m)) logf("ACHIEVEMENT id=%s\n", m.id.c_str());
      break;
    }
    case maze::Msg::LobbySync: {
      maze::MLobbySync m;
      if (maze::decode(p, n, m)) {
        lobby_rooms_ = std::move(m.rooms);
        lobby_synced_ = true;
      }
      break;
    }
    case maze::Msg::Bye: {
      maze::MBye m;
      if (maze::decode(p, n, m)) {
        bye_received_ = true;
        if (!printed_bye_) {
          logf("BYE\n");
          printed_bye_ = true;
        }
      }
      break;
    }
    default:
      break;   // LOBBY_SYNC, PONG и прочее боту не нужны
  }
}

// ---------------- обработчики сообщений сервера ----------------

void Bot::on_welcome(const maze::MWelcome& m) {
  got_welcome_ = true;
  token_ = m.token;
  conn_id_ = m.connId;
  logf("EVENT hello ok conn=%u\n", static_cast<unsigned>(m.connId));
}

void Bot::on_error(const maze::MError& m) {
  fprintf(stderr, "maze_bot: ERROR от сервера: код=%u текст=%s\n",
          static_cast<unsigned>(m.code), m.text.c_str());
  if (!in_room_) {
    fatal_ = "сервер отклонил запрос: ERROR код=" + std::to_string(static_cast<unsigned>(m.code)) +
             " (" + m.text + ")";
  }
}

void Bot::on_room_joined(const maze::MRoomJoined& m) {
  in_room_ = true;
  room_id_ = m.room;
  self_id_ = m.selfId;
  slot_ids_.clear();
  for (const auto& pl : m.players) slot_ids_.push_back(pl.id);
  const char* role =
      (m.role == static_cast<uint8_t>(maze::Role::Spectator)) ? "spectator" : "player";
  logf("EVENT room room=%u role=%s players=%u\n", static_cast<unsigned>(m.room), role,
       static_cast<unsigned>(m.players.size()));
}

void Bot::on_room_left(const maze::MRoomLeft& m) {
  (void)m;
  in_room_ = false;
  in_round_ = false;
  got_room_left_ = true;
  logf("EVENT room_left\n");
  if (!finish_requested_) {
    // Комнату закрыл сервер, а раунды не сыграны — дальше ждать нечего.
    fatal_ = "комната закрыта сервером до завершения раундов";
  }
}

void Bot::on_room_update(const maze::MRoomUpdate& m) {
  // Списки идут в порядке слотов — обновляем таблицу слот → id.
  slot_ids_.clear();
  for (const auto& pl : m.players) slot_ids_.push_back(pl.id);
}

void Bot::on_round_start(const maze::MRoundStart& m) {
  current_round_ = m.round;
  in_round_ = true;
  phase_ = 0;
  maze_ = maze::Maze::from_bits(m.mw, m.mh, m.bits);
  exit_cell_ = {coord_to_cell(m.exitX), coord_to_cell(m.exitY)};

  // Своя стартовая позиция — из ROUND_START (первый STATE её уточнит).
  own_x_ = -1;
  own_y_ = -1;
  opp_x_ = -1;
  opp_y_ = -1;
  opp_seen_ = false;
  if (!opt_.spectator) {
    for (const auto& pl : m.players) {
      if (pl.id == self_id_) {
        own_x_ = coord_to_pos(pl.x);
        own_y_ = coord_to_pos(pl.y);
      }
    }
    // Первичный путь: BFS по карте (Maze::path).
    if (own_x_ >= 0) path_ = maze_.path(own_cell(), exit_cell_);
    else path_.clear();
  } else {
    path_.clear();
  }

  stand_replans_ = 0;
  bind_attempts_ = 0;    // новый раунд — новый бюджет повторов UDP_BIND
  last_replan_ = now();
  last_input_ = now();
  last_state_log_ = now();
  logf("EVENT round_start round=%u maze=%dx%d\n", static_cast<unsigned>(m.round),
       static_cast<int>(m.mw), static_cast<int>(m.mh));
}

void Bot::on_round_end(const maze::MRoundEnd& m) {
  in_round_ = false;
  phase_ = 2;
  path_.clear();

  // winner — СЛОТ игрока (u8); для лога печатаем id игрока (u32).
  unsigned winner_id = 255;   // 255 = победителя нет
  if (m.winner != maze::NO_WINNER && static_cast<size_t>(m.winner) < slot_ids_.size())
    winner_id = slot_ids_[m.winner];
  const bool win = !opt_.spectator && winner_id != 255 && winner_id == self_id_;

  logf("RESULT round=%u winner=%u you=%u win=%d duration=%u\n",
       static_cast<unsigned>(m.round), winner_id, static_cast<unsigned>(self_id_),
       win ? 1 : 0, static_cast<unsigned>(m.durationMs));

  ++rounds_played_;
  round_end_at_ = now();
  if (rounds_played_ >= opt_.rounds) finish_requested_ = true;
}

void Bot::on_state(const maze::MState& m) {
  first_state_ = true;   // привязка UDP работает
  if (!in_round_ || m.round != current_round_) return;
  phase_ = m.phase;
  if (opt_.spectator) return;
  for (const auto& pl : m.players) {
    if (pl.id == self_id_) {
      own_x_ = pl.x;
      own_y_ = pl.y;
    } else {
      opp_x_ = pl.x;
      opp_y_ = pl.y;
      opp_seen_ = true;
    }
  }
}

// ---------------- навигация ----------------

maze::Cell Bot::own_cell() const {
  if (own_x_ < 0 || own_y_ < 0) return {0, 0};   // неизвестно — левый верх (стена)
  return {own_x_ / 100, own_y_ / 100};
}

void Bot::replan() {
  last_replan_ = now();
  if (!in_round_ || opt_.spectator || own_x_ < 0) return;
  const maze::Cell from = own_cell();

  // Копия карты, где клетка соперника — стена: обход блокировщика.
  maze::Maze blocked = maze_;
  if (opp_seen_) {
    const maze::Cell oc{opp_x_ / 100, opp_y_ / 100};
    if (blocked.in_bounds(oc.x, oc.y) && !(oc == from)) blocked.set_wall(oc.x, oc.y, true);
  }
  std::vector<maze::Cell> p = blocked.path(from, exit_cell_);
  if (!p.empty()) {
    path_ = std::move(p);
    stand_replans_ = 0;
    return;
  }

  // Пути с учётом соперника нет — стоим. Анти-тупик: после ~4 с простоя
  // пробуем путь без блока (соперник мог уйти, сервер растолкает при контакте).
  ++stand_replans_;
  if (stand_replans_ >= 8) path_ = maze_.path(from, exit_cell_);
  else path_.clear();
}

void Bot::send_input_tick() {
  last_input_ = now();
  maze::MInput in{};
  in.dx = 0;
  in.dy = 0;

  if (!path_.empty() && own_x_ >= 0) {
    // Выкидываем клетки пути, которые уже пройдены.
    if (!(path_.front() == own_cell())) {
      size_t found = 0;
      bool on_path = false;
      for (size_t i = 1; i < path_.size(); ++i) {
        if (path_[i] == own_cell()) {
          found = i;
          on_path = true;
          break;
        }
      }
      if (on_path) path_.erase(path_.begin(), path_.begin() + static_cast<long>(found));
      else last_replan_ = Time{};   // нас вытолкнули с пути — форсируем репланировку
    }

    // Цель — центр следующей клетки пути; если клетка одна (мы в ней),
    // двигаемся к её центру — у клетки выхода это условие победы.
    const maze::Cell tgt = path_[path_.size() >= 2 ? 1 : 0];
    const int tx = tgt.x * 100 + 50;
    const int ty = tgt.y * 100 + 50;
    in.dx = static_cast<int8_t>((tx > own_x_) - (tx < own_x_));
    in.dy = static_cast<int8_t>((ty > own_y_) - (ty < own_y_));

    // Возле центра клетки выхода останавливаемся: победу фиксирует сервер.
    const int ex = exit_cell_.x * 100 + 50;
    const int ey = exit_cell_.y * 100 + 50;
    const int ddx = own_x_ - ex;
    const int ddy = own_y_ - ey;
    if (ddx * ddx + ddy * ddy < 45 * 45) {
      in.dx = 0;
      in.dy = 0;
    }
  }

  const maze::Buffer dg = maze::dgram(maze::Msg::Input, maze::encode(in));
  std::string err;
  if (!maze::net::udp_send(udp_fd_, dg.data(), dg.size(), opt_.host, opt_.udpPort, err))
    fprintf(stderr, "maze_bot: INPUT не отправлен: %s\n", err.c_str());
}

} // namespace bot
