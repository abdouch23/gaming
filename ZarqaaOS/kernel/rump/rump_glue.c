/*
 * Zarqaa OS - NetBSD rump kernel glue (optional, build with RUMP=1)
 *
 * Runs NetBSD's rump kernel (from rumprun's prebuilt archives) inside ONE
 * Zarqaa kernel task. rumprun's bmk scheduler (libbmk_core) provides the
 * cooperative threads, libbmk_rumpuser provides the rumpuser hypercalls; this
 * file supplies the small platform hook set they need plus the PCI/DMA/IRQ
 * hypercalls of rump's PCI layer.
 *
 * Interrupts: the Zarqaa ISR only records that a line fired. A bmk thread then
 * runs the rump handlers in thread context. That thread also polls every
 * RUMP_POLL_NS because PCI INTx routing is not guaranteed on every machine.
 *
 * Only devices in rump_pci_allow[] are visible to rump, so it cannot touch
 * hardware that a native Zarqaa driver owns.
 */

#include "zarqaa/types.h"
#include "kernel/pci.h"
#include "kernel/pmm.h"
#include "kernel/vmm.h"
#include "kernel/irq.h"
#include "kernel/scheduler.h"
#include "kernel/spinlock.h"
#include "kernel/heap.h"

extern uint64_t hhdm_offset;
extern uint64_t *kernel_pml4;
extern uint32_t pit_get_ms(void);
extern void ioapic_mask(uint8_t irq);
extern void ioapic_unmask(uint8_t irq);

/* ---- rumprun bmk / rump symbols (kept local: bmk headers clash with kernel ones) ---- */
typedef int64_t bmk_time_t;
struct bmk_thread;
struct bmk_tcb { unsigned long sp, ip, tp, tpsize; };

extern unsigned long bmk_memsize;
extern int bmk_core_init(unsigned long);
extern void bmk_pgalloc_loadmem(unsigned long, unsigned long);
extern void bmk_printf_init(void (*)(int), void (*)(void));
extern void bmk_sched_init(void);
extern void bmk_sched_startmain(void (*)(void *), void *) __attribute__((noreturn));
extern struct bmk_thread *bmk_sched_create(const char *, void *, int, void (*)(void *), void *, void *, unsigned long);
extern void bmk_sched_wake(struct bmk_thread *);
extern void bmk_sched_blockprepare(void);
extern void bmk_sched_blockprepare_timeout(bmk_time_t);
extern int bmk_sched_block(void);

struct rumpuser_hyperup {
    void (*hyp_schedule)(void);
    void (*hyp_unschedule)(void);
    void (*hyp_backend_unschedule)(int, int *, void *);
    void (*hyp_backend_schedule)(int, void *);
    void *hyp_lwproc_switch;
    void (*hyp_lwproc_release)(void);
    void *hyp_lwproc_rfork;
    int (*hyp_lwproc_newlwp)(int);
    void *hyp_rest[11];
};
extern struct rumpuser_hyperup rumpuser__hyp;

extern int rump_init(void);
extern int rump_pub_lwproc_rfork(int);
extern int rump___sysimpl_socket30(int, int, int);
extern int rump___sysimpl_ioctl(int, unsigned long, ...);
extern int rump___sysimpl_close(int);
extern int rump_pub_netconfig_dhcp_ipv4_oneshot(const char *);
extern int rump_pub_netconfig_ipv4_ifaddr(const char *, const char *, const char *);
extern int rump_pub_netconfig_ifup(const char *);
extern int rump_pub_netconfig_ipv4_gw(const char *);

#define BMK_THREAD_STACK_PAGE_ORDER 3       /* matches rumprun's x86_64 md.h */
#define RUMP_POOL_PAGES_MAX  32768u         /* 128 MiB below 4 GiB (pcn DMA is 32-bit) */
#define RUMP_POLL_NS         10000000LL
#define BMK_MAXINTR          32

/* ---- console ---- */
static char cons_line[256];
static unsigned cons_len;

static void cons_flush(void) {
    if (cons_len) {
        cons_line[cons_len] = 0;
        kprintf("%s\n", cons_line);
        cons_len = 0;
    }
}

static void cons_putc(int c) {
    if (c == '\r') return;
    if (c == '\n') { cons_flush(); return; }
    if (cons_len >= sizeof(cons_line) - 1) cons_flush();
    cons_line[cons_len++] = (char)c;
}

