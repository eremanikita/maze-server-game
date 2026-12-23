// Реализация тонких хелперов над базовыми сокетами. Каждый вызов здесь —
// прямой syscall socket()/bind()/listen()/connect()/recv()/send()/poll().
// Платформенные различия (POSIX против Winsock2) локализованы в этом файле.
#include "maze/net.h"

#include <cstring>
#include <mutex>
#include <system_error>
#include <vector>

#ifndef _WIN32
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#endif

namespace maze::net {

namespace {

// ---------- Платформенные детали ----------

#ifdef _WIN32

// Ленивая однократная инициализация Winsock (WSAStartup потокобезопасен,
// но call_once экономичнее и гарантирует порядок).
bool g_wsa_ok = false;
void ensure_init() {
  static std::once_flag flag;
  std::call_once(flag, [] {
    WSADATA data;
    g_wsa_ok = ::WSAStartup(MAKEWORD(2, 2), &data) == 0;
  });
}

int last_errno() { return ::WSAGetLastError(); }

std::string errno_text(int e) {
  return std::to_string(e) + ": " + std::system_category().message(e);
}

bool err_would_block(int e) { return e == WSAEWOULDBLOCK; }
bool err_interrupted(int e) { return e == WSAEINTR; }
// На Windows неблокирующий connect() сообщает «в процессе» через
// WSAEWOULDBLOCK; WSAEINPROGRESS — для совместимости тоже принимаем.
bool err_in_progress(int e) { return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS; }

constexpr int kMsgNoSignal = 0;   // SIGPIPE на Windows не существует

// Дескриптор сокета: SOCKET (UINT_PTR) храним как int — влезает.
using sock_handle = SOCKET;
constexpr sock_handle BAD_SOCKET = INVALID_SOCKET;
inline sock_handle as_sock(int fd) { return static_cast<sock_handle>(fd); }
inline int as_fd(sock_handle s) { return static_cast<int>(s); }
inline bool sock_bad(sock_handle s) { return s == BAD_SOCKET; }
inline int sock_close(sock_handle s) { return ::closesocket(s); }

using sock_len = int;

#else   // POSIX

void ensure_init() {}   // инициализация не нужна

int last_errno() { return errno; }

std::string errno_text(int e) {
  return std::string(std::strerror(e)) + " (" + std::to_string(e) + ")";
}

bool err_would_block(int e) { return e == EAGAIN || e == EWOULDBLOCK; }
bool err_interrupted(int e) { return e == EINTR; }
bool err_in_progress(int e) { return e == EINPROGRESS; }

constexpr int kMsgNoSignal = MSG_NOSIGNAL;

using sock_handle = int;
constexpr sock_handle BAD_SOCKET = -1;
inline sock_handle as_sock(int fd) { return fd; }
inline int as_fd(sock_handle s) { return s; }
inline bool sock_bad(sock_handle s) { return s < 0; }
inline int sock_close(sock_handle s) { return ::close(s); }

using sock_len = socklen_t;

#endif

sock_handle make_socket(int family, int type, int protocol, std::string& err) {
  ensure_init();
#ifdef _WIN32
  if (!g_wsa_ok) {
    err = "WSAStartup не выполнен";
    return BAD_SOCKET;
  }
#endif
  sock_handle s = ::socket(family, type, protocol);
  if (sock_bad(s)) err = "socket: " + errno_text(last_errno());
  return s;
}

} // namespace

// ---------- Инициализация ----------

bool init(std::string& err) {
  ensure_init();
#ifdef _WIN32
  if (!g_wsa_ok) {
    err = "WSAStartup: " + errno_text(::WSAGetLastError());
    return false;
  }
#else
  (void)err;
#endif
  return true;
}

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

// ---------- Настройки/закрытие ----------

void set_nonblock(int fd, bool on) {
#ifdef _WIN32
  u_long mode = on ? 1 : 0;
  ::ioctlsocket(as_sock(fd), FIONBIO, &mode);
#else
  int flags = ::fcntl(fd, F_GETFL, 0);
  if (flags < 0) return;
  if (on) flags |= O_NONBLOCK;
  else flags &= ~O_NONBLOCK;
  ::fcntl(fd, F_SETFL, flags);
#endif
}

void set_nodelay(int fd) {
  int one = 1;
  ::setsockopt(as_sock(fd), IPPROTO_TCP, TCP_NODELAY,
               reinterpret_cast<const char*>(&one), sizeof(one));
#ifdef __APPLE__
  // macOS: MSG_NOSIGNAL в send() не гарантирован — подавляем SIGPIPE
  // на уровне сокета (на Linux/Windows этот код не компилируется).
  ::setsockopt(as_sock(fd), SOL_SOCKET, SO_NOSIGPIPE,
               reinterpret_cast<const char*>(&one), sizeof(one));
#endif
}

void close_fd(int fd) {
  if (fd >= 0) sock_close(as_sock(fd));
}

uint16_t local_port(int fd, std::string& err) {
  sockaddr_in a{};
  sock_len len = sizeof(a);
  if (::getsockname(as_sock(fd), reinterpret_cast<sockaddr*>(&a), &len) != 0) {
    err = "getsockname: " + errno_text(last_errno());
    return 0;
  }
  return ntohs(a.sin_port);
}

// ---------- Серверные сокеты ----------

int tcp_listen(uint16_t port, std::string& err) {
  sock_handle s = make_socket(AF_INET, SOCK_STREAM, 0, err);
  if (sock_bad(s)) return -1;
  int one = 1;
  ::setsockopt(s, SOL_SOCKET, SO_REUSEADDR,
               reinterpret_cast<const char*>(&one), sizeof(one));
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  a.sin_port = htons(port);
  if (::bind(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) {
    err = "bind: " + errno_text(last_errno()) + " (port " + std::to_string(port) + ")";
    sock_close(s);
    return -1;
  }
  if (::listen(s, 64) != 0) {
    err = "listen: " + errno_text(last_errno());
    sock_close(s);
    return -1;
  }
  set_nonblock(as_fd(s));
  return as_fd(s);
}

int accept_conn(int listen_fd, std::string& err) {
  for (;;) {  // принимаем все ожидающие соединения (сокет неблокирующий)
    sock_handle s = ::accept(as_sock(listen_fd), nullptr, nullptr);
    if (!sock_bad(s)) return as_fd(s);
    int e = last_errno();
    if (err_interrupted(e)) continue;
    if (err_would_block(e)) {   // очередь пуста — не ошибка
      err.clear();
      return -1;
    }
    err = "accept: " + errno_text(e);
    return -1;
  }
}

// ---------- Клиентские сокеты ----------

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
    sock_handle s = make_socket(p->ai_family, p->ai_socktype, p->ai_protocol, err);
    if (sock_bad(s)) continue;
    set_nonblock(as_fd(s));
    if (::connect(s, p->ai_addr, p->ai_addrlen) == 0) {
      fd = as_fd(s);
      break;
    }
    if (!err_in_progress(last_errno())) {   // не «подключение в процессе»
      sock_close(s);
      continue;
    }
    PollEntry we{};
    we.fd = as_fd(s);
    we.wantWrite = true;
    std::string werr;
    if (wait_events(&we, 1, timeout_ms, werr) <= 0) {   // таймаут
      sock_close(s);
      continue;
    }
    int soerr = 0;
    sock_len sl = sizeof(soerr);
    ::getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soerr), &sl);
    if (soerr != 0) {
      sock_close(s);
      continue;
    }
    fd = as_fd(s);
    break;
  }
  ::freeaddrinfo(res);
  if (fd < 0) {
    err = "connect to " + host + ":" + std::to_string(port) + " failed: " +
          errno_text(last_errno());
    return -1;
  }
  set_nodelay(fd);
  return fd;   // остаётся НЕблокирующим: приём — через wait_events
}

