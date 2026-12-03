#include "../sfml_compat.h"
#include "lobby_screen.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "maze/protocol.h"
#include "maze/version.h"

namespace client {

namespace {

const sf::Color kPanelBg(24, 26, 34);

// Русское название состояния комнаты (LOBBY_SYNC/ROOM_UPDATE).
const char* roomStateName(uint8_t state) {
  switch (state) {
    case 0: return "ожидание";
    case 1: return "отсчёт";
    case 2: return "гонка";
    case 3: return "финиш";
    default: return "?";
  }
}

} // namespace

LobbyScreen::LobbyScreen(App& app) : app_(app) {
  chatInput_.maxBytes = maze::cfg::MAX_CHAT_LEN;
  roomNameInput_.maxBytes = maze::cfg::MAX_ROOM_NAME;
}

void LobbyScreen::onEnter() {
  selected_ = 0;
  chatMode_ = false;
  createMode_ = false;
  chatInput_.text.clear();
  roomNameInput_.text.clear();
  lastRefresh_ = app_.now();
}

void LobbyScreen::handleEvent(const sf::Event& e) {
  const Session& s = app_.session();
  const size_t roomCount = s.lobby.rooms.size();

  if (createMode_) {
    // Диалог создания комнаты: название, Enter — создать, Esc — отмена.
    if (sfcompat::is_key_pressed_event(e)) {
      const sf::Keyboard::Key code = sfcompat::key_code(e);
      if (code == sfcompat::key_return) {
        if (!roomNameInput_.text.empty()) {
          app_.requestCreateRoom(roomNameInput_.text);
        }
        roomNameInput_.text.clear();
        createMode_ = false;
        return;
      }
      if (code == sfcompat::key_escape) {
        roomNameInput_.text.clear();
        createMode_ = false;
        return;
      }
    }
    roomNameInput_.handleEvent(e);
    return;
  }

  if (chatMode_) {
    // Ввод сообщения: Enter — отправить, Esc — отмена.
    if (sfcompat::is_key_pressed_event(e)) {
      const sf::Keyboard::Key code = sfcompat::key_code(e);
      if (code == sfcompat::key_return) {
        sendLobbyChat();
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

  if (!sfcompat::is_key_pressed_event(e)) return;
  const sf::Keyboard::Key code = sfcompat::key_code(e);
  if (code == sfcompat::key_up) {
    if (selected_ > 0) --selected_;
  } else if (code == sfcompat::key_down) {
    if (roomCount > 0 && selected_ < static_cast<int>(roomCount) - 1) ++selected_;
  } else if (code == sfcompat::key_c) {
    createMode_ = true;
    roomNameInput_.active = true;
  } else if (code == sfcompat::key_j) {
    if (roomCount > 0 && selected_ < static_cast<int>(roomCount)) {
      app_.requestJoinRoom(s.lobby.rooms[selected_].id, maze::Role::Player);
    }
  } else if (code == sfcompat::key_s) {
    if (roomCount > 0 && selected_ < static_cast<int>(roomCount)) {
      app_.requestJoinRoom(s.lobby.rooms[selected_].id, maze::Role::Spectator);
    }
  } else if (code == sfcompat::key_f2) {
    if (app_.hasNet()) app_.net().refreshLobby();
  } else if (code == sfcompat::key_return) {
    chatMode_ = true;
    chatInput_.active = true;
  } else if (code == sfcompat::key_escape) {
    app_.requestDisconnect("Вы отключились от сервера", false);
  }
}

void LobbyScreen::sendLobbyChat() {
  if (!chatInput_.text.empty() && app_.hasNet()) {
    app_.sendChat(static_cast<uint8_t>(maze::ChatScope::Lobby), chatInput_.text);
  }
  chatInput_.text.clear();
  chatMode_ = false;
}

void LobbyScreen::update(float dt) {
  blink_ += dt;
  // Автообновление списка комнат раз в 5 с (плюс F2 вручную).
  if (app_.hasNet() && app_.now() - lastRefresh_ > 5.0) {
    app_.net().refreshLobby();
    lastRefresh_ = app_.now();
  }
  // Выбор не должен выйти за пределы списка.
  const int roomCount = static_cast<int>(app_.session().lobby.rooms.size());
  if (selected_ >= roomCount) selected_ = std::max(0, roomCount - 1);
}

void LobbyScreen::draw(sf::RenderTarget& rt) {
  const sf::Font& font = app_.font();
  const Session& s = app_.session();

  drawRooms(rt, font);
  drawSidePanel(rt, font);
  if (createMode_) drawRoomDialog(rt, font);
  if (chatMode_) {
    // Строка ввода чата внизу левой части.
    sf::RectangleShape bg(sf::Vector2f(App::FIELD_W - 16, 30));
    bg.setPosition(sf::Vector2f(8, App::WINDOW_H - 62));
    bg.setFillColor(sf::Color(16, 18, 24, 235));
    bg.setOutlineThickness(1);
    bg.setOutlineColor(sf::Color(90, 96, 130));
    rt.draw(bg);
    const bool cursor = std::fmod(blink_, 1.0) < 0.5;
    rt.draw(ui::label(font, "› " + chatInput_.text + (cursor ? "_" : ""), 15,
                      sf::Color(230, 232, 240), 16, App::WINDOW_H - 56));
  }

  ui::drawStatusBar(rt, font, s.status, s.statusError, App::WINDOW_W, App::WINDOW_H);
}

void LobbyScreen::drawRooms(sf::RenderTarget& rt, const sf::Font& font) {
  const Session& s = app_.session();
  rt.draw(ui::label(font, "Лобби — комнаты", 22, sf::Color(240, 242, 250), 16, 12,
                    sf::Text::Bold));
  rt.draw(ui::label(font, "сервер: " + (s.welcome.serverName.empty()
                                           ? std::string("?")
                                           : s.welcome.serverName),
                    14, sf::Color(170, 175, 190), 16, 40));

  const auto& rooms = s.lobby.rooms;
  if (rooms.empty()) {
    rt.draw(ui::label(font, "Комнат нет — нажмите C, чтобы создать", 16,
                      sf::Color(150, 155, 170), 24, 90));
  }
  float y = 80;
  for (size_t i = 0; i < rooms.size() && i < 12; ++i) {
    const auto& room = rooms[i];
    const bool sel = static_cast<int>(i) == selected_;
    if (sel) {
      sf::RectangleShape hl(sf::Vector2f(App::FIELD_W - 32, 40));
      hl.setPosition(sf::Vector2f(16, y - 4));
      hl.setFillColor(sf::Color(44, 50, 74));
      hl.setOutlineThickness(1);
      hl.setOutlineColor(sf::Color(110, 160, 230));
      rt.draw(hl);
    }
    // Название и состояние.
    rt.draw(ui::label(font, ui::clip(room.name, 24), 16, sf::Color(235, 238, 245), 24, y));
    rt.draw(ui::label(font, std::string(roomStateName(room.state)) + "  #" +
                                std::to_string(room.id),
                      13, sf::Color(140, 146, 165), 24, y + 21));
    // Игроки: цветные круги + ники.
    float px = 330;
    for (size_t p = 0; p < room.players.size(); ++p) {
      const auto& pl = room.players[p];
      sf::CircleShape c(7);
      c.setFillColor(sf::Color(pl.r, pl.g, pl.b));
      c.setPosition(sf::Vector2f(px, y + 6));
      rt.draw(c);
      rt.draw(ui::label(font, ui::clip(pl.nick, 12), 13, sf::Color(200, 204, 218), px + 18, y + 3));
      px += 140;
    }
    // Зрители и счёт побед в строке состояния.
    rt.draw(ui::label(font, "зрители: " + std::to_string(room.spectators), 13,
                      sf::Color(140, 146, 165), 560, y + 21));
    y += 46;
  }

  // Подсказки управления.
  const float hintY = App::WINDOW_H - 130;
  rt.draw(ui::label(font,
                    "↑↓ — выбор, J — войти игроком, S — зрителем, C — создать,\n"
                    "F2 — обновить, Enter — чат, Esc — отключиться",
                    13, sf::Color(140, 146, 165), 16, hintY));
}

void LobbyScreen::drawSidePanel(sf::RenderTarget& rt, const sf::Font& font) {
  const Session& s = app_.session();
  const float px = App::FIELD_W + 8;
  const float pw = App::WINDOW_W - App::FIELD_W - 16;
  sf::RectangleShape panel(sf::Vector2f(pw, App::WINDOW_H - 34));
  panel.setPosition(sf::Vector2f(px, 4));
  panel.setFillColor(kPanelBg);
  rt.draw(panel);

  rt.draw(ui::label(font, "Top-scores", 18, sf::Color(240, 242, 250), px + 10, 14,
                    sf::Text::Bold));
  float y = 42;
  size_t i = 0;
  for (const auto& top : s.lobby.top) {
    if (i >= 10) break;
    rt.draw(ui::label(font, std::to_string(i + 1) + ". " + ui::clip(top.nick, 16), 14,
                      sf::Color(220, 224, 235), px + 10, y));
    rt.draw(ui::label(font, std::to_string(top.wins), 14, sf::Color(170, 175, 190),
                      px + pw - 40, y));
    y += 22;
    ++i;
  }
  if (s.lobby.top.empty()) {
    rt.draw(ui::label(font, "пока пусто", 13, sf::Color(150, 155, 170), px + 10, y));
    y += 22;
  }

  // Чат лобби.
  rt.draw(ui::label(font, "Чат лобби", 16, sf::Color(240, 242, 250), px + 10, y + 14,
                    sf::Text::Bold));
  float cy = y + 40;
  for (const ChatEntry* entry : s.chat.tail(static_cast<uint8_t>(maze::ChatScope::Lobby), 12)) {
    rt.draw(ui::label(font, ui::clip(entry->from + ": " + entry->text, 30), 13,
                      sf::Color(200, 204, 218), px + 10, cy));
    cy += 19;
  }
  if (!chatMode_) {
    rt.draw(ui::label(font, "Enter — написать в чат", 12, sf::Color(110, 116, 140),
                      px + 10, App::WINDOW_H - 60));
  }
  rt.draw(ui::label(font, "Ник: " + s.selfNick, 13, sf::Color(170, 175, 190), px + 10,
                    App::WINDOW_H - 104));
}

void LobbyScreen::drawRoomDialog(sf::RenderTarget& rt, const sf::Font& font) {
  // Модальный диалог создания комнаты поверх лобби.
  sf::RectangleShape shade(sf::Vector2f(App::WINDOW_W, App::WINDOW_H));
  shade.setFillColor(sf::Color(0, 0, 0, 150));
  rt.draw(shade);

  const float boxW = 420, boxH = 130;
  const float bx = (App::WINDOW_W - boxW) / 2, by = (App::WINDOW_H - boxH) / 2;
  sf::RectangleShape box(sf::Vector2f(boxW, boxH));
  box.setPosition(sf::Vector2f(bx, by));
  box.setFillColor(sf::Color(24, 26, 34));
  box.setOutlineThickness(2);
  box.setOutlineColor(sf::Color(110, 160, 230));
  rt.draw(box);

  rt.draw(ui::label(font, "Название новой комнаты", 17, sf::Color(235, 238, 245),
                    bx + 16, by + 14));
  const bool cursor = std::fmod(blink_, 1.0) < 0.5;
  rt.draw(ui::label(font, roomNameInput_.text + (cursor ? "_" : ""), 17,
                    sf::Color(230, 232, 240), bx + 16, by + 46));
  rt.draw(ui::label(font, "Enter — создать, Esc — отмена", 13, sf::Color(140, 146, 165),
                    bx + 16, by + 94));
}

} // namespace client
