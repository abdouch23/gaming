/*
 * ZarqaaOS — Intel Gen7 (Ivy Bridge) residual render-context clear builder.
 *
 * Logical port of `emit_batch` / `gen7_setup_clear_gpr_bb` from Linux
 * `drivers/gpu/drm/i915/gt/gen7_renderclear.c` (MIT, pin 8e5ca834ee39).
 * The IVB clear kernel blob is the adapted `ivb_clear_kernel.h`.
 *
 * Dependency-free (only stdint) so the exact batch layout can be host-tested.
 */
#include "gen7_renderclear.h"
#include "ivb_clear_kernel.h"
#include "intel_gen7_ring.h"
#include "gen70_pack_min.h"   /* generated GFX7 packer (Mesa MIT) */

/* intel_gpu_commands.h (numeric values expanded). */
#define GEN7_STATE_BASE_ADDRESS        0x61010000u
#define GEN7_MEDIA_VFE_STATE           0x70000000u
#define GEN7_MEDIA_ID_DESCRIPTOR_LOAD  0x70020000u
#define GEN7_MEDIA_OBJECT              0x71000000u
#define GEN7_PIPELINE_SELECT           0x69040000u
#define GEN7_PIPELINE_SELECT_MEDIA     1u
#define GEN7_BASE_ADDRESS_MODIFY       1u
#define GEN7_MI_NOOP_DW                0u

/* intel_gt_regs.h. */
#define GEN7_CACHE_MODE_0              0x7000u
#define GEN7_CACHE_MODE_1              0x7004u
#define GEN7_HIZ_RAW_STALL_OPT_DISABLE (1u << 2)
#define GEN7_PIXEL_SUBSPAN_OPT_DISABLE (1u << 6)

#define CLEAR_GT3_INLINE_DATA_DELAYS   0x1E00u
#define CLEAR_STATE_START              12288u   /* round_up(1K + 128*64, 4K) */
#define CLEAR_SURFACE_START            16384u
#define CLEAR_SURFACE_H                128u     /* 16 * 8 */
#define CLEAR_SURFACE_W                512u     /* 32 * 16 */
#define CLEAR_STATE_BYTES              4096u

typedef struct { uint32_t *buf; uint32_t n, cap; } clear_writer;
typedef struct {
    uint32_t *base;
    uint32_t used, cap;      /* in dwords */
    uint32_t start_bytes;    /* offset of this chunk inside the batch */
} clear_state;

#define PUT(v) do { if (w->n >= w->cap) return 0; w->buf[w->n++] = (v); } while (0)

static void zero_dwords(uint32_t *p, uint32_t n)
{
    for (uint32_t i = 0; i < n; ++i) p[i] = 0;
}

static uint32_t *state_alloc(clear_state *s, uint32_t align_bytes, uint32_t bytes)
{
    uint32_t align = align_bytes / 4u;
    if (align) s->used = (s->used + align - 1u) & ~(align - 1u);
    if (s->used + bytes / 4u > s->cap) return 0;
    uint32_t *p = s->base + s->used;
    zero_dwords(p, bytes / 4u);
    s->used += bytes / 4u;
    return p;
}

static uint32_t state_offset(const clear_state *s, const uint32_t *p)
{
    return s->start_bytes + (uint32_t)(p - s->base) * sizeof(uint32_t);
}

static uint32_t fill_surface_state(clear_state *s, uint32_t batch_gtt)
{
    uint32_t *cs = state_alloc(s, 32, 32);
    if (!cs) return 0;

    cs[0] = (1u << 29) | (0x0C0u << 18) | (1u << 8); /* 2D B8G8R8A8, R/W */
    cs[1] = batch_gtt + CLEAR_SURFACE_START;
    cs[2] = ((CLEAR_SURFACE_H / 4 - 1) << 16) | (CLEAR_SURFACE_W / 4 - 1);
    cs[3] = CLEAR_SURFACE_W;
    cs[4] = 0;
    cs[5] = 0;
    cs[6] = 0;
    cs[7] = (4u << 25) | (5u << 22) | (6u << 19) | (7u << 16);
    return state_offset(s, cs);
}

static uint32_t fill_binding_table(clear_state *s, uint32_t batch_gtt)
{
    uint32_t surface = fill_surface_state(s, batch_gtt);
    if (!surface) return 0;

    uint32_t *cs = state_alloc(s, 32, 32);
    if (!cs) return 0;

    cs[0] = surface - s->start_bytes;
    return state_offset(s, cs);
}

static uint32_t fill_kernel_data(clear_state *s)
{
    uint32_t bytes = (uint32_t)sizeof(ivb_clear_kernel);
    uint32_t *cs = state_alloc(s, 64, bytes);
    if (!cs) return 0;

    uint32_t dwords = bytes / sizeof(uint32_t);
    for (uint32_t i = 0; i < dwords; ++i)
        cs[i] = ivb_clear_kernel[i];
    return state_offset(s, cs);
}

