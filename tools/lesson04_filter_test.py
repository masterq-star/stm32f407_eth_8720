#!/usr/bin/env python3
"""
lesson04_filter_test.py - Bai 04: gui UDP toi board theo 3 kieu dia chi de thay bo loc MAC lam viec.

Board (LESSON_ID 4) mo UDP port 40004 va tra loi moi goi no nhan duoc bang mot dong "L04 n=... dst=uc|bc|mc ...".
Goi nao bi bo loc MAC chan thi khong co tra loi.

Cach dung (Windows, Python 3, chi thu vien chuan):
    python tools/lesson04_filter_test.py all
    python tools/lesson04_filter_test.py unicast   -n 10
    python tools/lesson04_filter_test.py broadcast --bcast 192.168.0.255
    python tools/lesson04_filter_test.py multicast --group 239.1.2.3 --iface 192.168.0.100
    python tools/lesson04_filter_test.py badsum    (can chay cmd/PowerShell "Run as administrator")

--iface: IP cua card mang PC dang noi voi board (xem ipconfig). Nen dat khi PC co nhieu card mang
(Wi-Fi + Ethernet, VirtualBox, WSL...), neu khong goi multicast/broadcast co the di ra card khac.
"""
import argparse
import socket
import struct
import time

BOARD_IP = "192.168.0.110"
PORT = 40004


def local_ip_towards(dst):
    """Lay IP nguon ma Windows se dung de toi dst (khong gui goi nao)."""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect((dst, PORT))
        return s.getsockname()[0]
    finally:
        s.close()


def make_socket(iface, timeout):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 1)
    if iface:
        s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(iface))
    s.bind((iface or "", 0))
    s.settimeout(timeout)
    return s


def wait_replies(sock, deadline):
    got = []
    while True:
        left = deadline - time.time()
        if left <= 0:
            return got
        sock.settimeout(left)
        try:
            data, addr = sock.recvfrom(512)
        except socket.timeout:
            return got
        except ConnectionResetError:
            # Windows bao loi nay khi nhan ICMP port unreachable cua goi truoc: bo qua
            continue
        got.append((addr[0], data.decode(errors="replace").strip()))


def run_mode(name, dst, args):
    sock = make_socket(args.iface, args.timeout)
    ok = 0
    print(f"\n== {name}: gui {args.n} goi toi {dst}:{args.port} ==")
    for i in range(args.n):
        msg = f"lesson04 {name} #{i}".encode()
        try:
            sock.sendto(msg, (dst, args.port))
        except OSError as e:
            print(f"  [{i}] loi gui: {e}")
            continue
        replies = wait_replies(sock, time.time() + args.timeout)
        if replies:
            ok += 1
            for ip, txt in replies:
                print(f"  [{i}] tra loi tu {ip}: {txt}")
        else:
            print(f"  [{i}] khong co tra loi (bi bo loc MAC chan, hoac lwIP bo goi)")
        time.sleep(args.interval)
    sock.close()
    return ok


def inet_checksum(data):
    if len(data) % 2:
        data += b"\0"
    s = sum(struct.unpack("!%dH" % (len(data) // 2), data))
    while s >> 16:
        s = (s & 0xFFFF) + (s >> 16)
    return (~s) & 0xFFFF


def run_badsum(args):
    """Gui UDP co checksum SAI bang raw socket (can quyen Administrator tren Windows)."""
    src_ip = args.iface or local_ip_towards(args.ip)
    rx = make_socket(args.iface, args.timeout)          # socket thuong de nhan tra loi
    src_port = rx.getsockname()[1]
    try:
        raw = socket.socket(socket.AF_INET, socket.SOCK_RAW, socket.IPPROTO_UDP)
    except OSError as e:
        print("Khong mo duoc raw socket:", e)
        print("Hay mo cmd/PowerShell bang 'Run as administrator' roi chay lai.")
        return 0
    ok = 0
    print(f"\n== badsum: {args.n} goi UDP checksum SAI tu {src_ip}:{src_port} toi {args.ip}:{args.port} ==")
    for i in range(args.n):
        payload = f"lesson04 badsum #{i}".encode()
        ulen = 8 + len(payload)
        hdr0 = struct.pack("!HHHH", src_port, args.port, ulen, 0)
        pseudo = socket.inet_aton(src_ip) + socket.inet_aton(args.ip) + struct.pack("!BBH", 0, 17, ulen)
        good = inet_checksum(pseudo + hdr0 + payload) or 0xFFFF
        bad = (good ^ 0x00FF) or 0x1234                   # chac chan khac gia tri dung va khac 0
        pkt = struct.pack("!HHHH", src_port, args.port, ulen, bad) + payload
        try:
            raw.sendto(pkt, (args.ip, 0))
        except OSError as e:
            print(f"  [{i}] loi gui raw: {e}")
            continue
        replies = wait_replies(rx, time.time() + args.timeout)
        if replies:
            ok += 1
            for ip, txt in replies:
                print(f"  [{i}] checksum dung la 0x{good:04X}, da gui 0x{bad:04X} -> BOARD VAN TRA LOI: {txt}")
        else:
            print(f"  [{i}] checksum dung la 0x{good:04X}, da gui 0x{bad:04X} -> khong tra loi (goi hong bi loai)")
        time.sleep(args.interval)
    raw.close()
    rx.close()
    print("Luu y: neu l04_udp_bad_sw tren board khong tang ca khi IPCO = 0, co the Windows hoac card mang"
          " da sua checksum truoc khi gui; ket qua nay khi do khong ket luan duoc.")
    return ok


def main():
    ap = argparse.ArgumentParser(description="Bai 04: thu bo loc MAC va checksum offload cua board")
    ap.add_argument("mode", choices=["unicast", "broadcast", "multicast", "all", "badsum"])
    ap.add_argument("--ip", default=BOARD_IP, help="IP cua board (mac dinh %(default)s)")
    ap.add_argument("--port", type=int, default=PORT)
    ap.add_argument("--group", default="239.1.2.3", help="nhom multicast (mac dinh %(default)s)")
    ap.add_argument("--bcast", default=None, help="dia chi broadcast (mac dinh: x.y.z.255 theo --ip)")
    ap.add_argument("--iface", default=None, help="IP card mang cua PC noi voi board")
    ap.add_argument("-n", type=int, default=5, help="so goi moi kieu")
    ap.add_argument("--interval", type=float, default=0.3, help="nghi giua 2 goi (giay)")
    ap.add_argument("--timeout", type=float, default=0.8, help="cho tra loi (giay)")
    args = ap.parse_args()

    bcast = args.bcast or ".".join(args.ip.split(".")[:3] + ["255"])
    plan = {
        "unicast": [("unicast", args.ip)],
        "broadcast": [("broadcast", bcast)],
        "multicast": [("multicast", args.group)],
        "all": [("unicast", args.ip), ("broadcast", bcast), ("multicast", args.group)],
    }
    if args.mode == "badsum":
        run_badsum(args)
        return
    result = [(name, run_mode(name, dst, args)) for name, dst in plan[args.mode]]
    print("\nTong ket (so goi co tra loi / so goi gui):")
    for name, ok in result:
        print(f"  {name:10s} {ok}/{args.n}")


if __name__ == "__main__":
    main()
