// Точка входа maze_server: разбор аргументов CLI, подготовка каталога данных,
// запуск event loop (см. game_server.h).
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

#include "game_server.h"
#include "log.h"
#include "maze/version.h"

namespace {

// Печать справки.
void print_usage(const char* argv0) {
  std::printf(
      "Сетевой лабиринт (Maze Race) — сервер\n"
      "Использование: %s [ОПЦИИ]\n"
      "Опции:\n"
      "  --port N        TCP-порт (по умолчанию %u)\n"
      "  --udp-port N    UDP-порт (по умолчанию %u)\n"
      "  --data-dir DIR  каталог данных: users.db, top_scores.txt, achievements.txt\n"
      "                  (по умолчанию ./data, создаётся при старте)\n"
      "  --name NAME     имя сервера в WELCOME (по умолчанию MazeRace)\n"
      "  --motd TEXT     сообщение дня в WELCOME\n"
      "  --help          эта справка\n",
      argv0, maze::cfg::DEFAULT_TCP_PORT, maze::cfg::DEFAULT_UDP_PORT);
}

// Разбор аргументов; false — помощь напечатана или ошибка (завершаемся).
bool parse_args(int argc, char** argv, srv::Options& opt) {
  opt.tcp_port = maze::cfg::DEFAULT_TCP_PORT;
  opt.udp_port = maze::cfg::DEFAULT_UDP_PORT;
  opt.data_dir = "./data";
  opt.name = "MazeRace";
  opt.motd = "Добро пожаловать в «Сетевой лабиринт»! Гонка начнётся, когда соберутся двое.";
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto next = [&](const char* what) -> std::string {
      if (i + 1 >= argc) {
        srv::slog("[server] опция %s требует значение", what);
        return {};
      }
      return argv[++i];
    };
    if (a == "--help" || a == "-h") {
      print_usage(argv[0]);
      return false;
    }
    if (a == "--port") {
      std::string v = next("--port");
      if (v.empty()) return false;
      opt.tcp_port = static_cast<uint16_t>(std::strtoul(v.c_str(), nullptr, 10));
    } else if (a == "--udp-port") {
      std::string v = next("--udp-port");
      if (v.empty()) return false;
      opt.udp_port = static_cast<uint16_t>(std::strtoul(v.c_str(), nullptr, 10));
    } else if (a == "--data-dir") {
      std::string v = next("--data-dir");
      if (v.empty()) return false;
      opt.data_dir = v;
    } else if (a == "--name") {
      std::string v = next("--name");
      if (v.empty()) return false;
      opt.name = v;
    } else if (a == "--motd") {
      std::string v = next("--motd");
      if (v.empty()) return false;
      opt.motd = v;
    } else {
      srv::slog("[server] неизвестная опция: %s (см. --help)", a.c_str());
      return false;
    }
  }
  return true;
}

} // namespace

int main(int argc, char** argv) {
  srv::Options opt;
  if (!parse_args(argc, argv, opt)) return 0;
  // Сокеты: WSAStartup на Windows (на POSIX — no-op).
  std::string sock_err;
  if (!maze::net::init(sock_err)) {
    srv::slog("[server] сокеты недоступны: %s", sock_err.c_str());
    return 1;
  }
  // Каталог данных создаётся при старте (std::filesystem).
  std::error_code ec;
  std::filesystem::create_directories(opt.data_dir, ec);
  if (ec) {
    srv::slog("[server] не удалось создать каталог данных %s: %s", opt.data_dir.c_str(),
         ec.message().c_str());
    return 1;
  }
  srv::GameServer server(opt);
  return server.run();
}
