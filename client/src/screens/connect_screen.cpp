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
  const float cardW = 560;
  const float cardX = (App::WINDOW_W - cardW) / 2;

  // Логотип: двухцветный.
  rt.draw(ui::label(font, "MAZE", 46, ui::kAccent, App::WINDOW_W / 2 - 152, 40,
                    sf::Text::Bold));
  rt.draw(ui::label(font, "RACE", 46, ui::kText, App::WINDOW_W / 2 - 26, 40,
                    sf::Text::Bold));
  rt.draw(ui::label(font, "сетевой лабиринт · клиент", 15, ui::kTextDim,
                    App::WINDOW_W / 2 - 96, 92));

  // Карточка подключения.
  ui::drawPanel(rt, font, cardX, 140, cardW, 330, "ПОДКЛЮЧЕНИЕ");

  std::string* values[kFieldCount] = {&host_, &port_, &nick_};
  for (int i = 0; i < kFieldCount; ++i) {
    const float y = 206 + i * 84;
    const bool active = (i == field_);
    rt.draw(ui::label(font, kFieldNames[i], 14, active ? ui::kAccent : ui::kTextDim,
                      cardX + 24, y));
    sf::RectangleShape box(sf::Vector2f(cardW - 48, 36));
    box.setPosition(sf::Vector2f(cardX + 24, y + 22));
    box.setFillColor(sf::Color(16, 19, 28));
    box.setOutlineThickness(active ? 2 : 1);
    box.setOutlineColor(active ? ui::kAccent : ui::kPanelBorder);
    rt.draw(box);
    const std::string shown = *values[i] + (active && std::fmod(blink_, 1.0) < 0.5 ? "_" : "");
    rt.draw(ui::label(font, shown.empty() ? std::string(" ") : shown, 17,
                      active ? ui::kText : ui::kTextDim, cardX + 36, y + 28));
    rt.draw(ui::label(font, kFieldHints[i], 12, ui::kTextDim, cardX + 24, y + 64));
  }

  // Подсказки и статус.
  rt.draw(ui::label(font, "Tab/↑↓ — поле    Enter — подключиться    Esc — выход", 14,
                    ui::kTextDim, cardX + 24, 492));
  const auto& opts = app_.options();
  if (!opts.login.empty()) {
    rt.draw(ui::label(font, "Авторизация: " + opts.login, 13, ui::kGood, cardX + 24, 516));
  }
  if (s.connected) {
    rt.draw(ui::label(font, "Подключено, ждём лобби…", 14, ui::kGood, cardX + 24, 540));
  }
  ui::drawStatusBar(rt, font, s.status, s.statusError, App::WINDOW_W, App::WINDOW_H);
}

} // namespace client} // namespace client