static uint32_t fill_interface_descriptor(clear_state *s, uint32_t batch_gtt)
{
    uint32_t kernel = fill_kernel_data(s);
    if (!kernel) return 0;
    uint32_t binding = fill_binding_table(s, batch_gtt);
    if (!binding) return 0;

    uint32_t *cs = state_alloc(s, 32, 8 * sizeof(uint32_t));
    if (!cs) return 0;

    cs[0] = kernel;
    cs[1] = (1u << 7) | (1u << 13);
    cs[2] = 0;
    cs[3] = (binding - s->start_bytes) | 1u;
    return state_offset(s, cs);
}

/* Pack a PIPE_CONTROL through the generated GFX7 packer. The packer always
 * writes five dwords; `total_dwords` selects the 4-dword flush form when the
 * command only needs header+flags+address. */
static int pack_pipe_control(clear_writer *w, unsigned int total_dwords,
                             bool stall, bool state_invalidate, bool flush_all,
                             uint32_t address, uint64_t data)
{
    if (total_dwords < 4 || total_dwords > 5 || w->n + total_dwords > w->cap)
        return 0;

    struct GFX7_PIPE_CONTROL pc = {0};
    pc.DWordLength = total_dwords - 2;
    pc._3DCommandOpcode = 2;
    pc.CommandSubType = 3;
    pc.CommandType = 3;
    pc.CommandStreamerStallEnable = stall;
    pc.StallAtPixelScoreboard = stall;
    pc.StateCacheInvalidationEnable = state_invalidate;
    if (flush_all) {
        pc.RenderTargetCacheFlushEnable = true;
        pc.DepthCacheFlushEnable = true;
        pc.DCFlushEnable = true;
        pc.PipeControlFlushEnable = true;
    }
    pc.PostSyncOperation = data ? 1 : 0;   /* WriteImmediateData */
    pc.DestinationAddressType = 1;         /* GGTT */
    pc.Address = address;
    pc.ImmediateData = data;

    uint32_t tmp[5] = {0};
    GFX7_PIPE_CONTROL_pack(NULL, tmp, &pc);
    for (unsigned int i = 0; i < total_dwords; ++i)
        w->buf[w->n++] = tmp[i];
    return 1;
}

static int emit_pipeline_flush(clear_writer *w)
{
    return pack_pipe_control(w, 4, true, false, true, 0, 0);
}

static int emit_pipeline_invalidate(clear_writer *w)
{
    /* ivb: stall before STATE_CACHE_INVALIDATE. */
    if (!pack_pipe_control(w, 5, true, false, false, 0, 0)) return 0;
    return pack_pipe_control(w, 5, false, true, false, 0, 0);
}

static int emit_state_base_address(clear_writer *w, uint32_t batch_gtt,
                                   uint32_t descriptors)
{
    if (w->n + 10u > w->cap) return 0;
    struct GFX7_STATE_BASE_ADDRESS sb = {0};
    sb.DWordLength = 8;
    sb._3DCommandSubOpcode = 1;
    sb._3DCommandOpcode = 1;
    sb.CommandSubType = 0;
    sb.CommandType = 3;

    sb.GeneralStateBaseAddressModifyEnable = true;
    sb.GeneralStateBaseAddress = batch_gtt;
    sb.SurfaceStateBaseAddressModifyEnable = true;
    sb.SurfaceStateBaseAddress = batch_gtt + descriptors;
    sb.DynamicStateBaseAddressModifyEnable = true;
    sb.DynamicStateBaseAddress = batch_gtt;
    sb.IndirectObjectBaseAddressModifyEnable = true;
    sb.IndirectObjectBaseAddress = batch_gtt;
    sb.InstructionBaseAddressModifyEnable = true;
    sb.InstructionBaseAddress = batch_gtt;

    /* Upper bounds: general/indirect 0 (unused), dynamic/instruction 1, exactly
     * like the reference batch. */
    sb.DynamicStateAccessUpperBoundModifyEnable = true;
    sb.InstructionAccessUpperBoundModifyEnable = true;

    GFX7_STATE_BASE_ADDRESS_pack(NULL, &w->buf[w->n], &sb);
    w->n += 10;
    return 1;
}

static int emit_vfe_state(clear_writer *w, uint32_t max_threads)
{
    if (w->n + 8u > w->cap) return 0;
    struct GFX7_MEDIA_VFE_STATE vfe = {0};
    vfe.DWordLength = 6;
    vfe.SubOpcode = 0;
    vfe.MediaCommandOpcode = 0;
    vfe.Pipeline = 2;              /* render */
    vfe.CommandType = 3;
    vfe.NumberofURBEntries = 1;
    vfe.MaximumNumberofThreads = max_threads - 1;

    GFX7_MEDIA_VFE_STATE_pack(NULL, &w->buf[w->n], &vfe);
    w->n += 8;
    return 1;
}

