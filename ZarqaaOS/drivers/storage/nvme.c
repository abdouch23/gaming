/*
 * ZarqaaOS NVMe driver (NVM Express base specification 1.4 subset).
 *
 * One admin queue pair plus one polled I/O queue pair on the first controller
 * that exposes an active NVM namespace. Data moves through a driver-owned
 * bounce buffer described by PRP entries, so callers may pass any kernel
 * buffer (heap memory is not physically contiguous).
 */

#include "drivers/nvme.h"
#include "kernel/pci.h"
#include "kernel/vmm.h"
#include "kernel/pmm.h"
#include "kernel/driver.h"
#include "kernel/spinlock.h"
#include "kernel/early_boot_log.h"
#include "kernel/msi.h"
#include "drivers/pit.h"
#include "zarqaa/string.h"

extern uint64_t hhdm_offset;
extern void kprintf(const char *fmt, ...);

/* Controller registers (offsets into BAR0) */
#define NVME_REG_CAP    0x00
#define NVME_REG_VS     0x08
#define NVME_REG_INTMS  0x0C
#define NVME_REG_INTMC  0x10
#define NVME_REG_CC     0x14
#define NVME_REG_CSTS   0x1C
#define NVME_REG_AQA    0x24
#define NVME_REG_ASQ    0x28
#define NVME_REG_ACQ    0x30
#define NVME_REG_DBS    0x1000

#define NVME_CC_EN          (1u << 0)
#define NVME_CC_CSS_NVM     (0u << 4)
#define NVME_CC_MPS(shift)  (((shift) - 12u) << 7)
#define NVME_CC_AMS_RR      (0u << 11)
#define NVME_CC_SHN_NORMAL  (1u << 14)
#define NVME_CC_SHN_MASK    (3u << 14)
#define NVME_CC_IOSQES(n)   ((n) << 16)
#define NVME_CC_IOCQES(n)   ((n) << 20)

#define NVME_CSTS_RDY       (1u << 0)
#define NVME_CSTS_CFS       (1u << 1)
#define NVME_CSTS_SHST_MASK (3u << 2)
#define NVME_CSTS_SHST_DONE (2u << 2)

/* Admin opcodes */
#define NVME_ADM_DELETE_SQ  0x00
#define NVME_ADM_CREATE_SQ  0x01
#define NVME_ADM_DELETE_CQ  0x04
#define NVME_ADM_CREATE_CQ  0x05
#define NVME_ADM_IDENTIFY   0x06
#define NVME_ADM_SET_FEAT   0x09

/* NVM I/O opcodes */
#define NVME_CMD_FLUSH      0x00
#define NVME_CMD_WRITE      0x01
#define NVME_CMD_READ       0x02

#define NVME_FEAT_NUM_QUEUES 0x07

#define NVME_PAGE_SIZE      4096u
#define NVME_ADMIN_DEPTH    32u
#define NVME_IO_DEPTH       64u
#define NVME_BOUNCE_PAGES   32u          /* 128 KiB per command at most */
#define NVME_CMD_TIMEOUT_MS 5000u

typedef struct {
    uint32_t cdw0;          /* opcode[7:0], fuse[9:8], psdt[15:14], cid[31:16] */
    uint32_t nsid;
    uint32_t cdw2, cdw3;
    uint64_t mptr;
    uint64_t prp1;
    uint64_t prp2;
    uint32_t cdw10, cdw11, cdw12, cdw13, cdw14, cdw15;
} __attribute__((packed)) nvme_sqe_t;

typedef struct {
    uint32_t dw0;
    uint32_t dw1;
    uint16_t sq_head;
    uint16_t sq_id;
    uint16_t cid;
    uint16_t status;        /* bit0 = phase tag, bits 15:1 = status field */
} __attribute__((packed)) nvme_cqe_t;

