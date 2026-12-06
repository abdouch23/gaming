#ifndef DRIVERS_E1000_H
#define DRIVERS_E1000_H

#include "zarqaa/types.h"

#define E1000_VENDOR_ID 0x8086
#define E1000_DEVICE_ID 0x100E

typedef void (*e1000_rx_callback_t)(void *data, uint32_t len);

extern bool e1000_found;
extern uint8_t e1000_mac[6];

void e1000_init(void);
void e1000_set_rx_callback(e1000_rx_callback_t callback);
bool e1000_send_packet(const void *data, uint32_t len);
void e1000_poll(void);
bool e1000_is_ready(void);
bool e1000_is_link_up(void);
/* Signal RX/TX/link events via MSI (82574L); `notify` runs in interrupt
 * context. Returns "MSI", or NULL when the device must stay polled. */
const char *e1000_enable_interrupts(void (*notify)(void));

#endif
