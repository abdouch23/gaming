#ifndef DRIVERS_AHCI_H
#define DRIVERS_AHCI_H

#include "zarqaa/types.h"
#include "kernel/pci.h"

#define AHCI_SECTOR_SIZE 512

/* Initialize the AHCI driver */
bool ahci_init(void);

/* Check if AHCI driver is available and ready */
bool ahci_is_available(void);

/* Retrieve AHCI Controller MMIO base address, implemented ports mask and active port */
bool ahci_get_controller_info(uint32_t *pci_bar5, uint32_t *ports_implemented, int *active_port_idx, uint32_t *active_port_sig);

/* Read sectors from the first available AHCI drive */
bool ahci_read_sectors(uint32_t lba, uint32_t sector_count, uint8_t *buffer);
/* ATA IDENTIFY DEVICE via the active AHCI port (512-byte response). */
bool ahci_identify_data(uint16_t words[256]);

/* Write sectors to the first available AHCI drive (any count, LBA48 DMA) */
bool ahci_write_sectors(uint32_t lba, uint32_t sector_count, const uint8_t *buffer);

/* FLUSH CACHE EXT: commit the drive's write cache to media */
bool ahci_flush(void);

#endif /* DRIVERS_AHCI_H */
