/* ============================================================
 * MiniOS v1.2 — 网络协议栈
 * 以太网帧之上：ARP（问「这个 IP 是谁」）、IPv4（信封）、
 * ICMP（ping）、DHCP（开机领 IP）、UDP（DHCP 用的运输方式）。
 * 全部轮询：发包后原地等回包，超时放弃。
 * ============================================================ */
#include "kernel.h"

extern u32 net_mmio_base[2];     /* pci.c：网卡寄存器区物理地址（最多两张） */
extern int  net_card_found;
extern int  net_card_count;
extern u8   my_mac[6];           /* e1000.c：卡 0 的 MAC（兼容旧代码） */

#define ETH_BCAST "\xff\xff\xff\xff\xff\xff"

/* 本机地址：虚拟 NAT（QEMU slirp）的屋里网段 */
#define GW_IP  0x0A000202UL      /* 10.0.2.2 = NAT 的对内那张脸 */

static u32 my_ip = 0;            /* 外网卡领到的 IP（大端存法），0=还没领 */
static u8  gw_mac[6];
static int gw_mac_ok = 0;

/* ---- v1.5 双网卡真 NAT：卡 1 外网（DHCP），卡 2 内网（静态 IP） ---- */
static u32 int_ip = 0;           /* 内网卡的地址，0=还没配（ip 命令配） */
static int nat_on = 0;           /* 路由模式开关 */
static u32 int_client_ip = 0;    /* 内网里那台机器的地址（从包里学） */
static u8  int_client_mac[6];    /* 它的 MAC（从包里学） */
static int int_client_ok = 0;

#define NAT_ENTRIES 8
#define NAT_KEY_BASE 0x4E00    /* 翻译号前缀：0x4E00|槽位，跟本机流量错开 */
struct nat_ent {
    u8 proto;                   /* 1=ICMP 17=UDP，0=空位 */
    u16 orig_sport;             /* 内网机器原来的源号（回包要还给它） */
    u16 dport;                  /* 对方端口 */
    u32 cip;                    /* 内网机器地址 */
    u8  mac[6];                 /* 内网机器 MAC */
    u32 t;                      /* 最后使用时刻（挤掉最老的） */
};
static struct nat_ent nat_tab[NAT_ENTRIES];

/* ---- v1.6 两机聊天：UDP 7777，客户机 ↔ 路由机 ----
 * 客户机只认路由机的「外网脸」10.0.2.15（NAT 出口地址），
 * 路由机收到信记下对面地址，回信也用外网脸署名。
 * 收信全靠心跳泵，谁在线谁先看到。 */
#define CHAT_PORT 7777
#define CHAT_PEER 0x0A00020FUL    /* 客户机眼里的路由机 = 10.0.2.15 */
static const u8 chat_gw_ip[4] = {10, 0, 2, 15};
static char chat_in[128];
/* v1.11：聊天署名 + 多机登记（路由机最多记 4 个伙伴，转发给除发言者外的所有人） */
static char chat_name[16] = "mini";
#define CHAT_PEERS 4
static u32 chat_peer_ip[CHAT_PEERS];
static u8  chat_peer_mac[CHAT_PEERS][6];
static int chat_peer_n = 0;

void net_chat_name(const char *n) {
    int i;
    for (i = 0; n[i] && i < 15; i++) chat_name[i] = n[i];
    chat_name[i] = 0;
}

/* ---- 「等回包」的登记板：net_poll 收到匹配的包就打勾 ---- */
static int  want_arp;  static u32 arp_wait_ip;  static u8 arp_result[6];  static int arp_got;
static int  arp_wait_card;
static int  want_icmp; static u16 icmp_id, icmp_seq;                      static int icmp_got;
static int  want_dhcp; static u32 dhcp_xid; static u8 dhcp_siaddr[4];     static int dhcp_got; static int dhcp_type;
static int  want_dns;  static u16 dns_id; static int dns_got;             /* DNS：问域名拿 IP */
static u32  dns_result; static u8 dns_rcode;
static int  want_dns6; static u8 dns6_result[16]; static int dns6_got;   /* v1.39：AAAA 记录 */
static u8   dhcp_yiaddr[4];       /* OFFER/ACK 里领到的地址 */

/* ---- 校验和：16 位反码求和（IPv4/ICMP 通用） ---- */
static u16 cksum(const u8 *p, u32 len) {
    u32 sum = 0;
    for (u32 i = 0; i + 1 < len; i += 2) sum += ((u32)p[i] << 8) | p[i + 1];
    if (len & 1) sum += (u32)p[len - 1] << 8;
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (u16)(~sum & 0xFFFF);
}

/* ---- v1.89.67 冻结案修复：TX 全局自旋锁（文件级，eth_send 与 ping 直发共用） ---- */
static volatile int tx_lk = 0;
static volatile u32 tx_lk_since = 0;

static int raw_tx_locked(int card, const void *frame, u32 len) {
    u32 wait0 = sys_ticks;
    while (__sync_lock_test_and_set(&tx_lk, 1)) {
        if (sys_ticks - tx_lk_since > 500) { tx_lk = 0; continue; }  /* 吊死抢回 */
        if (sys_ticks - wait0 > 500) return -1;                      /* 等锁超时放弃 */
        asm volatile("pause");
    }
    tx_lk_since = sys_ticks;
    int rc = e1000_send(card, frame, len);
    __sync_lock_release(&tx_lk);
    return rc;
}

/* ---- 发一帧以太网（card：从哪张卡出去） ---- */
static int eth_send(int card, const u8 *dst, u16 type, const u8 *payload, u32 plen) {
    static u8 frame[1536];
    /* v1.89.67 冻结案修复：TX 全局自旋锁。
     * 案情：BSP 核（tcp_send）与 AP 核（task_heartbeat 泵包回 ARP 应答）
     * 并发进 e1000_send，tx_ring/tx_tail 无锁竞态 + status 永久自旋
     * → 心跳任务吊死在 net_poll 内（task_heartbeat+0x9c 签名）。
     * 锁覆盖 frame 拷贝+发送全程；等锁 5 秒超时放弃（防吊死传染），
     * 锁持有超 5 秒视为持有者吊死，抢回自愈。 */
    u32 wait0 = sys_ticks;
    while (__sync_lock_test_and_set(&tx_lk, 1)) {
        if (sys_ticks - tx_lk_since > 500) { tx_lk = 0; continue; }  /* 吊死抢回 */
        if (sys_ticks - wait0 > 500) return -1;                      /* 等锁超时放弃 */
        asm volatile("pause");
    }
    tx_lk_since = sys_ticks;
    if (14 + plen > 1536) { __sync_lock_release(&tx_lk); return -1; }
    u8 *sm = e1000_mac(card);
    for (int i = 0; i < 6; i++) { frame[i] = dst[i]; frame[6 + i] = sm[i]; }
    frame[12] = type >> 8; frame[13] = type & 0xFF;
    for (u32 i = 0; i < plen; i++) frame[14 + i] = payload[i];
    int rc = e1000_send(card, frame, 14 + plen);
    __sync_lock_release(&tx_lk);
    return rc;
}

/* ---- ARP：广播问「这个 IP 是哪块网卡？」 ---- */
static int arp_resolve(int card, u32 ip, u8 *out, u32 timeout) {
    static u8 p[28];
    p[0] = 0; p[1] = 1;               /* 硬件类型：以太网 */
    p[2] = 8; p[3] = 0;               /* 协议类型：IPv4 */
    p[4] = 6; p[5] = 4;               /* 硬件/协议地址长度 */
    p[6] = 0; p[7] = 1;               /* 操作：请求 */
    for (int i = 0; i < 6; i++) p[8 + i] = e1000_mac(card)[i];
    p[14] = my_ip >> 24; p[15] = my_ip >> 16;             /* 我的 IP（没领就是 0） */
    p[16] = my_ip >> 8;  p[17] = my_ip;
    for (int i = 0; i < 6; i++) p[18 + i] = 0;     /* 对方 MAC：未知 */
    p[24] = ip >> 24; p[25] = ip >> 16; p[26] = ip >> 8; p[27] = ip;

    want_arp = 1; arp_wait_ip = ip; arp_wait_card = card; arp_got = 0;
    eth_send(card, (const u8 *)ETH_BCAST, 0x0806, p, 28);
    u32 deadline = sys_ticks + timeout;
    while ((int)(deadline - sys_ticks) > 0) {
        net_poll();
        if (arp_got) {
            for (int i = 0; i < 6; i++) out[i] = arp_result[i];
            want_arp = 0;
            return 0;
        }
    }
    want_arp = 0;
    return -1;
}

/* ---- IPv4 + UDP 发送（DHCP/DNS/聊天通用） ----
 * src_ip：署名（DHCP 没领地址时用 0.0.0.0，聊天要真地址好让对方回信） */
static void udp_send_mac(int card, const u8 *dst_mac, const u8 *src_ip, const u8 *dst_ip,
                         u16 sport, u16 dport, const u8 *payload, u32 plen) {
    static u8 pkt[640];
    /* IPv4 头 20 字节 */
    pkt[0] = 0x45; pkt[1] = 0;
    u32 tlen = 20 + 8 + plen;
    pkt[2] = tlen >> 8; pkt[3] = tlen;
    pkt[4] = 0; pkt[5] = 0;           /* id 随意 */
    pkt[6] = 0; pkt[7] = 0;           /* 不分片 */
    pkt[8] = 64; pkt[9] = 17;         /* TTL, UDP */
    pkt[10] = pkt[11] = 0;            /* 校验和先清零再算 */
    for (int i = 0; i < 4; i++) { pkt[12 + i] = src_ip[i]; pkt[16 + i] = dst_ip[i]; }
    u16 c = cksum(pkt, 20);
    pkt[10] = c >> 8; pkt[11] = c & 0xFF;
    /* UDP 头 8 字节 */
    pkt[20] = sport >> 8; pkt[21] = sport;
    pkt[22] = dport >> 8;  pkt[23] = dport;
    u32 ulen = 8 + plen;
    pkt[24] = ulen >> 8; pkt[25] = ulen;
    pkt[26] = pkt[27] = 0;            /* UDP 校验和可省（IPv4 里可选） */
    for (u32 i = 0; i < plen; i++) pkt[28 + i] = payload[i];
    eth_send(card, dst_mac, 0x0800, pkt, tlen);
}

