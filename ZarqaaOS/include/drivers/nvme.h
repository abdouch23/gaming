#ifndef DRIVERS_NVME_H
#define DRIVERS_NVME_H

#include "zarqaa/types.h"

/*
 * NVMe (NVM Express 1.x) PCIe SSD driver.
 * Public I/O is in 512-byte sectors regardless of the namespace's native
 * block size; 4Kn namespaces are handled with read-modify-write internally.
 */

typedef struct {
    char     model[41];
    char     serial[21];
    char     firmware[9];
    uint32_t version;          /* VS register: major<<16 | minor<<8 | tertiary */
    uint32_t nsid;
    uint32_t block_size;       /* native logical block size in bytes */
    uint64_t block_count;      /* native logical blocks in the namespace */
    uint32_t max_transfer;     /* bytes per command used by the driver */
    uint8_t  pci_bus, pci_device, pci_function;
    uint16_t pci_vendor, pci_dev_id;
    uint64_t mmio_phys;
} nvme_info_t;

/* Register the PCI driver (class 01h / subclass 08h / prog-if 02h). */
void nvme_init(void);

bool nvme_is_available(void);
bool nvme_get_info(nvme_info_t *out);

bool nvme_read_sectors(uint64_t lba, uint32_t sector_count, uint8_t *buffer);
bool nvme_write_sectors(uint64_t lba, uint32_t sector_count, const uint8_t *buffer);
bool nvme_flush(void);

/* Orderly shutdown (CC.SHN) so the SSD commits its caches before power-off. */
void nvme_shutdown(void);

#endif /* DRIVERS_NVME_H */
