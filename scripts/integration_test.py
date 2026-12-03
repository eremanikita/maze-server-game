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
import re
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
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
        try:
            self.sock = socket.create_connection((host, port), timeout=CONNECT_TIMEOUT)
        except OSError as e:
            # сервер умер/недоступен — превращаем в ProtoError ради чистого FAIL
            raise ProtoError(f"{name}: подключение к {host}:{port}: {e}") from e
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
# Сводка проверок.
# ----------------------------------------------------------------------------

class Checker:
    def __init__(self):
        self.rows = []

    def check(self, name: str, ok: bool, detail: str = "") -> bool:
        status = "PASS" if ok else "FAIL"
        self.rows.append((name, status, detail))
        line = f"[{status}] {name}"
        if detail:
            line += f" — {detail}"
        print(line, flush=True)
        return ok

    def skip(self, name: str, detail: str = "") -> None:
        self.rows.append((name, "SKIP", detail))
        line = f"[SKIP] {name}"
        if detail:
            line += f" — {detail}"
        print(line, flush=True)

    def failed(self) -> int:
        return sum(1 for _, s, _ in self.rows if s == "FAIL")

    def summary(self) -> int:
        total = len(self.rows)
        passed = sum(1 for _, s, _ in self.rows if s == "PASS")
        skipped = sum(1 for _, s, _ in self.rows if s == "SKIP")
        print(f"\nИТОГ: {passed}/{total} PASS, {self.failed()} FAIL, {skipped} SKIP",
              flush=True)
        for name, s, d in self.rows:
            if s == "FAIL":
                print(f"  ПРОВАЛ: {name}" + (f" — {d}" if d else ""), flush=True)
        return 0 if self.failed() == 0 else 1


# ----------------------------------------------------------------------------
# Управление процессами: сервер, боты, клиент. Всё убивается в finally/atexit.
# ----------------------------------------------------------------------------

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = "127.0.0.1"

PROCS = []          # subprocess.Popen
OPEN_SOCKETS = []   # Conn/UdpChan


def kill_all() -> None:
    for p in PROCS:
        if p.poll() is None:
            try:
                p.terminate()
            except OSError:
                pass
    for p in PROCS:
        try:
            p.wait(timeout=2)
        except (subprocess.TimeoutExpired, OSError):
            try:
                p.kill()
            except OSError:
                pass
    for s in OPEN_SOCKETS:
        s.close()
    PROCS.clear()
    OPEN_SOCKETS.clear()


atexit.register(kill_all)


def find_binary(build_dir: str, sub: str, name: str):
    base = build_dir if os.path.isabs(build_dir) else os.path.join(os.getcwd(), build_dir)
    for cand in (os.path.join(base, sub, name), os.path.join(base, name)):
        if os.path.isfile(cand) and os.access(cand, os.X_OK):
            return cand
    return None


def free_port() -> int:
    s = socket.socket()
    s.bind((HOST, 0))
    port = s.getsockname()[1]
    s.close()
    return port


class ServerProc:
    """maze_server на свободном порту с временным --data-dir."""

    def __init__(self, binary: str, data_dir: str, port: int, log_path: str):
        self.port = port
        self.log_path = log_path
        self.log_fh = open(log_path, "wb")
        self.proc = subprocess.Popen(
            [binary, "--port", str(port), "--udp-port", str(port), "--data-dir", data_dir],
            stdout=self.log_fh, stderr=subprocess.STDOUT, cwd=REPO_ROOT)
        PROCS.append(self.proc)

    def wait_tcp(self, timeout: float = 10.0) -> bool:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if self.proc.poll() is not None:
                return False
            try:
                probe = socket.create_connection((HOST, self.port), timeout=0.5)
                probe.close()
                return True
            except OSError:
                time.sleep(0.2)
        return False

    def log_tail(self, n: int = 15) -> str:
        try:
            self.log_fh.flush()
            with open(self.log_path, "rb") as f:
                lines = f.read().decode("utf-8", "replace").splitlines()
            return "\n".join(lines[-n:])
        except OSError:
            return "(лог недоступен)"

    def stop(self) -> None:
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                try:
                    self.proc.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    pass
        try:
            self.log_fh.close()
        except OSError:
            pass


