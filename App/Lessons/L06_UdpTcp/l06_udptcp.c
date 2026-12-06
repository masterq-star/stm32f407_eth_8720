/*
 * l06_udptcp.c - Bai 06: UDP echo server va TCP echo server bang lwIP raw API.
 * Ly thuyet: docs/lesson06-udp-tcp-raw.html, muc 10 la bai tap code, muc 11 la bai tap tren mach.
 *
 * NO_SYS = 1: moi callback (UdpRecv, TcpAccept, TcpRecv, TcpSent, TcpErr, TcpPoll) deu chay
 * BEN TRONG MX_LWIP_Process() cua vong lap chinh, khong phai trong ngat. Vi vay o day goi
 * udp_xxx / tcp_xxx thoai mai. Tuyet doi khong goi cac ham nay tu ngat (IRQ handler).
 *
 * PC test:  python tools/lesson06_udp_echo.py 192.168.0.110
 *           python tools/lesson06_tcp_echo.py 192.168.0.110
 *
 * Bien xem trong Live Expressions:
 *   l06_init_ok            : bit0 = UDP pcb da bind, bit1 = TCP pcb da listen (binh thuong = 3)
 *   --- UDP (cong 5000) ---
 *   l06_udp_rx_pkts, l06_udp_rx_bytes : so datagram / byte nhan
 *   l06_udp_tx_pkts, l06_udp_tx_err   : so datagram echo gui di / so lan udp_sendto loi
 *   l06_udp_drop_every     : ghi N > 0 de co y bo 1 goi moi N goi (thu do mat goi o PC), 0 = tat
 *   l06_udp_dropped        : so goi da co y bo
 *   l06_udp_last_ip[4], l06_udp_last_port, l06_udp_last_len : nguoi gui gan nhat
 *   --- TCP (cong 5001) ---
 *   l06_tcp_conn           : so ket noi dang mo (do app quan ly, toi da L06_MAX_CONN)
 *   l06_tcp_accepted, l06_tcp_rejected : tong so ket noi da nhan / bi tu choi
 *   l06_tcp_rx_segs, l06_tcp_rx_bytes  : so lan TcpRecv nhan du lieu / so byte
 *   l06_tcp_tx_acked       : so byte PC da ACK (dem trong TcpSent). Echo dung: = l06_tcp_rx_bytes
 *   l06_tcp_refused        : so lan TcpRecv tra ERR_MEM (het cho gui, lwIP giu pbuf lai)
 *   l06_tcp_fin_rx         : so lan nhan FIN (TcpRecv voi p == NULL)
 *   l06_tcp_errors, l06_tcp_last_err : so lan TcpErr (RST, timeout...) / ma err_t cuoi (-13 = ERR_ABRT, -14 = ERR_RST)
 *   l06_tcp_last_ip[4], l06_tcp_last_port : dia chi PC cua ket noi moi nhat
 *   l06_tcp_state          : trang thai pcb moi nhat tren cong 5001 (enum tcp_state):
 *                            0 CLOSED, 1 LISTEN, 2 SYN_SENT, 3 SYN_RCVD, 4 ESTABLISHED,
 *                            5 FIN_WAIT_1, 6 FIN_WAIT_2, 7 CLOSE_WAIT, 8 CLOSING,
 *                            9 LAST_ACK, 10 TIME_WAIT
 *   l06_tcp_n_active, l06_tcp_n_timewait : so pcb cong 5001 trong danh sach active / TIME_WAIT cua lwIP
 *   l06_tcp_snd_nxt, l06_tcp_lastack, l06_tcp_rcv_nxt : so thu tu (seq) cua ket noi hien tai
 *   l06_tcp_snd_wnd        : cua so ma PC quang cao (byte board con duoc gui)
 *   l06_tcp_rcv_wnd        : cua so nhan cua board (giam khi chua goi tcp_recved)
 *   l06_tcp_mss, l06_tcp_sndbuf, l06_tcp_snd_queuelen, l06_tcp_nrtx
 *   l06_tcp_idle_timeout_s : > 0 thi TcpPoll tu dong dong ket noi im lang qua N giay (0 = tat)
 *
 * l06_cmd (ghi so, tu ve 0 khi xong):
 *   1 = board chu dong dong ket noi hien tai (tcp_close -> gui FIN, board se vao TIME_WAIT)
 *   2 = board huy ket noi hien tai (tcp_abort -> gui RST)
 *   3 = huy tat ca ket noi tren cong 5001 (dung khi bi ket CLOSE_WAIT)
 *   4 = xoa cac bo dem
 *   5 = gui 1 datagram "hello from STM32" toi nguoi gui UDP gan nhat (cap pbuf moi)
 *  99 = cham lai cac bai tap code phan offline (xem khu vuc BAI TAP CODE ben duoi)
 *
 * Bai tap code (docs muc 10): them vao Live Expressions
 *   l06_ex[6]   : ket qua tung bai 0 chua chay, 1 DAT, 2 SAI, 3 con TODO
 *   l06_ex_done : so bai DAT
 *   l06_ex_udp_live, l06_ex_tcp_live, l06_ex_wnd_live : so lan ham cua ban khop voi lwIP tren goi/pcb that
 *   l06_ex_udp_len, l06_ex_udp_csum  : truong Length / Checksum cua datagram gan nhat (giai bang code 6.1)
 *   l06_rx_tcp_seq, l06_rx_tcp_ack, l06_rx_tcp_flags, l06_rx_tcp_wnd, l06_rx_tcp_hdrlen :
 *                 segment TCP gan nhat toi cong 5001 (giai bang code 6.2)
 *   l06_rx_tcp_nsyn, l06_rx_tcp_nfin, l06_rx_tcp_nrst : dem co SYN / FIN / RST da thay (code 6.2)
 *   l06_tcp_inflight, l06_tcp_usable : byte dang bay / cua so con duoc gui (tinh bang code 6.3)
 *   l06_ex_echo_note : code 6.4 vi sao SAI (1 = so byte echo != so byte nhan, 2 = con pcb CLOSE_WAIT)
 *   l06_ex_cmd_ok, l06_ex_cmd_note : code 6.6 so lan phuc vu dung lien tiep / vi sao SAI
 *                 (1 = khong free p, 2 = free p hai lan, 3 = tra loi sai hoac loi cap/gui, 4 = can code 6.5 DAT truoc)
 *   UDP command server o cong 5002 (L06_CMD_PORT): python tools/lesson06_udp_echo.py 192.168.0.110 --cmd
 */
#include "l06_udptcp.h"
#include "main.h"
#include "exercise.h"
#include "lwip/udp.h"
#include "lwip/tcp.h"
#include "lwip/pbuf.h"
#include "lwip/netif.h"
#include "lwip/prot/ethernet.h"
#include "lwip/prot/ip4.h"
#include "lwip/prot/tcp.h"
#include "lwip/priv/tcp_priv.h"   /* chi de doc danh sach tcp_active_pcbs / tcp_tw_pcbs */
#include <string.h>

extern struct netif gnetif;

#define L06_CMD_PORT  5002U    /* UDP command server cua bai code 6.6 */
#define L06_CMD_MAX   64U      /* do dai toi da cua lenh va cua tra loi (byte) */

