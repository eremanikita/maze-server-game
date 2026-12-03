// Разбор аргументов командной строки maze_bot.
#include "cli.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>

namespace bot {

namespace {

// Разбор беззнакового целого из строки. false — не число/выход за диапазон.
bool parse_uint(const char* s, unsigned long long max, unsigned long long& out) {
  if (s == nullptr || *s == '\0') return false;
  errno = 0;
  char* end = nullptr;
  unsigned long long v = std::strtoull(s, &end, 10);
  if (errno != 0 || end == nullptr || *end != '\0') return false;
  if (v > max) return false;
  out = v;
  return true;
}

// Длина строки в байтах UTF-8 (std::string::size — уже байты).
size_t byte_len(const std::string& s) { return s.size(); }

} // namespace

std::string usage_text() {
  return
      "maze_bot — headless-бот-игрок «Сетевой лабиринт» (протокол v1)\n"
      "\n"
      "Использование:\n"
      "  maze_bot --nick НИК [ПАРАМЕТРЫ]\n"
      "\n"
      "Параметры:\n"
      "  --host HOST         адрес сервера (по умолчанию 127.0.0.1)\n"
      "  --port PORT         TCP-порт сервера (по умолчанию 1337)\n"
      "  --udp-port PORT     UDP-порт сервера (по умолчанию равен --port)\n"
      "  --nick НИК          ник игрока, обязателен (2..64 байта UTF-8)\n"
      "  --action ДЕЙСТВИЕ   create (по умолчанию) или join\n"
      "  --room-id ID        id комнаты при --action join; без него — авто-подбор\n"
      "                      первой комнаты со свободным слотом из LOBBY_SYNC\n"
      "  --spectator         войти зрителем (без отправки INPUT)\n"
      "  --rounds N          сыграть N раундов и выйти (по умолчанию 3)\n"
      "  --timeout-sec SEC   общий таймаут работы в секундах (по умолчанию 120)\n"
      "  --help              показать эту справку\n"
      "\n"
      "Выход: 0 — сыграно N раундов (или таймаут после сыгранных раундов),\n"
      "       1 — ошибка либо таймаут без единого сыгранного раунда.\n"
      "\n"
      "stdout — только структурированный лог (EVENT/STATE/RESULT/ACHIEVEMENT/BYE),\n"
      "диагностика пишется в stderr.\n";
}

bool parse_options(int argc, char** argv, Options& out, std::string& err, bool& help) {
  help = false;
  err.clear();
  bool port_given = false;
  bool udp_port_given = false;

  for (int i = 1; i < argc; ++i) {
    const char* a = argv[i];
    auto need_value = [&](const char*& v) -> bool {
      if (i + 1 >= argc) {
        err = std::string("у параметра ") + a + " не хватает значения";
        return false;
      }
      v = argv[++i];
      return true;
    };

    if (std::strcmp(a, "--help") == 0 || std::strcmp(a, "-h") == 0) {
      help = true;
      return false;
    } else if (std::strcmp(a, "--host") == 0) {
      const char* v = nullptr;
      if (!need_value(v)) return false;
      out.host = v;
      if (out.host.empty()) { err = "--host: пустой адрес"; return false; }
    } else if (std::strcmp(a, "--port") == 0) {
      const char* v = nullptr;
      if (!need_value(v)) return false;
      unsigned long long p = 0;
      if (!parse_uint(v, 65535, p) || p == 0) { err = "--port: ожидается порт 1..65535"; return false; }
      out.port = static_cast<uint16_t>(p);
      port_given = true;
    } else if (std::strcmp(a, "--udp-port") == 0) {
      const char* v = nullptr;
      if (!need_value(v)) return false;
      unsigned long long p = 0;
      if (!parse_uint(v, 65535, p) || p == 0) { err = "--udp-port: ожидается порт 1..65535"; return false; }
      out.udpPort = static_cast<uint16_t>(p);
      udp_port_given = true;
    } else if (std::strcmp(a, "--nick") == 0) {
      const char* v = nullptr;
      if (!need_value(v)) return false;
      out.nick = v;
    } else if (std::strcmp(a, "--action") == 0) {
      const char* v = nullptr;
      if (!need_value(v)) return false;
      if (std::strcmp(v, "create") == 0) out.action = Action::Create;
      else if (std::strcmp(v, "join") == 0) out.action = Action::Join;
      else { err = "--action: ожидается create или join"; return false; }
    } else if (std::strcmp(a, "--room-id") == 0) {
      const char* v = nullptr;
      if (!need_value(v)) return false;
      unsigned long long r = 0;
      if (!parse_uint(v, 0xFFFFFFFFull, r)) { err = "--room-id: ожидается число"; return false; }
      out.roomId = static_cast<uint32_t>(r);
    } else if (std::strcmp(a, "--spectator") == 0) {
      out.spectator = true;
    } else if (std::strcmp(a, "--rounds") == 0) {
      const char* v = nullptr;
      if (!need_value(v)) return false;
      unsigned long long r = 0;
      if (!parse_uint(v, 100000, r) || r == 0) { err = "--rounds: ожидается число >= 1"; return false; }
      out.rounds = static_cast<int>(r);
    } else if (std::strcmp(a, "--timeout-sec") == 0) {
      const char* v = nullptr;
      if (!need_value(v)) return false;
      unsigned long long t = 0;
      if (!parse_uint(v, 86400ull, t) || t == 0) { err = "--timeout-sec: ожидается число >= 1"; return false; }
      out.timeoutSec = static_cast<int>(t);
    } else {
      err = std::string("неизвестный параметр: ") + a;
      return false;
    }
  }

  // UDP-порт по умолчанию совпадает с TCP-портом сервера.
  if (!udp_port_given && port_given) out.udpPort = out.port;

  if (out.nick.empty()) {
    err = "--nick обязателен (см. --help)";
    return false;
  }
  if (byte_len(out.nick) < 2 || byte_len(out.nick) > 64) {
    err = "--nick: длина должна быть 2..64 байт UTF-8";
    return false;
  }
  // --action join без --room-id (или с 0) — авто-подбор комнаты по LOBBY_SYNC.
  return true;
}

} // namespace bot
