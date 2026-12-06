/*
 * Zarqaa OS 0.1 - VirtIO GPU 2D Hardware Acceleration Driver
 * Creator: Abdelhak Chabbi & AI
 *
 * Implements standard VirtIO GPU 2D DMA commands, Zero-Copy Page Flipping,
 * and Scanout Management according to VirtIO UAPI (BSD-3-Clause).
 */

#include "drivers/virtio_gpu.h"
#include "drivers/virtio.h"
#include "drivers/pit.h"
#include "kernel/pci.h"
#include "kernel/pmm.h"
#include "kernel/vmm.h"
#include "kernel/irq.h"
#include "gui/dirty_rect.h"
#include "zarqaa/string.h"

extern uint64_t hhdm_offset;

static bool gpu_ready = false;
static virtqueue_t controlq;
static virtqueue_t cursorq;
static bool cursorq_ready = false;
static volatile virtio_pci_common_cfg_t *common_cfg = NULL;

static uint32_t screen_width = 1280;
static uint32_t screen_height = 720;
static uint32_t buffer_bytes = 0;
static uint32_t g_host_display_w = 0;
static uint32_t g_host_display_h = 0;
static bool g_host_display_known = false;

/* ── Hardware cursor (cursorq) ─────────────────────────────────────────── */
#define RES_CURSOR 3
#define CURSOR_TEX_W 64
#define CURSOR_TEX_H 64
#define CURSOR_DMA_SLOTS 16
#define CURSOR_DMA_SLOT_BYTES 256
static bool cursor_ready = false;
static uint64_t cursor_phys = 0;
static uint32_t *cursor_virt = NULL;
static uint8_t *cursor_dma = NULL;
static uint32_t cursor_dma_phys = 0;
static uint32_t cursor_dma_slot = 0;
static int cursor_x = -1, cursor_y = -1;

/* Resource IDs for the display resource */
#define RES_FRONT 1
#define RES_BACK  2

/* ── Double buffering (A/B host resources over one guest backing) ──────────
 * Both resources attach the SAME guest framebuffer pages, so there is no CPU
 * copy. Each resource remembers the damage accumulated since it was last
 * presented; when it is shown again we transfer exactly that history. That
 * keeps a resource correct while the other one is being scanned out, and lets
 * the host read frame N while the CPU renders frame N+1. */
#define GPU_DAMAGE_AREAS 16
#define GPU_DAMAGE_MERGE_PAD 12
/* A/B host resources over one guest backing. Enabled for the depth-2 pipeline:
 * both resources snapshot the same guest pages, so the host can scan out A
 * while the CPU renders the next frame into the shared backing. QEMU's
 * SET_SCANOUT costs ~7ms, which is why the pipeline defers the scanout tail
 * instead of waiting for it in batch_end. */
/* A/B host resources over one guest backing. Enabled for the pipeline: the
 * host snapshot in the off-screen resource lets scanout/flush overlap the next
 * frame's CPU rendering. SET_SCANOUT costs ~7ms in QEMU, so the wait for that
 * tail is deliberately deferred instead of blocking batch_end. */
#define VIRTIO_GPU_ENABLE_AB 1
typedef struct { int x, y, w, h; } gpu_dmg_rect_t;
static gpu_dmg_rect_t g_dmg[2][GPU_DAMAGE_AREAS];
static int g_dmg_count[2];
static bool g_dmg_overflow[2];
static const uint32_t g_res_id[2] = { RES_FRONT, RES_BACK };
static int g_present_slot = 0;
static bool g_double_buffered = false;

static uint64_t phys_front = 0;
static uint32_t *virt_front = NULL;

static uint32_t current_scanout_res = RES_FRONT;
static bool gpu_has_virgl = false;   /* device offered + accepted VIRTIO_GPU_F_VIRGL */
static bool gpu_has_blob = false;    /* device offered + accepted VIRTIO_GPU_F_RESOURCE_BLOB */
static bool scanout_is_blob = false; /* scanout resource is a guest-memory blob (no transfers) */
static bool scanout_is_3d = false;   /* current scanout resource is a virgl 3D resource */
static bool g_defer_present = false;  /* suppress per-rect presents (GPU will present once) */
/* Command counters (every virtio command, sync or batched). */
static uint32_t g_stat_cmds = 0, g_stat_bytes = 0;
static uint32_t g_stat_errors = 0;
static uint32_t g_fence_ok = 0, g_fence_bad = 0;
static uint64_t g_fence_next = 1;
static bool g_fence_enabled = true;
static uint32_t g_stat_cmds_total = 0;   /* monotonic; never reset */
/* Depth-2 pipeline bookkeeping (defined before the batching helpers so sync
 * commands can drain pending tails). */
static uint32_t g_posted_used = 0;
static bool     g_pipeline_enabled = false;

/* ── Timeout / recovery state ──────────────────────────────────────────── */
static uint32_t g_timeout_count = 0;
static uint32_t g_recover_ok = 0, g_recover_fail = 0;
static bool g_in_recovery = false;
static int  g_debug_fault_mode = 0;      /* 0 none, 1 stall, 2 stall+reset */
static bool g_force_full_reset = false;
static struct { uint8_t bus, device, function; } g_pci_addr;
static bool g_pci_addr_valid = false;
static uint64_t g_driver_features_saved = 0;
static uint16_t g_ctrlq_size = 0, g_cursorq_size = 0;
static uint32_t g_ctrlq_notify_off = 0, g_cursorq_notify_off = 0;
static uint64_t g_notify_base = 0;
static uint32_t g_notify_offset_base = 0, g_notify_mult = 0;

static bool gpu_device_reset_and_restore(void);
static void gpu_repair_frame(void);
bool virtio_gpu_recover(const char *reason);
static void virtio_write_driver_features(uint64_t features);
static bool gpu_pipeline_drain_all(void);

/* Completion interrupt: ISR byte (read deasserts the level-triggered line) and
 * the PCI IRQ line we registered on. -1 means "IRQ path not available". */
static volatile uint8_t *gpu_isr = NULL;
static int gpu_irq_line = -1;
static volatile uint32_t gpu_irq_hits = 0;

void virtio_gpu_set_defer_present(bool defer) { g_defer_present = defer; }

bool virtio_gpu_is_active(void) {
    return gpu_ready;
}

bool virtio_gpu_has_virgl(void) {
    return gpu_ready && gpu_has_virgl;
}

/* Negotiated Virgl capset version (0 when the host advertises none). */
static uint32_t g_virgl_capset_version = 0;
uint32_t virtio_gpu_virgl_capset_version(void) { return g_virgl_capset_version; }

/* Caps blob can be a few hundred bytes; 2 KiB covers Virgl v2 comfortably. */
static uint8_t g_caps_buf[2048];

/* Virtio-gpu spec: query capset info by index until capset_id == 0, then fetch
 * the blob for the version the driver will use. Without this the guest never
 * learns the Virgl version and 3D setup is guesswork. */
static void virtio_gpu_query_capsets(void) {
    bool any = false;

    for (uint32_t idx = 0; idx < 8; ++idx) {
        virtio_gpu_get_capset_info_t req = {0};
        req.hdr.type = VIRTIO_GPU_CMD_GET_CAPSET_INFO;
        req.capset_index = idx;

        virtio_gpu_resp_capset_info_t resp;
        memset(&resp, 0, sizeof(resp));
        if (!virtio_gpu_submit_cmd(&req, sizeof(req), &resp, sizeof(resp))) break;
        if (resp.hdr.type != VIRTIO_GPU_RESP_OK_CAPSET_INFO || resp.capset_id == 0) break;

        any = true;
        kprintf("VirtIO GPU: capset[%u] id=%u max_version=%u max_size=%u\n",
                idx, resp.capset_id, resp.capset_max_version, resp.capset_max_size);

        if (resp.capset_max_version == 0) continue;
        uint32_t ver = resp.capset_max_version > 2 ? 2 : resp.capset_max_version;
        g_virgl_capset_version = ver;

        if (resp.capset_max_size > 0 && resp.capset_max_size <= sizeof(g_caps_buf)) {
            virtio_gpu_get_capset_t creq = {0};
            creq.hdr.type = VIRTIO_GPU_CMD_GET_CAPSET;
            creq.capset_id = resp.capset_id;
            creq.capset_version = ver;
            memset(g_caps_buf, 0, sizeof(g_caps_buf));
            if (virtio_gpu_submit_cmd(&creq, sizeof(creq), g_caps_buf, sizeof(g_caps_buf))) {
                virtio_gpu_resp_capset_t *cr = (virtio_gpu_resp_capset_t *)g_caps_buf;
                if (cr->hdr.type == VIRTIO_GPU_RESP_OK_CAPSET)
                    kprintf("VirtIO GPU: capset id=%u version=%u fetched (%u bytes max)\n",
                            resp.capset_id, ver, resp.capset_max_size);
            }
        }
    }

    if (!any)
        kprintf("VirtIO GPU: no capability sets advertised (2D-only device).\n");
}

/* Query the host display's preferred mode. The Limine framebuffer mode is
 * still the drawing surface; this reports what the device/console advertises
 * so a future modeset can choose it instead of assuming 1280x720. */
static void virtio_gpu_query_display_info(void) {
    virtio_gpu_ctrl_hdr_t req = {0};
    req.type = VIRTIO_GPU_CMD_GET_DISPLAY_INFO;

    virtio_gpu_resp_display_info_t resp;
    memset(&resp, 0, sizeof(resp));
    if (!virtio_gpu_submit_cmd(&req, sizeof(req), &resp, sizeof(resp))) {
        kprintf("VirtIO GPU: GET_DISPLAY_INFO failed\n");
        return;
    }
    if (resp.hdr.type != VIRTIO_GPU_RESP_OK_DISPLAY_INFO) {
        kprintf("VirtIO GPU: GET_DISPLAY_INFO rejected (resp=0x%x)\n", resp.hdr.type);
        return;
    }

    for (int i = 0; i < 16; i++) {
        if (!resp.pmodes[i].enabled) continue;
        uint32_t w = resp.pmodes[i].r.width;
        uint32_t h = resp.pmodes[i].r.height;
        kprintf("VirtIO GPU: display %d enabled at %ux%u (scanout rect %u,%u %ux%u)\n",
                i, w, h, resp.pmodes[i].r.x, resp.pmodes[i].r.y,
                resp.pmodes[i].r.width, resp.pmodes[i].r.height);
        if (!g_host_display_known && w > 0 && h > 0) {
            g_host_display_w = w;
            g_host_display_h = h;
            g_host_display_known = true;
        }
    }

    if (g_host_display_known) {
        kprintf("VirtIO GPU: host preferred mode %ux%u (requested %ux%u)\n",
                g_host_display_w, g_host_display_h, screen_width, screen_height);
    }
}

bool virtio_gpu_get_display_size(uint32_t *width, uint32_t *height) {
    if (!g_host_display_known) return false;
    if (width) *width = g_host_display_w;
    if (height) *height = g_host_display_h;
    return true;
}

uint64_t virtio_gpu_framebuffer_phys(void) {
    return phys_front;
}

uint32_t virtio_gpu_framebuffer_bytes(void) {
    return buffer_bytes;
}

/* Forward declarations for frame batching (defined below). */
static bool g_batch_active;
static bool gpu_batch_post(const void *req, uint32_t req_len);
static void virtio_gpu_flush_res(uint32_t res, int x, int y, int w, int h);
static void virtio_gpu_transfer_2d_to(uint32_t res, int x, int y, int w, int h);
static void gpu_dmg_reset(int slot);

