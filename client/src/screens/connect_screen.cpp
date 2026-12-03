#include "../sfml_compat.h"
#include "connect_screen.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "maze/version.h"

namespace client {

namespace {

const char* kFieldNames[3] = {"Адрес сервера", "Порт", "Ник"};
const char* kFieldHints[3] = {"например 127.0.0.1", "TCP, UDP берётся из --udp-port",
                              "2..64 байта"};

} // namespace

ConnectScreen::ConnectScreen(App& app) : app_(app) {}

void ConnectScreen::onEnter() {
  // Ключи CLI подставляются в поля; при наличии --host подключаемся сами.
  const auto& opts = app_.options();
  if (!opts.host.empty()) host_ = opts.host;
  if (opts.port != maze::cfg::DEFAULT_TCP_PORT) port_ = std::to_string(opts.port);
  if (!opts.nick.empty()) nick_ = opts.nick;
  blink_ = 0;
  autoTried_ = false;
}

void ConnectScreen::handleEvent(const sf::Event& e) {
  const bool editing = true;   // активное поле всегда редактируется
  if (sfcompat::is_text_entered(e) && editing) {
    auto cp = sfcompat::text_unicode(e);
    if (cp < 32) return;       // управляющие — ниже через KeyPressed
    // Порт — только цифры.
    if (field_ == 1 && (cp < '0' || cp > '9')) return;
    std::string& s = field_ == 0 ? host_ : (field_ == 1 ? port_ : nick_);
    if (s.size() < (field_ == 1 ? 5u : 64u)) {
      char buf[5] = {0};
      if (cp < 0x80) {
        buf[0] = static_cast<char>(cp);
        s += std::string(buf);
      }
      // Не-ASCII (кириллица) в адресе/порте не нужен, в нике разрешён.
      else if (field_ == 2) {
        // UTF-8 кодировка кодовой точки.
        if (cp < 0x800) {
          buf[0] = static_cast<char>(0xC0 | (cp >> 6));
          buf[1] = static_cast<char>(0x80 | (cp & 0x3F));
          s += std::string(buf, 2);
        } else {
          buf[0] = static_cast<char>(0xE0 | (cp >> 12));
          buf[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
          buf[2] = static_cast<char>(0x80 | (cp & 0x3F));
          s += std::string(buf, 3);
        }
      }
    }
  } else if (sfcompat::is_key_pressed_event(e)) {
    const sf::Keyboard::Key code = sfcompat::key_code(e);
    if (code == sfcompat::key_backspace) {
      std::string& s = field_ == 0 ? host_ : (field_ == 1 ? port_ : nick_);
      if (!s.empty()) {
        size_t i = s.size() - 1;
        while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) --i;
        s.erase(i);
      }
    } else if (code == sfcompat::key_tab || code == sfcompat::key_up) {
      field_ = (field_ + kFieldCount - 1) % kFieldCount;
    } else if (code == sfcompat::key_down) {
      field_ = (field_ + 1) % kFieldCount;
    } else if (code == sfcompat::key_return) {
      tryConnect();
    } else if (code == sfcompat::key_escape) {
      app_.quit();
    }
  }
}

void ConnectScreen::update(float dt) {
  if (!autoTried_ && !app_.options().host.empty()) {
    autoTried_ = true;
    tryConnect();   // автоподключение по --host (в т.ч. для самотеста)
  }
  blink_ += dt;
}

void ConnectScreen::tryConnect() {
  if (host_.empty()) {
    app_.setStatus("Введите адрес сервера", true);
    return;
  }
  const long port = port_.empty() ? 0 : std::strtol(port_.c_str(), nullptr, 10);
  if (port <= 0 || port > 65535) {
    app_.setStatus("Порт должен быть числом 1..65535", true);
    return;
  }
  if (nick_.size() < 2) {
    app_.setStatus("Ник должен быть не короче 2 байт", true);
    return;
  }
  if (nick_.size() > maze::cfg::MAX_NICK) {
    app_.setStatus("Ник длиннее " + std::to_string(maze::cfg::MAX_NICK) + " байт", true);
    return;
  }
  app_.requestConnect(host_, static_cast<uint16_t>(port), app_.options().udpPort, nick_);
}

void ConnectScreen::draw(sf::RenderTarget& rt) {
  const sf::Font& font = app_.font();
  const Session& s = app_.session();

  // Заголовок.
  auto title = ui::label(font, "Maze Race", 40, sf::Color(240, 242, 250),
                         App::WINDOW_W / 2 - 110, 50, sf::Text::Bold);
  rt.draw(title);
  auto sub = ui::label(font, "Сетевой лабиринт", 18, sf::Color(140, 146, 165),
                       App::WINDOW_W / 2 - 62, 96);
  rt.draw(sub);

  // Поля ввода.
  std::string* values[kFieldCount] = {&host_, &port_, &nick_};
  for (int i = 0; i < kFieldCount; ++i) {
    const float y = 190 + i * 80;
    const bool active = (i == field_);
    rt.draw(ui::label(font, kFieldNames[i], 16, sf::Color(170, 175, 190), 260, y));
    sf::RectangleShape box(sf::Vector2f(500, 34));
    box.setPosition(sf::Vector2f(260, y + 24));
    box.setFillColor(sf::Color(24, 26, 34));
    box.setOutlineThickness(active ? 2 : 1);
    box.setOutlineColor(active ? sf::Color(120, 200, 255) : sf::Color(70, 76, 100));
    rt.draw(box);
    const std::string shown = *values[i] + (active && std::fmod(blink_, 1.0) < 0.5 ? "_" : "");
    rt.draw(ui::label(font, shown.empty() ? std::string(" ") : shown, 17,
                      active ? sf::Color(235, 238, 245) : sf::Color(190, 195, 210), 270, y + 29));
    rt.draw(ui::label(font, kFieldHints[i], 12, sf::Color(110, 116, 140), 260, y + 62));
  }

  // Подсказки и статус.
  rt.draw(ui::label(font, "Tab/↑↓ — поле, Enter — подключиться, Esc — выход", 14,
                    sf::Color(140, 146, 165), 260, 460));
  const auto& opts = app_.options();
  if (!opts.login.empty()) {
    rt.draw(ui::label(font, "Авторизация: " + opts.login, 13, sf::Color(120, 190, 140), 260, 486));
  }
  if (s.connected) {
    rt.draw(ui::label(font, "Подключено, ждём лобби…", 14, sf::Color(140, 220, 160), 260, 512));
  }
  ui::drawStatusBar(rt, font, s.status, s.statusError, App::WINDOW_W, App::WINDOW_H);
}

} // namespace client
