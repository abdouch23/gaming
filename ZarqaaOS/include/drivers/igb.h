#ifndef DRIVERS_IGB_H
#define DRIVERS_IGB_H

#include "zarqaa/types.h"

typedef void (*igb_rx_callback_t)(void *data, uint32_t len);

extern bool igb_found;
extern uint8_t igb_mac[6];

void igb_init(void);
void igb_set_rx_callback(igb_rx_callback_t callback);
bool igb_send_packet(const void *data, uint32_t len);
void igb_poll(void);
bool igb_is_ready(void);
bool igb_is_link_up(void);
/* Signal RX/TX/link events via MSI (or MSI-X); `notify` runs in interrupt
 * context. Returns "MSI"/"MSI-X", or NULL to stay polled. */
const char *igb_enable_interrupts(void (*notify)(void));

#endif
