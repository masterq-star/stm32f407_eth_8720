#!/usr/bin/env python3
"""
lesson15_doip_tester.py - Tester DoIP (ISO 13400-2) toi gian cho Bai 15. Chi dung thu vien chuan.

Vi du (Windows, cung mang voi board 192.168.0.110):
  python tools/lesson15_doip_tester.py discover                 # broadcast vehicle identification request
  python tools/lesson15_doip_tester.py discover --ip 192.168.0.110
  python tools/lesson15_doip_tester.py listen                   # nghe vehicle announcement (reset board de thay)
  python tools/lesson15_doip_tester.py status --ip 192.168.0.110   # power mode (0x4003) + entity status (0x4001)
  python tools/lesson15_doip_tester.py uds --ip 192.168.0.110 22F190 22F18C 1003 2E010111223344 220101
  python tools/lesson15_doip_tester.py uds --hold 30            # giu ket noi, tu tra loi alive check (l15_cmd = 2)
  python tools/lesson15_doip_tester.py uds --hold 30 --ignore-alive   # khong tra loi -> board dong socket
  python tools/lesson15_doip_tester.py raw --ip 192.168.0.110 02FD000500000007   # gui byte TCP tuy y (thu loi header)

Mac dinh tester SA = 0x0E80, ECU TA = 0x1001.
"""
import argparse
import socket
import struct
import sys
import time

DOIP_PORT = 13400
VER = 0x02

PT_NAMES = {
    0x0000: "Generic DoIP header NACK",
    0x0001: "Vehicle identification request",
    0x0002: "Vehicle identification request (EID)",
    0x0003: "Vehicle identification request (VIN)",
    0x0004: "Vehicle announcement / identification response",
    0x0005: "Routing activation request",
    0x0006: "Routing activation response",
    0x0007: "Alive check request",
    0x0008: "Alive check response",
    0x4001: "DoIP entity status request",
    0x4002: "DoIP entity status response",
    0x4003: "Diagnostic power mode information request",
    0x4004: "Diagnostic power mode information response",
    0x8001: "Diagnostic message",
    0x8002: "Diagnostic message positive ACK",
    0x8003: "Diagnostic message negative ACK",
}
GNACK = {0x00: "incorrect pattern format", 0x01: "unknown payload type", 0x02: "message too large",
         0x03: "out of memory", 0x04: "invalid payload length"}
RA_CODES = {0x00: "denied: unknown source address", 0x01: "denied: all sockets registered and active",
            0x02: "denied: SA differs from the one already activated on this socket",
            0x03: "denied: SA already registered on another socket", 0x04: "denied: missing authentication",
            0x05: "denied: rejected confirmation", 0x06: "denied: unsupported routing activation type",
            0x10: "routing successfully activated", 0x11: "will be activated, confirmation required"}
DNACK = {0x02: "invalid source address", 0x03: "unknown target address", 0x04: "diagnostic message too large",
         0x05: "out of memory", 0x06: "target unreachable", 0x07: "unknown network", 0x08: "transport protocol error"}
NRC = {0x10: "generalReject", 0x11: "serviceNotSupported", 0x12: "subFunctionNotSupported",
       0x13: "incorrectMessageLengthOrInvalidFormat", 0x14: "responseTooLong", 0x22: "conditionsNotCorrect",
       0x24: "requestSequenceError", 0x31: "requestOutOfRange", 0x33: "securityAccessDenied",
       0x35: "invalidKey", 0x72: "generalProgrammingFailure", 0x78: "requestCorrectlyReceived-ResponsePending",
       0x7E: "subFunctionNotSupportedInActiveSession", 0x7F: "serviceNotSupportedInActiveSession"}
DID_NAMES = {0xF190: "VIN", 0xF18C: "ECUSerialNumber", 0xF186: "ActiveDiagnosticSession",
             0x0100: "bo dem diag message (board)", 0x0101: "du lieu nguoi dung (board)"}


def hexs(b):
    return " ".join(f"{x:02X}" for x in b)


def build(ptype, payload=b"", ver=VER):
    return struct.pack(">BBHI", ver, ver ^ 0xFF, ptype, len(payload)) + payload


def parse_header(b):
    ver, inv, ptype, plen = struct.unpack(">BBHI", b[:8])
    return ver, inv, ptype, plen


