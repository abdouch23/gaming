/*
 * Intel-compatible AC'97 PCM output driver.
 * Uses the standard AC'97 Native Audio Mixer/Bus Master register model.
 * DMA memory is restricted below 4 GiB because this controller's BDL and
 * PCM descriptors use 32-bit physical addresses.
 */
#include "drivers/ac97.h"
#include "kernel/pci.h"
#include "kernel/pmm.h"
#include "drivers/pit.h"
#include "zarqaa/string.h"

#define AC97_RESET          0x00
#define AC97_MASTER_VOL     0x02
#define AC97_PCM_OUT_VOL    0x18
#define AC97_EXT_AUDIO_CTRL 0x2A
#define AC97_PCM_OUT_RATE   0x2C
#define AC97_POWER_DOWN     0x26

#define AC97_PO_BDBAR       0x10
#define AC97_PO_CIV         0x14
#define AC97_PO_LVI         0x15
#define AC97_PO_SR          0x16
#define AC97_PO_CR          0x1B

#define AC97_CR_RUN         (1u << 0)
#define AC97_CR_RESET       (1u << 1)
#define AC97_PO_SR_W1C      0x1Cu
#define AC97_BDL_COUNT      32u
#define AC97_RING_BYTES     (AC97_BDL_COUNT * PAGE_SIZE)

struct ac97_bdl_entry {
    uint32_t buffer_addr;
    uint16_t length; /* 16-bit samples; 2048 samples = 4096 bytes. */
    uint16_t flags;
} __attribute__((packed));

static uint16_t s_nam_base;
static uint16_t s_nabm_base;
static struct ac97_bdl_entry *s_po_bdl;
static uint64_t s_po_bdl_phys;
static uint64_t s_ring_phys;
static uint8_t *s_ring_virt;
static bool s_available;
static uint8_t s_volume = 50;
extern uint64_t hhdm_offset;
extern void kprintf(const char *fmt, ...);

static void delay_short(uint32_t count)
{
    while (count--) __asm__ volatile("pause");
}

static bool wait_port_mask(uint16_t port, uint8_t mask, uint8_t expected, uint32_t limit)
{
    while (limit--) {
        if ((inb(port) & mask) == expected) return true;
        __asm__ volatile("pause");
    }
    return false;
}

static const pci_device_t *find_ac97_controller(void)
{
    const pci_device_t *devices = pci_get_devices();
    uint32_t count = pci_get_device_count();
    for (uint32_t i = 0; i < count; ++i) {
        if (devices[i].class_code == 0x04 && devices[i].subclass == 0x01)
            return &devices[i];
    }
    return NULL;
}

