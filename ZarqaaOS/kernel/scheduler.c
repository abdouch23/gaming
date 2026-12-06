/*
 * Zarqaa OS - SMP QoS scheduler
 * Creator: Abdelhak Chabbi
 *
 * Design (see docs/SCHEDULER_DESIGN.md for the reasoning):
 *  - Five strictly ordered QoS classes (interactive > foreground > default >
 *    background > idle). Inside a class, tasks are picked EEVDF-style: among
 *    the *eligible* tasks (virtual runtime not above the class average) the
 *    one with the earliest virtual deadline wins; deadline = vruntime + slice
 *    and slices shrink with class, which bounds wake-to-run latency.
 *  - Per-CPU run queues, each with its own lock. The pick is O(n) over a queue
 *    capped at RQ_CAPACITY entries (single pass, 5 class accumulators), i.e. a
 *    small constant; there is no global lock on the switch path.
 *  - Blocking primitives take tasks off the run queues (state machine below);
 *    wakeups work from any CPU or IRQ and send a reschedule IPI (vector 48)
 *    when the target is idle or runs a lower class.
 *  - Application CPUs are tickless: the LAPIC timer is armed per slice and left
 *    disarmed while idle (hlt). The BSP keeps the 1 kHz PIT because it is the
 *    system timebase.
 *
 * LOCK ORDER (outermost first; never acquire against this order):
 *   1. tasks_lock      task table: create / kill / reap / attribute changes
 *   2. object locks    kevent / ksem / kmutex spinlocks (ascending along a
 *                      mutex wait chain; never two unrelated objects at once)
 *   3. sleep_lock      global sorted sleep list
 *   4. cpu->rq_lock    per-CPU run queue (never two rq locks at once; the
 *                      steal path locks the victim alone, then our own)
 *   5. heap_lock / pmm_lock / apic IPI (leaf locks)
 * scheduler_switch_task() takes only its own rq_lock (and a victim's when
 * stealing, one at a time); it never takes tasks_lock or an object lock.
 * All locks are taken with interrupts disabled.
 *
 * Task state machine (blocking):
 *   RUNNING --(waiter sets)--> BLOCKING --(switch away)--> LEAVE_BLOCK
 *   LEAVE_BLOCK --(post-switch hook)--> BLOCKED
 *   wake: BLOCKING->RUNNING (never left the CPU) | LEAVE_BLOCK->WOKEN (hook
 *   re-queues it) | BLOCKED->READY (waker queues it)
 * A waiter always sets BLOCKING while holding the object lock and re-checks
 * its wake condition afterwards, so a wakeup cannot be lost.
 */

/* Runs inside interrupt handlers on a task's stack: the compiler must not touch
 * xmm registers here (the interrupted task's SSE state is still live until the
 * switch code saves it). */
#pragma clang attribute push(__attribute__((target("no-sse"))), apply_to = function)

#include "kernel/scheduler.h"
#include "kernel/heap.h"
#include "kernel/vmm.h"
#include "kernel/pmm.h"
#include "zarqaa/string.h"
#include "kernel/spinlock.h"
#include "kernel/cpu_local.h"
#include "kernel/sync.h"
#include "kernel/sched_internal.h"
#include "filesystem/vfs.h"
extern uint64_t hhdm_offset;

/* External numbering (task manager) is 0..5; internal blocking states extend it. */
enum task_state {
    TASK_DEAD,
    TASK_READY,
    TASK_RUNNING,
    TASK_BLOCKED,
    TASK_ZOMBIE,
    TASK_LEAVING,     /* preempted; stack still in use until the post-switch hook */
    TASK_BLOCKING,    /* on a CPU, about to sleep */
    TASK_LEAVE_BLOCK, /* switched away to sleep, hook pending */
    TASK_WOKEN,       /* woken while LEAVE_BLOCK */
    TASK_EXITING,     /* task_exit / kill: will not run again */
    TASK_LEAVE_EXIT
};

#define MAX_FDS 32

struct task {
    char name[32];
    uint64_t rsp;
    uint64_t stack_base;
    volatile int state;
    int task_id;
    uint64_t ticks;
    uint64_t cr3;

    struct file_descriptor *fds[MAX_FDS];
    uint64_t heap_end;
    uint64_t reap_after;
    bool exiting;
    bool reap_seen;
    bool uses_fs;
    uint64_t fs_base;
    uint8_t fpu[512] __attribute__((aligned(16)));   /* FXSAVE area: SSE state is per task */

    /* scheduling */
    uint8_t base_qos, eff_qos;
    int affinity;                 /* CPU index or -1 */
    int cpu;                      /* queue it is (or was last) on */
    uint32_t gen;                 /* slot generation (memory-owner tags) */
    uint32_t flags;
    uint64_t vruntime, deadline, slice_used, runtime, last_run;
    uint64_t ready_since;         /* TSC when it last became runnable-but-not-running (starvation aging) */
    uint64_t boost_until;         /* starvation boost: keep the CPU until this TSC */
    uint64_t wake_tsc;            /* when it was made runnable by a wakeup (0 = none pending) */
    uint64_t wake_lat;            /* cycles from that wakeup to actually running */
    volatile int kill_req;
    volatile int nokill;          /* >0 inside a wait primitive: only it may exit the task */
    volatile int irq_depth;       /* nesting of interrupt handlers running on this task's behalf */
    struct task_sync sync;
    uint64_t sleep_deadline;
    struct task *sleep_next;
    bool in_sleep;

    /* watchdog */
    uint64_t hb_last_ms;
    uint32_t hb_timeout_ms;
    bool wd_alarmed;

    /* memory accounting */
    volatile long mem_used;
    long mem_peak;
    volatile long pages;
};

static struct task tasks[MAX_TASKS];
static spinlock_t tasks_lock = SPINLOCK_INIT;
static spinlock_t sleep_lock = SPINLOCK_INIT;
static struct task *sleep_head;
static int bsp_index;

static kevent_t reap_ev;
static volatile int zombies_pending;

/* Per-task FS base (MSR 0xC0000100), used by the optional rump kernel. */
static volatile int fs_users;

static inline uint64_t rdmsr_fs_base(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000100u));
    return ((uint64_t)hi << 32) | lo;
}

static inline void wrmsr_fs_base(uint64_t v) {
    __asm__ volatile("wrmsr" :: "c"(0xC0000100u), "a"((uint32_t)v), "d"((uint32_t)(v >> 32)));
}

void task_use_fs_base(void) {
    struct task *t = current_task();
    if (!t || t->uses_fs) return;
    t->fs_base = rdmsr_fs_base();
    t->uses_fs = true;
    __sync_fetch_and_add(&fs_users, 1);
}

static int next_task_id = 1;
static volatile bool scheduler_enabled = false;
static uint64_t total_ticks = 0;
static bool create_parked = false;   /* idle tasks never enter a run queue */

static bool task_running_elsewhere(struct task *t);

/* ---- time ---------------------------------------------------------------- */
extern volatile uint64_t g_sched_cyc_per_ms;
extern volatile uint64_t g_uptime_base_ms, g_uptime_base_tsc;
extern uint64_t pit_get_ticks(void);
extern uint32_t pit_get_frequency(void);
extern void lapic_timer_arm_us(uint32_t us);
extern void lapic_timer_disarm(void);
extern void apic_send_ipi_safe(uint32_t apic_id, uint8_t vector);

