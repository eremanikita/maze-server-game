// Лабиринт: битовая карта стен, детерминированная генерация, BFS.
#include "maze/maze.h"

#include <algorithm>
#include <queue>

#include "maze/version.h"

namespace maze {

namespace {

// Детерминированный ГПСЧ (xorshift32) — не зависит от реализации stdlib.
struct Rng {
  uint32_t s;
  explicit Rng(uint32_t seed) : s(seed ? seed : 0x9E3779B9u) {}
  uint32_t next() {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
  }
  uint32_t below(uint32_t n) { return n ? next() % n : 0; }
};

} // namespace

Maze::Maze(int w_, int h_) : w(w_), h(h_) {
  bits.assign(static_cast<size_t>(w * h + 7) / 8, 0xFF);   // всё — стены
  startA = {1, 1};
  startB = {3, 1};
  exit_ = {w - 2, h - 2};
}

bool Maze::in_bounds(int x, int y) const {
  return x >= 0 && y >= 0 && x < w && y < h;
}

bool Maze::wall(int x, int y) const {
  if (!in_bounds(x, y)) return true;   // вне поля — всегда стена
  size_t idx = static_cast<size_t>(y) * w + x;
  return (bits[idx / 8] >> (idx % 8)) & 1;
}

void Maze::set_wall(int x, int y, bool on) {
  if (!in_bounds(x, y)) return;
  size_t idx = static_cast<size_t>(y) * w + x;
  uint8_t mask = static_cast<uint8_t>(1u << (idx % 8));
  if (on) bits[idx / 8] |= mask;
  else bits[idx / 8] &= static_cast<uint8_t>(~mask);
}

Maze Maze::from_bits(int w_, int h_, const std::vector<uint8_t>& bits_) {
  Maze m(w_, h_);
  const size_t need = static_cast<size_t>(w_ * h_ + 7) / 8;
  m.bits = bits_;
  if (m.bits.size() != need) m.bits.resize(need, 0xFF);   // защита от мусора
  return m;
}

Maze Maze::generate(uint32_t seed, int w_, int h_) {
  Maze m(w_, h_);
  Rng rng(seed);

  // 1) Рекурсивный бэктрекер: «комнаты» на нечётных координатах,
  //    проходы вырезаются DFS со случайным порядком направлений.
  m.set_wall(1, 1, false);
  std::vector<Cell> stack;
  stack.push_back({1, 1});
  const int dx[4] = {2, -2, 0, 0};
  const int dy[4] = {0, 0, 2, -2};
  while (!stack.empty()) {
    Cell c = stack.back();
    int order[4] = {0, 1, 2, 3};
    for (int i = 3; i > 0; --i) {
      int j = static_cast<int>(rng.below(static_cast<uint32_t>(i + 1)));
      std::swap(order[i], order[j]);
    }
    bool carved = false;
    for (int k = 0; k < 4 && !carved; ++k) {
      int d = order[k];
      int nx = c.x + dx[d], ny = c.y + dy[d];
      if (nx < 1 || ny < 1 || nx > w_ - 2 || ny > h_ - 2) continue;  // рамка
      if (!m.wall(nx, ny)) continue;                                // уже вырезана
      m.set_wall((c.x + nx) / 2, (c.y + ny) / 2, false);            // проход
      m.set_wall(nx, ny, false);
      stack.push_back({nx, ny});
      carved = true;
    }
    if (!carved) stack.pop_back();
  }

  // 2) «Плетение»: удаляем ~cfg::MAZE_BRAID внутренних стен между двумя
  //    полами — у путей появляются обходы, блокировка коридора не тупик.
  const uint32_t braid_per_mille = static_cast<uint32_t>(cfg::MAZE_BRAID * 1000);
  for (int y = 1; y < h_ - 1; ++y) {
    for (int x = 1; x < w_ - 1; ++x) {
      if (!m.wall(x, y)) continue;
      bool hpair = !m.wall(x - 1, y) && !m.wall(x + 1, y);
      bool vpair = !m.wall(x, y - 1) && !m.wall(x, y + 1);
      if ((hpair || vpair) && rng.next() % 1000 < braid_per_mille)
        m.set_wall(x, y, false);
    }
  }

  // 3) Стартовый «карман» и клетка выхода гарантированно пол.
  m.set_wall(1, 1, false);
  m.set_wall(2, 1, false);
  m.set_wall(3, 1, false);
  m.set_wall(w_ - 2, h_ - 2, false);
  m.startA = {1, 1};
  m.startB = {3, 1};
  m.exit_ = {w_ - 2, h_ - 2};
  return m;
}

namespace {

// Общий BFS: возвращает достижимость, при out_path != nullptr — путь.
bool bfs_impl(const Maze& m, Cell from, Cell to, std::vector<Cell>* out_path) {
  if (m.wall(from.x, from.y) || m.wall(to.x, to.y)) return false;
  const size_t n = static_cast<size_t>(m.w) * m.h;
  std::vector<int32_t> prev(n, -1);
  std::vector<uint8_t> seen(n, 0);
  std::queue<Cell> q;
  const int start_idx = from.y * m.w + from.x;
  const int goal_idx = to.y * m.w + to.x;
  q.push(from);
  seen[start_idx] = 1;
  if (start_idx == goal_idx) {
    if (out_path) out_path->assign(1, from);
    return true;
  }
  bool found = false;
  const int dx[4] = {1, -1, 0, 0};
  const int dy[4] = {0, 0, 1, -1};
  while (!q.empty() && !found) {
    Cell c = q.front();
    q.pop();
    for (int k = 0; k < 4; ++k) {
      int nx = c.x + dx[k], ny = c.y + dy[k];
      if (m.wall(nx, ny)) continue;
      int idx = ny * m.w + nx;
      if (seen[idx]) continue;
      seen[idx] = 1;
      prev[idx] = c.y * m.w + c.x;
      if (idx == goal_idx) {
        found = true;
        break;
      }
      q.push({nx, ny});
    }
  }
  if (!found) return false;
  if (out_path) {
    std::vector<Cell> path;
    int cur = goal_idx;
    while (cur != -1) {
      path.push_back({cur % m.w, cur / m.w});
      if (cur == start_idx) break;
      cur = prev[cur];
    }
    std::reverse(path.begin(), path.end());
    *out_path = std::move(path);
  }
  return true;
}

} // namespace

bool Maze::reachable(Cell from, Cell to) const { return bfs_impl(*this, from, to, nullptr); }

std::vector<Cell> Maze::path(Cell from, Cell to) const {
  std::vector<Cell> p;
  bfs_impl(*this, from, to, &p);
  return p;
}

bool Maze::validate() const {
  if (w < 5 || h < 5) return false;
  if (bits.size() != static_cast<size_t>(w * h + 7) / 8) return false;
  // Внешняя рамка — сплошные стены.
  for (int x = 0; x < w; ++x)
    if (!wall(x, 0) || !wall(x, h - 1)) return false;
  for (int y = 0; y < h; ++y)
    if (!wall(0, y) || !wall(w - 1, y)) return false;
  if (wall(startA.x, startA.y) || wall(startB.x, startB.y)) return false;
  if (wall(exit_.x, exit_.y)) return false;
  if (!reachable(startA, exit_)) return false;
  if (!reachable(startB, exit_)) return false;
  if (!reachable(startA, startB)) return false;
  return true;
}

} // namespace maze
