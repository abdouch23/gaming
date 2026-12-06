#include "kernel/apic.h"
#include "kernel/pic.h"
#include "kernel/pmm.h"
#include "kernel/vmm.h"
#include "kernel/early_boot_log.h"
#include "zarqaa/string.h"
#include "kernel/cpu_local.h"
#include <uacpi/uacpi.h>
#include <uacpi/tables.h>
#include <uacpi/acpi.h>

#define IA32_APIC_BASE_MSR 0x1B
#define IA32_APIC_BASE_MSR_ENABLE 0x800

/* LAPIC Registers (offsets) */
#define LAPIC_ID         0x020
#define LAPIC_VER        0x030
#define LAPIC_TPR        0x080
#define LAPIC_EOI        0x0B0
#define LAPIC_SVR        0x0F0
#define LAPIC_SPURIOUS   0xFF
#define LAPIC_TIMER      0x320
#define LAPIC_LINT0      0x350
#define LAPIC_LINT1      0x360
#define LAPIC_TIMER_INIT 0x380
#define LAPIC_TIMER_CUR  0x390
#define LAPIC_TIMER_DIV  0x3E0
#define LAPIC_ICR_LOW    0x300
#define LAPIC_ICR_HIGH   0x310

static uint64_t lapic_base_phys = 0;
static uint8_t *lapic_base_virt = NULL;

static uint64_t ioapic_base_phys = 0;
static uint8_t *ioapic_base_virt = NULL;

static uint32_t iso_gsi[16];
static uint16_t iso_flags[16];

static void lapic_write(uint32_t reg, uint32_t val) {
    if (!lapic_base_virt) return;
    volatile uint32_t *ptr = (volatile uint32_t *)(lapic_base_virt + reg);
    *ptr = val;
}

static uint32_t lapic_read(uint32_t reg) {
    if (!lapic_base_virt) return 0;
    volatile uint32_t *ptr = (volatile uint32_t *)(lapic_base_virt + reg);
    return *ptr;
}

static void ioapic_write(uint32_t reg, uint32_t val) {
    if (!ioapic_base_virt) return;
    volatile uint32_t *ioreg = (volatile uint32_t *)(ioapic_base_virt + 0x00);
    volatile uint32_t *iodat = (volatile uint32_t *)(ioapic_base_virt + 0x10);
    *ioreg = reg;
    *iodat = val;
}

static uint32_t ioapic_read(uint32_t reg) {
    if (!ioapic_base_virt) return 0;
    volatile uint32_t *ioreg = (volatile uint32_t *)(ioapic_base_virt + 0x00);
    volatile uint32_t *iodat = (volatile uint32_t *)(ioapic_base_virt + 0x10);
    *ioreg = reg;
    return *iodat;
}

void lapic_eoi(void) {
    lapic_write(LAPIC_EOI, 0);
}

uint32_t lapic_id(void) {
    return lapic_read(LAPIC_ID) >> 24;
}

void apic_send_ipi(uint32_t apic_id, uint8_t vector) {
    lapic_write(LAPIC_ICR_HIGH, (apic_id << 24));
    lapic_write(LAPIC_ICR_LOW, vector | 0x4000); // 0x4000 = Assert, Fixed delivery
}

void apic_broadcast_ipi(uint8_t vector, bool exclude_self) {
    uint32_t shorthand = exclude_self ? 0xC0000 : 0x80000;
    lapic_write(LAPIC_ICR_LOW, vector | shorthand | 0x4000);
}