/* ===================== BAI TAP CODE ===================== */
/*
 * Co 6 bai tap, tu de den kho. Moi ham khi con TODO tra ve gia tri "chua lam"
 * (EX_UNIMPL_I32 = -1, EX_UNIMPL_U32, EX_UNIMPL_U16 hoac L06_SEQ_UNIMPL) de bo cham bao 3 (TODO).
 * Nap code, them l06_ex va l06_ex_done vao Live Expressions. Sua xong, nap lai hoac ghi l06_cmd = 99.
 *
 *   l06_ex[0]  code 6.1  Ex_UdpParseHeader            offline + online (moi datagram toi cong 5000)
 *   l06_ex[1]  code 6.2  Ex_TcpParseHeader            offline + online (moi segment toi cong 5001)
 *   l06_ex[2]  code 6.3  Ex_SeqDiff, Ex_TcpUsableWnd  offline + online (pcb dang ESTABLISHED)
 *   l06_ex[3]  code 6.4  TCP echo: TODO trong TcpRecv online, sau khi chay lesson06_tcp_echo.py
 *   l06_ex[4]  code 6.5  Ex_CmdParse                  offline
 *   l06_ex[5]  code 6.6  Ex_UdpCmdServe               online: lesson06_udp_echo.py ... --cmd
 */

#define L06_ERR_SHORT   (-2)   /* khong du byte cho header */
#define L06_ERR_FORMAT  (-3)   /* truong do dai trong header vo ly */

/* ---------------- code 6.1 (co ban): doc header UDP ----------------
 * Vao : seg   = con tro toi byte dau tien cua header UDP (byte 0 = byte cao cua Source port)
 *       avail = so byte doc duoc tu seg (header + du lieu + co the co byte dem phia sau)
 * Ra  : dien *out (4 truong, doi ve thu tu byte cua CPU), tra ve so byte DU LIEU = Length - 8.
 *       avail < 8                  -> L06_ERR_SHORT
 *       Length < 8 hoac > avail     -> L06_ERR_FORMAT
 * Goi y: so tren day theo big-endian (network order): gia tri = (seg[i] << 8) | seg[i+1].
 *        Byte 4-5 la Length (tinh ca 8 byte header), byte 6-7 la Checksum.
 * Xem : l06_ex[0]; khi DAT, moi datagram toi cong 5000 duoc giai lai va so voi lwIP (l06_ex_udp_live).
 */
typedef struct
{
  uint16_t srcPort, dstPort, length, checksum;
} L06_UdpHdr_t;

static int32_t Ex_UdpParseHeader(const uint8_t *seg, uint32_t avail, L06_UdpHdr_t *out)
{
  /* TODO code 6.1: viet code o day */
  (void)seg; (void)avail; (void)out;
  return EX_UNIMPL_I32;
}

/* ---------------- code 6.2 (co ban): doc header TCP va ten cac co ----------------
 * Vao : seg = byte dau cua header TCP, avail = so byte doc duoc.
 * Ra  : dien *out, tra ve do dai header tinh bang BYTE (Data offset x 4, tu 20 toi 60).
 *       avail < 20                       -> L06_ERR_SHORT
 *       Data offset < 5 hoac x4 > avail  -> L06_ERR_FORMAT
 * Truong: byte 0-1 src port, 2-3 dst port, 4-7 seq, 8-11 ack (32 bit big-endian),
 *         byte 12 bit 7..4 = Data offset (don vi 4 byte), byte 13 = co, byte 14-15 = Window.
 *         flags = 6 bit thap cua byte 13 (URG ACK PSH RST SYN FIN, giong TCP_FLAGS = 0x3F cua lwIP);
 *         bo qua CWR/ECE (bit 7, 6) va bit NS o byte 12.
 *         fin/syn/rst/psh/ackf/urg = 0 hoac 1. Dung macro TCP_FIN, TCP_SYN, TCP_RST, TCP_PSH,
 *         TCP_ACK, TCP_URG trong lwip/prot/tcp.h.
 * Xem : l06_ex[1]; khi DAT, cac bien l06_rx_tcp_* hien segment toi cong 5001 do ham cua ban giai.
 */
typedef struct
{
  uint16_t srcPort, dstPort;
  uint32_t seq, ack;
  uint8_t  hdrLen;                        /* byte */
  uint8_t  flags;                         /* byte 13 & 0x3F */
  uint8_t  fin, syn, rst, psh, ackf, urg; /* 0/1 */
  uint16_t wnd;
} L06_TcpHdr_t;

static int32_t Ex_TcpParseHeader(const uint8_t *seg, uint32_t avail, L06_TcpHdr_t *out)
{
  /* TODO code 6.2: viet code o day */
  (void)seg; (void)avail; (void)out;
  return EX_UNIMPL_I32;
}

/* ---------------- code 6.3 (trung binh): so thu tu 32 bit va cua so gui ----------------
 * Ex_SeqDiff(a, b): khoang cach co dau tu b toi a tren vong tron 2^32.
 *   > 0: a "sau" b, < 0: a "truoc" b. Phai dung ca khi so thu tu vua quay vong qua 0xFFFFFFFF.
 *   Vi du Ex_SeqDiff(0x10, 0xFFFFFFF0) = 32. (lwIP: TCP_SEQ_LT(a,b) dung chinh y nay.)
 *   Con TODO: tra ve L06_SEQ_UNIMPL.
 * Ex_TcpUsableWnd(snd_nxt, lastack, snd_wnd, &inFlight):
 *   *inFlight = so byte da gui chua duoc ACK (snd_nxt - lastack, co the quay vong);
 *   tra ve so byte con duoc gui them = snd_wnd - inFlight, hoac 0 neu cua so da het/bi thu hep.
 *   Con TODO: tra ve EX_UNIMPL_U32.
 * Xem : l06_ex[2]; khi DAT va co ket noi, l06_tcp_inflight / l06_tcp_usable do ham cua ban tinh tu pcb that.
 */
#define L06_SEQ_UNIMPL  ((int32_t)0x80000000)

static int32_t Ex_SeqDiff(uint32_t a, uint32_t b)
{
  /* TODO code 6.3a: viet code o day */
  (void)a; (void)b;
  return L06_SEQ_UNIMPL;
}

static uint32_t Ex_TcpUsableWnd(uint32_t snd_nxt, uint32_t lastack, uint32_t snd_wnd, uint32_t *inFlight)
{
  /* TODO code 6.3b: viet code o day (nen dung Ex_SeqDiff) */
  (void)snd_nxt; (void)lastack; (void)snd_wnd; (void)inFlight;
  return EX_UNIMPL_U32;
}

/* ---------------- code 6.4 (trung binh): TCP echo ----------------
 * Chinh la 2 TODO san co trong TcpRecv() ben duoi (bai 6.4 tren mach). Khong co ham rieng.
 * Bo cham: 1,5 s sau moi lan PC dong ket noi, so l06_tcp_tx_acked voi l06_tcp_rx_bytes va dem
 * pcb con ket o CLOSE_WAIT. Chay: python tools/lesson06_tcp_echo.py 192.168.0.110 -n 50
 */

/* ---------------- code 6.5 (trung binh): phan tich lenh van ban ----------------
 * Vao : req[0..len-1] (KHONG co '\0' o cuoi), cap = kich thuoc bo dem out.
 * Ra  : ghi tra loi vao out (khong can '\0'), tra ve so byte tra loi; tra loi dai hon cap -> tra 0.
 * Luat (phan biet hoa thuong, cach nhau dung 1 dau cach):
 *   bo "\r\n" hoac "\n" o cuoi (neu co) truoc khi xet
 *   "PING"              -> "PONG"
 *   "ECHO <text>"       -> "<text>"   (text it nhat 1 ky tu)
 *   "ADD <a> <b>"       -> tong a + b dang thap phan; a, b la 1..9 chu so
 *   moi thu khac        -> "ERR"
 * Con TODO: tra ve EX_UNIMPL_U16.
 * Xem : l06_ex[4].
 */
