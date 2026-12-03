// Юнит-тесты игрового ядра (plain assert, без фреймворков и без сети):
// генерация лабиринта, коллизии со стенами, расталкивание пары, победа.
// Запуск: ./build/server/maze_server_tests или ctest.
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "game_core.h"
#include "maze/maze.h"
#include "maze/version.h"

using gamecore::PlayerSim;
// Короткий алиас для констант правил (cfg::MAZE_W и т.п.).
namespace cfg = maze::cfg;

namespace {

int g_checks = 0;  // счётчик проверок (для итоговой строки)

#define CHECK(cond)                                                     \
  do {                                                                  \
    ++g_checks;                                                         \
    if (!(cond)) {                                                      \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      std::exit(1);                                                     \
    }                                                                   \
  } while (0)

bool near(double a, double b, double eps = 1e-6) { return std::fabs(a - b) < eps; }

// ---------- 1. Генерация лабиринта ----------

void test_maze_generation() {
  for (uint32_t seed = 1; seed <= 20; ++seed) {
    maze::Maze m = maze::Maze::generate(seed);
    CHECK(m.w == cfg::MAZE_W && m.h == cfg::MAZE_H);
    CHECK(m.validate());  // инварианты: старты/выход в поле и не стены
    CHECK(m.startA == (maze::Cell{1, 1}));
    CHECK(m.startB == (maze::Cell{3, 1}));
    CHECK(m.exit_ == (maze::Cell{cfg::MAZE_W - 2, cfg::MAZE_H - 2}));
    // Связность BFS: выход достижим из обоих стартов.
    CHECK(m.reachable(m.startA, m.exit_));
    CHECK(m.reachable(m.startB, m.exit_));
    // Размер битовой карты — по контракту протокола.
    CHECK(m.bits.size() == static_cast<size_t>((cfg::MAZE_W * cfg::MAZE_H + 7) / 8));
  }
  std::puts("OK: генерация лабиринта (20 сидов: инварианты, связность BFS)");
}

// Ручной лабиринт-коридор: клетки (1..5, 1) — пол, остальное — стены.
maze::Maze corridor_maze() {
  maze::Maze m(7, 3);
  for (int y = 0; y < m.h; ++y)
    for (int x = 0; x < m.w; ++x) m.set_wall(x, y, true);
  for (int x = 1; x <= 5; ++x) m.set_wall(x, 1, false);
  m.exit_ = maze::Cell{5, 1};
  return m;
}

// ---------- 2. Коллизия со стеной ----------

void test_wall_collision() {
  maze::Maze m = corridor_maze();
  PlayerSim p;
  p.id = 1;
  p.x = 2.5; p.y = 1.5;  // центр коридора
  p.dx = -1; p.dy = 0;   // движение влево, в стену x=0
  PlayerSim before = p;
  std::vector<PlayerSim> ps = {p};
  // Несколько тиков: игрок упирается в левую стену.
  for (int i = 0; i < 60; ++i)
    gamecore::tick(m, ps, cfg::TICK_DT, cfg::PLAYER_SPEED, cfg::PLAYER_RADIUS,
                   cfg::WIN_RADIUS);
  p = ps[0];
  // Сдвиг ограничен скоростью (здесь игрок упёрся — сдвиг меньше).
  double moved = std::fabs(p.x - before.x) + std::fabs(p.y - before.y);
  CHECK(moved <= cfg::PLAYER_SPEED * cfg::TICK_DT * 60 + 1e-9);
  // Позиция не внутри стены: круг не пересекает ни одну клетку-стену.
  for (int cy = 0; cy < m.h; ++cy)
    for (int cx = 0; cx < m.w; ++cx)
      if (m.wall(cx, cy))
        CHECK(!gamecore::circle_hits_cell(p.x, p.y, cfg::PLAYER_RADIUS, cx, cy));
  // Упёрся ровно в стену слева: центр не дальше r от грани x=1.
  CHECK(near(p.x, 1.0 + cfg::PLAYER_RADIUS, 1e-6));
  CHECK(near(p.y, 1.5, 1e-6));
  std::puts("OK: коллизия со стеной (игрок не проходит в стену)");
}

// ---------- 3. Расталкивание пары ----------

void test_player_push() {
  maze::Maze m = corridor_maze();
  PlayerSim front, back;
  front.id = 10; back.id = 20;
  front.x = 3.5; front.y = 1.5;  // впереди
  back.x = 2.5; back.y = 1.5;    // сзади
  front.dx = 0; front.dy = 0;    // передний стоит
  back.dx = 1; back.dy = 0;      // задний давит вперёд
  std::vector<PlayerSim> pair = {front, back};
  for (int i = 0; i < 200; ++i) {
    gamecore::tick(m, pair, cfg::TICK_DT, cfg::PLAYER_SPEED,
                   cfg::PLAYER_RADIUS, cfg::WIN_RADIUS);
    front = pair[0];
    back = pair[1];
    // Главный инвариант: задний НЕ обгоняет переднего. В тупике пара
    // «сжимается» до 2r - v*dt (порядок разрешения из PROTOCOL §7:
    // расталкивание -> стены), но не глубже — задний давит, а не пролезает.
    CHECK(back.x < front.x + 1e-9);
    double dist = std::fabs(front.x - back.x);
    CHECK(dist >= 2.0 * cfg::PLAYER_RADIUS - cfg::PLAYER_SPEED * cfg::TICK_DT - 1e-6);
    // Никто не провалился в стены.
    CHECK(!gamecore::circle_hits_cell(back.x, back.y, cfg::PLAYER_RADIUS, 0, 1));
    CHECK(!gamecore::circle_hits_cell(front.x, front.y, cfg::PLAYER_RADIUS, 6, 1));
  }
  // Передний упёрся в правую стену, задний давит на него сзади.
  CHECK(near(front.x, 5.0 + 1.0 - cfg::PLAYER_RADIUS, 1e-6));
  CHECK(near(back.x,
             front.x - (2.0 * cfg::PLAYER_RADIUS - cfg::PLAYER_SPEED * cfg::TICK_DT),
             1e-6));
  std::puts("OK: расталкивание (задний не пролезает сквозь переднего)");
}

// ---------- 4. Победа ----------

void test_win() {
  maze::Maze m = corridor_maze();
  maze::Cell exit_ = m.exit_;
  PlayerSim near_exit, far;
  near_exit.x = exit_.x + 0.5; near_exit.y = exit_.y + 0.5;  // центр клетки выхода
  far.x = 1.5; far.y = 1.5;
  CHECK(gamecore::at_exit(near_exit, exit_, cfg::WIN_RADIUS));
  CHECK(!gamecore::at_exit(far, exit_, cfg::WIN_RADIUS));
  // Полный тик: победа фиксируется.
  PlayerSim mover;
  mover.id = 7;
  mover.x = exit_.x + 0.5 - 0.1;  // у выхода, чуть левее центра
  mover.y = exit_.y + 0.5;
  mover.dx = 1; mover.dy = 0;
  std::vector<PlayerSim> ms = {mover};
  int win = gamecore::tick(m, ms, cfg::TICK_DT, cfg::PLAYER_SPEED,
                           cfg::PLAYER_RADIUS, cfg::WIN_RADIUS);
  CHECK(win == 0);
  std::puts("OK: победа (у выхода засчитана, далёкая — нет)");
}

} // namespace

int main() {
  test_maze_generation();
  test_wall_collision();
  test_player_push();
  test_win();
  std::printf("OK: все тесты игрового ядра пройдены (%d проверок)\n", g_checks);
  return 0;
}
