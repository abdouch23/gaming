/* Virtual Intel HD Graphics 4400 (Haswell GT2, 8086:0A16) for host testing.
 *
 * Runs the unmodified drivers/gpu/intel_gma.c against a software model of the
 * parts it touches: BAR0 MMIO, the Gen7 32-bit GGTT at BAR0+2 MiB, display
 * plane A/B/C registers, and the BLT ring executing XY_COLOR_BLT /
 * XY_SRC_COPY_BLT. Guest "physical" memory is one arena; hhdm_offset points at
 * it, exactly as the kernel's higher-half direct map does.
 *
 * The BLT ring register page is mapped read-only for the driver. Each MMIO
 * store faults, the handler decodes the store, applies it through a writable
 * alias and, on a TAIL write, executes the ring synchronously. No threads, so
 * results never depend on scheduling.
 *
 * Every scenario runs in a forked child because the driver keeps static
 * state. Model faults (bad command, unmapped GTT page, wrong depth, out of
 * bounds) fail the scenario. */
#define _GNU_SOURCE
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>

#include "kernel/pci.h"
#include "kernel/driver.h"
#include "intel_gma.h"

/* ── Guest physical layout ─────────────────────────────────────────────── */
#define ARENA_SIZE     (128ull << 20)
#define PMM_BASE       0x00100000ull           /* bump allocator, below 64 MiB */
#define PMM_LIMIT      0x04000000ull
#define MMIO_PHYS      0x04000000ull           /* BAR0, 4 MiB */
#define MMIO_SIZE      (4ull << 20)
#define GTT_OFF        0x200000ull             /* Gen7 GGTT inside BAR0 */
#define GTT_ENTRIES    (512u * 1024u)          /* 2 MiB of 32-bit PTEs */
#define STOLEN_PHYS    0x05000000ull           /* firmware scanout pages */
#define APERTURE_PHYS  0xC0000000ull

#define REG_PAGE       0x22000u                /* BLT ring registers */
#define RING_TAIL      0x22030u
#define RING_HEAD      0x22034u
#define RING_START     0x22038u
#define RING_CTL       0x2203Cu

#define PANEL_W        1366
#define PANEL_H        768
#define PANEL_STRIDE   5504u                   /* 64-byte aligned, as firmware does */

uint64_t hhdm_offset;
uint64_t *kernel_pml4;
static uint8_t *arena;
static volatile uint32_t *reg_alias;           /* writable alias of REG_PAGE */
static uint64_t pmm_next = PMM_BASE;
static uint16_t pci_cmd_reg;

static struct {
    bool drop_ring_writes;   /* GT power-gated: ring register writes are lost */
    bool hang;               /* engine never advances HEAD */
    unsigned cmds;           /* executed BLT commands */
    char fault[256];         /* first model fault */
} card;

static bool verbose;

/* ── Kernel symbols intel_gma.c links against ──────────────────────────── */
void kprintf(const char *fmt, ...) {
    if (!verbose) return;
    va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap);
}
void vmm_map_mmio(uint64_t *pml4, uint64_t virt, uint64_t phys, uint64_t flags) {
    (void)pml4; (void)flags;
    if (virt != phys + hhdm_offset) { fprintf(stderr, "bad MMIO mapping\n"); _exit(3); }
}
uint64_t pmm_alloc_blocks_low32(uint64_t count) {
    uint64_t p = pmm_next;
    if (p + count * 4096 > PMM_LIMIT) return 0;
    pmm_next += count * 4096;
    return p;
}
void pmm_free_blocks(uint64_t addr, uint64_t count) { (void)addr; (void)count; }
uint16_t pci_read_config_word(uint8_t b, uint8_t d, uint8_t f, uint8_t off) {
    (void)b; (void)d; (void)f; return off == 0x04 ? pci_cmd_reg : 0;
}
void pci_write_config_word(uint8_t b, uint8_t d, uint8_t f, uint8_t off, uint16_t v) {
    (void)b; (void)d; (void)f; if (off == 0x04) pci_cmd_reg = v;
}
int fb_get_width(void) { return PANEL_W; }
int fb_get_height(void) { return PANEL_H; }
int fb_get_pitch(void) { return (int)PANEL_STRIDE; }
void driver_register(pci_driver_t *drv) { (void)drv; }