static uint16_t Ex_CmdParse(const char *req, uint16_t len, char *out, uint16_t cap)
{
  /* TODO code 6.5: viet code o day */
  (void)req; (void)len; (void)out; (void)cap;
  return EX_UNIMPL_U16;
}

/* ---------------- code 6.6 (nang cao): UDP command server, dung luat so huu pbuf ----------------
 * Duoc goi tu callback udp_recv cua cong 5002 voi dung tham so lwIP dua vao.
 * Ban DUOC TRAO p (giong UdpRecv): phai pbuf_free(p) dung MOT lan.
 *  1. Chep p vao mang char (pbuf_copy_partial, toi da L06_CMD_MAX byte; p co the la chuoi pbuf).
 *  2. Goi Ex_CmdParse de co cau tra loi.
 *  3. pbuf_alloc(PBUF_TRANSPORT, n, PBUF_RAM), chep tra loi vao payload, udp_sendto(pcb, r, addr, port).
 *  4. udp_sendto KHONG giai phong r: ban cap thi ban free.
 * Tra ve so byte tra loi da gui (>= 1); -2 neu cap pbuf that bai; -3 neu Ex_CmdParse tra 0 hoac gui loi.
 * Con TODO: tra ve EX_UNIMPL_I32 va KHONG dong toi p (module tu free va tra loi "TODO").
 * Xem : l06_ex[5], l06_ex_cmd_ok, l06_ex_cmd_note. Bo cham giu them 1 tham chieu (pbuf_ref) truoc khi goi
 *       ham nay, sau do doc p->ref de biet ban free 0, 1 hay 2 lan.
 */
static int32_t Ex_UdpCmdServe(struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
  /* TODO code 6.6: viet code o day */
  (void)pcb; (void)p; (void)addr; (void)port;
  return EX_UNIMPL_I32;
}
/* =================== HET BAI TAP CODE =================== */

#define L06_MAX_CONN       4U     /* MEMP_NUM_TCP_PCB = 5 (opt.h): de du 1 pcb cho TIME_WAIT */
#define L06_POLL_INTERVAL  2U     /* don vi TCP_SLOW_INTERVAL = 500 ms -> TcpPoll moi 1 s */
#define L06_SNAP_MS        100U

typedef struct
{
  struct tcp_pcb *pcb;     /* NULL = slot trong */
  uint32_t        idleS;   /* so giay khong co du lieu */
} L06_Conn_t;

/* ---------- UDP ---------- */
volatile uint32_t l06_init_ok = 0;
volatile uint32_t l06_udp_rx_pkts = 0, l06_udp_rx_bytes = 0;
volatile uint32_t l06_udp_tx_pkts = 0, l06_udp_tx_err = 0;
volatile uint32_t l06_udp_drop_every = 0, l06_udp_dropped = 0;
volatile uint8_t  l06_udp_last_ip[4];
volatile uint16_t l06_udp_last_port = 0, l06_udp_last_len = 0;

/* ---------- TCP ---------- */
volatile uint32_t l06_tcp_conn = 0, l06_tcp_accepted = 0, l06_tcp_rejected = 0;
volatile uint32_t l06_tcp_rx_segs = 0, l06_tcp_rx_bytes = 0, l06_tcp_tx_acked = 0;
volatile uint32_t l06_tcp_refused = 0, l06_tcp_fin_rx = 0;
volatile uint32_t l06_tcp_errors = 0;
volatile int32_t  l06_tcp_last_err = 0;
volatile uint8_t  l06_tcp_last_ip[4];
volatile uint16_t l06_tcp_last_port = 0;
volatile uint32_t l06_tcp_state = 0, l06_tcp_n_active = 0, l06_tcp_n_timewait = 0;
volatile uint32_t l06_tcp_snd_nxt = 0, l06_tcp_lastack = 0, l06_tcp_rcv_nxt = 0;
volatile uint32_t l06_tcp_snd_wnd = 0, l06_tcp_rcv_wnd = 0;
volatile uint32_t l06_tcp_mss = 0, l06_tcp_sndbuf = 0, l06_tcp_snd_queuelen = 0, l06_tcp_nrtx = 0;
volatile uint32_t l06_tcp_idle_timeout_s = 0;

volatile uint32_t l06_cmd = 0;

static struct udp_pcb *s_udp = NULL;
static struct tcp_pcb *s_listen = NULL;
static L06_Conn_t      s_conn[L06_MAX_CONN];
static L06_Conn_t     *s_cur = NULL;          /* ket noi moi nhat (de chup seq/ack) */
static ip_addr_t       s_udpLastAddr;
static uint32_t        s_tickSnap = 0;

/* ================================================================== */
/*                  Bo cham bai tap code (khong can sua)               */
/* ================================================================== */

#define L06_EX_N         6U
#define L06_CMD_PASS_N   30U     /* code 6.6 DAT sau 30 lan phuc vu dung lien tiep */

volatile uint8_t  l06_ex[EX_MAX];
volatile uint8_t  l06_ex_done = 0;
volatile uint32_t l06_ex_udp_live = 0, l06_ex_tcp_live = 0, l06_ex_wnd_live = 0;
volatile uint16_t l06_ex_udp_len = 0, l06_ex_udp_csum = 0;
volatile uint32_t l06_rx_tcp_seq = 0, l06_rx_tcp_ack = 0;
volatile uint8_t  l06_rx_tcp_flags = 0, l06_rx_tcp_hdrlen = 0;
volatile uint16_t l06_rx_tcp_wnd = 0;
volatile uint32_t l06_rx_tcp_nsyn = 0, l06_rx_tcp_nfin = 0, l06_rx_tcp_nrst = 0;
volatile uint32_t l06_tcp_inflight = 0, l06_tcp_usable = 0;
volatile uint8_t  l06_ex_echo_note = 0;
volatile uint32_t l06_ex_cmd_ok = 0;
volatile uint8_t  l06_ex_cmd_note = 0;

static struct udp_pcb *s_udpCmd = NULL;
static netif_input_fn  s_prevInput = NULL;
static uint32_t        s_exFinSeen = 0;
static uint32_t        s_exFinTick = 0;   /* 0 = khong cho cham echo */

static void ExUpdateDone(void)
{
  l06_ex_done = Ex_CountPass(l06_ex, L06_EX_N);
}

/* ---- code 6.1 vector: header goc C350 1388 000D ABCD + "hello" + 7 byte dem ---- */
typedef struct { uint16_t lenField; uint8_t avail; int8_t ret; } L06_UdpVec_t;
static const L06_UdpVec_t kUdpVec[] =
{
  { 13, 13,  5 },   /* hop le, 5 byte du lieu */
  { 13,  7, -2 },   /* avail < 8 */
  {  7, 13, -3 },   /* Length < 8 */
  { 16, 13, -3 },   /* Length > avail */
  {  8,  8,  0 },   /* datagram rong: hop le, 0 byte du lieu */
  { 13, 20,  5 },   /* co byte dem sau datagram: dung Length, khong dung avail */
};

