#pragma once
// Лабиринт: битовая карта стен, генератор, BFS.
#include <cstdint>
#include <vector>

#include "maze/util.h"
#include "maze/version.h"

namespace maze {

struct Cell {
  int x = 0, y = 0;
  bool operator==(const Cell& o) const { return x == o.x && y == o.y; }
  bool operator!=(const Cell& o) const { return !(*this == o); }
};

// Лабиринт на сетке w×h. Битовая карта: 1 = стена, idx = y*w + x,
// байт idx/8, бит idx%8 (младший бит первым). Вне поля — всегда стена.
class Maze {
 public:
  int w = 0, h = 0;
  std::vector<uint8_t> bits;    // ceil(w*h/8) байт
  Cell startA, startB, exit_;   // служебные точки (генератор/сервер)

  Maze() = default;
  explicit Maze(int w_, int h_);            // все клетки — стены

  bool in_bounds(int x, int y) const;
  bool wall(int x, int y) const;
  void set_wall(int x, int y, bool on);

  // Восстановление из байтов протокола (ROUND_START).
  static Maze from_bits(int w_, int h_, const std::vector<uint8_t>& bits_);

  // Детерминированная генерация: рекурсивный бэктрекер по сиду
  // + удаление ~10% стен («плетение»). Гарантирует: старты (1,1),(3,1),
  // выход (w-2,h-2) — пол, выход достижим из обоих стартов.
  static Maze generate(uint32_t seed, int w_ = cfg::MAZE_W, int h_ = cfg::MAZE_H);

  // BFS: достижима ли клетка (обе — не стены).
  bool reachable(Cell from, Cell to) const;
  // BFS: кратчайший путь (включая from и to); пуст — пути нет.
  std::vector<Cell> path(Cell from, Cell to) const;

  // Инварианты для тестов: старты и выход в поле и не стены, связность.
  bool validate() const;
};

} // namespace maze
