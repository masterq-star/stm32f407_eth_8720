#!/usr/bin/env python3
"""
lesson12_soad.py - Cong cu PC cho bai 12 (SoAd va PduR). Chi dung thu vien chuan.

Board (LESSON_ID 12) mo 2 socket connection cua SoAd:
  UDP 50012 (remote wildcard: board hoc dia chi cua ban tu datagram dau tien)
  TCP 50013 (server, 1 client)
Moi PDU co header SoAd 8 byte: PDU ID (4 byte, big endian) + do dai (4 byte, big endian).

Bang dinh tuyen tren board:
  UDP 0x100 -> ung dung tra "ECHO:..." qua UDP 0x101
  UDP 0x200 -> gateway PduR -> TCP 0x201 (can dang co ket noi TCP)
  TCP 0x300 -> ung dung tra "ECHO:..." qua TCP 0x301
  TCP 0x400 -> gateway PduR -> UDP 0x401 (board phai biet dia chi UDP cua ban)
  l12_cmd = 1 tren board -> UDP 0x500 (trang thai)

Vi du (PowerShell, trong thu muc du an):
  python tools/lesson12_soad.py udp 0x100 "xin chao"
  python tools/lesson12_soad.py tcp 0x300 "qua TCP"
  python tools/lesson12_soad.py multi          # 3 PDU trong 1 datagram, 1 PDU ID la
  python tools/lesson12_soad.py split          # 1 PDU TCP gui tung byte -> SoAd phai gom lai
  python tools/lesson12_soad.py badhdr         # do dai trong header lon hon du lieu
  python tools/lesson12_soad.py gw             # gateway UDP -> TCP va TCP -> UDP
  python tools/lesson12_soad.py monitor        # giu TCP, nghe UDP, in moi PDU nhan duoc

Cong UDP phia PC co dinh (mac dinh 50112) de board luon thay cung mot "remote": SoAd chi chap
nhan datagram tu remote da hoc (toi khi het 30 s khong nhan gi).
"""
import argparse
import select
import socket
import struct
import sys
import time

BOARD_IP = "192.168.0.110"
UDP_PORT = 50012
TCP_PORT = 50013
LOCAL_UDP_PORT = 50112


def pdu(pdu_id, data):
    """Dong goi 1 PDU: header 8 byte big endian + du lieu."""
    if isinstance(data, str):
        data = data.encode("utf-8")
    return struct.pack(">II", pdu_id, len(data)) + data


def decode(buf):
    """Tach chuoi byte thanh danh sach (id, data). Tra (list, phan du chua du 1 PDU)."""
    out = []
    pos = 0
    while len(buf) - pos >= 8:
        pid, plen = struct.unpack_from(">II", buf, pos)
        if len(buf) - pos - 8 < plen:
            break
        out.append((pid, buf[pos + 8:pos + 8 + plen]))
        pos += 8 + plen
    return out, buf[pos:]


def show(prefix, pdus):
    for pid, data in pdus:
        try:
            txt = data.decode("utf-8")
        except UnicodeDecodeError:
            txt = data.hex(" ")
        print(f"  {prefix} PDU id=0x{pid:08X} len={len(data):3d}  {txt!r}")


def udp_socket(args):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("", args.local_port))
    return s


def tcp_connect(args):
    t = socket.create_connection((args.ip, TCP_PORT), timeout=3)
    t.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    print(f"TCP: da ket noi {args.ip}:{TCP_PORT} (SoCon TCP -> ONLINE)")
    return t


def wait_rx(udp=None, tcp=None, seconds=1.0):
    """Doc moi thu nhan duoc trong 'seconds' giay tu udp va/hoac tcp, in PDU."""
    end = time.time() + seconds
    rest = b""
    socks = [x for x in (udp, tcp) if x is not None]
    got = 0
    while time.time() < end:
        r, _, _ = select.select(socks, [], [], max(0.0, end - time.time()))
        for s in r:
            if s is udp:
                data, addr = udp.recvfrom(2048)
                pdus, extra = decode(data)
                show(f"UDP<-{addr[0]}:{addr[1]}", pdus)
                if extra:
                    print(f"  UDP: {len(extra)} byte du khong thanh PDU")
                got += len(pdus)
            else:
                data = tcp.recv(2048)
                if not data:
                    print("  TCP: board dong ket noi")
                    return -1 if got == 0 else got
                pdus, rest = decode(rest + data)
                show("TCP<-", pdus)
                got += len(pdus)
    return got


def cmd_udp(args):
    u = udp_socket(args)
    d = pdu(int(args.id, 0), args.text)
    u.sendto(d, (args.ip, UDP_PORT))
    print(f"UDP->{args.ip}:{UDP_PORT} {len(d)} byte: {d.hex(' ')}")
    if wait_rx(udp=u, seconds=args.wait) == 0:
        print("  (khong co tra loi: SoCon UDP co ONLINE voi remote khac? PDU ID co trong bang?)")


def cmd_tcp(args):
    t = tcp_connect(args)
    time.sleep(0.2)
    d = pdu(int(args.id, 0), args.text)
    t.sendall(d)
    print(f"TCP-> {len(d)} byte: {d.hex(' ')}")
    wait_rx(tcp=t, seconds=args.wait)
    t.close()


