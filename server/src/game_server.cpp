// Реализация сервера (см. game_server.h): event loop на poll, роутинг
// сообщений, тик 30 Гц, дисконнекты, счёт и ачивки.
#include "game_server.h"

#include <cmath>
#include <csignal>
#include <cerrno>
#include <cstring>

#include "log.h"
#include "maze/net.h"
#include "maze/version.h"

namespace srv {

namespace {

// Флаг остановки по SIGINT/SIGTERM (только выставляется в обработчике).
volatile sig_atomic_t g_stop = 0;
void on_signal(int) { g_stop = 1; }

// Период тика симуляции, мс (1000/30 = 33.33...).
constexpr double kTickMs = 1000.0 / maze::cfg::TICK_HZ;

} // namespace

GameServer::GameServer(const Options& opt) : opt_(opt) {
  start_ = std::chrono::steady_clock::now();
}

uint64_t GameServer::now_ms() const {
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now() - start_).count());
}

// ---------- поиск ----------

Connection* GameServer::find_by_token(uint64_t token) const {
  for (const auto& [cid, c] : conns_)
    if (c->token == token) return c.get();
  return nullptr;
}

Connection* GameServer::find_by_udp_addr(const std::string& host, uint16_t port) const {
  for (const auto& [cid, c] : conns_)
    if (c->udp_bound && c->udp_host == host && c->udp_port == port) return c.get();
  return nullptr;
}

bool GameServer::nick_taken(const std::string& nick, const Connection* except) const {
  for (const auto& [cid, c] : conns_)
    if (c.get() != except && c->hello_done && c->nick == nick) return true;
  return false;
}

Room* GameServer::find_room(uint32_t id) {
  auto it = rooms_.find(id);
  return it == rooms_.end() ? nullptr : it->second.get();
}

uint64_t GameServer::allocate_token() const {
  // 64 случайных бита; коллизия практически невозможна, но проверяем.
  for (int tries = 0; tries < 16; ++tries) {
    uint64_t t = gen_token();
    if (!find_by_token(t)) return t;
  }
  return gen_token();
}

// ---------- event loop ----------

void GameServer::rebuild_poll(std::vector<struct pollfd>& fds,
                              std::map<int, Connection*>& by_fd) {
  fds.clear();
  by_fd.clear();
  // Порядок фиксирован: [0] — слушающий TCP, [1] — UDP, далее клиенты.
  fds.push_back({listen_fd_, POLLIN, 0});
  fds.push_back({udp_fd_, POLLIN, 0});
  for (const auto& [cid, c] : conns_) {
    fds.push_back({c->fd, POLLIN, 0});
    by_fd[c->fd] = c.get();
  }
}

void GameServer::on_accept() {
  for (;;) {  // принимаем все ожидающие соединения (сокет неблокирующий)
    int fd = ::accept(listen_fd_, nullptr, nullptr);
    if (fd < 0) {
      if (errno == EINTR) continue;
      if (errno == EAGAIN || errno == EWOULDBLOCK) return;  // очередь пуста
      slog("[warn] accept: %s", std::strerror(errno));
      return;
    }
    if (conns_.size() >= maze::cfg::MAX_CONNS) {
      // Лимит соединений: ERROR(9) и вежливое закрытие.
      maze::MError e;
      e.code = static_cast<uint8_t>(maze::Err::TooMany);
      e.text = "слишком много соединений";
      maze::Buffer f = maze::frame(maze::Msg::Error, maze::encode(e));
      std::string err;
      maze::net::send_all(fd, f.data(), f.size(), err);
      maze::net::close_fd(fd);
      slog("[server] отказ в подключении: лимит %zu соединений", maze::cfg::MAX_CONNS);
      continue;
    }
    maze::net::set_nonblock(fd);
    maze::net::set_nodelay(fd);
    auto conn = std::make_unique<Connection>();
    conn->fd = fd;
    conn->id = next_conn_id_++;
    conn->token = allocate_token();
    uint32_t cid = conn->id;
    conns_[cid] = std::move(conn);
    slog("[server] подключение: conn %u (fd %d), активных: %zu", cid, fd, conns_.size());
  }
}

