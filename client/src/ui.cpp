#include "ui.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <sys/types.h>

#include "sfml_compat.h"

namespace client::ui {

sf::String utf8(const std::string& s) { return sfcompat::utf8_to_string(s); }

sf::Text label(const sf::Font& font, const std::string& s, unsigned size,
               const sf::Color& color, float x, float y, sf::Text::Style style) {
  sf::Text t = sfcompat::make_text(font, utf8(s), size);
  t.setFillColor(color);
  t.setStyle(style);
  t.setPosition(sf::Vector2f(x, y));
  return t;
}

namespace {

// Дописать кодовую точку в конец UTF-8 строки.
void appendUtf32(std::string& s, sfcompat::char32 cp) {
  if (cp < 0x80) {
    s.push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    s.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    s.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    s.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    s.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    s.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x110000) {
    s.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    s.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    s.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    s.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

// Удалить последний символ, не разрезав многобайтовую последовательность.
void eraseLastUtf8(std::string& s) {
  if (s.empty()) return;
  size_t i = s.size() - 1;
  while (i > 0 && (static_cast<uint8_t>(s[i]) & 0xC0) == 0x80) --i;
  s.erase(i);
}

// Является ли байт началом UTF-8 символа (не продолжением).
bool isUtf8Start(uint8_t b) { return (b & 0xC0) != 0x80; }

} // namespace

void TextInput::handleEvent(const sf::Event& e) {
  if (sfcompat::is_text_entered(e)) {
    auto cp = sfcompat::text_unicode(e);
    // Управляющие символы обрабатываются на уровне KeyPressed экрана.
    if (cp < 32 || cp == 127) return;
    std::string tmp = text;
    appendUtf32(tmp, cp);
    if (tmp.size() <= maxBytes) text = std::move(tmp);
  } else if (sfcompat::is_key_pressed_event(e) &&
             sfcompat::key_code(e) == sfcompat::key_backspace) {
    eraseLastUtf8(text);
  }
}

void drawStatusBar(sf::RenderTarget& rt, const sf::Font& font,
                   const std::string& text, bool isError,
                   float windowW, float windowH) {
  sf::RectangleShape bg(sf::Vector2f(windowW, 26));
  bg.setPosition(sf::Vector2f(0, windowH - 26));
  bg.setFillColor(sf::Color(12, 13, 18, 235));
  rt.draw(bg);
  sf::Color color = isError ? sf::Color(232, 88, 88) : sf::Color(170, 175, 190);
  rt.draw(label(font, clip(text, 150), 15, color, 8, windowH - 22));
}

std::string formatTime(uint32_t ms) {
  uint32_t hundredths = ms / 10;   // сотые доли секунды
  uint32_t sec = hundredths / 100;
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%u:%02u.%02u", sec / 60, sec % 60, hundredths % 100);
  return buf;
}

std::string clip(const std::string& s, size_t maxBytes) {
  if (s.size() <= maxBytes) return s;
  if (maxBytes <= 1) return "…";
  size_t cut = maxBytes - 1;
  while (cut > 0 && !isUtf8Start(static_cast<uint8_t>(s[cut]))) --cut;
  return s.substr(0, cut) + "…";
}

} // namespace client::ui
