#pragma once
// ЧИСТАЯ игровая логика раунда: позиции, движение, коллизии, победа.
// Сокетов и протокола здесь нет — только математика по статичной карте стен.
// Собирается в отдельную статическую библиотеку maze_gamecore ради юнит-тестов.
#include <cstdint>
#include <cmath>
#include <vector>

#include "maze/maze.h"

namespace gamecore {

// Игрок раунда. Координаты — в клетках (double): клетка (cx,cy) занимает
// квадрат [cx,cx+1]x[cy,cy+1], центр игрока — центр круга радиуса PLAYER_RADIUS.
// Для протокола (STATE, сантиметрики) позиция переводится через to_cm().
struct PlayerSim {
  uint32_t id = 0;          // id соединения (совпадает с id игрока в протоколе)
  double x = 0.0, y = 0.0;  // центр круга, в клетках
  int dx = 0, dy = 0;       // последний ввод направления, компоненты {-1,0,1}
  uint16_t wins = 0;        // победы в текущей комнате (для ROUND_END/ROOM_UPDATE)
};

// Пересекается ли круг (px,py,r) с клеткой-прямоугольником [cx,cx+1]x[cy,cy+1].
// Используется и в тестах, и внутри resolve_walls.
bool circle_hits_cell(double px, double py, double r, int cx, int cy);

// Пересекаются ли два круга равного радиуса (расталкивание пары игроков).
bool circles_overlap(double ax, double ay, double bx, double by, double r);

// Шаг 1 физики: интеграция позиции по вводу. Диагональ нормируется,
// скорость строго cfg::PLAYER_SPEED (клеток/сек), не быстрее по диагонали.
void integrate(PlayerSim& p, double dt, double speed);

// Шаг 2 физики: равное расталкивание пары игроков (каждого на половину
// перекрытия). При полном совпадении центров разводит по оси X.
void separate_pair(PlayerSim& a, PlayerSim& b, double radius);

// Шаг 3 физики: выталкивание игрока из ближайших стен (2 прохода по клеткам
// окрестности 3x3, чтобы углы и узкие коридоры разрешались корректно).
// Центр, попавший внутрь клетки-стены, вытесняется через ближайшую грань.
void resolve_walls(const maze::Maze& m, PlayerSim& p, double radius);

// Полный тик физики в порядке из PROTOCOL.md §7:
// интеграция -> расталкивание пары -> выталкивание из стен -> проверка победы.
// Возвращает индекс победителя в векторе players или -1 (победителя нет).
int tick(const maze::Maze& m, std::vector<PlayerSim>& players,
         double dt, double speed, double radius, double win_radius);

// Победа: расстояние от центра игрока до центра клетки выхода < win_radius.
bool at_exit(const PlayerSim& p, maze::Cell exit_cell, double win_radius);

// Перевод клеточных координат в сантиметрики протокола (1 клетка = 100).
inline int16_t to_cm(double cells) {
  return static_cast<int16_t>(std::lround(cells * 100.0));
}

} // namespace gamecore