static inline uint64_t tsc_now(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

static inline uint64_t cyc_per_ms(void) {
    uint64_t c = g_sched_cyc_per_ms;
    return c ? c : 2000000ull;
}

/* Before TSC calibration the PIT tick count is the clock; afterwards the TSC is
 * (it does not lose time when the emulator drops PIT interrupts). */
uint64_t kernel_uptime_ms(void) {
    uint64_t c = g_sched_cyc_per_ms;
    if (c) return g_uptime_base_ms + (tsc_now() - g_uptime_base_tsc) / c;
    uint32_t f = pit_get_frequency();
    return f ? (pit_get_ticks() * 1000ull) / f : 0;
}

/* Slice per class in microseconds: short for interactive (low latency, earlier
 * virtual deadlines), long for background (few switches, high throughput). */
static const uint32_t slice_us[QOS_CLASS_COUNT] = { 16000, 16000, 8000, 4000, 2000 };

static inline uint64_t slice_cyc(int q) {
    return (uint64_t)slice_us[q] * cyc_per_ms() / 1000u;
}

/* ---- helpers --------------------------------------------------------------- */
static inline bool cas_state(struct task *t, int from, int to) {
    return __sync_bool_compare_and_swap(&t->state, from, to);
}

static bool cpu_ok(struct cpu_local *c) {
    return c && c->sched_ready && c->current_task;
}

static inline bool cpu_is_idle(struct cpu_local *c) {
    return c->current_task == c->idle_task;
}

static int ext_state(int s) {
    switch (s) {
    case TASK_BLOCKING: case TASK_LEAVE_BLOCK: return TASK_BLOCKED;
    case TASK_WOKEN: return TASK_READY;
    case TASK_EXITING: case TASK_LEAVE_EXIT: return TASK_ZOMBIE;
    default: return s;
    }
}

static void rq_remove(struct cpu_local *c, int slot) {
    for (int j = 0; j < c->rq_count; j++) {
        if (c->rq[j] == slot) {
            for (int k = j; k < c->rq_count - 1; k++) c->rq[k] = c->rq[k + 1];
            c->rq_count--;
            return;
        }
    }
}

static inline bool task_alive_state(int s) {
    return s != TASK_DEAD && s != TASK_ZOMBIE;
}

/* Smallest vruntime of queued class-q tasks (excluding `skip`); ~0 if none. rq_lock held. */
static uint64_t class_min(struct cpu_local *c, int q, struct task *skip) {
    uint64_t mn = ~0ull;
    for (int i = 0; i < c->rq_count; i++) {
        struct task *t = &tasks[c->rq[i]];
        if (t == skip || t->eff_qos != q || !task_alive_state(t->state)) continue;
        if (t->vruntime < mn) mn = t->vruntime;
    }
    return mn;
}

/* A (re)queued task may not carry unbounded credit or debt: clamp its virtual
 * runtime to +/- a few slices around the class minimum. rq_lock held. */
static void rq_lag_clip(struct cpu_local *c, struct task *t) {
    uint64_t sl = slice_cyc(t->eff_qos);
    uint64_t mn = class_min(c, t->eff_qos, t);
    if (mn != ~0ull) {
        uint64_t lo = mn > sl ? mn - sl : 0;
        uint64_t hi = mn + 4 * sl;
        if (t->vruntime < lo) t->vruntime = lo;
        if (t->vruntime > hi) t->vruntime = hi;
    }
    t->slice_used = 0;
    t->deadline = t->vruntime + sl;
}

/* Called with rq_lock held after a task was added to c. */
static bool need_kick(struct cpu_local *c, int qos) {
    if (c->going_idle || cpu_is_idle(c)) return true;
    struct task *cur = c->current_task;
    return cur && qos > (int)cur->eff_qos;
}

static void kick_cpu(struct cpu_local *c) {
    if (__sync_lock_test_and_set(&c->kick_pending, 1)) return;
    apic_send_ipi_safe(c->cpu_id, 48);
}

static int select_cpu(struct task *t) {
    int n = get_cpu_count();
    if (t->affinity >= 0) {
        struct cpu_local *c = get_cpu(t->affinity);
        if (cpu_ok(c)) return t->affinity;
    }
    int prev = t->cpu, best = -1, bestload = 1 << 30;
    for (int i = 0; i < n; i++) {
        struct cpu_local *c = get_cpu(i);
        if (!cpu_ok(c)) continue;
        int load = c->rq_count;
        if (load < bestload) { best = i; bestload = load; }
    }
    if (best < 0) return bsp_index;
    /* Cache affinity: stay on the previous CPU unless another is strictly less loaded. */
    if (prev >= 0) {
        struct cpu_local *p = get_cpu(prev);
        if (cpu_ok(p) && p->rq_count <= bestload) return prev;
    }
    return best;
}

/* Make `t` (state already READY, in no queue) runnable somewhere. */
static void sched_enqueue(struct task *t) {
    int ci = select_cpu(t);
    struct cpu_local *c = get_cpu(ci);
    uint64_t f = spin_lock_irqsave(&c->rq_lock);
    rq_lag_clip(c, t);
    t->ready_since = tsc_now();
    if (c->rq_count < RQ_CAPACITY) c->rq[c->rq_count++] = (int)(t - tasks);
    t->cpu = ci;
    bool kick = need_kick(c, t->eff_qos);
    spin_unlock_irqrestore(&c->rq_lock, f);
    if (kick) kick_cpu(c);
}

/* A queued/running task changed class: re-base its virtual time in that class. */
static void reclass(struct task *t, int q) {
    if (t->eff_qos == q) return;
    struct cpu_local *c = t->cpu >= 0 ? get_cpu(t->cpu) : NULL;
    if (!c) { t->eff_qos = (uint8_t)q; return; }
    uint64_t f = spin_lock_irqsave(&c->rq_lock);
    uint64_t mn = class_min(c, q, t);
    t->eff_qos = (uint8_t)q;
    if (mn != ~0ull) t->vruntime = mn;
    t->slice_used = 0;
    t->deadline = t->vruntime + slice_cyc(q);
    bool kick = t->state == TASK_READY && need_kick(c, q);
    spin_unlock_irqrestore(&c->rq_lock, f);
    if (kick) kick_cpu(c);
}

/* ---- accessors for sync.c / watchdog / mempressure ------------------------ */
struct task *sched_current(void) { return current_task(); }
struct task_sync *sched_task_sync(struct task *t) { return &t->sync; }
enum qos_class sched_task_eff_qos(struct task *t) { return (enum qos_class)t->eff_qos; }
enum qos_class sched_task_base_qos(struct task *t) { return (enum qos_class)t->base_qos; }
void sched_set_eff_qos(struct task *t, enum qos_class q) { reclass(t, (int)q); }
bool sched_kill_pending(struct task *t) { return t->kill_req != 0; }
void sched_nokill_inc(void) { struct task *t = current_task(); if (t) t->nokill++; }
void sched_nokill_dec(void) { struct task *t = current_task(); if (t && t->nokill > 0) t->nokill--; }

void sched_block_prepare(void) {
    struct task *t = current_task();
    __atomic_store_n(&t->state, TASK_BLOCKING, __ATOMIC_SEQ_CST);
}

void sched_block_cancel(void) {
    struct task *t = current_task();
    cas_state(t, TASK_BLOCKING, TASK_RUNNING);
}

void sched_block_now(void) {
    __asm__ volatile("int $48" ::: "memory");
}

void sched_resched_self(void) {
    if (scheduler_enabled) __asm__ volatile("int $48" ::: "memory");
}

/* Wake a task that may be blocking, from any CPU or interrupt context. A
 * wakeup for a task that is not blocked is a no-op (waiters re-check their
 * condition, so spurious wakeups are harmless). */
void sched_wake(struct task *t) {
    for (;;) {
        int s = t->state;
        switch (s) {
        case TASK_BLOCKING:
            if (cas_state(t, TASK_BLOCKING, TASK_RUNNING)) return;
            break;
        case TASK_LEAVE_BLOCK:
            t->wake_tsc = tsc_now();
            if (cas_state(t, TASK_LEAVE_BLOCK, TASK_WOKEN)) return;
            break;
        case TASK_BLOCKED:
            t->wake_tsc = tsc_now();
            if (cas_state(t, TASK_BLOCKED, TASK_READY)) { sched_enqueue(t); return; }
            break;
        default:
            return;
        }
    }
}

/* ---- sleeping ------------------------------------------------------------- */
void sched_sleep_arm(struct task *t, uint64_t deadline_ms) {
    uint64_t f = spin_lock_irqsave(&sleep_lock);
    t->sleep_deadline = deadline_ms;
    struct task **pp = &sleep_head;
    while (*pp && (*pp)->sleep_deadline <= deadline_ms) pp = &(*pp)->sleep_next;
    t->sleep_next = *pp;
    *pp = t;
    t->in_sleep = true;
    spin_unlock_irqrestore(&sleep_lock, f);
}

void sched_sleep_cancel(struct task *t) {
    uint64_t f = spin_lock_irqsave(&sleep_lock);
    if (t->in_sleep) {
        for (struct task **pp = &sleep_head; *pp; pp = &(*pp)->sleep_next) {
            if (*pp == t) { *pp = t->sleep_next; break; }
        }
        t->in_sleep = false;
    }
    spin_unlock_irqrestore(&sleep_lock, f);
}

void task_sleep_ms(uint32_t ms) {
    struct task *t = current_task();
    if (!scheduler_enabled || !t) {
        uint64_t end = kernel_uptime_ms() + ms;
        while (kernel_uptime_ms() < end) __asm__ volatile("sti; hlt");
        return;
    }
    if (ms == 0) { sched_resched_self(); return; }
    uint64_t deadline = kernel_uptime_ms() + ms;
    t->nokill++;
    sched_sleep_arm(t, deadline);
    for (;;) {
        if (t->kill_req || kernel_uptime_ms() >= deadline) break;
        sched_block_prepare();
        if (t->kill_req || kernel_uptime_ms() >= deadline) { sched_block_cancel(); break; }
        sched_block_now();
    }
    sched_sleep_cancel(t);
    t->nokill--;
    if (t->kill_req) task_exit();
}

/* 1 kHz BSP tick: expire sleepers, nudge the reaper and the memory service. */
void sched_timer_tick(void) {
    if (!scheduler_enabled) return;
    struct task *h = sleep_head;
    if (h) {
        uint64_t now = kernel_uptime_ms();
        if (h->sleep_deadline <= now) {
            spin_lock(&sleep_lock);
            while (sleep_head && sleep_head->sleep_deadline <= now) {
                struct task *t = sleep_head;
                sleep_head = t->sleep_next;
                t->in_sleep = false;
                sched_wake(t);
            }
            spin_unlock(&sleep_lock);
        }
    }
    if (zombies_pending && (pit_get_ticks() & 15) == 0) kevent_signal(&reap_ev);
    mempressure_tick();
#ifdef ZARQAA_SCHED_SELFTEST
    extern void sched_selftest_irq_hook(void);
    sched_selftest_irq_hook();
#endif
}

/* ---- interrupt-context tracking (used by idt.c) ---------------------------- */
extern volatile int g_cpu_local_ready;
struct task *sched_irq_enter(void) {
    if (!scheduler_enabled || !g_cpu_local_ready) return NULL;
    struct task *t = current_task();
    if (t) t->irq_depth++;
    return t;
}
void sched_irq_exit(struct task *t) {
    if (t && t->irq_depth > 0) t->irq_depth--;
}
bool sched_in_irq(void) {
    if (!scheduler_enabled || !g_cpu_local_ready) return true;
    struct task *t = current_task();
    return !t || t->irq_depth > 0;
}

/* ---- memory accounting hooks ---------------------------------------------- */
uint32_t sched_mem_owner_tag(void) {
    if (!scheduler_enabled || !g_cpu_local_ready) return 0;
    struct task *t = current_task();
    if (!t) return 0;
    return (t->gen << 8) | (uint32_t)((t - tasks) + 1);
}

void sched_mem_charge(uint32_t tag, long delta) {
    int slot = (int)(tag & 0xff) - 1;
    if (slot < 0 || slot >= MAX_TASKS) return;
    struct task *t = &tasks[slot];
    if (t->gen != (tag >> 8)) return;      /* owner died / slot reused */
    long v = __sync_add_and_fetch(&t->mem_used, delta);
    if (v < 0) __sync_fetch_and_sub(&t->mem_used, v);  /* clamp */
    if (v > t->mem_peak) t->mem_peak = v;
}

void sched_acct_pages(long delta) {
    if (!scheduler_enabled || !g_cpu_local_ready) return;
    struct task *t = current_task();
    if (t) __sync_fetch_and_add(&t->pages, delta);
}

static struct task *find_task(int id) {
    for (int i = 0; i < MAX_TASKS; i++)
        if (tasks[i].state != TASK_DEAD && tasks[i].task_id == id) return &tasks[i];
    return NULL;
}

size_t task_mem_used(int id) {
    struct task *t = find_task(id);
    return t && t->mem_used > 0 ? (size_t)t->mem_used : 0;
}
size_t task_mem_peak(int id) {
    struct task *t = find_task(id);
    return t && t->mem_peak > 0 ? (size_t)t->mem_peak : 0;
}
long task_pmm_pages(int id) {
    struct task *t = find_task(id);
    return t ? t->pages : 0;
}

/* ---- reaper --------------------------------------------------------------- */
void task_reaper(void) {
    for (int i = 0; i < MAX_TASKS; ++i) {
        uint64_t stack_base = 0, cr3 = 0, kernel_cr3 = 0;
        struct file_descriptor *fds[MAX_FDS];
        bool reap = false;
        uint32_t sweep_tag = 0;
        struct task *dying = NULL;

        uint64_t sf = spin_lock_irqsave(&tasks_lock);
        if (tasks[i].state == TASK_ZOMBIE && !task_running_elsewhere(&tasks[i])) {
            if (!tasks[i].reap_seen) {
                tasks[i].reap_seen = true;
                spin_unlock_irqrestore(&tasks_lock, sf);
                continue;
            }
            reap = true;
            dying = &tasks[i];
            stack_base = tasks[i].stack_base;
            cr3 = tasks[i].cr3;
            kernel_cr3 = tasks[0].cr3;
            if (tasks[i].flags & TASK_FLAG_SWEEP_HEAP)
                sweep_tag = (tasks[i].gen << 8) | (uint32_t)(i + 1);

            int cpu_count = get_cpu_count();
            for (int c = 0; c < cpu_count; ++c) {
                struct cpu_local *owner = get_cpu(c);
                if (!owner) continue;
                uint64_t rf = spin_lock_irqsave(&owner->rq_lock);
                rq_remove(owner, i);
                spin_unlock_irqrestore(&owner->rq_lock, rf);
            }
            for (int fd = 0; fd < MAX_FDS; ++fd) {
                fds[fd] = tasks[i].fds[fd];
                tasks[i].fds[fd] = NULL;
            }
        }
        spin_unlock_irqrestore(&tasks_lock, sf);
        if (!reap) continue;

        /* Hand over any mutex the dead task still holds, then recycle the slot. */
        ksync_task_died(dying);
        if (sweep_tag) sched_mem_sweep(sweep_tag);
        sf = spin_lock_irqsave(&tasks_lock);
        sched_sleep_cancel(dying);
        tasks[i].stack_base = 0;
        tasks[i].cr3 = 0;
        tasks[i].gen++;
        tasks[i].state = TASK_DEAD;
        tasks[i].task_id = 0;
        spin_unlock_irqrestore(&tasks_lock, sf);

        if (stack_base) kfree((void *)stack_base);
        if (cr3 && cr3 != kernel_cr3) vmm_destroy_pml4(cr3);
        for (int fd = 0; fd < MAX_FDS; ++fd) {
            if (fds[fd]) kfree(fds[fd]);
        }
    }
    int z = 0;
    for (int i = 0; i < MAX_TASKS; i++) if (tasks[i].state == TASK_ZOMBIE) z++;
    zombies_pending = z;
}

static void idle_task(void *arg) {
    (void)arg;
    while (1) {
        task_reaper();
        __asm__ volatile("sti; hlt");
    }
}

static void reaper_task(void *arg) {
    (void)arg;
    for (;;) {
        kevent_wait_ms(&reap_ev, 100);
        task_reaper();
        if (zombies_pending) task_sleep_ms(10);
    }
}

/* ---- creation --------------------------------------------------------------- */
static void task_slot_init(int slot, const char *name, uint64_t rsp, uint64_t stack,
                           uint64_t cr3, enum qos_class qos, int affinity, uint32_t flags) {
    struct task *t = &tasks[slot];
    strncpy(t->name, name, 31);
    t->name[31] = '\0';
    t->rsp = rsp;
    t->stack_base = stack;
    t->task_id = next_task_id++;
    t->ticks = 0;
    t->heap_end = 0;
    t->reap_after = 0;
    t->exiting = false;
    t->reap_seen = false;
    t->uses_fs = false;
    t->cr3 = cr3;
    t->base_qos = t->eff_qos = (uint8_t)qos;
    t->affinity = affinity;
    t->cpu = -1;
    t->flags = flags;
    t->vruntime = 0;
    t->deadline = 0;
    t->slice_used = 0;
    t->runtime = 0;
    t->last_run = 0;
    t->ready_since = 0;
    t->boost_until = 0;
    t->wake_tsc = 0;
    t->wake_lat = 0;
    t->kill_req = 0;
    t->nokill = 0;
    t->irq_depth = 0;
    t->sync.held = NULL;
    t->sync.blocked_on = NULL;
    t->in_sleep = false;
    t->hb_last_ms = 0;
    t->hb_timeout_ms = 0;
    t->wd_alarmed = false;
    t->mem_used = 0;
    t->mem_peak = 0;
    t->pages = 0;
    for (int j = 0; j < MAX_FDS; j++) t->fds[j] = NULL;
    memset(t->fpu, 0, sizeof(t->fpu));
    *(uint16_t *)&t->fpu[0] = 0x037F;        /* FCW default */
    *(uint32_t *)&t->fpu[24] = 0x1F80;       /* MXCSR default: all exceptions masked */
    __sync_synchronize();
    t->state = TASK_READY;
}

static int create_task_core(void (*entry)(void *), void *arg, const char *name,
                            enum qos_class qos, int affinity, uint32_t flags) {
    if (!entry || !name || (int)qos < 0 || qos >= QOS_CLASS_COUNT) return -1;

    uint8_t *stack = kmalloc_unaccounted(TASK_STACK_SIZE);
    if (!stack) return -1;

    uint64_t *rsp = (uint64_t *)(stack + TASK_STACK_SIZE);
    /* Initial frame matches struct interrupt_frame (see isr.asm). */
    *(--rsp) = 0x10;                                       /* SS */
    *(--rsp) = (uint64_t)(stack + TASK_STACK_SIZE - 8);    /* RSP (ABI: %16 == 8 at entry) */
    *(--rsp) = 0x202;                                      /* RFLAGS, IF=1 */
    *(--rsp) = 0x08;                                       /* CS */
    *(--rsp) = (uint64_t)entry;                            /* RIP */
    *(--rsp) = 0;                                          /* ERR */
    *(--rsp) = 0;                                          /* INT */
    *(--rsp) = 0;                                          /* rax */
    *(--rsp) = 0;                                          /* rbx */
    *(--rsp) = 0;                                          /* rcx */
    *(--rsp) = 0;                                          /* rdx */
    *(--rsp) = 0;                                          /* rsi */
    *(--rsp) = (uint64_t)arg;                              /* rdi */
    for (int i = 0; i < 9; i++) *(--rsp) = 0;              /* rbp, r8-r15 */

    uint64_t sf = spin_lock_irqsave(&tasks_lock);
    int slot = -1;
    for (int i = 1; i < MAX_TASKS; i++) {   /* slot 0 is kernel_main */
        if (tasks[i].state == TASK_DEAD) { slot = i; break; }
    }
    if (slot == -1) {
        spin_unlock_irqrestore(&tasks_lock, sf);
        kfree(stack);
        return -1;
    }
    task_slot_init(slot, name, (uint64_t)rsp, (uint64_t)stack, tasks[0].cr3, qos, affinity, flags);
    int ret_id = tasks[slot].task_id;
    spin_unlock_irqrestore(&tasks_lock, sf);

    if (scheduler_enabled && !create_parked) sched_enqueue(&tasks[slot]);
    return ret_id;
}

int task_create(void (*entry)(void *), void *arg, const char *name) {
    return create_task_core(entry, arg, name, QOS_DEFAULT, TASK_AFFINITY_ANY, 0);
}

int task_create_ex(void (*entry)(void *), void *arg, const struct task_attr *attr) {
    if (!attr) return -1;
    return create_task_core(entry, arg, attr->name, attr->qos, attr->affinity, attr->flags);
}

void scheduler_init(void) {
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].task_id == 0) tasks[i].state = TASK_DEAD;
    }

    struct cpu_local *cpu = cpu_current();
    if (!cpu) panic("scheduler_init called before cpu_local_init");
    bsp_index = (int)cpu->index;
    kevent_init(&reap_ev, false);

    tasks[0].state = TASK_RUNNING;
    strncpy(tasks[0].name, "kernel_main", 31);
    tasks[0].task_id = next_task_id++;
    tasks[0].ticks = 0;
    tasks[0].base_qos = tasks[0].eff_qos = QOS_DEFAULT;
    tasks[0].affinity = bsp_index;       /* legacy IRQs and the desktop loop live on the BSP */
    tasks[0].cpu = bsp_index;
    tasks[0].flags = TASK_FLAG_PROTECTED;
    tasks[0].deadline = slice_cyc(QOS_DEFAULT);
    uint64_t current_cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(current_cr3));
    tasks[0].cr3 = current_cr3;
    for (int i = 1; i < MAX_TASKS; i++)
        if (tasks[i].state != TASK_DEAD && tasks[i].cr3 == 0) tasks[i].cr3 = current_cr3;

    cpu->current_task = &tasks[0];
    cpu->rq[cpu->rq_count++] = 0;

    create_parked = true;
    int idle_id = create_task_core(idle_task, NULL, "idle", QOS_IDLE, bsp_index, TASK_FLAG_PROTECTED);
    create_parked = false;
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].task_id == idle_id) {
            tasks[i].cpu = bsp_index;
            tasks[i].state = TASK_RUNNING;
            cpu->idle_task = &tasks[i];
            break;
        }
    }

    scheduler_enabled = true;
    cpu->sched_ready = 1;
    sched_start_services();
}

