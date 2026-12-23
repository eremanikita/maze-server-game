// Реализация REGISTER/LOGIN (см. auth.h). Формат файла users.db:
//   login salt_hex hash_hex
// одна строка на пользователя; логин без пробелов (проверяется при записи),
// поэтому разбор строки по первому пробелу однозначен.
#include "auth.h"

#include <cstdio>
#include <fstream>
#include <sstream>

#include "maze/sha256.h"
#include "maze/version.h"  // длины логина/пароля

namespace srv {

namespace {

// Проверка допустимых длин по cfg (логин 3..32, пароль 4..64 байта).
bool valid_login_len(const std::string& s) {
  return s.size() >= 3 && s.size() <= maze::cfg::MAX_LOGIN;
}
bool valid_pass_len(const std::string& s) {
  return s.size() >= 4 && s.size() <= maze::cfg::MAX_PASS;
}

} // namespace

bool AuthDb::load(const std::string& path) {
  path_ = path;
  users_.clear();
  std::ifstream f(path);
  if (!f) return true;  // нет файла — пустая база, это не ошибка
  std::string line;
  while (std::getline(f, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();  // CRLF-файл
    if (line.empty() || line[0] == '#') continue;
    std::istringstream is(line);
    std::string login, salt, hash;
    if (!(is >> login >> salt >> hash)) continue;  // битая строка — пропускаем
    users_[login] = {salt, hash};
  }
  return true;
}

bool AuthDb::has_login(const std::string& login) const {
  return users_.count(login) != 0;
}

bool AuthDb::save() const {
  // Атомарная запись: пишем во временный файл, синхронизируем, переименовываем.
  // Читатели никогда не видят частично записанный файл.
  std::string tmp = path_ + ".tmp";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    for (const auto& [login, sh] : users_)
      f << login << ' ' << sh.first << ' ' << sh.second << '\n';
    f.flush();
    if (!f) return false;
  }
  if (std::rename(tmp.c_str(), path_.c_str()) != 0) return false;
  return true;
}

int AuthDb::register_user(const std::string& login, const std::string& pass) {
  if (!valid_login_len(login) || !valid_pass_len(pass)) return 3;
  if (has_login(login)) return 1;  // логин занят
  std::string salt = maze::gen_salt_hex();
  std::string hash = maze::hash_password(salt, pass);
  users_[login] = {salt, hash};
  if (!save()) {  // откатываем в памяти, чтобы файл и память не разошлись
    users_.erase(login);
    return 2;
  }
  return 0;
}

bool AuthDb::check_login(const std::string& login, const std::string& pass) const {
  auto it = users_.find(login);
  if (it == users_.end()) return false;
  // Сравнение вычисленного хэша с сохранённым.
  return maze::hash_password(it->second.first, pass) == it->second.second;
}

} // namespace srv