bool virtio_gpu_submit_cmd(const void *req, uint32_t req_len, void *out_resp, uint32_t resp_len) {
    if (!gpu_ready) return false;
    if (g_batch_active && !g_in_recovery) {
        /* Ordered on the control queue; the response is not needed here. */
        if (out_resp && resp_len >= sizeof(virtio_gpu_ctrl_hdr_t)) memset(out_resp, 0, resp_len);
        return gpu_batch_post(req, req_len);
    }

    uint32_t cmd_type = ((const virtio_gpu_ctrl_hdr_t *)req)->type;
    g_stat_cmds++;
    g_stat_cmds_total++;
    g_stat_bytes += req_len;

    /* Sync commands share the controlq with deferred batches. Drain every
     * pending tail first, otherwise this response could be mistaken for an
     * earlier completion. */
    if (!g_batch_active && !g_in_recovery) {
        if (!gpu_pipeline_drain_all()) return false;
    }

    bool queue_ok = virtqueue_execute_sync(&controlq, req, req_len, out_resp, resp_len);

    if (!queue_ok && controlq.last_timeout && !g_in_recovery) {
        g_timeout_count++;
        kprintf("VirtIO GPU: controlq timeout (cmd=0x%x, timeouts=%u); recovering\n",
                cmd_type, g_timeout_count);
        if (virtio_gpu_recover("controlq timeout") && gpu_ready) {
            /* Retry only commands that are safe to repeat. Resource creation
             * is not: the first copy may already have executed. */
            bool retryable =
                cmd_type == VIRTIO_GPU_CMD_TRANSFER_TO_HOST_2D ||
                cmd_type == VIRTIO_GPU_CMD_RESOURCE_FLUSH ||
                cmd_type == VIRTIO_GPU_CMD_SET_SCANOUT ||
                cmd_type == VIRTIO_GPU_CMD_SET_SCANOUT_BLOB ||
                cmd_type == VIRTIO_GPU_CMD_GET_DISPLAY_INFO;
            if (retryable) {
                g_stat_cmds++;
                g_stat_cmds_total++;
                g_stat_bytes += req_len;
                queue_ok = virtqueue_execute_sync(&controlq, req, req_len,
                                                  out_resp, resp_len);
            }
        }
    }

    if (!queue_ok) {
        g_stat_errors++;
        if (g_stat_errors <= 8) {
            kprintf("VirtIO GPU: cmd transport failed (cmd=0x%x, errors=%u)\n",
                    cmd_type, g_stat_errors);
        }
        return false;
    }

    g_posted_used++;

    virtio_gpu_ctrl_hdr_t *hdr = (virtio_gpu_ctrl_hdr_t *)out_resp;
    bool ok = (hdr->type >= 0x1100 && hdr->type < 0x1200);
    if (!ok) {
        bool expected_no_capset =
            cmd_type == VIRTIO_GPU_CMD_GET_CAPSET_INFO ||
            cmd_type == VIRTIO_GPU_CMD_GET_CAPSET;
        if (!expected_no_capset) {
            g_stat_errors++;
            if (g_stat_errors <= 8) {
                kprintf("VirtIO GPU: cmd failed (type=0x%x, cmd=0x%x, errors=%u)\n",
                        hdr->type, cmd_type, g_stat_errors);
            }
        }
    }
    return ok;
}

/* ── Frame batching + depth-2 submission pipeline ─────────────────────────
 * Commands are posted into one of two 4 KiB staging sets. `batch_end` kicks the
 * ring and returns without waiting. The next frame only waits for the fence on
 * the last command that READS guest memory (the transfers); the flush/scanout
 * tail can keep running while the CPU rasterizes the next frame. Descriptors
 * and staging sets are reclaimed from the used ring as completions arrive. */
#define GPU_BATCH_MAX 16
#define GPU_PIPE_SETS 2

static uint8_t *g_batch_stage = NULL;   /* GPU_PIPE_SETS * GPU_BATCH_MAX slots */
static int      g_batch_n = 0;
static int      g_batch_set = 0;
static bool     g_batch_reads[GPU_BATCH_MAX];
static uint16_t g_batch_head[GPU_BATCH_MAX];
static uint16_t g_batch_tail[GPU_BATCH_MAX];

typedef struct {
    bool     active;
    int      set;
    int      count;
    int      fence_idx;      /* last guest-memory reader, -1 = none */
    uint16_t fence_used;     /* used-ring index after that command */
    uint16_t last_used;      /* used-ring index after the last command */
    uint64_t fence_id;       /* 0 when fences are disabled */
    bool     prefix_freed;
    bool     all_freed;
    uint16_t head[GPU_BATCH_MAX];
    uint16_t tail[GPU_BATCH_MAX];
} gpu_pipe_rec_t;

static gpu_pipe_rec_t g_pipe[GPU_PIPE_SETS];
static uint32_t g_pipe_submits = 0, g_pipe_waits = 0;
static uint32_t g_pipe_fast = 0, g_pipe_timeouts = 0;

static inline uint8_t *gpu_batch_slot(int set, int idx) {
    return g_batch_stage + ((size_t)set * GPU_BATCH_MAX + (size_t)idx) * 4096u;
}

static inline bool gpu_cmd_reads_guest(uint32_t type) {
    return type == VIRTIO_GPU_CMD_TRANSFER_TO_HOST_2D ||
           type == VIRTIO_GPU_CMD_TRANSFER_TO_HOST_3D;
}

static inline bool gpu_used_reached(uint16_t target) {
    return (int16_t)(*(volatile uint16_t *)&controlq.used->idx - target) >= 0;
}

