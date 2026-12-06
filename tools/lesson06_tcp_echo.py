#!/usr/bin/env python3
"""
Bai 06 - Kiem tra TCP echo server tren board (cong 5001).

Che do:
  echo    (mac dinh) gui N thong diep, doc lai du so byte, so sanh noi dung, do RTT.
  stream  gui lien tuc trong --seconds giay, dong thoi doc echo ve: do thong luong 2 chieu.
  send    chi gui, khong doc (dung duoc ca khi chua lam TODO 6.4: board dang "nuot" du lieu).

Tuy chon dong ket noi:
  --hold S   giu ket noi them S giay truoc khi dong (de xem l06_tcp_state = 4 ESTABLISHED)
  --rst      dong bang RST thay vi FIN (SO_LINGER = 0) -> board goi TcpErr
  --no-close khong dong, cho board dong truoc (dung voi l06_cmd = 1)

Vi du (Windows):
    python tools/lesson06_tcp_echo.py 192.168.0.110
    python tools/lesson06_tcp_echo.py 192.168.0.110 -n 200 --size 1000
    python tools/lesson06_tcp_echo.py 192.168.0.110 --mode stream --seconds 5
    python tools/lesson06_tcp_echo.py 192.168.0.110 --mode send --seconds 3
    python tools/lesson06_tcp_echo.py 192.168.0.110 --hold 30
"""
import argparse
import select
import socket
import statistics
import struct
import sys
import threading
import time


def recv_exact(s, n):
    buf = bytearray()
    while len(buf) < n:
        chunk = s.recv(n - len(buf))
        if not chunk:
            raise ConnectionError("board dong ket noi khi moi nhan %d/%d byte" % (len(buf), n))
        buf += chunk
    return bytes(buf)


def make_msg(i, size):
    head = struct.pack("!I", i)
    body = bytes(((i + k) * 13) & 0xFF for k in range(size - 4))
    return head + body


def mode_echo(s, a):
    rtts = []
    errors = 0
    for i in range(a.count):
        msg = make_msg(i, a.size)
        t = time.perf_counter()
        s.sendall(msg)
        back = recv_exact(s, len(msg))
        rtts.append((time.perf_counter() - t) * 1000.0)
        if back != msg:
            errors += 1
        if a.verbose:
            print("  #%-4d %5d byte  rtt=%.3f ms %s" % (i, len(msg), rtts[-1], "" if back == msg else "SAI NOI DUNG"))
    print("  %d thong diep x %d byte, sai noi dung: %d" % (a.count, a.size, errors))
    print("  RTT ms: min %.3f  avg %.3f  max %.3f  median %.3f" %
          (min(rtts), statistics.mean(rtts), max(rtts), statistics.median(rtts)))
    if a.size > 536:
        print("  (size > 536 = TCP_MSS cua board: moi thong diep di thanh nhieu segment)")


def mode_stream(s, a, read_back):
    total_tx = 0
    total_rx = 0
    stop = threading.Event()

    def reader():
        nonlocal total_rx
        while not stop.is_set():
            # select thay vi settimeout: timeout cua socket dung chung cho ca sendall o luong chinh
            r, _, _ = select.select([s], [], [], 0.5)
            if not r:
                continue
            try:
                d = s.recv(65536)
            except OSError:
                return
            if not d:
                return
            total_rx += len(d)

    th = None
    if read_back:
        th = threading.Thread(target=reader, daemon=True)
        th.start()
    block = bytes(i & 0xFF for i in range(a.size))
    t0 = time.perf_counter()
    while time.perf_counter() - t0 < a.seconds:
        s.sendall(block)
        total_tx += len(block)
    t_send = time.perf_counter() - t0
    if read_back:
        # cho echo cuoi cung ve
        end = time.perf_counter() + 2.0
        while total_rx < total_tx and time.perf_counter() < end:
            time.sleep(0.05)
        stop.set()
        th.join(1.0)
    el = time.perf_counter() - t0
    print("  gui %d byte trong %.2f s = %.1f kB/s" % (total_tx, t_send, total_tx / 1000.0 / t_send))
    if read_back:
        print("  nhan lai %d byte trong %.2f s = %.1f kB/s %s" %
              (total_rx, el, total_rx / 1000.0 / el, "(du)" if total_rx == total_tx else "(THIEU %d)" % (total_tx - total_rx)))


def main():
    ap = argparse.ArgumentParser(description="TCP echo / throughput test cho bai 06")
    ap.add_argument("ip")
    ap.add_argument("--port", type=int, default=5001)
    ap.add_argument("--mode", choices=["echo", "stream", "send"], default="echo")
    ap.add_argument("-n", "--count", type=int, default=50, help="so thong diep (che do echo)")
    ap.add_argument("--size", type=int, default=100, help="byte moi thong diep / moi lan send")
    ap.add_argument("--seconds", type=float, default=5.0, help="thoi gian (stream/send)")
    ap.add_argument("--hold", type=float, default=0.0, help="giu ket noi them S giay truoc khi dong")
    ap.add_argument("--rst", action="store_true", help="dong bang RST")
    ap.add_argument("--no-close", action="store_true", help="khong dong, cho board dong (Ctrl+C de thoat)")
    ap.add_argument("-v", "--verbose", action="store_true")
    a = ap.parse_args()
    a.size = max(4, a.size)

    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    s.settimeout(5.0)
    t = time.perf_counter()
    try:
        s.connect((a.ip, a.port))
    except OSError as e:
        print("! Khong ket noi duoc %s:%d: %s" % (a.ip, a.port, e))
        print("  Kiem tra LESSON_ID = 6, l06_init_ok = 3, ping board.")
        return 1
    print("Ket noi %s:%d sau %.2f ms (3-way handshake)  cong PC = %d" %
          (a.ip, a.port, (time.perf_counter() - t) * 1000.0, s.getsockname()[1]))

    try:
        if a.mode == "echo":
            mode_echo(s, a)
        elif a.mode == "stream":
            mode_stream(s, a, read_back=True)
        else:
            mode_stream(s, a, read_back=False)
    except (ConnectionError, socket.timeout, OSError) as e:
        print("! Loi:", e)
        if a.mode == "echo":
            print("  Neu chua lam TODO 6.4 (a) thi board khong echo: dung --mode send.")

    if a.hold > 0:
        print("Giu ket noi %.0f s (xem l06_tcp_state) ..." % a.hold)
        time.sleep(a.hold)

    if a.no_close:
        print("Cho board dong ket noi (ghi l06_cmd = 1). Ctrl+C de thoat.")
        s.settimeout(None)
        try:
            while True:
                d = s.recv(4096)
                if not d:
                    print("Nhan FIN tu board (recv tra ve 0 byte). PC dong lai.")
                    break
        except KeyboardInterrupt:
            pass
        except OSError as e:
            print("Ket noi ket thuc:", e)

    if a.rst:
        # SO_LINGER {on=1, linger=0}: close() gui RST ngay, khong qua FIN/TIME_WAIT
        s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
        print("Dong bang RST.")
    else:
        print("Dong bang FIN.")
    s.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
