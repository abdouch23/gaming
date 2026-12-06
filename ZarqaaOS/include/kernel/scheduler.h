/*
 * Zarqaa OS 0.1 - Scheduler Header
 * Creator: Abdelhak Chabbi
 */

#ifndef KERNEL_SCHEDULER_H
#define KERNEL_SCHEDULER_H

#include "zarqaa/types.h"

#define MAX_TASKS 64
#define TASK_STACK_SIZE (128 * 1024)

enum task_priority {
    PRIO_IDLE = 0,
    PRIO_LOW,
    PRIO_NORMAL,
    PRIO_HIGH,
    PRIO_MAX
};

void scheduler_init(void);
void task_set_priority(int task_id, enum task_priority prio);
uint64_t scheduler_switch_task(uint64_t current_rsp);
/* Create a new kernel task */
int task_create(void (*entry)(void *), void *arg, const char *name);

/* Legacy unsafe entry-point APIs are retained for ABI compatibility but refuse
 * to create a Ring 3 task without a separately loaded user image. */
int task_create_user(void (*entry)(void *), void *arg, const char *name);
int process_create(void (*entry)(void *), const char *name);

/* Execute an ELF file in an isolated user process */
int process_exec(const char *path, const char *name);

void task_yield(void);
void task_exit(void);
bool task_kill(int task_id);
const char *scheduler_get_current_name(void);
int scheduler_get_task_count(void);
void scheduler_get_task_info(int index, int *id, char *name, int *state);
int scheduler_get_cpu_usage(void);
int scheduler_get_task_cpu_usage(int index);
int scheduler_get_core_count(void);
int scheduler_get_core_usage(int core_id);

/* File Descriptor Management API for Syscalls */
struct vfs_node;
struct file_descriptor {
    struct vfs_node *node;
    size_t offset;
    int flags;
};
int scheduler_allocate_fd(struct vfs_node *node);
struct file_descriptor *scheduler_get_fd(int fd);
void scheduler_free_fd(int fd);

/* ========================================================================
 * Kernel API v1 (tag kernel-api-v1)
 * ======================================================================== */

/* Quality-of-service class. Classes are STRICTLY ordered: a runnable task of a
 * higher class always runs before any task of a lower class on the same CPU.
 * Inside a class tasks share the CPU fairly (EEVDF-style virtual deadlines).
 * Slices shrink with class (interactive 2 ms ... background 16 ms), which also
 * bounds wake-to-run latency. Use QOS_INTERACTIVE only for work the user is
 * waiting on this frame (input, compositor, render workers). */
enum qos_class {
    QOS_IDLE = 0,
    QOS_BACKGROUND,
    QOS_DEFAULT,        /* what task_create() gives you */
    QOS_FOREGROUND,
    QOS_INTERACTIVE,
    QOS_CLASS_COUNT
};

#define TASK_AFFINITY_ANY (-1)

/* task_attr.flags */
#define TASK_FLAG_PROTECTED  0x1u  /* never chosen by the OOM policy */
#define TASK_FLAG_KILLABLE   0x2u  /* OOM policy may kill it (opt-in; never if PROTECTED or QOS_INTERACTIVE) */
#define TASK_FLAG_SWEEP_HEAP 0x4u  /* free every kmalloc block it still owns when it is reaped */

struct task_attr {
    const char *name;      /* required */
    enum qos_class qos;    /* initial QoS */
    int affinity;          /* CPU index, or TASK_AFFINITY_ANY */
    uint32_t flags;        /* TASK_FLAG_* */
};

/* Create a kernel task. Returns the task id (>0) or -1. */
int task_create_ex(void (*entry)(void *), void *arg, const struct task_attr *attr);

/* QoS. task_set_qos() sets the *base* class; priority inheritance may
 * temporarily run a task higher (see kmutex_t). */
bool task_set_qos(int task_id, enum qos_class qos);
enum qos_class task_get_qos(int task_id);
/* Reclassify the calling task. Works for kernel_main (the boot context that
 * runs the desktop loop): call scheduler_set_current_qos(QOS_INTERACTIVE). */