void scheduler_ap_setup(void) {
    struct cpu_local *cpu = cpu_current();
    if (!cpu) return;

    create_parked = true;
    int idle_id = create_task_core(idle_task, NULL, "idle_ap", QOS_IDLE, (int)cpu->index, TASK_FLAG_PROTECTED);
    create_parked = false;
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].task_id == idle_id) {
            tasks[i].cpu = (int)cpu->index;
            tasks[i].state = TASK_RUNNING;
            /* tasks[0].cr3 is still unset this early: use the kernel page table we run on. */
            uint64_t kcr3;
            __asm__ volatile("mov %%cr3, %0" : "=r"(kcr3));
            tasks[i].cr3 = kcr3;
            cpu->idle_task = &tasks[i];
            cpu->current_task = cpu->idle_task;
            break;
        }
    }
}

void sched_start_services(void) {
    struct task_attr a = { "reaper", QOS_BACKGROUND, TASK_AFFINITY_ANY, TASK_FLAG_PROTECTED };
    task_create_ex(reaper_task, NULL, &a);
    watchdog_service_init();
    mempressure_service_init();
#ifdef ZARQAA_SCHED_SELFTEST
    extern void sched_selftest_start(void);
    sched_selftest_start();
#endif
}

/* ---- attributes ------------------------------------------------------------- */
static enum qos_class prio_to_qos(enum task_priority p) {
    switch (p) {
    case PRIO_IDLE: return QOS_IDLE;
    case PRIO_LOW: return QOS_BACKGROUND;
    case PRIO_NORMAL: return QOS_DEFAULT;
    case PRIO_HIGH: return QOS_FOREGROUND;
    default: return QOS_INTERACTIVE;
    }
}

