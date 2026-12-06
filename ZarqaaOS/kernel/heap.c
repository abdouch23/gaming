/*
 * Zarqaa OS 0.1 - Kernel Heap Allocator
 * Creator: Abdelhak Chabbi
 */

#include "kernel/heap.h"
#include "kernel/pmm.h"
#include "kernel/vmm.h"
#include "zarqaa/string.h"
#include "drivers/serial.h"
#include "kernel/spinlock.h"
#include "kernel/sched_internal.h"

static spinlock_t heap_lock = SPINLOCK_INIT;

struct heap_block {
    size_t size;
    bool is_free;
    uint32_t owner;   /* sched_mem_owner_tag() of the allocating task, 0 = none */
    struct heap_block *next;
    uint64_t magic; // 0xDEADBEEFC0DEF00D
};

static struct heap_block *heap_head = NULL;
static uint64_t heap_start = 0;
static size_t heap_total_size = 0;
static size_t heap_used_bytes = 0;      /* sum of (payload + header) of live blocks */
#define HDR sizeof(struct heap_block)

#define ALIGN(x) (((x) + 15) & ~15)

void heap_init(uint64_t start_virt, size_t size) {
    heap_start = start_virt;
    heap_total_size = size;

    /* Pages are pre-mapped (using static initial_heap) */

    heap_head = (struct heap_block *)start_virt;
    heap_head->size = size - sizeof(struct heap_block);
    heap_head->is_free = true;
    heap_head->owner = 0;
    heap_head->next = NULL;
    heap_used_bytes = 0;
    heap_head->magic = 0xDEADBEEFC0DEF00D;
}

static void heap_coalesce(void) {
    struct heap_block *current = heap_head;
    while (current != NULL && current->next != NULL) {
        if (current->is_free && current->next->is_free) {
            current->size += sizeof(struct heap_block) + current->next->size;
            current->next = current->next->next;
        } else {
            current = current->next;
        }
    }
}

static void *heap_alloc_core(size_t size, uint32_t tag) {
    if (size == 0 || size > heap_total_size) return NULL;
    size = ALIGN(size);

    uint64_t rflags = save_irq_disable();
    spin_lock(&heap_lock);

    struct heap_block *current = heap_head;
    while (current != NULL) {
        if (current->magic != 0xDEADBEEFC0DEF00D) {
            spin_unlock(&heap_lock);
            restore_irq(rflags);
            kprintf("[kmalloc] HEAP CORRUPTION DETECTED at block %p\n", current);
            panic("Heap corruption in kmalloc");
        }
        
        if (current->is_free && current->size >= size) {
            /* Split block if enough space */
            if (current->size >= size + sizeof(struct heap_block) + 32) {
                struct heap_block *new_block = (struct heap_block *)((uint8_t *)current + sizeof(struct heap_block) + size);
                new_block->size = current->size - size - sizeof(struct heap_block);
                new_block->is_free = true;
                new_block->owner = 0;
                new_block->next = current->next;
                new_block->magic = 0xDEADBEEFC0DEF00D;

                current->size = size;
                current->next = new_block;
            }
            current->is_free = false;
            current->owner = tag;
            heap_used_bytes += current->size + HDR;
            
            void *allocated_ptr = (void *)((uint8_t *)current + sizeof(struct heap_block));
            
            spin_unlock(&heap_lock);
            restore_irq(rflags);

            return allocated_ptr;
        }
        current = current->next;
    }

    // Try coalescing and search one more time if not found
    heap_coalesce();
    
    current = heap_head;
    while (current != NULL) {
        if (current->is_free && current->size >= size) {
            if (current->size >= size + sizeof(struct heap_block) + 32) {
                struct heap_block *new_block = (struct heap_block *)((uint8_t *)current + sizeof(struct heap_block) + size);
                new_block->size = current->size - size - sizeof(struct heap_block);
                new_block->is_free = true;
                new_block->owner = 0;
                new_block->next = current->next;
                new_block->magic = 0xDEADBEEFC0DEF00D;

                current->size = size;
                current->next = new_block;
            }
            current->is_free = false;
            current->owner = tag;
            heap_used_bytes += current->size + HDR;
            
            void *allocated_ptr = (void *)((uint8_t *)current + sizeof(struct heap_block));
            
            spin_unlock(&heap_lock);
            restore_irq(rflags);

            return allocated_ptr;
        }
        current = current->next;
    }

    spin_unlock(&heap_lock);
    restore_irq(rflags);
    return NULL; /* OOM */
}

/* Low watermark: heap below 12.5 % free asks the reclaim service (via the BSP
 * tick) to run the pressure handlers before allocations start failing. */
