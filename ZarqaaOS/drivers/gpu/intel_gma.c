/* Single-token switch for hardware test builds: implies the native Gen7 port
 * and the read-only selftest. The shell cannot pass two space-separated -D
 * flags reliably on every host, so keep this as one macro. */
#ifdef ZARQAA_INTEL_GEN7_TEST_CLEAR
#define ZARQAA_INTEL_GEN7_TEST 1
#define ZARQAA_INTEL_GEN7_SELFTEST_CLEAR 1
#endif
#ifdef ZARQAA_INTEL_GEN7_TEST
#ifndef ZARQAA_INTEL_GEN7
#define ZARQAA_INTEL_GEN7 1
#endif
#ifndef ZARQAA_INTEL_GEN7_SELFTEST
#define ZARQAA_INTEL_GEN7_SELFTEST 1
#endif
#endif

#include "intel_gma.h"
#include "intel_gpu.h"
#include "kernel/pmm.h"
#include "kernel/vmm.h"
#include "kernel/pci.h"
#include "zarqaa/string.h"

static intel_gma_state_t gma_state = {0};
static uint16_t gma_device_id = 0;

/* Set once the blitter ring is live; cleared permanently if it hangs so every
 * later call cleanly falls back to the SIMD software rasterizer. */
static bool gma_hw_ready = false;
static bool gma_disabled = false;

/* Read a 32-bit MMIO register */
static inline uint32_t intel_read32(uint32_t reg) {
    if (!gma_state.mmio_base_virt) return 0;
    volatile uint32_t *ptr = (volatile uint32_t *)(gma_state.mmio_base_virt + reg);
    return *ptr;
}

/* Write a 32-bit MMIO register */
static inline void intel_write32(uint32_t reg, uint32_t val) {
    if (!gma_state.mmio_base_virt) return;
    volatile uint32_t *ptr = (volatile uint32_t *)(gma_state.mmio_base_virt + reg);
    *ptr = val;
}

/* Fixed GTT placement of driver-owned surfaces. */
#define INTEL_GMA_BACKBUFFER_GTT (16u * 1024u * 1024u)
#define INTEL_GMA_RING_GTT       (32u * 1024u * 1024u)

static bool gtt_ranges_overlap(uint64_t a0, uint64_t a1, uint64_t b0, uint64_t b1) {
    return a0 < b1 && b0 < a1;
}

/* Write a single GTT PTE entry based on GPU generation */
static void intel_gma_write_gtt_pte(uint32_t page_index, uint64_t phys_addr) {
    if (!gma_state.gtt_base_virt) return;
    
    if (gma_state.gen >= 8) {
        /* Gen8+ (Broadwell, Skylake, Kaby Lake, etc.): 64-bit PTE (8 bytes per entry) */
        volatile uint64_t *gtt64 = (volatile uint64_t *)gma_state.gtt_base_virt;
        gtt64[page_index] = (phys_addr & ~0xFFFULL) | 0x01; // Bit 0 = Valid
    } else {
        /* Gen6/Gen7 (Sandy Bridge, Ivy Bridge, Haswell): 32-bit PTE (4 bytes per entry) */
        volatile uint32_t *gtt32 = (volatile uint32_t *)gma_state.gtt_base_virt;
        gtt32[page_index] = (uint32_t)(phys_addr & 0xFFFFF000) | 0x01; // Bit 0 = Valid
    }
}

