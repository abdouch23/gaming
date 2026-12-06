/*
 * ZarqaaOS Intel igb (82576/I210/I211) and igc (I225/I226) Ethernet driver.
 *
 * Polled, single queue pair, advanced descriptors, device interrupts masked.
 * Register layout follows the public Intel datasheets / Linux e1000_regs.h and
 * igc_regs.h; the queue-0 registers used here are identical on both families.
 * igc deviations: reset uses CTRL.DEV_RST; no PHY/NVM/EEE setup is done (the
 * firmware-brought-up link is used as-is, only CTRL.SLU is forced).
 */
#include "drivers/igb.h"
#include "kernel/pci.h"
#include "kernel/msi.h"
#include "kernel/driver.h"
#include "kernel/pmm.h"
#include "kernel/vmm.h"
#include "zarqaa/string.h"

extern uint64_t hhdm_offset;
extern uint64_t *kernel_pml4;
extern void kprintf(const char *fmt, ...);

#define IGB_VENDOR_ID 0x8086

#define IGB_CTRL      0x0000
#define IGB_STATUS    0x0008
#define IGB_CTRL_EXT  0x0018
#define IGB_MDIC      0x0020
#define IGB_RCTL      0x0100
#define IGB_TCTL      0x0400
/* Interrupt cause/mask registers: igb keeps the 8254x offsets, igc moved them. */
#define IGB_ICR       (s_igc ? 0x1500u : 0x00C0u)
#define IGB_IMS       (s_igc ? 0x1508u : 0x00D0u)
#define IGB_IMC       (s_igc ? 0x150Cu : 0x00D8u)
#define IGB_GPIE      0x1514
#define IGB_EIMC      0x1528

#define IGB_ICR_TXDW   (1u << 0)
#define IGB_ICR_LSC    (1u << 2)
#define IGB_ICR_RXDMT0 (1u << 4)
#define IGB_ICR_RXO    (1u << 6)
#define IGB_ICR_RXT0   (1u << 7)
#define IGB_RAL0      0x5400
#define IGB_RAH0      0x5404
#define IGB_RDBAL     0xC000
#define IGB_RDBAH     0xC004
#define IGB_RDLEN     0xC008
#define IGB_SRRCTL    0xC00C
#define IGB_RDH       0xC010
#define IGB_RDT       0xC018
#define IGB_RXDCTL    0xC028
#define IGB_TDBAL     0xE000
#define IGB_TDBAH     0xE004
#define IGB_TDLEN     0xE008
#define IGB_TDH       0xE010
#define IGB_TDT       0xE018
#define IGB_TXDCTL    0xE028

#define IGB_CTRL_ASDE     (1u << 5)
#define IGB_CTRL_SLU      (1u << 6)
#define IGB_CTRL_RST      (1u << 26)
#define IGB_CTRL_DEV_RST  (1u << 29)
#define IGB_CTRL_EXT_DRV_LOAD (1u << 28)
#define IGB_STATUS_LU     (1u << 1)
#define IGB_RCTL_EN       (1u << 1)
#define IGB_RCTL_BAM      (1u << 15)
#define IGB_RCTL_SECRC    (1u << 26)
#define IGB_TCTL_EN       (1u << 1)
#define IGB_TCTL_PSP      (1u << 3)
#define IGB_SRRCTL_BSIZE_2K   2u            /* 1 KiB units */
#define IGB_SRRCTL_ADV_ONEBUF (1u << 25)
#define IGB_QUEUE_ENABLE  (1u << 25)

#define IGB_MDIC_READY    (1u << 28)
#define IGB_MDIC_ERROR    (1u << 30)
#define IGB_MDIC_OP_WRITE (1u << 26)
#define IGB_PHY_ADDR      1u
#define IGB_PHY_BMCR      0u
#define IGB_BMCR_AUTOEN   0x1000u
#define IGB_BMCR_ANRESTART 0x0200u
#define IGB_RXD_STAT_DD   (1u << 0)
#define IGB_RXD_STAT_EOP  (1u << 1)
#define IGB_RXD_ERR_RXE   (1u << 31)
#define IGB_TXD_DTYP_DATA (3u << 20)
#define IGB_TXD_EOP       (1u << 24)
#define IGB_TXD_IFCS      (1u << 25)
#define IGB_TXD_RS        (1u << 27)
#define IGB_TXD_DEXT      (1u << 29)
#define IGB_TXD_STAT_DD   (1u << 0)
#define IGB_TXD_PAYLEN_SHIFT 14

