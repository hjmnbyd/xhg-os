/* ============================================================
 * MiniOS v0.6 — 迷你信箱（任务间消息传递）
 * 两个信箱：0 = shell→心跳，1 = 心跳→shell。
 * 环形队列，4 个槽位，每条消息最长 31 字符。
 * ============================================================ */
#include "kernel.h"

#define MBOX_SLOTS 4

struct mbox {
    char buf[MBOX_SLOTS][MSG_LEN];
    int head, tail, count;
};

static struct mbox boxes[2];

int mbox_send(int box, const char *text) {
    struct mbox *m = &boxes[box];
    if (m->count >= MBOX_SLOTS) return -1;          /* 信箱满 */
    int i;
    for (i = 0; i < MSG_LEN - 1 && text[i]; i++)
        m->buf[m->head][i] = text[i];
    m->buf[m->head][i] = 0;
    m->head = (m->head + 1) % MBOX_SLOTS;
    m->count++;
    return 0;
}

int mbox_recv(int box, char *out) {
    struct mbox *m = &boxes[box];
    if (m->count == 0) return -1;                   /* 信箱空 */
    int i;
    for (i = 0; i < MSG_LEN - 1; i++) {
        out[i] = m->buf[m->tail][i];
        if (!out[i]) break;
    }
    out[i] = 0;
    m->tail = (m->tail + 1) % MBOX_SLOTS;
    m->count--;
    return 0;
}