_Static_assert(sizeof(nvme_sqe_t) == 64, "NVMe SQ entry must be 64 bytes");
_Static_assert(sizeof(nvme_cqe_t) == 16, "NVMe CQ entry must be 16 bytes");

typedef struct {
    uint16_t qid;
    uint16_t depth;
    volatile nvme_sqe_t *sq;
    volatile nvme_cqe_t *cq;
    uint64_t sq_phys, cq_phys;
    uint16_t sq_tail;
    uint16_t cq_head;
    uint8_t  phase;
    uint16_t next_cid;
    volatile uint32_t *sq_db;
    volatile uint32_t *cq_db;
} nvme_queue_t;

static volatile uint8_t *regs = NULL;
static uint32_t      db_stride = 4;
static uint32_t      timeout_ms = 500;     /* CAP.TO, refined at init */
static nvme_queue_t  admin_q, io_q;
static bool          nvme_ready = false;
static nvme_info_t   info;
/*
 * Plain (not irqsave) lock: no interrupt handler takes it, and holders must
 * keep interrupts enabled so they can sleep until the completion MSI.
 */
static spinlock_t    nvme_lock = SPINLOCK_INIT;

static bool          use_irq = false;
static const char   *irq_kind = "polled";
static volatile uint64_t irq_count = 0;

/* The waiter re-checks the CQ after waking; the interrupt itself only ends hlt. */
static void nvme_irq(void *ctx) { (void)ctx; irq_count++; }

static uint64_t bounce_phys[NVME_BOUNCE_PAGES];
static uint64_t prp_list_phys = 0;
static uint32_t lba_shift = 9;            /* log2(native block size) */
static uint32_t max_blocks_per_cmd = 0;

/* ------------------------------------------------------------------ */

static inline uint32_t rd32(uint32_t off) { return *(volatile uint32_t *)(regs + off); }
static inline void wr32(uint32_t off, uint32_t v) { *(volatile uint32_t *)(regs + off) = v; }
static inline uint64_t rd64(uint32_t off) {
    /* Two dword reads: some controllers reject 64-bit MMIO accesses. */
    uint64_t lo = rd32(off), hi = rd32(off + 4);
    return lo | (hi << 32);
}
static inline void wr64(uint32_t off, uint64_t v) {
    wr32(off, (uint32_t)v);
    wr32(off + 4, (uint32_t)(v >> 32));
}

static inline void *phys_to_virt(uint64_t phys) { return (void *)(phys + hhdm_offset); }

/* Busy wait without relying on the PIT: driver probing can run before timers. */
static void delay_us(uint32_t us) {
    for (volatile uint32_t i = 0; i < us * 100u; i++)
        __asm__ volatile("pause");
}

static bool wait_csts(uint32_t mask, uint32_t want, uint32_t ms) {
    for (uint32_t t = 0; t < ms; t++) {
        uint32_t csts = rd32(NVME_REG_CSTS);
        if (csts == 0xFFFFFFFFu) return false;          /* device fell off the bus */
        if ((csts & mask) == want) return true;
        delay_us(1000);
    }
    return false;
}

static void copy_id_string(char *dst, const uint8_t *src, int len) {
    memcpy(dst, src, len);
    dst[len] = '\0';
    for (int i = len - 1; i >= 0 && (dst[i] == ' ' || dst[i] == '\0'); i--)
        dst[i] = '\0';
}

/* ------------------------------------------------------------------ */
/* Queue handling                                                      */

static bool queue_alloc(nvme_queue_t *q, uint16_t qid, uint16_t depth) {
    memset(q, 0, sizeof(*q));
    q->qid = qid;
    q->depth = depth;
    q->sq_phys = pmm_alloc_zeroed();
    q->cq_phys = pmm_alloc_zeroed();
    if (!q->sq_phys || !q->cq_phys) return false;
    q->sq = (volatile nvme_sqe_t *)phys_to_virt(q->sq_phys);
    q->cq = (volatile nvme_cqe_t *)phys_to_virt(q->cq_phys);
    q->phase = 1;
    q->sq_db = (volatile uint32_t *)(regs + NVME_REG_DBS + (2u * qid) * db_stride);
    q->cq_db = (volatile uint32_t *)(regs + NVME_REG_DBS + (2u * qid + 1u) * db_stride);
    return true;
}

