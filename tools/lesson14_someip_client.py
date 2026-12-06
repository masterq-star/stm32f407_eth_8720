#!/usr/bin/env python3
"""
lesson14_someip_client.py - Bai 14: SOME/IP client + SOME/IP-SD tren PC (chi dung thu vien chuan).

Lam viec voi App/Lessons/L14_SomeIp/l14_someip.c tren board (LESSON_ID 14):
  1. Join nhom multicast SD 224.224.224.245:30490, gui FindService cho service 0x1234
  2. Cho OfferService, lay endpoint cua service tu IPv4 Endpoint Option
  3. Goi method Add / Echo / Reset va mot so request sai de xem Return Code
  4. SubscribeEventgroup 0x0001, in cac NOTIFICATION cua event 0x8001
  5. Gia han Subscribe moi khi nhan Offer; cuoi cung gui StopSubscribe

Cach chay (Windows, trong thu muc du an):
  python tools\\lesson14_someip_client.py
  python tools\\lesson14_someip_client.py --board 192.168.0.110 --seconds 30
  python tools\\lesson14_someip_client.py --mode listen      (chi nghe va giai ma goi SD)
  python tools\\lesson14_someip_client.py --mode call        (chi goi method, khong subscribe)
  python tools\\lesson14_someip_client.py --selftest         (tu kiem tra bo ma hoa/giai ma, khong can board)

Lan dau chay, Windows Firewall co the hoi: cho phep Python tren mang Private, neu khong se khong nhan duoc goi.
Port 30490 phai trong (tat vsomeip hay cong cu SOME/IP khac dang chay tren PC).
"""
import argparse
import select
import socket
import struct
import sys
import time

SD_GROUP = "224.224.224.245"
SD_PORT = 30490
SERVICE_ID = 0x1234
INSTANCE_ID = 0x0001
MAJOR = 0x01
EVENTGROUP = 0x0001
CLIENT_ID = 0x0042          # Client ID cua PC (tuy chon, khac 0)

MT = {0x00: "REQUEST", 0x01: "REQUEST_NO_RETURN", 0x02: "NOTIFICATION", 0x80: "RESPONSE", 0x81: "ERROR",
      0x20: "TP_REQUEST", 0x21: "TP_REQUEST_NO_RETURN", 0x22: "TP_NOTIFICATION", 0xA0: "TP_RESPONSE", 0xA1: "TP_ERROR"}
RC = {0x00: "E_OK", 0x01: "E_NOT_OK", 0x02: "E_UNKNOWN_SERVICE", 0x03: "E_UNKNOWN_METHOD", 0x04: "E_NOT_READY",
      0x05: "E_NOT_REACHABLE", 0x06: "E_TIMEOUT", 0x07: "E_WRONG_PROTOCOL_VERSION", 0x08: "E_WRONG_INTERFACE_VERSION",
      0x09: "E_MALFORMED_MESSAGE", 0x0A: "E_WRONG_MESSAGE_TYPE"}
ENTRY = {0x00: "FindService", 0x01: "OfferService", 0x06: "SubscribeEventgroup", 0x07: "SubscribeEventgroupAck"}
OPT = {0x01: "Configuration", 0x02: "LoadBalancing", 0x04: "IPv4 Endpoint", 0x06: "IPv6 Endpoint",
       0x14: "IPv4 Multicast", 0x16: "IPv6 Multicast", 0x24: "IPv4 SD Endpoint", 0x26: "IPv6 SD Endpoint"}
L4 = {0x06: "TCP", 0x11: "UDP"}


# ------------------------------------------------------------------ SOME/IP header
def someip(service, method, client, session, mtype, payload=b"", iface=MAJOR, rc=0, proto=1):
    """Header 16 byte big-endian + payload. Length = 8 + len(payload)."""
    return struct.pack(">HHIHHBBBB", service, method, 8 + len(payload), client, session, proto, iface, mtype, rc) + payload


def parse_someip(data):
    if len(data) < 16:
        return None
    s, m, length, c, ss, pv, iv, mt, rc = struct.unpack(">HHIHHBBBB", data[:16])
    return dict(service=s, method=m, length=length, client=c, session=ss, proto=pv, iface=iv,
                type=mt, rc=rc, payload=data[16:], ok_len=(length == len(data) - 8))


