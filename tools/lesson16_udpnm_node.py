#!/usr/bin/env python3
"""
lesson16_udpnm_node.py - Bai 16: PC dong vai mot node UdpNm thu hai.

Chay cung luc voi board (LESSON_ID 16). Hai ben gui NM PDU 8 byte broadcast qua UDP cong 30016:
  byte 0 = Source Node Identifier (PC mac dinh 0x20, board 0x10)
  byte 1 = Control Bit Vector (bit0 Repeat Message Request, bit4 Active Wakeup)
  byte 2..7 = user data. Quy uoc RIENG cua bai: byte2 = trang thai NM, byte3 = co request,
              byte4..5 = so thu tu PDU.

Phim (go roi Enter neu khong chay tren Windows console):
  r = NetworkRequest   l = NetworkRelease   p = PassiveStartUp   m = RepeatMessageRequest
  s = in trang thai    v = bat/tat in tung PDU nhan   q = thoat

Vi du:
  python tools/lesson16_udpnm_node.py
  python tools/lesson16_udpnm_node.py --bcast 255.255.255.255 --nid 0x21

Chi dung thu vien chuan. Neu khong thay PDU cua board: kiem tra Windows Firewall
(cho phep python.exe tren mang Private) va dia chi broadcast cua card mang dang dung.
"""
import argparse
import socket
import sys
import threading
import time

PORT = 30016
CBV_RMR = 0x01
CBV_AW = 0x10

BUS_SLEEP, PREPARE_BUS_SLEEP, READY_SLEEP, NORMAL_OPERATION, REPEAT_MESSAGE = 1, 2, 3, 4, 5
NAMES = {1: "BUS_SLEEP", 2: "PREPARE_BUS_SLEEP", 3: "READY_SLEEP", 4: "NORMAL_OPERATION", 5: "REPEAT_MESSAGE"}


def now_ms():
    return int(time.monotonic() * 1000)


def cbv_text(cbv):
    flags = []
    if cbv & 0x01: flags.append("RepeatMsgReq")
    if cbv & 0x02: flags.append("bit1")
    if cbv & 0x08: flags.append("CoordSleep")
    if cbv & 0x10: flags.append("ActiveWakeup")
    if cbv & 0x20: flags.append("PNL")
    if cbv & 0x40: flags.append("PNI")
    return ",".join(flags) if flags else "-"


class NmNode:
    """May trang thai UdpNm rut gon, giong code tren board (l16_nmtsyn.c)."""

    def __init__(self, sock, bcast, nid, cycle, timeout, repeat, wait):
        self.sock, self.bcast, self.nid = sock, bcast, nid
        self.cfg_cycle, self.cfg_timeout, self.cfg_repeat, self.cfg_wait = cycle, timeout, repeat, wait
        self.state = BUS_SLEEP
        self.requested = False
        self.cbv = 0
        self.t_timeout = self.t_repeat = self.t_wait = self.t_msg = 0
        self.seq = 0
        self.lock = threading.Lock()
        self.verbose = True
        self.peers = {}   # nid -> (time, pdu)

    def log(self, msg):
        print(f"[{time.strftime('%H:%M:%S')}] {msg}", flush=True)

    def set_state(self, st, why):
        if st != self.state:
            self.log(f"PC  {NAMES[self.state]:>17} -> {NAMES[st]:<17} ({why})")
            self.state = st

    def enter_network_mode(self, why):
        self.set_state(REPEAT_MESSAGE, why)
        self.t_repeat = self.cfg_repeat
        self.t_timeout = self.cfg_timeout
        self.t_msg = 0
        self.t_wait = 0

    # ---- API giong UdpNm ----
    def network_request(self):
        self.requested = True
        if self.state in (BUS_SLEEP, PREPARE_BUS_SLEEP):
            self.cbv |= CBV_AW
            self.enter_network_mode("NetworkRequest")
        elif self.state == READY_SLEEP:
            self.set_state(NORMAL_OPERATION, "NetworkRequest")
            self.t_msg = 0

    def network_release(self):
        self.requested = False
        if self.state == NORMAL_OPERATION:
            self.set_state(READY_SLEEP, "NetworkRelease")

    def passive_startup(self):
        if self.state in (BUS_SLEEP, PREPARE_BUS_SLEEP):
            self.enter_network_mode("PassiveStartUp")

    def repeat_message_request(self):
        if self.state in (NORMAL_OPERATION, READY_SLEEP):
            self.cbv |= CBV_RMR
            self.set_state(REPEAT_MESSAGE, "RepeatMessageRequest")
            self.t_repeat = self.cfg_repeat
            self.t_msg = 0

    # ---- gui / nhan ----
    def transmit(self):
        pdu = bytes([self.nid & 0xFF, self.cbv, self.state, 1 if self.requested else 0,
                     (self.seq >> 8) & 0xFF, self.seq & 0xFF, 0, 0])
        try:
            self.sock.sendto(pdu, (self.bcast, PORT))
            self.seq = (self.seq + 1) & 0xFFFF
            self.t_timeout = self.cfg_timeout
        except OSError as e:
            self.log(f"Loi gui: {e}")

    def on_rx(self, pdu, addr):
        if len(pdu) < 2 or pdu[0] == (self.nid & 0xFF):
            return
        nid, cbv = pdu[0], pdu[1]
        self.peers[nid] = (time.monotonic(), pdu)
        if self.verbose:
            extra = ""
            if len(pdu) >= 6:
                extra = f"  [user data: state={NAMES.get(pdu[2], pdu[2])}, req={pdu[3]}, seq={pdu[4] << 8 | pdu[5]}]"
            self.log(f"RX  tu {addr[0]:<15} NID=0x{nid:02X} CBV=0x{cbv:02X} ({cbv_text(cbv)})  "
                     f"{pdu.hex(' ')}{extra}")
        if self.state == BUS_SLEEP:
            self.log("    -> Nm_NetworkStartIndication: co node khac thuc. Tu goi PassiveStartUp (vai tro ComM).")
            self.passive_startup()
        elif self.state == PREPARE_BUS_SLEEP:
            self.enter_network_mode("nhan NM PDU luc Prepare Bus-Sleep")
        else:
            self.t_timeout = self.cfg_timeout
            if (cbv & CBV_RMR) and self.state in (NORMAL_OPERATION, READY_SLEEP):
                self.set_state(REPEAT_MESSAGE, f"NID 0x{nid:02X} dat Repeat Message Request")
                self.t_repeat = self.cfg_repeat
                self.t_msg = 0

    def tick(self, dt):
        def down(name):
            v = getattr(self, name) - dt
            setattr(self, name, max(v, 0))
            return v <= 0

        if self.state == BUS_SLEEP:
            return
        if self.state == PREPARE_BUS_SLEEP:
            if down("t_wait"):
                self.set_state(BUS_SLEEP, "het UdpNmWaitBusSleepTime")
            return
        if down("t_timeout"):
            if self.state == READY_SLEEP:
                self.cbv = 0
                self.set_state(PREPARE_BUS_SLEEP, "het NM-Timeout trong Ready Sleep")
                self.t_wait = self.cfg_wait
                return
            self.log("    NM-Timeout het han trong Repeat/Normal (khong ai nghe?) -> khoi dong lai")
            self.t_timeout = self.cfg_timeout
        if self.state == REPEAT_MESSAGE and down("t_repeat"):
            self.cbv &= ~CBV_RMR
            self.set_state(NORMAL_OPERATION if self.requested else READY_SLEEP, "het UdpNmRepeatMessageTime")
        if self.state in (REPEAT_MESSAGE, NORMAL_OPERATION):
            if down("t_msg"):
                self.transmit()
                self.t_msg = self.cfg_cycle
        else:
            self.t_msg = 0

    def status(self):
        self.log(f"PC  NID=0x{self.nid:02X} state={NAMES[self.state]} requested={int(self.requested)} "
                 f"CBV=0x{self.cbv:02X} t_timeout={self.t_timeout} t_repeat={self.t_repeat} "
                 f"t_wait={self.t_wait} t_msg={self.t_msg}")
        for nid, (t, pdu) in sorted(self.peers.items()):
            age = time.monotonic() - t
            st = NAMES.get(pdu[2], "?") if len(pdu) >= 3 else "?"
            self.log(f"    node 0x{nid:02X}: PDU cuoi cach day {age:5.1f} s, user data noi state={st}")