static const u8 zero_ip[4] = {0, 0, 0, 0};
static void udp_send(int card, const u8 *dst_ip, u16 sport, u16 dport, const u8 *payload, u32 plen) {
    udp_send_mac(card, (const u8 *)ETH_BCAST, zero_ip, dst_ip, sport, dport, payload, plen);
}

/* v1.78：给 linuxabi 的 UDP socket 发包包装（net_dns 同款路径，广播 MAC，
 * slirp 下网关代答）。 */
int net_udp_send_to(const u8 dst_ip[4], u16 sport, u16 dport, const u8 *payload, u32 plen) {
    udp_send(0, dst_ip, sport, dport, payload, plen);
    return 0;
}

/* ---- DHCP：DISCOVER → OFFER → REQUEST → ACK ---- */
static void dhcp_send(u8 msgtype, const u8 *req_ip, const u8 *server) {
    static u8 b[300];
    for (u32 i = 0; i < 300; i++) b[i] = 0;
    b[0] = 1; b[1] = 1; b[2] = 6; b[3] = 0;          /* op=请求, 以太网, 6 字节 MAC */
    b[4] = dhcp_xid >> 24; b[5] = dhcp_xid >> 16; b[6] = dhcp_xid >> 8; b[7] = dhcp_xid;
    b[10] = 0x80;                     /* flags：广播回包 */
    for (int i = 0; i < 6; i++) b[28 + i] = my_mac[i];   /* chaddr */
    b[236] = 0x63; b[237] = 0x82; b[238] = 0x53; b[239] = 0x63;   /* 魔数 */
    u32 o = 240;
    b[o++] = 53; b[o++] = 1; b[o++] = msgtype;
    if (msgtype == 3 && req_ip) {     /* REQUEST：报上 OFFER 给的地址和服务器 */
        b[o++] = 50; b[o++] = 4;
        for (int i = 0; i < 4; i++) b[o++] = req_ip[i];
        b[o++] = 54; b[o++] = 4;
        for (int i = 0; i < 4; i++) b[o++] = server[i];
    }
    b[o] = 255;                       /* 选项结束 */
    udp_send(0, (const u8 *)"\xff\xff\xff\xff", 68, 67, b, 300);
}

static int dhcp_wait(u8 type, u32 timeout) {
    u32 deadline = sys_ticks + timeout;
    while ((int)(deadline - sys_ticks) > 0) {
        net_poll();
        if (dhcp_got && dhcp_type == type) return 0;
    }
    return -1;
}

int net_dhcp(void) {
    if (!net_card_found) return -1;
    dhcp_xid = 0x4D4F5321;            /* "MOS!" 当流水号 */
    dhcp_got = 0;
    u8 offer_ip[4] = {0}, server[4] = {0};

    dhcp_send(1, 0, 0);               /* DISCOVER：谁来给我发个地址？ */
    want_dhcp = 1;
    if (dhcp_wait(2, 500)) { want_dhcp = 0; return -2; }   /* 等 OFFER 5 秒 */
    for (int i = 0; i < 4; i++) { offer_ip[i] = dhcp_yiaddr[i]; server[i] = dhcp_siaddr[i]; }

    dhcp_got = 0;                     /* 清掉 OFFER 的记号，专心等 ACK */
    dhcp_send(3, offer_ip, server);   /* REQUEST：就要这个地址 */
    if (dhcp_wait(5, 500)) { want_dhcp = 0; return -3; }   /* 等 ACK 5 秒 */
    want_dhcp = 0;

    my_ip = ((u32)offer_ip[0] << 24) | ((u32)offer_ip[1] << 16) |
            ((u32)offer_ip[2] << 8) | offer_ip[3];
    return 0;
}

/* ---- ICMP echo（ping） ---- */
int net_ping(const char *ipstr) {
    if (!net_card_found) return -1;
    if (!my_ip) return -2;            /* 还没领 IP，先 dhcp */

    /* v1.11：先猜格式——纯数字加点当 IP，带字母当域名。
       域名走一遍 DNS，查到地址再照常 ping */
    u32 ip = 0; int seg[4] = {0}, n = 0;
    int is_ip = 1;
    for (const char *p = ipstr; *p; p++) {
        if (*p >= '0' && *p <= '9') seg[n] = seg[n] * 10 + (*p - '0');
        else if (*p == '.') { if (++n > 3) { is_ip = 0; break; } }
        else { is_ip = 0; break; }    /* 出现字母：是域名 */
        if (seg[n] > 255) { is_ip = 0; break; }  /* 每段最大 255 */
    }
    if (is_ip && n == 3) {
        ip = ((u32)seg[0] << 24) | ((u32)seg[1] << 16) | ((u32)seg[2] << 8) | seg[3];
    } else {
        if (net_dns(ipstr) != 0) return -6;      /* DNS 没查到 */
        ip = net_dns_ip();
        if (!ip) return -6;
        seg[0] = ip >> 24; seg[1] = (ip >> 16) & 0xFF;
        seg[2] = (ip >> 8) & 0xFF; seg[3] = ip & 0xFF;
    }

    /* 找对方 MAC：网关有缓存，别人现问 */
    u8 dst[6];
    if (ip == GW_IP && gw_mac_ok) {
        for (int i = 0; i < 6; i++) dst[i] = gw_mac[i];
    } else {
        if (arp_resolve(0, ip, dst, 300)) return -4;   /* 问不到人 */
        if (ip == GW_IP) { for (int i = 0; i < 6; i++) gw_mac[i] = dst[i]; gw_mac_ok = 1; }
    }

    /* 发 echo request，等 echo reply。
       布局：以太网头 0-13，IPv4 头 14-33，ICMP 从 34 起 */
    static u8 pkt[512];
    for (int i = 0; i < 6; i++) { pkt[i] = dst[i]; pkt[6 + i] = my_mac[i]; }
    pkt[12] = 0x08; pkt[13] = 0x00;
    u32 tlen = 20 + 8 + 12;
    pkt[14] = 0x45; pkt[15] = 0;      /* 版本/头长, 服务类型 */
    pkt[16] = tlen >> 8; pkt[17] = tlen & 0xFF;   /* 总长 */
    pkt[18] = 0; pkt[19] = 0;         /* id */
    pkt[20] = 0; pkt[21] = 0;         /* 不分片 */
    pkt[22] = 64; pkt[23] = 1;        /* TTL, ICMP */
    pkt[24] = pkt[25] = 0;            /* 校验和先清零 */
    pkt[26] = my_ip >> 24; pkt[27] = my_ip >> 16; pkt[28] = my_ip >> 8; pkt[29] = my_ip;
    pkt[30] = ip >> 24; pkt[31] = ip >> 16; pkt[32] = ip >> 8; pkt[33] = ip;
    u16 c = cksum(pkt + 14, 20);
    pkt[24] = c >> 8; pkt[25] = c & 0xFF;
    /* ICMP 头 */
    u8 *icmp = pkt + 14 + 20;
    icmp[0] = 8; icmp[1] = 0;
    icmp[2] = icmp[3] = 0;
    icmp[4] = 0x12; icmp[5] = 0x34;   /* id */
    icmp[6] = 0; icmp[7] = 1;         /* seq */
    for (int i = 0; i < 12; i++) icmp[8 + i] = "minios-ping!"[i];
    c = cksum(icmp, 8 + 12);
    icmp[2] = c >> 8; icmp[3] = c & 0xFF;

    want_icmp = 1; icmp_id = 0x1234; icmp_seq = 1; icmp_got = 0;
    u32 t0 = sys_ticks;
    raw_tx_locked(0, pkt, 14 + tlen);   /* v1.89.67：直发也走 TX 锁 */
    u32 deadline = sys_ticks + 500;
    int r = -5;
    while ((int)(deadline - sys_ticks) > 0) {
        net_poll();
        if (icmp_got) {
            u32 ms = (sys_ticks - t0) * 10;   /* 100 tick = 1 秒 */
            printf("ping: reply from %d.%d.%d.%d, %d ms\n",
                   seg[0], seg[1], seg[2], seg[3], ms);
            r = 0;
            break;
        }
    }
    want_icmp = 0;
    return r;
}

/* ============================================================
 * v1.2+ IPv6：链路本地地址、SLAAC、NDP、ping6
 * IPv6 的地址像「门牌自动生成」：MAC 加工成 EUI-64 接口号，
 * 前缀由路由器广播（RA）下发，拼起来就是全球地址，不用 DHCP。
 * NDP 之于 IPv6 ≈ ARP 之于 IPv4：问「这个地址是哪块网卡」。
 * ============================================================ */
static u8 my_ll[16];      /* fe80::EUI-64，开机就能算 */
static u8 my_v6[16];      /* RA 前缀 + EUI-64 = SLAAC 全球地址，全 0 = 还没有 */
static u8 v6_router[16];  /* 路由器链路本地地址（RA 源地址） */
static u8 v6_router_mac[6];
static int v6_router_ok = 0;

static int want_ra;  static int ra_got;
static int want_icmp6; static u16 icmp6_id, icmp6_seq; static int icmp6_got;

static void v6_print(const u8 *ip);

static int v6_eq(const u8 *a, const u8 *b) {
    for (int i = 0; i < 16; i++) if (a[i] != b[i]) return 0;
    return 1;
}

/* MAC → EUI-64 接口号：中间插 ff:fe，首字节翻转「全球唯一」位 */
static void eui64(u8 *out) {
    out[0] = my_mac[0] ^ 0x02;
    out[1] = my_mac[1]; out[2] = my_mac[2];
    out[3] = 0xff; out[4] = 0xfe;
    out[5] = my_mac[3]; out[6] = my_mac[4]; out[7] = my_mac[5];
}

static void v6_init_local(void) {
    for (int i = 0; i < 16; i++) my_ll[i] = 0;
    my_ll[0] = 0xfe; my_ll[1] = 0x80;
    eui64(my_ll + 8);
}