def fmt_header(h):
    kind = "event" if h["method"] & 0x8000 else "method"
    return ("MsgID %04X.%04X (%s)  Len %d%s  ReqID %04X.%04X  PV %d IV %d  %s  %s" %
            (h["service"], h["method"], kind, h["length"], "" if h["ok_len"] else " (SAI!)",
             h["client"], h["session"], h["proto"], h["iface"],
             MT.get(h["type"], "0x%02X" % h["type"]), RC.get(h["rc"], "0x%02X" % h["rc"])))


# ------------------------------------------------------------------ SOME/IP-SD
class SdSender:
    """Session ID rieng cho multicast va unicast; Reboot flag = 1 cho toi khi Session ID quay vong."""
    def __init__(self):
        self.sess = {"mc": 0, "uc": 0}
        self.reboot = {"mc": True, "uc": True}

    def build(self, kind, entries, options):
        s = self.sess[kind] + 1
        if s > 0xFFFF:
            s = 1
            self.reboot[kind] = False
        self.sess[kind] = s
        flags = (0x80 if self.reboot[kind] else 0) | 0x40     # Reboot | Unicast
        ent = b"".join(entries)
        opt = b"".join(options)
        sd = struct.pack(">B3xI", flags, len(ent)) + ent + struct.pack(">I", len(opt)) + opt
        return someip(0xFFFF, 0x8100, 0x0000, s, 0x02, sd, iface=0x01)


def entry_service(etype, service, instance, major, ttl, minor, i1=0, i2=0, n1=0, n2=0):
    return struct.pack(">BBBBHHB", etype, i1, i2, (n1 << 4) | n2, service, instance, major) + \
        ttl.to_bytes(3, "big") + struct.pack(">I", minor)


def entry_eventgroup(etype, service, instance, major, ttl, eventgroup, counter=0, i1=0, i2=0, n1=0, n2=0):
    return struct.pack(">BBBBHHB", etype, i1, i2, (n1 << 4) | n2, service, instance, major) + \
        ttl.to_bytes(3, "big") + struct.pack(">BBH", 0, counter & 0x0F, eventgroup)


def opt_ipv4_endpoint(ip, port, proto=0x11):
    return struct.pack(">HBB4sBBH", 9, 0x04, 0, socket.inet_aton(ip), 0, proto, port)


def parse_sd(payload):
    """Tra ve (flags, [entry dict], [option dict]) hoac nem ValueError."""
    if len(payload) < 12:
        raise ValueError("SD qua ngan")
    flags = payload[0]
    elen = struct.unpack(">I", payload[4:8])[0]
    if elen % 16 or 8 + elen + 4 > len(payload):
        raise ValueError("Length of Entries sai")
    olen = struct.unpack(">I", payload[8 + elen:12 + elen])[0]
    if 12 + elen + olen > len(payload):
        raise ValueError("Length of Options sai")
    entries = []
    for off in range(8, 8 + elen, 16):
        e = payload[off:off + 16]
        t, i1, i2, n = e[0], e[1], e[2], e[3]
        d = dict(type=t, i1=i1, i2=i2, n1=n >> 4, n2=n & 0xF, service=struct.unpack(">H", e[4:6])[0],
                 instance=struct.unpack(">H", e[6:8])[0], major=e[8], ttl=int.from_bytes(e[9:12], "big"))
        if t in (0x00, 0x01):
            d["minor"] = struct.unpack(">I", e[12:16])[0]
        else:
            d["counter"] = e[13] & 0x0F
            d["eventgroup"] = struct.unpack(">H", e[14:16])[0]
        entries.append(d)
    options = []
    o = payload[12 + elen:12 + elen + olen]
    off = 0
    while off + 3 <= len(o):
        ln, t = struct.unpack(">HB", o[off:off + 3])
        body = o[off + 3:off + 3 + ln]
        d = dict(type=t, len=ln)
        if t in (0x04, 0x14, 0x24) and ln == 9:
            d["ip"] = socket.inet_ntoa(body[1:5])
            d["proto"] = body[6]
            d["port"] = struct.unpack(">H", body[7:9])[0]
        options.append(d)
        off += 3 + ln
    return flags, entries, options


def entry_name(e):
    n = ENTRY.get(e["type"], "0x%02X" % e["type"])
    if e["ttl"] == 0:
        n = {0x01: "StopOfferService", 0x06: "StopSubscribeEventgroup", 0x07: "SubscribeEventgroupNack"}.get(e["type"], n)
    return n