void lapic_init(void) {
    uint64_t base = rdmsr(IA32_APIC_BASE_MSR);
    /* Enable LAPIC globally if not enabled */
    if (!(base & IA32_APIC_BASE_MSR_ENABLE)) {
        wrmsr(IA32_APIC_BASE_MSR, base | IA32_APIC_BASE_MSR_ENABLE);
        base = rdmsr(IA32_APIC_BASE_MSR);
    }

    if (lapic_base_phys == 0) {
        lapic_base_phys = base & 0xFFFFF000;
    }
    
    /* LAPIC is MMIO — must explicitly map it (not covered by HHDM) */
    extern uint64_t hhdm_offset;
    extern uint64_t *kernel_pml4;
    lapic_base_virt = (uint8_t *)(lapic_base_phys + hhdm_offset);
    vmm_map_mmio(kernel_pml4, (uint64_t)lapic_base_virt, lapic_base_phys,
                 PTE_PRESENT | PTE_WRITABLE | PTE_CACHE_DISABLE);

    /* Enable Local APIC (Software Enable) and set spurious vector */
    lapic_write(LAPIC_SVR, LAPIC_SPURIOUS | 0x100);

    /* Setup LINT0 as ExtINT to preserve legacy PIC routing just in case */
    lapic_write(LAPIC_LINT0, 0x0700);
    /* Setup LINT1 as NMI */
    lapic_write(LAPIC_LINT1, 0x0400);
    
    /* Clear Task Priority Register to accept all interrupts */
    lapic_write(LAPIC_TPR, 0);
    
    /* Acknowledge any outstanding interrupts */
    lapic_eoi();
}

static uacpi_iteration_decision parse_madt_entry(void *ctx, struct acpi_entry_hdr *hdr) {
    (void)ctx;
    
    if (hdr->type == ACPI_MADT_ENTRY_TYPE_IOAPIC) {
        struct acpi_madt_ioapic *ioapic = (struct acpi_madt_ioapic *)hdr;
        if (ioapic_base_phys == 0) { // Only grab the first one for basic routing
            ioapic_base_phys = ioapic->address;
        }
    } else if (hdr->type == ACPI_MADT_ENTRY_TYPE_INTERRUPT_SOURCE_OVERRIDE) {
        struct acpi_madt_interrupt_source_override *iso = (struct acpi_madt_interrupt_source_override *)hdr;
        if (iso->source < 16) {
            iso_gsi[iso->source] = iso->gsi;
            iso_flags[iso->source] = iso->flags;
        }
    }
    return UACPI_ITERATION_DECISION_CONTINUE;
}

static void ioapic_set_entry(uint8_t gsi, uint8_t vector, uint16_t flags, uint32_t apic_id) {
    uint32_t low_index = 0x10 + gsi * 2;
    uint32_t high_index = 0x10 + gsi * 2 + 1;

    /* Start UNMASKED so IRQs fire immediately when apic_init is done */
    uint32_t low = vector; // NOT masked
    
    // Polarity
    if ((flags & 3) == 3) low |= (1 << 13); // Active Low
    else if ((flags & 3) == 1) low |= (0 << 13); // Active High
    
    // Trigger Mode
    if (((flags >> 2) & 3) == 3) low |= (1 << 15); // Level Triggered
    else if (((flags >> 2) & 3) == 1) low |= (0 << 15); // Edge Triggered

    ioapic_write(low_index, low);
    ioapic_write(high_index, apic_id << 24);
}

/* Index/data window is shared by all CPUs (and by interrupt handlers): RMW under a lock. */
static spinlock_t ioapic_lock = SPINLOCK_INIT;

void ioapic_unmask(uint8_t irq) {
    if (!ioapic_base_virt || irq >= 16) return;
    uint32_t gsi = iso_gsi[irq];
    uint32_t low_index = 0x10 + gsi * 2;
    uint64_t f = spin_lock_irqsave(&ioapic_lock);
    uint32_t low = ioapic_read(low_index);
    low &= ~(1 << 16); // Clear mask bit
    ioapic_write(low_index, low);
    spin_unlock_irqrestore(&ioapic_lock, f);
}

void ioapic_mask(uint8_t irq) {
    if (!ioapic_base_virt || irq >= 16) return;
    uint32_t gsi = iso_gsi[irq];
    uint32_t low_index = 0x10 + gsi * 2;
    uint64_t f = spin_lock_irqsave(&ioapic_lock);
    uint32_t low = ioapic_read(low_index);
    low |= (1 << 16); // Set mask bit
    ioapic_write(low_index, low);
    spin_unlock_irqrestore(&ioapic_lock, f);
}