void GameServer::on_tcp_readable(Connection& c) {
  const uint32_t cid = c.id;  // c может быть уничтожена внутри — проверяем по id
  uint8_t buf[4096];
  for (;;) {
    std::string err;
    ssize_t k = maze::net::recv_some(c.fd, buf, sizeof(buf), err);
    if (k > 0) {
      c.acc.feed(buf, static_cast<size_t>(k));
      // Разбираем все готовые кадры; обработчик может закрыть соединение.
      for (;;) {
        maze::Frame f;
        bool have = c.acc.next(f);
        bool broken = c.acc.broken();  // читаем ДО вызова обработчика
        if (!have && !broken) break;   // кадров пока нет
        if (broken) {
          slog("[server] conn %u: битая длина кадра — разрываю", cid);
          drop_connection(&c);
          return;
        }
        handle_frame(c, f);
        if (conns_.count(cid) == 0) return;  // обработчик закрыл соединение
      }
      continue;  // читаем дальше, пока есть данные
    }
    if (k == 0) {  // клиент закрыл соединение
      drop_connection(&c);
      return;
    }
    // k < 0: err пустая — EAGAIN (всё прочитано), иначе ошибка сокета.
    if (!err.empty()) slog("[warn] conn %u: recv: %s", cid, err.c_str());
    return;
  }
}

void GameServer::on_udp_readable() {
  for (;;) {
    std::vector<uint8_t> data;
    maze::net::UdpPeer from;
    std::string err;
    ssize_t k = maze::net::udp_recv(udp_fd_, data, from, err);
    if (k < 0) {
      if (err.empty()) return;  // EAGAIN — датаграмм нет
      slog("[warn] udp recv: %s", err.c_str());
      return;
    }
    maze::Frame f;
    // >1400 байт или пусто — молча игнорируем (parse_dgram проверяет размер).
    if (!maze::parse_dgram(data.data(), data.size(), f)) continue;
    if (f.type == maze::Msg::UdpBind) {
      maze::MUdpBind m;
      if (!maze::decode(f.payload.data(), f.payload.size(), m)) continue;
      Connection* c = find_by_token(m.token);
      if (!c) continue;  // неизвестный токен — молча (клиент повторит)
      // Привязка перебивает старую: адрес освобождаем у других соединений.
      for (auto& [cid, cc] : conns_) {
        if (cc.get() != c && cc->udp_bound && cc->udp_host == from.host &&
            cc->udp_port == from.port) {
          cc->udp_bound = false;
        }
      }
      c->udp_bound = true;
      c->udp_host = from.host;
      c->udp_port = from.port;
      slog("udp: conn %u («%s») привязан к %s:%u", c->id, c->nick.c_str(),
           from.host.c_str(), from.port);
    } else if (f.type == maze::Msg::Input) {
      maze::MInput m;
      if (!maze::decode(f.payload.data(), f.payload.size(), m)) continue;
      // Компоненты строго {-1,0,1}; прочее — молча (PROTOCOL §6).
      if (m.dx < -1 || m.dx > 1 || m.dy < -1 || m.dy > 1) continue;
      Connection* c = find_by_udp_addr(from.host, from.port);
      if (!c) continue;                       // незнакомый адрес — игнор
      if (c->room_id == -1 || c->spectator) continue;  // только игрок в комнате
      // Rate limit (100/с) и сохранение «последнего направления» — внутри.
      c->accept_input(now_ms(), m.dx, m.dy);
    }
    // Остальные типы датаграмм — молча игнорируем.
  }
}

void GameServer::on_tick() {
  uint64_t now = now_ms();
  // Снимок id комнат: обработка событий может удалять комнаты (рекурсивно).
  std::vector<uint32_t> ids;
  ids.reserve(rooms_.size());
  for (const auto& [rid, r] : rooms_) ids.push_back(rid);
  for (uint32_t rid : ids) {
    auto it = rooms_.find(rid);
    if (it == rooms_.end()) continue;  // уже удалена во время этого тика
    RoomEvent ev = it->second->tick(now);
    handle_room_events(rid, ev);
  }
}

void GameServer::drop_connection(Connection* c) {
  auto it = conns_.find(c->id);
  if (it == conns_.end()) return;  // уже закрыт — вызов идемпотентен
  std::unique_ptr<Connection> own = std::move(it->second);
  conns_.erase(it);  // сначала убираем из реестра: защита от повторного входа
  slog("[server] отключение: conn %u («%s»)", own->id, own->nick.c_str());
  int rid = own->room_id;
  if (rid != -1) {
    if (Room* r = find_room(static_cast<uint32_t>(rid))) {
      // Дисконнект = LEAVE_ROOM (победа сопернику в RACING и т.д.).
      RoomEvent ev = r->remove(own.get(), now_ms());
      handle_room_events(static_cast<uint32_t>(rid), ev);
    }
  }
  maze::net::close_fd(own->fd);
  own->fd = -1;
}

