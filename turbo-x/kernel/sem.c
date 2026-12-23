/* XHG Turbo X V1.12 — counting semaphores.
 *
 * A semaphore holds a token count. SEM_WAIT consumes a token immediately when
 * one is available; otherwise the caller blocks on the semaphore's channel
 * (reusing the V1.10/V1.11 block/wake machinery) until SEM_POST wakes it or
 * the timeout expires. SEM_POST hands a token to the oldest waiting process
 * (FIFO) when one exists; otherwise it stores a token for a later WAIT.
 *
 * Channels 100..107 are reserved for semaphores so they never collide with the
 * user-facing channel numbers used by WAIT/WAKE.
 */
#include "xhg.h"

#define XHG_SEM_MAX    8
#define SEM_CHAN_BASE  100
/* V1.13: cap stored tokens so a runaway POST loop cannot overflow the count. */
#define SEM_MAX_TOKENS 1024

struct xhg_sem {
    u32 count;
    u8  initialized;
};

static struct xhg_sem sem_tab[XHG_SEM_MAX];

/* SEM_INIT(id, initial): set the token count. V1.17: re-initializing with a
 * positive token count also wakes waiters already blocked on this channel
 * (the destroy->reinit race: a waiter that re-blocked after EDESTROY is
 * unblocked by the fresh tokens). Each woken waiter consumes one token; the
 * leftover count stays for later waiters. Re-init to 0 wakes nobody. */
i32 sem_init(u32 id, u32 initial)
{
    if (id >= XHG_SEM_MAX)
        return XHG_EINVAL;
    sem_tab[id].count = initial;
    sem_tab[id].initialized = 1;
    if (initial > 0) {
        i32 woken = uproc_wake(SEM_CHAN_BASE + id, initial);
        if (woken > 0) {
            if ((u32)woken >= sem_tab[id].count)
                sem_tab[id].count = 0;
            else
                sem_tab[id].count -= (u32)woken;
        }
    }
    return XHG_OK;
}

/* SEM_POST(id): wake the oldest waiter on the semaphore channel; if none is
 * waiting, store one token. Returns the number of waiters woken (0 when a
 * token was stored), or a negative error code. */
i32 sem_post(u32 id)
{
    if (id >= XHG_SEM_MAX)
        return XHG_EINVAL;
    if (!sem_tab[id].initialized) {
        sem_tab[id].initialized = 1;
        sem_tab[id].count = 0;
    }
    i32 woken = uproc_wake(SEM_CHAN_BASE + id, 1);
    if (woken > 0)
        return woken;
    /* V1.13: bound stored tokens; a full semaphore rejects further POSTs. */
    if (sem_tab[id].count >= SEM_MAX_TOKENS)
        return XHG_ERANGE;
    sem_tab[id].count++;
    return XHG_OK;
}

/* SEM_COUNT(id): return the current token count (0 for an uninitialized sem). */
i32 sem_count(u32 id)
{
    if (id >= XHG_SEM_MAX)
        return XHG_EINVAL;
    if (!sem_tab[id].initialized)
        return 0;
    return (i32)sem_tab[id].count;
}

/* SEM_DESTROY(id): wake every waiter blocked on this semaphore with
 * XHG_EDESTROY, then reset the slot so a later SEM_INIT starts fresh.
 * Returns XHG_OK. Destroying an uninitialized sem is a no-op reset. */
i32 sem_destroy(u32 id)
{
    if (id >= XHG_SEM_MAX)
        return XHG_EINVAL;
    /* Wake all waiters on the semaphore channel with the destroy code. */
    uproc_wake_code(SEM_CHAN_BASE + id, 0, XHG_EDESTROY);
    sem_tab[id].count = 0;
    sem_tab[id].initialized = 0;
    return XHG_OK;
}

/* SEM_WAIT(id, timeout): consume a token if available (returns 0, no block);
 * otherwise block on the semaphore channel and return the next frame pointer
 * for the scheduler to switch to. Timeout ticks (0 = infinite); expiry resumes
 * the waiter with rax = XHG_ETIMEDOUT, allowing a retry. */
u64 sem_wait(struct xhg_frame *frame, u32 id, u64 timeout)
{
    if (id >= XHG_SEM_MAX)
        return (u64)XHG_EINVAL;
    if (!sem_tab[id].initialized) {
        sem_tab[id].initialized = 1;
        sem_tab[id].count = 0;
    }
    if (sem_tab[id].count > 0) {
        sem_tab[id].count--;
        return 0;
    }
    return uproc_wait(frame, SEM_CHAN_BASE + id, timeout);
}