def print_sd(h, src):
    flags, entries, options = parse_sd(h["payload"])
    print("  [SD] tu %s:%d  Session %d  Flags 0x%02X (%s%s)" %
          (src[0], src[1], h["session"], flags, "Reboot " if flags & 0x80 else "", "Unicast" if flags & 0x40 else ""))
    for k, e in enumerate(entries):
        ttl = "inf" if e["ttl"] == 0xFFFFFF else "%ds" % e["ttl"]
        extra = ("minor %d" % e["minor"]) if "minor" in e else ("eventgroup %04X counter %d" % (e["eventgroup"], e["counter"]))
        print("    entry %d: %-24s svc %04X inst %04X major %d TTL %s %s  opt run1=[%d,+%d] run2=[%d,+%d]" %
              (k, entry_name(e), e["service"], e["instance"], e["major"], ttl, extra, e["i1"], e["n1"], e["i2"], e["n2"]))
    for k, o in enumerate(options):
        if "ip" in o:
            print("    option %d: %s %s:%d/%s" % (k, OPT.get(o["type"], hex(o["type"])), o["ip"], o["port"], L4.get(o["proto"], o["proto"])))
        else:
            print("    option %d: %s (len %d)" % (k, OPT.get(o["type"], hex(o["type"])), o["len"]))
    return flags, entries, options


# ------------------------------------------------------------------ mang
def local_ip_toward(ip):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect((ip, SD_PORT))
        return s.getsockname()[0]
    finally:
        s.close()


def open_sd_socket(local_ip):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("", SD_PORT))
    mreq = struct.pack("4s4s", socket.inet_aton(SD_GROUP), socket.inet_aton(local_ip))
    s.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, mreq)          # PC gui IGMP Membership Report
    s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(local_ip))
    s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 1)
    s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_LOOP, 0)             # khong nhan lai goi cua chinh minh
    return s


