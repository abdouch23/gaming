/*
 * SPDX-License-Identifier: ((GPL-2.0 WITH Linux-syscall-note) OR BSD-3-Clause)
 *
 * VirtIO GPU Hardware & Protocol Definitions (UAPI BSD-3-Clause)
 * Integrated for ZarqaaOS Hardware Accelerated Graphics Subsystem
 */

#pragma once

#include "zarqaa/types.h"
#include "kernel/pci.h"

/* ── VirtIO GPU Feature Bits ── */
#define VIRTIO_GPU_F_VIRGL          0
#define VIRTIO_GPU_F_EDID           1
#define VIRTIO_GPU_F_RESOURCE_UUID  2
#define VIRTIO_GPU_F_RESOURCE_BLOB  3
#define VIRTIO_GPU_F_CONTEXT_INIT   4

#define VIRTIO_GPU_F_RESOURCE_BLOB  3

/* ── VirtIO GPU 2D Commands ── */
#define VIRTIO_GPU_CMD_GET_DISPLAY_INFO        0x0100
#define VIRTIO_GPU_CMD_RESOURCE_CREATE_2D      0x0101
#define VIRTIO_GPU_CMD_RESOURCE_UNREF          0x0102
#define VIRTIO_GPU_CMD_SET_SCANOUT             0x0103
#define VIRTIO_GPU_CMD_RESOURCE_FLUSH          0x0104
#define VIRTIO_GPU_CMD_TRANSFER_TO_HOST_2D     0x0105
#define VIRTIO_GPU_CMD_RESOURCE_ATTACH_BACKING 0x0106
#define VIRTIO_GPU_CMD_RESOURCE_DETACH_BACKING 0x0107
#define VIRTIO_GPU_CMD_GET_CAPSET_INFO         0x0108
#define VIRTIO_GPU_CMD_GET_CAPSET              0x0109
#define VIRTIO_GPU_CMD_GET_EDID                0x010A
#define VIRTIO_GPU_CMD_UPDATE_CURSOR           0x0300
#define VIRTIO_GPU_CMD_MOVE_CURSOR             0x0301
#define VIRTIO_GPU_CMD_RESOURCE_CREATE_BLOB    0x010C
#define VIRTIO_GPU_CMD_SET_SCANOUT_BLOB        0x010D

/* ── VirtIO GPU 3D / Virgl Commands ── */
#define VIRTIO_GPU_CMD_CTX_CREATE              0x0200
#define VIRTIO_GPU_CMD_CTX_DESTROY             0x0201
#define VIRTIO_GPU_CMD_CTX_ATTACH_RESOURCE     0x0202
#define VIRTIO_GPU_CMD_CTX_DETACH_RESOURCE     0x0203
#define VIRTIO_GPU_CMD_RESOURCE_CREATE_3D      0x0204
#define VIRTIO_GPU_CMD_TRANSFER_TO_HOST_3D     0x0205
#define VIRTIO_GPU_CMD_TRANSFER_FROM_HOST_3D   0x0206
#define VIRTIO_GPU_CMD_SUBMIT_3D               0x0207

/* ── Success Responses ── */
#define VIRTIO_GPU_RESP_OK_NODATA              0x1100
#define VIRTIO_GPU_RESP_OK_DISPLAY_INFO        0x1101
#define VIRTIO_GPU_RESP_OK_CAPSET_INFO         0x1102
#define VIRTIO_GPU_RESP_OK_CAPSET              0x1103
#define VIRTIO_GPU_RESP_OK_EDID                0x1104

/* ── Error Responses ── */
#define VIRTIO_GPU_RESP_ERR_UNSPEC             0x1200
#define VIRTIO_GPU_RESP_ERR_OUT_OF_MEMORY      0x1201
#define VIRTIO_GPU_RESP_ERR_INVALID_SCANOUT_ID 0x1202
#define VIRTIO_GPU_RESP_ERR_INVALID_RESOURCE_ID 0x1203
#define VIRTIO_GPU_RESP_ERR_INVALID_CONTEXT_ID 0x1204
#define VIRTIO_GPU_RESP_ERR_INVALID_PARAMETER  0x1205

