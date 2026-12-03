#include "ui.h"

#include <algorithm>
#include <cmath>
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

sf::Text labelCentered(sf::RenderTarget&, const sf::Font& font,
                       const std::string& s, unsigned size, const sf::Color& color,
                       float x0, float w, float y, sf::Text::Style style) {
  sf::Text t = label(font, s, size, color, x0, y, style);
  const sf::FloatRect b = t.getLocalBounds();
  const float textW = sfcompat::rect_width(b);
  t.setPosition(sf::Vector2f(x0 + (w - textW) / 2 - sfcompat::rect_left(b), y));
  return t;
}

void drawPanel(sf::RenderTarget& rt, const sf::Font& font, float x, float y,
               float w, float h, const std::string& title) {
  drawRoundRect(rt, x, y, w, h, 10, kPanelBg, kPanelBorder, 1);
  if (!title.empty()) {
    rt.draw(label(font, title, 16, kText, x + 12, y + 10, sf::Text::Bold));
    // Акцентная черта под заголовком.
    drawRoundRect(rt, x + 12, y + 34, 34, 3, 1.5f, kAccent);
  }
}

namespace {

// Контур скруглённого прямоугольника по часовой стрелке: четыре дуги,
// стыкующиеся прямыми участками (концы дуг = концы участков).
std::vector<sf::Vector2f> roundOutline(float x, float y, float w, float h, float r) {
  std::vector<sf::Vector2f> pts;
  pts.reserve(28);
  const float kPi = 3.14159265f;
  const float cx1 = x + r, cx2 = x + w - r;   // центры дуг по X
  const float cy1 = y + r, cy2 = y + h - r;   // центры дуг по Y
  const int K = 6;                            // сегментов на четверть дуги
  auto arc = [&](float acx, float acy, float a0, float a1) {
    for (int i = 0; i <= K; ++i) {
      const float a = a0 + (a1 - a0) * i / K;
      pts.push_back({acx + r * std::cos(a), acy + r * std::sin(a)});
    }
  };
  arc(cx2, cy1, -kPi / 2, 0);         // верхний правый угол
  arc(cx2, cy2, 0, kPi / 2);          // нижний правый
  arc(cx1, cy2, kPi / 2, kPi);        // нижний левый
  arc(cx1, cy1, kPi, 3 * kPi / 2);    // верхний левый — замыкает контур
  return pts;
}

// Заливка контура веером треугольников из центра (фигура выпуклая —
// покрытие точное, без наложений).
void fillFan(sf::RenderTarget& rt, const std::vector<sf::Vector2f>& pts,
             const sf::Vector2f& center, const sf::Color& color) {
  sf::VertexArray va(sf::PrimitiveType::Triangles);
  for (size_t i = 0; i < pts.size(); ++i) {
    va.append(sf::Vertex{pts[i], color});
    va.append(sf::Vertex{pts[(i + 1) % pts.size()], color});
    va.append(sf::Vertex{center, color});
  }
  rt.draw(va);
}

} // namespace

void drawRoundRect(sf::RenderTarget& rt, float x, float y, float w, float h,
                   float radius, const sf::Color& fill,
                   const sf::Color& border, float borderT) {
  if (w <= 1 || h <= 1) return;
  float r = radius;
  if (r * 2 > std::min(w, h)) r = std::min(w, h) / 2;
  if (r < 0.5f) {
    // Вырожденный случай — обычный прямоугольник.
    sf::RectangleShape rect(sf::Vector2f(w, h));
    rect.setPosition(sf::Vector2f(x, y));
    rect.setFillColor(fill);
    if (borderT > 0 && border.a != 0) {
      rect.setOutlineThickness(borderT);
      rect.setOutlineColor(border);
    }
    rt.draw(rect);
    return;
  }
  // Рамка: увеличенный контур цветом рамки, поверх — заливка.
  if (borderT > 0 && border.a != 0) {
    fillFan(rt, roundOutline(x - borderT, y - borderT, w + 2 * borderT, h + 2 * borderT, r + borderT),
            {x + w / 2, y + h / 2}, border);
  }
  fillFan(rt, roundOutline(x, y, w, h, r), {x + w / 2, y + h / 2}, fill);
}

void drawHLine(sf::RenderTarget& rt, float x, float y, float w, sf::Color color) {
  sf::RectangleShape line(sf::Vector2f(w, 1));
  line.setPosition(sf::Vector2f(x, y));
  line.setFillColor(color);
  rt.draw(line);
}

void drawBadge(sf::RenderTarget& rt, const sf::Font& font, float x, float y,
               const sf::Color& color, const std::string& text) {
  sf::CircleShape dot(5);
  dot.setPosition(sf::Vector2f(x, y));
  dot.setFillColor(color);
  rt.draw(dot);
  rt.draw(label(font, text, 13, kTextDim, x + 14, y - 2));
}

float drawKeyHint(sf::RenderTarget& rt, const sf::Font& font, float x, float y,
                  const std::string& key, const std::string& desc) {
  // Пилюля с клавишей: ширина по числу символов (шрифт пропорциональный,
  // оценка достаточна для подсказок).
  const float keyW = 12 + static_cast<float>(utf8(key).getSize()) * 8.0f;
  drawRoundRect(rt, x, y, keyW, 20, 10, sf::Color(40, 47, 70, 230), kPanelBorder, 1);
  rt.draw(label(font, key, 12, kText, x + 6, y + 3, sf::Text::Bold));
  float adv = keyW + 6;
  if (!desc.empty()) {
    rt.draw(label(font, desc, 12, kTextDim, x + adv, y + 4));
    adv += static_cast<float>(utf8(desc).getSize()) * 7.2f + 8;
  }
  return adv + 14;   // зазор до следующего чипа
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
  bg.setOutlineThickness(1);
  bg.setOutlineColor(isError ? sf::Color(120, 60, 60) : sf::Color(30, 34, 48));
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
