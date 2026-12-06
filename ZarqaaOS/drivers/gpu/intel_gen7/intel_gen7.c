/*
 * ZarqaaOS — Intel Gen7 (Ivy Bridge) render-engine bring-up, first slice.
 *
 * Scope of this file:
 *   - expose MMIO from the already-initialised GMA driver;
 *   - apply the GT-level Ivy Bridge workarounds from the pinned Linux source;
 *   - allocate and program a 16 KiB RCS ring using the same GGTT/ring pattern
 *     that the in-tree BLT ring already uses on real hardware.
 *
 * It also appends the Gen7 flush/BB_START/breadcrumb sequence to the ring.
 * It does NOT yet wait on the seqno fence or clear residual render state;
 * those are the next slices.
 */
#include "intel_gen7.h"
#include "intel_gen7_regs.h"
#include "intel_gen7_wa.h"
#include "intel_gen7_pte.h"
#include "intel_gen7_ring.h"
#include "gen7_renderclear.h"
#include "gen7_3d_shaders.h"
#include "gen7_3d_state.h"
#include "../intel_gma.h"
#include "../intel_gpu.h"

#include "kernel/pmm.h"
#include "drivers/pit.h"
#include "zarqaa/string.h"

extern uint64_t hhdm_offset;

/* Render Command Streamer (RCS) ring registers, Gen7. */
#define GEN7_RCS_RING_TAIL   0x20030u
#define GEN7_RCS_RING_HEAD   0x20034u
#define GEN7_RCS_RING_START  0x20038u
#define GEN7_RCS_RING_CTL    0x2003Cu

#define GEN7_RCS_RING_PAGES  4u                 /* 16 KiB */
#define GEN7_RCS_RING_BYTES  (GEN7_RCS_RING_PAGES * PAGE_SIZE)
#define GEN7_RCS_RING_GTT    (48u * 1024u * 1024u)
#define GEN7_SCRATCH_GTT     (64u * 1024u * 1024u)
#define GEN7_SCRATCH_PAGES   1u

static struct {
    bool active;
    bool hsw;
    uint32_t ring_phys;
    uint32_t ring_gtt;
    volatile uint32_t *ring_virt;
    uint32_t ring_dwords;
    uint32_t tail;
    uint32_t scratch_gtt;
    volatile uint32_t *scratch_virt; /* HHDM view: [0]=flush, [2..3]=seqno qword */
    uint32_t seqno;
    uint32_t batch_gtt;
    volatile uint32_t *batch_virt;
    bool batch_ready;
    uint32_t target_gtt;
    uint32_t target_phys;
    volatile uint32_t *target_virt;
    uint32_t state_gtt;
    uint32_t *state_virt;
    bool target_ready;
    uint32_t vs_gtt;
    uint32_t vs_phys;
    uint32_t ps_gtt;
    uint32_t ps_phys;
    bool shaders_ready;
} g_gen7;

static void gen7_ring_flush(uint32_t start, uint32_t end);

uint32_t intel_gen7_mmio_read32(uint32_t offset)
{
    return intel_gma_mmio_read32(offset);
}

void intel_gen7_mmio_write32(uint32_t offset, uint32_t value)
{
    intel_gma_mmio_write32(offset, value);
}

bool intel_gen7_is_active(void)
{
    return g_gen7.active;
}

/* Gen6/Gen7 GGTT helpers (port of gen6_ggtt_clear_range/insert_page). */
static void gen7_ggtt_clear_range(uint32_t gtt_offset, uint32_t pages)
{
    for (uint32_t i = 0; i < pages; ++i)
        intel_gma_gtt_write32(gtt_offset + i * GEN7_GTT_PAGE_SIZE, 0);
}

static bool gen7_ggtt_insert_pages(uint32_t gtt_offset, uint32_t phys,
                                   uint32_t pages, gen7_cache_t cache)
{
    if ((gtt_offset & (GEN7_GTT_PAGE_SIZE - 1)) ||
        (phys & (GEN7_GTT_PAGE_SIZE - 1)))
        return false;

    uint32_t addr = phys;
    for (uint32_t i = 0; i < pages; ++i) {
        uint32_t pte = g_gen7.hsw
            ? hsw_pte_encode(addr, cache != GEN7_CACHE_NONE)
            : gen7_pte_encode(addr, cache);
        intel_gma_gtt_write32(gtt_offset + i * GEN7_GTT_PAGE_SIZE, pte);
        addr += GEN7_GTT_PAGE_SIZE;
    }
    return true;
}

/* Reserve `dwords` of contiguous ring space, padding a wrap with MI_NOOP. */
static uint32_t *gen7_ring_begin(uint32_t dwords)
{
    if (!g_gen7.active || !g_gen7.ring_virt || dwords == 0) return NULL;
    if (g_gen7.tail + dwords > g_gen7.ring_dwords) {
        uint32_t pad_start = g_gen7.tail;
        for (uint32_t i = pad_start; i < g_gen7.ring_dwords; ++i)
            g_gen7.ring_virt[i] = GEN7_MI_NOOP;
        /* The pad is not covered by the post-wrap advance flush. */
        gen7_ring_flush(pad_start, g_gen7.ring_dwords);
        g_gen7.tail = 0;
    }
    uint32_t *cs = (uint32_t *)(g_gen7.ring_virt + g_gen7.tail);
    g_gen7.tail += dwords;
    return cs;
}

/* Flush the CPU cache lines covering [start, end) dwords so the uncached GPU
 * PTE view observes the command bytes, then publish the new tail. */
static void gen7_ring_flush(uint32_t start, uint32_t end)
{
    if (start >= end || !g_gen7.ring_virt) return;
    uint8_t *p = (uint8_t *)(g_gen7.ring_virt + start);
    uint8_t *e = (uint8_t *)(g_gen7.ring_virt + end);
    for (; p < e; p += 64)
        __asm__ volatile("clflush (%0)" :: "r"(p) : "memory");
}

static void gen7_ring_advance(uint32_t start)
{
    __asm__ volatile("sfence" ::: "memory");
    if (start < g_gen7.tail) {
        gen7_ring_flush(start, g_gen7.tail);
    } else {
        gen7_ring_flush(start, g_gen7.ring_dwords);
        gen7_ring_flush(0, g_gen7.tail);
    }
    intel_gen7_mmio_write32(GEN7_RCS_RING_TAIL, g_gen7.tail * sizeof(uint32_t));
}

uint32_t intel_gen7_last_seqno(void)
{
    return g_gen7.seqno;
}