static bool gpu_pipe_wait_used(uint16_t target, const char *why) {
    if (gpu_used_reached(target)) return true;
    uint64_t start_ms = pit_get_ms();
    uint32_t spins = 4096;
    while (!gpu_used_reached(target)) {
        if ((uint32_t)(pit_get_ms() - start_ms) > 1000) {
            kprintf("VirtIO GPU: pipeline timeout (%s; used=%u want=%u)\n",
                    why ? why : "wait",
                    *(volatile uint16_t *)&controlq.used->idx, target);
            g_pipe_timeouts++;
            g_timeout_count++;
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
    return true;
}

/* Free chains whose completions are already in the used ring. */
static void gpu_pipe_reap(void) {
    uint16_t used = *(volatile uint16_t *)&controlq.used->idx;
    for (int s = 0; s < GPU_PIPE_SETS; ++s) {
        gpu_pipe_rec_t *r = &g_pipe[s];
        if (!r->active || r->all_freed) continue;

        if (!r->prefix_freed && r->fence_idx >= 0 &&
            (int16_t)(used - r->fence_used) >= 0) {
            if (r->fence_id && g_fence_enabled) {
                uint8_t *slot = gpu_batch_slot(r->set, r->fence_idx);
                virtio_gpu_ctrl_hdr_t *resp =
                    (virtio_gpu_ctrl_hdr_t *)(slot + 2048);
                bool ok = (resp->flags & VIRTIO_GPU_FLAG_FENCE) &&
                          resp->fence_id == r->fence_id;
                if (ok) {
                    g_fence_ok++;
                } else {
                    g_fence_bad++;
                    if (g_fence_bad <= 4) {
                        kprintf("VirtIO GPU: pipeline fence mismatch "
                                "(want=%llu got=%llu flags=0x%x)\n",
                                (unsigned long long)r->fence_id,
                                (unsigned long long)resp->fence_id,
                                resp->flags);
                    }
                    if (g_fence_bad >= 4) g_fence_enabled = false;
                }
            }
            for (int i = 0; i <= r->fence_idx; ++i)
                virtqueue_free_chain(&controlq, r->head[i], r->tail[i]);
            r->prefix_freed = true;
        }

        if (!r->all_freed && (int16_t)(used - r->last_used) >= 0) {
            int first = r->prefix_freed ? r->fence_idx + 1 : 0;
            for (int i = first; i < r->count; ++i)
                virtqueue_free_chain(&controlq, r->head[i], r->tail[i]);
            r->prefix_freed = true;
            r->all_freed = true;
            r->active = false;
            r->fence_id = 0;
        }
    }
}

/* Wait until a record has fully completed (including flush/scanout tail). */
static bool gpu_pipe_wait_record_last(gpu_pipe_rec_t *r, const char *why) {
    if (!r || !r->active) return true;
    if (!gpu_pipe_wait_used(r->last_used, why)) return false;
    if ((int16_t)(r->last_used - controlq.last_used_idx) > 0)
        controlq.last_used_idx = r->last_used;
    gpu_pipe_reap();
    return true;
}

/* Pick an inactive staging set; when both are busy, retire the older one. */
static int gpu_pipe_pick_set(void) {
    for (int i = 0; i < GPU_PIPE_SETS; ++i)
        if (!g_pipe[i].active) return i;

    gpu_pipe_rec_t *old = &g_pipe[0];
    for (int i = 1; i < GPU_PIPE_SETS; ++i) {
        if ((int16_t)(g_pipe[i].last_used - old->last_used) < 0)
            old = &g_pipe[i];
    }
    if (!gpu_pipe_wait_record_last(old, "set reuse")) return -1;

    for (int i = 0; i < GPU_PIPE_SETS; ++i)
        if (!g_pipe[i].active) return i;
    return -1;
}

/* Wait for every command, including tails. Required before a synchronous
 * request (the response would otherwise be confused with pending completions). */
static bool gpu_pipeline_drain_all(void) {
    gpu_pipe_rec_t *newest = NULL;
    for (int i = 0; i < GPU_PIPE_SETS; ++i) {
        gpu_pipe_rec_t *r = &g_pipe[i];
        if (!r->active) continue;
        if (!newest || (int16_t)(r->last_used - newest->last_used) > 0)
            newest = r;
    }
    if (!newest) return true;

    if (!gpu_pipe_wait_used(newest->last_used, "drain")) return false;
    if ((int16_t)(newest->last_used - controlq.last_used_idx) > 0)
        controlq.last_used_idx = newest->last_used;
    gpu_pipe_reap();
    return true;
}

/* Called at the start of a frame, before anything writes the guest backing. */
bool virtio_gpu_pipeline_wait_data(void) {
    if (!g_pipeline_enabled || g_in_recovery) return true;

    gpu_pipe_rec_t *fence = NULL;
    for (int i = 0; i < GPU_PIPE_SETS; ++i) {
        gpu_pipe_rec_t *r = &g_pipe[i];
        if (!r->active || r->fence_idx < 0) continue;
        if (!fence || (int16_t)(r->fence_used - fence->fence_used) > 0)
            fence = r;
    }
    if (!fence) {
        gpu_pipe_reap();
        return true;
    }

    if (gpu_used_reached(fence->fence_used)) {
        g_pipe_fast++;
    } else {
        g_pipe_waits++;
        if (!gpu_pipe_wait_used(fence->fence_used, "frame data")) {
            virtio_gpu_recover("pipeline data timeout");
            return false;
        }
    }
    if ((int16_t)(fence->fence_used - controlq.last_used_idx) > 0)
        controlq.last_used_idx = fence->fence_used;
    gpu_pipe_reap();
    return true;
}

/* Device reset/recovery invalidates the ring; drop bookkeeping without freeing
 * descriptors (virtqueue_reset will rebuild the free list). */
static void gpu_pipeline_reset_state(void) {
    for (int i = 0; i < GPU_PIPE_SETS; ++i) {
        g_pipe[i].active = false;
        g_pipe[i].fence_id = 0;
    }
    g_posted_used = 0;
    g_batch_n = 0;
    g_batch_set = 0;
}

static void gpu_batch_flush_now(void) {
    if (g_batch_n == 0) return;

    int n = g_batch_n;
    int set = g_batch_set;
    bool pipeline = g_pipeline_enabled && g_debug_fault_mode == 0;
    int fence_idx = -1;

    if (pipeline) {
        for (int i = n - 1; i >= 0; --i) {
            if (g_batch_reads[i]) { fence_idx = i; break; }
        }
    } else {
        fence_idx = n - 1;
    }

    uint64_t fence_id = 0;
    if (fence_idx >= 0 && g_fence_enabled) {
        uint8_t *slot = gpu_batch_slot(set, fence_idx);
        virtio_gpu_ctrl_hdr_t *hdr = (virtio_gpu_ctrl_hdr_t *)slot;
        hdr->flags |= VIRTIO_GPU_FLAG_FENCE;
        hdr->fence_id = g_fence_next++;
        fence_id = hdr->fence_id;
    }

    if (g_debug_fault_mode) {
        bool full = (g_debug_fault_mode >= 2);
        g_debug_fault_mode = 0;
        if (full) g_force_full_reset = true;
        kprintf("VirtIO GPU: FAULT INJECTION: batch kick suppressed (%s)\n",
                full ? "full device reset path" : "re-kick recovery path");
    } else {
        virtqueue_kick(&controlq);
    }

    if (pipeline) {
        gpu_pipe_rec_t *r = &g_pipe[set];
        if (r->active && !gpu_pipe_wait_record_last(r, "flush reuse")) {
            g_batch_n = 0;
            return;
        }
        r->active = true;
        r->set = set;
        r->count = n;
        r->fence_idx = fence_idx;
        r->fence_id = fence_id;
        r->last_used = (uint16_t)g_posted_used;
        r->fence_used = (fence_idx >= 0)
            ? (uint16_t)(g_posted_used - (uint32_t)(n - fence_idx - 1))
            : r->last_used;
        r->prefix_freed = (fence_idx < 0);
        r->all_freed = false;
        for (int i = 0; i < n; ++i) {
            r->head[i] = g_batch_head[i];
            r->tail[i] = g_batch_tail[i];
        }
        g_pipe_submits++;
        g_batch_n = 0;
        return;
    }

    if (!virtqueue_wait_n(&controlq, (uint32_t)n)) {
        g_timeout_count++;
        kprintf("VirtIO GPU: controlq batch timeout (%d cmds, timeouts=%u)\n",
                n, g_timeout_count);

        bool recovered = false;
        if (!g_force_full_reset) {
            /* The common recoverable failure is a lost notification: the ring
             * is still valid, so kick it again and wait for the remainder. */
            uint16_t done = (uint16_t)(*(volatile uint16_t *)&controlq.used->idx -
                                       controlq.last_used_idx);
            uint32_t remaining = (uint32_t)n;
            if (done >= (uint16_t)remaining) remaining = 0;
            else remaining -= done;

            kprintf("VirtIO GPU: re-kicking ring (%u completion(s) still pending)\n",
                    remaining);
            virtqueue_kick(&controlq);
            recovered = (remaining == 0) ||
                        virtqueue_wait_n(&controlq, remaining);
            if (recovered) {
                g_recover_ok++;
                kprintf("VirtIO GPU: recovery OK (re-kick; resources kept)\n");
            }
        } else {
            g_force_full_reset = false;
            kprintf("VirtIO GPU: fault injection requested full device reset\n");
        }

        if (!recovered) {
            g_batch_n = 0;
            virtio_gpu_recover("batch timeout");
            return;
        }
    }

    if (fence_id && g_fence_enabled) {
        uint8_t *slot = gpu_batch_slot(set, fence_idx);
        virtio_gpu_ctrl_hdr_t *resp =
            (virtio_gpu_ctrl_hdr_t *)(slot + 2048);
        bool ok = (resp->flags & VIRTIO_GPU_FLAG_FENCE) &&
                  resp->fence_id == fence_id;
        if (ok) {
            g_fence_ok++;
        } else {
            g_fence_bad++;
            if (g_fence_bad <= 4) {
                kprintf("VirtIO GPU: fence mismatch (want=%llu got=%llu flags=0x%x)\n",
                        (unsigned long long)fence_id,
                        (unsigned long long)resp->fence_id, resp->flags);
            }
            if (g_fence_bad >= 4) g_fence_enabled = false;
        }
    }

    for (int i = 0; i < n; i++)
        virtqueue_free_chain(&controlq, g_batch_head[i], g_batch_tail[i]);
    g_batch_n = 0;
}

static bool gpu_batch_post(const void *req, uint32_t req_len) {
    if (!g_batch_stage) return false;
    if (req_len > 2048) return false;
    uint32_t cmd_type = ((const virtio_gpu_ctrl_hdr_t *)req)->type;
    g_stat_cmds++;
    g_stat_cmds_total++;
    g_stat_bytes += req_len;

    if (g_batch_n >= GPU_BATCH_MAX) {
        gpu_batch_flush_now();
        if (g_pipeline_enabled) {
            int s = gpu_pipe_pick_set();
            if (s < 0) return false;
            g_batch_set = s;
        }
    }

    uint8_t *slot = gpu_batch_slot(g_batch_set, g_batch_n);
    memcpy(slot, req, req_len);
    memset(slot + 2048, 0, 32);
    if (!virtqueue_post2(&controlq, slot, req_len, slot + 2048, 32,
                         &g_batch_head[g_batch_n], &g_batch_tail[g_batch_n])) {
        return false;
    }
    g_batch_reads[g_batch_n] = gpu_cmd_reads_guest(cmd_type);
    g_posted_used++;
    g_batch_n++;
    return true;
}

void virtio_gpu_batch_begin(void) {
    g_batch_active = (g_batch_stage != NULL);
    g_batch_n = 0;
    if (!g_batch_active) return;

    /* A deferred batch cannot coexist with the synchronous/injected path:
     * its tail completions would be counted before the new batch's. */
    if (!g_pipeline_enabled || g_debug_fault_mode) {
        if (!gpu_pipeline_drain_all()) {
            g_batch_active = false;
            return;
        }
    }

    if (g_pipeline_enabled) {
        int s = gpu_pipe_pick_set();
        if (s < 0) {
            g_batch_active = false;
            return;
        }
        g_batch_set = s;
    }
}

void virtio_gpu_batch_end(void) {
    if (!g_batch_active) return;
    g_batch_active = false;
    gpu_batch_flush_now();
}

/* Send a command, batching it when a frame batch is open (response discarded). */
static bool gpu_send(const void *req, uint32_t req_len, virtio_gpu_ctrl_hdr_t *out_resp) {
    if (g_batch_active) {
        if (out_resp) *out_resp = (virtio_gpu_ctrl_hdr_t){0};
        return gpu_batch_post(req, req_len);
    }
    virtio_gpu_ctrl_hdr_t resp = {0};
    bool ok = virtio_gpu_submit_cmd(req, req_len, &resp, sizeof(resp));
    if (out_resp) *out_resp = resp;
    return ok;
}

static bool virtio_gpu_cmd_submit(const void *req, uint32_t req_len, virtio_gpu_ctrl_hdr_t *out_resp) {
    return gpu_send(req, req_len, out_resp);
}

bool virtio_gpu_ctx_create(uint32_t ctx_id, const char *name) {
    typedef struct {
        virtio_gpu_ctrl_hdr_t hdr;
        uint32_t nlen;
        uint32_t padding;
        char debug_name[64];
    } __attribute__((packed)) ctx_create_cmd_t;

    ctx_create_cmd_t cmd = {0};
    cmd.hdr.type = VIRTIO_GPU_CMD_CTX_CREATE;
    cmd.hdr.ctx_id = ctx_id;
    if (name) {
        cmd.nlen = strlen(name);
        if (cmd.nlen > 63) cmd.nlen = 63;
        memcpy(cmd.debug_name, name, cmd.nlen);
    }
    virtio_gpu_ctrl_hdr_t resp = {0};
    return virtio_gpu_submit_cmd(&cmd, sizeof(cmd), &resp, sizeof(resp));
}

bool virtio_gpu_ctx_attach_resource(uint32_t ctx_id, uint32_t res_id) {
    typedef struct {
        virtio_gpu_ctrl_hdr_t hdr;
        uint32_t resource_id;
        uint32_t padding;
    } __attribute__((packed)) attach_res_cmd_t;

    attach_res_cmd_t a = {0};
    a.hdr.type = VIRTIO_GPU_CMD_CTX_ATTACH_RESOURCE;
    a.hdr.ctx_id = ctx_id;
    a.resource_id = res_id;

    virtio_gpu_ctrl_hdr_t resp = {0};
    return virtio_gpu_submit_cmd(&a, sizeof(a), &resp, sizeof(resp));
}

bool virtio_gpu_ctx_detach_resource(uint32_t ctx_id, uint32_t res_id) {
    typedef struct {
        virtio_gpu_ctrl_hdr_t hdr;
        uint32_t resource_id;
        uint32_t padding;
    } __attribute__((packed)) detach_res_cmd_t;

    detach_res_cmd_t d = {0};
    d.hdr.type = VIRTIO_GPU_CMD_CTX_DETACH_RESOURCE;
    d.hdr.ctx_id = ctx_id;
    d.resource_id = res_id;

    virtio_gpu_ctrl_hdr_t resp = {0};
    return virtio_gpu_submit_cmd(&d, sizeof(d), &resp, sizeof(resp));
}

bool virtio_gpu_resource_unref(uint32_t res_id) {
    typedef struct {
        virtio_gpu_ctrl_hdr_t hdr;
        uint32_t resource_id;
        uint32_t padding;
    } __attribute__((packed)) unref_res_cmd_t;

    unref_res_cmd_t u = {0};
    u.hdr.type = VIRTIO_GPU_CMD_RESOURCE_UNREF;
    u.resource_id = res_id;

    virtio_gpu_ctrl_hdr_t resp = {0};
    return virtio_gpu_submit_cmd(&u, sizeof(u), &resp, sizeof(resp));
}

bool virtio_gpu_create_3d_resource(uint32_t res_id, uint32_t target, uint32_t format, uint32_t bind, uint32_t width, uint32_t height) {
    typedef struct {
        virtio_gpu_ctrl_hdr_t hdr;
        uint32_t resource_id;
        uint32_t target;
        uint32_t format;
        uint32_t bind;
        uint32_t width;
        uint32_t height;
        uint32_t depth;
        uint32_t array_size;
        uint32_t last_level;
        uint32_t nr_samples;
        uint32_t flags;
        uint32_t padding;
    } __attribute__((packed)) res_create_3d_t;

    res_create_3d_t cmd = {0};
    cmd.hdr.type = VIRTIO_GPU_CMD_RESOURCE_CREATE_3D;
    cmd.resource_id = res_id;
    cmd.target = target;
    cmd.format = format;
    cmd.bind = bind;
    cmd.width = width;
    cmd.height = height;
    cmd.depth = 1;
    cmd.array_size = 1;
    cmd.last_level = 0;
    cmd.nr_samples = 0;

    virtio_gpu_ctrl_hdr_t resp = {0};
    return virtio_gpu_submit_cmd(&cmd, sizeof(cmd), &resp, sizeof(resp));
}

bool virtio_gpu_submit_3d_stream(uint32_t ctx_id, const uint32_t *dwords, uint32_t count) {
    if (!dwords || count == 0 || count > 4096) return false;

    /* Static scratch: avoids a 16KB stack frame and one alloc per frame. */
    static uint8_t scratch[sizeof(virtio_gpu_ctrl_hdr_t) + 8 + 4096 * 4];
    uint8_t *buf = scratch;
    memset(buf, 0, sizeof(virtio_gpu_ctrl_hdr_t) + 8);
    virtio_gpu_ctrl_hdr_t *hdr = (virtio_gpu_ctrl_hdr_t *)buf;
    hdr->type = VIRTIO_GPU_CMD_SUBMIT_3D;
    hdr->ctx_id = ctx_id;
    *(uint32_t *)(buf + sizeof(virtio_gpu_ctrl_hdr_t)) = count * 4;
    memcpy(buf + sizeof(virtio_gpu_ctrl_hdr_t) + 8, dwords, count * 4);

    uint32_t cmd_len = sizeof(virtio_gpu_ctrl_hdr_t) + 8 + count * 4;
    virtio_gpu_ctrl_hdr_t resp = {0};
    return gpu_send(buf, cmd_len, &resp);
}

static bool virtio_gpu_create_2d_resource(uint32_t res_id, uint32_t width, uint32_t height, uint64_t phys_addr, uint32_t bytes) {
    // 1. Create 2D Resource on Host
    virtio_gpu_resource_create_2d_t create_req = {0};
    create_req.hdr.type = VIRTIO_GPU_CMD_RESOURCE_CREATE_2D;
    create_req.resource_id = res_id;
    create_req.format = VIRTIO_GPU_FORMAT_B8G8R8A8_UNORM;
    create_req.width = width;
    create_req.height = height;

    if (!virtio_gpu_cmd_submit(&create_req, sizeof(create_req), NULL)) {
        kprintf("VirtIO GPU: Failed to create 2D resource %u\n", res_id);
        return false;
    }

    // 2. Attach Physical Backing Pages
    return virtio_gpu_attach_backing(res_id, phys_addr, bytes);
}

bool virtio_gpu_attach_backing(uint32_t res_id, uint64_t phys, uint32_t bytes) {
    virtio_gpu_resource_attach_single_t att_req = {0};
    att_req.attach.hdr.type = VIRTIO_GPU_CMD_RESOURCE_ATTACH_BACKING;
    att_req.attach.resource_id = res_id;
    att_req.attach.nr_entries = 1;
    att_req.entry.addr = phys;
    att_req.entry.length = bytes;
    att_req.entry.padding = 0;

    if (!virtio_gpu_cmd_submit(&att_req, sizeof(att_req), NULL)) {
        kprintf("VirtIO GPU: Failed to attach backing for resource %u\n", res_id);
        return false;
    }
    return true;
}

/* ── Hardware cursor ──────────────────────────────────────────────────────
 * The cursor queue has no responses. Requests are copied into a small ring of
 * DMA slots, descriptors are reclaimed from the used ring, and failures simply
 * leave the software cursor active. */
static const uint8_t hw_cursor_bitmap[19][12] = {
    {1,1,0,0,0,0,0,0,0,0,0,0},
    {1,2,1,0,0,0,0,0,0,0,0,0},
    {1,2,2,1,0,0,0,0,0,0,0,0},
    {1,2,2,2,1,0,0,0,0,0,0,0},
    {1,2,2,2,2,1,0,0,0,0,0,0},
    {1,2,2,2,2,2,1,0,0,0,0,0},
    {1,2,2,2,2,2,2,1,0,0,0,0},
    {1,2,2,2,2,2,2,2,1,0,0,0},
    {1,2,2,2,2,2,2,2,2,1,0,0},
    {1,2,2,2,2,2,2,2,2,2,1,0},
    {1,2,2,2,2,2,2,2,2,2,2,1},
    {1,2,2,2,2,2,2,1,1,1,1,1},
    {1,2,2,2,1,2,2,1,0,0,0,0},
    {1,2,2,1,0,1,2,2,1,0,0,0},
    {1,2,1,0,0,1,2,2,1,0,0,0},
    {1,1,0,0,0,0,1,2,2,1,0,0},
    {0,0,0,0,0,0,1,2,2,1,0,0},
    {0,0,0,0,0,0,0,1,1,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0}
};

static bool cursorq_send(const void *req, uint32_t len) {
    if (!cursorq_ready || !req || len == 0 || len > CURSOR_DMA_SLOT_BYTES) {
        return false;
    }

    virtqueue_reclaim(&cursorq);
    if (cursorq.free_idx == 0xFFFF) {
        return false; /* ring full; drop this move instead of blocking */
    }

    uint8_t *slot = cursor_dma +
                    (cursor_dma_slot % CURSOR_DMA_SLOTS) * CURSOR_DMA_SLOT_BYTES;
    cursor_dma_slot++;
    memcpy(slot, req, len);
    virtqueue_push(&cursorq, slot, len, false);
    virtqueue_kick(&cursorq);
    return true;
}

static bool cursor_send_update(void) {
    virtio_gpu_update_cursor_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.hdr.type = VIRTIO_GPU_CMD_UPDATE_CURSOR;
    cmd.pos.scanout_id = 0;
    cmd.pos.x = cursor_x < 0 ? 0 : (uint32_t)cursor_x;
    cmd.pos.y = cursor_y < 0 ? 0 : (uint32_t)cursor_y;
    cmd.resource_id = RES_CURSOR;
    cmd.hot_x = 0;
    cmd.hot_y = 0;
    return cursorq_send(&cmd, sizeof(cmd));
}

/* Hardware cursor is implemented (cursorq) but disabled by default: QEMU SDL
 * did not present the virtio-gpu cursor plane reliably in testing, and a missing
 * pointer is worse than the tiny software-cursor damage. Enable after visual
 * verification on real hardware. */
#define VIRTIO_GPU_HW_CURSOR 0

bool virtio_gpu_cursor_init(void) {
#if !VIRTIO_GPU_HW_CURSOR
    static bool policy_logged = false;
    if (!policy_logged) {
        kprintf("VirtIO GPU: hardware cursor disabled by policy; software cursor active\n");
        policy_logged = true;
    }
    return false;
#else
    if (!gpu_ready || !cursorq_ready) return false;
    if (cursor_ready) return true;

    uint32_t bytes = CURSOR_TEX_W * CURSOR_TEX_H * 4;
    uint32_t pages = (bytes + PAGE_SIZE - 1) / PAGE_SIZE;
    if (!cursor_phys || !cursor_virt) {
        cursor_phys = pmm_alloc_blocks(pages);
        if (!cursor_phys) {
            kprintf("VirtIO GPU: cursor texture allocation failed\n");
            return false;
        }
        cursor_virt = (uint32_t *)(cursor_phys + hhdm_offset);
        memset(cursor_virt, 0, bytes);

        for (int y = 0; y < 19; y++) {
            for (int x = 0; x < 12; x++) {
                uint8_t p = hw_cursor_bitmap[y][x];
                if (p == 1) cursor_virt[y * CURSOR_TEX_W + x] = 0xFF000000;
                else if (p == 2) cursor_virt[y * CURSOR_TEX_W + x] = 0xFFFFFFFF;
            }
        }
    }

    if (!cursor_dma_phys || !cursor_dma) {
        cursor_dma_phys = pmm_alloc_blocks(1);
        if (!cursor_dma_phys) {
            pmm_free_blocks(cursor_phys, pages);
            cursor_phys = 0;
            cursor_virt = NULL;
            return false;
        }
        cursor_dma = (uint8_t *)(cursor_dma_phys + hhdm_offset);
        memset(cursor_dma, 0, PAGE_SIZE);
    }

    if (!virtio_gpu_create_2d_resource(RES_CURSOR, CURSOR_TEX_W, CURSOR_TEX_H,
                                       cursor_phys, bytes)) {
        kprintf("VirtIO GPU: cursor texture creation failed\n");
        pmm_free_blocks(cursor_dma_phys, 1);
        cursor_dma = NULL;
        pmm_free_blocks(cursor_phys, pages);
        cursor_phys = 0;
        cursor_virt = NULL;
        return false;
    }

    cursor_x = 0;
    cursor_y = 0;
    cursor_ready = true;

    /* 2D cursor resources are host images; upload the pixels once. */
    virtio_gpu_transfer_to_host_2d_t xfer = {0};
    xfer.hdr.type = VIRTIO_GPU_CMD_TRANSFER_TO_HOST_2D;
    xfer.resource_id = RES_CURSOR;
    xfer.offset = 0;
    xfer.r.x = 0;
    xfer.r.y = 0;
    xfer.r.width = CURSOR_TEX_W;
    xfer.r.height = CURSOR_TEX_H;
    virtio_gpu_cmd_submit(&xfer, sizeof(xfer), NULL);

    if (!cursor_send_update()) {
        kprintf("VirtIO GPU: cursor UPDATE failed; software cursor remains active\n");
        cursor_ready = false;
        virtio_gpu_resource_unref(RES_CURSOR);
        return false;
    }

    kprintf("VirtIO GPU: hardware cursor active (cursorq)\n");
    return true;
#endif
}

bool virtio_gpu_cursor_active(void) {
    return gpu_ready && cursor_ready;
}

void virtio_gpu_cursor_move(int x, int y) {
    if (!cursor_ready) return;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x == cursor_x && y == cursor_y) return;

    virtio_gpu_update_cursor_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.hdr.type = VIRTIO_GPU_CMD_MOVE_CURSOR;
    cmd.pos.scanout_id = 0;
    cmd.pos.x = (uint32_t)x;
    cmd.pos.y = (uint32_t)y;
    cmd.resource_id = 0;
    if (cursorq_send(&cmd, sizeof(cmd))) {
        cursor_x = x;
        cursor_y = y;
    } else {
        /* If the cursor ring is full or the device stops consuming, fall back
         * to the guest software cursor rather than showing no cursor at all. */
        cursor_ready = false;
        kprintf("VirtIO GPU: cursorq stalled; software cursor restored\n");
    }
}

/* Guest-memory blob: the host scans out the same physical pages the CPU draws
 * into, so presenting only needs a RESOURCE_FLUSH (no data transfer). */
static bool virtio_gpu_create_blob(uint32_t res_id, uint64_t phys, uint32_t bytes) {
    virtio_gpu_resource_create_blob_single_t cmd = {0};
    cmd.cmd.hdr.type = VIRTIO_GPU_CMD_RESOURCE_CREATE_BLOB;
    cmd.cmd.resource_id = res_id;
    cmd.cmd.blob_mem = VIRTIO_GPU_BLOB_MEM_GUEST;
    cmd.cmd.blob_flags = 0;
    cmd.cmd.nr_entries = 1;
    cmd.cmd.size = bytes;
    cmd.entry.addr = phys;
    cmd.entry.length = bytes;

    virtio_gpu_ctrl_hdr_t resp = {0};
    if (!virtio_gpu_submit_cmd(&cmd, sizeof(cmd), &resp, sizeof(resp))) {
        kprintf("VirtIO GPU: blob create failed (res=%u)\n", res_id);
        return false;
    }
    return true;
}

static bool virtio_gpu_set_scanout_blob(uint32_t res_id, uint32_t width, uint32_t height) {
    virtio_gpu_set_scanout_blob_t scan = {0};
    scan.hdr.type = VIRTIO_GPU_CMD_SET_SCANOUT_BLOB;
    scan.r.x = 0;
    scan.r.y = 0;
    scan.r.width = width;
    scan.r.height = height;
    scan.scanout_id = 0;
    scan.resource_id = res_id;
    scan.width = width;
    scan.height = height;
    scan.format = VIRTIO_GPU_FORMAT_B8G8R8A8_UNORM;
    scan.strides[0] = width * 4;
    scan.offsets[0] = 0;

    virtio_gpu_ctrl_hdr_t resp = {0};
    if (!virtio_gpu_submit_cmd(&scan, sizeof(scan), &resp, sizeof(resp))) {
        kprintf("VirtIO GPU: SET_SCANOUT_BLOB failed (res=%u)\n", res_id);
        return false;
    }
    return true;
}

uint32_t *virtio_gpu_acquire_framebuffer(uint32_t width, uint32_t height) {
    if (!gpu_ready) return NULL;
    if (virt_front) return virt_front; /* already configured */
    if (width == 0 || height == 0 || width > 8192 || height > 8192) return NULL;

    uint32_t hw = 0, hh = 0;
    if (virtio_gpu_get_display_size(&hw, &hh) &&
        (hw != width || hh != height)) {
        kprintf("VirtIO GPU: requested %ux%u differs from host mode %ux%u; "
                "using requested Limine surface.\n",
                width, height, hw, hh);
    }
    screen_width = width;
    screen_height = height;
    buffer_bytes = width * height * 4;
    uint32_t pages = (buffer_bytes + PAGE_SIZE - 1) / PAGE_SIZE;

    /* Persistent display resource living in physical RAM and mapped through
     * the HHDM. The framebuffer draws straight into this memory; presenting
     * only transfers the dirty rectangles to the host over the control queue. */
    phys_front = pmm_alloc_blocks(pages);
    if (!phys_front) {
        kprintf("VirtIO GPU: out of physical memory for scanout (%u pages)\n", pages);
        return NULL;
    }

    virt_front = (uint32_t *)(phys_front + hhdm_offset);
    memset(virt_front, 0, buffer_bytes);

    bool using_blob = false;
    if (gpu_has_blob) {
        if (virtio_gpu_create_blob(RES_FRONT, phys_front, buffer_bytes) &&
            virtio_gpu_set_scanout_blob(RES_FRONT, width, height)) {
            using_blob = true;
            scanout_is_blob = true;
            scanout_is_3d = false;
            current_scanout_res = RES_FRONT;
            kprintf("VirtIO GPU: BLOB scanout active (zero-copy from guest RAM)\n");
        } else {
            virtio_gpu_resource_unref(RES_FRONT);
            scanout_is_blob = false;
        }
    }

    if (!using_blob && !virtio_gpu_create_2d_resource(RES_FRONT, width, height, phys_front, buffer_bytes)) {
        pmm_free_blocks(phys_front, pages);
        phys_front = 0;
        virt_front = NULL;
        return NULL;
    }

#if VIRTIO_GPU_ENABLE_AB
    /* Second host resource over the same guest pages: zero-copy double
     * buffering. If the host refuses it we simply stay single-buffered. */
    if (!using_blob && virtio_gpu_create_2d_resource(RES_BACK, width, height, phys_front, buffer_bytes)) {
        g_double_buffered = true;
        gpu_dmg_reset(0);
        gpu_dmg_reset(1);
        g_present_slot = 0;
    } else if (!using_blob) {
        kprintf("VirtIO GPU: second scanout resource unavailable; single buffer.\n");
    }
#endif

    if (!using_blob) {
        virtio_gpu_set_scanout_t scan_req = {0};
        scan_req.hdr.type = VIRTIO_GPU_CMD_SET_SCANOUT;
        scan_req.scanout_id = 0;
        scan_req.resource_id = RES_FRONT;
        scan_req.r.x = 0;
        scan_req.r.y = 0;
        scan_req.r.width = width;
        scan_req.r.height = height;

        if (!virtio_gpu_cmd_submit(&scan_req, sizeof(scan_req), NULL)) {
            kprintf("VirtIO GPU: Failed to set initial scanout!\n");
            virtio_gpu_resource_unref(RES_FRONT);
            pmm_free_blocks(phys_front, pages);
            phys_front = 0;
            virt_front = NULL;
            return NULL;
        }

        current_scanout_res = RES_FRONT;
        scanout_is_3d = false;
        scanout_is_blob = false;
    }

    /* Depth-2 submission is only safe with the A/B host snapshots and no
     * VirGL command stream (3D reads guest command buffers too). */
    g_pipeline_enabled = g_double_buffered && !using_blob && !gpu_has_virgl;

    /* Clear the host-visible surface once so stale bootloader pixels vanish. */
    virtio_gpu_flush_rect(0, 0, (int)width, (int)height);

    extern void gpu_note_display_size(int w, int h);
    gpu_note_display_size((int)width, (int)height);

    /* Hardware cursor is optional; failure leaves the software cursor path. */
    virtio_gpu_cursor_init();

    kprintf("VirtIO GPU: 2D scanout %ux%u active (%u KiB DMA buffer)\n",
            width, height, buffer_bytes / 1024);
    if (g_double_buffered)
        kprintf("VirtIO GPU: A/B resources share one backing; per-resource damage history active.\n");
    return virt_front;
}

bool virtio_gpu_set_scanout_res(uint32_t res_id, uint32_t width, uint32_t height) {
    virtio_gpu_set_scanout_t scan_req = {0};
    scan_req.hdr.type = VIRTIO_GPU_CMD_SET_SCANOUT;
    scan_req.scanout_id = 0;
    scan_req.resource_id = res_id;
    scan_req.r.x = 0;
    scan_req.r.y = 0;
    scan_req.r.width = width;
    scan_req.r.height = height;

    if (!virtio_gpu_cmd_submit(&scan_req, sizeof(scan_req), NULL)) {
        kprintf("VirtIO GPU: Failed to set scanout (res=%u)!\n", res_id);
        return false;
    }
    current_scanout_res = res_id;
    return true;
}

bool virtio_gpu_switch_scanout_3d(uint32_t res_id, uint32_t width, uint32_t height) {
    if (!gpu_ready) return false;
    if (!virtio_gpu_set_scanout_res(res_id, width, height)) return false;
    scanout_is_3d = true;
    return true;
}

/* ── Queue / device recovery ────────────────────────────────────────────── */

static bool gpu_program_queue(uint16_t qidx, virtqueue_t *vq) {
    if (!common_cfg || !vq) return false;
    common_cfg->queue_select = qidx;
    __sync_synchronize();
    common_cfg->queue_msix_vector = VIRTIO_MSI_NO_VECTOR;
    common_cfg->queue_size = vq->size;

    uint64_t desc_phys  = (uint64_t)vq->desc  - hhdm_offset;
    uint64_t avail_phys = (uint64_t)vq->avail - hhdm_offset;
    uint64_t used_phys  = (uint64_t)vq->used  - hhdm_offset;

    common_cfg->queue_desc_lo  = (uint32_t)desc_phys;
    common_cfg->queue_desc_hi  = (uint32_t)(desc_phys >> 32);
    common_cfg->queue_avail_lo = (uint32_t)avail_phys;
    common_cfg->queue_avail_hi = (uint32_t)(avail_phys >> 32);
    common_cfg->queue_used_lo  = (uint32_t)used_phys;
    common_cfg->queue_used_hi  = (uint32_t)(used_phys >> 32);
    __sync_synchronize();
    common_cfg->queue_enable = 1;
    __sync_synchronize();
    return common_cfg->queue_enable == 1;
}

static bool gpu_reinit_queue(uint16_t qidx, virtqueue_t *vq) {
    if (!common_cfg || !vq) return false;
    /* Only called while the device is reset (before DRIVER_OK), where the
     * queue-enable state may legally be rewritten. */
    virtqueue_reset(vq);
    return gpu_program_queue(qidx, vq);
}

/* One direct, response-bearing command: if the queue still answers, the device
 * was not stuck and the full reset (which destroys every resource) is avoided. */
static bool gpu_probe_queue(void) {
    virtio_gpu_ctrl_hdr_t req = {0};
    req.type = VIRTIO_GPU_CMD_GET_DISPLAY_INFO;
    virtio_gpu_resp_display_info_t resp;
    memset(&resp, 0, sizeof(resp));
    if (!virtqueue_execute_sync(&controlq, &req, sizeof(req), &resp, sizeof(resp))) {
        return false;
    }
    return resp.hdr.type == VIRTIO_GPU_RESP_OK_DISPLAY_INFO;
}

/* Repair what the guest is responsible for after a transport hiccup: upload the
 * whole backing once so no rectangle is left stale on the host. */
static void gpu_repair_frame(void) {
    if (!phys_front || buffer_bytes == 0) return;
    bool saved_batch = g_batch_active;
    g_batch_active = false;

    if (scanout_is_blob) {
        virtio_gpu_flush_res(current_scanout_res, 0, 0,
                             (int)screen_width, (int)screen_height);
    } else if (!scanout_is_3d) {
        virtio_gpu_transfer_2d_to(current_scanout_res, 0, 0,
                                  (int)screen_width, (int)screen_height);
        virtio_gpu_flush_res(current_scanout_res, 0, 0,
                             (int)screen_width, (int)screen_height);
    }

    gpu_dmg_reset(0);
    gpu_dmg_reset(1);
    g_dmg_overflow[0] = true;
    g_dmg_overflow[1] = true;
    g_batch_active = saved_batch;
}

/* After a device reset every host resource is gone. Recreate the scanout (and
 * cursor) over the same guest pages, then repair the frame. */
static bool gpu_recreate_resources_after_reset(void) {
    scanout_is_3d = false;
    current_scanout_res = RES_FRONT;

    bool using_blob = false;
    if (phys_front && buffer_bytes && gpu_has_blob) {
        if (virtio_gpu_create_blob(RES_FRONT, phys_front, buffer_bytes) &&
            virtio_gpu_set_scanout_blob(RES_FRONT, screen_width, screen_height)) {
            using_blob = true;
            kprintf("VirtIO GPU: blob scanout restored after reset\n");
        } else {
            virtio_gpu_resource_unref(RES_FRONT);
            scanout_is_blob = false;
        }
    }

    if (!using_blob && phys_front && buffer_bytes) {
        if (!virtio_gpu_create_2d_resource(RES_FRONT, screen_width, screen_height,
                                           phys_front, buffer_bytes)) {
            kprintf("VirtIO GPU: failed to recreate front resource after reset\n");
            return false;
        }
#if VIRTIO_GPU_ENABLE_AB
        if (g_double_buffered &&
            !virtio_gpu_create_2d_resource(RES_BACK, screen_width, screen_height,
                                           phys_front, buffer_bytes)) {
            g_double_buffered = false;
        }
#endif
        if (!virtio_gpu_set_scanout_res(RES_FRONT, screen_width, screen_height)) {
            kprintf("VirtIO GPU: failed to restore scanout after reset\n");
            return false;
        }
        gpu_dmg_reset(0);
        gpu_dmg_reset(1);
        g_present_slot = 0;
    }

    scanout_is_blob = using_blob;
    g_pipeline_enabled = g_double_buffered && !using_blob;

    if (phys_front && buffer_bytes) {
        cursor_ready = false;
        if (virtio_gpu_cursor_init())
            kprintf("VirtIO GPU: hardware cursor restored after reset\n");
        gpu_repair_frame();
    }
    return true;
}

static bool gpu_device_reset_and_restore(void) {
    if (!common_cfg) return false;

    uint64_t t0 = pit_get_ms();

    extern bool virgl_compositor_is_available(void);
    extern void virgl_compositor_deactivate(void);
    if (virgl_compositor_is_available()) {
        virgl_compositor_deactivate();
        gpu_has_virgl = false;
        kprintf("VirtIO GPU: VirGL deactivated after device reset; 2D path continues\n");
    }
    scanout_is_3d = false;

    common_cfg->device_status = 0;
    __sync_synchronize();
    uint64_t start = pit_get_ms();
    while (common_cfg->device_status != 0) {
        if ((uint32_t)(pit_get_ms() - start) > 500) {
            kprintf("VirtIO GPU: device reset timed out (status=0x%x)\n",
                    common_cfg->device_status);
            return false;
        }
        __asm__ volatile("pause");
    }

    common_cfg->device_status = VIRTIO_STATUS_ACKNOWLEDGE;
    __sync_synchronize();
    common_cfg->device_status |= VIRTIO_STATUS_DRIVER;
    __sync_synchronize();

    virtio_write_driver_features(g_driver_features_saved);
    common_cfg->device_status |= VIRTIO_STATUS_FEATURES_OK;
    __sync_synchronize();
    if (!(common_cfg->device_status & VIRTIO_STATUS_FEATURES_OK)) {
        uint64_t minimal = 1ULL << VIRTIO_F_VERSION_1;
        if (gpu_has_blob) minimal |= 1ULL << VIRTIO_GPU_F_RESOURCE_BLOB;
        virtio_write_driver_features(minimal);
        common_cfg->device_status |= VIRTIO_STATUS_FEATURES_OK;
        __sync_synchronize();
        if (!(common_cfg->device_status & VIRTIO_STATUS_FEATURES_OK)) {
            kprintf("VirtIO GPU: features rejected after reset\n");
            common_cfg->device_status |= VIRTIO_STATUS_FAILED;
            return false;
        }
        g_driver_features_saved = minimal;
        gpu_has_virgl = false;
    }

    /* The notify addresses are derived from the capability, not from queue
     * state, so recompute them for the saved offsets. */
    controlq.notify_addr = (void *)(g_notify_base + g_notify_offset_base +
        (uint64_t)g_ctrlq_notify_off * g_notify_mult);
    if (cursorq_ready) {
        cursorq.notify_addr = (void *)(g_notify_base + g_notify_offset_base +
            (uint64_t)g_cursorq_notify_off * g_notify_mult);
        cursorq.queue_index = 1;
    }

    if (!gpu_reinit_queue(0, &controlq)) {
        kprintf("VirtIO GPU: control queue reprogram failed after reset\n");
        return false;
    }
    if (cursorq_ready && !gpu_reinit_queue(1, &cursorq)) {
        kprintf("VirtIO GPU: cursor queue reprogram failed; software cursor stays\n");
        cursorq_ready = false;
        cursor_ready = false;
    }

    common_cfg->device_status |= VIRTIO_STATUS_DRIVER_OK;
    __sync_synchronize();

    if (!gpu_probe_queue()) {
        kprintf("VirtIO GPU: post-reset queue probe failed\n");
        return false;
    }
    /* The probe is a synchronous controlq command; bring the pipeline's
     * posted-command counter in line with the reinitialized used ring. */
    g_posted_used = controlq.last_used_idx;

    bool restored = gpu_recreate_resources_after_reset();
    uint64_t dt = pit_get_ms() - t0;
    kprintf("VirtIO GPU: device reset complete in %llu ms (resources=%s)\n",
            (unsigned long long)dt, restored ? "ok" : "FAILED");
    return restored;
}

bool virtio_gpu_recover(const char *reason) {
    if (!gpu_ready || g_in_recovery || !common_cfg) return false;

    g_in_recovery = true;
    gpu_pipeline_reset_state();
    uint64_t t0 = pit_get_ms();
    bool saved_batch = g_batch_active;
    g_batch_active = false;
    g_batch_n = 0;

    kprintf("VirtIO GPU: recovery start (%s)\n", reason ? reason : "stall");

    /* A queue stall can only be repaired safely by resetting the device:
     * rewriting a live ring (or queue_enable after DRIVER_OK) is rejected by
     * QEMU and corrupts descriptor state. The device reset recreates every
     * host resource from the persistent guest framebuffer afterwards. */
    bool ok = gpu_device_reset_and_restore();

    g_batch_active = saved_batch;
    g_batch_n = 0;

    if (ok) {
        g_recover_ok++;
    } else {
        g_recover_fail++;
        gpu_ready = false;
        kprintf("VirtIO GPU: recovery FAILED; switching to software framebuffer/cursor\n");
    }

    uint64_t dt = pit_get_ms() - t0;
    kprintf("VirtIO GPU: recovery %s in %llu ms (ok=%u fail=%u)\n",
            ok ? "OK" : "FAILED", (unsigned long long)dt,
            g_recover_ok, g_recover_fail);
    g_in_recovery = false;
    return ok;
}

/* Diagnostic hook used by the Ctrl+Alt+G / Ctrl+Alt+Shift+G shortcuts and by
 * recovery tests: 1 = drop one kick (tier-1 recovery), 2 = also force the
 * queue probe to fail (full reset path). */
void virtio_gpu_debug_inject(int mode) {
    if (!gpu_ready) {
        kprintf("VirtIO GPU: fault injection ignored (device inactive)\n");
        return;
    }
    if (mode < 1 || mode > 2) return;
    g_debug_fault_mode = mode;
    g_force_full_reset = (mode >= 2);
    if (screen_width && screen_height)
        dirty_rect_add(0, 0, (int)screen_width, (int)screen_height);
    kprintf("VirtIO GPU: fault injection armed (mode=%d, %s)\n", mode,
            mode == 2 ? "full device reset" : "queue recovery");
}

bool virtio_gpu_create_3d_resource_with_backing(uint32_t res_id, uint32_t target, uint32_t format,
                                                uint32_t bind, uint32_t width, uint32_t height,
                                                uint64_t phys, uint32_t bytes) {
    if (!virtio_gpu_create_3d_resource(res_id, target, format, bind, width, height)) return false;
    if (phys && bytes) {
        if (!virtio_gpu_attach_backing(res_id, phys, bytes)) {
            virtio_gpu_resource_unref(res_id);
            return false;
        }
    }
    return true;
}

void virtio_gpu_transfer_3d(uint32_t res_id, int x, int y, int w, int h) {
    if (!gpu_ready) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (w <= 0 || h <= 0) return;
    if (x + w > (int)screen_width) w = (int)screen_width - x;
    if (y + h > (int)screen_height) h = (int)screen_height - y;
    if (w <= 0 || h <= 0) return;

    virtio_gpu_transfer_3d_t t = {0};
    t.hdr.type = VIRTIO_GPU_CMD_TRANSFER_TO_HOST_3D;
    t.x = x; t.y = y; t.z = 0;
    t.width = w; t.height = h; t.depth = 1;
    t.offset = ((uint64_t)y * screen_width + (uint64_t)x) * 4;
    t.resource_id = res_id;
    t.level = 0;
    t.stride = screen_width * 4;
    t.layer_stride = 0;

    virtio_gpu_cmd_submit(&t, sizeof(t), NULL);
}

/* Strided variant for 2D resources whose width differs from the scanout.
 * The transfer offset is a byte offset into the attached backing. */
void virtio_gpu_transfer_3d_stride(uint32_t res_id, int x, int y, int w, int h,
                                   uint32_t stride) {
    if (!gpu_ready) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (w <= 0 || h <= 0) return;

    virtio_gpu_transfer_3d_t t = {0};
    t.hdr.type = VIRTIO_GPU_CMD_TRANSFER_TO_HOST_3D;
    t.x = (uint32_t)x;
    t.y = (uint32_t)y;
    t.z = 0;
    t.width = (uint32_t)w;
    t.height = (uint32_t)h;
    t.depth = 1;
    t.offset = (uint64_t)y * stride + (uint64_t)x * 4u;
    t.resource_id = res_id;
    t.level = 0;
    t.stride = stride;
    t.layer_stride = 0;

    virtio_gpu_cmd_submit(&t, sizeof(t), NULL);
}

/* Copy a rendered box back from the host texture into the attached backing.
 * Used to verify that the 3D pipeline actually produced pixels. */
void virtio_gpu_transfer_3d_from_host(uint32_t res_id, uint32_t x, uint32_t y,
                                      uint32_t w, uint32_t h, uint32_t stride) {
    if (!gpu_ready) return;
    if (w == 0 || h == 0) return;

    virtio_gpu_transfer_3d_t t = {0};
    t.hdr.type = VIRTIO_GPU_CMD_TRANSFER_FROM_HOST_3D;
    t.x = x;
    t.y = y;
    t.z = 0;
    t.width = w;
    t.height = h;
    t.depth = 1;
    t.offset = (uint64_t)y * stride + (uint64_t)x * 4u;
    t.resource_id = res_id;
    t.level = 0;
    t.stride = stride;
    t.layer_stride = 0;

    virtio_gpu_cmd_submit(&t, sizeof(t), NULL);
}

/* Full-box variant (for buffers: x=0,y=0,z=0,w=bytes,h=1,d=1) */
void virtio_gpu_transfer_3d_box(uint32_t res_id, uint32_t x, uint32_t y, uint32_t z,
                                uint32_t w, uint32_t h, uint32_t d) {
    if (!gpu_ready) return;
    virtio_gpu_transfer_3d_t t = {0};
    t.hdr.type = VIRTIO_GPU_CMD_TRANSFER_TO_HOST_3D;
    t.x = x; t.y = y; t.z = z;
    t.width = w; t.height = h; t.depth = d;
    t.offset = 0;
    t.resource_id = res_id;
    t.level = 0;
    t.stride = w;
    t.layer_stride = 0;
    virtio_gpu_cmd_submit(&t, sizeof(t), NULL);
}

bool virtio_gpu_setup_buffers(uint32_t width, uint32_t height, uint32_t **out_front, uint32_t **out_back) {
    uint32_t *fb = virtio_gpu_acquire_framebuffer(width, height);
    if (!fb) return false;
    if (out_front) *out_front = fb;
    if (out_back)  *out_back  = fb;
    return true;
}

/* ── RULE: a bbox wider than the damage is SAFE here, and FORBIDDEN below ──
 *
 * This function ends in RESOURCE_FLUSH (present): it moves no pixel data, it
 * only tells the host "show what is already in this resource". A union bbox
 * over several damage rects is therefore safe and cheap.
 *
 * It is NOT safe to widen the TRANSFER_TO_HOST_3D region (virtio_gpu_transfer_3d
 * and the 2D transfer below). On the hybrid path the guest backing is not
 * authoritative for window pixels: the host holds GPU-composited content on top
 * of that backing, so transferring a region that was not just re-rendered
 * revives stale pixels over correct content. Keep the software transfer exactly
 * the size of the damage.
 *
 * (This distinction only disappears on a pure-2D path where the backing is the
 * single source of truth for every pixel. On the ZR path it is not.)
 */
void virtio_gpu_flush_rect(int x, int y, int w, int h) {
    if (!gpu_ready || buffer_bytes == 0) return;

    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)screen_width)  w = (int)screen_width - x;
    if (y + h > (int)screen_height) h = (int)screen_height - y;
    if (w <= 0 || h <= 0) return;

    if (scanout_is_blob) {
        /* Zero-copy: the host reads the guest pages we just drew into. Only a
         * flush (display update) is needed — never a transfer. */
        virtio_gpu_flush_res(current_scanout_res, x, y, w, h);
        return;
    }

    if (scanout_is_3d) {
        /* 3D path: upload the dirty box from the attached backing, then
         * notify the host to present it. When presentation is deferred (the
         * GPU compositor will add window content first) only the transfer
         * happens here, so the display never shows the content-less frame. */
        virtio_gpu_transfer_3d(current_scanout_res, x, y, w, h);
        if (g_defer_present) return;
        virtio_gpu_flush_res(current_scanout_res, x, y, w, h);
        return;
    }

    // 1. Transfer dirty rect to Host
    virtio_gpu_transfer_2d_to(current_scanout_res, x, y, w, h);
    // 2. Flush dirty rect to Display
    virtio_gpu_flush_res(current_scanout_res, x, y, w, h);
}

