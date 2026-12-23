#pragma once
// Однопоточный авторитарный сервер: единый event loop.
// В наборе ожидания: слушающий TCP-сокет, все клиентские TCP-fd, один
// UDP-сокет. Ожидание — maze::net::wait_events (poll на POSIX, select на
// Windows), таймаут — до ближайшего тика 30 Гц (steady_clock).
// Никаких блокировок: один поток, все состояния меняются только здесь.
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "maze/net.h"   // net::PollEntry, net::accept_conn (переносимость)

#include "achievements.h"
#include "auth.h"
#include "connection.h"
#include "room.h"
#include "scores.h"

namespace srv {

// Параметры запуска (CLI, см. main.cpp).
struct Options {
  uint16_t tcp_port = 0;         // cfg::DEFAULT_TCP_PORT
  uint16_t udp_port = 0;         // cfg::DEFAULT_UDP_PORT
  std::string data_dir;          // "./data"
  std::string name;              // имя сервера в WELCOME
  std::string motd;              // сообщение дня в WELCOME
};

class GameServer {
 public:
  explicit GameServer(const Options& opt);

  // Главный цикл; возврат — код завершения процесса.
  int run();

 private:
  // ---------- время ----------
  // Мс от старта сервера по steady_clock (монотонные, не системные).
  uint64_t now_ms() const;

  // ---------- поиск ----------
  Connection* find_by_token(uint64_t token) const;
  // Соединение по UDP-адресу (источник INPUT ищется по привязке).
  Connection* find_by_udp_addr(const std::string& host, uint16_t port) const;
  bool nick_taken(const std::string& nick, const Connection* except) const;
  Room* find_room(uint32_t id);
  uint64_t allocate_token() const;

  // ---------- event loop ----------
  // Перестройка poll-набора (порядок: listen, UDP, все TCP клиентов).
  void rebuild_poll(std::vector<maze::net::PollEntry>& fds,
                    std::map<int, Connection*>& by_fd);
  void on_accept();                   // новое TCP-соединение
  void on_tcp_readable(Connection& c);// чтение + кадрирование + роутинг
  void on_udp_readable();             // UDP_BIND / INPUT
  void on_tick();                     // тик 30 Гц по всем комнатам

  // Дисконнект: LEAVE-логика комнаты + close(fd). Идемпотентен.
  void drop_connection(Connection* c);
  // Обработка событий, возвращённых комнатой (мёртвые связи, финиш, лобби,
  // удаление пустой комнаты). Может рекурсивно удалять комнаты/соединения.
  void handle_room_events(uint32_t room_id, RoomEvent ev);

  // ---------- роутинг сообщений ----------
  void handle_frame(Connection& c, const maze::Frame& f);
  void handle_hello(Connection& c, const maze::MHello& m);
  void handle_register(Connection& c, const maze::MRegister& m);
  void handle_login(Connection& c, const maze::MLogin& m);
  void handle_create_room(Connection& c, const maze::MCreateRoom& m);
  void handle_join_room(Connection& c, const maze::MJoinRoom& m);
  void handle_leave_room(Connection& c);
  void handle_chat_send(Connection& c, const maze::MChatSend& m);

  // ---------- рассылки ----------
  void send_error(Connection& c, maze::Err code, const std::string& text);
  // LOBBY_SYNC всем соединениям с принятым HELLO.
  void broadcast_lobby();
  // Финиш раунда: счёт, ачивки, лог. Данные уже скопированы (без указателей).
  void on_round_finished(const std::string& room_name, uint32_t race_ms,
                         bool hat_trick, const std::string& winner_nick,
                         const std::vector<std::pair<uint32_t, std::string>>& players,
                         bool by_exit);
  // Выдача ачивок нику: сохранение + отправка ACHIEVEMENT его соединениям.
  void grant_achievements(const std::string& nick, const std::set<std::string>& ids);

  Options opt_;
  int listen_fd_ = -1;
  int udp_fd_ = -1;
  std::chrono::steady_clock::time_point start_;  // эпоха now_ms()

  std::map<uint32_t, std::unique_ptr<Connection>> conns_;  // ключ = connId
  std::map<uint32_t, std::unique_ptr<Room>> rooms_;        // ключ = id комнаты
  uint32_t next_conn_id_ = 1;
  uint32_t next_room_id_ = 1;

  AuthDb auth_;               // users.db
  ScoresDb scores_;           // top_scores.txt
  AchievementsDb achievs_;    // achievements.txt
  // Завершённые раунды по никам (для «Марафонца»); живёт в памяти запуска.
  std::map<std::string, uint32_t> rounds_done_;
};

} // namespace srv
