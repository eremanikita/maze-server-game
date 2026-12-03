#pragma once
// Небольшие помощники интерфейса: UTF-8 → SFML, надписи, поле ввода,
// строка статуса. Здесь только примитивы, без игровой логики.
#include <SFML/Graphics.hpp>
#include <string>

namespace client::ui {

// Перевод UTF-8 строки в sf::String (SFML внутри ждёт UTF-32).
sf::String utf8(const std::string& s);

// Надпись с заданными шрифтом/размером/цветом/позицией.
sf::Text label(const sf::Font& font, const std::string& s, unsigned size,
               const sf::Color& color, float x, float y,
               sf::Text::Style style = sf::Text::Regular);

// Однострочный редактор текста: TextEntered/Backspace, лимит байтов.
struct TextInput {
  std::string text;      // UTF-8
  bool active = false;   // активен ли ввод
  size_t maxBytes = 64;  // лимит длины в байтах

  void handleEvent(const sf::Event& e);
};

// Строка статуса внизу окна (ошибки — красным).
void drawStatusBar(sf::RenderTarget& rt, const sf::Font& font,
                   const std::string& text, bool isError,
                   float windowW, float windowH);

// Формат времени раунда: миллисекунды → «M:СС.дд».
std::string formatTime(uint32_t ms);

// Обрезка длинного текста по границе UTF-8 с многоточием.
std::string clip(const std::string& s, size_t maxBytes);

} // namespace client::ui
