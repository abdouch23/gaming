#ifndef DRIVERS_ETHERNETIF_H
#define DRIVERS_ETHERNETIF_H

#include "lwip/netif.h"
#include "lwip/err.h"
#include "zarqaa/types.h"

err_t ethernetif_init(struct netif *netif);
void ethernetif_poll(struct netif *netif);
bool ethernetif_is_ready(void);
bool ethernetif_link_is_up(void);
const char *ethernetif_driver_name(void);
/* NIC interrupts received so far (0 when the adapter is polled). */
uint32_t ethernetif_irq_events(void);
uint32_t ethernetif_tx_bytes(void);
uint32_t ethernetif_rx_bytes(void);
const uint8_t *ethernetif_mac_address(void);

extern struct netif netif;

#endif