static int ExCheckUdp(void)
{
  uint8_t b[20] = { 0xC3, 0x50, 0x13, 0x88, 0x00, 0x0D, 0xAB, 0xCD, 'h', 'e', 'l', 'l', 'o' };
  for (uint32_t i = 0; i < sizeof(kUdpVec) / sizeof(kUdpVec[0]); i++)
  {
    L06_UdpHdr_t h;
    memset(&h, 0, sizeof(h));
    b[4] = (uint8_t)(kUdpVec[i].lenField >> 8);
    b[5] = (uint8_t)kUdpVec[i].lenField;
    int32_t r = Ex_UdpParseHeader(b, kUdpVec[i].avail, &h);
    if (r == EX_UNIMPL_I32) return -1;
    if (r != kUdpVec[i].ret) return 0;
    if ((r >= 0) && ((h.srcPort != 50000U) || (h.dstPort != 5000U) ||
                     (h.length != kUdpVec[i].lenField) || (h.checksum != 0xABCDU))) return 0;
  }
  return 1;
}

/* ---- code 6.2 vector (sinh va kiem bang script Python, xem docs) ---- */
typedef struct
{
  uint8_t  b[32];
  uint8_t  avail;
  int8_t   ret;
  uint16_t src, dst;
  uint32_t seq, ack;
  uint8_t  flags;
  uint16_t wnd;
} L06_TcpVec_t;
static const L06_TcpVec_t kTcpVec[] =
{
  /* SYN cua PC: data offset 8 (32 byte, co option MSS/WS/SACK) */
  { { 0xD4,0x31,0x13,0x89, 0x12,0x34,0x56,0x78, 0x00,0x00,0x00,0x00, 0x80,0x02,0xFA,0xF0, 0x12,0x34,0x00,0x00,
      0x02,0x04,0x05,0xB4, 0x01,0x03,0x03,0x08, 0x01,0x01,0x04,0x02 }, 32, 32, 54321, 5001, 0x12345678UL, 0, 0x02, 64240 },
  /* SYN/ACK cua board: offset 6 (option MSS 536) */
  { { 0x13,0x89,0xD4,0x31, 0x00,0x00,0x19,0x72, 0x12,0x34,0x56,0x79, 0x60,0x12,0x08,0x60, 0x12,0x34,0x00,0x00,
      0x02,0x04,0x02,0x18 }, 24, 24, 5001, 54321, 0x00001972UL, 0x12345679UL, 0x12, 2144 },
  /* PSH/ACK + 5 byte "hello" */
  { { 0xD4,0x31,0x13,0x89, 0x12,0x34,0x56,0x79, 0x00,0x00,0x19,0x73, 0x50,0x18,0xFA,0xF0, 0x12,0x34,0x00,0x00,
      'h','e','l','l','o' }, 25, 20, 54321, 5001, 0x12345679UL, 0x00001973UL, 0x18, 64240 },
  /* FIN/ACK, byte 13 = 0xD1 co ca CWR/ECE: flags phai la 0x11 */
  { { 0xD4,0x31,0x13,0x89, 0xFF,0xFF,0xFF,0xFE, 0x00,0x00,0x19,0x78, 0x50,0xD1,0xFA,0xF0, 0x12,0x34,0x00,0x00 },
    20, 20, 54321, 5001, 0xFFFFFFFEUL, 0x00001978UL, 0x11, 64240 },
  /* RST, byte 12 = 0x51 (bit NS bat): header van 20 byte */
  { { 0x13,0x89,0xD4,0x31, 0x00,0x00,0x19,0x78, 0x00,0x00,0x00,0x00, 0x51,0x04,0x00,0x00, 0x12,0x34,0x00,0x00 },
    20, 20, 5001, 54321, 0x00001978UL, 0, 0x04, 0 },
  /* avail 19 */
  { { 0x13,0x89,0xD4,0x31, 0x00,0x00,0x19,0x78, 0x00,0x00,0x00,0x00, 0x51,0x04,0x00,0x00, 0x12,0x34,0x00,0x00 },
    19, -2, 0, 0, 0, 0, 0, 0 },
  /* data offset 4 (16 byte) vo ly */
  { { 0x13,0x89,0xD4,0x31, 0x00,0x00,0x19,0x78, 0x00,0x00,0x00,0x00, 0x40,0x04,0x00,0x00, 0x12,0x34,0x00,0x00 },
    20, -3, 0, 0, 0, 0, 0, 0 },
  /* data offset 15 (60 byte) nhung chi co 40 byte */
  { { 0xD4,0x31,0x13,0x89, 0x00,0x00,0x00,0x01, 0x00,0x00,0x00,0x02, 0xF0,0x10,0x00,0x64, 0x12,0x34,0x00,0x00 },
    40, -3, 0, 0, 0, 0, 0, 0 },
};

static int ExTcpFieldsOk(const L06_TcpHdr_t *h, uint32_t hl, uint16_t src, uint16_t dst,
                         uint32_t seq, uint32_t ack, uint8_t fl, uint16_t wnd)
{
  return (h->hdrLen == hl) && (h->srcPort == src) && (h->dstPort == dst) && (h->seq == seq) &&
         (h->ack == ack) && (h->flags == fl) && (h->wnd == wnd) &&
         (h->fin  == ((fl & TCP_FIN) ? 1U : 0U)) && (h->syn == ((fl & TCP_SYN) ? 1U : 0U)) &&
         (h->rst  == ((fl & TCP_RST) ? 1U : 0U)) && (h->psh == ((fl & TCP_PSH) ? 1U : 0U)) &&
         (h->ackf == ((fl & TCP_ACK) ? 1U : 0U)) && (h->urg == ((fl & TCP_URG) ? 1U : 0U));
}

static int ExCheckTcp(void)
{
  for (uint32_t i = 0; i < sizeof(kTcpVec) / sizeof(kTcpVec[0]); i++)
  {
    const L06_TcpVec_t *v = &kTcpVec[i];
    L06_TcpHdr_t h;
    memset(&h, 0, sizeof(h));
    uint8_t buf[40] = { 0 };                 /* vector cuoi doc 40 byte: phan sau 32 byte la 0 */
    memcpy(buf, v->b, sizeof(v->b));
    int32_t r = Ex_TcpParseHeader(buf, v->avail, &h);
    if (r == EX_UNIMPL_I32) return -1;
    if (r != v->ret) return 0;
    if ((r >= 0) && !ExTcpFieldsOk(&h, (uint32_t)r, v->src, v->dst, v->seq, v->ack, v->flags, v->wnd)) return 0;
  }
  return 1;
}

/* ---- code 6.3 vector ---- */
typedef struct { uint32_t a, b; int32_t d; } L06_SeqVec_t;
static const L06_SeqVec_t kSeqVec[] =
{
  { 100UL, 50UL, 50 }, { 50UL, 100UL, -50 },
  { 0x00000010UL, 0xFFFFFFF0UL, 32 },          /* a vua quay vong qua 0: van la "sau" b */
  { 0xFFFFFFF0UL, 0x00000010UL, -32 },
  { 0x7FFFFFFFUL, 0x00000000UL, 2147483647 },
  { 5UL, 5UL, 0 },
  { 0x00000000UL, 0x80000001UL, 2147483647 },
};
typedef struct { uint32_t nxt, una, wnd, usable, inflight; } L06_WndVec_t;
static const L06_WndVec_t kWndVec[] =
{
  { 1000UL, 1000UL, 2144UL, 2144UL, 0UL },        /* khong co byte nao dang bay */
  { 1536UL, 1000UL, 2144UL, 1608UL, 536UL },      /* 1 segment 536 byte dang bay */
  { 0x00000100UL, 0xFFFFFF00UL, 2144UL, 1632UL, 512UL },  /* quay vong */
  { 3000UL, 1000UL, 1500UL, 0UL, 2000UL },        /* PC thu hep cua so: khong duoc gui them */
  { 1000UL, 1000UL, 0UL, 0UL, 0UL },              /* zero window */
  { 0x00000218UL, 0xFFFFFFF0UL, 65535UL, 64983UL, 552UL },
};