void GameServer::handle_room_events(uint32_t room_id, RoomEvent ev) {
  // Копии данных ДО дисконнектов: указатели в ev могут быть уничтожены.
  std::string room_name, winner_nick;
  std::vector<std::pair<uint32_t, std::string>> players;
  bool round_ended = ev.round_ended, by_exit = ev.by_exit, hat_trick = ev.hat_trick;
  uint32_t race_ms = ev.race_ms;
  if (ev.round_ended) {
    if (ev.winner) winner_nick = ev.winner->nick;
    players = ev.round_players;
    if (Room* r = find_room(room_id)) room_name = r->name();
  }
  // 1. Мёртвые связи — полный дисконнект (порождает новые события).
  for (Connection* d : ev.dead) drop_connection(d);
  // 2. Финиш раунда: top-scores, ачивки, лог.
  if (round_ended)
    on_round_finished(room_name, race_ms, hat_trick, winner_nick, players, by_exit);
  // 3. Пустая комната (0 игроков и 0 зрителей) удаляется ДО рассылки лобби:
  //    последний LOBBY_SYNC должен уже не содержать эту комнату.
  if (ev.empty && rooms_.count(room_id) != 0) {
    rooms_.erase(room_id);
    slog("[комната %u] пуста — удалена", room_id);
  }
  // 4. Состав/состояние комнаты изменились — обновить лобби всем.
  if (ev.lobby_dirty) broadcast_lobby();
}

// ---------- роутинг сообщений ----------

void GameServer::handle_frame(Connection& c, const maze::Frame& f) {
  auto bad = [&c, this](const char* why) {
    send_error(c, maze::Err::BadMsg, why);  // соединение живо (задание)
  };
  switch (f.type) {
    case maze::Msg::Hello: {
      maze::MHello m;
      if (maze::decode(f.payload.data(), f.payload.size(), m)) handle_hello(c, m);
      else bad("некорректный HELLO");
      return;
    }
    case maze::Msg::Register: {
      maze::MRegister m;
      if (maze::decode(f.payload.data(), f.payload.size(), m)) handle_register(c, m);
      else bad("некорректный REGISTER");
      return;
    }
    case maze::Msg::Login: {
      maze::MLogin m;
      if (maze::decode(f.payload.data(), f.payload.size(), m)) handle_login(c, m);
      else bad("некорректный LOGIN");
      return;
    }
    case maze::Msg::CreateRoom: {
      maze::MCreateRoom m;
      if (maze::decode(f.payload.data(), f.payload.size(), m)) handle_create_room(c, m);
      else bad("некорректный CREATE_ROOM");
      return;
    }
    case maze::Msg::JoinRoom: {
      maze::MJoinRoom m;
      if (maze::decode(f.payload.data(), f.payload.size(), m)) handle_join_room(c, m);
      else bad("некорректный JOIN_ROOM");
      return;
    }
    case maze::Msg::LeaveRoom:
      if (f.payload.empty()) handle_leave_room(c);
      else bad("некорректный LEAVE_ROOM");
      return;
    case maze::Msg::ChatSend: {
      maze::MChatSend m;
      if (maze::decode(f.payload.data(), f.payload.size(), m)) handle_chat_send(c, m);
      else bad("некорректный CHAT_SEND");
      return;
    }
    case maze::Msg::RefreshLobby:
      // Пустая нагрузка; лишние байты — некорректное сообщение.
      if (f.payload.empty()) {
        maze::MLobbySync ls;
        for (const auto& [rid, r] : rooms_) ls.rooms.push_back(r->info());
        ls.top = scores_.top(10);
        send_msg_to(&c, maze::Msg::LobbySync, ls);
      } else bad("некорректный REFRESH_LOBBY");
      return;
    case maze::Msg::Ping: {
      maze::MPing m;
      if (maze::decode(f.payload.data(), f.payload.size(), m)) {
        maze::MPong p;
        p.t = m.t;  // эхо клиентского времени
        send_msg_to(&c, maze::Msg::Pong, p);
      } else bad("некорректный PING");
      return;
    }
    default:
      // UDP-типы по TCP и серверные типы от клиента — некорректное сообщение
      // (соединение живо); полностью неизвестный тип — разрыв (PROTOCOL §3).
      {
        uint8_t t = static_cast<uint8_t>(f.type);
        bool known = (t >= 0x01 && t <= 0x0B) || (t >= 0x81 && t <= 0x8C) || t == 0xC0;
        if (known) bad("неожидаемый тип сообщения");
        else {
          slog("[server] conn %u: неизвестный тип 0x%02X — разрываю", c.id, t);
          drop_connection(&c);
        }
      }
      return;
  }
}

