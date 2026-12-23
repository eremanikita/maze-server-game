# Сетевой лабиринт (Maze Race)

Семестровый проект по курсу «Разработка распределенных приложений»:
сетевая аркадная гонка по лабиринту в архитектуре **«авторитарный сервер +
множество клиентов»**.

Игроки стартуют в одном углу лабиринта и наперегонки бегут к выходу в
противоположном углу. Игроки видят друг друга и могут **блокировать узкие
проходы** телом. Вся игровая логика — на сервере: клиенты отправляют только
направление ввода и отрисовывают присланное состояние мира.

![Архитектура](docs/img/architecture.svg)

Игровой экран (стены — прямоугольники, игроки — круги, выход — пульсирующий
прямоугольник, справа — HUD со счётом и чатом):

![Игровой экран](docs/img/client_game.png)

Сетевая игра против бота (STATE по UDP, сглаживание позиций):

![Сетевая игра](docs/img/client_net_game.png)

## Соответствие требованиям

| Требование | Как реализовано |
|---|---|
| Выделенный авторитарный сервер | `maze_server`: вся логика, коллизии, счёт — на сервере |
| Реальное время, без пауз | тик симуляции 30 Гц, непрерывные раунды |
| Простейший 2D-рендеринг примитивами | SFML: стены — прямоугольники, игроки — круги, выход — прямоугольник |
| Минимальная физика | движение X/Y с постоянной скоростью, круг–клетка и круг–круг |
| «Глупые» клиенты | клиент шлёт только INPUT (направление), позиции приходят в STATE |
| Серверная валидация карты | перемещения сверяются со статичной матрицей стен; клиент в принципе не может сообщить серверу свою позицию |
| Протокол описан и реализован | [docs/PROTOCOL.md](docs/PROTOCOL.md) — побайтовая спецификация; [docs/REPORT.md](docs/REPORT.md) — отчёт к защите |
| Документация | README, PROTOCOL, [ARCHITECTURE](docs/ARCHITECTURE.md), [REPORT](docs/REPORT.md) |
| Несколько игр одновременно | лобби с комнатами, до 32 комнат |
| Top-scores | счёт побед по никам, персистентный файл, видно в лобби |
| **Бонус:** чат | общий чат лобби и чат комнаты |
| **Бонус:** зрительский режим | вход в комнату зрителем, получает все события и STATE |
| **Бонус:** достижения | 5 ачивок, хранение между запусками |
| **Бонус:** авторизация | логин/пароль, соль + SHA-256, без открытых паролей |
| **Бонус:** TCP и UDP параллельно | TCP — надёжный канал управления, UDP — реальное время (STATE 30 Гц, INPUT) |

## Технологии

- **C++17**, CMake ≥ 3.16
- **SFML 2.5/2.6 или SFML 3.x** (graphics/window/system) — только рендер и окно;
  различия версий спрятаны в `client/src/sfml_compat.h` (Ubuntu apt даёт 2.5/2.6,
  macOS Homebrew — 3.x; поддерживаются обе)
- **Только базовые сокеты** — POSIX (socket/bind/listen/accept/recv/send/poll)
  на Linux/macOS и Winsock2 (WSAStartup/select) на Windows; сетевые обёртки
  (`sf::TcpSocket`, asio и т.п.) не используются

## Сборка

Зависимости:

| Платформа | Команда установки |
|---|---|
| Ubuntu/Debian | `sudo apt install build-essential cmake libsfml-dev` |
| macOS (Homebrew) | `brew install cmake sfml` |
| Arch | `sudo pacman -S cmake sfml` |
| Fedora | `sudo dnf install cmake make gcc-c++ sfml-devel` |

Для сервера и бота графические библиотеки не нужны: достаточно компилятора
C++17 и CMake ≥ 3.16 (`xvfb` — только для headless-самотеста клиента).

```bash
cmake -S . -B build
cmake --build build -j
ctest --test-dir build --output-on-failure   # юнит-тесты
```

Если команда `cmake` не найдена — см. таблицу выше, пакет так и называется
`cmake`. Каталог сборки: `build/`. Если SFML не найден, сервер и бот
собираются без клиента (`-DMAZE_BUILD_CLIENT=OFF`).

## Сборка на Windows (Windows 10+)

Кодовая база переносима: различия сокетов спрятаны в `maze::net`
(`net.h`/`net.cpp` — Winsock2 + select вместо poll, ленивый WSAStartup),
клиент работает и с SFML 2.6, и с SFML 3. Весь проект (включая клиент)
проверен кросс-компиляцией под MinGW-w64 — 0 ошибок и предупреждений.

**Способ 1 — MSYS2/MinGW (рекомендуется):**

```bash
pacman -S mingw-w64-x86_64-gcc mingw-w64-x86_64-cmake mingw-w64-x86_64-sfml
cd maze-race
cmake -B build -G "MinGW Makefiles"
cmake --build build -j
ctest --test-dir build          # юнит-тесты
```

**Способ 2 — Visual Studio + vcpkg:**

```powershell
vcpkg install sfml:x64-windows
cmake -B build -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release
```

**Способ 3 — официальные сборки SFML:** распакуйте пакет с сайта SFML
(`vc2022` для MSVC или `gcc ... mingw` для MinGW) и укажите путь:
`cmake -B build -DCMAKE_PREFIX_PATH=<путь-к-распакованному-SFML>`.

Запуск тот же: `build\server\maze_server.exe`,
`build\client\maze_client.exe --host 127.0.0.1 --nick Игрок`,
`build\bot\maze_bot.exe` (бинари в подкаталогах `build/`).

## Запуск

```bash
# Сервер (порты TCP/UDP по умолчанию 1337, данные — в ./data)
./build/server/maze_server --port 1337 --udp-port 1337 --name "MazeRace #1"

# Графический клиент (введите адрес или запустите с параметрами)
./build/client/maze_client --host 127.0.0.1 --port 1337 --nick Игрок

# Бот (headless-соперник; второй бот подключается к его комнате)
./build/bot/maze_bot --host 127.0.0.1 --nick Бот1 --action create
./build/bot/maze_bot --host 127.0.0.1 --nick Бот2 --action join

# Демо «два бота гоняются» (для защиты)
./scripts/demo.sh

# Интеграционные тесты (протокол, чит-защита, полный матч)
python3 scripts/integration_test.py
```

## Управление в клиенте

| Клавиша | Действие |
|---|---|
| WASD / стрелки | движение |
| Enter | войти в выбранную комнату (в лобби) |
| T | написать в чат (лобби или комната — по контексту) |
| C | создать комнату (в лобби) |
| J / S | войти игроком / зрителем (явный выбор роли) |
| ↑ ↓ | выбор комнаты в списке |
| F2 | обновить лобби |
| Esc | покинуть комнату / выход |

## Структура проекта

```
maze-race/
├── common/    # общая библиотека: протокол, лабиринт, сокеты, SHA-256
├── server/    # авторитарный сервер: комнаты, раунды, авторизация, счёт
├── client/    # графический SFML-клиент
├── bot/       # headless-бот (BFS-навигация) — соперник и тестовый игрок
├── scripts/   # интеграционные тесты и демо
└── docs/      # PROTOCOL.md, ARCHITECTURE.md
```

Подробнее: [docs/PROTOCOL.md](docs/PROTOCOL.md),
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Публикация в GitVerse

Репозиторий — обычный git; для сдачи добавьте удалённый репозиторий GitVerse:

```bash
git remote add origin <url-вашего-репозитория-gitverse>
git push -u origin main
```
