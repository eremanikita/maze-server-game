#pragma once
// Игровой экран: поле (GameView), панель HUD справа (время/счёт/RTT),
// крупный отсчёт, баннер победителя (5 с), чат-оверлей, тосты ачивок (5 с),
// ввод WASD/стрелки → INPUT, Enter — чат комнаты, Esc — покинуть комнату.
#include <cstdint>

#include "../app.h"
#include "../game_view.h"
#include "../ui.h"
#include "screen.h"

namespace client {

class GameScreen : public Screen {
 public:
  explicit GameScreen(App& app);

  void onEnter() override;
  void handleEvent(const sf::Event& e) override;
  void update(float dt) override;
  void draw(sf::RenderTarget& rt) override;

 private:
  void recomputeInput();   // опрос зажатых клавиш → направление
  void drawPanel(sf::RenderTarget& rt, const sf::Font& font, const Session& s);
  void drawCountdown(sf::RenderTarget& rt, const sf::Font& font, const Session& s);
  void drawWinnerBanner(sf::RenderTarget& rt, const sf::Font& font, const Session& s);
  void drawChatOverlay(sf::RenderTarget& rt, const sf::Font& font, const Session& s);
  void drawToasts(sf::RenderTarget& rt, const sf::Font& font, const Session& s);
  void drawChatInput(sf::RenderTarget& rt, const sf::Font& font);

  App& app_;
  GameView view_;
  ui::TextInput chatInput_;
  bool chatMode_ = false;
  double blink_ = 0;
  uint32_t seenRoundVersion_ = 0;   // для пересборки вида на новый раунд
  uint32_t seenStateVersion_ = 0;   // для применения STATE
};

} // namespace client
