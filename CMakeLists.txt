cmake_minimum_required(VERSION 3.16)
project(maze_race VERSION 1.0.0 LANGUAGES CXX)

# C++17 для всех целей проекта
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Debug)
endif()

add_compile_options(-Wall -Wextra)

# Регистрация тестов должна идти ДО add_subdirectory,
# иначе add_test из подкаталогов не попадают в ctest.
enable_testing()

# Общая библиотека протокола/утилит (реализует Lead)
add_subdirectory(common)

# Компоненты, реализуемые командой
add_subdirectory(server)

option(MAZE_BUILD_CLIENT "Собирать графический клиент (нужен SFML)" ON)
if(MAZE_BUILD_CLIENT)
  find_package(SFML 2.5 COMPONENTS graphics window system QUIET)
  if(SFML_FOUND)
    message(STATUS "SFML ${SFML_VERSION_STRING} найден — клиент будет собран")
    add_subdirectory(client)
  else()
    message(WARNING "SFML не найден: графический client/ пропущен (собираются server и bot)")
  endif()
endif()

add_subdirectory(bot)
