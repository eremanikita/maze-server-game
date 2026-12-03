#pragma once
// Общие константы протокола и игры (см. docs/PROTOCOL.md).
#include <cstdint>
#include <cstddef>

namespace maze::cfg {

inline constexpr uint8_t  PROTO_VERSION    = 1;
inline constexpr uint16_t DEFAULT_TCP_PORT = 1337;
inline constexpr uint16_t DEFAULT_UDP_PORT = 1337;   // тот же номер, другой протокол

// Симуляция
inline constexpr int    TICK_HZ         = 30;        // тиков симуляции/сек
inline constexpr double TICK_DT         = 1.0 / TICK_HZ;
inline constexpr int    STATE_HZ        = 30;        // кадров STATE/сек (UDP)
inline constexpr int    INPUT_RATE_MAX  = 100;       // INPUT/сек на игрока

// Правила игры
inline constexpr double PLAYER_SPEED    = 4.5;       // клеток/сек
inline constexpr double PLAYER_RADIUS   = 0.35;      // клеток
inline constexpr double WIN_RADIUS      = 0.5;       // до центра клетки выхода
inline constexpr uint32_t COUNTDOWN_MS  = 3000;      // отсчёт перед стартом
inline constexpr uint32_t FINISHED_MS   = 5000;      // пауза после финиша
inline constexpr int    MAZE_W          = 21;        // нечётное
inline constexpr int    MAZE_H          = 15;        // нечётное
inline constexpr double MAZE_BRAID      = 0.10;      // доля доп. проломов стен
inline constexpr size_t MAX_PLAYERS_ROOM = 2;        // игроков в комнате (зрителей сколь угодно)
inline constexpr uint32_t SPEEDRUN_MS   = 15000;     // ачивка «Спринтер»
inline constexpr uint32_t HAT_TRICK     = 3;         // ачивка «Хет-трик»
inline constexpr uint32_t MARATHON_RUNDS = 10;       // ачивка «Марафонец»

// Лимиты протокола
inline constexpr size_t MAX_PAYLOAD = 4096;          // байт нагрузки TCP-кадра
inline constexpr size_t MAX_DGRAM   = 1400;          // байт UDP-датаграммы
inline constexpr size_t MAX_STR     = 256;           // байт в строке протокола
inline constexpr size_t MAX_ROOMS   = 32;
inline constexpr size_t MAX_CONNS   = 128;
inline constexpr size_t MAX_CHAT_LEN = 200;
inline constexpr size_t MAX_ROOM_NAME = 32;
inline constexpr size_t MAX_NICK     = 64;
inline constexpr size_t MAX_LOGIN    = 32;
inline constexpr size_t MAX_PASS     = 64;

// Палитра игроков (порядок выдачи — по слоту в комнате)
struct PlayerColor { uint8_t r, g, b; };
inline constexpr PlayerColor PLAYER_PALETTE[] = {
    {206, 62, 62},    // игрок 0 — красный
    {62, 96, 222},    // игрок 1 — синий
};

} // namespace maze::cfg