void task_set_priority(int task_id, enum task_priority prio) {
    task_set_qos(task_id, prio_to_qos(prio));
}

static void apply_base_qos(struct task *t, enum qos_class q) {
    t->base_qos = (uint8_t)q;
    enum qos_class eff = ksync_held_top(t);   /* priority inheritance floor */
    if ((int)q > (int)eff) eff = q;
    reclass(t, (int)eff);
}

bool task_set_qos(int task_id, enum qos_class qos) {
    if ((int)qos < 0 || qos >= QOS_CLASS_COUNT) return false;
    uint64_t sf = spin_lock_irqsave(&tasks_lock);
    struct task *t = find_task(task_id);
    if (t && task_alive_state(t->state)) apply_base_qos(t, qos);
    else t = NULL;
    spin_unlock_irqrestore(&tasks_lock, sf);
    return t != NULL;
}

enum qos_class task_get_qos(int task_id) {
    struct task *t = find_task(task_id);
    return t ? (enum qos_class)t->base_qos : QOS_DEFAULT;
}

void scheduler_set_current_qos(enum qos_class qos) {
    struct task *t = current_task();
    if (!t || (int)qos < 0 || qos >= QOS_CLASS_COUNT) return;
    bool lowered = qos < (enum qos_class)t->eff_qos;
    apply_base_qos(t, qos);
    if (lowered) sched_resched_self();
}

