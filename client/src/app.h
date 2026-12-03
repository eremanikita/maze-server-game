#pragma once
// Приложение maze_client: окно, машина экранов, событийная логика протокола,
// главный цикл (pollEvent → update → draw) и режим самотеста.
#include <SFML/Graphics.hpp>
#include <memory>
#include <string>
#include <vector>

#include "chat.h"
#include "maze/maze.h"
#include "maze/protocol.h"
#include "net_client.h"
#include "screens/screen.h"

namespace client {

// Идентификаторы экранов интерфейса.
enum class ScreenId { Connect, Lobby, Game };

// Общее состояние сессии: данные протокола + локальные таймеры оверлеев.
struct Session {
  // Соединение (заполняется после WELCOME).
  bool connected = false;
  maze::MWelcome welcome;
  std::string selfNick;      // ник, с которым подключились

  // Строка статуса внизу окна (ошибки — красным).
  std::string status;
  bool statusError = false;

  // Лобби.
  maze::MLobbySync lobby;
  bool lobbyReceived = false;
  double lobbyAt = -100;     // момент последнего LOBBY_SYNC

  // Комната.
  bool inRoom = false;
  uint32_t roomId = 0;
  maze::Role role = maze::Role::Player;
  uint32_t selfId = 0;
  std::vector<maze::PlayerInfo> roomPlayers;   // порядок списка = слоты
  uint8_t roomState = 0;
  uint8_t spectators = 0;

  // Текущий раунд (ROUND_START) и последний STATE.
  bool hasRound = false;
  maze::MRoundStart round;
  uint32_t roundVersion = 0;    // +1 при ROUND_START и сбросах
  bool hasState = false;        // пришёл хотя бы один STATE (UDP работает)
  maze::MState state;
  uint32_t stateVersion = 0;    // +1 при каждом применённом STATE

  // Финиш раунда.
  float winnerTimer = 0;        // остаток показа баннера, с
  std::string winnerNick;       // пусто — победителя нет
  uint32_t winnerDurationMs = 0;

  // Ачивки-тосты (по 5 с каждый).
  struct Toast {
    std::string title, desc;
    float t = 0;
  };
  std::vector<Toast> toasts;

  // RTT (PING/PONG).
  int rttMs = -1;
  double pongAt = -100;         // когда пришёл последний PONG

  ChatLog chat;                 // общий журнал лобби и комнаты
};

class App {
 public:
  struct Options {
    std::string host;          // пусто — подключение вручную с экрана
    std::string nick;
    std::string login, pass;   // авторизация по ключам CLI
    std::string room;          // автокомната после подключения
    uint16_t port = maze::cfg::DEFAULT_TCP_PORT;
    uint16_t udpPort = maze::cfg::DEFAULT_UDP_PORT;
    bool spectator = false;
    int selftestFrames = -1;   // >= 0 — режим самотеста
    std::string screenshotPath;
  };

  explicit App(const Options& opts);
  ~App();
  App(const App&) = delete;
  App& operator=(const App&) = delete;

  int run();                   // главный цикл, код выхода (0 — успех)

  // --- доступ экранов к общему состоянию ---
  Session& session() { return session_; }
  const Session& session() const { return session_; }
  const Options& options() const { return opts_; }
  sf::Font& font() { return font_; }
  double now() const { return t_; }
  bool hasNet() const { return net_ != nullptr; }
  NetClient& net() { return *net_; }
  void quit();                 // закрыть окно и завершить цикл

  void setStatus(const std::string& text, bool isError = false);
  void switchScreen(ScreenId id);    // отложенная смена (применяется в update)

  // --- действия экранов ---
  void requestConnect(const std::string& host, uint16_t tcpPort, uint16_t udpPort,
                      const std::string& nick);
  void requestDisconnect(const std::string& reason, bool isError);
  void requestCreateRoom(const std::string& name);
  void requestJoinRoom(uint32_t id, maze::Role role);
  void requestLeaveRoom();
  void sendChat(uint8_t scope, const std::string& text);
  void setGameInput(int dx, int dy);  // направление игрока (WASD/стрелки)

  static constexpr unsigned WINDOW_W = 1024;
  static constexpr unsigned WINDOW_H = 640;
  static constexpr float FIELD_W = 700;   // ширина игрового поля слева

 private:
  std::unique_ptr<Screen> makeScreen(ScreenId id);
  void update(float dt);
  void tickTimers(float dt);
  void applySwitch();

  // --- сеть ---
  void pumpNetwork();     // забрать кадры из очереди и обработать события
  void handleFrame(const maze::Frame& f);
  void applyState(const maze::MState& st);   // STATE: дедупликация по seq
  void autopilot();       // --login/--pass и --room: авто-действия после WELCOME
  void heartbeat();       // UDP_BIND до первого STATE, INPUT 2 Гц, PING 1 Гц
  static uint32_t nowMs32();   // steady-часы в мс для PING/PONG

  // --- самотест ---
  void setupOfflineRound();     // синтетический ROUND_START без сервера
  void stepOffline(float dt);   // синтетические STATE по маршруту BFS
  void saveScreenshot();
  void finishSelftest(int code);
  bool selftestSatisfied() const;

  Options opts_;
  sf::RenderWindow window_;
  sf::Font font_;
  bool fontOk_ = false;
  sf::Clock frameClock_;

  Session session_;
  std::unique_ptr<NetClient> net_;
  std::unique_ptr<Screen> screen_;
  ScreenId currentScreen_ = ScreenId::Connect;
  ScreenId pendingScreen_ = ScreenId::Connect;
  bool pendingSwitch_ = false;

  double t_ = 0;               // время сессии, с

  // Направление ввода игрока (для INPUT по UDP) и таймеры сердцебиений.
  int inputDx_ = 0, inputDy_ = 0;
  double lastInputAt_ = -10;
  double lastBindAt_ = -10;
  double lastPingAt_ = -10;

  // Автопилот комнаты по --room.
  bool autoCreated_ = false;
  double autoNextTry_ = 0;
  double welcomeAt_ = -100;
  bool loginSent_ = false;

  // Офлайн-самотест.
  bool offline_ = false;
  double offlineT_ = 0;
  uint32_t offlineSeq_ = 0;
  bool offlineOverlays_ = false;   // синтетические оверлеи уже включены
  std::vector<maze::Cell> offlinePathA_, offlinePathB_;

  // Общие параметры самотеста.
  bool selftest_ = false;
  int selftestNeed_ = 0;
  int selftestStates_ = 0;       // применённых STATE (сетевой сценарий)
  int selftestFrames_ = 0;       // отрисованных кадров (офлайн)
  int selftestRoomFrames_ = 0;   // кадров, отрисованных в комнате (сеть)
  double selftestDeadline_ = 60;
  int exitCode_ = 0;
};

} // namespace client