class Client:
    def __init__(self, args):
        self.args = args
        self.local_ip = args.local_ip or local_ip_toward(args.board)
        self.sd = open_sd_socket(self.local_ip)
        self.app = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.app.bind((self.local_ip, args.port))
        self.app_port = self.app.getsockname()[1]
        self.tx = SdSender()
        self.service_ep = None          # (ip, port) lay tu OfferService
        self.sd_peer = None             # (ip, 30490) cua board
        self.session = 0
        print("PC: %s  SD socket :%d (join %s)  app socket :%d" % (self.local_ip, SD_PORT, SD_GROUP, self.app_port))

    def next_session(self):
        self.session = self.session % 0xFFFF + 1
        return self.session

    # ---- SD
    def send_find(self):
        e = entry_service(0x00, SERVICE_ID, 0xFFFF, 0xFF, 3, 0xFFFFFFFF)
        self.sd.sendto(self.tx.build("mc", [e], []), (SD_GROUP, SD_PORT))
        print(">> FindService svc %04X (multicast %s:%d)" % (SERVICE_ID, SD_GROUP, SD_PORT))

    def send_subscribe(self, ttl):
        if not self.sd_peer:
            return
        e = entry_eventgroup(0x06, SERVICE_ID, INSTANCE_ID, MAJOR, ttl, EVENTGROUP, n1=1)
        o = opt_ipv4_endpoint(self.local_ip, self.app_port)
        self.sd.sendto(self.tx.build("uc", [e], [o]), self.sd_peer)
        print(">> %s eventgroup %04X TTL %d, endpoint %s:%d/UDP -> %s:%d" %
              ("SubscribeEventgroup" if ttl else "StopSubscribeEventgroup", EVENTGROUP, ttl,
               self.local_ip, self.app_port, self.sd_peer[0], self.sd_peer[1]))

    def handle_sd(self, data, src, quiet_offer=False):
        h = parse_someip(data)
        if not h or h["service"] != 0xFFFF or h["method"] != 0x8100:
            return []
        try:
            if quiet_offer:
                flags, entries, options = parse_sd(h["payload"])
            else:
                flags, entries, options = print_sd(h, src)
        except ValueError as ex:
            print("  [SD] goi loi tu %s: %s" % (src[0], ex))
            return []
        for e in entries:
            if e["type"] == 0x01 and e["service"] == SERVICE_ID and e["ttl"] > 0:
                for k in list(range(e["i1"], e["i1"] + e["n1"])) + list(range(e["i2"], e["i2"] + e["n2"])):
                    if k < len(options) and options[k].get("proto") == 0x11 and options[k]["type"] == 0x04:
                        self.service_ep = (options[k]["ip"], options[k]["port"])
                self.sd_peer = (src[0], src[1])
            if e["type"] == 0x01 and e["service"] == SERVICE_ID and e["ttl"] == 0:
                print("  !! Server StopOffer: service khong con, subscription bi huy")
                self.service_ep = None
        return entries

    def wait_offer(self, timeout):
        end = time.time() + timeout
        while time.time() < end and not self.service_ep:
            r, _, _ = select.select([self.sd], [], [], 0.5)
            if r:
                data, src = self.sd.recvfrom(1500)
                if src[0] != self.local_ip:
                    self.handle_sd(data, src)
        return self.service_ep

    # ---- method
    def call(self, method, payload, mtype=0x00, iface=MAJOR, proto=1, service=SERVICE_ID, label=""):
        ss = self.next_session()
        msg = someip(service, method, CLIENT_ID, ss, mtype, payload, iface=iface, proto=proto)
        self.app.sendto(msg, self.service_ep)
        print("\n>> %s  %s" % (label, fmt_header(parse_someip(msg))))
        print("   hex: %s" % msg.hex(" ").upper())
        if mtype == 0x01:
            print("   (fire & forget: server khong tra loi)")
            return None
        end = time.time() + 1.0
        while time.time() < end:
            r, _, _ = select.select([self.app], [], [], 0.2)
            if not r:
                continue
            data, src = self.app.recvfrom(1500)
            h = parse_someip(data)
            if not h:
                continue
            if h["type"] == 0x02:
                continue          # notification lot vao, bo qua o day
            print("<< %s" % fmt_header(h))
            if h["session"] != ss:
                print("   !! Session ID khong khop request (%d != %d)" % (h["session"], ss))
            return h
        print("<< (khong co tra loi sau 1 s) -> tren board xem l14_req_rx / l14_rx_bad. "
              "Neu l14_rx_bad tang: L14_ParseHeader() chua lam (bai 14.4).")
        return None

    def run_calls(self):
        h = self.call(0x0001, struct.pack(">II", 7, 35), label="Add(7, 35)")
        if h and h["type"] == 0x80 and len(h["payload"]) == 4:
            print("   ket qua = %d" % struct.unpack(">I", h["payload"])[0])
        h = self.call(0x0001, struct.pack(">II", 0xFFFFFFFF, 2), label="Add(0xFFFFFFFF, 2) (tran so)")
        if h and h["type"] == 0x80 and len(h["payload"]) == 4:
            print("   ket qua = %d (quay vong 32 bit)" % struct.unpack(">I", h["payload"])[0])
        h = self.call(0x0002, "xin chao".encode(), label="Echo('xin chao')")
        if h and h["type"] == 0x80:
            print("   payload = %r" % h["payload"])
        self.call(0x0001, b"\x01\x02\x03", label="Add voi payload 3 byte (sai)")
        self.call(0x0009, b"", label="Method 0x0009 khong ton tai")
        self.call(0x0001, struct.pack(">II", 1, 2), iface=2, label="Interface Version 2 (sai)")
        self.call(0x0001, struct.pack(">II", 1, 2), service=0x5678, label="Service 0x5678 (khong co)")
        self.call(0x0003, b"", mtype=0x00, label="Reset goi kieu REQUEST (sai kieu)")
        self.call(0x0003, b"", mtype=0x01, label="Reset (REQUEST_NO_RETURN)")

    def run_events(self, seconds, ttl):
        self.send_subscribe(ttl)
        end = time.time() + seconds
        last_sub = time.time()
        while time.time() < end:
            r, _, _ = select.select([self.sd, self.app], [], [], 0.5)
            for s in r:
                data, src = s.recvfrom(1500)
                if s is self.sd:
                    if src[0] == self.local_ip:
                        continue
                    entries = self.handle_sd(data, src, quiet_offer=not self.args.verbose)
                    for e in entries:
                        if e["type"] == 0x07:
                            print("<< %s eventgroup %04X TTL %d" % (entry_name(e), e["eventgroup"], e["ttl"]))
                        if e["type"] == 0x01 and e["service"] == SERVICE_ID and e["ttl"] > 0:
                            # Client gia han subscription moi khi thay Offer (hanh vi chuan cua SD)
                            if not self.args.verbose:
                                print("<< OfferService (cyclic) -> gia han Subscribe")
                            self.send_subscribe(ttl)
                            last_sub = time.time()
                else:
                    h = parse_someip(data)
                    if h and h["type"] == 0x02 and len(h["payload"]) >= 8:
                        cnt, up = struct.unpack(">II", h["payload"][:8])
                        print("<< EVENT %04X.%04X session %5d  counter=%d  uptime=%.1f s" %
                              (h["service"], h["method"], h["session"], cnt, up / 1000.0))
            if self.sd_peer and time.time() - last_sub > max(1, ttl - 1) and self.service_ep:
                self.send_subscribe(ttl)
                last_sub = time.time()
        self.send_subscribe(0)


