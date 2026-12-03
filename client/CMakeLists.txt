# Графический клиент Maze Race (SFML 2.5): экраны, отрисовка примитивами.
# Транспорт — только базовые сокеты через maze::net (никаких sf::Network).

# SFML ищется и в корневом CMakeLists (QUIET); здесь требуем обязательности.
find_package(SFML 2.5 COMPONENTS graphics window system REQUIRED)
find_package(Threads REQUIRED)

set(MAZE_CLIENT_SOURCES
  src/main.cpp
  src/app.cpp
  src/net_client.cpp
  src/game_view.cpp
  src/chat.cpp
  src/ui.cpp
  src/screens/connect_screen.cpp
  src/screens/game_screen.cpp
  src/screens/lobby_screen.cpp)

add_executable(maze_client ${MAZE_CLIENT_SOURCES})

target_link_libraries(maze_client PRIVATE
  maze_common
  sfml-graphics
  sfml-window
  sfml-system
  Threads::Threads)

# Шрифт DejaVuSans.ttf для HUD и ников (поддерживает кириллицу).
target_compile_definitions(maze_client PRIVATE
  MAZE_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")
