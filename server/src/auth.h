#pragma once
// REGISTER/LOGIN: файл users.db, строки "login salt_hex hash_hex".
// Пароли не хранятся: maze::hash_password(salt_hex, пароль) = sha256(salt||pass).
// Запись атомарная: tmp-файл + rename (см. auth.cpp).
#include <map>
#include <string>

namespace srv {

class AuthDb {
 public:
  // path — путь к users.db. Загрузка терпит отсутствие файла (первый запуск).
  // false — файл есть, но не читается.
  bool load(const std::string& path);

  bool has_login(const std::string& login) const;

  // Регистрация. 0 — ок; 1 — логин занят; 2 — ошибка ввода-вывода;
  // 3 — недопустимые длины логина/пароля (дублирует проверку протокола).
  int register_user(const std::string& login, const std::string& pass);

  // Проверка пары логин/пароль.
  bool check_login(const std::string& login, const std::string& pass) const;

 private:
  bool save() const;  // атомарная запись tmp+rename

  std::string path_;
  // login -> (salt_hex, hash_hex)
  std::map<std::string, std::pair<std::string, std::string>> users_;
};

} // namespace srv
