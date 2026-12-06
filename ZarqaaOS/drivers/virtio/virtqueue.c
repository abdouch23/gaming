#include "drivers/virtio.h"
#include "drivers/pit.h"
#include "kernel/pmm.h"
#include "zarqaa/string.h"
#include "zarqaa/types.h"

/* Optional sleep hook (see virtio.h). NULL until a driver's IRQ is live. */
void (*virtio_wait_hook)(void) = 0;

extern uint64_t hhdm_offset;
extern uint64_t kernel_virt_base;
extern uint64_t kernel_phys_base;

static inline void io_memory_barrier(void) {
    __asm__ volatile("mfence" ::: "memory");
}

/* Translate any kernel pointer to the physical address the device must use.
 * Handles three address kinds used by this kernel:
 *   - kernel-image addresses (higher half), via Limine's kernel address info
 *   - HHDM-mapped MMIO / PMM pages
 *   - already-physical low addresses
 */
static inline uint64_t virtqueue_virt_to_phys(const void *ptr) {
    uint64_t addr = (uint64_t)ptr;

    if (kernel_virt_base && addr >= kernel_virt_base) {
        return addr - kernel_virt_base + kernel_phys_base;
    }
    if (hhdm_offset && addr >= hhdm_offset) {
        return addr - hhdm_offset;
    }
    return addr;
}

bool virtqueue_init(virtqueue_t *vq, uint16_t size, uint32_t notify_offset, void *notify_addr) {
    if (!vq || size < 2) return false;

    vq->size = size;
    vq->free_idx = 0;
    vq->last_used_idx = 0;
    vq->queue_index = 0;
    vq->last_timeout = false;
    vq->notify_offset = notify_offset;
    vq->notify_addr = notify_addr;

    /* Lay the three rings out in one physically contiguous allocation.
     * The old code always reserved 4 pages, which silently overflowed for
     * VirtIO-GPU's 1024-entry control queue. Size the allocation from the
     * negotiated queue length instead. */
    uint32_t desc_bytes  = (uint32_t)size * sizeof(vring_desc_t);
    uint32_t avail_bytes = 6 + (uint32_t)size * sizeof(uint16_t);   /* flags, idx, ring, used_event */
    uint32_t used_off    = (desc_bytes + avail_bytes + 3u) & ~3u;
    uint32_t used_bytes  = 6 + (uint32_t)size * sizeof(vring_used_elem_t); /* flags, idx, ring, avail_event */
    uint32_t total       = used_off + used_bytes;
    uint32_t ring_pages  = (total + PAGE_SIZE - 1) / PAGE_SIZE;
    uint32_t pages       = ring_pages + 1; /* +1 page: DMA staging for req/resp */

    uint64_t phys_addr = pmm_alloc_blocks(pages);
    if (!phys_addr) return false;

    memset((void *)(phys_addr + hhdm_offset), 0, (uint64_t)pages * PAGE_SIZE);

    uint8_t *virt_base = (uint8_t *)(phys_addr + hhdm_offset);

    vq->desc  = (vring_desc_t *)virt_base;
    vq->avail = (vring_avail_t *)(virt_base + desc_bytes);
    vq->used  = (vring_used_t *)(virt_base + used_off);
    vq->cmd_buf = virt_base + (uint64_t)ring_pages * PAGE_SIZE;

    // Initialize desc free list
    for (uint16_t i = 0; i < size - 1; i++) {
        vq->desc[i].next = i + 1;
    }
    vq->desc[size - 1].next = 0xFFFF; // End of list

    io_memory_barrier();
    return true;
}

void virtqueue_push(virtqueue_t *vq, void *buffer, uint32_t len, bool write) {
    if (vq->free_idx >= vq->size) return; // Full (simplification: assume we don't wrap yet for 1 command)

    uint16_t head = vq->free_idx;
    vq->free_idx = vq->desc[head].next;

    uint64_t phys_addr = virtqueue_virt_to_phys(buffer);

    vq->desc[head].addr = phys_addr;
    vq->desc[head].len = len;
    vq->desc[head].flags = write ? VRING_DESC_F_WRITE : 0;
    vq->desc[head].next = 0; // single descriptor

    io_memory_barrier();

    uint16_t avail_idx = vq->avail->idx;
    vq->avail->ring[avail_idx % vq->size] = head;

    io_memory_barrier();
    vq->avail->idx = avail_idx + 1;
    io_memory_barrier();
}

