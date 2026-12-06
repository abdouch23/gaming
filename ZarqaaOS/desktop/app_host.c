/*
 * ZarqaaOS app host: per-app kernel tasks behind callback trampolines.
 *
 * Threads
 *   compositor task : calls the trampolines (never blocks on an app)
 *   app task        : runs the real on_tick/on_draw/on_mouse/on_key/on_resize
 *
 * Buffers (all window-sized, XRGB)
 *   front = win->content_buffer   owned by the compositor
 *   pub   = h->pub                latest finished frame, written by the app
 *   back  = h->back               persistent app drawing surface
 * The app draws into back, copies it to pub under h->flock and sets
 * frame_ready. The compositor try-locks flock and swaps the front and pub
 * pointers (O(1)); if the app is mid-publish it retries next frame.
 *
 * Input is queued per app (mouse moves coalesced) and executed on the app
 * task. wm_* calls an app makes from its task are deferred to the compositor
 * via app_host_defer(). Watchdog: an app that stops looping while it has
 * pending work for AH_HUNG_MS gets a "not responding" panel (Wait / Force
 * Quit). A CPU exception inside an app task turns into "quit unexpectedly".
 *
 * Compile with -DZARQAA_APPHOST_INLINE to disable hosting entirely.
 */

#include "desktop/app_host.h"
#include "desktop/window_manager.h"
#include "desktop/desktop.h"
#include "drivers/framebuffer.h"
#include "drivers/pit.h"
#include "drivers/usb/usb_hid.h"
#include "gui/dirty_rect.h"
#include "gui/gfx_tls.h"
#include "gui/ztext.h"
#include "gui/zpaint.h"
#include "gui/zicons.h"
#include "graphics/graphics_api.h"
#include "graphics/render_queue.h"
#include "kernel/cpu_local.h"
#include "kernel/heap.h"
#include "kernel/idt.h"
#include "kernel/scheduler.h"
#include "kernel/spinlock.h"
#include "zarqaa/string.h"
#include <stddef.h>

/* Kernel API v1 (kevent, QoS, heartbeat) when the tree provides it; otherwise
 * the host polls with task_yield(). */
#if __has_include("kernel/sync.h") && !defined(ZARQAA_APPHOST_NO_KAPI)
#include "kernel/sync.h"
#define AH_KAPI 1
#endif

#define AH_MAX_HOSTS   MAX_WINDOWS
#define AH_QLEN        96
#define AH_HUNG_MS     3000
#define AH_WAIT_GRACE  8000
#define AH_PUMP_MS     40
#define AH_SPIN_MS     70

enum ah_state { AH_LOADING = 0, AH_RUNNING, AH_HUNG, AH_CRASHED };
enum ah_msg_type { AH_MSG_MOUSE = 1, AH_MSG_KEY, AH_MSG_HANG };

struct ah_msg {
    uint8_t type;
    uint8_t sc;
    char key;
    bool l, r;
    int x, y;
};

struct app_host {
    bool used;
    struct window *win;
    int win_id;
    int app_id;
    int task_id;
    volatile int state;
    volatile bool stop;
    volatile bool exited;

    void (*r_draw)(struct window *);
    void (*r_tick)(struct window *);
    void (*r_mouse)(struct window *, int, int, bool, bool);
    void (*r_key)(struct window *, char, uint8_t);
    void (*r_resize)(struct window *, int, int);

    spinlock_t qlock;
    struct ah_msg q[AH_QLEN];
    int qh, qt;
    volatile bool tick_req, draw_req, resize_req;

    spinlock_t flock;
    uint32_t *back, *pub, *snap;
    int bw, bh;
    volatile bool frame_ready, has_frame;
    int pd_x, pd_y, pd_w, pd_h;     /* dirty hint travelling with pub (w==0: none) */
    int ad_x, ad_y, ad_w, ad_h;     /* dirty hint accumulated by the app task */
    bool in_draw;
    bool seen_focus;
    uint32_t cb_seq;
    uint32_t st_draw, st_deliver, st_tick, st_input;

    volatile uint64_t beat;
    uint64_t wait_until;
    uint64_t spin_ms;
    int ov_hover;                   /* 0 none, 1 Wait, 2 Force Quit/Close */
    bool ov_down;
    int qos_applied;
    char fault_text[48];

#ifdef AH_KAPI
    kevent_t ev;
#endif
    struct gfx_tls tls;
};

static struct app_host g_hosts[AH_MAX_HOSTS];
static int g_host_count;

static struct { void (*fn)(void *); void *arg; } g_defer[32];
static int g_defer_n;
static spinlock_t g_defer_lock = SPINLOCK_INIT;
static volatile bool g_pumping;
static uint64_t g_last_pump;
static volatile int g_ready;

static inline uint64_t ah_now(void) { return pit_get_ticks(); }

static inline void ah_wake(struct app_host *h) {
#ifdef AH_KAPI
    kevent_signal(&h->ev);
#else
    (void)h;
#endif
}

static inline void ah_beat(struct app_host *h) {
    h->beat = ah_now();
#ifdef AH_KAPI
    task_heartbeat();
#endif
}

static inline void ah_idle(struct app_host *h) {
#ifdef AH_KAPI
    kevent_wait_ms(&h->ev, 50);
#else
    (void)h;
    task_yield();
#endif
}