/* ── Capability sets (Virgl) ── */
#define VIRTIO_GPU_CAPSET_VIRGL            1
#define VIRTIO_GPU_CAPSET_VIRGL2           2

/* ── Formats ── */
#define VIRTIO_GPU_FORMAT_B8G8R8A8_UNORM       1
#define VIRTIO_GPU_FORMAT_B8G8R8X8_UNORM       2
#define VIRTIO_GPU_FORMAT_A8R8G8B8_UNORM       3
#define VIRTIO_GPU_FORMAT_X8R8G8B8_UNORM       4
#define VIRTIO_GPU_FORMAT_R8G8B8A8_UNORM       67
#define VIRTIO_GPU_FORMAT_X8B8G8R8_UNORM       68

/* ── Packet Headers & Structures ── */
#define VIRTIO_GPU_FLAG_FENCE (1u << 0)

typedef struct {
    uint32_t type;
    uint32_t flags;
    uint64_t fence_id;
    uint32_t ctx_id;
    uint8_t padding[4];
} __attribute__((packed)) virtio_gpu_ctrl_hdr_t;

typedef struct {
    uint32_t x;
    uint32_t y;
    uint32_t width;
    uint32_t height;
} __attribute__((packed)) virtio_gpu_rect_t;

typedef struct {
    virtio_gpu_rect_t r;
    uint32_t enabled;
    uint32_t flags;
} __attribute__((packed)) virtio_gpu_display_one_t;

typedef struct {
    virtio_gpu_ctrl_hdr_t hdr;
    virtio_gpu_display_one_t pmodes[16];
} __attribute__((packed)) virtio_gpu_resp_display_info_t;

typedef struct {
    uint32_t scanout_id;
    uint32_t x;
    uint32_t y;
    uint32_t padding;
} __attribute__((packed)) virtio_gpu_cursor_pos_t;

typedef struct {
    virtio_gpu_ctrl_hdr_t hdr;
    virtio_gpu_cursor_pos_t pos;
    uint32_t resource_id;
    uint32_t hot_x;
    uint32_t hot_y;
    uint8_t padding[8];
} __attribute__((packed)) virtio_gpu_update_cursor_t;

typedef struct {
    virtio_gpu_ctrl_hdr_t hdr;
    uint32_t resource_id;
    uint32_t format;
    uint32_t width;
    uint32_t height;
} __attribute__((packed)) virtio_gpu_resource_create_2d_t;

typedef struct {
    uint64_t addr;
    uint32_t length;
    uint32_t padding;
} __attribute__((packed)) virtio_gpu_mem_entry_t;

typedef struct {
    virtio_gpu_ctrl_hdr_t hdr;
    uint32_t resource_id;
    uint32_t nr_entries;
} __attribute__((packed)) virtio_gpu_resource_attach_backing_t;

typedef struct {
    virtio_gpu_resource_attach_backing_t attach;
    virtio_gpu_mem_entry_t entry;
} __attribute__((packed)) virtio_gpu_resource_attach_single_t;

typedef struct {
    virtio_gpu_ctrl_hdr_t hdr;
    virtio_gpu_rect_t r;
    uint32_t scanout_id;
    uint32_t resource_id;
} __attribute__((packed)) virtio_gpu_set_scanout_t;

typedef struct {
    virtio_gpu_ctrl_hdr_t hdr;
    virtio_gpu_rect_t r;
    uint64_t offset;
    uint32_t resource_id;
    uint32_t padding;
} __attribute__((packed)) virtio_gpu_transfer_to_host_2d_t;

typedef struct {
    virtio_gpu_ctrl_hdr_t hdr;
    virtio_gpu_rect_t r;
    uint32_t resource_id;
    uint32_t padding;
} __attribute__((packed)) virtio_gpu_resource_flush_t;

