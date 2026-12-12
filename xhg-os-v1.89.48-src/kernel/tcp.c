/* ============================================================
 * MiniOS v1.10 — TCP 传输层
 * UDP 像「寄明信片」：扔出去就不管了；TCP 像「打电话」：
 * 先握手（SYN → SYN+ACK → ACK）确认两边都在，再一句一句聊，
 * 每句都有编号（序号），对方听到要回执（ACK），挂电话前还要
 * 互相道别（FIN）。HTTP 网页就跑在 TCP 上。
 *
 * 简化设计（教学版）：
 *   - 同一时刻只有一条连接（全局状态机）
 *   - 只按顺序收数据，乱序/重复的段回个 ACK 催重发
 *   - 发送数据等回执，超时重发，最多 3 次
 * 出门一律走网关（10.0.2.2）的 MAC，跟真电脑一个规矩。
 * ============================================================ */
#include "kernel.h"

extern int net_card_found;   /* pci.c：找到网卡了吗（net.c 同款） */

/* ---- TCP 段头标志位 ---- */
#define TCP_FIN 0x01
#define TCP_SYN 0x02
#define TCP_RST 0x04
#define TCP_PSH 0x08
#define TCP_ACK 0x10

/* ---- 连接状态机 ---- */
#define TS_CLOSED      0    /* 没连接 */
#define TS_SYN_SENT    1    /* 打过招呼了，等对方应声 */
#define TS_ESTABLISHED 2    /* 通了，可以聊 */
#define TS_FIN_WAIT    3    /* 我们说了再见，等回执 */
#define TS_LISTEN      4    /* v1.35：开着门等客（服务器模式） */

static int ts;               /* 当前状态 */
static int server_mode;      /* v1.35：1=当服务器（close 完回 LISTEN 继续接客） */
static u32 rip;              /* 对方 IP（大端存法） */
static u16 rport, lport;     /* 对方端口 / 本地端口 */
static u32 seq_next;         /* 下一个要发的序号 */
static u32 ack_next;         /* 期待对方发来的序号 */
static u8  rmac[6];          /* 出门用的 MAC（网关的） */
static int remote_fin;       /* 对方说了再见 */
static int got_syn;          /* 握手钩子通知 */
static int got_ack;          /* 收包钩子通知：来了回执 */
static u32 ack_arrived;      /* 对方确认到的序号 */

/* ---- v1.39：双栈——同一套状态机跑 IPv4 和 IPv6 ----
 * 对方地址统一存 16 字节：IPv4 对手存成 ::ffff:a.b.c.d（v4 映射写法），
 * v6mode=0 走老路（IPv4 头 + v4 伪头校验和），=1 走 IPv6 头 + v6 伪头。
 * laddr6 是这条连接我用的源地址（v6 时有效：链路本地目标用 my_ll，
 * 全球目标用 SLAAC 地址）。 */
static u8  rip6[16];
static u8  laddr6[16];
static int v6mode;

static int is_v4mapped(const u8 *a) {
    for (int i = 0; i < 10; i++) if (a[i]) return 0;
    return a[10] == 0xff && a[11] == 0xff;
}

/* 收到的数据先攒在这，tcp_recv 来取（取走前面，剩下的前移） */
static u8  rcv[16384];
static u32 rcv_len;

/* v1.35：乱序段暂存区——缺口后面的段先寄存，缺口补上就顺次放行。
 * 没有它，缺口后面的段只能扔掉等对方超时重发，一发慢就全慢 */
#define HOLD_N   8
#define HOLD_LEN 1440
static struct {
    u32 seq;
    u32 len;
    u8  data[HOLD_LEN];
} hold[HOLD_N];

