#pragma once
// Тонкие помощники над БАЗОВЫМИ сокетами POSIX (socket/bind/listen/accept/
// recv/send/poll). Обёрток-классов нет: fd — обычный int, ошибки — в string.
// Требование проекта: только базовые сокеты, никаких библиотечных TcpClient.
#include <cstddef>
#include <cstdint>
#include <string>
#include <sys/types.h>
#include <vector>

namespace maze::net {

struct Addr {
  std::string host;      // IP или имя (getaddrinfo)
  uint16_t port = 0;
};

// Разбор "host" или "host:port". false — битый синтаксис.
bool parse_addr(const std::string& s, Addr& out, uint16_t default_port);

// Слушающий неблокирующий TCP-сокет (SO_REUSEADDR). -1 — ошибка в err.
int tcp_listen(uint16_t port, std::string& err);

// Подключение с таймаутом (мс), блокирующее до успеха/таймаута.
int tcp_connect(const std::string& host, uint16_t port, int timeout_ms, std::string& err);

// Привязанный UDP-сокет; port=0 — системный порт. Неблокирующий.
int udp_socket(uint16_t port, std::string& err);

// Локальный порт сокета (getsockname) — для логов и тестов. 0 — ошибка.
uint16_t local_port(int fd, std::string& err);

void set_nonblock(int fd, bool on = true);
void set_nodelay(int fd);            // TCP_NODELAY для интерактивного канала
void close_fd(int fd);

// Отправка всего буфера (цикл send). false — ошибка/обрыв.
bool send_all(int fd, const void* p, size_t n, std::string& err);

// Однократный recv (неблокирующий fd — вернёт 0 или EAGAIN). -1 — ошибка.
ssize_t recv_some(int fd, uint8_t* buf, size_t max, std::string& err);

struct UdpPeer {
  std::string host;
  uint16_t port = 0;
};

// Приём датаграммы (неблокирующий fd). n>=0 — размер, -1 — ошибка/EAGAIN.
ssize_t udp_recv(int fd, std::vector<uint8_t>& out, UdpPeer& from, std::string& err);

// Отправка датаграммы на адрес.
bool udp_send(int fd, const void* p, size_t n, const std::string& host,
              uint16_t port, std::string& err);

} // namespace maze::net