/* ---- bmk platform hooks ---- */
static int spldepth;                        /* bmk code runs with IF=0 while > 0 */
static volatile uint32_t isr_pending;
static volatile uint32_t isr_masked;
static struct bmk_thread *isr_thread;

unsigned long bmk_platform_splhigh(void) {
    __asm__ volatile("cli" ::: "memory");
    spldepth++;
    return 0;
}

void bmk_platform_splx(unsigned long x) {
    (void)x;
    if (--spldepth == 0)
        __asm__ volatile("sti" ::: "memory");
}

void bmk_platform_halt(const char *msg) {
    cons_flush();
    kprintf("[RUMP] PANIC: %s\n", msg ? msg : "halted");
    for (;;)
        __asm__ volatile("sti; hlt");
}

bmk_time_t bmk_platform_cpu_clock_monotonic(void) {
    static uint32_t last_ms;
    uint32_t ms = pit_get_ms();
    if ((int32_t)(ms - last_ms) > 0) last_ms = ms;
    return (bmk_time_t)last_ms * 1000000LL;
}

bmk_time_t bmk_platform_cpu_clock_epochoffset(void) {
    return 0;
}

/* Called by the bmk scheduler with IF=0 when no thread is runnable. */
void bmk_platform_cpu_block(bmk_time_t until) {
    if (until <= bmk_platform_cpu_clock_monotonic())
        return;
    if (isr_pending) {
        if (isr_thread) bmk_sched_wake(isr_thread);
        return;
    }
    /* sti shadow: an interrupt after hlt returns control here */
    __asm__ volatile("sti; hlt; cli" ::: "memory");
}

void bmk_platform_cpu_sched_settls(struct bmk_tcb *next) {
    uint64_t tp = next->tp;
    __asm__ volatile("wrmsr" :: "c"(0xC0000100u), "a"((uint32_t)tp), "d"((uint32_t)(tp >> 32)));
}

int rumprun_platform_rumpuser_init(void) {
    return 0;
}

/* No host files or block I/O: rump's file hypercalls fail with ENOSYS (78). */
int rumpuser_open(const char *p, int f, int *fdp) { (void)p; (void)f; (void)fdp; return 78; }
int rumpuser_close(int fd) { (void)fd; return 78; }
int rumpuser_getfileinfo(const char *p, uint64_t *s, int *t) { (void)p; (void)s; (void)t; return 78; }
void rumpuser_bio(int fd, int op, void *d, size_t l, int64_t o, void *cb, void *a) {
    (void)fd; (void)op; (void)d; (void)l; (void)o; (void)cb; (void)a;
}

/* ---- interrupts ---- */
struct ih {
    int (*fun)(void *);
    void *arg;
    struct ih *next;
};
static struct ih *ih_list[BMK_MAXINTR];
static int ih_used;
static irq_handler_t ih_chain[16];
static int intrs[BMK_MAXINTR];
static volatile uint32_t intr_seen[BMK_MAXINTR];

static uint64_t rump_irq_stub(struct interrupt_frame *frame) {
    uint32_t n = (uint32_t)frame->int_no - 32;
    uint64_t rsp = 0;
    if (n < 16) {
        /* Level-triggered INTx stays asserted until the device is serviced in
         * thread context, so keep the line masked until then (no IRQ storm). */
        ioapic_mask((uint8_t)n);
        __atomic_or_fetch(&isr_masked, 1u << n, __ATOMIC_RELEASE);
        __atomic_or_fetch(&isr_pending, 1u << n, __ATOMIC_RELEASE);
        intr_seen[n]++;
        if (ih_chain[n]) rsp = ih_chain[n](frame);
    }
    return rsp;
}

static void isr_main(void *arg) {
    (void)arg;
    rumpuser__hyp.hyp_schedule();
    rumpuser__hyp.hyp_lwproc_newlwp(0);
    rumpuser__hyp.hyp_unschedule();

    for (;;) {
        uint32_t masked;
        __atomic_exchange_n(&isr_pending, 0, __ATOMIC_ACQ_REL);
        masked = __atomic_exchange_n(&isr_masked, 0, __ATOMIC_ACQ_REL);
        if (ih_used) {
            int nlocks = 1;
            rumpuser__hyp.hyp_backend_schedule(nlocks, NULL);
            for (int i = 0; i < BMK_MAXINTR; i++)
                for (struct ih *h = ih_list[i]; h; h = h->next)
                    h->fun(h->arg);
            rumpuser__hyp.hyp_backend_unschedule(0, &nlocks, NULL);
        }
        for (int i = 0; i < 16; i++) {
            if (masked & (1u << i)) {
                ioapic_unmask((uint8_t)i);
            }
        }
        bmk_sched_blockprepare_timeout(bmk_platform_cpu_clock_monotonic() + RUMP_POLL_NS);
        bmk_sched_block();
    }
}

