/*
 * Per-task 2D render state.
 *
 * The framebuffer render target, the base-target redirect and the gapi current
 * context / immediate flag used to be plain globals. Hosted apps draw from
 * their own kernel tasks, so every task that attaches gets a private copy;
 * all other tasks (the compositor included) share the "main" copy.
 */
#ifndef GUI_GFX_TLS_H
#define GUI_GFX_TLS_H

#include <stdint.h>
#include <stdbool.h>

struct gfx_tls {
    uint32_t *rt_buf;
    int rt_w, rt_h, rt_p;
    uint32_t *base_buf;
    int base_w, base_h, base_p;
    void *ctx;                  /* render_context_t * */
    bool immediate;
    /* App-host back-buffer redirect: a target equal to *redirect_front is
     * replaced by redirect_to (dimensions clamped to redirect_w/h). */
    uint32_t **redirect_front;
    uint32_t *redirect_to;
    int redirect_w, redirect_h;
};

extern struct gfx_tls g_gfx_main;
extern volatile int g_gfx_tls_count;
extern void *g_gfx_main_task;

struct gfx_tls *gfx_tls_lookup(void);
void gfx_tls_init(void);                    /* call once from the compositor task */
void gfx_tls_attach(struct gfx_tls *t);     /* bind t to the calling task */
void gfx_tls_detach(void);

static inline struct gfx_tls *gfx_tls_get(void) {
    if (__builtin_expect(g_gfx_tls_count == 0, 1)) return &g_gfx_main;
    return gfx_tls_lookup();
}

#endif
