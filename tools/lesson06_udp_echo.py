#!/usr/bin/env python3
"""
Bai 06 - Kiem tra UDP echo server tren board (cong 5000).

Gui N datagram, moi goi mang so thu tu, cho goi echo ve va do RTT (round-trip time).
Chi dung thu vien chuan Python 3.

Vi du (Windows):
    python tools/lesson06_udp_echo.py 192.168.0.110
    python tools/lesson06_udp_echo.py 192.168.0.110 -n 1000 --size 512 --interval 0.005
    python tools/lesson06_udp_echo.py 192.168.0.110 -n 50 -v

Che do --cmd (bai tap code 6.k6): gui lenh van ban toi UDP command server cong 5002 va kiem tra tra loi.
    python tools/lesson06_udp_echo.py 192.168.0.110 --cmd
    python tools/lesson06_udp_echo.py 192.168.0.110 --cmd -n 200 -v
"""
import argparse
import socket
import statistics
import struct
import sys
import time

MAGIC = b"L6"          # 2 byte danh dau
HDR = struct.Struct("!2sIQ")  # magic, seq (u32), thoi diem gui (ns, u64) = 14 byte

# Lenh cho che do --cmd (xoay vong). Dap an tinh bang cmd_expect(), cung luat voi Ex_CmdParse tren board.
CMDS = [b"PING", b"ECHO hello STM32", b"ADD 2 40", b"ADD 999999999 1\n", b"ping", b"ADD 5",
        b"ECHO ", b"PING\r\n", b"ADD 12 x", b"ECHO lwIP raw API"]


def cmd_expect(req):
    """Mo phong Ex_CmdParse: tra ve bytes tra loi."""
    s = req
    if s.endswith(b"\r\n"):
        s = s[:-2]
    elif s.endswith(b"\n"):
        s = s[:-1]

    def isnum(t):
        return 1 <= len(t) <= 9 and all(48 <= c <= 57 for c in t)

    if s == b"PING":
        return b"PONG"
    if s.startswith(b"ECHO ") and len(s) > 5:
        return s[5:]
    if s.startswith(b"ADD "):
        parts = s[4:].split(b" ")
        if len(parts) == 2 and isnum(parts[0]) and isnum(parts[1]):
            return str(int(parts[0]) + int(parts[1])).encode()
    return b"ERR"


def run_cmd(a):
    port = a.port if a.port != 5000 else 5002
    n = a.count if a.count is not None else 60
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(a.timeout)
    ok = wrong = lost = todo = 0
    print("UDP command -> %s:%d, %d lenh" % (a.ip, port, n))
    for i in range(n):
        req = CMDS[i % len(CMDS)]
        exp = cmd_expect(req)
        try:
            s.sendto(req, (a.ip, port))
            data, _ = s.recvfrom(2048)
        except socket.timeout:
            lost += 1
            print("  #%-3d %-22r -> (khong tra loi)" % (i, req))
            continue
        except ConnectionResetError:
            print("! ICMP port unreachable: board khong nghe cong %d? (LESSON_ID 6?)" % port)
            return 1
        if data == b"TODO":
            todo += 1
        elif data == exp:
            ok += 1
        else:
            wrong += 1
        if a.verbose or (data != exp and data != b"TODO"):
            print("  #%-3d %-22r -> %-20r %s" % (i, req, data, "dung" if data == exp else ("TODO" if data == b"TODO" else "SAI, mong doi %r" % exp)))
        time.sleep(a.interval)
    s.close()
    print("\nKet qua: dung %d, sai %d, khong tra loi %d, 'TODO' %d" % (ok, wrong, lost, todo))
    if todo:
        print("  Board tra 'TODO': Ex_UdpCmdServe chua viet.")
    if lost:
        print("  Mat tra loi giua chung thuong la ro pbuf tra loi (heap MEM_SIZE can) hoac ro p (RX_POOL can).")
    print("  Xem l06_ex[5], l06_ex_cmd_ok, l06_ex_cmd_note tren board.")
    return 0 if (ok == n) else 1