/* ---- rump PCI hypercalls (rumpcomp_pci_*) ---- */
struct rumpcomp_pci_dmaseg {
    unsigned long ds_pa;
    unsigned long ds_len;
    unsigned long ds_vacookie;
};

static const struct { uint16_t vendor, device; } rump_pci_allow[] = {
    { 0x1022, 0x2000 },     /* AMD PCnet-PCI II (pcn) */
};

static bool pci_allowed(unsigned bus, unsigned dev, unsigned fun) {
    uint32_t id = pci_read_config_dword((uint8_t)bus, (uint8_t)dev, (uint8_t)fun, 0);
    for (unsigned i = 0; i < sizeof(rump_pci_allow) / sizeof(rump_pci_allow[0]); i++)
        if ((id & 0xFFFF) == rump_pci_allow[i].vendor && (id >> 16) == rump_pci_allow[i].device)
            return true;
    return false;
}

int rumpcomp_pci_iospace_init(void) {
    return 0;
}

int rumpcomp_pci_confread(unsigned bus, unsigned dev, unsigned fun, int reg, unsigned int *value) {
    *value = pci_allowed(bus, dev, fun)
                 ? pci_read_config_dword((uint8_t)bus, (uint8_t)dev, (uint8_t)fun, (uint8_t)(reg & 0xFC))
                 : 0xFFFFFFFFu;
    return 0;
}

int rumpcomp_pci_confwrite(unsigned bus, unsigned dev, unsigned fun, int reg, unsigned int value) {
    if (pci_allowed(bus, dev, fun))
        pci_write_config_dword((uint8_t)bus, (uint8_t)dev, (uint8_t)fun, (uint8_t)(reg & 0xFC), value);
    return 0;
}

int rumpcomp_pci_irq_map(unsigned bus, unsigned dev, unsigned fun, int intrline, unsigned cookie) {
    (void)bus; (void)dev; (void)fun;
    if (cookie >= BMK_MAXINTR) return -1;
    intrs[cookie] = intrline;
    return 0;
}

void *rumpcomp_pci_irq_establish(unsigned cookie, int (*handler)(void *), void *data) {
    struct ih *h;
    int line;
    if (cookie >= BMK_MAXINTR) return NULL;
    h = kmalloc(sizeof(*h));
    if (!h) return NULL;
    h->fun = handler;
    h->arg = data;
    h->next = ih_list[cookie];
    ih_list[cookie] = h;
    ih_used = 1;

    line = intrs[cookie];
    if (line >= 0 && line < 16 && get_irq_handler((uint8_t)line) != rump_irq_stub) {
        ih_chain[line] = get_irq_handler((uint8_t)line);
        register_irq_handler((uint8_t)line, rump_irq_stub);
    }
    kprintf("[RUMP] irq line %d bound to rump handler (polling every 10 ms as fallback)\n", line);
    return &intrs[cookie];
}

void *rumpcomp_pci_map(unsigned long addr, unsigned long len) {
    if (!addr || !len) return NULL;      /* hidden or unassigned BAR */
    uint64_t first = addr & ~0xFFFULL;
    uint64_t last = (addr + len + 0xFFF) & ~0xFFFULL;
    for (uint64_t p = first; p < last; p += 0x1000)
        vmm_map_mmio(kernel_pml4, hhdm_offset + p, p, PTE_PRESENT | PTE_WRITABLE | PTE_CACHE_DISABLE);
    return (void *)(hhdm_offset + addr);
}

extern void *bmk_pgalloc_align(int, unsigned long);
extern void bmk_pgfree(void *, int);

static int size_to_order(size_t size) {
    int i = 0;
    while (size >> (i + 12)) i++;
    return i;
}