/* Blob resources: guest-memory blob lets the host scan out guest RAM directly
 * (no TRANSFER_TO_HOST_2D per frame). */
#define VIRTIO_GPU_BLOB_MEM_GUEST 0x0001

typedef struct {
    virtio_gpu_ctrl_hdr_t hdr;
    uint32_t resource_id;
    uint32_t blob_mem;
    uint32_t blob_flags;
    uint32_t nr_entries;
    uint64_t blob_id;
    uint64_t size;
} __attribute__((packed)) virtio_gpu_resource_create_blob_t;

typedef struct {
    virtio_gpu_resource_create_blob_t cmd;
    virtio_gpu_mem_entry_t entry;
} __attribute__((packed)) virtio_gpu_resource_create_blob_single_t;

typedef struct {
    virtio_gpu_ctrl_hdr_t hdr;
    virtio_gpu_rect_t r;
    uint32_t scanout_id;
    uint32_t resource_id;
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t padding;
    uint32_t strides[4];
    uint32_t offsets[4];
} __attribute__((packed)) virtio_gpu_set_scanout_blob_t;

/* Capset negotiation (virtio-gpu spec 5.7). The driver asks for capset info by
 * index; index 0..N with capset_id 0 terminates the list. The caps blob itself
 * is versioned and sized by the device. */
typedef struct {
    virtio_gpu_ctrl_hdr_t hdr;
    uint32_t capset_index;
    uint32_t padding;
} __attribute__((packed)) virtio_gpu_get_capset_info_t;

typedef struct {
    virtio_gpu_ctrl_hdr_t hdr;
    uint32_t capset_id;
    uint32_t capset_max_version;
    uint32_t capset_max_size;
    uint32_t padding;
} __attribute__((packed)) virtio_gpu_resp_capset_info_t;

typedef struct {
    virtio_gpu_ctrl_hdr_t hdr;
    uint32_t capset_id;
    uint32_t capset_version;
    uint32_t padding;
} __attribute__((packed)) virtio_gpu_get_capset_t;

/* The response is just the header followed by the raw caps blob: there are no
 * id/version/size fields (those live in the *_info response). */
typedef struct {
    virtio_gpu_ctrl_hdr_t hdr;
    uint8_t capset_data[];
} __attribute__((packed)) virtio_gpu_resp_capset_t;

/* 3D transfer (virgl resource upload/download). Requires attached backing.
 * Layout must match struct virtio_gpu_transfer_host_3d in the virtio-gpu
 * spec: header, box, offset, resource_id, level, stride, layer_stride. */
typedef struct {
    virtio_gpu_ctrl_hdr_t hdr;
    uint32_t x, y, z;
    uint32_t width, height, depth;
    uint64_t offset;
    uint32_t resource_id;
    uint32_t level;
    uint32_t stride;
    uint32_t layer_stride;
} __attribute__((packed)) virtio_gpu_transfer_3d_t;

/* ── Kernel API Prototypes ── */
bool virtio_gpu_init(const pci_device_t *dev);
bool virtio_gpu_is_active(void);
/* Host-preferred display mode from GET_DISPLAY_INFO (false if unavailable). */
bool virtio_gpu_get_display_size(uint32_t *width, uint32_t *height);
/* Hardware cursor (cursorq). Fall back to software cursor when false. */
bool virtio_gpu_cursor_init(void);
bool virtio_gpu_cursor_active(void);
void virtio_gpu_cursor_move(int x, int y);
bool virtio_gpu_setup_buffers(uint32_t width, uint32_t height, uint32_t **out_front, uint32_t **out_back);
uint32_t *virtio_gpu_acquire_framebuffer(uint32_t width, uint32_t height);
uint32_t *virtio_gpu_flip(uint32_t *vram_base);
void virtio_gpu_flush_rect(int x, int y, int w, int h);
/* Present one 2D frame from the global dirty-rect list, using per-resource
 * damage histories and A/B scanout resources when available. */