bool intel_gma_init(const pci_device_t *dev, int width, int height, int pitch) {
    if (!dev || dev->vendor_id != 0x8086) return false;

    /* Re-entrant: fb_init() may call us after gpu_init() already probed. */
    if (gma_hw_ready && gma_state.mmio_base_virt) return true;

    kprintf("Intel GMA: Initializing for device 0x%x...\n", dev->device_id);
    memset(&gma_state, 0, sizeof(gma_state));
    gma_hw_ready = false;
    gma_disabled = false;
    gma_device_id = dev->device_id;
    
    /* Identify by exact PCI ID. Device-ID prefix guesses are unsafe: Intel has
     * reused nearby ranges across platforms and several later generations need
     * completely different power, GTT and command-submission setup. */
    const intel_gpu_identity_t *identity = intel_gpu_lookup(dev->device_id);
    if (!identity) {
        kprintf("Intel GMA: Unknown Intel display PCI ID 0x%x; framebuffer fallback.\n",
                dev->device_id);
        return false;
    }
    if (!intel_gpu_legacy_blt_candidate(identity)) {
        kprintf("Intel GMA: %s (%s, Gen%u) identified; native driver backend not implemented.\n",
                identity->model_name, identity->family_name, identity->generation);
        return false;
    }

    /* 1. Enable PCI Bus Master and Memory Space Decoding only after confirming
     * this driver understands the device's register/GTT generation. */
    uint16_t pci_cmd = pci_read_config_word(dev->bus, dev->device, dev->function, 0x04);
    pci_cmd |= (1 << 1) | (1 << 2); // Memory Space (0x02) | Bus Master (0x04)
    pci_write_config_word(dev->bus, dev->device, dev->function, 0x04, pci_cmd);

    int gen = identity->generation;
    gma_state.gen = gen;
    kprintf("Intel GMA: %s (%s, Gen%u) - 2D BLT desktop; native 3D is not active (manual Gen7 test available).\n",
            identity->model_name, identity->family_name, identity->generation);

    /* 3. Extract MMIO & VRAM Aperture BARs */
    if ((dev->bar[0] & 0x6) == 0x4) {
        gma_state.mmio_base_phys = (uint64_t)(dev->bar[0] & 0xFFFFFFF0) | ((uint64_t)dev->bar[1] << 32);
        if ((dev->bar[2] & 0x6) == 0x4) {
            gma_state.fb_base_phys = (uint64_t)(dev->bar[2] & 0xFFFFFFF0) | ((uint64_t)dev->bar[3] << 32);
        } else {
            gma_state.fb_base_phys = dev->bar[2] & 0xFFFFFFF0;
        }
    } else {
        gma_state.mmio_base_phys = dev->bar[0] & 0xFFFFFFF0;
        gma_state.fb_base_phys   = dev->bar[2] & 0xFFFFFFF0;
    }

    if (!gma_state.mmio_base_phys) {
        kprintf("Intel GMA: Error - BAR0 MMIO address is 0!\n");
        return false;
    }

    gma_state.width = width;
    gma_state.height = height;
    gma_state.pitch = pitch;
    gma_state.front_pitch = (uint32_t)pitch; /* replaced by the real plane stride later */
    
    extern uint64_t hhdm_offset;
    extern uint64_t *kernel_pml4;
    extern void vmm_map_mmio(uint64_t *pml4, uint64_t virt, uint64_t phys, uint64_t flags);
    
    /* 4. Map MMIO space (registers + GTT). Gen6/7 BAR0 is 4MB with the GTT at
     * 2MB; Gen8+ BAR0 is 16MB with the GTT at 8MB. */
    uint64_t mmio_size = (gma_state.gen >= 8) ? (16ull * 1024 * 1024)
                                              : (4ull * 1024 * 1024);
    uint64_t gtt_offset = (gma_state.gen >= 8) ? 0x800000ull : (uint64_t)INTEL_GTT_OFFSET;
    for (uint64_t offset = 0; offset < mmio_size; offset += PAGE_SIZE) {
        vmm_map_mmio(kernel_pml4, gma_state.mmio_base_phys + hhdm_offset + offset, gma_state.mmio_base_phys + offset, 0x1B);
    }

    gma_state.mmio_base_virt = (uint8_t *)(gma_state.mmio_base_phys + hhdm_offset);

    /* GTT location inside MMIO depends on the generation. */
    gma_state.gtt_base_virt = (uint32_t *)(gma_state.mmio_base_virt + gtt_offset);
    
    /* 5. Save original DSPxSURF values and determine active frontbuffer offset */
    gma_state.orig_dspasurf = intel_read32(DSPASURF);
    gma_state.orig_dspbsurf = intel_read32(DSPBSURF);
    gma_state.orig_dspcsurf = intel_read32(0x7219C);
    
    static const uint32_t plane_base[3] = { 0x70180, 0x71180, 0x72180 };
    uint32_t plane_cntr = 0, plane = 3;
    for (uint32_t p = 0; p < 3; p++) {
        uint32_t cntr = intel_read32(plane_base[p]);
        if (cntr & (1u << 31)) { plane = p; plane_cntr = cntr; break; }
    }
    if (plane == 3) {
        kprintf("Intel GMA: No active display plane, using framebuffer fallback.\n");
        gma_state.mmio_base_virt = NULL;
        return false;
    }
    /* BLT writes below assume a linear scanout surface. */
    if (plane_cntr & (1u << 10)) {
        kprintf("Intel GMA: Plane %c is tiled; framebuffer fallback.\n", 'A' + plane);
        gma_state.mmio_base_virt = NULL;
        return false;
    }
    /* DSPxSURF bits 11:0 hold flags, not address bits. */
    gma_state.frontbuffer_gtt_offset = intel_read32(plane_base[plane] + 0x1C) & 0xFFFFF000u;
    uint32_t plane_stride = intel_read32(plane_base[plane] + 0x08) & 0xFFFFFFC0u;
    if (plane_stride) gma_state.front_pitch = plane_stride;
    kprintf("Intel GMA: Plane %c active, frontbuffer GTT 0x%x, stride %u\n",
            'A' + plane, gma_state.frontbuffer_gtt_offset, gma_state.front_pitch);

    /* The ring (GTT 32 MiB) and backbuffer (GTT 16 MiB) must not remap the
     * live firmware scanout pages. */
    uint64_t front_end = (uint64_t)gma_state.frontbuffer_gtt_offset +
                         (uint64_t)gma_state.front_pitch * (uint64_t)height;
    if (gtt_ranges_overlap(gma_state.frontbuffer_gtt_offset, front_end,
                           INTEL_GMA_BACKBUFFER_GTT,
                           INTEL_GMA_RING_GTT + 4u * PAGE_SIZE)) {
        kprintf("Intel GMA: firmware scanout overlaps driver GTT range; framebuffer fallback.\n");
        gma_state.mmio_base_virt = NULL;
        return false;
    }
    
    /* 6. Initialize Blitter Ring Buffer */
    intel_ring_t *ring = &gma_state.blt_ring;
    ring->size_pages = 4; // 16 KB ring buffer
    ring->size_bytes = ring->size_pages * PAGE_SIZE;
    
    ring->phys_addr = (uint32_t)pmm_alloc_blocks_low32(ring->size_pages);
    if (!ring->phys_addr) {
        kprintf("Intel GMA: Failed to allocate physical memory for Blitter Ring\n");
        return false;
    }
    
    ring->virt_addr = (volatile uint32_t *)((uint64_t)ring->phys_addr + hhdm_offset);
    memset((void *)ring->virt_addr, 0, ring->size_bytes);
    
    // Map into GTT at 32MB offset to avoid any VRAM frontbuffer collisions
    uint32_t ring_gtt_offset = INTEL_GMA_RING_GTT;
    uint32_t gtt_start_index = ring_gtt_offset / PAGE_SIZE;
    
    uint32_t phys = ring->phys_addr;
    for (uint32_t i = 0; i < ring->size_pages; i++) {
        intel_gma_write_gtt_pte(gtt_start_index + i, phys);
        phys += PAGE_SIZE;
    }
    
    intel_write32(BLT_RING_TAIL, 0);
    intel_write32(BLT_RING_HEAD, 0);
    intel_write32(BLT_RING_START, ring_gtt_offset);
    
    uint32_t ctl = ((ring->size_pages - 1) << 12) | RING_VALID;
    intel_write32(BLT_RING_CTL, ctl);

    /* Writes to GT registers are dropped while the GT is power-gated; verify
     * the ring took the programming instead of discovering it via a timeout. */
    if ((intel_read32(BLT_RING_START) & 0xFFFFF000u) != ring_gtt_offset ||
        !(intel_read32(BLT_RING_CTL) & RING_VALID)) {
        kprintf("Intel GMA: BLT ring did not accept programming (start=0x%x ctl=0x%x); framebuffer fallback.\n",
                intel_read32(BLT_RING_START), intel_read32(BLT_RING_CTL));
        intel_write32(BLT_RING_CTL, 0);
        pmm_free_blocks(ring->phys_addr, ring->size_pages);
        gma_state.mmio_base_virt = NULL;
        return false;
    }

    ring->tail = 0;
    gma_hw_ready = true;
    kprintf("Intel GMA: BLT Ring Buffer initialized (16KB) at GTT offset 0x%x\n", ring_gtt_offset);

#ifdef ZARQAA_INTEL_GEN7
    /* Opt-in native Gen7 render bring-up. The proven 2D BLT path above stays
     * authoritative; a failure here only leaves the RCS ring disabled. */
    if (gma_state.gen == 7) {
#ifdef ZARQAA_INTEL_GEN7_SELFTEST
        /* Hardware-test builds must reach the desktop first. RCS/power-well
         * access can hang a Haswell GT, so never run the selftest during boot.
         * The user triggers it manually after the desktop is up:
         *   Ctrl+Alt+7        -> read-only selftest (no batch)
         *   Ctrl+Alt+Shift+7  -> also submit the IVB clear batch (IVB only)
         */
        kprintf("[Gen7] Test: +7 probe; +8 batch; +9 3D; +0 rect; +1 target; +2 shaders; +3 dump; +4 triangle (Shift=present); Shift+5 spin; +5 vs; +6 ps.\n");
#else
        extern bool intel_gen7_init(void);
        intel_gen7_init();
#endif
    }
#endif

    return true;
}