/* ── 2D command helpers (explicit resource id) ─────────────────────────── */
static void virtio_gpu_flush_res(uint32_t res, int x, int y, int w, int h) {
    virtio_gpu_resource_flush_t flush = {0};
    flush.hdr.type = VIRTIO_GPU_CMD_RESOURCE_FLUSH;
    flush.resource_id = res;
    flush.r.x = x;
    flush.r.y = y;
    flush.r.width = w;
    flush.r.height = h;
    virtio_gpu_cmd_submit(&flush, sizeof(flush), NULL);
}

/* ── Per-resource damage history ────────────────────────────────────────── */
static void gpu_dmg_reset(int slot) {
    g_dmg_count[slot] = 0;
    g_dmg_overflow[slot] = false;
}

static void gpu_dmg_add(int slot, int x, int y, int w, int h) {
    if (slot < 0 || slot > 1) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)screen_width)  w = (int)screen_width - x;
    if (y + h > (int)screen_height) h = (int)screen_height - y;
    if (w <= 0 || h <= 0) return;
    if (g_dmg_overflow[slot]) return;

    for (int i = 0; i < g_dmg_count[slot]; ++i) {
        gpu_dmg_rect_t *r = &g_dmg[slot][i];
        bool near = !(x > r->x + r->w + GPU_DAMAGE_MERGE_PAD ||
                      x + w + GPU_DAMAGE_MERGE_PAD < r->x ||
                      y > r->y + r->h + GPU_DAMAGE_MERGE_PAD ||
                      y + h + GPU_DAMAGE_MERGE_PAD < r->y);
        if (!near) continue;
        int x0 = r->x < x ? r->x : x;
        int y0 = r->y < y ? r->y : y;
        int x1 = (r->x + r->w) > (x + w) ? (r->x + r->w) : (x + w);
        int y1 = (r->y + r->h) > (y + h) ? (r->y + r->h) : (y + h);
        r->x = x0; r->y = y0; r->w = x1 - x0; r->h = y1 - y0;
        return;
    }

    if (g_dmg_count[slot] >= GPU_DAMAGE_AREAS) {
        /* Too fragmented: one full-screen transfer is cheaper than bookkeeping. */
        g_dmg_overflow[slot] = true;
        g_dmg_count[slot] = 0;
        return;
    }

    gpu_dmg_rect_t *r = &g_dmg[slot][g_dmg_count[slot]++];
    r->x = x; r->y = y; r->w = w; r->h = h;
}

