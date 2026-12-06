/*
 * ZarqaaOS - minimal Gen7 3D state batch.
 *
 * Stages (for hardware bring-up):
 *   0: PIPELINE_SELECT(3D) + STATE_BASE_ADDRESS
 *   1: + 3DSTATE_VS
 *   2: + 3DSTATE_PS + binding-table pointer
 *   3: + 3DSTATE_DRAWING_RECTANGLE (full state batch, still no 3DPRIMITIVE)
 *
 * Uses the generated Mesa GenXML packers (MIT). The shader kernels are the
 * assembled binaries from gen7_3d_shaders.h; the render target SURFACE_STATE
 * lives at offset 0 of the state page and binding-table entry 0 points to it.
 */
#include "gen7_3d_state.h"
#include "gen70_pack.h"

#define GEN7_PIPELINE_SELECT_3D 0x69040000u

static uint32_t *emit_sba(uint32_t *cs, uint32_t state_gtt)
{
    struct GFX7_STATE_BASE_ADDRESS sba = {
        GFX7_STATE_BASE_ADDRESS_header,
        .GeneralStateBaseAddressModifyEnable = true,
        .GeneralStateBaseAddress = 0,
        .SurfaceStateBaseAddressModifyEnable = true,
        .SurfaceStateBaseAddress = state_gtt,
        .DynamicStateBaseAddressModifyEnable = true,
        .DynamicStateBaseAddress = state_gtt,
        .IndirectObjectBaseAddressModifyEnable = true,
        .IndirectObjectBaseAddress = 0,
        .InstructionBaseAddressModifyEnable = true,
        .InstructionBaseAddress = 0,
        .GeneralStateAccessUpperBoundModifyEnable = true,
        .GeneralStateAccessUpperBound = 0xFFFFF000u,
        .DynamicStateAccessUpperBoundModifyEnable = true,
        .DynamicStateAccessUpperBound = 0xFFFFF000u,
        .IndirectObjectAccessUpperBoundModifyEnable = true,
        .IndirectObjectAccessUpperBound = 0xFFFFF000u,
        .InstructionAccessUpperBoundModifyEnable = true,
        .InstructionAccessUpperBound = 0xFFFFF000u,
    };
    GFX7_STATE_BASE_ADDRESS_pack(NULL, cs, &sba);
    return cs + GFX7_STATE_BASE_ADDRESS_length;
}

static uint32_t *emit_vs(uint32_t *cs, uint32_t vs_gtt)
{
    struct GFX7_3DSTATE_VS vs = {
        GFX7_3DSTATE_VS_header,
        .KernelStartPointer = vs_gtt,
        .Enable = true,
        .MaximumNumberofThreads = 31,
        .VertexURBEntryReadOffset = 0,
        .VertexURBEntryReadLength = 1,
        .DispatchGRFStartRegisterForURBData = 0,
    };
    GFX7_3DSTATE_VS_pack(NULL, cs, &vs);
    return cs + GFX7_3DSTATE_VS_length;
}

static uint32_t *emit_ps(uint32_t *cs, uint32_t ps_gtt)
{
    struct GFX7_3DSTATE_PS ps = {
        GFX7_3DSTATE_PS_header,
        .KernelStartPointer0 = ps_gtt,
        .BindingTableEntryCount = 1,
        .SamplerCount = 0,
        .MaximumNumberofThreads = 31,
        ._16PixelDispatchEnable = true,
        .DispatchGRFStartRegisterForConstantSetupData0 = 0,
        .DispatchGRFStartRegisterForConstantSetupData1 = 0,
        .DispatchGRFStartRegisterForConstantSetupData2 = 0,
    };
    GFX7_3DSTATE_PS_pack(NULL, cs, &ps);
    return cs + GFX7_3DSTATE_PS_length;
}

static uint32_t *emit_bt(uint32_t *cs, uint32_t state_gtt)
{
    (void)state_gtt;
    struct GFX7_3DSTATE_BINDING_TABLE_POINTERS_PS bt = {
        GFX7_3DSTATE_BINDING_TABLE_POINTERS_PS_header,
        /* Byte offset relative to SurfaceStateBaseAddress (32, matching the
         * binding table at GEN7_TRI_BINDING_OFF). */
        .PointertoPSBindingTable = 32,
    };
    GFX7_3DSTATE_BINDING_TABLE_POINTERS_PS_pack(NULL, cs, &bt);
    return cs + GFX7_3DSTATE_BINDING_TABLE_POINTERS_PS_length;
}