def decode_uds(data, req=None):
    if not data:
        return "(rong)"
    sid = data[0]
    if sid == 0x7F and len(data) >= 3:
        return f"NEGATIVE: SID 0x{data[1]:02X}, NRC 0x{data[2]:02X} {NRC.get(data[2], '?')}"
    if sid == 0x50 and len(data) >= 6:
        p2, p2s = struct.unpack(">HH", data[2:6])
        return f"POSITIVE DiagnosticSessionControl: session 0x{data[1]:02X}, P2={p2} ms, P2*={p2s * 10} ms"
    if sid == 0x7E:
        return "POSITIVE TesterPresent"
    if sid == 0x6E and len(data) >= 3:
        return f"POSITIVE WriteDataByIdentifier: DID 0x{data[1]:02X}{data[2]:02X}"
    if sid == 0x62:
        # do dai du lieu cua cac DID ma board ho tro (UDS khong ghi do dai trong response)
        out, i = [], 1
        lens = {0xF190: 17, 0xF18C: 14, 0x0100: 4, 0x0101: 4, 0xF186: 1}
        while i + 2 <= len(data):
            did = int.from_bytes(data[i:i + 2], "big")
            n = lens.get(did)
            if n is None:  # khong biet do dai: lay het phan con lai
                n = len(data) - i - 2
            val = data[i + 2:i + 2 + n]
            txt = val.decode("ascii", "replace") if all(32 <= c < 127 for c in val) and n > 4 else ""
            num = f" = {int.from_bytes(val, 'big')}" if n in (1, 2, 4) else ""
            quoted = '  "' + txt + '"' if txt else ""
            out.append(f"DID 0x{did:04X} ({DID_NAMES.get(did, '?')}): {hexs(val)}{num}{quoted}")
            i += 2 + n
        return "POSITIVE ReadDataByIdentifier:\n      " + "\n      ".join(out)
    return f"POSITIVE SID 0x{sid:02X} (= 0x{sid - 0x40:02X} + 0x40)"


def describe(msg, req=None):
    ver, inv, ptype, plen = parse_header(msg)
    p = msg[8:8 + plen]
    head = f"[{PT_NAMES.get(ptype, 'unknown')} 0x{ptype:04X}] ver=0x{ver:02X} inv=0x{inv:02X} len={plen}"
    if ptype == 0x0000 and p:
        return head + f" -> NACK 0x{p[0]:02X} {GNACK.get(p[0], '?')}"
    if ptype == 0x0004 and len(p) >= 32:
        vin = p[0:17].decode("ascii", "replace")
        la = int.from_bytes(p[17:19], "big")
        eid = ":".join(f"{x:02X}" for x in p[19:25])
        gid = ":".join(f"{x:02X}" for x in p[25:31])
        extra = f", sync=0x{p[32]:02X}" if len(p) >= 33 else ""
        return head + f"\n      VIN={vin} LA=0x{la:04X} EID={eid} GID={gid} further_action=0x{p[31]:02X}{extra}"
    if ptype == 0x0006 and len(p) >= 9:
        t, e, c = struct.unpack(">HHB", p[:5])
        return head + f" -> tester 0x{t:04X}, entity 0x{e:04X}, code 0x{c:02X} {RA_CODES.get(c, '?')}"
    if ptype == 0x8002 and len(p) >= 5:
        s, t, c = struct.unpack(">HHB", p[:5])
        return head + f" -> SA 0x{s:04X} TA 0x{t:04X} ACK 0x{c:02X}"
    if ptype == 0x8003 and len(p) >= 5:
        s, t, c = struct.unpack(">HHB", p[:5])
        return head + f" -> SA 0x{s:04X} TA 0x{t:04X} NACK 0x{c:02X} {DNACK.get(c, '?')}"
    if ptype == 0x8001 and len(p) >= 4:
        s, t = struct.unpack(">HH", p[:4])
        return head + f" SA 0x{s:04X} TA 0x{t:04X} UDS: {hexs(p[4:])}\n      {decode_uds(p[4:], req)}"
    if ptype == 0x4004 and p:
        return head + f" -> power mode 0x{p[0]:02X} " + {0: "not ready", 1: "ready", 2: "not supported"}.get(p[0], "?")
    if ptype == 0x4002 and len(p) >= 3:
        s = f" -> node type 0x{p[0]:02X}, max sockets {p[1]}, open sockets {p[2]}"
        if len(p) >= 7:
            s += f", max data size {int.from_bytes(p[3:7], 'big')}"
        return head + s
    return head + (f" payload: {hexs(p)}" if p else "")


# ---------------- UDP ----------------
def udp_socket(bind_port=0):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    s.bind(("", bind_port))
    return s


def cmd_discover(a):
    s = udp_socket()
    s.settimeout(0.3)
    dst = a.ip or "255.255.255.255"
    if a.vin:
        msg = build(0x0003, a.vin.encode("ascii"), ver=0xFF)
    elif a.eid:
        msg = build(0x0002, bytes.fromhex(a.eid.replace(":", "")), ver=0xFF)
    else:
        msg = build(0x0001, ver=0xFF)   # 0xFF: version mac dinh cho vehicle identification request
    print(f"-> {dst}:{DOIP_PORT}  {hexs(msg)}")
    s.sendto(msg, (dst, DOIP_PORT))
    t_end = time.time() + a.wait
    found = 0
    while time.time() < t_end:
        try:
            data, src = s.recvfrom(1500)
        except socket.timeout:
            continue
        found += 1
        print(f"<- {src[0]}:{src[1]}  {hexs(data)}\n   {describe(data)}")
    if not found:
        print("Khong co tra loi. Kiem tra LESSON_ID 15, firewall Windows (cho phep python UDP), hoac thu --ip.")


