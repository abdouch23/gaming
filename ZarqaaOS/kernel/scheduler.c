/*
 * Zarqaa OS 0.1 - Basic Round-Robin Scheduler
 * Creator: Abdelhak Chabbi
 */

#include "kernel/scheduler.h"
#include "kernel/heap.h"
#include "kernel/vmm.h"
#include "kernel/pmm.h"
#include "zarqaa/string.h"
#include "kernel/spinlock.h"
#include "kernel/cpu_local.h"
#include "filesystem/vfs.h"
extern uint64_t hhdm_offset;

enum task_state {
    TASK_DEAD,
    TASK_READY,
    TASK_RUNNING,
    TASK_BLOCKED,
    TASK_ZOMBIE,
    TASK_LEAVING     /* switched away; its stack is still in use until this CPU ticks again */
};

#define MAX_FDS 32

struct task {
    char name[32];
    uint64_t rsp;
    uint64_t stack_base;
    enum task_state state;
    int task_id;
    uint64_t ticks;
    uint64_t cr3;
    enum task_priority priority;
    
    struct file_descriptor *fds[MAX_FDS];
    uint64_t heap_end;
    uint64_t reap_after;   /* legacy tick hint (kept for layout clarity) */
    bool exiting;          /* task_exit/kill requested; becomes ZOMBIE after switch */
    bool reap_seen;        /* two-pass reaper guard */
    bool uses_fs;          /* owns a private FS base (rump TLS): saved/restored on switch */
    uint64_t fs_base;
};

static struct task tasks[MAX_TASKS];
static spinlock_t scheduler_lock = SPINLOCK_INIT;

/* Per-task FS base (MSR 0xC0000100), used by the optional rump kernel whose
 * code is compiled for %fs-relative TLS. Stays dormant (fs_users == 0) otherwise. */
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
static bool scheduler_enabled = false;
static uint64_t total_ticks = 0;

/* Idle tasks must never enter a run queue: another CPU could steal one and
 * run it while its owner also uses it. */
static bool create_parked = false;

/* Defined next to the scheduler core; used by the reaper below. */
static bool task_running_elsewhere(struct task *t);

void task_reaper(void) {
    for (int i = 0; i < MAX_TASKS; ++i) {
        uint64_t stack_base = 0;
        uint64_t cr3 = 0;
        uint64_t kernel_cr3 = 0;
        struct file_descriptor *fds[MAX_FDS];
        bool reap = false;

        /* IRQs off: the timer handler takes scheduler_lock on the same CPU. */
        uint64_t sf = spin_lock_irqsave(&scheduler_lock);
        if (tasks[i].state == TASK_ZOMBIE && !task_running_elsewhere(&tasks[i])) {
            /* Two-pass: never free a stack/CR3 in the same pass in which the
             * task became a zombie; a CPU may still be unwinding on it. */
            if (!tasks[i].reap_seen) {
                tasks[i].reap_seen = true;
                spin_unlock_irqrestore(&scheduler_lock, sf);
                continue;
            }
            reap = true;
            stack_base = tasks[i].stack_base;
            cr3 = tasks[i].cr3;
            kernel_cr3 = tasks[0].cr3;

            /* Remove the old slot from every queue before making it reusable. */
            int cpu_count = get_cpu_count();
            for (int c = 0; c < cpu_count; ++c) {
                struct cpu_local *owner = get_cpu(c);
                if (!owner) continue;
                uint64_t rf = spin_lock_irqsave(&owner->rq_lock);
                for (int j = 0; j < owner->rq_count; ) {
                    if (owner->rq[j] == i) {
                        for (int k = j; k < owner->rq_count - 1; ++k) {
                            owner->rq[k] = owner->rq[k + 1];
                        }
                        owner->rq_count--;
                    } else {
                        ++j;
                    }
                }
                spin_unlock_irqrestore(&owner->rq_lock, rf);
            }

            tasks[i].stack_base = 0;
            tasks[i].cr3 = 0;
            for (int fd = 0; fd < MAX_FDS; ++fd) {
                fds[fd] = tasks[i].fds[fd];
                tasks[i].fds[fd] = NULL;
            }
            tasks[i].state = TASK_DEAD;
            tasks[i].task_id = 0;
        }
        spin_unlock_irqrestore(&scheduler_lock, sf);

        if (!reap) continue;
        if (stack_base) kfree((void *)stack_base);
        if (cr3 && cr3 != kernel_cr3) vmm_destroy_pml4(cr3);
        for (int fd = 0; fd < MAX_FDS; ++fd) {
            if (fds[fd]) kfree(fds[fd]);
        }
    }
}

