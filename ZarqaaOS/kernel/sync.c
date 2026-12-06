/*
 * Zarqaa OS - kevent / ksem / kmutex (priority inheritance) and kparallel_for.
 * See include/kernel/sync.h for the contract and kernel/scheduler.c for the
 * lock order and the blocking state machine.
 */
/* Runs inside interrupt handlers on a task's stack: the compiler must not touch
 * xmm registers here (the interrupted task's SSE state is still live until the
 * switch code saves it). */
#pragma clang attribute push(__attribute__((target("no-sse"))), apply_to = function)

#include "kernel/sync.h"
#include "kernel/sched_internal.h"
#include "kernel/cpu_local.h"
#include "kernel/heap.h"
#include "zarqaa/string.h"

/* Test knob (sched_selftest): disable inheritance to demonstrate the inversion. */
volatile int g_kmutex_pi = 1;

/* ---- wait queue ------------------------------------------------------------- */
static void kwq_push(struct kwq *q, struct kwaiter *w) {
    w->next = NULL;
    if (q->tail) q->tail->next = w; else q->head = w;
    q->tail = w;
}

static void kwq_unlink(struct kwq *q, struct kwaiter *w) {
    struct kwaiter *prev = NULL;
    for (struct kwaiter *c = q->head; c; prev = c, c = c->next) {
        if (c != w) continue;
        if (prev) prev->next = c->next; else q->head = c->next;
        if (q->tail == c) q->tail = prev;
        c->next = NULL;
        return;
    }
}

static struct kwaiter *kwq_pop(struct kwq *q) {
    struct kwaiter *w = q->head;
    if (w) {
        q->head = w->next;
        if (!q->head) q->tail = NULL;
        w->next = NULL;
    }
    return w;
}

/* Complete a waiter: hand it the condition, then wake it. The waiter cannot
 * leave its wait loop before it re-takes the object lock we still hold, so
 * `w` stays valid for the whole call. */
static void kwaiter_complete(struct kwaiter *w) {
    struct task *t = w->task;
    __atomic_store_n(&w->done, 1, __ATOMIC_SEQ_CST);
    sched_wake(t);
}

static void mutex_recompute_top(kmutex_t *m) {
    uint8_t top = 0;
    for (struct kwaiter *w = m->q.head; w; w = w->next)
        if (w->qos > top) top = w->qos;
    m->top_qos = top;
}

/* Wait until `w->done`. Called with `lock` held (interrupt flags in `fl`),
 * `w` already queued on `q`. Always returns with the lock released.
 * Returns true if signalled, false on timeout. A task killed while waiting
 * unlinks itself and exits here. `m` is non-NULL for mutex waits. */
static bool wait_core(spinlock_t *lock, uint64_t fl, struct kwq *q, struct kwaiter *w,
                      bool timed, uint32_t timeout_ms, kmutex_t *m) {
    struct task *t = w->task;
    uint64_t deadline = 0;
    sched_nokill_inc();                 /* interrupts are off: no kill can interleave */
    if (timed) {
        deadline = kernel_uptime_ms() + timeout_ms + 1;
        sched_sleep_arm(t, deadline);
    }
    for (;;) {
        if (w->done) break;
        if (sched_kill_pending(t) || (timed && kernel_uptime_ms() >= deadline)) {
            kwq_unlink(q, w);
            if (m) { mutex_recompute_top(m); sched_task_sync(t)->blocked_on = NULL; }
            break;
        }
        sched_block_prepare();
        /* Re-check after announcing the intent: a waker that ran in between
         * saw RUNNING and did nothing. */
        if (w->done || sched_kill_pending(t) || (timed && kernel_uptime_ms() >= deadline)) {
            sched_block_cancel();
            continue;
        }
        spin_unlock_irqrestore(lock, fl);
        sched_block_now();
        fl = spin_lock_irqsave(lock);
    }
    bool ok = w->done != 0;
    spin_unlock_irqrestore(lock, fl);
    if (timed) sched_sleep_cancel(t);
    sched_nokill_dec();
    if (!ok && sched_kill_pending(t)) task_exit();
    return ok;
}

/* ---- kevent ------------------------------------------------------------------ */
void kevent_init(kevent_t *ev, bool manual_reset) {
    ev->lock.lock = 0;
    ev->signaled = 0;
    ev->manual_reset = manual_reset;
    ev->q.head = ev->q.tail = NULL;
}