void virtqueue_kick(virtqueue_t *vq) {
    if (vq->notify_addr) {
        io_memory_barrier();
        /* The notification address is already per-queue (queue_notify_off);
         * the written value is the queue index. */
        *(volatile uint16_t *)vq->notify_addr = vq->queue_index;
        io_memory_barrier();
    }
}

void virtqueue_reclaim(virtqueue_t *vq) {
    if (!vq || !vq->used) return;
    io_memory_barrier();
    while (vq->last_used_idx != vq->used->idx) {
        vring_used_elem_t *e = &vq->used->ring[vq->last_used_idx % vq->size];
        uint16_t id = (uint16_t)e->id;
        if (id < vq->size) {
            vq->desc[id].next = vq->free_idx;
            vq->free_idx = id;
        }
        vq->last_used_idx++;
    }
}

bool virtqueue_execute_sync(virtqueue_t *vq,
                            const void *req, uint32_t req_len,
                            void *resp, uint32_t resp_len) {
    if (!vq || !req || !resp || req_len == 0 || resp_len == 0) return false;
    if (vq->free_idx == 0xFFFF) return false;

    /* Stage request/response in our own DMA page so the device never reads
     * from the caller's stack (which may live outside the kernel image). */
    const void *req_dma = req;
    void *resp_dma = resp;
    uint8_t *stage = (uint8_t *)vq->cmd_buf;
    if (stage && req_len <= 2040 && resp_len <= 2040) {
        memcpy(stage, req, req_len);
        memset(stage + 2048, 0, resp_len);
        req_dma = stage;
        resp_dma = stage + 2048;
    }

    // Allocate descriptor for request
    uint16_t d_req = vq->free_idx;
    uint16_t d_resp = vq->desc[d_req].next;
    if (d_resp == 0xFFFF) return false;

    vq->free_idx = vq->desc[d_resp].next;

    // Setup request descriptor (Device Reads)
    vq->desc[d_req].addr = virtqueue_virt_to_phys(req_dma);
    vq->desc[d_req].len = req_len;
    vq->desc[d_req].flags = VRING_DESC_F_NEXT;
    vq->desc[d_req].next = d_resp;

    // Setup response descriptor (Device Writes)
    vq->desc[d_resp].addr = virtqueue_virt_to_phys(resp_dma);
    vq->desc[d_resp].len = resp_len;
    vq->desc[d_resp].flags = VRING_DESC_F_WRITE;
    vq->desc[d_resp].next = 0;

    io_memory_barrier();

    // Place chain head in avail ring
    uint16_t avail_idx = vq->avail->idx;
    vq->avail->ring[avail_idx % vq->size] = d_req;

    io_memory_barrier();
    vq->avail->idx = avail_idx + 1;
    io_memory_barrier();

    virtqueue_kick(vq);

    // Wait for device completion: brief busy-poll, then sleep in hlt when the
    // driver has a live completion IRQ. Real-time deadline, not a spin count,
    // so a missed interrupt can never hang the kernel.
    vq->last_timeout = false;
    uint64_t start_ms = pit_get_ms();
    uint32_t spins = 4096;
    while (vq->last_used_idx == *(volatile uint16_t *)&vq->used->idx) {
        if ((uint32_t)(pit_get_ms() - start_ms) > 1000) {
            vq->last_timeout = true;
            vq->desc[d_resp].next = vq->free_idx;
            vq->free_idx = d_req;
            return false;
        }
        if (spins) {
            spins--;
            __asm__ volatile("pause" ::: "memory");
        } else if (virtio_wait_hook) {
            virtio_wait_hook();
        } else {
            __asm__ volatile("pause" ::: "memory");
        }
    }

    vq->last_used_idx++;

    // Free descriptors back to free list
    vq->desc[d_resp].next = vq->free_idx;
    vq->free_idx = d_req;

    if (resp_dma != resp) {
        memcpy(resp, resp_dma, resp_len);
    }

    return true;
}