/* Submit one command and wait for its completion. Caller serializes access. */
static bool queue_submit_wait(nvme_queue_t *q, nvme_sqe_t *cmd, uint32_t *dw0_out) {
    uint16_t cid = q->next_cid++;
    cmd->cdw0 = (cmd->cdw0 & 0xFFFFu) | ((uint32_t)cid << 16);

    volatile nvme_sqe_t *slot = &q->sq[q->sq_tail];
    memcpy((void *)slot, cmd, sizeof(*cmd));
    q->sq_tail = (uint16_t)((q->sq_tail + 1u) % q->depth);
    __asm__ volatile("mfence" ::: "memory");
    *q->sq_db = q->sq_tail;

    /* Sleep on the MSI only when it is routed and this context can take interrupts. */
    uint64_t rflags;
    __asm__ volatile("pushfq; pop %0" : "=r"(rflags));
    uint64_t freq = pit_get_frequency();
    bool sleep = use_irq && (rflags & 0x200) && freq;
    uint64_t deadline = sleep ? pit_get_ticks() + (freq * NVME_CMD_TIMEOUT_MS) / 1000u : 0;

    for (uint32_t spins = 0;; spins++) {
        volatile nvme_cqe_t *cqe = &q->cq[q->cq_head];
        uint16_t status = cqe->status;
        if ((status & 1u) == q->phase) {
            __asm__ volatile("lfence" ::: "memory");
            uint16_t done_cid = cqe->cid;
            uint32_t dw0 = cqe->dw0;
            q->cq_head = (uint16_t)((q->cq_head + 1u) % q->depth);
            if (q->cq_head == 0) q->phase ^= 1u;
            *q->cq_db = q->cq_head;

            if (done_cid != cid) {
                kprintf("[NVMe] q%u: unexpected completion cid=%u (want %u)\n",
                        q->qid, done_cid, cid);
                continue;
            }
            uint16_t sc = (status >> 1) & 0xFFu, sct = (status >> 9) & 0x7u;
            if (sc || sct) {
                kprintf("[NVMe] q%u opcode 0x%x failed: sct=%u sc=0x%x\n",
                        q->qid, cmd->cdw0 & 0xFFu, sct, sc);
                return false;
            }
            if (dw0_out) *dw0_out = dw0;
            return true;
        }
        if (rd32(NVME_REG_CSTS) & NVME_CSTS_CFS) {
            kprintf("[NVMe] controller fatal status while waiting on q%u\n", q->qid);
            return false;
        }
        if (sleep) {
            if (pit_get_ticks() > deadline) break;
            /* cli..sti;hlt closes the race with an MSI landing between check and halt. */
            __asm__ volatile("cli" ::: "memory");
            if ((q->cq[q->cq_head].status & 1u) != q->phase)
                __asm__ volatile("sti; hlt" ::: "memory");
            else
                __asm__ volatile("sti" ::: "memory");
        } else {
            if (spins >= NVME_CMD_TIMEOUT_MS * 20u) break;
            delay_us(50);
        }
    }
    kprintf("[NVMe] q%u opcode 0x%x timed out\n", q->qid, cmd->cdw0 & 0xFFu);
    return false;
}

static bool admin_cmd(nvme_sqe_t *cmd, uint32_t *dw0_out) {
    return queue_submit_wait(&admin_q, cmd, dw0_out);
}

static bool identify(uint32_t cns, uint32_t nsid, uint64_t dest_phys) {
    nvme_sqe_t c;
    memset(&c, 0, sizeof(c));
    c.cdw0 = NVME_ADM_IDENTIFY;
    c.nsid = nsid;
    c.prp1 = dest_phys;
    c.cdw10 = cns;
    return admin_cmd(&c, NULL);
}