static int ExCheckSeq(void)
{
  for (uint32_t i = 0; i < sizeof(kSeqVec) / sizeof(kSeqVec[0]); i++)
  {
    int32_t d = Ex_SeqDiff(kSeqVec[i].a, kSeqVec[i].b);
    if (d == L06_SEQ_UNIMPL) return -1;
    if (d != kSeqVec[i].d) return 0;
    /* doi chieu voi macro cua lwIP */
    if ((d < 0) != (TCP_SEQ_LT(kSeqVec[i].a, kSeqVec[i].b) ? 1 : 0)) return 0;
  }
  for (uint32_t i = 0; i < sizeof(kWndVec) / sizeof(kWndVec[0]); i++)
  {
    uint32_t inf = 0xFFFFFFFFUL;
    uint32_t u = Ex_TcpUsableWnd(kWndVec[i].nxt, kWndVec[i].una, kWndVec[i].wnd, &inf);
    if (u == EX_UNIMPL_U32) return -1;
    if ((u != kWndVec[i].usable) || (inf != kWndVec[i].inflight)) return 0;
  }
  return 1;
}

/* ---- code 6.5 vector ---- */
typedef struct { const char *req; uint16_t len; uint16_t cap; const char *rep; } L06_CmdVec_t;
static const L06_CmdVec_t kCmdVec[] =
{
  { "PING", 4, 64, "PONG" },               { "PING\r\n", 6, 64, "PONG" },
  { "ping", 4, 64, "ERR" },                { "ECHO hello udp", 14, 64, "hello udp" },
  { "ECHO ", 5, 64, "ERR" },               { "ADD 2 40", 8, 64, "42" },
  { "ADD 999999999 999999999", 23, 64, "1999999998" },
  { "ADD 1234567890 1", 16, 64, "ERR" },   { "ADD 5", 5, 64, "ERR" },
  { "ADD 5 x", 7, 64, "ERR" },             { "ADD  5 6", 8, 64, "ERR" },
  { "ADD 5 6 ", 8, 64, "ERR" },            { "", 0, 64, "ERR" },
  { "ECHO 0123456789", 15, 5, "" },        /* tra loi 10 byte > cap 5 -> 0 */
  { "PINGX", 5, 64, "ERR" },
  { "PING-rac", 4, 64, "PONG" },           /* chi duoc doc len = 4 byte */
  { "ADD 1 2\n", 8, 64, "3" },
};

static int ExCheckCmd(void)
{
  for (uint32_t i = 0; i < sizeof(kCmdVec) / sizeof(kCmdVec[0]); i++)
  {
    char out[L06_CMD_MAX];
    memset(out, 0, sizeof(out));
    uint16_t n = Ex_CmdParse(kCmdVec[i].req, kCmdVec[i].len, out, kCmdVec[i].cap);
    if (n == EX_UNIMPL_U16) return -1;
    uint16_t en = (uint16_t)strlen(kCmdVec[i].rep);
    if ((n != en) || (memcmp(out, kCmdVec[i].rep, en) != 0)) return 0;
  }
  return 1;
}

static void ExSetFrom(volatile uint8_t *slot, int r)
{
  Ex_Set(slot, r < 0, r > 0);
}

/* Cham offline: goi trong L06_Init va khi l06_cmd = 99 */
static void ExRunOffline(void)
{
  ExSetFrom(&l06_ex[0], ExCheckUdp());
  ExSetFrom(&l06_ex[1], ExCheckTcp());
  ExSetFrom(&l06_ex[2], ExCheckSeq());
  ExSetFrom(&l06_ex[4], ExCheckCmd());
  l06_ex_udp_live = l06_ex_tcp_live = l06_ex_wnd_live = 0;
  ExUpdateDone();
}

/* code 6.1 online: p->payload dang tro ngay sau header UDP (udp_input da bo 8 byte), header nam ngay truoc */
static void ExUdpLive(const struct pbuf *p, u16_t port)
{
  if ((l06_ex[0] != EX_PASS) || (p->len != p->tot_len)) return;
  L06_UdpHdr_t h;
  memset(&h, 0, sizeof(h));
  const uint8_t *hdr = (const uint8_t *)p->payload - UDP_HLEN;
  int32_t r = Ex_UdpParseHeader(hdr, (uint32_t)p->len + UDP_HLEN, &h);
  if ((r == (int32_t)p->tot_len) && (h.srcPort == port) && (h.dstPort == L06_UDP_PORT) &&
      (h.length == (uint16_t)(p->tot_len + UDP_HLEN)))
  {
    l06_ex_udp_live++;
    l06_ex_udp_len = h.length;
    l06_ex_udp_csum = h.checksum;
  }
  else
  {
    l06_ex[0] = EX_FAIL;
    ExUpdateDone();
  }
}

/* code 6.2 online: xem moi frame nhan (truoc ethernet_input), giai segment toi cong 5001 bang ham cua ban
   va bang macro cua lwIP, so tung truong */
static void ExTcpLive(const struct pbuf *p)
{
  if ((l06_ex[1] != EX_PASS) || (p->len < (SIZEOF_ETH_HDR + IP_HLEN + TCP_HLEN))) return;
  const uint8_t *f = (const uint8_t *)p->payload;
  const struct eth_hdr *eh = (const struct eth_hdr *)f;
  if (eh->type != PP_HTONS(ETHTYPE_IP)) return;
  const struct ip_hdr *ih = (const struct ip_hdr *)(f + SIZEOF_ETH_HDR);
  if ((IPH_V(ih) != 4U) || (IPH_PROTO(ih) != IP_PROTO_TCP)) return;
  if ((IPH_OFFSET(ih) & PP_HTONS(IP_OFFMASK | IP_MF)) != 0U) return;   /* bo qua manh IP */
  uint32_t ihl = IPH_HL_BYTES(ih);
  uint32_t iplen = lwip_ntohs(IPH_LEN(ih));
  if ((ihl < IP_HLEN) || (iplen < ihl + TCP_HLEN)) return;
  uint32_t off = SIZEOF_ETH_HDR + ihl;
  if (p->len < off + TCP_HLEN) return;
  uint32_t avail = p->len - off;
  if (avail > iplen - ihl) avail = iplen - ihl;       /* bo byte dem cua frame ngan */
  const struct tcp_hdr *th = (const struct tcp_hdr *)(f + off);
  if (lwip_ntohs(th->dest) != L06_TCP_PORT) return;

  L06_TcpHdr_t h;
  memset(&h, 0, sizeof(h));
  int32_t r = Ex_TcpParseHeader(f + off, avail, &h);
  uint32_t hl = TCPH_HDRLEN_BYTES(th);
  int32_t rr = ((hl < TCP_HLEN) || (hl > avail)) ? L06_ERR_FORMAT : (int32_t)hl;
  int ok = (r == rr);
  if (ok && (r >= 0))
  {
    ok = ExTcpFieldsOk(&h, hl, lwip_ntohs(th->src), lwip_ntohs(th->dest), lwip_ntohl(th->seqno),
                       lwip_ntohl(th->ackno), TCPH_FLAGS(th), lwip_ntohs(th->wnd));
  }
  if (!ok)
  {
    l06_ex[1] = EX_FAIL;
    ExUpdateDone();
    return;
  }
  l06_ex_tcp_live++;
  if (r >= 0)
  {
    l06_rx_tcp_seq = h.seq;
    l06_rx_tcp_ack = h.ack;
    l06_rx_tcp_flags = h.flags;
    l06_rx_tcp_wnd = h.wnd;
    l06_rx_tcp_hdrlen = h.hdrLen;
    if (h.syn) l06_rx_tcp_nsyn++;
    if (h.fin) l06_rx_tcp_nfin++;
    if (h.rst) l06_rx_tcp_nrst++;
  }
}

