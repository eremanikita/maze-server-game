# Сборка сервера. Первый слой — чистая игровая логика (maze_gamecore),
# вынесенная из сетевого кода ради юнит-тестов (ctest, без сети).
#
# Включаем тесты этого каталога (в корне enable_testing() стоит после
# add_subdirectory — локальный вызов регистрирует тесты server/ независимо
# от порядка в корне).
enable_testing()

# Заголовки сервера лежат в src/.
set(SRV_INC ${CMAKE_CURRENT_SOURCE_DIR}/src)

# Чистая игровая логика без сокетов: позиции, коллизии, победа.
add_library(maze_gamecore STATIC src/game_core.cpp)
target_include_directories(maze_gamecore PUBLIC ${SRV_INC})
target_link_libraries(maze_gamecore PUBLIC maze_common)

# Юнит-тесты ядра (plain assert).
add_executable(maze_server_tests tests/test_game_core.cpp)
target_link_libraries(maze_server_tests PRIVATE maze_gamecore)
add_test(NAME server COMMAND maze_server_tests)