/* ------------------------------------------------------------------ */
/* Block I/O on native blocks through the bounce buffer                */

static void build_prps(nvme_sqe_t *c, uint32_t bytes) {
    uint32_t pages = (bytes + NVME_PAGE_SIZE - 1u) / NVME_PAGE_SIZE;
    c->prp1 = bounce_phys[0];
    if (pages == 2) {
        c->prp2 = bounce_phys[1];
    } else if (pages > 2) {
        uint64_t *list = (uint64_t *)phys_to_virt(prp_list_phys);
        for (uint32_t i = 1; i < pages; i++) list[i - 1] = bounce_phys[i];
        c->prp2 = prp_list_phys;
    }
}

static void bounce_copy_out(uint8_t *dst, uint32_t offset, uint32_t len) {
    while (len) {
        uint32_t page = offset / NVME_PAGE_SIZE, in = offset % NVME_PAGE_SIZE;
        uint32_t n = NVME_PAGE_SIZE - in;
        if (n > len) n = len;
        memcpy(dst, (uint8_t *)phys_to_virt(bounce_phys[page]) + in, n);
        dst += n; offset += n; len -= n;
    }
}

static void bounce_copy_in(const uint8_t *src, uint32_t offset, uint32_t len) {
    while (len) {
        uint32_t page = offset / NVME_PAGE_SIZE, in = offset % NVME_PAGE_SIZE;
        uint32_t n = NVME_PAGE_SIZE - in;
        if (n > len) n = len;
        memcpy((uint8_t *)phys_to_virt(bounce_phys[page]) + in, src, n);
        src += n; offset += n; len -= n;
    }
}

static bool rw_blocks(uint8_t opcode, uint64_t slba, uint32_t nblocks) {
    nvme_sqe_t c;
    memset(&c, 0, sizeof(c));
    c.cdw0 = opcode;
    c.nsid = info.nsid;
    build_prps(&c, nblocks << lba_shift);
    c.cdw10 = (uint32_t)slba;
    c.cdw11 = (uint32_t)(slba >> 32);
    c.cdw12 = (nblocks - 1u) & 0xFFFFu;
    return queue_submit_wait(&io_q, &c, NULL);
}

/*
 * Translate 512-byte sector requests to native blocks. On 4Kn namespaces a
 * write that covers a block only partially is read-modify-written.
 */
static bool do_io(bool write, uint64_t lba512, uint32_t count, uint8_t *rbuf, const uint8_t *wbuf) {
    if (!nvme_ready || count == 0) return false;
    const uint32_t spb = 1u << (lba_shift - 9);           /* 512-byte sectors per block */
    uint64_t end512 = lba512 + count;
    if (end512 > info.block_count * spb || end512 < lba512) return false;

    uint64_t pos = lba512;
    while (pos < end512) {
        uint64_t blk = pos / spb;
        uint32_t skip = (uint32_t)(pos % spb);             /* sectors before pos in blk */
        uint64_t want = end512 - pos;
        uint64_t blocks = (skip + want + spb - 1u) / spb;
        if (blocks > max_blocks_per_cmd) blocks = max_blocks_per_cmd;
        uint64_t covered = blocks * spb - skip;            /* sectors this chunk spans */
        uint32_t sectors = (uint32_t)(covered < want ? covered : want);
        uint32_t off = skip * 512u, len = sectors * 512u;

        spin_lock(&nvme_lock);
        bool ok;
        if (!write) {
            ok = rw_blocks(NVME_CMD_READ, blk, (uint32_t)blocks);
            if (ok) bounce_copy_out(rbuf + (pos - lba512) * 512u, off, len);
        } else {
            bool partial = (skip != 0) || ((skip + sectors) % spb != 0);
            ok = !partial || rw_blocks(NVME_CMD_READ, blk, (uint32_t)blocks);
            if (ok) {
                bounce_copy_in(wbuf + (pos - lba512) * 512u, off, len);
                ok = rw_blocks(NVME_CMD_WRITE, blk, (uint32_t)blocks);
            }
        }
        spin_unlock(&nvme_lock);
        if (!ok) return false;
        pos += sectors;
    }
    return true;
}

