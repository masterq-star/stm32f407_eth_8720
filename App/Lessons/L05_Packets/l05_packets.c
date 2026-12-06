/*
 * l05_packets.c - Bai 05: khung Ethernet II, ARP, IPv4, ICMP.
 * Ly thuyet: docs/lesson05-frame-arp-ip-icmp.html
 *   muc 9  = Bai tap code (8 ham nho, board tu cham)
 *   muc 10 = Bai tap tren mach
 *
 * Module nay lam 4 viec:
 *   1. Moc (hook) vao gnetif.input: dem moi frame nhan theo loai va ghi tom tat 8 frame
 *      gan nhat vao vong l05_ring[]. Sau do frame van duoc chuyen tiep cho lwIP nhu cu.
 *   2. Moc vao gnetif.linkoutput: dem frame ma board gui ra (ARP reply, echo reply...).
 *   3. Board tra loi ARP va ping cho dia chi THU HAI 192.168.0.111 (l05_alias_ip).
 *      lwIP khong biet dia chi nay; code cua ban tu dung frame tra loi va gui bang
 *      gnetif.linkoutput (BuildArpReply, BuildEchoReply, InetChecksum).
 *      Khi chua lam TODO, module KHONG gui gi (chi tang l05_alias.todo).
 *   4. BAI TAP CODE: 8 ham ban tu viet (khu vuc "BAI TAP CODE" ngay ben duoi phan khai bao).
 *      Board cham bang vector thu co dap an san (offline, chay luc khoi dong) va bang
 *      frame that nhan duoc (online). Ham nao DAT se duoc module dung that:
 *      ParseEth/ParseArp/ParseIpv4 dien vao l05_ring, NextHop dien vao l05_route.
 *
 * Quy uoc: dia chi IP luu dang uint32_t "doc duoc": 192.168.0.110 = 0xC0A8006E
 * (byte cao nhat la so dau tien). Xem o dang Hex trong Live Expressions.
 *
 * Bien xem trong Live Expressions:
 *   l05_ex[8]             : ket qua cham 8 bai code: 0 chua chay/dang cho du lieu that,
 *                           1 DAT, 2 SAI, 3 con TODO. l05_ex[k-1] la bai code 5.k
 *   l05_ex_done           : so bai code DAT
 *   l05_ex_vec[8]         : vector offline dau tien bi SAI (1, 2, ...), 0 = khong co
 *   l05_ex_live[8]        : so lan ham cua ban cho ket qua dung tren du lieu THAT
 *   l05_ex_bad[8]         : so lan ham cua ban cho ket qua sai tren du lieu THAT
 *   l05_route             : buoc tiep theo (next hop) toi l05_probe_ip: dst, hop, kind, by_student
 *   l05_icmpcsum          : bai code 5.8: so goi echo request that co checksum ICMP dung / sai
 *   l05_rx                : bo dem frame NHAN (total, arp_req, arp_rep, icmp, udp, tcp, ip_other,
 *                           ipv6, other, bcast, mcast)
 *   l05_tx                : bo dem frame GUI, cung cau truc
 *   l05_ring[8]           : tom tat 8 frame nhan gan nhat (seq, dst[6], src[6], type, len,
 *                           arp_op, ip_proto, ttl, icmp_type, by_student, ip_src, ip_dst)
 *   l05_ring_head         : o se ghi tiep theo (frame moi nhat nam o l05_ring_head - 1)
 *   l05_arp[10]           : anh chup bang ARP cua lwIP moi 500 ms (chi muc da on dinh)
 *   l05_my_ip             : IP cua board (lwIP) dang so
 *   l05_alias_ip[4]       : dia chi thu hai do code bai 5 tu tra loi (mac dinh 192.168.0.111)
 *   l05_alias_enable      : 1 = bat phan tra loi thay cho l05_alias_ip
 *   l05_alias             : arp_rx, arp_tx, ping_rx, ping_tx, todo (frame toi ma TODO chua lam),
 *                           tx_err, too_big (ping qua 600 byte, bo qua)
 *   l05_csum_mode         : cach dien checksum trong echo reply tu dung:
 *                           0 = ghi 0, de MAC chen bang phan cung (giong lwIP, mac dinh)
 *                           1 = tinh bang InetChecksum() (bai 5.6)
 *                           2 = co y ghi gia tri sai 0xBEEF (thi nghiem: MAC co ghi de khong?)
 *   l05_ipcsum            : kiem tra checksum header IPv4 cua frame nhan bang InetChecksum():
 *                           match, mismatch, last_field (gia tri trong frame), last_calc (tu tinh)
 *   l05_probe_ip[4]       : dia chi ma l05_cmd = 3 se hoi ARP (mac dinh 192.168.0.1),
 *                           cung la dich de tinh l05_route
 *
 * l05_cmd (ghi so, tu ve 0 khi xong):
 *   1  = xoa bo dem va vong l05_ring
 *   2  = gui gratuitous ARP cho l05_alias_ip (vi du day du ve cach dung mot frame ARP)
 *   3  = nho lwIP gui ARP request hoi l05_probe_ip (xem ARP reply tang, l05_arp co them muc)
 *   99 = cham lai bai tap code (chay lai vector offline, xoa dem online)
 */
#include "l05_packets.h"
#include "main.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/etharp.h"
#include "lwip/ip4_addr.h"
#include "exercise.h"
#include <string.h>

extern struct netif gnetif;

/* ---------------- Vi tri cac truong, tinh tu DAU FRAME (byte 0 = MAC dich) ---------------- */
/* Ethernet II */
#define OFS_ETH_DST    0U
#define OFS_ETH_SRC    6U
#define OFS_ETH_TYPE   12U
#define LEN_ETH_HDR    14U
/* ARP cho IPv4 tren Ethernet (28 byte sau header Ethernet) */
#define OFS_ARP_HTYPE  14U   /* 0x0001 = Ethernet */
#define OFS_ARP_PTYPE  16U   /* 0x0800 = IPv4 */
#define OFS_ARP_HLEN   18U   /* 6 */
#define OFS_ARP_PLEN   19U   /* 4 */
#define OFS_ARP_OPER   20U   /* 1 = request, 2 = reply */
#define OFS_ARP_SHA    22U   /* MAC nguoi gui */
#define OFS_ARP_SPA    28U   /* IP nguoi gui */
#define OFS_ARP_THA    32U   /* MAC dich (request: 00..00) */
#define OFS_ARP_TPA    38U   /* IP dang duoc hoi */
#define LEN_ARP_FRAME  42U   /* 14 + 28. MAC tu them padding cho du 60 byte */
/* IPv4 (header bat dau o byte 14) */
#define OFS_IP         14U
#define OFS_IP_VHL     14U   /* version (4 bit cao) | IHL (4 bit thap, don vi 4 byte) */
#define OFS_IP_TOS     15U
#define OFS_IP_LEN     16U   /* total length: header IP + du lieu */
#define OFS_IP_ID      18U
#define OFS_IP_FRAG    20U   /* 3 bit co + 13 bit fragment offset */
#define OFS_IP_TTL     22U
#define OFS_IP_PROTO   23U   /* 1 ICMP, 6 TCP, 17 UDP */
#define OFS_IP_CSUM    24U
#define OFS_IP_SRC     26U
#define OFS_IP_DST     30U
/* ICMP: tinh tu DAU ICMP = 14 + IHL*4 */
#define OFS_ICMP_TYPE  0U    /* 8 = echo request, 0 = echo reply */
#define OFS_ICMP_CODE  1U
#define OFS_ICMP_CSUM  2U
#define OFS_ICMP_ID    4U
#define OFS_ICMP_SEQ   6U

#define ETYPE_IPV4     0x0800U
#define ETYPE_ARP      0x0806U
#define ETYPE_IPV6     0x86DDU

#define L05_RING_N     8U
#define L05_HDR_COPY   96U    /* chep toi da 96 byte dau cua frame de phan tich */
#define L05_ECHO_MAX   600U   /* heap lwIP chi 1600 byte (MEM_SIZE): khong tra loi ping qua lon */
#define L05_ICMP_SMP   160U   /* chep toi da 160 byte cua echo request de cham checksum ICMP */
#define L05_EX_N       8U     /* so bai tap code */

/* Ket qua cua NextHop() (bai code 5.5) */
#define L05_HOP_DIRECT   0    /* cung mang: hoi ARP chinh may dich */
#define L05_HOP_GATEWAY  1    /* khac mang: hoi ARP gateway */
#define L05_HOP_BCAST    2    /* broadcast: MAC FF:FF:FF:FF:FF:FF, khong can ARP */
#define L05_HOP_MCAST    3    /* multicast: MAC 01:00:5E:..., khong can ARP */
#define L05_HOP_NOROUTE  4    /* khac mang ma khong co gateway: lwIP tra ERR_RTE */

typedef struct
{
  uint32_t total, arp_req, arp_rep, icmp, udp, tcp, ip_other, ipv6, other, bcast, mcast;
} L05_Counters_t;

typedef struct
{
  uint32_t seq;        /* so thu tu frame nhan (= l05_rx.total luc do) */
  uint8_t  dst[6];     /* MAC dich */
  uint8_t  src[6];     /* MAC nguon */
  uint16_t type;       /* EtherType: 0x0800 IPv4, 0x0806 ARP, 0x86DD IPv6 */
  uint16_t len;        /* do dai frame lwIP nhan (khong gom 4 byte CRC) */
  uint8_t  arp_op;     /* ARP: 1 request, 2 reply. Khac: 0 */
  uint8_t  ip_proto;   /* IPv4: 1 ICMP, 6 TCP, 17 UDP */
  uint8_t  ttl;        /* IPv4: TTL */
  uint8_t  icmp_type;  /* ICMP: 8 echo request, 0 echo reply */
  uint8_t  by_student; /* bit0: ParseEth cua ban, bit1: ParseArp, bit2: ParseIpv4 da dien muc nay */
  uint32_t ip_src;     /* IPv4: IP nguon | ARP: IP nguoi gui (SPA) */
  uint32_t ip_dst;     /* IPv4: IP dich  | ARP: IP duoc hoi (TPA) */
} L05_FrameSummary_t;

typedef struct
{
  uint32_t valid;      /* 1 = muc da on dinh (lwIP chi cho xem muc STABLE) */
  uint32_t ip;
  uint8_t  mac[6];
} L05_ArpView_t;