void virtio_gpu_present_dirty(void);
/* Frame batching: post transfers + 3D submit + present flush with one kick and
 * one completion wait instead of one round-trip per command. */
void virtio_gpu_batch_begin(void);
void virtio_gpu_batch_end(void);
/* Depth-2 pipeline: wait only for the fence on guest-memory reads (transfers)
 * before the next frame writes the shared backing. Safe to call every frame. */
bool virtio_gpu_pipeline_wait_data(void);
void virtio_gpu_set_defer_present(bool defer);
void virtio_gpu_present_now(int x, int y, int w, int h);
/* Command statistics — the number that judges every optimization. */
uint32_t virtio_gpu_stat_cmds(void);
/* Monotonic total (never reset by stats_dump) so callers can measure the cost
 * of one operation: total_after - total_before. */
uint32_t virtio_gpu_stat_cmds_total(void);
uint32_t virtio_gpu_stat_bytes(void);
uint32_t virtio_gpu_stat_errors(void);
uint32_t virtio_gpu_stat_timeouts(void);
uint32_t virtio_gpu_stat_recoveries_ok(void);
uint32_t virtio_gpu_stat_recoveries_failed(void);
void     virtio_gpu_stat_reset(void);
void     virtio_gpu_stats_dump(const char *tag);

/* Reset/retry/recovery: re-arm the control queue, probe it, and fall back to a
 * full device reset (resource + cursor recreation) when it is truly stuck. */
bool virtio_gpu_recover(const char *reason);
/* Test-only fault injection: 1 = drop one batch kick (tier 1),
 * 2 = drop the kick and force the probe to fail (full reset). */
void virtio_gpu_debug_inject(int mode);

/* ── 3D / Virgl Hardware Accelerations ── */
bool virtio_gpu_submit_cmd(const void *req, uint32_t req_len, void *out_resp, uint32_t resp_len);
bool virtio_gpu_ctx_create(uint32_t ctx_id, const char *name);
bool virtio_gpu_ctx_attach_resource(uint32_t ctx_id, uint32_t res_id);
bool virtio_gpu_ctx_detach_resource(uint32_t ctx_id, uint32_t res_id);
bool virtio_gpu_resource_unref(uint32_t res_id);
bool virtio_gpu_create_3d_resource(uint32_t res_id, uint32_t target, uint32_t format, uint32_t bind, uint32_t width, uint32_t height);
bool virtio_gpu_submit_3d_stream(uint32_t ctx_id, const uint32_t *dwords, uint32_t count);

/* ── 3D resource / scanout plumbing ── */
bool virtio_gpu_has_virgl(void);
/* Virgl capset version negotiated via GET_CAPSET_INFO/GET_CAPSET (0 = none). */
uint32_t virtio_gpu_virgl_capset_version(void);
bool virtio_gpu_attach_backing(uint32_t res_id, uint64_t phys, uint32_t bytes);
bool virtio_gpu_create_3d_resource_with_backing(uint32_t res_id, uint32_t target, uint32_t format,
                                                uint32_t bind, uint32_t width, uint32_t height,
                                                uint64_t phys, uint32_t bytes);
bool virtio_gpu_set_scanout_res(uint32_t res_id, uint32_t width, uint32_t height);
bool virtio_gpu_switch_scanout_3d(uint32_t res_id, uint32_t width, uint32_t height);
void virtio_gpu_transfer_3d(uint32_t res_id, int x, int y, int w, int h);
void virtio_gpu_transfer_3d_stride(uint32_t res_id, int x, int y, int w, int h,
                                   uint32_t stride);
void virtio_gpu_transfer_3d_from_host(uint32_t res_id, uint32_t x, uint32_t y,
                                      uint32_t w, uint32_t h, uint32_t stride);
void virtio_gpu_transfer_3d_box(uint32_t res_id, uint32_t x, uint32_t y, uint32_t z,
                                uint32_t w, uint32_t h, uint32_t d);
uint64_t virtio_gpu_framebuffer_phys(void);
uint32_t virtio_gpu_framebuffer_bytes(void);
