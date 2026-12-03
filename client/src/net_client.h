#pragma once
// Сетевой слой клиента: TCP-кадры (управление) + UDP-датаграммы (игра).
// Приём и отправка — в отдельном потоке, оба сокета опрашиваются одним
// poll(). Только базовые сокеты через maze::net, без sf::Network.
// Исходящие и входящие очереди защищены std::mutex.
#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

#include "maze/net.h"
#include "maze/protocol.h"

namespace client {

class NetClient {
 public:
  ~NetClient();

  // Подключение: TCP к host:tcpPort для управления, UDP-сокет для игры
  // (датаграммы уходят на host:udpPort).
  bool connect(const std::string& host, uint16_t tcpPort, uint16_t udpPort, std::string& err);
  // Остановить поток приёма и закрыть сокеты (идемпотентно).
  void disconnect();

  bool alive() const;          // соединение ещё живо
  std::string error() const;   // причина разрыва (пусто — разрыв инициировали мы)

  // --- исходящие (потокобезопасно, вызываются из главного потока) ---
  void hello(const std::string& nick);
  void login(const std::string& login, const std::string& pass);
  void registerAccount(const std::string& login, const std::string& pass);
  void createRoom(const std::string& name);
  void joinRoom(uint32_t roomId, maze::Role role);
  void leaveRoom();
  void chat(uint8_t scope, const std::string& text);
  void refreshLobby();
  void sendPing(uint32_t clientMs);
  void sendInput(int8_t dx, int8_t dy);   // UDP
  void udpBind(uint64_t token);            // UDP

  // --- входящие: очередь кадров TCP и UDP, забирается главным потоком ---
  bool takeFrame(maze::Frame& out);

 private:
  struct OutFrame {
    bool udp = false;
    maze::Msg type = static_cast<maze::Msg>(0);
    maze::Buffer payload;
  };

  void run();      // поток приёма/отправки
  void enqueue(bool udp, maze::Msg type, const maze::Buffer& payload);
  void pushInbox(const maze::Frame& f);
  void fail(const std::string& reason);   // пометить соединение разорванным

  std::string host_;
  uint16_t tcpPort_ = 0;
  uint16_t udpPort_ = 0;
  int tcpFd_ = -1;
  int udpFd_ = -1;

  std::thread thread_;
  std::atomic<bool> running_{false};
  mutable std::mutex mtx_;                 // защищает очереди и ошибку
  std::deque<maze::Frame> inbox_;
  std::deque<OutFrame> outbox_;
  bool dead_ = false;
  std::string error_;
};

} // namespace client
