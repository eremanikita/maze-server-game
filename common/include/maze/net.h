#pragma once
// Тонкие помощники над БАЗОВЫМИ сокетами. Обёрток-классов нет: fd — обычный
// int, ошибки — в string. Требование проекта: только базовые сокеты,
// никаких библиотечных TcpClient.
//
// Переносимость: Linux/macOS — POSIX (socket/bind/listen/accept/recv/send/
// poll), Windows — Winsock2 (WSAStartup/select/closesocket). Различия
// спрятаны в net.cpp; прочий код работает через fd (int), net::wait_events
// и net::accept_conn.
#ifdef _WIN32
// inet_ntop/inet_pton доступны с Windows Vista — заявляем уровень API
// (для MinGW обязательно, MSVC и так современный).
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
// select() на Windows ограничен размером fd_set (по умолчанию 64);
// сервер держит до MAX_CONNS(128) + 2 служебных — расширяем до 512.
#ifndef FD_SETSIZE
#define FD_SETSIZE 512
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace maze::net {

// Переносимый размер io-операции (на Windows ssize_t отсутствует в MSVC).
#ifdef _WIN32
using ssize = int;
#else
using ssize = ::ssize_t;
#endif

struct Addr {
  std::string host;      // IP или имя (getaddrinfo)
  uint16_t port = 0;
};

// Инициализация сокетной подсистемы: WSAStartup на Windows, no-op на POSIX.
// Вызвать в начале main; создание сокетов также лениво само инициализирует.
bool init(std::string& err);

// Разбор "host" или "host:port". False — битый синтаксис.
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

// Принять соединение с неблокирующего слушающего сокета.
// fd >= 0 — новое соединение; -1: err пустая — ждущих нет, непустая — ошибка.
int accept_conn(int listen_fd, std::string& err);

// Мультиплексирование: poll на POSIX, select на Windows.
struct PollEntry {
  int fd = -1;
  bool wantWrite = false;   // по умолчанию ждём читаемость
  bool readable = false;    // есть данные / соединение закрыто (recv==0)
  bool writable = false;
  bool error = false;       // POLLERR/POLLNVAL (POSIX), ошибка сокета (Win)
};
// Ждёт события на массиве записей (timeout_ms < 0 — бесконечно).
// Возврат: число записей с событиями (0 — таймаут/прерывание), -1 — err.
int wait_events(PollEntry* entries, size_t n, int timeout_ms, std::string& err);

// Отправка всего буфера (цикл send). false — ошибка/обрыв.
bool send_all(int fd, const void* p, size_t n, std::string& err);

// Однократный recv (неблокирующий fd — вернёт 0 или EAGAIN). -1 — ошибка.
ssize recv_some(int fd, uint8_t* buf, size_t max, std::string& err);

struct UdpPeer {
  std::string host;
  uint16_t port = 0;
};

// Приём датаграммы (неблокирующий fd). k>=0 — размер, -1 — ошибка/нет данных.
ssize udp_recv(int fd, std::vector<uint8_t>& out, UdpPeer& from, std::string& err);

// Отправка датаграммы на адрес.
bool udp_send(int fd, const void* p, size_t n, const std::string& host,
              uint16_t port, std::string& err);

} // namespace maze::net
