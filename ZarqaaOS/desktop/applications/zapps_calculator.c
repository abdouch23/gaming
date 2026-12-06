#include "zapps.h"
#include "tinyexpr.h"

typedef struct { char expression[160]; char result[80]; bool error; } calc_state;

static const char *buttons[4][5] = {
    {"C", "(", ")", "back", "/"},
    {"7", "8", "9", "%", "*"},
    {"4", "5", "6", "-", "+"},
    {"0", ".", "1", "2", "="}
};

static void calc_eval(calc_state *c) {
    int error = 0;
    double value = te_interp(c->expression, &error);
    c->error = error != 0;
    if (error) za_copy_text(c->result, sizeof(c->result), "Check expression");
    else snprintf(c->result, sizeof(c->result), "%.10g", value);
}

static void calc_append(calc_state *c, const char *value) {
    size_t a = strlen(c->expression), b = strlen(value);
    if (a + b < sizeof(c->expression)) {
        memcpy(c->expression + a, value, b + 1); c->result[0] = 0;
    }
}

static void calc_key(zr_window_t *win, char key, uint8_t scancode) {
    (void)scancode;
    calc_state *c = wm_get_app_data(win);
    if (!c) return;
    if (key == '\r' || key == '=') calc_eval(c);
    else if (key == '\b') c->expression[strlen(c->expression) - (strlen(c->expression) ? 1 : 0)] = 0;
    else if (key == 27) { c->expression[0] = 0; c->result[0] = 0; }
    else if (key >= 32 && key < 127) { char s[2] = {key, 0}; calc_append(c, s); }
    wm_invalidate_rect(win, 0, 0, 0, 0);
}

static void calc_mouse(zr_window_t *win, int mx, int my, bool left, bool right) {
    (void)right; if (!left) return;
    calc_state *c = wm_get_app_data(win);
    int bw = (win->width - 72) / 5;
    for (int row = 0; row < 4; row++) for (int col = 0; col < 5; col++) {
        int x = 24 + col * (bw + 6), y = 222 + row * 62;
        if (!za_hit(mx, my, x, y, bw, 50)) continue;
        const char *key = buttons[row][col];
        if (!strcmp(key, "C")) { c->expression[0] = 0; c->result[0] = 0; c->error = false; }
        else if (!strcmp(key, "back")) c->expression[strlen(c->expression) - (strlen(c->expression) ? 1 : 0)] = 0;
        else if (!strcmp(key, "=")) calc_eval(c);
        else calc_append(c, key);
        wm_invalidate_rect(win, 0, 0, 0, 0); return;
    }
}

static void calc_draw(zr_window_t *win) {
    calc_state *c = wm_get_app_data(win);
    za_ui ui; za_begin(&ui, win);
    za_header(&ui, "Calculator", "Expressions, precedence and scientific functions");
    za_rect(&ui, 24, 96, win->width - 48, 102, ZA_PANEL);
    za_text(&ui, 40, 113, c->expression[0] ? c->expression : "Enter an expression", ZA_MUTED, 17);
    za_text(&ui, 40, 149, c->result[0] ? c->result : " ", c->error ? ZA_DANGER : ZA_TEXT, 27);
    int bw = (win->width - 72) / 5;
    for (int row = 0; row < 4; row++) for (int col = 0; col < 5; col++) {
        int x = 24 + col * (bw + 6), y = 222 + row * 62;
        za_button(&ui, x, y, bw, 50, buttons[row][col], col == 4 || !strcmp(buttons[row][col], "="));
    }
    za_text(&ui, 24, win->height - 28, "TinyExpr  •  sin cos sqrt log pow supported", ZA_MUTED, 11);
}

void launch_calculator(void) {
    calc_state *c = zapps_alloc(sizeof(*c)); if (!c) return;
    zr_window_t *win = za_window("Calculator", 280, 105, 520, 528, c);
    if (!win) { kfree(c); return; }
    win->on_draw = calc_draw; win->on_mouse = calc_mouse; win->on_key = calc_key;
    za_copy_text(c->expression, sizeof(c->expression), "2*(3+4)");
    calc_eval(c);
}