/* Present one 2D frame from the dirty rectangles.
 *
 * The guest backing is the single source of truth, so the same pages serve two
 * host resources. This frame's damage is recorded in BOTH histories; the
 * history of the resource we are about to show is transferred exactly (never
 * widened, or stale pixels would be revived), then flushed and scanned out.
 * The other resource keeps its history for its own turn. */
void virtio_gpu_present_dirty(void) {
    if (!gpu_ready || buffer_bytes == 0) return;

    int n = dirty_rect_get_count();
    if (n <= 0) return;

    if (!g_double_buffered || scanout_is_3d || gpu_has_virgl) {
        for (int i = 0; i < n; ++i) {
            rect_t *r = dirty_rect_get(i);
            if (r) virtio_gpu_flush_rect(r->x, r->y, r->width, r->height);
        }
        return;
    }

    for (int i = 0; i < n; ++i) {
        rect_t *r = dirty_rect_get(i);
        if (!r) continue;
        gpu_dmg_add(0, r->x, r->y, r->width, r->height);
        gpu_dmg_add(1, r->x, r->y, r->width, r->height);
    }

    int slot = g_present_slot;
    uint32_t res = g_res_id[slot];
    int bx = (int)screen_width, by = (int)screen_height, bx1 = 0, by1 = 0;

    if (g_dmg_overflow[slot]) {
        virtio_gpu_transfer_2d_to(res, 0, 0, (int)screen_width, (int)screen_height);
        bx = by = 0; bx1 = (int)screen_width; by1 = (int)screen_height;
    } else {
        for (int i = 0; i < g_dmg_count[slot]; ++i) {
            gpu_dmg_rect_t *r = &g_dmg[slot][i];
            virtio_gpu_transfer_2d_to(res, r->x, r->y, r->w, r->h);
            if (r->x < bx) bx = r->x;
            if (r->y < by) by = r->y;
            if (r->x + r->w > bx1) bx1 = r->x + r->w;
            if (r->y + r->h > by1) by1 = r->y + r->h;
        }
    }

    if (bx1 > bx && by1 > by)
        virtio_gpu_flush_res(res, bx, by, bx1 - bx, by1 - by);

    gpu_dmg_reset(slot);

    /* Switch the display to the resource that was just brought up to date. The
     * other one is untouched this frame, so the host never reads a surface the
     * CPU is still writing. */
    virtio_gpu_set_scanout_res(res, screen_width, screen_height);
    g_present_slot ^= 1;
}