bool nvme_read_sectors(uint64_t lba, uint32_t sector_count, uint8_t *buffer) {
    return buffer && do_io(false, lba, sector_count, buffer, NULL);
}

bool nvme_write_sectors(uint64_t lba, uint32_t sector_count, const uint8_t *buffer) {
    return buffer && do_io(true, lba, sector_count, NULL, buffer);
}

bool nvme_flush(void) {
    if (!nvme_ready) return false;
    nvme_sqe_t c;
    memset(&c, 0, sizeof(c));
    c.cdw0 = NVME_CMD_FLUSH;
    c.nsid = info.nsid;
    spin_lock(&nvme_lock);
    bool ok = queue_submit_wait(&io_q, &c, NULL);
    spin_unlock(&nvme_lock);
    return ok;
}

void nvme_shutdown(void) {
    if (!regs || !nvme_ready) return;
    nvme_flush();
    uint64_t flags = spin_lock_irqsave(&nvme_lock);
    nvme_ready = false;
    uint32_t cc = rd32(NVME_REG_CC);
    wr32(NVME_REG_CC, (cc & ~NVME_CC_SHN_MASK) | NVME_CC_SHN_NORMAL);
    bool done = wait_csts(NVME_CSTS_SHST_MASK, NVME_CSTS_SHST_DONE, timeout_ms);
    spin_unlock_irqrestore(&nvme_lock, flags);
    kprintf("[NVMe] shutdown %s\n", done ? "complete" : "timed out");
}

bool nvme_is_available(void) { return nvme_ready; }

bool nvme_get_info(nvme_info_t *out) {
    if (!nvme_ready || !out) return false;
    *out = info;
    return true;
}

/* ------------------------------------------------------------------ */
/* Controller bring-up                                                 */

#ifdef ZARQAA_NVME_SELFTEST
/*
 * Test builds only: destructively writes the last sectors of the namespace.
 * The range starts off a 4 KiB boundary so 4Kn namespaces exercise the
 * read-modify-write path, and the neighbouring sectors must survive.
 */
static void nvme_selftest(void) {
    extern void *kmalloc(size_t size);
    extern void kfree(void *ptr);
    const uint32_t n = 11;
    uint64_t total = (info.block_count << lba_shift) >> 9;
    uint64_t lba = total - n - 3;
    uint8_t *before = kmalloc((n + 2) * 512u), *pat = kmalloc(n * 512u), *after = kmalloc((n + 2) * 512u);
    bool ok = before && pat && after && nvme_read_sectors(lba - 1, n + 2, before);
    for (uint32_t i = 0; ok && i < n * 512u; i++) pat[i] = (uint8_t)(i * 7u + 0x5A);
    ok = ok && nvme_write_sectors(lba, n, pat) && nvme_flush() &&
         nvme_read_sectors(lba - 1, n + 2, after);
    ok = ok && memcmp(after + 512, pat, n * 512u) == 0 &&
         memcmp(after, before, 512) == 0 &&
         memcmp(after + (n + 1) * 512u, before + (n + 1) * 512u, 512) == 0;
    kprintf("[NVMe] selftest %s (lba %llu, %u sectors, %u-byte blocks, %llu interrupts)\n",
            ok ? "PASS" : "FAIL", (unsigned long long)lba, n, info.block_size,
            (unsigned long long)irq_count);
    if (before) kfree(before);
    if (pat) kfree(pat);
    if (after) kfree(after);
}
#endif

/* ------------------------------------------------------------------ */
/* Controller bring-up                                                 */