/*
 * Submit one batch: flush + invalidate, MI_BATCH_BUFFER_START, then a
 * PIPE_CONTROL seqno write and user interrupt. The caller owns `batch_gtt`
 * (a GGTT address) and the batch must end with MI_BATCH_BUFFER_END.
 */
bool intel_gen7_submit_batch(uint32_t batch_gtt)
{
    if (!g_gen7.active || !batch_gtt) return false;

    enum { FLUSH_DWORDS = 8, BB_DWORDS = 2, BC_DWORDS = 6 };
    uint32_t start = g_gen7.tail;
    uint32_t *cs = gen7_ring_begin(FLUSH_DWORDS + BB_DWORDS + BC_DWORDS);
    if (!cs) return false;
    if (g_gen7.tail < start) start = 0; /* wrapped: flush the padded head too */

    int n = 0;
    n += gen7_emit_flush_rcs(cs + n,
                             GEN7_EMIT_FLUSH | GEN7_EMIT_INVALIDATE,
                             g_gen7.scratch_gtt);
    n += gen7_emit_bb_start(cs + n, batch_gtt);
    g_gen7.seqno++;
    /* QW_WRITE targets an 8-byte-aligned seqno slot after the flush dword. */
    n += gen7_emit_breadcrumb_rcs(cs + n, g_gen7.scratch_gtt + 8,
                                  g_gen7.seqno);
    if (n != FLUSH_DWORDS + BB_DWORDS + BC_DWORDS) {
        kprintf("[Gen7] submission layout mismatch (%d dwords)\n", n);
        return false;
    }
    gen7_ring_advance(start);

    kprintf("[Gen7] submitted batch 0x%x (seqno %u, tail 0x%x)\n",
            batch_gtt, g_gen7.seqno, g_gen7.tail * 4u);
    return true;
}

/*
 * Poll the seqno dword written by the breadcrumb PIPE_CONTROL. The GPU writes
 * memory through its uncached GGTT PTE; the CPU holds the same page in its
 * write-back cache, so clflush the slot before every read.
 */
bool intel_gen7_wait_seqno(uint32_t seqno, uint32_t timeout_ms)
{
    if (!g_gen7.active || !g_gen7.scratch_virt) return false;

    volatile uint32_t *slot = &g_gen7.scratch_virt[2];
    uint32_t start = (uint32_t)pit_get_ms();

    for (;;) {
        __asm__ volatile("clflush (%0)" :: "r"(slot) : "memory");
        __asm__ volatile("lfence" ::: "memory");
        uint32_t seen = *slot;
        if (seen >= seqno) return true;

        if ((uint32_t)(pit_get_ms() - start) >= timeout_ms) {
            kprintf("[Gen7] seqno wait timeout: seen %u want %u\n", seen, seqno);
            return false;
        }
        __asm__ volatile("pause");
    }
}

/* Submit and wait for the breadcrumb. timeout_ms=0 means "don't wait". */
bool intel_gen7_submit_batch_sync(uint32_t batch_gtt, uint32_t timeout_ms)
{
    if (!intel_gen7_submit_batch(batch_gtt)) return false;
    if (!timeout_ms) return true;
    return intel_gen7_wait_seqno(g_gen7.seqno, timeout_ms);
}

#define GEN7_CLEAR_GTT   (80u * 1024u * 1024u)
#define GEN7_BATCH_GTT   (72u * 1024u * 1024u)
#define GEN7_3D_TARGET_GTT (112u * 1024u * 1024u)
#define GEN7_3D_STATE_GTT  (116u * 1024u * 1024u)
#define GEN7_3D_VS_GTT     (120u * 1024u * 1024u)
#define GEN7_3D_PS_GTT     (124u * 1024u * 1024u)
#define GEN7_3D_TARGET_W   256u
#define GEN7_3D_TARGET_H   256u
#define GEN7_3D_TARGET_PITCH (GEN7_3D_TARGET_W * 4u)

bool intel_gen7_renderclear(unsigned int gt, uint32_t timeout_ms)
{
    if (!g_gen7.active || (gt != 1 && gt != 2)) return false;
    if (g_gen7.hsw) {
        kprintf("[Gen7] Haswell clear kernel not ported yet\n");
        return false;
    }

    static uint32_t clear_phys, clear_gtt;
    static uint32_t *clear_virt;

    if (!clear_virt) {
        uint32_t pages = (GEN7_CLEAR_BATCH_BYTES + PAGE_SIZE - 1) / PAGE_SIZE;
        uint64_t phys = pmm_alloc_blocks_low32(pages);
        if (!phys || phys > 0xFFFFFFFFull) {
            kprintf("[Gen7] clear batch allocation failed\n");
            return false;
        }
        clear_phys = (uint32_t)phys;
        clear_gtt = GEN7_CLEAR_GTT;
        clear_virt = (uint32_t *)(phys + hhdm_offset);
        gen7_ggtt_clear_range(clear_gtt, pages);
        if (!gen7_ggtt_insert_pages(clear_gtt, clear_phys, pages, GEN7_CACHE_NONE)) {
            kprintf("[Gen7] clear batch GGTT mapping failed\n");
            clear_virt = NULL;
            return false;
        }
    }

    uint32_t dwords = gen7_build_renderclear_batch(clear_virt, clear_gtt, gt);
    if (!dwords) {
        kprintf("[Gen7] clear batch build failed\n");
        return false;
    }

    /* Whole batch (surface + state) must reach memory before the GPU reads it. */
    uint8_t *p = (uint8_t *)clear_virt;
    uint8_t *e = p + GEN7_CLEAR_BATCH_BYTES;
    for (; p < e; p += 64)
        __asm__ volatile("clflush (%0)" :: "r"(p) : "memory");
    __asm__ volatile("sfence" ::: "memory");

    kprintf("[Gen7] submitting render-clear batch (%u dwords)\n", dwords);
    return intel_gen7_submit_batch_sync(clear_gtt, timeout_ms);
}

uint32_t intel_gen7_ring_gtt(void)
{
    return g_gen7.active ? g_gen7.ring_gtt : 0;
}

/* Poll a GT register until (value & mask) == want. Returns false on timeout.
 * Only used after boot (manual selftest), so the PIT tick counter advances. */