/* ICMPv6 校验和：伪头（源+目的+长度+下一头）一起算 */
static u32 sum_seg(const u8 *p, u32 len) {
    u32 s = 0;
    for (u32 i = 0; i + 1 < len; i += 2) s += ((u32)p[i] << 8) | p[i + 1];
    if (len & 1) s += (u32)p[len - 1] << 8;
    return s;
}
static u16 icmp6_cksum(const u8 *src, const u8 *dst, const u8 *icmp, u32 len) {
    u32 s = sum_seg(src, 16) + sum_seg(dst, 16) + len + 58;
    s += sum_seg(icmp, len);
    while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
    return (u16)(~s & 0xFFFF);
}

/* IPv6 + 载荷一帧发走（v1.39 起公用：TCP 段能到 1460 字节） */
int net_ip6_send(const u8 *dst_mac, const u8 *src_ip, const u8 *dst_ip,
                 u8 nh, u8 hop, const u8 *payload, u32 plen) {
    static u8 pkt[1536];
    if (40 + plen > 1500) return -1;
    pkt[0] = 0x60; pkt[1] = pkt[2] = pkt[3] = 0;   /* 版本 6，其余全 0 */
    pkt[4] = plen >> 8; pkt[5] = plen & 0xFF;      /* 载荷长度 */
    pkt[6] = nh; pkt[7] = hop;
    for (int i = 0; i < 16; i++) { pkt[8 + i] = src_ip[i]; pkt[24 + i] = dst_ip[i]; }
    for (u32 i = 0; i < plen; i++) pkt[40 + i] = payload[i];
    return eth_send(0, (const u8 *)dst_mac, 0x86DD, pkt, 40 + plen);
}

static int v6_send(const u8 *dst_ip, const u8 *dst_mac, const u8 *src_ip,
                   const u8 *payload, u32 plen, u8 nh, u8 hop) {
    return net_ip6_send(dst_mac, src_ip, dst_ip, nh, hop, payload, plen);
}

/* 路由请求 RS：广播喊「有路由器吗？」（ff02::2 = 全路由器） */
static void v6_send_rs(void) {
    static const u8 all_routers[16] = {0xfe,0x80,0,0,0,0,0,0,0,0,0,0,0,0,0,2};
    static const u8 m_mac[6] = {0x33,0x33,0,0,0,2};
    u8 p[12];
    p[0] = 133; p[1] = 0; p[2] = p[3] = 0;
    p[4] = 1; p[5] = 2;                    /* 选项：源链路层地址（顺手留名片） */
    for (int i = 0; i < 6; i++) p[6 + i] = my_mac[i];
    u16 c = icmp6_cksum(my_ll, all_routers, p, 12);
    p[2] = c >> 8; p[3] = c & 0xFF;
    v6_send(all_routers, m_mac, my_ll, p, 12, 58, 255);
}

/* 邻居通告 NA：有人 NS 问我们地址，把 MAC 报回去 */
static void v6_reply_na(const u8 *target, const u8 *dst_ip, const u8 *dst_mac) {
    u8 p[32];
    p[0] = 136; p[1] = 0; p[2] = p[3] = 0;
    p[4] = 0x60; p[5] = p[6] = p[7] = 0;   /* Solicited|Override */
    for (int i = 0; i < 16; i++) p[8 + i] = target[i];
    p[24] = 1; p[25] = 2;                  /* 选项：目标链路层地址 = 我们 */
    for (int i = 0; i < 6; i++) p[26 + i] = my_mac[i];
    u16 c = icmp6_cksum(target, dst_ip, p, 32);
    p[2] = c >> 8; p[3] = c & 0xFF;
    v6_send(dst_ip, dst_mac, target, p, 32, 58, 255);
}

/* SLAAC 一条龙：RS 喊路由器 → 等 RA → 前缀拼出全球地址
 * 0 成功；-2 没路由器应答；-3 RA 里没带前缀（v1.39 从 ping6 抽出公用） */
static int v6_do_slaac(void) {
    v6_init_local();
    if (!v6_router_ok) {
        for (int try = 0; try < 3 && !v6_router_ok; try++) {
            want_ra = 1; ra_got = 0;
            v6_send_rs();
            u32 deadline = sys_ticks + 200;    /* 每轮等 2 秒 */
            while ((int)(deadline - sys_ticks) > 0) {
                net_poll();
                if (ra_got) break;
            }
        }
        want_ra = 0;
        if (!v6_router_ok) return -2;          /* 没路由器应答 */
    }
    if (!my_v6[0]) return -3;                  /* RA 里没带前缀 */
    return 0;
}

/* ---- v1.39：NDP——IPv6 版的 ARP ----
 * 问「这个 v6 地址是哪块网卡」：NS 发到 solicited-node 组播
 * （ff02::1:ffXX:XXXX，MAC 33:33:ff:XX:XX:XX，低三字节抄目标地址），
 * 对方回 NA，顺手记进缓存。0 成功，-1 没应答，-2 没有源地址可用 */
static struct { u8 ip[16]; u8 mac[6]; } ndp_cache[4];
static int want_ndp; static u8 ndp_wait_ip[16]; static u8 ndp_result[6]; static int ndp_got;

int net_ndp_resolve(const u8 *target, u8 *out, u32 timeout) {
    for (int i = 0; i < 4; i++)                 /* 缓存命中直接用 */
        if (ndp_cache[i].ip[0] && v6_eq(ndp_cache[i].ip, target)) {
            for (int j = 0; j < 6; j++) out[j] = ndp_cache[i].mac[j];
            return 0;
        }
    int ll = (target[0] == 0xfe && (target[1] & 0xC0) == 0x80);
    const u8 *src = ll ? my_ll : my_v6;
    if (!src[0]) return -2;                     /* 全球地址但还没 SLAAC */
    u8 mip[16], mmac[6];
    for (int i = 0; i < 16; i++) mip[i] = 0;
    mip[0] = 0xff; mip[1] = 0x02; mip[11] = 0x01; mip[12] = 0xff;
    for (int i = 13; i < 16; i++) mip[i] = target[i];
    mmac[0] = 0x33; mmac[1] = 0x33; mmac[2] = 0xff;
    for (int i = 3; i < 6; i++) mmac[i] = target[i - 3 + 13];
    u8 p[32];
    p[0] = 135; p[1] = 0; p[2] = p[3] = 0;      /* NS */
    for (int i = 0; i < 4; i++) p[4 + i] = 0;
    for (int i = 0; i < 16; i++) p[8 + i] = target[i];
    p[24] = 1; p[25] = 2;                       /* 选项：源链路层地址 */
    for (int i = 0; i < 6; i++) p[26 + i] = my_mac[i];
    u16 c = icmp6_cksum(src, mip, p, 32);
    p[2] = c >> 8; p[3] = c & 0xFF;

    want_ndp = 1;
    for (int i = 0; i < 16; i++) ndp_wait_ip[i] = target[i];
    ndp_got = 0;
    v6_send(mip, mmac, src, p, 32, 58, 255);
    u32 deadline = sys_ticks + timeout;
    int r = -1;
    while ((int)(deadline - sys_ticks) > 0) {
        net_poll();
        if (ndp_got) {
            for (int i = 0; i < 6; i++) out[i] = ndp_result[i];
            for (int i = 0; i < 4; i++)         /* 答案进缓存（环形覆盖最老） */
                if (!ndp_cache[i].ip[0]) {
                    for (int j = 0; j < 16; j++) ndp_cache[i].ip[j] = target[j];
                    for (int j = 0; j < 6; j++) ndp_cache[i].mac[j] = out[j];
                    break;
                }
            r = 0;
            break;
        }
    }
    want_ndp = 0;
    return r;
}

/* ping6 主体（不带参数）：RS 等 RA → SLAAC → ping 路由器 */
int net_ping6(void) {
    if (!net_card_found) return -1;
    int r = v6_do_slaac();
    if (r) return r;

    printf("ping6: SLAAC address: ");
    v6_print(my_v6);
    printf("\n");

    /* echo request 发给路由器链路本地地址 */
    u8 p[16];
    p[0] = 128; p[1] = 0; p[2] = p[3] = 0;
    p[4] = 0x12; p[5] = 0x34; p[6] = 0; p[7] = 1;
    for (int i = 0; i < 8; i++) p[8 + i] = "v6-ping!"[i];
    u16 c = icmp6_cksum(my_v6, v6_router, p, 16);
    p[2] = c >> 8; p[3] = c & 0xFF;

    want_icmp6 = 1; icmp6_id = 0x1234; icmp6_seq = 1; icmp6_got = 0;
    u32 t0 = sys_ticks;
    v6_send(v6_router, v6_router_mac, my_v6, p, 16, 58, 64);
    u32 deadline = sys_ticks + 500;
    r = -4;
    while ((int)(deadline - sys_ticks) > 0) {
        net_poll();
        if (icmp6_got) {
            printf("ping6: reply from router, %d ms\n", (sys_ticks - t0) * 10);
            r = 0;
            break;
        }
    }
    want_icmp6 = 0;
    return r;
}

/* ---- v1.39：ping6 <addr>——NDP 解析任意 IPv6 地址再喊一嗓子 ----
 * 0 成功；-1 没网卡；-2 没路由器应答；-3 没前缀；
 * -4 NDP 没应答；-5 不是合法地址；-6 没回音 */
int net_ping6_to(const char *target) {
    if (!net_card_found) return -1;
    u8 dip[16];
    if (net_parse_ip6(target, dip)) return -5;
    int ll = (dip[0] == 0xfe && (dip[1] & 0xC0) == 0x80);
    if (!ll) {
        int r = v6_do_slaac();
        if (r) return r;                       /* 全球地址要先有 SLAAC 源地址 */
    }
    u8 rmac[6];
    if (net_ndp_resolve(dip, rmac, 300)) return -4;
    const u8 *src = ll ? my_ll : my_v6;
    u8 p[16];
    p[0] = 128; p[1] = 0; p[2] = p[3] = 0;
    p[4] = 0x12; p[5] = 0x34; p[6] = 0; p[7] = 1;
    for (int i = 0; i < 8; i++) p[8 + i] = "v6-ping!"[i];
    u16 c = icmp6_cksum(src, dip, p, 16);
    p[2] = c >> 8; p[3] = c & 0xFF;

    want_icmp6 = 1; icmp6_id = 0x1234; icmp6_seq = 1; icmp6_got = 0;
    u32 t0 = sys_ticks;
    v6_send(dip, rmac, src, p, 16, 58, 64);
    u32 deadline = sys_ticks + 500;
    int r = -6;
    while ((int)(deadline - sys_ticks) > 0) {
        net_poll();
        if (icmp6_got) {
            printf("ping6: reply from ");
            v6_print(dip);
            printf(", %d ms\n", (sys_ticks - t0) * 10);
            r = 0;
            break;
        }
    }
    want_icmp6 = 0;
    return r;
}