class BotProc:
    """Запущенный maze_bot: stdout построчно в фоне, поиск строк по префиксу."""

    def __init__(self, binary: str, port: int, nick: str, action: str,
                 room_id=None, rounds: int = 1, timeout_sec: int = 50,
                 spectator: bool = False):
        args = [binary, "--host", HOST, "--port", str(port), "--udp-port", str(port),
                "--nick", nick, "--action", action,
                "--rounds", str(rounds), "--timeout-sec", str(timeout_sec)]
        if room_id is not None:
            args += ["--room-id", str(room_id)]
        if spectator:
            args += ["--spectator"]
        self.proc = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                     text=True, bufsize=1, cwd=REPO_ROOT)
        PROCS.append(self.proc)
        self.out_lines = []
        self.err_lines = []
        threading.Thread(target=self._reader, args=(self.proc.stdout, self.out_lines),
                         daemon=True).start()
        threading.Thread(target=self._reader, args=(self.proc.stderr, self.err_lines),
                         daemon=True).start()

    @staticmethod
    def _reader(stream, sink: list) -> None:
        try:
            for line in stream:
                sink.append(line.rstrip("\n"))
        except OSError:
            pass

    def wait_line(self, prefix: str, timeout: float):
        """Первая строка stdout с заданным префиксом (или None по таймауту)."""
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            for line in self.out_lines:
                if line.startswith(prefix):
                    return line
            if self.proc.poll() is not None and not self._stdout_pending():
                return None
            time.sleep(0.05)
        return None

    def _stdout_pending(self) -> bool:
        return False   # читающие потоки дочитывают быстрее, чем процесс завершается

    def wait(self, timeout: float):
        """Код возврата бота (None — таймаут, процесс убит)."""
        try:
            return self.proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait(timeout=5)
            return None


class StateCollector:
    """Фоновый сбор STATE из UDP-канала с метками времени."""

    def __init__(self, chan: UdpChan):
        self.chan = chan
        self.samples = []       # [(t, dict STATE)]
        self.errors = []
        self.stop = False
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self) -> None:
        while not self.stop:
            fr = self.chan.recv_dgram(0.05)
            if fr is None:
                continue
            if fr[0] == M_STATE:
                try:
                    self.samples.append((time.monotonic(), dec_state(fr[1])))
                except ProtoError as e:
                    self.errors.append(str(e))
            # прочие датаграммы игнорируем

    def phase_seen(self, phase: int) -> bool:
        return any(s["phase"] == phase for _, s in self.samples)

    def stop_and_join(self) -> None:
        self.stop = True
        self.thread.join(timeout=2)

    def seqs(self) -> list:
        return [s["seq"] for _, s in self.samples]

    def phases(self) -> list:
        return [s["phase"] for _, s in self.samples]


# ----------------------------------------------------------------------------
# Сценарий: сборка → сервер → протокол → комнаты/читы → боты → клиент.
# ----------------------------------------------------------------------------

def phase_build(chk: Checker, args) -> dict:
    build_dir = args.build_dir
    if not os.path.isabs(build_dir):
        build_dir = os.path.join(os.getcwd(), build_dir)
    ctx = {"build_dir": build_dir}

    if not args.no_build:
        try:
            r = subprocess.run(["cmake", "-S", REPO_ROOT, "-B", build_dir],
                               capture_output=True, text=True, timeout=300)
            if r.returncode != 0:
                chk.check("build:configure", False, (r.stderr or r.stdout)[-400:])
                return ctx
            r = subprocess.run(["cmake", "--build", build_dir, "-j"],
                               capture_output=True, text=True, timeout=900)
            tail = (r.stderr or r.stdout)[-400:] if r.returncode != 0 else ""
            chk.check("build", r.returncode == 0, tail)
        except subprocess.TimeoutExpired:
            chk.check("build", False, "таймаут сборки")
            return ctx
    else:
        chk.skip("build", "--no-build: сборка пропущена по флагу")

    ctx["server_bin"] = find_binary(build_dir, "server", "maze_server")
    ctx["bot_bin"] = find_binary(build_dir, "bot", "maze_bot")
    ctx["client_bin"] = find_binary(build_dir, "client", "maze_client")
    return ctx


def phase_server(chk: Checker, ctx: dict) -> None:
    if not ctx.get("server_bin"):
        chk.check("server-start", False, "maze_server не найден в сборке")
        return
    port = free_port()
    data_dir = tempfile.mkdtemp(prefix="maze-qa-data-")
    ctx["data_dir"] = data_dir
    ctx["port"] = port
    ctx["server"] = ServerProc(ctx["server_bin"], data_dir, port,
                                os.path.join(data_dir, "server.log"))
    ok = ctx["server"].wait_tcp(10.0)
    chk.check("server-start", ok, "" if ok else ctx["server"].log_tail())
    if not ok:
        ctx["server"].stop()