static void virtio_gpu_transfer_2d_to(uint32_t res, int x, int y, int w, int h) {
    virtio_gpu_transfer_to_host_2d_t xfer = {0};
    xfer.hdr.type = VIRTIO_GPU_CMD_TRANSFER_TO_HOST_2D;
    xfer.resource_id = res;
    xfer.offset = ((uint64_t)y * screen_width + (uint64_t)x) * 4;
    xfer.r.x = x;
    xfer.r.y = y;
    xfer.r.width = w;
    xfer.r.height = h;
    virtio_gpu_cmd_submit(&xfer, sizeof(xfer), NULL);
}

/* Present a region of the 3D scanout without a new transfer. Used to flush
 * once after the GPU compositor has drawn all window content on top of the
 * already-transferred software frame. */
void virtio_gpu_present_now(int x, int y, int w, int h) {
    if (!gpu_ready || !scanout_is_3d) return;

    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)screen_width)  w = (int)screen_width - x;
    if (y + h > (int)screen_height) h = (int)screen_height - y;
    if (w <= 0 || h <= 0) return;

    virtio_gpu_resource_flush_t flush = {0};
    flush.hdr.type = VIRTIO_GPU_CMD_RESOURCE_FLUSH;
    flush.resource_id = current_scanout_res;
    flush.r.x = x;
    flush.r.y = y;
    flush.r.width = w;
    flush.r.height = h;
    virtio_gpu_cmd_submit(&flush, sizeof(flush), NULL);
}

