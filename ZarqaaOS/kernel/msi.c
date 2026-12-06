/*
 * ZarqaaOS - PCI MSI / MSI-X interrupt support.
 */

#include "kernel/msi.h"
#include "kernel/apic.h"
#include "kernel/vmm.h"
#include "kernel/spinlock.h"

extern uint64_t hhdm_offset;
extern void kprintf(const char *fmt, ...);

#define PCI_CAP_MSI   0x05
#define PCI_CAP_MSIX  0x11

#define MSIX_CTRL_ENABLE     (1u << 15)
#define MSIX_CTRL_FUNC_MASK  (1u << 14)
#define MSIX_ENTRY_MASKED    (1u << 0)

#define MSI_CTRL_ENABLE      (1u << 0)
#define MSI_CTRL_64BIT       (1u << 7)
#define MSI_CTRL_MME_MASK    (7u << 4)

static struct {
    msi_handler_t handler;
    void *ctx;
    volatile uint64_t count;
} slots[MSI_VECTOR_COUNT];
static spinlock_t msi_lock = SPINLOCK_INIT;

int msi_alloc_vector(msi_handler_t handler, void *ctx) {
    if (!handler) return -1;
    uint64_t flags = spin_lock_irqsave(&msi_lock);
    int vector = -1;
    for (int i = 0; i < MSI_VECTOR_COUNT; i++) {
        if (!slots[i].handler) {
            slots[i].ctx = ctx;
            slots[i].count = 0;
            __asm__ volatile("" ::: "memory");
            slots[i].handler = handler;
            vector = MSI_VECTOR_BASE + i;
            break;
        }
    }
    spin_unlock_irqrestore(&msi_lock, flags);
    return vector;
}

void msi_dispatch(uint8_t vector) {
    if (vector < MSI_VECTOR_BASE || vector >= MSI_VECTOR_BASE + MSI_VECTOR_COUNT) return;
    unsigned i = vector - MSI_VECTOR_BASE;
    slots[i].count++;
    msi_handler_t h = slots[i].handler;
    if (h) h(slots[i].ctx);
}

static inline uint32_t msi_address(void) {
    /* Fixed delivery, physical destination = this CPU's LAPIC. */
    return 0xFEE00000u | ((lapic_id() & 0xFFu) << 12);
}

static uint64_t read_bar(const pci_device_t *dev, uint8_t bir) {
    uint8_t off = (uint8_t)(0x10 + bir * 4);
    uint32_t lo = pci_read_config_dword(dev->bus, dev->device, dev->function, off);
    if (lo & 1u) return 0;                      /* I/O BARs cannot hold MSI-X tables */
    uint64_t addr = lo & ~0xFull;
    if (((lo >> 1) & 3u) == 2u && bir < 5)
        addr |= (uint64_t)pci_read_config_dword(dev->bus, dev->device, dev->function, off + 4) << 32;
    return addr;
}

bool pci_msix_enable(const pci_device_t *dev, uint16_t entry, uint8_t vector) {
    uint8_t cap = pci_find_capability(dev->bus, dev->device, dev->function, PCI_CAP_MSIX);
    if (!cap) return false;

    uint16_t ctrl = pci_read_config_word(dev->bus, dev->device, dev->function, cap + 2);
    uint16_t table_size = (uint16_t)((ctrl & 0x7FFu) + 1u);
    if (entry >= table_size) return false;

    uint32_t tbl = pci_read_config_dword(dev->bus, dev->device, dev->function, cap + 4);
    uint64_t bar = read_bar(dev, (uint8_t)(tbl & 7u));
    if (!bar) return false;
    uint64_t table_phys = bar + (tbl & ~7u);

    /* Map every page the table touches (it may share a BAR page with other registers). */
    uint64_t first = table_phys & ~0xFFFull;
    uint64_t last = (table_phys + (uint64_t)table_size * 16u - 1u) & ~0xFFFull;
    for (uint64_t p = first; p <= last; p += 0x1000)
        vmm_map_mmio(kernel_pml4, p + hhdm_offset, p, PTE_PRESENT | PTE_WRITABLE | PTE_CACHE_DISABLE);

    /* Enable with the whole function masked while the entry is programmed. */
    pci_write_config_word(dev->bus, dev->device, dev->function, cap + 2,
                          (uint16_t)(ctrl | MSIX_CTRL_ENABLE | MSIX_CTRL_FUNC_MASK));

    volatile uint32_t *e = (volatile uint32_t *)(table_phys + hhdm_offset + entry * 16u);
    e[3] |= MSIX_ENTRY_MASKED;
    e[0] = msi_address();
    e[1] = 0;
    e[2] = vector;                              /* edge, fixed delivery */
    e[3] &= ~MSIX_ENTRY_MASKED;

    /* Legacy INTx off, then unmask the function. */
    uint16_t cmd = pci_read_config_word(dev->bus, dev->device, dev->function, 0x04);
    pci_write_config_word(dev->bus, dev->device, dev->function, 0x04, (uint16_t)(cmd | (1u << 10)));
    pci_write_config_word(dev->bus, dev->device, dev->function, cap + 2,
                          (uint16_t)((ctrl | MSIX_CTRL_ENABLE) & ~MSIX_CTRL_FUNC_MASK));
    return true;
}

bool pci_msi_enable(const pci_device_t *dev, uint8_t vector) {
    uint8_t cap = pci_find_capability(dev->bus, dev->device, dev->function, PCI_CAP_MSI);
    if (!cap) return false;

    uint16_t ctrl = pci_read_config_word(dev->bus, dev->device, dev->function, cap + 2);
    pci_write_config_dword(dev->bus, dev->device, dev->function, cap + 4, msi_address());
    if (ctrl & MSI_CTRL_64BIT) {
        pci_write_config_dword(dev->bus, dev->device, dev->function, cap + 8, 0);
        pci_write_config_word(dev->bus, dev->device, dev->function, cap + 12, vector);
    } else {
        pci_write_config_word(dev->bus, dev->device, dev->function, cap + 8, vector);
    }

    uint16_t cmd = pci_read_config_word(dev->bus, dev->device, dev->function, 0x04);
    pci_write_config_word(dev->bus, dev->device, dev->function, 0x04, (uint16_t)(cmd | (1u << 10)));
    ctrl = (uint16_t)((ctrl & ~MSI_CTRL_MME_MASK) | MSI_CTRL_ENABLE);   /* one message */
    pci_write_config_word(dev->bus, dev->device, dev->function, cap + 2, ctrl);
    return true;
}

const char *pci_enable_message_irq(const pci_device_t *dev, uint8_t vector) {
    if (pci_msix_enable(dev, 0, vector)) return "MSI-X";
    if (pci_msi_enable(dev, vector)) return "MSI";
    return NULL;
}
