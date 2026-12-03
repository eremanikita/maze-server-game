# Бот-игрок maze_bot: headless-клиент с BFS-навигацией (только базовые сокеты).
add_executable(maze_bot
  src/main.cpp
  src/cli.cpp
  src/bot.cpp)

target_include_directories(maze_bot PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

find_package(Threads REQUIRED)
target_link_libraries(maze_bot PRIVATE maze_common Threads::Threads)

# Дешёвый тест сборки: запуск справки без сети.
add_test(NAME bot_help COMMAND maze_bot --help)
