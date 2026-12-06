/*
 * Zarqaa OS 0.1 - Kernel Main Entry Point
 * Creator: Abdelhak Chabbi
 */

#include "zarqaa/types.h"
#include "limine.h"
#include "drivers/serial.h"
#include "gui/graphics.h"
#include "drivers/framebuffer.h"
#include "drivers/pit.h"
#include "gui/boot_splash.h"
#include "gui/dirty_rect.h"
#include "drivers/ata.h"
#include "drivers/ahci.h"
#include "drivers/hda.h"
#include "filesystem/fat.h"
#include "filesystem/vfs.h"
#include "kernel/irq.h"
#include "kernel/pci.h"
#include "kernel/vmm.h"
#include "kernel/cpu_local.h"
#include "drivers/usb/usb_hid.h"
#include "drivers/usb/usb_hid.h"
#include "drivers/gpu.h"
#include "kernel/early_boot_log.h"
#include "kernel/clipboard.h"

int gui_cpu_usage = 2;

static inline uint64_t rdtsc(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

/* ── Frame-time percentiles (p99 acceptance metric) ─────────────────────── */
#define FRAME_SAMPLES 240
static uint32_t g_frame_work_us[FRAME_SAMPLES];
static uint32_t g_frame_interval_ms[FRAME_SAMPLES];
static int      g_frame_samples = 0;
uint64_t g_tsc_per_ms = 0;
static uint32_t g_last_render_ms = 0;
static uint32_t g_last_frame_report_ms = 0;

static void tsc_calibrate(void) {
    uint32_t ms0 = pit_get_ms();
    uint64_t t0 = rdtsc();
    while ((uint32_t)(pit_get_ms() - ms0) < 20)
        __asm__ volatile("pause");
    uint64_t t1 = rdtsc();
    uint32_t dms = (uint32_t)(pit_get_ms() - ms0);
    if (dms) g_tsc_per_ms = (t1 - t0) / dms;
    if (g_tsc_per_ms)
        kprintf("ZR perf: TSC %llu cycles/ms\n",
                (unsigned long long)g_tsc_per_ms);
}

static void frame_stats_record(uint32_t work_us, uint32_t interval_ms) {
    if (g_frame_samples >= FRAME_SAMPLES) return;
    g_frame_work_us[g_frame_samples] = work_us;
    g_frame_interval_ms[g_frame_samples] = interval_ms;
    g_frame_samples++;
}

static uint32_t frame_percentile(uint32_t *v, int n, int pct) {
    for (int i = 1; i < n; i++) {
        uint32_t x = v[i];
        int j = i - 1;
        while (j >= 0 && v[j] > x) { v[j + 1] = v[j]; j--; }
        v[j + 1] = x;
    }
    int idx = (pct * (n - 1)) / 100;
    return v[idx];
}

static void frame_stats_report(void) {
    int n = g_frame_samples;
    if (n <= 0) return;
    uint32_t w50 = frame_percentile(g_frame_work_us, n, 50);
    uint32_t w99 = frame_percentile(g_frame_work_us, n, 99);
    uint32_t wmax = g_frame_work_us[n - 1];
    uint32_t i50 = frame_percentile(g_frame_interval_ms, n, 50);
    uint32_t i99 = frame_percentile(g_frame_interval_ms, n, 99);
    uint32_t imax = g_frame_interval_ms[n - 1];
    kprintf("ZR frame: work p50=%u p99=%u max=%u us | "
            "interval p50=%u p99=%u max=%u ms | n=%d\n",
            w50, w99, wmax, i50, i99, imax, n);
    g_frame_samples = 0;
}

/* Extern initializers (will be implemented by other subsystems) */
extern void gdt_init(void);
extern void idt_init(void);
extern void pic_init(void);
extern void pmm_init(struct limine_memmap_response *memmap, uint64_t hhdm_offset);
extern void heap_init(uint64_t start_virt, size_t size);
extern void pit_init(uint32_t frequency);
extern void fb_init(struct limine_framebuffer *fb);
extern void keyboard_init(void);
extern void mouse_init(void);
extern void vfs_init(void);
extern void ramfs_init(void);
extern void desktop_init(void);
extern void desktop_update(void);
extern void network_init(void);
extern void network_tick(void);

#include "desktop/window_manager.h"
#include "desktop/desktop.h"
#include "gui/zml_smart_renderer.h"

#ifndef ZARQAA_EVENT_PACING
#define ZARQAA_EVENT_PACING 1
#endif

static uint32_t g_current_fps = 60;
static uint32_t g_fps_frame_count = 0;
static uint32_t g_last_fps_ms = 0;

uint32_t gui_get_fps(void) {
    return g_current_fps;
}

static zsr_compositor_t *zarqaa_ui;
static zsr_surface_t g_zarqaa_surface;

void gui_start(void)
{
    zarqaa_ui = zsr_get_desktop_compositor();

    /* The ZSR path never called this: without bounds the pointer starts at
     * (0,0) and the software cursor is not drawn until the first move. Center
     * it (and clamp it to this framebuffer) before the first frame. */
    extern void mouse_set_bounds(int max_x, int max_y);
    mouse_set_bounds(fb_get_width(), fb_get_height());

    g_zarqaa_surface.pixels = (uint32_t *)fb_get_backbuffer();
    g_zarqaa_surface.width = fb_get_width();
    g_zarqaa_surface.height = fb_get_height();
    g_zarqaa_surface.pitch = fb_get_pitch();

    zsr_init(zarqaa_ui, &g_zarqaa_surface);
    zsr_request_full_redraw(zarqaa_ui);
    zsr_render(zarqaa_ui);
}

static bool g_prev_left_down = false;
static bool g_prev_right_down = false;

void gui_mouse_event(int mouse_x, int mouse_y, bool left_down, bool right_down, bool moved)
{
    if (!zarqaa_ui) return;

    if (left_down && !g_prev_left_down) {
        zsr_handle_mouse_down(zarqaa_ui, mouse_x, mouse_y, right_down);
    }

    if (right_down && !g_prev_right_down && !left_down) {
        zsr_handle_mouse_down(zarqaa_ui, mouse_x, mouse_y, true);
    }

    /* Keep a captured app informed when one button changes while another
     * remains held. Do not send a duplicate move on the initial press: the
     * mouse-down callback already delivered that edge. */
    bool released_one_while_holding =
        (g_prev_left_down && !left_down && right_down) ||
        (g_prev_right_down && !right_down && left_down);
    if (moved || released_one_while_holding) {
        zsr_handle_mouse_move(zarqaa_ui, mouse_x, mouse_y, left_down, right_down);
    }

    /* Pointer capture ends only after all buttons are up. Right-button
     * release used to be lost here, leaving context-menu/drag handlers stuck. */
    if (!left_down && !right_down && (g_prev_left_down || g_prev_right_down)) {
        zsr_handle_mouse_up(zarqaa_ui);
    }

    g_prev_left_down = left_down;
    g_prev_right_down = right_down;
}
extern void ac97_init(void);
extern void driver_manager_init(void);

#include "kernel/scheduler.h"

/* No debug tasks */

/* ================================================================== */
/* FPU / SSE Initialization                                           */
/* ================================================================== */
void cpu_init_fpu(void) {
    uint64_t cr0, cr4;
    
    /* Read CR0 */
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~(1 << 2); /* Clear EM (Emulation) */
    cr0 |=  (1 << 1); /* Set MP (Monitor co-processor) */
    __asm__ volatile("mov %0, %%cr0" :: "r"(cr0));
    
    /* Read CR4 */
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1 << 9);  /* Set OSFXSR (SSE instruction support) */
    cr4 |= (1 << 10); /* Set OSXMMEXCPT (Unmasked SSE exceptions) */
    __asm__ volatile("mov %0, %%cr4" :: "r"(cr4));
    
    /* Initialize FPU */
    __asm__ volatile("fninit");

    /* Enable NX before any page table can contain PTE_NX entries. */
    if (!cpu_enable_nx()) {
        kprintf("[CPU] NX page protection is unavailable; W^X will be limited.\n");
    }
}