/* ── Card model ────────────────────────────────────────────────────────── */
static inline uint32_t *mmio32(uint32_t off) { return (uint32_t *)(arena + MMIO_PHYS + off); }
static inline uint32_t *gtt32(void) { return (uint32_t *)(arena + MMIO_PHYS + GTT_OFF); }

static void model_fault(const char *fmt, ...) {
    if (card.fault[0]) return;
    va_list ap; va_start(ap, fmt);
    vsnprintf(card.fault, sizeof(card.fault), fmt, ap);
    va_end(ap);
}

/* Translate a GGTT address to a host pointer; NULL (and a fault) if unmapped. */
static uint8_t *gtt_ptr(uint32_t gaddr) {
    uint32_t idx = gaddr >> 12;
    if (idx >= GTT_ENTRIES) { model_fault("GTT address 0x%x beyond GGTT", gaddr); return NULL; }
    uint32_t pte = gtt32()[idx];
    if (!(pte & 1)) { model_fault("GPU access to unmapped GTT page 0x%x", gaddr & ~0xFFFu); return NULL; }
    uint64_t phys = (uint64_t)(pte & 0xFFFFF000u) | (gaddr & 0xFFFu);
    if (phys + 4 > ARENA_SIZE) { model_fault("PTE points outside RAM: 0x%llx", (unsigned long long)phys); return NULL; }
    return arena + phys;
}

static bool px_addr(uint32_t base, int32_t pitch, int x, int y, uint8_t **out) {
    int64_t off = (int64_t)y * pitch + (int64_t)x * 4;
    if (off < 0) { model_fault("negative surface offset"); return false; }
    *out = gtt_ptr(base + (uint32_t)off);
    return *out != NULL;
}

static uint32_t ring_dword(uint32_t start, uint32_t size, uint32_t *head) {
    uint8_t *p = gtt_ptr(start + *head);
    *head = (*head + 4) % size;
    return p ? *(uint32_t *)p : 0;
}

static bool check_br13(uint32_t br13, uint8_t want_rop, const char *name) {
    if (((br13 >> 24) & 3u) != 3u) { model_fault("%s: color depth is not 32bpp (BR13=0x%x)", name, br13); return false; }
    if (((br13 >> 16) & 0xFFu) != want_rop) { model_fault("%s: unexpected ROP 0x%x", name, (br13 >> 16) & 0xFF); return false; }
    if ((br13 & 3u) != 0) { model_fault("%s: pitch 0x%x not dword aligned", name, br13 & 0xFFFF); return false; }
    return true;
}