static uint32_t *emit_rect(uint32_t *cs, uint32_t w, uint32_t h)
{
    *cs++ = 0x79000002u;                 /* 3DSTATE_DRAWING_RECTANGLE */
    *cs++ = 0x00000000u;                 /* XMin=0, YMin=0 */
    *cs++ = ((h - 1) & 0xFFFFu) << 16 |
            ((w - 1) & 0xFFFFu);         /* XMax, YMax */
    *cs++ = 0x00000000u;                 /* origin 0,0 */
    return cs;
}

uint32_t gen7_build_3d_state_stage(uint32_t *cs, uint32_t vs_gtt,
                                   uint32_t ps_gtt, uint32_t state_gtt,
                                   unsigned stage)
{
    uint32_t *start = cs;

    *cs++ = GEN7_PIPELINE_SELECT_3D;
    cs = emit_sba(cs, state_gtt);

    if (stage >= 1)
        cs = emit_vs(cs, vs_gtt);
    if (stage >= 2) {
        cs = emit_ps(cs, ps_gtt);
        cs = emit_bt(cs, state_gtt);
    }
    if (stage >= 3)
        cs = emit_rect(cs, 256, 256);

    *cs++ = 0x05000000u; /* MI_BATCH_BUFFER_END */
    return (uint32_t)(cs - start);
}

uint32_t gen7_build_3d_state(uint32_t *cs, uint32_t vs_gtt, uint32_t ps_gtt,
                             uint32_t state_gtt)
{
    return gen7_build_3d_state_stage(cs, vs_gtt, ps_gtt, state_gtt, 3);
}

/* ------------------------------------------------------------------ *
 * Full triangle pipeline
 *
 * The layout below is a port of the known-good Gen7 render-copy batch from
 * intel-gpu-tools (lib/rendercopy_gen7.c, MIT): pass-through VS (no kernel),
 * a PS that writes binding 0, screen-space vertex coordinates (viewport
 * transform disabled), and a 3DPRIMITIVE TRILIST.
 *
 * State object offsets inside the 4 KiB state page (all pointers in the
 * command stream are offsets relative to the surface-state base):
 *   0x000 SURFACE_STATE (render target)
 *   0x020 binding table (entry 0 -> surface at 0x000)
 *   0x040 BLEND_STATE
 *   0x060 CC_VIEWPORT
 *   0x080 SF_CLIP_VIEWPORT
 *   0x0C0 COLOR_CALC_STATE
 *   0x100 sampler state (unused by the constant-white PS)
 *   0x140 vertex buffer (3 x int16 x,y,s,t)
 * ------------------------------------------------------------------ */

#define GEN7_TRI_SURFACE_OFF   0x000u
#define GEN7_TRI_BINDING_OFF   0x020u
#define GEN7_TRI_BLEND_OFF     0x040u
#define GEN7_TRI_CC_VIEW_OFF   0x060u
#define GEN7_TRI_SF_CLIP_OFF   0x080u
#define GEN7_TRI_CC_STATE_OFF  0x0C0u
#define GEN7_TRI_SAMPLER_OFF   0x100u
#define GEN7_TRI_VERTEX_OFF    0x140u