/* 把寄存区里「正好轮到」的段顺次搬进收缓冲（可能一连串） */
static void hold_drain(void) {
    int moved = 1;
    while (moved) {
        moved = 0;
        for (int i = 0; i < HOLD_N; i++) {
            if (hold[i].len && hold[i].seq == ack_next) {
                u32 space = sizeof(rcv) - rcv_len;
                if (hold[i].len > space) return;   /* 收缓冲满：等应用取走再说 */
                for (u32 k = 0; k < hold[i].len; k++)
                    rcv[rcv_len + k] = hold[i].data[k];
                rcv_len += hold[i].len;
                ack_next += hold[i].len;
                hold[i].len = 0;
                moved = 1;
            }
        }
    }
}

/* 寄存一段乱序数据（重复的段不存） */
static void hold_put(u32 seq, const u8 *pl, u32 plen) {
    if (plen > HOLD_LEN) return;
    for (int i = 0; i < HOLD_N; i++)
        if (hold[i].len && hold[i].seq == seq) return;
    for (int i = 0; i < HOLD_N; i++) {
        if (!hold[i].len) {
            hold[i].seq = seq;
            hold[i].len = plen;
            for (u32 k = 0; k < plen; k++) hold[i].data[k] = pl[k];
            return;
        }
    }
    /* 寄存区满：不存，靠对方重传（教学版 8 格够用） */
}

/* 新连接前清空寄存区（上一条的旧账不能带到这一条） */
static void hold_reset(void) {
    for (int i = 0; i < HOLD_N; i++) hold[i].len = 0;
}

/* ---- 校验和：16 位反码求和（跟 net.c 一个算法） ---- */
static u32 sum_seg(const u8 *p, u32 len) {
    u32 s = 0;
    for (u32 i = 0; i + 1 < len; i += 2) s += ((u32)p[i] << 8) | p[i + 1];
    if (len & 1) s += (u32)p[len - 1] << 8;
    return s;
}

/* TCP 校验和要连「伪头」一起算：源地址+目的地址+协议号+段长，
   让收包的人能确认「这信确实是发给这台机器的」 */
static u16 tcp_cksum(u32 src, u32 dst, const u8 *seg, u32 len) {
    u8 ph[12];
    ph[0] = src >> 24; ph[1] = src >> 16; ph[2] = src >> 8; ph[3] = src;
    ph[4] = dst >> 24; ph[5] = dst >> 16; ph[6] = dst >> 8; ph[7] = dst;
    ph[8] = 0; ph[9] = 6;                       /* 协议号：TCP */
    ph[10] = len >> 8; ph[11] = len & 0xFF;
    u32 s = sum_seg(ph, 12) + sum_seg(seg, len);
    while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
    return (u16)(~s & 0xFFFF);
}

/* v1.39：IPv6 伪头 40 字节——源 16 + 目的 16 + 上层长度 4 + 0×3 + 下一头 */
static u16 tcp_cksum6(const u8 *src, const u8 *dst, const u8 *seg, u32 len) {
    u8 ph[40];
    for (int i = 0; i < 16; i++) { ph[i] = src[i]; ph[16 + i] = dst[i]; }
    ph[32] = ph[33] = ph[34] = 0;
    ph[35] = 6;                                 /* 下一头：TCP */
    ph[36] = len >> 8; ph[37] = len & 0xFF;
    ph[38] = ph[39] = 0;
    u32 s = sum_seg(ph, 40) + sum_seg(seg, len);
    while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
    return (u16)(~s & 0xFFFF);
}

