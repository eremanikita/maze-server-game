// Реализация мелкой логики соединения (см. connection.h):
// генерация токена и rate limit INPUT.
#include "connection.h"

#include <random>

#include "maze/version.h"  // maze::cfg::INPUT_RATE_MAX

namespace srv {

uint64_t gen_token() {
  // Два 32-битных куска от random_device — энтропии достаточно для токена,
  // который нужен лишь чтобы связать UDP-адрес с TCP-соединением.
  std::random_device rd;
  return (static_cast<uint64_t>(rd()) << 32) | rd();
}

bool Connection::accept_input(uint64_t now_ms, int dx, int dy) {
  uint64_t sec = now_ms / 1000;             // номер текущего секундного окна
  if (sec != rate_sec) {                    // новое окно — счётчик с нуля
    rate_sec = sec;
    rate_count = 0;
  }
  if (rate_count >= maze::cfg::INPUT_RATE_MAX) return false;  // флуд — молча дроп
  ++rate_count;
  in_dx = static_cast<int8_t>(dx);
  in_dy = static_cast<int8_t>(dy);
  return true;
}

} // namespace srv
