#pragma once
// Достижения (PROTOCOL.md §8). Файл achievements.txt: строки "nick id,id,...".
// Выдаются по нику один раз; при выдаче — атомарное сохранение.
// Сервер шлёт ACHIEVEMENT только за новые (не выданные ранее) ачивки.
#include <map>
#include <set>
#include <string>
#include <vector>

namespace srv {

// Описание достижения (id и тексты — из PROTOCOL.md §8).
struct AchievementDef {
  const char* id;
  const char* title;
  const char* desc;
};

// Каталог достижений (порядок — как в PROTOCOL.md).
const std::vector<AchievementDef>& achievement_catalog();

class AchievementsDb {
 public:
  // Загрузка; отсутствие файла — пусто (не ошибка).
  bool load(const std::string& path);

  // Выдать нику перечисленные id. Возвращает подмножество действительно
  // НОВЫХ ачивок (их надо отправить клиенту); пустое — ничего нового.
  std::vector<AchievementDef> grant(const std::string& nick,
                                    const std::set<std::string>& ids);

  // Уже выданные ачивки ника (для тестов).
  std::set<std::string> of(const std::string& nick) const;

 private:
  bool save() const;  // атомарная запись tmp+rename

  std::string path_;
  std::map<std::string, std::set<std::string>> granted_;
};

} // namespace srv
