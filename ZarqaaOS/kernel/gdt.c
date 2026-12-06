/*
 * Zarqaa OS 0.1 - Global Descriptor Table
 * Creator: Abdelhak Chabbi
 *
 * One TSS per CPU: x86-64 needs a per-CPU RSP0 for ring3->ring0 transitions,
 * and a per-CPU IST stack so a double fault never runs on a corrupted stack.
 */

#include "kernel/gdt.h"
#include "kernel/cpu_local.h"

struct __attribute__((packed)) GDTEntry {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_mid;
    uint8_t  access;
    uint8_t  granularity;
    uint8_t  base_high;
};

struct __attribute__((packed)) GDTR {
    uint16_t limit;
    uint64_t base;
};

struct __attribute__((packed)) TSS {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist1, ist2, ist3, ist4, ist5, ist6, ist7;
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iopb_offset;
};

#define GDT_FIXED 5                       /* null, kcode, kdata, udata, ucode */
#define TSS_SELECTOR_BASE 0x28            /* (GDT_FIXED * 8) */

static struct GDTEntry gdt[GDT_FIXED + 2 * MAX_CPUS];
static struct GDTR gdtr;
static struct TSS tss[MAX_CPUS];
static uint8_t df_stack[MAX_CPUS][4096] __attribute__((aligned(16)));
static uint32_t next_tss = 1;             /* 0 belongs to the BSP */

void gdt_set_tss_rsp0(uint64_t rsp0) {
    struct cpu_local *c = cpu_current();
    uint32_t idx = (c && c->tss_index < MAX_CPUS) ? c->tss_index : 0;
    tss[idx].rsp0 = rsp0;
}

static void gdt_set_tss_desc(int idx) {
    uint64_t base = (uint64_t)&tss[idx];
    uint32_t limit = sizeof(struct TSS) - 1;
    int g = GDT_FIXED + idx * 2;
    gdt[g] = (struct GDTEntry){
        .limit_low = limit & 0xFFFF,
        .base_low = base & 0xFFFF,
        .base_mid = (base >> 16) & 0xFF,
        .access = 0x89, /* present, ring 0, 64-bit available TSS */
        .granularity = (limit >> 16) & 0x0F,
        .base_high = (base >> 24) & 0xFF
    };
    gdt[g + 1] = (struct GDTEntry){
        .limit_low = (base >> 32) & 0xFFFF,
        .base_low = (base >> 48) & 0xFFFF,
        .base_mid = 0, .access = 0, .granularity = 0, .base_high = 0
    };
}

void gdt_init(void) {
    /* 0: Null descriptor */
    gdt[0] = (struct GDTEntry){0, 0, 0, 0x00, 0x00, 0};

    /* 1: Kernel Code (0x08) */
    gdt[1] = (struct GDTEntry){0xFFFF, 0, 0, 0x9A, 0x20, 0};

    /* 2: Kernel Data (0x10) */
    gdt[2] = (struct GDTEntry){0xFFFF, 0, 0, 0x92, 0x00, 0};

    /* 3: User Data (0x18) */
    gdt[3] = (struct GDTEntry){0xFFFF, 0, 0, 0xF2, 0x00, 0};

    /* 4: User Code (0x20) */
    gdt[4] = (struct GDTEntry){0xFFFF, 0, 0, 0xFA, 0x20, 0};

    /* 5..: one 16-byte TSS descriptor per CPU, each with its own IST1 stack. */
    for (int i = 0; i < MAX_CPUS; i++) {
        tss[i].iopb_offset = sizeof(struct TSS);
        tss[i].ist1 = (uint64_t)&df_stack[i][4096];
        gdt_set_tss_desc(i);
    }

    gdtr.limit = sizeof(gdt) - 1;
    gdtr.base = (uint64_t)&gdt;

    __asm__ volatile("lgdt %0" : : "m"(gdtr));

    __asm__ volatile(
        "push $0x08\n"
        "lea 1f(%%rip), %%rax\n"
        "push %%rax\n"
        "lretq\n"
        "1:\n"
        "mov $0x10, %%ax\n"
        "mov %%ax, %%ds\n"
        "mov %%ax, %%es\n"
        "mov %%ax, %%ss\n"
        "mov $0x00, %%ax\n"
        "mov %%ax, %%fs\n"
        "mov %%ax, %%gs\n"
        ::: "rax", "memory"
    );

    /* BSP always owns TSS 0; do not touch cpu_current() here (GS_BASE is not
     * set up until smp_init runs). */
    __asm__ volatile("ltr %0" : : "r"((uint16_t)TSS_SELECTOR_BASE));
}

/* Reload GDTR/segments without touching the TSS (re-ltr of a busy TSS #GPs). */
void gdt_reload(void) {
    __asm__ volatile("lgdt %0" : : "m"(gdtr));
    __asm__ volatile(
        "push $0x08\n"
        "lea 1f(%%rip), %%rax\n"
        "push %%rax\n"
        "lretq\n"
        "1:\n"
        "mov $0x10, %%ax\n"
        "mov %%ax, %%ds\n"
        "mov %%ax, %%es\n"
        "mov %%ax, %%ss\n"
        "mov $0x00, %%ax\n"
        "mov %%ax, %%fs\n"
        "mov %%ax, %%gs\n"
        ::: "rax", "memory"
    );
}

void gdt_reload_ap(void) {
    __asm__ volatile("lgdt %0" : : "m"(gdtr));
    __asm__ volatile(
        "push $0x08\n"
        "lea 1f(%%rip), %%rax\n"
        "push %%rax\n"
        "lretq\n"
        "1:\n"
        "mov $0x10, %%ax\n"
        "mov %%ax, %%ds\n"
        "mov %%ax, %%es\n"
        "mov %%ax, %%ss\n"
        "mov $0x00, %%ax\n"
        "mov %%ax, %%fs\n"
        "mov %%ax, %%gs\n"
        ::: "rax", "memory"
    );
    /* ltr is done by gdt_load_tss_ap(): the BSP's TSS descriptor is already
     * busy, so loading it again on an AP would raise #GP. */
}

/* Assign a fresh TSS to the calling AP and load its selector. */
void gdt_load_tss_ap(void) {
    uint32_t idx = __sync_fetch_and_add(&next_tss, 1);
    if (idx >= MAX_CPUS) {
        for (;;) __asm__ volatile("cli; hlt");
    }
    struct cpu_local *c = cpu_current();
    if (c) c->tss_index = idx;
    __asm__ volatile("ltr %0" : : "r"((uint16_t)(TSS_SELECTOR_BASE + 16 * idx)));
}