static err_t L06_Input(struct pbuf *p, struct netif *inp)
{
  ExTcpLive(p);
  return (s_prevInput != NULL) ? s_prevInput(p, inp) : ERR_VAL;   /* ERR_VAL: ethernetif_input tu free */
}

/* code 6.3 online: goi tu Snapshot() voi pcb dang mo */
static void ExWndLive(const struct tcp_pcb *pcb)
{
  if ((l06_ex[2] != EX_PASS) || (pcb->state != ESTABLISHED)) return;
  uint32_t inf = 0;
  uint32_t u = Ex_TcpUsableWnd(pcb->snd_nxt, pcb->lastack, pcb->snd_wnd, &inf);
  uint32_t rinf = pcb->snd_nxt - pcb->lastack;
  uint32_t ru = ((uint32_t)pcb->snd_wnd > rinf) ? (uint32_t)pcb->snd_wnd - rinf : 0U;
  int ltOk = ((Ex_SeqDiff(pcb->lastack, pcb->snd_nxt) < 0) ? 1 : 0) == (TCP_SEQ_LT(pcb->lastack, pcb->snd_nxt) ? 1 : 0);
  if ((u == ru) && (inf == rinf) && ltOk)
  {
    l06_ex_wnd_live++;
    l06_tcp_inflight = inf;
    l06_tcp_usable = u;
  }
  else
  {
    l06_ex[2] = EX_FAIL;
    ExUpdateDone();
  }
}

static uint32_t CountCloseWait(void)
{
  uint32_t n = 0;
  for (const struct tcp_pcb *pcb = tcp_active_pcbs; pcb != NULL; pcb = pcb->next)
  {
    if ((pcb->local_port == L06_TCP_PORT) && (pcb->state == CLOSE_WAIT)) n++;
  }
  return n;
}

/* code 6.4 online: 1,5 s sau moi FIN tu PC */
static void ExEchoCheck(void)
{
  uint32_t now = HAL_GetTick();
  if (l06_tcp_fin_rx != s_exFinSeen)
  {
    s_exFinSeen = l06_tcp_fin_rx;
    s_exFinTick = now | 1U;
  }
  if ((s_exFinTick == 0U) || ((now - s_exFinTick) < 1500U)) return;
  s_exFinTick = 0;
  if (l06_tcp_rx_bytes == 0U) return;

  uint32_t cw = CountCloseWait();
  if (l06_tcp_tx_acked == 0U)
  {
    l06_ex_echo_note = (cw > 0U) ? 2U : 0U;
    l06_ex[3] = EX_TODO;                  /* chua echo byte nao: TODO (a) chua lam */
  }
  else if (l06_tcp_tx_acked != l06_tcp_rx_bytes)
  {
    l06_ex_echo_note = 1;
    l06_ex[3] = EX_FAIL;
  }
  else if (cw > 0U)
  {
    l06_ex_echo_note = 2;                 /* TODO (b): quen tcp_close khi p == NULL */
    l06_ex[3] = EX_FAIL;
  }
  else
  {
    l06_ex_echo_note = 0;
    l06_ex[3] = EX_PASS;
  }
  ExUpdateDone();
}

/* Module tu tra loi (khi Ex_UdpCmdServe con TODO) */
static void CmdReplyText(struct udp_pcb *pcb, const ip_addr_t *addr, u16_t port, const char *txt)
{
  u16_t n = (u16_t)strlen(txt);
  struct pbuf *r = pbuf_alloc(PBUF_TRANSPORT, n, PBUF_RAM);
  if (r == NULL) return;
  memcpy(r->payload, txt, n);
  (void)udp_sendto(pcb, r, addr, port);
  pbuf_free(r);
}

/* Callback cong 5002: goi bai code 6.6 va kiem tra so lan free p */
static void UdpCmdRecv(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
  ip_addr_t dst;
  char req[L06_CMD_MAX];
  uint16_t reqLen = 0;
  const int fits = (p->tot_len <= L06_CMD_MAX);

  ip_addr_copy(dst, *addr);
  if (fits) reqLen = pbuf_copy_partial(p, req, p->tot_len, 0);

  pbuf_ref(p);                                   /* bo cham giu them 1 tham chieu */
  int32_t r = Ex_UdpCmdServe(pcb, p, &dst, port);
  if (r == EX_UNIMPL_I32)
  {
    pbuf_free(p);                                /* tham chieu cua bo cham */
    pbuf_free(p);                                /* tham chieu ma ham TODO le ra phai free */
    CmdReplyText(pcb, &dst, port, "TODO");
    l06_ex[5] = EX_TODO;
    ExUpdateDone();
    return;
  }

  uint8_t note = 0;
  uint32_t ref = p->ref;                         /* free dung 1 lan -> con dung tham chieu cua bo cham */
  if (ref == 1U)
  {
    pbuf_free(p);
  }
  else if (ref == 0U)
  {
    note = 2;                                    /* free 2 lan: pbuf da ve pool, khong dong toi nua */
  }
  else
  {
    note = 1;                                    /* khong free: tra lai het de khong mat buffer RX */
    while (ref-- > 0U) pbuf_free(p);
  }

  if (note == 0U)
  {
    if (l06_ex[4] != EX_PASS)
    {
      note = 4;
    }
    else if (fits)
    {
      char exp[L06_CMD_MAX];
      uint16_t n = Ex_CmdParse(req, reqLen, exp, L06_CMD_MAX);
      if ((r <= 0) || ((uint32_t)r != n)) note = 3;
    }
  }

  l06_ex_cmd_note = note;
  if (note == 0U)
  {
    l06_ex_cmd_ok++;
    if (l06_ex_cmd_ok >= L06_CMD_PASS_N) l06_ex[5] = EX_PASS;
    else if (l06_ex[5] != EX_PASS) l06_ex[5] = EX_NOT_RUN;
  }
  else if (note == 4U)
  {
    l06_ex_cmd_ok = 0;
    l06_ex[5] = EX_NOT_RUN;
  }
  else
  {
    l06_ex_cmd_ok = 0;
    l06_ex[5] = EX_FAIL;
  }
  ExUpdateDone();
}

/* ================================================================== */
/*                         Ham phu tro                                 */
/* ================================================================== */

static void CopyIp(volatile uint8_t dst[4], const ip_addr_t *a)
{
  const ip4_addr_t *a4 = ip_2_ip4(a);
  dst[0] = ip4_addr1(a4);
  dst[1] = ip4_addr2(a4);
  dst[2] = ip4_addr3(a4);
  dst[3] = ip4_addr4(a4);
}