uint32_t *virtio_gpu_flip(uint32_t *vram_base) {
    (void)vram_base;
    if (!gpu_ready || !virt_front) return NULL;
    /* Single persistent host resource: presentation happens through
     * virtio_gpu_flush_rect() from the dirty-rectangle swap path. */
    return virt_front;
}

/* ── VirtIO modern (MMIO) feature negotiation helpers ── */
static uint64_t pci_bar_base(const pci_device_t *dev, uint8_t bar) {
    uint32_t raw = dev->bar[bar];
    uint64_t base = raw & 0xFFFFFFF0ULL;
    if ((raw & 0x4) && bar < 5) { /* 64-bit memory BAR: high dword in the next slot */
        base |= ((uint64_t)dev->bar[bar + 1]) << 32;
    }
    return base;
}

/* Map a PCI memory BAR into the HHDM window. Limine only maps RAM there, so
 * 64-bit MMIO BARs (virtio-vga places its modern caps at 0xc000000000) need
 * explicit uncached mappings before the driver touches them. */
static uint64_t mapped_bar_virt[6] = {0};
static uint32_t mapped_bar_len[6] = {0};

static uint64_t virtio_map_bar(const pci_device_t *dev, uint8_t bar, uint32_t len) {
    if (bar >= 6) return 0;
    /* Capabilities can be visited in any order; keep the largest mapping so a
     * later capability (e.g. common_cfg) is never left outside the window that
     * an earlier, shorter request (e.g. ISR) happened to cache. */
    if (mapped_bar_virt[bar]) {
        if (mapped_bar_len[bar] >= len) return mapped_bar_virt[bar];
        /* Fall through: extend the mapping to cover the larger request. */
    }

    uint64_t phys = pci_bar_base(dev, bar);
    if (!phys) return 0;

    uint64_t start = phys & ~0xFFFULL;
    uint64_t end = (phys + len + PAGE_SIZE - 1) & ~0xFFFULL;
    for (uint64_t p = start; p < end; p += PAGE_SIZE) {
        vmm_map_mmio(kernel_pml4, p + hhdm_offset, p,
                     PTE_PRESENT | PTE_WRITABLE | PTE_CACHE_DISABLE | PTE_NX);
    }

    mapped_bar_virt[bar] = phys + hhdm_offset;
    if (len > mapped_bar_len[bar]) mapped_bar_len[bar] = len;
    return mapped_bar_virt[bar];
}

static uint64_t virtio_read_device_features(void) {
    uint64_t lo, hi;
    common_cfg->device_feature_select = 0;
    __sync_synchronize();
    lo = common_cfg->device_feature;
    common_cfg->device_feature_select = 1;
    __sync_synchronize();
    hi = common_cfg->device_feature;
    return lo | (hi << 32);
}

static void virtio_write_driver_features(uint64_t features) {
    common_cfg->driver_feature_select = 0;
    __sync_synchronize();
    common_cfg->driver_feature = (uint32_t)features;
    common_cfg->driver_feature_select = 1;
    __sync_synchronize();
    common_cfg->driver_feature = (uint32_t)(features >> 32);
    __sync_synchronize();
}