bool task_set_affinity(int task_id, int cpu_index) {
    uint64_t sf = spin_lock_irqsave(&tasks_lock);
    struct task *t = find_task(task_id);
    bool ok = t && task_id > 1 && (cpu_index < 0 || cpu_index < get_cpu_count());
    if (ok) t->affinity = cpu_index;
    spin_unlock_irqrestore(&tasks_lock, sf);
    return ok;
}

bool task_set_flags(int task_id, uint32_t flags) {
    uint64_t sf = spin_lock_irqsave(&tasks_lock);
    struct task *t = find_task(task_id);
    if (t) t->flags = flags;
    spin_unlock_irqrestore(&tasks_lock, sf);
    return t != NULL;
}

/* Wake-to-run latency of the calling task's most recent wakeup, in microseconds. */
uint32_t task_wake_latency_us(void) {
    struct task *t = current_task();
    return t ? (uint32_t)(t->wake_lat * 1000u / cyc_per_ms()) : 0;
}

int task_current_id(void) {
    struct task *t = current_task();
    return t ? t->task_id : 0;
}

int scheduler_current_cpu(void) {
    struct cpu_local *c = cpu_current();
    return c ? (int)c->index : 0;
}

int scheduler_online_cpus(void) {
    int n = 0, cnt = get_cpu_count();
    for (int i = 0; i < cnt; i++) {
        struct cpu_local *c = get_cpu(i);
        if (c && c->sched_ready) n++;
    }
    return n ? n : 1;
}

/* ---- watchdog fields (policy lives in watchdog.c) ---------------------------- */
void task_watchdog_enable(uint32_t timeout_ms) {
    struct task *t = current_task();
    if (!t) return;
    t->hb_last_ms = kernel_uptime_ms();
    t->wd_alarmed = false;
    __sync_synchronize();
    t->hb_timeout_ms = timeout_ms;
}
void task_watchdog_disable(void) {
    struct task *t = current_task();
    if (t) t->hb_timeout_ms = 0;
}
void task_heartbeat(void) {
    struct task *t = current_task();
    if (!t) return;
    t->hb_last_ms = kernel_uptime_ms();
    t->wd_alarmed = false;
}

bool sched_watchdog_mark(int slot) {
    if (slot < 0 || slot >= MAX_TASKS) return false;
    struct task *t = &tasks[slot];
    if (t->wd_alarmed) return false;
    t->wd_alarmed = true;
    return true;
}

bool scheduler_get_task_stat(int slot, struct task_stat *out) {
    if (slot < 0 || slot >= MAX_TASKS || !out) return false;
    struct task *t = &tasks[slot];
    if (t->state == TASK_DEAD) return false;
    out->id = t->task_id;
    strncpy(out->name, t->name, 31);
    out->name[31] = 0;
    out->state = ext_state(t->state);
    out->base_qos = (enum qos_class)t->base_qos;
    out->eff_qos = (enum qos_class)t->eff_qos;
    out->cpu = t->cpu;
    out->runtime_ms = t->runtime / cyc_per_ms();
    out->mem_used = t->mem_used > 0 ? (size_t)t->mem_used : 0;
    out->flags = t->flags;
    out->hb_last_ms = t->hb_last_ms;
    out->hb_timeout_ms = t->hb_timeout_ms;
    return true;
}

/* Used by the OOM policy: pick a victim and kill it; returns its id or 0. */
int sched_oom_pick_and_kill(void) {
    int best = -1;
    uint64_t sf = spin_lock_irqsave(&tasks_lock);
    for (int i = 1; i < MAX_TASKS; i++) {
        struct task *t = &tasks[i];
        if (!task_alive_state(t->state) || t->kill_req) continue;
        if (!(t->flags & TASK_FLAG_KILLABLE) || (t->flags & TASK_FLAG_PROTECTED)) continue;
        if (t->base_qos >= QOS_INTERACTIVE) continue;
        if (best < 0 || t->base_qos < tasks[best].base_qos ||
            (t->base_qos == tasks[best].base_qos && t->mem_used > tasks[best].mem_used))
            best = i;
    }
    int id = 0;
    if (best >= 0) {
        tasks[best].kill_req = 1;
        id = tasks[best].task_id;
    }
    spin_unlock_irqrestore(&tasks_lock, sf);
    if (best >= 0) {
        kprintf("[OOM] killing task %d '%s' (qos %d, %lu KiB heap)\n", id, tasks[best].name,
                tasks[best].base_qos, (unsigned long)(tasks[best].mem_used > 0 ? tasks[best].mem_used / 1024 : 0));
        sched_wake(&tasks[best]);
    }
    return id;
}
int task_create_user(void (*entry)(void *), void *arg, const char *name) {
    /* A kernel function pointer and kernel heap stack are not a user process.
       Use process_exec() so code and stack are mapped in a dedicated address space. */
    (void)entry;
    (void)arg;
    (void)name;
    kprintf("[SCHED] task_create_user disabled: load a user ELF with process_exec()\n");
    return -1;
}

int process_create(void (*entry)(void *), const char *name) {
    /* This legacy API cannot safely load code: it receives no image or page map.
       Refuse instead of entering an unmapped address in ring 3. */
    (void)entry;
    (void)name;
    kprintf("[SCHED] process_create disabled: use process_exec() with a validated ELF\n");
    return -1;
}