/* ---- 发一段 TCP（用当前全局状态填头，v1.39 起分双栈） ---- */
static void seg_tx(u8 flags, const u8 *payload, u32 plen) {
    static u8 seg[1460];
    if (plen > 1400) plen = 1400;
    seg[0] = lport >> 8; seg[1] = lport;
    seg[2] = rport >> 8; seg[3] = rport;
    seg[4] = seq_next >> 24; seg[5] = seq_next >> 16;
    seg[6] = seq_next >> 8;  seg[7] = seq_next;
    seg[8] = ack_next >> 24; seg[9] = ack_next >> 16;
    seg[10] = ack_next >> 8; seg[11] = ack_next;
    seg[12] = 0x50;                   /* 数据偏移：5×4=20 字节头 */
    seg[13] = flags;
    seg[14] = 0x20; seg[15] = 0;      /* 窗口 8192（能收多少） */
    seg[16] = seg[17] = 0;            /* 校验和先清零再算 */
    seg[18] = seg[19] = 0;            /* 紧急指针：不用 */
    for (u32 i = 0; i < plen; i++) seg[20 + i] = payload[i];
    if (v6mode) {
        u16 c = tcp_cksum6(laddr6, rip6, seg, 20 + plen);
        seg[16] = c >> 8; seg[17] = c & 0xFF;
        net_ip6_send(rmac, laddr6, rip6, 6, 64, seg, 20 + plen);
    } else {
        u16 c = tcp_cksum(net_my_ip(), rip, seg, 20 + plen);
        seg[16] = c >> 8; seg[17] = c & 0xFF;
        net_ip_send(0, rmac, net_my_ip(), rip, 6, seg, 20 + plen);
    }
}

/* ---- 收包钩子：net.c 拆到 IP 层就交给我们（v1.39 起双栈共用） ----
 * src16 是对方的 16 字节地址（IPv4 对手存成 ::ffff:a.b.c.d），
 * seg 是 TCP 段，seglen 是段长 */
static void tcp_recv_common(const u8 *src16, const u8 *seg, u32 seglen) {
    if (seglen < 20) return;
    u16 sport = ((u16)seg[0] << 8) | seg[1];   /* 对方的源端口 */
    u16 dport = ((u16)seg[2] << 8) | seg[3];   /* 发给我们本地端口才认 */
    if (dport != lport) return;
    u32 seq = ((u32)seg[4] << 24) | ((u32)seg[5] << 16) |
              ((u32)seg[6] << 8) | seg[7];
    u32 ack = ((u32)seg[8] << 24) | ((u32)seg[9] << 16) |
              ((u32)seg[10] << 8) | seg[11];
    u8 off = seg[12] >> 4;                     /* 数据偏移（×4 字节） */
    if (off < 5) return;
    u32 hlen = (u32)off * 4;
    if (seglen < hlen) return;
    u8 flags = seg[13];
    u32 plen = seglen - hlen;
    const u8 *pl = seg + hlen;

    /* v1.35：LISTEN 状态只认「你好」（SYN），别的先不理 */
    if (ts == TS_LISTEN) {
        if ((flags & TCP_SYN) && !(flags & TCP_ACK)) {
            for (int i = 0; i < 16; i++) rip6[i] = src16[i];
            v6mode = !is_v4mapped(src16);      /* 客人走哪个栈，回信就走哪个 */
            rip = ((u32)src16[12] << 24) | ((u32)src16[13] << 16) |
                  ((u32)src16[14] << 8) | src16[15];
            rport = sport;
            seq_next = 0x2000 + (sys_ticks << 2);  /* 服务器自己的初始序号 */
            ack_next = seq + 1;                    /* 对方的 SYN 占一个序号 */
            rcv_len = 0; remote_fin = 0; got_ack = 0; hold_reset();
            ts = TS_ESTABLISHED;
            got_syn = 1;
            seg_tx(TCP_SYN | TCP_ACK, 0, 0);       /* 第二下：我也在，请讲 */
            seq_next += 1;                         /* SYN 占一个序号，正文从下一个开始 */
        }
        return;
    }
    if (sport != rport) return;    /* 已接的客人：对上号才认 */

    if (flags & TCP_RST) {         /* 对方拒接/拆线 */
        ts = server_mode ? TS_LISTEN : TS_CLOSED;
        return;
    }

    if (ts == TS_SYN_SENT) {
        if ((flags & TCP_SYN) && (flags & TCP_ACK)) {
            ack_next = seq + 1;        /* 对方的 SYN 占一个序号 */
            seq_next = ack;            /* 我们的 SYN 被确认了 */
            ts = TS_ESTABLISHED;
            got_syn = 1;
            seg_tx(TCP_ACK, 0, 0);     /* 握手第三下：我也应一声 */
        }
        return;
    }

    /* ESTABLISHED / FIN_WAIT：收数据、记回执 */
    if (flags & TCP_ACK) {
        ack_arrived = ack;
        got_ack = 1;
    }
    if (plen) {
        /* v1.35：先对序号——「正好轮到我」的段收进收缓冲，
         * 排在缺口后面的段寄存起来，重复的段只催不收：
         * 旧版不看序号照单全收，丢了一段后迟到的下一段会被
         * 顶替存进去，回执还越过缺口，对方就永远不补了 */
        if (seq == ack_next) {
            u32 space = sizeof(rcv) - rcv_len;
            if (plen <= space) {       /* 放得下：整段收下 */
                for (u32 i = 0; i < plen; i++) rcv[rcv_len + i] = pl[i];
                rcv_len += plen;
                ack_next += plen;
                hold_drain();          /* 缺口补上了？寄存的段顺次放行 */
            }
            /* 放不下就一段都不收、回执停在原地——
             * 对方等不到新回执会自己重发，数据一个字节都不丢
             * （旧版硬塞截断还照单全收，等于偷偷弄丢数据） */
        } else if (seq > ack_next) {
            hold_put(seq, pl, plen);   /* 缺口后面：先寄存 */
        }
        seg_tx(TCP_ACK, 0, 0);         /* 乱序/重复也回 ACK 催缺口 */
    }
    if (flags & TCP_FIN) {             /* 对方说再见 */
        /* v1.35：FIN 排在所有数据后面才算数——缺口没补上就当没听见，
         * 等重发把数据补齐，对方会再把 FIN 发一遍（旧版提前收摊丢数据）。
         * 没轮到也回个 ACK 催一遍，别让对方干等 */
        if (seq + plen == ack_next) {
            ack_next = seq + plen + 1;
            remote_fin = 1;
        }
        seg_tx(TCP_ACK, 0, 0);
    }
}

