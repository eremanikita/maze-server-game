#include "app.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

#include "maze/maze.h"
#include "maze/version.h"
#include "screens/connect_screen.h"
#include "screens/game_screen.h"
#include "screens/lobby_screen.h"
#include "sfml_compat.h"

#ifndef MAZE_ASSETS_DIR
#define MAZE_ASSETS_DIR "assets"
#endif

namespace client {

namespace {

// Фон окна — из общей темы (ui.h).
const sf::Color kBg = client::ui::kBg;

// Позиция (в клетках, центр круга) на дистанции dist вдоль BFS-пути.
// Соседние клетки пути отличаются ровно на 1 клетку; центр клетки (x,y) —
// это (x + 0.5, y + 0.5) в клеточных координатах.
struct PathPos {
  double x = 0, y = 0;
};
PathPos pointOnPath(const std::vector<maze::Cell>& path, double dist) {
  if (path.empty()) return {};
  if (dist <= 0) return {path.front().x + 0.5, path.front().y + 0.5};
  for (size_t i = 1; i < path.size(); ++i) {
    if (dist > 1.0) {
      dist -= 1.0;
      continue;
    }
    const maze::Cell& a = path[i - 1];
    const maze::Cell& b = path[i];
    return {a.x + 0.5 + (b.x - a.x) * dist, a.y + 0.5 + (b.y - a.y) * dist};
  }
  return {path.back().x + 0.5, path.back().y + 0.5};
}

// Сантиметки центра клетки: клетка (x,y) занимает [x, x+1).
inline uint16_t cellCenterCm(int cell) {
  return static_cast<uint16_t>((cell + 0.5) * 100);
}

} // namespace

App::App(const Options& opts) : opts_(opts) {
  // Шрифт: приоритет — ресурс репозитория, запасной — системный DejaVu.
  const std::string path = std::string(MAZE_ASSETS_DIR) + "/DejaVuSans.ttf";
  fontOk_ = sfcompat::font_load(font_, path);
  if (!fontOk_) {
    fontOk_ = sfcompat::font_load(font_, "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
  }
  // Заголовок: sf::String из const char* трактуется как ANSI — на macOS
  // кириллица в заголовке доходила до NSWindow setTitle мусором и роняла
  // приложение. Строим строку из UTF-8 явно.
  window_.create(sfcompat::video_mode(WINDOW_W, WINDOW_H),
                 sfcompat::utf8_to_string("Maze Race — Сетевой лабиринт"),
                 sfcompat::style_fixed());
  window_.setFramerateLimit(60);
}

App::~App() = default;

void App::quit() { window_.close(); }

void App::setStatus(const std::string& text, bool isError) {
  session_.status = text;
  session_.statusError = isError;
}

void App::switchScreen(ScreenId id) {
  if (pendingSwitch_ && pendingScreen_ == id) return;   // уже запрошена та же
  // «уже на этом экране» проверяем только при живом объекте экрана:
  // в начале currentScreen_ == Connect, но сам экран ещё не создан.
  if (!pendingSwitch_ && screen_ && currentScreen_ == id) return;
  pendingScreen_ = id;
  pendingSwitch_ = true;
}

std::unique_ptr<Screen> App::makeScreen(ScreenId id) {
  switch (id) {
    case ScreenId::Game:
      return std::make_unique<GameScreen>(*this);
    case ScreenId::Connect:
      return std::make_unique<ConnectScreen>(*this);
    case ScreenId::Lobby:
      return std::make_unique<LobbyScreen>(*this);
  }
  return nullptr;
}

void App::applySwitch() {
  if (!pendingSwitch_) return;
  pendingSwitch_ = false;
  std::unique_ptr<Screen> next = makeScreen(pendingScreen_);
  if (!next) return;              // экран ещё не реализован — остаёмся
  screen_ = std::move(next);
  currentScreen_ = pendingScreen_;
  screen_->onEnter();
}

int App::run() {
  if (!fontOk_) {
    std::fprintf(stderr, "maze_client: шрифт не найден (%s)\n",
                 (std::string(MAZE_ASSETS_DIR) + "/DejaVuSans.ttf").c_str());
    return 1;
  }
  selftest_ = opts_.selftestFrames >= 0;
  selftestNeed_ = std::max(1, opts_.selftestFrames);
  // Дедлайн с запасом на реальную скорость отрисовки (60 кадров/с).
  selftestDeadline_ = 15.0 + selftestNeed_ / 50.0;

  if (selftest_ && opts_.host.empty()) {
    // Офлайн-рендер: синтетический раунд, N кадров, скриншот, выход 0.
    offline_ = true;
    setupOfflineRound();
    switchScreen(ScreenId::Game);
    applySwitch();
  } else {
    // Интерактивный запуск и сетевой самотест начинаются с экрана
    // подключения: при заданном --host он подключится автоматически.
    switchScreen(ScreenId::Connect);
  }

  while (window_.isOpen()) {
    while (auto ev = sfcompat::next_event(window_)) {
      if (sfcompat::is_closed(*ev)) {
        window_.close();
        break;
      }
      if (screen_) screen_->handleEvent(*ev);
    }
    if (!window_.isOpen()) break;

      float dt = frameClock_.restart().asSeconds();
    if (dt > 0.05f) dt = 0.05f;   // защита от скачков после лагов
    update(dt);

    window_.clear(kBg);
    if (screen_) screen_->draw(window_);
    ++selftestFrames_;
    if (session_.inRoom) ++selftestRoomFrames_;   // сетевой сценарий: кадры в комнате

    if (selftest_) {
      if (selftestSatisfied()) {
        saveScreenshot();
        finishSelftest(0);
      } else if (t_ >= selftestDeadline_) {
        saveScreenshot();
        finishSelftest(1);
      }
    }
    window_.display();
  }
  return exitCode_;
}

void App::update(float dt) {
  t_ += dt;
  if (offline_) {
    stepOffline(dt);
  } else if (net_) {
    pumpNetwork();
    if (net_) {          // pumpNetwork может разобрать соединение
      autopilot();
      heartbeat();
    }
  }
  tickTimers(dt);
  applySwitch();
  if (screen_) screen_->update(dt);
}

void App::tickTimers(float dt) {
  Session& s = session_;
  if (s.winnerTimer > 0) s.winnerTimer = std::max(0.f, s.winnerTimer - dt);
  for (size_t i = 0; i < s.toasts.size();) {
    s.toasts[i].t -= dt;
    if (s.toasts[i].t <= 0) {
      s.toasts.erase(s.toasts.begin() + static_cast<long>(i));
    } else {
      ++i;
    }
  }
}

// --- Самотест: офлайн-сценарий ---

void App::setupOfflineRound() {
  // Детерминированный лабиринт по фиксированному сиду.
  constexpr uint32_t kSeed = 20240103u;
  maze::Maze mz = maze::Maze::generate(kSeed);

  maze::MRoundStart rs;
  rs.round = 1;
  rs.mw = static_cast<uint8_t>(mz.w);
  rs.mh = static_cast<uint8_t>(mz.h);
  rs.bits = mz.bits;
  rs.countdownMs = maze::cfg::COUNTDOWN_MS;
  // Старты и выход — центры клеток в сантиметках (как сервер: cell + 0.5).
  rs.exitX = cellCenterCm(mz.w - 2);
  rs.exitY = cellCenterCm(mz.h - 2);
  auto mkPlayer = [&](int slot, const maze::Cell& start) {
    maze::RoundPlayerStart p;
    p.id = 100 + slot;   // условный «connId»
    const auto& col = maze::cfg::PLAYER_PALETTE[slot];
    p.r = col.r;
    p.g = col.g;
    p.b = col.b;
    p.x = cellCenterCm(start.x);
    p.y = cellCenterCm(start.y);
    return p;
  };
  rs.players.push_back(mkPlayer(0, mz.startA));
  rs.players.push_back(mkPlayer(1, mz.startB));

  Session& s = session_;
  s.round = rs;
  s.hasRound = true;
  ++s.roundVersion;
  s.hasState = false;
  s.state = maze::MState{};
  ++s.stateVersion;
  s.inRoom = true;
  s.roomId = 7;
  s.role = maze::Role::Player;
  s.selfId = 100;
  s.selfNick = "Алиса";
  s.roomState = 0;
  s.roomPlayers.clear();
  for (int slot = 0; slot < 2; ++slot) {
    maze::PlayerInfo info;
    info.id = 100 + slot;
    info.nick = slot == 0 ? "Алиса" : "Боб";
    const auto& col = maze::cfg::PLAYER_PALETTE[slot];
    info.r = col.r;
    info.g = col.g;
    info.b = col.b;
    info.wins = static_cast<uint16_t>(slot == 0 ? 3 : 1);
    s.roomPlayers.push_back(info);
  }
  s.spectators = 1;
  s.status = "Самотест: офлайн-рендер без сервера";

  offlinePathA_ = mz.path(mz.startA, mz.exit_);
  offlinePathB_ = mz.path(mz.startB, mz.exit_);
  offlineT_ = 0;
  offlineSeq_ = 0;
  offlineOverlays_ = false;
}

void App::stepOffline(float dt) {
  offlineT_ += dt;
  const double countdown = maze::cfg::COUNTDOWN_MS / 1000.0;
  const double raceT = std::max(0.0, offlineT_ - countdown);

  // Игроки идут к выходу по кратчайшим путям с разной скоростью
  // (4.5 — как на сервере, у второго чуть медленнее для наглядности).
  PathPos pa = pointOnPath(offlinePathA_, 4.5 * raceT);
  PathPos pb = pointOnPath(offlinePathB_, 3.9 * raceT);

  maze::MState st;
  st.round = session_.round.round;
  st.seq = ++offlineSeq_;
  st.phase = offlineT_ < countdown ? 0 : 1;
  st.roundTimeMs = static_cast<uint32_t>(offlineT_ * 1000.0);
  maze::StatePlayer a;
  a.id = 100;
  a.x = static_cast<int16_t>(std::lround(pa.x * 100));
  a.y = static_cast<int16_t>(std::lround(pa.y * 100));
  a.moving = raceT > 0 ? 1 : 0;
  maze::StatePlayer b;
  b.id = 101;
  b.x = static_cast<int16_t>(std::lround(pb.x * 100));
  b.y = static_cast<int16_t>(std::lround(pb.y * 100));
  b.moving = raceT > 0 ? 1 : 0;
  st.players = {a, b};

  // Тот же путь данных, что и у сетевых STATE.
  session_.hasState = true;
  session_.state = st;
  ++session_.stateVersion;
  ++selftestStates_;

  // Синтетические оверлеи (только самотест): баннер победителя, тост ачивки
  // и сообщения чата — чтобы CI проверял их отрисовку без сервера.
  if (!offlineOverlays_ && raceT > 0.5) {
    offlineOverlays_ = true;
    Session& s = session_;
    s.winnerTimer = 5.0f;
    s.winnerNick = s.roomPlayers.empty() ? std::string("Игрок") : s.roomPlayers[0].nick;
    s.winnerDurationMs = 12345;
    s.chat.push(1, "Боб", "почти у выхода!", offlineT_);
    s.chat.push(1, "Алиса", "догоняю!", offlineT_);
    s.chat.push(0, "Server", "Добро пожаловать в Maze Race", offlineT_);
    Session::Toast toast{"Спринтер", "выиграть раунд быстрее 15 с", 5.0f};
    s.toasts.push_back(std::move(toast));
  }
}

bool App::selftestSatisfied() const {
  // Офлайн: достаточно N отрисованных кадров.
  // Сеть: N кадров после входа в комнату (STATE зависит от второго игрока).
  if (offline_) return selftestFrames_ >= selftestNeed_;
  return session_.inRoom && selftestRoomFrames_ >= selftestNeed_;
}

void App::saveScreenshot() {
  std::error_code ec;
  std::filesystem::path p(opts_.screenshotPath);
  if (p.has_parent_path()) {
    std::filesystem::create_directories(p.parent_path(), ec);
  }
  // Скриншот: SFML 2 — window.capture(), SFML 3 — снимок через текстуру
  // (совместимость — sfcompat::screenshot).
  sf::Image img = sfcompat::screenshot(window_);
  if (img.saveToFile(opts_.screenshotPath)) {
    std::printf("SELFTEST: скриншот сохранён: %s\n", opts_.screenshotPath.c_str());
  } else {
    std::fprintf(stderr, "SELFTEST: не удалось сохранить скриншот %s\n",
                 opts_.screenshotPath.c_str());
  }
}

void App::finishSelftest(int code) {
  exitCode_ = code;
  if (code == 0) {
    std::printf(
        "SELFTEST: OK (%s; кадров: %d, в комнате: %d, STATE: %d)\n",
        offline_ ? "офлайн" : "сеть", selftestFrames_, selftestRoomFrames_, selftestStates_);
  } else {
    std::fprintf(stderr, "SELFTEST: провал (таймаут; кадров: %d, в комнате: %d, STATE: %d)\n",
                 selftestFrames_, selftestRoomFrames_, selftestStates_);
  }
  window_.close();
}

// --- Действия экранов ---

void App::requestConnect(const std::string& host, uint16_t tcpPort, uint16_t udpPort,
                         const std::string& nick) {
  if (net_) {   // предыдущее соединение, если было
    net_->disconnect();
    net_.reset();
  }
  auto net = std::make_unique<NetClient>();
  std::string err;
  if (!net->connect(host, tcpPort, udpPort, err)) {
    setStatus("Не удалось подключиться к " + host + ":" + std::to_string(tcpPort) +
                  (err.empty() ? "" : ": " + err),
              true);
    return;
  }
  // Новая сессия: чистое состояние, HELLO уходит сразу.
  session_ = Session{};
  session_.selfNick = nick;
  net_ = std::move(net);
  loginSent_ = false;
  autoCreated_ = false;
  autoNextTry_ = 0;
  welcomeAt_ = -100;
  lastInputAt_ = -10;
  lastBindAt_ = -10;
  lastPingAt_ = -10;
  inputDx_ = inputDy_ = 0;
  setStatus("Подключение к " + host + ":" + std::to_string(tcpPort) + "…");
  net_->hello(nick);
}

void App::requestDisconnect(const std::string& reason, bool isError) {
  if (net_) {
    net_->disconnect();
    net_.reset();
  }
  // Возврат к экрану подключения; переподключение — вручную.
  session_ = Session{};
  if (!reason.empty()) setStatus(reason, isError);
  switchScreen(ScreenId::Connect);
}

void App::requestCreateRoom(const std::string& name) {
  if (net_) net_->createRoom(name);
  setStatus("Создаём комнату «" + name + "»…");
}

void App::requestJoinRoom(uint32_t id, maze::Role role) {
  if (net_) net_->joinRoom(id, role);
  setStatus("Входим в комнату #" + std::to_string(id) + "…");
}

void App::requestLeaveRoom() {
  if (session_.inRoom && net_) {
    net_->leaveRoom();
    setStatus("Покидаем комнату…");
  }
}

void App::sendChat(uint8_t scope, const std::string& text) {
  if (net_ && !text.empty()) net_->chat(scope, ui::clip(text, maze::cfg::MAX_CHAT_LEN));
}

void App::setGameInput(int dx, int dy) {
  const bool changed = (dx != inputDx_) || (dy != inputDy_);
  inputDx_ = dx;
  inputDy_ = dy;
  // INPUT отправляется при изменении направления; heartbeat добьёт паузы.
  if (changed && net_ && session_.inRoom && session_.role == maze::Role::Player) {
    net_->sendInput(static_cast<int8_t>(dx), static_cast<int8_t>(dy));
    lastInputAt_ = t_;
  }
}

// --- Сеть: обработка входящих кадров ---

void App::pumpNetwork() {
  if (!net_) return;
  maze::Frame f;
  // handleFrame может разобрать соединение (BYE/разрыв): проверяем net_ каждый виток.
  while (net_ && net_->takeFrame(f)) {
#ifndef MAZE_CLIENT_NO_DEBUG
    // Отладка интеграции: MAZE_CLIENT_DEBUG=1 печатает входящие кадры в stderr.
    if (std::getenv("MAZE_CLIENT_DEBUG") != nullptr) {
      std::fprintf(stderr, "[dbg] RX type=%02x size=%zu\n",
                   static_cast<unsigned>(f.type), f.payload.size());
    }
#endif
    handleFrame(f);
  }
  if (net_ && !net_->alive()) {
    std::string reason = net_->error();
    requestDisconnect(reason.empty() ? "Соединение потеряно" : reason, true);
  }
}

uint32_t App::nowMs32() {
  using namespace std::chrono;
  return static_cast<uint32_t>(
      duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

void App::handleFrame(const maze::Frame& f) {
  const uint8_t* p = f.payload.data();
  const size_t n = f.payload.size();
  Session& s = session_;
  switch (f.type) {
    case maze::Msg::Welcome: {
      maze::MWelcome m;
      if (!decode(p, n, m)) break;
      s.welcome = m;
      s.connected = true;
      welcomeAt_ = t_;
      setStatus("Подключено к «" + m.serverName + "»" +
                (m.motd.empty() ? "" : " — " + m.motd));
      switchScreen(ScreenId::Lobby);
      break;
    }
    case maze::Msg::Error: {
      maze::MError m;
      if (!decode(p, n, m)) break;
      setStatus("Ошибка " + std::to_string(m.code) + ": " + m.text, true);
      break;
    }
    case maze::Msg::LobbySync: {
      maze::MLobbySync m;
      if (!decode(p, n, m)) break;
      s.lobby = std::move(m);
      s.lobbyReceived = true;
      s.lobbyAt = t_;
      break;
    }
    case maze::Msg::RoomJoined: {
      maze::MRoomJoined m;
      if (!decode(p, n, m)) break;
      s.inRoom = true;
      s.roomId = m.room;
      s.role = static_cast<maze::Role>(m.role);
      s.selfId = m.selfId;
      s.roomPlayers = std::move(m.players);
      s.spectators = m.spectators;
      s.roomState = 0;
      s.hasRound = false;
      ++s.roundVersion;      // вид сбрасывается до «ждём раунда»
      s.hasState = false;
      s.state = maze::MState{};
      ++s.stateVersion;
      s.winnerTimer = 0;
      lastBindAt_ = -10;     // UDP_BIND уйдёт в ближайшем update
      setStatus(s.role == maze::Role::Spectator
                    ? "Вы вошли в комнату #" + std::to_string(m.room) + " как зритель"
                    : "Вы вошли в комнату #" + std::to_string(m.room));
      switchScreen(ScreenId::Game);
      break;
    }
    case maze::Msg::RoomLeft: {
      maze::MRoomLeft m;
      if (!decode(p, n, m)) break;
      s.inRoom = false;
      s.hasRound = false;
      ++s.roundVersion;
      s.hasState = false;
      s.state = maze::MState{};
      ++s.stateVersion;
      s.winnerTimer = 0;
      s.toasts.clear();
      setStatus(m.reason == 1 ? "Комната закрыта сервером" : "Вы покинули комнату");
      switchScreen(ScreenId::Lobby);
      break;
    }
    case maze::Msg::RoomUpdate: {
      maze::MRoomUpdate m;
      if (!decode(p, n, m)) break;
      s.roomPlayers = std::move(m.players);
      s.roomState = m.state;
      s.spectators = m.spectators;
      break;
    }
    case maze::Msg::RoundStart: {
      maze::MRoundStart m;
      if (!decode(p, n, m)) break;
      s.round = std::move(m);
      s.hasRound = true;
      ++s.roundVersion;
      s.hasState = false;
      s.state = maze::MState{};
      ++s.stateVersion;
      s.winnerTimer = 0;
      break;
    }
    case maze::Msg::RoundEnd: {
      maze::MRoundEnd m;
      if (!decode(p, n, m)) break;
      // winner — слот игрока (списки идут в порядке слотов); 0xFF — нет.
      if (m.winner == maze::NO_WINNER || m.winner >= s.roomPlayers.size()) {
        s.winnerNick.clear();
      } else {
        s.winnerNick = s.roomPlayers[m.winner].nick;
      }
      s.winnerTimer = 5.0f;
      s.winnerDurationMs = m.durationMs;
      // Обновляем счёт из строк результата.
      for (const auto& row : m.rows) {
        for (auto& pl : s.roomPlayers) {
          if (pl.id == row.id) pl.wins = row.wins;
        }
      }
      break;
    }
    case maze::Msg::ChatMsg: {
      maze::MChatMsg m;
      if (!decode(p, n, m)) break;
      s.chat.push(m.scope, m.from, m.text, t_);
      break;
    }
    case maze::Msg::Achievement: {
      maze::MAchievement m;
      if (!decode(p, n, m)) break;
      Session::Toast toast{m.title, m.desc, 5.0f};
      s.toasts.push_back(std::move(toast));
      if (s.toasts.size() > 4) s.toasts.erase(s.toasts.begin());
      break;
    }
    case maze::Msg::Pong: {
      maze::MPong m;
      if (!decode(p, n, m)) break;
      s.rttMs = static_cast<int>(nowMs32() - m.t);   // арифметика по модулю 2^32
      s.pongAt = t_;
      break;
    }
    case maze::Msg::Bye: {
      maze::MBye m;
      if (!decode(p, n, m)) break;
      requestDisconnect("Сервер выключается (причина " + std::to_string(m.reason) + ")",
                        false);
      break;
    }
    case maze::Msg::State: {
      maze::MState m;
      if (!decode(p, n, m)) break;
      applyState(m);
      break;
    }
    default:
      break;   // неизвестный тип игнорируем
  }
}

void App::applyState(const maze::MState& st) {
  Session& s = session_;
  // Первый STATE означает успешную UDP-привязку — повторять бинды не нужно.
  s.hasState = true;
  if (!s.hasRound) return;                       // STATE до ROUND_START
  if (st.round != s.round.round) return;         // чужой/прошлый раунд
  if (st.seq <= s.state.seq) return;             // дубль или отставание
  s.state = st;
  ++s.stateVersion;
  ++selftestStates_;
}

void App::autopilot() {
  if (!net_ || !session_.connected) return;
  // Авторизация по ключам CLI — один раз после WELCOME.
  if (!loginSent_ && !opts_.login.empty()) {
    net_->login(opts_.login, opts_.pass);
    loginSent_ = true;
    setStatus("Авторизация: " + opts_.login + "…");
  }
  // Комната по --room: ждём первое лобби (или 1.5 с) и входим/создаём.
  if (opts_.room.empty() || session_.inRoom) return;
  const bool lobbyReady = session_.lobbyReceived || (t_ - welcomeAt_ > 1.5);
  if (!lobbyReady || t_ < autoNextTry_) return;
  for (const auto& room : session_.lobby.rooms) {
    if (room.name == opts_.room) {
      net_->joinRoom(room.id, opts_.spectator ? maze::Role::Spectator : maze::Role::Player);
      autoNextTry_ = t_ + 1.0;
      return;
    }
  }
  if (!opts_.spectator && !autoCreated_) {
    net_->createRoom(opts_.room);
    autoCreated_ = true;
    autoNextTry_ = t_ + 1.0;
    return;
  }
  // Комната ещё не видна — обновляем лобби раз в 2 с.
  if (t_ - session_.lobbyAt > 2.0) {
    net_->refreshLobby();
    session_.lobbyAt = t_;
  }
}

void App::heartbeat() {
  if (!net_ || !session_.connected) return;
  const Session& s = session_;
  // UDP_BIND: после входа в комнату, повтор каждые 2 с до первого STATE.
  if (s.inRoom && !s.hasState && t_ - lastBindAt_ >= 2.0) {
    net_->udpBind(s.welcome.token);
    lastBindAt_ = t_;
  }
  // INPUT: heartbeat 2 Гц (само направление уходит при изменении).
  if (s.inRoom && s.role == maze::Role::Player && t_ - lastInputAt_ >= 0.5) {
    net_->sendInput(static_cast<int8_t>(inputDx_), static_cast<int8_t>(inputDy_));
    lastInputAt_ = t_;
  }
  // PING 1 Гц для RTT в HUD.
  if (t_ - lastPingAt_ >= 1.0) {
    net_->sendPing(nowMs32());
    lastPingAt_ = t_;
  }
}

} // namespace client