/* ================================================================== */
/* Limine Requests                                                    */
/* ================================================================== */

__attribute__((used, section(".limine_requests_start")))
static volatile LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests")))
static volatile LIMINE_BASE_REVISION(3);

__attribute__((used, section(".limine_requests")))
static volatile struct limine_framebuffer_request framebuffer_request = {
    .id = LIMINE_FRAMEBUFFER_REQUEST,
    .revision = 0
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_memmap_request memmap_request = {
    .id = LIMINE_MEMMAP_REQUEST,
    .revision = 0
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_hhdm_request hhdm_request = {
    .id = LIMINE_HHDM_REQUEST,
    .revision = 0
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_kernel_address_request kaddr_request = {
    .id = LIMINE_KERNEL_ADDRESS_REQUEST,
    .revision = 0
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_boot_time_request boot_time_request = {
    .id = LIMINE_BOOT_TIME_REQUEST,
    .revision = 0
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_module_request module_request = {
    .id = LIMINE_MODULE_REQUEST,
    .revision = 0
};

__attribute__((used, section(".limine_requests")))
volatile struct limine_rsdp_request rsdp_request = {
    .id = LIMINE_RSDP_REQUEST,
    .revision = 0
};

__attribute__((used, section(".limine_requests_end")))
static volatile LIMINE_REQUESTS_END_MARKER;

/* ================================================================== */
/* Global State                                                       */
/* ================================================================== */

uint64_t hhdm_offset = 0;
uint64_t kernel_virt_base = 0xFFFFFFFF80000000ULL;
uint64_t kernel_phys_base = 0;
int64_t boot_time = 0;

/* ================================================================== */
/* Kernel Entry Point                                                 */
/* ================================================================== */

void _start(void) {
    if (LIMINE_BASE_REVISION_SUPPORTED == false) {
        hang();
    }

    serial_init();
    cpu_init_fpu();
    kprintf("Zarqaa OS 0.1 booting...\n");

    if (hhdm_request.response != NULL) {
        hhdm_offset = hhdm_request.response->offset;
    } else {
        panic("HHDM request failed");
    }

    if (boot_time_request.response != NULL) {
        boot_time = boot_time_request.response->boot_time;
    }

    if (kaddr_request.response != NULL) {
        kernel_virt_base = kaddr_request.response->virtual_base;
        kernel_phys_base = kaddr_request.response->physical_base;
    }

    /* Hardware Init (no screen yet - these are silent) */
    gdt_init();
    idt_init();
    // pic_init() is removed. apic_init() will be called after ACPI is ready.
    pci_init();

    extern void pit_init(uint32_t frequency);
    pit_init(1000);
    register_irq_handler(0, pit_handler);
    // PS/2 IRQs removed for Native USB HID Support

    /* Memory Init */
    if (memmap_request.response != NULL) {
        pmm_init(memmap_request.response, hhdm_offset);
        vmm_init();
    } else {
        panic("Memory map request failed");
    }
    
    static uint8_t initial_heap[128 * 1024 * 1024] __attribute__((aligned(16)));
    heap_init((uint64_t)initial_heap, sizeof(initial_heap));

    /* GPU probe must run after PMM/VMM/heap: the VirtIO-GPU driver allocates
     * physical rings and scanout buffers during initialization. */
    gpu_init();
    
    /* Initialize SMP (Symmetric Multiprocessing) */
    extern void smp_init(void);
    smp_init();
    
    /* ACPI Init */
    extern void acpi_init(void);
    acpi_init();

    /* APIC Init (Replaces PIC) */
    extern void apic_init(void);
    apic_init();

    /* LAPIC Timer Init (Replaces PIT) */
    extern void lapic_timer_init(void);
    lapic_timer_init();

    /* Framebuffer Init */
    if (framebuffer_request.response != NULL && framebuffer_request.response->framebuffer_count > 0) {
        fb_init(framebuffer_request.response->framebuffers[0]);
    } else {
        panic("Framebuffer request failed");
    }

    /* ============================================================= */
    /* Early Boot Logger - NOW the screen is ready!                   */
    /* ============================================================= */
    early_blog_init();

    early_blog(BLOG_STEP, "CORE", "--- CPU & Core Hardware ---");
    early_blog(BLOG_OK, "CORE", "GDT initialized");
    early_blog(BLOG_OK, "CORE", "IDT initialized");
    early_blog(BLOG_OK, "CORE", "APIC initialized (Local APIC + IOAPIC)");
    extern void sensors_init(void);
    sensors_init();
    early_blog(BLOG_OK, "CORE", "Hardware Thermal & MSR Sensors initialized");
    early_blog(BLOG_OK, "PCI", "PCI bus enumerated");
    early_blog(BLOG_OK, "VIDEO", "GPU probed");
    early_blog(BLOG_OK, "CORE", "IRQ handlers registered (PIT/KB/Mouse)");

    early_blog(BLOG_STEP, "SYSTEM", "--- Memory Subsystem ---");
    early_blog(BLOG_OK, "MEMORY", "PMM (Physical Memory Manager) initialized");
    early_blog(BLOG_OK, "MEMORY", "Heap initialized (128 MB)");

    early_blog(BLOG_STEP, "TIMER", "--- Timer & Display ---");
    early_blog(BLOG_OK, "TIMER", "LAPIC Timer initialized");
    early_blog(BLOG_OK, "VIDEO", "Framebuffer active (boot logger running)");

    /* Input Init */
    early_blog(BLOG_INFO, "INPUT", "Initializing Native Input subsystem...");
    extern void input_init(void);
    input_init();
    
    early_blog(BLOG_INFO, "USB", "Initializing USB Core & HID...");
    extern void usb_core_init(void);
    usb_core_init();
    extern void usb_hid_init(void);
    usb_hid_init();

    sti(); /* Enable Interrupts - BEFORE driver_manager so IRQ timeouts fire */
    early_blog(BLOG_OK, "CORE", "CPU Interrupts ENABLED (STI)");
    kprintf("All subsystems initialized.\n");

    /* The PIT is running and interrupts are live: measure the LAPIC timer now.
     * APs wait for this value before starting their own ticks. */
    extern void lapic_timer_calibrate(void);
    lapic_timer_calibrate();

    /* Interrupts are live now, so virtio-gpu can complete via IRQ and sleep in
     * hlt while commands are outstanding instead of polling the used ring. */
    extern void virtio_gpu_irq_enable(void);
    virtio_gpu_irq_enable();

    /* Now that memory+interrupts are ready, initialize hardware */
    early_blog(BLOG_STEP, "AUDIO", "--- Audio Drivers ---");
    early_blog(BLOG_INFO, "AUDIO", "Probing Intel-compatible AC'97 controller...");
    ac97_init();
    extern bool ac97_is_available(void);
    if (ac97_is_available())
        early_blog(BLOG_OK, "AUDIO", "AC'97 PCM output is ready");
    else
        early_blog(BLOG_WARN, "AUDIO", "No working AC'97 output device");

    /* HDA registers with the PCI manager; hardware probing happens below. */
    early_blog(BLOG_INFO, "AUDIO", "Registering Intel HD Audio PCI driver...");
    hda_init();
    extern void xhci_init(void);
    xhci_init();
    early_blog(BLOG_INFO, "AUDIO", "HDA PCI driver registered; awaiting PCI probe");
    
    early_blog(BLOG_INFO, "FS/DSK", "Registering AHCI SATA driver...");
    ahci_init();
    early_blog(BLOG_OK, "FS/DSK", "AHCI SATA storage driver registered");
    extern void nvme_init(void);
    nvme_init();
    early_blog(BLOG_OK, "FS/DSK", "NVMe storage driver registered");
    
    early_blog(BLOG_STEP, "PCI", "--- PCI Device Probing (driver_manager) ---");
    early_blog(BLOG_INFO, "PCI", "Probing PCI devices and matching drivers...");
    extern bool usb_handoff_init(void);
    usb_handoff_init();
    extern void intel_gma_register(void);
    intel_gma_register();
    extern void e1000_init(void);
    e1000_init(); /* Register the real Intel PCI Ethernet driver before probing. */
    extern void igb_init(void);
    igb_init(); /* Intel igb/igc (82576, I210/I211, I225/I226). */
    driver_manager_init();
    early_blog(BLOG_OK, "PCI", "PCI driver probing complete");

    /* Apply software volume only after PCI probes have initialized HDA. */
    extern void audio_init(void);
    audio_init();
    if (ac97_is_available())
        early_blog(BLOG_OK, "AUDIO", "AC'97 audio path initialized");
    else
        early_blog(BLOG_INFO, "AUDIO", "AC'97 output not present");
    extern bool hda_is_available(void);
    if (hda_is_available())
        early_blog(BLOG_OK, "AUDIO", "HDA PCM output initialized");
    else
        early_blog(BLOG_INFO, "AUDIO", "HDA output not present or unsupported");

    /* Software Init */
    early_blog(BLOG_STEP, "SYSTEM", "--- File System ---");
    vfs_init();
    clipboard_init();
    early_blog(BLOG_OK, "FS/DSK", "VFS initialized");
    ramfs_init();
    early_blog(BLOG_OK, "FS/DSK", "RamFS mounted");
    
    /* Storage Init */
    early_blog(BLOG_INFO, "FS/DSK", "Initializing ATA/IDE...");
    ata_init();
    early_blog(BLOG_OK, "FS/DSK", "ATA/IDE storage driver initialized");
    early_blog(BLOG_INFO, "FS/DSK", "Mounting FAT filesystem...");
    bool fat_ok = fat_init();
    if (fat_ok) {
        early_blog(BLOG_OK, "FS/DSK", "FAT filesystem mounted on /hd0");
    } else {
        early_blog(BLOG_WARN, "FS/DSK", "FAT mount failed - no disk or wrong format");
    }
    
    /* Test: List contents of hard disk (/hd0) */
    struct vfs_node *hd0 = vfs_resolve_path("/hd0");
    if (hd0) {
        kprintf("\n[FS TEST] Contents of Hard Disk (/hd0):\n");
        struct vfs_node *child = hd0->children;
        if (!child) {
            kprintf("    (Empty or not formatted)\n");
        }
        while (child) {
            kprintf("    -> %s (Size: %u bytes, Type: %s)\n", 
                    child->name, (uint32_t)child->size,
                    (child->type == VFS_DIRECTORY) ? "DIR" : "FILE");
            child = child->next;
        }
        kprintf("\n");
    } else {
        kprintf("[FS TEST] No hard disk mounted.\n");
    }
    
    if (module_request.response != NULL && module_request.response->module_count > 0) {
        struct limine_file *module = module_request.response->modules[0];
        extern void tar_init(void *archive_addr, size_t archive_size);
        tar_init(module->address, module->size);
        early_blog(BLOG_OK, "SYSTEM", "initrd (TAR) module loaded");
    } else {
        early_blog(BLOG_WARN, "FS/DSK", "No initrd module - using ATA/FAT only");
        kprintf("[WARN] No initrd module loaded. Using ATA/FAT only.\n");
    }

    early_blog(BLOG_STEP, "NET", "--- Network ---");
    early_blog(BLOG_INFO, "SYSTEM", "Initializing network subsystem...");
    network_init();
    early_blog(BLOG_OK, "NET", "Network subsystem initialized");

    scheduler_init();
    early_blog(BLOG_OK, "TASK", "Task Scheduler initialized");
#ifdef ZARQAA_RUMP
    {
        extern void rump_start(void);
        rump_start();
    }
#endif

    early_blog_sep();
    early_blog(BLOG_OK, "SYSTEM", "=== Boot complete! Launching Desktop... ===");
    early_blog_finish();

    /* Launch ZML Desktop Environment */
    fb_reset_render_target();
    gui_start();
    tsc_calibrate();

    /* Keep the boot/driver log visible after the desktop appears. The window
     * stays centred until the user closes it with the red traffic light. */
    desktop_launch_app(APP_BOOT_LOGGER);

    /* Main Event Loop Profiling */
    uint64_t work_cycles = 0;
    uint64_t total_cycles = 0;
    uint64_t last_tsc = rdtsc();
    uint64_t last_report_tsc = last_tsc;
    uint64_t frame_work_start = 0;
    
    // Tracking state for Zero-Latency async input
    int last_mx = -1;
    int last_my = -1;
    bool last_left = false;
    uint64_t last_tick_ticks = pit_get_ticks();
    uint64_t last_drawn_ticks = 0;

    while (1) {
        uint64_t start_work = rdtsc();
        
        network_tick();
        
        // Take one coherent pointer sample per loop.  Repeated USB polling
        // here used to mix coordinates, press state and click latches from
        // different HID reports, which could terminate a drag unexpectedly.
        mouse_gui_frame_state_t mouse_frame;
        mouse_get_gui_frame_state(&mouse_frame);
        int mx = mouse_frame.x;
        int my = mouse_frame.y;
        bool gui_click = mouse_frame.left_clicked;
        bool gui_rclick = mouse_frame.right_clicked;
        bool left = mouse_frame.left_down || gui_click;
        bool right = mouse_frame.right_down || gui_rclick;
        
        bool mouse_moved = (mx != last_mx || my != last_my);
        bool click_changed = (left != last_left) || (right != g_prev_right_down) || gui_click || gui_rclick;
        bool key_pressed = keyboard_has_event();
        
        // 1. Process mouse and keyboard events immediately with zero input lag
        if (mouse_moved || click_changed) {
            gui_mouse_event(mx, my, left, right, mouse_moved);
            last_mx = mx;
            last_my = my;
            last_left = left;
        }

        if (key_pressed) {
            struct key_event ev;
            while (keyboard_poll_event(&ev)) {
                kprintf("[KBD] scancode: 0x%02x rel: %d c: %c\n", ev.scancode, ev.is_release, ev.c ? ev.c : ' ');
                /* Lock screen owns the keyboard: Enter/Space unlock, nothing else gets through. */
                if (zsr_lock_active()) {
                    if (!ev.is_release && (ev.scancode == 0x1c || ev.scancode == 0x39 || ev.c == '\n' || ev.c == '\r'))
                        zsr_lock_unlock();
                    continue;
                }
                if (ev.is_release && ev.scancode == 0x38) {
                    extern void zsr_switcher_alt_released(void);
                    zsr_switcher_alt_released();
                }
                if (!ev.is_release) {
                    /* Ctrl+Alt+G / Ctrl+Alt+Shift+G: GPU fault-injection test.
                     * Mode 1 exercises tier-1 queue recovery, mode 2 exercises
                     * the full device reset + resource recreation path. */
                    /* Ctrl+Alt+R: print the compositor/frame report now. The
                     * benchmark uses this instead of waiting for the 5 s guest
                     * timer, which runs slower than wall time under QEMU. */
                    if (ev.ctrl && ev.alt && ev.scancode == 0x13) {
                        extern void zsr_stats_report(void);
                        frame_stats_report();
                        zsr_stats_report();
                        continue;
                    }
#ifdef ZARQAA_INTEL_GEN7_TEST
                    /* Ctrl+Alt+7: manual Gen7 hardware selftest. It runs only
                     * after the desktop is up, so a GT hang cannot block boot.
                     * Shift also requests the IVB clear batch (IVB only). */
                    if (ev.ctrl && ev.alt && ev.scancode == 0x08) {
                        extern bool intel_gen7_selftest(bool run_clear);
                        extern bool intel_gen7_selftest_probe(void);
                        if (ev.shift) {
                            kprintf("[Gen7 TEST] manual full init requested (ring + clear)\n");
                            intel_gen7_selftest(true);
                        } else {
                            kprintf("[Gen7 TEST] manual probe requested (read-only)\n");
                            intel_gen7_selftest_probe();
                        }
                        continue;
                    }
                    /* Ctrl+Alt+8: full RCS init + one real batch + seqno fence. */
                    if (ev.ctrl && ev.alt && !ev.shift && ev.scancode == 0x09) {
                        extern bool intel_gen7_selftest_batch(void);
                        kprintf("[Gen7 TEST] manual full+batch requested\n");
                        intel_gen7_selftest_batch();
                        continue;
                    }
                    /* Ctrl+Alt+9: first 3D pipeline slice (PIPELINE_SELECT 3D). */
                    if (ev.ctrl && ev.alt && !ev.shift && ev.scancode == 0x0A) {
                        extern bool intel_gen7_selftest_3d_select(void);
                        kprintf("[Gen7 TEST] manual 3d-select requested\n");
                        intel_gen7_selftest_3d_select();
                        continue;
                    }
                    /* Ctrl+Alt+0: 3D select + clipped drawing rectangle. */
                    if (ev.ctrl && ev.alt && !ev.shift && ev.scancode == 0x0B) {
                        extern bool intel_gen7_selftest_3d_rect(void);
                        kprintf("[Gen7 TEST] manual 3d-rect requested\n");
                        intel_gen7_selftest_3d_rect();
                        continue;
                    }
                    /* Ctrl+Alt+1: render target surface + drawing rectangle. */
                    if (ev.ctrl && ev.alt && !ev.shift && ev.scancode == 0x02) {
                        extern bool intel_gen7_selftest_3d_target(void);
                        kprintf("[Gen7 TEST] manual 3d-target requested\n");
                        intel_gen7_selftest_3d_target();
                        continue;
                    }
                    /* Ctrl+Alt+2: upload VS/PS shaders into GGTT. */
                    if (ev.ctrl && ev.alt && !ev.shift && ev.scancode == 0x03) {
                        extern bool intel_gen7_selftest_3d_shaders(void);
                        kprintf("[Gen7 TEST] manual 3d-shaders requested\n");
                        intel_gen7_selftest_3d_shaders();
                        continue;
                    }
                    /* Ctrl+Alt+3: dry-run full 3D state batch (no submit). */
                    if (ev.ctrl && ev.alt && !ev.shift && ev.scancode == 0x04) {
                        extern bool intel_gen7_selftest_3d_state_stage(unsigned stage, bool submit);
                        kprintf("[Gen7 TEST] manual 3d-state dump requested\n");
                        intel_gen7_selftest_3d_state_stage(3, false);
                        continue;
                    }
                    /* Ctrl+Alt+4: full Gen7 triangle pipeline (all state +
                     * 3DPRIMITIVE TRILIST). Shift also presents the 256x256
                     * target at (0,0) on the real display. */
                    if (ev.ctrl && ev.alt && ev.scancode == 0x05) {
                        extern bool intel_gen7_selftest_3d_triangle(bool present);
                        kprintf("[Gen7 TEST] manual 3d-triangle requested%s\n",
                                ev.shift ? " + present" : "");
                        intel_gen7_selftest_3d_triangle(ev.shift);
                        continue;
                    }
                    /* Ctrl+Alt+Shift+5: rotating triangle demo (96 frames). */
                    if (ev.ctrl && ev.alt && ev.shift && ev.scancode == 0x06) {
                        extern bool intel_gen7_selftest_3d_spin(void);
                        kprintf("[Gen7 TEST] manual 3d-spin requested\n");
                        intel_gen7_selftest_3d_spin();
                        continue;
                    }
                    /* Ctrl+Alt+5: submit base + 3DSTATE_VS. */
                    if (ev.ctrl && ev.alt && !ev.shift && ev.scancode == 0x06) {
                        extern bool intel_gen7_selftest_3d_state_stage(unsigned stage, bool submit);
                        kprintf("[Gen7 TEST] manual 3d-state1 requested\n");
                        intel_gen7_selftest_3d_state_stage(1, true);
                        continue;
                    }
                    /* Ctrl+Alt+6: submit base + VS + PS/binding. */
                    if (ev.ctrl && ev.alt && !ev.shift && ev.scancode == 0x07) {
                        extern bool intel_gen7_selftest_3d_state_stage(unsigned stage, bool submit);
                        kprintf("[Gen7 TEST] manual 3d-state2 requested\n");
                        intel_gen7_selftest_3d_state_stage(2, true);
                        continue;
                    }
#endif
                    /* Ctrl+Alt+C: toggle the hybrid window frame cache. */
                    if (ev.ctrl && ev.alt && ev.scancode == 0x2E) {
                        extern void zsr_toggle_window_cache(void);
                        zsr_toggle_window_cache();
                        continue;
                    }
                    /* Ctrl+Alt+S: toggle the 9-slice shadow cache. */
                    if (ev.ctrl && ev.alt && ev.scancode == 0x1F) {
                        extern void zsr_toggle_shadow_cache(void);
                        zsr_toggle_shadow_cache();
                        continue;
                    }
                    /* Ctrl+Alt+M: SIMD fill/copy microbenchmark. */
                    if (ev.ctrl && ev.alt && ev.scancode == 0x32) {
                        extern void zsr_simd_benchmark(void);
                        zsr_simd_benchmark();
                        continue;
                    }
                    if (ev.ctrl && ev.alt && ev.scancode == 0x22) {
                        extern void virtio_gpu_debug_inject(int mode);
                        virtio_gpu_debug_inject(ev.shift ? 2 : 1);
                        /* The GPU injection marks a dirty rect, but ZSR only
                         * repaints when its own damage list or full-redraw flag
                         * asks for it. Force one frame so the next batch flush
                         * actually consumes the injected fault. */
                        zsr_request_full_redraw(zarqaa_ui);
                        continue;
                    }
                    /* Fullscreen game owns the keyboard while it is active. */
                    extern bool zr_game_active(void);
                    extern void zr_game_key(char c, unsigned char sc);
                    if (zr_game_active()) {
                        zr_game_key(ev.c, ev.scancode);
                        continue;
                    }
                    /* Alt+Tab switcher owns the keyboard while it is open. */
                    extern bool zsr_switcher_handle_key(uint8_t scancode, bool shift, bool alt);
                    if (zsr_switcher_handle_key(ev.scancode, ev.shift, ev.alt))
                        continue;
                    /* F11 or F10 Key toggles Window Maximize / Fullscreen */
                    if (ev.scancode == 0x57 || ev.scancode == 0x44) {
                        zsr_toggle_maximize_active(zarqaa_ui);
                    }
                    /* F8 Key toggles Hardware VSync on/off */
                    if (ev.scancode == 0x42) {
                        fb_set_vsync(!fb_get_vsync());
                    }
                    /* F7: open the Launchpad (debug GPU window compositing) */
                    if (ev.scancode == 0x41) {
                        extern void zsr_debug_open_launchpad(void);
                        zsr_debug_open_launchpad();
                    }
                    /* F1: re-composite all WM windows via GPU (no launch) —
                     * the diagnostic entry point for cmds/bytes measurement. */
                    if (ev.scancode == 0x3B) {
                        extern void zsr_gpu_composite_all_windows(void);
                        zsr_gpu_composite_all_windows();
                    }
                    /* F2: spawn 3 more distinct WM windows, then GPU-composite
                     * all of them (the reference single-submit frame path). */
                    if (ev.scancode == 0x3C) {
                        extern void zsr_gpu_composite_all_windows(void);
                        static const int spawn_ids[] = { 0, 2, 1, 3, 4, 20, 19, 21, 17 };
                        static int spawn_next = 0;
                        for (int s = 0; s < 3 && spawn_next < 9; s++)
                            desktop_launch_app(spawn_ids[spawn_next++]);
                        zsr_gpu_composite_all_windows();
                    }
                    /* F6: open a second window and composite ALL WM windows via GPU */
                    if (ev.scancode == 0x40) {
                        desktop_launch_app(APP_CALCULATOR);
                        zsr_gpu_composite_all_windows();
                    }
                    /* F5: switch focus to the next visible window */
                    if (ev.scancode == 0x3F) {
                        zsr_debug_cycle_focus();
                    }
                    /* F4: toggle the rotating 3D cube demo (real 3D) */
                    if (ev.scancode == 0x3E) {
                        extern void zr_demo3d_toggle(void);
                        zr_demo3d_toggle();
                    }
                    /* F3: probe the 3D demo centre pixel */
                    if (ev.scancode == 0x3D) {
                        extern void zr_demo3d_probe(void);
                        zr_demo3d_probe();
                    }
                    /* F9: test hardware 3D clear */
                    if (ev.scancode == 0x43) {
                        extern void virgl_compositor_clear(uint32_t color);
                        virgl_compositor_clear(0xFF00FF00);
                    }
                    /* F12: toggle the ZR 3D overlay demo */
                    if (ev.scancode == 0x58) {
                        extern void zr_demo_toggle(void);
                        zr_demo_toggle();
                    }
                    /* F11: read the rendered quad back and report it on serial */
                    if (ev.scancode == 0x57) {
                        extern void zr_demo_probe(void);
                        zr_demo_probe();
                    }
                    /* F10: stage-by-stage 3D self test */
                    if (ev.scancode == 0x44) {
                        extern void zr_selftest(void);
                        zr_selftest();
                    }
                    /* Multi-selection shortcuts: Ctrl+A select all, Ctrl+W close
                     * selected, Ctrl+M minimize selected, Esc clear. Consumed
                     * here so they never reach the focused app as characters. */
                    bool sel_key_consumed = false;
                    struct window *win = wm_get_focused();
                    bool text_focus = win && win->text_input;
                    {
                        extern bool keyboard_ctrl_pressed(void);
                        extern int  wm_selected_count(void);
                        extern void wm_select_all(void);
                        extern void wm_close_selected(void);
                        extern void wm_minimize_selected(void);
                        extern void wm_clear_selection(void);
                        if (ev.scancode == 0x01 && wm_selected_count() > 0) {
                            wm_clear_selection();
                            sel_key_consumed = true;
                        }
                        if (keyboard_ctrl_pressed() && !text_focus) {
                            char c = ev.c;
                            if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
                            /* Ctrl+letter may arrive as the ASCII control code. */
                            if (c == 'a' || c == 1)  { wm_select_all(); sel_key_consumed = true; }
                            else if (c == 'w' || c == 23) { wm_close_selected(); sel_key_consumed = true; }
                            else if (c == 'm' || c == 13) { wm_minimize_selected(); sel_key_consumed = true; }
                            else if (c == 'b' || c == 2) {
                                extern void wm_selection_selftest(void);
                                wm_selection_selftest();
                                sel_key_consumed = true;
                            }
                            else if (c == 'e' || c == 5) {
                                desktop_launch_app(APP_WORD);
                                sel_key_consumed = true;
                            }
                            else if (c == 'g' || c == 7) {
                                extern void zr_game_toggle(void);
                                zr_game_toggle();
                                sel_key_consumed = true;
                            }
                        }
                    }
                    if (!sel_key_consumed && win && win->on_key) {
                        win->on_key(win, ev.c, ev.scancode);
                        win->needs_redraw = true;
                    }
                }
            }
        }

        // 2. Frame pacing. App timers (on_tick) keep a fixed 16 ms cadence:
        // several apps count ticks as time. Drawing is paced separately: a
        // pending frame is drawn as soon as 16 ms have passed since the last
        // presented frame, instead of waiting for the next timer slot. This
        // still caps motion at ~60 frames/s so a 125 Hz mouse cannot backlog
        // the present queue. Clicks/keys tick and draw immediately.
        uint64_t now_ticks = pit_get_ticks();
        bool urgent = click_changed || key_pressed;
        bool tick_due = urgent || (now_ticks - last_tick_ticks >= 16);
#if ZARQAA_EVENT_PACING
        bool draw_ok = urgent || (now_ticks - last_drawn_ticks >= 16);
#else
        /* Previous behaviour, kept for comparisons: draw only on the timer slot. */
        bool draw_ok = tick_due;
#endif
        extern bool zr_demo3d_active(void);
        extern void zr_demo3d_frame(void);
        bool demo3d = zr_demo3d_active();
        bool should_render = demo3d ? tick_due
                                    : (tick_due || (draw_ok && zsr_has_pending_frame(zarqaa_ui)));
        if (should_render) {
            frame_work_start = rdtsc();
            bool drew;
            if (demo3d) {
                zr_demo3d_frame();
                drew = true;
            } else {
                drew = zsr_render_paced(zarqaa_ui, tick_due, draw_ok);
            }
            if (tick_due) last_tick_ticks = now_ticks;
            if (drew) last_drawn_ticks = now_ticks;
            /* A presented frame or an idle 16 ms slot counts toward FPS;
             * tick-only passes that deferred a draw do not. */
            bool slot = drew || (tick_due && draw_ok);
            if (slot) g_fps_frame_count++;

            if (slot && g_tsc_per_ms) {
                uint64_t frame_end = rdtsc();
                uint32_t now = pit_get_ms();
                uint32_t work_us = (uint32_t)(((frame_end - frame_work_start) * 1000ull) /
                                              g_tsc_per_ms);
                uint32_t interval = g_last_render_ms
                    ? (uint32_t)(now - g_last_render_ms) : 0;
                if (interval > 0 && interval <= 500)
                    frame_stats_record(work_us, interval);
                g_last_render_ms = now;
            }
        }

        /* Calculate exact live FPS every second. pit_get_ticks() is at the
         * configured rate (100 Hz by default), so use milliseconds. */
        uint32_t now_ms = pit_get_ms();
        if (now_ms - g_last_fps_ms >= 1000) {
            g_current_fps = (uint32_t)((g_fps_frame_count * 1000u) / (now_ms - g_last_fps_ms));
            g_fps_frame_count = 0;
            g_last_fps_ms = now_ms;
            static int perf_tick = 0;
            if (++perf_tick >= 2) { perf_tick = 0; kprintf("ZR PERF: %u fps\n", g_current_fps); }
            /* Commands/sec — the number that judges every optimization. */
            {
                extern bool zr_demo_active(void);
                extern void virtio_gpu_stats_dump(const char *);
                extern uint32_t virtio_gpu_stat_cmds(void);
                extern uint32_t virgl_compositor_upload_count(void);
                extern uint32_t virgl_compositor_skip_count(void);
                extern uint64_t virgl_compositor_upload_bytes(void);
                uint32_t cmds = virtio_gpu_stat_cmds();
                virtio_gpu_stats_dump(zr_demo_active() ? "demo" : "desktop");
                kprintf("ZR comp: cmds=%u uploads=%u bytes=%llu skips=%u\n",
                        cmds, virgl_compositor_upload_count(),
                        (unsigned long long)virgl_compositor_upload_bytes(),
                        virgl_compositor_skip_count());
            }
        }

        if (g_last_frame_report_ms == 0) g_last_frame_report_ms = now_ms;
        if (now_ms - g_last_frame_report_ms >= 5000) {
            frame_stats_report();
            {
                extern void zsr_stats_report(void);
                zsr_stats_report();
            }
            g_last_frame_report_ms = now_ms;
        }

        uint64_t end_work = rdtsc();
        work_cycles += (end_work - start_work);
        
        // Wait for the next hardware interrupt (Timer, Mouse, Keyboard)
        __asm__ volatile("sti; hlt");
        
        uint64_t now_tsc = rdtsc();
        total_cycles = now_tsc - last_report_tsc;
        
        /* Update stats approx every ~500ms depending on CPU speed, or just by cycle count */
        /* Assuming a 2GHz CPU, 1 billion cycles is 500ms */
        if (total_cycles > 1000000000ULL) {
            gui_cpu_usage = (int)((work_cycles * 100) / total_cycles);
            if (gui_cpu_usage > 100) gui_cpu_usage = 100;
            if (gui_cpu_usage < 1) gui_cpu_usage = 1;
            
            work_cycles = 0;
            last_report_tsc = now_tsc;
        }
    }
}