#define IGB_RX_BUFFER_SIZE 2048u
#define IGB_FRAME_MAX      1514u
#define IGB_NUM_RX_DESC    32u
#define IGB_NUM_TX_DESC    8u
#define IGB_MMIO_SIZE      0x20000u

/* Advanced RX descriptor: read format then write-back format. */
union igb_rx_desc {
    struct { volatile uint64_t pkt_addr; volatile uint64_t hdr_addr; } read;
    struct {
        volatile uint64_t misc;
        volatile uint32_t status_error;
        volatile uint16_t length;
        volatile uint16_t vlan;
    } wb;
} __attribute__((packed, aligned(16)));

struct igb_tx_desc {
    volatile uint64_t address;
    volatile uint32_t cmd_type_len;
    volatile uint32_t olinfo_status;
} __attribute__((packed, aligned(16)));

static volatile uint8_t *s_mmio;
static uint64_t s_rx_ring_phys, s_tx_ring_phys;
static union igb_rx_desc *s_rx_desc;
static struct igb_tx_desc *s_tx_desc;
static uint64_t s_rx_buffer_phys[IGB_NUM_RX_DESC];
static uint64_t s_tx_buffer_phys[IGB_NUM_TX_DESC];
static uint8_t *s_rx_buffer[IGB_NUM_RX_DESC];
static uint8_t *s_tx_buffer[IGB_NUM_TX_DESC];
static uint16_t s_rx_head, s_tx_tail;
static igb_rx_callback_t s_rx_callback;
static bool s_ready;
static pci_device_t s_pci;
static void (*s_irq_notify)(void);
static bool s_igc;

bool igb_found;
uint8_t igb_mac[6];

static inline uint32_t mmio_read32(uint32_t reg)
{
    return *(volatile uint32_t *)(s_mmio + reg);
}

static inline void mmio_write32(uint32_t reg, uint32_t value)
{
    *(volatile uint32_t *)(s_mmio + reg) = value;
}

void igb_set_rx_callback(igb_rx_callback_t callback)
{
    s_rx_callback = callback;
}

/* Returns 1 for igb parts, 2 for igc parts, 0 if the ID is not ours. */
static int igb_family(uint16_t id)
{
    switch (id) {
    case 0x10C9: case 0x10E6: case 0x10E7: case 0x10E8: /* 82576 */
    case 0x1526: case 0x150A: case 0x1518: case 0x150D:
    case 0x1533: case 0x1536: case 0x1537: case 0x1538: /* I210 */
    case 0x157B: case 0x157C:
    case 0x1539:                                        /* I211 */
        return 1;
    /* IDs from Linux drivers/net/ethernet/intel/igc/igc_hw.h */
    case 0x15F2: case 0x15F3: case 0x15F8: case 0x0D9F: /* I225-LM/V/I/IT */
    case 0x3100: case 0x3101: case 0x5502: case 0x15FD: /* I225-K/K2/LMVP/blank NVM */
    case 0x15F7:                                        /* I220-V */
    case 0x125B: case 0x125C: case 0x125D: case 0x3102: /* I226-LM/V/IT/K */
    case 0x5503: case 0x125F:                           /* I226-LMVP/blank NVM */
    case 0x125E:                                        /* I221-V */
        return 2;
    default:
        return 0;
    }
}

static bool map_mmio_bar(const pci_device_t *dev)
{
    uint32_t low = dev->bar[0];
    if ((low & 1u) != 0) {
        kprintf("[IGB] BAR0 is I/O space; expected MMIO.\n");
        return false;
    }

    uint64_t base = (uint64_t)(low & ~0x0Fu);
    if ((low & 0x06u) == 0x04u)
        base |= (uint64_t)dev->bar[1] << 32;
    if (base == 0 || base > 0x0000FFFFFFFFF000ull) {
        kprintf("[IGB] Invalid MMIO BAR: 0x%x%x\n",
                (uint32_t)(base >> 32), (uint32_t)base);
        return false;
    }

    for (uint32_t off = 0; off < IGB_MMIO_SIZE; off += PAGE_SIZE) {
        vmm_map_mmio(kernel_pml4, hhdm_offset + base + off, base + off,
                     PTE_PRESENT | PTE_WRITABLE | PTE_CACHE_DISABLE);
    }
    s_mmio = (volatile uint8_t *)(hhdm_offset + base);
    return true;
}

static bool wait_reg(uint32_t reg, uint32_t mask, bool set, uint32_t limit)
{
    while (limit--) {
        if (((mmio_read32(reg) & mask) != 0) == set)
            return true;
        __asm__ volatile("pause");
    }
    return false;
}

