#include "drivers/intel_media_decode.h"
#include "kernel/pci.h"
#include "zarqaa/string.h"
#include "../gpu/intel_gpu.h"

void intel_media_decoder_query(int target_generation, intel_media_decoder_info_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->state = INTEL_MEDIA_DECODER_NONE;
    out->device_name = "No Intel GPU";
    out->status_text = "No Intel display device detected";

    const pci_device_t *devices = pci_get_devices();
    uint32_t count = pci_get_device_count();
    for (uint32_t i = 0; i < count; ++i) {
        const pci_device_t *dev = &devices[i];
        if (dev->vendor_id != 0x8086u || dev->class_code != 0x03u) continue;
        const intel_gpu_identity_t *identity = intel_gpu_lookup(dev->device_id);
        if (!identity) continue;
        if (target_generation && identity->generation != (uint8_t)target_generation) continue;

        out->device_found = true;
        out->vendor_id = dev->vendor_id;
        out->device_id = dev->device_id;
        out->generation = identity->generation;
        out->generation_tenths = identity->generation_tenths;
        out->device_name = identity->model_name;

        /* Ivy Bridge Gen7 exposes Intel's fixed-function H.264 decode engine.
         * Detection is not enablement: Zarqaa has not yet implemented the
         * Gen7 MFX/VDBox command buffers, context state, fences and reset path. */
        out->h264_fixed_function_capable =
            identity->family == INTEL_GPU_FAMILY_IVY_BRIDGE && identity->generation == 7u;
        out->command_submission_ready = false;
        if (out->h264_fixed_function_capable) {
            out->state = INTEL_MEDIA_DECODER_CAPABLE_BACKEND_PENDING;
            out->status_text = "H.264 hardware exists; Gen7 media command backend pending";
        } else {
            out->state = INTEL_MEDIA_DECODER_NONE;
            out->status_text = "Intel GPU detected; no matching native H.264 backend";
        }
        return;
    }
}

bool intel_media_decoder_is_ready(void) {
    /* Deliberately false until an actual command-submit + completion path exists. */
    return false;
}