void GameServer::handle_hello(Connection& c, const maze::MHello& m) {
  // Версия протокола: несовместима — ERROR(1) и закрыть (задание).
  if (m.proto != maze::cfg::PROTO_VERSION) {
    send_error(c, maze::Err::BadProto, "несовместимая версия протокола");
    drop_connection(&c);
    return;
  }
  if (m.nick.size() < 2 || m.nick.size() > maze::cfg::MAX_NICK) {
    send_error(c, maze::Err::BadMsg, "ник: длина 2..64 байта");
    return;
  }
  if (nick_taken(m.nick, &c)) {
    send_error(c, maze::Err::NickTaken, "ник занят");  // соединение живо
    return;
  }
  bool repeat = c.hello_done;
  c.nick = m.nick;
  c.hello_done = true;
  // WELCOME (+ LOBBY_SYNC) в ответ на любой успешный HELLO, включая повторный
  // (смена ника после проверки уникальности).
  maze::MWelcome w;
  w.proto = maze::cfg::PROTO_VERSION;
  w.connId = c.id;
  w.token = c.token;
  w.authed = c.authed ? 1 : 0;
  w.serverName = opt_.name;
  w.motd = opt_.motd;
  send_msg_to(&c, maze::Msg::Welcome, w);
  maze::MLobbySync ls;
  for (const auto& [rid, r] : rooms_) ls.rooms.push_back(r->info());
  ls.top = scores_.top(10);
  send_msg_to(&c, maze::Msg::LobbySync, ls);
  slog("[server] conn %u: HELLO%s, ник «%s»", c.id, repeat ? " (смена ника)" : "",
       c.nick.c_str());
  // Смена ника видна в комнате — ROOM_UPDATE (если игрок в комнате).
  if (c.room_id != -1) {
    if (Room* r = find_room(static_cast<uint32_t>(c.room_id))) {
      RoomEvent ev = r->notify_update();
      handle_room_events(static_cast<uint32_t>(c.room_id), ev);
    }
  }
}

void GameServer::handle_register(Connection& c, const maze::MRegister& m) {
  if (!c.hello_done) {
    send_error(c, maze::Err::BadMsg, "сначала выполните HELLO");
    return;
  }
  if (c.authed) {
    send_error(c, maze::Err::AlreadyAuth, "логин уже выполнен");
    return;
  }
  if (m.login.size() < 3 || m.login.size() > maze::cfg::MAX_LOGIN ||
      m.pass.size() < 4 || m.pass.size() > maze::cfg::MAX_PASS) {
    send_error(c, maze::Err::BadMsg, "логин 3..32 байта, пароль 4..64");
    return;
  }
  int rc = auth_.register_user(m.login, m.pass);
  if (rc == 1) {
    send_error(c, maze::Err::BadMsg, "логин занят");
    return;
  }
  if (rc != 0) {
    send_error(c, maze::Err::BadMsg, "не удалось записать users.db");
    return;
  }
  // Успех: ник := логин (уникальность среди подключённых обязательна).
  if (nick_taken(m.login, &c)) {
    send_error(c, maze::Err::NickTaken, "ник занят");
    return;
  }
  c.authed = true;
  c.nick = m.login;
  maze::MWelcome w;
  w.proto = maze::cfg::PROTO_VERSION;
  w.connId = c.id;
  w.token = c.token;
  w.authed = 1;
  w.serverName = opt_.name;
  w.motd = opt_.motd;
  send_msg_to(&c, maze::Msg::Welcome, w);
  broadcast_lobby();  // ник мог попасть в топ/комнаты
  if (c.room_id != -1) {
    if (Room* r = find_room(static_cast<uint32_t>(c.room_id))) {
      RoomEvent ev = r->notify_update();
      handle_room_events(static_cast<uint32_t>(c.room_id), ev);
    }
  }
  slog("[server] conn %u: регистрация «%s»", c.id, c.nick.c_str());
}

