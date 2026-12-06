#include "kernel/cpu_local.h"
#include "kernel/heap.h"
#include "zarqaa/string.h"
#include "zarqaa/types.h"

#define IA32_GS_BASE 0xC0000101
#define IA32_KERNEL_GS_BASE 0xC0000102

/* Set once the BSP's GS base points at its cpu_local: interrupt code may use cpu_current() from then on. */
volatile int g_cpu_local_ready = 0;
static struct cpu_local *cpus[MAX_CPUS];
static int num_cpus = 0;
static bool nx_enabled = false;

struct cpu_local *get_cpu(int index) {
    if (index >= 0 && index < num_cpus) {
        return cpus[index];
    }
    return NULL;
}

int get_cpu_count(void) {
    return num_cpus;
}

static spinlock_t cpu_local_lock = {0};

bool cpu_enable_nx(void) {
    uint32_t eax = 0x80000000U, ebx = 0, ecx = 0, edx = 0;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx));
    if (eax < 0x80000001U) return false;

    eax = 0x80000001U;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx));
    if ((edx & (1U << 20)) == 0) return false; /* CPUID.NX */

    uint64_t efer = rdmsr(0xC0000080U); /* IA32_EFER */
    wrmsr(0xC0000080U, efer | (1ULL << 11)); /* EFER.NXE */
    nx_enabled = true;
    return true;
}

bool cpu_nx_enabled(void) {
    return nx_enabled;
}

void cpu_local_init(uint32_t cpu_id) {
    /* Allocate per-CPU structure */
    /* gs is not valid yet on an AP, so this allocation must not be charged to a task. */
    struct cpu_local *local = kmalloc_unaccounted(sizeof(struct cpu_local));
    if (!local) panic("cpu_local_init: out of memory");
    memset(local, 0, sizeof(struct cpu_local));
    
    local->self = local;
    local->cpu_id = cpu_id;
    local->rq_lock.lock = 0; // Initialize spinlock
    
    spin_lock(&cpu_local_lock);
    for (int i = 0; i < num_cpus; ++i) {
        if (cpus[i] && cpus[i]->cpu_id == cpu_id) {
            spin_unlock(&cpu_local_lock);
            kfree(local);
            panic("cpu_local_init: duplicate CPU identifier");
        }
    }
    if (num_cpus >= MAX_CPUS) {
        spin_unlock(&cpu_local_lock);
        kfree(local);
        panic("cpu_local_init: MAX_CPUS exceeded");
    }
    local->index = (uint32_t)num_cpus;
    cpus[num_cpus++] = local;
    spin_unlock(&cpu_local_lock);
    
    /* Write to GS_BASE MSR to set up the per-CPU pointer */
    wrmsr(IA32_GS_BASE, (uint64_t)local);
    /* Also write KERNEL_GS_BASE just in case we use swapgs later */
    wrmsr(IA32_KERNEL_GS_BASE, (uint64_t)local);
    __sync_synchronize();
    g_cpu_local_ready = 1;
}