/* 3D commands (DWordLength is total dwords - 2). */
#define GEN7_CMD_MULTISAMPLE        0x790D0002u /* 4 dwords */
#define GEN7_CMD_SAMPLE_MASK        0x78180000u /* 2 dwords */
#define GEN7_CMD_PC_ALLOC_PS        0x79160000u /* 2 dwords */
#define GEN7_CMD_URB_VS             0x78300000u
#define GEN7_CMD_URB_HS             0x78310000u
#define GEN7_CMD_URB_DS             0x78320000u
#define GEN7_CMD_URB_GS             0x78330000u
#define GEN7_CMD_VS                 0x78100004u /* 6 dwords */
#define GEN7_CMD_HS                 0x781B0005u /* 7 dwords */
#define GEN7_CMD_TE                 0x781C0002u /* 4 dwords */
#define GEN7_CMD_DS                 0x781D0004u /* 6 dwords */
#define GEN7_CMD_GS                 0x78110005u /* 7 dwords */
#define GEN7_CMD_CLIP               0x78120002u /* 4 dwords */
#define GEN7_CMD_VP_SF_CLIP         0x78210000u
#define GEN7_CMD_SF                 0x78130005u /* 7 dwords */
#define GEN7_CMD_WM                 0x78140001u /* 3 dwords */
#define GEN7_CMD_STREAMOUT          0x781E0001u /* 3 dwords */
#define GEN7_CMD_DEPTH_BUFFER       0x78050005u /* 7 dwords */
#define GEN7_CMD_CLEAR_PARAMS       0x78040001u /* 3 dwords */
#define GEN7_CMD_BLEND_PTR          0x78240000u
#define GEN7_CMD_VP_CC              0x78230000u
#define GEN7_CMD_CC_STATE_PTR       0x780E0000u
#define GEN7_CMD_SAMPLER_PS         0x782F0000u
#define GEN7_CMD_SBE                0x781F000Cu /* 14 dwords */
#define GEN7_CMD_PS                 0x78200006u /* 8 dwords */
#define GEN7_CMD_VERTEX_ELEMENTS    0x78090005u /* 7 dwords */
#define GEN7_CMD_VERTEX_BUFFERS     0x78080003u /* 5 dwords */
#define GEN7_CMD_BINDING_TABLE_PS   0x782A0000u
#define GEN7_CMD_DRAWING_RECT       0x79000002u /* 4 dwords */
#define GEN7_CMD_3DPRIMITIVE        0x7B000005u /* 7 dwords */

#define GEN7_VFCOMP_STORE_SRC  1u
#define GEN7_VFCOMP_STORE_0    2u
#define GEN7_VFCOMP_STORE_1_FLT 3u
#define GEN7_SURFACEFORMAT_R16G16_SSCALED 0x0F6u
#define GEN7_SURFACEFORMAT_R32G32B32A32_FLOAT 0x000u

static uint32_t *emit_multisample(uint32_t *cs)
{
    *cs++ = GEN7_CMD_MULTISAMPLE;
    *cs++ = 0; /* 1 sample, pixel centre */
    *cs++ = 0;
    *cs++ = 0;
    *cs++ = GEN7_CMD_SAMPLE_MASK;
    *cs++ = 1;
    return cs;
}

static uint32_t *emit_urb(uint32_t *cs)
{
    *cs++ = GEN7_CMD_PC_ALLOC_PS;
    *cs++ = 8; /* 8 KiB push constants */
    *cs++ = GEN7_CMD_URB_VS;
    *cs++ = (64u << 0) | (1u << 16) | (1u << 25);
    *cs++ = GEN7_CMD_URB_HS;
    *cs++ = (0u << 16) | (2u << 25);
    *cs++ = GEN7_CMD_URB_DS;
    *cs++ = (0u << 16) | (2u << 25);
    *cs++ = GEN7_CMD_URB_GS;
    *cs++ = (0u << 16) | (1u << 25);
    return cs;
}

static uint32_t *emit_null_shaders(uint32_t *cs)
{
    /* VS: disabled kernel -> hardware pass-through vertex fetch. */
    *cs++ = GEN7_CMD_VS;
    for (int i = 0; i < 5; i++) *cs++ = 0;
    /* HS/TE/DS/GS: null. */
    *cs++ = GEN7_CMD_HS;
    for (int i = 0; i < 6; i++) *cs++ = 0;
    *cs++ = GEN7_CMD_TE;
    for (int i = 0; i < 3; i++) *cs++ = 0;
    *cs++ = GEN7_CMD_DS;
    for (int i = 0; i < 5; i++) *cs++ = 0;
    *cs++ = GEN7_CMD_GS;
    for (int i = 0; i < 6; i++) *cs++ = 0;
    return cs;
}

