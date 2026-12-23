// Реализация топа побед (см. scores.h).
#include "scores.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace srv {

bool ScoresDb::load(const std::string& path) {
  path_ = path;
  wins_.clear();
  std::ifstream f(path);
  if (!f) return true;  // файла нет — пустая таблица
  std::string line;
  while (std::getline(f, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();  // CRLF-файл
    if (line.empty() || line[0] == '#') continue;
    // Ник может содержать пробелы: число побед — после ПОСЛЕДНЕГО пробела.
    auto sp = line.rfind(' ');
    if (sp == std::string::npos) continue;
    std::string nick = line.substr(0, sp);
    uint32_t w = 0;
    try {
      w = static_cast<uint32_t>(std::stoul(line.substr(sp + 1)));
    } catch (...) {
      continue;  // битая строка — пропускаем
    }
    if (!nick.empty()) wins_[nick] = w;
  }
  return true;
}

void ScoresDb::add_win(const std::string& nick) {
  ++wins_[nick];
  save();  // сохранение при каждом изменении (требование проекта)
}

std::vector<maze::TopScore> ScoresDb::top(size_t n) const {
  std::vector<maze::TopScore> rows;
  rows.reserve(wins_.size());
  for (const auto& [nick, w] : wins_) rows.push_back({nick, w});
  // По убыванию побед; при равенстве — по алфавиту (стабильный порядок).
  std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
    if (a.wins != b.wins) return a.wins > b.wins;
    return a.nick < b.nick;
  });
  if (rows.size() > n) rows.resize(n);
  return rows;
}

uint32_t ScoresDb::wins_of(const std::string& nick) const {
  auto it = wins_.find(nick);
  return it == wins_.end() ? 0 : it->second;
}

bool ScoresDb::save() const {
  // Атомарно: tmp + rename (как в auth.cpp).
  std::string tmp = path_ + ".tmp";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    for (const auto& [nick, w] : wins_) f << nick << ' ' << w << '\n';
    f.flush();
    if (!f) return false;
  }
  if (std::rename(tmp.c_str(), path_.c_str()) != 0) return false;
  return true;
}

} // namespace srv