static void ConnRelease(L06_Conn_t *c)
{
  if ((c != NULL) && (c->pcb != NULL))
  {
    c->pcb = NULL;
    if (l06_tcp_conn > 0U) l06_tcp_conn--;
    if (s_cur == c) s_cur = NULL;
  }
}

static void CountRx(uint16_t len)
{
  l06_tcp_rx_segs++;
  l06_tcp_rx_bytes += len;
}

/*
 * Dong ket noi lich su (gui FIN). Go het callback truoc, de lwIP khong goi nguoc vao slot cu.
 * Tra ve ERR_ABRT neu tcp_close that bai (thieu bo nho) va phai tcp_abort:
 * khi do callback dang chay PHAI tra ERR_ABRT cho lwIP.
 */
static err_t TcpCloseConn(L06_Conn_t *c, struct tcp_pcb *tpcb)
{
  tcp_arg(tpcb, NULL);
  tcp_recv(tpcb, NULL);      /* NULL: lwIP dung tcp_recv_null, tu ACK va bo du lieu den sau */
  tcp_sent(tpcb, NULL);
  tcp_err(tpcb, NULL);
  tcp_poll(tpcb, NULL, 0);
  ConnRelease(c);

  if (tcp_close(tpcb) != ERR_OK)
  {
    tcp_abort(tpcb);
    return ERR_ABRT;
  }
  return ERR_OK;
}

/* ================================================================== */
/*                         UDP echo server                             */
/* ================================================================== */

/*
 * Quy tac pbuf cua udp_recv: callback NHAN quyen so huu p, phai pbuf_free(p).
 * udp_sendto() KHONG giai phong p: nguoi goi van phai free.
 */
static void UdpRecv(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
  ip_addr_t dst;
  ip_addr_copy(dst, *addr);   /* chep dia chi truoc khi lam gi khac voi p */

  l06_udp_rx_pkts++;
  l06_udp_rx_bytes += p->tot_len;
  l06_udp_last_len = p->tot_len;
  l06_udp_last_port = port;
  CopyIp(l06_udp_last_ip, &dst);
  ip_addr_copy(s_udpLastAddr, dst);
  ExUdpLive(p, port);             /* bai tap code 6.1: giai lai header that bang ham cua ban */

  if ((l06_udp_drop_every > 0U) && ((l06_udp_rx_pkts % l06_udp_drop_every) == 0U))
  {
    l06_udp_dropped++;            /* gia lap mat goi: khong tra loi */
    pbuf_free(p);
    return;
  }

  /*
   * Gui lai chinh pbuf vua nhan. p la pbuf PBUF_REF tro vao buffer DMA (bai 3) nen khong noi
   * them header vao truoc duoc: udp_sendto tu cap 1 pbuf header 8 byte va noi chuoi vao truoc p.
   */
  if (udp_sendto(pcb, p, &dst, port) == ERR_OK)
  {
    l06_udp_tx_pkts++;
  }
  else
  {
    l06_udp_tx_err++;
  }
  pbuf_free(p);
}

static void UdpSendHello(void)
{
  static const char msg[] = "hello from STM32";
  if ((s_udp == NULL) || (l06_udp_last_port == 0U)) return;

  /* PBUF_TRANSPORT: chua san cho cho header UDP + IP + Ethernet o phia truoc */
  struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, (u16_t)(sizeof(msg) - 1U), PBUF_RAM);
  if (p == NULL)
  {
    l06_udp_tx_err++;
    return;
  }
  memcpy(p->payload, msg, sizeof(msg) - 1U);
  if (udp_sendto(s_udp, p, &s_udpLastAddr, l06_udp_last_port) == ERR_OK) l06_udp_tx_pkts++;
  else l06_udp_tx_err++;
  pbuf_free(p);   /* ta cap thi ta free */
}

/* ================================================================== */
/*                         TCP echo server                             */
/* ================================================================== */

/* PC da ACK 'len' byte: cho trong bo dem gui (tcp_sndbuf) tang len tuong ung */
static err_t TcpSent(void *arg, struct tcp_pcb *tpcb, u16_t len)
{
  L06_Conn_t *c = (L06_Conn_t *)arg;
  if (c != NULL) c->idleS = 0;
  l06_tcp_tx_acked += len;
  return ERR_OK;
}

/* lwIP goi khi ket noi chet bat thuong (RST, het lan gui lai...). pcb DA BI GIAI PHONG: khong dung toi no. */
static void TcpErr(void *arg, err_t err)
{
  l06_tcp_errors++;
  l06_tcp_last_err = err;
  ConnRelease((L06_Conn_t *)arg);
}

/* Goi moi L06_POLL_INTERVAL x 500 ms khi ket noi ton tai */
static err_t TcpPoll(void *arg, struct tcp_pcb *tpcb)
{
  L06_Conn_t *c = (L06_Conn_t *)arg;
  if (c == NULL) return ERR_OK;
  c->idleS++;
  if ((l06_tcp_idle_timeout_s > 0U) && (c->idleS >= l06_tcp_idle_timeout_s))
  {
    return TcpCloseConn(c, tpcb);
  }
  return ERR_OK;
}

static err_t TcpRecv(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, err_t err)
{
  L06_Conn_t *c = (L06_Conn_t *)arg;

  if (p == NULL)
  {
    /* PC gui FIN: se khong con du lieu nao nua. pcb dang o CLOSE_WAIT. */
    l06_tcp_fin_rx++;

    /* ============= BAI 6.4 (b) = bai code 6.4: TODO ============== */
    /* Dong phia board: goi TcpCloseConn(c, tpcb) va tra ve dung gia tri no tra ve.
     * Neu bo trong, pcb nam mai o CLOSE_WAIT (l06_tcp_state = 7) va chiem 1 slot. */
    /* ============================================================= */
    return ERR_OK;
  }

  if (c != NULL) c->idleS = 0;
  const uint16_t len = p->tot_len;

  /* ============= BAI 6.4 (a) = bai code 6.4: TODO ============== */
  /* Echo du lieu ve PC:
   *  1. Neu len > tcp_sndbuf(tpcb): l06_tcp_refused++ va return ERR_MEM.
   *     KHONG free p: lwIP giu p lai (refused_data) va goi lai TcpRecv sau.
   *  2. Duyet chuoi pbuf (q = p; q != NULL; q = q->next):
   *       tcp_write(tpcb, q->payload, q->len, TCP_WRITE_FLAG_COPY)
   *     (COPY vi p se bi free ngay sau day; payload la buffer DMA cua RX_POOL)
   *  3. tcp_recved(tpcb, len): bao lwIP da tieu thu len byte -> mo lai cua so nhan.
   *  4. tcp_output(tpcb) de gui ngay, khong cho timer.
   *  5. pbuf_free(p); CountRx(len); return ERR_OK.
   * Code mac dinh ben duoi chi "nuot" du lieu (discard server), khong ro pbuf, khong echo. */
  /* ============================================================= */

  tcp_recved(tpcb, len);
  pbuf_free(p);
  CountRx(len);
  return ERR_OK;
}

