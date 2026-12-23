// Реализация достижений (см. achievements.h).
#include "achievements.h"

#include <cstdio>
#include <fstream>
#include <sstream>

namespace srv {

const std::vector<AchievementDef>& achievement_catalog() {
  // Инициализация при первом обращении (thread-safe в C++11+, у нас один поток).
  static const std::vector<AchievementDef> kCatalog = {
      {"first_run", "Первый шаг", "завершить первый раунд"},
      {"first_win", "Первая победа", "выиграть раунд"},
      {"speedrun", "Спринтер", "выиграть раунд быстрее 15 с"},
      {"hat_trick", "Хет-трик", "3 победы подряд в одной комнате"},
      {"marathon", "Марафонец", "суммарно 10 завершённых раундов"},
  };
  return kCatalog;
}

bool AchievementsDb::load(const std::string& path) {
  path_ = path;
  granted_.clear();
  std::ifstream f(path);
  if (!f) return true;  // нет файла — пусто
  std::string line;
  while (std::getline(f, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();  // CRLF-файл
    if (line.empty() || line[0] == '#') continue;
    auto sp = line.find(' ');
    if (sp == std::string::npos) continue;
    std::string nick = line.substr(0, sp);
    std::set<std::string> ids;
    // Список id через запятую без пробелов.
    std::string rest = line.substr(sp + 1);
    std::string id;
    std::istringstream is(rest);
    while (std::getline(is, id, ',')) {
      if (!id.empty()) ids.insert(id);
    }
    if (!nick.empty()) granted_[nick] = ids;
  }
  return true;
}

std::vector<AchievementDef> AchievementsDb::grant(const std::string& nick,
                                                  const std::set<std::string>& ids) {
  std::vector<AchievementDef> fresh;  // только новые — их отправим клиенту
  for (const auto& def : achievement_catalog()) {
    if (ids.count(def.id) == 0) continue;
    auto& have = granted_[nick];
    if (have.insert(def.id).second) fresh.push_back(def);
  }
  if (!fresh.empty()) save();  // сохранение при каждом изменении
  return fresh;
}

std::set<std::string> AchievementsDb::of(const std::string& nick) const {
  auto it = granted_.find(nick);
  return it == granted_.end() ? std::set<std::string>() : it->second;
}

bool AchievementsDb::save() const {
  // Атомарно: tmp + rename (как в auth.cpp/scores.cpp).
  std::string tmp = path_ + ".tmp";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    for (const auto& [nick, ids] : granted_) {
      f << nick;
      bool first = true;
      for (const auto& id : ids) {
        f << (first ? " " : ",") << id;
        first = false;
      }
      f << '\n';
    }
    f.flush();
    if (!f) return false;
  }
  if (std::rename(tmp.c_str(), path_.c_str()) != 0) return false;
  return true;
}

} // namespace srv
