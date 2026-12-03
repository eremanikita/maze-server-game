#pragma once
// Типы сообщений, структуры и кодирование протокола v1 (docs/PROTOCOL.md).
#include <cstdint>
#include <string>
#include <vector>

#include "maze/util.h"
#include "maze/version.h"

namespace maze {

// ---------- Типы сообщений ----------
enum class Msg : uint8_t {
  // TCP: клиент → сервер
  Hello = 0x01, Register = 0x02, Login = 0x03, CreateRoom = 0x04,
  JoinRoom = 0x05, LeaveRoom = 0x06, ChatSend = 0x07, RefreshLobby = 0x08,
  Ping = 0x09,
  // UDP: клиент → сервер
  UdpBind = 0x0A, Input = 0x0B,
  // TCP: сервер → клиент
  Welcome = 0x81, Error = 0x82, LobbySync = 0x83, RoomJoined = 0x84,
  RoomLeft = 0x85, RoomUpdate = 0x86, RoundStart = 0x87, RoundEnd = 0x88,
  ChatMsg = 0x89, Achievement = 0x8A, Pong = 0x8B, Bye = 0x8C,
  // UDP: сервер → клиент
  State = 0xC0,
};

constexpr uint8_t NO_WINNER = 0xFF;   // победителя нет (ROUND_END)

enum class RoomState : uint8_t { Waiting = 0, Countdown = 1, Racing = 2, Finished = 3 };
enum class RoundPhase : uint8_t { Countdown = 0, Racing = 1, Finished = 2 };
enum class Role : uint8_t { Player = 0, Spectator = 1 };
enum class ChatScope : uint8_t { Lobby = 0, Room = 1 };
enum class LeaveReason : uint8_t { Self = 0, ServerClosed = 1 };

enum class Err : uint8_t {
  BadProto = 1, NickTaken = 2, RoomFull = 3, NotInRoom = 4, BadLogin = 5,
  AlreadyAuth = 6, NoRoom = 7, BadMsg = 8, TooMany = 9, WrongState = 10,
};

// ---------- Общие структуры ----------
struct PlayerInfo {
  uint32_t id = 0;
  std::string nick;
  uint8_t r = 0, g = 0, b = 0;
  uint16_t wins = 0;
};

struct RoomInfo {
  uint32_t id = 0;
  std::string name;
  uint8_t state = 0;                 // RoomState
  std::vector<PlayerInfo> players;   // только игроки (не зрители)
  uint8_t spectators = 0;
};

struct TopScore {
  std::string nick;
  uint32_t wins = 0;
};

struct RoundPlayerStart {
  uint32_t id = 0;
  uint8_t r = 0, g = 0, b = 0;
  uint16_t x = 0, y = 0;             // сантиметки
};

struct RoundResultRow {
  uint32_t id = 0;
  uint16_t wins = 0;
};

struct StatePlayer {
  uint32_t id = 0;
  int16_t x = 0, y = 0;              // сантиметки
  uint8_t moving = 0;                // 1 — есть ввод направления
};

// ---------- Сообщения ----------
struct MHello        { uint8_t proto = 0; std::string nick; };
struct MRegister     { std::string login, pass; };
struct MLogin        { std::string login, pass; };
struct MCreateRoom   { std::string name; };
struct MJoinRoom     { uint32_t room = 0; uint8_t role = 0; };
struct MLeaveRoom    {};
struct MChatSend     { uint8_t scope = 0; std::string text; };
struct MRefreshLobby {};
struct MPing         { uint32_t t = 0; };
struct MUdpBind      { uint64_t token = 0; };
struct MInput        { int8_t dx = 0, dy = 0; };

struct MWelcome      { uint8_t proto = 0; uint32_t connId = 0; uint64_t token = 0;
                       uint8_t authed = 0; std::string serverName, motd; };
struct MError        { uint8_t code = 0; std::string text; };
struct MLobbySync    { std::vector<RoomInfo> rooms; std::vector<TopScore> top; };
struct MRoomJoined   { uint32_t room = 0; uint8_t role = 0; uint32_t selfId = 0;
                       std::vector<PlayerInfo> players; uint8_t spectators = 0; };
struct MRoomLeft     { uint32_t room = 0; uint8_t reason = 0; };
struct MRoomUpdate   { uint32_t room = 0; uint8_t state = 0;
                       std::vector<PlayerInfo> players; uint8_t spectators = 0; };
struct MRoundStart   { uint32_t round = 0; uint8_t mw = 0, mh = 0; Buffer bits;
                       uint32_t countdownMs = 0; std::vector<RoundPlayerStart> players;
                       uint16_t exitX = 0, exitY = 0; };
struct MRoundEnd     { uint32_t round = 0; uint8_t winner = NO_WINNER;
                       uint32_t durationMs = 0; std::vector<RoundResultRow> rows; };
struct MChatMsg      { uint8_t scope = 0; std::string from, text; };
struct MAchievement  { std::string id, title, desc; };
struct MPong         { uint32_t t = 0; };
struct MBye          { uint8_t reason = 0; };
struct MState        { uint32_t seq = 0, round = 0; uint8_t phase = 0;
                       uint32_t roundTimeMs = 0; std::vector<StatePlayer> players; };

// ---------- Кодирование полезной нагрузки (без заголовка кадра) ----------
Buffer encode(const MHello&);
Buffer encode(const MRegister&);
Buffer encode(const MLogin&);
Buffer encode(const MCreateRoom&);
Buffer encode(const MJoinRoom&);
Buffer encode(const MLeaveRoom&);
Buffer encode(const MChatSend&);
Buffer encode(const MRefreshLobby&);
Buffer encode(const MPing&);
Buffer encode(const MUdpBind&);
Buffer encode(const MInput&);
Buffer encode(const MWelcome&);
Buffer encode(const MError&);
Buffer encode(const MLobbySync&);
Buffer encode(const MRoomJoined&);
Buffer encode(const MRoomLeft&);
Buffer encode(const MRoomUpdate&);
Buffer encode(const MRoundStart&);
Buffer encode(const MRoundEnd&);
Buffer encode(const MChatMsg&);
Buffer encode(const MAchievement&);
Buffer encode(const MPong&);
Buffer encode(const MBye&);
Buffer encode(const MState&);

// Декодирование полезной нагрузки. false — некорректные байты.
bool decode(const uint8_t* p, size_t n, MHello& out);
bool decode(const uint8_t* p, size_t n, MRegister& out);
bool decode(const uint8_t* p, size_t n, MLogin& out);
bool decode(const uint8_t* p, size_t n, MCreateRoom& out);
bool decode(const uint8_t* p, size_t n, MJoinRoom& out);
bool decode(const uint8_t* p, size_t n, MLeaveRoom& out);
bool decode(const uint8_t* p, size_t n, MChatSend& out);
bool decode(const uint8_t* p, size_t n, MRefreshLobby& out);
bool decode(const uint8_t* p, size_t n, MPing& out);
bool decode(const uint8_t* p, size_t n, MUdpBind& out);
bool decode(const uint8_t* p, size_t n, MInput& out);
bool decode(const uint8_t* p, size_t n, MWelcome& out);
bool decode(const uint8_t* p, size_t n, MError& out);
bool decode(const uint8_t* p, size_t n, MLobbySync& out);
bool decode(const uint8_t* p, size_t n, MRoomJoined& out);
bool decode(const uint8_t* p, size_t n, MRoomLeft& out);
bool decode(const uint8_t* p, size_t n, MRoomUpdate& out);
bool decode(const uint8_t* p, size_t n, MRoundStart& out);
bool decode(const uint8_t* p, size_t n, MRoundEnd& out);
bool decode(const uint8_t* p, size_t n, MChatMsg& out);
bool decode(const uint8_t* p, size_t n, MAchievement& out);
bool decode(const uint8_t* p, size_t n, MPong& out);
bool decode(const uint8_t* p, size_t n, MBye& out);
bool decode(const uint8_t* p, size_t n, MState& out);

// ---------- Кадрирование ----------
// TCP-кадр: [u16 длина нагрузки][u8 тип][нагрузка].
Buffer frame(Msg type, const Buffer& payload);

// UDP-датаграмма: [u8 тип][нагрузка].
Buffer dgram(Msg type, const Buffer& payload);

struct Frame {
  Msg type = static_cast<Msg>(0);
  Buffer payload;
};

// Накопитель TCP-потока: feed() добавляет принятые байты, next() выдаёт кадры.
// При превышении MAX_PAYLOAD или отрицательной длине переходит в broken().
class FrameAccumulator {
 public:
  void feed(const uint8_t* data, size_t n);
  // Достаёт следующий готовый кадр; false — кадров пока нет.
  bool next(Frame& out);
  bool broken() const { return broken_; }
  void reset();
 private:
  Buffer buf_;
  bool broken_ = false;
};

// Разбор одной UDP-датаграммы. false — битая/пустая.
bool parse_dgram(const uint8_t* data, size_t n, Frame& out);

} // namespace maze