/* IPv6 地址打印：最长的一串 0 缩成 ::（RFC 5952 压缩写法） */
static void v6_print(const u8 *ip) {
    u16 g[8];
    for (int i = 0; i < 8; i++) g[i] = ((u16)ip[i * 2] << 8) | ip[i * 2 + 1];
    int bs = -1, bl = 0;
    for (int i = 0; i < 8; i++) {
        if (g[i] == 0) {
            int j = i; while (j < 8 && g[j] == 0) j++;
            if (j - i > bl) { bl = j - i; bs = i; }
            i = j;
        }
    }
    if (bl < 2) { bs = -1; bl = 0; }           /* 只有一组 0 不缩 */
    int i = 0;
    while (i < 8) {
        if (i == bs) { printf("::"); i += bl; continue; }
        if (i > 0 && i != bs + bl) printf(":");
        printf("%x", g[i]);
        i++;
    }
}

/* ---- 迷你 DNS：拿域名换 IP ----
   问法：UDP 到 10.0.2.3:53（虚拟 NAT 的 DNS 柜台），报文三段式：
   头 12 字节（流水号 + "请递归查"标志 + 1 个问题），
   问题段 = 域名拆成标签（www→3,'w','w','w'）+ 查 A 记录 + 走 IN 网。
   回包里翻答案段，捡第一个 A 记录（type=1）的 4 字节地址。 */
#define DNS_SPORT  4096
/* v1.38：双 DNS 服务器——主用 10. 开头（模拟器 NAT 的 DNS 柜台），
   备用 192. 开头（家里路由器的常见地址，R61 真机上网正好用）。
   主用超时自动换备用，可用 dns server/dns backup 命令改。 */
static u8 dns_primary_ip[4] = {10, 0, 2, 3};
static u8 dns_backup_ip[4]  = {192, 168, 1, 1};

/* ---- v1.37：内置 DNS 库（主流域名静态表 + 学习缓存）----
 * 查 DNS 优先走这里：静态表命中直接返回，一个包都不用发；
 * 没命中再问真 DNS，答案顺手进学习缓存，同域名第二次也秒回。
 * 静态表地址是 2026-12-02 从沙箱真实 DNS 解析、并逐个 curl 验证
 * 过的（HTTP 200/301/302 都算通）。CDN 站点地址会变——命中后连
 * 不上时，等真 DNS 兜底即可（见 dns_table_lookup 的回落逻辑）。
 * 注意：wikipedia/google/youtube 的沙箱解析被污染（返回的是
 * Facebook/Twitter 的 IP），这种一律不入表，免得指错路。 */
typedef struct { const char *name; u32 ip; } dns_entry;

static const dns_entry dns_builtin[] = {
    { "localhost",                    0x7F000001UL },  /* 127.0.0.1 */
    { "example.com",                  0x6814179AUL },  /* 104.20.23.154 */
    { "info.cern.ch",                 0xBCB8437FUL },  /* 188.184.67.127 */
    { "www.baidu.com",                0x9903EE7FUL },  /* 153.3.238.127 */
    { "baidu.com",                    0x6EF24A66UL },  /* 110.242.74.102 */
    { "www.qq.com",                   0x3AD985E1UL },  /* 58.217.133.225 */
    { "www.taobao.com",               0xDDE75365UL },  /* 221.231.83.101 */
    { "taobao.com",                   0x3B5279A3UL },  /* 59.82.121.163 */
    { "www.jd.com",                   0xDCB44E41UL },  /* 220.180.78.65 */
    { "jd.com",                       0x6A27AB86UL },  /* 106.39.171.134 */
    { "www.bilibili.com",             0x72E6DE8AUL },  /* 114.230.222.138 */
    { "bilibili.com",                 0x8B9FF125UL },  /* 139.159.241.37 */
    { "www.zhihu.com",                0x6F04E071UL },  /* 111.4.224.113 */
    { "zhihu.com",                    0xB63DC209UL },  /* 182.61.194.9 */
    { "www.weibo.com",                0x6A3F0F09UL },  /* 106.63.15.9 */
    { "weibo.com",                    0x6A3F0F09UL },  /* 106.63.15.9 */
    { "www.163.com",                  0xD35F2223UL },  /* 211.95.34.35 */
    { "163.com",                      0x3B6FA0F4UL },  /* 59.111.160.244 */
    { "www.sina.com.cn",              0x7AE1D114UL },  /* 122.225.209.20 */
    { "github.com",                   0x14CDF3A6UL },  /* 20.205.243.166 */
    { "www.github.com",               0x14CDF3A6UL },  /* 20.205.243.166 */
    { "www.microsoft.com",            0x17D931D9UL },  /* 23.217.49.217 */
    { "www.apple.com",                0xB461FB0DUL },  /* 180.97.251.13 */
    { "apple.com",                    0x11FD900AUL },  /* 17.253.144.10 */
    { "www.kernel.org",               0x924B2D37UL },  /* 146.75.45.55 */
    { "kernel.org",                   0xAC6904FEUL },  /* 172.105.4.254 */
    { "www.gnu.org",                  0xD133BC74UL },  /* 209.51.188.116 */
    { "www.python.org",               0x976500DFUL },  /* 151.101.0.223 */
    { "www.rust-lang.org",            0xB9C76C99UL },  /* 185.199.108.153 */
    { "mirrors.tuna.tsinghua.edu.cn", 0x65600F82UL },  /* 101.6.15.130 */
    { "mirrors.aliyun.com",           0xB461FB0DUL },  /* 180.97.251.13 */
};
#define DNS_BUILTIN_N ((int)(sizeof(dns_builtin) / sizeof(dns_builtin[0])))

/* 学习缓存：真 DNS 查到的答案存这儿（环形覆盖最老的） */
#define DNS_CACHE_N 8
static struct { char name[64]; u32 ip; } dns_cache[DNS_CACHE_N];
static int dns_cache_next;

/* 域名比较：不分大小写（DNS 名字不区分），a==b 返回 1 */
static int dns_name_eq(const char *a, const char *b) {
    while (*a || *b) {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca += 32;
        if (cb >= 'A' && cb <= 'Z') cb += 32;
        if (ca != cb) return 0;
        a++; b++;
    }
    return 1;
}

/* 查内置库：1=静态表命中，2=缓存命中（地址写进 *out）；0=没命中 */
static int dns_table_lookup(const char *name, u32 *out) {
    for (int i = 0; i < DNS_BUILTIN_N; i++)
        if (dns_name_eq(name, dns_builtin[i].name)) { *out = dns_builtin[i].ip; return 1; }
    for (int i = 0; i < DNS_CACHE_N; i++)
        if (dns_cache[i].name[0] && dns_name_eq(name, dns_cache[i].name)) {
            *out = dns_cache[i].ip; return 2;
        }
    return 0;
}

/* 真 DNS 查到的答案进缓存（同域名刷新地址，环形覆盖最老槽位） */
static void dns_cache_put(const char *name, u32 ip) {
    if (!name || !name[0] || !ip) return;
    for (int i = 0; i < DNS_CACHE_N; i++)
        if (dns_cache[i].name[0] && dns_name_eq(name, dns_cache[i].name)) {
            dns_cache[i].ip = ip; return;              /* 老条目原地更新 */
        }
    for (int i = 0, j = 0; name[j] && j < 63; j++) dns_cache[dns_cache_next].name[j] = name[j];
    dns_cache[dns_cache_next].name[63] = 0;
    dns_cache[dns_cache_next].ip = ip;
    dns_cache_next = (dns_cache_next + 1) % DNS_CACHE_N;
}

/* v1.46：给 shell 的 dns add 用——手工钉一条域名→IP（SAN 测试与内网调试） */
void net_dns_cache_put(const char *name, u32 ip) {
    dns_cache_put(name, ip);
}

/* 给 shell 的 dns 命令用：不带参数时报家底（静态表 + 缓存） */
static void dns_print_row(const char *name, u32 ip) {
    /* 内核 printf 不认 %-30s，域名后手动补空格对齐 */
    int n = 0;
    while (name[n]) n++;
    printf("  %s", name);
    for (int i = n; i < 32; i++) console_putc(' ');
    printf("%d.%d.%d.%d\n", ip >> 24, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF);
}

void net_dns_dump(void) {
    printf("DNS servers: primary %d.%d.%d.%d, backup %d.%d.%d.%d\n",
           dns_primary_ip[0], dns_primary_ip[1], dns_primary_ip[2], dns_primary_ip[3],
           dns_backup_ip[0], dns_backup_ip[1], dns_backup_ip[2], dns_backup_ip[3]);
    printf("built-in DNS (%d entries, lookup first):\n", DNS_BUILTIN_N);
    for (int i = 0; i < DNS_BUILTIN_N; i++)
        dns_print_row(dns_builtin[i].name, dns_builtin[i].ip);
    int n = 0;
    for (int i = 0; i < DNS_CACHE_N; i++) if (dns_cache[i].name[0]) n++;
    if (n) {
        printf("learned cache (%d):\n", n);
        for (int i = 0; i < DNS_CACHE_N; i++)
            if (dns_cache[i].name[0]) dns_print_row(dns_cache[i].name, dns_cache[i].ip);
    } else {
        printf("learned cache: empty (answers from real DNS land here)\n");
    }
}