static void idle_task(void *arg) {
    (void)arg;
    while (1) {
        task_reaper();
        hlt();
    }
}

void scheduler_init(void) {
    /* Keep idle tasks an AP already created: wiping them made the AP "idle" on kernel_main. */
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].task_id == 0) tasks[i].state = TASK_DEAD;
    }
    
    struct cpu_local *cpu = cpu_current();
    if (!cpu) panic("scheduler_init called before cpu_local_init");

    /* Register the current running thread (main kernel thread) */
    tasks[0].state = TASK_RUNNING;
    strncpy(tasks[0].name, "kernel_main", 31);
    tasks[0].task_id = next_task_id++;
    tasks[0].ticks = 0;
    tasks[0].priority = PRIO_NORMAL;
    
    uint64_t current_cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(current_cr3));
    tasks[0].cr3 = current_cr3;
    
    cpu->current_task = &tasks[0];
    cpu->rq[cpu->rq_count++] = 0; // Add main thread to run queue
    
    // Create idle task for BSP
    create_parked = true;
    int idle_id = task_create(idle_task, NULL, "idle");
    create_parked = false;
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].task_id == idle_id) {
            tasks[i].priority = PRIO_IDLE;
            cpu->idle_task = &tasks[i];
            
            // Remove idle task from the regular run queue so it can't be stolen
            uint64_t rf = spin_lock_irqsave(&cpu->rq_lock);
            for (int j = 0; j < cpu->rq_count; j++) {
                if (cpu->rq[j] == i) {
                    for (int k = j; k < cpu->rq_count - 1; k++) {
                        cpu->rq[k] = cpu->rq[k+1];
                    }
                    cpu->rq_count--;
                    break;
                }
            }
            spin_unlock_irqrestore(&cpu->rq_lock, rf);
            break;
        }
    }
    
    scheduler_enabled = true;
    cpu->sched_ready = 1;
}

void scheduler_ap_setup(void) {
    struct cpu_local *cpu = cpu_current();
    if (!cpu) return;

    create_parked = true;
    int idle_id = task_create(idle_task, NULL, "idle_ap");
    create_parked = false;
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].task_id == idle_id) {
            tasks[i].priority = PRIO_IDLE;
            cpu->idle_task = &tasks[i];
            
            // Current task is idle task initially
            cpu->current_task = cpu->idle_task;
            tasks[i].state = TASK_RUNNING;
            
            // Remove idle task from the regular run queue so it can't be stolen
            uint64_t rf = spin_lock_irqsave(&cpu->rq_lock);
            for (int j = 0; j < cpu->rq_count; j++) {
                if (cpu->rq[j] == i) {
                    for (int k = j; k < cpu->rq_count - 1; k++) {
                        cpu->rq[k] = cpu->rq[k+1];
                    }
                    cpu->rq_count--;
                    break;
                }
            }
            spin_unlock_irqrestore(&cpu->rq_lock, rf);
            break;
        }
    }
}

void task_set_priority(int task_id, enum task_priority prio) {
    uint64_t sf = spin_lock_irqsave(&scheduler_lock);
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state != TASK_DEAD && tasks[i].task_id == task_id) {
            tasks[i].priority = prio;
            break;
        }
    }
    spin_unlock_irqrestore(&scheduler_lock, sf);
}

