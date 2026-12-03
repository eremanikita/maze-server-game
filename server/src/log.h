#pragma once
// Единая точка логирования сервера: stdout с меткой времени и fflush —
// логи видны на демонстрации в реальном времени.
#include <cstdarg>
#include <cstdio>
#include <ctime>

namespace srv {

// Печатает "[ЧЧ:ММ:СС] сообщение\n" в stdout и сбрасывает буфер.
inline void slog(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
inline void slog(const char* fmt, ...) {
  std::time_t t = std::time(nullptr);
  std::tm tm{};
  localtime_r(&t, &tm);
  std::printf("[%02d:%02d:%02d] ", tm.tm_hour, tm.tm_min, tm.tm_sec);
  va_list ap;
  va_start(ap, fmt);
  std::vprintf(fmt, ap);
  va_end(ap);
  std::putchar('\n');
  std::fflush(stdout);
}

} // namespace srv
