# Включаем тесты этого каталога (в корне enable_testing() стоит после
# add_subdirectory — см. примечание lead'у; локальный вызов регистрирует
# тесты server/ независимо от порядка в корне).
enable_testing()

# Сборка сервера послойно (каждый слой — статическая библиотека):
#   maze_gamecore   — чистая игровая логика без сокетов (юнит-тесты);
#   maze_serverdata — персистентность: users.db / top_scores / ачивки;
#   maze_room       — соединения и комнаты (состояния раунда, рассылки);
#   maze_server     — исполняемый файл (event loop на poll);
#   тесты           — maze_server_tests + maze_server_data_tests (ctest, без сети).

# Заголовки сервера лежат в src/ — публичны для всех целей ниже.
set(SRV_INC ${CMAKE_CURRENT_SOURCE_DIR}/src)

# Чистая игровая логика без сокетов — ради юнит-тестов.
add_library(maze_gamecore STATIC src/game_core.cpp)
target_include_directories(maze_gamecore PUBLIC ${SRV_INC})
target_link_libraries(maze_gamecore PUBLIC maze_common)

# Персистентность: users.db / top_scores.txt / achievements.txt.
add_library(maze_serverdata STATIC src/auth.cpp src/scores.cpp src/achievements.cpp)
target_include_directories(maze_serverdata PUBLIC ${SRV_INC})
target_link_libraries(maze_serverdata PUBLIC maze_common)

# Соединения и комнаты: состояния раунда, рассылки TCP/UDP.
add_library(maze_room STATIC src/connection.cpp src/room.cpp)
target_include_directories(maze_room PUBLIC ${SRV_INC})
target_link_libraries(maze_room PUBLIC maze_gamecore maze_common)

# Сам сервер: event loop, роутинг, тик 30 Гц.
add_executable(maze_server src/main.cpp src/game_server.cpp)
target_include_directories(maze_server PRIVATE ${SRV_INC})
target_link_libraries(maze_server PRIVATE maze_room maze_gamecore maze_serverdata)

# Юнит-тесты (plain assert, сети не требуют).
add_executable(maze_server_tests tests/test_game_core.cpp)
target_link_libraries(maze_server_tests PRIVATE maze_gamecore)
add_test(NAME server COMMAND maze_server_tests)

add_executable(maze_server_data_tests tests/test_data.cpp)
target_link_libraries(maze_server_data_tests PRIVATE maze_serverdata)
add_test(NAME server_data COMMAND maze_server_data_tests)

# Юнит-тесты логики соединения (rate limit INPUT).
add_executable(maze_room_tests tests/test_connection.cpp)
target_link_libraries(maze_room_tests PRIVATE maze_room)
add_test(NAME server_room COMMAND maze_room_tests)