bool virtqueue_post2(virtqueue_t *vq, const void *req_dma, uint32_t req_len,
                     void *resp_dma, uint32_t resp_len,
                     uint16_t *out_head, uint16_t *out_tail) {
    if (!vq || !req_dma || !resp_dma || req_len == 0 || resp_len == 0) return false;
    if (vq->free_idx == 0xFFFF) return false;

    uint16_t d_req = vq->free_idx;
    uint16_t d_resp = vq->desc[d_req].next;
    if (d_resp == 0xFFFF) return false;
    vq->free_idx = vq->desc[d_resp].next;

    vq->desc[d_req].addr = virtqueue_virt_to_phys(req_dma);
    vq->desc[d_req].len = req_len;
    vq->desc[d_req].flags = VRING_DESC_F_NEXT;
    vq->desc[d_req].next = d_resp;

    vq->desc[d_resp].addr = virtqueue_virt_to_phys(resp_dma);
    vq->desc[d_resp].len = resp_len;
    vq->desc[d_resp].flags = VRING_DESC_F_WRITE;
    vq->desc[d_resp].next = 0;

    io_memory_barrier();

    uint16_t avail_idx = vq->avail->idx;
    vq->avail->ring[avail_idx % vq->size] = d_req;
    io_memory_barrier();
    vq->avail->idx = avail_idx + 1;
    io_memory_barrier();

    if (out_head) *out_head = d_req;
    if (out_tail) *out_tail = d_resp;
    return true;
}

bool virtqueue_wait_n(virtqueue_t *vq, uint32_t count) {
    if (!vq || count == 0) return true;
    vq->last_timeout = false;
    uint64_t start_ms = pit_get_ms();
    uint32_t spins = 4096;
    while ((uint16_t)(*(volatile uint16_t *)&vq->used->idx - vq->last_used_idx) < (uint16_t)count) {
        if ((uint32_t)(pit_get_ms() - start_ms) > 1000) {
            /* Advance only over completions the device actually published.
             * The caller is expected to reset the queue (and usually the
             * device) before posting anything else. */
            uint16_t done = (uint16_t)(*(volatile uint16_t *)&vq->used->idx -
                                       vq->last_used_idx);
            if (done > (uint16_t)count) done = (uint16_t)count;
            vq->last_used_idx = (uint16_t)(vq->last_used_idx + done);
            vq->last_timeout = true;
            return false;
        }
        if (spins) {
            spins--;
            __asm__ volatile("pause" ::: "memory");
        } else if (virtio_wait_hook) {
            virtio_wait_hook();
        } else {
            __asm__ volatile("pause" ::: "memory");
        }
    }
    vq->last_used_idx = (uint16_t)(vq->last_used_idx + count);
    return true;
}

void virtqueue_reset(virtqueue_t *vq) {
    if (!vq || !vq->desc || !vq->avail || !vq->used) return;

    uint32_t desc_bytes  = (uint32_t)vq->size * sizeof(vring_desc_t);
    uint32_t avail_bytes = 6 + (uint32_t)vq->size * sizeof(uint16_t);
    uint32_t used_off    = (desc_bytes + avail_bytes + 3u) & ~3u;
    uint32_t used_bytes  = 6 + (uint32_t)vq->size * sizeof(vring_used_elem_t);

    memset(vq->desc, 0, desc_bytes);
    memset(vq->avail, 0, avail_bytes);
    memset((uint8_t *)vq->desc + used_off, 0, used_bytes);

    for (uint16_t i = 0; i < vq->size - 1; i++) {
        vq->desc[i].next = (uint16_t)(i + 1);
    }
    vq->desc[vq->size - 1].next = 0xFFFF;

    vq->free_idx = 0;
    vq->last_used_idx = 0;
    vq->last_timeout = false;

    io_memory_barrier();
}

void virtqueue_free_chain(virtqueue_t *vq, uint16_t head, uint16_t tail) {
    if (!vq || head == 0xFFFF || tail == 0xFFFF) return;
    vq->desc[tail].next = vq->free_idx;
    vq->free_idx = head;
}