static bool kevent_wait_impl(kevent_t *ev, bool timed, uint32_t ms) {
    uint64_t fl = spin_lock_irqsave(&ev->lock);
    if (ev->signaled) {
        if (!ev->manual_reset) ev->signaled = 0;
        spin_unlock_irqrestore(&ev->lock, fl);
        return true;
    }
    struct task *t = sched_current();
    struct kwaiter w = { t, NULL, 0, (uint8_t)sched_task_eff_qos(t) };
    kwq_push(&ev->q, &w);
    return wait_core(&ev->lock, fl, &ev->q, &w, timed, ms, NULL);
}

void kevent_wait(kevent_t *ev) { kevent_wait_impl(ev, false, 0); }
bool kevent_wait_ms(kevent_t *ev, uint32_t ms) { return kevent_wait_impl(ev, true, ms); }

void kevent_signal(kevent_t *ev) {
    uint64_t fl = spin_lock_irqsave(&ev->lock);
    if (ev->manual_reset) {
        ev->signaled = 1;
        struct kwaiter *w;
        while ((w = kwq_pop(&ev->q)) != NULL) kwaiter_complete(w);
    } else {
        struct kwaiter *w = kwq_pop(&ev->q);
        if (w) kwaiter_complete(w);   /* the signal is consumed by the waiter */
        else ev->signaled = 1;
    }
    spin_unlock_irqrestore(&ev->lock, fl);
}

void kevent_reset(kevent_t *ev) {
    uint64_t fl = spin_lock_irqsave(&ev->lock);
    ev->signaled = 0;
    spin_unlock_irqrestore(&ev->lock, fl);
}

/* ---- ksem --------------------------------------------------------------------- */
void ksem_init(ksem_t *s, int initial) {
    s->lock.lock = 0;
    s->count = initial;
    s->q.head = s->q.tail = NULL;
}

static bool ksem_wait_impl(ksem_t *s, bool timed, uint32_t ms) {
    uint64_t fl = spin_lock_irqsave(&s->lock);
    if (s->count > 0) {
        s->count--;
        spin_unlock_irqrestore(&s->lock, fl);
        return true;
    }
    struct task *t = sched_current();
    struct kwaiter w = { t, NULL, 0, (uint8_t)sched_task_eff_qos(t) };
    kwq_push(&s->q, &w);
    return wait_core(&s->lock, fl, &s->q, &w, timed, ms, NULL);
}

void ksem_wait(ksem_t *s) { ksem_wait_impl(s, false, 0); }
bool ksem_wait_ms(ksem_t *s, uint32_t ms) { return ksem_wait_impl(s, true, ms); }

bool ksem_trywait(ksem_t *s) {
    uint64_t fl = spin_lock_irqsave(&s->lock);
    bool ok = s->count > 0;
    if (ok) s->count--;
    spin_unlock_irqrestore(&s->lock, fl);
    return ok;
}

void ksem_post(ksem_t *s) {
    uint64_t fl = spin_lock_irqsave(&s->lock);
    struct kwaiter *w = kwq_pop(&s->q);
    if (w) kwaiter_complete(w);       /* token goes straight to the waiter */
    else s->count++;
    spin_unlock_irqrestore(&s->lock, fl);
}

/* ---- kmutex with priority inheritance ----------------------------------------- */
void kmutex_init(kmutex_t *m) {
    m->lock.lock = 0;
    m->owner = NULL;
    m->q.head = m->q.tail = NULL;
    m->top_qos = 0;
    m->held_next = NULL;
}

static void held_push(struct task *t, kmutex_t *m) {
    struct task_sync *ts = sched_task_sync(t);
    m->held_next = ts->held;
    ts->held = m;
}

static void held_remove(struct task *t, kmutex_t *m) {
    struct task_sync *ts = sched_task_sync(t);
    for (kmutex_t **pp = &ts->held; *pp; pp = &(*pp)->held_next) {
        if (*pp == m) { *pp = m->held_next; break; }
    }
    m->held_next = NULL;
}

enum qos_class ksync_held_top(struct task *t) {
    uint8_t top = 0;
    for (kmutex_t *h = sched_task_sync(t)->held; h; h = h->held_next)
        if (h->top_qos > top) top = h->top_qos;
    return (enum qos_class)top;
}