void ac97_init(void)
{
    if (s_available) return;

    const pci_device_t *dev = find_ac97_controller();
    if (!dev) {
        kprintf("[AC97] No PCI multimedia audio controller found.\n");
        return;
    }

    uint32_t nam_bar = dev->bar[0];
    uint32_t nabm_bar = dev->bar[1];
    if (!(nam_bar & 1u) || !(nabm_bar & 1u)) {
        kprintf("[AC97] Invalid BAR type (NAM=%08x NABM=%08x).\n", nam_bar, nabm_bar);
        return;
    }
    s_nam_base = (uint16_t)(nam_bar & ~3u);
    s_nabm_base = (uint16_t)(nabm_bar & ~3u);
    if (!s_nam_base || !s_nabm_base ||
        (uint32_t)s_nam_base + 0x30u > 0x10000u ||
        (uint32_t)s_nabm_base + 0x34u > 0x10000u) {
        s_nam_base = s_nabm_base = 0;
        kprintf("[AC97] I/O BAR is outside the x86 port range.\n");
        return;
    }

    uint16_t command = pci_read_config_word(dev->bus, dev->device, dev->function, 0x04);
    command |= (1u << 0) | (1u << 2); /* I/O space + PCI bus mastering. */
    pci_write_config_word(dev->bus, dev->device, dev->function, 0x04, command);

    /* Reset codec and clear power-down bits. */
    outw(s_nam_base + AC97_RESET, 0x0000);
    delay_short(100000);
    outw(s_nam_base + AC97_POWER_DOWN, 0x0000);
    delay_short(100000);

    /* Enable variable-rate audio when supported; request 48 kHz. */
    uint16_t ext = inw(s_nam_base + AC97_EXT_AUDIO_CTRL);
    outw(s_nam_base + AC97_EXT_AUDIO_CTRL, ext | 0x0001u);
    outw(s_nam_base + AC97_PCM_OUT_RATE, 48000);
    uint16_t rate = inw(s_nam_base + AC97_PCM_OUT_RATE);
    if (rate != 48000) {
        /* Fixed-rate codecs are permitted by AC'97; try the native 48 kHz rate. */
        kprintf("[AC97] Codec reports sample rate %u Hz (requested 48000).\n", rate);
    }

    /* Reset PCM-out bus-master engine before programming DMA. */
    outb(s_nabm_base + AC97_PO_CR, AC97_CR_RESET);
    if (!wait_port_mask(s_nabm_base + AC97_PO_CR, AC97_CR_RESET, 0, 1000000)) {
        kprintf("[AC97] PCM-out engine reset timed out.\n");
        s_nam_base = s_nabm_base = 0;
        return;
    }

    s_po_bdl_phys = pmm_alloc_low32();
    if (!s_po_bdl_phys || s_po_bdl_phys > 0xFFFFFFFFull) {
        kprintf("[AC97] Could not allocate a 32-bit DMA BDL.\n");
        return;
    }
    s_po_bdl = (struct ac97_bdl_entry *)(hhdm_offset + s_po_bdl_phys);
    memset(s_po_bdl, 0, PAGE_SIZE);

    s_ring_phys = pmm_alloc_blocks_low32(AC97_BDL_COUNT);
    if (!s_ring_phys || s_ring_phys > 0xFFFFFFFFull ||
        s_ring_phys + AC97_RING_BYTES - 1u > 0xFFFFFFFFull) {
        kprintf("[AC97] Could not allocate a contiguous 32-bit PCM ring buffer.\n");
        pmm_free(s_po_bdl_phys);
        s_po_bdl_phys = 0;
        s_po_bdl = NULL;
        return;
    }
    s_ring_virt = (uint8_t *)(hhdm_offset + s_ring_phys);
    memset(s_ring_virt, 0, AC97_RING_BYTES);

    for (uint32_t i = 0; i < AC97_BDL_COUNT; ++i) {
        s_po_bdl[i].buffer_addr = (uint32_t)(s_ring_phys + (i * PAGE_SIZE));
        s_po_bdl[i].length = (uint16_t)(PAGE_SIZE / sizeof(int16_t));
        s_po_bdl[i].flags = 0x8000u; /* Interrupt-on-completion; interrupts remain disabled. */
    }

    outw(s_nam_base + AC97_MASTER_VOL, 0x0000);
    outw(s_nam_base + AC97_PCM_OUT_VOL, 0x0000);
    outl(s_nabm_base + AC97_PO_BDBAR, (uint32_t)s_po_bdl_phys);
    outw(s_nabm_base + AC97_PO_SR, AC97_PO_SR_W1C);
    outb(s_nabm_base + AC97_PO_LVI, 0);

    s_available = true;
    ac97_set_volume(s_volume);
    kprintf("[AC97] Ready: %04x:%04x, NAM=%04x NABM=%04x, DMA ring=%08x (%u bytes).\n",
            dev->vendor_id, dev->device_id, s_nam_base, s_nabm_base,
            (uint32_t)s_ring_phys, (uint32_t)AC97_RING_BYTES);
}

bool ac97_is_available(void)
{
    return s_available;
}

void ac97_set_volume(uint8_t volume)
{
    if (volume > 100) volume = 100;
    s_volume = volume;
    if (!s_available || !s_nam_base) return;

    /* AC'97 attenuates from 0 (loudest) to 31/63 (quietest). */
    uint8_t attenuation = (uint8_t)(0x1Fu - ((volume * 0x1Fu) / 100u));
    uint16_t value = (uint16_t)((attenuation << 8) | attenuation);
    if (volume == 0) value |= 0x8000u;
    outw(s_nam_base + AC97_MASTER_VOL, value);
    outw(s_nam_base + AC97_PCM_OUT_VOL, value);
}

uint32_t ac97_get_ring_buffer_phys(void)
{
    return (uint32_t)s_ring_phys;
}

uint8_t *ac97_get_ring_buffer_virt(void)
{
    return s_available ? s_ring_virt : NULL;
}

void ac97_start_ring(void)
{
    if (!s_available || !s_nabm_base || !s_po_bdl_phys) return;

    /* Stop, reset, and wait for the PCM-out engine before reprogramming it. */
    outb(s_nabm_base + AC97_PO_CR, 0);
    outb(s_nabm_base + AC97_PO_CR, AC97_CR_RESET);
    if (!wait_port_mask(s_nabm_base + AC97_PO_CR, AC97_CR_RESET, 0, 1000000))
        return;

    outw(s_nabm_base + AC97_PO_SR, AC97_PO_SR_W1C);
    outl(s_nabm_base + AC97_PO_BDBAR, (uint32_t)s_po_bdl_phys);
    outb(s_nabm_base + AC97_PO_LVI, AC97_BDL_COUNT - 1u);
    __asm__ volatile("sfence" ::: "memory");
    outb(s_nabm_base + AC97_PO_CR, AC97_CR_RUN); /* Poll status; no IRQ enable. */
}

void ac97_set_lvi(uint8_t lvi)
{
    if (!s_available || !s_nabm_base) return;
    outb(s_nabm_base + AC97_PO_LVI, (uint8_t)(lvi & 0x1Fu));
}

uint8_t ac97_get_civ(void)
{
    if (!s_available || !s_nabm_base) return 0;
    return (uint8_t)(inb(s_nabm_base + AC97_PO_CIV) & 0x1Fu);
}

void ac97_stop(void)
{
    if (!s_nabm_base) return;
    outb(s_nabm_base + AC97_PO_CR, 0);
}
