#pragma once
// Состояние одного клиентского соединения: TCP-fd, накопитель кадров,
// ник/авторизация, комната, привязанный UDP endpoint, последний ввод и
// rate limit INPUT. Владелец — GameServer; Room хранит указатели на связи.
#include <cstdint>
#include <string>

#include "maze/protocol.h"  // FrameAccumulator

namespace srv {

struct Connection {
  int fd = -1;                  // TCP-сокет (участвует в poll)
  maze::FrameAccumulator acc;   // накопитель TCP-потока (кадрирование)
  uint32_t id = 0;              // id соединения = id игрока в протоколе
  uint64_t token = 0;           // токен для UDP_BIND (из WELCOME)

  bool hello_done = false;      // успешный HELLO (ник установлен)
  std::string nick;             // текущий ник (пустой до HELLO)
  bool authed = false;          // REGISTER/LOGIN выполнены

  int room_id = -1;             // -1 = в лобби
  bool spectator = false;       // роль в комнате: false = игрок

  // Привязка UDP-канала (после UDP_BIND с валидным токеном).
  bool udp_bound = false;
  std::string udp_host;
  uint16_t udp_port = 0;

  // Последнее направление ввода (компоненты {-1,0,1}); применяется
  // к движению только в фазе RACING (см. Room::tick).
  int8_t in_dx = 0, in_dy = 0;

  // Rate limit INPUT: не более cfg::INPUT_RATE_MAX пакетов в секунду.
  // Окно фиксированное по номеру секунды (now_ms/1000) — просто и предсказуемо.
  uint64_t rate_sec = 0;
  uint32_t rate_count = 0;

  // Обновить ввод с учётом лимита. false — пакет сверх лимита (дроп молча).
  bool accept_input(uint64_t now_ms, int dx, int dy);
};

// Новый токен UDP_BIND — 64 случайных бита (std::random_device).
uint64_t gen_token();

} // namespace srv
