/* lwIP Ethernet interface backed by real PCI network adapters. */
#include "drivers/ethernetif.h"
#include "drivers/e1000.h"
#include "drivers/igb.h"
#include "drivers/rtl8139.h"
#include "drivers/rtl8168.h"
#include "drivers/pit.h"
#include "lwip/opt.h"
#include "lwip/def.h"
#include "lwip/mem.h"
#include "lwip/pbuf.h"
#include "lwip/stats.h"
#include "lwip/snmp.h"
#include "lwip/ethip6.h"
#include "lwip/etharp.h"
#include "zarqaa/string.h"

#define ETHERNET_FRAME_MAX 1514u

enum ethernet_driver_kind {
    ETH_DRIVER_NONE = 0,
    ETH_DRIVER_E1000,
    ETH_DRIVER_IGB,
    ETH_DRIVER_RTL8168,
    ETH_DRIVER_RTL8139
};

struct netif netif;
static struct netif *s_current_netif;
static enum ethernet_driver_kind s_driver;
static uint8_t s_tx_frame[ETHERNET_FRAME_MAX];
static uint32_t s_tx_bytes;
static uint32_t s_rx_bytes;

extern void network_note_tx_bytes(uint32_t bytes);
extern void network_note_rx_bytes(uint32_t bytes);
extern void kprintf(const char *fmt, ...);

/* NIC interrupt bookkeeping: the MSI only bumps a counter; the main loop
 * (woken from hlt by the same interrupt) does the descriptor work. */
static const char *s_irq_kind;
static volatile uint32_t s_irq_events;
static uint32_t s_irq_seen;
static uint64_t s_last_poll_tick;

static void nic_irq_notify(void)
{
    s_irq_events++;
}

uint32_t ethernetif_irq_events(void)
{
    return s_irq_kind ? s_irq_events : 0;
}

static bool driver_start(void)
{
    if (e1000_is_ready()) {
        s_driver = ETH_DRIVER_E1000;
        return true;
    }

    if (igb_is_ready()) {
        s_driver = ETH_DRIVER_IGB;
        return true;
    }

    /* Realtek 8168/8169 class driver is retained as a physical-hardware fallback. */
    if (rtl8168_init()) {
        s_driver = ETH_DRIVER_RTL8168;
        return true;
    }

    if (rtl8139_init()) {
        s_driver = ETH_DRIVER_RTL8139;
        return true;
    }

    s_driver = ETH_DRIVER_NONE;
    return false;
}

static err_t low_level_output(struct netif *nif, struct pbuf *p)
{
    (void)nif;
    if (!p || p->tot_len == 0 || p->tot_len > ETHERNET_FRAME_MAX)
        return ERR_BUF;
    if (s_driver == ETH_DRIVER_NONE)
        return ERR_IF;

    uint32_t copied = 0;
    for (struct pbuf *q = p; q; q = q->next) {
        if (q->len > ETHERNET_FRAME_MAX - copied)
            return ERR_BUF;
        memcpy(s_tx_frame + copied, q->payload, q->len);
        copied += q->len;
    }
    if (copied != p->tot_len)
        return ERR_BUF;

    bool sent = false;
    switch (s_driver) {
    case ETH_DRIVER_E1000:
        sent = e1000_send_packet(s_tx_frame, copied);
        break;
    case ETH_DRIVER_IGB:
        sent = igb_send_packet(s_tx_frame, copied);
        break;
    case ETH_DRIVER_RTL8168:
        sent = rtl8168_send_packet(s_tx_frame, copied);
        break;
    case ETH_DRIVER_RTL8139:
        sent = rtl8139_send_packet(s_tx_frame, copied);
        break;
    default:
        return ERR_IF;
    }

    if (!sent)
        return ERR_MEM; /* Queue full / device not ready. */

    s_tx_bytes += copied;
    network_note_tx_bytes(copied);
    return ERR_OK;
}

static void rx_callback(void *data, uint32_t len)
{
    if (!s_current_netif || !s_current_netif->input || !data ||
        len < 14u || len > ETHERNET_FRAME_MAX)
        return;

    struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
    if (!p)
        return;

    uint32_t offset = 0;
    for (struct pbuf *q = p; q; q = q->next) {
        if (q->len > len - offset) {
            pbuf_free(p);
            return;
        }
        memcpy(q->payload, (const uint8_t *)data + offset, q->len);
        offset += q->len;
    }

    if (offset != len || s_current_netif->input(p, s_current_netif) != ERR_OK) {
        pbuf_free(p);
        return;
    }

    s_rx_bytes += len;
    network_note_rx_bytes(len);
}