def listen_only(args):
    local_ip = args.local_ip or local_ip_toward(args.board)
    sd = open_sd_socket(local_ip)
    print("Nghe SD tren %s:%d (Ctrl+C de dung)" % (SD_GROUP, SD_PORT))
    c = Client.__new__(Client)
    c.service_ep = None
    c.sd_peer = None
    end = time.time() + args.seconds
    while time.time() < end:
        r, _, _ = select.select([sd], [], [], 0.5)
        if r:
            data, src = sd.recvfrom(1500)
            if src[0] != local_ip:
                print("%s  %s" % (time.strftime("%H:%M:%S"), data.hex(" ").upper()))
                c.handle_sd(data, src)


def selftest():
    tx = SdSender()
    m = tx.build("mc", [entry_service(0x01, 0x1234, 0x0001, 1, 5, 0, n1=1)],
                 [opt_ipv4_endpoint("192.168.0.110", 30509)])
    expect = ("FF FF 81 00 00 00 00 30 00 00 00 01 01 01 02 00 C0 00 00 00 00 00 00 10 "
              "01 00 00 10 12 34 00 01 01 00 00 05 00 00 00 00 00 00 00 0C "
              "00 09 04 00 C0 A8 00 6E 00 11 77 2D")
    got = m.hex(" ").upper()
    assert got == expect, got
    h = parse_someip(m)
    flags, ents, opts = parse_sd(h["payload"])
    assert ents[0]["ttl"] == 5 and opts[0]["port"] == 30509 and h["ok_len"]
    sub = entry_eventgroup(0x06, 0x1234, 1, 1, 3, 1, n1=1)
    assert sub.hex() == "0600001012340001010000030000" + "0001", sub.hex()
    req = someip(0x1234, 0x0001, 0x0042, 1, 0x00, struct.pack(">II", 7, 35))
    assert req.hex(" ").upper() == "12 34 00 01 00 00 00 10 00 42 00 01 01 01 00 00 00 00 00 07 00 00 00 23"
    print("selftest OK")
    print("Offer mau:", got)


def main():
    ap = argparse.ArgumentParser(description="SOME/IP + SD client cho bai 14")
    ap.add_argument("--board", default="192.168.0.110", help="IP board (de chon card mang cua PC)")
    ap.add_argument("--local-ip", default=None, help="IP cua PC tren mang chung voi board (mac dinh tu do)")
    ap.add_argument("--port", type=int, default=0, help="port UDP cua PC de goi method/nhan event (0 = tu chon)")
    ap.add_argument("--seconds", type=int, default=20, help="thoi gian nhan event / nghe")
    ap.add_argument("--ttl", type=int, default=3, help="TTL cua Subscribe (giay)")
    ap.add_argument("--mode", choices=["all", "listen", "call"], default="all")
    ap.add_argument("--verbose", action="store_true", help="in chi tiet moi goi SD")
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args()

    if args.selftest:
        selftest()
        return
    if args.mode == "listen":
        listen_only(args)
        return

    c = Client(args)
    c.send_find()
    if not c.wait_offer(6):
        print("Khong thay OfferService trong 6 s. Kiem tra: LESSON_ID 14, l14_sd_state = 3, "
              "l14_offer_tx tang, Firewall cho phep Python, PC va board cung switch.")
        sys.exit(1)
    print("\nService %04X tai %s:%d (SD peer %s:%d)" % (SERVICE_ID, c.service_ep[0], c.service_ep[1], c.sd_peer[0], c.sd_peer[1]))
    c.run_calls()
    if args.mode == "all":
        print("\n--- Subscribe eventgroup %04X trong %d s ---" % (EVENTGROUP, args.seconds))
        c.run_events(args.seconds, args.ttl)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
