#ifndef DRIVERS_NETWORK_H
#define DRIVERS_NETWORK_H

#include "zarqaa/types.h"

#define MAX_NETWORKS 12
#define SSID_MAX_LEN 32

typedef struct {
    char ssid[SSID_MAX_LEN];
    int signal;
    bool encrypted;
    bool connected;
} wifi_network_t;

enum net_status {
    NET_DISCONNECTED,
    NET_CONNECTING,
    NET_CONNECTED
};

typedef enum {
    NETWORK_EVENT_READY,
    NETWORK_EVENT_DISCONNECTED
} network_event_t;

typedef void (*network_listener_cb)(network_event_t event);

struct network_state {
    /* Legacy Wi-Fi fields are retained for ABI/source compatibility. A Wi-Fi
       scan returns zero until a real wireless chipset driver is implemented. */
    enum net_status status;
    int connected_index;
    int network_count;
    wifi_network_t networks[MAX_NETWORKS];
    int connect_timer;
    int pending_index;
    uint32_t bytes_sent;
    uint32_t bytes_recv;
    char ip_address[16];
    char gateway[16];
    int speed_mbps;

    /* Real wired Ethernet state. */
    bool adapter_present;
    bool link_up;
    bool dhcp_bound;
    bool admin_enabled;
    char adapter_name[40];
    char mac_address[18];
    char dns_address[16];
};

void network_init(void);
void network_tick(void);
int network_scan(void);                 /* Wi-Fi discovery; returns 0 without a radio driver. */
bool network_connect(int index);        /* Unsupported until a wireless driver is installed. */
void network_disconnect(void);           /* Disable the active Ethernet interface. */
bool network_renew_dhcp(void);           /* Re-enable Ethernet and renew DHCP. */
struct network_state *network_get_state(void);
int network_get_signal(void);            /* Always 0 for wired Ethernet. */
const char *network_get_ssid(void);      /* Returns "Ethernet" for a wired interface. */
void network_register_listener(network_listener_cb callback);
void network_note_tx_bytes(uint32_t bytes);
void network_note_rx_bytes(uint32_t bytes);

#endif