/* v1.39：IPv4 对手包装——把 4 字节地址包成 ::ffff:a.b.c.d 再进公共路径 */
void tcp_recv_seg(int card, const u8 *ip4, const u8 *seg, u32 seglen) {
    (void)card;
    u8 src16[16];
    for (int i = 0; i < 10; i++) src16[i] = 0;
    src16[10] = src16[11] = 0xff;
    src16[12] = ip4[12]; src16[13] = ip4[13];
    src16[14] = ip4[14]; src16[15] = ip4[15];
    tcp_recv_common(src16, seg, seglen);
}

/* v1.39：IPv6 对手包装——IPv6 头固定 40 字节，源地址在第 8 字节起 */
void tcp_recv_seg6(int card, const u8 *ip6, const u8 *seg, u32 seglen) {
    (void)card;
    tcp_recv_common(ip6 + 8, seg, seglen);
}

/* ---- 拨号：三次握手 ----
 * ip：对方地址（大端），port：对方端口。0 成功 */
int tcp_connect(u32 ip, u16 port) {
    if (ts != TS_CLOSED) return -1;          /* 上一条还没挂 */
    if (!net_card_found) return -2;
    if (!net_my_ip()) return -3;             /* 还没领 IP */
    if (net_gw_mac(rmac)) return -4;         /* 网关 MAC 拿不到 */

    server_mode = 0;                         /* v1.35：这次是当客户端 */
    v6mode = 0;                              /* v1.39：IPv4 老路 */
    for (int i = 0; i < 10; i++) rip6[i] = 0;
    rip6[10] = rip6[11] = 0xff;              /* ::ffff: 映射写法 */
    rip6[12] = ip >> 24; rip6[13] = ip >> 16;
    rip6[14] = ip >> 8;  rip6[15] = ip;

    rip = ip; rport = port;
    lport = 0x4000 | (sys_ticks & 0x0FFF);   /* 本地端口随手挑一个 */
    seq_next = 0x1000 + (sys_ticks << 2);    /* 初始序号随手变 */
    ack_next = 0;
    rcv_len = 0; remote_fin = 0; got_ack = 0; hold_reset();

    ts = TS_SYN_SENT;
    for (int retry = 0; retry < 3; retry++) {
        got_syn = 0;
        seg_tx(TCP_SYN, 0, 0);               /* 第一下：你好？ */
        u32 deadline = sys_ticks + 300;      /* 等 3 秒 */
        while ((int)(deadline - sys_ticks) > 0) {
            net_poll();
            if (ts == TS_ESTABLISHED) return 0;
        }
    }
    ts = TS_CLOSED;
    return -5;                               /* 喊了三声没人应 */
}