static err_t TcpAccept(void *arg, struct tcp_pcb *newpcb, err_t err)
{
  if ((err != ERR_OK) || (newpcb == NULL))
  {
    l06_tcp_rejected++;          /* lwIP het pcb (MEMP_NUM_TCP_PCB) */
    return ERR_VAL;
  }

  L06_Conn_t *c = NULL;
  for (uint32_t i = 0; i < L06_MAX_CONN; i++)
  {
    if (s_conn[i].pcb == NULL) { c = &s_conn[i]; break; }
  }
  if (c == NULL)
  {
    l06_tcp_rejected++;
    tcp_abort(newpcb);           /* gui RST; sau tcp_abort bat buoc tra ERR_ABRT */
    return ERR_ABRT;
  }

  c->pcb = newpcb;
  c->idleS = 0;
  s_cur = c;
  l06_tcp_conn++;
  l06_tcp_accepted++;
  CopyIp(l06_tcp_last_ip, &newpcb->remote_ip);
  l06_tcp_last_port = newpcb->remote_port;

  tcp_arg(newpcb, c);            /* 'arg' cua moi callback sau nay = slot nay */
  tcp_recv(newpcb, TcpRecv);
  tcp_sent(newpcb, TcpSent);
  tcp_err(newpcb, TcpErr);
  tcp_poll(newpcb, TcpPoll, L06_POLL_INTERVAL);
  return ERR_OK;
}

/* ================================================================== */
/*                     Quan sat trang thai TCP                          */
/* ================================================================== */

static void Snapshot(void)
{
  struct tcp_pcb *pcb;
  uint32_t nAct = 0, nTw = 0;
  int32_t  newest = -1;

  /* Danh sach moi pcb duoc them vao DAU (TCP_REG) -> phan tu dau tien la moi nhat */
  for (pcb = tcp_active_pcbs; pcb != NULL; pcb = pcb->next)
  {
    if (pcb->local_port == L06_TCP_PORT)
    {
      if (newest < 0) newest = (int32_t)pcb->state;
      nAct++;
    }
  }
  for (pcb = tcp_tw_pcbs; pcb != NULL; pcb = pcb->next)
  {
    if (pcb->local_port == L06_TCP_PORT)
    {
      if (newest < 0) newest = (int32_t)pcb->state;
      nTw++;
    }
  }
  if (newest < 0) newest = (s_listen != NULL) ? (int32_t)LISTEN : (int32_t)CLOSED;
  l06_tcp_state = (uint32_t)newest;
  l06_tcp_n_active = nAct;
  l06_tcp_n_timewait = nTw;

  if ((s_cur != NULL) && (s_cur->pcb != NULL))
  {
    pcb = s_cur->pcb;
    l06_tcp_snd_nxt      = pcb->snd_nxt;
    l06_tcp_lastack      = pcb->lastack;
    l06_tcp_rcv_nxt      = pcb->rcv_nxt;
    l06_tcp_snd_wnd      = pcb->snd_wnd;
    l06_tcp_rcv_wnd      = pcb->rcv_wnd;
    l06_tcp_mss          = pcb->mss;
    l06_tcp_sndbuf       = tcp_sndbuf(pcb);
    l06_tcp_snd_queuelen = pcb->snd_queuelen;
    l06_tcp_nrtx         = pcb->nrtx;
    ExWndLive(pcb);              /* bai tap code 6.3 tren pcb that */
  }
}

static void AbortAllOnPort(void)
{
  /* tcp_abort sua danh sach -> moi lan huy xong thi quet lai tu dau */
  for (uint32_t guard = 0; guard < 16U; guard++)
  {
    struct tcp_pcb *pcb = tcp_active_pcbs;
    while ((pcb != NULL) && (pcb->local_port != L06_TCP_PORT)) pcb = pcb->next;
    if (pcb == NULL) break;
    tcp_abort(pcb);              /* goi TcpErr neu con callback -> ConnRelease */
  }
  for (uint32_t i = 0; i < L06_MAX_CONN; i++) ConnRelease(&s_conn[i]);
}

static void ResetCounters(void)
{
  l06_udp_rx_pkts = l06_udp_rx_bytes = l06_udp_tx_pkts = l06_udp_tx_err = l06_udp_dropped = 0;
  l06_tcp_accepted = l06_tcp_rejected = 0;
  l06_tcp_rx_segs = l06_tcp_rx_bytes = l06_tcp_tx_acked = 0;
  l06_tcp_refused = l06_tcp_fin_rx = l06_tcp_errors = 0;
  l06_tcp_last_err = 0;
}

/* ================================================================== */

void L06_Init(void)
{
  memset(s_conn, 0, sizeof(s_conn));
  s_cur = NULL;
  ip_addr_set_zero(&s_udpLastAddr);

  /* UDP: new -> bind -> recv. Khong co listen/accept: UDP khong co ket noi. */
  s_udp = udp_new();
  if (s_udp != NULL)
  {
    if (udp_bind(s_udp, IP_ADDR_ANY, L06_UDP_PORT) == ERR_OK)
    {
      udp_recv(s_udp, UdpRecv, NULL);
      l06_init_ok |= 1U;
    }
    else
    {
      udp_remove(s_udp);
      s_udp = NULL;
    }
  }

  /* TCP: new -> bind -> listen -> accept */
  struct tcp_pcb *pcb = tcp_new();
  if (pcb != NULL)
  {
    if (tcp_bind(pcb, IP_ADDR_ANY, L06_TCP_PORT) == ERR_OK)
    {
      /* tcp_listen tra ve 1 pcb LISTEN nho hon va giai phong pcb cu khi thanh cong */
      s_listen = tcp_listen(pcb);
      if (s_listen != NULL)
      {
        tcp_accept(s_listen, TcpAccept);
        l06_init_ok |= 2U;
      }
      else
      {
        tcp_close(pcb);
      }
    }
    else
    {
      tcp_close(pcb);
    }
  }

  /* Bai tap code 6.6: UDP command server cong 5002 (them 1 udp_pcb; MEMP_NUM_UDP_PCB = 4 du dung) */
  s_udpCmd = udp_new();
  if (s_udpCmd != NULL)
  {
    if (udp_bind(s_udpCmd, IP_ADDR_ANY, L06_CMD_PORT) == ERR_OK) udp_recv(s_udpCmd, UdpCmdRecv, NULL);
    else { udp_remove(s_udpCmd); s_udpCmd = NULL; }
  }

  /* Bai tap code 6.2: xem moi frame nhan truoc lwIP, roi chuyen tiep cho ham cu (ethernet_input) */
  if (gnetif.input != L06_Input)
  {
    s_prevInput = gnetif.input;
    gnetif.input = L06_Input;
  }

  memset((void *)l06_ex, 0, sizeof(l06_ex));
  s_exFinSeen = l06_tcp_fin_rx;
  s_exFinTick = 0;
  ExRunOffline();

  s_tickSnap = HAL_GetTick();
}

void L06_MainFunction(void)
{
  switch (l06_cmd)
  {
    case 1:
      if ((s_cur != NULL) && (s_cur->pcb != NULL)) (void)TcpCloseConn(s_cur, s_cur->pcb);
      break;
    case 2:
      if ((s_cur != NULL) && (s_cur->pcb != NULL))
      {
        struct tcp_pcb *pcb = s_cur->pcb;
        tcp_abort(pcb);          /* goi TcpErr(ERR_ABRT) -> ConnRelease */
      }
      break;
    case 3:
      AbortAllOnPort();
      break;
    case 4:
      ResetCounters();
      break;
    case 5:
      UdpSendHello();
      break;
    case 99:
      ExRunOffline();
      break;
    default:
      break;
  }
  l06_cmd = 0;

  ExEchoCheck();                 /* bai tap code 6.4 */

  if (HAL_GetTick() - s_tickSnap >= L06_SNAP_MS)
  {
    s_tickSnap = HAL_GetTick();
    Snapshot();
  }
}