def cmd_multi(args):
    u = udp_socket(args)
    d = pdu(0x100, "PDU 1") + pdu(0x999, "ID la, SoAd bo") + pdu(0x100, "PDU 3")
    u.sendto(d, (args.ip, UDP_PORT))
    print(f"UDP-> 1 datagram {len(d)} byte chua 3 PDU (0x100, 0x999, 0x100)")
    print("  Mong doi: 2 tra loi ECHO, l12_soad_unknown tang 1")
    wait_rx(udp=u, seconds=args.wait)


def cmd_split(args):
    t = tcp_connect(args)
    time.sleep(0.2)
    d = pdu(0x300, "gui tung byte, SoAd gom lai")
    print(f"TCP-> {len(d)} byte, moi lan 1 byte, cach {args.gap} s")
    for b in d:
        t.send(bytes([b]))
        time.sleep(args.gap)
    print("  Mong doi: 1 tra loi ECHO; l12_soad_tcp_seg tang khoang bang so byte")
    wait_rx(tcp=t, seconds=args.wait)
    t.close()


def cmd_badhdr(args):
    u = udp_socket(args)
    d = struct.pack(">II", 0x100, 50) + b"chi co 10 B"
    u.sendto(d, (args.ip, UDP_PORT))
    print("UDP-> header noi len = 50 nhung chi co 11 byte du lieu")
    print("  Mong doi: khong tra loi, l12_soad_hdr_err tang 1")
    wait_rx(udp=u, seconds=args.wait)


def cmd_gw(args):
    u = udp_socket(args)
    t = tcp_connect(args)
    time.sleep(0.3)
    # Buoc 0: cho board hoc dia chi UDP cua minh (SoCon UDP RECONNECT -> ONLINE)
    u.sendto(pdu(0x100, "hello"), (args.ip, UDP_PORT))
    wait_rx(udp=u, tcp=t, seconds=0.5)
    print("\n1) UDP 0x200 -> PduR gateway -> TCP 0x201")
    u.sendto(pdu(0x200, "di vao UDP, ra TCP"), (args.ip, UDP_PORT))
    wait_rx(udp=u, tcp=t, seconds=args.wait)
    print("\n2) TCP 0x400 -> PduR gateway -> UDP 0x401")
    t.sendall(pdu(0x400, "di vao TCP, ra UDP"))
    wait_rx(udp=u, tcp=t, seconds=args.wait)
    t.close()


def cmd_monitor(args):
    u = udp_socket(args)
    t = None
    try:
        t = tcp_connect(args)
    except OSError as e:
        print(f"TCP: khong ket noi duoc ({e}); chi nghe UDP")
    u.sendto(pdu(0x100, "monitor"), (args.ip, UDP_PORT))
    print("Dang nghe (Ctrl+C de dung). Tren board: l12_cmd = 1 hoac l12_auto_status = 1")
    try:
        while True:
            if t is not None:
                if wait_rx(udp=u, tcp=t, seconds=5.0) < 0:
                    t.close()                                   # board dong TCP (vi du l12_cmd = 2)
                    t = None
                    print("  (tiep tuc chi nghe UDP; chay lai monitor de ket noi TCP lai)")
            else:
                wait_rx(udp=u, seconds=5.0)
            # giu SoCon UDP ONLINE (alive supervision 30 s tren board)
            u.sendto(pdu(0x100, "keepalive"), (args.ip, UDP_PORT))
    except KeyboardInterrupt:
        pass


def main():
    ap = argparse.ArgumentParser(description="Cong cu PC cho bai 12: SoAd + PduR")
    ap.add_argument("--ip", default=BOARD_IP)
    ap.add_argument("--local-port", type=int, default=LOCAL_UDP_PORT, help="cong UDP phia PC")
    ap.add_argument("--wait", type=float, default=1.0, help="thoi gian cho tra loi (s)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("udp", help="gui 1 PDU qua UDP 50012")
    p.add_argument("id")
    p.add_argument("text")
    p = sub.add_parser("tcp", help="gui 1 PDU qua TCP 50013")
    p.add_argument("id")
    p.add_argument("text")
    sub.add_parser("multi", help="nhieu PDU trong 1 datagram")
    p = sub.add_parser("split", help="1 PDU TCP gui tung byte")
    p.add_argument("--gap", type=float, default=0.05)
    sub.add_parser("badhdr", help="header co do dai sai")
    sub.add_parser("gw", help="thu 2 duong gateway")
    sub.add_parser("monitor", help="nghe moi PDU tu board")
    args = ap.parse_args()
    handlers = {"udp": cmd_udp, "tcp": cmd_tcp, "multi": cmd_multi, "split": cmd_split,
                "badhdr": cmd_badhdr, "gw": cmd_gw, "monitor": cmd_monitor}
    try:
        handlers[args.cmd](args)
    except (socket.timeout, ConnectionRefusedError, OSError) as e:
        print(f"Loi mang: {e}")
        sys.exit(1)


if __name__ == "__main__":
    main()
