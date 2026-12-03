# Общая библиотека: протокол, лабиринт, сокеты, sha256.
add_library(maze_common STATIC
  src/util.cpp
  src/sha256.cpp
  src/maze.cpp
  src/net.cpp
  src/protocol.cpp)

target_include_directories(maze_common PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

find_package(Threads REQUIRED)
target_link_libraries(maze_common PUBLIC Threads::Threads)

# Юнит-тесты общей библиотеки (реализует Lead).
add_executable(maze_common_tests tests/test_common.cpp)
target_link_libraries(maze_common_tests PRIVATE maze_common)
add_test(NAME common COMMAND maze_common_tests)
