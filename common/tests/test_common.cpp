// Юнит-тесты общей библиотеки: утилиты, SHA-256, лабиринт, протокол, кадры,
// сокеты (loopback UDP). Запуск: ./build/common/maze_common_tests
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "maze/maze.h"
#include "maze/net.h"
#include "maze/protocol.h"
#include "maze/sha256.h"
#include "maze/util.h"
#include "maze/version.h"

static int g_failures = 0;
#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      ++g_failures;                                                        \
      std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);          \
    }                                                                      \
  } while (0)

using namespace maze;

// ---------- Утилиты ----------
static void test_util() {
  Buffer b;
  Writer w(b);
  w.u8(0xAB);
  w.i8(-3);
  w.u16(0x1234);
  w.i16(-300);
  w.u32(0xDEADBEEF);
  w.u64(0x0123456789ABCDEF);
  w.str("Привет, мир!");

  Reader r(b);
  CHECK(r.u8() == 0xAB);
  CHECK(r.i8() == -3);
  CHECK(r.u16() == 0x1234);
  CHECK(r.i16() == -300);
  CHECK(r.u32() == 0xDEADBEEFu);
  CHECK(r.u64() == 0x0123456789ABCDEFULL);
  CHECK(r.str(64) == "Привет, мир!");
  CHECK(r.remaining() == 0);

  // Обрезанный буфер -> Reader ломается, но не падает.
  Reader r2(b.data(), 6);              // хватило только на u8+i8+u16 и 2 байта
  CHECK(r2.u8() == 0xAB);
  CHECK(r2.i8() == -3);
  CHECK(r2.u16() == 0x1234);
  CHECK(r2.u32() == 0);                // u32 не влезает
  CHECK(!r2.ok);

  // hex
  CHECK(to_hex(Buffer{0x00, 0xFF, 0x1A}) == "00ff1a");
  Buffer hb;
  CHECK(from_hex("00FF1a", hb) && hb.size() == 3 && hb[1] == 0xFF);
  CHECK(!from_hex("abc", hb));    // нечётная длина
  CHECK(!from_hex("zz", hb));     // посторонний символ
}