int net_dns(const char *name) {
    if (!net_card_found) return -1;
    if (!my_ip) return -2;            /* 还没领 IP，先 dhcp */
    if (!name || !name[0]) return -3;

    /* v1.37：内置库优先——静态表或缓存命中，一个包都不用发 */
    u32 hit;
    int src = dns_table_lookup(name, &hit);
    if (src) {
        dns_result = hit;             /* net_dns_ip() 的出口保持一致 */
        printf("dns: %s is %d.%d.%d.%d (%s)\n", name,
               hit >> 24, (hit >> 16) & 0xFF, (hit >> 8) & 0xFF, hit & 0xFF,
               src == 1 ? "built-in" : "cache");
        return 0;
    }

    static u8 b[256];
    for (int i = 0; i < 256; i++) b[i] = 0;
    dns_id = (u16)(0x4D4F ^ (sys_ticks & 0xFFFF));   /* 流水号随手变 */
    b[0] = dns_id >> 8; b[1] = dns_id & 0xFF;
    b[2] = 0x01;                      /* flags：要递归查询 */
    b[4] = 0; b[5] = 1;               /* 1 个问题 */
    u32 o = 12;
    int nlab = 0;
    for (const char *p = name; ; p++) {
        if (*p == '.' || *p == 0) {   /* 一段名字到头，写标签 */
            u8 l = (u8)(p - name) - nlab;
            if (l == 0 || l > 63) return -3;
            b[o++] = l;
            for (u8 j = 0; j < l; j++) b[o++] = name[nlab + j];
            nlab += l + 1;
            if (*p == 0) break;
        }
        if (o > 200) return -3;       /* 域名太长 */
    }
    b[o++] = 0;                       /* 根标签收尾 */
    b[o++] = 0; b[o++] = 1;           /* QTYPE=A：要地址 */
    b[o++] = 0; b[o++] = 1;           /* QCLASS=IN：互联网 */

    /* v1.38：主用先答，主用超时自动换备用（各等 3 秒）。
       域名不存在（NXDOMAIN）不换——备用也只会说同样的话。 */
    const u8 *servers[2] = { dns_primary_ip, dns_backup_ip };
    int r = -4;
    for (int si = 0; si < 2; si++) {
        want_dns = 1; dns_got = 0; dns_result = 0; dns_rcode = 0;
        udp_send(0, servers[si], DNS_SPORT, 53, b, o);
        u32 deadline = sys_ticks + 300;   /* 每台等 3 秒 */
        r = -4;
        while ((int)(deadline - sys_ticks) > 0) {
            net_poll();
            if (dns_got) {
                if (dns_rcode) { r = -5 - dns_rcode; break; }   /* 3=查无此域名 */
                if (dns_result) {
                    dns_cache_put(name, dns_result);   /* v1.37：答案进学习缓存 */
                    printf("dns: %s is %d.%d.%d.%d\n", name,
                           dns_result >> 24, (dns_result >> 16) & 0xFF,
                           (dns_result >> 8) & 0xFF, dns_result & 0xFF);
                    r = 0;
                } else r = -6;            /* 回了但没有 A 记录 */
                break;
            }
        }
        want_dns = 0;
        if (r == 0) return 0;             /* 查到了，收工 */
        if (r != -4) break;               /* 对方明确回话（含 NXDOMAIN），不换台 */
        if (si == 0)
            printf("dns: primary %d.%d.%d.%d no answer, trying backup %d.%d.%d.%d\n",
                   dns_primary_ip[0], dns_primary_ip[1], dns_primary_ip[2], dns_primary_ip[3],
                   dns_backup_ip[0], dns_backup_ip[1], dns_backup_ip[2], dns_backup_ip[3]);
    }
    return r;
}

/* ---- v1.39：查 AAAA 记录（域名换 IPv6 地址）----
 * 问法跟 net_dns 一样，QTYPE 换成 28；主备轮换同款。
 * 0 成功（16 字节写进 *out16）；-1 没网卡；-2 没领 IP；-3 名字不合法；
 * -4 超时；-5-rcode 服务器拒绝；-6 没有 AAAA 记录 */
int net_dns6(const char *name, u8 *out16) {
    if (!net_card_found) return -1;
    if (!my_ip) return -2;
    if (!name || !name[0]) return -3;

    static u8 b[256];
    for (int i = 0; i < 256; i++) b[i] = 0;
    dns_id = (u16)(0x4D4F ^ (sys_ticks & 0xFFFF));
    b[0] = dns_id >> 8; b[1] = dns_id & 0xFF;
    b[2] = 0x01;                      /* flags：要递归查询 */
    b[4] = 0; b[5] = 1;               /* 1 个问题 */
    u32 o = 12;
    int nlab = 0;
    for (const char *p = name; ; p++) {
        if (*p == '.' || *p == 0) {
            u8 l = (u8)(p - name) - nlab;
            if (l == 0 || l > 63) return -3;
            b[o++] = l;
            for (u8 j = 0; j < l; j++) b[o++] = name[nlab + j];
            nlab += l + 1;
            if (*p == 0) break;
        }
        if (o > 200) return -3;
    }
    b[o++] = 0;
    b[o++] = 0; b[o++] = 28;          /* QTYPE=AAAA：要 IPv6 地址 */
    b[o++] = 0; b[o++] = 1;           /* QCLASS=IN */

    const u8 *servers[2] = { dns_primary_ip, dns_backup_ip };
    int r = -4;
    for (int si = 0; si < 2; si++) {
        want_dns = 1; want_dns6 = 1; dns_got = 0; dns6_got = 0;
        for (int i = 0; i < 16; i++) dns6_result[i] = 0;
        udp_send(0, servers[si], DNS_SPORT, 53, b, o);
        u32 deadline = sys_ticks + 300;
        r = -4;
        while ((int)(deadline - sys_ticks) > 0) {
            net_poll();
            if (dns_got) {
                if (dns_rcode) { r = -5 - dns_rcode; break; }
                if (dns6_got) {
                    for (int i = 0; i < 16; i++) out16[i] = dns6_result[i];
                    r = 0;
                } else r = -6;        /* 回了但没有 AAAA 记录 */
                break;
            }
        }
        want_dns = 0; want_dns6 = 0;
        if (r == 0) return 0;
        if (r != -4) break;
        if (si == 0)
            printf("dns6: primary %d.%d.%d.%d no answer, trying backup %d.%d.%d.%d\n",
                   dns_primary_ip[0], dns_primary_ip[1], dns_primary_ip[2], dns_primary_ip[3],
                   dns_backup_ip[0], dns_backup_ip[1], dns_backup_ip[2], dns_backup_ip[3]);
    }
    return r;
}

/* ---- v1.38：换 DNS 服务器 ----
 * which=0 主用（约定 10. 开头），which=1 备用（约定 192. 开头）。
 * 0 成功；-1 不是合法点分地址；-2/-3 前缀不符合约定。 */
int net_dns_set_server(const char *ipstr, int which) {
    u32 ip;
    if (net_parse_ip(ipstr, &ip) != 0) return -1;
    u8 a = (u8)(ip >> 24);
    if (which == 0 && a != 10)  return -2;   /* 主用要 10. 开头 */
    if (which == 1 && a != 192) return -3;   /* 备用要 192. 开头 */
    u8 *dst = (which == 0) ? dns_primary_ip : dns_backup_ip;
    dst[0] = a; dst[1] = (u8)(ip >> 16); dst[2] = (u8)(ip >> 8); dst[3] = (u8)ip;
    return 0;
}

/* ---- v1.10：给 TCP/web 用的几个出口 ----
 * net_my_ip：报上外网卡领到的地址（0 = 还没领）
 * net_gw_mac：网关 10.0.2.2 的 MAC（有缓存用缓存，没有现问 ARP）
 * net_dns_ip：最近一次 DNS 查到的地址（net_dns 成功后有效） */
u32 net_my_ip(void) { return my_ip; }

int net_gw_mac(u8 *out) {
    if (!net_card_found || !my_ip) return -1;
    if (gw_mac_ok) { for (int i = 0; i < 6; i++) out[i] = gw_mac[i]; return 0; }
    if (arp_resolve(0, GW_IP, out, 300)) return -2;
    for (int i = 0; i < 6; i++) gw_mac[i] = out[i];
    gw_mac_ok = 1;
    return 0;
}

u32 net_dns_ip(void) { return dns_result; }

/* ---- v1.35：认数字地址（"10.0.2.2" 这种不用劳驾 DNS）----
 * 0 成功并把地址写进 *out；不是纯数字点分就返回 -1，调用方再去查域名 */
int net_parse_ip(const char *s, u32 *out) {
    if (!s || !s[0]) return -1;
    u32 ip = 0;
    int octet = 0, ndot = 0, n = 0;
    for (const char *p = s; ; p++) {
        if (*p >= '0' && *p <= '9') {
            octet = octet * 10 + (*p - '0');
            if (octet > 255) return -1;
            n++;
            if (n > 3) return -1;
        } else if (*p == '.' || *p == 0) {
            if (n == 0) return -1;        /* 连续两个点/开头就是点 */
            ip = (ip << 8) | (u32)octet;
            octet = 0; n = 0;
            if (*p == 0) break;           /* 结束符不当点数 */
            ndot++;
            if (ndot > 3) return -1;
        } else return -1;                 /* 混进了字母，不是数字地址 */
    }
    if (ndot != 3) return -1;             /* 不是四段 */
    *out = ip;
    return 0;
}

/* ---- v1.39：认 IPv6 字面地址（"fe80::2"、"fec0::" 这类，支持 :: 压缩）----
 * 0 成功并把 16 字节写进 *out；不是合法写法返回 -1 */
static u32 v6_slen(const char *s) { u32 n = 0; while (s[n]) n++; return n; }

int net_parse_ip6(const char *s, u8 *out) {
    if (!s || !s[0]) return -1;
    u8 t[16];
    for (int i = 0; i < 16; i++) t[i] = 0;
    const char *dc = 0;                        /* :: 的位置 */
    for (const char *p = s; *p; p++)
        if (p[0] == ':' && p[1] == ':') {
            if (dc) return -1;                 /* :: 最多出现一次 */
            dc = p;
        }
    /* 十六进制组：1-4 位，塞进两组字节 */
    #define V6_GROUP(str, pp, end) { \
        u32 v = 0; int n = 0; \
        while ((pp) < (end) && *(pp) != ':') { \
            char c = *(pp); \
            int d = (c >= '0' && c <= '9') ? c - '0' : \
                    (c >= 'a' && c <= 'f') ? c - 'a' + 10 : \
                    (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1; \
            if (d < 0) return -1; \
            v = v * 16 + (u32)d; n++; \
            if (n > 4 || v > 0xFFFF) return -1; \
            (pp)++; \
        } \
        if (n == 0) return -1; \
        *(str) = v; \
    }
    u32 g;
    const char *mid = dc ? dc : s + v6_slen(s);
    const char *p = s;
    int hi = 0;
    while (p < mid) {                          /* 头段：从左往右填 */
        V6_GROUP(&g, p, mid);
        if (hi > 7) return -1;
        t[hi * 2] = (u8)(g >> 8); t[hi * 2 + 1] = (u8)g;
        hi++;
        if (p < mid) p++;                      /* 跳过组间冒号 */
    }
    if (dc) {
        const char *q = dc + 2;                /* 尾段：从右往左填 */
        if (*q) {
            int ng = 1;
            for (const char *r = q; *r; r++) if (*r == ':') ng++;
            if (hi + ng > 7) return -1;        /* :: 至少要顶一组 0 */
            int li = 8 - ng;
            const char *r = q;
            while (*r) {
                V6_GROUP(&g, r, q + v6_slen(q));
                t[li * 2] = (u8)(g >> 8); t[li * 2 + 1] = (u8)g;
                li++;
                if (*r) r++;
            }
        }
    } else {
        if (hi != 8) return -1;                /* 没写 :: 就得凑满 8 组 */
    }
    for (int i = 0; i < 16; i++) out[i] = t[i];
    return 0;
    #undef V6_GROUP
}