static void exec_ring(uint32_t new_tail) {
    uint32_t start = reg_alias[(RING_START - REG_PAGE) / 4] & 0xFFFFF000u;
    uint32_t ctl = reg_alias[(RING_CTL - REG_PAGE) / 4];
    if (!(ctl & 1)) return; /* TAIL is programmed before the ring is enabled */
    uint32_t size = (((ctl >> 12) & 0x1FFu) + 1) * 4096u;
    uint32_t head = reg_alias[(RING_HEAD - REG_PAGE) / 4] & 0x1FFFFCu;

    while (head != new_tail && !card.fault[0]) {
        uint32_t dw0 = ring_dword(start, size, &head);
        if (dw0 == 0) continue; /* MI_NOOP */
        uint32_t client = dw0 >> 29, opcode = (dw0 >> 22) & 0x7F, len = (dw0 & 0xFF) + 2;
        uint32_t d[8] = { dw0 };
        if (client != 2) { model_fault("unsupported command 0x%08x", dw0); break; }
        if (len > 8) { model_fault("2D command too long (0x%08x)", dw0); break; }
        for (uint32_t i = 1; i < len; i++) d[i] = ring_dword(start, size, &head);
        if (((dw0 >> 20) & 3u) != 3u) { model_fault("2D command without RGB+alpha write enable"); break; }

        int x1 = d[2] & 0xFFFF, y1 = d[2] >> 16, x2 = d[3] & 0xFFFF, y2 = d[3] >> 16;
        if (x2 <= x1 || y2 <= y1) { model_fault("empty or inverted rectangle"); break; }
        int32_t dpitch = (int16_t)(d[1] & 0xFFFF);

        if (opcode == 0x50 && len == 6) {            /* XY_COLOR_BLT */
            if (!check_br13(d[1], 0xF0, "XY_COLOR_BLT")) break;
            for (int y = y1; y < y2 && !card.fault[0]; y++)
                for (int x = x1; x < x2; x++) {
                    uint8_t *p; if (!px_addr(d[4], dpitch, x, y, &p)) break;
                    *(uint32_t *)p = d[5];
                }
        } else if (opcode == 0x53 && len == 8) {     /* XY_SRC_COPY_BLT */
            if (!check_br13(d[1], 0xCC, "XY_SRC_COPY_BLT")) break;
            int sx = d[5] & 0xFFFF, sy = d[5] >> 16, w = x2 - x1, h = y2 - y1;
            int32_t spitch = (int16_t)(d[6] & 0xFFFF);
            if (spitch & 3) { model_fault("source pitch not dword aligned"); break; }
            uint32_t *tmp = malloc((size_t)w * h * 4);
            for (int y = 0; y < h && !card.fault[0]; y++)
                for (int x = 0; x < w; x++) {
                    uint8_t *p; if (!px_addr(d[7], spitch, sx + x, sy + y, &p)) break;
                    tmp[y * w + x] = *(uint32_t *)p;
                }
            for (int y = 0; y < h && !card.fault[0]; y++)
                for (int x = 0; x < w; x++) {
                    uint8_t *p; if (!px_addr(d[4], dpitch, x1 + x, y1 + y, &p)) break;
                    *(uint32_t *)p = tmp[y * w + x];
                }
            free(tmp);
        } else {
            model_fault("unsupported 2D opcode 0x%x len %u", opcode, len);
            break;
        }
        card.cmds++;
    }
    reg_alias[(RING_HEAD - REG_PAGE) / 4] = head;
}

static void reg_write(uint32_t off, uint32_t val) {
    if (card.drop_ring_writes && (off == RING_START || off == RING_CTL)) return;
    reg_alias[(off - REG_PAGE) / 4] = val;
    if (off == RING_TAIL && !card.hang) exec_ring(val & 0x1FFFF8u);
}

/* ── Store-instruction decoder for the trapped register page ───────────── */
static const int greg_of[16] = {
    REG_RAX, REG_RCX, REG_RDX, REG_RBX, REG_RSP, REG_RBP, REG_RSI, REG_RDI,
    REG_R8, REG_R9, REG_R10, REG_R11, REG_R12, REG_R13, REG_R14, REG_R15,
};

static void on_segv(int sig, siginfo_t *si, void *uctx) {
    (void)sig;
    ucontext_t *uc = uctx;
    uint8_t *fault = si->si_addr;
    uint8_t *page = arena + MMIO_PHYS + REG_PAGE;
    if (fault < page || fault >= page + 4096) {
        fprintf(stderr, "unexpected fault at %p\n", (void *)fault);
        _exit(4);
    }
    uint8_t *ip = (uint8_t *)uc->uc_mcontext.gregs[REG_RIP];
    uint8_t *p = ip, rex = 0;
    if ((*p & 0xF0) == 0x40) rex = *p++;
    uint8_t op = *p++;
    uint8_t modrm = *p++;
    uint8_t mod = modrm >> 6, reg = (modrm >> 3) & 7, rm = modrm & 7;
    if (mod == 3 || (op != 0x89 && !(op == 0xC7 && reg == 0)) || (rex & 0x08)) {
        fprintf(stderr, "unsupported MMIO store opcode 0x%02x at %p\n", op, (void *)ip);
        _exit(5);
    }
    if (rm == 4) { uint8_t sib = *p++; if (mod == 0 && (sib & 7) == 5) p += 4; }
    else if (mod == 0 && rm == 5) p += 4;
    if (mod == 1) p += 1; else if (mod == 2) p += 4;
    uint32_t val;
    if (op == 0x89) val = (uint32_t)uc->uc_mcontext.gregs[greg_of[reg | ((rex & 4) ? 8 : 0)]];
    else { memcpy(&val, p, 4); p += 4; }
    reg_write((uint32_t)(fault - (arena + MMIO_PHYS)), val);
    uc->uc_mcontext.gregs[REG_RIP] = (greg_t)p;
}

