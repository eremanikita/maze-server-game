#pragma once
// Совместимость SFML 2.5/2.6 (Ubuntu apt) и SFML 3.x (macOS/Homebrew)
// в одном исходнике. Различия API — события, VideoMode, конструктор
// sf::Text, имена клавиш, скриншот — спрятаны в этом заголовке.
// Выбор ветки — по SFML_VERSION_MAJOR из <SFML/Config.hpp>.
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include <SFML/Config.hpp>
#include <SFML/Graphics.hpp>
#include <SFML/Window.hpp>

#if SFML_VERSION_MAJOR >= 3
#define MAZE_SFML3 1
#else
#define MAZE_SFML3 0
#endif

namespace sfcompat {

// Символ юникода события TextEntered: sf::Uint32 (SFML 2) / char32_t (SFML 3).
#if MAZE_SFML3
using char32 = char32_t;
#else
using char32 = sf::Uint32;
#endif

// ---------- Клавиши ----------
// В SFML 3 Key — enum class (Key::A), в SFML 2 — обычное перечисление;
// BackSpace в SFML 3 переименован в Backspace.
#if MAZE_SFML3
inline constexpr auto key_a         = sf::Keyboard::Key::A;
inline constexpr auto key_c         = sf::Keyboard::Key::C;
inline constexpr auto key_d         = sf::Keyboard::Key::D;
inline constexpr auto key_s         = sf::Keyboard::Key::S;
inline constexpr auto key_w         = sf::Keyboard::Key::W;
inline constexpr auto key_f         = sf::Keyboard::Key::F;
inline constexpr auto key_f2        = sf::Keyboard::Key::F2;
inline constexpr auto key_j         = sf::Keyboard::Key::J;
inline constexpr auto key_t         = sf::Keyboard::Key::T;
inline constexpr auto key_backspace = sf::Keyboard::Key::Backspace;
inline constexpr auto key_return    = sf::Keyboard::Key::Enter;
inline constexpr auto key_escape    = sf::Keyboard::Key::Escape;
inline constexpr auto key_tab       = sf::Keyboard::Key::Tab;
inline constexpr auto key_left      = sf::Keyboard::Key::Left;
inline constexpr auto key_right     = sf::Keyboard::Key::Right;
inline constexpr auto key_up        = sf::Keyboard::Key::Up;
inline constexpr auto key_down      = sf::Keyboard::Key::Down;
#else
inline constexpr auto key_a         = sf::Keyboard::A;
inline constexpr auto key_c         = sf::Keyboard::C;
inline constexpr auto key_d         = sf::Keyboard::D;
inline constexpr auto key_s         = sf::Keyboard::S;
inline constexpr auto key_w         = sf::Keyboard::W;
inline constexpr auto key_f         = sf::Keyboard::F;
inline constexpr auto key_f2        = sf::Keyboard::F2;
inline constexpr auto key_j         = sf::Keyboard::J;
inline constexpr auto key_t         = sf::Keyboard::T;
inline constexpr auto key_backspace = sf::Keyboard::BackSpace;
inline constexpr auto key_return    = sf::Keyboard::Return;
inline constexpr auto key_escape    = sf::Keyboard::Escape;
inline constexpr auto key_tab       = sf::Keyboard::Tab;
inline constexpr auto key_left      = sf::Keyboard::Left;
inline constexpr auto key_right     = sf::Keyboard::Right;
inline constexpr auto key_up        = sf::Keyboard::Up;
inline constexpr auto key_down      = sf::Keyboard::Down;
#endif

inline bool key_pressed(sf::Keyboard::Key k) { return sf::Keyboard::isKeyPressed(k); }

// ---------- События ----------
// pollEvent в SFML 3 возвращает std::optional<sf::Event>, в SFML 2 пишет в
// out-параметр; кроме того, у sf::Event в SFML 3 нет конструктора по
// умолчанию. Единый интерфейс: optional-возврат.
inline std::optional<sf::Event> next_event(sf::RenderWindow& w) {
#if MAZE_SFML3
  return w.pollEvent();
#else
  sf::Event e;
  if (!w.pollEvent(e)) return std::nullopt;
  return e;
#endif
}

inline bool is_closed(const sf::Event& e) {
#if MAZE_SFML3
  return e.is<sf::Event::Closed>();
#else
  return e.type == sf::Event::Closed;
#endif
}

inline bool is_text_entered(const sf::Event& e) {
#if MAZE_SFML3
  return e.is<sf::Event::TextEntered>();
#else
  return e.type == sf::Event::TextEntered;
#endif
}

inline char32 text_unicode(const sf::Event& e) {
#if MAZE_SFML3
  return e.getIf<sf::Event::TextEntered>()->unicode;
#else
  return e.text.unicode;
#endif
}

inline bool is_key_pressed_event(const sf::Event& e) {
#if MAZE_SFML3
  return e.is<sf::Event::KeyPressed>();
#else
  return e.type == sf::Event::KeyPressed;
#endif
}

inline bool is_key_released_event(const sf::Event& e) {
#if MAZE_SFML3
  return e.is<sf::Event::KeyReleased>();
#else
  return e.type == sf::Event::KeyReleased;
#endif
}

inline sf::Keyboard::Key key_code(const sf::Event& e) {
#if MAZE_SFML3
  if (const auto* kp = e.getIf<sf::Event::KeyPressed>()) return kp->code;
  if (const auto* kr = e.getIf<sf::Event::KeyReleased>()) return kr->code;
  return sf::Keyboard::Key::Unknown;
#else
  return e.key.code;
#endif
}

// ---------- Окно ----------
// VideoMode в SFML 3 строится из Vector2u.
inline sf::VideoMode video_mode(unsigned w, unsigned h) {
#if MAZE_SFML3
  return sf::VideoMode(sf::Vector2u(w, h));
#else
  return sf::VideoMode(w, h);
#endif
}

// Фиксированное окно без ресайза: Close | Titlebar
// (в SFML 3 Style — enum class, поэтому через числовое приведение).
inline std::uint32_t style_fixed() {
  return std::uint32_t(sf::Style::Close) | std::uint32_t(sf::Style::Titlebar);
}

// Скриншот: RenderWindow::capture() удалён в SFML 3 — снимок через текстуру.
// (SFML 2.5 тоже умеет texture.update(window), но capture() короче.)
inline sf::Image screenshot(sf::RenderWindow& w) {
#if MAZE_SFML3
  sf::Texture texture;
  if (!texture.resize(w.getSize())) return {};
  texture.update(w);
  return texture.copyToImage();
#else
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
  return w.capture();
#pragma GCC diagnostic pop
#endif
}

// ---------- Текст ----------
// Загрузка шрифта: loadFromFile (SFML 2) / openFromFile (SFML 3).
inline bool font_load(sf::Font& f, const std::string& path) {
#if MAZE_SFML3
  return f.openFromFile(path);
#else
  return f.loadFromFile(path);
#endif
}

// В SFML 3 sf::Text конструируется от шрифта (font первым аргументом),
// конструктора по умолчанию нет.
inline sf::Text make_text(const sf::Font& font, const sf::String& string,
                          unsigned character_size) {
#if MAZE_SFML3
  return sf::Text(font, string, character_size);
#else
  return sf::Text(string, font, character_size);
#endif
}

// UTF-8 -> sf::String: в SFML 3 строки — std::u32string.
inline sf::String utf8_to_string(const std::string& s) {
#if MAZE_SFML3
  std::u32string u32;
  sf::Utf8::toUtf32(s.begin(), s.end(), std::back_inserter(u32));
  return sf::String(std::move(u32));
#else
  std::basic_string<sf::Uint32> u32;
  sf::Utf8::toUtf32(s.begin(), s.end(), std::back_inserter(u32));
  return sf::String(std::move(u32));
#endif
}

// ---------- Геометрия ----------
// В SFML 3 sf::FloatRect хранит position/size (Vector2f), а не
// left/top/width/height — доступ через хелперы.
inline float rect_left(const sf::FloatRect& r) {
#if MAZE_SFML3
  return r.position.x;
#else
  return r.left;
#endif
}
inline float rect_top(const sf::FloatRect& r) {
#if MAZE_SFML3
  return r.position.y;
#else
  return r.top;
#endif
}
inline float rect_width(const sf::FloatRect& r) {
#if MAZE_SFML3
  return r.size.x;
#else
  return r.width;
#endif
}
inline float rect_height(const sf::FloatRect& r) {
#if MAZE_SFML3
  return r.size.y;
#else
  return r.height;
#endif
}

// Конструктор Rectangle: (position, size) существует в обеих версиях SFML.
inline sf::FloatRect make_rect(float l, float t, float w, float h) {
#if MAZE_SFML3
  return sf::FloatRect(sf::Vector2f(l, t), sf::Vector2f(w, h));
#else
  return sf::FloatRect(l, t, w, h);
#endif
}

} // namespace sfcompat