void apic_init(void) {
    kprintf("[APIC] Initializing Advanced Programmable Interrupt Controller...\n");
    
    /* 1. Disable the 8259 PIC completely */
    pic_mask_all();
    for (int i = 0; i < 16; i++) {
        iso_gsi[i] = i;
        iso_flags[i] = 0; // Conforming
    }

    /* 1. Disable legacy PIC (8259A) since we are using APIC */
    extern void pic_mask_all(void);
    pic_mask_all();

    /* 2. Find LAPIC and IOAPIC bases from ACPI MADT */
    uacpi_table tbl;
    if (uacpi_table_find_by_signature(ACPI_MADT_SIGNATURE, &tbl) == UACPI_STATUS_OK) {
        struct acpi_madt *madt = (struct acpi_madt *)tbl.hdr;
        lapic_base_phys = madt->local_interrupt_controller_address;
        
        uacpi_for_each_subtable(tbl.hdr, sizeof(struct acpi_madt), parse_madt_entry, NULL);
        uacpi_table_unref(&tbl);
    }
    
    /* 4. Initialize LAPIC on BSP */
    lapic_init();
    
    /* 5. IOAPIC routing with ISOs and round-robin distribution */
    if (ioapic_base_phys != 0) {
        extern uint64_t hhdm_offset;
        extern uint64_t *kernel_pml4;
        ioapic_base_virt = (uint8_t *)(ioapic_base_phys + hhdm_offset);
        
        /* IOAPIC is MMIO — must explicitly map it */
        vmm_map_mmio(kernel_pml4, (uint64_t)ioapic_base_virt, ioapic_base_phys,
                     PTE_PRESENT | PTE_WRITABLE | PTE_CACHE_DISABLE);
        
        /* Route all legacy ISA IRQs (0-15) directly to the Bootstrap Processor (BSP)
         * to ensure timer ticks and input interrupts wake the main kernel loop. */
        uint32_t bsp_apic_id = lapic_id();
        
        for (int irq = 0; irq <= 15; irq++) {
            if (irq == 2) continue; // Skip cascade
            
            uint32_t gsi = iso_gsi[irq];
            uint16_t flags = iso_flags[irq];
            
            ioapic_set_entry(gsi, 32 + irq, flags, bsp_apic_id);
        }
    }
    
    /* Ensure critical hardware IRQs are unmasked:
     * IRQ 0 = PIT Timer (drives scheduler, timekeeping, frame pacing)
     * IRQ 1 = Keyboard (PS/2 / USB Legacy)
     * IRQ 12 = Mouse / Trackpad (PS/2 / USB Legacy)
     */
    extern void *get_irq_handler(uint8_t irq);
    for (int irq = 0; irq < 16; irq++) {
        if (irq == 2) continue; // Skip cascade
        if (irq == 0 || irq == 1 || irq == 12 || get_irq_handler(irq) != 0) {
            ioapic_unmask(irq);
        } else {
            ioapic_mask(irq);
        }
    }

    kprintf("[APIC] LAPIC and IOAPIC initialized. IRQs routed to BSP.\n");
}

/* ── Per-CPU LAPIC timer (vector 48) ─────────────────────────────────────
 * The PIT stays the system timebase; this timer only drives scheduling on
 * application processors (and is available to the BSP too). */
static volatile uint32_t lapic_ticks_per_10ms = 0;
volatile int g_lapic_timer_calibrated = 0;
volatile uint64_t g_sched_cyc_per_ms = 0;
volatile uint64_t g_uptime_base_ms = 0, g_uptime_base_tsc = 0;   /* TSC cycles per ms, measured against the PIT */

static inline uint64_t apic_rdtsc(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}


