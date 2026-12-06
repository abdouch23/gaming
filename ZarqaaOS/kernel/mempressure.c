/*
 * Zarqaa OS - memory pressure handling and OOM policy.
 *
 *  1. Allocators note low memory (heap < 12.5 % free, pmm < 6.25 % free) with
 *     mempressure_note(): a single flag write, safe in any context.
 *  2. The 1 kHz tick turns the flag into a wakeup for the reclaim task, which
 *     runs the registered handlers in task context (never IRQ) until memory
 *     is back above the high watermark. That happens *before* allocations fail.
 *  3. kmalloc gets one synchronous handler pass before it may return NULL, but
 *     only from sleepable context (a task, IF=1).
 *  4. If handlers cannot get us above the critical watermark, the OOM policy
 *     kills one task per 500 ms: only tasks that opted in (TASK_FLAG_KILLABLE),
 *     never PROTECTED ones or QOS_INTERACTIVE ones (compositor, input), lowest
 *     QoS first and biggest heap first. Kernel tasks and idle are never
 *     candidates.
 */
#include "kernel/scheduler.h"
#include "kernel/sched_internal.h"
#include "kernel/sync.h"
#include "kernel/pmm.h"
#include "kernel/spinlock.h"
#include "zarqaa/string.h"

#define MAX_HANDLERS 8
struct handler { mem_pressure_fn fn; void *ctx; const char *name; bool used; };
static struct handler handlers[MAX_HANDLERS];
static spinlock_t handlers_lock = SPINLOCK_INIT;
static volatile int running;          /* reentrancy guard for the handler pass */
static volatile int pressure_flag;
static kevent_t pressure_ev;
static uint64_t last_oom_ms;

void mempressure_note(void) { pressure_flag = 1; }

int mem_pressure_register(const char *name, mem_pressure_fn fn, void *ctx) {
    if (!fn) return -1;
    uint64_t f = spin_lock_irqsave(&handlers_lock);
    int h = -1;
    for (int i = 0; i < MAX_HANDLERS; i++) {
        if (!handlers[i].used) {
            handlers[i] = (struct handler){ fn, ctx, name ? name : "?", true };
            h = i;
            break;
        }
    }
    spin_unlock_irqrestore(&handlers_lock, f);
    return h;
}

void mem_pressure_unregister(int h) {
    if (h < 0 || h >= MAX_HANDLERS) return;
    uint64_t f = spin_lock_irqsave(&handlers_lock);
    handlers[h].used = false;
    spin_unlock_irqrestore(&handlers_lock, f);
}

size_t mem_pressure_run(int level, size_t want) {
    if (__sync_lock_test_and_set(&running, 1)) return 0;
    size_t freed = 0;
    for (int i = 0; i < MAX_HANDLERS; i++) {
        uint64_t f = spin_lock_irqsave(&handlers_lock);
        struct handler h = handlers[i];
        spin_unlock_irqrestore(&handlers_lock, f);
        if (!h.used) continue;
        freed += h.fn(h.ctx, level, want);
        if (want && freed >= want) break;
    }
    __sync_lock_release(&running);
    return freed;
}

bool mem_pressure_run_sync(size_t want) {
    uint64_t fl;
    __asm__ volatile("pushfq; pop %0" : "=r"(fl));
    if (!(fl & 0x200) || sched_in_irq()) return false;   /* not a sleepable context */
    return mem_pressure_run(MEM_PRESSURE_CRITICAL, want) > 0;
}

static size_t pmm_total_free(void) { return (size_t)pmm_get_free(); }

static int pressure_level(void) {
    size_t htot = kmem_total_bytes(), hfree = kmem_free_bytes();
    size_t ptot = (size_t)pmm_get_total(), pfree = pmm_total_free();
    if (hfree < htot / 32 || (ptot && pfree < ptot / 64)) return MEM_PRESSURE_CRITICAL;
    if (hfree < htot / 8 || (ptot && pfree < ptot / 16)) return MEM_PRESSURE_LOW;
    return 0;
}

void mempressure_tick(void) {
    if (pressure_flag) {
        pressure_flag = 0;
        kevent_signal(&pressure_ev);
    }
}

static void reclaim_main(void *arg) {
    (void)arg;
    for (;;) {
        kevent_wait(&pressure_ev);
        for (int round = 0; round < 40; round++) {
            int lvl = pressure_level();
            if (!lvl) break;
            size_t high = kmem_total_bytes() / 8;
            size_t want = kmem_free_bytes() < high ? high - kmem_free_bytes() : (size_t)1 << 20;
            mem_pressure_run(lvl, want);
            if (pressure_level() == MEM_PRESSURE_CRITICAL) {
                uint64_t now = kernel_uptime_ms();
                if (now - last_oom_ms >= 500) {
                    last_oom_ms = now;
                    sched_oom_pick_and_kill();
                }
            }
            if (!pressure_level()) break;
            task_sleep_ms(250);
        }
    }
}

void mempressure_service_init(void) {
    kevent_init(&pressure_ev, false);
    struct task_attr a = { "memreclaim", QOS_FOREGROUND, TASK_AFFINITY_ANY, TASK_FLAG_PROTECTED };
    task_create_ex(reclaim_main, NULL, &a);
}