void GameServer::handle_login(Connection& c, const maze::MLogin& m) {
  if (!c.hello_done) {
    send_error(c, maze::Err::BadMsg, "сначала выполните HELLO");
    return;
  }
  if (c.authed) {
    send_error(c, maze::Err::AlreadyAuth, "логин уже выполнен");
    return;
  }
  if (!auth_.check_login(m.login, m.pass)) {
    send_error(c, maze::Err::BadLogin, "неверный логин или пароль");
    return;
  }
  if (nick_taken(m.login, &c)) {
    send_error(c, maze::Err::NickTaken, "ник занят");
    return;
  }
  c.authed = true;
  c.nick = m.login;
  maze::MWelcome w;
  w.proto = maze::cfg::PROTO_VERSION;
  w.connId = c.id;
  w.token = c.token;
  w.authed = 1;
  w.serverName = opt_.name;
  w.motd = opt_.motd;
  send_msg_to(&c, maze::Msg::Welcome, w);
  broadcast_lobby();
  if (c.room_id != -1) {
    if (Room* r = find_room(static_cast<uint32_t>(c.room_id))) {
      RoomEvent ev = r->notify_update();
      handle_room_events(static_cast<uint32_t>(c.room_id), ev);
    }
  }
  slog("[server] conn %u: вход «%s»", c.id, c.nick.c_str());
}

void GameServer::handle_create_room(Connection& c, const maze::MCreateRoom& m) {
  if (!c.hello_done) {
    send_error(c, maze::Err::BadMsg, "сначала выполните HELLO");
    return;
  }
  if (c.room_id != -1) {
    send_error(c, maze::Err::WrongState, "сначала покиньте текущую комнату");
    return;
  }
  if (rooms_.size() >= maze::cfg::MAX_ROOMS) {
    send_error(c, maze::Err::TooMany, "достигнут лимит комнат");
    return;
  }
  if (m.name.empty() || m.name.size() > maze::cfg::MAX_ROOM_NAME) {
    send_error(c, maze::Err::BadMsg, "название комнаты: 1..32 байта");
    return;
  }
  uint32_t rid = next_room_id_++;
  rooms_[rid] = std::make_unique<Room>(rid, m.name, udp_fd_);
  slog("[комната %u «%s»] создана игроком «%s»", rid, m.name.c_str(), c.nick.c_str());
  RoomEvent ev = rooms_[rid]->add_player(&c, now_ms());  // создатель = слот 0
  handle_room_events(rid, ev);
}

void GameServer::handle_join_room(Connection& c, const maze::MJoinRoom& m) {
  if (!c.hello_done) {
    send_error(c, maze::Err::BadMsg, "сначала выполните HELLO");
    return;
  }
  if (c.room_id != -1) {
    send_error(c, maze::Err::WrongState, "сначала покиньте текущую комнату");
    return;
  }
  if (m.role != static_cast<uint8_t>(maze::Role::Player) &&
      m.role != static_cast<uint8_t>(maze::Role::Spectator)) {
    send_error(c, maze::Err::BadMsg, "неизвестная роль");
    return;
  }
  Room* r = find_room(m.room);
  if (!r) {
    send_error(c, maze::Err::NoRoom, "комната не найдена");
    return;
  }
  RoomEvent ev;
  if (m.role == static_cast<uint8_t>(maze::Role::Player)) {
    if (!r->can_join_player()) {
      if (r->state_code() != static_cast<uint8_t>(maze::RoomState::Waiting))
        send_error(c, maze::Err::WrongState, "комната уже играет");
      else
        send_error(c, maze::Err::RoomFull, "комната заполнена");
      return;
    }
    slog("[комната %u «%s»] игрок «%s» присоединился", r->id(), r->name().c_str(),
         c.nick.c_str());
    ev = r->add_player(&c, now_ms());
  } else {
    slog("[комната %u «%s»] зритель «%s» присоединился", r->id(), r->name().c_str(),
         c.nick.c_str());
    ev = r->add_spectator(&c);
  }
  handle_room_events(m.room, ev);
}