def hello_conn(chk: Checker, port: int, nick: str, name: str):
    """Новое соединение: HELLO → WELCOME. Возврат (Conn, WELCOME)."""
    conn = Conn(HOST, port, name)
    OPEN_SOCKETS.append(conn)
    conn.send_frame(M_HELLO, enc_hello(1, nick))
    welcome = conn.expect_decoded(M_WELCOME, 5.0)
    return conn, welcome


def expect_error(conn: Conn, timeout: float = 3.0):
    """Ждёт ERROR (прочие сообщения уходят в pending). Возврат: код или None."""
    payload = conn.expect(M_ERROR, timeout)
    if payload is None:
        return None
    return dec_error(payload)["code"]


def phase_handshake(chk: Checker, ctx: dict) -> None:
    """HELLO/WELCOME/LOBBY_SYNC, версии, регистрация и вход."""
    port = ctx["port"]
    suf = ctx["suffix"]

    # HELLO с версией 99 → ERROR код 1 (несовместимая версия).
    try:
        c = Conn(HOST, port, "badver")
        OPEN_SOCKETS.append(c)
        c.send_frame(M_HELLO, enc_hello(99, f"QAbad{ctx['suffix']}"))
        code = expect_error(c, 3.0)
        chk.check("hello-bad-version", code == E_BAD_PROTO, f"код={code}")
        c.close()
    except ProtoError as e:
        chk.check("hello-bad-version", False, str(e))

    # Обычный HELLO → WELCOME (версия 1, токен != 0), затем LOBBY_SYNC.
    try:
        c_main, welcome = hello_conn(chk, port, f"QAmain{suf}", "main")
        ctx["c_main"] = c_main
        lobby = c_main.expect_decoded(M_LOBBY_SYNC, 3.0)
        ok = welcome["proto"] == 1 and welcome["token"] != 0 and "rooms" in lobby
        chk.check("hello-welcome", ok,
                  f"proto={welcome['proto']}, токен выдан: {welcome['token'] != 0}")
    except ProtoError as e:
        chk.check("hello-welcome", False, str(e))
        return

    login = f"qauser{suf}"
    password = f"pass{suf}"

    # Регистрация нового логина: не должно быть ERROR.
    try:
        c_reg, _ = hello_conn(chk, port, f"QAreg{suf}", "reg")
        c_reg.send_frame(M_REGISTER, enc_register(login, password))
        frames = c_reg.drain(1.2)
        errs = [f for f in frames if f[0] == M_ERROR]
        ok = not errs
        detail = dec_error(errs[0][1])["text"] if errs else ""
        chk.check("register-new", ok, detail)
        c_reg.close()
    except ProtoError as e:
        chk.check("register-new", False, str(e))

    # Повторная регистрация того же логина → ошибка.
    try:
        c_dup, _ = hello_conn(chk, port, f"QAdup{suf}", "dup")
        c_dup.send_frame(M_REGISTER, enc_register(login, password))
        code = expect_error(c_dup, 3.0)
        chk.check("register-duplicate", code is not None, f"код={code}")
        c_dup.close()
    except ProtoError as e:
        chk.check("register-duplicate", False, str(e))

    # LOGIN с неверным паролем → ERROR(5).
    try:
        c_badpw, _ = hello_conn(chk, port, f"QAbadpw{suf}", "badpw")
        c_badpw.send_frame(M_LOGIN, enc_login(login, password + "x"))
        code = expect_error(c_badpw, 3.0)
        chk.check("login-bad-password", code == E_BAD_LOGIN, f"код={code}")
        c_badpw.close()
    except ProtoError as e:
        chk.check("login-bad-password", False, str(e))

    # LOGIN с верным паролем: nick соединения меняется (проверяем через
    # собственный ник в ROOM_JOINED после CREATE_ROOM).
    try:
        pre_nick = f"QAoldnick{suf}"
        c_login, _ = hello_conn(chk, port, pre_nick, "login")
        c_login.send_frame(M_LOGIN, enc_login(login, password))
        frames = c_login.drain(1.0)
        errs = [f for f in frames if f[0] == M_ERROR]
        if errs:
            chk.check("login-ok-nick-change", False,
                      f"LOGIN верный отклонён: {dec_error(errs[0][1])['text']}")
        else:
            c_login.send_frame(M_CREATE_ROOM, enc_create_room(f"authroom{suf}"))
            rj = c_login.expect_decoded(M_ROOM_JOINED, 3.0)
            own = next((p for p in rj["players"] if p["id"] == rj["self_id"]), None)
            new_nick = own["nick"] if own else "?"
            ok = own is not None and new_nick != pre_nick
            chk.check("login-ok-nick-change", ok, f"ник: {pre_nick} → {new_nick}")
            c_login.send_frame(M_LEAVE_ROOM, b"")
            c_login.expect(M_ROOM_LEFT, 3.0)
        c_login.close()
    except ProtoError as e:
        chk.check("login-ok-nick-change", False, str(e))


