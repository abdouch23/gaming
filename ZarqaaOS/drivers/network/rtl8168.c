/*
 * Realtek RTL8168/RTL810xE PCI Ethernet driver.
 * Uses polling instead of device IRQs until Zarqaa has a verified IRQ lifecycle.
 * DMA buffers are allocated below 4 GiB for broad RTL8168 compatibility.
 */
#include "drivers/rtl8168.h"
#include "kernel/pci.h"
#include "kernel/pmm.h"
#include "kernel/vmm.h"
#include "kernel/early_boot_log.h"
#include "zarqaa/string.h"

#define NUM_TX_DESC 128u
#define NUM_RX_DESC 128u
#define RX_BUF_SIZE 1536u
#define TX_MAX_SIZE 1514u
#define DESC_OWN (1u << 31)
#define DESC_EOR (1u << 30)
#define DESC_FS  (1u << 29)
#define DESC_LS  (1u << 28)

extern uint64_t hhdm_offset;
extern uint64_t *kernel_pml4;
extern void kprintf(const char *fmt, ...);

struct rtl8168_desc {
    volatile uint32_t opts1;
    volatile uint32_t opts2;
    volatile uint64_t addr;
} __attribute__((packed, aligned(16)));

static uint64_t mmio_base_phys;
static volatile uint8_t *mmio_base;
static struct rtl8168_desc *tx_desc;
static struct rtl8168_desc *rx_desc;
static uint64_t tx_desc_phys, rx_desc_phys;
static uint8_t *rx_buffers[NUM_RX_DESC];
static uint8_t *tx_buffers[NUM_TX_DESC];
static uint64_t rx_buffer_phys[NUM_RX_DESC];
static uint64_t tx_buffer_phys[NUM_TX_DESC];
static uint16_t tx_cur, rx_cur;
static bool s_ready;

uint8_t rtl8168_mac[6];
bool rtl8168_is_found;
static rtl8168_rx_callback_t rx_cb;

void rtl8168_set_rx_callback(rtl8168_rx_callback_t cb) { rx_cb = cb; }

static uint8_t mmio_read8(uint32_t reg) { return *(volatile uint8_t *)(mmio_base + reg); }
static uint16_t mmio_read16(uint32_t reg) { return *(volatile uint16_t *)(mmio_base + reg); }
static uint32_t mmio_read32(uint32_t reg) { return *(volatile uint32_t *)(mmio_base + reg); }
static void mmio_write8(uint32_t reg, uint8_t val) { *(volatile uint8_t *)(mmio_base + reg) = val; }
static void mmio_write16(uint32_t reg, uint16_t val) { *(volatile uint16_t *)(mmio_base + reg) = val; }
static void mmio_write32(uint32_t reg, uint32_t val) { *(volatile uint32_t *)(mmio_base + reg) = val; }

static void release_dma(void)
{
    for (uint32_t i = 0; i < NUM_RX_DESC; ++i) {
        if (rx_buffer_phys[i]) pmm_free(rx_buffer_phys[i]);
        rx_buffer_phys[i] = 0; rx_buffers[i] = NULL;
    }
    for (uint32_t i = 0; i < NUM_TX_DESC; ++i) {
        if (tx_buffer_phys[i]) pmm_free(tx_buffer_phys[i]);
        tx_buffer_phys[i] = 0; tx_buffers[i] = NULL;
    }
    if (tx_desc_phys) pmm_free(tx_desc_phys);
    if (rx_desc_phys) pmm_free(rx_desc_phys);
    tx_desc_phys = rx_desc_phys = 0;
    tx_desc = rx_desc = NULL;
}