bool intel_gma_setup_double_buffer(void) {
    if (!gma_state.mmio_base_virt || !gma_hw_ready) return false;

    /* Already mapped: keep the existing surface so live drawing is not lost. */
    if (gma_state.double_buffer_ready) return true;

    /* 1. Calculate pages for backbuffer */
    uint32_t size_bytes = gma_state.pitch * gma_state.height;
    uint32_t num_pages = (size_bytes + PAGE_SIZE - 1) / PAGE_SIZE;
    
    if ((uint64_t)INTEL_GMA_BACKBUFFER_GTT + (uint64_t)num_pages * PAGE_SIZE > INTEL_GMA_RING_GTT) {
        kprintf("Intel GMA: backbuffer (%u pages) would overlap the BLT ring\n", num_pages);
        return false;
    }

    /* 2. Allocate Physical Memory below 4GB */
    gma_state.backbuffer_phys = (uint32_t)pmm_alloc_blocks_low32(num_pages);
    if (!gma_state.backbuffer_phys) {
        kprintf("Intel GMA: Failed to allocate %d pages for backbuffer\n", num_pages);
        return false;
    }

    /* Zero the surface so the first frames have no bootloader residue. */
    extern uint64_t hhdm_offset;
    memset((void *)((uint64_t)gma_state.backbuffer_phys + hhdm_offset), 0, size_bytes);
    
    /* 3. Place backbuffer at 16MB offset in GTT */
    gma_state.backbuffer_gtt_offset = INTEL_GMA_BACKBUFFER_GTT;
    uint32_t gtt_start_index = gma_state.backbuffer_gtt_offset / PAGE_SIZE;
    
    /* 4. Map physical pages into GTT */
    uint32_t phys_addr = gma_state.backbuffer_phys;
    for (uint32_t i = 0; i < num_pages; i++) {
        intel_gma_write_gtt_pte(gtt_start_index + i, phys_addr);
        phys_addr += PAGE_SIZE;
    }
    
    gma_state.current_page = 0;
    gma_state.double_buffer_ready = true;
    
    kprintf("Intel GMA: Double Buffer ready at GTT offset 0x%x (%u KiB)\n",
            gma_state.backbuffer_gtt_offset, size_bytes / 1024);
    return true;
}