int task_create(void (*entry)(void *), void *arg, const char *name) {
    if (!entry || !name) return -1;
    uint64_t sf = spin_lock_irqsave(&scheduler_lock);
    int slot = -1;
    for (int i = 1; i < MAX_TASKS; i++) {   /* slot 0 is kernel_main (APs create idle tasks before scheduler_init) */
        if (tasks[i].state == TASK_DEAD) {
            slot = i;
            break;
        }
    }
    
    if (slot == -1) {
        spin_unlock_irqrestore(&scheduler_lock, sf);
        return -1; // Max tasks reached
    }

    uint8_t *stack;
    if (tasks[slot].stack_base != 0) {
        stack = (uint8_t *)tasks[slot].stack_base;
    } else {
        stack = kmalloc(TASK_STACK_SIZE);
        if (!stack) {
            spin_unlock_irqrestore(&scheduler_lock, sf);
            return -1; // OOM
        }
    }

    uint64_t *rsp = (uint64_t *)(stack + TASK_STACK_SIZE);
    
    /* Set up the initial stack frame matching struct interrupt_frame */
    /* Push order: SS, RSP, RFLAGS, CS, RIP, ERR, INT, GP_REGS... */
    
    *(--rsp) = 0x10; // SS (Kernel Data)
    *(--rsp) = (uint64_t)(stack + TASK_STACK_SIZE - 8); // RSP (ABI requires RSP % 16 == 8 on function entry)
    *(--rsp) = 0x202; // RFLAGS (Interrupts enabled)
    *(--rsp) = 0x08; // CS (Kernel Code)
    *(--rsp) = (uint64_t)entry; // RIP
    *(--rsp) = 0; // ERR_CODE
    *(--rsp) = 0; // INT_NO
    
    /* GP Registers: rax, rbx, rcx, rdx, rsi, rdi, rbp, r8-r15 */
    *(--rsp) = 0; // rax
    *(--rsp) = 0; // rbx
    *(--rsp) = 0; // rcx
    *(--rsp) = 0; // rdx
    *(--rsp) = 0; // rsi
    *(--rsp) = (uint64_t)arg; // rdi (1st argument in System V AMD64 ABI)
    *(--rsp) = 0; // rbp
    *(--rsp) = 0; // r8
    *(--rsp) = 0; // r9
    *(--rsp) = 0; // r10
    *(--rsp) = 0; // r11
    *(--rsp) = 0; // r12
    *(--rsp) = 0; // r13
    *(--rsp) = 0; // r14
    *(--rsp) = 0; // r15

    strncpy(tasks[slot].name, name, 31);
    tasks[slot].name[31] = '\0';
    tasks[slot].rsp = (uint64_t)rsp;
    tasks[slot].stack_base = (uint64_t)stack;
    tasks[slot].task_id = next_task_id++;
    tasks[slot].state = TASK_READY;
    tasks[slot].ticks = 0;
    tasks[slot].heap_end = 0;
    tasks[slot].reap_after = 0;
    tasks[slot].exiting = false;
    tasks[slot].reap_seen = false;
    tasks[slot].uses_fs = false;
    tasks[slot].cr3 = tasks[0].cr3;
    tasks[slot].priority = PRIO_NORMAL; // Default priority
    
    for (int j = 0; j < MAX_FDS; j++) {
        tasks[slot].fds[j] = NULL;
    }

    int ret_id = tasks[slot].task_id;
    spin_unlock_irqrestore(&scheduler_lock, sf);
    
    struct cpu_local *cpu = cpu_current();
    if (cpu && !create_parked) {
        uint64_t rf = spin_lock_irqsave(&cpu->rq_lock);
        if (cpu->rq_count < 32) {
            cpu->rq[cpu->rq_count++] = slot;
        }
        spin_unlock_irqrestore(&cpu->rq_lock, rf);
    }
    
    return ret_id;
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

    // 6. Acquire scheduler_lock ONLY to assign task slot
    uint64_t sf = spin_lock_irqsave(&scheduler_lock);
    int slot = -1;
    for (int i = 1; i < MAX_TASKS; i++) {
        if (tasks[i].state == TASK_DEAD) {
            slot = i;
            break;
        }
    }
    
    if (slot == -1) {
        kprintf("[EXEC] No free task slots for %s\n", full_path);
        spin_unlock_irqrestore(&scheduler_lock, sf);
        kfree(kernel_stack);
        vmm_destroy_pml4(cr3);
        return -1;
    }

    strncpy(tasks[slot].name, name, 31);
    tasks[slot].name[31] = '\0';
    tasks[slot].rsp = (uint64_t)rsp;
    tasks[slot].stack_base = (uint64_t)kernel_stack;
    tasks[slot].task_id = next_task_id++;
    tasks[slot].state = TASK_READY;
    tasks[slot].ticks = 0;
    tasks[slot].heap_end = 0;
    tasks[slot].reap_after = 0;
    tasks[slot].exiting = false;
    tasks[slot].reap_seen = false;
    tasks[slot].uses_fs = false;
    tasks[slot].cr3 = cr3;
    tasks[slot].priority = PRIO_NORMAL;
    
    for (int j = 0; j < MAX_FDS; j++) {
        tasks[slot].fds[j] = NULL;
    }

    int ret_id = tasks[slot].task_id;
    spin_unlock_irqrestore(&scheduler_lock, sf);
    
    struct cpu_local *cpu = cpu_current();
    if (cpu) {
        uint64_t rf = spin_lock_irqsave(&cpu->rq_lock);
        if (cpu->rq_count < 32) {
            cpu->rq[cpu->rq_count++] = slot;
        } else {
            kprintf("[EXEC] CPU run queue is full! Process %s might not run!\n", full_path);
        }
        spin_unlock_irqrestore(&cpu->rq_lock, rf);
    }
    
    kprintf("[EXEC] Process '%s' started with PID %d (CR3=%p, Entry=%p)\n", tasks[slot].name, ret_id, (void*)cr3, (void*)entry_point);
    return ret_id;
}