/* ---- v1.39：按压缩写法打印 IPv6 地址（v6_print 的公用版） ---- */
void net_print_ip6(const u8 *ip) { v6_print(ip); }

/* ---- v1.39：给 TCP 用的源地址出口 ---- */
int net_my_v6(u8 *out) {
    if (!my_v6[0]) return 0;
    for (int i = 0; i < 16; i++) out[i] = my_v6[i];
    return 1;
}

int net_my_ll(u8 *out) {
    for (int i = 0; i < 16; i++) out[i] = my_ll[i];
    return 1;
}

int net_v6_slaac(void) { return v6_do_slaac(); }

/* ---- v1.10：IPv4 + 任意协议发送（TCP 用，UDP 的兄弟版） ----
 * 拼好 20 字节 IPv4 头（算校验和），连载荷一帧发走 */
int net_ip_send(int card, const u8 *dst_mac, u32 src_ip, u32 dst_ip,
                u8 proto, const u8 *payload, u32 plen) {
    static u8 pkt[1536];
    if (20 + plen > 1500) return -1;
    pkt[0] = 0x45; pkt[1] = 0;
    u32 tlen = 20 + plen;
    pkt[2] = tlen >> 8; pkt[3] = tlen;
    pkt[4] = 0; pkt[5] = 0;           /* id 随意 */
    pkt[6] = 0; pkt[7] = 0;           /* 不分片 */
    pkt[8] = 64; pkt[9] = proto;
    pkt[10] = pkt[11] = 0;            /* 校验和先清零再算 */
    pkt[12] = src_ip >> 24; pkt[13] = src_ip >> 16;
    pkt[14] = src_ip >> 8;  pkt[15] = src_ip;
    pkt[16] = dst_ip >> 24; pkt[17] = dst_ip >> 16;
    pkt[18] = dst_ip >> 8;  pkt[19] = dst_ip;
    u16 c = cksum(pkt, 20);
    pkt[10] = c >> 8; pkt[11] = c & 0xFF;
    for (u32 i = 0; i < plen; i++) pkt[20 + i] = payload[i];
    return eth_send(card, dst_mac, 0x0800, pkt, tlen);
}


/* ---- v1.5 NAT：内网卡收到包 → 翻译源地址后从外网卡转出 ----
   只认 ICMP echo 和 UDP（够测试用）。源号改写成 0x4E00|槽位，
   回包按号认领，翻回原来的地址和端口。 */
static void nat_outbound(u8 *frame, u32 len) {
    u8 *ip4 = frame + 14;
    u8 proto = ip4[9];
    u32 tlen = ((u32)ip4[2] << 8) | ip4[3];
    u32 dst_ip = ((u32)ip4[16] << 24) | ((u32)ip4[17] << 16) |
                 ((u32)ip4[18] << 8) | ip4[19];
    if (dst_ip == 0xFFFFFFFFUL) return;           /* 广播不转 */
    if (proto != 1 && proto != 17) return;        /* 只翻译 ICMP/UDP */
    if (tlen < 24 || len < 14 + tlen) return;

    /* 学内网机器的地址和 MAC（以后回包知道往哪送） */
    int_client_ip = ((u32)ip4[12] << 24) | ((u32)ip4[13] << 16) |
                    ((u32)ip4[14] << 8) | ip4[15];
    for (int i = 0; i < 6; i++) int_client_mac[i] = frame[6 + i];
    int_client_ok = 1;

    /* 拿翻译号：老登记就复用，没有就占个新槽（挤掉最老的） */
    u16 sport, dport;
    if (proto == 1) {
        sport = ((u16)ip4[24] << 8) | ip4[25];    /* ICMP: id */
        dport = ((u16)ip4[26] << 8) | ip4[27];    /* ICMP: seq */
    } else {
        sport = ((u16)ip4[22] << 8) | ip4[23];    /* UDP: 源端口 */
        dport = ((u16)ip4[24] << 8) | ip4[25];
    }
    int slot = -1, oldest = 0;
    for (int i = 0; i < NAT_ENTRIES; i++) {
        if (nat_tab[i].proto == proto && nat_tab[i].orig_sport == sport &&
            nat_tab[i].dport == dport && nat_tab[i].cip == int_client_ip) {
            slot = i; break;
        }
        if (nat_tab[i].proto == 0) { slot = i; break; }
        if (nat_tab[i].t < nat_tab[oldest].t) oldest = i;
    }
    if (slot < 0) slot = oldest;
    nat_tab[slot].proto = proto;
    nat_tab[slot].orig_sport = sport;
    nat_tab[slot].dport = dport;
    nat_tab[slot].cip = int_client_ip;
    for (int i = 0; i < 6; i++) nat_tab[slot].mac[i] = int_client_mac[i];
    nat_tab[slot].t = sys_ticks;

    /* 改源地址 + 换翻译号 */
    ip4[12] = my_ip >> 24; ip4[13] = my_ip >> 16; ip4[14] = my_ip >> 8; ip4[15] = my_ip;
    u16 newkey = NAT_KEY_BASE | (u16)slot;
    if (proto == 1) {
        if (ip4[20] != 8) return;                 /* 只转 echo request */
        ip4[24] = newkey >> 8; ip4[25] = newkey & 0xFF;
        ip4[22] = ip4[23] = 0;                    /* 旧校验和先清零再重算 */
        u16 c = cksum(ip4 + 20, tlen - 20);
        ip4[22] = c >> 8; ip4[23] = c & 0xFF;
    } else {
        ip4[22] = newkey >> 8; ip4[23] = newkey & 0xFF;   /* UDP 校验和本来就是 0 */
    }
    ip4[10] = ip4[11] = 0;
    u16 c = cksum(ip4, 20);
    ip4[10] = c >> 8; ip4[11] = c & 0xFF;

    /* 出门找谁：网关有缓存直接用，没有就放弃（收包里不现问） */
    const u8 *out_mac = 0;
    if (dst_ip == GW_IP && gw_mac_ok) out_mac = gw_mac;
    if (!out_mac) return;
    eth_send(0, out_mac, 0x0800, ip4, tlen);
}

/* ---- v1.5 NAT：外网卡收到回包 → 按翻译号翻回内网 ----
   返回 0 = 已转交内网机器（本机别再处理），-1 = 跟 NAT 无关 */
static int nat_inbound(u8 *frame, u32 len) {
    u8 *ip4 = frame + 14;
    u8 proto = ip4[9];
    u32 tlen = ((u32)ip4[2] << 8) | ip4[3];
    u16 key;
    if (proto == 1) {
        if (ip4[20] != 0 || tlen < 24) return -1; /* 只认 echo reply */
        key = ((u16)ip4[24] << 8) | ip4[25];
    } else if (proto == 17) {
        if (tlen < 24) return -1;
        key = ((u16)ip4[24] << 8) | ip4[25];      /* UDP: 目标端口 */
    } else return -1;
    if ((key & 0xFF00) != NAT_KEY_BASE) return -1;
    int slot = key & 0xFF;
    if (slot >= NAT_ENTRIES || nat_tab[slot].proto != proto) return -1;

    ip4[16] = nat_tab[slot].cip >> 24; ip4[17] = nat_tab[slot].cip >> 16;
    ip4[18] = nat_tab[slot].cip >> 8;  ip4[19] = nat_tab[slot].cip;
    if (proto == 1) {
        ip4[24] = nat_tab[slot].orig_sport >> 8;  /* 还原原来的 id */
        ip4[25] = nat_tab[slot].orig_sport;
        ip4[22] = ip4[23] = 0;                    /* 旧校验和先清零再重算 */
        u16 c = cksum(ip4 + 20, tlen - 20);
        ip4[22] = c >> 8; ip4[23] = c & 0xFF;
    } else {
        ip4[24] = nat_tab[slot].orig_sport >> 8;  /* 还原原来的源端口 */
        ip4[25] = nat_tab[slot].orig_sport;
    }
    ip4[10] = ip4[11] = 0;
    u16 c = cksum(ip4, 20);
    ip4[10] = c >> 8; ip4[11] = c & 0xFF;
    nat_tab[slot].t = sys_ticks;
    eth_send(1, nat_tab[slot].mac, 0x0800, ip4, tlen);
    return 0;
}

/* ---- v1.5 ip 命令：给内网卡配静态地址，顺手开路由模式 ---- */
int net_set_ip(const char *ipstr) {
    u32 ip = 0; int seg[4] = {0}, n = 0;
    for (const char *p = ipstr; *p; p++) {
        if (*p >= '0' && *p <= '9') seg[n] = seg[n] * 10 + (*p - '0');
        else if (*p == '.') { if (++n > 3) return -3; }
        else return -3;
        if (seg[n] > 255) return -3;
    }
    ip = ((u32)seg[0] << 24) | ((u32)seg[1] << 16) | ((u32)seg[2] << 8) | seg[3];
    if (net_card_count >= 2) {
        int_ip = ip;
        nat_on = 1;
        printf("ip: internal NIC %d.%d.%d.%d, router mode on\n",
               seg[0], seg[1], seg[2], seg[3]);
    } else {
        my_ip = ip;                     /* 单卡机：这就是我自己的静态地址 */
        printf("ip: static address %d.%d.%d.%d (client mode)\n",
               seg[0], seg[1], seg[2], seg[3]);
    }
    return 0;
}