static bool hsw_wait_reg(uint32_t reg, uint32_t mask, uint32_t want,
                         uint32_t timeout_ms)
{
    uint32_t start = (uint32_t)pit_get_ms();
    for (;;) {
        uint32_t v = intel_gen7_mmio_read32(reg);
        if ((v & mask) == want) return true;
        if ((uint32_t)(pit_get_ms() - start) >= timeout_ms) {
            kprintf("[Gen7] HSW wait reg 0x%x: 0x%08x (mask 0x%x want 0x%x)\n",
                    reg, v, mask, want);
            return false;
        }
        __asm__ volatile("pause");
    }
}

/* Haswell force wake (Linux intel_uncore.c: FORCEWAKE_MT / ACK_HSW).
 * The GT must be awake before any RCS/GT register access. We hold the kernel
 * forcewake reference for the rest of the selftest. */
static bool hsw_force_wake_get(void)
{
    /* Clear stale forcewake bits: REG_MASKED_FIELD(0xffff, 0). */
    intel_gen7_mmio_write32(HSW_FORCEWAKE_MT.reg, 0xFFFF0000u);
    if (!hsw_wait_reg(HSW_FORCEWAKE_ACK.reg, HSW_FORCEWAKE_KERNEL, 0, 50))
        return false;

    /* Request the kernel forcewake bit: REG_MASKED_FIELD(1, 1). */
    intel_gen7_mmio_write32(HSW_FORCEWAKE_MT.reg, 0x00010001u);
    if (!hsw_wait_reg(HSW_FORCEWAKE_ACK.reg, HSW_FORCEWAKE_KERNEL,
                      HSW_FORCEWAKE_KERNEL, 50))
        return false;

    /* WaRsForcewakeWaitTC0: wait until the GT thread reports C0. */
    if (!hsw_wait_reg(HSW_GT_THREAD_STATUS.reg, HSW_GT_THREAD_CORE_MASK, 0, 5))
        kprintf("[Gen7] HSW GT thread status did not reach C0; continuing\n");

    return true;
}

bool intel_gen7_selftest(bool run_clear)
{
    kprintf("[Gen7 TEST] 8086:%04x gen=%d mmio=%p\n",
            intel_gma_device_id(), intel_gma_generation(),
            (void *)intel_gma_mmio_base());

    bool ok = intel_gen7_init();
    kprintf("[Gen7 TEST] init=%s hsw=%d active=%d ring_gtt=0x%x seqno=%u\n",
            ok ? "PASS" : "FAIL", g_gen7.hsw ? 1 : 0,
            g_gen7.active ? 1 : 0, g_gen7.ring_gtt, g_gen7.seqno);
    if (g_gen7.active) {
        uint32_t ctl = intel_gen7_mmio_read32(GEN7_RCS_RING_CTL);
        uint32_t head = intel_gen7_mmio_read32(GEN7_RCS_RING_HEAD);
        uint32_t tail = intel_gen7_mmio_read32(GEN7_RCS_RING_TAIL);
        kprintf("[Gen7 TEST] RCS CTL=0x%08x HEAD=0x%05x TAIL=0x%05x\n",
                ctl, head, tail);
    }

    if (ok && run_clear) {
        bool cleared = intel_gen7_renderclear(2, 1000);
        kprintf("[Gen7 TEST] clear=%s seqno=%u\n",
                cleared ? "PASS" : "FAIL", g_gen7.seqno);
        ok = ok && cleared;
    }

    kprintf("[Gen7 TEST] result=%s\n", ok ? "PASS" : "FAIL");
    return ok;
}

static bool gen7_init_common(bool full)
{
    if (g_gen7.active) return true;
    if (!intel_gma_ready() || intel_gma_mmio_base() == NULL) return false;
    if (intel_gma_generation() != 7) return false;

    uint16_t id = intel_gma_device_id();
    const intel_gpu_identity_t *identity = intel_gpu_lookup(id);
    bool ivb = identity && identity->family == INTEL_GPU_FAMILY_IVY_BRIDGE;
    bool hsw = identity && identity->family == INTEL_GPU_FAMILY_HASWELL;
    if (!ivb && !hsw) {
        kprintf("[Gen7] 8086:%04x is Gen7 but not IVB/Haswell; render port skipped\n", id);
        return false;
    }

    memset(&g_gen7, 0, sizeof(g_gen7));
    g_gen7.hsw = hsw;

    if (hsw) {
        /* HSW GT workarounds and the HSW clear kernel are a separate port.
         * Force wake is mandatory before touching any RCS/GT register; abort
         * without a single RCS write if the ACK never arrives. */
        kprintf("[Gen7] Haswell force wake...\n");
        if (!hsw_force_wake_get()) {
            kprintf("[Gen7] Haswell force wake failed; RCS registers untouched\n");
            return false;
        }
        kprintf("[Gen7] Haswell force wake ACK ok\n");

        if (!full) {
            /* Read-only probe: force wake is up, but do not program the ring
             * and do not touch any GT workaround register yet. */
            uint32_t probe = intel_gen7_mmio_read32(GEN7_RCS_RING_CTL);
            if (probe == 0xFFFFFFFFu) {
                kprintf("[Gen7] HSW probe: RCS MMIO unreliable (0xFFFFFFFF)\n");
                return false;
            }
            kprintf("[Gen7] HSW probe: force wake + RCS CTL=0x%08x; ring untouched\n",
                    probe);
            return true;
        }

        intel_gen7_hsw_gt_workarounds();
        kprintf("[Gen7] Haswell GT workarounds applied\n");

        /* Probe one RCS register before writing anything. A dead/unpowered GT
         * usually reads back 0xFFFFFFFF; abort instead of programming the ring. */
        uint32_t probe = intel_gen7_mmio_read32(GEN7_RCS_RING_CTL);
        if (probe == 0xFFFFFFFFu) {
            kprintf("[Gen7] HSW RCS MMIO unreliable (0xFFFFFFFF); aborting\n");
            return false;
        }
        kprintf("[Gen7] HSW RCS CTL before init: 0x%08x\n", probe);
    } else {
        if (!full) {
            kprintf("[Gen7] probe is Haswell-only; ring untouched\n");
            return false;
        }
        /* GT-level workarounds (ivb_gt_workarounds_init). */
        intel_gen7_ivb_gt_workarounds();
        kprintf("[Gen7] Ivy Bridge GT workarounds applied\n");
    }

    /* Allocate a physically-contiguous low-4G ring and map it in the GGTT. */
    uint64_t phys = pmm_alloc_blocks_low32(GEN7_RCS_RING_PAGES);
    if (!phys || phys > 0xFFFFFFFFull) {
        kprintf("[Gen7] RCS ring allocation failed\n");
        return false;
    }
    g_gen7.ring_phys = (uint32_t)phys;
    g_gen7.ring_gtt = GEN7_RCS_RING_GTT;

    memset((void *)(phys + hhdm_offset), 0, GEN7_RCS_RING_BYTES);

    /* The CPU writes the ring through the HHDM, so map it uncached: the GPU
     * must observe command bytes without relying on LLC coherency/flushes. */
    gen7_ggtt_clear_range(g_gen7.ring_gtt, GEN7_RCS_RING_PAGES);
    if (!gen7_ggtt_insert_pages(g_gen7.ring_gtt, g_gen7.ring_phys,
                                GEN7_RCS_RING_PAGES, GEN7_CACHE_NONE)) {
        kprintf("[Gen7] RCS ring GGTT mapping failed\n");
        return false;
    }
    g_gen7.ring_virt = (volatile uint32_t *)(phys + hhdm_offset);
    g_gen7.ring_dwords = GEN7_RCS_RING_BYTES / sizeof(uint32_t);

    /* Scratch dword(s) for PIPE_CONTROL post-sync writes and the seqno. */
    uint64_t scratch = pmm_alloc_blocks_low32(GEN7_SCRATCH_PAGES);
    if (!scratch || scratch > 0xFFFFFFFFull) {
        kprintf("[Gen7] scratch page allocation failed\n");
        return false;
    }
    memset((void *)(scratch + hhdm_offset), 0, GEN7_SCRATCH_PAGES * PAGE_SIZE);
    g_gen7.scratch_virt = (volatile uint32_t *)(scratch + hhdm_offset);
    g_gen7.scratch_gtt = GEN7_SCRATCH_GTT;
    gen7_ggtt_clear_range(g_gen7.scratch_gtt, GEN7_SCRATCH_PAGES);
    if (!gen7_ggtt_insert_pages(g_gen7.scratch_gtt, (uint32_t)scratch,
                                GEN7_SCRATCH_PAGES, GEN7_CACHE_NONE)) {
        kprintf("[Gen7] scratch GGTT mapping failed\n");
        return false;
    }

    /* Program the ring exactly like the working BLT ring: disable, clear
     * head/tail, publish the GGTT start, then size|valid. */
    intel_gen7_mmio_write32(GEN7_RCS_RING_CTL, 0);
    intel_gen7_mmio_write32(GEN7_RCS_RING_HEAD, 0);
    intel_gen7_mmio_write32(GEN7_RCS_RING_TAIL, 0);
    intel_gen7_mmio_write32(GEN7_RCS_RING_START, g_gen7.ring_gtt);
    intel_gen7_mmio_write32(GEN7_RCS_RING_CTL,
                            ((GEN7_RCS_RING_PAGES - 1) << 12) | 1u);

    g_gen7.active = true;
    kprintf("[Gen7] RCS ring ready: %u KiB at GGTT 0x%x (phys 0x%x)\n",
            GEN7_RCS_RING_BYTES / 1024, g_gen7.ring_gtt, g_gen7.ring_phys);
    return true;
}

