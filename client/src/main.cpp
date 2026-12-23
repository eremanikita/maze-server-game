// Точка входа maze_client: разбор ключей командной строки и запуск App.
// Режим --selftest N предназначен для CI без дисплея (xvfb-run):
// без --host — офлайн-рендер, с --host — полный сетевой сценарий.
#include <cstdio>
#include <cstdlib>
#include <string>

#include "app.h"

#include "maze/net.h"
#include "maze/version.h"

namespace {

void printUsage() {
  std::puts(
      "Maze Race — графический клиент «Сетевой лабиринт»\n"
      "\n"
      "Использование: maze_client [ключи]\n"
      "  --host HOST         адрес сервера (не задан — подключение с экрана)\n"
      "  --port PORT         TCP-порт сервера (по умолчанию 1337)\n"
      "  --udp-port PORT     UDP-порт сервера (по умолчанию 1337)\n"
      "  --nick NICK         ник игрока (2..64 байта)\n"
      "  --login LOG         логин аккаунта (вместе с --pass)\n"
      "  --pass PASS         пароль аккаунта\n"
      "  --room NAME         после подключения создать/войти в комнату NAME\n"
      "  --spectator         входить в комнату зрителем\n"
      "  --selftest N        самотест: N кадров; без --host — офлайн-рендер,\n"
      "                      с --host — сетевой сценарий; скриншот и выход\n"
      "  --screenshot PATH   путь скриншота самотеста\n"
      "                      (по умолчанию ./screenshots/maze_client_selftest.png)\n"
      "  --help              эта справка\n"
      "\n"
      "Управление в игре: WASD/стрелки — движение, Enter — чат, Esc — назад/выход.\n");
}

// Разбор беззнакового целого; false — не число или вне диапазона.
bool parseUint(const char* s, unsigned long long& out) {
  if (s == nullptr || *s == '\0') return false;
  unsigned long long v = 0;
  for (const char* p = s; *p != '\0'; ++p) {
    if (*p < '0' || *p > '9') return false;
    v = v * 10 + static_cast<unsigned long long>(*p - '0');
    if (v > 1000000000ULL) return false;
  }
  out = v;
  return true;
}

} // namespace

int main(int argc, char** argv) {
  client::App::Options opts;
  bool selftestGiven = false;

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    auto value = [&](const char* name) -> const char* {
      if (i + 1 >= argc) {
        std::fprintf(stderr, "maze_client: ключу %s нужно значение\n", name);
        std::exit(2);
      }
      return argv[++i];
    };

    if (arg == "--help" || arg == "-h") {
      printUsage();
      return 0;
    } else if (arg == "--host") {
      opts.host = value("--host");
    } else if (arg == "--port") {
      const char* s = value("--port");
      unsigned long long v = 0;
      if (!parseUint(s, v) || v == 0 || v > 65535) {
        std::fprintf(stderr, "maze_client: неверный --port «%s»\n", s);
        return 2;
      }
      opts.port = static_cast<uint16_t>(v);
    } else if (arg == "--udp-port") {
      const char* s = value("--udp-port");
      unsigned long long v = 0;
      if (!parseUint(s, v) || v == 0 || v > 65535) {
        std::fprintf(stderr, "maze_client: неверный --udp-port «%s»\n", s);
        return 2;
      }
      opts.udpPort = static_cast<uint16_t>(v);
    } else if (arg == "--nick") {
      opts.nick = value("--nick");
    } else if (arg == "--login") {
      opts.login = value("--login");
    } else if (arg == "--pass") {
      opts.pass = value("--pass");
    } else if (arg == "--room") {
      opts.room = value("--room");
    } else if (arg == "--spectator") {
      opts.spectator = true;
    } else if (arg == "--selftest") {
      const char* s = value("--selftest");
      unsigned long long v = 0;
      if (!parseUint(s, v) || v > 100000) {
        std::fprintf(stderr, "maze_client: неверный --selftest «%s»\n", s);
        return 2;
      }
      opts.selftestFrames = static_cast<int>(v);
      selftestGiven = true;
    } else if (arg == "--screenshot") {
      opts.screenshotPath = value("--screenshot");
    } else {
      std::fprintf(stderr, "maze_client: неизвестный ключ «%s»\n", arg.c_str());
      printUsage();
      return 2;
    }
  }

  if (opts.login.empty() != opts.pass.empty()) {
    std::fprintf(stderr, "maze_client: --login и --pass задаются вместе\n");
    return 2;
  }
  if (!opts.nick.empty() &&
      (opts.nick.size() < 2 || opts.nick.size() > maze::cfg::MAX_NICK)) {
    std::fprintf(stderr, "maze_client: ник должен быть 2..%zu байт\n", maze::cfg::MAX_NICK);
    return 2;
  }
  if (!selftestGiven) opts.selftestFrames = -1;
  if (opts.screenshotPath.empty()) opts.screenshotPath = "screenshots/maze_client_selftest.png";
  // Ник по умолчанию для сетевого самотеста (требуется HELLO).
  if (opts.selftestFrames >= 0 && !opts.host.empty() && opts.nick.empty()) {
    opts.nick = "selftester";
  }

  // Сокеты: WSAStartup на Windows (на POSIX — no-op).
  std::string sock_err;
  if (!maze::net::init(sock_err)) {
    std::fprintf(stderr, "maze_client: сокеты недоступны: %s\n", sock_err.c_str());
    return 1;
  }

  client::App app(opts);
  return app.run();
}