/* igb only: kick copper autonegotiation through the internal PHY (igc firmware does this). */
static void igb_restart_autoneg(void)
{
    mmio_write32(IGB_MDIC, IGB_PHY_BMCR << 16 | IGB_PHY_ADDR << 21 | IGB_MDIC_OP_WRITE |
                 IGB_BMCR_AUTOEN | IGB_BMCR_ANRESTART);
    if (!wait_reg(IGB_MDIC, IGB_MDIC_READY, true, 100000) || (mmio_read32(IGB_MDIC) & IGB_MDIC_ERROR))
        kprintf("[IGB] PHY autonegotiation restart failed.\n");
}

static bool read_mac_address(void)
{
    /* RAL0/RAH0 are loaded from NVM by firmware/hardware after reset. */
    for (uint32_t tries = 0; tries < 200000; ++tries) {
        uint32_t ral = mmio_read32(IGB_RAL0);
        uint32_t rah = mmio_read32(IGB_RAH0);
        igb_mac[0] = (uint8_t)ral;
        igb_mac[1] = (uint8_t)(ral >> 8);
        igb_mac[2] = (uint8_t)(ral >> 16);
        igb_mac[3] = (uint8_t)(ral >> 24);
        igb_mac[4] = (uint8_t)rah;
        igb_mac[5] = (uint8_t)(rah >> 8);
        bool nonzero = (igb_mac[0] | igb_mac[1] | igb_mac[2] |
                        igb_mac[3] | igb_mac[4] | igb_mac[5]) != 0;
        bool allff = (igb_mac[0] & igb_mac[1] & igb_mac[2] &
                      igb_mac[3] & igb_mac[4] & igb_mac[5]) == 0xFF;
        if (nonzero && !allff && !(igb_mac[0] & 1u))
            return true;
        __asm__ volatile("pause");
    }
    return false;
}

static bool alloc_dma_memory(void)
{
    s_rx_ring_phys = pmm_alloc_low32();
    s_tx_ring_phys = pmm_alloc_low32();
    if (!s_rx_ring_phys || !s_tx_ring_phys)
        return false;

    s_rx_desc = (union igb_rx_desc *)(hhdm_offset + s_rx_ring_phys);
    s_tx_desc = (struct igb_tx_desc *)(hhdm_offset + s_tx_ring_phys);
    memset(s_rx_desc, 0, PAGE_SIZE);
    memset(s_tx_desc, 0, PAGE_SIZE);

    for (uint32_t i = 0; i < IGB_NUM_RX_DESC; ++i) {
        s_rx_buffer_phys[i] = pmm_alloc_low32();
        if (!s_rx_buffer_phys[i])
            return false;
        s_rx_buffer[i] = (uint8_t *)(hhdm_offset + s_rx_buffer_phys[i]);
        memset(s_rx_buffer[i], 0, PAGE_SIZE);
        s_rx_desc[i].read.pkt_addr = s_rx_buffer_phys[i];
        s_rx_desc[i].read.hdr_addr = 0;
    }

    for (uint32_t i = 0; i < IGB_NUM_TX_DESC; ++i) {
        s_tx_buffer_phys[i] = pmm_alloc_low32();
        if (!s_tx_buffer_phys[i])
            return false;
        s_tx_buffer[i] = (uint8_t *)(hhdm_offset + s_tx_buffer_phys[i]);
        memset(s_tx_buffer[i], 0, PAGE_SIZE);
        s_tx_desc[i].address = s_tx_buffer_phys[i];
        s_tx_desc[i].olinfo_status = IGB_TXD_STAT_DD; /* free */
    }
    return true;
}

