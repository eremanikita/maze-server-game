// Юнит-тест логики соединения (без сети): rate limit INPUT и хранение
// последнего направления. Запуск: ./build/server/maze_room_tests или ctest.
#include <cassert>
#include <cstdio>

#include "connection.h"
#include "maze/version.h"

namespace {

int g_checks = 0;

#define CHECK(cond)                                                     \
  do {                                                                  \
    ++g_checks;                                                         \
    if (!(cond)) {                                                      \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      std::exit(1);                                                     \
    }                                                                   \
  } while (0)

} // namespace

int main() {
  srv::Connection c;
  // Окно 1: первые INPUT_RATE_MAX пакетов принимаются.
  for (int i = 0; i < maze::cfg::INPUT_RATE_MAX; ++i)
    CHECK(c.accept_input(1000, 1, 0));
  CHECK(c.in_dx == 1 && c.in_dy == 0);  // сохранено последнее направление
  // Сверх лимита в том же окне — молча дропается (направление не меняется).
  CHECK(!c.accept_input(1999, 0, 1));
  CHECK(c.in_dx == 1 && c.in_dy == 0);
  // Новое секундное окно — счётчик с нуля, направление обновляется.
  CHECK(c.accept_input(2000, 0, -1));
  CHECK(c.in_dx == 0 && c.in_dy == -1);
  // Диагональ и нулевой ввод тоже валидны (применяются только в RACING).
  CHECK(c.accept_input(2050, -1, 1));
  CHECK(c.in_dx == -1 && c.in_dy == 1);
  CHECK(c.accept_input(2060, 0, 0));
  CHECK(c.in_dx == 0 && c.in_dy == 0);
  std::printf("OK: все тесты соединения пройдены (%d проверок)\n", g_checks);
  return 0;
}
