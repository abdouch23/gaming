#include "kernel/pci.h"
#include "kernel/vmm.h"
#include "kernel/driver.h"
#include "kernel/early_boot_log.h"

extern uint64_t hhdm_offset;
extern uint64_t *kernel_pml4;
extern void kprintf(const char *fmt, ...);

/* ================== EHCI Handoff ================== */
static bool ehci_handoff(const pci_device_t *dev) {
    uint32_t bar0 = pci_read_config_dword(dev->bus, dev->device, dev->function, 0x10);
    uint32_t phys_base = bar0 & 0xFFFFFFF0;
    if (!phys_base) return false;

    vmm_map_mmio(kernel_pml4, phys_base + hhdm_offset, phys_base, PTE_PRESENT | PTE_WRITABLE | 0x18);
    volatile uint32_t *regs = (volatile uint32_t *)(phys_base + hhdm_offset);
    
    // HCCPARAMS is at offset 0x08
    uint32_t hccparams = regs[2];
    uint32_t eecp = (hccparams >> 8) & 0xFF; // EHCI Extended Capabilities Pointer
    
    bool ok = true;
    if (eecp >= 0x40) { // Valid EECP in PCI config space
        uint32_t legsup = pci_read_config_dword(dev->bus, dev->device, dev->function, eecp);
        
        if ((legsup & 0xFF) == 1) { // Capability 1 is Legacy Support
            if (legsup & (1 << 16)) { // BIOS Owned Semaphore is set
                kprintf("[USB] EHCI BIOS owns controller. Requesting handoff...\n");
                
                // Set OS Owned Semaphore
                legsup |= (1 << 24);
                pci_write_config_dword(dev->bus, dev->device, dev->function, eecp, legsup);
                
                // Wait for BIOS to release (bit 16 should clear)
                int timeout = 0;
                while ((pci_read_config_dword(dev->bus, dev->device, dev->function, eecp) & (1 << 16)) && timeout < 1000) {
                    timeout++;
                    for (volatile int i = 0; i < 10000; i++) __asm__ volatile("pause");
                }
                
                if (timeout >= 1000) {
                    kprintf("[USB] WARN: EHCI BIOS Handoff timed out! Forcing OS ownership...\n");
                    // Force clear BIOS ownership
                    legsup = pci_read_config_dword(dev->bus, dev->device, dev->function, eecp);
                    legsup &= ~(1 << 16);
                    pci_write_config_dword(dev->bus, dev->device, dev->function, eecp, legsup);
                    ok = !(pci_read_config_dword(dev->bus, dev->device, dev->function, eecp) & (1 << 16));
                } else {
                    kprintf("[USB] EHCI BIOS Handoff successful.\n");
                }
            }
            
            // Disable SMIs
            uint32_t legctlsts = pci_read_config_dword(dev->bus, dev->device, dev->function, eecp + 4);
            legctlsts &= 0xFFFF0000; // Clear SMI enables
            legctlsts |= 0xE0000000; // Clear SMI status
            pci_write_config_dword(dev->bus, dev->device, dev->function, eecp + 4, legctlsts);
        }
    }
    return ok;
}

/* xHCI handoff is deliberately owned by drivers/usb/xhci.c.
 * That driver validates the MMIO window, bounds the extended-capability
 * chain, waits for BIOS ownership to clear, and refuses unsafe takeover.
 * Do not run a second, less-aware handoff pass here. */

static bool usb_driver_init(const pci_device_t *dev) {
    if (!dev || dev->class_code != 0x0C || dev->subclass != 0x03) return false;

    /* xHCI is handled only by the real xHCI host driver. If that driver
     * declines a controller, do not touch it through this legacy fallback. */
    if (dev->prog_if == 0x30) return false;
    if (dev->prog_if == 0x20) return ehci_handoff(dev);

    /* Not an EHCI controller; this helper does not claim it. */
    return false;
}

static pci_driver_t usb_handoff_driver = {
    .name = "USB BIOS Handoff",
    .match_type = DRIVER_MATCH_CLASS,
    .class_code = 0x0C,
    .subclass = 0x03,
    .init = usb_driver_init
};

bool usb_handoff_init(void) {
    driver_register(&usb_handoff_driver);
    return true;
}
