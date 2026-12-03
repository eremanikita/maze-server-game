#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Гоночный smoke-тест maze_server: полные раунды от старта до финиша.

Сценарий:
  1) три победы «уходом соперника» — проверяется hat_trick (3 подряд);
  2) настоящий раунд: игрок ведётся к выходу по BFS-пути из присланной карты
     (закрытый контур: STATE -> направление -> INPUT), победа выходом;
  3) STATE фазы 2 (финиш) в паузе FINISHED и автоперезапуск раунда.

Запуск: python3 server/tests/scratch_race.py [путь_к_maze_server]
"""
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from collections import deque

from scratch_smoke import (TcpClient, UdpClient, parse_welcome,
                            parse_room_joined, parse_room_update,
                            parse_round_start, parse_round_end,
                            parse_achievement, put_str, free_port, check, FAILURES)

HOST = "127.0.0.1"


def maze_walls(rs):
    """Матрица стен из байтов ROUND_START (бит на клетку, младший бит первым)."""
    w, h, bits = rs["w"], rs["h"], rs["bits"]
    walls = [[False] * w for _ in range(h)]
    for y in range(h):
        for x in range(w):
            idx = y * w + x
            walls[y][x] = bool(bits[idx // 8] >> (idx % 8) & 1)
    return walls


def bfs_path(walls, frm, to):
    """Кратчайший путь по клеткам (4-связность); None — пути нет."""
    w, h = len(walls[0]), len(walls)
    prev = {frm: None}
    q = deque([frm])
    while q:
        c = q.popleft()
        if c == to:
            break
        for d in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            n = (c[0] + d[0], c[1] + d[1])
            if 0 <= n[0] < w and 0 <= n[1] < h and not walls[n[1]][n[0]] and n not in prev:
                prev[n] = c
                q.append(n)
    if to not in prev:
        return None
    path, c = [], to
    while c is not None:
        path.append(c)
        c = prev[c]
    return path[::-1]


def drive_pair(u_a, u_b, rs, id_a, id_b, deadline_s=50.0):
    """Ведёт ДВУИХ игроков к выходу по BFS-путям. Оба старта в одном «кармане»,
    поэтому ведом оба: впереди идущий разбирает затор (позади идущий толкает).
    Позиции обоих приходят в каждом STATE (снимок комнаты)."""
    ex_cm, ey_cm = rs["exit"]
    walls = maze_walls(rs)
    exit_cell = (ex_cm // 100, ey_cm // 100)
    plan = {}  # id -> (путь-центры, индекс вейпоинта, последний ввод, сокет)
    for pid, u in ((id_a, u_a), (id_b, u_b)):
        me0 = next(p for p in rs["players"] if p["id"] == pid)
        cell = (me0["x"] // 100, me0["y"] // 100)
        path = bfs_path(walls, cell, exit_cell)
        if not path:
            return False
        wps = [(cx * 100 + 50, cy * 100 + 50) for cx, cy in path]
        plan[pid] = [wps, 1, None, u]
    deadline = time.time() + deadline_s
    while time.time() < deadline:
        u_b.flush()  # свежий снимок: в буфере копятся 30 Гц
        st = u_b.state(0.5)
        if st is None:
            continue
        if st["round"] != rs["round"]:
            return True  # следующий раунд уже стартовал
        if st["phase"] == 2:
            return True  # раунд завершён (финиш) — вождение окончено
        if st["phase"] != 1:
            continue
        all_done = True
        for p in st["players"]:
            wps, wi, last_inp, u = plan[p["id"]]
            if abs(p["x"] - ex_cm) < 45 and abs(p["y"] - ey_cm) < 45:
                u.input(0, 0)  # стоп у выхода
                continue
            all_done = False
            while wi < len(wps) - 1 and abs(p["x"] - wps[wi][0]) < 25 \
                    and abs(p["y"] - wps[wi][1]) < 25:
                plan[p["id"]][1] += 1
                wi += 1
            tx, ty = wps[wi]
            dx, dy = tx - p["x"], ty - p["y"]
            if abs(dx) > 12:
                inp = (1 if dx > 0 else -1, 0)
            elif abs(dy) > 12:
                inp = (0, 1 if dy > 0 else -1)
            else:
                continue
            if inp != last_inp:  # направление хранится на сервере — только смены
                u.input(*inp)
                plan[p["id"]][2] = inp
            if os.environ.get("RACE_DBG"):
                print("   dbg: id=%u pos=(%d,%d) wp[%d]=(%d,%d) inp=%s" %
                      (p["id"], p["x"], p["y"], wi, tx, ty, inp), file=sys.stderr)
        if all_done:
            return True
    return False


def main():
    exe = sys.argv[1] if len(sys.argv) > 1 else "build/server/maze_server"
    if not os.path.exists(exe):
        print("нет бинарника %s" % exe)
        return 2
    tcp_port, udp_port = free_port(), free_port()
    data_dir = tempfile.mkdtemp(prefix="maze_race_")
    srv = subprocess.Popen([exe, "--port", str(tcp_port), "--udp-port", str(udp_port),
                            "--data-dir", data_dir],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    try:
        time.sleep(0.5)
        run(tcp_port, udp_port, data_dir)
    finally:
        srv.terminate()
        try:
            srv.wait(timeout=3)
        except subprocess.TimeoutExpired:
            srv.kill()
        out = srv.stdout.read().decode("utf-8", "replace")
        print("---- журнал сервера (последние строки) ----")
        print("\n".join(out.splitlines()[-15:]))
        shutil.rmtree(data_dir, ignore_errors=True)
    if FAILURES:
        print("ПРОВАЛЕНО: %d проверок" % len(FAILURES))
        return 1
    print("RACE SMOKE OK: все проверки пройдены")
    return 0


def run(tcp_port, udp_port, data_dir):
    bob = TcpClient(tcp_port)
    bob.send(0x01, b"\x01" + put_str("Bob"))
    w_bob = parse_welcome(bob.expect(0x81)[1])
    bob.drain()
    bob.send(0x04, put_str("гоночная"))
    rj = parse_room_joined(bob.expect(0x84)[1])
    room_id = rj["room"]
    bob.drain(0.5)
    ub = UdpClient(udp_port)
    ub.bind_token(w_bob["token"])
    BOB_SLOT = 0  # Боб создал комнату -> слот 0

    # --- Раунды 1..3: победы уходом соперника (hat_trick) ---
    ach_ids, upd_list = [], []
    for rnd_no in (1, 2, 3):
        foe = TcpClient(tcp_port)
        foe.send(0x01, b"\x01" + put_str("Foe%d" % rnd_no))
        w_foe = parse_welcome(foe.expect(0x81)[1])
        foe.drain()
        foe.send(0x05, struct.pack("<IB", room_id, 0))
        parse_room_joined(foe.expect(0x84)[1])
        rs = parse_round_start(bob.expect(0x87)[1])
        check(rs["round"] == rnd_no, "раунд %d: ROUND_START Бобу" % rnd_no)
        uf = UdpClient(udp_port)
        uf.bind_token(w_foe["token"])
        st = ub.state(timeout=3.0, phase=0)
        check(st is not None, "раунд %d: STATE фаза 0 (отсчёт)" % rnd_no)
        time.sleep(3.2)  # ждём старт гонки
        ub.state(timeout=2.0, phase=1)
        foe.send(0x06, b"")  # соперник сдаётся в гонке
        re = parse_round_end(bob.expect(0x88)[1])
        check(re["winner"] == BOB_SLOT and re["dur"] > 0,
              "раунд %d: победа Боба (слот %d) уходом соперника" % (rnd_no, BOB_SLOT))
        foe.expect(0x85)  # ROOM_LEFT сопернику
        foe.close()
        msgs = bob.drain(2.5)  # ачивки/лобби/апдейты этого раунда
        ach_ids += [parse_achievement(m[1])[0] for m in msgs if m[0] == 0x8A]
        upd_list += [parse_room_update(m[1]) for m in msgs if m[0] == 0x86]

    check("hat_trick" in ach_ids, "ACHIEVEMENT hat_trick после 3 побед подряд (%s)" % ach_ids)
    check("first_run" in ach_ids and "first_win" in ach_ids, "first_run/first_win выданы")
    # Победитель один: комната сразу в WAITING (ждёт второго игрока).
    upd = upd_list[-1] if upd_list else None
    check(upd is not None and upd["state"] == 0 and len(upd["players"]) == 1,
          "ROOM_UPDATE: WAITING с одним игроком")

    # --- Раунд 4: настоящий — оба идут к выходу, победа выходом ---
    ally = TcpClient(tcp_port)
    ally.send(0x01, b"\x01" + put_str("Ally"))
    w_ally = parse_welcome(ally.expect(0x81)[1])
    ally.drain()
    ally.send(0x05, struct.pack("<IB", room_id, 0))
    parse_room_joined(ally.expect(0x84)[1])
    rs = parse_round_start(bob.expect(0x87)[1])
    check(rs["round"] == 4, "раунд 4: старт при появлении второго игрока")
    ua = UdpClient(udp_port)
    ua.bind_token(w_ally["token"])
    time.sleep(3.2)
    ok = drive_pair(ua, ub, rs, w_ally["cid"], w_bob["cid"])
    check(ok, "навигация BFS: игроки доведены до выхода")
    re = parse_round_end(bob.expect(0x88, timeout=20)[1])
    check(re is not None and re["winner"] in (0, 1) and re["dur"] > 2000,
          "победа выходом: winner=%s, длительность %s мс"
          % (re["winner"] if re else "?", re["dur"] if re else "?"))
    # Пауза FINISHED: STATE фазы 2 идёт, позиции заморожены.
    ub.flush()
    st2 = ub.state(timeout=2.0, phase=2)
    check(st2 is not None, "STATE фаза 2 (финиш) в паузе 5 с")

    top_path = os.path.join(data_dir, "top_scores.txt")
    top = open(top_path).read() if os.path.exists(top_path) else ""
    check("Bob 4" in top or "Bob 3" in top or "Ally 1" in top,
          "top_scores.txt: победы записаны (%r)" % top.strip())
    achs = open(os.path.join(data_dir, "achievements.txt")).read()
    check("Bob" in achs and "hat_trick" in achs, "achievements.txt: hat_trick у Боба")

    # --- Раунд 5: автоперезапуск после паузы FINISHED (те же 2 игрока) ---
    rs5 = parse_round_start(bob.expect(0x87, timeout=10)[1])
    check(rs5["round"] == 5 and rs5["bits"] != rs["bits"],
          "раунд 5: новая карта после FINISHED-паузы")
    bob.close()
    ally.close()


if __name__ == "__main__":
    sys.exit(main())
