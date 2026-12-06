/*
 * ZarqaaOS network subsystem.
 *
 * Hardware: PCI Ethernet drivers (E1000 / RTL8168 / RTL8139).
 * Protocols: lwIP (BSD-licensed upstream TCP/IP stack).
 * Wi-Fi scanning is deliberately not simulated: it returns no results until
 * an actual chipset-specific 802.11 driver and authentication stack exist.
 */
#include "drivers/network.h"
#include "drivers/pit.h"
#include "drivers/ethernetif.h"
#include "zarqaa/string.h"
#include "lwip/init.h"
#include "lwip/err.h"
#include "lwip/netif.h"
#include "lwip/timeouts.h"
#include "lwip/dhcp.h"
#include "lwip/dns.h"
#include "lwip/ip4_addr.h"

extern void kprintf(const char *fmt, ...);

static struct network_state s_state;
static bool s_initialized;
static bool s_listener_ready;
static bool s_listener_disconnected;
static bool s_admin_enabled;
#define MAX_NET_LISTENERS 8
static network_listener_cb s_listeners[MAX_NET_LISTENERS];
static uint8_t s_listener_count;

uint32_t sys_now(void)
{
    return pit_get_ticks(); /* Zarqaa PIT is configured at 1000 Hz. */
}

/* PRNG backing LWIP_RAND() (include/net/arch/cc.h) and mbedtls's rand() shim.
 * Seed derives from PIT ticks so consecutive boots differ under QEMU. */
int net_rand(int range)
{
    static uint32_t seed = 0;
    if (range <= 0) return 0;
    if (seed == 0) seed = 0x12345678u ^ pit_get_ticks();
    seed = (1103515245u * seed + 12345u) % 2147483648u;
    return (int)(seed % (uint32_t)range);
}

static void copy_ipv4(char dst[16], const ip4_addr_t *addr)
{
    if (!dst || !addr) return;
    uint8_t a = ip4_addr_get_byte(addr, 0);
    uint8_t b = ip4_addr_get_byte(addr, 1);
    uint8_t c = ip4_addr_get_byte(addr, 2);
    uint8_t d = ip4_addr_get_byte(addr, 3);
    /* Bounded decimal conversion without relying on snprintf in the kernel. */
    char tmp[4][4];
    uint8_t values[4] = { a, b, c, d };
    for (int i = 0; i < 4; ++i) {
        uint8_t v = values[i];
        int p = 0;
        if (v >= 100) tmp[i][p++] = (char)('0' + v / 100);
        if (v >= 10) tmp[i][p++] = (char)('0' + (v / 10) % 10);
        tmp[i][p++] = (char)('0' + v % 10);
        tmp[i][p] = '\0';
    }
    dst[0] = '\0';
    for (int i = 0; i < 4; ++i) {
        if (i) strcat(dst, ".");
        strcat(dst, tmp[i]);
    }
}

static void format_mac(char dst[18], const uint8_t *mac)
{
    static const char hex[] = "0123456789ABCDEF";
    if (!dst || !mac) { if (dst) strcpy(dst, "--:--:--:--:--:--"); return; }
    for (int i = 0; i < 6; ++i) {
        dst[i * 3] = hex[(mac[i] >> 4) & 0xF];
        dst[i * 3 + 1] = hex[mac[i] & 0xF];
        if (i != 5) dst[i * 3 + 2] = ':';
    }
    dst[17] = '\0';
}

static void notify_listeners(network_event_t event)
{
    for (uint8_t i = 0; i < s_listener_count; ++i) {
        if (s_listeners[i])
            s_listeners[i](event);
    }
}

void network_register_listener(network_listener_cb callback)
{
    if (!callback) return;
    for (uint8_t i = 0; i < s_listener_count; ++i) {
        if (s_listeners[i] == callback) {
            if (s_state.dhcp_bound) callback(NETWORK_EVENT_READY);
            return;
        }
    }
    if (s_listener_count >= MAX_NET_LISTENERS) return;
    s_listeners[s_listener_count++] = callback;
    if (s_state.dhcp_bound) callback(NETWORK_EVENT_READY);
}

void network_note_tx_bytes(uint32_t bytes)
{
    s_state.bytes_sent += bytes;
}

void network_note_rx_bytes(uint32_t bytes)
{
    s_state.bytes_recv += bytes;
}

