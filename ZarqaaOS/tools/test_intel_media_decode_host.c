#include <stdio.h>
#include <string.h>
#include "kernel/pci.h"
#include "drivers/intel_media_decode.h"

static pci_device_t g_devices[2];
static uint32_t g_device_count;

const pci_device_t *pci_get_devices(void) { return g_devices; }
uint32_t pci_get_device_count(void) { return g_device_count; }

int main(void) {
    intel_media_decoder_info_t info;
    memset(g_devices, 0, sizeof(g_devices));
    g_devices[0].vendor_id = 0x8086;
    g_devices[0].device_id = 0x0162; /* Ivy Bridge HD Graphics 4000 */
    g_devices[0].class_code = 0x03;
    g_device_count = 1;

    intel_media_decoder_query(7, &info);
    if (!info.device_found || !info.h264_fixed_function_capable ||
        info.command_submission_ready || info.state != INTEL_MEDIA_DECODER_CAPABLE_BACKEND_PENDING ||
        intel_media_decoder_is_ready()) {
        fprintf(stderr, "FAIL: HD 4000 must report silicon capability, but not a ready backend\n");
        return 1;
    }

    intel_media_decoder_query(8, &info);
    if (info.device_found) {
        fprintf(stderr, "FAIL: target-generation filter accepted Gen7 as Gen8\n");
        return 1;
    }

    g_devices[0].device_id = 0x0412; /* Haswell HD 4600, not this Gen7 Ivy backend. */
    intel_media_decoder_query(7, &info);
    if (!info.device_found || info.h264_fixed_function_capable || info.command_submission_ready) {
        fprintf(stderr, "FAIL: unrelated Gen7 family was incorrectly marked as Ivy Bridge backend\n");
        return 1;
    }

    printf("PASS: Intel HD 4000 H.264 silicon capability is distinct from driver readiness\n");
    return 0;
}
