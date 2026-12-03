// Тонкие хелперы над базовыми POSIX-сокетами. Каждый вызов здесь —
// прямой syscall socket()/bind()/listen()/connect()/recv()/send()/poll().
#include "maze/net.h"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace maze::net {

bool parse_addr(const std::string& s, Addr& out, uint16_t default_port) {
  if (s.empty()) return false;
  size_t colon = s.rfind(':');
  if (colon == std::string::npos) {
    out.host = s;
    out.port = default_port;
    return !out.host.empty();
  }
  out.host = s.substr(0, colon);
  std::string port_str = s.substr(colon + 1);
  if (out.host.empty() || port_str.empty() || port_str.size() > 5) return false;
  uint32_t p = 0;
  for (char c : port_str) {
    if (c < '0' || c > '9') return false;
    p = p * 10 + static_cast<uint32_t>(c - '0');
    if (p > 65535) return false;
  }
  out.port = static_cast<uint16_t>(p);
  return true;
}

void set_nonblock(int fd, bool on) {
  int flags = ::fcntl(fd, F_GETFL, 0);
  if (flags < 0) return;
  if (on) flags |= O_NONBLOCK;
  else flags &= ~O_NONBLOCK;
  ::fcntl(fd, F_SETFL, flags);
}

void set_nodelay(int fd) {
  int one = 1;
  ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#ifdef __APPLE__
  // macOS: MSG_NOSIGNAL в send() не гарантирован — подавляем SIGPIPE
  // на уровне сокета (на Linux этот код не компилируется).
  ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
}

void close_fd(int fd) {
  if (fd >= 0) ::close(fd);
}

uint16_t local_port(int fd, std::string& err) {
  sockaddr_in a{};
  socklen_t len = sizeof(a);
  if (::getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len) != 0) {
    err = std::string("getsockname: ") + std::strerror(errno);
    return 0;
  }
  return ntohs(a.sin_port);
}

int tcp_listen(uint16_t port, std::string& err) {
  int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    err = std::string("socket: ") + std::strerror(errno);
    return -1;
  }
  int one = 1;
  ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  a.sin_port = htons(port);
  if (::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) {
    err = "bind: " + std::string(std::strerror(errno)) + " (port " +
          std::to_string(port) + ")";
    ::close(fd);
    return -1;
  }
  if (::listen(fd, 64) != 0) {
    err = std::string("listen: ") + std::strerror(errno);
    ::close(fd);
    return -1;
  }
  set_nonblock(fd);
  return fd;
}

int tcp_connect(const std::string& host, uint16_t port, int timeout_ms,
                std::string& err) {
  addrinfo hints{};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* res = nullptr;
  int rc = ::getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res);
  if (rc != 0) {
    err = std::string("getaddrinfo: ") + ::gai_strerror(rc);
    return -1;
  }
  int fd = -1;
  for (addrinfo* p = res; p != nullptr; p = p->ai_next) {
    int try_fd = ::socket(p->ai_family, p->ai_socktype, p->ai_protocol);
    if (try_fd < 0) continue;
    set_nonblock(try_fd);
    if (::connect(try_fd, p->ai_addr, p->ai_addrlen) == 0) {
      fd = try_fd;
      break;
    }
    if (errno != EINPROGRESS) {
      ::close(try_fd);
      continue;
    }
    pollfd pfd{};
    pfd.fd = try_fd;
    pfd.events = POLLOUT;
    int pr = ::poll(&pfd, 1, timeout_ms);
    if (pr <= 0) {                       // таймаут или ошибка poll
      ::close(try_fd);
      continue;
    }
    int soerr = 0;
    socklen_t sl = sizeof(soerr);
    ::getsockopt(try_fd, SOL_SOCKET, SO_ERROR, &soerr, &sl);
    if (soerr != 0) {
      ::close(try_fd);
      continue;
    }
    fd = try_fd;
    break;
  }
  ::freeaddrinfo(res);
  if (fd < 0) {
    err = "connect to " + host + ":" + std::to_string(port) + " failed: " +
          std::strerror(errno);
    return -1;
  }
  set_nodelay(fd);
  return fd;   // остаётся НЕблокирующим: приём — через poll()
}

int udp_socket(uint16_t port, std::string& err) {
  int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0) {
    err = std::string("socket: ") + std::strerror(errno);
    return -1;
  }
  // Всегда биндимся: port == 0 -> система выдаёт свободный (ephemeral) порт.
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  a.sin_port = htons(port);
  if (::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) {
    err = "udp bind: " + std::string(std::strerror(errno)) + " (port " +
          std::to_string(port) + ")";
    ::close(fd);
    return -1;
  }
  set_nonblock(fd);
  return fd;
}

bool send_all(int fd, const void* p, size_t n, std::string& err) {
  const uint8_t* b = static_cast<const uint8_t*>(p);
  size_t off = 0;
  while (off < n) {
    ssize_t k = ::send(fd, b + off, n - off, MSG_NOSIGNAL);
    if (k < 0) {
      if (errno == EINTR) continue;
      err = std::string("send: ") + std::strerror(errno);
      return false;
    }
    off += static_cast<size_t>(k);
  }
  return true;
}

ssize_t recv_some(int fd, uint8_t* buf, size_t max, std::string& err) {
  ssize_t k = ::recv(fd, buf, max, 0);
  if (k < 0) {
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
      err.clear();                       // данных пока нет — не ошибка
      return -1;
    }
    err = std::string("recv: ") + std::strerror(errno);
    return -1;
  }
  return k;   // 0 — соединение закрыто противоположной стороной
}

ssize_t udp_recv(int fd, std::vector<uint8_t>& out, UdpPeer& from, std::string& err) {
  uint8_t buf[2048];
  sockaddr_in sa{};
  socklen_t sl = sizeof(sa);
  ssize_t k = ::recvfrom(fd, buf, sizeof(buf), 0, reinterpret_cast<sockaddr*>(&sa), &sl);
  if (k < 0) {
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
      err.clear();
      return -1;
    }
    err = std::string("recvfrom: ") + std::strerror(errno);
    return -1;
  }
  out.assign(buf, buf + k);
  char ip[INET_ADDRSTRLEN] = {0};
  ::inet_ntop(AF_INET, &sa.sin_addr, ip, sizeof(ip));
  from.host = ip;
  from.port = ntohs(sa.sin_port);
  return k;
}

bool udp_send(int fd, const void* p, size_t n, const std::string& host,
              uint16_t port, std::string& err) {
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  if (::inet_pton(AF_INET, host.c_str(), &a.sin_addr) != 1) {
    // Не IP-литерал — резолвим имя.
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* res = nullptr;
    if (::getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || res == nullptr) {
      err = "resolve failed: " + host;
      return false;
    }
    a.sin_addr = reinterpret_cast<sockaddr_in*>(res->ai_addr)->sin_addr;
    ::freeaddrinfo(res);
  }
  ssize_t k = ::sendto(fd, p, n, 0, reinterpret_cast<sockaddr*>(&a), sizeof(a));
  if (k < 0) {
    err = std::string("sendto: ") + std::strerror(errno);
    return false;
  }
  return true;
}

} // namespace maze::net