static uint32_t *emit_clip_sf_wm(uint32_t *cs, uint32_t state_gtt)
{
    (void)state_gtt;
    *cs++ = GEN7_CMD_CLIP;
    *cs++ = 0;
    *cs++ = 0; /* clip disabled */
    *cs++ = 0;

    *cs++ = GEN7_CMD_VP_SF_CLIP;
    /* Viewport transform is disabled in SF; the pointer is never dereferenced
     * by the hardware (rendercopy_gen7.c programs 0 here as well). */
    *cs++ = 0;

    *cs++ = GEN7_CMD_SF;
    *cs++ = 0; /* CW, no viewport transform, solid fill */
    *cs++ = (1u << 29); /* cull none */
    *cs++ = (2u << 25); /* trifan provoking vertex 2 */
    *cs++ = 0;
    *cs++ = 0;
    *cs++ = 0;

    *cs++ = GEN7_CMD_WM;
    *cs++ = (1u << 29) | (1u << 11); /* dispatch enable, perspective pixel */
    *cs++ = 0;
    return cs;
}

static uint32_t *emit_depth_cc(uint32_t *cs)
{
    *cs++ = GEN7_CMD_STREAMOUT;
    *cs++ = 0;
    *cs++ = 0;

    *cs++ = GEN7_CMD_DEPTH_BUFFER;
    *cs++ = (7u << 29) | (1u << 18); /* NULL surface, D32_FLOAT */
    for (int i = 0; i < 5; i++) *cs++ = 0;

    *cs++ = GEN7_CMD_CLEAR_PARAMS;
    *cs++ = 0;
    *cs++ = 0;

    /* All state pointers are byte offsets relative to the base address that
     * STATE_BASE_ADDRESS programmed (DynamicStateBaseAddress = state_gtt).
     * BLEND_STATE and CC_STATE pointers have bit 0 as "must be one". */
    *cs++ = GEN7_CMD_BLEND_PTR;
    *cs++ = GEN7_TRI_BLEND_OFF | 1u;

    *cs++ = GEN7_CMD_VP_CC;
    *cs++ = GEN7_TRI_CC_VIEW_OFF;

    *cs++ = GEN7_CMD_CC_STATE_PTR;
    *cs++ = GEN7_TRI_CC_STATE_OFF | 1u;

    *cs++ = GEN7_CMD_SAMPLER_PS;
    *cs++ = GEN7_TRI_SAMPLER_OFF;
    return cs;
}

static uint32_t *emit_sbe_ps(uint32_t *cs, uint32_t ps_gtt, int hsw)
{
    *cs++ = GEN7_CMD_SBE;
    *cs++ = (1u << 22) | (1u << 11) | (1u << 4); /* 1 output, read len/off 1 */
    for (int i = 0; i < 12; i++) *cs++ = 0;

    /* Haswell moves the thread-count field to bit 23 and adds a sample-mask
     * field at bit 12; Ivy Bridge keeps the 8-bit field at bit 24. This mirrors
     * the HSW/IVB split in rendercopy_gen7.c. */
    uint32_t threads = hsw ? ((40u << 23) | (1u << 12)) : (40u << 24);

    *cs++ = GEN7_CMD_PS;
    *cs++ = ps_gtt & ~0x3Fu;             /* KernelStartPointer0, 64B aligned */
    *cs++ = (1u << 18);                  /* 1 binding-table entry, 0 samplers */
    *cs++ = 0;                           /* scratch */
    *cs++ = threads | (1u << 10) | (1u << 1); /* attributes, 16px dispatch */
    *cs++ = (6u << 16);                  /* dispatch GRF start for attributes */
    *cs++ = 0;
    *cs++ = 0;
    return cs;
}

