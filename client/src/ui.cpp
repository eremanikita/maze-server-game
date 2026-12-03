#include "ui.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <sys/types.h>

namespace client::ui {

sf::String utf8(const std::string& s) {
  std::basic_string<sf::Uint32> u32;
  sf::Utf8::toUtf32(s.begin(), s.end(), std::back_inserter(u32));
  return sf::String(u32);
}

sf::Text label(const sf::Font& font, const std::string& s, unsigned size,
               const sf::Color& color, float x, float y, sf::Text::Style style) {
  sf::Text t;
  t.setFont(font);
  t.setString(utf8(s));
  t.setCharacterSize(size);
  t.setFillColor(color);
  t.setStyle(style);
  t.setPosition(x, y);
  return t;
}

namespace {

// Дописать кодовую точку в конец UTF-8 строки.
void appendUtf32(std::string& s, sf::Uint32 cp) {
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
  if (e.type == sf::Event::TextEntered) {
    sf::Uint32 cp = e.text.unicode;
    // Управляющие символы обрабатываются на уровне KeyPressed экрана.
    if (cp < 32 || cp == 127) return;
    std::string tmp = text;
    appendUtf32(tmp, cp);
    if (tmp.size() <= maxBytes) text = std::move(tmp);
  } else if (e.type == sf::Event::KeyPressed && e.key.code == sf::Keyboard::BackSpace) {
    eraseLastUtf8(text);
  }
}

void drawStatusBar(sf::RenderTarget& rt, const sf::Font& font,
                   const std::string& text, bool isError,
                   float windowW, float windowH) {
  sf::RectangleShape bg(sf::Vector2f(windowW, 26));
  bg.setPosition(0, windowH - 26);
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
