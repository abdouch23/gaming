#ifndef DRIVERS_INTEL_MEDIA_DECODE_H
#define DRIVERS_INTEL_MEDIA_DECODE_H

#include "zarqaa/types.h"

typedef enum {
    INTEL_MEDIA_DECODER_NONE = 0,
    INTEL_MEDIA_DECODER_CAPABLE_BACKEND_PENDING = 1,
    INTEL_MEDIA_DECODER_READY = 2
} intel_media_decoder_state_t;

typedef struct {
    bool device_found;
    bool h264_fixed_function_capable;
    bool command_submission_ready;
    uint16_t vendor_id;
    uint16_t device_id;
    uint8_t generation;
    uint8_t generation_tenths;
    intel_media_decoder_state_t state;
    const char *device_name;
    const char *status_text;
} intel_media_decoder_info_t;

/* Reports hardware capability separately from an operational decoder backend.
 * Current ZarqaaOS has no Gen7 MFX/VDBox command-submission path, so READY is
 * never reported until that backend is implemented and validated. */
void intel_media_decoder_query(int target_generation, intel_media_decoder_info_t *out);
bool intel_media_decoder_is_ready(void);

#endif