/* BSP only. Requires interrupts enabled and pit_get_ms() advancing. */
void lapic_timer_calibrate(void) {
    extern uint32_t pit_get_ms(void);
    if (!lapic_base_virt) {
        kprintf("[APIC] LAPIC timer calibration skipped (no LAPIC).\n");
        return;
    }

    lapic_write(LAPIC_TIMER_DIV, 0x3);        /* divide by 16 */
    lapic_write(LAPIC_TIMER, 0x10000 | 48);   /* masked, one-shot */

    uint32_t t0 = pit_get_ms();
    while (pit_get_ms() == t0) __asm__ volatile("pause");

    t0 = pit_get_ms();
    uint64_t tsc0 = apic_rdtsc();
    lapic_write(LAPIC_TIMER_INIT, 0xFFFFFFFFu);
    while ((uint32_t)(pit_get_ms() - t0) < 100) __asm__ volatile("pause");

    uint32_t elapsed = 0xFFFFFFFFu - lapic_read(LAPIC_TIMER_CUR);
    (void)tsc0;

    /* TSC rate: under emulation the PIT can lose ticks when the host is busy,
     * which only ever makes a window look longer, so take the minimum of
     * several short windows. */
    uint64_t best = 0;
    for (int i = 0; i < 6; i++) {
        uint32_t w0 = pit_get_ms();
        while (pit_get_ms() == w0) __asm__ volatile("pause");
        w0 = pit_get_ms();
        uint64_t a = apic_rdtsc();
        while ((uint32_t)(pit_get_ms() - w0) < 10) __asm__ volatile("pause");
        uint32_t dms = pit_get_ms() - w0;
        uint64_t per = (apic_rdtsc() - a) / (dms ? dms : 10);
        if (!best || per < best) best = per;
    }
    g_uptime_base_ms = pit_get_ms();
    g_uptime_base_tsc = apic_rdtsc();
    g_sched_cyc_per_ms = best;
    lapic_write(LAPIC_TIMER_INIT, 0);

    uint32_t per10 = elapsed / 10;
    if (per10 < 100) per10 = 1000;            /* implausible: safe fallback */
    lapic_ticks_per_10ms = per10;
    __sync_synchronize();
    g_lapic_timer_calibrated = 1;
    kprintf("[APIC] LAPIC timer calibrated: %u ticks/10ms\n", per10);
}

/* Every AP calls this: wait for the BSP calibration, then park the timer in
 * one-shot mode. The scheduler arms it per slice (lapic_timer_arm_us) and
 * leaves it disarmed while the CPU is idle, so idle CPUs are never woken by a
 * periodic tick; they are woken by reschedule IPIs (vector 48) instead. */
void lapic_timer_start_ap(void) {
    if (!lapic_base_virt) return;
    while (!g_lapic_timer_calibrated) __asm__ volatile("pause");
    lapic_write(LAPIC_TIMER_DIV, 0x3);
    lapic_write(LAPIC_TIMER, 48);             /* one-shot, unmasked, vector 48 */
    lapic_write(LAPIC_TIMER_INIT, 0);
}

void lapic_timer_arm_us(uint32_t us) {
    if (!lapic_base_virt) return;
    uint64_t cnt = ((uint64_t)lapic_ticks_per_10ms * us) / 10000u;
    if (cnt == 0) cnt = 1;
    if (cnt > 0xFFFFFFFFu) cnt = 0xFFFFFFFFu;
    lapic_write(LAPIC_TIMER_INIT, (uint32_t)cnt);
}

void lapic_timer_disarm(void) {
    if (!lapic_base_virt) return;
    lapic_write(LAPIC_TIMER_INIT, 0);
}

/* IPIs are two register writes: keep them atomic against an IRQ that sends one. */
void apic_send_ipi_safe(uint32_t apic_id, uint8_t vector) {
    uint64_t fl;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(fl) : : "memory");
    apic_send_ipi(apic_id, vector);
    if (fl & 0x200) __asm__ volatile("sti" : : : "memory");
}

void lapic_timer_init(void) { /* kept for main.c; real work is lapic_timer_calibrate() */ }
