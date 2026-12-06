/*
 * Zarqaa OS 0.1 - Physical Memory Manager
 * Creator: Abdelhak Chabbi
 */

#include "kernel/pmm.h"
#include "kernel/spinlock.h"
#include "zarqaa/string.h"
#include "kernel/sched_internal.h"

extern uint64_t hhdm_offset;

static spinlock_t pmm_lock = SPINLOCK_INIT;
static uint8_t *bitmap = NULL;
static uint64_t highest_page = 0;
static uint64_t last_alloc_index = 0;
static uint64_t total_memory = 0;
static uint64_t used_memory = 0;

/* Per-task page accounting plus the low-watermark hint (free < 1/16). */
static inline void pmm_account(long pages) {
    sched_acct_pages(pages);
    if (pages > 0 && total_memory - used_memory < total_memory / 16) mempressure_note();
}

/* Second bitmap: 1 = this page really belongs to the allocator. Pages that are
 * reserved, MMIO, or part of the bitmaps themselves can never be "freed" back
 * into the pool by a stray pmm_free(). */
static uint8_t *usable_map = NULL;

static inline void usable_set(uint64_t b)   { usable_map[b / 8] |=  (uint8_t)(1u << (b % 8)); }
static inline void usable_clear(uint64_t b) { usable_map[b / 8] &= (uint8_t)~(1u << (b % 8)); }
static inline bool usable_test(uint64_t b)  { return (usable_map[b / 8] & (1u << (b % 8))) != 0; }

static inline void bitmap_set(uint64_t bit) {
    bitmap[bit / 8] |= (1 << (bit % 8));
}

static inline void bitmap_clear(uint64_t bit) {
    bitmap[bit / 8] &= ~(1 << (bit % 8));
}

static inline bool bitmap_test(uint64_t bit) {
    return (bitmap[bit / 8] & (1 << (bit % 8))) != 0;
}

void pmm_init(struct limine_memmap_response *memmap, uint64_t hhdm) {
    uint64_t highest_addr = 0;
    total_memory = 0;

    for (uint64_t i = 0; i < memmap->entry_count; i++) {
        struct limine_memmap_entry *entry = memmap->entries[i];
        if (entry->type != LIMINE_MEMMAP_USABLE) continue;
        total_memory += entry->length;
        if (entry->base + entry->length > highest_addr) highest_addr = entry->base + entry->length;
    }

    highest_page = highest_addr / PAGE_SIZE;

    /* Two bitmaps: allocated-page map + ownership map. Align to 64 bytes. */
    uint64_t map_bytes = (highest_page + 7) / 8;
    if (map_bytes == 0) map_bytes = 1;
    map_bytes = (map_bytes + 63) & ~63ULL;
    uint64_t need_pages = (2 * map_bytes + PAGE_SIZE - 1) / PAGE_SIZE;

    uint64_t map_phys = 0;
    for (uint64_t i = 0; i < memmap->entry_count; i++) {
        struct limine_memmap_entry *entry = memmap->entries[i];
        if (entry->type != LIMINE_MEMMAP_USABLE) continue;
        uint64_t base = (entry->base + PAGE_SIZE - 1) & ~(uint64_t)(PAGE_SIZE - 1);
        if (base < 0x100000) base = 0x100000;   /* keep the low 1 MiB untouched */
        if (base + need_pages * PAGE_SIZE <= entry->base + entry->length) {
            map_phys = base;
            break;
        }
    }
    if (!map_phys) panic("PMM: no room for bitmaps");

    bitmap = (uint8_t *)(map_phys + hhdm);
    usable_map = bitmap + map_bytes;
    memset(bitmap, 0xFF, map_bytes);
    memset(usable_map, 0, map_bytes);

    used_memory = 0;

    /* Usable pages: free AND owned. Page 0 is never handed out. */
    for (uint64_t i = 0; i < memmap->entry_count; i++) {
        struct limine_memmap_entry *entry = memmap->entries[i];
        if (entry->type != LIMINE_MEMMAP_USABLE) continue;
        for (uint64_t off = 0; off < entry->length; off += PAGE_SIZE) {
            uint64_t page = (entry->base + off) / PAGE_SIZE;
            if (page == 0) continue;
            usable_set(page);
            bitmap_clear(page);
        }
    }

    /* Reserve the bitmaps themselves: allocated, not owned, counted as used. */
    for (uint64_t i = 0; i < need_pages; i++) {
        uint64_t page = map_phys / PAGE_SIZE + i;
        bitmap_set(page);
        usable_clear(page);
        used_memory += PAGE_SIZE; pmm_account(1);
    }

    if (!bitmap_test(0)) {
        bitmap_set(0);
        used_memory += PAGE_SIZE; pmm_account(1);
    }
}

uint64_t pmm_alloc(void) {
    uint64_t f = spin_lock_irqsave(&pmm_lock);
    for (uint64_t i = last_alloc_index; i < highest_page; i++) {
        if (!bitmap_test(i)) {
            bitmap_set(i);
            used_memory += PAGE_SIZE; pmm_account(1);
            last_alloc_index = i;
            spin_unlock_irqrestore(&pmm_lock, f);
            return i * PAGE_SIZE;
        }
    }

    for (uint64_t i = 0; i < last_alloc_index; i++) {
        if (!bitmap_test(i)) {
            bitmap_set(i);
            used_memory += PAGE_SIZE; pmm_account(1);
            last_alloc_index = i;
            spin_unlock_irqrestore(&pmm_lock, f);
            return i * PAGE_SIZE;
        }
    }

    spin_unlock_irqrestore(&pmm_lock, f);
    return 0; // Out of memory
}

