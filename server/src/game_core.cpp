// Реализация чистой игровой логики (без сокетов). Подробности — в game_core.h.
#include "game_core.h"

#include <algorithm>

#include "maze/version.h"  // cfg::PLAYER_SPEED и прочие константы

namespace gamecore {

namespace {

// Ограничение числа входных знаков после запятой не нужно: все величины
// в клетках; эпсилоны защищают от нулевых делений и дрейфа сравнений.
inline constexpr double kEps = 1e-9;

} // namespace

bool circle_hits_cell(double px, double py, double r, int cx, int cy) {
  // Ближайшая к центру круга точка прямоугольника клетки.
  double nx = std::min(std::max(px, static_cast<double>(cx)), cx + 1.0);
  double ny = std::min(std::max(py, static_cast<double>(cy)), cy + 1.0);
  double dx = px - nx, dy = py - ny;
  return dx * dx + dy * dy < r * r - kEps;
}

bool circles_overlap(double ax, double ay, double bx, double by, double r) {
  double dx = bx - ax, dy = by - ay;
  double d2 = dx * dx + dy * dy;
  double lim = 2.0 * r;              // сумма радиусов двух равных кругов
  return d2 < lim * lim - kEps;
}

void integrate(PlayerSim& p, double dt, double speed) {
  if (p.dx == 0 && p.dy == 0) return;  // ввода нет — стоим
  double len = std::hypot(static_cast<double>(p.dx), static_cast<double>(p.dy));
  if (len < kEps) return;              // защита от вырождения
  // Нормировка диагонали: |(±1,±1)| -> 1, скорость не растёт на диагонали.
  double step = speed * dt / len;
  p.x += p.dx * step;
  p.y += p.dy * step;
}

void separate_pair(PlayerSim& a, PlayerSim& b, double radius) {
  double dx = b.x - a.x, dy = b.y - a.y;
  double dist = std::hypot(dx, dy);
  double min_dist = 2.0 * radius;
  if (dist >= min_dist - kEps) return;   // не пересекаются
  if (dist < kEps) {                     // центры совпали: разводим по X
    dx = 1.0; dy = 0.0; dist = 1.0;
  }
  // Расталкивание равное: каждому ровно половина перекрытия.
  double push = (min_dist - dist) * 0.5;
  double ux = dx / dist, uy = dy / dist;
  a.x -= ux * push; a.y -= uy * push;
  b.x += ux * push; b.y += uy * push;
}

void resolve_walls(const maze::Maze& m, PlayerSim& p, double radius) {
  // Два прохода: после выталкивания из одной стены игрок может оказаться
  // в другой (углы, коридоры шириной в клетку) — второй проход стабилизирует.
  for (int pass = 0; pass < 2; ++pass) {
    int x0 = static_cast<int>(std::floor(p.x - radius)) - 1;
    int x1 = static_cast<int>(std::floor(p.x + radius)) + 1;
    int y0 = static_cast<int>(std::floor(p.y - radius)) - 1;
    int y1 = static_cast<int>(std::floor(p.y + radius)) + 1;
    for (int cy = y0; cy <= y1; ++cy) {
      for (int cx = x0; cx <= x1; ++cx) {
        if (!m.wall(cx, cy)) continue;   // вне поля wall() == true — граница тоже
        // Ближайшая точка клетки к центру круга.
        double nx = std::min(std::max(p.x, static_cast<double>(cx)), cx + 1.0);
        double ny = std::min(std::max(p.y, static_cast<double>(cy)), cy + 1.0);
        double dx = p.x - nx, dy = p.y - ny;
        double d2 = dx * dx + dy * dy;
        if (d2 > radius * radius - kEps) continue;
        if (d2 > kEps) {
          // Обычный случай: вытолкнуть вдоль направления от точки контакта.
          double d = std::sqrt(d2);
          double push = radius - d;
          p.x += dx / d * push;
          p.y += dy / d * push;
        } else {
          // Центр внутри клетки-стены: выход через ближайшую грань.
          double left = p.x - cx, right = cx + 1.0 - p.x;
          double top = p.y - cy, bottom = cy + 1.0 - p.y;
          double mn = std::min(std::min(left, right), std::min(top, bottom));
          if (mn == left)        p.x = cx - radius;
          else if (mn == right)  p.x = cx + 1.0 + radius;
          else if (mn == top)    p.y = cy - radius;
          else                   p.y = cy + 1.0 + radius;
        }
      }
    }
  }
}

bool at_exit(const PlayerSim& p, maze::Cell exit_cell, double win_radius) {
  double ex = exit_cell.x + 0.5, ey = exit_cell.y + 0.5;
  double dx = p.x - ex, dy = p.y - ey;
  return dx * dx + dy * dy < win_radius * win_radius - kEps;
}

int tick(const maze::Maze& m, std::vector<PlayerSim>& players,
         double dt, double speed, double radius, double win_radius) {
  // 1. Интеграция по последнему вводу каждого игрока.
  for (auto& p : players) integrate(p, dt, speed);
  // 2. Расталкивание пар игроков (в комнате их максимум два).
  for (size_t i = 0; i + 1 < players.size(); ++i)
    for (size_t j = i + 1; j < players.size(); ++j)
      separate_pair(players[i], players[j], radius);
  // 3. Выталкивание из стен.
  for (auto& p : players) resolve_walls(m, p, radius);
  // 4. Победа: первый игрок, чей центр оказался у центра клетки выхода.
  for (size_t i = 0; i < players.size(); ++i)
    if (at_exit(players[i], m.exit_, win_radius)) return static_cast<int>(i);
  return -1;
}

} // namespace gamecore