int process_exec(const char *path, const char *name) {
    if (!path || !*path) return -1;
    if (!name) name = path;

    // Resolve full path if relative
    char full_path[VFS_MAX_PATH];
    strncpy(full_path, path, VFS_MAX_PATH - 1);
    full_path[VFS_MAX_PATH - 1] = '\0';

    struct vfs_node *node = vfs_open(full_path);
    if (!node && path[0] != '/') {
        snprintf(full_path, sizeof(full_path), "/hd0/%s", path);
        node = vfs_open(full_path);
        if (!node) {
            snprintf(full_path, sizeof(full_path), "/%s", path);
            node = vfs_open(full_path);
        }
    }

    if (!node) {
        kprintf("[EXEC] Could not find executable: %s\n", path);
        return -1;
    }

    // 1. Create page table PML4 for user process
    extern uint64_t vmm_create_pml4(void);
    extern void vmm_destroy_pml4(uint64_t cr3);
    uint64_t cr3 = vmm_create_pml4();
    if (!cr3) {
        kprintf("[EXEC] vmm_create_pml4 failed for %s\n", full_path);
        return -1;
    }

    // 2. Map User Stack at 0x700000000000 (16KB: 4 pages below user_stack_top)
    extern uint64_t hhdm_offset;
    extern uint64_t pmm_alloc(void);
    
    uint64_t user_stack_top = 0x700000000000ULL;
    uint64_t user_stack_flags = PTE_PRESENT | PTE_WRITABLE | PTE_USER | PTE_OWNED;
    if (cpu_nx_enabled()) user_stack_flags |= PTE_NX;
    for (int i = 0; i < 4; i++) {
        uint64_t phys = pmm_alloc();
        if (phys) {
            uint64_t stack_page_virt = user_stack_top - ((i + 1) * 4096);
            memset((void *)(phys + hhdm_offset), 0, 4096);
            if (!vmm_map_page((uint64_t *)(cr3 + hhdm_offset), stack_page_virt, phys,
                              user_stack_flags)) {
                pmm_free(phys);
                vmm_destroy_pml4(cr3);
                return -1;
            }
        } else {
            kprintf("[EXEC] pmm_alloc failed for user stack of %s\n", full_path);
            vmm_destroy_pml4(cr3);
            return -1;
        }
    }

    // 3. Load ELF into user PML4
    uint64_t entry_point = 0;
    extern int elf_load(const char *path, uint64_t *out_entry_point, uint64_t cr3);
    if (elf_load(full_path, &entry_point, cr3) != 0) {
        kprintf("[EXEC] elf_load failed for %s\n", full_path);
        vmm_destroy_pml4(cr3);
        return -1;
    }

    // 4. Allocate Kernel Stack
    uint8_t *kernel_stack = kmalloc(TASK_STACK_SIZE);
    if (!kernel_stack) {
        kprintf("[EXEC] kmalloc failed for kernel stack of %s\n", full_path);
        vmm_destroy_pml4(cr3);
        return -1;
    }

    // 5. Setup interrupt frame for Ring 3 transition on Kernel Stack
    uint64_t *rsp = (uint64_t *)(kernel_stack + TASK_STACK_SIZE);
    
    *(--rsp) = 0x1B; // SS (User Data, RPL=3)
    *(--rsp) = user_stack_top - 8; // RSP (User Stack pointer, 8-byte aligned)
    *(--rsp) = 0x202; // RFLAGS (Interrupts enabled)
    *(--rsp) = 0x23; // CS (User Code, RPL=3)
    *(--rsp) = entry_point; // RIP
    *(--rsp) = 0; // ERR_CODE
    *(--rsp) = 0; // INT_NO
    
    // Push GP Registers (15 of them: rax, rbx, rcx, rdx, rsi, rdi, rbp, r8-r15)
    for (int i = 0; i < 15; i++) {
        *(--rsp) = 0;
    }

    // 6. Assign a task slot under tasks_lock
    uint64_t sf = spin_lock_irqsave(&tasks_lock);
    int slot = -1;
    for (int i = 1; i < MAX_TASKS; i++) {
        if (tasks[i].state == TASK_DEAD) {
            slot = i;
            break;
        }
    }

    if (slot == -1) {
        kprintf("[EXEC] No free task slots for %s\n", full_path);
        spin_unlock_irqrestore(&tasks_lock, sf);
        kfree(kernel_stack);
        vmm_destroy_pml4(cr3);
        return -1;
    }

    task_slot_init(slot, name, (uint64_t)rsp, (uint64_t)kernel_stack, cr3,
                   QOS_DEFAULT, TASK_AFFINITY_ANY, TASK_FLAG_KILLABLE);
    int ret_id = tasks[slot].task_id;
    spin_unlock_irqrestore(&tasks_lock, sf);

    sched_enqueue(&tasks[slot]);

    kprintf("[EXEC] Process '%s' started with PID %d (CR3=%p, Entry=%p)\n", tasks[slot].name, ret_id, (void*)cr3, (void*)entry_point);
    return ret_id;
}

/* ---- yield / exit / kill ---------------------------------------------------- */
void task_yield(void) {
    if (!scheduler_enabled) return;
    /* Legacy semantics: wait for the next timer interrupt (callers poll). */
    __asm__ volatile ("sti; hlt");
}

void task_exit(void) {
    struct task *t = current_task();
    if (t) {
        t->exiting = true;
        __atomic_store_n(&t->state, TASK_EXITING, __ATOMIC_SEQ_CST);
    }
    for (;;) {
        __asm__ volatile ("int $48" ::: "memory");
        __asm__ volatile ("sti; hlt" ::: "memory");
    }
}

bool task_kill(int task_id) {
    if (task_id <= 1) return false;
    uint64_t sf = spin_lock_irqsave(&tasks_lock);
    struct task *t = find_task(task_id);
    bool ok = t && task_alive_state(t->state) && !(t->flags & TASK_FLAG_PROTECTED) &&
              t->state != TASK_EXITING && t->state != TASK_LEAVE_EXIT;
    if (ok) t->kill_req = 1;
    spin_unlock_irqrestore(&tasks_lock, sf);
    /* A blocked task wakes and unwinds out of its wait; a runnable one is
     * buried by the scheduler the next time it would be picked or preempted. */
    if (ok) sched_wake(t);
    return ok;
}

static bool task_running_elsewhere(struct task *t) {
    int n = get_cpu_count();
    for (int c = 0; c < n; c++) {
        struct cpu_local *o = get_cpu(c);
        if (o && (o->current_task == t || o->prev_task == t)) return true;
    }
    return false;
}

/* ---- scheduling core -------------------------------------------------------- */

#define STARVE_MS 250

/* Pick the next task from `c`'s queue: highest non-empty class; inside it the
 * earliest virtual deadline among eligible tasks (vruntime not above the class
 * mean). `curr_ok` is the current task if it is still runnable. rq_lock held. */
static struct task *rq_pick(struct cpu_local *c, struct task *curr_ok, uint64_t now) {
    /* A starvation-boosted task keeps the CPU for its whole slice. */
    if (curr_ok && curr_ok->boost_until > now) return curr_ok;
    uint64_t starve_cyc = STARVE_MS * cyc_per_ms();
    struct task *starved = NULL;
    uint64_t minv[QOS_CLASS_COUNT];
    int cnt[QOS_CLASS_COUNT];
    for (int q = 0; q < QOS_CLASS_COUNT; q++) { minv[q] = ~0ull; cnt[q] = 0; }

    for (int i = 0; i < c->rq_count; ) {
        struct task *t = &tasks[c->rq[i]];
        int s = t->state;
        if (s == TASK_READY && t->kill_req && !t->nokill) {
            t->state = TASK_ZOMBIE;               /* killed before it ran again */
            zombies_pending = 1;
            for (int k = i; k < c->rq_count - 1; k++) c->rq[k] = c->rq[k + 1];
            c->rq_count--;
            continue;
        }
        if (t == curr_ok || s == TASK_READY) {
            int q = t->eff_qos;
            cnt[q]++;
            if (t->vruntime < minv[q]) minv[q] = t->vruntime;
            if (s == TASK_READY && now - t->ready_since > starve_cyc &&
                (!starved || t->ready_since < starved->ready_since))
                starved = t;
        }
        i++;
    }
    int top = -1;
    for (int q = QOS_CLASS_COUNT - 1; q >= 0; q--) if (cnt[q]) { top = q; break; }
    if (top < 0) return NULL;

    /* Aging: strict classes must not starve a lower class forever (a busy
     * desktop loop would otherwise lock background work out of its CPU).
     * A task that waited STARVE_MS gets one full slice, then goes back. */
    if (starved && (int)starved->eff_qos < top) {
        starved->boost_until = now + slice_cyc(starved->eff_qos);
        starved->ready_since = now;
        return starved;
    }

    uint64_t sum = 0;
    for (int i = 0; i < c->rq_count; i++) {
        struct task *t = &tasks[c->rq[i]];
        if (t->eff_qos != top || !(t == curr_ok || t->state == TASK_READY)) continue;
        sum += t->vruntime - minv[top];
    }
    uint64_t avg = sum / (uint64_t)cnt[top];

    struct task *best = NULL;
    for (int i = 0; i < c->rq_count; i++) {
        struct task *t = &tasks[c->rq[i]];
        if (t->eff_qos != top || !(t == curr_ok || t->state == TASK_READY)) continue;
        if (t->vruntime - minv[top] > avg) continue;     /* not eligible yet */
        if (!best || t->deadline < best->deadline ||
            (t->deadline == best->deadline && t == curr_ok))
            best = t;
    }
    return best;
}

/* Idle CPU: take one waiting task from the most loaded CPU. Cache-hot tasks
 * (ran within ~300 us) stay put unless the victim has a long queue. */