bool intel_gma_ready(void) {
    return gma_hw_ready && gma_state.mmio_base_virt != NULL;
}

int intel_gma_generation(void) {
    return gma_state.gen;
}

uint16_t intel_gma_device_id(void) {
    return gma_device_id;
}

uint8_t *intel_gma_mmio_base(void) {
    return gma_state.mmio_base_virt;
}

uint32_t intel_gma_mmio_read32(uint32_t reg) {
    return intel_read32(reg);
}

void intel_gma_mmio_write32(uint32_t reg, uint32_t val) {
    intel_write32(reg, val);
}

bool intel_gma_map_gtt(uint32_t gtt_offset, uint32_t phys_addr, uint32_t pages) {
    if (!gma_state.gtt_base_virt || !phys_addr || !pages) return false;
    if (gtt_offset & (PAGE_SIZE - 1)) return false;
    uint32_t first = gtt_offset / PAGE_SIZE;
    uint32_t phys = phys_addr;
    for (uint32_t i = 0; i < pages; ++i) {
        intel_gma_write_gtt_pte(first + i, phys);
        phys += PAGE_SIZE;
    }
    return true;
}

uint32_t intel_gma_gtt_read32(uint32_t gtt_offset) {
    if (!gma_state.gtt_base_virt || gma_state.gen >= 8) return 0;
    volatile uint32_t *gtt = (volatile uint32_t *)gma_state.gtt_base_virt;
    return gtt[gtt_offset / 4];
}