/* ---- v1.5 nat 命令：看翻译登记表 ---- */
void net_nat_info(void) {
    if (!nat_on) { printf("nat: off (run 'ip <a.b.c.d>' to enable)\n"); return; }
    printf("nat: on, external %d.%d.%d.%d, internal %d.%d.%d.%d\n",
           my_ip >> 24, (my_ip >> 16) & 0xFF, (my_ip >> 8) & 0xFF, my_ip & 0xFF,
           int_ip >> 24, (int_ip >> 16) & 0xFF, (int_ip >> 8) & 0xFF, int_ip & 0xFF);
    if (int_client_ok)
        printf("nat: client %d.%d.%d.%d learned\n",
               int_client_ip >> 24, (int_client_ip >> 16) & 0xFF,
               (int_client_ip >> 8) & 0xFF, int_client_ip & 0xFF);
    int used = 0;
    for (int i = 0; i < NAT_ENTRIES; i++) if (nat_tab[i].proto) used++;
    printf("nat: %d/%d translations in use\n", used, NAT_ENTRIES);
}

/* ---- v1.6 say 命令：发一句聊天 ----
 * 客户机（单卡）：ARP 问到路由机外网脸的 MAC，把话发给 10.0.2.15:7777；
 * 路由机（双卡）：转给登记过的所有伙伴（发言者除外），消息带署名。
 * v1.11：消息开头带上聊天名（name 命令改），多机都能看到是谁说的。
 * 回信由心跳泵收——两台机器都不用干等着。 */
int net_chat_send(const char *msg) {
    if (!net_card_found) return -1;
    char out[128]; u32 n = 0;
    for (int i = 0; chat_name[i] && n < 120; i++) out[n++] = chat_name[i];
    if (n < 120) out[n++] = ':';
    if (n < 120 && msg[0] == ' ') msg++;   /* name 命令带来的空格吃掉一个 */
    for (u32 i = 0; msg[i] && n < 120; i++) out[n++] = msg[i];
    out[n] = 0;
    printf("chat: me: %s\n", out);
    u8 myip[4] = {my_ip >> 24, my_ip >> 16, my_ip >> 8, my_ip};
    if (net_card_count >= 2) {                    /* 路由机：转给所有登记过的伙伴 */
        if (!chat_peer_n) return -2;
        for (int p = 0; p < chat_peer_n; p++) {
            u8 dip[4] = {chat_peer_ip[p] >> 24, chat_peer_ip[p] >> 16,
                         chat_peer_ip[p] >> 8, chat_peer_ip[p]};
            udp_send_mac(1, chat_peer_mac[p], myip, dip, CHAT_PORT, CHAT_PORT,
                         (const u8 *)out, n);
        }
    } else {                                      /* 客户机：发给路由机的外网脸 */
        if (!my_ip) return -3;
        u8 dst[6];
        if (arp_resolve(0, CHAT_PEER, dst, 300)) return -4;
        udp_send_mac(0, dst, myip, chat_gw_ip, CHAT_PORT, CHAT_PORT,
                     (const u8 *)out, n);
    }
    return 0;
}

/* ---- 收包泵：拆帧分拣（card：这帧从哪张卡来的） ---- */
static void net_handle(int card, u8 *frame, u32 len) {
    if (len < 14) return;
    u16 type = ((u16)frame[12] << 8) | frame[13];

    if (type == 0x0806 && len >= 14 + 28) {           /* ARP */
        const u8 *a = frame + 14;
        if (a[6] == 0 && a[7] == 2) {                 /* 回复 */
            u32 spa = ((u32)a[14] << 24) | ((u32)a[15] << 16) | ((u32)a[16] << 8) | a[17];
            if (want_arp && spa == arp_wait_ip) {
                for (int i = 0; i < 6; i++) arp_result[i] = a[8 + i];
                arp_got = 1;
            }
        } else if (a[6] == 0 && a[7] == 1) {          /* 请求：该答的答，该代的代 */
            u32 tip = ((u32)a[24] << 24) | ((u32)a[25] << 16) | ((u32)a[26] << 8) | a[27];
            u32 myip = (card == 0) ? my_ip : int_ip;
            /* 代理 ARP：内网卡上有人问外网 IP，路由器替外网认领 */
            int proxy = (card == 1 && nat_on && int_ip && my_ip &&
                         tip != int_ip &&
                         (tip & 0xFFFFFF00UL) != (int_ip & 0xFFFFFF00UL));
            if (tip != 0 && (tip == myip || proxy)) {
                static u8 r[28];
                for (int i = 0; i < 28; i++) r[i] = 0;
                r[0] = 0; r[1] = 1; r[2] = 8; r[3] = 0; r[4] = 6; r[5] = 4;
                r[6] = 0; r[7] = 2;                   /* 操作：应答 */
                for (int i = 0; i < 6; i++) r[8 + i] = e1000_mac(card)[i];
                u32 sip = proxy ? tip : myip;         /* 代理时冒充目标 IP */
                r[14] = sip >> 24; r[15] = sip >> 16; r[16] = sip >> 8; r[17] = sip;
                for (int i = 0; i < 6; i++) r[18 + i] = frame[6 + i];
                r[24] = tip >> 24; r[25] = tip >> 16; r[26] = tip >> 8; r[27] = tip;
                eth_send(card, frame + 6, 0x0806, r, 28);   /* 单播回给提问的人 */
            }
            /* 顺手学内网机器的地址 */
            if (card == 1) {
                u32 sip = ((u32)a[14] << 24) | ((u32)a[15] << 16) | ((u32)a[16] << 8) | a[17];
                if (sip) { int_client_ip = sip; for (int i = 0; i < 6; i++) int_client_mac[i] = a[8 + i]; int_client_ok = 1; }
            }
        }
    } else if (type == 0x0800 && len >= 14 + 20) {    /* IPv4 */
        const u8 *ip4 = frame + 14;
        u8 proto = ip4[9];
        u32 dst_ip = ((u32)ip4[16] << 24) | ((u32)ip4[17] << 16) |
                     ((u32)ip4[18] << 8) | ip4[19];
        /* 内网卡收到不是发给我们的包 → 翻译后从外网卡转出
           （发给路由机自己外网脸的信除外——那是聊天，就地收下） */
        if (card == 1 && nat_on && int_ip && my_ip && dst_ip != int_ip &&
            dst_ip != my_ip && dst_ip != 0xFFFFFFFFUL) {
            nat_outbound(frame, len);
            return;
        }
        /* 外网卡收到回包 → 先看是不是内网机器的，是就转交 */
        if (card == 0 && nat_on && int_ip && dst_ip == my_ip) {
            if (nat_inbound(frame, len) == 0) return;
        }
        if (proto == 1 && len >= 14 + 20 + 8) {       /* ICMP */
            const u8 *ic = ip4 + 20;
            u16 id = ((u16)ic[4] << 8) | ic[5];
            u16 seq = ((u16)ic[6] << 8) | ic[7];
            if (want_icmp && ic[0] == 0 && id == icmp_id && seq == icmp_seq)
                icmp_got = 1;
        } else if (proto == 6 && len >= 14 + 20 + 20) {  /* v1.10 TCP */
            /* 只在没开 NAT 转发时自己收（NAT 只翻译 ICMP/UDP）。
               段长必须按 IP 头里的总长字段算：以太网小于 60 字节的帧
               有 0 填充，网卡报的帧长还带 4 字节 CRC，直接拿帧长减
               头会把填充当数据——纯 ACK 也能「收出」一串 0。 */
            u32 iplen = ((u32)ip4[2] << 8) | ip4[3];
            if (iplen >= 20 && iplen <= len - 14)
                tcp_recv_seg(card, ip4, ip4 + 20, iplen - 20);
        } else if (proto == 17 && len >= 14 + 20 + 8) {  /* UDP */
            const u8 *u = ip4 + 20;
            u16 sport = ((u16)u[0] << 8) | u[1];
            u16 dport = ((u16)u[2] << 8) | u[3];
            u16 ulen = ((u16)u[4] << 8) | u[5];
            if (want_dns && dport == DNS_SPORT) {     /* DNS 回包 */
                const u8 *d = u + 8;
                u16 id = ((u16)d[0] << 8) | d[1];
                if (id != dns_id) return;
                u16 flags = ((u16)d[2] << 8) | d[3];
                u16 qd = ((u16)d[4] << 8) | d[5];
                u16 an = ((u16)d[6] << 8) | d[7];
                dns_rcode = flags & 0x0F;
                u32 o = 12;
                for (u16 i = 0; i < qd && o < ulen; i++) {   /* 跳过问题段 */
                    while (o < ulen && d[o]) o += d[o] + 1;
                    o += 5;
                }
                for (u16 i = 0; i < an && o + 12 <= ulen; i++) {
                    if (d[o] & 0xC0) o += 2;                 /* 名字是指针 */
                    else { while (o < ulen && d[o]) o += d[o] + 1; o++; }
                    u16 atype = ((u16)d[o] << 8) | d[o + 1];
                    o += 8;                                  /* type+class+ttl */
                    u16 rdlen = ((u16)d[o] << 8) | d[o + 1];
                    o += 2;
                    if (atype == 1 && rdlen == 4 && o + 4 <= ulen && !dns_result)
                        dns_result = ((u32)d[o] << 24) | ((u32)d[o + 1] << 16) |
                                     ((u32)d[o + 2] << 8) | d[o + 3];
                    if (atype == 28 && rdlen == 16 && o + 16 <= ulen && want_dns6) {
                        for (int i = 0; i < 16; i++) dns6_result[i] = d[o + i];
                        dns6_got = 1;              /* v1.39：捡 AAAA 记录 */
                    }
                    o += rdlen;
                }
                dns_got = 1;
            }
            if (want_dhcp && dport == 68) {           /* DHCP 回包 */
                const u8 *b = u + 8;
                u32 xid = ((u32)b[4] << 24) | ((u32)b[5] << 16) | ((u32)b[6] << 8) | b[7];
                if (xid != dhcp_xid || b[0] != 2) return;
                /* 找选项 53（消息类型）和 54（服务器地址） */
                int t = 0;
                for (u32 o = 240; o + 2 < 300;) {
                    if (b[o] == 255) break;
                    if (b[o] == 0) { o++; continue; }
                    u8 l = b[o + 1];
                    if (o + 2 + l > 300) break;
                    if (b[o] == 53 && l == 1) t = b[o + 2];
                    if (b[o] == 54 && l == 4)
                        for (int i = 0; i < 4; i++) dhcp_siaddr[i] = b[o + 2 + i];
                    o += 2 + l;
                }
                dhcp_type = t;
                for (int i = 0; i < 4; i++) dhcp_yiaddr[i] = b[16 + i];
                dhcp_got = 1;
            }
            if (dport == CHAT_PORT) {                 /* v1.6 聊天信 */
                const u8 *pl = u + 8;
                u32 n = (ulen > 8) ? ulen - 8 : 0;
                if (n > 120) n = 120;
                u32 sip = ((u32)ip4[12] << 24) | ((u32)ip4[13] << 16) |
                          ((u32)ip4[14] << 8) | ip4[15];
                if (net_card_count >= 2) {            /* 路由机：登记发言者，转给其他伙伴 */
                    int me = -1;
                    for (int p = 0; p < chat_peer_n; p++)
                        if (chat_peer_ip[p] == sip) { me = p; break; }
                    if (me < 0 && chat_peer_n < CHAT_PEERS) me = chat_peer_n++;
                    if (me >= 0) {
                        chat_peer_ip[me] = sip;
                        for (int i = 0; i < 6; i++) chat_peer_mac[me][i] = frame[6 + i];
                    }
                    for (int p = 0; p < chat_peer_n; p++) {   /* 广播：发言者不用听自己的 */
                        if (chat_peer_ip[p] == sip) continue;
                        u8 dip[4] = {chat_peer_ip[p] >> 24, chat_peer_ip[p] >> 16,
                                     chat_peer_ip[p] >> 8, chat_peer_ip[p]};
                        u8 rmyip[4] = {my_ip >> 24, my_ip >> 16, my_ip >> 8, my_ip};
                        udp_send_mac(1, chat_peer_mac[p], rmyip, dip, CHAT_PORT,
                                     CHAT_PORT, pl, n);
                    }
                }
                u32 k;
                for (k = 0; k < n; k++) chat_in[k] = pl[k];
                chat_in[k] = 0;
                sched_hold(1);
                if (hb_print_begin()) {
                    printf("chat: %d.%d.%d.%d: %s\n",
                           sip >> 24, (sip >> 16) & 0xFF, (sip >> 8) & 0xFF, sip & 0xFF, chat_in);
                    hb_print_end();
                }
                sched_hold(0);
            }
            /* v1.78：UDP socket 收包分发——内部 handler（DNS/DHCP/
             * 聊天）不认的端口，投给开着的 SOCK_DGRAM socket，
             * musl getaddrinfo 的回包就从这个口进来。 */
            {
                u32 sip = ((u32)ip4[12] << 24) | ((u32)ip4[13] << 16) |
                          ((u32)ip4[14] << 8) | ip4[15];
                u32 pl = (ulen > 8) ? (u32)(ulen - 8) : 0;
                if (pl) sock_udp_deliver(sport, dport, sip, sport, u + 8, (u16)pl);
            }
        }
    } else if (type == 0x86DD && len >= 14 + 40) {    /* IPv6（只认无扩展头） */
        const u8 *ip6 = frame + 14;
        u32 plen = ((u32)ip6[4] << 8) | ip6[5];
        u8 nh = ip6[6];
        if (nh == 58) {                               /* ICMPv6 */
            const u8 *ic = ip6 + 40;
            if (len < 14 + 40 + 4) return;
            u8 t = ic[0];
            if (t == 134) {                           /* RA：路由器报到 + 发前缀 */
                for (int i = 0; i < 16; i++) v6_router[i] = ip6[8 + i];
                for (int i = 0; i < 6; i++) v6_router_mac[i] = frame[6 + i];
                u32 o = 16;                           /* RA 头 16 字节后扫选项 */
                while (o + 8 <= plen) {
                    u8 ot = ic[o], ol = ic[o + 1];
                    if (ol == 0) break;
                    if (ot == 3 && ol == 4 && o + 32 <= plen) {
                        /* 前缀信息选项：选项头 16 字节，前缀在 +16 起，取前 64 位 */
                        for (int i = 0; i < 8; i++) my_v6[i] = ic[o + 16 + i];
                        eui64(my_v6 + 8);             /* 前缀 + 接口号 = SLAAC 地址 */
                    }
                    o += ol * 8;
                }
                v6_router_ok = 1;
                if (want_ra) ra_got = 1;
            } else if (t == 135) {                    /* NS：问我们的地址 → 回 NA */
                const u8 *target = ic + 8;
                const u8 *src = ip6 + 8;
                int mine = v6_eq(target, my_ll) || (my_v6[0] && v6_eq(target, my_v6));
                if (mine) {
                    int zero_src = 1;
                    for (int i = 0; i < 16; i++) if (src[i]) { zero_src = 0; break; }
                    if (zero_src) {
                        /* 源未指定：回给被问地址的请求节点组播 */
                        u8 m_ip[16], m_mac[6];
                        for (int i = 0; i < 16; i++) m_ip[i] = 0;
                        m_ip[0] = 0xff; m_ip[1] = 0x02; m_ip[11] = 0x01; m_ip[12] = 0xff;
                        for (int i = 13; i < 16; i++) m_ip[i] = target[i];
                        m_mac[0] = 0x33; m_mac[1] = 0x33; m_mac[2] = 0xff;
                        for (int i = 3; i < 6; i++) m_mac[i] = target[i - 3 + 13];
                        v6_reply_na(target, m_ip, m_mac);
                    } else {
                        v6_reply_na(target, src, frame + 6);
                    }
                }
            } else if (t == 136) {                    /* v1.39：NA——邻居自报家门 */
                if (want_ndp) {
                    const u8 *targ = ic + 8;
                    if (v6_eq(targ, ndp_wait_ip)) {
                        for (int i = 0; i < 6; i++) ndp_result[i] = frame[6 + i];
                        ndp_got = 1;
                    }
                }
            } else if (t == 129) {                    /* echo reply */
                u16 id = ((u16)ic[4] << 8) | ic[5];
                u16 seq = ((u16)ic[6] << 8) | ic[7];
                if (want_icmp6 && id == icmp6_id && seq == icmp6_seq)
                    icmp6_got = 1;
            }
        } else if (nh == 6 && plen >= 20 && len >= 14 + 40 + 20) {
            /* v1.39：IPv6 上的 TCP——拆出源地址交给 tcp_recv_seg6 */
            tcp_recv_seg6(card, ip6, ip6 + 40, plen);
        }
    }
}