def cmd_listen(a):
    try:
        s = udp_socket(DOIP_PORT)
    except OSError as e:
        print(f"Khong bind duoc UDP {DOIP_PORT}: {e}")
        return
    s.settimeout(1.0)
    print(f"Dang nghe UDP {DOIP_PORT} trong {a.wait} s. Reset board (hoac l15_cmd = 1) de thay announcement.")
    t0 = time.time()
    while time.time() - t0 < a.wait:
        try:
            data, src = s.recvfrom(1500)
        except socket.timeout:
            continue
        print(f"t={time.time() - t0:7.3f} s  <- {src[0]}:{src[1]}  {hexs(data)}\n   {describe(data)}")


def cmd_status(a):
    s = udp_socket()
    s.settimeout(1.0)
    for pt in (0x4003, 0x4001):
        msg = build(pt)
        print(f"-> {hexs(msg)}  ({PT_NAMES[pt]})")
        s.sendto(msg, (a.ip, DOIP_PORT))
        try:
            data, src = s.recvfrom(1500)
            print(f"<- {hexs(data)}\n   {describe(data)}")
        except socket.timeout:
            print("   (khong tra loi)")


# ---------------- TCP ----------------
class DoipTcp:
    def __init__(self, ip, sa, verbose=True, ignore_alive=False):
        self.sa = sa
        self.ignore_alive = ignore_alive
        self.buf = b""
        self.verbose = verbose
        self.s = socket.create_connection((ip, DOIP_PORT), timeout=3)
        self.s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)

    def send(self, msg):
        if self.verbose:
            print(f"-> {hexs(msg)}")
        self.s.sendall(msg)

    def recv_msg(self, timeout):
        """Doc dung 1 message DoIP: header 8 byte roi payload_length byte (co the den trong nhieu segment)."""
        self.s.settimeout(timeout)
        while True:
            if len(self.buf) >= 8:
                plen = parse_header(self.buf)[3]
                if len(self.buf) >= 8 + plen:
                    m, self.buf = self.buf[:8 + plen], self.buf[8 + plen:]
                    ptype = parse_header(m)[2]
                    if ptype == 0x0007 and self.ignore_alive:
                        print("<- Alive check request (--ignore-alive: KHONG tra loi)")
                        continue
                    if ptype == 0x0007:      # entity hoi con song khong -> tra loi ngay
                        print("<- Alive check request, tra loi 0x0008")
                        self.send(build(0x0008, struct.pack(">H", self.sa)))
                        continue
                    return m
            try:
                chunk = self.s.recv(4096)
            except socket.timeout:
                return None
            if not chunk:
                raise ConnectionError("board dong ket noi (FIN)")
            self.buf += chunk

    def routing_activation(self, act_type=0x00):
        self.send(build(0x0005, struct.pack(">HB", self.sa, act_type) + b"\x00\x00\x00\x00"))
        m = self.recv_msg(2.0)
        if m is None:
            print("   khong co routing activation response")
            return False
        print(f"<- {hexs(m)}\n   {describe(m)}")
        return parse_header(m)[2] == 0x0006 and m[12] == 0x10

    def uds(self, ta, req, wait=2.0):
        self.send(build(0x8001, struct.pack(">HH", self.sa, ta) + req))
        got_resp = False
        t_end = time.time() + wait
        while time.time() < t_end:
            m = self.recv_msg(max(0.05, t_end - time.time()))
            if m is None:
                break
            print(f"<- {hexs(m)}\n   {describe(m, req)}")
            ptype = parse_header(m)[2]
            if ptype == 0x8003 or ptype == 0x0000:
                return
            if ptype == 0x8001:
                p = m[12:]
                if len(p) >= 3 and p[0] == 0x7F and p[2] == 0x78:
                    continue   # response pending: cho tiep
                got_resp = True
                return
            if ptype == 0x8002 and len(req) >= 2 and req[0] in (0x10, 0x3E) and req[1] & 0x80:
                print("   (suppressPosRspMsgIndicationBit = 1: chi co ACK, khong co phan hoi UDS)")
                return
        if not got_resp:
            print("   (khong co phan hoi UDS trong thoi gian cho)")

    def close(self):
        self.s.close()