static bool igb_driver_init(const pci_device_t *dev)
{
    if (s_ready)
        return true;
    if (!dev || dev->class_code != 0x02 || dev->subclass != 0x00 ||
        dev->vendor_id != IGB_VENDOR_ID)
        return false;
    int family = igb_family(dev->device_id);
    if (!family)
        return false;
    s_igc = (family == 2);

    uint16_t command = pci_read_config_word(dev->bus, dev->device, dev->function, 0x04);
    command |= (1u << 1) | (1u << 2); /* Memory space + bus mastering */
    pci_write_config_word(dev->bus, dev->device, dev->function, 0x04, command);

    if (!map_mmio_bar(dev))
        return false;

    /* Mask interrupts, stop DMA, reset: the network stack polls. */
    mmio_write32(IGB_IMC, 0xFFFFFFFFu);
    mmio_write32(IGB_EIMC, 0xFFFFFFFFu);
    mmio_write32(IGB_RCTL, 0);
    mmio_write32(IGB_TCTL, IGB_TCTL_PSP);
    (void)mmio_read32(IGB_STATUS);

    uint32_t rst = (family == 2) ? IGB_CTRL_DEV_RST : IGB_CTRL_RST;
    mmio_write32(IGB_CTRL, mmio_read32(IGB_CTRL) | rst);
    if (!wait_reg(IGB_CTRL, rst, false, 2000000)) {
        kprintf("[IGB] Controller reset timed out.\n");
        return false;
    }
    mmio_write32(IGB_IMC, 0xFFFFFFFFu);
    mmio_write32(IGB_EIMC, 0xFFFFFFFFu);
    (void)mmio_read32(IGB_ICR);

    if (!read_mac_address()) {
        kprintf("[IGB] Could not read a valid MAC address.\n");
        return false;
    }
    if (!alloc_dma_memory()) {
        kprintf("[IGB] DMA allocation failed.\n");
        return false;
    }

    mmio_write32(IGB_CTRL_EXT, mmio_read32(IGB_CTRL_EXT) | IGB_CTRL_EXT_DRV_LOAD);
    mmio_write32(IGB_CTRL, mmio_read32(IGB_CTRL) | IGB_CTRL_SLU | IGB_CTRL_ASDE);

    if (family == 1)
        igb_restart_autoneg();

    /* RX queue 0: advanced one-buffer descriptors, 2 KiB buffers. */
    mmio_write32(IGB_RXDCTL, 0);
    mmio_write32(IGB_RDBAL, (uint32_t)s_rx_ring_phys);
    mmio_write32(IGB_RDBAH, (uint32_t)(s_rx_ring_phys >> 32));
    mmio_write32(IGB_RDLEN, IGB_NUM_RX_DESC * sizeof(union igb_rx_desc));
    mmio_write32(IGB_SRRCTL, IGB_SRRCTL_BSIZE_2K | IGB_SRRCTL_ADV_ONEBUF);
    mmio_write32(IGB_RDH, 0);
    mmio_write32(IGB_RDT, 0);
    mmio_write32(IGB_RXDCTL, IGB_QUEUE_ENABLE);
    if (!wait_reg(IGB_RXDCTL, IGB_QUEUE_ENABLE, true, 1000000)) {
        kprintf("[IGB] RX queue enable timed out.\n");
        return false;
    }
    mmio_write32(IGB_RDT, IGB_NUM_RX_DESC - 1);

    /* TX queue 0. */
    mmio_write32(IGB_TXDCTL, 0);
    mmio_write32(IGB_TDBAL, (uint32_t)s_tx_ring_phys);
    mmio_write32(IGB_TDBAH, (uint32_t)(s_tx_ring_phys >> 32));
    mmio_write32(IGB_TDLEN, IGB_NUM_TX_DESC * sizeof(struct igb_tx_desc));
    mmio_write32(IGB_TDH, 0);
    mmio_write32(IGB_TDT, 0);
    mmio_write32(IGB_TXDCTL, IGB_QUEUE_ENABLE);
    if (!wait_reg(IGB_TXDCTL, IGB_QUEUE_ENABLE, true, 1000000)) {
        kprintf("[IGB] TX queue enable timed out.\n");
        return false;
    }

    mmio_write32(IGB_TCTL, IGB_TCTL_EN | IGB_TCTL_PSP | (0x0Fu << 4) | (0x40u << 12));
    mmio_write32(IGB_RCTL, IGB_RCTL_EN | IGB_RCTL_BAM | IGB_RCTL_SECRC);

    s_rx_head = 0;
    s_tx_tail = 0;
    s_pci = *dev;
    s_ready = true;
    igb_found = true;

    kprintf("[IGB] %s %04x ready at %02x:%02x.%u MAC %02x:%02x:%02x:%02x:%02x:%02x link=%s\n",
            family == 2 ? "igc" : "igb", dev->device_id,
            dev->bus, dev->device, dev->function,
            igb_mac[0], igb_mac[1], igb_mac[2], igb_mac[3], igb_mac[4], igb_mac[5],
            igb_is_link_up() ? "up" : "down");
    return true;
}

/* RX/TX completion, link change, RX descriptor low and RX overrun. */
#define IGB_IRQ_CAUSES (IGB_ICR_TXDW | IGB_ICR_LSC | IGB_ICR_RXDMT0 | IGB_ICR_RXO | IGB_ICR_RXT0)