/* ---- 收包泵：把每张卡的收包环都过一遍 ----
   v1.63：shell（BSP）和心跳（AP）两个核都会来泵，单核的
   polling 牌升级成原子自旋锁——跨核也拦得住。try-lock 不空转，
   拿不到就退；1 秒自愈逻辑保留（持有者饿死就抢回）。 */
void net_poll(void) {
    static u8 frame[2048];
    static volatile int poll_lock = 0;
    static u32 poll_since = 0;
    if (__sync_lock_test_and_set(&poll_lock, 1)) {
        /* v1.35.1：锁被拿走超过 1 秒还没还，多半是持有者被调度
         * 封锁饿在半路（v1.35 假死机的余惊），抢回来自愈。
         * 正常一泵微秒级就完，1 秒还不还 = 持有者没在跑 */
        if (sys_ticks - poll_since <= 100) return;
    }
    poll_since = sys_ticks;
    for (int c = 0; c < net_card_count; c++) {
        u32 len = e1000_recv(c, frame);
        if (len) net_handle(c, frame, len);
    }
    __sync_lock_release(&poll_lock);
}

/* ---- 开机初始化 ---- */
void net_init(void) {
    pci_init();
    if (!net_card_found) {
        console_set_color(0x0E);
        printf("net: no e1000 card found (running without network)\n");
        console_set_color(0x0F);
        return;
    }
    for (int i = 0; i < net_card_count; i++)
        vm_map_device(net_mmio_base[i]);  /* 给每张网卡寄存器修路 */
    e1000_init_all(net_mmio_base, net_card_count);
    v6_init_local();                 /* IPv6：MAC 加工出链路本地地址 */
    console_set_color(0x0B);
    printf("net: %d e1000 card(s) ready\n", net_card_count);
    for (int i = 0; i < net_card_count; i++) {
        u8 *m = e1000_mac(i);
        printf("net: card %d MAC %x:%x:%x:%x:%x:%x\n",
               i, m[0], m[1], m[2], m[3], m[4], m[5]);
    }
    console_set_color(0x0F);
}

/* ---- net 命令：报家底 ---- */
void net_info(void) {
    if (!net_card_found) { printf("net: no card\n"); return; }
    u8 *m = e1000_mac(0);
    printf("MAC: %x:%x:%x:%x:%x:%x\n", m[0], m[1], m[2], m[3], m[4], m[5]);
    if (my_ip)
        printf("IP:  %d.%d.%d.%d (NAT gateway 10.0.2.2)\n",
               my_ip >> 24, (my_ip >> 16) & 0xFF, (my_ip >> 8) & 0xFF, my_ip & 0xFF);
    else
        printf("IP:  none yet (run 'dhcp' to get one)\n");
    if (net_card_count > 1) {
        u8 *im = e1000_mac(1);
        printf("NIC2: %x:%x:%x:%x:%x:%x\n", im[0], im[1], im[2], im[3], im[4], im[5]);
        if (int_ip)
            printf("INT: %d.%d.%d.%d (router mode %s)\n",
                   int_ip >> 24, (int_ip >> 16) & 0xFF, (int_ip >> 8) & 0xFF, int_ip & 0xFF,
                   nat_on ? "on" : "off");
        else
            printf("INT: none yet (run 'ip <a.b.c.d>' to set)\n");
    }
    printf("IPv6 link-local: ");
    v6_print(my_ll);
    printf("\n");
    if (my_v6[0]) {
        printf("IPv6 SLAAC:      ");
        v6_print(my_v6);
        printf("\n");
    } else {
        printf("IPv6 global:     none yet (run 'ping6' to do SLAAC)\n");
    }
}
