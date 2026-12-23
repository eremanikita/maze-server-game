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

if(WIN32)
  # MinGW + msvcrt: printf без %zu/позиционных аргументов; ANSI-stdio
  # включает полноценный printf (MSVC-сборке определение безвредно).
  add_compile_definitions(__USE_MINGW_ANSI_STDIO=1)
endif()

# Регистрация тестов должна идти ДО add_subdirectory,
# иначе add_test из подкаталогов не попадают в ctest.
enable_testing()

# Общая библиотека протокола/утилит (реализует Lead)
add_subdirectory(common)

# Компоненты, реализуемые командой
add_subdirectory(server)

option(MAZE_BUILD_CLIENT "Собирать графический клиент (нужен SFML)" ON)
if(MAZE_BUILD_CLIENT)
  # Поддерживаются обе мажорные версии: SFML 3 (macOS/Homebrew, сборка из
  # исходников) и SFML 2.5/2.6 (Ubuntu apt). Совместимость исходников —
  # через client/src/sfml_compat.h (ветвление по SFML_VERSION_MAJOR).
  # Конфиг SFML 3 требует имена компонентов с заглавной (Graphics),
  # конфиг SFML 2.5/2.6 — в нижнем регистре (graphics) и цели sfml-*.
  find_package(SFML 3 QUIET COMPONENTS Graphics Window System)
  if(NOT SFML_FOUND)
    find_package(SFML 2.5 QUIET COMPONENTS graphics window system)
  endif()
  if(SFML_FOUND)
    message(STATUS "SFML ${SFML_VERSION_STRING} найден — клиент будет собран")
    add_subdirectory(client)
  else()
    message(WARNING "SFML не найден: графический client/ пропущен (собираются server и bot)")
  endif()
endif()

add_subdirectory(bot)