void scheduler_set_current_qos(enum qos_class qos);
bool task_set_affinity(int task_id, int cpu_index);
bool task_set_flags(int task_id, uint32_t flags);

int  task_current_id(void);
/* Scheduler wake-to-run latency (us) of the calling task's last wakeup: time from
 * the wake event until it was on a CPU. Excludes timer-tick quantisation. */
uint32_t task_wake_latency_us(void);
int  scheduler_current_cpu(void);   /* index of the executing CPU */
int  scheduler_online_cpus(void);   /* CPUs that are scheduling */

/* Sleep without burning CPU; the task leaves the run queues. +/-1 ms accuracy
 * (timebase is the 1 kHz PIT). task_sleep_ms(0) just yields. */
void task_sleep_ms(uint32_t ms);
uint64_t kernel_uptime_ms(void);

/* Data-parallel loop over [0,n): fn(begin,end,ctx) is called for disjoint
 * chunks of at most `grain` items (grain 0 = automatic), from per-CPU
 * QOS_INTERACTIVE workers and the caller. Returns when every item has been
 * processed. Falls back to a plain sequential call with one CPU online, for
 * small n, or if another parallel job is already running. fn must be
 * thread-safe across chunks. Not callable from interrupt context. */
typedef void (*kparallel_fn)(size_t begin, size_t end, void *ctx);
void kparallel_for(size_t n, size_t grain, kparallel_fn fn, void *ctx);

/* --- Watchdog heartbeat ------------------------------------------------- */
/* A task that enabled its watchdog must call task_heartbeat() at least every
 * timeout_ms. A kernel watchdog task reports stalls on serial and calls the
 * optional handler once per stall episode. It never kills anything itself. */
void task_watchdog_enable(uint32_t timeout_ms);   /* current task */
void task_watchdog_disable(void);
void task_heartbeat(void);                        /* current task; cheap */
typedef void (*watchdog_handler_fn)(int task_id, const char *name, uint64_t stalled_ms);
void watchdog_set_handler(watchdog_handler_fn fn);

/* --- Memory accounting and pressure ------------------------------------ */
size_t task_mem_used(int task_id);   /* live kmalloc bytes allocated by the task */
size_t task_mem_peak(int task_id);
long   task_pmm_pages(int task_id);  /* net pages: pmm_alloc minus pmm_free done while it was current */
size_t kmem_free_bytes(void);        /* free bytes in the kmalloc arena */
size_t kmem_total_bytes(void);

enum { MEM_PRESSURE_LOW = 1, MEM_PRESSURE_CRITICAL = 2 };
/* Handler: release caches, return the number of bytes it believes it freed.
 * Called in task context (never IRQ) when free memory crosses the low
 * watermark (heap < 12.5 % or pmm < 6.25 % free), and synchronously once
 * before a kmalloc is allowed to fail. It must not assume any lock is held and
 * must not block for long. Returns a handle (>=0) or -1. */
typedef size_t (*mem_pressure_fn)(void *ctx, int level, size_t bytes_wanted);
int  mem_pressure_register(const char *name, mem_pressure_fn fn, void *ctx);
void mem_pressure_unregister(int handle);
size_t mem_pressure_run(int level, size_t bytes_wanted);   /* run handlers now */

/* Read-only task snapshot (task manager, watchdog, tests). index is a slot. */
struct task_stat {
    int id;
    char name[32];
    int state;                    /* 0 dead,1 ready,2 running,3 blocked,4 zombie */
    enum qos_class base_qos, eff_qos;
    int cpu;
    uint64_t runtime_ms;
    size_t mem_used;
    uint32_t flags;
    uint64_t hb_last_ms;
    uint32_t hb_timeout_ms;       /* 0 = watchdog disabled */
};
bool scheduler_get_task_stat(int slot, struct task_stat *out);

#endif /* KERNEL_SCHEDULER_H */
