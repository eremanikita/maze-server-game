#pragma once
// Экран подключения: поля «адрес / порт / ник», Enter — подключиться,
// Tab/↑↓ — переключение полей. После WELCOME App переводит в лобби.
#include <string>

#include "../app.h"
#include "../ui.h"
#include "screen.h"

namespace client {

class ConnectScreen : public Screen {
 public:
  explicit ConnectScreen(App& app);

  void onEnter() override;
  void handleEvent(const sf::Event& e) override;
  void update(float dt) override;
  void draw(sf::RenderTarget& rt) override;

 private:
  void tryConnect();   // проверка полей и запрос подключения

  App& app_;
  static constexpr int kFieldCount = 3;
  int field_ = 0;                      // 0 — адрес, 1 — порт, 2 — ник
  std::string host_ = "127.0.0.1";
  std::string port_ = "1337";
  std::string nick_ = "Игрок";
  bool autoTried_ = false;             // автоподключение по --host уже запущено
  double blink_ = 0;
};

} // namespace client
