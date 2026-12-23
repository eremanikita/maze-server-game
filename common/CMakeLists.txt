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

# Windows: Winsock2 (WSAStartup/select/closesocket).
if(WIN32)
  target_link_libraries(maze_common PUBLIC ws2_32)
endif()

# Юнит-тесты общей библиотеки (реализует Lead).
add_executable(maze_common_tests tests/test_common.cpp)
target_link_libraries(maze_common_tests PRIVATE maze_common)
add_test(NAME common COMMAND maze_common_tests)