void GameServer::handle_leave_room(Connection& c) {
  if (c.room_id == -1) {
    send_error(c, maze::Err::NotInRoom, "вы не в комнате");
    return;
  }
  uint32_t rid = static_cast<uint32_t>(c.room_id);
  Room* r = find_room(rid);
  if (!r) {  // комната исчезла — состояние уже согласовано
    c.room_id = -1;
    return;
  }
  slog("[комната %u «%s»] «%s» покидает комнату", rid, r->name().c_str(), c.nick.c_str());
  RoomEvent ev = r->remove(&c, now_ms());
  handle_room_events(rid, ev);
}

void GameServer::handle_chat_send(Connection& c, const maze::MChatSend& m) {
  if (!c.hello_done) {
    send_error(c, maze::Err::BadMsg, "сначала выполните HELLO");
    return;
  }
  if (m.text.empty() || m.text.size() > maze::cfg::MAX_CHAT_LEN) {
    send_error(c, maze::Err::BadMsg, "текст чата: 1..200 байтов");
    return;
  }
  if (m.scope == static_cast<uint8_t>(maze::ChatScope::Lobby)) {
    // Лобби-чат: всем соединениям с принятым HELLO.
    maze::MChatMsg cm;
    cm.scope = m.scope;
    cm.from = c.nick;
    cm.text = m.text;
    maze::Buffer payload = maze::encode(cm);
    std::vector<Connection*> dead;
    for (const auto& [cid, cc] : conns_) {
      if (!cc->hello_done) continue;
      if (!send_frame_to(cc.get(), maze::Msg::ChatMsg, payload)) dead.push_back(cc.get());
    }
    for (Connection* d : dead) drop_connection(d);
    return;
  }
  if (m.scope == static_cast<uint8_t>(maze::ChatScope::Room)) {
    if (c.room_id == -1) {
      send_error(c, maze::Err::NotInRoom, "вы не в комнате");
      return;
    }
    Room* r = find_room(static_cast<uint32_t>(c.room_id));
    if (!r) return;
    RoomEvent ev = r->chat_broadcast(c.nick, m.text);
    handle_room_events(static_cast<uint32_t>(c.room_id), ev);
    return;
  }
  send_error(c, maze::Err::BadMsg, "неизвестная область чата");
}

// ---------- рассылки ----------

void GameServer::send_error(Connection& c, maze::Err code, const std::string& text) {
  maze::MError e;
  e.code = static_cast<uint8_t>(code);
  e.text = text;
  send_msg_to(&c, maze::Msg::Error, e);  // сбой отправки всплывёт через poll
}

void GameServer::broadcast_lobby() {
  maze::MLobbySync ls;
  for (const auto& [rid, r] : rooms_) ls.rooms.push_back(r->info());
  ls.top = scores_.top(10);
  maze::Buffer payload = maze::encode(ls);
  std::vector<Connection*> dead;
  for (const auto& [cid, c] : conns_) {
    if (!c->hello_done) continue;
    if (!send_frame_to(c.get(), maze::Msg::LobbySync, payload)) dead.push_back(c.get());
  }
  // Закрываем после цикла: drop_connection стирает узлы conns_.
  for (Connection* d : dead) drop_connection(d);
}

void GameServer::on_round_finished(const std::string& room_name, uint32_t race_ms,
                                   bool hat_trick, const std::string& winner_nick,
                                   const std::vector<std::pair<uint32_t, std::string>>& players,
                                   bool by_exit) {
  // +1 к счёту комнаты уже сделан в Room; глобальный top-scores — здесь.
  scores_.add_win(winner_nick);
  slog("[комната «%s»] победа «%s» за %u.%02u с%s", room_name.c_str(),
       winner_nick.c_str(), race_ms / 1000, (race_ms % 1000) / 10,
       hat_trick ? " — серия 3+ подряд" : "");
  // Ачивки победителя.
  std::set<std::string> win_ids = {"first_win"};
  if (race_ms < maze::cfg::SPEEDRUN_MS) win_ids.insert("speedrun");
  if (hat_trick) win_ids.insert("hat_trick");
  grant_achievements(winner_nick, win_ids);
  // «Завершённые раунды»: при победе выходом — оба игрока; при уходе
  // соперника раунд завершил только победитель.
  for (const auto& [pid, nick] : players) {
    if (!by_exit && nick != winner_nick) continue;
    uint32_t done = ++rounds_done_[nick];
    std::set<std::string> ids;
    if (done >= 1) ids.insert("first_run");
    if (done >= maze::cfg::MARATHON_RUNDS) ids.insert("marathon");
    grant_achievements(nick, ids);
  }
}