bool intel_gen7_init(void)
{
    return gen7_init_common(true);
}

bool intel_gen7_probe(void)
{
    return gen7_init_common(false);
}

bool intel_gen7_selftest_probe(void)
{
    kprintf("[Gen7 TEST] 8086:%04x gen=%d mmio=%p\n",
            intel_gma_device_id(), intel_gma_generation(),
            (void *)intel_gma_mmio_base());

    bool ok = intel_gen7_probe();
    kprintf("[Gen7 TEST] probe=%s hsw=%d active=%d\n",
            ok ? "PASS" : "FAIL", g_gen7.hsw ? 1 : 0,
            g_gen7.active ? 1 : 0);
    kprintf("[Gen7 TEST] result=%s\n", ok ? "PASS" : "FAIL");
    return ok;
}

/* Submit one real command buffer: a single MI_BATCH_BUFFER_END. This proves
 * the RCS is executing from the GGTT ring and that the seqno fence completes,
 * without any 3D state or shaders. */
bool intel_gen7_test_batch(void)
{
    if (!g_gen7.active) return false;

    if (!g_gen7.batch_ready) {
        uint64_t phys = pmm_alloc_blocks_low32(1);
        if (!phys || phys > 0xFFFFFFFFull) {
            kprintf("[Gen7] batch page allocation failed\n");
            return false;
        }
        volatile uint32_t *v = (volatile uint32_t *)(phys + hhdm_offset);
        memset((void *)v, 0, PAGE_SIZE);
        v[0] = 0x05000000u; /* MI_BATCH_BUFFER_END */
        __asm__ volatile("clflush (%0)" :: "r"(v) : "memory");
        __asm__ volatile("sfence" ::: "memory");

        gen7_ggtt_clear_range(GEN7_BATCH_GTT, 1);
        if (!gen7_ggtt_insert_pages(GEN7_BATCH_GTT, (uint32_t)phys, 1,
                                    GEN7_CACHE_NONE)) {
            kprintf("[Gen7] batch GGTT mapping failed\n");
            return false;
        }
        g_gen7.batch_gtt = GEN7_BATCH_GTT;
        g_gen7.batch_virt = v;
        g_gen7.batch_ready = true;
    }

    bool ok = intel_gen7_submit_batch_sync(g_gen7.batch_gtt, 1000);
    kprintf("[Gen7 TEST] batch=%s seqno=%u\n",
            ok ? "PASS" : "FAIL", g_gen7.seqno);
    return ok;
}

bool intel_gen7_selftest_batch(void)
{
    kprintf("[Gen7 TEST] 8086:%04x gen=%d mmio=%p\n",
            intel_gma_device_id(), intel_gma_generation(),
            (void *)intel_gma_mmio_base());

    bool ok = intel_gen7_init();
    if (ok)
        ok = intel_gen7_test_batch();

    kprintf("[Gen7 TEST] batch result=%s\n", ok ? "PASS" : "FAIL");
    return ok;
}

/* First 3D-pipeline slice: PIPELINE_SELECT(3D) followed by batch end. No
 * geometry or render target yet; this only proves the command streamer accepts
 * the 3D pipeline switch after the media-style batch path. */
