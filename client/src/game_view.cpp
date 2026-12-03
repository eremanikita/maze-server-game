#include "sfml_compat.h"
#include "game_view.h"

#include <algorithm>
#include <cmath>

#include "maze/version.h"
#include "ui.h"

namespace client {

void GameView::setRound(const maze::MRoundStart& rs,
                        const std::vector<maze::PlayerInfo>& roomPlayers) {
  maze_ = maze::Maze::from_bits(rs.mw, rs.mh, rs.bits);
  hasRound_ = true;
  roundId_ = rs.round;
  lastStateSeq_ = 0;
  // Выход приходит центром клетки в сантиметрах (19.5 клеток = 1950);
  // прямоугольник рисуем на всю клетку: целочисленное деление.
  exitX_ = rs.exitX / 100;
  exitY_ = rs.exitY / 100;

  nickById_.clear();
  for (const auto& p : roomPlayers) nickById_.emplace(p.id, p.nick);

  players_.clear();
  players_.reserve(rs.players.size());
  for (const auto& p : rs.players) {
    VisualPlayer v;
    v.id = p.id;
    auto it = nickById_.find(p.id);
    if (it != nickById_.end()) v.nick = it->second;
    v.color = sf::Color(p.r, p.g, p.b);
    v.curX = v.tgtX = p.x / 100.0f;   // старт: без разгона сглаживания
    v.curY = v.tgtY = p.y / 100.0f;
    players_.push_back(std::move(v));
  }
  layout();
}

void GameView::applyState(const maze::MState& st) {
  lastStateSeq_ = st.seq;
  for (const auto& sp : st.players) {
    VisualPlayer* v = nullptr;
    for (auto& p : players_) {
      if (p.id == sp.id) {
        v = &p;
        break;
      }
    }
    if (v == nullptr) {
      // Игрок не был в ROUND_START: добавим с цветом из палитры по слоту.
      VisualPlayer fresh;
      fresh.id = sp.id;
      auto it = nickById_.find(sp.id);
      if (it != nickById_.end()) fresh.nick = it->second;
      size_t slot = players_.size() < 2 ? players_.size() : 1;
      const auto& col = maze::cfg::PLAYER_PALETTE[slot];
      fresh.color = sf::Color(col.r, col.g, col.b);
      fresh.curX = fresh.tgtX = sp.x / 100.0f;
      fresh.curY = fresh.tgtY = sp.y / 100.0f;
      players_.push_back(std::move(fresh));
      continue;
    }
    v->tgtX = sp.x / 100.0f;
    v->tgtY = sp.y / 100.0f;
    v->moving = sp.moving;
  }
}

void GameView::update(float dt) {
  // Плавное приближение к последнему STATE (постоянная времени ~0.1 с).
  const float k = std::min(1.0f, dt * 10.0f);
  for (auto& p : players_) {
    p.curX += (p.tgtX - p.curX) * k;
    p.curY += (p.tgtY - p.curY) * k;
  }
  pulse_ += dt;
}

void GameView::reset() {
  hasRound_ = false;
  roundId_ = 0;
  lastStateSeq_ = 0;
  players_.clear();
  nickById_.clear();
}

void GameView::layout() {
  if (maze_.w <= 0 || maze_.h <= 0) return;
  // Клетка = размер области / максимум(generation_w, h) — вписываем с запасом.
  cell_ = std::min(sfcompat::rect_width(area_) / maze_.w, sfcompat::rect_height(area_) / maze_.h);
  offX_ = sfcompat::rect_left(area_) + (sfcompat::rect_width(area_) - cell_ * maze_.w) / 2;
  offY_ = sfcompat::rect_top(area_) + (sfcompat::rect_height(area_) - cell_ * maze_.h) / 2;
}

void GameView::draw(sf::RenderTarget& rt, const sf::Font& font) {
  // Фон поля.
  sf::RectangleShape bg(sf::Vector2f(sfcompat::rect_width(area_), sfcompat::rect_height(area_)));
  bg.setPosition(sf::Vector2f(sfcompat::rect_left(area_), sfcompat::rect_top(area_)));
  bg.setFillColor(sf::Color(26, 29, 40));
  bg.setOutlineThickness(1);
  bg.setOutlineColor(sf::Color(70, 76, 100));
  rt.draw(bg);

  if (!hasRound_) {
    auto t = ui::label(font, "Ждём начала раунда…", 20, sf::Color(150, 155, 170),
                       sfcompat::rect_left(area_) + sfcompat::rect_width(area_) / 2 - 110, sfcompat::rect_top(area_) + sfcompat::rect_height(area_) / 2 - 12);
    rt.draw(t);
    return;
  }

  // Пол — едва заметная шахматка (глубина/текстура).
  for (int y = 0; y < maze_.h; ++y) {
    for (int x = 0; x < maze_.w; ++x) {
      if (maze_.wall(x, y)) continue;
      sf::RectangleShape floorCell(sf::Vector2f(cell_, cell_));
      floorCell.setPosition(sf::Vector2f(offX_ + x * cell_, offY_ + y * cell_));
      floorCell.setFillColor((x + y) % 2 == 0 ? sf::Color(34, 37, 49)
                                               : sf::Color(31, 34, 45));
      rt.draw(floorCell);
    }
  }

  // Стены — клетки-прямоугольники с тёмной окантовкой (объём).
  sf::RectangleShape wall(sf::Vector2f(cell_ + 0.5f, cell_ + 0.5f));   // шов в 1px
  wall.setFillColor(sf::Color(88, 94, 122));
  wall.setOutlineThickness(1);
  wall.setOutlineColor(sf::Color(52, 56, 78));
  for (int y = 0; y < maze_.h; ++y) {
    for (int x = 0; x < maze_.w; ++x) {
      if (maze_.wall(x, y)) {
        wall.setPosition(sf::Vector2f(offX_ + x * cell_, offY_ + y * cell_));
        rt.draw(wall);
      }
    }
  }

  // Выход — пульсирующая яркость.
  float k = 0.5f + 0.5f * std::sin(pulse_ * 3.0f);
  sf::RectangleShape exitRect(sf::Vector2f(cell_, cell_));
  exitRect.setPosition(sf::Vector2f(offX_ + exitX_ * cell_, offY_ + exitY_ * cell_));
  exitRect.setFillColor(sf::Color(46, 170, 90, static_cast<uint8_t>(90 + 120 * k)));
  exitRect.setOutlineThickness(2);
  exitRect.setOutlineColor(sf::Color(70, 220, 120));
  rt.draw(exitRect);

  // Игроки — круги радиусом 0.35 клетки с подписью ника.
  for (const auto& p : players_) {
    float r = std::max(2.0f, 0.35f * cell_);
    sf::CircleShape circle(r);
    circle.setOrigin(sf::Vector2f(r, r));
    circle.setPosition(sf::Vector2f(offX_ + p.curX * cell_, offY_ + p.curY * cell_));
    circle.setFillColor(p.color);
    circle.setOutlineThickness(2);
    circle.setOutlineColor(sf::Color(0, 0, 0, 130));
    rt.draw(circle);

    if (!p.nick.empty()) {
      auto t = ui::label(font, p.nick, 13, sf::Color(230, 232, 240), 0, 0);
      sf::FloatRect b = t.getLocalBounds();
      t.setOrigin(sf::Vector2f(sfcompat::rect_left(b) + sfcompat::rect_width(b) / 2, 0));
      t.setPosition(sf::Vector2f(offX_ + p.curX * cell_, offY_ + p.curY * cell_ - r - 18));
      rt.draw(t);
    }
  }
}

} // namespace client