static bool controller_reset_and_enable(uint64_t cap) {
    uint32_t cc = rd32(NVME_REG_CC);
    if (cc & NVME_CC_EN) {
        /* Firmware (UEFI) may have left it enabled; wait out any reset in progress. */
        wait_csts(NVME_CSTS_RDY, NVME_CSTS_RDY, timeout_ms);
        wr32(NVME_REG_CC, cc & ~NVME_CC_EN);
    }
    if (!wait_csts(NVME_CSTS_RDY, 0, timeout_ms)) {
        early_blog(BLOG_WARN, "NVMe", "controller did not leave ready state");
        return false;
    }

    if (!queue_alloc(&admin_q, 0, NVME_ADMIN_DEPTH)) return false;
    wr32(NVME_REG_AQA, ((NVME_ADMIN_DEPTH - 1u) << 16) | (NVME_ADMIN_DEPTH - 1u));
    wr64(NVME_REG_ASQ, admin_q.sq_phys);
    wr64(NVME_REG_ACQ, admin_q.cq_phys);
    wr32(NVME_REG_INTMS, 0xFFFFFFFFu);    /* polled driver */

    (void)cap;
    cc = NVME_CC_CSS_NVM | NVME_CC_MPS(12) | NVME_CC_AMS_RR |
         NVME_CC_IOSQES(6) | NVME_CC_IOCQES(4) | NVME_CC_EN;
    wr32(NVME_REG_CC, cc);
    if (!wait_csts(NVME_CSTS_RDY | NVME_CSTS_CFS, NVME_CSTS_RDY, timeout_ms)) {
        early_blog(BLOG_WARN, "NVMe", "controller failed to become ready");
        return false;
    }
    return true;
}

static bool create_io_queues(void) {
    nvme_sqe_t c;

    /* Request one I/O queue pair; controllers may require this first. */
    memset(&c, 0, sizeof(c));
    c.cdw0 = NVME_ADM_SET_FEAT;
    c.cdw10 = NVME_FEAT_NUM_QUEUES;
    c.cdw11 = 0;                          /* 0-based: one SQ, one CQ */
    admin_cmd(&c, NULL);

    if (!queue_alloc(&io_q, 1, NVME_IO_DEPTH)) return false;

    memset(&c, 0, sizeof(c));
    c.cdw0 = NVME_ADM_CREATE_CQ;
    c.prp1 = io_q.cq_phys;
    c.cdw10 = ((uint32_t)(io_q.depth - 1u) << 16) | io_q.qid;
    c.cdw11 = 1u | (use_irq ? 2u : 0u);  /* contiguous; IEN on MSI-X entry / MSI 0 */
    if (!admin_cmd(&c, NULL)) return false;

    memset(&c, 0, sizeof(c));
    c.cdw0 = NVME_ADM_CREATE_SQ;
    c.prp1 = io_q.sq_phys;
    c.cdw10 = ((uint32_t)(io_q.depth - 1u) << 16) | io_q.qid;
    c.cdw11 = ((uint32_t)io_q.qid << 16) | 1u;   /* bound to CQ 1, contiguous */
    return admin_cmd(&c, NULL);
}

