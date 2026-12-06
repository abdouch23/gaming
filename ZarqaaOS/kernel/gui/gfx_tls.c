#include "gui/gfx_tls.h"
#include "kernel/cpu_local.h"
#include "kernel/spinlock.h"

#define GFX_TLS_MAX 64

struct gfx_tls g_gfx_main;
volatile int g_gfx_tls_count;
void *g_gfx_main_task;

static struct { void *task; struct gfx_tls *tls; } g_slots[GFX_TLS_MAX];
static spinlock_t g_lock = SPINLOCK_INIT;

void gfx_tls_init(void) {
    g_gfx_main_task = current_task();
}

struct gfx_tls *gfx_tls_lookup(void) {
    void *t = current_task();
    if (t == g_gfx_main_task) return &g_gfx_main;
    for (int i = 0; i < GFX_TLS_MAX; i++)
        if (g_slots[i].task == t) return g_slots[i].tls;
    return &g_gfx_main;
}

void gfx_tls_attach(struct gfx_tls *t) {
    void *me = current_task();
    uint64_t f = spin_lock_irqsave(&g_lock);
    for (int i = 0; i < GFX_TLS_MAX; i++) {
        if (!g_slots[i].task) {
            g_slots[i].tls = t;
            __sync_synchronize();
            g_slots[i].task = me;
            g_gfx_tls_count++;
            break;
        }
    }
    spin_unlock_irqrestore(&g_lock, f);
}

void gfx_tls_detach(void) {
    void *me = current_task();
    uint64_t f = spin_lock_irqsave(&g_lock);
    for (int i = 0; i < GFX_TLS_MAX; i++) {
        if (g_slots[i].task == me) {
            g_slots[i].task = 0;
            g_gfx_tls_count--;
            break;
        }
    }
    spin_unlock_irqrestore(&g_lock, f);
}