/* Raise `owner` (and, if it is itself blocked on a mutex, that mutex's owner,
 * and so on) to at least `q`. The caller holds `origin`'s lock, which also
 * prevents the owner from releasing it underneath us. */
static void pi_boost(struct task *owner, enum qos_class q, kmutex_t *origin) {
    if (!g_kmutex_pi) return;
    for (int depth = 0; owner && depth < 8; depth++) {
        if (sched_task_eff_qos(owner) >= q) return;
        sched_set_eff_qos(owner, q);
        kmutex_t *m = sched_task_sync(owner)->blocked_on;
        if (!m || m == origin) return;
        uint64_t fl = spin_lock_irqsave(&m->lock);
        if (m->top_qos < q) m->top_qos = (uint8_t)q;
        owner = m->owner;
        spin_unlock_irqrestore(&m->lock, fl);
    }
}

void kmutex_lock(kmutex_t *m) {
    struct task *t = sched_current();
    uint64_t fl = spin_lock_irqsave(&m->lock);
    if (!m->owner) {
        m->owner = t;
        held_push(t, m);
        spin_unlock_irqrestore(&m->lock, fl);
        return;
    }
    if (m->owner == t) {
        spin_unlock_irqrestore(&m->lock, fl);
        panic("kmutex_lock: recursive lock");
    }
    enum qos_class q = sched_task_eff_qos(t);
    struct kwaiter w = { t, NULL, 0, (uint8_t)q };
    kwq_push(&m->q, &w);
    if (m->top_qos < q) m->top_qos = (uint8_t)q;
    sched_task_sync(t)->blocked_on = m;
    pi_boost(m->owner, q, m);
    wait_core(&m->lock, fl, &m->q, &w, false, 0, m);   /* ownership arrives by hand-off */
}

bool kmutex_trylock(kmutex_t *m) {
    struct task *t = sched_current();
    uint64_t fl = spin_lock_irqsave(&m->lock);
    bool ok = !m->owner;
    if (ok) { m->owner = t; held_push(t, m); }
    spin_unlock_irqrestore(&m->lock, fl);
    return ok;
}

/* Release `m` on behalf of `t`; hands it to the highest-QoS waiter. */
static void mutex_release(kmutex_t *m, struct task *t) {
    uint64_t fl = spin_lock_irqsave(&m->lock);
    held_remove(t, m);
    struct kwaiter *best = NULL;
    for (struct kwaiter *w = m->q.head; w; w = w->next)
        if (!best || w->qos > best->qos) best = w;     /* FIFO among equals */
    if (best) {
        kwq_unlink(&m->q, best);
        struct task *nt = best->task;
        m->owner = nt;
        held_push(nt, m);
        sched_task_sync(nt)->blocked_on = NULL;
        mutex_recompute_top(m);
        if (m->top_qos) pi_boost(nt, (enum qos_class)m->top_qos, m);
        kwaiter_complete(best);
    } else {
        m->owner = NULL;
        m->top_qos = 0;
    }
    spin_unlock_irqrestore(&m->lock, fl);
}

void kmutex_unlock(kmutex_t *m) {
    struct task *t = sched_current();
    if (m->owner != t) {
        kprintf("[SYNC] kmutex_unlock by non-owner (task %d)\n", task_current_id());
        return;
    }
    enum qos_class before = sched_task_eff_qos(t);
    mutex_release(m, t);
    /* Boost ends with the lock: fall back to the base class or the next held mutex. */
    enum qos_class eff = ksync_held_top(t);
    if ((int)sched_task_base_qos(t) > (int)eff) eff = sched_task_base_qos(t);
    if (eff != before) {
        sched_set_eff_qos(t, eff);
        if (eff < before) sched_resched_self();   /* let the task we were boosted over run now */
    }
}

/* Called by the reaper for a dead task: do not leave its mutexes locked. */
void ksync_task_died(struct task *t) {
    for (;;) {
        kmutex_t *m = sched_task_sync(t)->held;
        if (!m) break;
        mutex_release(m, t);
    }
}

/* ---- kparallel_for -------------------------------------------------------------- */
struct kjob {
    kparallel_fn fn;
    void *ctx;
    size_t n, grain;
    volatile size_t next;
    volatile int refs;
};

struct kpar_worker {
    kevent_t ev;
    int tid;
};

