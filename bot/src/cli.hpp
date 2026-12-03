#pragma once
// CLI бота maze_bot: параметры и разбор аргументов командной строки.
#include <cstdint>
#include <string>

namespace bot {

// Что делает бот сразу после HELLO.
enum class Action { Create, Join };

struct Options {
  std::string host = "127.0.0.1";
  uint16_t port = 1337;        // TCP-порт сервера
  uint16_t udpPort = 1337;     // UDP-порт сервера (по умолчанию = TCP-порту)
  std::string nick;            // ник игрока, обязателен (2..64 байта UTF-8)
  Action action = Action::Create;
  uint32_t roomId = 0;         // при join: 0 — авто-подбор по LOBBY_SYNC
  bool spectator = false;      // вход зрителем (без INPUT)
  int rounds = 3;              // сколько раундов сыграть до выхода
  int timeoutSec = 120;        // общий таймаут работы бота
};

// Текст --help.
std::string usage_text();

// Разбор argv. false — ошибка в аргументах (описание в err) или вызван --help
// (help=true, err пуст).
bool parse_options(int argc, char** argv, Options& out, std::string& err, bool& help);

} // namespace bot