static void igb_msi_handler(void *ctx)
{
    (void)ctx;
    /* Reading ICR acknowledges the causes so the next event raises a new message. */
    if (mmio_read32(IGB_ICR) && s_irq_notify)
        s_irq_notify();
}

const char *igb_enable_interrupts(void (*notify)(void))
{
    if (!s_ready || !notify)
        return NULL;
    static int vector = -1;
    if (vector < 0)
        vector = msi_alloc_vector(igb_msi_handler, NULL);
    if (vector < 0)
        return NULL;

    s_irq_notify = notify;
    const char *kind = NULL;
    if (pci_msi_enable(&s_pci, (uint8_t)vector)) {
        kind = "MSI";
    } else if (pci_msix_enable(&s_pci, 0, (uint8_t)vector)) {
        /* GPIE.Multiple_MSIX = 0: every ICR cause is signalled on entry 0. */
        mmio_write32(IGB_GPIE, 0);
        kind = "MSI-X";
    }
    if (!kind)
        return NULL;

    (void)mmio_read32(IGB_ICR);
    mmio_write32(IGB_IMS, IGB_IRQ_CAUSES);
    return kind;
}

bool igb_send_packet(const void *data, uint32_t len)
{
    if (!s_ready || !data || len == 0 || len > IGB_FRAME_MAX)
        return false;

    struct igb_tx_desc *desc = &s_tx_desc[s_tx_tail];
    if ((desc->olinfo_status & IGB_TXD_STAT_DD) == 0)
        return false; /* Still owned by hardware. */

    uint32_t tx_len = (len < 60u) ? 60u : len;
    memcpy(s_tx_buffer[s_tx_tail], data, len);
    if (tx_len > len)
        memset(s_tx_buffer[s_tx_tail] + len, 0, tx_len - len);

    desc->address = s_tx_buffer_phys[s_tx_tail];
    desc->cmd_type_len = tx_len | IGB_TXD_DTYP_DATA | IGB_TXD_EOP |
                         IGB_TXD_IFCS | IGB_TXD_RS | IGB_TXD_DEXT;
    desc->olinfo_status = tx_len << IGB_TXD_PAYLEN_SHIFT;
    __asm__ volatile("sfence" ::: "memory");

    s_tx_tail = (uint16_t)((s_tx_tail + 1u) % IGB_NUM_TX_DESC);
    mmio_write32(IGB_TDT, s_tx_tail);
    return true;
}

void igb_poll(void)
{
    if (!s_ready)
        return;

    static uint32_t s_last_status = 0xFFFFFFFFu;
    uint32_t st = mmio_read32(IGB_STATUS);
    if (st != s_last_status) {
        kprintf("[IGB] STATUS=%x link=%s\n", st, (st & IGB_STATUS_LU) ? "up" : "down");
        s_last_status = st;
    }

    for (uint32_t budget = 0; budget < IGB_NUM_RX_DESC; ++budget) {
        union igb_rx_desc *desc = &s_rx_desc[s_rx_head];
        uint32_t status = desc->wb.status_error;
        if ((status & IGB_RXD_STAT_DD) == 0)
            break;

        __asm__ volatile("lfence" ::: "memory");
        uint16_t length = desc->wb.length;
        if ((status & IGB_RXD_STAT_EOP) && !(status & IGB_RXD_ERR_RXE) &&
            length > 0 && length <= IGB_RX_BUFFER_SIZE && s_rx_callback)
            s_rx_callback(s_rx_buffer[s_rx_head], length);

        /* Re-arm: restore the read-format descriptor. */
        desc->read.pkt_addr = s_rx_buffer_phys[s_rx_head];
        desc->read.hdr_addr = 0;
        __asm__ volatile("sfence" ::: "memory");
        mmio_write32(IGB_RDT, s_rx_head);
        s_rx_head = (uint16_t)((s_rx_head + 1u) % IGB_NUM_RX_DESC);
    }
}

bool igb_is_ready(void)
{
    return s_ready;
}

bool igb_is_link_up(void)
{
    return s_ready && ((mmio_read32(IGB_STATUS) & IGB_STATUS_LU) != 0);
}

static pci_driver_t s_igb_driver = {
    .name = "Intel igb/igc Ethernet",
    .match_type = DRIVER_MATCH_CLASS,
    .vendor_id = IGB_VENDOR_ID,
    .class_code = 0x02,
    .subclass = 0x00,
    .init = igb_driver_init
};

void igb_init(void)
{
    driver_register(&s_igb_driver);
}