void intel_gma_gtt_write32(uint32_t gtt_offset, uint32_t value) {
    if (!gma_state.gtt_base_virt || gma_state.gen >= 8) return;
    volatile uint32_t *gtt = (volatile uint32_t *)gma_state.gtt_base_virt;
    gtt[gtt_offset / 4] = value;
}

bool intel_gma_is_active(void) {
    return gma_hw_ready && !gma_disabled && gma_state.mmio_base_virt != NULL;
}

void intel_gma_set_front_pitch(uint32_t pitch) {
    if (pitch) gma_state.front_pitch = pitch;
}

uint32_t intel_gma_backbuffer_gtt(void) {
    return gma_state.double_buffer_ready ? gma_state.backbuffer_gtt_offset : 0;
}

uint32_t intel_gma_frontbuffer_gtt(void) {
    return gma_state.frontbuffer_gtt_offset;
}

uint32_t intel_gma_backbuffer_pitch(void) {
    return (uint32_t)gma_state.pitch;
}

uint32_t *intel_gma_backbuffer_virt(void) {
    if (!gma_state.double_buffer_ready || !gma_state.backbuffer_phys) return NULL;
    extern uint64_t hhdm_offset;
    return (uint32_t *)((uint64_t)gma_state.backbuffer_phys + hhdm_offset);
}

/* Destination GTT offset for all drawing primitives: the backbuffer once it
 * exists, otherwise the firmware scanout surface directly. */
static uint32_t intel_draw_gtt(void) {
    return gma_state.double_buffer_ready ? gma_state.backbuffer_gtt_offset
                                         : gma_state.frontbuffer_gtt_offset;
}

uint32_t *intel_gma_flip(uint32_t *vram_base) {
    if (!gma_state.double_buffer_ready) return NULL;
    
    /* Switch page */
    gma_state.current_page = (gma_state.current_page == 0) ? 1 : 0;
    
    /* Write new surface address to Plane registers */
    uint32_t new_surf = (gma_state.current_page == 1) ? gma_state.backbuffer_gtt_offset : gma_state.frontbuffer_gtt_offset;
    intel_write32(DSPASURF, new_surf);
    intel_write32(DSPBSURF, new_surf);
    intel_write32(0x7219C, new_surf); /* Plane C */
    
    extern uint64_t hhdm_offset;
    if (gma_state.current_page == 0) {
        return (uint32_t *)((uint64_t)gma_state.backbuffer_phys + hhdm_offset);
    } else {
        return vram_base;
    }
}

/* --- 2D Hardware Acceleration (BLT Engine) --- */

static bool intel_gma_ring_wait(int n) {
    intel_ring_t *ring = &gma_state.blt_ring;
    if (!ring->virt_addr || gma_disabled) return false;

    int timeout = 200000;
    while (timeout > 0) {
        uint32_t head = intel_read32(BLT_RING_HEAD) & 0x1FFFFC;
        int space = head - ring->tail;
        if (space <= 0) space += ring->size_bytes;
        if (space > n * 4 + 16) return true;
        
        timeout--;
        for (volatile int i = 0; i < 50; i++) __asm__ volatile("pause");
    }
    
    static bool hung = false;
    if (!hung) {
        kprintf("[GMA] Warning: BLT ring wait timeout. Disabling HW accel (software fallback).\n");
        hung = true;
    }
    gma_disabled = true;
    return false;
}