void task_yield(void) {
    if (!scheduler_enabled) return;
    /* Wait for the next PIT timer interrupt to preempt us safely */
    __asm__ volatile ("sti; hlt");
}

void task_exit(void) {
    struct task *t = current_task();
    if (t) {
        uint64_t sf = spin_lock_irqsave(&scheduler_lock);
        if (t->state != TASK_DEAD) {
            /* Leave the stack before becoming a zombie: the next tick that
             * switches away from us promotes LEAVING+exiting to ZOMBIE. */
            t->exiting = true;
            t->state = TASK_LEAVING;
        }
        spin_unlock_irqrestore(&scheduler_lock, sf);
    }
    /* The next timer interrupt switches away; a zombie is never scheduled again. */
    for (;;) {
        __asm__ volatile ("sti; hlt" ::: "memory");
    }
}

/* A task that another CPU is currently executing must never be stolen: its
 * saved RSP may not even exist yet (the BSP's kernel_main has rsp=0 until its
 * first switch). This is the lightweight form of the LEAVING state. */
static bool task_running_elsewhere(struct task *t) {
    int n = get_cpu_count();
    for (int c = 0; c < n; c++) {
        struct cpu_local *o = get_cpu(c);
        if (o && o->current_task == t) return true;
    }
    return false;
}