bool intel_gen7_test_3d_select(void)
{
    if (!g_gen7.active) return false;

    if (!g_gen7.batch_ready || !g_gen7.batch_virt) {
        if (!intel_gen7_test_batch()) return false;
    }

    volatile uint32_t *v = g_gen7.batch_virt;
    v[0] = 0x69040000u; /* PIPELINE_SELECT: CommandType 3, 3D, selection=0 */
    v[1] = 0x05000000u; /* MI_BATCH_BUFFER_END */
    __asm__ volatile("clflush (%0)" :: "r"(&v[0]) : "memory");
    __asm__ volatile("clflush (%0)" :: "r"(&v[1]) : "memory");
    __asm__ volatile("sfence" ::: "memory");

    bool ok = intel_gen7_submit_batch_sync(g_gen7.batch_gtt, 1000);
    kprintf("[Gen7 TEST] 3d-select=%s seqno=%u\n",
            ok ? "PASS" : "FAIL", g_gen7.seqno);
    return ok;
}

bool intel_gen7_selftest_3d_select(void)
{
    kprintf("[Gen7 TEST] 8086:%04x gen=%d mmio=%p\n",
            intel_gma_device_id(), intel_gma_generation(),
            (void *)intel_gma_mmio_base());

    bool ok = intel_gen7_init();
    if (ok)
        ok = intel_gen7_test_3d_select();

    kprintf("[Gen7 TEST] 3d-select result=%s\n", ok ? "PASS" : "FAIL");
    return ok;
}

/* Stage B: 3D pipeline select + clipped drawing rectangle (0,0)-(255,255).
 * No render target or shaders yet; this proves the 3D viewport/rectangle state
 * packet is accepted before we add surfaces and geometry. */
bool intel_gen7_test_3d_rect(void)
{
    if (!g_gen7.active) return false;

    if (!g_gen7.batch_ready || !g_gen7.batch_virt) {
        if (!intel_gen7_test_batch()) return false;
    }

    volatile uint32_t *v = g_gen7.batch_virt;
    v[0] = 0x69040000u; /* PIPELINE_SELECT 3D */
    v[1] = 0x79000002u; /* 3DSTATE_DRAWING_RECTANGLE, DWordLength=2 */
    v[2] = 0x00000000u; /* ClippedDrawingRectangle XMin=0, YMin=0 */
    v[3] = 0x00FF00FFu; /* XMax=255, YMax=255 */
    v[4] = 0x00000000u; /* DrawingRectangleOrigin 0,0 */
    v[5] = 0x05000000u; /* MI_BATCH_BUFFER_END */
    for (int i = 0; i < 6; i++)
        __asm__ volatile("clflush (%0)" :: "r"(&v[i]) : "memory");
    __asm__ volatile("sfence" ::: "memory");

    bool ok = intel_gen7_submit_batch_sync(g_gen7.batch_gtt, 1000);
    kprintf("[Gen7 TEST] 3d-rect=%s seqno=%u\n",
            ok ? "PASS" : "FAIL", g_gen7.seqno);
    return ok;
}

/* Allocate a 256x256 BGRA render target and a SURFACE_STATE for it. The state
 * is intentionally not bound to a shader yet; this is the target foundation
 * for the VS/PS + 3DPRIMITIVE stage. */
static bool gen7_setup_3d_target(void)
{
    if (g_gen7.target_ready) return true;

    uint32_t bytes = GEN7_3D_TARGET_PITCH * GEN7_3D_TARGET_H;
    uint32_t pages = (bytes + PAGE_SIZE - 1) / PAGE_SIZE;
    uint64_t phys = pmm_alloc_blocks_low32(pages);
    if (!phys || phys > 0xFFFFFFFFull) {
        kprintf("[Gen7] 3D target allocation failed (%u pages)\n", pages);
        return false;
    }
    uint8_t *v = (uint8_t *)(phys + hhdm_offset);
    for (uint32_t y = 0; y < GEN7_3D_TARGET_H; y++) {
        uint32_t *row = (uint32_t *)(v + y * GEN7_3D_TARGET_PITCH);
        for (uint32_t x = 0; x < GEN7_3D_TARGET_W; x++)
            row[x] = 0xFF202040u; /* deep blue-grey, visible if we later present */
    }
    for (uint32_t off = 0; off < bytes; off += 64)
        __asm__ volatile("clflush (%0)" :: "r"(v + off) : "memory");
    __asm__ volatile("sfence" ::: "memory");

    uint32_t target_gtt = GEN7_3D_TARGET_GTT;
    gen7_ggtt_clear_range(target_gtt, pages);
    if (!gen7_ggtt_insert_pages(target_gtt, (uint32_t)phys, pages,
                                GEN7_CACHE_NONE)) {
        kprintf("[Gen7] 3D target GGTT mapping failed\n");
        return false;
    }

    uint64_t state_phys = pmm_alloc_blocks_low32(1);
    if (!state_phys || state_phys > 0xFFFFFFFFull) {
        kprintf("[Gen7] 3D surface-state allocation failed\n");
        return false;
    }
    uint32_t *ss = (uint32_t *)(state_phys + hhdm_offset);
    gen7_fill_3d_state(ss, target_gtt, GEN7_3D_TARGET_PITCH,
                       GEN7_3D_TARGET_W, GEN7_3D_TARGET_H,
                       g_gen7.hsw ? 1 : 0);
    for (uint32_t off = 0; off < PAGE_SIZE; off += 64)
        __asm__ volatile("clflush (%0)" :: "r"((uint8_t *)ss + off) : "memory");
    __asm__ volatile("sfence" ::: "memory");

    uint32_t state_gtt = GEN7_3D_STATE_GTT;
    gen7_ggtt_clear_range(state_gtt, 1);
    if (!gen7_ggtt_insert_pages(state_gtt, (uint32_t)state_phys, 1,
                                GEN7_CACHE_NONE)) {
        kprintf("[Gen7] 3D surface-state GGTT mapping failed\n");
        return false;
    }

    g_gen7.target_gtt = target_gtt;
    g_gen7.target_phys = (uint32_t)phys;
    g_gen7.target_virt = (volatile uint32_t *)v;
    g_gen7.state_gtt = state_gtt;
    g_gen7.state_virt = ss;
    g_gen7.target_ready = true;
    kprintf("[Gen7] 3D target: %ux%u GGTT 0x%x (phys 0x%x), state 0x%x\n",
            GEN7_3D_TARGET_W, GEN7_3D_TARGET_H, target_gtt,
            g_gen7.target_phys, state_gtt);
    return true;
}