// ---------- UDP ----------

int udp_socket(uint16_t port, std::string& err) {
  sock_handle s = make_socket(AF_INET, SOCK_DGRAM, 0, err);
  if (sock_bad(s)) return -1;
  // Всегда биндимся: port == 0 -> система выдаёт свободный (ephemeral) порт.
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  a.sin_port = htons(port);
  if (::bind(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) {
    err = "udp bind: " + errno_text(last_errno()) + " (port " + std::to_string(port) + ")";
    sock_close(s);
    return -1;
  }
  set_nonblock(as_fd(s));
  return as_fd(s);
}

// ---------- Мультиплексирование ----------

int wait_events(PollEntry* entries, size_t n, int timeout_ms, std::string& err) {
  if (entries == nullptr || n == 0) return 0;
  for (size_t i = 0; i < n; ++i) {
    entries[i].readable = false;
    entries[i].writable = false;
    entries[i].error = false;
  }
#ifdef _WIN32
  fd_set readfds, writefds, errfds;
  FD_ZERO(&readfds);
  FD_ZERO(&writefds);
  FD_ZERO(&errfds);
  for (size_t i = 0; i < n; ++i) {
    sock_handle s = as_sock(entries[i].fd);
    if (entries[i].wantWrite) FD_SET(s, &writefds);
    else FD_SET(s, &readfds);
    FD_SET(s, &errfds);
  }
  timeval tv{};
  timeval* ptv = nullptr;
  if (timeout_ms >= 0) {
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    ptv = &tv;
  }
  int rc = ::select(0, &readfds, &writefds, &errfds, ptv);
  if (rc == SOCKET_ERROR) {
    err = "select: " + errno_text(::WSAGetLastError());
    return -1;
  }
  int ready = 0;
  for (size_t i = 0; i < n; ++i) {
    sock_handle s = as_sock(entries[i].fd);
    entries[i].readable = FD_ISSET(s, &readfds) != 0;
    entries[i].writable = FD_ISSET(s, &writefds) != 0;
    entries[i].error = FD_ISSET(s, &errfds) != 0;
    if (entries[i].readable || entries[i].writable || entries[i].error) ++ready;
  }
  return ready;
#else
  std::vector<pollfd> fds(n);
  for (size_t i = 0; i < n; ++i) {
    fds[i].fd = entries[i].fd;
    fds[i].events = entries[i].wantWrite ? POLLOUT : POLLIN;
    fds[i].revents = 0;
  }
  int rc = ::poll(fds.data(), static_cast<nfds_t>(n), timeout_ms);
  if (rc < 0) {
    if (err_interrupted(errno)) return 0;   // сигнал — как «таймаут»
    err = "poll: " + errno_text(errno);
    return -1;
  }
  int ready = 0;
  for (size_t i = 0; i < n; ++i) {
    const short re = fds[i].revents;
    // HUP трактуем как читаемость: дочитываем данные, затем recv() == 0.
    entries[i].readable = (re & (POLLIN | POLLHUP)) != 0;
    entries[i].writable = (re & POLLOUT) != 0;
    entries[i].error = (re & (POLLERR | POLLNVAL)) != 0;
    if (re != 0) ++ready;
  }
  return ready;
#endif
}

// ---------- Приём/отправка ----------

bool send_all(int fd, const void* p, size_t n, std::string& err) {
  const uint8_t* b = static_cast<const uint8_t*>(p);
  size_t off = 0;
  while (off < n) {
    const ssize_t k = ::send(as_sock(fd), reinterpret_cast<const char*>(b + off),
                             static_cast<sock_len>(n - off), kMsgNoSignal);
    if (k < 0) {
      if (err_interrupted(last_errno())) continue;
      err = "send: " + errno_text(last_errno());
      return false;
    }
    off += static_cast<size_t>(k);
  }
  return true;
}

ssize recv_some(int fd, uint8_t* buf, size_t max, std::string& err) {
  const ssize_t k = ::recv(as_sock(fd), reinterpret_cast<char*>(buf),
                           static_cast<sock_len>(max), 0);
  if (k < 0) {
    const int e = last_errno();
    if (err_would_block(e) || err_interrupted(e)) {
      err.clear();                       // данных пока нет — не ошибка
      return -1;
    }
    err = "recv: " + errno_text(e);
    return -1;
  }
  return k;   // 0 — соединение закрыто противоположной стороной
}

ssize udp_recv(int fd, std::vector<uint8_t>& out, UdpPeer& from, std::string& err) {
  uint8_t buf[2048];
  sockaddr_in sa{};
  sock_len sl = sizeof(sa);
  const ssize_t k = ::recvfrom(as_sock(fd), reinterpret_cast<char*>(buf),
                               sizeof(buf), 0, reinterpret_cast<sockaddr*>(&sa), &sl);
  if (k < 0) {
    const int e = last_errno();
    if (err_would_block(e) || err_interrupted(e)) {
      err.clear();
      return -1;
    }
    err = "recvfrom: " + errno_text(e);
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
  const ssize_t k = ::sendto(as_sock(fd), reinterpret_cast<const char*>(p),
                             static_cast<sock_len>(n), kMsgNoSignal,
                             reinterpret_cast<const sockaddr*>(&a), sizeof(a));
  if (k < 0) {
    err = "sendto: " + errno_text(last_errno());
    return false;
  }
  return true;
}

} // namespace maze::net
