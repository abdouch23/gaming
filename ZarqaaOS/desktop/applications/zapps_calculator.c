#include "zapps.h"
#include "tinyexpr.h"

typedef struct { char expression[160]; char result[80]; bool error; } calc_state;

static void calc_format(char *out, size_t size, double value) {
    long long whole = (long long)value;
    if (value == (double)whole) { snprintf(out, size, "%lld", whole); return; }
    double magnitude = value < 0 ? -value : value;
    long long fraction = (long long)((magnitude - (double)(long long)magnitude) * 1000000.0 + 0.5);
    if (fraction >= 1000000) { whole += value < 0 ? -1 : 1; fraction = 0; }
    char digits[16]; snprintf(digits, sizeof(digits), "%06lld", fraction);
    for (int i = 5; i > 0 && digits[i] == '0'; i--) digits[i] = 0;
    if (fraction == 0) digits[0] = 0;
    snprintf(out, size, "%s%lld%s%s", value < 0 ? "-" : "", value < 0 ? -whole : whole,
             digits[0] ? "." : "", digits);
}

static const char *buttons[5][5] = {
    {"C", "(", ")", "back", "/"},
    {"7", "8", "9", "*", "-"},
    {"4", "5", "6", "+", "%"},
    {"1", "2", "3", ".", "="},
    {"0", "00", "sqrt(", "pi", "ans"}
};

static void calc_eval(calc_state *c) {
    int error = 0;
    double value = te_interp(c->expression, &error);
    c->error = error != 0;
    if (error) za_copy_text(c->result, sizeof(c->result), "Check expression");
    else calc_format(c->result, sizeof(c->result), value);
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
    for (int row = 0; row < 5; row++) for (int col = 0; col < 5; col++) {
        int x = 24 + col * (bw + 6), y = 206 + row * 50;
        if (!za_hit(mx, my, x, y, bw, 40)) continue;
        const char *key = buttons[row][col];
        if (!strcmp(key, "C")) { c->expression[0] = 0; c->result[0] = 0; c->error = false; }
        else if (!strcmp(key, "back")) c->expression[strlen(c->expression) - (strlen(c->expression) ? 1 : 0)] = 0;
        else if (!strcmp(key, "=")) calc_eval(c);
        else if (!strcmp(key, "pi")) calc_append(c, "3.141592653589793");
        else if (!strcmp(key, "ans") && !c->error) calc_append(c, c->result);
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
    for (int row = 0; row < 5; row++) for (int col = 0; col < 5; col++) {
        int x = 24 + col * (bw + 6), y = 206 + row * 50;
        za_button(&ui, x, y, bw, 40, buttons[row][col], col == 4 || !strcmp(buttons[row][col], "="));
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