def main():
    ap = argparse.ArgumentParser(description="UDP echo test cho bai 06")
    ap.add_argument("ip", help="IP cua board, vi du 192.168.0.110")
    ap.add_argument("--port", type=int, default=5000)
    ap.add_argument("-n", "--count", type=int, default=None, help="so goi gui (mac dinh 100, voi --cmd la 60)")
    ap.add_argument("--size", type=int, default=64, help="kich thuoc payload UDP, byte (14..1472)")
    ap.add_argument("--interval", type=float, default=0.02, help="khoang cach giua 2 goi, giay")
    ap.add_argument("--timeout", type=float, default=1.0, help="cho goi cuoi bao lau, giay")
    ap.add_argument("-v", "--verbose", action="store_true", help="in tung goi")
    ap.add_argument("--cmd", action="store_true", help="bai tap 6.k6: gui lenh van ban toi cong 5002")
    a = ap.parse_args()
    if a.cmd:
        return run_cmd(a)
    if a.count is None:
        a.count = 100

    size = max(HDR.size, min(a.size, 1472))   # 1472 = 1500 - 20 (IP) - 8 (UDP): khong bi phan manh
    pad = bytes((i * 7) & 0xFF for i in range(size - HDR.size))

    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setblocking(False)
    dst = (a.ip, a.port)

    sent_at = {}      # seq -> perf_counter_ns luc gui
    rtts = {}         # seq -> rtt (ms)
    bad = dup = 0

    def drain():
        nonlocal bad, dup
        while True:
            try:
                data, src = s.recvfrom(2048)
            except (BlockingIOError, InterruptedError):
                return
            except ConnectionResetError:
                # Windows: ICMP "port unreachable" -> board chua mo cong / sai LESSON_ID
                print("! ICMP port unreachable: board khong nghe cong %d?" % a.port)
                return
            now = time.perf_counter_ns()
            if len(data) < HDR.size or data[:2] != MAGIC or len(data) != size:
                bad += 1
                continue
            _, seq, _ = HDR.unpack_from(data)
            if seq in rtts:
                dup += 1
                continue
            if seq in sent_at:
                rtts[seq] = (now - sent_at[seq]) / 1e6
                if a.verbose:
                    print("  seq=%-5d %4d byte  rtt=%.3f ms" % (seq, len(data), rtts[seq]))

    print("UDP echo -> %s:%d  %d goi x %d byte, cach nhau %.3f s" % (a.ip, a.port, a.count, size, a.interval))
    t0 = time.perf_counter()
    for seq in range(a.count):
        t = time.perf_counter_ns()
        pkt = HDR.pack(MAGIC, seq, t) + pad
        sent_at[seq] = t
        try:
            s.sendto(pkt, dst)
        except OSError as e:
            print("! sendto loi:", e)
        # cho toi luc gui goi tiep, trong luc do nhan echo
        deadline = time.perf_counter() + a.interval
        while time.perf_counter() < deadline:
            drain()
            time.sleep(0.0005)
    end = time.perf_counter() + a.timeout
    while time.perf_counter() < end and len(rtts) < a.count:
        drain()
        time.sleep(0.001)
    elapsed = time.perf_counter() - t0
    s.close()

    got = len(rtts)
    lost = [q for q in range(a.count) if q not in rtts]
    print("\nKet qua:")
    print("  gui %d, nhan %d, mat %d (%.1f %%), goi la %d, trung %d" %
          (a.count, got, len(lost), 100.0 * len(lost) / max(1, a.count), bad, dup))
    if lost:
        show = ", ".join(str(q) for q in lost[:20]) + (" ..." if len(lost) > 20 else "")
        print("  seq bi mat:", show)
    if got:
        v = list(rtts.values())
        print("  RTT ms: min %.3f  avg %.3f  max %.3f  stdev %.3f  median %.3f" %
              (min(v), statistics.mean(v), max(v), statistics.pstdev(v), statistics.median(v)))
    print("  thoi gian %.2f s, luu luong gui ~%.1f kbit/s (chi payload UDP)" %
          (elapsed, a.count * size * 8 / 1000.0 / max(elapsed, 1e-9)))
    return 0 if got else 1


if __name__ == "__main__":
    sys.exit(main())
