#include "desktop/taskbar/widgets.h"
#include "drivers/network.h"
#include "gui/graphics.h"
#include "drivers/gpu_renderer.h"

static int network_get_width(void)
{
    return 20;
}

static void network_draw(int x, int y)
{
    struct network_state *state = network_get_state();
    bool active = state && state->adapter_present && state->link_up;
    bool configured = active && state->dhcp_bound;
    color_t color = !state || !state->adapter_present ? COLOR_TEXT_SECONDARY :
                    (!active ? COLOR_ERROR : (configured ? COLOR_SUCCESS : COLOR_WARNING));

    /* Small RJ45-like status glyph; no fake Wi-Fi RSSI bars. */
    gpu_renderer_fill_rect(x + 5, y + 2, 10, 4, color);
    gpu_renderer_fill_rect(x + 3, y + 6, 14, 6, color);
    gpu_renderer_fill_rect(x + 6, y + 12, 2, 3, color);
    gpu_renderer_fill_rect(x + 12, y + 12, 2, 3, color);
    if (!active) {
        gpu_renderer_draw_line(x + 3, y + 2, x + 17, y + 15, COLOR_ERROR);
    }
}

static void network_on_click(int x, int y)
{
    (void)x;
    (void)y;
    /* The desktop routes APP_WIFI to the Ethernet Manager window. */
}

static taskbar_widget_t network_widget = {
    .name = "Network",
    .get_width = network_get_width,
    .draw = network_draw,
    .on_click = network_on_click
};

void widget_wifi_init(void)
{
    taskbar_widget_register(20, &network_widget);
}
