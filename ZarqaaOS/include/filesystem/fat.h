#ifndef FILESYSTEM_FAT_H
#define FILESYSTEM_FAT_H

#include "zarqaa/types.h"

/* Initialize the FAT filesystem by probing the primary ATA drive */
bool fat_init(void);

/* Check if FAT is mounted and optionally retrieve the volume label */
bool fat_is_mounted(char *label_out);

typedef enum {
    STORAGE_BACKEND_AUTO = 0,   /* nothing mounted yet: AHCI, then ATA */
    STORAGE_BACKEND_NVME,
    STORAGE_BACKEND_AHCI,
    STORAGE_BACKEND_ATA,
} storage_backend_t;

/* Sector reader for the disk /hd0 is mounted from (512-byte sectors) */
bool storage_read_sectors(uint32_t lba, uint32_t sector_count, uint8_t *buffer);
/* Read from a specific disk regardless of which one is mounted */
bool storage_read_sectors_from(storage_backend_t backend, uint32_t lba, uint32_t sector_count, uint8_t *buffer);
/* Write to a specific disk (NVMe and AHCI; legacy ATA PIO is read-only) */
bool storage_write_sectors_from(storage_backend_t backend, uint32_t lba, uint32_t sector_count, const uint8_t *buffer);
/* Disk /hd0 was mounted from, or AUTO when nothing is mounted */
storage_backend_t storage_mounted_backend(void);

/* Retrieve FAT filesystem details: partition start LBA, FAT type, label, total sectors, cluster size */
bool fat_get_volume_info(uint32_t *part_lba, bool *is_fat32_out, char *vol_name_out, uint32_t *total_sec_out, uint32_t *cluster_sz_out);

#endif /* FILESYSTEM_FAT_H */