static uint32_t *emit_vertices(uint32_t *cs, uint32_t state_gtt, uint32_t nverts)
{
    (void)nverts;
    *cs++ = GEN7_CMD_VERTEX_ELEMENTS;
    /* Element 0: VUE header slot, all components stored as zero. */
    *cs++ = (1u << 25) | (GEN7_SURFACEFORMAT_R32G32B32A32_FLOAT << 16);
    *cs++ = (GEN7_VFCOMP_STORE_0 << 28) | (GEN7_VFCOMP_STORE_0 << 24) |
            (GEN7_VFCOMP_STORE_0 << 20) | (GEN7_VFCOMP_STORE_0 << 16);
    /* Element 1: position x,y (screen space). */
    *cs++ = (1u << 25) | (GEN7_SURFACEFORMAT_R16G16_SSCALED << 16) | 0u;
    *cs++ = (GEN7_VFCOMP_STORE_SRC << 28) | (GEN7_VFCOMP_STORE_SRC << 24) |
            (GEN7_VFCOMP_STORE_0 << 20) | (GEN7_VFCOMP_STORE_1_FLT << 16);
    /* Element 2: s,t (unused by the white PS). */
    *cs++ = (1u << 25) | (GEN7_SURFACEFORMAT_R16G16_SSCALED << 16) | 4u;
    *cs++ = (GEN7_VFCOMP_STORE_SRC << 28) | (GEN7_VFCOMP_STORE_SRC << 24) |
            (GEN7_VFCOMP_STORE_0 << 20) | (GEN7_VFCOMP_STORE_1_FLT << 16);

    *cs++ = GEN7_CMD_VERTEX_BUFFERS;
    *cs++ = (0u << 26) | (1u << 14) | (4u * 2u); /* index 0, pitch 8 */
    *cs++ = state_gtt + GEN7_TRI_VERTEX_OFF;
    *cs++ = 0xFFFFFFFFu; /* end address: unbounded */
    *cs++ = 0;           /* instance step rate */
    return cs;
}

void gen7_fill_3d_state(uint32_t *state, uint32_t target_gtt,
                        uint32_t target_pitch, uint32_t target_w,
                        uint32_t target_h, int hsw)
{
    for (uint32_t i = 0; i < 1024; i++)
        state[i] = 0;

    /* Render-target SURFACE_STATE. */
    state[0] = (1u << 29) | (0x0C0u << 18) | (1u << 8); /* 2D BGRA R/W */
    state[1] = target_gtt;
    state[2] = ((target_h - 1) << 16) | (target_w - 1);
    state[3] = (target_pitch - 1) & 0x3FFFFu;
    state[4] = 0;
    state[5] = 0;
    state[6] = 0;
    /* On Haswell the channel swizzle must be programmed explicitly. */
    state[7] = hsw ? ((7u << 16) | (6u << 19) | (5u << 22) | (4u << 25)) : 0;

    /* PS binding table entry 0 -> SURFACE_STATE at offset 0. */
    state[GEN7_TRI_BINDING_OFF / 4] = 0;

    /* BLEND_STATE: blending disabled; factors match rendercopy (dst ZERO,
     * src ONE, ADD) with pre/post clamp enabled. */
    uint32_t *blend = &state[GEN7_TRI_BLEND_OFF / 4];
    blend[0] = 0x11u | (1u << 5);
    blend[1] = (1u << 0) | (1u << 1);

    /* CC_VIEWPORT: wide depth range so clamp never rejects rasterised pixels
     * (the depth buffer is NULL and the depth test is disabled). */
    uint32_t *ccv = &state[GEN7_TRI_CC_VIEW_OFF / 4];
    ccv[0] = 0xF99A130Cu; /* -1e35f */
    ccv[1] = 0x799A130Cu; /* +1e35f */

    /* SF_CLIP_VIEWPORT: identity matrix + wide guardbands. */
    uint32_t *vp = &state[GEN7_TRI_SF_CLIP_OFF / 4];
    vp[0] = 0x3F800000u;
    vp[1] = 0x3F800000u;
    vp[2] = 0x3F800000u;
    vp[3] = 0;
    vp[4] = 0;
    vp[5] = 0;
    vp[6] = 0;
    vp[7] = 0;
    vp[8] = 0xF99A130Cu;  /* -1e35 */
    vp[9] = 0x799A130Cu;  /* +1e35 */
    vp[10] = 0xF99A130Cu;
    vp[11] = 0x799A130Cu;

    /* COLOR_CALC_STATE: alpha test off, black blend constants. */
    uint32_t *cc = &state[GEN7_TRI_CC_STATE_OFF / 4];
    for (int i = 0; i < 6; i++) cc[i] = 0;

    /* Sampler slot (unused with a constant-white PS). */
    uint32_t *samp = &state[GEN7_TRI_SAMPLER_OFF / 4];
    for (int i = 0; i < 4; i++) samp[i] = 0;

    /* Default triangle in screen coordinates: top, bottom-left, bottom-right. */
    int16_t *vb = (int16_t *)&state[GEN7_TRI_VERTEX_OFF / 4];
    static const int16_t tri[12] = {
        128, 32,  0, 0,
        32,  224, 0, 0,
        224, 224, 0, 0,
    };
    for (int i = 0; i < 12; i++) vb[i] = tri[i];
}

