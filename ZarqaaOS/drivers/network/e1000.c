/*
 * ZarqaaOS Intel 8254x / E1000 Ethernet driver.
 *
 * This is an original ZarqaaOS implementation of the published Intel 8254x
 * programming interface. SerenityOS is used as an open-source hardware-
 * compatibility reference; no SerenityOS source is copied into this file.
 * Interrupts are optional: e1000_enable_interrupts() adds MSI on parts that
 * support it, and the descriptor rings are still drained by e1000_poll().
 */
#include "drivers/e1000.h"
#include "kernel/pci.h"
#include "kernel/msi.h"
#include "kernel/driver.h"
#include "kernel/pmm.h"
#include "kernel/vmm.h"
#include "zarqaa/string.h"

extern uint64_t hhdm_offset;
extern uint64_t *kernel_pml4;
extern void kprintf(const char *fmt, ...);

#define E1000_REG_CTRL   0x0000
#define E1000_REG_STATUS 0x0008
#define E1000_REG_EERD   0x0014
#define E1000_REG_ICR    0x00C0
#define E1000_REG_IMS    0x00D0
#define E1000_REG_IMC    0x00D8
#define E1000_REG_RCTL   0x0100
#define E1000_REG_TCTL   0x0400
#define E1000_REG_TIPG   0x0410
#define E1000_REG_RDBAL  0x2800
#define E1000_REG_RDBAH  0x2804
#define E1000_REG_RDLEN  0x2808
#define E1000_REG_RDH    0x2810
#define E1000_REG_RDT    0x2818
#define E1000_REG_TDBAL  0x3800
#define E1000_REG_TDBAH  0x3804
#define E1000_REG_TDLEN  0x3808
#define E1000_REG_TDH    0x3810
#define E1000_REG_TDT    0x3818
#define E1000_REG_RAL    0x5400
#define E1000_REG_RAH    0x5404

#define E1000_CTRL_RST       (1u << 26)
#define E1000_STATUS_LU      (1u << 1)
#define E1000_EERD_START     (1u << 0)
#define E1000_EERD_DONE      (1u << 4)
#define E1000_RCTL_EN        (1u << 1)
#define E1000_RCTL_BAM       (1u << 15)
#define E1000_RCTL_SECRC     (1u << 26)
#define E1000_TCTL_EN        (1u << 1)
#define E1000_TCTL_PSP       (1u << 3)
#define E1000_TXD_CMD_EOP    (1u << 0)
#define E1000_TXD_CMD_IFCS   (1u << 1)
#define E1000_TXD_CMD_RS     (1u << 3)
#define E1000_DESC_DD        (1u << 0)
#define E1000_RX_BUFFER_SIZE 2048u
#define E1000_FRAME_MAX      1514u
#define E1000_NUM_RX_DESC    32u
#define E1000_NUM_TX_DESC    8u
#define E1000_MMIO_SIZE      0x20000u

struct e1000_rx_desc {
    volatile uint64_t address;
    volatile uint16_t length;
    volatile uint16_t checksum;
    volatile uint8_t status;
    volatile uint8_t errors;
    volatile uint16_t special;
} __attribute__((packed, aligned(16)));

struct e1000_tx_desc {
    volatile uint64_t address;
    volatile uint16_t length;
    volatile uint8_t checksum_offset;
    volatile uint8_t command;
    volatile uint8_t status;
    volatile uint8_t checksum_start;
    volatile uint16_t special;
} __attribute__((packed, aligned(16)));

static volatile uint8_t *s_mmio;
static uint64_t s_rx_ring_phys, s_tx_ring_phys;
static struct e1000_rx_desc *s_rx_desc;
static struct e1000_tx_desc *s_tx_desc;
static uint64_t s_rx_buffer_phys[E1000_NUM_RX_DESC];
static uint64_t s_tx_buffer_phys[E1000_NUM_TX_DESC];
static uint8_t *s_rx_buffer[E1000_NUM_RX_DESC];
static uint8_t *s_tx_buffer[E1000_NUM_TX_DESC];
static uint16_t s_rx_head, s_tx_tail;
static e1000_rx_callback_t s_rx_callback;
static bool s_ready;
static uint64_t s_mmio_phys;
static pci_device_t s_pci;
static void (*s_irq_notify)(void);

bool e1000_found;
uint8_t e1000_mac[6];

static inline uint32_t mmio_read32(uint32_t reg)
{
    return *(volatile uint32_t *)(s_mmio + reg);
}

static inline void mmio_write32(uint32_t reg, uint32_t value)
{
    *(volatile uint32_t *)(s_mmio + reg) = value;
}