typedef struct
{
  uint32_t arp_rx, arp_tx, ping_rx, ping_tx, todo, tx_err, too_big;
} L05_Alias_t;

typedef struct
{
  uint32_t match, mismatch;
  uint16_t last_field, last_calc;
} L05_IpCsum_t;

typedef struct
{
  uint32_t dst;        /* = l05_probe_ip */
  uint32_t hop;        /* IP can hoi ARP (dst hoac gateway); bcast/mcast: = dst; khong co duong: 0 */
  int32_t  kind;       /* L05_HOP_DIRECT/GATEWAY/BCAST/MCAST/NOROUTE */
  uint32_t by_student; /* 1 = tinh bang NextHop() cua ban (da DAT), 0 = code tham chieu */
} L05_Route_t;

typedef struct
{
  uint32_t ok, bad;    /* echo request that: checksum ICMP dung / sai theo InetChecksum() cua ban */
} L05_IcmpCsum_t;

volatile L05_Counters_t     l05_rx;
volatile L05_Counters_t     l05_tx;
volatile L05_FrameSummary_t l05_ring[L05_RING_N];
volatile uint32_t           l05_ring_head = 0;
volatile L05_ArpView_t      l05_arp[ARP_TABLE_SIZE];
volatile uint32_t           l05_my_ip = 0;
volatile uint8_t            l05_alias_ip[4] = { 192, 168, 0, 111 };
volatile uint32_t           l05_alias_enable = 1;
volatile L05_Alias_t        l05_alias;
volatile uint32_t           l05_csum_mode = 0;
volatile L05_IpCsum_t       l05_ipcsum;
volatile uint8_t            l05_probe_ip[4] = { 192, 168, 0, 1 };
volatile uint32_t           l05_cmd = 0;
/* Bai tap code */
volatile uint8_t            l05_ex[EX_MAX];
volatile uint8_t            l05_ex_done = 0;
volatile uint8_t            l05_ex_vec[EX_MAX];
volatile uint16_t           l05_ex_live[EX_MAX];
volatile uint16_t           l05_ex_bad[EX_MAX];
volatile L05_Route_t        l05_route;
volatile L05_IcmpCsum_t     l05_icmpcsum;

