/*
 * Realtek RTL8139 10/100 Ethernet driver for ZarqaaOS.
 * Register layout and DMA flow follow the published RTL8139 programming
 * interface. This is an original ZarqaaOS implementation.
 */
#include "drivers/rtl8139.h"
#include "kernel/pci.h"
#include "kernel/pmm.h"
#include "zarqaa/string.h"

extern uint64_t hhdm_offset;
extern void kprintf(const char *fmt, ...);

#define REG_MAC0       0x00
#define REG_TX_STATUS0 0x10
#define REG_TX_ADDR0   0x20
#define REG_RX_BUF     0x30
#define REG_COMMAND    0x37
#define REG_CAPR       0x38
#define REG_CBR        0x3A
#define REG_IMR        0x3C
#define REG_ISR        0x3E
#define REG_TX_CONFIG  0x40
#define REG_RX_CONFIG  0x44
#define REG_CONFIG1    0x52

#define RX_RING_SIZE   8192u
#define RX_RING_PAD    16u
#define RX_WRAP_PAD    1536u
#define RX_ALLOC_SIZE  (RX_RING_SIZE + RX_RING_PAD + RX_WRAP_PAD)
#define MAX_FRAME_SIZE 1514u
#define TX_SLOT_COUNT  4u
#define CMD_BUFE       0x01u
#define CMD_RESET      0x10u
#define CMD_RX_ENABLE  0x08u
#define CMD_TX_ENABLE  0x04u
#define ISR_ROK        0x0001u
#define ISR_RER        0x0002u
#define ISR_TOK        0x0004u
#define ISR_TER        0x0008u
#define ISR_RXOVW      0x0010u
#define TSD_OWN        (1u << 13)

static uint16_t s_io_base;
static uint8_t *s_rx_buffer;
static uint64_t s_rx_phys;
static uint16_t s_rx_offset;
static uint8_t s_tx_next;
static uint64_t s_tx_phys[TX_SLOT_COUNT];
static uint8_t *s_tx_buffer[TX_SLOT_COUNT];
static rtl8139_rx_callback_t s_rx_callback;
static bool s_ready;

uint8_t rtl8139_mac[6];

void rtl8139_set_rx_callback(rtl8139_rx_callback_t callback)
{
    s_rx_callback = callback;
}

static void rx_advance(uint32_t bytes)
{
    s_rx_offset = (uint16_t)((s_rx_offset + ((bytes + 3u) & ~3u)) & (RX_RING_SIZE - 1u));
    outw(s_io_base + REG_CAPR, (uint16_t)(s_rx_offset - 16u));
}

static bool alloc_dma_buffers(void)
{
    uint64_t pages = (RX_ALLOC_SIZE + PAGE_SIZE - 1u) / PAGE_SIZE;
    s_rx_phys = pmm_alloc_blocks_low32(pages);
    if (!s_rx_phys || s_rx_phys > 0xFFFFFFFFull ||
        s_rx_phys + pages * PAGE_SIZE - 1u > 0xFFFFFFFFull)
        return false;

    s_rx_buffer = (uint8_t *)(hhdm_offset + s_rx_phys);
    memset(s_rx_buffer, 0, pages * PAGE_SIZE);

    for (uint32_t i = 0; i < TX_SLOT_COUNT; ++i) {
        s_tx_phys[i] = pmm_alloc_low32();
        if (!s_tx_phys[i] || s_tx_phys[i] > 0xFFFFFFFFull)
            return false;
        s_tx_buffer[i] = (uint8_t *)(hhdm_offset + s_tx_phys[i]);
        memset(s_tx_buffer[i], 0, PAGE_SIZE);
    }
    return true;
}

