#include "app.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>

#include "maze/maze.h"
#include "maze/version.h"
#include "screens/game_screen.h"

#ifndef MAZE_ASSETS_DIR
#define MAZE_ASSETS_DIR "assets"
#endif

namespace client {

namespace {

const sf::Color kBg(18, 20, 26);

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
  fontOk_ = font_.loadFromFile(path);
  if (!fontOk_) {
    fontOk_ = font_.loadFromFile("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
  }
  window_.create(sf::VideoMode(WINDOW_W, WINDOW_H), "Maze Race — Сетевой лабиринт",
                 sf::Style::Close | sf::Style::Titlebar);
  window_.setFramerateLimit(60);
}

App::~App() = default;

void App::quit() { window_.close(); }

void App::setStatus(const std::string& text, bool isError) {
  session_.status = text;
  session_.statusError = isError;
}

void App::switchScreen(ScreenId id) {
  pendingScreen_ = id;
  pendingSwitch_ = true;
}

std::unique_ptr<Screen> App::makeScreen(ScreenId id) {
  switch (id) {
    case ScreenId::Game:
      return std::make_unique<GameScreen>(*this);
    case ScreenId::Connect:
    case ScreenId::Lobby:
      // Экраны подключения и лобби появятся вместе с сетевым слоем.
      return nullptr;
  }
  return nullptr;
}

void App::applySwitch() {
  if (!pendingSwitch_) return;
  pendingSwitch_ = false;
  std::unique_ptr<Screen> next = makeScreen(pendingScreen_);
  if (!next) return;              // экран ещё не реализован — остаёмся
  screen_ = std::move(next);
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
  selftestDeadline_ = 60.0;

  if (selftest_) {
    if (opts_.host.empty()) {
      // Офлайн-рендер: синтетический раунд, N кадров, скриншот, выход 0.
      offline_ = true;
      setupOfflineRound();
      switchScreen(ScreenId::Game);
      applySwitch();
    } else {
      // Сетевой самотест появится вместе с сетевым слоем.
      std::fprintf(stderr, "maze_client: сетевой самотест появится после сетевого слоя\n");
      return 2;
    }
  }

  while (window_.isOpen()) {
    sf::Event e;
    while (window_.pollEvent(e)) {
      if (e.type == sf::Event::Closed) {
        window_.close();
        break;
      }
      if (screen_) screen_->handleEvent(e);
    }
    if (!window_.isOpen()) break;

    float dt = frameClock_.restart().asSeconds();
    if (dt > 0.05f) dt = 0.05f;   // защита от скачков после лагов
    update(dt);

    window_.clear(kBg);
    if (screen_) screen_->draw(window_);
    ++selftestFrames_;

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
  if (offline_) stepOffline(dt);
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
}

bool App::selftestSatisfied() const {
  if (offline_) return selftestFrames_ >= selftestNeed_;
  return session_.inRoom && session_.hasState && selftestStates_ >= selftestNeed_;
}

void App::saveScreenshot() {
  std::error_code ec;
  std::filesystem::path p(opts_.screenshotPath);
  if (p.has_parent_path()) {
    std::filesystem::create_directories(p.parent_path(), ec);
  }
  // capture() в SFML 2.5 помечен устаревшим (замена в 2.6+), но по заданию
  // скриншот снимается именно window.capture() → sf::Image::saveToFile.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
  sf::Image img = window_.capture();
#pragma GCC diagnostic pop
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
    std::printf("SELFTEST: OK (%s, кадров отрисовано: %d, STATE применено: %d)\n",
                offline_ ? "офлайн" : "сеть", selftestFrames_, selftestStates_);
  } else {
    std::fprintf(stderr, "SELFTEST: провал (таймаут или ошибка сценария)\n");
  }
  window_.close();
}

// --- Действия экранов (сетевой слой появится следующим коммитом) ---

void App::requestConnect(const std::string&, uint16_t, uint16_t, const std::string&) {
  setStatus("Сетевой слой ещё не подключён (этап разработки)", true);
}

void App::requestDisconnect(const std::string& reason, bool isError) {
  setStatus(reason, isError);
}

void App::requestCreateRoom(const std::string&) {}

void App::requestJoinRoom(uint32_t, maze::Role) {}

void App::requestLeaveRoom() { setStatus("Покидаем комнату…"); }

void App::sendChat(uint8_t, const std::string&) {}

void App::setGameInput(int dx, int dy) {
  inputDx_ = dx;
  inputDy_ = dy;
}

} // namespace client
