#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Живой smoke-тест сервера maze_server на «голых» сокетах Python.

Сценарий: HELLO/WELCOME, REGISTER, комната, второй игрок, UDP_BIND + STATE,
INPUT в гонке, PING/PONG, чат, победа уходом соперника, ачивки, top-scores,
LEAVE_ROOM и удаление пустой комнаты, ветки ошибок, битые кадры.

Запуск: python3 server/tests/scratch_smoke.py [путь_к_maze_server]
Порты подбираются свободные, данные — во временной папке. Сеть нужна только
loopback (127.0.0.1).
"""
import os
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time

HOST = "127.0.0.1"
FAILURES = []


def check(cond, what):
    if cond:
        print("  ok: %s" % what)
    else:
        print("  FAIL: %s" % what)
        FAILURES.append(what)


def free_port():
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.bind((HOST, 0))
    port = s.getsockname()[1]
    s.close()
    return port


def put_str(s):
    b = s.encode("utf-8")
    return struct.pack("<H", len(b)) + b


def get_str(data, off):
    (n,) = struct.unpack_from("<H", data, off)
    off += 2
    return data[off:off + n].decode("utf-8"), off + n


class TcpClient:
    """TCP-клиент с кадрированием [u16 длина][u8 тип][нагрузка]."""

    def __init__(self, port):
        self.sock = socket.create_connection((HOST, port), timeout=5)
        self.sock.settimeout(0.2)
        self.buf = b""
        self.queue = []  # (тип, нагрузка) — всё, что уже прочитано

    def send(self, mtype, payload=b""):
        self.sock.sendall(struct.pack("<HB", len(payload), mtype) + payload)

    def _pump(self, wait=0.3):
        self.sock.settimeout(wait)
        try:
            chunk = self.sock.recv(65536)
            if not chunk:
                return False  # сервер закрыл соединение
            self.buf += chunk
        except socket.timeout:
            return True
        while len(self.buf) >= 3:
            (ln, t) = struct.unpack_from("<HB", self.buf, 0)
            if len(self.buf) < 3 + ln:
                break
            self.queue.append((t, self.buf[3:3 + ln]))
            self.buf = self.buf[3 + ln:]
        return True

    def expect(self, mtype, timeout=5.0):
        """Ждёт сообщение заданного типа; посторонние остаются в очереди."""
        deadline = time.time() + timeout
        while time.time() < deadline:
            for i, m in enumerate(self.queue):
                if m[0] == mtype:
                    del self.queue[i]
                    return m
            if not self._pump(0.2):
                return None  # соединение закрыто
        return None

    def drain(self, timeout=0.5):
        end = time.time() + timeout
        while time.time() < end:
            self._pump(0.1)
        out, self.queue = self.queue, []
        return out

    def closed(self):
        """Соединение закрыто сервером?"""
        try:
            self.sock.settimeout(0.3)
            for _ in range(3):
                chunk = self.sock.recv(65536)
                if chunk == b"":
                    return True
                self.buf += chunk
                while len(self.buf) >= 3:
                    (ln, t) = struct.unpack_from("<HB", self.buf, 0)
                    if len(self.buf) < 3 + ln:
                        break
                    self.queue.append((t, self.buf[3:3 + ln]))
                    self.buf = self.buf[3 + ln:]
        except socket.timeout:
            return False
        return False

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


def parse_welcome(pl):
    ver, cid, token, authed = struct.unpack_from("<BIQB", pl, 0)
    off = 1 + 4 + 8 + 1
    name, off = get_str(pl, off)
    motd, off = get_str(pl, off)
    return dict(ver=ver, cid=cid, token=token, authed=authed, name=name, motd=motd)


def parse_lobby(pl):
    (nrooms,) = struct.unpack_from("<B", pl, 0)
    off = 1
    rooms = []
    for _ in range(nrooms):
        rid, = struct.unpack_from("<I", pl, off); off += 4
        name, off = get_str(pl, off)
        state, npl = struct.unpack_from("<BB", pl, off); off += 2
        players = []
        for _ in range(npl):
            pid, = struct.unpack_from("<I", pl, off); off += 4
            nick, off = get_str(pl, off)
            r, g, b, wins = struct.unpack_from("<BBBH", pl, off); off += 5
            players.append(dict(id=pid, nick=nick, rgb=(r, g, b), wins=wins))
        (spec,) = struct.unpack_from("<B", pl, off); off += 1
        rooms.append(dict(id=rid, name=name, state=state, players=players, specs=spec))
    (ntop,) = struct.unpack_from("<B", pl, off); off += 1
    top = []
    for _ in range(ntop):
        nick, off = get_str(pl, off)
        wins, = struct.unpack_from("<I", pl, off); off += 4
        top.append((nick, wins))
    return dict(rooms=rooms, top=top)


def parse_room_joined(pl):
    room, role, self_id, npl = struct.unpack_from("<IBIB", pl, 0)
    off = 4 + 1 + 4 + 1
    players = []
    for _ in range(npl):
        pid, = struct.unpack_from("<I", pl, off); off += 4
        nick, off = get_str(pl, off)
        r, g, b, wins = struct.unpack_from("<BBBH", pl, off); off += 5
        players.append(dict(id=pid, nick=nick, rgb=(r, g, b), wins=wins))
    (spec,) = struct.unpack_from("<B", pl, off); off += 1
    return dict(room=room, role=role, self_id=self_id, players=players, specs=spec)


def parse_room_update(pl):
    room, state, npl = struct.unpack_from("<IBB", pl, 0)
    off = 4 + 1 + 1
    players = []
    for _ in range(npl):
        pid, = struct.unpack_from("<I", pl, off); off += 4
        nick, off = get_str(pl, off)
        r, g, b, wins = struct.unpack_from("<BBBH", pl, off); off += 5
        players.append(dict(id=pid, nick=nick, rgb=(r, g, b), wins=wins))
    (spec,) = struct.unpack_from("<B", pl, off); off += 1
    return dict(room=room, state=state, players=players, specs=spec)


def parse_round_start(pl):
    rnd, mw, mh, mlen = struct.unpack_from("<IBBH", pl, 0)
    off = 4 + 1 + 1 + 2
    bits = pl[off:off + mlen]
    off += mlen
    countdown, = struct.unpack_from("<I", pl, off); off += 4
    npl, = struct.unpack_from("<B", pl, off); off += 1
    players = []
    for _ in range(npl):
        pid, = struct.unpack_from("<I", pl, off); off += 4
        r, g, b, x, y = struct.unpack_from("<BBBHH", pl, off); off += 7
        players.append(dict(id=pid, rgb=(r, g, b), x=x, y=y))
    ex, ey = struct.unpack_from("<HH", pl, off)
    return dict(round=rnd, w=mw, h=mh, bits=bits, countdown=countdown,
                players=players, exit=(ex, ey))


def parse_round_end(pl):
    rnd, winner, dur, n = struct.unpack_from("<IBIB", pl, 0)
    off = 4 + 1 + 4 + 1
    rows = []
    for _ in range(n):
        pid, wins = struct.unpack_from("<IH", pl, off)
        off += 6
        rows.append((pid, wins))
    return dict(round=rnd, winner=winner, dur=dur, rows=rows)


def parse_state(pl):
    seq, rnd, phase, t, n = struct.unpack_from("<IIBIB", pl, 0)
    off = 4 + 4 + 1 + 4 + 1
    players = []
    for _ in range(n):
        pid, x, y, mov = struct.unpack_from("<IhhB", pl, off)
        off += 4 + 2 + 2 + 1
        players.append(dict(id=pid, x=x, y=y, moving=mov))
    return dict(seq=seq, round=rnd, phase=phase, t=t, players=players)


def parse_error(pl):
    (code,) = struct.unpack_from("<B", pl, 0)
    text, _ = get_str(pl, 1)
    return code, text


def parse_achievement(pl):
    ident, off = get_str(pl, 0)
    title, off = get_str(pl, off)
    desc, _ = get_str(pl, off)
    return ident, title, desc


class UdpClient:
    def __init__(self, port):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.settimeout(0.2)
        self.addr = (HOST, port)

    def bind_token(self, token):
        self.sock.sendto(b"\x0a" + struct.pack("<Q", token), self.addr)

    def input(self, dx, dy):
        self.sock.sendto(b"\x0b" + struct.pack("<bb", dx, dy), self.addr)

    def flush(self):
        """Выбрасывает накопленные датаграммы (неблокирующе, но ограниченно:
        STATE идёт каждые 33 мс, поэтому ждуть «тишины» нельзя — цикл вечен)."""
        self.sock.settimeout(0)
        for _ in range(1000):
            try:
                self.sock.recvfrom(2048)
            except (socket.timeout, BlockingIOError, OSError):
                return

    def state(self, timeout=3.0, phase=None):
        """Первый подходящий STATE (мусор и устаревшие фазы пропускаем)."""
        deadline = time.time() + timeout
        self.sock.settimeout(0.2)
        while time.time() < deadline:
            try:
                data, _ = self.sock.recvfrom(2048)
            except socket.timeout:
                continue
            if data and data[0] == 0xC0:
                st = parse_state(data[1:])
                if phase is None or st["phase"] == phase:
                    return st
        return None


def main():
    exe = sys.argv[1] if len(sys.argv) > 1 else "build/server/maze_server"
    if not os.path.exists(exe):
        print("нет бинарника %s — соберите cmake --build build --target maze_server" % exe)
        return 2
    tcp_port, udp_port = free_port(), free_port()
    data_dir = tempfile.mkdtemp(prefix="maze_smoke_")
    srv = subprocess.Popen([exe, "--port", str(tcp_port), "--udp-port", str(udp_port),
                            "--data-dir", data_dir, "--name", "Smoke", "--motd", "привет"],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    try:
        time.sleep(0.5)
        run_smoke(tcp_port, udp_port, data_dir)
    finally:
        srv.terminate()
        try:
            srv.wait(timeout=3)
        except subprocess.TimeoutExpired:
            srv.kill()
        out = srv.stdout.read().decode("utf-8", "replace")
        print("---- журнал сервера (последние строки) ----")
        print("\n".join(out.splitlines()[-25:]))
        shutil.rmtree(data_dir, ignore_errors=True)
    if FAILURES:
        print("ПРОВАЛЕНО: %d проверок" % len(FAILURES))
        return 1
    print("SMOKE OK: все проверки пройдены")
    return 0


def run_smoke(tcp_port, udp_port, data_dir):
    # --- 1. HELLO / WELCOME / LOBBY_SYNC ---
    a = TcpClient(tcp_port)
    a.send(0x01, b"\x01" + put_str("Alice"))
    w = parse_welcome(a.expect(0x81)[1])
    check(w["ver"] == 1 and w["cid"] > 0 and w["token"] > 0 and w["authed"] == 0,
          "WELCOME: версия/cid/token/гость")
    check(w["name"] == "Smoke" and w["motd"] == "привет", "WELCOME: имя и motd из CLI")
    lobby = parse_lobby(a.expect(0x83)[1])
    check(lobby["rooms"] == [] and lobby["top"] == [], "LOBBY_SYNC: пусто на старте")

    # --- 2. REGISTER ---
    a.send(0x02, put_str("alice") + put_str("pass1234"))
    w2 = parse_welcome(a.expect(0x81)[1])
    check(w2["authed"] == 1 and w2["cid"] == w["cid"] and w2["token"] == w["token"],
          "REGISTER: WELCOME(authed=1), cid/token сохранены")

    # --- 3. Комната ---
    a.send(0x04, put_str("smoke room"))
    rj = parse_room_joined(a.expect(0x84)[1])
    check(rj["room"] > 0 and rj["role"] == 0 and rj["self_id"] == w["cid"],
          "ROOM_JOINED: создатель = игрок слота 0, selfId = connId")
    check(len(rj["players"]) == 1 and rj["players"][0]["nick"] == "alice"
          and rj["players"][0]["rgb"] == (206, 62, 62),
          "ROOM_JOINED: список игроков, цвет слота 0 из палитры")
    room_id = rj["room"]
    a.drain(0.5)  # ROOM_UPDATE/LOBBY_SYNC одиночки больше не нужны

    # --- 4. Второй игрок ---
    b = TcpClient(tcp_port)
    b.send(0x01, b"\x01" + put_str("Bob"))
    wb = parse_welcome(b.expect(0x81)[1])
    b.drain()
    b.send(0x05, struct.pack("<IB", room_id, 0))  # JOIN игроком
    rjb = parse_room_joined(b.expect(0x84)[1])
    check(rjb["role"] == 0 and rjb["self_id"] == wb["cid"] and len(rjb["players"]) == 2,
          "JOIN_ROOM: второй игрок, слот 1")
    check(rjb["players"][1]["rgb"] == (62, 96, 222), "цвет слота 1 из палитры")
    upd = parse_room_update(a.expect(0x86)[1])
    check(len(upd["players"]) == 2 and upd["state"] == 1, "ROOM_UPDATE: 2 игрока, COUNTDOWN")
    rs = parse_round_start(a.expect(0x87)[1])
    check(rs["w"] == 21 and rs["h"] == 15 and rs["countdown"] == 3000,
          "ROUND_START: размеры и отсчёт")
    check(rs["players"][0]["x"] == 150 and rs["players"][0]["y"] == 150
          and rs["players"][1]["x"] == 350 and rs["players"][1]["y"] == 150,
          "ROUND_START: старты (150,150) и (350,150)")
    check(rs["exit"] == (1950, 1350), "ROUND_START: выход (1950,1350)")
    rs_b = parse_round_start(b.expect(0x87)[1])
    check(rs_b["round"] == rs["round"] and rs_b["bits"] == rs["bits"],
          "ROUND_START у обоих: одинаковые раунд и карта")
    b.expect(0x86)  # ROOM_UPDATE второму

    # --- 5. UDP: привязка и STATE ---
    ua, ub = UdpClient(udp_port), UdpClient(udp_port)
    ua.bind_token(w["token"])
    ub.bind_token(wb["token"])
    st = ua.state()
    check(st is not None and st["phase"] == 0 and st["round"] == rs["round"],
          "STATE по UDP: фаза 0 (отсчёт)")
    check(all(p["x"] in (150, 350) and p["y"] == 150 for p in st["players"]),
          "STATE: позиции на старте в сантиметриках")
    st_b = ub.state()
    check(st_b is not None and st_b["seq"] >= 1, "STATE второму игроку")

    # --- 6. PING/PONG и чат ---
    a.send(0x09, struct.pack("<I", 123456))
    pong = a.expect(0x8B)
    check(pong and struct.unpack("<I", pong[1])[0] == 123456, "PING -> PONG (эхо t)")
    a.send(0x07, b"\x00" + put_str("привет лобби"))
    cm = b.expect(0x89)
    check(cm is not None and cm[1][0] == 0, "CHAT лобби доставлен второму")
    a.drain(0.3)  # собственное эхо лобби-чата больше не нужно
    b.send(0x07, b"\x01" + put_str("погнали"))
    cm2 = a.expect(0x89)
    check(cm2 is not None and cm2[1][0] == 1, "CHAT комнаты доставлен первому")

    # --- 7. Гонка: INPUT двигает ---
    time.sleep(3.2)  # отсчёт 3000 мс
    ua.input(1, 1)
    ub.input(-1, 1)
    time.sleep(0.5)  # даём INPUT дойти и подействовать
    ua.flush()       # свежий снимок, без накопленных при отсчёте
    st_race = ua.state(timeout=2.0, phase=1)
    check(st_race is not None, "STATE: фаза 1 (гонка)")
    if st_race:
        check(any(p["moving"] == 1 for p in st_race["players"]),
              "STATE: moving=1 при вводе")
        pos = {(p["x"], p["y"]) for p in st_race["players"]}
        check((150, 150) not in pos or (350, 150) not in pos,
              "STATE: позиции изменились после INPUT")
        s1 = ua.state(1.0)
        s2 = ua.state(1.0)
        check(s1 and s2 and s2["seq"] > s1["seq"], "STATE: seq растёт (30 Гц)")

    # --- 8. Победа уходом соперника ---
    a.send(0x06, b"")  # LEAVE_ROOM в гонке
    re_b = parse_round_end(b.expect(0x88)[1])
    check(re_b["winner"] == 1 and re_b["dur"] > 0, "ROUND_END: победа слота 1 уходом соперника")
    check(re_b["rows"][1][1] == 1 and re_b["rows"][0][1] == 0, "ROUND_END: счёт в строках")
    rl = a.expect(0x85)
    check(rl is not None and struct.unpack_from("<IB", rl[1], 0) == (room_id, 0),
          "ROOM_LEFT ушедшему: id комнаты, причина 0")
    msgs = b.drain(1.5)
    ach_ids = [parse_achievement(m[1])[0] for m in msgs if m[0] == 0x8A]
    check("first_run" in ach_ids and "first_win" in ach_ids,
          "ACHIEVEMENT победителю: first_run и first_win (%s)" % ach_ids)
    lobbies = [parse_lobby(m[1]) for m in msgs if m[0] == 0x83]
    check(len(lobbies) > 0, "LOBBY_SYNC после финиша доставлен")
    top_ok = any(("Bob" in [t[0] for t in lb["top"]]) for lb in lobbies)
    check(top_ok, "LOBBY_SYNC: top-scores обновлён")

    # --- 9. Победитель один: комната сразу в WAITING (новый раунд ждёт второго) ---
    # Берём ПОСЛЕДНИЙ ROOM_UPDATE: раньше в очереди переход COUNTDOWN->RACING.
    upd_list = [parse_room_update(m[1]) for m in msgs if m[0] == 0x86]
    upd_b = upd_list[-1] if upd_list else None
    check(upd_b is not None and upd_b["state"] == 0 and len(upd_b["players"]) == 1,
          "ROOM_UPDATE после ухода соперника: WAITING, один игрок")

    # --- 10. Зритель и уход последнего ---
    c = TcpClient(tcp_port)
    c.send(0x01, b"\x01" + put_str("Carol"))
    wc = parse_welcome(c.expect(0x81)[1])
    c.drain()
    c.send(0x05, struct.pack("<IB", room_id, 1))  # зритель
    rjc = parse_room_joined(c.expect(0x84)[1])
    check(rjc["role"] == 1 and rjc["self_id"] == 0, "зритель: role=1, selfId=0")
    c.drain(0.5)
    b.send(0x06, b"")  # последний игрок уходит
    rl_b = b.expect(0x85)
    check(rl_b is not None, "ROOM_LEFT последнему игроку")
    upd_c = parse_room_update(c.expect(0x86)[1])
    check(len(upd_c["players"]) == 0 and upd_c["specs"] == 1,
          "комната жива: 0 игроков, 1 зритель (ROOM_UPDATE)")
    lobby_c = parse_lobby(c.expect(0x83)[1])
    check(any(r["id"] == room_id for r in lobby_c["rooms"]),
          "комната со зрителем осталась в лобби")
    c.send(0x06, b"")  # зритель уходит — комната пуста и удаляется
    rl_c = c.expect(0x85)
    check(rl_c is not None, "ROOM_LEFT зрителю")
    lobby_c2 = parse_lobby(c.expect(0x83)[1])
    check(all(r["id"] != room_id for r in lobby_c2["rooms"]),
          "пустая комната (0 игроков, 0 зрителей) удалена из лобби")

    # --- 11. Ветки ошибок ---
    for cl in (a, b, c):
        cl.close()  # освобождаем ники «alice»/«Bob» для проверки LOGIN

    d = TcpClient(tcp_port)
    d.send(0x01, b"\x01" + put_str("Alice"))  # гость
    w_d = parse_welcome(d.expect(0x81)[1])
    check(w_d["cid"] > 0, "HELLO гостем «Alice» успешен")

    e = TcpClient(tcp_port)
    e.send(0x01, b"\x01" + put_str("Alice"))  # ник занят
    code, _ = parse_error(e.expect(0x82)[1])
    check(code == 2, "ник занят -> ERROR(2)")
    e.send(0x01, b"\x01" + put_str("Dave"))  # повторный HELLO разрешён
    w_e = parse_welcome(e.expect(0x81)[1])
    check(w_e["cid"] > 0, "повторный HELLO после ERROR(2) успешен")
    e.drain(0.3)

    e.send(0x02, put_str("alice") + put_str("hack"))  # логин занят в БД
    code, _ = parse_error(e.expect(0x82)[1])
    check(code == 8, "REGISTER с существующим логином -> ERROR(8)")
    e.send(0x03, put_str("alice") + put_str("wrong"))  # неверный пароль
    code, _ = parse_error(e.expect(0x82)[1])
    check(code == 5, "LOGIN с неверным паролем -> ERROR(5)")
    e.send(0x03, put_str("alice") + put_str("pass1234"))  # верный пароль
    w_e2 = parse_welcome(e.expect(0x81)[1])
    check(w_e2["authed"] == 1 and w_e2["cid"] == w_e["cid"], "LOGIN: WELCOME(authed=1)")
    e.drain(0.3)
    e.send(0x01, b"\x01" + struct.pack("<H", 700) + b"x" * 64)  # битая нагрузка
    code, _ = parse_error(e.expect(0x82)[1])
    check(code == 8, "битая нагрузка известного типа -> ERROR(8), соединение живо")

    f = TcpClient(tcp_port)
    f.send(0x01, b"\x02" + put_str("BadVer"))  # версия != 1
    code, _ = parse_error(f.expect(0x82)[1])
    check(code == 1, "версия != 1 -> ERROR(1)")
    check(f.closed(), "после ERROR(1) соединение закрыто")

    g = TcpClient(tcp_port)
    g.send(0x01, b"\x01" + put_str("Flood"))
    g.expect(0x81)
    g.sock.sendall(struct.pack("<HB", 5000, 0x01) + b"x" * 100)  # длина > MAX_PAYLOAD
    check(g.closed(), "кадр длиной 5000 -> разрыв соединения")

    h = TcpClient(tcp_port)
    h.send(0x01, b"\x01" + put_str("Ghost"))
    h.expect(0x81)
    h.send(0x55, b"")  # неизвестный тип
    check(h.closed(), "неизвестный тип 0x55 -> разрыв соединения")

    # --- 12. Персистентность ---
    for cl in (d, e, f, g, h):
        cl.close()
    users = open(os.path.join(data_dir, "users.db")).read()
    tops = open(os.path.join(data_dir, "top_scores.txt")).read()
    achs = open(os.path.join(data_dir, "achievements.txt")).read()
    check("alice" in users and "pass1234" not in users, "users.db: логин есть, пароля нет")
    check("Bob 1" in tops, "top_scores.txt: победа Bob")
    check("Bob" in achs and "first_win" in achs, "achievements.txt: ачивки Bob")


if __name__ == "__main__":
    sys.exit(main())