void GameServer::grant_achievements(const std::string& nick,
                                     const std::set<std::string>& ids) {
  // grant() возвращает только НОВЫЕ достижения и сохраняет файл.
  std::vector<AchievementDef> fresh = achievs_.grant(nick, ids);
  for (const auto& def : fresh) {
    slog("[ачивка] «%s» получает «%s» (%s)", nick.c_str(), def.title, def.id);
    maze::MAchievement a;
    a.id = def.id;
    a.title = def.title;
    a.desc = def.desc;
    // ACHIEVEMENT — всем соединениям с этим ником (обычно одно).
    for (const auto& [cid, c] : conns_) {
      if (c->hello_done && c->nick == nick)
        send_msg_to(c.get(), maze::Msg::Achievement, a);
    }
  }
}

// ---------- главный цикл ----------

int GameServer::run() {
  std::string err;
  listen_fd_ = maze::net::tcp_listen(opt_.tcp_port, err);
  if (listen_fd_ < 0) {
    slog("[server] TCP :%u: %s", opt_.tcp_port, err.c_str());
    return 1;
  }
  udp_fd_ = maze::net::udp_socket(opt_.udp_port, err);
  if (udp_fd_ < 0) {
    slog("[server] UDP :%u: %s", opt_.udp_port, err.c_str());
    maze::net::close_fd(listen_fd_);
    return 1;
  }
  // Персистентность: users.db / top_scores.txt / achievements.txt.
  auth_.load(opt_.data_dir + "/users.db");
  scores_.load(opt_.data_dir + "/top_scores.txt");
  achievs_.load(opt_.data_dir + "/achievements.txt");
  slog("[server] «%s» запущен: TCP :%u, UDP :%u, данные: %s", opt_.name.c_str(),
       opt_.tcp_port, opt_.udp_port, opt_.data_dir.c_str());

  std::signal(SIGINT, on_signal);
  std::signal(SIGTERM, on_signal);

  start_ = std::chrono::steady_clock::now();
  double next_tick = kTickMs;  // первый тик — через период
  std::vector<struct pollfd> fds;
  std::map<int, Connection*> by_fd;

  while (g_stop == 0) {
    rebuild_poll(fds, by_fd);
    // Таймаут — до следующего тика (не больше секунды на всякий случай).
    double left = next_tick - static_cast<double>(now_ms());
    int timeout = left <= 0.0 ? 0 : static_cast<int>(std::ceil(left));
    int n = ::poll(fds.data(), static_cast<nfds_t>(fds.size()), timeout);
    if (n < 0) {
      if (errno == EINTR) continue;  // сигнал — проверим g_stop на вершине цикла
      slog("[server] poll: %s", std::strerror(errno));
      break;
    }
    if (n > 0) {
      if (fds[0].revents & POLLIN) on_accept();
      if (fds[1].revents & POLLIN) on_udp_readable();
      for (size_t i = 2; i < fds.size(); ++i) {
        if (fds[i].revents == 0) continue;
        // Соединение могли закрыть при обработке предыдущего fd — ищем заново.
        auto it = by_fd.find(fds[i].fd);
        if (it == by_fd.end()) continue;
        if (fds[i].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))
          on_tcp_readable(*it->second);
      }
    }
    // Тики: догоняем до расписания (не более секунды «долга» за раз).
    uint64_t now = now_ms();
    int guard = 0;
    while (static_cast<double>(now) >= next_tick && guard < maze::cfg::TICK_HZ) {
      on_tick();
      next_tick += kTickMs;
      ++guard;
    }
    if (static_cast<double>(now) >= next_tick)
      next_tick = static_cast<double>(now) + kTickMs;  // отставание — ресинк
  }

  // Выключение: BYE(0) всем, затем закрытие всех fd.
  slog("[server] остановка: BYE всем (%zu соединений)", conns_.size());
  for (const auto& [cid, c] : conns_) {
    maze::MBye b;
    b.reason = 0;  // выключение сервера
    send_msg_to(c.get(), maze::Msg::Bye, b);
    maze::net::close_fd(c->fd);
  }
  conns_.clear();
  rooms_.clear();
  maze::net::close_fd(listen_fd_);
  listen_fd_ = -1;
  maze::net::close_fd(udp_fd_);
  udp_fd_ = -1;
  slog("[server] остановлен");
  return 0;
}

} // namespace srv