def phase_rooms(chk: Checker, ctx: dict) -> None:
    """Комнаты: создание, вход, полная, несуществующая, зритель, раунд и чит-атаки."""
    port = ctx["port"]
    suf = ctx["suffix"]

    try:
        c_p1, w1 = hello_conn(chk, port, f"QAp1{suf}", "p1")
        c_p1.send_frame(M_CREATE_ROOM, enc_create_room(f"proto{suf}"))
        rj1 = c_p1.expect_decoded(M_ROOM_JOINED, 3.0)
        room = rj1["room"]
        ctx["proto_room"] = room
        chk.check("room-create", rj1["role"] == 0 and len(rj1["players"]) >= 1
                  and rj1["self_id"] != 0,
                  f"room={room} role={rj1['role']} self={rj1['self_id']}")

        # Зритель присоединяется до старта: JOIN role=1.
        c_spec, wspec = hello_conn(chk, port, f"QAspect{suf}", "spec")
        c_spec.send_frame(M_JOIN_ROOM, enc_join_room(room, 1))
        rjs = c_spec.expect_decoded(M_ROOM_JOINED, 3.0)
        chk.check("spectator-join", rjs["role"] == 1 and rjs["room"] == room,
                  f"role={rjs['role']} spectators={rjs['spectators']}")

        # Второй игрок: JOIN role=0 → OK (+ ROOM_UPDATE первому).
        c_p2, w2 = hello_conn(chk, port, f"QAp2{suf}", "p2")
        c_p2.send_frame(M_JOIN_ROOM, enc_join_room(room, 0))
        rj2 = c_p2.expect_decoded(M_ROOM_JOINED, 3.0)
        upd = c_p1.expect(M_ROOM_UPDATE, 3.0)
        ok = rj2["role"] == 0 and len(rj2["players"]) == 2 and upd is not None
        chk.check("room-join-second", ok,
                  f"role={rj2['role']} players={len(rj2['players'])}")

        # Третий игрок: комната полная → ERROR 3 или 10.
        c_p3, _ = hello_conn(chk, port, f"QAp3{suf}", "p3")
        c_p3.send_frame(M_JOIN_ROOM, enc_join_room(room, 0))
        code = expect_error(c_p3, 3.0)
        chk.check("room-full-third", code in (E_ROOM_FULL, E_WRONG_STATE), f"код={code}")
        c_p3.close()

        # Несуществующая комната → ERROR 7.
        c_p4, _ = hello_conn(chk, port, f"QAp4{suf}", "p4")
        c_p4.send_frame(M_JOIN_ROOM, enc_join_room(0xFFFFFF, 0))
        code = expect_error(c_p4, 3.0)
        chk.check("room-join-missing", code == E_NO_ROOM, f"код={code}")
        c_p4.close()
    except ProtoError as e:
        chk.check("rooms-basic", False, str(e))
        return

    # ---- раунд: карта, STATE, INPUT-читы, флуд, битые кадры, чат ----
    try:
        rs1 = c_p1.expect_decoded(M_ROUND_START, 8.0)
        rs2 = c_p2.expect_decoded(M_ROUND_START, 3.0)
        rss = c_spec.expect_decoded(M_ROUND_START, 3.0)
    except ProtoError as e:
        chk.check("round-start-maze", False, str(e))
        return

    mw, mh = rs1["mw"], rs1["mh"]
    try:
        walls = maze_walls(rs1["bits"], mw, mh)
    except ProtoError as e:
        chk.check("round-start-maze", False, str(e))
        return
    starts = {(to_cell(p["x"], mw), to_cell(p["y"], mh)) for p in rs1["players"]}
    exit_cell = (to_cell(rs1["exit_x"], mw), to_cell(rs1["exit_y"], mh))
    ok = (mw == MAZE_W and mh == MAZE_H
          and len(rs1["bits"]) == (mw * mh + 7) // 8
          and starts == {(1, 1), (3, 1)}
          and exit_cell == (mw - 2, mh - 2)
          and not walls[1][1] and not walls[1][3] and not walls[mh - 2][mw - 2])
    ok = ok and all(bfs_path(walls, mw, mh, s, exit_cell) is not None for s in starts)
    chk.check("round-start-maze", ok,
              f"{mw}x{mh}, битов {len(rs1['bits'])}, старты {sorted(starts)}, "
              f"выход {exit_cell}")

    # UDP-привязки всех участников комнаты.
    u_p1 = UdpChan(HOST, port, "p1")
    u_p2 = UdpChan(HOST, port, "p2")
    u_spec = UdpChan(HOST, port, "spec")
    OPEN_SOCKETS.extend([u_p1, u_p2, u_spec])
    for chan, w in ((u_p1, w1), (u_p2, w2), (u_spec, wspec)):
        chan.bind_token(w["token"])
    coll = StateCollector(u_p1)
    ctx["coll"] = coll
    ctx["p1_self_id"] = rj1["self_id"]

    # Ждём фазу «гонка» (отсчёт 3 с).
    deadline = time.monotonic() + 10.0
    while time.monotonic() < deadline and not coll.phase_seen(1):
        time.sleep(0.05)
    chk.check("udp-state-phase-racing", coll.phase_seen(1),
              f"снимков: {len(coll.samples)}")

    # --- ЧИТ 1: INPUT с некорректными компонентами — сервер жив и игнорирует.
    n_before = len(coll.samples)
    for _ in range(5):
        u_p1.send_input(99, -42)
    time.sleep(0.8)
    chk.check("cheat-input-big", len(coll.samples) > n_before + 10,
              f"STATE до: {n_before}, после: {len(coll.samples)}")

    # --- ЧИТ 2: флуд 300 INPUT подряд — скорость и границы поля в норме.
    for _ in range(300):
        u_p1.send_input(1, 0)
    time.sleep(2.0)
    self_id = rj1["self_id"]
    track = [(t, p) for t, s in coll.samples for p in s["players"] if p["id"] == self_id]
    speed_ok = len(track) >= 2
    max_speed = 0.0
    for (t0, p0), (t1, p1p) in zip(track, track[1:]):
        dt = t1 - t0
        if dt <= 0:
            continue
        dist = ((p1p["x"] - p0["x"]) ** 2 + (p1p["y"] - p0["y"]) ** 2) ** 0.5
        max_speed = max(max_speed, dist / dt)
        if dist / dt > PLAYER_SPEED * 2.0 + 50:
            speed_ok = False
    field_ok = all(0 <= p["x"] <= mw * 100 and 0 <= p["y"] <= mh * 100 for _, p in track)
    chk.check("flood-300-input", speed_ok and field_ok,
              f"макс. скорость {max_speed:.0f} см/с (лимит {PLAYER_SPEED}), "
              f"снимков {len(track)}, поле: {'ок' if field_ok else 'выход за границы'}")

    # --- ЧИТ 3: мусорные UDP-датаграммы — игнор, STATE идёт.
    n_before = len(coll.samples)
    u_g = UdpChan(HOST, port, "garbage")
    u_g.send_raw(b"\x7e" + os.urandom(64))          # неизвестный тип
    u_g.send_raw(os.urandom(100))                   # совсем мусор
    u_g.send_raw(b"")                               # пустая датаграмма
    u_p1.send_raw(b"\x00\x01\x02\x03")              # мусор с привязанного адреса
    time.sleep(0.8)
    chk.check("garbage-udp-ignored", len(coll.samples) > n_before,
              f"STATE до: {n_before}, после: {len(coll.samples)}")
    u_g.close()

    # --- ЧИТ 4: битый TCP-кадр (длина 0xFFFF) — закрывается только это соединение.
    try:
        c_scr, _ = hello_conn(chk, port, f"QAscratch{suf}", "scratch")
        c_scr.drain(0.5)          # вычитаем LOBBY_SYNC, идущий за WELCOME
        c_scr.pending.clear()
        c_scr.send_raw(b"\xff\xff" + b"\x00" * 16)
        closed = False
        t0 = time.monotonic()
        while time.monotonic() - t0 < 3.0:
            try:
                fr = c_scr.recv_frame(0.3)
                if fr is not None:
                    continue      # возможный широковещательный кадр — пропускаем
            except ProtoError:
                closed = True     # EOF или сброс — соединение закрыто сервером
                break
        c_scr.close()
        # главный поток жив: PING → PONG.
        c_main = ctx.get("c_main")
        c_main.send_frame(M_PING, enc_ping(0x1234))
        pong = c_main.expect_decoded(M_PONG, 3.0)
        chk.check("broken-tcp-frame", closed and pong["t"] == 0x1234,
                  f"соединение закрыто: {closed}, PONG эхо: {pong['t']:#x}")
    except ProtoError as e:
        chk.check("broken-tcp-frame", False, str(e))

    # --- Чат в комнате: оба участника получают одинаковую CHAT_MSG.
    text = f"привет-{suf}"
    try:
        c_p1.send_frame(M_CHAT_SEND, enc_chat_send(1, text))
        m2 = c_p2.expect_decoded(M_CHAT_MSG, 3.0)
        ms = c_spec.expect_decoded(M_CHAT_MSG, 3.0)
        ok = (m2["scope"] == 1 and m2["text"] == text and m2["from"] == f"QAp1{suf}"
              and ms["scope"] == 1 and ms["text"] == text)
        chk.check("chat-room", ok, f"второй игрок: {m2['from']}: {m2['text']!r}, "
                                   f"зритель: {ms['from']}: {ms['text']!r}")
    except ProtoError as e:
        chk.check("chat-room", False, str(e))

    # --- STATE-поток комнаты: seq растёт, фаза не откатывается, время растёт.
    seqs = coll.seqs()
    phases = coll.phases()
    seq_ok = all(b > a for a, b in zip(seqs, seqs[1:]))
    phase_ok = all(b >= a for a, b in zip(phases, phases[1:]))
    times = [s["round_time_ms"] for _, s in coll.samples]
    time_ok = all(b >= a for a, b in zip(times, times[1:])) and any(
        b > a for a, b in zip(times, times[1:]))
    chk.check("udp-state-seq-phase", seq_ok and phase_ok,
              f"seq: {'строго растёт' if seq_ok else 'НАРУШЕНО'}, "
              f"фазы: {sorted(set(phases))}, время: {'растёт' if time_ok else 'НЕ растёт'}")

    # Аккуратно покидаем комнату (раунд сыгран «вхолостую», победа уйдёт p1).
    for c in (c_spec, c_p2, c_p1):
        try:
            c.send_frame(M_LEAVE_ROOM, b"")
            c.expect(M_ROOM_LEFT, 2.0)
        except (ProtoError, OSError):
            pass
    coll.stop_and_join()


