#pragma once
// Глобальный топ побед: файл top_scores.txt, строки "nick wins".
// Топ-10 по убыванию побед; атомарная запись tmp+rename. Ник может содержать
// пробелы, поэтому при разборе границей служит ПОСЛЕДНИЙ пробел в строке.
#include <map>
#include <string>
#include <vector>

#include "maze/protocol.h"  // TopScore

namespace srv {

class ScoresDb {
 public:
  // Загрузка; отсутствие файла — пустая таблица (не ошибка).
  bool load(const std::string& path);

  // +1 победа нику (новый ник создаётся с 1).
  void add_win(const std::string& nick);

  // Топ-n (по умолчанию 10) по убыванию побед, при равенстве — по алфавиту.
  std::vector<maze::TopScore> top(size_t n = 10) const;

  // Текущее число побед ника (0 — если ника нет).
  uint32_t wins_of(const std::string& nick) const;

 private:
  bool save() const;  // атомарная запись tmp+rename

  std::string path_;
  std::map<std::string, uint32_t> wins_;  // отсортировано по нику
};

} // namespace srv
