/* ZarqaaOS wired Ethernet status and DHCP control panel.
 * This is intentionally not called Wi-Fi Manager: no 802.11 radio driver
 * exists yet, so the UI only exposes actual Ethernet adapter state.
 */
#include "desktop/window_manager.h"
#include "drivers/framebuffer.h"
#include "drivers/network.h"
#include "gui/graphics.h"
#include "zarqaa/string.h"
#include "kernel/heap.h"

struct network_panel_state {
    uint32_t redraw_tick;
};

static void draw_kb_value(int x, int y, const char *label, uint32_t bytes, color_t value_color)
{
    char value[24];
    fb_draw_string_transparent(x, y, label, COLOR_TEXT_SECONDARY);
    utoa(bytes / 1024u, value, 10);
    strcat(value, " KB");
    fb_draw_string_transparent(x + 54, y, value, value_color);
}

static void network_panel_draw(struct window *win)
{
    struct network_state *ns = network_get_state();
    if (!win || !ns) return;

    fb_fill_rect(0, 0, win->width, win->height, 0xFF0A1520);
    gfx_draw_glass_panel(0, 0, win->width, 66, 0, 0xFF0E1E30, 0xFF1A3550, 230);
    fb_draw_string_transparent(16, 12, "NETWORK ADAPTER", COLOR_TEXT_PRIMARY);

    color_t state_color = !ns->adapter_present ? COLOR_ERROR :
                          (!ns->link_up ? COLOR_WARNING :
                           (ns->dhcp_bound ? COLOR_SUCCESS : COLOR_ACCENT));
    const char *state_text = !ns->adapter_present ? "NO ADAPTER" :
                             (!ns->admin_enabled ? "DISABLED" :
                              (!ns->link_up ? "NO LINK" :
                               (ns->dhcp_bound ? "CONNECTED" : "DHCP PENDING")));
    gfx_draw_circle_filled(24, 48, 5, state_color);
    fb_draw_string_transparent(38, 42, state_text, state_color);

    fb_draw_string_transparent(14, 82, "DEVICE", COLOR_TEXT_SECONDARY);
    fb_draw_string_transparent(112, 82, ns->adapter_name, COLOR_TEXT_PRIMARY);
    fb_draw_string_transparent(14, 106, "MAC", COLOR_TEXT_SECONDARY);
    fb_draw_string_transparent(112, 106, ns->mac_address, COLOR_TEXT_PRIMARY);
    fb_draw_line(12, 132, win->width - 12, 132, 0xFF1A3550);

    fb_draw_string_transparent(14, 146, "IPv4", COLOR_TEXT_SECONDARY);
    fb_draw_string_transparent(112, 146, ns->ip_address, COLOR_TEXT_PRIMARY);
    fb_draw_string_transparent(14, 170, "Gateway", COLOR_TEXT_SECONDARY);
    fb_draw_string_transparent(112, 170, ns->gateway, COLOR_TEXT_PRIMARY);
    fb_draw_string_transparent(14, 194, "DNS", COLOR_TEXT_SECONDARY);
    fb_draw_string_transparent(112, 194, ns->dns_address, COLOR_TEXT_PRIMARY);
    fb_draw_line(12, 218, win->width - 12, 218, 0xFF1A3550);

    draw_kb_value(14, 232, "RX", ns->bytes_recv, COLOR_ACCENT);
    draw_kb_value(190, 232, "TX", ns->bytes_sent, COLOR_WARNING);

    /* Controls are intentionally wired to the actual Ethernet state. */
    gfx_draw_rounded_rect_filled(12, 270, 150, 34, 7, COLOR_ACCENT);
    fb_draw_string_transparent(25, 281, "Renew DHCP", 0xFFFFFFFF);
    color_t toggle_color = ns->admin_enabled ? COLOR_ERROR : COLOR_SUCCESS;
    gfx_draw_rounded_rect_filled(174, 270, 150, 34, 7, toggle_color);
    fb_draw_string_transparent(190, 281, ns->admin_enabled ? "Disable" : "Enable", 0xFFFFFFFF);

    fb_draw_string_transparent(14, 320, "Wired Ethernet only - no Wi-Fi radio driver", COLOR_WARNING);
    if (ns->status == NET_CONNECTING)
        win->needs_redraw = true;
}

static void network_panel_mouse(struct window *win, int mx, int my, bool left, bool right)
{
    (void)right;
    if (!win || !left) return;
    struct network_state *ns = network_get_state();
    if (!ns || !ns->adapter_present) return;

    if (my >= 270 && my <= 308) {
        if (mx >= 12 && mx <= 162) {
            (void)network_renew_dhcp();
        } else if (mx >= 174 && mx <= 324) {
            if (ns->admin_enabled) network_disconnect();
            else (void)network_renew_dhcp();
        }
        win->needs_redraw = true;
    }
}

static void network_panel_close(struct window *win)
{
    if (win && win->user_data) {
        kfree(win->user_data);
        win->user_data = NULL;
    }
}

struct window *wifi_manager_open(void)
{
    struct network_panel_state *panel = kcalloc(1, sizeof(*panel));
    if (!panel) return NULL;

    struct window *win = wm_create_window("Ethernet Manager", 120, 80, 350, 370);
    if (!win) {
        kfree(panel);
        return NULL;
    }

    win->user_data = panel;
    win->on_draw = network_panel_draw;
    win->on_mouse = network_panel_mouse;
    win->on_close = network_panel_close;
    win->needs_redraw = true;
    return win;
}