/* Pick the first active namespace with a usable LBA format. */
static bool select_namespace(uint64_t scratch_phys, uint32_t nn) {
    const uint32_t *ids = (const uint32_t *)phys_to_virt(scratch_phys);
    uint32_t candidates[16];
    uint32_t ncand = 0;

    memset(phys_to_virt(scratch_phys), 0, NVME_PAGE_SIZE);
    if (identify(2, 0, scratch_phys)) {          /* active namespace ID list (NVMe 1.1+) */
        for (uint32_t i = 0; i < 1024 && ncand < 16 && ids[i]; i++) candidates[ncand++] = ids[i];
    }
    if (ncand == 0) {
        for (uint32_t n = 1; n <= nn && ncand < 16; n++) candidates[ncand++] = n;
    }

    for (uint32_t i = 0; i < ncand; i++) {
        uint32_t nsid = candidates[i];
        memset(phys_to_virt(scratch_phys), 0, NVME_PAGE_SIZE);
        if (!identify(0, nsid, scratch_phys)) continue;
        const uint8_t *ns = (const uint8_t *)phys_to_virt(scratch_phys);
        uint64_t nsze = *(const uint64_t *)(ns + 0);
        if (nsze == 0) continue;                  /* inactive */
        uint8_t flbas = ns[26];
        uint32_t fmt = (flbas & 0x0Fu) | ((uint32_t)((flbas >> 5) & 0x3u) << 4);
        uint32_t lbaf = *(const uint32_t *)(ns + 128 + fmt * 4u);
        uint32_t ms = lbaf & 0xFFFFu, lbads = (lbaf >> 16) & 0xFFu;
        if (lbads < 9 || lbads > 12) {
            kprintf("[NVMe] ns %u: unsupported block size 2^%u\n", nsid, lbads);
            continue;
        }
        if (ms != 0 && (flbas & 0x10u)) {
            kprintf("[NVMe] ns %u: extended-LBA metadata format not supported\n", nsid);
            continue;
        }
        info.nsid = nsid;
        info.block_count = nsze;
        info.block_size = 1u << lbads;
        lba_shift = lbads;
        return true;
    }
    return false;
}