bool intel_gen7_test_3d_target(void)
{
    if (!g_gen7.active) return false;
    if (!gen7_setup_3d_target()) return false;

    if (!g_gen7.batch_ready || !g_gen7.batch_virt) {
        if (!intel_gen7_test_batch()) return false;
    }

    volatile uint32_t *v = g_gen7.batch_virt;
    v[0] = 0x69040000u; /* PIPELINE_SELECT 3D */
    v[1] = 0x79000002u; /* 3DSTATE_DRAWING_RECTANGLE */
    v[2] = 0x00000000u;
    v[3] = 0x00FF00FFu;
    v[4] = 0x00000000u;
    v[5] = 0x05000000u; /* MI_BATCH_BUFFER_END */
    for (int i = 0; i < 6; i++)
        __asm__ volatile("clflush (%0)" :: "r"(&v[i]) : "memory");
    __asm__ volatile("sfence" ::: "memory");

    bool ok = intel_gen7_submit_batch_sync(g_gen7.batch_gtt, 1000);
    kprintf("[Gen7 TEST] 3d-target=%s seqno=%u\n",
            ok ? "PASS" : "FAIL", g_gen7.seqno);
    return ok;
}

bool intel_gen7_selftest_3d_target(void)
{
    kprintf("[Gen7 TEST] 8086:%04x gen=%d mmio=%p\n",
            intel_gma_device_id(), intel_gma_generation(),
            (void *)intel_gma_mmio_base());

    bool ok = intel_gen7_init();
    if (ok)
        ok = intel_gen7_test_3d_target();

    kprintf("[Gen7 TEST] 3d-target result=%s\n", ok ? "PASS" : "FAIL");
    return ok;
}

/* Upload the assembled VS/PS into GGTT-backed, uncached instruction pages. */
static bool gen7_upload_3d_shaders(void)
{
    if (g_gen7.shaders_ready) return true;

    uint64_t vs_phys = pmm_alloc_blocks_low32(1);
    uint64_t ps_phys = pmm_alloc_blocks_low32(1);
    if (!vs_phys || vs_phys > 0xFFFFFFFFull ||
        !ps_phys || ps_phys > 0xFFFFFFFFull) {
        kprintf("[Gen7] 3D shader page allocation failed\n");
        return false;
    }

    uint8_t *vs = (uint8_t *)(vs_phys + hhdm_offset);
    uint8_t *ps = (uint8_t *)(ps_phys + hhdm_offset);
    memset(vs, 0, PAGE_SIZE);
    memset(ps, 0, PAGE_SIZE);
    memcpy(vs, gen7_vs_passthrough, sizeof(gen7_vs_passthrough));
    memcpy(ps, gen7_ps_white, sizeof(gen7_ps_white));
    for (uint32_t off = 0; off < PAGE_SIZE; off += 64) {
        __asm__ volatile("clflush (%0)" :: "r"(vs + off) : "memory");
        __asm__ volatile("clflush (%0)" :: "r"(ps + off) : "memory");
    }
    __asm__ volatile("sfence" ::: "memory");

    gen7_ggtt_clear_range(GEN7_3D_VS_GTT, 1);
    if (!gen7_ggtt_insert_pages(GEN7_3D_VS_GTT, (uint32_t)vs_phys, 1,
                                GEN7_CACHE_NONE)) {
        kprintf("[Gen7] VS GGTT mapping failed\n");
        return false;
    }
    gen7_ggtt_clear_range(GEN7_3D_PS_GTT, 1);
    if (!gen7_ggtt_insert_pages(GEN7_3D_PS_GTT, (uint32_t)ps_phys, 1,
                                GEN7_CACHE_NONE)) {
        kprintf("[Gen7] PS GGTT mapping failed\n");
        return false;
    }

    g_gen7.vs_gtt = GEN7_3D_VS_GTT;
    g_gen7.vs_phys = (uint32_t)vs_phys;
    g_gen7.ps_gtt = GEN7_3D_PS_GTT;
    g_gen7.ps_phys = (uint32_t)ps_phys;
    g_gen7.shaders_ready = true;

    kprintf("[Gen7] 3D shaders: VS %u dwords @ GGTT 0x%x (phys 0x%x), PS %u dwords @ 0x%x (phys 0x%x)\n",
            (unsigned)(sizeof(gen7_vs_passthrough) / 4), g_gen7.vs_gtt,
            g_gen7.vs_phys, (unsigned)(sizeof(gen7_ps_white) / 4),
            g_gen7.ps_gtt, g_gen7.ps_phys);
    return true;
}

bool intel_gen7_test_3d_shaders(void)
{
    if (!g_gen7.active) return false;
    if (!gen7_upload_3d_shaders()) return false;

    if (!g_gen7.batch_ready || !g_gen7.batch_virt) {
        if (!intel_gen7_test_batch()) return false;
    }

    volatile uint32_t *v = g_gen7.batch_virt;
    v[0] = 0x69040000u; /* PIPELINE_SELECT 3D */
    v[1] = 0x79000002u; /* 3DSTATE_DRAWING_RECTANGLE */
    v[2] = 0x00000000u;
    v[3] = 0x00FF00FFu;
    v[4] = 0x00000000u;
    v[5] = 0x05000000u; /* MI_BATCH_BUFFER_END */
    for (int i = 0; i < 6; i++)
        __asm__ volatile("clflush (%0)" :: "r"(&v[i]) : "memory");
    __asm__ volatile("sfence" ::: "memory");

    bool ok = intel_gen7_submit_batch_sync(g_gen7.batch_gtt, 1000);
    kprintf("[Gen7 TEST] 3d-shaders=%s vs_gtt=0x%x ps_gtt=0x%x seqno=%u\n",
            ok ? "PASS" : "FAIL", g_gen7.vs_gtt, g_gen7.ps_gtt,
            g_gen7.seqno);
    return ok;
}

bool intel_gen7_selftest_3d_shaders(void)
{
    kprintf("[Gen7 TEST] 8086:%04x gen=%d mmio=%p\n",
            intel_gma_device_id(), intel_gma_generation(),
            (void *)intel_gma_mmio_base());

    bool ok = intel_gen7_init();
    if (ok)
        ok = intel_gen7_test_3d_shaders();

    kprintf("[Gen7 TEST] 3d-shaders result=%s\n", ok ? "PASS" : "FAIL");
    return ok;
}

