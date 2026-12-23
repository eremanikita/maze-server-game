// Точка входа maze_bot: разбор CLI и запуск бота.
#include <cstdio>

#include "bot.hpp"

#include "maze/net.h"
#include "cli.hpp"

int main(int argc, char** argv) {
  bot::Options opt;
  std::string err;
  bool help = false;

  if (!bot::parse_options(argc, argv, opt, err, help)) {
    if (help) {
      std::fputs(bot::usage_text().c_str(), stdout);
      std::fflush(stdout);
      return 0;   // --help
    }
    std::fprintf(stderr, "maze_bot: %s\n\n%s", err.c_str(), bot::usage_text().c_str());
    return 1;    // ошибка аргументов
  }

  // Сокеты: WSAStartup на Windows (на POSIX — no-op).
  std::string sock_err;
  if (!maze::net::init(sock_err)) {
    std::fprintf(stderr, "maze_bot: сокеты недоступны: %s\n", sock_err.c_str());
    return 1;
  }

  bot::Bot runner(opt);
  return runner.run();
}
