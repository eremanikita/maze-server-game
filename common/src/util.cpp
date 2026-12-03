// Реализация Writer/Reader (little-endian) и hex-утилит.
#include "maze/util.h"

namespace maze {

void Writer::u8(uint8_t v) { out.push_back(v); }
void Writer::i8(int8_t v) { out.push_back(static_cast<uint8_t>(v)); }

void Writer::u16(uint16_t v) {
  out.push_back(static_cast<uint8_t>(v & 0xFF));
  out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}
void Writer::i16(int16_t v) { u16(static_cast<uint16_t>(v)); }

void Writer::u32(uint32_t v) {
  for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}
void Writer::u64(uint64_t v) {
  for (int i = 0; i < 8; ++i) out.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}

void Writer::raw(const void* p, size_t n) {
  const uint8_t* b = static_cast<const uint8_t*>(p);
  out.insert(out.end(), b, b + n);
}

void Writer::str(const std::string& s) {
  u16(static_cast<uint16_t>(s.size()));
  raw(s.data(), s.size());
}

bool Reader::need(size_t n) {
  if (!ok) return false;
  if (pos + n > size) {
    ok = false;
    return false;
  }
  return true;
}

uint8_t Reader::u8() {
  if (!need(1)) return 0;
  return data[pos++];
}
int8_t Reader::i8() { return static_cast<int8_t>(u8()); }

uint16_t Reader::u16() {
  if (!need(2)) return 0;
  uint16_t v = static_cast<uint16_t>(data[pos]) |
                (static_cast<uint16_t>(data[pos + 1]) << 8);
  pos += 2;
  return v;
}
int16_t Reader::i16() { return static_cast<int16_t>(u16()); }

uint32_t Reader::u32() {
  if (!need(4)) return 0;
  uint32_t v = 0;
  for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(data[pos + i]) << (8 * i);
  pos += 4;
  return v;
}

uint64_t Reader::u64() {
  if (!need(8)) return 0;
  uint64_t v = 0;
  for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(data[pos + i]) << (8 * i);
  pos += 8;
  return v;
}

std::string Reader::str(size_t max_len) {
  uint16_t n = u16();
  if (!ok) return {};
  if (n > max_len) {
    ok = false;
    return {};
  }
  if (!need(n)) return {};
  std::string s(reinterpret_cast<const char*>(data + pos), n);
  pos += n;
  return s;
}

Buffer Reader::raw(size_t n) {
  if (!need(n)) return {};
  Buffer b(data + pos, data + pos + n);
  pos += n;
  return b;
}

static const char* kHexDigits = "0123456789abcdef";

std::string to_hex(const uint8_t* p, size_t n) {
  std::string s;
  s.reserve(n * 2);
  for (size_t i = 0; i < n; ++i) {
    s.push_back(kHexDigits[p[i] >> 4]);
    s.push_back(kHexDigits[p[i] & 0x0F]);
  }
  return s;
}

std::string to_hex(const Buffer& b) { return to_hex(b.data(), b.size()); }

static int hex_val(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool from_hex(const std::string& hex, Buffer& out) {
  if (hex.size() % 2 != 0) return false;
  out.clear();
  out.reserve(hex.size() / 2);
  for (size_t i = 0; i < hex.size(); i += 2) {
    int hi = hex_val(hex[i]), lo = hex_val(hex[i + 1]);
    if (hi < 0 || lo < 0) return false;
    out.push_back(static_cast<uint8_t>((hi << 4) | lo));
  }
  return true;
}

} // namespace maze
