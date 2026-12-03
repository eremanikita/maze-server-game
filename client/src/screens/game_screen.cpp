#include "../sfml_compat.h"
#include "game_screen.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "maze/version.h"

namespace client {

namespace {

// Человекочитаемое имя фазы раунда.
const char* phaseName(uint8_t phase) {
  switch (phase) {
    case 0: return "отсчёт";
    case 1: return "гонка";
    case 2: return "финиш";
    default: return "?";
  }
}

// Время гонки: STATE.time раунда отсчитывается с начала отсчёта.
uint32_t raceMs(const Session& s) {
  const uint32_t cd = s.round.countdownMs ? s.round.countdownMs : maze::cfg::COUNTDOWN_MS;
  return s.state.roundTimeMs > cd ? s.state.roundTimeMs - cd : 0;
}

} // namespace

GameScreen::GameScreen(App& app) : app_(app) {
  // Поле слева ~700 px; снизу строка статуса (26 px).
  view_.setArea(sf::FloatRect(sf::Vector2f(8, 8), sf::Vector2f(App::FIELD_W - 16, App::WINDOW_H - 42)));
  chatInput_.maxBytes = maze::cfg::MAX_CHAT_LEN;
}

void GameScreen::onEnter() {
  // Форсируем пересборку вида и повторное применение STATE.
  seenRoundVersion_ = app_.session().roundVersion + 1;
  seenStateVersion_ = app_.session().stateVersion + 1;
  chatMode_ = false;
  chatInput_.text.clear();
}

void GameScreen::handleEvent(const sf::Event& e) {
  if (chatMode_) {
    // Режим ввода сообщения: буквы идут в строку, Enter — отправка, Esc — отмена.
    if (sfcompat::is_key_pressed_event(e)) {
      const sf::Keyboard::Key code = sfcompat::key_code(e);
      if (code == sfcompat::key_return) {
        if (!chatInput_.text.empty()) {
          app_.sendChat(static_cast<uint8_t>(maze::ChatScope::Room), chatInput_.text);
        }
        chatInput_.text.clear();
        chatMode_ = false;
        return;
      }
      if (code == sfcompat::key_escape) {
        chatInput_.text.clear();
        chatMode_ = false;
        return;
      }
    }
    chatInput_.handleEvent(e);
    return;
  }

  if (sfcompat::is_key_pressed_event(e)) {
    const sf::Keyboard::Key code = sfcompat::key_code(e);
    if (code == sfcompat::key_w || code == sfcompat::key_a ||
        code == sfcompat::key_s || code == sfcompat::key_d ||
        code == sfcompat::key_up || code == sfcompat::key_left ||
        code == sfcompat::key_down || code == sfcompat::key_right) {
      recomputeInput();
    } else if (code == sfcompat::key_t) {
      // Чат — отдельная клавиша, Enter не занят.
      chatMode_ = true;
      chatInput_.active = true;
    } else if (code == sfcompat::key_escape) {
      app_.requestLeaveRoom();
    }
  } else if (sfcompat::is_key_released_event(e)) {
    const sf::Keyboard::Key code = sfcompat::key_code(e);
    if (code == sfcompat::key_w || code == sfcompat::key_a ||
        code == sfcompat::key_s || code == sfcompat::key_d ||
        code == sfcompat::key_up || code == sfcompat::key_left ||
        code == sfcompat::key_down || code == sfcompat::key_right) {
      recomputeInput();
    }
  }
}

void GameScreen::recomputeInput() {
  // Направление из зажатых клавиш (WASD + стрелки), компоненты ∈ {-1, 0, 1}.
  int dx = 0, dy = 0;
  if (sfcompat::key_pressed(sfcompat::key_a) || sfcompat::key_pressed(sfcompat::key_left)) {
    dx -= 1;
  }
  if (sfcompat::key_pressed(sfcompat::key_d) || sfcompat::key_pressed(sfcompat::key_right)) {
    dx += 1;
  }
  if (sfcompat::key_pressed(sfcompat::key_w) || sfcompat::key_pressed(sfcompat::key_up)) {
    dy -= 1;
  }
  if (sfcompat::key_pressed(sfcompat::key_s) || sfcompat::key_pressed(sfcompat::key_down)) {
    dy += 1;
  }
  dx = std::max(-1, std::min(1, dx));
  dy = std::max(-1, std::min(1, dy));
  app_.setGameInput(dx, dy);
}

void GameScreen::update(float dt) {
  Session& s = app_.session();
  if (s.roundVersion != seenRoundVersion_) {
    seenRoundVersion_ = s.roundVersion;
    if (s.hasRound) {
      view_.setRound(s.round, s.roomPlayers);
    } else {
      view_.reset();
    }
  }
  if (s.stateVersion != seenStateVersion_) {
    seenStateVersion_ = s.stateVersion;
    if (s.hasState) view_.applyState(s.state);
  }
  view_.update(dt);
  blink_ += dt;
}

void GameScreen::draw(sf::RenderTarget& rt) {
  const Session& s = app_.session();
  const sf::Font& font = app_.font();
  view_.draw(rt, font);

  drawPanel(rt, font, s);
  drawCountdown(rt, font, s);
  drawWinnerBanner(rt, font, s);
  drawChatOverlay(rt, font, s);
  drawToasts(rt, font, s);
  if (chatMode_) drawChatInput(rt, font);

  ui::drawStatusBar(rt, font, s.status, s.statusError, App::WINDOW_W, App::WINDOW_H);
}

void GameScreen::drawPanel(sf::RenderTarget& rt, const sf::Font& font, const Session& s) {
  const float px = App::FIELD_W + 8;
  const float pw = App::WINDOW_W - App::FIELD_W - 16;
  ui::drawPanel(rt, font, px, 4, pw, App::WINDOW_H - 34, "ГОНКА");

  auto line = [&](const std::string& text, float y, unsigned size, const sf::Color& color,
                  sf::Text::Style style = sf::Text::Regular) {
    rt.draw(ui::label(font, text, size, color, px + 12, y, style));
  };

  line("сервер: " + (s.welcome.serverName.empty() ? std::string("—") : s.welcome.serverName),
       54, 13, ui::kTextDim);
  line("ник: " + (s.selfNick.empty() ? std::string("—") : s.selfNick), 72, 13, ui::kTextDim);
  line("комната #" + std::to_string(s.roomId) +
           (s.role == maze::Role::Spectator ? " · зритель" : " · игрок"),
       90, 13, ui::kTextDim);

  // Время гонки — крупно, фаза — цветом.
  ui::drawHLine(rt, px + 12, 114, pw - 24);
  const sf::Color phaseColor = s.state.phase == 1 ? ui::kGood
                                  : (s.state.phase == 0 ? ui::kWarn : ui::kAccent);
  line(std::string("ФАЗА: ") + phaseName(s.state.phase), 124, 14, phaseColor, sf::Text::Bold);
  line(ui::formatTime(raceMs(s)), 144, 30, ui::kText, sf::Text::Bold);

  // Счёт по игрокам.
  ui::drawHLine(rt, px + 12, 186, pw - 24);
  line("СЧЁТ", 196, 13, ui::kTextDim);
  float y = 218;
  for (const auto& p : s.roomPlayers) {
    sf::CircleShape c(9);
    c.setFillColor(sf::Color(p.r, p.g, p.b));
    c.setOutlineThickness(2);
    c.setOutlineColor(sf::Color(0, 0, 0, 130));
    c.setOrigin(sf::Vector2f(9, 9));
    c.setPosition(sf::Vector2f(px + 24, y + 10));
    rt.draw(c);
    rt.draw(ui::label(font, ui::clip(p.nick + (p.id == s.selfId ? " (вы)" : ""), 16), 14,
                      ui::kText, px + 40, y + 2));
    rt.draw(ui::label(font, std::to_string(p.wins), 17, ui::kText, px + pw - 44, y,
                      sf::Text::Bold));
    y += 28;
  }
  line("зрителей: " + std::to_string(s.spectators), y + 6, 12, ui::kTextDim);

  // RTT и UDP-привязка.
  const bool rttFresh = (app_.now() - s.pongAt) < 3.0;
  line("RTT: " + (rttFresh ? std::to_string(s.rttMs) + " мс" : "—"), y + 26, 13, ui::kTextDim);
  if (s.inRoom && !s.hasState) {
    line("UDP: ждём первый STATE…", y + 44, 13, ui::kWarn);
  }

  // Подсказки управления.
  const float hintY = App::WINDOW_H - 150;
  ui::drawHLine(rt, px + 12, hintY - 14, pw - 24);
  float hx = px + 12;
  hx += ui::drawKeyHint(rt, font, hx, hintY, "WASD", "движение");
  hx += ui::drawKeyHint(rt, font, hx, hintY, "T", "чат");
  hx = px + 12;
  hx += ui::drawKeyHint(rt, font, hx, hintY + 26, "Esc", "покинуть");
  if (s.role == maze::Role::Spectator) {
    line("Вы зритель: управление отключено", hintY + 56, 13, ui::kWarn);
  }
}

void GameScreen::drawCountdown(sf::RenderTarget& rt, const sf::Font& font,
                               const Session& s) {
  // Крупная пульсирующая цифра отсчёта в центре поля (фаза 0).
  if (!s.hasRound || !s.hasState || s.state.phase != 0) return;
  const uint32_t cd = s.round.countdownMs ? s.round.countdownMs : maze::cfg::COUNTDOWN_MS;
  const uint32_t remain = cd > s.state.roundTimeMs ? cd - s.state.roundTimeMs : 0;
  if (remain == 0) return;
  const int sec = static_cast<int>((remain + 999) / 1000);   // 3, 2, 1

  // Полупрозрачная подложка под цифрой.
  ui::drawRoundRect(rt, App::FIELD_W / 2 - 120, App::WINDOW_H / 2 - 130, 240, 240, 20,
                    sf::Color(14, 16, 24, 150), ui::kPanelBorder, 1);

  const float pulse = 1.0f + 0.12f * std::sin(blink_ * 6.0f);
  const unsigned numSize = static_cast<unsigned>(150 * pulse);
  auto num = ui::label(font, std::to_string(sec), numSize, ui::kGold, 0, 0,
                       sf::Text::Bold);
  sf::FloatRect b = num.getLocalBounds();
  num.setOrigin(sf::Vector2f(sfcompat::rect_left(b) + sfcompat::rect_width(b) / 2, sfcompat::rect_top(b) + sfcompat::rect_height(b) / 2));
  num.setPosition(sf::Vector2f(App::FIELD_W / 2, App::WINDOW_H / 2 - 20));
  rt.draw(num);

  auto t = ui::label(font, "Приготовьтесь…", 24, ui::kText, 0, 0);
  b = t.getLocalBounds();
  t.setOrigin(sf::Vector2f(sfcompat::rect_left(b) + sfcompat::rect_width(b) / 2, sfcompat::rect_top(b) + sfcompat::rect_height(b) / 2));
  t.setPosition(sf::Vector2f(App::FIELD_W / 2, App::WINDOW_H / 2 + 78));
  rt.draw(t);
}

void GameScreen::drawWinnerBanner(sf::RenderTarget& rt, const sf::Font& font,
                                  const Session& s) {
  if (s.winnerTimer <= 0) return;
  sf::RectangleShape shade(sf::Vector2f(App::FIELD_W, App::WINDOW_H));
  shade.setFillColor(sf::Color(0, 0, 0, 140));
  rt.draw(shade);

  // Карточка результата.
  ui::drawRoundRect(rt, App::FIELD_W / 2 - 230, App::WINDOW_H / 2 - 85, 460, 150, 18,
                    sf::Color(24, 28, 42, 245), ui::kGold, 2);

  const std::string title =
      s.winnerNick.empty() ? "Победителя нет" : s.winnerNick + " победил!";
  auto t = ui::label(font, title, 42, ui::kGold, 0, 0, sf::Text::Bold);
  sf::FloatRect b = t.getLocalBounds();
  t.setOrigin(sf::Vector2f(sfcompat::rect_left(b) + sfcompat::rect_width(b) / 2, sfcompat::rect_top(b) + sfcompat::rect_height(b) / 2));
  t.setPosition(sf::Vector2f(App::FIELD_W / 2, App::WINDOW_H / 2 - 40));
  rt.draw(t);

  const std::string sub = "за " + ui::formatTime(s.winnerDurationMs) + "  ·  следующий раунд скоро";
  auto t2 = ui::label(font, sub, 17, ui::kTextDim, 0, 0);
  b = t2.getLocalBounds();
  t2.setOrigin(sf::Vector2f(sfcompat::rect_left(b) + sfcompat::rect_width(b) / 2, sfcompat::rect_top(b) + sfcompat::rect_height(b) / 2));
  t2.setPosition(sf::Vector2f(App::FIELD_W / 2, App::WINDOW_H / 2 + 18));
  rt.draw(t2);
}

void GameScreen::drawChatOverlay(sf::RenderTarget& rt, const sf::Font& font,
                                 const Session& s) {
  // Последние сообщения комнаты на подложке, затухание через 6 с.
  auto entries = s.chat.tail(static_cast<uint8_t>(maze::ChatScope::Room), 5);
  float y = App::WINDOW_H - 60;
  int shown = 0;
  for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
    const ChatEntry* entry = *it;
    const double age = app_.now() - entry->at;
    if (age > 8.0) continue;
    int alpha = age < 6.0 ? 230 : static_cast<int>(230 * (8.0 - age) / 2.0);
    if (alpha > 0) {
      // Подложка-«плашка» под строкой.
      ui::drawRoundRect(rt, 12, y - 3, App::FIELD_W - 24, 22, 7,
                        sf::Color(14, 16, 24, alpha / 2));
      rt.draw(ui::label(font, ui::clip(entry->from, 14), 14, sf::Color(96, 180, 255, alpha), 16, y));
      rt.draw(ui::label(font, ui::clip(entry->text, 66), 14,
                        sf::Color(235, 238, 245, alpha), 130, y));
    }
    y -= 24;
    ++shown;
  }
}

