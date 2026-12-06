#!/usr/bin/env python3
"""
lesson16_timesync.py - Bai 16: do va dong bo dong ho PTP cua board voi dong ho PC qua UDP 30017.

Day KHONG phai gPTP (gPTP chay o Layer 2, EtherType 0x88F7, can timestamp phan cung ca hai dau).
Day la phep do "hai chieu" cung cong thuc: PC ghi t1 (gui) va t4 (nhan) bang dong ho cua PC,
board ghi t2 (nhan) va t3 (gui) bang dong ho PTP phan cung.
    delay  = ((t4 - t1) - (t3 - t2)) / 2
    offset = ((t2 - t1) + (t3 - t4)) / 2        (dong board - dong PC)

Giao thuc (big-endian), xem Ts_Recv() trong l16_nmtsyn.c:
  'Q' seq(4)        -> 'q' seq(4) t2_s(4) t2_ns(4) hw(1) t3_s(4) t3_ns(4)
  'S' offset_ns(8)  -> 's' ok(1)
  'R' ppb(4)        -> 'r' ppb(4) addend(4)

Vi du:
  python tools/lesson16_timesync.py                 # do 10 lan, in t1..t4, delay, offset
  python tools/lesson16_timesync.py --step          # nhay dong board ve gio PC (coarse)
  python tools/lesson16_timesync.py --servo         # vong dieu khien: step 1 lan, roi chinh toc do (fine)
  python tools/lesson16_timesync.py --rate 25000    # dat toc do +25 ppm bang tay
"""
import argparse
import socket
import struct
import time

PORT = 30017

# Dong ho "master" cua PC: neo vao gio he thong luc khoi dong, chay theo perf_counter (on dinh hon)
_BASE_WALL = time.time_ns()
_BASE_PERF = time.perf_counter_ns()


def master_ns():
    return _BASE_WALL + (time.perf_counter_ns() - _BASE_PERF)


class Board:
    def __init__(self, ip, timeout=0.3):
        self.addr = (ip, PORT)
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.settimeout(timeout)
        self.seq = 0

    def _xfer(self, req, want):
        self.sock.sendto(req, self.addr)
        while True:
            data, _ = self.sock.recvfrom(64)
            if data[:1] == want:
                return data

    def query(self):
        """Mot lan do. Tra ve (t1, t2, t3, t4, hw) tinh bang ns."""
        self.seq = (self.seq + 1) & 0xFFFFFFFF
        req = b"Q" + struct.pack(">I", self.seq)
        t1 = master_ns()
        self.sock.sendto(req, self.addr)
        while True:
            data, _ = self.sock.recvfrom(64)
            t4 = master_ns()
            if len(data) >= 22 and data[:1] == b"q" and struct.unpack(">I", data[1:5])[0] == self.seq:
                break
        t2s, t2n, hw, t3s, t3n = struct.unpack(">IIBII", data[5:22])
        return t1, t2s * 10**9 + t2n, t3s * 10**9 + t3n, t4, hw

    def best_of(self, n=8):
        """Lay mau co thoi gian khu hoi nho nhat: it bi Windows/lwIP lam tre nhat."""
        best = None
        for _ in range(n):
            try:
                s = self.query()
            except socket.timeout:
                continue
            rtt = (s[3] - s[0]) - (s[2] - s[1])
            if best is None or rtt < best[0]:
                best = (rtt, s)
            time.sleep(0.005)
        return None if best is None else best[1]

    def step(self, offset_ns):
        r = self._xfer(b"S" + struct.pack(">q", int(offset_ns)), b"s")
        return r[1] == 1

    def rate(self, ppb):
        r = self._xfer(b"R" + struct.pack(">i", int(ppb)), b"r")
        return struct.unpack(">iI", r[1:9])


def delay_offset(t1, t2, t3, t4):
    delay = ((t4 - t1) - (t3 - t2)) / 2
    offset = ((t2 - t1) + (t3 - t4)) / 2
    return delay, offset