/* sin(i * 2*pi / 96) in Q8, i.e. scaled by 256. cos(i) = sin(i + 24).
 * Kernel code runs without FPU state, so the animation uses this table. */
static const int16_t gen7_sin_q8[96] = {
    0, 17, 33, 50, 66, 82, 98, 113, 128, 142, 156, 169,
    181, 192, 203, 213, 222, 230, 237, 242, 247, 251, 254, 255,
    256, 255, 254, 251, 247, 242, 237, 230, 222, 213, 203, 192,
    181, 169, 156, 142, 128, 113, 98, 82, 66, 50, 33, 17,
    0, -17, -33, -50, -66, -82, -98, -113, -128, -142, -156, -169,
    -181, -192, -203, -213, -222, -230, -237, -242, -247, -251, -254, -255,
    -256, -255, -254, -251, -247, -242, -237, -230, -222, -213, -203, -192,
    -181, -169, -156, -142, -128, -113, -98, -82, -66, -50, -33, -17,
};

#define GEN7_SPIN_CENTER 128
#define GEN7_SPIN_RADIUS 80

void gen7_spin_vertices(uint32_t *state, uint32_t frame)
{
    int16_t *vb = (int16_t *)&state[GEN7_TRI_VERTEX_OFF / 4];
    for (uint32_t j = 0; j < 3; j++) {
        /* 120 degrees = 32 steps of 3.75 degrees. Two steps per frame. */
        uint32_t idx = (frame * 2u + j * 32u) % 96u;
        int c = gen7_sin_q8[(idx + 24u) % 96u];
        int s = gen7_sin_q8[idx];
        vb[j * 4 + 0] = (int16_t)(GEN7_SPIN_CENTER + ((GEN7_SPIN_RADIUS * c) >> 8));
        vb[j * 4 + 1] = (int16_t)(GEN7_SPIN_CENTER + ((GEN7_SPIN_RADIUS * s) >> 8));
        vb[j * 4 + 2] = 0;
        vb[j * 4 + 3] = 0;
    }
}

uint32_t gen7_build_3d_triangle(uint32_t *cs, uint32_t state_gtt,
                                uint32_t ps_gtt, uint32_t target_w,
                                uint32_t target_h, int hsw)
{
    uint32_t *start = cs;

    *cs++ = GEN7_PIPELINE_SELECT_3D;
    cs = emit_sba(cs, state_gtt);
    cs = emit_multisample(cs);
    cs = emit_urb(cs);
    cs = emit_null_shaders(cs);
    cs = emit_clip_sf_wm(cs, state_gtt);
    cs = emit_depth_cc(cs);
    cs = emit_sbe_ps(cs, ps_gtt, hsw);
    cs = emit_vertices(cs, state_gtt, 3);

    *cs++ = GEN7_CMD_BINDING_TABLE_PS;
    *cs++ = GEN7_TRI_BINDING_OFF;

    *cs++ = GEN7_CMD_DRAWING_RECT;
    *cs++ = 0;
    *cs++ = ((target_h - 1) << 16) | (target_w - 1);
    *cs++ = 0;

    *cs++ = GEN7_CMD_3DPRIMITIVE;
    *cs++ = 4u; /* _3DPRIM_TRILIST, sequential */
    *cs++ = 3u; /* vertex count */
    *cs++ = 0;  /* start vertex */
    *cs++ = 1;  /* instance count */
    *cs++ = 0;  /* start instance */
    *cs++ = 0;  /* base vertex */

    *cs++ = 0x05000000u; /* MI_BATCH_BUFFER_END */
    return (uint32_t)(cs - start);
}