/* ── Card bring-up as firmware leaves it ───────────────────────────────── */
typedef struct {
    uint16_t device_id;
    uint32_t plane;          /* 0..2, or 3 = no active plane */
    bool tiled;
    uint32_t scanout_gtt;
} firmware_state_t;

static pci_device_t make_card(const firmware_state_t *fw) {
    int fd = memfd_create("hd4400", 0);
    if (fd < 0 || ftruncate(fd, (off_t)ARENA_SIZE) != 0) { perror("memfd"); _exit(2); }
    arena = mmap(NULL, ARENA_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    reg_alias = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
                     (off_t)(MMIO_PHYS + REG_PAGE));
    if (arena == MAP_FAILED || reg_alias == MAP_FAILED) { perror("mmap"); _exit(2); }
    hhdm_offset = (uint64_t)(uintptr_t)arena;

    /* Firmware scanout: linear XRGB8888 at fw->scanout_gtt, pages in stolen memory. */
    uint32_t pages = (PANEL_STRIDE * PANEL_H + 4095) / 4096;
    for (uint32_t i = 0; i < pages; i++)
        gtt32()[fw->scanout_gtt / 4096 + i] = (uint32_t)(STOLEN_PHYS + i * 4096ull) | 1u;
    uint32_t *stolen = (uint32_t *)(arena + STOLEN_PHYS);
    for (uint32_t i = 0; i < PANEL_STRIDE * PANEL_H / 4; i++) stolen[i] = 0xDEADBEEFu;

    static const uint32_t plane_base[3] = { 0x70180, 0x71180, 0x72180 };
    if (fw->plane < 3) {
        uint32_t b = plane_base[fw->plane];
        *mmio32(b) = (1u << 31) | (6u << 26) | (fw->tiled ? (1u << 10) : 0); /* enable, XRGB8888 */
        *mmio32(b + 0x08) = PANEL_STRIDE;
        *mmio32(b + 0x1C) = fw->scanout_gtt | 0x4;  /* low flag bit set like real HW may report */
    }

    if (mprotect(arena + MMIO_PHYS + REG_PAGE, 4096, PROT_READ) != 0) { perror("mprotect"); _exit(2); }
    struct sigaction sa = {0};
    sa.sa_sigaction = on_segv;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, NULL);

    pci_device_t dev = {0};
    dev.vendor_id = 0x8086;
    dev.device_id = fw->device_id;
    dev.class_code = 0x03;
    dev.bar[0] = (uint32_t)MMIO_PHYS | 0x4;          /* 64-bit memory BAR */
    dev.bar[2] = (uint32_t)APERTURE_PHYS | 0xC;      /* 64-bit prefetchable */
    return dev;
}

static uint32_t *front_px(int x, int y) {
    return (uint32_t *)(arena + STOLEN_PHYS + (size_t)y * PANEL_STRIDE + (size_t)x * 4);
}

/* ── Scenarios ─────────────────────────────────────────────────────────── */
#define REQUIRE(c, ...) do { if (!(c)) { printf("    reason: " __VA_ARGS__); printf("\n"); return false; } } while (0)

static const firmware_state_t HD4400 = { 0x0A16, 0, false, 0 };

static bool bring_up(pci_device_t *dev) {
    /* Same sequence as gpu_intel_acquire_framebuffer(): width*4 backbuffer. */
    if (!intel_gma_init(dev, PANEL_W, PANEL_H, PANEL_W * 4)) return false;
    intel_gma_set_front_pitch(PANEL_STRIDE);
    return intel_gma_setup_double_buffer();
}