/* ---------------- Doc/ghi so nhieu byte theo thu tu mang (big-endian) ---------------- */
/* Ban tham chieu module dung noi bo. Bai code 5.1 yeu cau ban tu viet lai cac ham nay. */
static uint16_t Rd16(const uint8_t *p)
{
  return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t Rd32(const uint8_t *p)
{
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void Wr16(uint8_t *p, uint16_t v)
{
  p[0] = (uint8_t)(v >> 8);
  p[1] = (uint8_t)(v & 0xFFU);
}

static void WriteEthHeader(uint8_t *f, const uint8_t *dst, const uint8_t *src, uint16_t type)
{
  memcpy(f + OFS_ETH_DST, dst, 6);
  memcpy(f + OFS_ETH_SRC, src, 6);
  Wr16(f + OFS_ETH_TYPE, type);
}

/* ===================== BAI TAP CODE ===================== */
/*
 * 8 ham nho, de truoc kho sau. Moi ham con TODO tra ve mot gia tri "chua lam"
 * (EX_UNIMPL_xx hoac 0, ghi ro o tung ham) de board bao 3 = TODO chu khong bao SAI.
 *
 *   Bai code  Ham                         l05_ex[]  Cham
 *   5.1       BeRead16/BeRead32/          [0]       offline
 *             BeWrite16/BeWrite32
 *   5.2       ParseEth                    [1]       offline + online (5 frame that)
 *   5.3       ParseArp                    [2]       offline + online (2 goi ARP that)
 *   5.4       ParseIpv4                   [3]       offline + online (5 goi IPv4 that)
 *   5.5       NextHop                     [4]       offline (dung that: l05_route)
 *   5.6       BuildArpReply (bai 5.4)     [5]       offline + online (ARP reply that cho .111)
 *   5.7       BuildEchoReply (bai 5.5)    [6]       offline + online (echo reply that cho .111)
 *   5.8       InetChecksum (bai 5.6)      [7]       offline + online (5 header IPv4 that
 *                                                   + it nhat 1 echo request that: ping .110)
 *
 * Cach xem: them l05_ex, l05_ex_done, l05_ex_vec, l05_ex_live, l05_ex_bad vao Live Expressions.
 * Bai co phan online: l05_ex = 0 nghia la vector offline da DAT, dang cho du lieu that.
 * Sua code xong thi nap lai; hoac ghi l05_cmd = 99 de cham lai.
 * Moi ham nhan "f" la DAU FRAME (byte 0 = MAC dich), giong cac macro OFS_* o tren.
 */

/* ---------- Bai code 5.1: doc/ghi so big-endian (thu tu mang) ---------- */
/*
 * Tren mang, so nhieu byte gui BYTE CAO TRUOC (big-endian). Cortex-M4 luu trong RAM theo
 * little-endian, nen KHONG duoc ep kieu con tro (*(uint16_t *)p): vua sai thu tu byte,
 * vua co the loi khi p le (khong can hang).
 *   BeRead16({0x08, 0x06})            = 0x0806
 *   BeRead32({0xC0, 0xA8, 0x00, 0x6E}) = 0xC0A8006E (192.168.0.110)
 *   BeWrite16(p, 0x0800)  -> p[0] = 0x08, p[1] = 0x00, tra ve 2 (so byte da ghi)
 *   BeWrite32(p, v)       -> 4 byte, byte cao truoc, tra ve 4
 * Chua lam: BeRead16 tra EX_UNIMPL_U16, BeRead32 tra EX_UNIMPL_U32, BeWrite* tra 0.
 * Goi y: dich trai (<<) va OR (|); ep sang uint32_t TRUOC khi dich 24 bit.
 */
static uint16_t BeRead16(const uint8_t *p)
{
  /* TODO bai code 5.1 */
  (void)p;
  return EX_UNIMPL_U16;
}

static uint32_t BeRead32(const uint8_t *p)
{
  /* TODO bai code 5.1 */
  (void)p;
  return EX_UNIMPL_U32;
}

static uint32_t BeWrite16(uint8_t *p, uint16_t v)
{
  /* TODO bai code 5.1 */
  (void)p;
  (void)v;
  return 0U;
}

static uint32_t BeWrite32(uint8_t *p, uint32_t v)
{
  /* TODO bai code 5.1 */
  (void)p;
  (void)v;
  return 0U;
}

/* ---------- Bai code 5.2: giai ma header Ethernet II ---------- */
typedef struct
{
  uint8_t  dst[6];     /* MAC dich (byte 0..5) */
  uint8_t  src[6];     /* MAC nguon (byte 6..11) */
  uint16_t type;       /* EtherType (byte 12..13, big-endian) */
  uint8_t  is_group;   /* 1 neu bit I/G = 1 (bit 0 cua byte dau MAC dich): multicast hoac broadcast */
  uint8_t  is_bcast;   /* 1 neu MAC dich = FF:FF:FF:FF:FF:FF */
} L05_EthHdr_t;

/*
 * f: dau frame, len: so byte co trong f.
 * Tra ve 1 neu giai ma duoc (len >= 14) va dien *out; 0 neu frame ngan hon 14 byte.
 * Chua lam: tra EX_UNIMPL_I32 (-1).
 * Vi du: frame ARP request cua PC -> dst FF:FF:FF:FF:FF:FF, type 0x0806, is_group 1, is_bcast 1.
 *        ping PC gui board        -> dst 00:80:E1:00:00:00, type 0x0800, is_group 0, is_bcast 0.
 * Khi DAT: module dung ham nay de dien dst/src/type trong l05_ring (bit0 cua by_student = 1).
 */
static int32_t ParseEth(const uint8_t *f, uint16_t len, L05_EthHdr_t *out)
{
  /* TODO bai code 5.2: kiem len, memcpy 2 dia chi MAC, BeRead16 cho EtherType,
     is_group tu bit 0 cua f[0], is_bcast khi ca 6 byte dich deu la 0xFF. */
  (void)f;
  (void)len;
  (void)out;
  return EX_UNIMPL_I32;
}

/* ---------- Bai code 5.3: giai ma va kiem tra goi ARP ---------- */
typedef struct
{
  uint16_t htype;      /* phai = 1 (Ethernet) */
  uint16_t ptype;      /* phai = 0x0800 (IPv4) */
  uint8_t  hlen;       /* phai = 6 */
  uint8_t  plen;       /* phai = 4 */
  uint16_t oper;       /* 1 request, 2 reply */
  uint8_t  sha[6];     /* MAC nguoi gui */
  uint32_t spa;        /* IP nguoi gui, dang "doc duoc" 0xC0A80064 */
  uint8_t  tha[6];     /* MAC dich */
  uint32_t tpa;        /* IP dang duoc hoi */
} L05_ArpPkt_t;

/*
 * f: dau frame (nguoi goi da biet EtherType = 0x0806, ham KHONG can kiem EtherType).
 * Dien *out tu cac byte OFS_ARP_* roi kiem tra. Tra ve 1 khi hop le:
 *   len >= 42, htype == 1, ptype == 0x0800, hlen == 6, plen == 4, oper la 1 hoac 2.
 * Sai bat ky dieu nao: tra 0 (noi dung *out khi tra 0 khong duoc cham).
 * Chua lam: tra EX_UNIMPL_I32 (-1).
 * Khi DAT: module dung ham nay de dien arp_op, ip_src, ip_dst trong l05_ring (bit1 cua by_student).
 */
static int32_t ParseArp(const uint8_t *f, uint16_t len, L05_ArpPkt_t *out)
{
  /* TODO bai code 5.3 */
  (void)f;
  (void)len;
  (void)out;
  return EX_UNIMPL_I32;
}

/* ---------- Bai code 5.4: giai ma va kiem tra header IPv4 ---------- */
typedef struct
{
  uint8_t  version;    /* 4 bit cao cua byte 14 */
  uint8_t  ihl;        /* do dai header tinh bang BYTE = (4 bit thap) * 4 */
  uint16_t total_len;  /* Total Length */
  uint16_t id;         /* Identification */
  uint8_t  df;         /* bit Don't Fragment (bit 14 cua word Flags/Offset) */
  uint8_t  mf;         /* bit More Fragments (bit 13) */
  uint16_t frag_off;   /* 13 bit thap: vi tri manh, don vi 8 byte */
  uint8_t  ttl;
  uint8_t  proto;      /* 1 ICMP, 6 TCP, 17 UDP */
  uint16_t csum;       /* Header Checksum (chi doc ra, khong kiem) */
  uint32_t src;        /* IP nguon dang "doc duoc" */
  uint32_t dst;        /* IP dich */
} L05_Ipv4Hdr_t;

/*
 * f: dau frame (nguoi goi da biet EtherType = 0x0800), len: so byte co trong f.
 * Tra ve 1 khi hop le, dong thoi dien *out:
 *   len >= 14 + 20, version == 4, ihl >= 20, len >= 14 + ihl (ca header nam trong bo dem),
 *   total_len >= ihl.
 * Sai bat ky dieu nao: tra 0. Chua lam: tra EX_UNIMPL_I32 (-1).
 * Vi du: ping cua Windows: byte 14 = 0x45 -> version 4, ihl 20; Flags/Offset 0x4000 -> df 1.
 * Khi DAT: module dung ham nay de dien ip_proto, ttl, ip_src, ip_dst (bit2 cua by_student).
 */
static int32_t ParseIpv4(const uint8_t *f, uint16_t len, L05_Ipv4Hdr_t *out)
{
  /* TODO bai code 5.4 */
  (void)f;
  (void)len;
  (void)out;
  return EX_UNIMPL_I32;
}

/* ---------- Bai code 5.5: gui thang hay qua gateway (giong etharp_output) ---------- */
/*
 * dst, myIp, mask, gw: dia chi dang "doc duoc" (0xC0A8006E...). gw = 0: khong co gateway.
 * Ghi vao *hop dia chi ma frame se mang MAC cua no, va tra ve loai L05_HOP_*.
 * Xet DUNG THU TU nhu lwIP (etharp_output + ip4_addr_isbroadcast_u32):
 *   1. dst == 0xFFFFFFFF, dst == 0 (broadcast kieu cu), hoac (dst != myIp, cung mang voi
 *      myIp, va phan host cua dst toan bit 1)              -> L05_HOP_BCAST,   *hop = dst
 *   2. dst thuoc 224.0.0.0/4 (4 bit cao = 1110)           -> L05_HOP_MCAST,   *hop = dst
 *   3. cung mang ((dst & mask) == (myIp & mask)), hoac dst thuoc 169.254.0.0/16 (link-local)
 *                                                         -> L05_HOP_DIRECT,  *hop = dst
 *   4. con lai, gw != 0                                   -> L05_HOP_GATEWAY, *hop = gw
 *   5. con lai, gw == 0                                   -> L05_HOP_NOROUTE, *hop = 0
 * Chua lam: tra EX_UNIMPL_I32 (-1).
 * Khi DAT: module dung ham nay tinh l05_route cho l05_probe_ip voi IP/mask/gw that cua board.
 */
static int32_t NextHop(uint32_t dst, uint32_t myIp, uint32_t mask, uint32_t gw, uint32_t *hop)
{
  /* TODO bai code 5.5 */
  (void)dst;
  (void)myIp;
  (void)mask;
  (void)gw;
  (void)hop;
  return EX_UNIMPL_I32;
}

/* ---------- Bai code 5.6 (= bai tren mach 5.4): tu tra loi ARP ---------- */
/*
 * req : frame ARP request vua nhan (da biet: OPER = 1 va TPA = myIp)
 * r   : bo dem 42 byte da xoa ve 0, ban dien frame ARP reply vao day
 * myIp: dia chi ma board dang "nhan" la cua minh (l05_alias_ip)
 * MAC cua board: gnetif.hwaddr (6 byte)
 * Tra ve so byte can gui (LEN_ARP_FRAME), hoac 0 neu chua lam (khong gui gi).
 * Xem ham SendGratuitousArp() ben duoi: mot vi du day du ve cach dien frame ARP.
 */
static uint16_t BuildArpReply(uint8_t *r, const uint8_t *req, const uint8_t *myIp)
{
  /* TODO bai 5.4:
   *  1. Header Ethernet: MAC dich = ai da hoi (lay o dau trong req?), MAC nguon = board,
   *     EtherType = ETYPE_ARP. Dung WriteEthHeader().
   *  2. HTYPE = 1, PTYPE = 0x0800, HLEN = 6, PLEN = 4, OPER = 2 (reply).
   *  3. SHA/SPA = MAC va IP "cua minh". THA/TPA = MAC va IP cua nguoi hoi.
   *  4. return LEN_ARP_FRAME;
   */
  (void)r;
  (void)req;
  (void)myIp;
  return 0;
}

/* ---------- Bai code 5.7 (= bai tren mach 5.5): tu tra loi ping ---------- */
/*
 * r   : BAN SAO cua frame echo request (n byte, gom header Ethernet). Sua truc tiep tren r.
 * ihl : do dai header IPv4 tinh bang byte (thuong 20). ICMP bat dau o r + OFS_IP + ihl.
 * myIp: l05_alias_ip
 * Tra ve n neu da sua xong, 0 neu chua lam.
 * KHONG can lo checksum o day: sau khi ham tra ve, ApplyChecksums() xu ly theo l05_csum_mode.
 */
static uint16_t BuildEchoReply(uint8_t *r, uint16_t n, uint16_t ihl, const uint8_t *myIp)
{
  /* TODO bai 5.5:
   *  1. MAC dich = MAC nguon cua request; MAC nguon = gnetif.hwaddr.
   *  2. IP dich = IP nguon cua request; IP nguon = myIp.
   *  3. TTL = 64 (de phan biet voi lwIP, lwIP tra loi voi TTL = 255).
   *  4. ICMP type = 0 (echo reply), code = 0. Giu nguyen identifier, sequence, du lieu.
   *  5. return n;
   */
  (void)r;
  (void)ihl;
  (void)myIp;
  (void)n;
  return 0;
}

/* ---------- Bai code 5.8 (= bai tren mach 5.6): checksum Internet (RFC 1071) ---------- */
/*
 * Cong tat ca cac word 16 bit (big-endian) cua data, byte le cuoi cung coi nhu byte cao
 * cua mot word co byte thap = 0. Cong don vao bien 32 bit, roi "gap" phan nho (bit 31..16)
 * cong lai vao 16 bit thap cho toi khi het nho. Ket qua la phan bu 1 (~) cua tong.
 * Kiem tra: tinh tren mot header IPv4 dung (gom ca truong checksum) phai ra 0.
 * Chua lam: tra EX_UNIMPL_U16.
 */
static uint16_t InetChecksum(const uint8_t *data, uint16_t len)
{
  /* TODO bai 5.6: viet ham nay. Goi y: dung Rd16(data) de doc tung word. */
  (void)data;
  (void)len;
  return EX_UNIMPL_U16;
}

/* ===================== HET BAI TAP CODE ===================== */


/* ===================== CHAM BAI (khong can sua, nen tu lam truoc khi doc) ===================== */
static uint8_t s_off[L05_EX_N];                 /* ket qua offline cua tung bai */
static const uint16_t kNeedLive[L05_EX_N] = { 0U, 5U, 2U, 5U, 0U, 1U, 1U, 5U };

static void Inc16(volatile uint16_t *c)
{
  if (*c < 0xFFFFU) (*c)++;
}

/* --- Code tham chieu: cung ket qua voi ban dung, dung de so tren frame that --- */
static int32_t RefEth(const uint8_t *f, uint16_t len, L05_EthHdr_t *o)
{
  static const uint8_t bc[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
  if (len < LEN_ETH_HDR) return 0;
  memcpy(o->dst, f + OFS_ETH_DST, 6);
  memcpy(o->src, f + OFS_ETH_SRC, 6);
  o->type = Rd16(f + OFS_ETH_TYPE);
  o->is_group = (uint8_t)(f[OFS_ETH_DST] & 0x01U);
  o->is_bcast = (uint8_t)((memcmp(f + OFS_ETH_DST, bc, 6) == 0) ? 1U : 0U);
  return 1;
}

static int32_t RefArp(const uint8_t *f, uint16_t len, L05_ArpPkt_t *o)
{
  if (len < LEN_ARP_FRAME) return 0;
  o->htype = Rd16(f + OFS_ARP_HTYPE);
  o->ptype = Rd16(f + OFS_ARP_PTYPE);
  o->hlen = f[OFS_ARP_HLEN];
  o->plen = f[OFS_ARP_PLEN];
  o->oper = Rd16(f + OFS_ARP_OPER);
  memcpy(o->sha, f + OFS_ARP_SHA, 6);
  o->spa = Rd32(f + OFS_ARP_SPA);
  memcpy(o->tha, f + OFS_ARP_THA, 6);
  o->tpa = Rd32(f + OFS_ARP_TPA);
  return (o->htype == 1U && o->ptype == ETYPE_IPV4 && o->hlen == 6U && o->plen == 4U &&
          (o->oper == 1U || o->oper == 2U)) ? 1 : 0;
}

static int32_t RefIpv4(const uint8_t *f, uint16_t len, L05_Ipv4Hdr_t *o)
{
  uint16_t fr;
  if (len < OFS_IP + 20U) return 0;
  o->version = (uint8_t)(f[OFS_IP_VHL] >> 4);
  o->ihl = (uint8_t)((f[OFS_IP_VHL] & 0x0FU) * 4U);
  o->total_len = Rd16(f + OFS_IP_LEN);
  o->id = Rd16(f + OFS_IP_ID);
  fr = Rd16(f + OFS_IP_FRAG);
  o->df = (uint8_t)((fr >> 14) & 1U);
  o->mf = (uint8_t)((fr >> 13) & 1U);
  o->frag_off = (uint16_t)(fr & 0x1FFFU);
  o->ttl = f[OFS_IP_TTL];
  o->proto = f[OFS_IP_PROTO];
  o->csum = Rd16(f + OFS_IP_CSUM);
  o->src = Rd32(f + OFS_IP_SRC);
  o->dst = Rd32(f + OFS_IP_DST);
  return (o->version == 4U && o->ihl >= 20U && len >= OFS_IP + o->ihl && o->total_len >= o->ihl) ? 1 : 0;
}

static int32_t RefNextHop(uint32_t dst, uint32_t my, uint32_t mask, uint32_t gw, uint32_t *hop)
{
  uint32_t same = ((dst & mask) == (my & mask)) ? 1U : 0U;
  *hop = dst;
  if (dst == 0xFFFFFFFFUL || dst == 0U ||
      (dst != my && same && (dst & ~mask) == ~mask)) return L05_HOP_BCAST;
  if ((dst & 0xF0000000UL) == 0xE0000000UL) return L05_HOP_MCAST;
  if (same || (dst & 0xFFFF0000UL) == 0xA9FE0000UL) return L05_HOP_DIRECT;
  if (gw != 0U) { *hop = gw; return L05_HOP_GATEWAY; }
  *hop = 0U;
  return L05_HOP_NOROUTE;
}

static int EqEth(const L05_EthHdr_t *a, const L05_EthHdr_t *b)
{
  return memcmp(a->dst, b->dst, 6) == 0 && memcmp(a->src, b->src, 6) == 0 && a->type == b->type &&
         a->is_group == b->is_group && a->is_bcast == b->is_bcast;
}

static int EqArp(const L05_ArpPkt_t *a, const L05_ArpPkt_t *b)
{
  return a->htype == b->htype && a->ptype == b->ptype && a->hlen == b->hlen && a->plen == b->plen &&
         a->oper == b->oper && memcmp(a->sha, b->sha, 6) == 0 && a->spa == b->spa &&
         memcmp(a->tha, b->tha, 6) == 0 && a->tpa == b->tpa;
}

static int EqIp(const L05_Ipv4Hdr_t *a, const L05_Ipv4Hdr_t *b)
{
  return a->version == b->version && a->ihl == b->ihl && a->total_len == b->total_len &&
         a->id == b->id && a->df == b->df && a->mf == b->mf && a->frag_off == b->frag_off &&
         a->ttl == b->ttl && a->proto == b->proto && a->csum == b->csum &&
         a->src == b->src && a->dst == b->dst;
}

/* --- Vector thu (tinh san va kiem bang chuong trinh doc lap). PC 1C:69:7A:0B:2C:4D .100,
       router 50:C7:BF:11:22:33 .1, board 00:80:E1:00:00:00 .110, alias .111 --- */
static const uint8_t kArpReq[42] = {          /* PC hoi "ai co .110?" (broadcast) */
  0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x1C, 0x69, 0x7A, 0x0B, 0x2C, 0x4D, 0x08, 0x06,
  0x00, 0x01, 0x08, 0x00, 0x06, 0x04, 0x00, 0x01, 0x1C, 0x69, 0x7A, 0x0B, 0x2C, 0x4D,
  0xC0, 0xA8, 0x00, 0x64, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xC0, 0xA8, 0x00, 0x6E,
};
static const uint8_t kPing1[74] = {           /* ping 32 byte, PC -> .111, checksum that */
  0x00, 0x80, 0xE1, 0x00, 0x00, 0x00, 0x1C, 0x69, 0x7A, 0x0B, 0x2C, 0x4D, 0x08, 0x00,
  0x45, 0x00, 0x00, 0x3C, 0x3C, 0x1A, 0x00, 0x00, 0x80, 0x01, 0x7C, 0x83, 0xC0, 0xA8,
  0x00, 0x64, 0xC0, 0xA8, 0x00, 0x6F, 0x08, 0x00, 0x4D, 0x31, 0x00, 0x01, 0x00, 0x2A,
  0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x6B, 0x6C, 0x6D, 0x6E,
  0x6F, 0x70, 0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0x77, 0x61, 0x62, 0x63, 0x64, 0x65,
  0x66, 0x67, 0x68, 0x69,
};
static const uint8_t kEthV3[14] = {           /* IPv6 multicast 33:33:00:00:00:01 */
  0x33, 0x33, 0x00, 0x00, 0x00, 0x01, 0x1C, 0x69, 0x7A, 0x0B, 0x2C, 0x4D, 0x86, 0xDD,
};
static const uint8_t kEthV4[14] = {           /* nhom nhung KHONG phai broadcast */
  0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFE, 0x50, 0xC7, 0xBF, 0x11, 0x22, 0x33, 0x08, 0x00,
};
static const uint8_t kIp2[34] = {             /* UDP broadcast, DF = 1, TTL 64 */
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00,
  0x45, 0x00, 0x00, 0x30, 0x12, 0x34, 0x40, 0x00, 0x40, 0x11, 0xA5, 0xCB, 0xC0, 0xA8,
  0x00, 0x6E, 0xC0, 0xA8, 0x00, 0xFF,
};
static const uint8_t kIp3[38] = {             /* IHL 6 (co option), manh: MF = 1, offset 185 */
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00,
  0x46, 0x00, 0x05, 0xDC, 0xAB, 0xCD, 0x20, 0xB9, 0x40, 0x01, 0x91, 0xD6, 0xC0, 0xA8,
  0x00, 0x01, 0xC0, 0xA8, 0x00, 0x6E, 0x94, 0x04, 0x00, 0x00,
};
static const uint8_t kArpReq2[42] = {         /* PC hoi .111 */
  0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x1C, 0x69, 0x7A, 0x0B, 0x2C, 0x4D, 0x08, 0x06,
  0x00, 0x01, 0x08, 0x00, 0x06, 0x04, 0x00, 0x01, 0x1C, 0x69, 0x7A, 0x0B, 0x2C, 0x4D,
  0xC0, 0xA8, 0x00, 0x64, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xC0, 0xA8, 0x00, 0x6F,
};
static const uint8_t kArpRep2[42] = {         /* dap an: board tra loi PC */
  0x1C, 0x69, 0x7A, 0x0B, 0x2C, 0x4D, 0x00, 0x80, 0xE1, 0x00, 0x00, 0x00, 0x08, 0x06,
  0x00, 0x01, 0x08, 0x00, 0x06, 0x04, 0x00, 0x02, 0x00, 0x80, 0xE1, 0x00, 0x00, 0x00,
  0xC0, 0xA8, 0x00, 0x6F, 0x1C, 0x69, 0x7A, 0x0B, 0x2C, 0x4D, 0xC0, 0xA8, 0x00, 0x64,
};
static const uint8_t kArpReq3[42] = {         /* router hoi .111 */
  0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x50, 0xC7, 0xBF, 0x11, 0x22, 0x33, 0x08, 0x06,
  0x00, 0x01, 0x08, 0x00, 0x06, 0x04, 0x00, 0x01, 0x50, 0xC7, 0xBF, 0x11, 0x22, 0x33,
  0xC0, 0xA8, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xC0, 0xA8, 0x00, 0x6F,
};
static const uint8_t kArpRep3[42] = {         /* dap an: board tra loi router */
  0x50, 0xC7, 0xBF, 0x11, 0x22, 0x33, 0x00, 0x80, 0xE1, 0x00, 0x00, 0x00, 0x08, 0x06,
  0x00, 0x01, 0x08, 0x00, 0x06, 0x04, 0x00, 0x02, 0x00, 0x80, 0xE1, 0x00, 0x00, 0x00,
  0xC0, 0xA8, 0x00, 0x6F, 0x50, 0xC7, 0xBF, 0x11, 0x22, 0x33, 0xC0, 0xA8, 0x00, 0x01,
};
static const uint8_t kEcho1[74] = {           /* dap an cho kPing1 (checksum: khong cham) */
  0x1C, 0x69, 0x7A, 0x0B, 0x2C, 0x4D, 0x00, 0x80, 0xE1, 0x00, 0x00, 0x00, 0x08, 0x00,
  0x45, 0x00, 0x00, 0x3C, 0x3C, 0x1A, 0x00, 0x00, 0x40, 0x01, 0x00, 0x00, 0xC0, 0xA8,
  0x00, 0x6F, 0xC0, 0xA8, 0x00, 0x64, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x2A,
  0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x6B, 0x6C, 0x6D, 0x6E,
  0x6F, 0x70, 0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0x77, 0x61, 0x62, 0x63, 0x64, 0x65,
  0x66, 0x67, 0x68, 0x69,
};
static const uint8_t kPing2[50] = {           /* router ping .111, IHL 6 (option NOP NOP NOP EOL) */
  0x00, 0x80, 0xE1, 0x00, 0x00, 0x00, 0x50, 0xC7, 0xBF, 0x11, 0x22, 0x33, 0x08, 0x00,
  0x46, 0x00, 0x00, 0x24, 0x12, 0x34, 0x00, 0x00, 0x80, 0x01, 0xA3, 0xE3, 0xC0, 0xA8,
  0x00, 0x01, 0xC0, 0xA8, 0x00, 0x6F, 0x01, 0x01, 0x01, 0x00, 0x08, 0x00, 0x19, 0x26,
  0x00, 0x02, 0x00, 0x07, 0x70, 0x69, 0x6E, 0x67,
};
static const uint8_t kEcho2[50] = {           /* dap an cho kPing2 */
  0x50, 0xC7, 0xBF, 0x11, 0x22, 0x33, 0x00, 0x80, 0xE1, 0x00, 0x00, 0x00, 0x08, 0x00,
  0x46, 0x00, 0x00, 0x24, 0x12, 0x34, 0x00, 0x00, 0x40, 0x01, 0x00, 0x00, 0xC0, 0xA8,
  0x00, 0x6F, 0xC0, 0xA8, 0x00, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x02, 0x00, 0x07, 0x70, 0x69, 0x6E, 0x67,
};
static const uint8_t kAliasIp[4] = { 192, 168, 0, 111 };

/* Dem vector; vector SAI dau tien duoc ghi vao *bad roi tra EX_FAIL */
#define EXCHK(cond)  do { n++; if (!(cond)) { *bad = n; return EX_FAIL; } } while (0)

static uint8_t ExOff0(uint8_t *bad)            /* 5.1 */
{
  static const uint8_t in[13] = { 0x55, 0x08, 0x06, 0xC0, 0xA8, 0x00, 0x6E, 0x80, 0x00, 0x00, 0x01, 0xFF, 0x00 };
  static const uint8_t w16[4] = { 0x55, 0x08, 0x00, 0x55 };
  static const uint8_t w32[6] = { 0x55, 0xC0, 0xA8, 0x00, 0x6F, 0x55 };
  uint8_t b[8];
  uint8_t n = 0;
  uint32_t r16, r32;

  memset(b, 0x55, sizeof(b));
  r16 = BeWrite16(b + 1, 0x0800U);
  if (BeRead16(in + 1) == EX_UNIMPL_U16 || BeRead32(in + 3) == EX_UNIMPL_U32 || r16 == 0U) return EX_TODO;
  EXCHK(r16 == 2U && memcmp(b, w16, 4) == 0);                     /* 1 */
  memset(b, 0x55, sizeof(b));
  r32 = BeWrite32(b + 1, 0xC0A8006FUL);
  if (r32 == 0U) return EX_TODO;
  EXCHK(r32 == 4U && memcmp(b, w32, 6) == 0);                     /* 2 */
  EXCHK(BeRead16(in + 1) == 0x0806U);                             /* 3: dia chi le */
  EXCHK(BeRead16(in + 3) == 0xC0A8U);                             /* 4 */
  EXCHK(BeRead16(in + 11) == 0xFF00U);                            /* 5 */
  EXCHK(BeRead32(in + 3) == 0xC0A8006EUL);                        /* 6 */
  EXCHK(BeRead32(in + 7) == 0x80000001UL);                        /* 7 */
  return EX_PASS;
}

static uint8_t ExOff1(uint8_t *bad)            /* 5.2 */
{
  static const L05_EthHdr_t e1 = { { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF }, { 0x1C, 0x69, 0x7A, 0x0B, 0x2C, 0x4D }, 0x0806U, 1U, 1U };
  static const L05_EthHdr_t e2 = { { 0x00, 0x80, 0xE1, 0x00, 0x00, 0x00 }, { 0x1C, 0x69, 0x7A, 0x0B, 0x2C, 0x4D }, 0x0800U, 0U, 0U };
  static const L05_EthHdr_t e3 = { { 0x33, 0x33, 0x00, 0x00, 0x00, 0x01 }, { 0x1C, 0x69, 0x7A, 0x0B, 0x2C, 0x4D }, 0x86DDU, 1U, 0U };
  static const L05_EthHdr_t e4 = { { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFE }, { 0x50, 0xC7, 0xBF, 0x11, 0x22, 0x33 }, 0x0800U, 1U, 0U };
  L05_EthHdr_t o;
  int32_t r;
  uint8_t n = 0;

  memset(&o, 0, sizeof(o));
  r = ParseEth(kArpReq, 42U, &o);
  if (r == EX_UNIMPL_I32) return EX_TODO;
  EXCHK(r == 1 && EqEth(&o, &e1));                                /* 1: ARP broadcast */
  memset(&o, 0, sizeof(o));
  EXCHK(ParseEth(kPing1, 74U, &o) == 1 && EqEth(&o, &e2));        /* 2: unicast toi board */
  memset(&o, 0, sizeof(o));
  EXCHK(ParseEth(kEthV3, 14U, &o) == 1 && EqEth(&o, &e3));        /* 3: multicast IPv6 */
  memset(&o, 0, sizeof(o));
  EXCHK(ParseEth(kEthV4, 14U, &o) == 1 && EqEth(&o, &e4));        /* 4: nhom, khong broadcast */
  EXCHK(ParseEth(kPing1, 13U, &o) == 0);                          /* 5: qua ngan */
  return EX_PASS;
}

static uint8_t ExOff2(uint8_t *bad)            /* 5.3 */
{
  static const L05_ArpPkt_t a1 = { 1U, 0x0800U, 6U, 4U, 1U, { 0x1C, 0x69, 0x7A, 0x0B, 0x2C, 0x4D }, 0xC0A80064UL,
                                   { 0, 0, 0, 0, 0, 0 }, 0xC0A8006EUL };
  static const L05_ArpPkt_t a2 = { 1U, 0x0800U, 6U, 4U, 2U, { 0x00, 0x80, 0xE1, 0x00, 0x00, 0x00 }, 0xC0A8006FUL,
                                   { 0x1C, 0x69, 0x7A, 0x0B, 0x2C, 0x4D }, 0xC0A80064UL };
  /* cac bien the khong hop le cua kArpReq: {vi tri byte, gia tri moi} */
  static const uint8_t mut[5][2] = { { 21, 3 }, { 16, 0x86 }, { 18, 8 }, { 15, 6 }, { 19, 16 } };
  L05_ArpPkt_t o;
  uint8_t t[42];
  int32_t r;
  uint8_t n = 0;

  memset(&o, 0, sizeof(o));
  r = ParseArp(kArpReq, 42U, &o);
  if (r == EX_UNIMPL_I32) return EX_TODO;
  EXCHK(r == 1 && EqArp(&o, &a1));                                /* 1: request */
  memset(&o, 0, sizeof(o));
  EXCHK(ParseArp(kArpRep2, 42U, &o) == 1 && EqArp(&o, &a2));      /* 2: reply */
  EXCHK(ParseArp(kArpReq, 41U, &o) == 0);                         /* 3: thieu 1 byte */
  for (uint32_t i = 0; i < 5U; i++)                               /* 4..8: oper 3, ptype 0x8600, hlen 8, htype 6, plen 16 */
  {
    memcpy(t, kArpReq, 42);
    t[mut[i][0]] = mut[i][1];
    EXCHK(ParseArp(t, 42U, &o) == 0);
  }
  return EX_PASS;
}

static uint8_t ExOff3(uint8_t *bad)            /* 5.4 */
{
  static const L05_Ipv4Hdr_t i1 = { 4U, 20U, 60U, 0x3C1AU, 0U, 0U, 0U, 128U, 1U, 0x7C83U, 0xC0A80064UL, 0xC0A8006FUL };
  static const L05_Ipv4Hdr_t i2 = { 4U, 20U, 48U, 0x1234U, 1U, 0U, 0U, 64U, 17U, 0xA5CBU, 0xC0A8006EUL, 0xC0A800FFUL };
  static const L05_Ipv4Hdr_t i3 = { 4U, 24U, 1500U, 0xABCDU, 0U, 1U, 185U, 64U, 1U, 0x91D6U, 0xC0A80001UL, 0xC0A8006EUL };
  L05_Ipv4Hdr_t o;
  uint8_t t[34];
  int32_t r;
  uint8_t n = 0;

  memset(&o, 0, sizeof(o));
  r = ParseIpv4(kPing1, 74U, &o);
  if (r == EX_UNIMPL_I32) return EX_TODO;
  EXCHK(r == 1 && EqIp(&o, &i1));                                 /* 1: ping */
  memset(&o, 0, sizeof(o));
  EXCHK(ParseIpv4(kIp2, 34U, &o) == 1 && EqIp(&o, &i2));          /* 2: DF */
  memset(&o, 0, sizeof(o));
  EXCHK(ParseIpv4(kIp3, 38U, &o) == 1 && EqIp(&o, &i3));          /* 3: IHL 6, MF, offset */
  EXCHK(ParseIpv4(kPing1, 33U, &o) == 0);                         /* 4: qua ngan */
  memcpy(t, kPing1, 34); t[14] = 0x65U;
  EXCHK(ParseIpv4(t, 34U, &o) == 0);                              /* 5: version 6 */
  memcpy(t, kPing1, 34); t[14] = 0x44U;
  EXCHK(ParseIpv4(t, 34U, &o) == 0);                              /* 6: IHL 4 (16 byte) */
  memcpy(t, kPing1, 34); t[14] = 0x46U;
  EXCHK(ParseIpv4(t, 34U, &o) == 0);                              /* 7: header 24 byte, bo dem chi co 20 */
  memcpy(t, kPing1, 34); t[16] = 0x00U; t[17] = 0x10U;
  EXCHK(ParseIpv4(t, 34U, &o) == 0);                              /* 8: total_len 16 < ihl */
  return EX_PASS;
}

static uint8_t ExOff4(uint8_t *bad)            /* 5.5 */
{
  typedef struct { uint32_t dst, mask, gw; int32_t kind; uint32_t hop; } V;
  static const V v[12] = {
    { 0xC0A80064UL, 0xFFFFFF00UL, 0xC0A80001UL, L05_HOP_DIRECT,  0xC0A80064UL },  /* 1  PC cung mang */
    { 0x08080808UL, 0xFFFFFF00UL, 0xC0A80001UL, L05_HOP_GATEWAY, 0xC0A80001UL },  /* 2  Internet */
    { 0xC0A800FFUL, 0xFFFFFF00UL, 0xC0A80001UL, L05_HOP_BCAST,   0xC0A800FFUL },  /* 3  broadcast mang */
    { 0xFFFFFFFFUL, 0xFFFFFF00UL, 0xC0A80001UL, L05_HOP_BCAST,   0xFFFFFFFFUL },  /* 4  broadcast chung */
    { 0xE00000FBUL, 0xFFFFFF00UL, 0xC0A80001UL, L05_HOP_MCAST,   0xE00000FBUL },  /* 5  mDNS */
    { 0xC0A800C8UL, 0xFFFFFF80UL, 0xC0A80001UL, L05_HOP_GATEWAY, 0xC0A80001UL },  /* 6  .200 voi /25 */
    { 0xC0A8007FUL, 0xFFFFFF80UL, 0xC0A80001UL, L05_HOP_BCAST,   0xC0A8007FUL },  /* 7  .127 la bcast cua /25 */
    { 0x08080808UL, 0xFFFFFF00UL, 0x00000000UL, L05_HOP_NOROUTE, 0x00000000UL },  /* 8  khong co gateway */
    { 0xA9FE0102UL, 0xFFFFFF00UL, 0xC0A80001UL, L05_HOP_DIRECT,  0xA9FE0102UL },  /* 9  link-local */
    { 0xC0A80505UL, 0xFFFF0000UL, 0xC0A80001UL, L05_HOP_DIRECT,  0xC0A80505UL },  /* 10 /16 */
    { 0xC0A800FFUL, 0xFFFF0000UL, 0xC0A80001UL, L05_HOP_DIRECT,  0xC0A800FFUL },  /* 11 .255 voi /16: KHONG la bcast */
    { 0x00000000UL, 0xFFFFFF00UL, 0xC0A80001UL, L05_HOP_BCAST,   0x00000000UL },  /* 12 0.0.0.0 */
  };
  uint32_t hop = 0x12345678UL;
  int32_t r;
  uint8_t n = 0;

  r = NextHop(v[0].dst, 0xC0A8006EUL, v[0].mask, v[0].gw, &hop);
  if (r == EX_UNIMPL_I32) return EX_TODO;
  for (uint32_t i = 0; i < 12U; i++)
  {
    hop = 0x12345678UL;
    r = NextHop(v[i].dst, 0xC0A8006EUL, v[i].mask, v[i].gw, &hop);
    EXCHK(r == v[i].kind && hop == v[i].hop);
  }
  return EX_PASS;
}

/* So frame cua ban voi dap an; dap an viet voi MAC board 00:80:E1:00:00:00, thay bang
   gnetif.hwaddr that. skip1/skip2: vi tri 2 byte khong cham (checksum), 0xFFFF = khong bo qua */
static int ExCmpFrame(const uint8_t *got, const uint8_t *exp, uint16_t n, uint16_t skip1, uint16_t skip2)
{
  for (uint16_t i = 0; i < n; i++)
  {
    uint8_t e = exp[i];
    if (skip1 != 0xFFFFU && (i == skip1 || i == skip1 + 1U)) continue;
    if (skip2 != 0xFFFFU && (i == skip2 || i == skip2 + 1U)) continue;
    if (i >= 6U && i < 12U) e = gnetif.hwaddr[i - 6U];
    if (exp[12] == 0x08U && exp[13] == 0x06U && i >= OFS_ARP_SHA && i < OFS_ARP_SHA + 6U) e = gnetif.hwaddr[i - OFS_ARP_SHA];
    if (got[i] != e) return 0;
  }
  return 1;
}

static uint8_t ExOff5(uint8_t *bad)            /* 5.6 */
{
  uint8_t r[42];
  uint16_t m;
  uint8_t n = 0;

  memset(r, 0, sizeof(r));
  m = BuildArpReply(r, kArpReq2, kAliasIp);
  if (m == 0U) return EX_TODO;
  EXCHK(m == LEN_ARP_FRAME && ExCmpFrame(r, kArpRep2, 42U, 0xFFFFU, 0xFFFFU));   /* 1: PC hoi */
  memset(r, 0, sizeof(r));
  m = BuildArpReply(r, kArpReq3, kAliasIp);
  EXCHK(m == LEN_ARP_FRAME && ExCmpFrame(r, kArpRep3, 42U, 0xFFFFU, 0xFFFFU));   /* 2: router hoi */
  return EX_PASS;
}

static uint8_t ExOff6(uint8_t *bad)            /* 5.7 */
{
  uint8_t r[74];
  uint16_t m;
  uint8_t n = 0;

  memcpy(r, kPing1, 74);
  m = BuildEchoReply(r, 74U, 20U, kAliasIp);
  if (m == 0U) return EX_TODO;
  EXCHK(m == 74U && ExCmpFrame(r, kEcho1, 74U, OFS_IP_CSUM, 36U));                 /* 1: IHL 5 */
  memcpy(r, kPing2, 50);
  m = BuildEchoReply(r, 50U, 24U, kAliasIp);
  EXCHK(m == 50U && ExCmpFrame(r, kEcho2, 50U, OFS_IP_CSUM, 40U));                 /* 2: IHL 6 */
  return EX_PASS;
}

static uint8_t ExOff7(uint8_t *bad)            /* 5.8 */
{
  static const uint8_t odd[3] = { 0x01, 0x02, 0x03 };
  static const uint8_t carry[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x01 };
  uint8_t t[40];
  uint16_t c;
  uint8_t n = 0;

  memcpy(t, kPing1 + OFS_IP, 20); t[10] = 0U; t[11] = 0U;
  c = InetChecksum(t, 20U);
  if (c == EX_UNIMPL_U16) return EX_TODO;
  EXCHK(c == 0x7C83U);                                            /* 1: header, truong csum = 0 */
  EXCHK(InetChecksum(kPing1 + OFS_IP, 20U) == 0x0000U);           /* 2: header dung, gom csum -> 0 */
  EXCHK(InetChecksum(odd, 3U) == 0xFBFDU);                        /* 3: do dai le */
  EXCHK(InetChecksum(carry, 6U) == 0xFFFEU);                      /* 4: phai gap nho 2 lan */
  memcpy(t, kPing1 + 34, 40); t[2] = 0U; t[3] = 0U;
  EXCHK(InetChecksum(t, 40U) == 0x4D31U);                         /* 5: ICMP echo request */
  EXCHK(InetChecksum(t, 0U) == 0xFFFFU);                          /* 6: rong */
  return EX_PASS;
}

/* Tinh l05_ex[] tu ket qua offline + online */
static void ExUpdate(void)
{
  for (uint32_t i = 0; i < L05_EX_N; i++)
  {
    uint8_t st = s_off[i];
    if (st == EX_PASS)
    {
      if (l05_ex_bad[i] != 0U) st = EX_FAIL;
      else if (l05_ex_live[i] < kNeedLive[i] || (i == 7U && l05_icmpcsum.ok == 0U)) st = EX_NOT_RUN;
      else { /* DAT ca offline va online */ }
    }
    l05_ex[i] = st;
  }
  l05_ex_done = Ex_CountPass(l05_ex, L05_EX_N);
}

static void ExRunOffline(void)
{
  uint8_t (*const fn[L05_EX_N])(uint8_t *) = { ExOff0, ExOff1, ExOff2, ExOff3, ExOff4, ExOff5, ExOff6, ExOff7 };
  for (uint32_t i = 0; i < L05_EX_N; i++)
  {
    uint8_t bad = 0;
    s_off[i] = fn[i](&bad);
    l05_ex_vec[i] = bad;
    l05_ex_live[i] = 0U;
    l05_ex_bad[i] = 0U;
  }
  l05_icmpcsum.ok = 0U;
  l05_icmpcsum.bad = 0U;
  ExUpdate();
}

/* --- Cham online: so ham cua ban voi code tham chieu tren frame THAT --- */
static void ExOnlineEth(const uint8_t *f, uint16_t len)
{
  L05_EthHdr_t a, b;
  int32_t ra, rb;
  if (s_off[1] != EX_PASS) return;
  memset(&a, 0, sizeof(a)); memset(&b, 0, sizeof(b));
  ra = ParseEth(f, len, &a);
  rb = RefEth(f, len, &b);
  if (ra == rb && (rb != 1 || EqEth(&a, &b))) Inc16(&l05_ex_live[1]); else Inc16(&l05_ex_bad[1]);
}

static void ExOnlineArp(const uint8_t *f, uint16_t len)
{
  L05_ArpPkt_t a, b;
  int32_t ra, rb;
  if (s_off[2] != EX_PASS) return;
  memset(&a, 0, sizeof(a)); memset(&b, 0, sizeof(b));
  ra = ParseArp(f, len, &a);
  rb = RefArp(f, len, &b);
  if (ra == rb && (rb != 1 || EqArp(&a, &b))) Inc16(&l05_ex_live[2]); else Inc16(&l05_ex_bad[2]);
}

/* Goi IPv4 that: cham ParseIpv4 (bai 5.4) va checksum header bang InetChecksum (bai 5.8) */
static void ExOnlineIp(const uint8_t *f, uint16_t len)
{
  L05_Ipv4Hdr_t a, b;
  int32_t ra, rb;
  memset(&a, 0, sizeof(a)); memset(&b, 0, sizeof(b));
  rb = RefIpv4(f, len, &b);
  if (s_off[3] == EX_PASS)
  {
    ra = ParseIpv4(f, len, &a);
    if (ra == rb && (rb != 1 || EqIp(&a, &b))) Inc16(&l05_ex_live[3]); else Inc16(&l05_ex_bad[3]);
  }
  if (s_off[7] == EX_PASS && rb == 1)
  {
    /* MAC da bo frame sai checksum, nen header that nao cung phai cho tong = 0 */
    if (InetChecksum(f + OFS_IP, b.ihl) == 0U) Inc16(&l05_ex_live[7]); else Inc16(&l05_ex_bad[7]);
  }
}

/* Bonus bai 5.8: echo request that (ping .110 hoac .111), checksum tren CA thong diep ICMP phai = 0 */
static void ExOnlineIcmp(const uint8_t *f, uint16_t len)
{
  L05_Ipv4Hdr_t b;
  memset(&b, 0, sizeof(b));
  if (s_off[7] != EX_PASS || RefIpv4(f, len, &b) != 1 || b.proto != 1U) return;
  if (b.total_len < b.ihl + 8U || OFS_IP + b.total_len > len) return;   /* khong du byte trong mau */
  if (f[OFS_IP + b.ihl + OFS_ICMP_TYPE] != 8U) return;
  if (InetChecksum(f + OFS_IP + b.ihl, (uint16_t)(b.total_len - b.ihl)) == 0U)
  {
    l05_icmpcsum.ok++;
  }
  else
  {
    l05_icmpcsum.bad++;
    Inc16(&l05_ex_bad[7]);
  }
}

/* ARP reply ban vua dung cho mot request THAT: kiem tung truong */
static void ExCheckArpReply(const uint8_t *req, const uint8_t *r, uint16_t m, const uint8_t *myIp)
{
  int ok = (m == LEN_ARP_FRAME) &&
           memcmp(r + OFS_ETH_DST, req + OFS_ETH_SRC, 6) == 0 &&
           memcmp(r + OFS_ETH_SRC, gnetif.hwaddr, 6) == 0 &&
           Rd16(r + OFS_ETH_TYPE) == ETYPE_ARP && Rd16(r + OFS_ARP_HTYPE) == 1U &&
           Rd16(r + OFS_ARP_PTYPE) == ETYPE_IPV4 && r[OFS_ARP_HLEN] == 6U && r[OFS_ARP_PLEN] == 4U &&
           Rd16(r + OFS_ARP_OPER) == 2U &&
           memcmp(r + OFS_ARP_SHA, gnetif.hwaddr, 6) == 0 && memcmp(r + OFS_ARP_SPA, myIp, 4) == 0 &&
           memcmp(r + OFS_ARP_THA, req + OFS_ARP_SHA, 6) == 0 && memcmp(r + OFS_ARP_TPA, req + OFS_ARP_SPA, 4) == 0;
  if (ok) Inc16(&l05_ex_live[5]); else Inc16(&l05_ex_bad[5]);
}

/* Echo reply ban vua dung tu mot echo request THAT (req: hlen byte dau cua request) */
static void ExCheckEchoReply(const uint8_t *req, uint16_t hlen, const uint8_t *r, uint16_t n, uint16_t m,
                             uint16_t ihl, const uint8_t *myIp)
{
  uint16_t icmp = (uint16_t)(OFS_IP + ihl);
  uint16_t lim = (n < hlen) ? n : hlen;
  int ok = (m == n) &&
           memcmp(r + OFS_ETH_DST, req + OFS_ETH_SRC, 6) == 0 &&
           memcmp(r + OFS_ETH_SRC, gnetif.hwaddr, 6) == 0 &&
           memcmp(r + OFS_IP_SRC, myIp, 4) == 0 && memcmp(r + OFS_IP_DST, req + OFS_IP_SRC, 4) == 0 &&
           r[OFS_IP_TTL] == 64U && r[icmp + OFS_ICMP_TYPE] == 0U && r[icmp + OFS_ICMP_CODE] == 0U;
  /* phan con lai (tru dia chi, TTL, type/code va 2 checksum) phai giu nguyen */
  for (uint16_t i = LEN_ETH_HDR; ok && i < lim; i++)
  {
    if (i == OFS_IP_TTL || (i >= OFS_IP_CSUM && i < OFS_IP_DST + 4U) ||
        (i >= icmp && i < icmp + 4U)) continue;
    if (r[i] != req[i]) ok = 0;
  }
  if (ok) Inc16(&l05_ex_live[6]); else Inc16(&l05_ex_bad[6]);
}

/* Chon ham cua ban (khi DAT) hoac code tham chieu, dung cho l05_ring va l05_route */
static int32_t UseEth(const uint8_t *f, uint16_t len, L05_EthHdr_t *o, uint8_t *by)
{
  if (l05_ex[1] == EX_PASS) { *by |= 0x01U; return ParseEth(f, len, o); }
  return RefEth(f, len, o);
}

static int32_t UseArp(const uint8_t *f, uint16_t len, L05_ArpPkt_t *o, uint8_t *by)
{
  if (l05_ex[2] == EX_PASS) { *by |= 0x02U; return ParseArp(f, len, o); }
  return RefArp(f, len, o);
}

static int32_t UseIpv4(const uint8_t *f, uint16_t len, L05_Ipv4Hdr_t *o, uint8_t *by)
{
  if (l05_ex[3] == EX_PASS) { *by |= 0x04U; return ParseIpv4(f, len, o); }
  return RefIpv4(f, len, o);
}

/* ===================== HET PHAN CHAM ===================== */


static netif_input_fn      s_oldInput = NULL;
static netif_linkoutput_fn s_oldLinkOutput = NULL;
static uint32_t            s_tickArp = 0;

/* Mau frame that cho phan cham online (chep trong hook, cham trong L05_MainFunction) */
static uint8_t  s_smpEth[LEN_ETH_HDR], s_smpArp[LEN_ARP_FRAME], s_smpIp[L05_HDR_COPY], s_smpIcmp[L05_ICMP_SMP];
static uint16_t s_smpEthLen, s_smpArpLen, s_smpIpLen, s_smpIcmpLen;
static uint8_t  s_smpNew;   /* bit0 eth, bit1 arp, bit2 ip, bit3 icmp */

/* Dien checksum IPv4 header va ICMP cua frame echo reply tu dung, theo l05_csum_mode */
static void ApplyChecksums(uint8_t *r, uint16_t ihl)
{
  uint8_t *ip = r + OFS_IP;
  uint8_t *icmp = ip + ihl;
  uint16_t icmpLen = (uint16_t)(Rd16(r + OFS_IP_LEN) - ihl);

  /* Giong lwIP khi CHECKSUM_GEN_IP/ICMP = 0: ghi 0, MAC se tinh va chen khi gui
     (descriptor Tx co CIC = 11, xem TxConfig trong LWIP/Target/ethernetif.c) */
  Wr16(r + OFS_IP_CSUM, 0);
  Wr16(icmp + OFS_ICMP_CSUM, 0);

  if (l05_csum_mode == 1U)
  {
    /* InetChecksum con TODO thi giu 0 (MAC chen), giong truoc khi co bo cham */
    if (s_off[7] != EX_TODO)
    {
      Wr16(r + OFS_IP_CSUM, InetChecksum(ip, ihl));
      Wr16(icmp + OFS_ICMP_CSUM, InetChecksum(icmp, icmpLen));
    }
  }
  else if (l05_csum_mode == 2U)
  {
    Wr16(r + OFS_IP_CSUM, 0xBEEFU);
    Wr16(icmp + OFS_ICMP_CSUM, 0xBEEFU);
  }
  else
  {
    /* mode 0: de nguyen 0 */
  }
}

/* Gui q (da dien n byte) qua gnetif.linkoutput roi giai phong. n = 0: TODO chua lam, khong gui. */
static void SendOrDrop(struct pbuf *q, uint16_t n, volatile uint32_t *okCounter)
{
  if (n == 0U)
  {
    l05_alias.todo++;
  }
  else
  {
    if (n < q->tot_len)
    {
      pbuf_realloc(q, n);
    }
    /* low_level_output() goi HAL_ETH_Transmit() ban polling: return khi DMA da gui xong,
       nen giai phong pbuf ngay sau day la an toan (lwIP cung lam vay). */
    if (gnetif.linkoutput(&gnetif, q) == ERR_OK)
    {
      (*okCounter)++;
    }
    else
    {
      l05_alias.tx_err++;
    }
  }
  pbuf_free(q);
}

/* Vi du day du: gratuitous ARP = ARP request ma SPA = TPA = dia chi cua chinh minh, gui broadcast */
static void SendGratuitousArp(const uint8_t *myIp)
{
  static const uint8_t bcast[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
  struct pbuf *q = pbuf_alloc(PBUF_RAW, LEN_ARP_FRAME, PBUF_RAM);
  uint8_t *r;

  if (q == NULL)
  {
    l05_alias.tx_err++;
    return;
  }
  r = (uint8_t *)q->payload;
  memset(r, 0, LEN_ARP_FRAME);
  WriteEthHeader(r, bcast, gnetif.hwaddr, ETYPE_ARP);
  Wr16(r + OFS_ARP_HTYPE, 1U);
  Wr16(r + OFS_ARP_PTYPE, ETYPE_IPV4);
  r[OFS_ARP_HLEN] = 6U;
  r[OFS_ARP_PLEN] = 4U;
  Wr16(r + OFS_ARP_OPER, 1U);
  memcpy(r + OFS_ARP_SHA, gnetif.hwaddr, 6);
  memcpy(r + OFS_ARP_SPA, myIp, 4);
  /* THA de 00:00:00:00:00:00 */
  memcpy(r + OFS_ARP_TPA, myIp, 4);
  SendOrDrop(q, LEN_ARP_FRAME, &l05_alias.arp_tx);
}

/* ---------------- Phan loai frame ---------------- */
static void CountFrame(volatile L05_Counters_t *c, const uint8_t *f, uint16_t hlen)
{
  c->total++;
  if (hlen < LEN_ETH_HDR)
  {
    c->other++;
    return;
  }
  if ((f[OFS_ETH_DST] & 0x01U) != 0U)   /* bit I/G: 1 = nhom (multicast hoac broadcast) */
  {
    static const uint8_t bcast[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    if (memcmp(f + OFS_ETH_DST, bcast, 6) == 0) c->bcast++;
    else c->mcast++;
  }
  switch (Rd16(f + OFS_ETH_TYPE))
  {
    case ETYPE_ARP:
      if (hlen >= LEN_ARP_FRAME && Rd16(f + OFS_ARP_OPER) == 1U) c->arp_req++;
      else if (hlen >= LEN_ARP_FRAME && Rd16(f + OFS_ARP_OPER) == 2U) c->arp_rep++;
      else c->other++;
      break;
    case ETYPE_IPV4:
      if (hlen < OFS_IP + 20U) { c->ip_other++; break; }
      if (f[OFS_IP_PROTO] == 1U) c->icmp++;
      else if (f[OFS_IP_PROTO] == 6U) c->tcp++;
      else if (f[OFS_IP_PROTO] == 17U) c->udp++;
      else c->ip_other++;
      break;
    case ETYPE_IPV6:
      c->ipv6++;
      break;
    default:
      c->other++;
      break;
  }
}

/* Kiem tra checksum header IPv4 cua frame nhan bang ham InetChecksum() tu viet */
static void CheckRxIpChecksum(const uint8_t *f, uint16_t ihl)
{
  uint8_t tmp[60];
  uint16_t calc;

  memcpy(tmp, f + OFS_IP, ihl);
  tmp[10] = 0U;          /* tinh lai voi truong checksum = 0, giong ben gui */
  tmp[11] = 0U;
  calc = InetChecksum(tmp, ihl);
  l05_ipcsum.last_field = Rd16(f + OFS_IP_CSUM);
  l05_ipcsum.last_calc = calc;
  if (calc == l05_ipcsum.last_field) l05_ipcsum.match++;
  else l05_ipcsum.mismatch++;
}

/* Ghi tom tat frame vao vong. Giai ma bang ham cua ban neu da DAT (by_student), khong thi tham chieu. */
static void RecordRx(const uint8_t *f, uint16_t hlen, uint16_t len)
{
  L05_FrameSummary_t s;
  L05_EthHdr_t eth;

  memset(&s, 0, sizeof(s));
  memset(&eth, 0, sizeof(eth));
  s.seq = l05_rx.total;
  s.len = len;
  if (UseEth(f, hlen, &eth, &s.by_student) == 1)
  {
    memcpy(s.dst, eth.dst, 6);
    memcpy(s.src, eth.src, 6);
    s.type = eth.type;
  }
  if (s.type == ETYPE_ARP)
  {
    L05_ArpPkt_t a;
    memset(&a, 0, sizeof(a));
    if (UseArp(f, hlen, &a, &s.by_student) == 1)
    {
      s.arp_op = (uint8_t)a.oper;
      s.ip_src = a.spa;
      s.ip_dst = a.tpa;
    }
  }
  else if (s.type == ETYPE_IPV4)
  {
    L05_Ipv4Hdr_t ip;
    memset(&ip, 0, sizeof(ip));
    if (UseIpv4(f, hlen, &ip, &s.by_student) == 1)
    {
      uint16_t ihl = ip.ihl;
      s.ip_proto = ip.proto;
      s.ttl = ip.ttl;
      s.ip_src = ip.src;
      s.ip_dst = ip.dst;
      if (ihl >= 20U && ihl <= 60U && hlen >= OFS_IP + ihl + 1U)
      {
        CheckRxIpChecksum(f, ihl);
        if (s.ip_proto == 1U) s.icmp_type = f[OFS_IP + ihl + OFS_ICMP_TYPE];
      }
    }
  }
  else
  {
    /* loai khac: chi co header Ethernet */
  }
  l05_ring[l05_ring_head] = s;
  l05_ring_head = (l05_ring_head + 1U) % L05_RING_N;
}

/* Chep mau frame that cho phan cham online (moi loai giu mau moi nhat) */
static void SampleRx(struct pbuf *p, const uint8_t *f, uint16_t hlen)
{
  uint16_t type;

  if (hlen < LEN_ETH_HDR) return;
  memcpy(s_smpEth, f, LEN_ETH_HDR);
  s_smpEthLen = LEN_ETH_HDR;
  s_smpNew |= 0x01U;
  type = Rd16(f + OFS_ETH_TYPE);
  if (type == ETYPE_ARP && hlen >= LEN_ARP_FRAME)
  {
    memcpy(s_smpArp, f, LEN_ARP_FRAME);
    s_smpArpLen = LEN_ARP_FRAME;
    s_smpNew |= 0x02U;
  }
  else if (type == ETYPE_IPV4 && hlen >= OFS_IP + 20U)
  {
    uint16_t ihl = (uint16_t)((f[OFS_IP_VHL] & 0x0FU) * 4U);
    memcpy(s_smpIp, f, hlen);
    s_smpIpLen = hlen;
    s_smpNew |= 0x04U;
    if (f[OFS_IP_PROTO] == 1U && ihl >= 20U && hlen > OFS_IP + ihl && f[OFS_IP + ihl + OFS_ICMP_TYPE] == 8U)
    {
      s_smpIcmpLen = pbuf_copy_partial(p, s_smpIcmp, L05_ICMP_SMP, 0);
      s_smpNew |= 0x08U;
    }
  }
  else
  {
    /* loai khac: chi cham header Ethernet */
  }
}

/* ---------------- Tra loi thay cho dia chi thu hai ---------------- */
static void AliasHandle(struct pbuf *p, const uint8_t *f, uint16_t hlen)
{
  uint8_t myIp[4];
  uint16_t type;

  for (uint32_t i = 0; i < 4U; i++) myIp[i] = l05_alias_ip[i];
  /* Khong tranh viec voi lwIP neu ai do dat alias trung IP that cua board */
  if (Rd32(myIp) == l05_my_ip || hlen < LEN_ETH_HDR) return;

  type = Rd16(f + OFS_ETH_TYPE);

  if (type == ETYPE_ARP && hlen >= LEN_ARP_FRAME &&
      Rd16(f + OFS_ARP_OPER) == 1U && memcmp(f + OFS_ARP_TPA, myIp, 4) == 0)
  {
    struct pbuf *q;
    uint16_t m;
    l05_alias.arp_rx++;
    q = pbuf_alloc(PBUF_RAW, LEN_ARP_FRAME, PBUF_RAM);
    if (q == NULL) { l05_alias.tx_err++; return; }
    memset(q->payload, 0, LEN_ARP_FRAME);
    m = BuildArpReply((uint8_t *)q->payload, f, myIp);
    if (m != 0U)
    {
      ExCheckArpReply(f, (const uint8_t *)q->payload, m, myIp);   /* cham bai code 5.6 */
    }
    SendOrDrop(q, m, &l05_alias.arp_tx);
    return;
  }

  if (type == ETYPE_IPV4 && hlen >= OFS_IP + 20U && f[OFS_IP_PROTO] == 1U &&
      memcmp(f + OFS_IP_DST, myIp, 4) == 0)
  {
    uint16_t ihl = (uint16_t)((f[OFS_IP_VHL] & 0x0FU) * 4U);
    uint16_t n = (uint16_t)(LEN_ETH_HDR + Rd16(f + OFS_IP_LEN));   /* bo padding neu co */
    struct pbuf *q;
    uint16_t m;

    if (ihl < 20U || hlen < OFS_IP + ihl + 8U) return;
    if (f[OFS_IP + ihl + OFS_ICMP_TYPE] != 8U) return;            /* chi echo request */
    if ((Rd16(f + OFS_IP_FRAG) & 0x3FFFU) != 0U) return;           /* bo qua manh fragment */
    if (n > p->tot_len || n < OFS_IP + ihl + 8U) return;
    l05_alias.ping_rx++;
    if (n > L05_ECHO_MAX) { l05_alias.too_big++; return; }

    q = pbuf_alloc(PBUF_RAW, n, PBUF_RAM);
    if (q == NULL) { l05_alias.tx_err++; return; }
    (void)pbuf_copy_partial(p, q->payload, n, 0);
    m = BuildEchoReply((uint8_t *)q->payload, n, ihl, myIp);
    if (m != 0U)
    {
      ExCheckEchoReply(f, hlen, (const uint8_t *)q->payload, n, m, ihl, myIp);   /* cham bai code 5.7 */
      ApplyChecksums((uint8_t *)q->payload, ihl);
    }
    SendOrDrop(q, m, &l05_alias.ping_tx);
  }
}

/* ---------------- Hai ham moc ---------------- */
static err_t L05_Input(struct pbuf *p, struct netif *inp)
{
  uint8_t hdr[L05_HDR_COPY];
  uint16_t hlen = pbuf_copy_partial(p, hdr, sizeof(hdr), 0);

  CountFrame(&l05_rx, hdr, hlen);
  RecordRx(hdr, hlen, p->tot_len);
  SampleRx(p, hdr, hlen);
  if (l05_alias_enable != 0U)
  {
    AliasHandle(p, hdr, hlen);   /* chi doc p, khong sua, khong giai phong */
  }
  /* Frame van di tiep vao lwIP (ethernet_input). Frame gui toi .111 se bi ip4_input bo. */
  return s_oldInput(p, inp);
}

static err_t L05_LinkOutput(struct netif *netif, struct pbuf *p)
{
  uint8_t hdr[LEN_ARP_FRAME];
  uint16_t hlen = pbuf_copy_partial(p, hdr, sizeof(hdr), 0);

  CountFrame(&l05_tx, hdr, hlen);
  return s_oldLinkOutput(netif, p);
}

static void SnapshotArp(void)
{
  for (size_t i = 0; i < ARP_TABLE_SIZE; i++)
  {
    ip4_addr_t *ip;
    struct netif *nif;
    struct eth_addr *mac;
    if (etharp_get_entry(i, &ip, &nif, &mac))
    {
      l05_arp[i].valid = 1U;
      l05_arp[i].ip = lwip_ntohl(ip4_addr_get_u32(ip));
      for (uint32_t k = 0; k < 6U; k++) l05_arp[i].mac[k] = mac->addr[k];
    }
    else
    {
      l05_arp[i].valid = 0U;
    }
  }
  l05_my_ip = lwip_ntohl(ip4_addr_get_u32(netif_ip4_addr(&gnetif)));
}

/* l05_route: next hop toi l05_probe_ip theo IP/mask/gateway that cua board */
static void UpdateRoute(void)
{
  uint8_t pip[4];
  uint32_t dst, mask, gw, hop = 0U;
  int32_t kind;

  for (uint32_t i = 0; i < 4U; i++) pip[i] = l05_probe_ip[i];
  dst = Rd32(pip);
  mask = lwip_ntohl(ip4_addr_get_u32(netif_ip4_netmask(&gnetif)));
  gw = lwip_ntohl(ip4_addr_get_u32(netif_ip4_gw(&gnetif)));
  if (l05_ex[4] == EX_PASS)
  {
    kind = NextHop(dst, l05_my_ip, mask, gw, &hop);
    l05_route.by_student = 1U;
  }
  else
  {
    kind = RefNextHop(dst, l05_my_ip, mask, gw, &hop);
    l05_route.by_student = 0U;
  }
  l05_route.dst = dst;
  l05_route.hop = hop;
  l05_route.kind = kind;
}

/* Cham online tren cac mau frame that moi nhat */
static void ExOnline(void)
{
  uint8_t nw = s_smpNew;
  s_smpNew = 0U;
  if ((nw & 0x01U) != 0U) ExOnlineEth(s_smpEth, s_smpEthLen);
  if ((nw & 0x02U) != 0U) ExOnlineArp(s_smpArp, s_smpArpLen);
  if ((nw & 0x04U) != 0U) ExOnlineIp(s_smpIp, s_smpIpLen);
  if ((nw & 0x08U) != 0U) ExOnlineIcmp(s_smpIcmp, s_smpIcmpLen);
  ExUpdate();
}

static void ClearAll(void)
{
  memset((void *)&l05_rx, 0, sizeof(l05_rx));
  memset((void *)&l05_tx, 0, sizeof(l05_tx));
  memset((void *)l05_ring, 0, sizeof(l05_ring));
  memset((void *)&l05_alias, 0, sizeof(l05_alias));
  memset((void *)&l05_ipcsum, 0, sizeof(l05_ipcsum));
  l05_ring_head = 0;
}

void L05_Init(void)
{
  /* Goi sau MX_LWIP_Init(): gnetif.input = ethernet_input, gnetif.linkoutput = low_level_output,
     gnetif.hwaddr da co (bai code 5.6/5.7 can MAC that de cham) */
  if (s_oldInput == NULL)
  {
    s_oldInput = gnetif.input;
    gnetif.input = L05_Input;
  }
  if (s_oldLinkOutput == NULL)
  {
    s_oldLinkOutput = gnetif.linkoutput;
    gnetif.linkoutput = L05_LinkOutput;
  }
  ExRunOffline();
  s_tickArp = HAL_GetTick();
}

void L05_MainFunction(void)
{
  switch (l05_cmd)
  {
    case 1:
      ClearAll();
      break;
    case 2:
    {
      uint8_t myIp[4];
      for (uint32_t i = 0; i < 4U; i++) myIp[i] = l05_alias_ip[i];
      if (netif_is_link_up(&gnetif)) SendGratuitousArp(myIp);
      break;
    }
    case 3:
    {
      ip4_addr_t ip;
      IP4_ADDR(&ip, l05_probe_ip[0], l05_probe_ip[1], l05_probe_ip[2], l05_probe_ip[3]);
      if (netif_is_link_up(&gnetif)) (void)etharp_request(&gnetif, &ip);
      break;
    }
    case 99:
      ExRunOffline();
      break;
    default:
      break;
  }
  l05_cmd = 0;

  ExOnline();

  if (HAL_GetTick() - s_tickArp >= 500U)
  {
    s_tickArp = HAL_GetTick();
    SnapshotArp();
    UpdateRoute();
  }
}