def cmd_uds(a):
    try:
        c = DoipTcp(a.ip, a.sa, ignore_alive=a.ignore_alive)
    except OSError as e:
        print(f"Khong ket noi duoc TCP {a.ip}:{DOIP_PORT}: {e}")
        return
    try:
        if a.delay_ra:
            print(f"Cho {a.delay_ra} s truoc khi routing activation (thu T_TCP_Initial_Inactivity)...")
            time.sleep(a.delay_ra)
        if not a.no_ra and not c.routing_activation(a.act_type):
            print("Routing activation that bai.")
            if not a.force:
                return
        for h in a.requests:
            req = bytes.fromhex(h)
            print(f"\n== UDS {hexs(req)} -> TA 0x{a.ta:04X}")
            c.uds(a.ta, req)
        if a.hold:
            print(f"\nGiu ket noi {a.hold} s{' (gui 3E 80 moi 2 s)' if a.tester_present else ''}."
                  " Ctrl+C de thoat som.")
            t_end = time.time() + a.hold
            nxt = time.time()
            while time.time() < t_end:
                if a.tester_present and time.time() >= nxt:
                    c.send(build(0x8001, struct.pack(">HH", c.sa, a.ta) + b"\x3E\x80"))
                    nxt = time.time() + 2
                m = c.recv_msg(0.2)
                if m:
                    print(f"<- {hexs(m)}\n   {describe(m)}")
    except ConnectionError as e:
        print(f"!! {e}")
    finally:
        c.close()


def cmd_raw(a):
    try:
        c = DoipTcp(a.ip, a.sa)
    except OSError as e:
        print(f"Khong ket noi duoc: {e}")
        return
    try:
        for i, h in enumerate(a.chunks):
            c.send(bytes.fromhex(h))
            if i < len(a.chunks) - 1:
                time.sleep(a.gap)     # tach thanh nhieu segment TCP
        while True:
            m = c.recv_msg(1.5)
            if m is None:
                break
            print(f"<- {hexs(m)}\n   {describe(m)}")
    except ConnectionError as e:
        print(f"!! {e}")
    finally:
        c.close()


def main():
    ap = argparse.ArgumentParser(description="DoIP tester cho Bai 15")
    sub = ap.add_subparsers(dest="cmd", required=True)

    d = sub.add_parser("discover", help="gui vehicle identification request")
    d.add_argument("--ip", help="gui unicast thay vi broadcast 255.255.255.255")
    d.add_argument("--vin", help="dung 0x0003 voi VIN nay")
    d.add_argument("--eid", help="dung 0x0002 voi EID nay, vd 00:80:E1:00:00:00")
    d.add_argument("--wait", type=float, default=2.0)
    d.set_defaults(fn=cmd_discover)

    l = sub.add_parser("listen", help="nghe vehicle announcement tren UDP 13400")
    l.add_argument("--wait", type=float, default=30.0)
    l.set_defaults(fn=cmd_listen)

    s = sub.add_parser("status", help="power mode + entity status qua UDP")
    s.add_argument("--ip", default="192.168.0.110")
    s.set_defaults(fn=cmd_status)

    u = sub.add_parser("uds", help="ket noi TCP, routing activation, gui cac request UDS (hex)")
    u.add_argument("requests", nargs="*", help="vd 22F190 1003 3E00")
    u.add_argument("--ip", default="192.168.0.110")
    u.add_argument("--sa", type=lambda x: int(x, 0), default=0x0E80, help="logical address tester")
    u.add_argument("--ta", type=lambda x: int(x, 0), default=0x1001, help="dia chi ECU (0xE400 = functional)")
    u.add_argument("--act-type", type=lambda x: int(x, 0), default=0x00)
    u.add_argument("--no-ra", action="store_true", help="bo qua routing activation (thu NACK 0x02)")
    u.add_argument("--force", action="store_true", help="van gui UDS khi routing activation that bai")
    u.add_argument("--delay-ra", type=float, default=0, help="cho N giay truoc khi routing activation")
    u.add_argument("--hold", type=float, default=0, help="giu ket noi N giay sau cung")
    u.add_argument("--tester-present", action="store_true", help="trong luc --hold, gui 3E 80 moi 2 s")
    u.add_argument("--ignore-alive", action="store_true", help="khong tra loi alive check (thu T_TCP_Alive_Check)")
    u.set_defaults(fn=cmd_uds)

    r = sub.add_parser("raw", help="gui byte tho tren TCP 13400, moi tham so la mot segment")
    r.add_argument("chunks", nargs="+")
    r.add_argument("--ip", default="192.168.0.110")
    r.add_argument("--sa", type=lambda x: int(x, 0), default=0x0E80)
    r.add_argument("--gap", type=float, default=0.3, help="giay giua cac segment")
    r.set_defaults(fn=cmd_raw)

    a = ap.parse_args()
    try:
        a.fn(a)
    except KeyboardInterrupt:
        print("Dung.")


if __name__ == "__main__":
    sys.exit(main())
