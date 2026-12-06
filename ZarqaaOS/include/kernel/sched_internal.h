/* Scheduler <-> sync/watchdog/mempressure glue. Not part of the public API. */
#ifndef KERNEL_SCHED_INTERNAL_H
#define KERNEL_SCHED_INTERNAL_H

#include "kernel/scheduler.h"
#include "kernel/sync.h"

struct task *sched_current(void);
void sched_block_prepare(void);          /* mark current BLOCKING (sleep intent) */
void sched_block_cancel(void);           /* intent withdrawn / already woken */
void sched_block_now(void);              /* give the CPU away (int 48) */
void sched_resched_self(void);
void sched_wake(struct task *t);         /* any CPU, any context */
void sched_nokill_inc(void);
void sched_nokill_dec(void);
bool sched_kill_pending(struct task *t);
void sched_sleep_arm(struct task *t, uint64_t deadline_ms);
void sched_sleep_cancel(struct task *t);
enum qos_class sched_task_eff_qos(struct task *t);
enum qos_class sched_task_base_qos(struct task *t);
void sched_set_eff_qos(struct task *t, enum qos_class q);
struct task_sync *sched_task_sync(struct task *t);
void sched_timer_tick(void);             /* BSP 1 kHz tick: sleepers, pressure */
void sched_post_switch(void);
bool sched_in_irq(void);
bool mem_pressure_run_sync(size_t want);
int sched_oom_pick_and_kill(void);
bool sched_watchdog_mark(int slot);   /* true the first time per stall episode */
void sched_acct_pages(long delta);
uint32_t sched_mem_owner_tag(void);
void sched_mem_charge(uint32_t tag, long delta);
void sched_mem_sweep(uint32_t tag);      /* implemented by heap.c */

/* sync.c */
void ksync_task_died(struct task *t);
enum qos_class ksync_held_top(struct task *t);

/* mempressure.c / watchdog.c */
void mempressure_service_init(void);
void mempressure_note(void);             /* cheap: called on alloc paths */
void mempressure_tick(void);
void watchdog_service_init(void);
void sched_start_services(void);
#endif
