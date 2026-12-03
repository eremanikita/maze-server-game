// Точка входа maze_bot: разбор CLI и запуск бота.
#include <cstdio>

#include "bot.hpp"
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

  bot::Bot runner(opt);
  return runner.run();
}