void *kmalloc(size_t size) {
    uint32_t tag = sched_mem_owner_tag();
    void *p = heap_alloc_core(size, tag);
    if (!p && size) {
        /* About to fail: give pressure handlers one synchronous chance, but
         * only from a sleepable context (task, IF=1) where they cannot
         * deadlock against a lock the failing caller holds in an IRQ section. */
        if (mem_pressure_run_sync(size)) p = heap_alloc_core(size, tag);
    }
    if (p) {
        if (tag) sched_mem_charge(tag, (long)((struct heap_block *)((uint8_t *)p - HDR))->size);
        if (heap_total_size - heap_used_bytes < heap_total_size / 8) mempressure_note();
    } else {
        mempressure_note();
    }
    return p;
}

void kfree(void *ptr) {
    if (ptr == NULL) return;

    uint64_t rflags = save_irq_disable();
    spin_lock(&heap_lock);

    struct heap_block *block = (struct heap_block *)((uint8_t *)ptr - sizeof(struct heap_block));
    
    // Safety checks
    if ((uint64_t)block < heap_start || (uint64_t)block >= heap_start + heap_total_size) {
        spin_unlock(&heap_lock);
        restore_irq(rflags);
        kprintf("[kfree] ERROR: pointer %p outside heap range\n", ptr);
        return;
    }
    
    if (block->magic != 0xDEADBEEFC0DEF00D) {
        spin_unlock(&heap_lock);
        restore_irq(rflags);
        kprintf("[kfree] ERROR: Heap corruption detected! Invalid magic for pointer %p\n", ptr);
        panic("Heap corruption in kfree");
    }
    
    if (block->is_free) {
        spin_unlock(&heap_lock);
        restore_irq(rflags);
        kprintf("[kfree] WARNING: double free detected for %p\n", ptr);
        return;
    }
    
    heap_used_bytes -= block->size + HDR;
    uint32_t owner = block->owner;
    size_t owner_bytes = block->size;
    block->owner = 0;
    block->is_free = true;

    /* O(1) forward merge. Backward merges still happen in kmalloc's
     * coalesce-on-failure pass, so fragmentation recovers when it matters. */
    while (block->next && block->next->is_free) {
        block->size += sizeof(struct heap_block) + block->next->size;
        block->next = block->next->next;
    }

    spin_unlock(&heap_lock);
    restore_irq(rflags);
    if (owner) sched_mem_charge(owner, -(long)owner_bytes);
}

void *krealloc(void *ptr, size_t new_size) {
    if (new_size == 0) {
        kfree(ptr);
        return NULL;
    }
    
    new_size = ALIGN(new_size);
    if (ptr == NULL) {
        return kmalloc(new_size);
    }
    if (new_size > heap_total_size) return NULL;

    uint64_t rflags = save_irq_disable();
    spin_lock(&heap_lock);
    struct heap_block *block = (struct heap_block *)((uint8_t *)ptr - sizeof(struct heap_block));
    bool bad = (uint64_t)block < heap_start ||
               (uint64_t)block >= heap_start + heap_total_size ||
               block->magic != 0xDEADBEEFC0DEF00D || block->is_free;
    size_t old_size = bad ? 0 : block->size;
    spin_unlock(&heap_lock);
    restore_irq(rflags);

    if (bad) return NULL;
    if (old_size >= new_size) {
        return ptr; /* already large enough */
    }

    void *new_ptr = kmalloc(new_size);
    if (new_ptr != NULL) {
        size_t copy_size = old_size < new_size ? old_size : new_size;
        memcpy(new_ptr, ptr, copy_size);
        kfree(ptr);
    }
    return new_ptr;
}

void *kcalloc(size_t count, size_t size) {
    /* Overflow guard */
    if (size != 0 && count > SIZE_MAX / size) return NULL;
    size_t total = count * size;
    void *ptr = kmalloc(total);
    if (ptr != NULL) {
        memset(ptr, 0, total);
    }
    return ptr;
}

size_t heap_get_total(void) {
    return heap_total_size;
}

size_t heap_get_used(void) {
    return heap_used_bytes;
}

size_t kmem_free_bytes(void) {
    return heap_total_size - heap_used_bytes;
}

size_t kmem_total_bytes(void) {
    return heap_total_size;
}

void *kmalloc_unaccounted(size_t size) {
    return heap_alloc_core(size, 0);
}

/* Free every block still owned by `tag` (task being reaped with TASK_FLAG_SWEEP_HEAP). */
void sched_mem_sweep(uint32_t tag) {
    if (!tag) return;
    for (;;) {
        void *victim = NULL;
        uint64_t rflags = save_irq_disable();
        spin_lock(&heap_lock);
        for (struct heap_block *b = heap_head; b; b = b->next) {
            if (!b->is_free && b->owner == tag) {
                victim = (uint8_t *)b + HDR;
                break;
            }
        }
        spin_unlock(&heap_lock);
        restore_irq(rflags);
        if (!victim) return;
        kfree(victim);
    }
}