bool intel_gen7_test_3d_state(void)
{
    if (!g_gen7.active) return false;
    if (!gen7_upload_3d_shaders()) return false;
    if (!gen7_setup_3d_target()) return false;

    if (!g_gen7.batch_ready || !g_gen7.batch_virt) {
        if (!intel_gen7_test_batch()) return false;
    }

    volatile uint32_t *v = g_gen7.batch_virt;
    uint32_t n = gen7_build_3d_state((uint32_t *)v, g_gen7.vs_gtt,
                                     g_gen7.ps_gtt, g_gen7.state_gtt);
    if (!n) return false;
    for (uint32_t i = 0; i < n; i++)
        __asm__ volatile("clflush (%0)" :: "r"(&v[i]) : "memory");
    __asm__ volatile("sfence" ::: "memory");

    bool ok = intel_gen7_submit_batch_sync(g_gen7.batch_gtt, 1000);
    kprintf("[Gen7 TEST] 3d-state=%s dwords=%u seqno=%u\n",
            ok ? "PASS" : "FAIL", n, g_gen7.seqno);
    return ok;
}

bool intel_gen7_selftest_3d_state(void)
{
    kprintf("[Gen7 TEST] 8086:%04x gen=%d mmio=%p\n",
            intel_gma_device_id(), intel_gma_generation(),
            (void *)intel_gma_mmio_base());

    bool ok = intel_gen7_init();
    if (ok)
        ok = intel_gen7_test_3d_state();

    kprintf("[Gen7 TEST] 3d-state result=%s\n", ok ? "PASS" : "FAIL");
    return ok;
}

bool intel_gen7_test_3d_state_stage(unsigned stage, bool submit)
{
    if (!g_gen7.active) return false;
    if (!gen7_upload_3d_shaders()) return false;
    if (!gen7_setup_3d_target()) return false;

    if (!g_gen7.batch_ready || !g_gen7.batch_virt) {
        if (!intel_gen7_test_batch()) return false;
    }

    volatile uint32_t *v = g_gen7.batch_virt;
    uint32_t n = gen7_build_3d_state_stage((uint32_t *)v, g_gen7.vs_gtt,
                                           g_gen7.ps_gtt, g_gen7.state_gtt,
                                           stage);
    if (!n) return false;

    if (!submit) {
        kprintf("[Gen7 TEST] state dump stage=%u dwords=%u vs=0x%x ps=0x%x state=0x%x\n",
                stage, n, g_gen7.vs_gtt, g_gen7.ps_gtt, g_gen7.state_gtt);
        for (uint32_t i = 0; i < n; i += 4) {
            kprintf("[Gen7 DUMP] %02u: %08x %08x %08x %08x\n", i,
                    i + 0 < n ? v[i + 0] : 0,
                    i + 1 < n ? v[i + 1] : 0,
                    i + 2 < n ? v[i + 2] : 0,
                    i + 3 < n ? v[i + 3] : 0);
        }
        return true;
    }

    for (uint32_t i = 0; i < n; i++)
        __asm__ volatile("clflush (%0)" :: "r"(&v[i]) : "memory");
    __asm__ volatile("sfence" ::: "memory");

    bool ok = intel_gen7_submit_batch_sync(g_gen7.batch_gtt, 1000);
    kprintf("[Gen7 TEST] 3d-state%u=%s dwords=%u seqno=%u\n",
            stage, ok ? "PASS" : "FAIL", n, g_gen7.seqno);
    return ok;
}

bool intel_gen7_selftest_3d_state_stage(unsigned stage, bool submit)
{
    kprintf("[Gen7 TEST] 8086:%04x gen=%d mmio=%p\n",
            intel_gma_device_id(), intel_gma_generation(),
            (void *)intel_gma_mmio_base());

    bool ok = intel_gen7_init();
    if (ok)
        ok = intel_gen7_test_3d_state_stage(stage, submit);

    kprintf("[Gen7 TEST] 3d-state%u result=%s\n", stage,
            ok ? "PASS" : "FAIL");
    return ok;
}

bool intel_gen7_selftest_3d_rect(void)
{
    kprintf("[Gen7 TEST] 8086:%04x gen=%d mmio=%p\n",
            intel_gma_device_id(), intel_gma_generation(),
            (void *)intel_gma_mmio_base());

    bool ok = intel_gen7_init();
    if (ok)
        ok = intel_gen7_test_3d_rect();

    kprintf("[Gen7 TEST] 3d-rect result=%s\n", ok ? "PASS" : "FAIL");
    return ok;
}

/* Count pixels of `color` in the 3D target. The GPU writes through its
 * uncached GGTT mapping while the CPU may hold stale write-back lines, so
 * invalidate each line before reading. */
static uint32_t gen7_target_count(uint32_t color)
{
    if (!g_gen7.target_virt) return 0;
    volatile uint32_t *v = g_gen7.target_virt;
    uint32_t bytes = GEN7_3D_TARGET_PITCH * GEN7_3D_TARGET_H;

    for (uint32_t off = 0; off < bytes; off += 64)
        __asm__ volatile("clflush (%0)" :: "r"((uint8_t *)v + off) : "memory");
    __asm__ volatile("sfence" ::: "memory");

    uint32_t n = 0;
    for (uint32_t i = 0; i < GEN7_3D_TARGET_W * GEN7_3D_TARGET_H; i++)
        if (v[i] == color) n++;
    return n;
}

/* Present the 256x256 3D target at (0,0) with the BLT engine, straight from
 * the target's GGTT surface to the scanout. The RCS fence already drained the
 * render pipe, so no CPU copy or cache flush is needed. */
static bool gen7_present_3d_target(void)
{
    if (!g_gen7.target_gtt) return false;
    return intel_gma_present_gtt(g_gen7.target_gtt, GEN7_3D_TARGET_PITCH,
                                 0, 0, GEN7_3D_TARGET_W, GEN7_3D_TARGET_H);
}

/* Full triangle: pass-through VS + white PS + 3DPRIMITIVE, then read back the
 * render target and (optionally) present it to the screen. */
