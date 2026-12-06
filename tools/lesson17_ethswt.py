#!/usr/bin/env python3
"""
lesson17_ethswt.py - Cong cu PC cho bai 17 (EthSwt, switch mem trong MCU). Chi dung thu vien chuan.

Board (LESSON_ID 17) co switch mem 4 cong:
  P0 host  = lwIP cua board   192.168.0.110  MAC 00:80:E1:00:00:00
  P1       = cong vat ly (LAN8720A) -> day cap -> PC
  P2       = ECU ao A          192.168.0.112  MAC 02:00:00:00:00:02
  P3       = ECU ao B          192.168.0.113  MAC 02:00:00:00:00:03
ECU ao tra loi ARP, ping (ICMP echo) va UDP echo cong 7. lwIP cua board (.110) KHONG co UDP echo.

Vi du (PowerShell, trong thu muc du an):
  python tools/lesson17_ethswt.py scan             # ping .110/.112/.113, in ai tra loi + bang arp -a
  python tools/lesson17_ethswt.py echo .112 "xin chao"   # UDP echo toi ECU ao A
  python tools/lesson17_ethswt.py watch            # moi 1 s ping ca 3, in 1 dong trang thai (Ctrl+C de dung)
  python tools/lesson17_ethswt.py flood 50         # 50 datagram UDP toi .112 (de nhin bo dem tren board)

Truoc khi nap: dam bao .112 va .113 CHUA co may nao dung trong LAN (chay "scan" khi board chua nap bai 17:
neu .112/.113 tra loi thi doi L17_VECU_A_IP / L17_VECU_B_IP trong l17_ethswt.c).
Windows Firewall co the hoi quyen cho Python lan dau (can de nhan UDP tra ve).
"""
import argparse
import re
import socket
import subprocess
import sys
import time

PREFIX = "192.168.0."
HOSTS = [("board (P0 host)", PREFIX + "110"), ("ECU ao A (P2)", PREFIX + "112"), ("ECU ao B (P3)", PREFIX + "113")]
ECHO_PORT = 7


def full_ip(s):
    """'.112' hoac '112' -> 192.168.0.112; IP day du giu nguyen."""
    s = s.strip()
    if s.startswith("."):
        s = s[1:]
    if s.isdigit():
        return PREFIX + s
    return s


