#pragma once
// Базовый интерфейс экрана (машина экранов живёт в App).
#include <SFML/Graphics.hpp>

namespace client {

class Screen {
 public:
  virtual ~Screen() = default;
  virtual void onEnter() {}                       // вход на экран
  virtual void handleEvent(const sf::Event&) = 0; // клавиатура/мышь/окно
  virtual void update(float) {}                   // покадровая логика
  virtual void draw(sf::RenderTarget&) = 0;       // отрисовка
};

} // namespace client
