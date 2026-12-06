#ifndef KERNEL_MSI_H
#define KERNEL_MSI_H

#include <stdint.h>
#include <stdbool.h>
#include "kernel/pci.h"

/*
 * Message-signalled interrupts (PCI MSI and MSI-X).
 * IDT vectors 64..95 are reserved for them. Messages target the CPU that
 * set them up (the BSP during driver probing), matching legacy IRQ routing.
 */
#define MSI_VECTOR_BASE  64
#define MSI_VECTOR_COUNT 32

typedef void (*msi_handler_t)(void *ctx);

/* Reserve a vector and attach a handler. Returns the vector, or -1 if none left. */
int msi_alloc_vector(msi_handler_t handler, void *ctx);

/* Enable MSI-X on the device and route table entry `entry` to `vector`. */
bool pci_msix_enable(const pci_device_t *dev, uint16_t entry, uint8_t vector);

/* Enable single-message MSI routed to `vector`. */
bool pci_msi_enable(const pci_device_t *dev, uint8_t vector);

/* Prefer MSI-X entry 0, fall back to MSI. Returns "MSI-X", "MSI" or NULL. */
const char *pci_enable_message_irq(const pci_device_t *dev, uint8_t vector);

/* Called from isr_handler for vectors in the MSI range. */
void msi_dispatch(uint8_t vector);

#endif /* KERNEL_MSI_H */