static bool nvme_probe(const pci_device_t *dev) {
    if (nvme_ready) return false;          /* one boot disk controller for now */

    uint32_t bar0 = pci_read_config_dword(dev->bus, dev->device, dev->function, 0x10);
    if (bar0 & 1u) return false;           /* must be memory space */
    uint64_t phys = bar0 & ~0xFull;
    if (((bar0 >> 1) & 3u) == 2u)
        phys |= (uint64_t)pci_read_config_dword(dev->bus, dev->device, dev->function, 0x14) << 32;
    if (!phys) {
        early_blog(BLOG_WARN, "NVMe", "BAR0 not assigned by firmware");
        return false;
    }

    /* Memory space + bus master on, legacy INTx off (polled). */
    uint16_t cmd = pci_read_config_word(dev->bus, dev->device, dev->function, 0x04);
    cmd |= (1u << 1) | (1u << 2) | (1u << 10);
    pci_write_config_word(dev->bus, dev->device, dev->function, 0x04, cmd);

    vmm_map_mmio(kernel_pml4, phys + hhdm_offset, phys, PTE_PRESENT | PTE_WRITABLE | PTE_CACHE_DISABLE);
    regs = (volatile uint8_t *)(phys + hhdm_offset);

    uint64_t cap = rd64(NVME_REG_CAP);
    if (cap == ~0ull) { regs = NULL; return false; }
    db_stride = 4u << ((cap >> 32) & 0xFu);
    timeout_ms = (uint32_t)((cap >> 24) & 0xFFu) * 500u;
    if (timeout_ms == 0) timeout_ms = 500;
    uint32_t mqes = (uint32_t)(cap & 0xFFFFu) + 1u;
    uint32_t mpsmin = 12u + (uint32_t)((cap >> 48) & 0xFu);
    bool nvm_css = (cap >> 37) & 1u;

    /* Admin + I/O doorbells must be reachable. */
    uint64_t mmio_len = NVME_REG_DBS + 4u * db_stride;
    for (uint64_t off = NVME_PAGE_SIZE; off < mmio_len; off += NVME_PAGE_SIZE)
        vmm_map_mmio(kernel_pml4, phys + off + hhdm_offset, phys + off,
                     PTE_PRESENT | PTE_WRITABLE | PTE_CACHE_DISABLE);

    info.version = rd32(NVME_REG_VS);
    kprintf("[NVMe] %04x:%04x at %02x:%02x.%u BAR0=0x%llx v%u.%u MQES=%u DSTRD=%u TO=%ums\n",
            dev->vendor_id, dev->device_id, dev->bus, dev->device, dev->function,
            (unsigned long long)phys, info.version >> 16, (info.version >> 8) & 0xFFu,
            mqes, db_stride, timeout_ms);

    if (!nvm_css || mpsmin > 12u || mqes < 2u) {
        early_blog(BLOG_WARN, "NVMe", "controller lacks NVM command set or 4 KiB pages");
        regs = NULL;
        return false;
    }

    if (!controller_reset_and_enable(cap)) { regs = NULL; return false; }

    uint64_t scratch = pmm_alloc_zeroed();
    if (!scratch) { regs = NULL; return false; }

    if (!identify(1, 0, scratch)) {
        early_blog(BLOG_WARN, "NVMe", "IDENTIFY controller failed");
        regs = NULL;
        return false;
    }
    const uint8_t *idc = (const uint8_t *)phys_to_virt(scratch);
    copy_id_string(info.serial, idc + 4, 20);
    copy_id_string(info.model, idc + 24, 40);
    copy_id_string(info.firmware, idc + 64, 8);
    uint8_t mdts = idc[77];
    uint32_t nn = *(const uint32_t *)(idc + 516);

    uint32_t max_bytes = NVME_BOUNCE_PAGES * NVME_PAGE_SIZE;
    if (mdts && mdts < 20 && (NVME_PAGE_SIZE << mdts) < max_bytes)
        max_bytes = NVME_PAGE_SIZE << mdts;
    info.max_transfer = max_bytes;

    if (!select_namespace(scratch, nn)) {
        early_blog(BLOG_WARN, "NVMe", "no usable namespace");
        regs = NULL;
        return false;
    }
    max_blocks_per_cmd = max_bytes >> lba_shift;

    /* Completion interrupts: MSI-X entry 0 (or MSI) carries the I/O CQ. */
    static int vector = -1;
    if (vector < 0) vector = msi_alloc_vector(nvme_irq, NULL);
    if (vector >= 0) {
        const char *kind = pci_enable_message_irq(dev, (uint8_t)vector);
        if (kind) {
            if (strcmp(kind, "MSI") == 0) wr32(NVME_REG_INTMC, 1u);   /* plain MSI honours INTMS */
            irq_kind = kind;
            use_irq = true;
        }
    }

    if (!create_io_queues()) {
        early_blog(BLOG_WARN, "NVMe", "I/O queue creation failed");
        regs = NULL;
        return false;
    }

    for (uint32_t i = 0; i < NVME_BOUNCE_PAGES; i++) {
        bounce_phys[i] = pmm_alloc_zeroed();
        if (!bounce_phys[i]) { regs = NULL; return false; }
    }
    prp_list_phys = scratch;              /* identify data no longer needed */

    info.pci_bus = dev->bus;
    info.pci_device = dev->device;
    info.pci_function = dev->function;
    info.pci_vendor = dev->vendor_id;
    info.pci_dev_id = dev->device_id;
    info.mmio_phys = phys;
    nvme_ready = true;

    uint64_t mib = (info.block_count << lba_shift) >> 20;
    kprintf("[NVMe] '%s' SN=%s FW=%s ns=%u: %llu x %u-byte blocks (%llu MiB), max xfer %u KiB, irq=%s\n",
            info.model, info.serial, info.firmware, info.nsid,
            (unsigned long long)info.block_count, info.block_size,
            (unsigned long long)mib, info.max_transfer / 1024u, irq_kind);
    early_blog(BLOG_OK, "NVMe", "NVMe SSD online");
#ifdef ZARQAA_NVME_SELFTEST
    nvme_selftest();
#endif
    return true;
}

void nvme_init(void) {
    static pci_driver_t drv = {
        .name       = "NVM Express Controller",
        .match_type = DRIVER_MATCH_CLASS_PROGIF,
        .class_code = 0x01,
        .subclass   = 0x08,
        .prog_if    = 0x02,
        .init       = nvme_probe,
    };
    driver_register(&drv);
}