static int emit_descriptor_load(clear_writer *w, uint32_t descriptors)
{
    if (w->n + 4u > w->cap) return 0;
    struct GFX7_MEDIA_INTERFACE_DESCRIPTOR_LOAD idl = {0};
    idl.DWordLength = 2;
    idl.SubOpcode = 0;
    idl.MediaCommandOpcode = 0;
    idl.Pipeline = 2;             /* render */
    idl.CommandType = 3;
    idl.InterfaceDescriptorTotalLength = 8u * sizeof(uint32_t);
    idl.InterfaceDescriptorDataStartAddress = descriptors;

    GFX7_MEDIA_INTERFACE_DESCRIPTOR_LOAD_pack(NULL, &w->buf[w->n], &idl);
    w->n += 4;
    return 1;
}

static int emit_pipeline_select(clear_writer *w)
{
    if (w->n + 1u > w->cap) return 0;
    struct GFX7_PIPELINE_SELECT ps = {0};
    ps.PipelineSelection = 1;     /* Media */
    ps._3DCommandSubOpcode = 4;
    ps._3DCommandOpcode = 1;
    ps.CommandSubType = 1;
    ps.CommandType = 3;
    GFX7_PIPELINE_SELECT_pack(NULL, &w->buf[w->n], &ps);
    w->n++;
    return 1;
}

static int emit_media_object(clear_writer *w, unsigned int index)
{
    unsigned int x = (index % 16u) * 64u;
    unsigned int y = (index / 16u) * 16u;
    if (w->n + 9u > w->cap) return 0;

    struct GFX7_MEDIA_OBJECT m = {0};
    m.DWordLength = 7;             /* 9-dword packet - 2 */
    m.MediaCommandPipeline = 2;    /* render pipeline */
    m.MediaCommandOpcode = 1;      /* MEDIA_OBJECT */
    m.CommandType = 3;
    m.InterfaceDescriptorOffset = 0;

    /* Generated packer writes the fixed 6 dwords; the inline data block is
     * variable-length and follows. */
    GFX7_MEDIA_OBJECT_pack(NULL, &w->buf[w->n], &m);
    w->n += 6;
    PUT((y << 16) | x);            /* inline */
    PUT(0);
    PUT(CLEAR_GT3_INLINE_DATA_DELAYS);
    return 1;
}

uint32_t gen7_build_renderclear_batch(uint32_t *batch, uint32_t batch_gtt,
                                      unsigned int gt)
{
    if (!batch || !batch_gtt || (gt != 1 && gt != 2)) return 0;

    /* The reference zeroes the whole batch; only state/surface matter, but the
     * surface is later written by the clear kernel, so zero everything. */
    zero_dwords(batch, GEN7_CLEAR_BATCH_DWORDS);

    clear_state state = {
        .base = batch + CLEAR_STATE_START / sizeof(uint32_t),
        .used = 0,
        .cap = CLEAR_STATE_BYTES / sizeof(uint32_t),
        .start_bytes = CLEAR_STATE_START,
    };
    clear_writer cw = {
        .buf = batch,
        .n = 0,
        .cap = CLEAR_STATE_START / sizeof(uint32_t),
    };
    clear_writer *w = &cw;

    uint32_t descriptors = fill_interface_descriptor(&state, batch_gtt);
    if (!descriptors) return 0;

    if (!emit_pipeline_flush(w)) return 0;
    if (!emit_pipeline_invalidate(w)) return 0;

    PUT(GEN7_MI_LOAD_REGISTER_IMM(2));
    PUT(GEN7_CACHE_MODE_0);
    PUT(0xffff0000u | (gt == 1 ? GEN7_HIZ_RAW_STALL_OPT_DISABLE : 0u));
    PUT(GEN7_CACHE_MODE_1);
    PUT(0xffff0000u | GEN7_PIXEL_SUBSPAN_OPT_DISABLE);

    if (!emit_pipeline_invalidate(w)) return 0;
    if (!emit_pipeline_flush(w)) return 0;

    if (!emit_pipeline_invalidate(w)) return 0;
    if (!emit_pipeline_select(w)) return 0;
    PUT(GEN7_MI_NOOP_DW);
    if (!emit_pipeline_invalidate(w)) return 0;

    if (!emit_pipeline_flush(w)) return 0;
    if (!emit_state_base_address(w, batch_gtt, descriptors)) return 0;
    if (!emit_pipeline_invalidate(w)) return 0;

    uint32_t max_threads = (gt == 1) ? 36u : 128u;
    if (!emit_vfe_state(w, max_threads)) return 0;
    if (!emit_descriptor_load(w, descriptors)) return 0;

    for (uint32_t i = 0; i < max_threads; ++i)
        if (!emit_media_object(w, i)) return 0;

    PUT(GEN7_MI_BATCH_BUFFER_END);
    return cw.n;
}
