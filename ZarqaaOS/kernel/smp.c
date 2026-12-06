/*
 * Zarqaa OS - Symmetric Multiprocessing (SMP) Initialization
 * 
 * Phase 1: Bring all Application Processors (APs) online.
 */

#include "kernel/smp.h"
#include "kernel/cpu_local.h"
#include "limine.h"
#include "zarqaa/types.h"
#include "kernel/pmm.h"
#include "kernel/early_boot_log.h"
#include "zarqaa/string.h"

extern uint64_t hhdm_offset;

/* Limine SMP request (must be in .limine_requests section) */
__attribute__((used, section(".limine_requests")))
static volatile struct limine_smp_request smp_request = {
    .id = LIMINE_SMP_REQUEST,
    .revision = 0,
    .response = NULL,
    .flags = LIMINE_SMP_X2APIC
};

/**
 * @brief AP entry point
 * 
 * This is where Limine jumps all secondary CPU cores.
 * We must not return from this function.
 */
#ifdef ZARQAA_ENABLE_EXPERIMENTAL_SMP
static void ap_start(struct limine_smp_info *info) {
    /* SSE/FPU state is per-CPU: without this the first SSE instruction on an
     * AP raises #UD (CR0.EM set / CR4.OSFXSR clear). */
    extern void cpu_init_fpu(void);
    cpu_init_fpu();
    (void)cpu_enable_nx();
    /* Load Kernel GDT and IDT for this AP so it can handle interrupts */
    extern void gdt_reload_ap(void);
    extern void idt_reload(void);
    gdt_reload_ap();
    idt_reload();

    /* Initialize per-CPU data for AP (MUST BE AFTER gdt_reload_ap because mov to gs clears GS_BASE!) */
    cpu_local_init(info->lapic_id);

    /* Give this CPU its own TSS (RSP0 + double-fault IST). */
    extern void gdt_load_tss_ap(void);
    gdt_load_tss_ap();
    
    /* Initialize LAPIC for this CPU core */
    extern void lapic_init(void);
    lapic_init();
    
    /* Setup scheduler idle task for this AP */
    extern void scheduler_ap_setup(void);
    scheduler_ap_setup();

    /* Start this CPU's periodic scheduler tick and mark it scheduling-ready. */
    extern void lapic_timer_start_ap(void);
    lapic_timer_start_ap();
    cpu_current()->sched_ready = 1;

    /* Print that this CPU is online */
    kprintf("[SMP] CPU %u online\n", info->lapic_id);
    
    /* Enable interrupts and halt. The timer will trigger scheduling. */
    while (1) {
        __asm__ volatile("sti; hlt");
    }
}
#endif

/**
 * @brief Initialize SMP subsystem
 */
void smp_init(void) {
#ifndef ZARQAA_ENABLE_EXPERIMENTAL_SMP
    if (smp_request.response == NULL) {
        cpu_local_init(0);
        kprintf("[SMP] Bootloader SMP data unavailable; running single-core.\n");
        return;
    }
    uint64_t bsp_id = smp_request.response->bsp_lapic_id;
    cpu_local_init((uint32_t)bsp_id);
    kprintf("[SMP] Single-core safety mode: AP startup disabled until per-CPU TSS and scheduler support are complete.\n");
    return;
#else
    if (smp_request.response == NULL) {
        cpu_local_init(0);
        kprintf("[SMP] Bootloader did not provide SMP info; BSP registered as CPU 0.\n");
        return;
    }
    
    uint64_t cpu_count = smp_request.response->cpu_count;
    kprintf("[SMP] Found %lu CPUs.\n", (unsigned long)cpu_count);

    for (uint64_t i = 0; i < cpu_count; i++) {
        struct limine_smp_info *cpu = smp_request.response->cpus[i];
        
        /* The Bootstrap Processor (BSP) is already running this code, skip it */
        if (cpu->lapic_id == smp_request.response->bsp_lapic_id) {
            kprintf("[SMP] CPU %u is the BSP.\n", cpu->lapic_id);
            /* Initialize per-CPU data for the BSP */
            cpu_local_init(cpu->lapic_id);
            continue;
        }
        
        /* For APs, we tell Limine where to jump to start executing kernel code */
        cpu->goto_address = ap_start;
    }
    
    kprintf("[SMP] All APs have been signaled to start.\n");
#endif
}