static spinlock_t kpar_lock = SPINLOCK_INIT;      /* guards cur_job/refs and init */
static struct kjob *volatile kpar_job;
static struct kpar_worker kpar_workers[MAX_CPUS];
static volatile int kpar_ready;
static volatile int kpar_creating;
static int kpar_ncpu;

static void kjob_run(struct kjob *j) {
    for (;;) {
        size_t b = __sync_fetch_and_add(&j->next, j->grain);
        if (b >= j->n) break;
        size_t e = b + j->grain;
        if (e > j->n) e = j->n;
        j->fn(b, e, j->ctx);
    }
}

static void kpar_worker_main(void *arg) {
    struct kpar_worker *w = arg;
    for (;;) {
        kevent_wait(&w->ev);
        uint64_t fl = spin_lock_irqsave(&kpar_lock);
        struct kjob *j = kpar_job;
        if (j) j->refs++;
        spin_unlock_irqrestore(&kpar_lock, fl);
        if (!j) continue;                          /* late wakeup: job already done */
        kjob_run(j);
        fl = spin_lock_irqsave(&kpar_lock);
        j->refs--;
        spin_unlock_irqrestore(&kpar_lock, fl);
    }
}

static void kpar_ensure_workers(void) {
    if (kpar_ready) return;
    if (__sync_lock_test_and_set(&kpar_creating, 1)) {
        while (!kpar_ready) task_sleep_ms(1);      /* another task is creating them */
        return;
    }
    int n = get_cpu_count();
    for (int i = 0; i < n && i < MAX_CPUS; i++) {
        struct cpu_local *c = get_cpu(i);
        if (!c || !c->sched_ready) { kpar_workers[i].tid = 0; continue; }
        kevent_init(&kpar_workers[i].ev, false);
        char name[32];
        name[0] = 'k'; name[1] = 'p'; name[2] = 'a'; name[3] = 'r'; name[4] = '/';
        name[5] = (char)('0' + (i / 10) % 10); name[6] = (char)('0' + i % 10); name[7] = 0;
        struct task_attr a = { name, QOS_INTERACTIVE, i, TASK_FLAG_PROTECTED };
        kpar_workers[i].tid = task_create_ex(kpar_worker_main, &kpar_workers[i], &a);
    }
    kpar_ncpu = n;
    __sync_synchronize();
    kpar_ready = 1;
}

void kparallel_for(size_t n, size_t grain, kparallel_fn fn, void *ctx) {
    if (!fn || n == 0) return;
    int ncpu = scheduler_online_cpus();
    if (grain == 0) {
        grain = n / (size_t)(ncpu * 4);
        if (grain == 0) grain = 1;
    }
    if (ncpu <= 1 || n <= grain || sched_in_irq()) { fn(0, n, ctx); return; }

    kpar_ensure_workers();
    struct kjob job = { fn, ctx, n, grain, 0, 0 };

    uint64_t fl = spin_lock_irqsave(&kpar_lock);
    if (kpar_job) {                                /* another parallel job runs: stay sequential */
        spin_unlock_irqrestore(&kpar_lock, fl);
        fn(0, n, ctx);
        return;
    }
    kpar_job = &job;
    spin_unlock_irqrestore(&kpar_lock, fl);

    int me = scheduler_current_cpu();
    size_t chunks = (n + grain - 1) / grain;
    size_t helpers = 0;
    for (int i = 0; i < kpar_ncpu && helpers + 1 < chunks; i++) {
        if (i == me || !kpar_workers[i].tid) continue;
        kevent_signal(&kpar_workers[i].ev);
        helpers++;
    }

    kjob_run(&job);                                /* the caller participates */

    /* All chunks are claimed; wait for the ones other CPUs are still running. */
    fl = spin_lock_irqsave(&kpar_lock);
    kpar_job = NULL;                               /* late workers find nothing */
    spin_unlock_irqrestore(&kpar_lock, fl);
    for (unsigned spins = 0;; spins++) {
        fl = spin_lock_irqsave(&kpar_lock);
        int r = job.refs;
        spin_unlock_irqrestore(&kpar_lock, fl);
        if (!r) break;
        if ((spins & 0x3ff) == 0x3ff) sched_resched_self();
        else __asm__ volatile("pause");
    }
}

#pragma clang attribute pop