static bool alloc_dma(void)
{
    tx_desc_phys = pmm_alloc_low32();
    rx_desc_phys = pmm_alloc_low32();
    if (!tx_desc_phys || !rx_desc_phys) return false;
    tx_desc = (struct rtl8168_desc *)(hhdm_offset + tx_desc_phys);
    rx_desc = (struct rtl8168_desc *)(hhdm_offset + rx_desc_phys);
    memset(tx_desc, 0, PAGE_SIZE);
    memset(rx_desc, 0, PAGE_SIZE);

    for (uint32_t i = 0; i < NUM_RX_DESC; ++i) {
        rx_buffer_phys[i] = pmm_alloc_low32();
        if (!rx_buffer_phys[i]) return false;
        rx_buffers[i] = (uint8_t *)(hhdm_offset + rx_buffer_phys[i]);
        memset(rx_buffers[i], 0, PAGE_SIZE);
        rx_desc[i].addr = rx_buffer_phys[i];
        rx_desc[i].opts2 = 0;
        rx_desc[i].opts1 = RX_BUF_SIZE | DESC_OWN | (i == NUM_RX_DESC - 1 ? DESC_EOR : 0);
    }
    for (uint32_t i = 0; i < NUM_TX_DESC; ++i) {
        tx_buffer_phys[i] = pmm_alloc_low32();
        if (!tx_buffer_phys[i]) return false;
        tx_buffers[i] = (uint8_t *)(hhdm_offset + tx_buffer_phys[i]);
        memset(tx_buffers[i], 0, PAGE_SIZE);
        tx_desc[i].addr = tx_buffer_phys[i];
        tx_desc[i].opts1 = (i == NUM_TX_DESC - 1 ? DESC_EOR : 0);
    }
    return true;
}

static bool map_mmio(const pci_device_t *dev)
{
    uint32_t bar = dev->bar[2]; /* RTL8168 commonly exposes MMIO in BAR2. */
    if (bar == 0 || (bar & 1u)) return false;
    uint64_t phys = (uint64_t)(bar & ~0x0Fu);
    if ((bar & 0x06u) == 0x04u) phys |= (uint64_t)dev->bar[3] << 32;
    if (phys == 0 || phys > 0x0000FFFFFFFFF000ull) return false;

    mmio_base_phys = phys;
    for (uint32_t off = 0; off < 4u * PAGE_SIZE; off += PAGE_SIZE) {
        vmm_map_mmio(kernel_pml4, hhdm_offset + phys + off, phys + off,
                     PTE_PRESENT | PTE_WRITABLE | PTE_CACHE_DISABLE);
    }
    mmio_base = (volatile uint8_t *)(hhdm_offset + phys);
    return true;
}

bool rtl8168_init(void)
{
    if (s_ready) return true;

    const pci_device_t *dev = pci_find_device(RTL8168_VENDOR_ID, RTL8168_DEVICE_ID);
    if (!dev) dev = pci_find_device(RTL8168_VENDOR_ID, RTL8136_DEVICE_ID);
    if (!dev) return false;

    uint16_t command = pci_read_config_word(dev->bus, dev->device, dev->function, 0x04);
    command |= (1u << 1) | (1u << 2); /* MMIO + bus master */
    pci_write_config_word(dev->bus, dev->device, dev->function, 0x04, command);

    if (!map_mmio(dev)) {
        early_blog(BLOG_FAIL, "RTL8168", "No valid MMIO BAR2.");
        return false;
    }

    /* Software reset; wait for the device to clear the reset bit. */
    mmio_write8(0x37, 0x10);
    uint32_t timeout = 1000000;
    while ((mmio_read8(0x37) & 0x10u) && timeout--) __asm__ volatile("pause");
    if (!timeout) {
        early_blog(BLOG_FAIL, "RTL8168", "Reset timed out.");
        mmio_base = NULL;
        return false;
    }

    uint32_t mac_low = mmio_read32(0x00);
    uint16_t mac_high = mmio_read16(0x04);
    rtl8168_mac[0] = (uint8_t)mac_low;
    rtl8168_mac[1] = (uint8_t)(mac_low >> 8);
    rtl8168_mac[2] = (uint8_t)(mac_low >> 16);
    rtl8168_mac[3] = (uint8_t)(mac_low >> 24);
    rtl8168_mac[4] = (uint8_t)mac_high;
    rtl8168_mac[5] = (uint8_t)(mac_high >> 8);
    if ((rtl8168_mac[0] | rtl8168_mac[1] | rtl8168_mac[2] |
         rtl8168_mac[3] | rtl8168_mac[4] | rtl8168_mac[5]) == 0 ||
        (rtl8168_mac[0] & rtl8168_mac[1] & rtl8168_mac[2] &
         rtl8168_mac[3] & rtl8168_mac[4] & rtl8168_mac[5]) == 0xFF) {
        early_blog(BLOG_FAIL, "RTL8168", "Invalid MAC address.");
        mmio_base = NULL;
        return false;
    }

    if (!alloc_dma()) {
        early_blog(BLOG_FAIL, "RTL8168", "DMA allocation failed.");
        release_dma();
        mmio_base = NULL;
        return false;
    }

    /* Configure descriptor rings and receive/transmit units. */
    mmio_write8(0x50, 0xC0);
    mmio_write32(0x20, (uint32_t)tx_desc_phys);
    mmio_write32(0x24, (uint32_t)(tx_desc_phys >> 32));
    mmio_write32(0xE4, (uint32_t)rx_desc_phys);
    mmio_write32(0xE8, (uint32_t)(rx_desc_phys >> 32));
    mmio_write16(0xDA, RX_BUF_SIZE);
    mmio_write32(0x44, 0x0000078Fu);
    mmio_write32(0x40, (3u << 24));
    mmio_write16(0x3E, 0xFFFFu); /* Clear pending ISR bits. */
    mmio_write16(0x3C, 0);      /* Polling mode: no unhandled device IRQ. */
    mmio_write8(0x37, 0x0C);    /* Enable RX + TX. */

    tx_cur = rx_cur = 0;
    __asm__ volatile("sfence" ::: "memory");
    s_ready = true;
    rtl8168_is_found = true;
    early_blog(BLOG_OK, "RTL8168", "Realtek Ethernet DMA rings initialized.");
    kprintf("[RTL8168] Ready: %02x:%02x:%02x:%02x:%02x:%02x link=%s\n",
            rtl8168_mac[0], rtl8168_mac[1], rtl8168_mac[2],
            rtl8168_mac[3], rtl8168_mac[4], rtl8168_mac[5],
            rtl8168_link_is_up() ? "up" : "down");
    return true;
}

