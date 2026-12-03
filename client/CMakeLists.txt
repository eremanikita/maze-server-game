# ЗАДАЧА client-dev: заменить заглушку полной сборкой SFML-клиента.
#   add_executable(maze_client src/main.cpp ...)
#   target_link_libraries(maze_client PRIVATE maze_common sfml-graphics sfml-window sfml-system pthread)
#   Установить шрифт:assets/DejaVuSans.ttf уже лежит в репозитории.
add_custom_target(client_placeholder
  COMMENT "ЗАГЛУШКА: client/ ждёт реализации (client-dev)")