/* ---- v1.39：IPv6 拨号——同款三次握手，走 IPv6 头 ----
 * ip6：对方 16 字节地址，port：对方端口。
 * 0 成功；-1 忙；-2 没网卡；-3 没领到源地址；-4 邻居没应答；-5 没人应 */
int tcp_connect6(const u8 *ip6, u16 port) {
    if (ts != TS_CLOSED) return -1;
    if (!net_card_found) return -2;

    /* 链路本地地址（fe80::/10）用 my_ll 当源；其他先 SLAAC 领全球地址 */
    if (ip6[0] == 0xfe && (ip6[1] & 0xC0) == 0x80) {
        net_my_ll(laddr6);
    } else {
        if (net_v6_slaac()) return -3;       /* 路由器还没发 RA */
        net_my_v6(laddr6);
    }
    if (net_ndp_resolve(ip6, rmac, 300)) return -4;   /* 邻居 MAC 拿不到 */

    server_mode = 0;
    v6mode = 1;
    for (int i = 0; i < 16; i++) rip6[i] = ip6[i];
    rport = port;
    lport = 0x4000 | (sys_ticks & 0x0FFF);
    seq_next = 0x1000 + (sys_ticks << 2);
    ack_next = 0;
    rcv_len = 0; remote_fin = 0; got_ack = 0; hold_reset();

    ts = TS_SYN_SENT;
    for (int retry = 0; retry < 3; retry++) {
        got_syn = 0;
        seg_tx(TCP_SYN, 0, 0);
        u32 deadline = sys_ticks + 300;
        while ((int)(deadline - sys_ticks) > 0) {
            net_poll();
            if (ts == TS_ESTABLISHED) return 0;
        }
    }
    ts = TS_CLOSED;
    return -5;
}

/* ---- 发数据：等回执，超时重发，最多 3 次 ---- */
int tcp_send(const u8 *data, u32 len) {
    if (ts != TS_ESTABLISHED) return -1;
    u32 off = 0;
    while (off < len) {
        u32 chunk = len - off;
        if (chunk > 1400) chunk = 1400;
        int ok = 0;
        u32 s0 = seq_next;
        for (int retry = 0; retry < 3 && !ok; retry++) {
            got_ack = 0;
            seg_tx(TCP_ACK | TCP_PSH, data + off, chunk);
            u32 deadline = sys_ticks + 300;
            while ((int)(deadline - sys_ticks) > 0) {
                net_poll();
                if (got_ack && (int)(ack_arrived - s0) > 0) { ok = 1; break; }
            }
        }
        if (!ok) return -2;                  /* 喊了三声没回执 */
        seq_next += chunk;                   /* 这段算发出去了 */
        off += chunk;
    }
    return 0;
}

/* ---- 收数据：取走攒着的字节 ----
 * 返回 >0 字节数；0 = 对方说完了（FIN 且缓冲空）；-1 = 超时 */
int tcp_recv(u8 *out, u32 max, u32 timeout) {
    u32 deadline = sys_ticks + timeout;
    for (;;) {
        net_poll();
        hold_drain();                    /* 应用取走数据后，寄存的段可能轮到了 */
        if (rcv_len) {
            u32 n = rcv_len < max ? rcv_len : max;
            for (u32 i = 0; i < n; i++) out[i] = rcv[i];
            for (u32 i = n; i < rcv_len; i++) rcv[i - n] = rcv[i];
            rcv_len -= n;
            return (int)n;
        }
        if (remote_fin) return 0;            /* 对方说完了 */
        if ((int)(deadline - sys_ticks) <= 0) return -1;
    }
}