void GameScreen::drawToasts(sf::RenderTarget& rt, const sf::Font& font, const Session& s) {
  // Уведомления о достижениях в правом верхнем углу.
  float y = 40;
  for (const auto& toast : s.toasts) {
    ui::drawRoundRect(rt, App::WINDOW_W - 316, y, 300, 44, 11,
                      sf::Color(26, 58, 40, 225), sf::Color(90, 200, 130), 1);
    rt.draw(ui::label(font, "★ " + toast.title, 15, sf::Color(140, 230, 170),
                      App::WINDOW_W - 306, y + 5, sf::Text::Bold));
    rt.draw(ui::label(font, ui::clip(toast.desc, 44), 12, sf::Color(200, 212, 202),
                      App::WINDOW_W - 306, y + 25));
    y += 52;
  }
}

void GameScreen::drawChatInput(sf::RenderTarget& rt, const sf::Font& font) {
  // Строка ввода над статусной строкой.
  ui::drawRoundRect(rt, 8, App::WINDOW_H - 64, App::FIELD_W - 16, 32, 9,
                    sf::Color(16, 19, 28, 240), ui::kAccent, 2);
  const bool cursor = std::fmod(blink_, 1.0) < 0.5;
  rt.draw(ui::label(font, "› " + chatInput_.text + (cursor ? "_" : ""), 15,
                    ui::kText, 16, App::WINDOW_H - 57));
  rt.draw(ui::label(font, "Enter — отправить · Esc — отмена", 11, ui::kTextDim,
                    App::FIELD_W - 200, App::WINDOW_H - 86));
}

} // namespace client} // namespace client
