#!/usr/bin/env bash
# Демо «Сетевой лабиринт» (Maze Race) для защиты проекта.
#
# Что происходит:
#   1) сборка проекта (сервер + бот);
#   2) запуск maze_server в фоне (лог — в файл);
#   3) два бота с разными никами играют раунды: BFS-навигация, обход
#      блокирующего соперника, структурированный лог;
#   4) итоги гонки, логи и подсказка, как подключиться графическим клиентом.
#
# Использование: scripts/demo.sh [раундов]
#   ПЕРЕМЕННЫЕ: BUILD_DIR (по умолчанию ./build), PORT (по умолчанию —
#   свободный порт выбирается автоматически).

set -euo pipefail

ROUNDS="${1:-2}"
REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$REPO_ROOT/build}"
SERVER_BIN="$BUILD_DIR/server/maze_server"
BOT_BIN="$BUILD_DIR/bot/maze_bot"
CLIENT_BIN="$BUILD_DIR/client/maze_client"

DATA_DIR="$(mktemp -d /tmp/maze-demo-XXXXXX)"
SERVER_LOG="$DATA_DIR/server.log"
BOT_A_LOG="$DATA_DIR/bot-A.log"
BOT_B_LOG="$DATA_DIR/bot-B.log"
SERVER_PID=""
BOT_A_PID=""
BOT_B_PID=""

hr()  { printf '%s\n' "----------------------------------------------------------------"; }
say() { printf '\n\033[1m%s\033[0m\n' "$*"; hr; }

cleanup() {
    for pid in "$BOT_A_PID" "$BOT_B_PID" "$SERVER_PID"; do
        [ -n "$pid" ] && kill "$pid" 2>/dev/null || true
    done
    wait 2>/dev/null || true
}
trap cleanup EXIT INT TERM

# ---------------------------------------------------------------- сборка ----
say "[1/4] Сборка проекта ($BUILD_DIR)"
cmake -S "$REPO_ROOT" -B "$BUILD_DIR" > /dev/null
cmake --build "$BUILD_DIR" -j
echo "OK: maze_server и maze_bot собраны"

# ------------------------------------------------------------- свободный порт
PORT="${PORT:-$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')}"

# --------------------------------------------------------------- сервер -----
say "[2/4] Запуск сервера: порт $PORT, данные $DATA_DIR"
"$SERVER_BIN" --port "$PORT" --udp-port "$PORT" --data-dir "$DATA_DIR" > "$SERVER_LOG" 2>&1 &
SERVER_PID=$!

# ждём готовности TCP-порта (до 10 с)
ready=0
for _ in $(seq 1 50); do
    if (exec 3<>"/dev/tcp/127.0.0.1/$PORT") 2>/dev/null; then
        exec 3>&- || true
        ready=1
        break
    fi
    sleep 0.2
done
if [ "$ready" != 1 ]; then
    echo "ОШИБКА: сервер не поднялся на порту $PORT; последние строки лога:"
    tail -n 15 "$SERVER_LOG"
    exit 1
fi
echo "OK: сервер принимает соединения (лог: $SERVER_LOG)"

# ----------------------------------------------------------------- боты ----
say "[3/4] Два бота играют $ROUNDS раунд(а/ов)"
echo "  бот A: $BOT_BIN --nick DemoBotA --action create"
echo "  бот B: $BOT_BIN --nick DemoBotB --action join   (комната подбирается по LOBBY_SYNC)"
hr

"$BOT_BIN" --host 127.0.0.1 --port "$PORT" --udp-port "$PORT" \
    --nick DemoBotA --action create --rounds "$ROUNDS" --timeout-sec 90 \
    > "$BOT_A_LOG" 2>&1 &
BOT_A_PID=$!
sleep 1

"$BOT_BIN" --host 127.0.0.1 --port "$PORT" --udp-port "$PORT" \
    --nick DemoBotB --action join --rounds "$ROUNDS" --timeout-sec 90 \
    > "$BOT_B_LOG" 2>&1 &
BOT_B_PID=$!

# Живой вывод событий ботов (STATE-строки раз в секунду не показываем,
# только события — полный лог лежит в файле).
seen_a=0
seen_b=0
while kill -0 "$BOT_A_PID" 2>/dev/null || kill -0 "$BOT_B_PID" 2>/dev/null; do
    sleep 2
    if [ -f "$BOT_A_LOG" ]; then
        new=$(tail -n +$((seen_a + 1)) "$BOT_A_LOG" | grep -E '^(EVENT|RESULT|ACHIEVEMENT|BYE)' || true)
        [ -n "$new" ] && printf '%s\n' "$new" | sed 's/^/  [A] /'
        seen_a=$(wc -l < "$BOT_A_LOG")
    fi
    if [ -f "$BOT_B_LOG" ]; then
        new=$(tail -n +$((seen_b + 1)) "$BOT_B_LOG" | grep -E '^(EVENT|RESULT|ACHIEVEMENT|BYE)' || true)
        [ -n "$new" ] && printf '%s\n' "$new" | sed 's/^/  [B] /'
        seen_b=$(wc -l < "$BOT_B_LOG")
    fi
done
wait "$BOT_A_PID" || true
wait "$BOT_B_PID" || true

# ---------------------------------------------------------------- итоги ----
say "[4/4] Итоги гонки"
echo "Результаты бота A (полный лог: $BOT_A_LOG):"
grep -E '^(EVENT|RESULT|ACHIEVEMENT|BYE)' "$BOT_A_LOG" | sed 's/^/    /' || true
echo
echo "Результаты бота B (полный лог: $BOT_B_LOG):"
grep -E '^(EVENT|RESULT|ACHIEVEMENT|BYE)' "$BOT_B_LOG" | sed 's/^/    /' || true
echo
echo "Журнал сервера (последние строки, лог: $SERVER_LOG):"
tail -n 8 "$SERVER_LOG" | sed 's/^/    /'

# ------------------------------------------------------ графический клиент --
say "Подключитесь графическим клиентом — сервер всё ещё работает"
if [ -x "$CLIENT_BIN" ]; then
    echo "  $CLIENT_BIN --host 127.0.0.1 --port $PORT"
else
    echo "  клиент не собран (нет SFML?): соберите с установленным SFML 2.5 и запустите"
    echo "  $BUILD_DIR/client/maze_client --host 127.0.0.1 --port $PORT"
fi
echo
echo "  Посмотреть счёт и комнаты можно также ботом-зрителем:"
echo "  $BOT_BIN --host 127.0.0.1 --port $PORT --nick Guest --action join --spectator"

if [ -t 0 ]; then
    echo
    read -r -p "Нажмите Enter, чтобы остановить сервер и завершить демо... " _
else
    echo "(запуск не интерактивный — сервер будет остановлен сразу)"
    sleep 2
fi

say "Демо завершено. Данные и логи: $DATA_DIR"