def phase_bots(chk: Checker, ctx: dict) -> None:
    """Два бота доигрывают раунд; зритель теста наблюдает STATE и ROUND_END."""
    bot_bin = ctx.get("bot_bin")
    if not bot_bin:
        chk.check("bots-round", False, "maze_bot не найден в сборке")
        return
    port = ctx["port"]
    suf = ctx["suffix"]

    botA = BotProc(bot_bin, port, f"QAbotA{suf}", "create",
                   rounds=ctx["bot_rounds"], timeout_sec=50)
    room_line = botA.wait_line("EVENT room ", 10.0)
    if room_line is None:
        chk.check("bots-round", False,
                  f"бот A не вошёл в комнату; stderr: {'; '.join(botA.err_lines[-3:])}")
        botA.wait(5)
        return
    m = re.search(r"room=(\d+)", room_line)
    room = int(m.group(1)) if m else 0

    # Зритель теста: успевает до второго бота — увидит все фазы раунда.
    watch_collector = None
    try:
        c_watch, wwatch = hello_conn(chk, port, f"QAwatch{suf}", "watch")
        c_watch.send_frame(M_JOIN_ROOM, enc_join_room(room, 1))
        rjw = c_watch.expect_decoded(M_ROOM_JOINED, 3.0)
        u_watch = UdpChan(HOST, port, "watch")
        OPEN_SOCKETS.append(u_watch)
        u_watch.bind_token(wwatch["token"])
        watch_collector = StateCollector(u_watch)
        nick_by_id = {p["id"]: p["nick"] for p in rjw["players"]}
    except ProtoError as e:
        chk.check("bots-spectator", False, str(e))
        return

    botB = BotProc(bot_bin, port, f"QAbotB{suf}", "join", room_id=room,
                   rounds=ctx["bot_rounds"], timeout_sec=50)

    # ROUND_END на зрительском соединении.
    try:
        rnd_end = c_watch.expect_decoded(M_ROUND_END, 75.0)
    except ProtoError as e:
        chk.check("bots-round", False, f"ROUND_END не получен: {e}")
        botA.wait(5)
        botB.wait(5)
        if watch_collector:
            watch_collector.stop_and_join()
        return

    rc_a = botA.wait(70.0)
    rc_b = botB.wait(70.0)
    out_a = botA.out_lines
    out_b = botB.out_lines

    res_re = re.compile(
        r"^RESULT round=(\d+) winner=(\d+) you=(\d+) win=([01]) duration=(\d+)$")
    ra = next((res_re.match(l) for l in out_a if l.startswith("RESULT ")), None)
    rb = next((res_re.match(l) for l in out_b if l.startswith("RESULT ")), None)

    ok = (rc_a == 0 and rc_b == 0 and ra is not None and rb is not None)
    details = [f"rc: A={rc_a} B={rc_b}"]

    # Формат структурированного лога: EVENT round_start и STATE pos= у обоих.
    fmt_a = (any(l.startswith("EVENT round_start ") for l in out_a)
             and any(l.startswith("STATE pos=") for l in out_a))
    fmt_b = (any(l.startswith("EVENT round_start ") for l in out_b)
             and any(l.startswith("STATE pos=") for l in out_b))
    if not fmt_a or not fmt_b:
        ok = False
        details.append(f"лог-формат: A={fmt_a} B={fmt_b}")

    if ok:
        if ra.group(2) != rb.group(2):
            ok = False
        details.append(f"winner: A={ra.group(2)} B={rb.group(2)}")
        # сверка с ROUND_END зрителя: winner — слот, rows идут в порядке слотов
        wslot = rnd_end["winner"]
        resolved = (rnd_end["rows"][wslot]["id"]
                    if wslot != NO_WINNER and wslot < len(rnd_end["rows"]) else 255)
        if wslot != NO_WINNER and int(ra.group(2)) != resolved:
            ok = False
            details.append(f"ROUND_END зрителя: winner-слот {wslot} → id {resolved}")
        # у победителя win=1 ровно у одного
        if wslot != NO_WINNER and (int(ra.group(4)) + int(rb.group(4))) != 1:
            ok = False
            details.append(f"win: A={ra.group(4)} B={rb.group(4)}")
    else:
        details.append(f"stdout A: {'; '.join(out_a[-4:])}")
        details.append(f"stdout B: {'; '.join(out_b[-4:])}")
        details.append(f"stderr A: {'; '.join(botA.err_lines[-3:])}")
        details.append(f"stderr B: {'; '.join(botB.err_lines[-3:])}")
    chk.check("bots-round", ok, "; ".join(details))

    # Ачивки за первый раунд/первую победу (ники ботов уникальны на запуск).
    ach_a = [l for l in out_a if l.startswith("ACHIEVEMENT ")]
    ach_b = [l for l in out_b if l.startswith("ACHIEVEMENT ")]
    winner = None
    if ra is not None and rb is not None:
        winner = "A" if ra.group(4) == "1" else ("B" if rb.group(4) == "1" else None)
    ok = any("id=first_run" in l for l in ach_a) and any("id=first_run" in l for l in ach_b)
    if winner == "A":
        ok = ok and any("id=first_win" in l for l in ach_a)
    elif winner == "B":
        ok = ok and any("id=first_win" in l for l in ach_b)
    chk.check("bots-achievements", ok, f"A: {ach_a}; B: {ach_b}")

    # top-scores: у победителя wins >= 1.
    try:
        # Отложенные LOBBY_SYNC устарели (снимки до раунда) — запрашиваем свежий.
        c_watch.pending.clear()
        c_watch.send_frame(M_REFRESH_LOBBY, b"")
        lobby = c_watch.expect_decoded(M_LOBBY_SYNC, 3.0)
        winner_nick = None
        wslot = rnd_end["winner"]
        if wslot != NO_WINNER and wslot < len(rnd_end["rows"]):
            winner_nick = nick_by_id.get(rnd_end["rows"][wslot]["id"])
        if winner_nick is None and ra is not None and rb is not None:
            winner_nick = (f"QAbotA{suf}" if ra.group(4) == "1"
                           else f"QAbotB{suf}" if rb.group(4) == "1" else None)
        top_wins = next((t["wins"] for t in lobby["top"] if t["nick"] == winner_nick), 0)
        room_wins = 0
        for r in lobby["rooms"]:
            for p in r["players"]:
                if p["nick"] == winner_nick:
                    room_wins = max(room_wins, p["wins"])
        ok = winner_nick is not None and max(top_wins, room_wins) >= 1
        chk.check("top-scores-winner", ok,
                  f"победитель {winner_nick}: top={top_wins}, комната={room_wins}")
    except ProtoError as e:
        chk.check("top-scores-winner", False, str(e))

    # STATE зрителя ботов: все фазы 0→1→2, seq и время растут.
    if watch_collector is not None:
        time.sleep(0.3)   # добираем хвост STATE фазы «финиш»
        watch_collector.stop_and_join()
        seqs = watch_collector.seqs()
        phases = watch_collector.phases()
        times = [s["round_time_ms"] for _, s in watch_collector.samples]
        seq_ok = all(b > a for a, b in zip(seqs, seqs[1:]))
        have = set(phases)
        phase_ok = {0, 1, 2} <= have and all(
            b >= a for a, b in zip(phases, phases[1:]))
        time_ok = all(b >= a for a, b in zip(times, times[1:])) and any(
            b > a for a, b in zip(times, times[1:]))
        ok = seq_ok and phase_ok and time_ok and not watch_collector.errors
        chk.check("udp-state-phases-0-1-2", ok,
                  f"фазы: {sorted(have)}, seq: {'ок' if seq_ok else 'НАРУШЕНО'}, "
                  f"снимков: {len(seqs)}")
        if watch_collector.errors:
            chk.check("udp-state-decode", False, "; ".join(watch_collector.errors[:3]))
    try:
        c_watch.send_frame(M_LEAVE_ROOM, b"")
        c_watch.expect(M_ROOM_LEFT, 2.0)
    except (ProtoError, UnboundLocalError):
        pass