uint64_t scheduler_switch_task(uint64_t current_rsp) {
    if (!scheduler_enabled) return current_rsp;

    struct cpu_local *cpu = cpu_current();
    if (!cpu || !cpu->current_task) return current_rsp;

    uint64_t sf = spin_lock_irqsave(&scheduler_lock);

    /* The task this CPU left on the previous tick is now definitely off its
     * stack, so it can become READY again. */
    struct task *prev = cpu->prev_task;
    if (prev) {
        if (prev->exiting)
            prev->state = TASK_ZOMBIE;      /* now definitely off its stack */
        else
            __sync_bool_compare_and_swap(&prev->state, TASK_LEAVING, TASK_READY);
        cpu->prev_task = NULL;
    }

    struct task *curr = cpu->current_task;

    /* Save the current task's context. Do NOT mark it READY yet: until this
     * CPU has actually switched stacks, another CPU must not resume it. */
    if (curr->state == TASK_RUNNING) {
        curr->rsp = current_rsp;
        curr->ticks++;
        if (curr->uses_fs) curr->fs_base = rdmsr_fs_base();
    }
    
    cpu->scheduler_tick++;
    total_ticks++;
    spin_unlock_irqrestore(&scheduler_lock, sf); // Per-CPU queues have their own locks

    /* Priority Scheduling: pick the highest-priority ready task from the local
     * run queue and CLAIM it atomically (READY -> RUNNING) while holding the
     * queue lock. Without the claim two CPUs can select the same task and run
     * it on two stacks. */
    struct task *best_task = NULL;
    int best_pos = -1;

    uint64_t rqf = spin_lock_irqsave(&cpu->rq_lock);
    for (int attempt = 0; attempt < 4 && !best_task; attempt++) {
        enum task_priority highest_prio = PRIO_IDLE - 1;
        best_pos = -1;
        for (int i = 0; i < cpu->rq_count; i++) {
            int t_idx = cpu->rq[i];
            if (t_idx < 0 || t_idx >= MAX_TASKS) continue;
            struct task *t = &tasks[t_idx];
            bool ready = (t == curr) ? (t->state == TASK_RUNNING)
                                     : (t->state == TASK_READY);
            if (ready && (best_pos < 0 || t->priority > highest_prio)) {
                best_pos = i;
                highest_prio = t->priority;
            }
        }
        if (best_pos < 0) break;
        struct task *cand = &tasks[cpu->rq[best_pos]];
        if (cand == curr) {
            best_task = curr;
            break;
        }
        if (__sync_bool_compare_and_swap(&cand->state, TASK_READY, TASK_RUNNING))
            best_task = cand;
    }

    /* Rotate the selected task to the back. Without this, rq[0] wins every
       timer tick and same-priority tasks can starve indefinitely. */
    if (best_pos >= 0 && cpu->rq_count > 1) {
        int selected = cpu->rq[best_pos];
        for (int i = best_pos; i < cpu->rq_count - 1; ++i) {
            cpu->rq[i] = cpu->rq[i + 1];
        }
        cpu->rq[cpu->rq_count - 1] = selected;
    }
    spin_unlock_irqrestore(&cpu->rq_lock, rqf);

    /* Phase 5: Work Stealing if local queue has no ready tasks */
    if (best_task == NULL) {
        int n_cpus = get_cpu_count();
        for (int c = 0; c < n_cpus; c++) {
            struct cpu_local *other = get_cpu(c);
            if (other == cpu) continue;
            
            if (other->rq_lock.lock == 0) { // Quick check before spinning
                uint64_t of = spin_lock_irqsave(&other->rq_lock);
                for (int i = 0; i < other->rq_count; i++) {
                    int t_idx = other->rq[i];
                    /* The main/desktop thread stays on the BSP: legacy IRQs
                     * (PIT, input, GPU completion) are routed there. */
                    if (t_idx == 0) continue;
                    if (tasks[t_idx].state == TASK_READY &&
                        !task_running_elsewhere(&tasks[t_idx]) &&
                        __sync_bool_compare_and_swap(&tasks[t_idx].state,
                                                     TASK_READY, TASK_RUNNING)) {
                        // Steal it!
                        best_task = &tasks[t_idx];
                        // Remove from other
                        for (int j = i; j < other->rq_count - 1; j++) {
                            other->rq[j] = other->rq[j+1];
                        }
                        other->rq_count--;
                        break;
                    }
                }
                spin_unlock_irqrestore(&other->rq_lock, of);
            }
            if (best_task) {
                // Add to our own queue
                uint64_t rf = spin_lock_irqsave(&cpu->rq_lock);
                if (cpu->rq_count < 32) {
                    cpu->rq[cpu->rq_count++] = (int)(best_task - tasks);
                }
                spin_unlock_irqrestore(&cpu->rq_lock, rf);
                break;
            }
        }
    }

    /* If no tasks are ready anywhere, pick the idle task (atomically). */
    if (best_task == NULL) {
        struct task *idle = cpu->idle_task;
        if (idle) {
            if (idle == curr && curr->state == TASK_RUNNING)
                best_task = idle;
            else if (__sync_bool_compare_and_swap(&idle->state, TASK_READY, TASK_RUNNING))
                best_task = idle;
        }
        if (best_task == NULL) return current_rsp;
    }

    /* Nothing to switch to: stay on the current stack. */
    if (best_task == curr) return current_rsp;

    /* Hand off: the current task stays LEAVING until this CPU has left its
     * stack (released at the start of the next tick). */
    __sync_bool_compare_and_swap(&curr->state, TASK_RUNNING, TASK_LEAVING);
    cpu->prev_task = curr;
    cpu->current_task = best_task;
    
    uint64_t current_cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(current_cr3));
    if (current_cr3 != best_task->cr3) {
        __asm__ volatile("mov %0, %%cr3" : : "r"(best_task->cr3));
    }
    
    /* Update TSS for ring 3 interrupts (kernel_main has no heap stack). */
    extern void gdt_set_tss_rsp0(uint64_t rsp0);
    if (best_task->stack_base)
        gdt_set_tss_rsp0(best_task->stack_base + TASK_STACK_SIZE);

    /* Only touches the MSR once some task has asked for a private FS base. */
    if (fs_users && (best_task->uses_fs || curr->uses_fs))
        wrmsr_fs_base(best_task->uses_fs ? best_task->fs_base : 0);

    return best_task->rsp;
}