static struct task *steal_one(struct cpu_local *me, uint64_t now) {
    int n = get_cpu_count();
    struct cpu_local *victim = NULL;
    int vload = 1;
    for (int i = 0; i < n; i++) {
        struct cpu_local *c = get_cpu(i);
        if (c == me || !cpu_ok(c)) continue;
        if (c->rq_count > vload) { victim = c; vload = c->rq_count; }
    }
    if (!victim) return NULL;

    uint64_t hot = 300ull * cyc_per_ms() / 1000u;
    struct task *best = NULL;
    spin_lock(&victim->rq_lock);
    for (int i = 0; i < victim->rq_count; i++) {
        struct task *t = &tasks[victim->rq[i]];
        if (t->state != TASK_READY) continue;
        if (t->affinity >= 0 && t->affinity != (int)me->index) continue;
        if (now - t->last_run < hot && victim->rq_count < 3) continue;
        if (!best || t->eff_qos > best->eff_qos ||
            (t->eff_qos == best->eff_qos && t->deadline < best->deadline))
            best = t;
    }
    if (best) rq_remove(victim, (int)(best - tasks));
    spin_unlock(&victim->rq_lock);
    return best;
}

static void arm_timer(struct cpu_local *cpu, struct task *next) {
    if ((int)cpu->index == bsp_index) return;      /* the BSP is driven by the PIT */
    if (next == cpu->idle_task) { lapic_timer_disarm(); return; }
    uint64_t sl = slice_cyc(next->eff_qos);
    uint64_t rem = next->slice_used < sl ? sl - next->slice_used : sl;
    uint64_t us = rem * 1000u / cyc_per_ms();
    if (us < 300) us = 300;
    if (us > 16000) us = 16000;
    lapic_timer_arm_us((uint32_t)us);
}

static void balance_kick(struct cpu_local *me) {
    int n = get_cpu_count();
    for (int i = 0; i < n; i++) {
        struct cpu_local *c = get_cpu(i);
        if (c == me || !cpu_ok(c)) continue;
        if (c->going_idle || cpu_is_idle(c)) { kick_cpu(c); return; }
    }
}

uint64_t scheduler_switch_task(uint64_t cur_rsp) {
    if (!scheduler_enabled) return cur_rsp;

    struct cpu_local *cpu = cpu_current();
    if (!cpu || !cpu->current_task) return cur_rsp;

    struct task *curr = cpu->current_task;
    bool curr_idle = (curr == cpu->idle_task);
    int curr_slot = (int)(curr - tasks);
    uint64_t now = tsc_now();
    /* Save SSE state before anything else can disturb it; restored only if we switch. */
    __asm__ volatile("fxsave64 %0" : "=m"(*(struct { uint8_t b[512]; } *)curr->fpu) : : "memory");

    spin_lock(&cpu->rq_lock);          /* interrupts are already off in the ISR */
    cpu->kick_pending = 0;

    /* Accounting: virtual runtime advances with real run time (equal weights). */
    uint64_t d = cpu->last_tsc ? now - cpu->last_tsc : 0;
    cpu->last_tsc = now;
    cpu->total_cycles += d;
    cpu->scheduler_tick++;   /* switch calls on this CPU (timer, IPI, yield) */
    total_ticks++;
    curr->ticks++;
    curr->runtime += d;
    curr->last_run = now;
    if (!curr_idle) {
        curr->vruntime += d;
        curr->slice_used += d;
        uint64_t sl = slice_cyc(curr->eff_qos);
        if (curr->slice_used >= sl) {          /* slice consumed: issue a new request */
            curr->slice_used = 0;
            curr->deadline = curr->vruntime + sl;
        }
    }
    if (curr->uses_fs) curr->fs_base = rdmsr_fs_base();

    /* Settle the state of the task we are leaving. */
    bool runnable = false, leaving_block = false, leaving_exit = false;
    if (!curr_idle) {
        int s = curr->state;
        if (s == TASK_RUNNING && curr->kill_req && !curr->nokill) {
            curr->state = TASK_EXITING;
            s = TASK_EXITING;
        }
        if (s == TASK_BLOCKING) {
            if (cas_state(curr, TASK_BLOCKING, TASK_LEAVE_BLOCK)) {
                leaving_block = true;
                rq_remove(cpu, curr_slot);
            } else {
                s = curr->state;               /* woken before we got here */
            }
        }
        if (!leaving_block) {
            if (s == TASK_EXITING) {
                curr->state = TASK_LEAVE_EXIT;
                leaving_exit = true;
                rq_remove(cpu, curr_slot);
            } else if (s == TASK_RUNNING) {
                runnable = true;
            }
        }
    }
    curr->rsp = cur_rsp;

    struct task *next = rq_pick(cpu, runnable ? curr : NULL, now);
    if (!next || next->eff_qos < QOS_DEFAULT) {
        /* Nothing (important) to run here: look for waiting work elsewhere. */
        spin_unlock(&cpu->rq_lock);
        struct task *st = steal_one(cpu, now);
        spin_lock(&cpu->rq_lock);
        if (st) {
            rq_lag_clip(cpu, st);
            if (cpu->rq_count < RQ_CAPACITY) cpu->rq[cpu->rq_count++] = (int)(st - tasks);
            st->cpu = (int)cpu->index;
            next = rq_pick(cpu, runnable ? curr : NULL, now);
        }
    }
    cpu->going_idle = (next == NULL);
    if (!next) next = cpu->idle_task;
    if (!next) next = curr;

    int stealable = 0;
    if (next != cpu->idle_task && cpu->rq_count >= 2) {
        for (int i = 0; i < cpu->rq_count; i++) {
            struct task *t = &tasks[cpu->rq[i]];
            if (t != next && t->state == TASK_READY && t->affinity < 0) stealable++;
        }
    }

    if (next == curr) {
        arm_timer(cpu, next);
        spin_unlock(&cpu->rq_lock);
        if (stealable) balance_kick(cpu);
        return cur_rsp;
    }

    if (!curr_idle) {
        if (!leaving_block && !leaving_exit) curr->state = TASK_LEAVING;   /* preempted, stays queued */
        cpu->prev_task = curr;
    }
    if (next != cpu->idle_task) {
        if (next->wake_tsc) { next->wake_lat = now - next->wake_tsc; next->wake_tsc = 0; }
        next->state = TASK_RUNNING;
        /* Rotate the selected task to the back so equal-deadline ties are
         * served in FIFO order instead of always favouring rq[0]. */
        int slot = (int)(next - tasks);
        for (int i = 0; i < cpu->rq_count; i++) {
            if (cpu->rq[i] != slot) continue;
            for (int k = i; k < cpu->rq_count - 1; k++) cpu->rq[k] = cpu->rq[k + 1];
            cpu->rq[cpu->rq_count - 1] = slot;
            break;
        }
    }
    cpu->current_task = next;
    next->cpu = (int)cpu->index;
    arm_timer(cpu, next);
    spin_unlock(&cpu->rq_lock);
    if (stealable) balance_kick(cpu);

    __asm__ volatile("fxrstor64 %0" : : "m"(*(struct { uint8_t b[512]; } *)next->fpu) : "memory");

    uint64_t current_cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(current_cr3));
    if (current_cr3 != next->cr3) {
        __asm__ volatile("mov %0, %%cr3" : : "r"(next->cr3));
    }

    extern void gdt_set_tss_rsp0(uint64_t rsp0);
    if (next->stack_base)
        gdt_set_tss_rsp0(next->stack_base + TASK_STACK_SIZE);

    if (fs_users && (next->uses_fs || curr->uses_fs))
        wrmsr_fs_base(next->uses_fs ? next->fs_base : 0);

    return next->rsp;
}

/* Runs from the ISR epilogue, already on the *new* task's stack: only now is
 * the task we left guaranteed to be off its own stack, so it may be resumed by
 * any CPU. */
