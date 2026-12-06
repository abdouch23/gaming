/*
 * ZarqaaOS — Linux compatibility shims for the i915/Gen7 port.
 *
 * This header maps the small set of Linux kernel idioms that the verbatim
 * `third_party/linux-i915/upstream` reference files actually touch, onto
 * ZarqaaOS primitives. It is deliberately minimal: we only shim what the
 * imported code uses, so every line here has a named consumer (see
 * MAP_AR.md). i915-internal types (i915_reg_t, intel_gt, …) belong to
 * `drivers/gpu/intel_gen7/`, not here.
 */
#ifndef ZARQAA_LINUXCOMPAT_H
#define ZARQAA_LINUXCOMPAT_H

#include "zarqaa/types.h"      /* uint*_t, size_t, bool, kprintf */
#include "kernel/spinlock.h"   /* spinlock_t, spin_lock/spin_unlock/irqsave */
#include "kernel/heap.h"       /* kmalloc, kfree, kcalloc, krealloc */
#include "drivers/pit.h"       /* pit_get_ms, pit_sleep_ms */

/* ── Memory allocation ────────────────────────────────────────────────
 * Linux kmalloc(flags) / kfree. ZarqaaOS kmalloc has no flags; ignore them. */
#define GFP_KERNEL 0
#define GFP_ATOMIC 0
#define GFP_NOWAIT 0
#define __GFP_NOWARN 0
#define kmalloc(size, flags)      kmalloc(size)
#define kzalloc(size, flags)      kcalloc(1, (size))
#define kfree(ptr)                kfree(ptr)
#define krealloc(ptr, size, flags) krealloc((ptr), (size))

/* ── Bit helpers ────────────────────────────────────────────────────── */
#define BITS_PER_LONG   64UL
#define BIT(nr)         (1UL << (nr))
#define BIT_ULL(nr)     (1ULL << (nr))
#define GENMASK(h, l)   \
    (((~0UL) - (1UL << (l)) + 1) & (~0UL >> (BITS_PER_LONG - 1 - (h))))
#define FIELD_GET(mask, reg) \
    (((reg) & (mask)) >> __builtin_ctzl(mask))
#define FIELD_PREP(mask, val) \
    (((typeof(mask))(val) << __builtin_ctzl(mask)) & (mask))

/* ── Alignment / rounding ───────────────────────────────────────────── */
#define IS_ALIGNED(x, a)    (((x) & ((typeof(x))(a) - 1)) == 0)
#define ALIGN(x, a)         __ALIGN_KERNEL((x), (a))
#define __ALIGN_KERNEL(x, a) \
    (((x) + (typeof(x))(a) - 1) & ~((typeof(x))(a) - 1))
#define PTR_ALIGN(p, a)     ((typeof(p))ALIGN((unsigned long)(p), (a)))
#define IS_ALIGNED_64(x)    (((x) & 7) == 0)
#define DIV_ROUND_UP(n, d)  (((n) + (d) - 1) / (d))
#define round_up(x, y)      __ALIGN_KERNEL((x), (y))
#define round_down(x, y)    ((x) & ~((typeof(x))(y) - 1))
#define clamp(val, lo, hi)  ((val) < (lo) ? (lo) : (val) > (hi) ? (hi) : (val))

#define lower_32_bits(n)    ((uint32_t)(n))
#define upper_32_bits(n)    ((uint32_t)((n) >> 32))
#define is_power_of_2(n)    ((n) != 0 && ((n) & ((n) - 1)) == 0)

/* ── Pages ──────────────────────────────────────────────────────────── */
#define PAGE_SHIFT  12
#define PAGE_SIZE   (1UL << PAGE_SHIFT)
#define PAGE_MASK   (~(PAGE_SIZE - 1))
#define offset_in_page(p)  ((unsigned long)(p) & (PAGE_SIZE - 1))

/* ── Error pointers / errno ─────────────────────────────────────────── */
#define MAX_ERRNO   4095
#define IS_ERR_VALUE(x) ((unsigned long)(void *)(x) >= (unsigned long)-MAX_ERRNO)

static inline void *ERR_PTR(long error)   { return (void *)(intptr_t)error; }
static inline long  PTR_ERR(const void *ptr) { return (long)(intptr_t)ptr; }
static inline bool  IS_ERR(const void *ptr)  { return IS_ERR_VALUE((unsigned long)ptr); }
static inline bool  IS_ERR_OR_NULL(const void *ptr)
    { return !ptr || IS_ERR_VALUE((unsigned long)ptr); }

#define EPERM    1
#define ENOENT   2
#define ESRCH    3
#define EIO      5
#define ENXIO    6
#define EAGAIN   11
#define ENOMEM   12
#define EACCES   13
#define EBUSY    16
#define EEXIST   17
#define ENODEV   19
#define EINVAL   22
#define ENOSPC   28
#define ETIMEDOUT 110
#define ENODATA  61
#define ENOTSUPP 524

/* ── Lists (intrusive, container_of based) ──────────────────────────── */
struct list_head {
    struct list_head *next, *prev;
};