def ping_once(ip, timeout_ms=800):
    """Ping 1 goi bang lenh ping cua he dieu hanh. Tra ve (ok, thoi gian ms hoac None)."""
    if sys.platform.startswith("win"):
        cmd = ["ping", "-n", "1", "-w", str(timeout_ms), ip]
    else:
        cmd = ["ping", "-c", "1", "-W", str(max(1, timeout_ms // 1000)), ip]
    try:
        out = subprocess.run(cmd, capture_output=True, text=True, timeout=5).stdout
    except (subprocess.TimeoutExpired, OSError):
        return False, None
    # Windows: "Reply from 192.168.0.112: bytes=32 time<1ms TTL=64" (hoac ban tieng Viet/khac).
    # Chi tin dong co TTL= (tranh "Destination host unreachable" duoc tinh la tra loi).
    for line in out.splitlines():
        if "TTL=" in line.upper() and ip in line:
            m = re.search(r"[=<]\s*(\d+)\s*ms", line)
            return True, (int(m.group(1)) if m else None)
    return False, None


def arp_table():
    """Doc 'arp -a', tra ve dict ip -> mac (chi cac IP cua bai)."""
    try:
        out = subprocess.run(["arp", "-a"], capture_output=True, text=True, timeout=5).stdout
    except (subprocess.TimeoutExpired, OSError):
        return {}
    res = {}
    for line in out.splitlines():
        m = re.search(r"(\d+\.\d+\.\d+\.\d+)\s+([0-9a-fA-F]{2}([-:][0-9a-fA-F]{2}){5})", line)
        if m:
            res[m.group(1)] = m.group(2).lower().replace("-", ":")
    return res


def cmd_scan(_args):
    print("Ping tung dia chi (moi dia chi 1 goi):")
    for name, ip in HOSTS:
        ok, ms = ping_once(ip)
        state = ("TRA LOI" + (f" ({ms} ms)" if ms is not None else "")) if ok else "khong tra loi"
        print(f"  {ip:<15} {name:<18} {state}")
    arp = arp_table()
    print("\nBang ARP cua PC (arp -a) cho cac dia chi tren:")
    for name, ip in HOSTS:
        mac = arp.get(ip, "-")
        note = ""
        if mac.startswith("02:00:00:00:00:"):
            note = "  <- MAC 'locally administered' cua ECU ao"
        elif mac.startswith("00:80:e1"):
            note = "  <- MAC cua STM32 (board)"
        print(f"  {ip:<15} {mac:<18}{note}")
    print("\nGoi y: ca 3 IP tro toi CUNG mot day cap, nhung PC thay 3 MAC khac nhau. Switch mem tren board"
          "\nchuyen frame toi dung cong theo MAC dich (bang ARL).")


def udp_echo(ip, text, timeout=1.0):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(timeout)
    try:
        t0 = time.perf_counter()
        s.sendto(text.encode(), (ip, ECHO_PORT))
        data, addr = s.recvfrom(2048)
        return data, addr, (time.perf_counter() - t0) * 1000.0
    except socket.timeout:
        return None, None, None
    finally:
        s.close()


def cmd_echo(args):
    ip = full_ip(args.ip)
    data, addr, ms = udp_echo(ip, args.text)
    if data is None:
        print(f"Khong co tra loi tu {ip}:{ECHO_PORT} (cong P2/P3 tat? sai IP? firewall?)")
        return 1
    print(f"Tra loi tu {addr[0]}:{addr[1]} sau {ms:.1f} ms: {data!r}")
    return 0


def cmd_watch(_args):
    print("Ctrl+C de dung. Thu: l17_cmd = 1 (tat cong l17_arg) roi 2 (bat lai) va xem cot thay doi.")
    try:
        while True:
            row = []
            for name, ip in HOSTS:
                ok, _ = ping_once(ip, 500)
                row.append(f"{ip.split('.')[-1]}:{'OK ' if ok else '-- '}")
            print(time.strftime("%H:%M:%S"), "  ".join(row), flush=True)
            time.sleep(1.0)
    except KeyboardInterrupt:
        pass


def cmd_flood(args):
    ip = full_ip(args.ip)
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(0.3)
    got = 0
    for i in range(args.count):
        s.sendto(f"L17 flood {i}".encode(), (ip, ECHO_PORT))
        try:
            s.recvfrom(2048)
            got += 1
        except socket.timeout:
            pass
    s.close()
    print(f"Da gui {args.count} datagram toi {ip}:{ECHO_PORT}, nhan {got} tra loi.")


def main():
    ap = argparse.ArgumentParser(description="Bai 17: thu switch mem va 2 ECU ao tren board")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("scan", help="ping .110/.112/.113 va doc arp -a").set_defaults(fn=cmd_scan)
    p = sub.add_parser("echo", help="UDP echo (cong 7) toi 1 ECU ao")
    p.add_argument("ip", help=".112, .113 hoac IP day du")
    p.add_argument("text", nargs="?", default="xin chao ECU ao")
    p.set_defaults(fn=cmd_echo)
    sub.add_parser("watch", help="ping lien tuc ca 3 dia chi").set_defaults(fn=cmd_watch)
    p = sub.add_parser("flood", help="gui nhieu datagram UDP echo")
    p.add_argument("count", type=int, nargs="?", default=50)
    p.add_argument("--ip", default=".112")
    p.set_defaults(fn=cmd_flood)
    args = ap.parse_args()
    return args.fn(args) or 0


if __name__ == "__main__":
    sys.exit(main())
