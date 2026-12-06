#!/usr/bin/env python3
"""
lesson08_udp.py - Cong cu PC cho bai 8 va bai 9 (chi dung thu vien chuan).

  python tools/lesson08_udp.py listen
      Nghe UDP cong 50008. Moi lan ghi l08_cmd = 1, board gui 1 goi broadcast
      "AUTOSAR Eth L08 #n" tu Eth_Transmit -> script in ra.

  python tools/lesson08_udp.py send [--to 192.168.0.110] [--count 10] [--rate 5]
      Gui goi UDP toi cong 50009 cua board. Bai 8: board dem vao l08_udp_rx va chep chuoi
      vao l08_udp_text. Gui unicast can board tra loi ARP truoc (bai 8 co lam viec do).

  python tools/lesson08_udp.py send --to 255.255.255.255 --count 0 --rate 20
      Gui broadcast lien tuc (count 0 = mai mai, Ctrl+C de dung). Dung cho bai 9 de tao luu
      luong co dinh: xem l09_rx_fps khi doi toc do / power down PHY.

Windows Firewall co the hoi quyen cho Python lan dau: chon "Allow" cho mang Private.
"""
import argparse
import socket
import sys
import time

PORT_FROM_BOARD = 50008
PORT_TO_BOARD = 50009


def listen():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("", PORT_FROM_BOARD))
    print(f"Nghe UDP cong {PORT_FROM_BOARD}. Ghi l08_cmd = 1 trong debugger. Ctrl+C de dung.")
    while True:
        data, addr = s.recvfrom(2048)
        text = data.decode("ascii", errors="replace")
        print(f"{time.strftime('%H:%M:%S')}  tu {addr[0]}:{addr[1]}  {len(data)} byte  '{text}'")


def send(to, count, rate):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    if to.endswith(".255"):
        s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    n = 0
    period = 1.0 / rate if rate > 0 else 0.2
    print(f"Gui toi {to}:{PORT_TO_BOARD}, {rate} goi/giay, {'mai mai' if count == 0 else count} goi.")
    try:
        while count == 0 or n < count:
            n += 1
            msg = f"PC->board #{n}".encode("ascii")
            s.sendto(msg, (to, PORT_TO_BOARD))
            if count != 0 or n % 50 == 0:
                print(f"da gui #{n}")
            time.sleep(period)
    except KeyboardInterrupt:
        pass
    print(f"Tong cong {n} goi.")


def main():
    ap = argparse.ArgumentParser(description="Cong cu UDP cho bai 8/9")
    sub = ap.add_subparsers(dest="mode")
    sub.add_parser("listen")
    sp = sub.add_parser("send")
    sp.add_argument("--to", default="192.168.0.110")
    sp.add_argument("--count", type=int, default=10)
    sp.add_argument("--rate", type=float, default=5.0)
    a = ap.parse_args()
    if a.mode == "listen":
        try:
            listen()
        except KeyboardInterrupt:
            pass
    elif a.mode == "send":
        send(a.to, a.count, a.rate)
    else:
        ap.print_help()
        sys.exit(1)


if __name__ == "__main__":
    main()