#define LIST_HEAD_INIT(name) { &(name), &(name) }
#define LIST_HEAD(name) struct list_head name = LIST_HEAD_INIT(name)

static inline void INIT_LIST_HEAD(struct list_head *list)
    { list->next = list; list->prev = list; }

static inline void __list_add(struct list_head *n,
                              struct list_head *prev, struct list_head *next)
    { next->prev = n; n->next = next; n->prev = prev; prev->next = n; }

static inline void list_add(struct list_head *n, struct list_head *head)
    { __list_add(n, head, head->next); }

static inline void list_add_tail(struct list_head *n, struct list_head *head)
    { __list_add(n, head->prev, head); }

static inline void __list_del(struct list_head *prev, struct list_head *next)
    { next->prev = prev; prev->next = next; }

static inline void list_del(struct list_head *entry)
    { __list_del(entry->prev, entry->next); entry->next = (void *)0; entry->prev = (void *)0; }

static inline bool list_empty(const struct list_head *head)
    { return head->next == head; }

#define container_of(ptr, type, member) \
    ((type *)((char *)(ptr) - offsetof(type, member)))

#define list_entry(ptr, type, member)        container_of(ptr, type, member)
#define list_first_entry(ptr, type, member)  list_entry((ptr)->next, type, member)
#define list_last_entry(ptr, type, member)   list_entry((ptr)->prev, type, member)

#define list_for_each_entry(pos, head, member) \
    for (pos = list_first_entry(head, typeof(*pos), member); \
         &pos->member != (head); \
         pos = list_entry(pos->member.next, typeof(*pos), member))

#define list_for_each_entry_safe(pos, n, head, member) \
    for (pos = list_first_entry(head, typeof(*pos), member), \
         n = list_entry(pos->member.next, typeof(*pos), member); \
         &pos->member != (head); \
         pos = n, n = list_entry(n->member.next, typeof(*n), member))

/* ── Reference counting (minimal) ───────────────────────────────────── */
typedef struct { int refcount; } refcount_t;
struct kref { refcount_t refcount; };
static inline int kref_read(const struct kref *kref)
    { return kref->refcount.refcount; }

/* ── MMIO I/O ─────────────────────────────────────────────────────────
 * The Gen7 driver maps the MMIO BAR once and passes real virtual addresses
 * here. wmb() orders writes against the device. */
#define __iomem
static inline void iowrite32(uint32_t v, volatile void __iomem *addr)
    { *(volatile uint32_t *)addr = v; }
static inline uint32_t ioread32(const volatile void __iomem *addr)
    { return *(volatile uint32_t *)addr; }
static inline void wmb(void) { __asm__ volatile("sfence" ::: "memory"); }
static inline void rmb(void) { __asm__ volatile("lfence" ::: "memory"); }

/* ── Time / spin ────────────────────────────────────────────────────── */
#define ktime_get()            ((long long)pit_get_ms() * 1000000LL)
#define cpu_relax()            __asm__ volatile("pause" ::: "memory")
#define msleep(ms)             pit_sleep_ms((uint32_t)(ms))
#define usleep_range(a, b)     pit_sleep_ms((uint32_t)((a) / 1000 + 1))

/* spin_lock_irq / spin_unlock_irq (used by intel_ggtt.c) */
#define spin_lock_irq(l)       spin_lock(l)
#define spin_unlock_irq(l)     spin_unlock(l)
#define spin_lock_irqsave(l, f)  ((f) = spin_lock_irqsave(l))
#define spin_unlock_irqrestore(l, f) spin_unlock_irqrestore(l, f)

/* ── Warnings / assertions ──────────────────────────────────────────── */
#define WARN_ON(cond) ({ \
    int __warn = !!(cond); \
    if (__warn) kprintf("[linuxcompat] WARN_ON %s:%d\n", __FILE__, __LINE__); \
    __warn; })

#define WARN_ON_ONCE(cond) ({ \
    static int __warned; \
    int __w = !!(cond); \
    if (__w && !__warned) { __warned = 1; \
        kprintf("[linuxcompat] WARN_ON_ONCE %s:%d\n", __FILE__, __LINE__); } \
    __w; })

#define BUG_ON(cond) do { \
    if (cond) { kprintf("[linuxcompat] BUG_ON %s:%d\n", __FILE__, __LINE__); \
                __builtin_trap(); } } while (0)

#define GEM_BUG_ON(cond)  BUG_ON(cond)
#define GEM_WARN_ON(cond) WARN_ON(cond)

#define drm_WARN_ON(drm, cond)  WARN_ON(cond)
#define drm_err(drm, fmt, ...)  kprintf("[linuxcompat] " fmt "\n", ##__VA_ARGS__)

/* ── Misc ───────────────────────────────────────────────────────────── */
#define ARRAY_SIZE(a)   (sizeof(a) / sizeof((a)[0]))
#define IS_ENABLED(x)   ((x) != 0)
#define likely(x)       __builtin_expect(!!(x), 1)
#define unlikely(x)     __builtin_expect(!!(x), 0)

#endif /* ZARQAA_LINUXCOMPAT_H */