void sched_post_switch(void) {
    if (!scheduler_enabled || !g_cpu_local_ready) return;
    struct cpu_local *cpu = cpu_current();
    struct task *prev = cpu->prev_task;
    if (!prev) return;
    cpu->prev_task = NULL;
    switch (prev->state) {
    case TASK_LEAVING:
        prev->ready_since = tsc_now();
        prev->state = TASK_READY;
        break;
    case TASK_LEAVE_BLOCK:
    case TASK_WOKEN:
        if (!cas_state(prev, TASK_LEAVE_BLOCK, TASK_BLOCKED)) {   /* woken meanwhile: we re-queue it */
            prev->state = TASK_READY;
            sched_enqueue(prev);
        }
        break;
    case TASK_LEAVE_EXIT:
        prev->state = TASK_ZOMBIE;
        zombies_pending = 1;
        kevent_signal(&reap_ev);
        break;
    default:
        break;
    }
}

const char *scheduler_get_current_name(void) {
    struct task *t = current_task();
    if (t) {
        return t->name;
    }
    return "kernel";
}

int scheduler_get_task_cpu_usage(int index) {
    if (index < 0 || index >= MAX_TASKS) return 0;
    if (tasks[index].state == TASK_DEAD) return 0;
    uint64_t all = 0;
    int n = get_cpu_count();
    for (int c = 0; c < n; c++) { struct cpu_local *o = get_cpu(c); if (o) all += o->total_cycles; }
    if (all == 0) return 0;
    return (int)((tasks[index].runtime * 100) / all);
}

/* File Descriptor Management API for Syscalls */
int scheduler_allocate_fd(struct vfs_node *node) {
    struct task *t = current_task();
    if (!t) return -1;
    
    uint64_t sf = spin_lock_irqsave(&tasks_lock);
    // Reserve 0, 1, 2 for stdin, stdout, stderr
    for (int i = 3; i < MAX_FDS; i++) {
        if (t->fds[i] == NULL) {
            struct file_descriptor *fd_obj = (struct file_descriptor *)kmalloc(sizeof(struct file_descriptor));
            if (!fd_obj) { spin_unlock_irqrestore(&tasks_lock, sf); return -1; }
            fd_obj->node = node;
            fd_obj->offset = 0;
            fd_obj->flags = 0;
            t->fds[i] = fd_obj;
            spin_unlock_irqrestore(&tasks_lock, sf);
            return i;
        }
    }
    spin_unlock_irqrestore(&tasks_lock, sf);
    return -1; // Max FDs reached
}

struct file_descriptor *scheduler_get_fd(int fd) {
    struct task *t = current_task();
    if (!t) return NULL;
    if (fd < 0 || fd >= MAX_FDS) return NULL;
    return t->fds[fd];
}

void scheduler_free_fd(int fd) {
    struct task *t = current_task();
    if (!t) return;
    if (fd < 0 || fd >= MAX_FDS) return;
    
    uint64_t sf = spin_lock_irqsave(&tasks_lock);
    if (t->fds[fd]) {
        kfree(t->fds[fd]);
        t->fds[fd] = NULL;
    }
    spin_unlock_irqrestore(&tasks_lock, sf);
}

int scheduler_get_task_count(void) {
    int count = 0;
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state != TASK_DEAD) count++;
    }
    return count;
}

void scheduler_get_task_info(int index, int *id, char *name, int *state) {
    int current = 0;
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state != TASK_DEAD) {
            if (current == index) {
                if (id) *id = tasks[i].task_id;
                if (name) strcpy(name, tasks[i].name);
                if (state) {
                    /* LEAVING is just READY from the UI's point of view. */
                    *state = ext_state(tasks[i].state == TASK_LEAVING ? TASK_READY : tasks[i].state);
                }
                return;
            }
            current++;
        }
    }
}

extern int gui_cpu_usage;

int scheduler_get_cpu_usage(void) {
    int cores = get_cpu_count();
    if (cores <= 0) return gui_cpu_usage;
    
    int total = 0;
    for (int i = 0; i < cores; i++) {
        total += scheduler_get_core_usage(i);
    }
    return total / cores;
}

int scheduler_get_core_count(void) {
    return get_cpu_count();
}

int scheduler_get_core_usage(int core_id) {
    if (core_id == 0) return gui_cpu_usage;
    
    struct cpu_local *cpu = get_cpu(core_id);
    if (!cpu || !cpu->idle_task) return 0;
    
    static uint64_t last_total[MAX_CPUS] = {0};
    static uint64_t last_idle[MAX_CPUS] = {0};
    static int last_usage[MAX_CPUS] = {0};
    
    /* Cycle based: idle CPUs are tickless, so tick counts would read 100 % busy. */
    uint64_t current_total = cpu->total_cycles;
    uint64_t current_idle = cpu->idle_task->runtime;
    uint64_t min_window = 10ull * cyc_per_ms();
    
    if (current_total > last_total[core_id] && (current_total - last_total[core_id]) >= min_window) {
        uint64_t total_diff = current_total - last_total[core_id];
        uint64_t idle_diff = (current_idle >= last_idle[core_id]) ? (current_idle - last_idle[core_id]) : 0;
        
        last_total[core_id] = current_total;
        last_idle[core_id] = current_idle;
        
        if (idle_diff > total_diff) idle_diff = total_diff;
        
        int idle_pct = (int)((idle_diff * 100) / total_diff);
        last_usage[core_id] = 100 - idle_pct;
    }
    
    return last_usage[core_id];
}

uint64_t scheduler_mmap(uint64_t req_addr, size_t length, int prot) {
    const uint64_t user_limit = 0x0000800000000000ULL;
    const uint64_t page_size = 4096ULL;
    uint64_t rounded_length;
    uint64_t *pml4;
    uint64_t mapped_pages = 0;
    const uint64_t max_pages = 256;

    if (length == 0 || (prot & ~0x7) != 0 || length > UINT64_MAX - (page_size - 1)) return 0;
    rounded_length = ((uint64_t)length + page_size - 1) & ~(page_size - 1);
    if (rounded_length == 0 || rounded_length / page_size > max_pages) return 0;

    struct cpu_local *cpu = cpu_current();
    if (!cpu || !cpu->current_task) return 0;

    uint64_t sf = spin_lock_irqsave(&tasks_lock);
    struct task *t = cpu->current_task;
    if (!t->cr3) {
        spin_unlock_irqrestore(&tasks_lock, sf);
        return 0;
    }

    uint64_t old_heap_end = t->heap_end;
    bool auto_address = (req_addr == 0);
    if (auto_address) {
        if (t->heap_end == 0) t->heap_end = 0x0000400000000000ULL;
        req_addr = t->heap_end;
    }

    if ((req_addr & (page_size - 1)) != 0 || req_addr < 0x10000ULL ||
        req_addr >= user_limit || rounded_length > user_limit - req_addr) {
        t->heap_end = old_heap_end;
        spin_unlock_irqrestore(&tasks_lock, sf);
        return 0;
    }

    pml4 = (uint64_t *)((t->cr3 & ~0xFFFULL) + hhdm_offset);
    uint64_t flags = PTE_PRESENT | PTE_USER | PTE_OWNED;
    if (prot & 0x2) flags |= PTE_WRITABLE;
    /* POSIX-like PROT_EXEC uses bit 2; only set NX when execution is disallowed. */
    if (!(prot & 0x4) && cpu_nx_enabled()) flags |= PTE_NX;

    uint64_t pages = rounded_length / page_size;
    for (uint64_t i = 0; i < pages; ++i) {
        uint64_t virt = req_addr + i * page_size;
        if (vmm_is_mapped(pml4, virt)) break;

        uint64_t phys = pmm_alloc();
        if (!phys) break;
        memset((void *)(phys + hhdm_offset), 0, page_size);
        if (!vmm_map_page(pml4, virt, phys, flags)) {
            pmm_free(phys);
            break;
        }
        mapped_pages++;
    }

    if (mapped_pages != pages) {
        /* Roll back only pages this call installed. */
        for (uint64_t i = 0; i < mapped_pages; ++i) {
            vmm_unmap_page(pml4, req_addr + i * page_size);
        }
        t->heap_end = old_heap_end;
        spin_unlock_irqrestore(&tasks_lock, sf);
        return 0;
    }

    if (auto_address) t->heap_end = req_addr + rounded_length;
    spin_unlock_irqrestore(&tasks_lock, sf);
    return req_addr;
}

#pragma clang attribute pop
