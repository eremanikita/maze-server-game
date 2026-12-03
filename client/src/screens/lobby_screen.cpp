#include "../sfml_compat.h"
#include "lobby_screen.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "maze/protocol.h"
#include "maze/version.h"

namespace client {

namespace {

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
    // Enter — войти в выбранную комнату игроком (главное действие лобби).
    if (roomCount > 0 && selected_ < static_cast<int>(roomCount)) {
      app_.requestJoinRoom(s.lobby.rooms[selected_].id, maze::Role::Player);
    }
  } else if (code == sfcompat::key_t) {
    // Чат — отдельная клавиша, не мешает выбору комнаты.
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

  // Шапка: заголовок + сервер + ник.
  rt.draw(ui::label(font, "ЛОББИ", 24, ui::kText, 16, 10, sf::Text::Bold));
  rt.draw(ui::label(font, "сервер: " + (s.welcome.serverName.empty()
                                            ? std::string("?")
                                            : s.welcome.serverName),
                    13, ui::kTextDim, 110, 16));
  rt.draw(ui::label(font, "ник: " + s.selfNick, 13, ui::kAccent, 110, 34));
  ui::drawHLine(rt, 16, 60, App::FIELD_W - 32);

  const auto& rooms = s.lobby.rooms;
  const float listTop = 76;
  if (rooms.empty()) {
    rt.draw(ui::label(font, "Комнат нет — нажмите C, чтобы создать первую", 16,
                      ui::kTextDim, 24, listTop + 12));
  } else {
    rt.draw(ui::label(font, "комнаты: " + std::to_string(rooms.size()), 12,
                      ui::kTextDim, 24, listTop - 2));
  }

  float y = listTop + 22;
  for (size_t i = 0; i < rooms.size() && i < 11; ++i) {
    const auto& room = rooms[i];
    const bool sel = static_cast<int>(i) == selected_;

    // Карточка комнаты: фон + рамка (выбранная — акцентная).
    sf::RectangleShape card(sf::Vector2f(App::FIELD_W - 32, 46));
    card.setPosition(sf::Vector2f(16, y - 4));
    card.setFillColor(sel ? sf::Color(38, 46, 70, 245) : sf::Color(26, 30, 46, 200));
    card.setOutlineThickness(sel ? 2 : 1);
    card.setOutlineColor(sel ? ui::kAccent : ui::kPanelBorder);
    rt.draw(card);

    // Состояние — цветной бейдж.
    sf::Color stateColor = ui::kTextDim;
    switch (room.state) {
      case 1: stateColor = ui::kWarn; break;    // отсчёт
      case 2: stateColor = ui::kGood; break;    // гонка
      case 3: stateColor = ui::kAccent; break;  // финиш
      default: break;                           // ожидание
    }
    ui::drawBadge(rt, font, 28, y + 5, stateColor, roomStateName(room.state));

    // Название и номер.
    rt.draw(ui::label(font, ui::clip(room.name, 20), 16, ui::kText, 120, y,
                      sel ? sf::Text::Bold : sf::Text::Regular));
    rt.draw(ui::label(font, "#" + std::to_string(room.id), 12, ui::kTextDim,
                      120, y + 22));

    // Игроки: цветные круги + ники.
    float px = 330;
    for (size_t pl_i = 0; pl_i < room.players.size(); ++pl_i) {
      const auto& pl = room.players[pl_i];
      sf::CircleShape c(7);
      c.setFillColor(sf::Color(pl.r, pl.g, pl.b));
      c.setOutlineThickness(1);
      c.setOutlineColor(sf::Color(0, 0, 0, 120));
      c.setPosition(sf::Vector2f(px, y + 7));
      rt.draw(c);
      rt.draw(ui::label(font, ui::clip(pl.nick, 12), 13, ui::kText, px + 18, y + 4));
      px += 140;
    }
    // Заполненность и зрители — справа.
    const bool full = room.players.size() >= maze::cfg::MAX_PLAYERS_ROOM;
    rt.draw(ui::label(font, std::to_string(room.players.size()) + "/" +
                                std::to_string(maze::cfg::MAX_PLAYERS_ROOM),
                      13, full ? ui::kWarn : ui::kGood,
                      App::FIELD_W - 138, y + 4));
    rt.draw(ui::label(font, "зр. " + std::to_string(room.spectators), 12,
                      ui::kTextDim, App::FIELD_W - 88, y + 5));
    y += 54;
  }

  // Подсказки управления.
  const float hintY = App::WINDOW_H - 134;
  ui::drawHLine(rt, 16, hintY - 14, App::FIELD_W - 32);
  rt.draw(ui::label(font,
                    "↑↓ — выбор    Enter — войти    S — зрителем    C — создать\n"
                    "T — чат    F2 — обновить    Esc — отключиться",
                    13, ui::kTextDim, 16, hintY));
}

void LobbyScreen::drawSidePanel(sf::RenderTarget& rt, const sf::Font& font) {
  const Session& s = app_.session();
  const float px = App::FIELD_W + 8;
  const float pw = App::WINDOW_W - App::FIELD_W - 16;

  // Панель рейтинга.
  const float topH = 40 + 26 * 10 + 10;
  ui::drawPanel(rt, font, px, 4, pw, topH, "РЕЙТИНГ");
  float y = 4 + 50;
  size_t i = 0;
  for (const auto& top : s.lobby.top) {
    if (i >= 10) break;
    // Медальные цвета первым трём.
    sf::Color rankColor = ui::kTextDim;
    if (i == 0) rankColor = ui::kGold;
    else if (i == 1) rankColor = sf::Color(200, 208, 224);
    else if (i == 2) rankColor = sf::Color(196, 148, 96);
    rt.draw(ui::label(font, std::to_string(i + 1) + ".", 14, rankColor, px + 12, y,
                      i < 3 ? sf::Text::Bold : sf::Text::Regular));
    rt.draw(ui::label(font, ui::clip(top.nick, 14), 14, ui::kText, px + 30, y));
    rt.draw(ui::label(font, std::to_string(top.wins), 14, rankColor, px + pw - 44, y));
    y += 26;
    ++i;
  }
  if (s.lobby.top.empty()) {
    rt.draw(ui::label(font, "пока пусто — победы появятся после раундов", 12,
                      ui::kTextDim, px + 12, y));
    y += 26;
  }

  // Панель чата лобби.
  const float cy0 = topH + 12;
  const float chatH = App::WINDOW_H - 34 - cy0 - 34;
  ui::drawPanel(rt, font, px, cy0, pw, chatH, "ЧАТ ЛОББИ");
  float cy = cy0 + 48;
  for (const ChatEntry* entry : s.chat.tail(static_cast<uint8_t>(maze::ChatScope::Lobby), 12)) {
    rt.draw(ui::label(font, ui::clip(entry->from, 12), 13, ui::kAccent, px + 12, cy));
    rt.draw(ui::label(font, ui::clip(entry->text, 26), 13, ui::kText, px + 108, cy));
    cy += 19;
    if (cy > cy0 + chatH - 30) break;
  }
  if (!chatMode_) {
    rt.draw(ui::label(font, "T — написать в чат", 12, ui::kTextDim, px + 12,
                      App::WINDOW_H - 60));
  }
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
