#pragma once
// История чата: лобби и комната в одном журнале, не более 50 записей.
#include <cstdint>
#include <string>
#include <vector>

namespace client {

struct ChatEntry {
  uint8_t scope = 0;     // 0 — лобби, 1 — комната
  std::string from;      // ник отправителя
  std::string text;      // текст (UTF-8)
  double at = 0.0;       // время сессии, с (для затухания оверлея)
};

class ChatLog {
 public:
  void push(uint8_t scope, const std::string& from, const std::string& text, double at);
  // Последние n записей области scope в хронологическом порядке.
  std::vector<const ChatEntry*> tail(uint8_t scope, size_t n) const;
  void clear() { entries_.clear(); }

 private:
  std::vector<ChatEntry> entries_;   // лишние сверх 50 вытесняются с начала
};

} // namespace client