def fmt_t(ns):
    return f"{ns // 10**9}.{ns % 10**9:09d}"


def cmd_measure(b, count):
    print(f"{'#':>3} {'t1 (PC)':>21} {'t2 (board)':>21} {'t3 (board)':>21} {'t4 (PC)':>21} "
          f"{'delay us':>9} {'offset ms':>14} hw")
    for i in range(count):
        s = b.best_of()
        if s is None:
            print("Khong co tra loi. Board da chay LESSON_ID 16 va co IP chua?")
            return
        t1, t2, t3, t4, hw = s
        d, o = delay_offset(t1, t2, t3, t4)
        print(f"{i:>3} {fmt_t(t1):>21} {fmt_t(t2):>21} {fmt_t(t3):>21} {fmt_t(t4):>21} "
              f"{d / 1000:9.1f} {o / 1e6:14.3f} {hw}")
        time.sleep(0.5)


def cmd_step(b):
    s = b.best_of()
    if s is None:
        print("Khong co tra loi.")
        return
    _, o = delay_offset(*s[:4])
    ok = b.step(-o)
    print(f"Offset {o / 1e6:.3f} ms -> gui lenh nhay {-o / 1e6:.3f} ms: {'OK' if ok else 'LOI'}")
    s = b.best_of()
    if s:
        print(f"Sau khi nhay: offset = {delay_offset(*s[:4])[1] / 1000:.1f} us")


def cmd_servo(b, period):
    """Vong dieu khien don gian: nhay khi lech xa, roi uoc luong do troi va chinh toc do."""
    ppb = 0
    b.rate(0)
    hist = []                     # (t giay, offset ns) ke tu lan chinh toc do cuoi
    t0 = time.monotonic()
    print("  t(s)   offset(us)  delay(us)   troi(ppb)   toc do dat(ppb)")
    while True:
        s = b.best_of()
        if s is None:
            print("mat ket noi...")
            time.sleep(period)
            continue
        d, o = delay_offset(*s[:4])
        t = time.monotonic() - t0
        if abs(o) > 2e6:
            b.step(-o)
            hist.clear()
            print(f"{t:6.1f}  lech {o / 1e6:.3f} ms -> STEP")
            time.sleep(period)
            continue
        hist.append((t, o))
        drift = float("nan")
        if len(hist) >= 5:
            n = len(hist)
            mt = sum(x for x, _ in hist) / n
            mo = sum(y for _, y in hist) / n
            den = sum((x - mt) ** 2 for x, _ in hist)
            drift = sum((x - mt) * (y - mo) for x, y in hist) / den if den else 0.0   # ns/s = ppb
            # bu phan troi con lai + keo offset ve 0 trong khoang 20 s
            ppb = int(max(-500000, min(500000, ppb - drift - o / 20)))
            b.rate(ppb)
            hist.clear()
        print(f"{t:6.1f}  {o / 1000:10.1f}  {d / 1000:9.1f}   {drift:9.1f}   {ppb:9d}")
        time.sleep(period)


def main():
    ap = argparse.ArgumentParser(description="Do / dong bo dong ho PTP cua board (bai 16)")
    ap.add_argument("--ip", default="192.168.0.110")
    ap.add_argument("--count", type=int, default=10)
    ap.add_argument("--step", action="store_true", help="nhay dong board ve gio PC")
    ap.add_argument("--servo", action="store_true", help="dong bo lien tuc (step + chinh toc do)")
    ap.add_argument("--rate", type=int, help="dat toc do (ppb) cho dong board")
    ap.add_argument("--period", type=float, default=1.0)
    a = ap.parse_args()

    b = Board(a.ip)
    try:
        if a.rate is not None:
            print("Board tra ve (ppb, addend):", b.rate(a.rate))
        elif a.step:
            cmd_step(b)
        elif a.servo:
            cmd_servo(b, a.period)
        else:
            cmd_measure(b, a.count)
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
