# Графический клиент Maze Race (SFML 2.5/2.6 и SFML 3): экраны, отрисовка
# примитивами. Транспорт — только базовые сокеты через maze::net (никаких
# sf::Network). SFML найден корневым CMakeLists (сначала 3, иначе 2.5+);
# импортированные цели SFML::Graphics/Window/System едины для обеих версий.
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

# Цели линковки: SFML 3 экспортирует SFML::Graphics и т.п., SFML 2.5 —
# простые имена sfml-graphics; выбираем существующие.
if(TARGET SFML::Graphics)
  set(MAZE_SFML_TARGETS SFML::Graphics SFML::Window SFML::System)
else()
  set(MAZE_SFML_TARGETS sfml-graphics sfml-window sfml-system)
endif()

target_link_libraries(maze_client PRIVATE
  maze_common
  ${MAZE_SFML_TARGETS}
  Threads::Threads)

# Шрифт DejaVuSans.ttf для HUD и ников (поддерживает кириллицу).
target_compile_definitions(maze_client PRIVATE
  MAZE_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")