bool intel_gma_wait_idle(void) {
    intel_ring_t *ring = &gma_state.blt_ring;
    if (!intel_gma_is_active() || !ring->virt_addr) return false;

    int timeout = 500000;
    while (timeout > 0) {
        uint32_t head = intel_read32(BLT_RING_HEAD) & 0x1FFFFC;
        if (head == ring->tail) return true;
        timeout--;
        for (volatile int i = 0; i < 20; i++) __asm__ volatile("pause");
    }

    static bool hung = false;
    if (!hung) {
        kprintf("[GMA] Warning: BLT idle timeout. Disabling HW accel (software fallback).\n");
        hung = true;
    }
    gma_disabled = true;
    return false;
}

static void intel_gma_ring_write(uint32_t data) {
    intel_ring_t *ring = &gma_state.blt_ring;
    ring->virt_addr[ring->tail / 4] = data;
    ring->tail += 4;
    if (ring->tail >= ring->size_bytes) {
        ring->tail = 0;
    }
}

static void intel_gma_ring_submit(void) {
    intel_ring_t *ring = &gma_state.blt_ring;
    
    // QWord align ring tail
    if ((ring->tail / 4) % 2 != 0) {
        intel_gma_ring_write(MI_NOOP);
    }
    
    /* Ensure CPU stores are visible before informing GPU */
    __asm__ volatile("sfence" ::: "memory");
    for (uint32_t i = 0; i < ring->size_bytes; i += 64) {
        __asm__ volatile("clflush (%0)" :: "r"((uint8_t*)ring->virt_addr + i) : "memory");
    }
    __asm__ volatile("sfence" ::: "memory");
    
    intel_write32(BLT_RING_TAIL, ring->tail);
}

bool intel_gma_fill_rect(int x, int y, int w, int h, uint32_t color) {
    if (!intel_gma_is_active()) return false;
    if (x < 0 || y < 0 || w <= 0 || h <= 0) return false;

    if (!intel_gma_ring_wait(6)) return false;
    intel_gma_ring_write(XY_COLOR_BLT_CMD);

    /* Bit 25:24 = 11b selects 32bpp; other widths make the hardware treat the
     * surface as 8bpp. ROP = 0xF0 (solid color), destination pitch. */
    uint32_t dw1 = (3u << 24) | (0xF0u << 16) | ((uint32_t)gma_state.pitch & 0xFFFFu);
    intel_gma_ring_write(dw1);

    intel_gma_ring_write(((uint32_t)y << 16) | ((uint32_t)x & 0xFFFFu));
    intel_gma_ring_write(((uint32_t)(y + h) << 16) | ((uint32_t)(x + w) & 0xFFFFu));
    intel_gma_ring_write(intel_draw_gtt());
    intel_gma_ring_write(color);

    intel_gma_ring_submit();
    /* CPU shares these physical pages through the HHDM, so drain the engine
     * before any subsequent pixel access can observe stale data. */
    return intel_gma_wait_idle();
}

bool intel_gma_copy_rect(int src_x, int src_y, int dst_x, int dst_y, int w, int h) {
    if (!intel_gma_is_active()) return false;
    if (src_x < 0 || src_y < 0 || dst_x < 0 || dst_y < 0 || w <= 0 || h <= 0) return false;

    if (!intel_gma_ring_wait(8)) return false;
    intel_gma_ring_write(XY_SRC_COPY_BLT_CMD);

    /* Bit 25:24 = 11b selects 32bpp. ROP = 0xCC (source copy), dest pitch. */
    uint32_t dw1 = (3u << 24) | (0xCCu << 16) | ((uint32_t)gma_state.pitch & 0xFFFFu);
    intel_gma_ring_write(dw1);

    intel_gma_ring_write(((uint32_t)dst_y << 16) | ((uint32_t)dst_x & 0xFFFFu));
    intel_gma_ring_write(((uint32_t)(dst_y + h) << 16) | ((uint32_t)(dst_x + w) & 0xFFFFu));

    uint32_t gtt_offset = intel_draw_gtt();
    intel_gma_ring_write(gtt_offset);
    intel_gma_ring_write(((uint32_t)src_y << 16) | ((uint32_t)src_x & 0xFFFFu));
    intel_gma_ring_write((uint32_t)gma_state.pitch);
    intel_gma_ring_write(gtt_offset);

    intel_gma_ring_submit();
    return intel_gma_wait_idle();
}

