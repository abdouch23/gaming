/*
 * Zarqaa OS 0.1 - Early boot screen (implementation)
 * Creator: Abdelhak Chabbi
 *
 * Shows the boot card (gui/zboot_card.c) and advances its progress bar as
 * init reaches each stage. Individual log lines go to the serial console.
 * Only requires fb_init() and a working heap (zpaint allocates masks).
 */

#include "kernel/early_boot_log.h"
#include "drivers/framebuffer.h"
#include "gui/zboot_card.h"
#include "zarqaa/string.h"

static bool blog_ready = false;
static int blog_pct = 0;

static const struct {
    const char *match;     /* substring of a BLOG_STEP header */
    int pct;
    const char *text;
} k_stages[] = {
    { "CPU & Core",     16, "Igniting visual core\xE2\x80\xA6" },
    { "Memory",         30, "Synchronizing compositing surfaces\xE2\x80\xA6" },
    { "Timer",          40, "Calibrating ambient geometry\xE2\x80\xA6" },
    { "Audio",          52, "Tuning ambient audio\xE2\x80\xA6" },
    { "PCI Device",     62, "Discovering devices\xE2\x80\xA6" },
    { "File System",    73, "Mounting personal workspace\xE2\x80\xA6" },
    { "Network",        86, "Waking the network\xE2\x80\xA6" },
};

void early_blog_init(void) {
    zboot_card_init();
    blog_pct = 0;
    blog_ready = true;
}

void early_blog(int level, const char *module, const char *msg) {
    if (!blog_ready) return;
    if (level == BLOG_FAIL || level == BLOG_WARN)
        kprintf("[boot] %s: %s\n", module ? module : "", msg);

    if (level == BLOG_FAIL) {
        zboot_card_set(blog_pct, msg, 1);
        return;
    }
    if (level == BLOG_STEP) {
        for (unsigned i = 0; i < sizeof(k_stages) / sizeof(k_stages[0]); i++) {
            if (strstr(msg, k_stages[i].match) && k_stages[i].pct > blog_pct) {
                blog_pct = k_stages[i].pct;
                zboot_card_set(blog_pct, k_stages[i].text, 0);
                return;
            }
        }
    } else if (module && strcmp(module, "TASK") == 0 && blog_pct < 94) {
        blog_pct = 94;
        zboot_card_set(blog_pct, "Loading Zarqaa window manager\xE2\x80\xA6", 0);
    } else if (strstr(msg, "Boot complete")) {
        blog_pct = 100;
        zboot_card_set(blog_pct, "Ready.", 0);
    }
}

void early_blog_ok(void) {}
void early_blog_fail(const char *reason) {
    if (reason) early_blog(BLOG_FAIL, "SYSTEM", reason);
}
void early_blog_sep(void) {}
void early_blog_flush(void) {}

void early_blog_finish(void) {
    blog_ready = false;
    zboot_card_end();
}
