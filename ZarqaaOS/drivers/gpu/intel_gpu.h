#ifndef ZARQAA_INTEL_GPU_H
#define ZARQAA_INTEL_GPU_H

#include <stdint.h>
#include <stdbool.h>

/* Intel integrated graphics identity. This is a PCI-ID catalog, not a claim
 * that every listed platform has an enabled native 3D command backend. */
typedef enum intel_gpu_family {
    INTEL_GPU_FAMILY_UNKNOWN = 0,
    INTEL_GPU_FAMILY_SANDY_BRIDGE,
    INTEL_GPU_FAMILY_IVY_BRIDGE,
    INTEL_GPU_FAMILY_BAY_TRAIL,
    INTEL_GPU_FAMILY_HASWELL,
    INTEL_GPU_FAMILY_BROADWELL,
    INTEL_GPU_FAMILY_CHERRY_VIEW,
    INTEL_GPU_FAMILY_SKYLAKE,
    INTEL_GPU_FAMILY_KABY_LAKE,
    INTEL_GPU_FAMILY_APOLLO_LAKE,
    INTEL_GPU_FAMILY_GEMINI_LAKE,
    INTEL_GPU_FAMILY_COFFEE_LAKE,
    INTEL_GPU_FAMILY_ICE_LAKE,
    INTEL_GPU_FAMILY_TIGER_LAKE,
    INTEL_GPU_FAMILY_ROCKET_LAKE,
    INTEL_GPU_FAMILY_ALDER_LAKE,
    INTEL_GPU_FAMILY_RAPTOR_LAKE,
    INTEL_GPU_FAMILY_METEOR_LAKE,
    INTEL_GPU_FAMILY_ARROW_LAKE,
    INTEL_GPU_FAMILY_LUNAR_LAKE,
    INTEL_GPU_FAMILY_PANTHER_LAKE,
    INTEL_GPU_FAMILY_IRON_LAKE,
    INTEL_GPU_FAMILY_LEGACY_GEN4,
    INTEL_GPU_FAMILY_LEGACY_GEN3,
    INTEL_GPU_FAMILY_LEGACY_GEN2
} intel_gpu_family_t;

typedef struct intel_gpu_identity {
    uint16_t device_id;
    uint8_t generation;       /* Marketing/architecture generation: 3..12 */
    uint8_t generation_tenths;/* 7 = Gen12.7; 0 = integer generation */
    intel_gpu_family_t family;
    const char *family_name;
    const char *model_name;
} intel_gpu_identity_t;

/* Returns NULL for PCI IDs not in the reviewed catalog. */
const intel_gpu_identity_t *intel_gpu_lookup(uint16_t device_id);

/* The current legacy intel_gma backend only contains a Gen6-9 2D BLT path.
 * This function deliberately does NOT imply 3D render-engine support. */
bool intel_gpu_legacy_blt_candidate(const intel_gpu_identity_t *identity);

const char *intel_gpu_family_name(intel_gpu_family_t family);

#endif /* ZARQAA_INTEL_GPU_H */
