#ifndef CPU_LOCAL_H
#define CPU_LOCAL_H

#include <stdint.h>

#include "kernel/spinlock.h"

#define MAX_CPUS 32
#define RQ_CAPACITY 64   /* >= MAX_TASKS */

struct task; // Forward declaration

struct cpu_local {
    struct cpu_local *self; /* Must be at offset 0 */
    uint32_t cpu_id;
    struct task *current_task;
    struct task *idle_task;
    uint64_t scheduler_tick;
    uint64_t kernel_stack;
    
    spinlock_t rq_lock;
    int rq[RQ_CAPACITY]; /* task slots queued on (or running on) this CPU; guarded by rq_lock */
    int rq_count;
    uint32_t index;           /* dense CPU index (0 = first registered) */
    volatile int going_idle;  /* set under rq_lock when the pick found nothing: enqueuers must kick */
    volatile int kick_pending;/* a reschedule IPI is already in flight */
    uint64_t last_tsc;        /* TSC at the previous switch (time accounting) */
    uint64_t total_cycles;    /* cycles since scheduling started on this CPU */

    /* Per-CPU scheduler state (used by the TSS/SMP bring-up). */
    struct task *prev_task;   /* task switched away from; off-stack after next tick */
    uint32_t tss_index;       /* index of this CPU's TSS (0 = BSP) */
    volatile int sched_ready; /* 1 once this CPU receives timer ticks and schedules */
};

void cpu_local_init(uint32_t cpu_id);
bool cpu_enable_nx(void);
bool cpu_nx_enabled(void);
struct cpu_local *get_cpu(int index);
int get_cpu_count(void);

static inline struct cpu_local *cpu_current(void) {
    struct cpu_local *cpu;
    __asm__ volatile("mov %%gs:0, %0" : "=r"(cpu));
    return cpu;
}

static inline struct task *current_task(void) {
    struct cpu_local *cpu = cpu_current();
    if (!cpu) return 0;
    return cpu->current_task;
}

#endif