/* Zeroed page: everything handed to user space must start clean. */
uint64_t pmm_alloc_zeroed(void) {
    uint64_t p = pmm_alloc();
    if (p) memset((void *)(p + hhdm_offset), 0, PAGE_SIZE);
    return p;
}

uint64_t pmm_alloc_blocks(uint64_t count) {
    if (count == 0) return 0;

    uint64_t f = spin_lock_irqsave(&pmm_lock);
    if (count > highest_page) {
        spin_unlock_irqrestore(&pmm_lock, f);
        return 0;
    }
    uint64_t limit = highest_page - count;

    for (uint64_t i = last_alloc_index; i <= limit; i++) {
        bool free = true;
        for (uint64_t j = 0; j < count; j++) {
            if (bitmap_test(i + j)) {
                free = false;
                i += j; /* Skip checked blocks */
                break;
            }
        }

        if (free) {
            for (uint64_t j = 0; j < count; j++) {
                bitmap_set(i + j);
            }
            used_memory += count * PAGE_SIZE; pmm_account((long)count);
            last_alloc_index = i + count;
            spin_unlock_irqrestore(&pmm_lock, f);
            return i * PAGE_SIZE;
        }
    }

    /* Wrap-around scan */
    uint64_t wrap_limit = (last_alloc_index < limit) ? last_alloc_index : limit;
    for (uint64_t i = 1; i <= wrap_limit; i++) {
        bool free = true;
        for (uint64_t j = 0; j < count; j++) {
            if (bitmap_test(i + j)) {
                free = false;
                i += j;
                break;
            }
        }

        if (free) {
            for (uint64_t j = 0; j < count; j++) {
                bitmap_set(i + j);
            }
            used_memory += count * PAGE_SIZE; pmm_account((long)count);
            last_alloc_index = i + count;
            spin_unlock_irqrestore(&pmm_lock, f);
            return i * PAGE_SIZE;
        }
    }

    spin_unlock_irqrestore(&pmm_lock, f);
    return 0; /* Out of contiguous memory */
}

void pmm_free(uint64_t addr) {
    uint64_t bit = addr / PAGE_SIZE;
    uint64_t f = spin_lock_irqsave(&pmm_lock);
    if (bit < highest_page && usable_test(bit) && bitmap_test(bit)) {
        bitmap_clear(bit);
        used_memory -= PAGE_SIZE; pmm_account(-1);
        if (bit < last_alloc_index) {
            last_alloc_index = bit;
        }
    }
    spin_unlock_irqrestore(&pmm_lock, f);
}

/* Free a contiguous run of pages previously returned by pmm_alloc_blocks(). */
void pmm_free_blocks(uint64_t addr, uint64_t count) {
    if (count == 0) return;
    uint64_t base = addr / PAGE_SIZE;
    uint64_t f = spin_lock_irqsave(&pmm_lock);
    for (uint64_t j = 0; j < count; j++) {
        uint64_t bit = base + j;
        if (bit < highest_page && usable_test(bit) && bitmap_test(bit)) {
            bitmap_clear(bit);
            used_memory -= PAGE_SIZE; pmm_account(-1);
        }
    }
    if (base < last_alloc_index) {
        last_alloc_index = base;
    }
    spin_unlock_irqrestore(&pmm_lock, f);
}

uint64_t pmm_get_total(void) { return total_memory; }
uint64_t pmm_get_used(void)  { return used_memory; }
uint64_t pmm_get_free(void)  { return total_memory - used_memory; }

/* Allocate a physical page below 4GB (for 32-bit DMA controllers) */
uint64_t pmm_alloc_low32(void) {
    uint64_t max_page = 0x100000000ULL / PAGE_SIZE; /* page index for 4GB */
    if (max_page > highest_page) max_page = highest_page;

    uint64_t f = spin_lock_irqsave(&pmm_lock);
    for (uint64_t i = 1; i < max_page; i++) {
        if (!bitmap_test(i)) {
            bitmap_set(i);
            used_memory += PAGE_SIZE; pmm_account(1);
            spin_unlock_irqrestore(&pmm_lock, f);
            return i * PAGE_SIZE;
        }
    }
    spin_unlock_irqrestore(&pmm_lock, f);
    return 0; /* No low memory available */
}

/* Allocate multiple contiguous pages below 4GB */
uint64_t pmm_alloc_blocks_low32(uint64_t count) {
    if (count == 0) return 0;

    uint64_t max_page = 0x100000000ULL / PAGE_SIZE;
    if (max_page > highest_page) max_page = highest_page;

    uint64_t f = spin_lock_irqsave(&pmm_lock);
    if (count >= max_page) {
        spin_unlock_irqrestore(&pmm_lock, f);
        return 0;
    }

    uint64_t limit = max_page - count;
    for (uint64_t i = 1; i <= limit; i++) {
        bool free = true;
        for (uint64_t j = 0; j < count; j++) {
            if (bitmap_test(i + j)) {
                free = false;
                i += j;
                break;
            }
        }

        if (free) {
            for (uint64_t j = 0; j < count; j++) {
                bitmap_set(i + j);
            }
            used_memory += count * PAGE_SIZE; pmm_account((long)count);
            spin_unlock_irqrestore(&pmm_lock, f);
            return i * PAGE_SIZE;
        }
    }

    spin_unlock_irqrestore(&pmm_lock, f);
    return 0;
}