void network_init(void)
{
    memset(&s_state, 0, sizeof(s_state));
    s_state.connected_index = -1;
    s_state.pending_index = -1;
    strcpy(s_state.ip_address, "0.0.0.0");
    strcpy(s_state.gateway, "0.0.0.0");
    strcpy(s_state.dns_address, "0.0.0.0");
    strcpy(s_state.adapter_name, "No Ethernet adapter");
    strcpy(s_state.mac_address, "--:--:--:--:--:--");
    s_admin_enabled = true;
    s_state.admin_enabled = true;

    lwip_init();
    extern void dns_manager_init(void);
    dns_manager_init();

    ip4_addr_t ipaddr, netmask, gw;
    IP4_ADDR(&ipaddr, 0, 0, 0, 0);
    IP4_ADDR(&netmask, 0, 0, 0, 0);
    IP4_ADDR(&gw, 0, 0, 0, 0);

    if (!netif_add(&netif, &ipaddr, &netmask, &gw, NULL, ethernetif_init, netif_input)) {
        kprintf("[NET] No supported physical Ethernet adapter found.\n");
        s_state.status = NET_DISCONNECTED;
        s_initialized = true;
        return;
    }

    netif_set_default(&netif);
    netif_set_up(&netif);
    s_state.adapter_present = ethernetif_is_ready();
    strcpy(s_state.adapter_name, ethernetif_driver_name());
    format_mac(s_state.mac_address, ethernetif_mac_address());

    if (ethernetif_link_is_up())
        netif_set_link_up(&netif);
    else
        netif_set_link_down(&netif);

    if (s_state.adapter_present && dhcp_start(&netif) == ERR_OK) {
        kprintf("[NET] DHCP client started on %s (%s).\n",
                s_state.adapter_name, s_state.mac_address);
    } else {
        kprintf("[NET] Ethernet adapter present but DHCP did not start.\n");
    }

    s_initialized = true;
}

void network_tick(void)
{
    if (!s_initialized || !s_state.adapter_present || !s_admin_enabled)
        return;

    ethernetif_poll(&netif);
    sys_check_timeouts();

    bool link_now = ethernetif_link_is_up();
    if (link_now && !netif_is_link_up(&netif))
        netif_set_link_up(&netif);
    else if (!link_now && netif_is_link_up(&netif))
        netif_set_link_down(&netif);

    bool bound = link_now && dhcp_supplied_address(&netif);
    if (bound) {
        copy_ipv4(s_state.ip_address, netif_ip4_addr(&netif));
        copy_ipv4(s_state.gateway, netif_ip4_gw(&netif));
        const ip4_addr_t *dns = dns_getserver(0);
        copy_ipv4(s_state.dns_address, dns);
        s_state.dhcp_bound = true;
        s_state.status = NET_CONNECTED;
        s_state.speed_mbps = 0; /* Link speed is driver-specific; do not fabricate it. */
        if (!s_listener_ready) {
            s_listener_ready = true;
            s_listener_disconnected = false;
            notify_listeners(NETWORK_EVENT_READY);
            kprintf("[NET] DHCP lease: %s gateway %s DNS %s (NIC interrupts so far: %u)\n",
                    s_state.ip_address, s_state.gateway, s_state.dns_address,
                    ethernetif_irq_events());
        }
    } else {
        s_state.dhcp_bound = false;
        strcpy(s_state.ip_address, "0.0.0.0");
        strcpy(s_state.gateway, "0.0.0.0");
        if (link_now) {
            s_state.status = NET_CONNECTING;
        } else {
            s_state.status = NET_DISCONNECTED;
        }
        if (s_listener_ready && !s_listener_disconnected) {
            s_listener_disconnected = true;
            s_listener_ready = false;
            notify_listeners(NETWORK_EVENT_DISCONNECTED);
        }
    }
}

int network_scan(void)
{
    /* A wired Ethernet NIC cannot scan 802.11 SSIDs. Never return fake APs. */
    s_state.network_count = 0;
    return 0;
}

bool network_connect(int index)
{
    (void)index;
    return false; /* No 802.11 radio/association driver is present. */
}

void network_disconnect(void)
{
    if (!s_state.adapter_present || !s_admin_enabled)
        return;
    dhcp_release_and_stop(&netif);
    netif_set_down(&netif);
    netif_set_link_down(&netif);
    s_admin_enabled = false;
    s_state.admin_enabled = false;
    s_state.dhcp_bound = false;
    s_state.link_up = false;
    s_state.status = NET_DISCONNECTED;
    strcpy(s_state.ip_address, "0.0.0.0");
    strcpy(s_state.gateway, "0.0.0.0");
}

bool network_renew_dhcp(void)
{
    if (!s_state.adapter_present)
        return false;
    if (!s_admin_enabled) {
        s_admin_enabled = true;
        s_state.admin_enabled = true;
        netif_set_up(&netif);
        if (ethernetif_link_is_up())
            netif_set_link_up(&netif);
    }
    dhcp_release_and_stop(&netif);
    return dhcp_start(&netif) == ERR_OK;
}

struct network_state *network_get_state(void)
{
    s_state.adapter_present = ethernetif_is_ready();
    s_state.link_up = s_state.adapter_present && s_admin_enabled && ethernetif_link_is_up();
    s_state.admin_enabled = s_admin_enabled;
    s_state.bytes_sent = ethernetif_tx_bytes();
    s_state.bytes_recv = ethernetif_rx_bytes();
    return &s_state;
}

int network_get_signal(void)
{
    return 0; /* Ethernet does not have Wi-Fi RSSI. */
}

const char *network_get_ssid(void)
{
    return s_state.adapter_present ? "Ethernet" : "";
}
