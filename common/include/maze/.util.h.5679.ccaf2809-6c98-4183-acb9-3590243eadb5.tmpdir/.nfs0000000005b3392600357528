#pragma once
// Утилиты байтового кодирования: Buffer, Writer, Reader.
// Порядок байтов — little-endian (см. docs/PROTOCOL.md, раздел 2).
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

namespace maze {

using Buffer = std::vector<uint8_t>;

// Накопитель байтов при кодировании сообщений.
struct Writer {
  Buffer& out;
  explicit Writer(Buffer& b) : out(b) {}
  void u8(uint8_t v);
  void i8(int8_t v);
  void u16(uint16_t v);
  void i16(int16_t v);
  void u32(uint32_t v);
  void u64(uint64_t v);
  void raw(const void* p, size_t n);
  void str(const std::string& s);          // [u16 длина][UTF-8 байты]
};

// Разбор байтов с контролем границ: после первой ошибки ok=false,
// дальнейшие чтения возвращают 0 — сообщение считается некорректным.
struct Reader {
  const uint8_t* data = nullptr;
  size_t size = 0;
  size_t pos = 0;
  bool ok = true;

  Reader() = default;
  Reader(const uint8_t* d, size_t n) : data(d), size(n) {}
  explicit Reader(const Buffer& b) : data(b.data()), size(b.size()) {}

  bool need(size_t n);                     // хватает ли остатка
  size_t remaining() const { return ok ? (size - pos) : 0; }

  uint8_t  u8();
  int8_t   i8();
  uint16_t u16();
  int16_t  i16();
  uint32_t u32();
  uint64_t u64();
  std::string str(size_t max_len);         // [u16 длина][байты]
  Buffer   raw(size_t n);
};

std::string to_hex(const uint8_t* p, size_t n);
std::string to_hex(const Buffer& b);
// Разбор hex-строки; false — посторонние символы.
bool from_hex(const std::string& hex, Buffer& out);

} // namespace maze