bool intel_gen7_test_3d_triangle(bool present)
{
    if (!g_gen7.active) return false;
    if (!gen7_upload_3d_shaders()) return false;
    if (!gen7_setup_3d_target()) return false;

    if (!g_gen7.batch_ready || !g_gen7.batch_virt) {
        if (!intel_gen7_test_batch()) return false;
    }

    /* Reset the target so the readback measures this draw only. */
    uint32_t *tv = (uint32_t *)g_gen7.target_virt;
    for (uint32_t i = 0; i < GEN7_3D_TARGET_W * GEN7_3D_TARGET_H; i++)
        tv[i] = 0xFF202040u;
    for (uint32_t off = 0; off < GEN7_3D_TARGET_PITCH * GEN7_3D_TARGET_H;
         off += 64)
        __asm__ volatile("clflush (%0)" :: "r"((uint8_t *)tv + off) : "memory");

    gen7_fill_3d_state(g_gen7.state_virt, g_gen7.target_gtt,
                       GEN7_3D_TARGET_PITCH, GEN7_3D_TARGET_W,
                       GEN7_3D_TARGET_H, g_gen7.hsw ? 1 : 0);
    for (uint32_t off = 0; off < PAGE_SIZE; off += 64)
        __asm__ volatile("clflush (%0)" ::
                         "r"((uint8_t *)g_gen7.state_virt + off) : "memory");
    __asm__ volatile("sfence" ::: "memory");

    volatile uint32_t *v = g_gen7.batch_virt;
    uint32_t n = gen7_build_3d_triangle((uint32_t *)v, g_gen7.state_gtt,
                                        g_gen7.ps_gtt,
                                        GEN7_3D_TARGET_W, GEN7_3D_TARGET_H,
                                        g_gen7.hsw ? 1 : 0);
    if (!n) return false;
    for (uint32_t i = 0; i < n; i++)
        __asm__ volatile("clflush (%0)" :: "r"(&v[i]) : "memory");
    __asm__ volatile("sfence" ::: "memory");

    bool ok = intel_gen7_submit_batch_sync(g_gen7.batch_gtt, 2000);
    kprintf("[Gen7 TEST] 3d-triangle=%s dwords=%u seqno=%u\n",
            ok ? "PASS" : "FAIL", n, g_gen7.seqno);
    if (!ok) return false;

    uint32_t white = gen7_target_count(0xFFFFFFFFu);
    uint32_t bg = gen7_target_count(0xFF202040u);
    uint32_t total = GEN7_3D_TARGET_W * GEN7_3D_TARGET_H;
    kprintf("[Gen7 TEST] 3d-triangle pixels white=%u bg=%u total=%u\n",
            white, bg, total);

    /* A real triangle covers part of the target: some white pixels, but not
     * the whole surface (which would mean the PS wrote unconditionally). */
    bool drew = white > 0 && white < total;
    if (!drew)
        kprintf("[Gen7 TEST] 3d-triangle: %s\n",
                white == 0 ? "no white pixels (PS did not run)"
                           : "entire target white (rasteriser/geometry issue)");

    if (present) {
        bool pok = gen7_present_3d_target();
        kprintf("[Gen7 TEST] 3d-present=%s\n", pok ? "PASS" : "FAIL");
        ok = ok && pok;
    }
    return ok && drew;
}

bool intel_gen7_selftest_3d_triangle(bool present)
{
    kprintf("[Gen7 TEST] 8086:%04x gen=%d mmio=%p\n",
            intel_gma_device_id(), intel_gma_generation(),
            (void *)intel_gma_mmio_base());

    bool ok = intel_gen7_init();
    if (ok)
        ok = intel_gen7_test_3d_triangle(present);

    kprintf("[Gen7 TEST] 3d-triangle result=%s\n", ok ? "PASS" : "FAIL");
    return ok;
}

#define GEN7_SPIN_FRAMES 96

/* Rotating-triangle demo: redraws and presents the triangle every frame, with
 * the vertex buffer rotated 3.75 degrees per frame (one full turn in 96
 * frames). Manual only; the desktop returns as soon as the loop ends. */
bool intel_gen7_test_3d_spin(void)
{
    if (!g_gen7.active) return false;
    if (!gen7_upload_3d_shaders()) return false;
    if (!gen7_setup_3d_target()) return false;

    if (!g_gen7.batch_ready || !g_gen7.batch_virt) {
        if (!intel_gen7_test_batch()) return false;
    }

    uint64_t start = pit_get_ticks();
    bool ok = true;
    for (uint32_t f = 0; f < GEN7_SPIN_FRAMES && ok; f++) {
        /* Clear the target so each frame shows only the current triangle. */
        uint32_t *tv = (uint32_t *)g_gen7.target_virt;
        for (uint32_t i = 0; i < GEN7_3D_TARGET_W * GEN7_3D_TARGET_H; i++)
            tv[i] = 0xFF202040u;
        for (uint32_t off = 0; off < GEN7_3D_TARGET_PITCH * GEN7_3D_TARGET_H;
             off += 64)
            __asm__ volatile("clflush (%0)" :: "r"((uint8_t *)tv + off) : "memory");

        gen7_spin_vertices(g_gen7.state_virt, f);
        for (uint32_t off = 0; off < PAGE_SIZE; off += 64)
            __asm__ volatile("clflush (%0)" ::
                             "r"((uint8_t *)g_gen7.state_virt + off) : "memory");
        __asm__ volatile("sfence" ::: "memory");

        volatile uint32_t *v = g_gen7.batch_virt;
        uint32_t n = gen7_build_3d_triangle((uint32_t *)v, g_gen7.state_gtt,
                                            g_gen7.ps_gtt,
                                            GEN7_3D_TARGET_W, GEN7_3D_TARGET_H,
                                            g_gen7.hsw ? 1 : 0);
        if (!n) return false;
        for (uint32_t i = 0; i < n; i++)
            __asm__ volatile("clflush (%0)" :: "r"(&v[i]) : "memory");
        __asm__ volatile("sfence" ::: "memory");

        ok = intel_gen7_submit_batch_sync(g_gen7.batch_gtt, 2000);
        if (ok) ok = gen7_present_3d_target();
        pit_sleep_ms(12);
    }

    uint64_t elapsed = pit_get_ticks() - start;
    uint32_t white = gen7_target_count(0xFFFFFFFFu);
    uint32_t fps = elapsed ? (uint32_t)((uint64_t)GEN7_SPIN_FRAMES * 1000u / elapsed)
                           : 0;
    kprintf("[Gen7 TEST] 3d-spin=%s frames=%u ms=%u fps=%u white=%u\n",
            ok ? "PASS" : "FAIL", GEN7_SPIN_FRAMES, (unsigned)elapsed, fps, white);
    return ok && white > 0;
}

bool intel_gen7_selftest_3d_spin(void)
{
    kprintf("[Gen7 TEST] 8086:%04x gen=%d mmio=%p\n",
            intel_gma_device_id(), intel_gma_generation(),
            (void *)intel_gma_mmio_base());

    bool ok = intel_gen7_init();
    if (ok)
        ok = intel_gen7_test_3d_spin();

    kprintf("[Gen7 TEST] 3d-spin result=%s\n", ok ? "PASS" : "FAIL");
    return ok;
}
