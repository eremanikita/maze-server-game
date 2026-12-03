// Реализация кодирования/декодирования сообщений протокола v1 (docs/PROTOCOL.md).
#include "maze/protocol.h"

namespace maze {

namespace {

// Лимиты количества элементов при декодировании — защита от мусора.
constexpr size_t kMaxPlayersField = 4;    // в поле «игроки» (по протоколу ≤ 2)
constexpr size_t kMaxRoomsField = 64;     // комнат в LOBBY_SYNC
constexpr size_t kMaxTopField = 20;       // строк top-scores
constexpr size_t kMaxMazeDim = 64;        // клеток по каждой стороне

void write_player(Writer& w, const PlayerInfo& p) {
  w.u32(p.id);
  w.str(p.nick);
  w.u8(p.r);
  w.u8(p.g);
  w.u8(p.b);
  w.u16(p.wins);
}

bool read_player(Reader& r, PlayerInfo& p) {
  p.id = r.u32();
  p.nick = r.str(cfg::MAX_NICK);
  p.r = r.u8();
  p.g = r.u8();
  p.b = r.u8();
  p.wins = r.u16();
  return r.ok;
}

void write_room(Writer& w, const RoomInfo& room) {
  w.u32(room.id);
  w.str(room.name);
  w.u8(room.state);
  w.u8(static_cast<uint8_t>(room.players.size()));
  for (const auto& p : room.players) write_player(w, p);
  w.u8(room.spectators);
}

bool read_room(Reader& r, RoomInfo& room) {
  room.id = r.u32();
  room.name = r.str(cfg::MAX_ROOM_NAME);
  room.state = r.u8();
  uint8_t cnt = r.u8();
  if (!r.ok || cnt > kMaxPlayersField) {
    r.ok = false;
    return false;
  }
  room.players.clear();
  for (uint8_t i = 0; i < cnt && r.ok; ++i) {
    PlayerInfo p;
    if (!read_player(r, p)) return false;
    room.players.push_back(std::move(p));
  }
  room.spectators = r.u8();
  return r.ok;
}

} // namespace

// ---------- Клиент → сервер (TCP) ----------

Buffer encode(const MHello& m) {
  Buffer b;
  Writer w(b);
  w.u8(m.proto);
  w.str(m.nick);
  return b;
}
bool decode(const uint8_t* p, size_t n, MHello& out) {
  Reader r(p, n);
  out.proto = r.u8();
  out.nick = r.str(cfg::MAX_NICK);
  return r.ok && r.remaining() == 0;
}

Buffer encode(const MRegister& m) {
  Buffer b;
  Writer w(b);
  w.str(m.login);
  w.str(m.pass);
  return b;
}
bool decode(const uint8_t* p, size_t n, MRegister& out) {
  Reader r(p, n);
  out.login = r.str(cfg::MAX_LOGIN);
  out.pass = r.str(cfg::MAX_PASS);
  return r.ok && r.remaining() == 0;
}

Buffer encode(const MLogin& m) {
  Buffer b;
  Writer w(b);
  w.str(m.login);
  w.str(m.pass);
  return b;
}
bool decode(const uint8_t* p, size_t n, MLogin& out) {
  Reader r(p, n);
  out.login = r.str(cfg::MAX_LOGIN);
  out.pass = r.str(cfg::MAX_PASS);
  return r.ok && r.remaining() == 0;
}

Buffer encode(const MCreateRoom& m) {
  Buffer b;
  Writer w(b);
  w.str(m.name);
  return b;
}
bool decode(const uint8_t* p, size_t n, MCreateRoom& out) {
  Reader r(p, n);
  out.name = r.str(cfg::MAX_ROOM_NAME);
  return r.ok && r.remaining() == 0;
}

Buffer encode(const MJoinRoom& m) {
  Buffer b;
  Writer w(b);
  w.u32(m.room);
  w.u8(m.role);
  return b;
}
bool decode(const uint8_t* p, size_t n, MJoinRoom& out) {
  Reader r(p, n);
  out.room = r.u32();
  out.role = r.u8();
  return r.ok && r.remaining() == 0;
}

Buffer encode(const MLeaveRoom&) { return {}; }
bool decode(const uint8_t*, size_t n, MLeaveRoom&) { return n == 0; }

Buffer encode(const MChatSend& m) {
  Buffer b;
  Writer w(b);
  w.u8(m.scope);
  w.str(m.text);
  return b;
}
bool decode(const uint8_t* p, size_t n, MChatSend& out) {
  Reader r(p, n);
  out.scope = r.u8();
  out.text = r.str(cfg::MAX_CHAT_LEN);
  return r.ok && r.remaining() == 0;
}

Buffer encode(const MRefreshLobby&) { return {}; }
bool decode(const uint8_t*, size_t n, MRefreshLobby&) { return n == 0; }

Buffer encode(const MPing& m) {
  Buffer b;
  Writer w(b);
  w.u32(m.t);
  return b;
}
bool decode(const uint8_t* p, size_t n, MPing& out) {
  Reader r(p, n);
  out.t = r.u32();
  return r.ok && r.remaining() == 0;
}

// ---------- Клиент → сервер (UDP) ----------

Buffer encode(const MUdpBind& m) {
  Buffer b;
  Writer w(b);
  w.u64(m.token);
  return b;
}
bool decode(const uint8_t* p, size_t n, MUdpBind& out) {
  Reader r(p, n);
  out.token = r.u64();
  return r.ok && r.remaining() == 0;
}

Buffer encode(const MInput& m) {
  Buffer b;
  Writer w(b);
  w.i8(m.dx);
  w.i8(m.dy);
  return b;
}
bool decode(const uint8_t* p, size_t n, MInput& out) {
  Reader r(p, n);
  out.dx = r.i8();
  out.dy = r.i8();
  return r.ok && r.remaining() == 0;
}

// ---------- Сервер → клиент (TCP) ----------

Buffer encode(const MWelcome& m) {
  Buffer b;
  Writer w(b);
  w.u8(m.proto);
  w.u32(m.connId);
  w.u64(m.token);
  w.u8(m.authed);
  w.str(m.serverName);
  w.str(m.motd);
  return b;
}
bool decode(const uint8_t* p, size_t n, MWelcome& out) {
  Reader r(p, n);
  out.proto = r.u8();
  out.connId = r.u32();
  out.token = r.u64();
  out.authed = r.u8();
  out.serverName = r.str(cfg::MAX_STR);
  out.motd = r.str(cfg::MAX_STR);
  return r.ok && r.remaining() == 0;
}

Buffer encode(const MError& m) {
  Buffer b;
  Writer w(b);
  w.u8(m.code);
  w.str(m.text);
  return b;
}
bool decode(const uint8_t* p, size_t n, MError& out) {
  Reader r(p, n);
  out.code = r.u8();
  out.text = r.str(cfg::MAX_STR);
  return r.ok && r.remaining() == 0;
}

Buffer encode(const MLobbySync& m) {
  Buffer b;
  Writer w(b);
  w.u8(static_cast<uint8_t>(m.rooms.size()));
  for (const auto& room : m.rooms) write_room(w, room);
  w.u8(static_cast<uint8_t>(m.top.size()));
  for (const auto& t : m.top) {
    w.str(t.nick);
    w.u32(t.wins);
  }
  return b;
}
bool decode(const uint8_t* p, size_t n, MLobbySync& out) {
  Reader r(p, n);
  uint8_t room_cnt = r.u8();
  if (!r.ok || room_cnt > kMaxRoomsField) {
    r.ok = false;
    return false;
  }
  out.rooms.clear();
  for (uint8_t i = 0; i < room_cnt && r.ok; ++i) {
    RoomInfo room;
    if (!read_room(r, room)) return false;
    out.rooms.push_back(std::move(room));
  }
  uint8_t top_cnt = r.u8();
  if (!r.ok || top_cnt > kMaxTopField) {
    r.ok = false;
    return false;
  }
  out.top.clear();
  for (uint8_t i = 0; i < top_cnt && r.ok; ++i) {
    TopScore t;
    t.nick = r.str(cfg::MAX_NICK);
    t.wins = r.u32();
    out.top.push_back(std::move(t));
  }
  return r.ok && r.remaining() == 0;
}

Buffer encode(const MRoomJoined& m) {
  Buffer b;
  Writer w(b);
  w.u32(m.room);
  w.u8(m.role);
  w.u32(m.selfId);
  w.u8(static_cast<uint8_t>(m.players.size()));
  for (const auto& p : m.players) write_player(w, p);
  w.u8(m.spectators);
  return b;
}
bool decode(const uint8_t* p, size_t n, MRoomJoined& out) {
  Reader r(p, n);
  out.room = r.u32();
  out.role = r.u8();
  out.selfId = r.u32();
  uint8_t cnt = r.u8();
  if (!r.ok || cnt > kMaxPlayersField) {
    r.ok = false;
    return false;
  }
  out.players.clear();
  for (uint8_t i = 0; i < cnt && r.ok; ++i) {
    PlayerInfo pi;
    if (!read_player(r, pi)) return false;
    out.players.push_back(std::move(pi));
  }
  out.spectators = r.u8();
  return r.ok && r.remaining() == 0;
}

Buffer encode(const MRoomLeft& m) {
  Buffer b;
  Writer w(b);
  w.u32(m.room);
  w.u8(m.reason);
  return b;
}
bool decode(const uint8_t* p, size_t n, MRoomLeft& out) {
  Reader r(p, n);
  out.room = r.u32();
  out.reason = r.u8();
  return r.ok && r.remaining() == 0;
}

Buffer encode(const MRoomUpdate& m) {
  Buffer b;
  Writer w(b);
  w.u32(m.room);
  w.u8(m.state);
  w.u8(static_cast<uint8_t>(m.players.size()));
  for (const auto& p : m.players) write_player(w, p);
  w.u8(m.spectators);
  return b;
}
bool decode(const uint8_t* p, size_t n, MRoomUpdate& out) {
  Reader r(p, n);
  out.room = r.u32();
  out.state = r.u8();
  uint8_t cnt = r.u8();
  if (!r.ok || cnt > kMaxPlayersField) {
    r.ok = false;
    return false;
  }
  out.players.clear();
  for (uint8_t i = 0; i < cnt && r.ok; ++i) {
    PlayerInfo pi;
    if (!read_player(r, pi)) return false;
    out.players.push_back(std::move(pi));
  }
  out.spectators = r.u8();
  return r.ok && r.remaining() == 0;
}

Buffer encode(const MRoundStart& m) {
  Buffer b;
  Writer w(b);
  w.u32(m.round);
  w.u8(m.mw);
  w.u8(m.mh);
  w.u16(static_cast<uint16_t>(m.bits.size()));
  w.raw(m.bits.data(), m.bits.size());
  w.u32(m.countdownMs);
  w.u8(static_cast<uint8_t>(m.players.size()));
  for (const auto& p : m.players) {
    w.u32(p.id);
    w.u8(p.r);
    w.u8(p.g);
    w.u8(p.b);
    w.u16(p.x);
    w.u16(p.y);
  }
  w.u16(m.exitX);
  w.u16(m.exitY);
  return b;
}
bool decode(const uint8_t* p, size_t n, MRoundStart& out) {
  Reader r(p, n);
  out.round = r.u32();
  out.mw = r.u8();
  out.mh = r.u8();
  uint16_t maze_len = r.u16();
  if (!r.ok || out.mw == 0 || out.mh == 0 || out.mw > kMaxMazeDim ||
      out.mh > kMaxMazeDim) {
    r.ok = false;
    return false;
  }
  size_t expected = (static_cast<size_t>(out.mw) * out.mh + 7) / 8;   // ceil(w*h/8)
  if (maze_len != expected) {
    r.ok = false;
    return false;
  }
  out.bits = r.raw(maze_len);
  if (!r.ok) return false;
  out.countdownMs = r.u32();
  uint8_t cnt = r.u8();
  if (!r.ok || cnt > kMaxPlayersField) {
    r.ok = false;
    return false;
  }
  out.players.clear();
  for (uint8_t i = 0; i < cnt && r.ok; ++i) {
    RoundPlayerStart rp;
    rp.id = r.u32();
    rp.r = r.u8();
    rp.g = r.u8();
    rp.b = r.u8();
    rp.x = r.u16();
    rp.y = r.u16();
    out.players.push_back(rp);
  }
  out.exitX = r.u16();
  out.exitY = r.u16();
  return r.ok && r.remaining() == 0;
}

Buffer encode(const MRoundEnd& m) {
  Buffer b;
  Writer w(b);
  w.u32(m.round);
  w.u8(m.winner);
  w.u32(m.durationMs);
  w.u8(static_cast<uint8_t>(m.rows.size()));
  for (const auto& row : m.rows) {
    w.u32(row.id);
    w.u16(row.wins);
  }
  return b;
}
bool decode(const uint8_t* p, size_t n, MRoundEnd& out) {
  Reader r(p, n);
  out.round = r.u32();
  out.winner = r.u8();
  out.durationMs = r.u32();
  uint8_t cnt = r.u8();
  if (!r.ok || cnt > kMaxPlayersField) {
    r.ok = false;
    return false;
  }
  out.rows.clear();
  for (uint8_t i = 0; i < cnt && r.ok; ++i) {
    RoundResultRow row;
    row.id = r.u32();
    row.wins = r.u16();
    out.rows.push_back(row);
  }
  return r.ok && r.remaining() == 0;
}

Buffer encode(const MChatMsg& m) {
  Buffer b;
  Writer w(b);
  w.u8(m.scope);
  w.str(m.from);
  w.str(m.text);
  return b;
}
bool decode(const uint8_t* p, size_t n, MChatMsg& out) {
  Reader r(p, n);
  out.scope = r.u8();
  out.from = r.str(cfg::MAX_NICK);
  out.text = r.str(cfg::MAX_CHAT_LEN);
  return r.ok && r.remaining() == 0;
}

Buffer encode(const MAchievement& m) {
  Buffer b;
  Writer w(b);
  w.str(m.id);
  w.str(m.title);
  w.str(m.desc);
  return b;
}
bool decode(const uint8_t* p, size_t n, MAchievement& out) {
  Reader r(p, n);
  out.id = r.str(64);
  out.title = r.str(64);
  out.desc = r.str(128);
  return r.ok && r.remaining() == 0;
}

Buffer encode(const MPong& m) {
  Buffer b;
  Writer w(b);
  w.u32(m.t);
  return b;
}
bool decode(const uint8_t* p, size_t n, MPong& out) {
  Reader r(p, n);
  out.t = r.u32();
  return r.ok && r.remaining() == 0;
}

Buffer encode(const MBye& m) {
  Buffer b;
  Writer w(b);
  w.u8(m.reason);
  return b;
}
bool decode(const uint8_t* p, size_t n, MBye& out) {
  Reader r(p, n);
  out.reason = r.u8();
  return r.ok && r.remaining() == 0;
}

// ---------- Сервер → клиент (UDP) ----------

Buffer encode(const MState& m) {
  Buffer b;
  Writer w(b);
  w.u32(m.seq);
  w.u32(m.round);
  w.u8(m.phase);
  w.u32(m.roundTimeMs);
  w.u8(static_cast<uint8_t>(m.players.size()));
  for (const auto& p : m.players) {
    w.u32(p.id);
    w.i16(p.x);
    w.i16(p.y);
    w.u8(p.moving);
  }
  return b;
}
bool decode(const uint8_t* p, size_t n, MState& out) {
  Reader r(p, n);
  out.seq = r.u32();
  out.round = r.u32();
  out.phase = r.u8();
  out.roundTimeMs = r.u32();
  uint8_t cnt = r.u8();
  if (!r.ok || cnt > kMaxPlayersField) {
    r.ok = false;
    return false;
  }
  out.players.clear();
  for (uint8_t i = 0; i < cnt && r.ok; ++i) {
    StatePlayer sp;
    sp.id = r.u32();
    sp.x = r.i16();
    sp.y = r.i16();
    sp.moving = r.u8();
    out.players.push_back(sp);
  }
  return r.ok && r.remaining() == 0;
}

// ---------- Кадрирование ----------

Buffer frame(Msg type, const Buffer& payload) {
  Buffer b;
  b.reserve(3 + payload.size());
  b.push_back(static_cast<uint8_t>(payload.size() & 0xFF));
  b.push_back(static_cast<uint8_t>((payload.size() >> 8) & 0xFF));
  b.push_back(static_cast<uint8_t>(type));
  b.insert(b.end(), payload.begin(), payload.end());
  return b;
}

Buffer dgram(Msg type, const Buffer& payload) {
  Buffer b;
  b.reserve(1 + payload.size());
  b.push_back(static_cast<uint8_t>(type));
  b.insert(b.end(), payload.begin(), payload.end());
  return b;
}

void FrameAccumulator::feed(const uint8_t* data, size_t n) {
  if (broken_) return;
  buf_.insert(buf_.end(), data, data + n);
}

bool FrameAccumulator::next(Frame& out) {
  if (broken_) return false;
  if (buf_.size() < 3) return false;
  uint16_t len = static_cast<uint16_t>(buf_[0] | (buf_[1] << 8));
  if (len > cfg::MAX_PAYLOAD) {
    broken_ = true;      // нарушение протокола — соединение закрыть
    return false;
  }
  if (buf_.size() < 3u + len) return false;   // кадр ещё не дошёл целиком
  out.type = static_cast<Msg>(buf_[2]);
  out.payload.assign(buf_.begin() + 3, buf_.begin() + 3 + len);
  buf_.erase(buf_.begin(), buf_.begin() + 3 + len);
  return true;
}

void FrameAccumulator::reset() {
  buf_.clear();
  broken_ = false;
}

bool parse_dgram(const uint8_t* data, size_t n, Frame& out) {
  if (n == 0 || n > cfg::MAX_DGRAM) return false;
  out.type = static_cast<Msg>(data[0]);
  out.payload.assign(data + 1, data + n);
  return true;
}

} // namespace maze