bool intel_gma_present_rect(int x, int y, int w, int h) {
    if (!intel_gma_is_active() || !gma_state.double_buffer_ready) return false;
    if (x < 0 || y < 0 || w <= 0 || h <= 0) return false;

    /* XY_SRC_COPY carries independent source/destination pitches, so a
     * width*4 backbuffer can present into a 64-byte-aligned scanout stride
     * (e.g. 1366 px: 5464 vs 5504 bytes). */
    uint32_t dst_pitch = gma_state.front_pitch ? gma_state.front_pitch : (uint32_t)gma_state.pitch;
    uint32_t src_pitch = (uint32_t)gma_state.pitch;
    if ((dst_pitch | src_pitch) & 3u || dst_pitch > 0x7FFFu || src_pitch > 0x7FFFu) return false;

    if (!intel_gma_ring_wait(8)) return false;
    intel_gma_ring_write(XY_SRC_COPY_BLT_CMD);
    /* Bit 25:24 = 11b selects 32bpp. ROP = 0xCC (source copy). */
    intel_gma_ring_write((3u << 24) | (0xCCu << 16) | (dst_pitch & 0xFFFFu));

    intel_gma_ring_write(((uint32_t)y << 16) | ((uint32_t)x & 0xFFFFu));
    intel_gma_ring_write(((uint32_t)(y + h) << 16) | ((uint32_t)(x + w) & 0xFFFFu));
    intel_gma_ring_write(gma_state.frontbuffer_gtt_offset); /* dest = scanout */

    intel_gma_ring_write(((uint32_t)y << 16) | ((uint32_t)x & 0xFFFFu));
    intel_gma_ring_write(src_pitch & 0xFFFFu);
    intel_gma_ring_write(gma_state.backbuffer_gtt_offset);  /* src = backbuffer */

    intel_gma_ring_submit();
    return intel_gma_wait_idle();
}

bool intel_gma_present_gtt(uint32_t src_gtt, uint32_t src_pitch,
                          int x, int y, int w, int h) {
    if (!intel_gma_is_active() || !gma_state.double_buffer_ready) return false;
    if (x < 0 || y < 0 || w <= 0 || h <= 0 || !src_gtt || !src_pitch) return false;

    uint32_t dst_pitch = gma_state.front_pitch ? gma_state.front_pitch : (uint32_t)gma_state.pitch;

    if (!intel_gma_ring_wait(8)) return false;
    intel_gma_ring_write(XY_SRC_COPY_BLT_CMD);
    /* Bit 25:24 = 11b selects 32bpp. ROP = 0xCC (source copy), dest pitch. */
    intel_gma_ring_write((3u << 24) | (0xCCu << 16) | (dst_pitch & 0xFFFFu));

    intel_gma_ring_write(((uint32_t)y << 16) | ((uint32_t)x & 0xFFFFu));
    intel_gma_ring_write(((uint32_t)(y + h) << 16) | ((uint32_t)(x + w) & 0xFFFFu));
    intel_gma_ring_write(gma_state.frontbuffer_gtt_offset); /* dest = scanout */

    intel_gma_ring_write(0);              /* src x,y */
    intel_gma_ring_write(src_pitch);
    intel_gma_ring_write(src_gtt);        /* src = caller's GGTT surface */

    intel_gma_ring_submit();
    return intel_gma_wait_idle();
}

#include "kernel/driver.h"
#include "drivers/framebuffer.h"

bool g_intel_gma_active = false;

static bool intel_gma_pci_init(const pci_device_t *dev) {
    if (!dev || dev->vendor_id != 0x8086) return false;
    int w = fb_get_width();
    int h = fb_get_height();
    int p = fb_get_pitch();
    
    if (intel_gma_init(dev, w, h, p)) {
        kprintf("Intel GMA: Hardware detected and initialized successfully.\n");
        g_intel_gma_active = true;
        return true;
    }
    return false;
}

static pci_driver_t intel_gma_driver = {
    .name = "Intel GMA (Hardware Acceleration)",
    .match_type = DRIVER_MATCH_CLASS,
    .vendor_id = 0x8086,
    .class_code = 0x03,
    .subclass = 0x00,
    .init = intel_gma_pci_init
};

void intel_gma_register(void) {
    driver_register(&intel_gma_driver);
}

