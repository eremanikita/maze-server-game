// Юнит-тесты слоя данных сервера (plain assert, без сети): регистрация/логин
// (salt+sha256, файл users.db), top-scores, ачивки.
// Запуск: ./build/server/maze_server_data_tests или ctest.
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

#include "achievements.h"
#include "auth.h"
#include "scores.h"
#include "maze/sha256.h"

namespace {

int g_checks = 0;  // счётчик проверок (для итоговой строки)

#define CHECK(cond)                                                     \
  do {                                                                  \
    ++g_checks;                                                         \
    if (!(cond)) {                                                      \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      std::exit(1);                                                     \
    }                                                                   \
  } while (0)

// Временный каталог под файлы теста. Без mkdtemp(3): в glibc он виден из
// <cstdlib>, а на macOS/clang — нет; уникальность даёт счётчик + метка
// времени (тесты одного процесса идут последовательно).
std::string temp_dir() {
  static int counter = 0;
  const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
  auto base = std::filesystem::temp_directory_path();
  std::string dir = (base / ("maze_server_tests_" + std::to_string(ticks) +
                             "_" + std::to_string(++counter))).string();
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  CHECK(!ec);
  return dir;
}

// ---------- 5. Регистрация/логин ----------

void test_auth() {
  std::string dir = temp_dir();
  std::string db = dir + "/users.db";
  // Детерминизм и различие хэшей.
  std::string salt = "0011aabbccddeeff";
  CHECK(maze::hash_password(salt, "pass1234") == maze::hash_password(salt, "pass1234"));
  CHECK(maze::hash_password(salt, "pass1234") != maze::hash_password(salt, "pass1235"));
  CHECK(maze::hash_password(salt, "pass1234") != maze::hash_password("ff", "pass1234"));

  srv::AuthDb auth;
  CHECK(auth.load(db));
  CHECK(!auth.has_login("alice"));
  CHECK(auth.register_user("alice", "pass1234") == 0);
  CHECK(auth.has_login("alice"));
  // Повторная регистрация — отказ («логин занят»).
  CHECK(auth.register_user("alice", "other-pass") == 1);
  // Неверный пароль.
  CHECK(!auth.check_login("alice", "wrong-pass"));
  CHECK(auth.check_login("alice", "pass1234"));
  // Перезагрузка из файла: соль и хэш сохранились, вход работает.
  srv::AuthDb auth2;
  CHECK(auth2.load(db));
  CHECK(auth2.has_login("alice"));
  CHECK(auth2.check_login("alice", "pass1234"));
  CHECK(!auth2.check_login("alice", "wrong-pass"));
  // Длины: логин 3..32, пароль 4..64 — вне диапазона не регистрируется.
  CHECK(auth2.register_user("ab", "pass1234") == 3);
  CHECK(auth2.register_user("alice", "pas") == 3);
  std::filesystem::remove_all(dir);
  std::puts("OK: регистрация/логин (salt+sha256, файл, повторная регистрация)");
}

// ---------- 6. Топ и ачивки ----------

void test_scores_achievements() {
  std::string dir = temp_dir();
  srv::ScoresDb sc;
  CHECK(sc.load(dir + "/top_scores.txt"));
  sc.add_win("bob");
  sc.add_win("carol");
  sc.add_win("bob");
  auto top = sc.top(10);
  CHECK(top.size() == 2);
  CHECK(top[0].nick == "bob" && top[0].wins == 2);   // по убыванию побед
  CHECK(top[1].nick == "carol" && top[1].wins == 1);
  CHECK(sc.wins_of("bob") == 2 && sc.wins_of("nobody") == 0);
  // Перезагрузка из файла.
  srv::ScoresDb sc2;
  CHECK(sc2.load(dir + "/top_scores.txt"));
  CHECK(sc2.wins_of("bob") == 2);
  srv::AchievementsDb ac;
  CHECK(ac.load(dir + "/achievements.txt"));
  auto fresh = ac.grant("bob", {"first_win", "first_win"});
  CHECK(fresh.size() == 1);  // повторная выдача — не «новая»
  CHECK(ac.grant("bob", {"first_win"}).empty());
  CHECK(ac.of("bob").count("first_win") == 1);
  // Перезагрузка: выдача сохранена.
  srv::AchievementsDb ac2;
  CHECK(ac2.load(dir + "/achievements.txt"));
  CHECK(ac2.grant("bob", {"first_win"}).empty());
  CHECK(ac2.grant("carol", {"marathon"}).size() == 1);
  std::filesystem::remove_all(dir);
  std::puts("OK: top-scores и ачивки (атомарная запись, идемпотентность)");
}

} // namespace

int main() {
  test_auth();
  test_scores_achievements();
  std::printf("OK: все тесты слоя данных пройдены (%d проверок)\n", g_checks);
  return 0;
}