/* ---- 挂电话：发 FIN，等回执（等不到也挂） ----
 * v1.35：服务器模式下挂完回到 LISTEN，接着等下一位客人 */
void tcp_close(void) {
    if (ts == TS_ESTABLISHED) {
        u32 s0 = seq_next;
        for (int retry = 0; retry < 2; retry++) {
            got_ack = 0;
            seg_tx(TCP_FIN | TCP_ACK, 0, 0);
            u32 deadline = sys_ticks + 200;
            while ((int)(deadline - sys_ticks) > 0) {
                net_poll();
                if (got_ack && (int)(ack_arrived - s0) > 0) goto done;
            }
        }
    }
done:
    seq_next += 1;           /* FIN 也占一个序号 */
    rcv_len = 0;
    remote_fin = 0;
    ts = server_mode ? TS_LISTEN : TS_CLOSED;
}

/* ---- v1.35：开门营业（服务器模式）----
 * port：守哪个端口。之后 tcp_accept 接客，close 完自动回来接着等 */
int tcp_listen(u16 port) {
    if (!net_card_found) return -1;
    /* v1.39：不再要求先有 IPv4 地址——纯 v6 环境也能开门 */
    lport = port;
    rport = 0;
    rcv_len = 0; remote_fin = 0; hold_reset();
    server_mode = 1;
    ts = TS_LISTEN;
    return 0;
}

/* ---- v1.35：等客人上门（三次握手的被动方）----
 * timeout：最多等多少个 tick。0 成功，-1 超时 */
int tcp_accept(u32 timeout) {
    /* v1.68 修复：poll 先报「客人在门口」时栈已因收到 SYN 进入
     * ESTABLISHED，旧代码只认 LISTEN 就回 -2，accept 永远接不到
     * 这位客人。客人已在店里就直接接。 */
    if (ts == TS_ESTABLISHED) return 0;
    if (ts != TS_LISTEN) return -2;
    u32 deadline = sys_ticks + timeout;
    for (;;) {
        net_poll();
        if (ts == TS_ESTABLISHED) return 0;   /* 客人进来了 */
        if ((int)(deadline - sys_ticks) <= 0) return -1;
    }
}

/* ---- v1.35：打烊（彻底退出服务器模式）---- */
void tcp_stop(void) {
    if (ts == TS_ESTABLISHED) tcp_close();
    server_mode = 0;
    ts = TS_CLOSED;
    rcv_len = 0;
    remote_fin = 0;
}

/* ---- v1.67：epoll 用——收缓冲有数据，或对方已说再见 ----
 * epoll_wait 每轮泵完 net_poll 就挨个问 fd「有货吗」，socket
 * 靠这个函数答话。rcv_len/remote_fin 是本文件的静态变量，
 * 所以函数只能写在这。 */
int tcp_ready(void) {
    return rcv_len > 0 || remote_fin;
}

/* ---- v1.77：select/poll 写就绪——连接建立且对方没说再见就可写。
 * 此前写就绪复用 tcp_ready（纯读语义），连接刚建立时收缓冲空，
 * select 等可写的程序（links）永远等不到就绪，请求发不出去。 */
int tcp_writable(void) {
    return ts == TS_ESTABLISHED && !remote_fin;
}

/* ---- v1.68：服务器模式三件套 ----
 * accept_pending：监听中的 fd 现在能不能 accept（客人握手完了
 * 在门口等着）。poll/epoll 对监听 fd 的 POLLIN 就是问这个。
 * peer_ip/peer_port：getpeername 用——把对方的地址抄给程序。 */
int tcp_accept_pending(void) {
    return server_mode && ts == TS_ESTABLISHED;
}
u32 tcp_peer_ip(void)   { return rip; }
u16 tcp_peer_port(void) { return rport; }