int rumpcomp_pci_dmalloc(size_t size, size_t align, unsigned long *pap, unsigned long *vap) {
    void *mem;
    if (align < 4096) align = 4096;
    mem = bmk_pgalloc_align(size_to_order(size), align);
    if (!mem) return 12; /* ENOMEM */
    *pap = (unsigned long)mem - (unsigned long)hhdm_offset;
    *vap = (unsigned long)mem;
    return 0;
}

int rumpcomp_pci_dmamem_map(struct rumpcomp_pci_dmaseg *dss, size_t nseg, size_t totlen, void **vap) {
    (void)totlen;
    if (nseg > 1) return 1;
    *vap = (void *)dss[0].ds_vacookie;
    return 0;
}

void rumpcomp_pci_dmafree(unsigned long mem, size_t size) {
    bmk_pgfree((void *)mem, size_to_order(size));
}

unsigned long rumpcomp_pci_virt_to_mach(void *virt) {
    return (unsigned long)virt - (unsigned long)hhdm_offset;
}

/* ---- rump main thread: boot rump, attach pcn, DHCP ---- */
static void rump_main(void *arg) {
    int rv;
    (void)arg;

    kprintf("[RUMP] calling rump_init()\n");
    rv = rump_init();
    cons_flush();
    kprintf("[RUMP] rump_init() = %d\n", rv);
    if (rv != 0) return;

    rv = rump_pub_lwproc_rfork(2);      /* RUMP_RFCFDG: own process with an empty fd table */
    if (rv != 0) {
        kprintf("[RUMP] lwproc_rfork failed: %d\n", rv);
        return;
    }
    kprintf("[RUMP] requesting DHCP lease on pcn0\n");
    rv = rump_pub_netconfig_dhcp_ipv4_oneshot("pcn0");
    cons_flush();
    kprintf("[RUMP] DHCP on pcn0 returned %d\n", rv);
    if (rv == 0) {
        uint8_t ifr[160];
        int s = rump___sysimpl_socket30(2, 2, 0);       /* AF_INET, SOCK_DGRAM */
        __builtin_memset(ifr, 0, sizeof(ifr));
        __builtin_memcpy(ifr, "pcn0", 5);
        if (s >= 0 && rump___sysimpl_ioctl(s, 0xC0906921UL, ifr) == 0)   /* SIOCGIFADDR */
            kprintf("[RUMP] pcn0 address %u.%u.%u.%u\n", ifr[20], ifr[21], ifr[22], ifr[23]);
        else
            kprintf("[RUMP] SIOCGIFADDR failed\n");
        if (s >= 0) rump___sysimpl_close(s);
    }
    for (int i = 0; i < 16; i++)
        if (intr_seen[i])
            kprintf("[RUMP] irq line %d fired %u times\n", i, intr_seen[i]);
    /* keep the main thread parked: the rump world stays alive, isr thread polls */
    for (;;) {
        bmk_sched_blockprepare();
        bmk_sched_block();
    }
}

static void rump_task(void *arg) {
    uint64_t pool_phys = 0;
    uint64_t pages = RUMP_POOL_PAGES_MAX;
    (void)arg;

    extern void task_use_fs_base(void);
    task_use_fs_base();

    while (pages >= 4096 && !(pool_phys = pmm_alloc_blocks_low32(pages)))
        pages /= 2;
    if (!pool_phys) {
        kprintf("[RUMP] no contiguous low memory for the rump pool\n");
        return;
    }
    kprintf("[RUMP] pool %u MiB at phys 0x%lx\n", (unsigned)(pages >> 8), (unsigned long)pool_phys);

    bmk_printf_init(cons_putc, NULL);   /* lines are flushed on \n, not per printf */
    spldepth = 1;
    __asm__ volatile("cli");
    bmk_sched_init();
    bmk_core_init(BMK_THREAD_STACK_PAGE_ORDER);
    bmk_pgalloc_loadmem(hhdm_offset + pool_phys, hhdm_offset + pool_phys + pages * 4096);
    bmk_memsize = pages * 4096;
    isr_thread = bmk_sched_create("isrthr", NULL, 0, isr_main, NULL, NULL, 0);
    if (!isr_thread) bmk_platform_halt("isr thread");
    spldepth = 1;
    bmk_platform_splx(0);               /* back to depth 0, IF=1 */
    bmk_sched_startmain(rump_main, NULL);
}

void rump_start(void) {
    int id = task_create(rump_task, NULL, "rump");
    kprintf("[RUMP] task created (id %d)\n", id);
}