bool rtl8168_send_packet(const void *data, uint32_t len)
{
    if (!s_ready || !data || len == 0 || len > TX_MAX_SIZE) return false;
    struct rtl8168_desc *desc = &tx_desc[tx_cur];
    if (desc->opts1 & DESC_OWN) return false;

    uint32_t tx_len = len < 60u ? 60u : len;
    memcpy(tx_buffers[tx_cur], data, len);
    if (tx_len > len) memset(tx_buffers[tx_cur] + len, 0, tx_len - len);

    uint32_t flags = tx_len | DESC_FS | DESC_LS | DESC_OWN;
    if (tx_cur == NUM_TX_DESC - 1) flags |= DESC_EOR;
    __asm__ volatile("sfence" ::: "memory");
    desc->opts1 = flags;
    mmio_write8(0x38, 0x40); /* Normal-priority TX poll demand. */
    tx_cur = (uint16_t)((tx_cur + 1u) % NUM_TX_DESC);
    return true;
}

void rtl8168_poll(void)
{
    if (!s_ready) return;

    uint16_t status = mmio_read16(0x3E);
    if (status) mmio_write16(0x3E, status);

    /* Poll completed RX descriptors even when the interrupt status is masked. */
    for (uint32_t budget = 0; budget < NUM_RX_DESC; ++budget) {
        struct rtl8168_desc *desc = &rx_desc[rx_cur];
        uint32_t opts = desc->opts1;
        if (opts & DESC_OWN) break;
        __asm__ volatile("lfence" ::: "memory");
        uint32_t len = opts & 0x3FFFu;
        if (len >= 4u && len <= RX_BUF_SIZE && !(opts & 0x003E0000u) && rx_cb)
            rx_cb(rx_buffers[rx_cur], len - 4u);

        desc->opts2 = 0;
        desc->opts1 = RX_BUF_SIZE | DESC_OWN | (rx_cur == NUM_RX_DESC - 1 ? DESC_EOR : 0);
        __asm__ volatile("sfence" ::: "memory");
        rx_cur = (uint16_t)((rx_cur + 1u) % NUM_RX_DESC);
    }
}

bool rtl8168_link_is_up(void)
{
    /* RTL8168 PHYstatus bit 1 reports LinkSts; bit 0 is FullDup. */
    return s_ready && ((mmio_read8(0x6C) & 0x02u) != 0);
}
