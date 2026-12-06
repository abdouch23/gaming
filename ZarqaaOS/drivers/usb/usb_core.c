#include "drivers/usb/usb.h"
#include "kernel/early_boot_log.h"

void usb_core_init(void) {
    early_blog(BLOG_INFO, "USB", "USB core bootstrap");
    early_blog(BLOG_INFO, "USB", "Host-controller enumeration is handled by xHCI");
    early_blog(BLOG_INFO, "USB", "Class support currently: HID keyboard and pointer devices");
    early_blog(BLOG_WARN, "USB", "External hubs and non-HID USB classes are not implemented yet");
}