static bool sc_fill(void) {
    pci_device_t dev = make_card(&HD4400);
    REQUIRE(bring_up(&dev), "bring-up failed");
    REQUIRE(intel_gma_fill_rect(10, 20, 100, 50, 0xFF336699u), "fill_rect returned false");
    uint32_t *bb = intel_gma_backbuffer_virt();
    for (int y = 0; y < PANEL_H; y++)
        for (int x = 0; x < PANEL_W; x++) {
            bool in = x >= 10 && x < 110 && y >= 20 && y < 70;
            uint32_t want = in ? 0xFF336699u : 0;
            REQUIRE(bb[y * PANEL_W + x] == want, "pixel (%d,%d)=0x%08x want 0x%08x", x, y, bb[y * PANEL_W + x], want);
        }
    return true;
}

static bool sc_present_full(void) {
    pci_device_t dev = make_card(&HD4400);
    REQUIRE(bring_up(&dev), "bring-up failed");
    uint32_t *bb = intel_gma_backbuffer_virt();
    for (int y = 0; y < PANEL_H; y++)
        for (int x = 0; x < PANEL_W; x++) bb[y * PANEL_W + x] = ((uint32_t)y << 16) ^ (uint32_t)x ^ 0xFF000000u;
    REQUIRE(intel_gma_present_rect(0, 0, PANEL_W, PANEL_H), "present_rect refused 5464-byte backbuffer into 5504-byte scanout");
    for (int y = 0; y < PANEL_H; y++) {
        for (int x = 0; x < PANEL_W; x++)
            REQUIRE(*front_px(x, y) == bb[y * PANEL_W + x], "scanout (%d,%d)=0x%08x want 0x%08x", x, y, *front_px(x, y), bb[y * PANEL_W + x]);
        for (int x = PANEL_W; x < (int)(PANEL_STRIDE / 4); x++)
            REQUIRE(*front_px(x, y) == 0xDEADBEEFu, "stride padding overwritten at row %d", y);
    }
    return true;
}

static bool sc_present_partial(void) {
    pci_device_t dev = make_card(&HD4400);
    REQUIRE(bring_up(&dev), "bring-up failed");
    uint32_t *bb = intel_gma_backbuffer_virt();
    for (int i = 0; i < PANEL_W * PANEL_H; i++) bb[i] = 0xFF00FF00u + (uint32_t)i;
    REQUIRE(intel_gma_present_rect(500, 300, 77, 33), "present_rect failed");
    for (int y = 0; y < PANEL_H; y++)
        for (int x = 0; x < PANEL_W; x++) {
            bool in = x >= 500 && x < 577 && y >= 300 && y < 333;
            uint32_t want = in ? bb[y * PANEL_W + x] : 0xDEADBEEFu;
            REQUIRE(*front_px(x, y) == want, "scanout (%d,%d)=0x%08x want 0x%08x", x, y, *front_px(x, y), want);
        }
    return true;
}

static bool sc_copy(void) {
    pci_device_t dev = make_card(&HD4400);
    REQUIRE(bring_up(&dev), "bring-up failed");
    uint32_t *bb = intel_gma_backbuffer_virt();
    for (int y = 0; y < 40; y++)
        for (int x = 0; x < 60; x++) bb[(100 + y) * PANEL_W + 200 + x] = 0xFF000000u | (uint32_t)(y * 60 + x);
    REQUIRE(intel_gma_copy_rect(200, 100, 900, 600, 60, 40), "copy_rect failed");
    for (int y = 0; y < 40; y++)
        for (int x = 0; x < 60; x++)
            REQUIRE(bb[(600 + y) * PANEL_W + 900 + x] == (0xFF000000u | (uint32_t)(y * 60 + x)), "copied pixel (%d,%d) wrong", x, y);
    return true;
}

