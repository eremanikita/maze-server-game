#include "chat.h"

#include <algorithm>

namespace client {

void ChatLog::push(uint8_t scope, const std::string& from, const std::string& text, double at) {
  ChatEntry e;
  e.scope = scope;
  e.from = from;
  e.text = text;
  e.at = at;
  entries_.push_back(std::move(e));
  if (entries_.size() > 50) entries_.erase(entries_.begin());
}

std::vector<const ChatEntry*> ChatLog::tail(uint8_t scope, size_t n) const {
  std::vector<const ChatEntry*> out;
  for (size_t i = entries_.size(); i-- > 0 && out.size() < n;) {
    if (entries_[i].scope == scope) out.push_back(&entries_[i]);
  }
  std::reverse(out.begin(), out.end());
  return out;
}

} // namespace client
