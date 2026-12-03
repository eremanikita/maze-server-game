#pragma once
// Отрисовка мира: стены — прямоугольники, игроки — круги с никами,
// выход — пульсирующий прямоугольник. Позиции сглаживаются к последнему
// STATE: pos += (target - pos) * min(1, dt*10).
#include <SFML/Graphics.hpp>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "maze/maze.h"
#include "maze/protocol.h"

namespace client {

class GameView {
 public:
  // Новый раунд: карта и старты из ROUND_START, ники — из состава комнаты.
  void setRound(const maze::MRoundStart& rs, const std::vector<maze::PlayerInfo>& roomPlayers);
  // Снимок STATE: обновить целевые позиции (сантиметры → клетки).
  void applyState(const maze::MState& st);
  // Экспоненциальное сглаживание позиций + пульс выхода.
  void update(float dt);
  void draw(sf::RenderTarget& rt, const sf::Font& font);
  void reset();   // раунда нет — «ждём начала»

  void setArea(const sf::FloatRect& area) { area_ = area; }
  bool hasRound() const { return hasRound_; }
  uint32_t roundId() const { return roundId_; }
  uint32_t lastStateSeq() const { return lastStateSeq_; }

 private:
  struct VisualPlayer {
    uint32_t id = 0;
    std::string nick;              // подпись над кругом
    sf::Color color;
    float curX = 0, curY = 0;      // текущая сглаженная позиция, клетки
    float tgtX = 0, tgtY = 0;      // цель из STATE, клетки
    uint8_t moving = 0;
  };

  void layout();                   // масштаб клетки и отступы по области

  maze::Maze maze_;
  bool hasRound_ = false;
  uint32_t roundId_ = 0;
  uint32_t lastStateSeq_ = 0;
  int exitX_ = 0, exitY_ = 0;      // клетка выхода (целая, из сантиметров)
  std::vector<VisualPlayer> players_;
  std::unordered_map<uint32_t, std::string> nickById_;   // из состава комнаты
  sf::FloatRect area_{sf::Vector2f(8, 8), sf::Vector2f(684, 598)};
  float cell_ = 20;                // пикселей на клетку
  float offX_ = 0, offY_ = 0;      // отступ поля (центрирование)
  float pulse_ = 0;                // фаза пульсации выхода
};

} // namespace client
