#pragma once
// Ядро бота: управляющий TCP-канал + игровой UDP-канал, BFS-навигация
// по карте из ROUND_START, обход блокирующего соперника, структурированный лог.
#include <chrono>
#include <functional>
#include <string>
#include <vector>

#include "cli.hpp"
#include "maze/maze.h"
#include "maze/net.h"
#include "maze/protocol.h"

namespace bot {

class Bot {
 public:
  explicit Bot(const Options& opts);

  // Полный цикл: подключение → комната → раунды → выход. Код возврата:
  // 0 — сыграно opt_.rounds раундов (или таймаут после сыгранных раундов),
  // 1 — ошибка либо таймаут/обрыв без единого раунда.
  int run();

 private:
  using Clock = std::chrono::steady_clock;
  using Time = Clock::time_point;

  // ---------- стадии запуска ----------
  bool connect_and_hello();   // TCP + HELLO → WELCOME
  bool enter_room();          // CREATE_ROOM/JOIN_ROOM → ROOM_JOINED + UDP-сокет
  void main_loop();           // цикл приёма/отправки до завершения
  void finish();              // финальный BYE и код возврата

  // ---------- приём ----------
  void poll_once(int wait_ms);
  void drain_tcp();
  void drain_udp();
  void handle_frame(const maze::Frame& f);

  // обработчики сообщений сервера
  void on_welcome(const maze::MWelcome& m);
  void on_error(const maze::MError& m);
  void on_room_joined(const maze::MRoomJoined& m);
  void on_room_left(const maze::MRoomLeft& m);
  void on_room_update(const maze::MRoomUpdate& m);
  void on_round_start(const maze::MRoundStart& m);
  void on_round_end(const maze::MRoundEnd& m);
  void on_state(const maze::MState& m);

  // ---------- навигация и ввод ----------
  void replan();              // раз в 500 мс: путь с соперником-стеной
  void send_input_tick();     // 30 Гц: направление к центру следующей клетки
  void send_udp_bind();
  maze::Cell own_cell() const;

  // ---------- служебное ----------
  bool pump_until(const std::function<bool()>& pred, int timeout_ms);
  void periodic();            // периодические действия основного цикла
  bool send_frame(maze::Msg type, const maze::Buffer& payload);
  void logf(const char* fmt, ...);
  static int64_t ms_since(Time t);
  static Time now() { return Clock::now(); }

  // ---------- параметры и сокеты ----------
  const Options opt_;
  int tcp_fd_ = -1;
  int udp_fd_ = -1;
  maze::FrameAccumulator acc_;

  // ---------- состояние подключения ----------
  uint64_t token_ = 0;        // из WELCOME, для UDP_BIND
  uint32_t conn_id_ = 0;      // из WELCOME
  uint32_t self_id_ = 0;      // ваш_id из ROOM_JOINED (у зрителя 0)
  uint32_t room_id_ = 0;
  bool got_welcome_ = false;
  bool in_room_ = false;

  // Состав комнаты: слот (порядок в списках) → id игрока.
  std::vector<uint32_t> slot_ids_;

  // Снимок лобби из последнего LOBBY_SYNC (для авто-подбора комнаты).
  std::vector<maze::RoomInfo> lobby_rooms_;
  bool lobby_synced_ = false;

  // ---------- состояние раунда ----------
  bool in_round_ = false;
  uint32_t current_round_ = 0;
  uint8_t phase_ = 0;         // 0 отсчёт, 1 гонка, 2 финиш
  maze::Maze maze_;
  maze::Cell exit_cell_{0, 0};
  std::vector<maze::Cell> path_;   // текущий BFS-путь до выхода
  int own_x_ = -1, own_y_ = -1;    // сантиметки из последнего STATE
  int opp_x_ = -1, opp_y_ = -1;    // позиция соперника (сантиметки)
  bool opp_seen_ = false;
  int stand_replans_ = 0;          // подряд репланов без пути (анти-тупик)
  int rounds_played_ = 0;

  // ---------- тайминги ----------
  Time start_;
  Time last_input_;
  Time last_replan_;
  Time last_state_log_;
  Time last_bind_;
  Time round_end_at_;         // момент последнего ROUND_END (пауза перед выходом)
  Time leave_at_;             // момент отправки LEAVE_ROOM
  bool leave_sent_ = false;
  bool first_state_ = false;  // пришёл хоть один STATE (UDP_BIND дошёл)
  int bind_attempts_ = 0;     // попыток UDP_BIND с последнего ROUND_START

  // ---------- завершение ----------
  bool finish_requested_ = false;  // сыграно --rounds, выходим
  bool got_room_left_ = false;
  bool timed_out_ = false;
  bool bye_received_ = false;      // сервер прислал BYE (выключение)
  bool printed_bye_ = false;
  int exit_code_ = 1;
  std::string fatal_;              // фатальная ошибка (обрыв, протокол)
};

} // namespace bot
