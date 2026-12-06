/*
 * Zarqaa OS - blocking synchronisation primitives (kernel API v1).
 *
 * Unlike spinlocks these remove the calling task from the run queues while it
 * waits, so a blocked task costs no CPU. All waits are FIFO. Wakeups may come
 * from any CPU; kevent_signal()/ksem_post() are also safe from IRQ context.
 * Waiting primitives must be called from task context with interrupts enabled.
 * A task killed while blocked wakes, unlinks itself and exits.
 */
#ifndef KERNEL_SYNC_H
#define KERNEL_SYNC_H

#include "zarqaa/types.h"
#include "kernel/spinlock.h"
#include "kernel/scheduler.h"

struct task;

struct kwaiter {                 /* lives on the waiting task's stack */
    struct task *task;
    struct kwaiter *next;
    volatile int done;
    uint8_t qos;
};
struct kwq { struct kwaiter *head, *tail; };

/* ---- event: auto-reset (wakes one) or manual-reset (stays set, wakes all) */
typedef struct kevent {
    spinlock_t lock;
    volatile int signaled;
    bool manual_reset;
    struct kwq q;
} kevent_t;
void kevent_init(kevent_t *ev, bool manual_reset);
void kevent_wait(kevent_t *ev);
bool kevent_wait_ms(kevent_t *ev, uint32_t timeout_ms);  /* false on timeout */
void kevent_signal(kevent_t *ev);                         /* IRQ-safe */
void kevent_reset(kevent_t *ev);

/* ---- counting semaphore ------------------------------------------------- */
typedef struct ksem {
    spinlock_t lock;
    int count;
    struct kwq q;
} ksem_t;
void ksem_init(ksem_t *s, int initial);
void ksem_wait(ksem_t *s);
bool ksem_trywait(ksem_t *s);
bool ksem_wait_ms(ksem_t *s, uint32_t timeout_ms);       /* false on timeout */
void ksem_post(ksem_t *s);                                /* IRQ-safe */

/* ---- mutex with priority inheritance ------------------------------------
 * Non-recursive, owner-checked, direct hand-off to the highest-QoS waiter.
 * While a task holds a kmutex, its effective QoS is raised to that of the
 * highest-QoS waiter (transitively through chains of mutexes), so a
 * background task holding a lock the compositor needs cannot be starved by
 * default-class tasks (the Mars Pathfinder inversion). The boost ends at
 * kmutex_unlock(). Mutexes held by a task that dies are released at reap. */
typedef struct kmutex {
    spinlock_t lock;
    struct task *owner;
    struct kwq q;
    uint8_t top_qos;             /* highest QoS among waiters (internal) */
    struct kmutex *held_next;    /* owner's held-list link (internal) */
} kmutex_t;
void kmutex_init(kmutex_t *m);
void kmutex_lock(kmutex_t *m);
bool kmutex_trylock(kmutex_t *m);
void kmutex_unlock(kmutex_t *m);

/* Per-task state embedded in struct task (internal). */
struct task_sync {
    struct kmutex *held;
    struct kmutex *blocked_on;
};

#endif