void e1000_set_rx_callback(e1000_rx_callback_t callback)
{
    s_rx_callback = callback;
}

static bool map_mmio_bar(const pci_device_t *dev)
{
    uint32_t low = dev->bar[0];
    if ((low & 1u) != 0) {
        kprintf("[E1000] BAR0 is I/O space; expected MMIO.\n");
        return false;
    }

    uint64_t base = (uint64_t)(low & ~0x0Fu);
    if ((low & 0x06u) == 0x04u) {
        base |= (uint64_t)dev->bar[1] << 32;
    }
    if (base == 0 || base > 0x0000FFFFFFFFF000ull) {
        kprintf("[E1000] Invalid MMIO BAR: 0x%x%x\n",
                (uint32_t)(base >> 32), (uint32_t)base);
        return false;
    }

    s_mmio_phys = base;
    for (uint32_t off = 0; off < E1000_MMIO_SIZE; off += PAGE_SIZE) {
        vmm_map_mmio(kernel_pml4,
                     hhdm_offset + base + off,
                     base + off,
                     PTE_PRESENT | PTE_WRITABLE | PTE_CACHE_DISABLE);
    }
    s_mmio = (volatile uint8_t *)(hhdm_offset + base);
    return true;
}

static bool wait_reg_clear(uint32_t reg, uint32_t mask, uint32_t limit)
{
    while (limit--) {
        if ((mmio_read32(reg) & mask) == 0)
            return true;
        __asm__ volatile("pause");
    }
    return false;
}

static uint16_t eeprom_read(uint8_t word)
{
    mmio_write32(E1000_REG_EERD, E1000_EERD_START | ((uint32_t)word << 8));
    for (uint32_t i = 0; i < 100000; ++i) {
        uint32_t value = mmio_read32(E1000_REG_EERD);
        if (value & E1000_EERD_DONE)
            return (uint16_t)(value >> 16);
        __asm__ volatile("pause");
    }
    return 0xFFFF;
}

static bool read_mac_address(void)
{
    uint16_t w0 = eeprom_read(0);
    uint16_t w1 = eeprom_read(1);
    uint16_t w2 = eeprom_read(2);

    if (w0 != 0xFFFF && w1 != 0xFFFF && w2 != 0xFFFF &&
        (w0 | w1 | w2) != 0 && (w0 & w1 & w2) != 0xFFFF) {
        e1000_mac[0] = (uint8_t)w0;
        e1000_mac[1] = (uint8_t)(w0 >> 8);
        e1000_mac[2] = (uint8_t)w1;
        e1000_mac[3] = (uint8_t)(w1 >> 8);
        e1000_mac[4] = (uint8_t)w2;
        e1000_mac[5] = (uint8_t)(w2 >> 8);
    } else {
        uint32_t ral = mmio_read32(E1000_REG_RAL);
        uint32_t rah = mmio_read32(E1000_REG_RAH);
        if (!(rah & (1u << 31)))
            return false;
        e1000_mac[0] = (uint8_t)ral;
        e1000_mac[1] = (uint8_t)(ral >> 8);
        e1000_mac[2] = (uint8_t)(ral >> 16);
        e1000_mac[3] = (uint8_t)(ral >> 24);
        e1000_mac[4] = (uint8_t)rah;
        e1000_mac[5] = (uint8_t)(rah >> 8);
    }

    return ((e1000_mac[0] | e1000_mac[1] | e1000_mac[2] |
             e1000_mac[3] | e1000_mac[4] | e1000_mac[5]) != 0) &&
           ((e1000_mac[0] & e1000_mac[1] & e1000_mac[2] &
             e1000_mac[3] & e1000_mac[4] & e1000_mac[5]) != 0xFF);
}

static bool alloc_dma_memory(void)
{
    s_rx_ring_phys = pmm_alloc_low32();
    s_tx_ring_phys = pmm_alloc_low32();
    if (!s_rx_ring_phys || !s_tx_ring_phys)
        return false;

    s_rx_desc = (struct e1000_rx_desc *)(hhdm_offset + s_rx_ring_phys);
    s_tx_desc = (struct e1000_tx_desc *)(hhdm_offset + s_tx_ring_phys);
    memset(s_rx_desc, 0, PAGE_SIZE);
    memset(s_tx_desc, 0, PAGE_SIZE);

    for (uint32_t i = 0; i < E1000_NUM_RX_DESC; ++i) {
        s_rx_buffer_phys[i] = pmm_alloc_low32();
        if (!s_rx_buffer_phys[i])
            return false;
        s_rx_buffer[i] = (uint8_t *)(hhdm_offset + s_rx_buffer_phys[i]);
        memset(s_rx_buffer[i], 0, PAGE_SIZE);
        s_rx_desc[i].address = s_rx_buffer_phys[i];
        s_rx_desc[i].status = 0;
    }

    for (uint32_t i = 0; i < E1000_NUM_TX_DESC; ++i) {
        s_tx_buffer_phys[i] = pmm_alloc_low32();
        if (!s_tx_buffer_phys[i])
            return false;
        s_tx_buffer[i] = (uint8_t *)(hhdm_offset + s_tx_buffer_phys[i]);
        memset(s_tx_buffer[i], 0, PAGE_SIZE);
        s_tx_desc[i].address = s_tx_buffer_phys[i];
        s_tx_desc[i].status = E1000_DESC_DD;
    }
    return true;
}