bool rtl8139_init(void)
{
    if (s_ready)
        return true;

    const pci_device_t *dev = pci_find_device(RTL8139_VENDOR_ID, RTL8139_DEVICE_ID);
    if (!dev) {
        kprintf("[RTL8139] Device not found.\n");
        return false;
    }

    uint32_t bar0 = dev->bar[0];
    if ((bar0 & 1u) == 0) {
        kprintf("[RTL8139] BAR0 is not an I/O BAR.\n");
        return false;
    }
    s_io_base = (uint16_t)(bar0 & ~3u);
    if (s_io_base == 0) {
        kprintf("[RTL8139] Invalid I/O base.\n");
        return false;
    }

    uint16_t command = pci_read_config_word(dev->bus, dev->device, dev->function, 0x04);
    command |= (1u << 0) | (1u << 2); /* I/O space + bus mastering */
    pci_write_config_word(dev->bus, dev->device, dev->function, 0x04, command);

    outb(s_io_base + REG_CONFIG1, 0x00); /* Power on */
    outb(s_io_base + REG_COMMAND, CMD_RESET);
    uint32_t timeout = 1000000;
    while ((inb(s_io_base + REG_COMMAND) & CMD_RESET) && timeout--)
        __asm__ volatile("pause");
    if (timeout == 0) {
        kprintf("[RTL8139] Reset timed out.\n");
        return false;
    }

    if (!alloc_dma_buffers()) {
        kprintf("[RTL8139] DMA allocation failed or memory is above 4 GiB.\n");
        return false;
    }

    outl(s_io_base + REG_RX_BUF, (uint32_t)s_rx_phys);
    for (uint32_t i = 0; i < TX_SLOT_COUNT; ++i)
        outl(s_io_base + REG_TX_ADDR0 + (i * 4u), (uint32_t)s_tx_phys[i]);

    /* Polling mode: no unregistered hardware IRQ is enabled. */
    outw(s_io_base + REG_IMR, 0);
    outw(s_io_base + REG_ISR, 0xFFFF);
    outl(s_io_base + REG_RX_CONFIG, 0x0000008Fu); /* Accept phys/bcast/mcast + wrap */
    outl(s_io_base + REG_TX_CONFIG, 0x03000700u);

    s_rx_offset = 0;
    s_tx_next = 0;
    outw(s_io_base + REG_CAPR, 0xFFF0);
    outb(s_io_base + REG_COMMAND, CMD_RX_ENABLE | CMD_TX_ENABLE);

    uint32_t mac_low = inl(s_io_base + REG_MAC0);
    uint16_t mac_high = inw(s_io_base + REG_MAC0 + 4);
    rtl8139_mac[0] = (uint8_t)mac_low;
    rtl8139_mac[1] = (uint8_t)(mac_low >> 8);
    rtl8139_mac[2] = (uint8_t)(mac_low >> 16);
    rtl8139_mac[3] = (uint8_t)(mac_low >> 24);
    rtl8139_mac[4] = (uint8_t)mac_high;
    rtl8139_mac[5] = (uint8_t)(mac_high >> 8);

    if ((rtl8139_mac[0] | rtl8139_mac[1] | rtl8139_mac[2] |
         rtl8139_mac[3] | rtl8139_mac[4] | rtl8139_mac[5]) == 0) {
        kprintf("[RTL8139] Invalid all-zero MAC address.\n");
        return false;
    }

    s_ready = true;
    kprintf("[RTL8139] Ready at %02x:%02x.%u MAC %02x:%02x:%02x:%02x:%02x:%02x\n",
            dev->bus, dev->device, dev->function,
            rtl8139_mac[0], rtl8139_mac[1], rtl8139_mac[2],
            rtl8139_mac[3], rtl8139_mac[4], rtl8139_mac[5]);
    return true;
}

bool rtl8139_send_packet(const void *data, uint32_t len)
{
    if (!s_ready || !data || len == 0 || len > MAX_FRAME_SIZE)
        return false;

    uint8_t slot = s_tx_next;
    uint32_t tsd = inl(s_io_base + REG_TX_STATUS0 + ((uint32_t)slot * 4u));
    if ((tsd & TSD_OWN) == 0)
        return false; /* NIC has not finished DMA from this slot yet. */
    uint32_t tx_len = (len < 60u) ? 60u : len;
    memcpy(s_tx_buffer[slot], data, len);
    if (tx_len > len)
        memset(s_tx_buffer[slot] + len, 0, tx_len - len);

    outl(s_io_base + REG_TX_ADDR0 + ((uint32_t)slot * 4u), (uint32_t)s_tx_phys[slot]);
    outl(s_io_base + REG_TX_STATUS0 + ((uint32_t)slot * 4u), tx_len);
    s_tx_next = (uint8_t)((slot + 1u) % TX_SLOT_COUNT);
    return true;
}

static bool receive_one(void)
{
    if (inb(s_io_base + REG_COMMAND) & CMD_BUFE)
        return false;

    volatile uint16_t *header = (volatile uint16_t *)(s_rx_buffer + s_rx_offset);
    uint16_t status = header[0];
    uint16_t packet_len = header[1]; /* Includes four-byte FCS. */

    if (packet_len < 4u || packet_len > 1518u || (status & 0x01u) == 0) {
        /* Recover from a corrupt header by resynchronizing at CBR. */
        uint16_t cbr = inw(s_io_base + REG_CBR);
        s_rx_offset = (uint16_t)(cbr & (RX_RING_SIZE - 1u));
        outw(s_io_base + REG_CAPR, (uint16_t)(s_rx_offset - 16u));
        return false;
    }

    const uint8_t *packet = s_rx_buffer + s_rx_offset + 4u;
    uint32_t payload_len = (uint32_t)packet_len - 4u;
    if (payload_len <= MAX_FRAME_SIZE && s_rx_callback)
        s_rx_callback((void *)packet, payload_len);

    rx_advance((uint32_t)packet_len + 4u);
    return true;
}

void rtl8139_receive_packet(void)
{
    if (!s_ready)
        return;
    (void)receive_one();
}

void rtl8139_poll(void)
{
    if (!s_ready)
        return;

    uint16_t status = inw(s_io_base + REG_ISR);
    if (status)
        outw(s_io_base + REG_ISR, status); /* Write-one-to-clear before draining RX. */

    (void)status;
    /* The interrupt mask is disabled, so poll the RX ring on every network tick. */
    for (uint32_t budget = 0; budget < 64u; ++budget) {
        if (!receive_one())
            break;
    }
}

bool rtl8139_is_ready(void)
{
    return s_ready;
}

bool rtl8139_is_link_up(void)
{
    /* MediaStatus bit 2 is LinkFail on RTL8139. */
    return s_ready && ((inb(s_io_base + 0x58u) & (1u << 2)) == 0);
}