const char *scheduler_get_current_name(void) {
    struct task *t = current_task();
    if (t) {
        return t->name;
    }
    return "kernel";
}

int scheduler_get_task_cpu_usage(int index) {
    if (index < 0 || index >= MAX_TASKS || total_ticks == 0) return 0;
    if (tasks[index].state == TASK_DEAD) return 0;
    return (tasks[index].ticks * 100) / total_ticks;
}

/* File Descriptor Management API for Syscalls */
int scheduler_allocate_fd(struct vfs_node *node) {
    struct task *t = current_task();
    if (!t) return -1;
    
    uint64_t sf = spin_lock_irqsave(&scheduler_lock);
    // Reserve 0, 1, 2 for stdin, stdout, stderr
    for (int i = 3; i < MAX_FDS; i++) {
        if (t->fds[i] == NULL) {
            struct file_descriptor *fd_obj = (struct file_descriptor *)kmalloc(sizeof(struct file_descriptor));
            if (!fd_obj) { spin_unlock_irqrestore(&scheduler_lock, sf); return -1; }
            fd_obj->node = node;
            fd_obj->offset = 0;
            fd_obj->flags = 0;
            t->fds[i] = fd_obj;
            spin_unlock_irqrestore(&scheduler_lock, sf);
            return i;
        }
    }
    spin_unlock_irqrestore(&scheduler_lock, sf);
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
    
    uint64_t sf = spin_lock_irqsave(&scheduler_lock);
    if (t->fds[fd]) {
        kfree(t->fds[fd]);
        t->fds[fd] = NULL;
    }
    spin_unlock_irqrestore(&scheduler_lock, sf);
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
                    *state = (tasks[i].state == TASK_LEAVING) ? TASK_READY
                                                              : (int)tasks[i].state;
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
    
    uint64_t current_total = cpu->scheduler_tick;
    uint64_t current_idle = cpu->idle_task->ticks;
    
    if (current_total > last_total[core_id] && (current_total - last_total[core_id]) >= 10) {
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

    uint64_t sf = spin_lock_irqsave(&scheduler_lock);
    struct task *t = cpu->current_task;
    if (!t->cr3) {
        spin_unlock_irqrestore(&scheduler_lock, sf);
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
        spin_unlock_irqrestore(&scheduler_lock, sf);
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
        spin_unlock_irqrestore(&scheduler_lock, sf);
        return 0;
    }

    if (auto_address) t->heap_end = req_addr + rounded_length;
    spin_unlock_irqrestore(&scheduler_lock, sf);
    return req_addr;
}

bool task_kill(int task_id) {
    if (task_id <= 1) return false;
    uint64_t sf = spin_lock_irqsave(&scheduler_lock);
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state != TASK_DEAD && tasks[i].state != TASK_ZOMBIE &&
            tasks[i].task_id == task_id) {
            if (tasks[i].state == TASK_RUNNING || tasks[i].state == TASK_LEAVING) {
                tasks[i].exiting = true;
                tasks[i].state = TASK_LEAVING;
            } else {
                tasks[i].state = TASK_ZOMBIE;
            }
            spin_unlock_irqrestore(&scheduler_lock, sf);
            return true;
        }
    }
    spin_unlock_irqrestore(&scheduler_lock, sf);
    return false;
}
