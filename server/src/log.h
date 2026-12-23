#pragma once
// Единая точка логирования сервера: stdout с меткой времени и fflush —
// логи видны на демонстрации в реальном времени.
#include <cstdarg>
#include <cstdio>
#include <ctime>

namespace srv {

// Печатает "[ЧЧ:ММ:СС] сообщение\n" в stdout и сбрасывает буфер.
#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 1, 2)))
#endif
inline void slog(const char* fmt, ...);
inline void slog(const char* fmt, ...) {
  std::time_t t = std::time(nullptr);
  std::tm tm{};
#ifdef _WIN32
  localtime_s(&tm, &t);    // порядок аргументов обратный localtime_r
#else
  localtime_r(&t, &tm);
#endif
  std::printf("[%02d:%02d:%02d] ", tm.tm_hour, tm.tm_min, tm.tm_sec);
  va_list ap;
  va_start(ap, fmt);
  std::vprintf(fmt, ap);
  va_end(ap);
  std::putchar('\n');
  std::fflush(stdout);
}

} // namespace srv