bool virtio_gpu_init(const pci_device_t *dev) {
    kprintf("VirtIO GPU: Initializing device %x:%x at %u:%u:%u\n", 
            dev->vendor_id, dev->device_id, dev->bus, dev->device, dev->function);

    memset(mapped_bar_virt, 0, sizeof(mapped_bar_virt));

    // Enable Bus Master and Memory Space in PCI Command register
    uint16_t cmd = pci_read_config_word(dev->bus, dev->device, dev->function, 0x04);
    pci_write_config_word(dev->bus, dev->device, dev->function, 0x04, cmd | 0x06);
    
    // Find VirtIO capabilities
    uint8_t cap_ptr = pci_find_capability(dev->bus, dev->device, dev->function, 0x09);
    uint32_t notify_off_multiplier = 0;
    uint32_t notify_bar = 0;
    uint32_t notify_offset_base = 0;
    
    while (cap_ptr != 0) {
        uint8_t cfg_type = pci_read_config_byte(dev->bus, dev->device, dev->function, cap_ptr + 3);
        uint8_t bar = pci_read_config_byte(dev->bus, dev->device, dev->function, cap_ptr + 4);
        uint32_t offset = pci_read_config_dword(dev->bus, dev->device, dev->function, cap_ptr + 8);
        
        if (cfg_type == VIRTIO_PCI_CAP_COMMON_CFG) {
            uint64_t bar_base = virtio_map_bar(dev, bar, 0x10000);
            if (bar_base) {
                common_cfg = (volatile virtio_pci_common_cfg_t *)(bar_base + offset);
            }
        } else if (cfg_type == VIRTIO_PCI_CAP_NOTIFY_CFG) {
            notify_bar = bar;
            notify_offset_base = offset;
            notify_off_multiplier = pci_read_config_dword(dev->bus, dev->device, dev->function, cap_ptr + 16);
        } else if (cfg_type == VIRTIO_PCI_CAP_ISR_CFG) {
            uint64_t isr_base = virtio_map_bar(dev, bar, 0x1000);
            if (isr_base) gpu_isr = (volatile uint8_t *)(isr_base + offset);
        }
        cap_ptr = pci_read_config_byte(dev->bus, dev->device, dev->function, cap_ptr + 1) & 0xFC;
    }
    
    if (!common_cfg) {
        kprintf("VirtIO GPU: Modern common cfg not found!\n");
        return false;
    }
    if (notify_off_multiplier == 0) {
        kprintf("VirtIO GPU: notify capability missing!\n");
        return false;
    }

    /* 1. Reset the device and wait for it to acknowledge the reset. */
    common_cfg->device_status = 0;
    for (uint32_t spin = 0; spin < 1000000 && common_cfg->device_status != 0; spin++) {
        __asm__ volatile("pause");
    }
    if (common_cfg->device_status != 0) {
        kprintf("VirtIO GPU: device reset timed out!\n");
        return false;
    }

    /* 2. ACKNOWLEDGE -> DRIVER */
    common_cfg->device_status |= VIRTIO_STATUS_ACKNOWLEDGE;
    __sync_synchronize();
    common_cfg->device_status |= VIRTIO_STATUS_DRIVER;
    __sync_synchronize();

    /* 3. Negotiate features. VIRTIO_F_VERSION_1 is mandatory for modern
     * devices. VIRTIO_GPU_F_VIRGL is accepted when offered so the 3D context
     * and virgl command stream become usable; otherwise we stay on plain 2D. */
    uint64_t device_features = virtio_read_device_features();
    if (!(device_features & (1ULL << VIRTIO_F_VERSION_1))) {
        kprintf("VirtIO GPU: device lacks mandatory VERSION_1 feature.\n");
        common_cfg->device_status |= VIRTIO_STATUS_FAILED;
        return false;
    }

    uint64_t driver_features = 0;
    driver_features |= (1ULL << VIRTIO_F_VERSION_1);
    bool offered_virgl = (device_features & (1ULL << VIRTIO_GPU_F_VIRGL)) != 0;
    if (offered_virgl) {
        driver_features |= (1ULL << VIRTIO_GPU_F_VIRGL);
    }
    bool offered_blob = (device_features & (1ULL << VIRTIO_GPU_F_RESOURCE_BLOB)) != 0;
    if (offered_blob) {
        driver_features |= (1ULL << VIRTIO_GPU_F_RESOURCE_BLOB);
    }
    virtio_write_driver_features(driver_features);

    common_cfg->device_status |= VIRTIO_STATUS_FEATURES_OK;
    __sync_synchronize();
    if (!(common_cfg->device_status & VIRTIO_STATUS_FEATURES_OK)) {
        /* The device rejected 3D; retry once with the minimal 2D subset. */
        if (offered_virgl) {
            kprintf("VirtIO GPU: 3D feature rejected, retrying with 2D-only features.\n");
            driver_features = 0;
            if (device_features & (1ULL << VIRTIO_F_VERSION_1))
                driver_features |= (1ULL << VIRTIO_F_VERSION_1);
            if (offered_blob)
                driver_features |= (1ULL << VIRTIO_GPU_F_RESOURCE_BLOB);
            virtio_write_driver_features(driver_features);
            common_cfg->device_status |= VIRTIO_STATUS_FEATURES_OK;
            __sync_synchronize();
        }
        if (!(common_cfg->device_status & VIRTIO_STATUS_FEATURES_OK)) {
            kprintf("VirtIO GPU: Features NOT OK (device rejected driver features)!\n");
            common_cfg->device_status |= VIRTIO_STATUS_FAILED;
            return false;
        }
        offered_virgl = false;
    }
    gpu_has_virgl = offered_virgl;
    gpu_has_blob = offered_blob;
    g_driver_features_saved = driver_features;
    g_pci_addr.bus = dev->bus;
    g_pci_addr.device = dev->device;
    g_pci_addr.function = dev->function;
    g_pci_addr_valid = true;
    kprintf("VirtIO GPU: Virgl 3D %s; resource blobs %s\n",
            gpu_has_virgl ? "feature negotiated" : "not available",
            gpu_has_blob ? "available" : "not available");

    /* 4. Set up the control queue (index 0). */
    common_cfg->queue_select = 0;
    __sync_synchronize();
    uint16_t q_size = common_cfg->queue_size;
    kprintf("VirtIO GPU: control queue size=%u notify_off=%u\n",
            q_size, common_cfg->queue_notify_off);
    if (q_size < 2 || q_size > 4096) {
        kprintf("VirtIO GPU: control queue size out of range (size=%u)\n", q_size);
        common_cfg->device_status |= VIRTIO_STATUS_FAILED;
        return false;
    }
    uint32_t notify_off = common_cfg->queue_notify_off;
    common_cfg->queue_msix_vector = VIRTIO_MSI_NO_VECTOR;
    __sync_synchronize();

    uint64_t notify_base = virtio_map_bar(dev, notify_bar, 0x10000);
    if (!notify_base) return false;
    uint64_t notify_virt = notify_base + notify_offset_base + (uint64_t)notify_off * notify_off_multiplier;
    void *notify_addr = (void *)notify_virt;

    g_ctrlq_size = q_size;
    g_ctrlq_notify_off = notify_off;
    g_notify_base = notify_base;
    g_notify_offset_base = notify_offset_base;
    g_notify_mult = notify_off_multiplier;

    if (!virtqueue_init(&controlq, q_size, notify_off, notify_addr)) {
        kprintf("VirtIO GPU: Failed to initialize control queue (size=%u)!\n", q_size);
        common_cfg->device_status |= VIRTIO_STATUS_FAILED;
        return false;
    }

    /* Batched-frame staging: one 4 KiB slot per in-flight command, two sets
     * so the pipeline can keep the previous batch's tail alive. */
    {
        uint32_t bpages = (GPU_PIPE_SETS * GPU_BATCH_MAX * 4096u + PAGE_SIZE - 1) / PAGE_SIZE;
        uint64_t bphys = pmm_alloc_blocks(bpages);
        if (bphys) g_batch_stage = (uint8_t *)(bphys + hhdm_offset);
    }

    uint64_t desc_phys  = (uint64_t)controlq.desc  - hhdm_offset;
    uint64_t avail_phys = (uint64_t)controlq.avail - hhdm_offset;
    uint64_t used_phys  = (uint64_t)controlq.used  - hhdm_offset;

    common_cfg->queue_desc_lo  = (uint32_t)desc_phys;
    common_cfg->queue_desc_hi  = (uint32_t)(desc_phys >> 32);
    common_cfg->queue_avail_lo = (uint32_t)avail_phys;
    common_cfg->queue_avail_hi = (uint32_t)(avail_phys >> 32);
    common_cfg->queue_used_lo  = (uint32_t)used_phys;
    common_cfg->queue_used_hi  = (uint32_t)(used_phys >> 32);
    __sync_synchronize();

    common_cfg->queue_enable = 1;
    __sync_synchronize();

    /* Second virtqueue: hardware cursor (optional; the spec permits 2 queues
     * for the GPU device). No responses are expected on this queue. */
    if (common_cfg->num_queues >= 2) {
        common_cfg->queue_select = 1;
        __sync_synchronize();
        uint16_t cq_size = common_cfg->queue_size;
        uint32_t cq_notify_off = common_cfg->queue_notify_off;
        common_cfg->queue_msix_vector = VIRTIO_MSI_NO_VECTOR;
        __sync_synchronize();

        if (cq_size >= 2 && cq_size <= 4096) {
            uint64_t cq_notify_virt = notify_base + notify_offset_base +
                                      (uint64_t)cq_notify_off * notify_off_multiplier;
            if (virtqueue_init(&cursorq, cq_size, cq_notify_off,
                               (void *)cq_notify_virt)) {
                cursorq.queue_index = 1;
                g_cursorq_size = cq_size;
                g_cursorq_notify_off = cq_notify_off;
                uint64_t cq_desc_phys = (uint64_t)cursorq.desc - hhdm_offset;
                uint64_t cq_avail_phys = (uint64_t)cursorq.avail - hhdm_offset;
                uint64_t cq_used_phys = (uint64_t)cursorq.used - hhdm_offset;

                common_cfg->queue_desc_lo = (uint32_t)cq_desc_phys;
                common_cfg->queue_desc_hi = (uint32_t)(cq_desc_phys >> 32);
                common_cfg->queue_avail_lo = (uint32_t)cq_avail_phys;
                common_cfg->queue_avail_hi = (uint32_t)(cq_avail_phys >> 32);
                common_cfg->queue_used_lo = (uint32_t)cq_used_phys;
                common_cfg->queue_used_hi = (uint32_t)(cq_used_phys >> 32);
                __sync_synchronize();
                common_cfg->queue_enable = 1;
                __sync_synchronize();
                cursorq_ready = true;
                kprintf("VirtIO GPU: cursor queue ready (size=%u)\n", cq_size);
            }
        }
        common_cfg->queue_select = 0;
        __sync_synchronize();
    }

    /* 5. Driver OK */
    common_cfg->device_status |= VIRTIO_STATUS_DRIVER_OK;
    __sync_synchronize();

    kprintf("VirtIO GPU: Driver OK, control queue %u entries, features=0x%llx\n",
            q_size, (unsigned long long)driver_features);
    gpu_irq_line = (int)dev->irq_line;
    gpu_ready = true;
    virtio_gpu_query_display_info();
    virtio_gpu_query_capsets();
    return true;
}

/* Command statistics (counts every virtio command, sync or batched). */
uint32_t virtio_gpu_stat_cmds(void)  { return g_stat_cmds; }
uint32_t virtio_gpu_stat_cmds_total(void) { return g_stat_cmds_total; }
uint32_t virtio_gpu_stat_bytes(void) { return g_stat_bytes; }
uint32_t virtio_gpu_stat_errors(void) { return g_stat_errors; }
uint32_t virtio_gpu_stat_timeouts(void) { return g_timeout_count; }
uint32_t virtio_gpu_stat_recoveries_ok(void) { return g_recover_ok; }
uint32_t virtio_gpu_stat_recoveries_failed(void) { return g_recover_fail; }
void virtio_gpu_stat_reset(void) { g_stat_cmds = 0; g_stat_bytes = 0; }
void virtio_gpu_stats_dump(const char *tag) {
    kprintf("ZR stats [%s]: cmds=%u bytes=%u irq=%u errors=%u fences=%u/%u timeouts=%u recover=%u/%u pipe=%u/%u/%u\n",
            tag ? tag : "frame", g_stat_cmds, g_stat_bytes, gpu_irq_hits,
            g_stat_errors, g_fence_ok, g_fence_bad, g_timeout_count,
            g_recover_ok, g_recover_fail, g_pipe_submits, g_pipe_waits,
            g_pipe_fast);
    g_stat_cmds = 0; g_stat_bytes = 0;
}

/* ── Completion interrupt ────────────────────────────────────────────────
 * Reading the VirtIO ISR byte both tells us whether this device raised the
 * interrupt and deasserts the shared level-triggered PCI line, so it must be
 * the first thing the handler does. The handler only counts; the wait loops
 * re-check the used ring after waking. */
uint32_t virtio_gpu_irq_count(void) { return gpu_irq_hits; }

static uint64_t virtio_gpu_irq_handler(struct interrupt_frame *frame) {
    (void)frame;
    if (gpu_isr) (void)*gpu_isr;
    gpu_irq_hits++;
    return 0;
}

/* Sleep until the next interrupt (timer or GPU completion) instead of spinning.
 * The wait loops still have a real-time deadline, so a lost interrupt only
 * costs latency, never a hang. */
static void virtio_gpu_idle_wait(void) {
    __asm__ volatile("sti; hlt" ::: "memory");
}

/* Called once interrupts and the IOAPIC are live. No-op when the device is not
 * virtio-gpu or the ISR capability is missing. */
void virtio_gpu_irq_enable(void) {
    if (!gpu_ready) return;
    if (gpu_irq_line < 0 || gpu_irq_line > 15 || !gpu_isr) {
        kprintf("VirtIO GPU: completion IRQ unavailable (line=%d, isr=%s); polling stays.\n",
                gpu_irq_line, gpu_isr ? "yes" : "no");
        return;
    }
    register_irq_handler((uint8_t)gpu_irq_line, virtio_gpu_irq_handler);
    virtio_wait_hook = virtio_gpu_idle_wait;
    kprintf("VirtIO GPU: completion IRQ %d enabled; waits sleep via hlt.\n", gpu_irq_line);
}
