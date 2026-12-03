#pragma once
// Экран лобби: список комнат (↑↓ — выбор, J — войти игроком, S — зрителем,
// C — создать), top-scores, чат лобби (Enter — ввод, F2 — обновить,
// Esc — отключиться).
#include <cstdint>

#include "../app.h"
#include "../ui.h"
#include "screen.h"

namespace client {

class LobbyScreen : public Screen {
 public:
  explicit LobbyScreen(App& app);

  void onEnter() override;
  void handleEvent(const sf::Event& e) override;
  void update(float dt) override;
  void draw(sf::RenderTarget& rt) override;

 private:
  void drawRooms(sf::RenderTarget& rt, const sf::Font& font);
  void drawSidePanel(sf::RenderTarget& rt, const sf::Font& font);
  void drawRoomDialog(sf::RenderTarget& rt, const sf::Font& font);
  void sendLobbyChat();   // Enter в режиме чата

  App& app_;
  int selected_ = 0;          // индекс выбранной комнаты
  bool chatMode_ = false;     // ввод сообщения чата
  ui::TextInput chatInput_;
  bool createMode_ = false;   // ввод названия новой комнаты
  ui::TextInput roomNameInput_;
  double blink_ = 0;
  double lastRefresh_ = 0;    // автопериод REFRESH_LOBBY
};

} // namespace client