def rx_thread(node, sock, stop):
    while not stop.is_set():
        try:
            data, addr = sock.recvfrom(64)
        except socket.timeout:
            continue
        except OSError:
            break
        with node.lock:
            node.on_rx(data, addr)


def tick_thread(node, stop):
    last = now_ms()
    while not stop.is_set():
        time.sleep(0.01)
        t = now_ms()
        with node.lock:
            node.tick(t - last)
        last = t


def read_keys():
    """Tra ve tung ky tu. Windows console: khong can Enter."""
    try:
        import msvcrt
        while True:
            ch = msvcrt.getwch()
            yield ch.lower()
    except ImportError:
        for line in sys.stdin:
            for ch in line.strip().lower():
                yield ch


def main():
    ap = argparse.ArgumentParser(description="Node UdpNm tren PC cho bai 16")
    ap.add_argument("--bcast", default="192.168.0.255", help="dia chi broadcast (mac dinh 192.168.0.255)")
    ap.add_argument("--nid", type=lambda s: int(s, 0), default=0x20, help="Source Node Identifier (mac dinh 0x20)")
    ap.add_argument("--cycle", type=int, default=1000, help="UdpNmMsgCycleTime ms")
    ap.add_argument("--timeout", type=int, default=3000, help="UdpNmTimeoutTime ms")
    ap.add_argument("--repeat", type=int, default=3000, help="UdpNmRepeatMessageTime ms")
    ap.add_argument("--wait", type=int, default=2000, help="UdpNmWaitBusSleepTime ms")
    a = ap.parse_args()

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    sock.bind(("", PORT))
    sock.settimeout(0.2)

    node = NmNode(sock, a.bcast, a.nid, a.cycle, a.timeout, a.repeat, a.wait)
    stop = threading.Event()
    threading.Thread(target=rx_thread, args=(node, sock, stop), daemon=True).start()
    threading.Thread(target=tick_thread, args=(node, stop), daemon=True).start()

    node.log(f"Node NM 0x{a.nid:02X} nghe UDP {PORT}, gui toi {a.bcast}. Trang thai dau: BUS_SLEEP.")
    node.log("Phim: r=Request l=Release p=PassiveStartUp m=RepeatMsgReq s=Status v=Verbose q=Quit")
    try:
        for ch in read_keys():
            with node.lock:
                if ch == "r": node.network_request()
                elif ch == "l": node.network_release()
                elif ch == "p": node.passive_startup()
                elif ch == "m": node.repeat_message_request()
                elif ch == "s": node.status()
                elif ch == "v":
                    node.verbose = not node.verbose
                    node.log(f"In tung PDU: {'bat' if node.verbose else 'tat'}")
                elif ch == "q": break
    except KeyboardInterrupt:
        pass
    stop.set()
    sock.close()


if __name__ == "__main__":
    main()