err_t ethernetif_init(struct netif *nif)
{
    if (!nif)
        return ERR_ARG;

    nif->name[0] = 'e';
    nif->name[1] = 'n';
    nif->output = etharp_output;
    nif->linkoutput = low_level_output;
    nif->mtu = 1500;
    nif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP;

    if (!driver_start()) {
        s_current_netif = NULL;
        return ERR_IF;
    }

    nif->hwaddr_len = 6;
    switch (s_driver) {
    case ETH_DRIVER_E1000:
        memcpy(nif->hwaddr, e1000_mac, 6);
        e1000_set_rx_callback(rx_callback);
        break;
    case ETH_DRIVER_IGB:
        memcpy(nif->hwaddr, igb_mac, 6);
        igb_set_rx_callback(rx_callback);
        break;
    case ETH_DRIVER_RTL8168:
        memcpy(nif->hwaddr, rtl8168_mac, 6);
        rtl8168_set_rx_callback(rx_callback);
        break;
    case ETH_DRIVER_RTL8139:
        memcpy(nif->hwaddr, rtl8139_mac, 6);
        rtl8139_set_rx_callback(rx_callback);
        break;
    default:
        return ERR_IF;
    }

    if (s_driver == ETH_DRIVER_E1000)
        s_irq_kind = e1000_enable_interrupts(nic_irq_notify);
    else if (s_driver == ETH_DRIVER_IGB)
        s_irq_kind = igb_enable_interrupts(nic_irq_notify);
    kprintf("[NET] %s: %s%s\n", ethernetif_driver_name(),
            s_irq_kind ? "interrupt-driven via " : "polled", s_irq_kind ? s_irq_kind : "");

    s_current_netif = nif;
    return ERR_OK;
}

void ethernetif_poll(struct netif *nif)
{
    if (!nif || nif != s_current_netif)
        return;

    /* Interrupt mode: drain rings only after an event, plus a slow safety
     * poll in case a message is ever lost. */
    if (s_irq_kind) {
        uint32_t events = s_irq_events;
        uint64_t now = pit_get_ticks();
        uint32_t freq = pit_get_frequency();
        if (events == s_irq_seen && freq && now - s_last_poll_tick < freq / 4)
            return;
        s_irq_seen = events;
        s_last_poll_tick = now;
    }

    switch (s_driver) {
    case ETH_DRIVER_E1000:
        e1000_poll();
        break;
    case ETH_DRIVER_IGB:
        igb_poll();
        break;
    case ETH_DRIVER_RTL8168:
        rtl8168_poll();
        break;
    case ETH_DRIVER_RTL8139:
        rtl8139_poll();
        break;
    default:
        break;
    }
}

bool ethernetif_is_ready(void)
{
    return s_driver != ETH_DRIVER_NONE && s_current_netif != NULL;
}

bool ethernetif_link_is_up(void)
{
    if (!ethernetif_is_ready())
        return false;
    if (s_driver == ETH_DRIVER_E1000)
        return e1000_is_link_up();
    if (s_driver == ETH_DRIVER_IGB)
        return igb_is_link_up();
    if (s_driver == ETH_DRIVER_RTL8168)
        return rtl8168_link_is_up();
    if (s_driver == ETH_DRIVER_RTL8139)
        return rtl8139_is_link_up();
    return false;
}

const char *ethernetif_driver_name(void)
{
    switch (s_driver) {
    case ETH_DRIVER_E1000: return "Intel E1000";
    case ETH_DRIVER_IGB: return "Intel igb/igc";
    case ETH_DRIVER_RTL8168: return "Realtek RTL8168";
    case ETH_DRIVER_RTL8139: return "Realtek RTL8139";
    default: return "No Ethernet adapter";
    }
}

uint32_t ethernetif_tx_bytes(void) { return s_tx_bytes; }
uint32_t ethernetif_rx_bytes(void) { return s_rx_bytes; }

const uint8_t *ethernetif_mac_address(void)
{
    if (s_driver == ETH_DRIVER_E1000) return e1000_mac;
    if (s_driver == ETH_DRIVER_IGB) return igb_mac;
    if (s_driver == ETH_DRIVER_RTL8168) return rtl8168_mac;
    if (s_driver == ETH_DRIVER_RTL8139) return rtl8139_mac;
    return NULL;
}