/* Bounded lock for the compositor side: never spin forever on a dead app. */
static inline bool ah_trylock(spinlock_t *l, int spins) {
    while (__sync_lock_test_and_set(&l->lock, 1)) {
        if (--spins <= 0) return false;
        __asm__ volatile("pause");
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Policy and lookup                                                   */
/* ------------------------------------------------------------------ */

/* Apps verified to work off the compositor thread. Everything else keeps
 * running inline, exactly as before. */
static bool ah_policy_hosted(int app_id) {
#ifdef ZARQAA_APPHOST_INLINE
    (void)app_id;
    return false;
#else
    switch (app_id) {
        case APP_TERMINAL:
        case APP_CALCULATOR:
        case APP_FILE_MANAGER:
        case APP_WORD:
        case APP_PAINT:
        case APP_BOOT_LOGGER:
        case APP_IMAGE_VIEWER:
        case APP_TEXT_EDITOR:
        case APP_TASK_MANAGER:
        case APP_CALENDAR:
        case APP_CLOCK:
        case APP_SYSINFO:
        case APP_GAME2048:
        case APP_MINESWEEPER:
            return true;
        default:
            return false;
    }
#endif
}

static inline struct app_host *ah_of(struct window *w) {
    return w ? (struct app_host *)w->host : NULL;
}

/* The host whose task is running, or NULL on the compositor/other tasks. */
static struct app_host *ah_current(void) {
    if (!g_ready || g_gfx_tls_count == 0) return NULL;
    struct gfx_tls *t = gfx_tls_get();
    if (t == &g_gfx_main) return NULL;
    return (struct app_host *)((char *)t - offsetof(struct app_host, tls));
}

bool app_host_on_task(void) { return ah_current() != NULL; }
int app_host_count(void) { return g_host_count; }

/* ------------------------------------------------------------------ */
/* App task                                                            */
/* ------------------------------------------------------------------ */

static void ah_bind_buffers(struct app_host *h) {
    struct gfx_tls *t = &h->tls;
    t->redirect_front = &h->win->content_buffer;
    t->redirect_to = h->back;
    t->redirect_w = h->bw;
    t->redirect_h = h->bh;
    fb_set_base_target(h->back, h->bw, h->bh, h->bw * 4);
}

static bool ah_alloc_buffers(struct app_host *h, int w, int h_px) {
    size_t bytes = (size_t)w * (size_t)h_px * 4;
    uint32_t *nb = kmalloc(bytes);
    uint32_t *np = kmalloc(bytes);
    if (!nb || !np) {
        if (nb) kfree(nb);
        if (np) kfree(np);
        return false;
    }
    memset(nb, 0, bytes);
    uint32_t *ob = h->back, *op = h->pub;
    if (!ah_trylock(&h->flock, 1 << 20)) {      /* held only for pointer swaps / one copy */
        kfree(nb); kfree(np);
        return false;
    }
    h->back = nb; h->pub = np;
    h->bw = w; h->bh = h_px;
    h->frame_ready = false;
    spin_unlock(&h->flock);
    if (ob) kfree(ob);
    if (op) kfree(op);
    return true;
}

/* Re-create the private buffers for the window's current size and tell the
 * app. Runs on the app task. */
static void ah_apply_resize(struct app_host *h) {
    struct window *w = h->win;
    int nw = w->width, nh = w->height;
    if (nw <= 0 || nh <= 0) return;
    if (nw != h->bw || nh != h->bh) {
        if (!ah_alloc_buffers(h, nw, nh)) return;
        ah_bind_buffers(h);
    }
    if (h->r_resize) {
        bool saved = w->needs_redraw;
        h->r_resize(w, nw, nh);
        fb_reset_render_target();
        w->needs_redraw = saved;
        h->cb_seq++;
    }
    h->draw_req = true;
}

static void ah_merge_ad(struct app_host *h, int x, int y, int w, int hh) {
    if (w <= 0 || hh <= 0 || h->ad_w < 0) { h->ad_w = -1; h->ad_h = -1; return; }
    if (h->ad_w == 0) { h->ad_x = x; h->ad_y = y; h->ad_w = w; h->ad_h = hh; return; }
    int x0 = x < h->ad_x ? x : h->ad_x, y0 = y < h->ad_y ? y : h->ad_y;
    int x1 = x + w > h->ad_x + h->ad_w ? x + w : h->ad_x + h->ad_w;
    int y1 = y + hh > h->ad_y + h->ad_h ? y + hh : h->ad_y + h->ad_h;
    h->ad_x = x0; h->ad_y = y0; h->ad_w = x1 - x0; h->ad_h = y1 - y0;
}

static void ah_merge_pd(struct app_host *h, int x, int y, int w, int hh) {
    if (w <= 0 || hh <= 0 || h->pd_w < 0) { h->pd_w = -1; h->pd_h = -1; return; }
    if (h->pd_w == 0) { h->pd_x = x; h->pd_y = y; h->pd_w = w; h->pd_h = hh; return; }
    int x0 = x < h->pd_x ? x : h->pd_x, y0 = y < h->pd_y ? y : h->pd_y;
    int x1 = x + w > h->pd_x + h->pd_w ? x + w : h->pd_x + h->pd_w;
    int y1 = y + hh > h->pd_y + h->pd_h ? y + hh : h->pd_y + h->pd_h;
    h->pd_x = x0; h->pd_y = y0; h->pd_w = x1 - x0; h->pd_h = y1 - y0;
}

static void ah_publish(struct app_host *h) {
    struct window *w = h->win;
    if (h->bw != w->width || h->bh != w->height) { h->resize_req = true; return; }
    spin_lock(&h->flock);
    memcpy(h->pub, h->back, (size_t)h->bw * h->bh * 4);
    if (h->ad_w == 0) ah_merge_pd(h, 0, 0, -1, -1);
    else ah_merge_pd(h, h->ad_x, h->ad_y, h->ad_w, h->ad_h);
    h->ad_w = h->ad_h = 0;
    h->has_frame = true;
    h->frame_ready = true;
    spin_unlock(&h->flock);
}

static void ah_draw(struct app_host *h) {
    struct window *w = h->win;
    if (!h->r_draw) return;
#ifdef ZARQAA_APPHOST_DEBUG_FIRST_FRAME_MS
    /* Test aid: stretch the loading phase so the placeholder can be captured. */
    if (!h->has_frame) {
        uint64_t until = ah_now() + ZARQAA_APPHOST_DEBUG_FIRST_FRAME_MS;
        while (ah_now() < until && !h->stop) { ah_beat(h); task_yield(); }
    }
#endif
    if (h->bw != w->width || h->bh != w->height) { ah_apply_resize(h); }
    h->draw_req = false;
    bool saved = w->needs_redraw;
    w->needs_redraw = false;
    render_queue_clear(&w->surface.queue);
    gapi_set_current_context(&w->surface.context);
    gapi_set_immediate(true);
    fb_set_base_target(h->back, h->bw, h->bh, h->bw * 4);
    h->in_draw = true;
    h->r_draw(w);
    h->in_draw = false;
    fb_reset_render_target();
    gapi_set_immediate(false);
    gapi_set_current_context(NULL);
    if (w->needs_redraw) h->draw_req = true;     /* animation: keep going */
    w->needs_redraw = saved || w->needs_redraw;
    h->cb_seq++;
    h->st_draw++;
    ah_beat(h);
    ah_publish(h);
    if (h->state == AH_LOADING) h->state = AH_RUNNING;
}

static bool ah_pop(struct app_host *h, struct ah_msg *m) {
    bool got = false;
    spin_lock(&h->qlock);
    if (h->qh != h->qt) {
        *m = h->q[h->qh];
        h->qh = (h->qh + 1) % AH_QLEN;
        got = true;
    }
    spin_unlock(&h->qlock);
    return got;
}

static void ah_dispatch(struct app_host *h, const struct ah_msg *m) {
    struct window *w = h->win;
    if (h->bw != w->width || h->bh != w->height) ah_apply_resize(h);
    bool saved = w->needs_redraw;
    w->needs_redraw = false;
    switch (m->type) {
        case AH_MSG_MOUSE:
            if (h->r_mouse) h->r_mouse(w, m->x, m->y, m->l, m->r);
            break;
        case AH_MSG_KEY:
            if (h->r_key) h->r_key(w, m->key, m->sc);
            break;
        case AH_MSG_HANG:
            kprintf("[AppHost] debug hang requested for '%s'\n", w->title);
            for (;;) __asm__ volatile("pause");
        default:
            break;
    }
    fb_reset_render_target();
    w->needs_redraw = saved || w->needs_redraw;
    h->cb_seq++;
    ah_beat(h);
}

static void ah_task_main(void *arg) {
    struct app_host *h = arg;
    gfx_tls_attach(&h->tls);
    ah_bind_buffers(h);
#ifdef AH_KAPI
    task_watchdog_enable(AH_HUNG_MS);
#endif
    ah_beat(h);

    while (!h->stop) {
        ah_beat(h);
        bool want = h->draw_req;
        bool did = false;
        struct ah_msg m;
        while (!h->stop && ah_pop(h, &m)) {
            ah_dispatch(h, &m);
            h->st_input++;
            want = true;
            did = true;
        }
        if (h->stop) break;
        if (h->resize_req) {
            h->resize_req = false;
            ah_apply_resize(h);
            want = true;
            did = true;
        }
        if (h->tick_req) {
            h->tick_req = false;
            if (h->r_tick) {
                struct window *w = h->win;
                if (h->bw != w->width || h->bh != w->height) ah_apply_resize(h);
                bool saved = w->needs_redraw;
                w->needs_redraw = false;
                h->r_tick(w);
                h->st_tick++;
                fb_reset_render_target();
                if (w->needs_redraw) want = true;
                w->needs_redraw = saved || w->needs_redraw;
                h->cb_seq++;
                ah_beat(h);
                did = true;
            }
        }
        /* Backpressure: do not outrun the compositor. */
        if (want && h->frame_ready && h->has_frame) {
            h->draw_req = true;
            want = false;
        }
        if (want) {
            ah_draw(h);
            did = true;
        }
        if (!did) ah_idle(h);
        else {
#ifndef AH_KAPI
            task_yield();
#endif
        }
    }
    gfx_tls_detach();
    h->exited = true;
    task_exit();
}

/* Reached by app_host_fault(): runs on the faulting app task. */
static void ah_crash_exit(void) {
    struct app_host *h = ah_current();
    if (h) {
        h->state = AH_CRASHED;
        h->win->needs_redraw = true;
        gfx_tls_detach();
        h->exited = true;
    }
    task_exit();
    for (;;) __asm__ volatile("hlt");
}

bool app_host_fault(struct interrupt_frame *frame) {
    if ((frame->cs & 3) != 0) return false;
    struct app_host *h = ah_current();
    if (!h || h->state == AH_CRASHED) return false;
    h->state = AH_CRASHED;
    const char *kind = frame->int_no == 14 ? "page fault"
                     : frame->int_no == 13 ? "protection fault"
                     : frame->int_no == 6  ? "invalid opcode"
                     : frame->int_no == 0  ? "divide error" : "CPU exception";
    strncpy(h->fault_text, kind, sizeof(h->fault_text) - 1);
    kprintf("[AppHost] '%s' faulted (%s, vector %d, RIP %p); containing it\n",
            h->win->title, kind, (int)frame->int_no, (void *)frame->rip);
    /* Resume at ah_crash_exit on a fresh slice of the same stack. */
    uint64_t sp = (frame->rsp - 512) & ~15ull;
    sp -= 8;
    frame->rip = (uint64_t)ah_crash_exit;
    frame->rsp = sp;
    frame->rflags |= 0x200;
    return true;
}

/* ------------------------------------------------------------------ */
/* Compositor-side overlays (placeholder, not responding, crashed)     */
/* ------------------------------------------------------------------ */

#define OV_ACCENT   0xFF00F0FF
#define OV_PANEL    0xFF141F30
#define OV_BORDER   0xFF243B55
#define OV_TEXT     0xFFFFFFFF
#define OV_MUTED    0xFF80A0C4
#define OV_DANGER   0xFFE5484D

struct ov_layout {
    int px, py, pw, ph;
    int bx1, bx2, by, bw, bh;
};

static void ov_layout(int cw, int ch, bool single_button, struct ov_layout *o) {
    o->pw = cw - 32 < 360 ? cw - 32 : 360;
    if (o->pw < 200) o->pw = cw > 40 ? cw - 20 : cw;
    o->ph = 150;
    o->px = (cw - o->pw) / 2;
    o->py = (ch - o->ph) / 2;
    o->bh = 32;
    o->by = o->py + o->ph - o->bh - 18;
    if (single_button) {
        o->bw = o->pw - 40;
        o->bx1 = -1;
        o->bx2 = o->px + 20;
    } else {
        o->bw = (o->pw - 40 - 12) / 2;
        o->bx1 = o->px + 20;
        o->bx2 = o->bx1 + o->bw + 12;
    }
}

static int ov_button_at(const struct ov_layout *o, int mx, int my, bool single) {
    if (my < o->by || my >= o->by + o->bh) return 0;
    if (!single && mx >= o->bx1 && mx < o->bx1 + o->bw) return 1;
    if (mx >= o->bx2 && mx < o->bx2 + o->bw) return 2;
    return 0;
}

static void ov_button(zp_target_t *t, ztext_target_t *tt, int x, int y, int w, int hh,
                      const char *label, uint32_t fill, uint32_t border, bool hot) {
    zp_paint_t p;
    zp_radii_t r = zp_radii_uniform(10.0f);
    zp_paint_solid(&p, hot ? fill | 0xFF000000 : fill);
    zp_fill_rrect(t, zp_rect((float)x, (float)y, (float)w, (float)hh), r, &p);
    zp_paint_solid(&p, border);
    zp_stroke_rrect(t, zp_rect((float)x, (float)y, (float)w, (float)hh), r, 1.0f, &p);
    int tw = ztext_measure(ZTEXT_13_SEMIBOLD, label, 0);
    ztext_draw(tt, ZTEXT_13_SEMIBOLD, x + (w - tw) / 2, y + hh / 2 + 5, label, OV_TEXT, 0);
}

static void ov_draw_panel(struct app_host *h, uint32_t *px, int cw, int ch, bool crashed) {
    struct window *w = h->win;
    zp_target_t t;
    ztext_target_t tt;
    zp_target_init(&t, px, cw, ch, cw);
    ztext_target_init(&tt, px, cw, ch, cw * 4);
    zp_paint_t p;

    zp_paint_solid(&p, ZP_ARGB(150, 4, 7, 12));
    zp_fill_rect(&t, zp_rect(0, 0, (float)cw, (float)ch), &p);

    struct ov_layout o;
    ov_layout(cw, ch, crashed, &o);
    zp_radii_t rad = zp_radii_uniform(16.0f);
    zp_rect_t box = zp_rect((float)o.px, (float)o.py, (float)o.pw, (float)o.ph);
    zp_paint_solid(&p, ZP_ARGB(235, 20, 31, 48));
    zp_fill_rrect(&t, box, rad, &p);
    zp_paint_solid(&p, ZP_ARGB(255, 36, 59, 85));
    zp_stroke_rrect(&t, box, rad, 1.0f, &p);
    zp_paint_solid(&p, ZP_ARGB(40, 255, 255, 255));
    zp_fill_rect(&t, zp_rect((float)o.px + 16, (float)o.py + 1, (float)o.pw - 32, 1.0f), &p);

    zicons_render_app_tile(&t, h->app_id, (float)o.px + 20, (float)o.py + 20, 44.0f);

    char line[96];
    int n = 0;
    const char *title = w->title;
    while (title[n] && n < 40) { line[n] = title[n]; n++; }
    const char *tail = crashed ? " quit unexpectedly" : " is not responding";
    for (int i = 0; tail[i] && n < 94; i++) line[n++] = tail[i];
    line[n] = 0;
    ztext_draw_ellipsized(&tt, ZTEXT_16_REGULAR, o.px + 76, o.py + 38, line, OV_TEXT, 0, o.pw - 96);
    if (crashed) {
        ztext_draw_ellipsized(&tt, ZTEXT_12_REGULAR, o.px + 76, o.py + 58,
                              "The app hit an error and was stopped.", OV_MUTED, 0, o.pw - 96);
        if (h->fault_text[0])
            ztext_draw_ellipsized(&tt, ZTEXT_11_REGULAR, o.px + 76, o.py + 76,
                                  h->fault_text, 0xFF546E8C, 0, o.pw - 96);
    } else {
        ztext_draw_ellipsized(&tt, ZTEXT_12_REGULAR, o.px + 76, o.py + 58,
                              "You can wait for it to respond,", OV_MUTED, 0, o.pw - 96);
        ztext_draw_ellipsized(&tt, ZTEXT_12_REGULAR, o.px + 76, o.py + 76,
                              "or force it to quit.", OV_MUTED, 0, o.pw - 96);
    }
    if (!crashed)
        ov_button(&t, &tt, o.bx1, o.by, o.bw, o.bh, "Wait",
                  ZP_ARGB(h->ov_hover == 1 ? 60 : 32, 255, 255, 255), ZP_ARGB(70, 255, 255, 255),
                  h->ov_hover == 1);
    ov_button(&t, &tt, o.bx2, o.by, o.bw, o.bh, crashed ? "Close" : "Force Quit",
              h->ov_hover == 2 ? 0xFFF0575C : OV_DANGER, ZP_ARGB(90, 255, 255, 255), h->ov_hover == 2);
}

/* Last frame dimmed with a centred glass panel. The clean frame is kept in
 * h->snap so repainting (hover) never darkens it twice. */
static void ov_draw(struct app_host *h, bool crashed) {
    struct window *w = h->win;
    uint32_t *front = w->content_buffer;
    int cw = w->width, ch = w->height;
    if (!front || cw < 60 || ch < 60) return;
    size_t bytes = (size_t)cw * ch * 4;
    if (!h->snap) {
        h->snap = kmalloc(bytes);
        if (h->snap) memcpy(h->snap, front, bytes);
    } else if (h->bw == cw && h->bh == ch) {
        memcpy(front, h->snap, bytes);
    }
    ov_draw_panel(h, front, cw, ch, crashed);
}

static void ov_leave(struct app_host *h) {
    struct window *w = h->win;
    if (h->snap) {
        if (w->content_buffer && h->bw == w->width && h->bh == w->height)
            memcpy(w->content_buffer, h->snap, (size_t)w->width * w->height * 4);
        kfree(h->snap);
        h->snap = NULL;
    }
    h->ov_hover = 0;
    w->needs_redraw = true;
}

static void ah_placeholder(struct app_host *h) {
    struct window *w = h->win;
    uint32_t *px = w->content_buffer;
    int cw = w->width, ch = w->height;
    if (!px || cw < 8 || ch < 8) return;
    memset32(px, 0xFF0C121C, (size_t)cw * ch);
    zp_target_t t;
    ztext_target_t tt;
    zp_target_init(&t, px, cw, ch, cw);
    ztext_target_init(&tt, px, cw, ch, cw * 4);
    zp_paint_t p;
    const int dots = 10;
    int phase = (int)((ah_now() / AH_SPIN_MS) % dots);
    float cx = cw * 0.5f, cy = ch * 0.5f - 10.0f;
    for (int k = 0; k < dots; k++) {
        float a = (float)k * (6.2831853f / dots);
        int age = (phase - k + dots) % dots;
        int alpha = 255 - age * 24;
        if (alpha < 40) alpha = 40;
        zp_paint_solid(&p, ZP_ARGB(alpha, 0, 240, 255));
        zp_fill_ellipse(&t, cx + 16.0f * zp_sinf(a), cy - 16.0f * zp_cosf(a), 2.6f, 2.6f, &p);
    }
    char line[80];
    int n = 0;
    const char *pre = "Opening ";
    for (int i = 0; pre[i]; i++) line[n++] = pre[i];
    for (int i = 0; w->title[i] && n < 70; i++) line[n++] = w->title[i];
    line[n++] = '.'; line[n++] = '.'; line[n++] = '.'; line[n] = 0;
    int tw = ztext_measure(ZTEXT_12_REGULAR, line, 0);
    ztext_draw(&tt, ZTEXT_12_REGULAR, (cw - tw) / 2, (int)cy + 44, line, OV_MUTED, 0);
}

/* ------------------------------------------------------------------ */
/* Trampolines (compositor thread)                                     */
/* ------------------------------------------------------------------ */

static bool ah_push(struct app_host *h, const struct ah_msg *m, bool coalesce) {
    if (!ah_trylock(&h->qlock, 4000)) return false;
    bool done = false;
    if (coalesce && h->qh != h->qt) {
        struct ah_msg *last = &h->q[(h->qt + AH_QLEN - 1) % AH_QLEN];
        if (last->type == AH_MSG_MOUSE && m->type == AH_MSG_MOUSE &&
            last->l == m->l && last->r == m->r) {
            last->x = m->x;
            last->y = m->y;
            done = true;
        }
    }
    if (!done) {
        int next = (h->qt + 1) % AH_QLEN;
        if (next == h->qh) h->qh = (h->qh + 1) % AH_QLEN;   /* drop the oldest */
        h->q[h->qt] = *m;
        h->qt = next;
    }
    spin_unlock(&h->qlock);
    ah_wake(h);
    return true;
}

struct ah_destroy_req { struct window *win; int id; };

static void ah_destroy_cb(void *p) {
    struct ah_destroy_req *r = p;
    if (r->win->id == r->id) wm_destroy_window(r->win);
    kfree(r);
}

/* Destroy a window later, on the compositor side (id-checked). */
void app_host_request_destroy(struct window *w) {
    struct ah_destroy_req *r = kmalloc(sizeof(*r));
    if (!r) return;
    r->win = w;
    r->id = w->id;
    if (!app_host_defer(ah_destroy_cb, r)) kfree(r);
}

static void tr_mouse(struct window *w, int mx, int my, bool l, bool r) {
    struct app_host *h = ah_of(w);
    if (!h) return;
    if (h->state == AH_HUNG || h->state == AH_CRASHED) {
        struct ov_layout o;
        bool single = h->state == AH_CRASHED;
        ov_layout(w->width, w->height, single, &o);
        int hot = ov_button_at(&o, mx, my, single);
        if (hot != h->ov_hover) { h->ov_hover = hot; w->needs_redraw = true; }
        if (l) {
            h->ov_down = true;
        } else if (h->ov_down) {
            h->ov_down = false;
            if (hot == 1 && !single) {
                h->wait_until = ah_now() + AH_WAIT_GRACE;
                h->state = AH_RUNNING;
                ov_leave(h);
            } else if (hot == 2) {
                app_host_request_destroy(w);
            }
        }
        return;
    }
    if (!h->r_mouse) return;
    struct ah_msg m = { .type = AH_MSG_MOUSE, .x = mx, .y = my, .l = l, .r = r };
    ah_push(h, &m, true);
}

static void tr_key(struct window *w, char key, uint8_t sc) {
    struct app_host *h = ah_of(w);
    if (!h) return;
#ifndef ZARQAA_APPHOST_NO_DEBUG_HANG
    /* Ctrl+Alt+H: hang the focused hosted app on purpose (watchdog test). */
    if (sc == 0x23 && keyboard_ctrl_pressed() && keyboard_alt_pressed()) {
        struct ah_msg hm = { .type = AH_MSG_HANG };
        ah_push(h, &hm, false);
        return;
    }
#endif
    if (h->state == AH_HUNG || h->state == AH_CRASHED) {
        if (sc == 0x01 && h->state == AH_CRASHED)          /* Esc closes a crashed app */
            app_host_request_destroy(w);
        return;
    }
    struct ah_msg m = { .type = AH_MSG_KEY, .key = key, .sc = sc };
    for (int tries = 0; tries < 3 && !ah_push(h, &m, false); tries++) {}
}

static void tr_tick(struct window *w) {
    struct app_host *h = ah_of(w);
    app_host_pump();
    if (!h) return;
    if (h->state == AH_HUNG || h->state == AH_CRASHED) return;
    h->tick_req = true;
    ah_wake(h);
}

static void tr_resize(struct window *w, int cw, int ch) {
    struct app_host *h = ah_of(w);
    (void)cw; (void)ch;
    if (!h) return;
    h->resize_req = true;
    ah_wake(h);
    if (h->snap) { kfree(h->snap); h->snap = NULL; }
}

static void tr_draw(struct window *w) {
    struct app_host *h = ah_of(w);
    if (!h) return;
    if (h->state == AH_HUNG || h->state == AH_CRASHED) {
        ov_draw(h, h->state == AH_CRASHED);
        return;
    }
    if (w->focused != h->seen_focus) {
        h->seen_focus = w->focused;
        h->draw_req = true;
        ah_wake(h);
    }
    if (h->frame_ready && ah_trylock(&h->flock, 200)) {
        if (h->frame_ready && h->bw == w->width && h->bh == w->height && w->content_buffer) {
            uint32_t *old = w->content_buffer;
            w->content_buffer = h->pub;
            h->pub = old;
            h->frame_ready = false;
            h->pd_w = h->pd_h = 0;
            h->st_deliver++;
            ah_wake(h);                         /* backpressure released */
        }
        spin_unlock(&h->flock);
        return;
    }
    if (!h->has_frame) {
        ah_placeholder(h);
        h->draw_req = true;
        ah_wake(h);
    }
}

/* ------------------------------------------------------------------ */
/* Attach / detach                                                     */
/* ------------------------------------------------------------------ */

static void ah_ensure_init(void) {
    if (g_ready) return;
    gfx_tls_init();
    g_ready = 1;
}

bool app_host_attach(struct window *win, int app_id) {
    if (!win || win->host || !ah_policy_hosted(app_id)) return false;
    if (!win->content_buffer || win->width <= 0 || win->height <= 0) return false;
    if (!win->on_draw) return false;
    ah_ensure_init();

    struct app_host *h = NULL;
    for (int i = 0; i < AH_MAX_HOSTS; i++)
        if (!g_hosts[i].used) { h = &g_hosts[i]; break; }
    if (!h) return false;
    memset(h, 0, sizeof(*h));
    h->win = win;
    h->win_id = win->id;
    h->app_id = app_id;
    h->r_draw = win->on_draw;
    h->r_tick = win->on_tick;
    h->r_mouse = win->on_mouse;
    h->r_key = win->on_key;
    h->r_resize = win->on_resize;
    h->state = AH_LOADING;
    h->qos_applied = -1;
    if (!ah_alloc_buffers(h, win->width, win->height)) return false;
    h->pd_w = h->pd_h = 0;
    h->ad_w = h->ad_h = 0;
    h->used = true;
    h->draw_req = true;
    h->beat = ah_now();

    char name[32] = "app:";
    strncpy(name + 4, win->title, 27);
    name[31] = 0;
    win->host = h;
#ifdef AH_KAPI
    kevent_init(&h->ev, false);
    struct task_attr attr = { .name = name, .qos = QOS_DEFAULT, .affinity = TASK_AFFINITY_ANY, .flags = 0 };
    int tid = task_create_ex(ah_task_main, h, &attr);
#else
    int tid = task_create(ah_task_main, h, name);
#endif
    if (tid < 0) {
        win->host = NULL;
        kfree(h->back); kfree(h->pub);
        h->used = false;
        return false;
    }
    h->task_id = tid;

    win->on_draw = tr_draw;
    if (h->r_tick) win->on_tick = tr_tick;
    else win->on_tick = tr_tick;            /* also drives spinner + pump */
    if (h->r_mouse) win->on_mouse = tr_mouse;
    else win->on_mouse = tr_mouse;          /* overlay buttons need the pointer */
    if (h->r_key) win->on_key = tr_key;
    if (h->r_resize) win->on_resize = tr_resize;
    else win->on_resize = tr_resize;
    win->needs_redraw = true;
    g_host_count++;
    kprintf("[AppHost] '%s' hosted on task %d\n", win->title, tid);
    return true;
}

static bool ah_task_gone(int id) {
    int n = scheduler_get_task_count();
    for (int i = 0; i < n; i++) {
        int tid = -1, state = 0;
        scheduler_get_task_info(i, &tid, NULL, &state);
        if (tid == id) return state == 4;           /* ZOMBIE */
    }
    return true;
}

void app_host_detach(struct window *win) {
    struct app_host *h = ah_of(win);
    if (!h) return;
    win->on_draw = NULL;
    win->on_tick = NULL;
    win->on_mouse = NULL;
    win->on_key = NULL;
    win->on_resize = NULL;
    bool stuck = h->state == AH_HUNG || h->state == AH_CRASHED;
    kprintf("[AppHost] detach '%s' (task %d, stuck=%d)\n", win->title, h->task_id, (int)stuck);
    h->stop = true;
    ah_wake(h);
    uint64_t t0 = ah_now();
    while (!h->exited && !stuck && ah_now() - t0 < 120) task_yield();
    if (!h->exited) {
        task_kill(h->task_id);
        t0 = ah_now();
        while (!ah_task_gone(h->task_id) && ah_now() - t0 < 300) task_yield();
        if (h->state != AH_CRASHED) kprintf("[AppHost] killed task %d for '%s'\n", h->task_id, win->title);
    }
    kprintf("[AppHost] task %d gone, freeing\n", h->task_id);
    win->host = NULL;
    if (h->back) kfree(h->back);
    if (h->pub) kfree(h->pub);
    if (h->snap) kfree(h->snap);
    h->back = h->pub = h->snap = NULL;
    h->used = false;
    if (g_host_count > 0) g_host_count--;
}

/* ------------------------------------------------------------------ */
/* Services for apps / window manager                                  */
/* ------------------------------------------------------------------ */

bool app_host_invalidate(struct window *win, int x, int y, int w, int hh) {
    struct app_host *h = ah_of(win);
    if (!h) return false;
    if (ah_current() == h) {
        ah_merge_ad(h, x, y, w, hh);
        if (!h->in_draw) win->needs_redraw = true;
    } else {
        h->draw_req = true;                         /* foreign context: ask for a repaint */
        win->needs_redraw = true;
        ah_wake(h);
    }
    return true;
}

bool app_host_defer(void (*fn)(void *), void *arg) {
    bool ok = false;
    uint64_t f = spin_lock_irqsave(&g_defer_lock);
    if (g_defer_n < 32) {
        g_defer[g_defer_n].fn = fn;
        g_defer[g_defer_n].arg = arg;
        g_defer_n++;
        ok = true;
    }
    spin_unlock_irqrestore(&g_defer_lock, f);
    return ok;
}

uint32_t *app_host_pixels(struct window *win) {
    struct app_host *h = ah_of(win);
    if (h && ah_current() == h)
        return (h->bw == win->width && h->bh == win->height) ? h->back : NULL;
    return win ? win->content_buffer : NULL;
}

/* Frame delivery and loading animation are driven from here so they work for
 * unfocused windows too (the compositor only ticks the focused window). */
static void ah_scan(void) {
    uint64_t now = ah_now();
    for (int i = 0; i < AH_MAX_HOSTS; i++) {
        struct app_host *h = &g_hosts[i];
        if (!h->used) continue;
        struct window *w = h->win;
        if (!w || w->id != h->win_id) continue;
        if (h->state == AH_HUNG || h->state == AH_CRASHED) continue;
        if (h->frame_ready && ah_trylock(&h->flock, 50)) {
            if (h->frame_ready) {
                if (h->pd_w == 0) { w->dirty_w = -1; w->dirty_h = -1; }
                else if (h->pd_w < 0 || w->dirty_w < 0) { w->dirty_w = -1; w->dirty_h = -1; }
                else if (w->dirty_w == 0) {
                    w->dirty_x = h->pd_x; w->dirty_y = h->pd_y;
                    w->dirty_w = h->pd_w; w->dirty_h = h->pd_h;
                } else {
                    int x0 = h->pd_x < w->dirty_x ? h->pd_x : w->dirty_x;
                    int y0 = h->pd_y < w->dirty_y ? h->pd_y : w->dirty_y;
                    int x1 = h->pd_x + h->pd_w > w->dirty_x + w->dirty_w ? h->pd_x + h->pd_w : w->dirty_x + w->dirty_w;
                    int y1 = h->pd_y + h->pd_h > w->dirty_y + w->dirty_h ? h->pd_y + h->pd_h : w->dirty_y + w->dirty_h;
                    w->dirty_x = x0; w->dirty_y = y0; w->dirty_w = x1 - x0; w->dirty_h = y1 - y0;
                }
                w->needs_redraw = true;
            }
            spin_unlock(&h->flock);
        } else if (!h->has_frame && now - h->spin_ms >= AH_SPIN_MS && w->visible && !w->minimized) {
            h->spin_ms = now;
            w->needs_redraw = true;
        }
    }
}

static bool ah_work_pending(struct app_host *h) {
    return h->qh != h->qt || h->draw_req || h->tick_req || h->resize_req || !h->has_frame;
}

static void ah_apply_qos(struct app_host *h) {
    struct window *w = h->win;
    int cls = (w->minimized || !w->visible) ? 0 : (w->focused ? 2 : 1);
    if (cls == h->qos_applied) return;
    h->qos_applied = cls;
#ifdef AH_KAPI
    task_set_qos(h->task_id, cls == 0 ? QOS_BACKGROUND : cls == 2 ? QOS_FOREGROUND : QOS_DEFAULT);
#else
    task_set_priority(h->task_id, cls == 0 ? PRIO_LOW : PRIO_NORMAL);
#endif
}

void app_host_focus_changed(void) {
    for (int i = 0; i < AH_MAX_HOSTS; i++)
        if (g_hosts[i].used) g_hosts[i].qos_applied = -1;
}

void app_host_pump(void) {
    if (!g_ready || g_host_count == 0) return;
    ah_scan();
    uint64_t now = ah_now();
    if (now - g_last_pump < AH_PUMP_MS || g_pumping) return;
    g_pumping = true;
    g_last_pump = now;
#ifdef AH_STATS
    {
        static uint64_t last_stat;
        if (now - last_stat >= 2000) {
            last_stat = now;
            for (int i = 0; i < AH_MAX_HOSTS; i++) {
                struct app_host *h = &g_hosts[i];
                if (!h->used) continue;
                kprintf("[AH] %s draws=%d deliver=%d ticks=%d input=%d nr=%d foc=%d min=%d\n", h->win->title,
                        (int)h->st_draw, (int)h->st_deliver, (int)h->st_tick, (int)h->st_input,
                        (int)h->win->needs_redraw, (int)h->win->focused, (int)h->win->minimized);
                h->st_draw = h->st_deliver = h->st_tick = h->st_input = 0;
            }
        }
    }
#endif

    for (;;) {                                       /* deferred wm_* calls */
        void (*fn)(void *) = NULL;
        void *arg = NULL;
        uint64_t f = spin_lock_irqsave(&g_defer_lock);
        if (g_defer_n > 0) {
            fn = g_defer[0].fn;
            arg = g_defer[0].arg;
            for (int i = 1; i < g_defer_n; i++) g_defer[i - 1] = g_defer[i];
            g_defer_n--;
        }
        spin_unlock_irqrestore(&g_defer_lock, f);
        if (!fn) break;
        fn(arg);
    }

    for (int i = 0; i < AH_MAX_HOSTS; i++) {         /* watchdog + QoS */
        struct app_host *h = &g_hosts[i];
        if (!h->used) continue;
        struct window *w = h->win;
        if (!w || w->id != h->win_id) continue;
        if (h->state == AH_CRASHED) { w->needs_redraw = true; continue; }
        uint64_t silent = now - h->beat;
        if (h->state != AH_HUNG) {
            if (silent > AH_HUNG_MS && now >= h->wait_until && ah_work_pending(h) &&
                !h->exited) {
                h->state = AH_HUNG;
                h->ov_hover = 0;
                h->ov_down = false;
                w->needs_redraw = true;
                kprintf("[AppHost] '%s' is not responding (%d ms)\n", w->title, (int)silent);
            }
        } else if (silent < 500) {
            h->state = AH_RUNNING;
            ov_leave(h);
            h->draw_req = true;
            kprintf("[AppHost] '%s' recovered\n", w->title);
        }
        ah_apply_qos(h);
    }
    g_pumping = false;
}