def phase_client(chk: Checker, ctx: dict) -> None:
    """Xvfb-самотест графического клиента (пропуск, если не собран)."""
    client_bin = ctx.get("client_bin")
    if not client_bin:
        chk.skip("client-selftest", "maze_client не собран (SFML не найден?)")
        return
    try:
        r = subprocess.run(["xvfb-run", "-a", client_bin, "--selftest", "30"],
                           capture_output=True, text=True, timeout=120, cwd=REPO_ROOT)
        tail = (r.stdout or r.stderr)[-300:].replace("\n", " | ")
        chk.check("client-selftest", r.returncode == 0, tail)
    except FileNotFoundError:
        chk.skip("client-selftest", "xvfb-run не установлен")
    except subprocess.TimeoutExpired:
        chk.check("client-selftest", False, "таймаут 120 с")


def run_scenario(args) -> int:
    chk = Checker()

    # Самотест python-части — первая строка отчёта.
    selfchecks = run_selftests()
    self_ok = all(ok for _, ok, _ in selfchecks)
    bad = [f"{n}: {d}" for n, ok, d in selfchecks if not ok]
    chk.check("python-selftest", self_ok, "; ".join(bad))

    ctx = {}
    try:
        ctx = phase_build(chk, args)
        ctx["suffix"] = f"{os.getpid() % 100000:05d}{random.randint(0, 99):02d}"
        ctx["bot_rounds"] = args.bot_rounds

        if ctx.get("server_bin"):
            phase_server(chk, ctx)

        # Дальнейшие фазы имеют смысл только при живом сервере.
        if "port" in ctx and ctx["server"].proc.poll() is None:
            phase_handshake(chk, ctx)
            if ctx.get("c_main") is not None:
                phase_rooms(chk, ctx)
                phase_bots(chk, ctx)
            phase_client(chk, ctx)
    finally:
        if "server" in ctx and ctx["server"] is not None:
            ctx["server"].stop()
        if "coll" in ctx and ctx["coll"] is not None:
            ctx["coll"].stop_and_join()
        kill_all()
        if not args.keep and ctx.get("data_dir"):
            shutil.rmtree(ctx["data_dir"], ignore_errors=True)
    return chk.summary()


# ----------------------------------------------------------------------------
# Запуск.
# ----------------------------------------------------------------------------

def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description="Интеграционный тест «Сетевой лабиринт»")
    parser.add_argument("--build-dir", default="build", help="каталог сборки (по умолчанию build)")
    parser.add_argument("--no-build", action="store_true", help="не собирать проект")
    parser.add_argument("--selftest", action="store_true",
                        help="только юнит-самотест python-части (кодеки, BFS)")
    parser.add_argument("--bot-rounds", type=int, default=1,
                        help="сколько раундов играют боты (по умолчанию 1)")
    parser.add_argument("--keep", action="store_true",
                        help="не удалять временный каталог сервера")
    args = parser.parse_args(argv)

    if args.selftest:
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
        print(f"\nИТОГ самотеста: {len(checks) - failed}/{len(checks)} PASS, {failed} FAIL")
        return 0 if failed == 0 else 1

    return run_scenario(args)


if __name__ == "__main__":
    sys.exit(main())

