#include "net_client.h"

#include <cerrno>
#include <cstring>
#include <poll.h>
#include <utility>

#include "maze/version.h"

namespace client {

NetClient::~NetClient() { disconnect(); }

bool NetClient::connect(const std::string& host, uint16_t tcpPort, uint16_t udpPort,
                        std::string& err) {
  disconnect();
  const int tcp = maze::net::tcp_connect(host, tcpPort, 5000, err);
  if (tcp < 0) return false;
  // tcp_connect возвращает НЕблокирующий fd, а send_all() не ждёт доступности
  // записи (EAGAIN для него ошибка). Переводим сокет в блокирующий режим:
  // поток отправляет только после POLLOUT, чтение — только после POLLIN,
  // так что long-blocking здесь невозможен, а send_all допишет остаток.
  maze::net::set_nonblock(tcp, false);
  const int udp = maze::net::udp_socket(0, err);
  if (udp < 0) {
    maze::net::close_fd(tcp);
    return false;
  }
  host_ = host;
  tcpPort_ = tcpPort;
  udpPort_ = udpPort;
  tcpFd_ = tcp;
  udpFd_ = udp;
  {
    std::lock_guard<std::mutex> lk(mtx_);
    dead_ = false;
    error_.clear();
    inbox_.clear();
    outbox_.clear();
  }
  running_ = true;
  thread_ = std::thread(&NetClient::run, this);
  return true;
}

void NetClient::disconnect() {
  if (thread_.joinable()) {
    running_ = false;
    thread_.join();
  }
  if (tcpFd_ >= 0) {
    maze::net::close_fd(tcpFd_);
    tcpFd_ = -1;
  }
  if (udpFd_ >= 0) {
    maze::net::close_fd(udpFd_);
    udpFd_ = -1;
  }
  {
    std::lock_guard<std::mutex> lk(mtx_);
    inbox_.clear();
    outbox_.clear();
  }
}

bool NetClient::alive() const {
  std::lock_guard<std::mutex> lk(mtx_);
  return running_ && !dead_;
}

std::string NetClient::error() const {
  std::lock_guard<std::mutex> lk(mtx_);
  return error_;
}

// --- Исходящие сообщения ---

void NetClient::hello(const std::string& nick) {
  maze::MHello m;
  m.proto = maze::cfg::PROTO_VERSION;
  m.nick = nick;
  enqueue(false, maze::Msg::Hello, maze::encode(m));
}

void NetClient::login(const std::string& login, const std::string& pass) {
  maze::MLogin m;
  m.login = login;
  m.pass = pass;
  enqueue(false, maze::Msg::Login, maze::encode(m));
}

void NetClient::registerAccount(const std::string& login, const std::string& pass) {
  maze::MRegister m;
  m.login = login;
  m.pass = pass;
  enqueue(false, maze::Msg::Register, maze::encode(m));
}

void NetClient::createRoom(const std::string& name) {
  maze::MCreateRoom m;
  m.name = name;
  enqueue(false, maze::Msg::CreateRoom, maze::encode(m));
}

void NetClient::joinRoom(uint32_t roomId, maze::Role role) {
  maze::MJoinRoom m;
  m.room = roomId;
  m.role = static_cast<uint8_t>(role);
  enqueue(false, maze::Msg::JoinRoom, maze::encode(m));
}

void NetClient::leaveRoom() {
  maze::MLeaveRoom m;
  enqueue(false, maze::Msg::LeaveRoom, maze::encode(m));
}

void NetClient::chat(uint8_t scope, const std::string& text) {
  maze::MChatSend m;
  m.scope = scope;
  m.text = text;
  enqueue(false, maze::Msg::ChatSend, maze::encode(m));
}

void NetClient::refreshLobby() {
  maze::MRefreshLobby m;
  enqueue(false, maze::Msg::RefreshLobby, maze::encode(m));
}

void NetClient::sendPing(uint32_t clientMs) {
  maze::MPing m;
  m.t = clientMs;
  enqueue(false, maze::Msg::Ping, maze::encode(m));
}

void NetClient::sendInput(int8_t dx, int8_t dy) {
  maze::MInput m;
  m.dx = dx;
  m.dy = dy;
  enqueue(true, maze::Msg::Input, maze::encode(m));
}

void NetClient::udpBind(uint64_t token) {
  maze::MUdpBind m;
  m.token = token;
  enqueue(true, maze::Msg::UdpBind, maze::encode(m));
}

bool NetClient::takeFrame(maze::Frame& out) {
  std::lock_guard<std::mutex> lk(mtx_);
  if (inbox_.empty()) return false;
  out = std::move(inbox_.front());
  inbox_.pop_front();
  return true;
}

// --- Внутреннее ---

void NetClient::enqueue(bool udp, maze::Msg type, const maze::Buffer& payload) {
  OutFrame f;
  f.udp = udp;
  f.type = type;
  f.payload = payload;
  std::lock_guard<std::mutex> lk(mtx_);
  if (dead_) return;   // после разрыва исходящие больше не нужны
  outbox_.push_back(std::move(f));
}

void NetClient::pushInbox(const maze::Frame& f) {
  std::lock_guard<std::mutex> lk(mtx_);
  if (inbox_.size() >= 4096) return;   // защита от переполнения очереди
  inbox_.push_back(f);
}

void NetClient::fail(const std::string& reason) {
  std::lock_guard<std::mutex> lk(mtx_);
  if (!dead_) {
    dead_ = true;
    error_ = reason;
  }
}

void NetClient::run() {
  maze::FrameAccumulator acc;          // разбор TCP-потока на кадры
  std::vector<uint8_t> rbuf(65536);
  std::deque<OutFrame> tcpPending;     // исходящие TCP-кадры (порядок важен)

  while (running_) {
    // 1. Забираем исходящие; UDP-датаграммы уходят сразу (сокет неблокирующий,
    //    потери не критичны — INPUT повторит heartbeat, UDP_BIND — таймер).
    //    Датаграмма = [u8 тип][нагрузка] — собирается через dgram().
    {
      std::lock_guard<std::mutex> lk(mtx_);
      while (!outbox_.empty()) {
        OutFrame f = std::move(outbox_.front());
        outbox_.pop_front();
        if (f.udp) {
          const maze::Buffer dg = maze::dgram(f.type, f.payload);
          std::string e;
          maze::net::udp_send(udpFd_, dg.data(), dg.size(), host_, udpPort_, e);
        } else {
          tcpPending.push_back(std::move(f));
        }
      }
    }

    // 2. Ожидание событий на обоих сокетах; запись — только при наличии кадров.
    pollfd fds[2];
    fds[0].fd = tcpFd_;
    fds[0].events = POLLIN | (tcpPending.empty() ? 0 : POLLOUT);
    fds[0].revents = 0;
    fds[1].fd = udpFd_;
    fds[1].events = POLLIN;
    fds[1].revents = 0;
    const int rc = ::poll(fds, 2, 100);
    if (rc < 0) {
      if (errno == EINTR) continue;
      fail(std::string("poll: ") + std::strerror(errno));
      break;
    }
    if (rc == 0) continue;

    // 3. Отправка TCP-кадров (fd блокирующий, POLLOUT гарантирует место).
    if (!tcpPending.empty() && (fds[0].revents & POLLOUT)) {
      bool ok = true;
      while (!tcpPending.empty()) {
        const OutFrame& f = tcpPending.front();
        const maze::Buffer wire = maze::frame(f.type, f.payload);
        std::string e;
        if (!maze::net::send_all(tcpFd_, wire.data(), wire.size(), e)) {
          fail("отправка: " + e);
          ok = false;
          break;
        }
        tcpPending.pop_front();
      }
      if (!ok) break;
    }

    // 4. Ошибки сокета.
    if (fds[0].revents & (POLLERR | POLLNVAL)) {
      fail("сокет TCP в ошибке");
      break;
    }

    // 5. Чтение TCP: POLLIN (+POLLHUP — сначала дочитываем данные).
    if (fds[0].revents & (POLLIN | POLLHUP)) {
      std::string e;
      const ssize_t n = maze::net::recv_some(tcpFd_, rbuf.data(), rbuf.size(), e);
      if (n > 0) {
        acc.feed(rbuf.data(), static_cast<size_t>(n));
        maze::Frame f;
        while (acc.next(f)) pushInbox(f);
        if (acc.broken()) {
          fail("битый кадр от сервера");
          break;
        }
      } else if (n == 0) {
        // POLLIN без данных — сервер закрыл соединение.
        fail("соединение закрыто сервером");
        break;
      } else if (!e.empty()) {
        fail("приём: " + e);
        break;
      }
      // n < 0 с пустой ошибкой — данных нет (EAGAIN/EINTR), пробуждение ложное.
    }

    // 6. Чтение UDP: вычитываем все накопившиеся датаграммы.
    if (fds[1].revents & POLLIN) {
      for (;;) {
        std::vector<uint8_t> dg;
        maze::net::UdpPeer peer;
        std::string e;
        const ssize_t n = maze::net::udp_recv(udpFd_, dg, peer, e);
        if (n <= 0) break;   // пусто (EAGAIN) или ошибка чтения
        maze::Frame f;
        if (maze::parse_dgram(dg.data(), dg.size(), f)) pushInbox(f);
      }
    }
  }
  running_ = false;
}

} // namespace client
