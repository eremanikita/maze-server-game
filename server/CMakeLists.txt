# ЗАДАЧА server-dev: заменить заглушку полной сборкой сервера.
# Рекомендуемая структура:
#   add_library(maze_gamecore src/game_core.cpp)      # чистая игровая логика (без сокетов) + юнит-тесты
#   add_executable(maze_server src/main.cpp ...)
#   add_executable(maze_server_tests tests/test_game_core.cpp)
#   target_link_libraries(... maze_common pthread)
add_custom_target(server_placeholder
  COMMENT "ЗАГЛУШКА: server/ ждёт реализации (server-dev)")