static bool e1000_driver_init(const pci_device_t *dev)
{
    if (s_ready)
        return true;
    if (!dev || dev->class_code != 0x02 || dev->subclass != 0x00 ||
        dev->vendor_id != E1000_VENDOR_ID)
        return false;

    switch (dev->device_id) {
    case 0x100E: /* 82540EM, QEMU default e1000 */
    case 0x100F: /* 82545EM */
    case 0x1004: /* 82543GC */
    case 0x10D3: /* 82574L */
    case 0x1019: /* 82547EI */
        break;
    default:
        return false;
    }

    uint16_t command = pci_read_config_word(dev->bus, dev->device, dev->function, 0x04);
    command |= (1u << 1) | (1u << 2); /* Memory space + bus mastering */
    pci_write_config_word(dev->bus, dev->device, dev->function, 0x04, command);

    if (!map_mmio_bar(dev))
        return false;

    /* Reset controller and mask all device interrupts: the network stack polls. */
    mmio_write32(E1000_REG_IMC, 0xFFFFFFFFu);
    mmio_write32(E1000_REG_CTRL, mmio_read32(E1000_REG_CTRL) | E1000_CTRL_RST);
    if (!wait_reg_clear(E1000_REG_CTRL, E1000_CTRL_RST, 1000000)) {
        kprintf("[E1000] Controller reset timed out.\n");
        return false;
    }
    mmio_write32(E1000_REG_IMC, 0xFFFFFFFFu);
    (void)mmio_read32(E1000_REG_ICR); /* Clear any pending cause bits. */

    if (!read_mac_address()) {
        kprintf("[E1000] Could not read a valid MAC address.\n");
        return false;
    }

    if (!alloc_dma_memory()) {
        kprintf("[E1000] DMA allocation failed.\n");
        return false;
    }

    /* Receive ring: descriptors are 16-byte aligned, ring length is 128-byte aligned. */
    mmio_write32(E1000_REG_RDBAL, (uint32_t)s_rx_ring_phys);
    mmio_write32(E1000_REG_RDBAH, (uint32_t)(s_rx_ring_phys >> 32));
    mmio_write32(E1000_REG_RDLEN, E1000_NUM_RX_DESC * sizeof(struct e1000_rx_desc));
    mmio_write32(E1000_REG_RDH, 0);
    mmio_write32(E1000_REG_RDT, E1000_NUM_RX_DESC - 1);

    /* Transmit ring. */
    mmio_write32(E1000_REG_TDBAL, (uint32_t)s_tx_ring_phys);
    mmio_write32(E1000_REG_TDBAH, (uint32_t)(s_tx_ring_phys >> 32));
    mmio_write32(E1000_REG_TDLEN, E1000_NUM_TX_DESC * sizeof(struct e1000_tx_desc));
    mmio_write32(E1000_REG_TDH, 0);
    mmio_write32(E1000_REG_TDT, 0);

    /* Accept broadcast Ethernet frames and strip the received CRC. */
    mmio_write32(E1000_REG_RCTL, E1000_RCTL_EN | E1000_RCTL_BAM | E1000_RCTL_SECRC);
    mmio_write32(E1000_REG_TCTL, E1000_TCTL_EN | E1000_TCTL_PSP | (0x10u << 4) | (0x40u << 12));
    mmio_write32(E1000_REG_TIPG, 0x0060200Au);

    /* Program receive address register 0 with the discovered MAC. */
    uint32_t ral = (uint32_t)e1000_mac[0] | ((uint32_t)e1000_mac[1] << 8) |
                   ((uint32_t)e1000_mac[2] << 16) | ((uint32_t)e1000_mac[3] << 24);
    uint32_t rah = (uint32_t)e1000_mac[4] | ((uint32_t)e1000_mac[5] << 8) | (1u << 31);
    mmio_write32(E1000_REG_RAL, ral);
    mmio_write32(E1000_REG_RAH, rah);

    s_rx_head = 0;
    s_tx_tail = 0;
    s_pci = *dev;
    s_ready = true;
    e1000_found = true;

    kprintf("[E1000] Ready at %02x:%02x.%u MAC %02x:%02x:%02x:%02x:%02x:%02x link=%s\n",
            dev->bus, dev->device, dev->function,
            e1000_mac[0], e1000_mac[1], e1000_mac[2],
            e1000_mac[3], e1000_mac[4], e1000_mac[5],
            e1000_is_link_up() ? "up" : "down");
    return true;
}