// ---------- SHA-256 ----------
static void test_sha256() {
  CHECK(sha256_hex("", 0) ==
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  CHECK(sha256_hex("abc", 3) ==
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  const char* fox = "The quick brown fox jumps over the lazy dog";
  CHECK(sha256_hex(fox, std::strlen(fox)) ==
        "d7a8fbb307d7809469ca9abcb0082e4f8d5651e46d3cdb762d02d0bf37c9e592");
  // Хэш зависит от соли — разные соли дают разные хэши одного пароля.
  CHECK(hash_password("0011", "pass") != hash_password("0022", "pass"));
  CHECK(hash_password("0011", "pass") != hash_password("0011", "pass2"));
  std::string salt = gen_salt_hex();
  CHECK(salt.size() == 32);
}

// ---------- Лабиринт ----------
static void test_maze() {
  const int W = cfg::MAZE_W, H = cfg::MAZE_H;
  CHECK((W * H + 7) / 8 == 40);
  for (uint32_t seed = 1; seed <= 30; ++seed) {
    Maze m = Maze::generate(seed);
    if (!m.validate()) {
      CHECK(false);
      break;
    }
    CHECK(m.bits.size() == 40);
    CHECK((m.startA == Cell{1, 1}));
    CHECK((m.startB == Cell{3, 1}));
    CHECK((m.exit_ == Cell{W - 2, H - 2}));
  }
  // Кругосветное восстановление из битов.
  Maze m = Maze::generate(42);
  Maze m2 = Maze::from_bits(m.w, m.h, m.bits);
  bool same = true;
  for (int y = 0; y < m.h; ++y)
    for (int x = 0; x < m.w; ++x)
      if (m.wall(x, y) != m2.wall(x, y)) same = false;
  CHECK(same);

  // Путь BFS: от старта до выхода, связный, по клеткам без стен.
  std::vector<Cell> p = m.path(m.startA, m.exit_);
  CHECK(!p.empty());
  CHECK(p.front() == m.startA);
  CHECK(p.back() == m.exit_);
  bool adjacent = true, floors = true;
  for (size_t i = 1; i < p.size(); ++i) {
    int d = std::abs(p[i].x - p[i - 1].x) + std::abs(p[i].y - p[i - 1].y);
    if (d != 1) adjacent = false;
    if (m.wall(p[i].x, p[i].y)) floors = false;
  }
  CHECK(adjacent);
  CHECK(floors);

  // Достижимость между стартами (карман соединён).
  CHECK(m.reachable(m.startA, m.startB));

  // Один и тот же сид даёт один и тот же лабиринт.
  Maze a1 = Maze::generate(7);
  Maze a2 = Maze::generate(7);
  CHECK(a1.bits == a2.bits);
  Maze a3 = Maze::generate(8);
  CHECK(!(a1.bits == a3.bits));
}

// ---------- Протокол: кругосветное кодирование ----------
static void test_protocol_roundtrip() {
  MHello hello{cfg::PROTO_VERSION, "Игрок1"};
  auto hb = encode(hello);
  MHello hello2;
  CHECK(decode(hb.data(), hb.size(), hello2));
  CHECK(hello2.proto == hello.proto && hello2.nick == hello.nick);

  MRegister reg{"login1", "pass1234"};
  auto rb = encode(reg);
  MRegister reg2;
  CHECK(decode(rb.data(), rb.size(), reg2));
  CHECK(reg2.login == reg.login && reg2.pass == reg.pass);

  MInput in{-1, 1};
  auto ib = encode(in);
  MInput in2;
  CHECK(decode(ib.data(), ib.size(), in2));
  CHECK(in2.dx == -1 && in2.dy == 1);

  MUdpBind ub{0x0123456789ABCDEFULL};
  auto ubb = encode(ub);
  MUdpBind ub2;
  CHECK(decode(ubb.data(), ubb.size(), ub2));
  CHECK(ub2.token == ub.token);

  MWelcome wel{1, 77, 0x0123456789ABCDEFULL, 1, "MazeRace #1", "motd"};
  auto wb = encode(wel);
  MWelcome wel2;
  CHECK(decode(wb.data(), wb.size(), wel2));
  CHECK(wel2.connId == 77 && wel2.token == 0x0123456789ABCDEFULL && wel2.authed == 1);
  CHECK(wel2.serverName == "MazeRace #1" && wel2.motd == "motd");

  MError err{static_cast<uint8_t>(Err::RoomFull), "комната заполнена"};
  auto eb = encode(err);
  MError err2;
  CHECK(decode(eb.data(), eb.size(), err2));
  CHECK(err2.code == static_cast<uint8_t>(Err::RoomFull) && err2.text == err.text);

  MLobbySync lobby;
  RoomInfo room;
  room.id = 3;
  room.name = "гонка";
  room.state = static_cast<uint8_t>(RoomState::Countdown);
  room.players.push_back(PlayerInfo{10, "Alice", 206, 62, 62, 2});
  room.players.push_back(PlayerInfo{11, "Bob", 62, 96, 222, 0});
  room.spectators = 2;
  lobby.rooms.push_back(room);
  lobby.top.push_back(TopScore{"Alice", 12});
  auto lb = encode(lobby);
  MLobbySync lobby2;
  CHECK(decode(lb.data(), lb.size(), lobby2));
  CHECK(lobby2.rooms.size() == 1);
  CHECK(lobby2.rooms[0].id == 3 && lobby2.rooms[0].name == "гонка");
  CHECK(lobby2.rooms[0].players.size() == 2);
  CHECK(lobby2.rooms[0].players[1].nick == "Bob");
  CHECK(lobby2.rooms[0].players[1].wins == 0);
  CHECK(lobby2.rooms[0].spectators == 2);
  CHECK(lobby2.top.size() == 1 && lobby2.top[0].wins == 12);

  MRoundStart rs;
  rs.round = 5;
  rs.mw = cfg::MAZE_W;
  rs.mh = cfg::MAZE_H;
  rs.bits = Maze::generate(5).bits;
  rs.countdownMs = cfg::COUNTDOWN_MS;
  rs.players.push_back(RoundPlayerStart{10, 206, 62, 62, 150, 150});
  rs.players.push_back(RoundPlayerStart{11, 62, 96, 222, 350, 150});
  rs.exitX = 1950;
  rs.exitY = 1350;
  auto rsb = encode(rs);
  MRoundStart rs2;
  CHECK(decode(rsb.data(), rsb.size(), rs2));
  CHECK(rs2.round == 5 && rs2.mw == 21 && rs2.mh == 15);
  CHECK(rs2.bits == rs.bits);
  CHECK(rs2.players[0].x == 150 && rs2.players[1].x == 350);
  CHECK(rs2.exitX == 1950 && rs2.exitY == 1350);

  MRoundEnd re;
  re.round = 5;
  re.winner = 10;
  re.durationMs = 4321;
  re.rows.push_back(RoundResultRow{10, 3});
  re.rows.push_back(RoundResultRow{11, 1});
  auto reb = encode(re);
  MRoundEnd re2;
  CHECK(decode(reb.data(), reb.size(), re2));
  CHECK(re2.winner == 10 && re2.durationMs == 4321 && re2.rows[0].wins == 3);

  MState st;
  st.seq = 1000;
  st.round = 5;
  st.phase = static_cast<uint8_t>(RoundPhase::Racing);
  st.roundTimeMs = 1234;
  st.players.push_back(StatePlayer{10, 525, 350, 1});
  st.players.push_back(StatePlayer{11, -100, 100, 0});
  auto stb = encode(st);
  MState st2;
  CHECK(decode(stb.data(), stb.size(), st2));
  CHECK(st2.seq == 1000 && st2.phase == 1 && st2.roundTimeMs == 1234);
  CHECK(st2.players[0].x == 525 && st2.players[1].x == -100);
  CHECK(st2.players[1].moving == 0);

  MChatMsg chat{1, "Alice", "погнали!"};
  auto cb = encode(chat);
  MChatMsg chat2;
  CHECK(decode(cb.data(), cb.size(), chat2));
  CHECK(chat2.scope == 1 && chat2.from == "Alice" && chat2.text == "погнали!");

  // Пустые сообщения.
  MLeaveRoom lr;
  auto lrb = encode(lr);
  MLeaveRoom lr2;
  CHECK(lrb.empty());
  CHECK(decode(nullptr, 0, lr2));
  CHECK(!decode(lrb.data(), 1, lr2));   // лишний байт — ошибка

  MAchievement ach{"first_win", "Первая победа", "Выиграйте раунд"};
  auto ab = encode(ach);
  MAchievement ach2;
  CHECK(decode(ab.data(), ab.size(), ach2));
  CHECK(ach2.id == "first_win" && ach2.title == "Первая победа");

  // Мусорные байты: хвост не съедается молча.
  MJoinRoom jr;
  CHECK(!decode(nullptr, 0, jr));
  MJoinRoom jr2{7, 1};
  auto jrb = encode(jr2);
  MJoinRoom jr3;
  CHECK(decode(jrb.data(), jrb.size(), jr3));
  CHECK(jr3.room == 7 && jr3.role == 1);
  CHECK(!decode(jrb.data(), jrb.size() + 1, jr3));   // лишний байт

  // Некорректный счётчик игроков (поле по протоколу: room, role, selfId, count).
  Buffer bad;
  Writer bw(bad);
  bw.u32(1);                            // room
  bw.u8(0);                             // role
  bw.u32(5);                            // selfId
  bw.u8(99);                            // 99 «игроков» — мусор
  MRoomJoined rj;
  CHECK(!decode(bad.data(), bad.size(), rj));
}

// ---------- Кадрирование ----------
static void test_frames() {
  auto f1 = frame(Msg::Hello, encode(MHello{1, "A"}));
  auto f2 = frame(Msg::Ping, encode(MPing{123}));

  // Префикс длины корректен.
  uint16_t len1 = static_cast<uint16_t>(f1[0] | (f1[1] << 8));
  CHECK(len1 == f1.size() - 3);
  CHECK(f1[2] == static_cast<uint8_t>(Msg::Hello));

  // Кадры, пришедшие кусками.
  FrameAccumulator acc;
  Buffer all;
  all.insert(all.end(), f1.begin(), f1.end());
  all.insert(all.end(), f2.begin(), f2.end());
  acc.feed(all.data(), 2);          // кусок 1
  Frame fr;
  CHECK(!acc.next(fr));             // кадр не полный
  acc.feed(all.data() + 2, 3);      // кусок 2
  CHECK(!acc.next(fr));
  acc.feed(all.data() + 5, all.size() - 5);   // остальное
  CHECK(acc.next(fr) && fr.type == Msg::Hello);
  MHello h;
  CHECK(decode(fr.payload.data(), fr.payload.size(), h) && h.nick == "A");
  CHECK(acc.next(fr) && fr.type == Msg::Ping);
  CHECK(!acc.next(fr));             // больше кадров нет
  CHECK(!acc.broken());

  // Превышение длины — нарушение протокола.
  FrameAccumulator bad;
  uint8_t evil[3] = {0xFF, 0xFF, 0x01};
  bad.feed(evil, 3);
  CHECK(!bad.next(fr));
  CHECK(bad.broken());

  // UDP-датаграммы.
  auto dg = dgram(Msg::Input, encode(MInput{0, 1}));
  CHECK(dg.size() == 3);
  Frame dfr;
  CHECK(parse_dgram(dg.data(), dg.size(), dfr));
  CHECK(dfr.type == Msg::Input);
  MInput mi;
  CHECK(decode(dfr.payload.data(), dfr.payload.size(), mi));
  CHECK(mi.dx == 0 && mi.dy == 1);
  CHECK(!parse_dgram(nullptr, 0, dfr));                     // пустая
  CHECK(!parse_dgram(dg.data(), cfg::MAX_DGRAM + 1, dfr));  // слишком большая
}

// ---------- Сокеты: loopback UDP ----------
static void test_net() {
  using namespace maze::net;
  std::string err;

  Addr a;
  CHECK(parse_addr("127.0.0.1:777", a, 1337) && a.host == "127.0.0.1" && a.port == 777);
  CHECK(parse_addr("localhost", a, 1337) && a.host == "localhost" && a.port == 1337);
  CHECK(!parse_addr("a:b", a, 1337));
  CHECK(!parse_addr(":777", a, 1337));
  CHECK(!parse_addr("", a, 1337));

  int s1 = udp_socket(0, err);
  CHECK(s1 >= 0);
  int s2 = udp_socket(0, err);
  CHECK(s2 >= 0);
  uint16_t p1 = local_port(s1, err);
  uint16_t p2 = local_port(s2, err);
  CHECK(p1 != 0 && p2 != 0 && p1 != p2);

  const uint8_t payload[] = {1, 2, 3, 42};
  CHECK(udp_send(s2, payload, sizeof(payload), "127.0.0.1", p1, err));
  std::vector<uint8_t> got;
  UdpPeer from;
  ssize_t k = udp_recv(s1, got, from, err);
  CHECK(k == 4);
  CHECK(got.size() == 4 && got[3] == 42);
  CHECK(from.host == "127.0.0.1");
  CHECK(from.port == p2);

  close_fd(s1);
  close_fd(s2);
}

int main() {
  test_util();
  test_sha256();
  test_maze();
  test_protocol_roundtrip();
  test_frames();
  test_net();
  if (g_failures == 0) {
    std::printf("OK: все тесты common пройдены\n");
    return 0;
  }
  std::printf("ПРОВАЛЕНО проверок: %d\n", g_failures);
  return 1;
}