static bool expect_fallback(const firmware_state_t *fw, const char *why) {
    pci_device_t dev = make_card(fw);
    REQUIRE(!intel_gma_init(&dev, PANEL_W, PANEL_H, PANEL_W * 4), "driver accepted: %s", why);
    REQUIRE(!intel_gma_is_active(), "driver active after refusing");
    REQUIRE(card.cmds == 0, "commands executed after refusing");
    return true;
}
static bool sc_tiled(void)      { firmware_state_t f = HD4400; f.tiled = true; return expect_fallback(&f, "tiled scanout"); }
static bool sc_no_plane(void)   { firmware_state_t f = HD4400; f.plane = 3; return expect_fallback(&f, "no active plane"); }
static bool sc_overlap(void)    { firmware_state_t f = HD4400; f.scanout_gtt = 16u << 20; return expect_fallback(&f, "scanout overlapping backbuffer GTT"); }
static bool sc_gen11(void)      { firmware_state_t f = HD4400; f.device_id = 0x8A52; return expect_fallback(&f, "Gen11 (no backend)"); }
static bool sc_unknown(void)    { firmware_state_t f = HD4400; f.device_id = 0x1234; return expect_fallback(&f, "unknown PCI ID"); }

static bool sc_plane_b(void) {
    firmware_state_t f = HD4400; f.plane = 1;
    pci_device_t dev = make_card(&f);
    REQUIRE(bring_up(&dev), "bring-up on plane B failed");
    REQUIRE(intel_gma_frontbuffer_gtt() == 0, "plane B SURF flag bits not masked (0x%x)", intel_gma_frontbuffer_gtt());
    REQUIRE(intel_gma_present_rect(0, 0, 8, 8), "present on plane B failed");
    return true;
}

static bool sc_gt_asleep(void) {
    pci_device_t dev = make_card(&HD4400);
    card.drop_ring_writes = true;
    REQUIRE(!intel_gma_init(&dev, PANEL_W, PANEL_H, PANEL_W * 4), "driver trusted ring programming the GT dropped");
    REQUIRE(!intel_gma_is_active(), "driver active with dead ring");
    return true;
}

static bool sc_hang(void) {
    pci_device_t dev = make_card(&HD4400);
    REQUIRE(bring_up(&dev), "bring-up failed");
    card.hang = true;
    REQUIRE(!intel_gma_fill_rect(0, 0, 10, 10, 0xFFFFFFFFu), "fill reported success on a hung engine");
    REQUIRE(!intel_gma_is_active(), "acceleration still enabled after hang");
    REQUIRE(!intel_gma_present_rect(0, 0, 10, 10), "present accepted after hang");
    return true;
}

typedef struct { const char *name; bool (*fn)(void); } scenario_t;
static const scenario_t scenarios[] = {
    { "HD 4400 bring-up + XY_COLOR_BLT fill into backbuffer", sc_fill },
    { "full-screen present: 5464-byte backbuffer -> 5504-byte scanout, padding untouched", sc_present_full },
    { "partial present touches only the dirty rectangle", sc_present_partial },
    { "XY_SRC_COPY_BLT copy inside backbuffer", sc_copy },
    { "scanout on plane B with SURF flag bits", sc_plane_b },
    { "tiled firmware scanout -> software fallback", sc_tiled },
    { "no active display plane -> software fallback", sc_no_plane },
    { "firmware scanout overlapping driver GTT -> software fallback", sc_overlap },
    { "GT drops ring programming -> software fallback", sc_gt_asleep },
    { "hung BLT engine -> acceleration disabled", sc_hang },
    { "Gen11 PCI ID is not driven by legacy BLT", sc_gen11 },
    { "unknown Intel PCI ID -> software fallback", sc_unknown },
};

int main(int argc, char **argv) {
    verbose = argc > 1 && strcmp(argv[1], "-v") == 0;
    int failed = 0, n = (int)(sizeof(scenarios) / sizeof(scenarios[0]));
    for (int i = 0; i < n; i++) {
        fflush(stdout);
        pid_t pid = fork();
        if (pid == 0) {
            bool ok = scenarios[i].fn();
            if (ok && card.fault[0]) { printf("    reason: card fault: %s\n", card.fault); ok = false; }
            fflush(stdout);
            _exit(ok ? 0 : 1);
        }
        int st = 0;
        waitpid(pid, &st, 0);
        bool ok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
        printf("%s: %s\n", ok ? "PASS" : "FAIL", scenarios[i].name);
        if (!ok) failed++;
    }
    printf("Virtual HD 4400: %d/%d scenarios passed\n", n - failed, n);
    return failed ? 1 : 0;
}