/* TXDW | LSC | RXDMT0 | RXO | RXT0 */
#define E1000_IRQ_CAUSES 0x000000D5u

static void e1000_msi_handler(void *ctx)
{
    (void)ctx;
    /* Reading ICR acknowledges the causes so the next event raises a new message. */
    if (mmio_read32(E1000_REG_ICR) && s_irq_notify)
        s_irq_notify();
}

const char *e1000_enable_interrupts(void (*notify)(void))
{
    if (!s_ready || !notify)
        return NULL;
    static int vector = -1;
    if (vector < 0)
        vector = msi_alloc_vector(e1000_msi_handler, NULL);
    if (vector < 0)
        return NULL;

    /* 82574L: plain MSI keeps the legacy ICR/IMS model. The 82540 family has
     * neither capability and stays polled. */
    s_irq_notify = notify;
    if (!pci_msi_enable(&s_pci, (uint8_t)vector))
        return NULL;
    (void)mmio_read32(E1000_REG_ICR);
    mmio_write32(E1000_REG_IMS, E1000_IRQ_CAUSES);
    return "MSI";
}

bool e1000_send_packet(const void *data, uint32_t len)
{
    if (!s_ready || !data || len == 0 || len > E1000_FRAME_MAX)
        return false;

    struct e1000_tx_desc *desc = &s_tx_desc[s_tx_tail];
    if ((desc->status & E1000_DESC_DD) == 0)
        return false; /* Do not overwrite a descriptor still owned by hardware. */

    uint32_t tx_len = (len < 60u) ? 60u : len;
    memcpy(s_tx_buffer[s_tx_tail], data, len);
    if (tx_len > len)
        memset(s_tx_buffer[s_tx_tail] + len, 0, tx_len - len);

    desc->address = s_tx_buffer_phys[s_tx_tail];
    desc->length = (uint16_t)tx_len;
    desc->checksum_offset = 0;
    desc->checksum_start = 0;
    desc->special = 0;
    desc->command = E1000_TXD_CMD_EOP | E1000_TXD_CMD_IFCS | E1000_TXD_CMD_RS;
    desc->status = 0;
    __asm__ volatile("sfence" ::: "memory");

    s_tx_tail = (uint16_t)((s_tx_tail + 1u) % E1000_NUM_TX_DESC);
    mmio_write32(E1000_REG_TDT, s_tx_tail);
    return true;
}

void e1000_poll(void)
{
    if (!s_ready)
        return;

    /* Poll descriptors directly; this also works when an IRQ route is unavailable. */
    for (uint32_t budget = 0; budget < E1000_NUM_RX_DESC; ++budget) {
        struct e1000_rx_desc *desc = &s_rx_desc[s_rx_head];
        if ((desc->status & E1000_DESC_DD) == 0)
            break;

        __asm__ volatile("lfence" ::: "memory");
        uint16_t length = desc->length;
        if (length > 0 && length <= E1000_RX_BUFFER_SIZE && desc->errors == 0 && s_rx_callback)
            s_rx_callback(s_rx_buffer[s_rx_head], length);

        desc->length = 0;
        desc->errors = 0;
        desc->status = 0;
        __asm__ volatile("sfence" ::: "memory");
        mmio_write32(E1000_REG_RDT, s_rx_head);
        s_rx_head = (uint16_t)((s_rx_head + 1u) % E1000_NUM_RX_DESC);
    }
}

bool e1000_is_ready(void)
{
    return s_ready;
}

bool e1000_is_link_up(void)
{
    return s_ready && ((mmio_read32(E1000_REG_STATUS) & E1000_STATUS_LU) != 0);
}

static pci_driver_t s_e1000_driver = {
    .name = "Intel E1000 Ethernet",
    .match_type = DRIVER_MATCH_CLASS,
    .vendor_id = E1000_VENDOR_ID,
    .class_code = 0x02,
    .subclass = 0x00,
    .init = e1000_driver_init
};

void e1000_init(void)
{
    driver_register(&s_e1000_driver);
}
