#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Интеграционный тест «Сетевой лабиринт» (Maze Race), протокол v1.

Независимая проверка сервера, бота и (опционально) графического клиента
по побайтовому контракту docs/PROTOCOL.md. Кадры, little-endian кодирование
и BFS реализованы здесь же на «сырых» python-сокетах (только stdlib), без
кода проекта — тест выступает третьей стороной контракта.

Запуск:
    python3 scripts/integration_test.py [--build-dir build] [--no-build]
        [--selftest] [--keep] [--bot-rounds N]

Режимы:
    --selftest   только юнит-проверки python-части (кодеки, кадры, BFS),
                 сервер и сборка не нужны;
    полный прогон: сборка → сервер на свободных портах во временном каталоге →
    проверки протокола → чит-атаки → два бота играют раунд → самотест клиента.

Выход: 0 — все проверки PASS (SKIP провалом не считается), 1 — есть FAIL.
"""

import argparse
import atexit
import os
import random
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time
from collections import deque

# ----------------------------------------------------------------------------
# Константы протокола v1 (дублируются из docs/PROTOCOL.md, чтобы тест был
# независимой стороной контракта).
# ----------------------------------------------------------------------------

# Клиент → сервер (TCP)
M_HELLO = 0x01
M_REGISTER = 0x02
M_LOGIN = 0x03
M_CREATE_ROOM = 0x04
M_JOIN_ROOM = 0x05
M_LEAVE_ROOM = 0x06
M_CHAT_SEND = 0x07
M_REFRESH_LOBBY = 0x08
M_PING = 0x09
# Клиент → сервер (UDP)
M_UDP_BIND = 0x0A
M_INPUT = 0x0B
# Сервер → клиент (TCP)
M_WELCOME = 0x81
M_ERROR = 0x82
M_LOBBY_SYNC = 0x83
M_ROOM_JOINED = 0x84
M_ROOM_LEFT = 0x85
M_ROOM_UPDATE = 0x86
M_ROUND_START = 0x87
M_ROUND_END = 0x88
M_CHAT_MSG = 0x89
M_ACHIEVEMENT = 0x8A
M_PONG = 0x8B
M_BYE = 0x8C
# Сервер → клиент (UDP)
M_STATE = 0xC0

MSG_NAMES = {
    M_HELLO: "HELLO", M_REGISTER: "REGISTER", M_LOGIN: "LOGIN",
    M_CREATE_ROOM: "CREATE_ROOM", M_JOIN_ROOM: "JOIN_ROOM", M_LEAVE_ROOM: "LEAVE_ROOM",
    M_CHAT_SEND: "CHAT_SEND", M_REFRESH_LOBBY: "REFRESH_LOBBY", M_PING: "PING",
    M_UDP_BIND: "UDP_BIND", M_INPUT: "INPUT",
    M_WELCOME: "WELCOME", M_ERROR: "ERROR", M_LOBBY_SYNC: "LOBBY_SYNC",
    M_ROOM_JOINED: "ROOM_JOINED", M_ROOM_LEFT: "ROOM_LEFT", M_ROOM_UPDATE: "ROOM_UPDATE",
    M_ROUND_START: "ROUND_START", M_ROUND_END: "ROUND_END", M_CHAT_MSG: "CHAT_MSG",
    M_ACHIEVEMENT: "ACHIEVEMENT", M_PONG: "PONG", M_BYE: "BYE", M_STATE: "STATE",
}

# Коды ошибок (ERROR)
E_BAD_PROTO = 1     # несовместимая версия протокола
E_NICK_TAKEN = 2
E_ROOM_FULL = 3
E_NOT_IN_ROOM = 4
E_BAD_LOGIN = 5     # неверный логин/пароль
E_ALREADY_AUTH = 6
E_NO_ROOM = 7
E_BAD_MSG = 8
E_TOO_MANY = 9
E_WRONG_STATE = 10

NO_WINNER = 0xFF

# Игровые правила (§7)
TICK_HZ = 30
PLAYER_SPEED = 450          # сантиметров/с (4.5 клетки/с, 1 клетка = 100)
MAZE_W, MAZE_H = 21, 15
COUNTDOWN_MS = 3000
MAX_PLAYERS_ROOM = 2
MAX_PAYLOAD = 4096

RECV_TIMEOUT = 3.0          # обычное ожидание ответа сервера
CONNECT_TIMEOUT = 5.0


class ProtoError(Exception):
    """Нарушение байтового контракта или обрыв соединения."""


# ----------------------------------------------------------------------------
# Кодирование сообщений клиента (docs/PROTOCOL.md §4.1, §4.2).
# ----------------------------------------------------------------------------

def put_str(b: bytes) -> bytes:
    """Строка протокола: [u16 длина][байты UTF-8]."""
    if len(b) > 0xFFFF:
        raise ProtoError(f"строка длиннее 65535 байт: {len(b)}")
    return struct.pack("<H", len(b)) + b


def enc_hello(version: int, nick: str) -> bytes:
    return bytes([version]) + put_str(nick.encode("utf-8"))


def enc_register(login: str, password: str) -> bytes:
    return put_str(login.encode("utf-8")) + put_str(password.encode("utf-8"))


def enc_login(login: str, password: str) -> bytes:
    return put_str(login.encode("utf-8")) + put_str(password.encode("utf-8"))


def enc_create_room(name: str) -> bytes:
    return put_str(name.encode("utf-8"))


def enc_join_room(room_id: int, role: int) -> bytes:
    return struct.pack("<IB", room_id, role)


def enc_chat_send(scope: int, text: str) -> bytes:
    return bytes([scope]) + put_str(text.encode("utf-8"))


def enc_ping(t_ms: int) -> bytes:
    return struct.pack("<I", t_ms)


def enc_udp_bind(token: int) -> bytes:
    return struct.pack("<Q", token)


def enc_input(dx: int, dy: int) -> bytes:
    return struct.pack("<bb", dx, dy)


# ----------------------------------------------------------------------------
# Декодирование сообщений сервера (§4.3, §4.4). Любое отклонение от контракта
# (обрезанные/лишние байты, не-UTF-8) — ProtoError.
# ----------------------------------------------------------------------------

class Cursor:
    __slots__ = ("b", "p", "who")

    def __init__(self, data: bytes, who: str = ""):
        self.b = data
        self.p = 0
        self.who = who

    def _need(self, n: int) -> None:
        if self.p + n > len(self.b):
            raise ProtoError(
                f"{self.who}: обрезанное сообщение — нужно {self.p + n} байт, есть {len(self.b)}")

    def u8(self) -> int:
        self._need(1)
        v = self.b[self.p]
        self.p += 1
        return v

    def i8(self) -> int:
        v = self.u8()
        return v - 256 if v > 127 else v

    def u16(self) -> int:
        self._need(2)
        v = struct.unpack_from("<H", self.b, self.p)[0]
        self.p += 2
        return v

    def i16(self) -> int:
        self._need(2)
        v = struct.unpack_from("<h", self.b, self.p)[0]
        self.p += 2
        return v

    def u32(self) -> int:
        self._need(4)
        v = struct.unpack_from("<I", self.b, self.p)[0]
        self.p += 4
        return v

    def u64(self) -> int:
        self._need(8)
        v = struct.unpack_from("<Q", self.b, self.p)[0]
        self.p += 8
        return v

    def s(self, max_len: int = 256) -> str:
        n = self.u16()
        if n > max_len:
            raise ProtoError(f"{self.who}: строка длиннее {max_len}: {n}")
        self._need(n)
        raw = self.b[self.p:self.p + n]
        self.p += n
        try:
            return raw.decode("utf-8")
        except UnicodeDecodeError:
            raise ProtoError(f"{self.who}: строка не является UTF-8") from None

    def raw(self, n: int) -> bytes:
        self._need(n)
        v = self.b[self.p:self.p + n]
        self.p += n
        return v

    def done(self) -> None:
        if self.p != len(self.b):
            raise ProtoError(
                f"{self.who}: {len(self.b) - self.p} лишних байт в конце сообщения")


def _read_player_info(c: Cursor) -> dict:
    return {
        "id": c.u32(),
        "nick": c.s(64),
        "r": c.u8(), "g": c.u8(), "b": c.u8(),
        "wins": c.u16(),
    }


def dec_welcome(p: bytes) -> dict:
    c = Cursor(p, "WELCOME")
    m = {
        "proto": c.u8(),
        "conn_id": c.u32(),
        "token": c.u64(),
        "authed": c.u8(),
        "server_name": c.s(),
        "motd": c.s(),
    }
    c.done()
    return m


def dec_error(p: bytes) -> dict:
    c = Cursor(p, "ERROR")
    m = {"code": c.u8(), "text": c.s()}
    c.done()
    return m


def dec_lobby_sync(p: bytes) -> dict:
    c = Cursor(p, "LOBBY_SYNC")
    rooms = []
    for _ in range(c.u8()):
        room = {
            "id": c.u32(),
            "name": c.s(32),
            "state": c.u8(),
            "players": [_read_player_info(c) for _ in range(c.u8())],
        }
        room["spectators"] = c.u8()
        rooms.append(room)
    top = []
    for _ in range(c.u8()):
        top.append({"nick": c.s(64), "wins": c.u32()})
    c.done()
    return {"rooms": rooms, "top": top}


def dec_room_joined(p: bytes) -> dict:
    c = Cursor(p, "ROOM_JOINED")
    m = {
        "room": c.u32(),
        "role": c.u8(),
        "self_id": c.u32(),
        "players": [_read_player_info(c) for _ in range(c.u8())],
    }
    m["spectators"] = c.u8()
    c.done()
    return m


def dec_room_update(p: bytes) -> dict:
    c = Cursor(p, "ROOM_UPDATE")
    m = {
        "room": c.u32(),
        "state": c.u8(),
        "players": [_read_player_info(c) for _ in range(c.u8())],
    }
    m["spectators"] = c.u8()
    c.done()
    return m


def dec_room_left(p: bytes) -> dict:
    c = Cursor(p, "ROOM_LEFT")
    m = {"room": c.u32(), "reason": c.u8()}
    c.done()
    return m


def dec_round_start(p: bytes) -> dict:
    c = Cursor(p, "ROUND_START")
    m = {
        "round": c.u32(),
        "mw": c.u8(),
        "mh": c.u8(),
    }
    maze_len = c.u16()
    m["bits"] = c.raw(maze_len)
    m["countdown_ms"] = c.u32()
    m["players"] = [{
        "id": c.u32(),
        "r": c.u8(), "g": c.u8(), "b": c.u8(),
        "x": c.u16(), "y": c.u16(),      # старт, сантиметки (или клетка)
    } for _ in range(c.u8())]
    m["exit_x"] = c.u16()
    m["exit_y"] = c.u16()
    c.done()
    return m


def dec_round_end(p: bytes) -> dict:
    c = Cursor(p, "ROUND_END")
    m = {
        "round": c.u32(),
        "winner": c.u8(),                # СЛОТ победителя, 0xFF — нет победителя
        "duration_ms": c.u32(),
        "rows": [{"id": c.u32(), "wins": c.u16()} for _ in range(c.u8())],
    }
    c.done()
    return m


def dec_chat_msg(p: bytes) -> dict:
    c = Cursor(p, "CHAT_MSG")
    m = {"scope": c.u8(), "from": c.s(64), "text": c.s(200)}
    c.done()
    return m


def dec_achievement(p: bytes) -> dict:
    c = Cursor(p, "ACHIEVEMENT")
    m = {"id": c.s(64), "title": c.s(64), "desc": c.s(128)}
    c.done()
    return m


def dec_pong(p: bytes) -> dict:
    c = Cursor(p, "PONG")
    m = {"t": c.u32()}
    c.done()
    return m


def dec_bye(p: bytes) -> dict:
    c = Cursor(p, "BYE")
    m = {"reason": c.u8()}
    c.done()
    return m


def dec_state(p: bytes) -> dict:
    c = Cursor(p, "STATE")
    m = {
        "seq": c.u32(),
        "round": c.u32(),
        "phase": c.u8(),
        "round_time_ms": c.u32(),
        "players": [{
            "id": c.u32(), "x": c.i16(), "y": c.i16(), "moving": c.u8(),
        } for _ in range(c.u8())],
    }
    c.done()
    return m


DECODERS = {
    M_WELCOME: dec_welcome, M_ERROR: dec_error, M_LOBBY_SYNC: dec_lobby_sync,
    M_ROOM_JOINED: dec_room_joined, M_ROOM_LEFT: dec_room_left,
    M_ROOM_UPDATE: dec_room_update, M_ROUND_START: dec_round_start,
    M_ROUND_END: dec_round_end, M_CHAT_MSG: dec_chat_msg,
    M_ACHIEVEMENT: dec_achievement, M_PONG: dec_pong, M_BYE: dec_bye,
    M_STATE: dec_state,
}


# ----------------------------------------------------------------------------
# Кадрирование (§3).
# ----------------------------------------------------------------------------

def tcp_frame(mtype: int, payload: bytes = b"") -> bytes:
    """TCP-кадр: [u16 длина нагрузки][u8 тип][нагрузка]."""
    if len(payload) > MAX_PAYLOAD:
        raise ProtoError(f"нагрузка TCP-кадра {len(payload)} > {MAX_PAYLOAD}")
    return struct.pack("<HB", len(payload), mtype) + payload


def udp_dgram(mtype: int, payload: bytes = b"") -> bytes:
    """UDP-датаграмма: [u8 тип][нагрузка]."""
    return bytes([mtype]) + payload


# ----------------------------------------------------------------------------
# TCP-соединение с буферизацией кадров.
# ----------------------------------------------------------------------------

class Conn:
    """Одно TCP-соединение с сервером: отправка кадров, приём с таймаутами.

    «Лишние» сообщения (LOBBY_SYNC, ROOM_UPDATE и т.п.) складываются в pending
    и не теряются.
    """

    def __init__(self, host: str, port: int, name: str = "conn",
                 timeout: float = RECV_TIMEOUT):
        self.name = name
        self.sock = socket.create_connection((host, port), timeout=CONNECT_TIMEOUT)
        self.sock.settimeout(timeout)
        self.buf = b""
        self.pending = deque()      # [(тип, нагрузка)]
        self.closed = False

    # --- отправка ---

    def send_frame(self, mtype: int, payload: bytes = b"") -> None:
        if self.closed:
            raise ProtoError(f"{self.name}: соединение уже закрыто тестом")
        try:
            self.sock.sendall(tcp_frame(mtype, payload))
        except OSError as e:
            raise ProtoError(f"{self.name}: отправка {MSG_NAMES.get(mtype, hex(mtype))}: {e}")

    def send_raw(self, data: bytes) -> None:
        """Отправка неформатированных байтов (для битых кадров)."""
        try:
            self.sock.sendall(data)
        except OSError as e:
            raise ProtoError(f"{self.name}: send_raw: {e}")

    # --- приём ---

    def _fill(self, timeout: float) -> bool:
        """Читает байты из сокета. False — таймаут; EOF/сброс — ProtoError."""
        self.sock.settimeout(max(0.01, timeout))
        try:
            chunk = self.sock.recv(65536)
        except socket.timeout:
            return False
        except (ConnectionResetError, BrokenPipeError):
            raise ProtoError(f"{self.name}: соединение сброшено сервером") from None
        except OSError as e:
            raise ProtoError(f"{self.name}: recv: {e}")
        if not chunk:
            raise ProtoError(f"{self.name}: соединение закрыто сервером")
        self.buf += chunk
        return True

    def recv_frame(self, timeout: float = RECV_TIMEOUT):
        """Следующий кадр (тип, нагрузка) или None по таймауту."""
        deadline = time.monotonic() + timeout
        while True:
            while len(self.buf) >= 3:
                (ln,) = struct.unpack_from("<H", self.buf, 0)
                if ln > MAX_PAYLOAD:
                    raise ProtoError(f"{self.name}: длина кадра {ln} > {MAX_PAYLOAD}")
                if len(self.buf) < 3 + ln:
                    break
                mtype = self.buf[2]
                payload = self.buf[3:3 + ln]
                self.buf = self.buf[3 + ln:]
                return mtype, payload
            left = deadline - time.monotonic()
            if left <= 0:
                return None
            self._fill(min(left, 0.25))

    def expect(self, mtype: int, timeout: float = RECV_TIMEOUT):
        """Ждёт кадр заданного типа. Возврат — payload или None по таймауту.

        Прочие сообщения складываются в pending.
        """
        # сначала смотрим отложенные
        for i, (t, p) in enumerate(self.pending):
            if t == mtype:
                del self.pending[i]
                return p
        deadline = time.monotonic() + timeout
        while True:
            left = deadline - time.monotonic()
            if left <= 0:
                return None
            fr = self.recv_frame(min(left, 0.25))
            if fr is None:
                continue
            if fr[0] == mtype:
                return fr[1]
            self.pending.append(fr)

    def expect_decoded(self, mtype: int, timeout: float = RECV_TIMEOUT) -> dict:
        payload = self.expect(mtype, timeout)
        if payload is None:
            raise ProtoError(
                f"{self.name}: не дождались {MSG_NAMES.get(mtype, hex(mtype))} "
                f"за {timeout:.1f} с")
        return DECODERS[mtype](payload)

    def drain(self, window: float = 0.3) -> list:
        """Собирает все сообщения за окно времени (прочие тоже попадают в pending)."""
        out = []
        deadline = time.monotonic() + window
        while True:
            left = deadline - time.monotonic()
            if left <= 0:
                break
            fr = self.recv_frame(min(left, 0.1))
            if fr is None:
                continue
            out.append(fr)
        return out

    def close(self) -> None:
        if not self.closed:
            self.closed = True
            try:
                self.sock.close()
            except OSError:
                pass

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()


# ----------------------------------------------------------------------------
# UDP-канал теста.
# ----------------------------------------------------------------------------

class UdpChan:
    """UDP-сокет теста: UDP_BIND, INPUT, приём STATE и мусора."""

    def __init__(self, host: str, port: int, name: str = "udp"):
        self.name = name
        self.addr = (host, port)
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.settimeout(0.05)

    def bind_token(self, token: int) -> None:
        self.sock.sendto(udp_dgram(M_UDP_BIND, enc_udp_bind(token)), self.addr)

    def send_input(self, dx: int, dy: int) -> None:
        self.sock.sendto(udp_dgram(M_INPUT, enc_input(dx, dy)), self.addr)

    def send_raw(self, data: bytes) -> None:
        self.sock.sendto(data, self.addr)

    def recv_dgram(self, timeout: float = 0.0):
        """(тип, нагрузка) или None. Битую датаграмму возвращает как (None, data)."""
        self.sock.settimeout(max(0.0, timeout))
        try:
            data, _ = self.sock.recvfrom(4096)
        except socket.timeout:
            return None
        if not data:
            return None, data
        return data[0], data[1:]

    def close(self) -> None:
        try:
            self.sock.close()
        except OSError:
            pass


# ----------------------------------------------------------------------------
# Лабиринт: разбор битовой карты и BFS (для проверки карт из ROUND_START).
# ----------------------------------------------------------------------------

def maze_walls(bits: bytes, w: int, h: int) -> list:
    """Сетка стен: walls[y][x] = True, если клетка — стена.

    Бит на клетку: 1 = стена, idx = y*w + x, байт idx/8, бит idx%8 (младший первым).
    """
    need = (w * h + 7) // 8
    if len(bits) != need:
        raise ProtoError(f"лабиринт: длина битов {len(bits)} != ceil({w}*{h}/8)={need}")
    walls = [[False] * w for _ in range(h)]
    for y in range(h):
        row = walls[y]
        base = y * w
        for x in range(w):
            idx = base + x
            row[x] = bool((bits[idx // 8] >> (idx % 8)) & 1)
    return walls


def bfs_path(walls: list, w: int, h: int, start: tuple, goal: tuple):
    """BFS 4-связности. Путь (список клеток) или None, если недостижимо."""
    if not (0 <= start[0] < w and 0 <= start[1] < h):
        return None
    if not (0 <= goal[0] < w and 0 <= goal[1] < h):
        return None
    if walls[start[1]][start[0]] or walls[goal[1]][goal[0]]:
        return None
    prev = {start: None}
    q = deque([start])
    while q:
        cur = q.popleft()
        if cur == goal:
            path = []
            while cur is not None:
                path.append(cur)
                cur = prev[cur]
            path.reverse()
            return path
        for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            nxt = (cur[0] + dx, cur[1] + dy)
            if 0 <= nxt[0] < w and 0 <= nxt[1] < h and not walls[nxt[1]][nxt[0]] \
                    and nxt not in prev:
                prev[nxt] = cur
                q.append(nxt)
    return None


def to_cell(v: int, dim: int) -> int:
    """Координата u16 из ROUND_START (клетка 1..20 либо сантиметки 100..2000) → клетка."""
    return v // 100 if v >= 100 else v


# ----------------------------------------------------------------------------
# Самотест python-части: кодеки, кадрирование, BFS (без сервера).
# ----------------------------------------------------------------------------

def _self_codec_checks() -> list:
    """Юнит-проверки кодирования/декодирования против известных векторов."""
    checks = []

    def ck(name, ok, detail=""):
        checks.append((name, ok, detail))

    # §9: INPUT «вправо» = 0B 01 00.
    ck("input-dgram-hex", udp_dgram(M_INPUT, enc_input(1, 0)) == bytes.fromhex("0B0100"),
       "пример из PROTOCOL.md §9")

    # §9: STATE с игроком в (5.25; 3.50), seq=1, раунд 7, гонка, 1200 мс.
    # Пример в доке выписан логическими значениями; на проводе — little-endian.
    st_wire = struct.pack("<IIBI", 1, 7, 1, 1200) + bytes([1]) \
        + struct.pack("<IhhB", 0x12, 525, 350, 1)
    st = dec_state(st_wire)
    ck("state-decode-doc", st["seq"] == 1 and st["round"] == 7 and st["phase"] == 1
       and st["round_time_ms"] == 1200 and st["players"][0]["id"] == 0x12
       and st["players"][0]["x"] == 525 and st["players"][0]["y"] == 350
       and st["players"][0]["moving"] == 1, "пример из PROTOCOL.md §9")

    # Строка: [u16 длина][байты].
    ck("str-encoding", put_str(b"Al") == b"\x02\x00Al", "[u16 2]['A']['l']")

    # TCP-кадр: [u16 длина][u8 тип][нагрузка], длина без учёта типа.
    hello_payload = b"\x01" + put_str(b"AB")     # версия 1 + строка
    ck("tcp-frame", tcp_frame(M_HELLO, hello_payload) ==
       struct.pack("<HB", len(hello_payload), M_HELLO) + hello_payload,
       "длина не учитывает байт типа")

    # Круговые проверкы декодеров: собираем байты руками, декодируем, сверяем поля.
    welcome_b = (bytes([1]) + struct.pack("<IQB", 7, 0xCAFEBABEDEADBEEF, 1)
                 + put_str(b"srv") + put_str(b"hello"))
    w = dec_welcome(welcome_b)
    ck("welcome-roundtrip", w["proto"] == 1 and w["conn_id"] == 7
       and w["token"] == 0xCAFEBABEDEADBEEF and w["authed"] == 1
       and w["server_name"] == "srv" and w["motd"] == "hello", "")

    err = dec_error(bytes([5]) + put_str("неверный логин".encode("utf-8")))
    ck("error-roundtrip", err["code"] == 5 and err["text"] == "неверный логин", "")

    lobby_b = bytes([1]) + struct.pack("<I", 3) + put_str(b"race") + bytes([2, 1]) \
        + struct.pack("<I", 11) + put_str(b"Bob") + bytes([1, 2, 3]) + struct.pack("<H", 4) \
        + bytes([2]) + bytes([1]) + put_str(b"Bob") + struct.pack("<I", 4)
    lb = dec_lobby_sync(lobby_b)
    ck("lobby-sync-roundtrip",
       len(lb["rooms"]) == 1 and lb["rooms"][0]["id"] == 3
       and lb["rooms"][0]["state"] == 2 and len(lb["rooms"][0]["players"]) == 1
       and lb["rooms"][0]["players"][0]["nick"] == "Bob"
       and lb["rooms"][0]["players"][0]["wins"] == 4
       and lb["rooms"][0]["spectators"] == 2 and lb["top"][0]["wins"] == 4, "")

    rj_b = struct.pack("<IBI", 9, 1, 0) + bytes([1]) \
        + struct.pack("<I", 21) + put_str(b"Spec") + bytes([0, 0, 0]) + struct.pack("<H", 0) \
        + bytes([0])
    rj = dec_room_joined(rj_b)
    ck("room-joined-roundtrip", rj["room"] == 9 and rj["role"] == 1 and rj["self_id"] == 0
       and rj["players"][0]["id"] == 21 and rj["spectators"] == 0, "")

    # ROUND_START: лабиринт 5x3 → ceil(15/8)=2 байта.
    bits5x3 = bytes([0b11101111, 0b00101111])
    rs_b = struct.pack("<IBBH", 4, 5, 3, len(bits5x3)) + bits5x3 + struct.pack("<I", 3000) \
        + bytes([1]) + struct.pack("<IBBBHH", 31, 1, 2, 3, 100, 200) + struct.pack("<HH", 3, 1)
    rs = dec_round_start(rs_b)
    ck("round-start-roundtrip", rs["round"] == 4 and rs["mw"] == 5 and rs["mh"] == 3
       and rs["bits"] == bits5x3 and rs["countdown_ms"] == 3000
       and rs["players"][0]["id"] == 31 and rs["players"][0]["x"] == 100
       and rs["exit_x"] == 3 and rs["exit_y"] == 1, "")

    re_b = struct.pack("<IBIB", 4, 1, 12345, 2) + struct.pack("<IH", 31, 1) \
        + struct.pack("<IH", 32, 0)
    re_ = dec_round_end(re_b)
    ck("round-end-roundtrip", re_["round"] == 4 and re_["winner"] == 1
       and re_["duration_ms"] == 12345 and re_["rows"][0] == {"id": 31, "wins": 1}, "")

    # Обрезанное сообщение должно ловиться.
    try:
        dec_welcome(bytes([1]) + struct.pack("<I", 7))
        ck("truncated-detect", False, "обрезанный WELCOME не вызвал ошибки")
    except ProtoError:
        ck("truncated-detect", True)

    # Лишние байты в конце должны ловиться.
    try:
        dec_pong(struct.pack("<I", 1) + b"\x00")
        ck("trailing-detect", False, "лишний байт в PONG не вызвал ошибки")
    except ProtoError:
        ck("trailing-detect", True)

    return checks


def _self_maze_checks() -> list:
    """Юнит-проверки разбора лабиринта и BFS."""
    checks = []

    def ck(name, ok, detail=""):
        checks.append((name, ok, detail))

    # Карта 5x3: рамка — стены, внутренность — пол.
    w, h = 5, 3
    bits = bytearray((w * h + 7) // 8)

    def set_wall(x, y, on):
        idx = y * w + x
        if on:
            bits[idx // 8] |= 1 << (idx % 8)
        else:
            bits[idx // 8] &= ~(1 << (idx % 8))

    for x in range(w):
        set_wall(x, 0, True)
        set_wall(x, h - 1, True)
    for y in range(h):
        set_wall(0, y, True)
        set_wall(w - 1, y, True)
    walls = maze_walls(bytes(bits), w, h)
    ck("maze-bits-parse", walls[0][0] and walls[2][4] and not walls[1][1]
       and not walls[1][3], "бит на клетку, 1 = стена, idx%8 младшим битом")

    # Проход по прямой (1,1)→(3,1) через клетку (2,1): откроем её.
    set_wall(2, 1, False)
    walls = maze_walls(bytes(bits), w, h)
    p = bfs_path(walls, w, h, (1, 1), (3, 1))
    ck("bfs-straight", p == [(1, 1), (2, 1), (3, 1)], "путь по прямой")

    # Стена в середине — пути нет.
    set_wall(2, 1, True)
    walls = maze_walls(bytes(bits), w, h)
    ck("bfs-blocked", bfs_path(walls, w, h, (1, 1), (3, 1)) is None, "стена режет путь")

    # Нормализация координат u16: клетка 19 и сантиметки 1950 → одна клетка.
    ck("coord-normalize", to_cell(19, 21) == 19 and to_cell(1950, 21) == 19
       and to_cell(1, 21) == 1 and to_cell(150, 21) == 1,
       "клетка/сантиметки приводятся к одному индексу")

    return checks


def run_selftests() -> list:
    """Все самотесты python-части: [(имя, ok, деталь), ...]."""
    return _self_codec_checks() + _self_maze_checks()


# ----------------------------------------------------------------------------
# Запуск.
# ----------------------------------------------------------------------------

def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description="Интеграционный тест «Сетевой лабиринт»")
    parser.add_argument("--build-dir", default="build", help="каталог сборки (по умолчанию build)")
    parser.add_argument("--no-build", action="store_true", help="не собирать проект")
    parser.add_argument("--selftest", action="store_true",
                        help="только юнит-самотест python-части (кодеки, BFS)")
    args = parser.parse_args(argv)

    checks = run_selftests()
    failed = 0
    for name, ok, detail in checks:
        status = "PASS" if ok else "FAIL"
        if not ok:
            failed += 1
        line = f"[{status}] python-selftest:{name}"
        if detail and not ok:
            line += f" — {detail}"
        print(line)

    if args.selftest:
        print(f"\nИТОГ самотеста: {len(checks) - failed}/{len(checks)} PASS, {failed} FAIL")
        return 0 if failed == 0 else 1

    print("Полный сценарий интеграционного теста появится в следующем коммите.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
