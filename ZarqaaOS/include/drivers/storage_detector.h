/*
 * Zarqaa OS 0.1 - Storage Detector & Hardware Disk Diagnostics
 * Creator: Abdelhak Chabbi & AI
 *
 * Real storage discovery subsystem:
 *   - Probes PCI bus for Mass Storage Controllers (AHCI, IDE, NVMe, SCSI, VirtIO)
 *   - Probes physical drives, models, serial numbers and firmware
 *   - Analyzes partition tables (MBR & GPT) and filesystem signatures (FAT, ISO9660, Ext)
 *   - Live sector I/O benchmarks (bandwidth & latency)
 */

#ifndef STORAGE_DETECTOR_H
#define STORAGE_DETECTOR_H

#include <stdint.h>
#include <stdbool.h>

#define MAX_STORAGE_DEVICES       6
#define MAX_PARTITIONS_PER_DEVICE 6

enum storage_bus_type {
    STORAGE_BUS_AHCI_SATA = 0,
    STORAGE_BUS_ATA_IDE,
    STORAGE_BUS_ATAPI_CDROM,
    STORAGE_BUS_NVME,
    STORAGE_BUS_VIRTIO_BLK,
    STORAGE_BUS_RAMDISK
};

enum storage_media_type {
    STORAGE_MEDIA_UNKNOWN = 0,
    STORAGE_MEDIA_SSD,
    STORAGE_MEDIA_HDD,
    STORAGE_MEDIA_OPTICAL,
    STORAGE_MEDIA_VIRTUAL
};

enum partition_fs_type {
    PART_FS_UNKNOWN = 0,
    PART_FS_FAT12,
    PART_FS_FAT16,
    PART_FS_FAT32,
    PART_FS_ISO9660,
    PART_FS_EXT2_4,
    PART_FS_GPT_PROTECTIVE,
    PART_FS_RAMFS,
    PART_FS_NTFS
};

struct storage_partition_info {
    int part_num;                    /* 1-based index (1, 2, ...) */
    enum partition_fs_type fs_type;
    char fs_name[24];                /* "FAT32", "FAT16", "ISO9660", etc. */
    char label[32];                  /* "USB Drive", "ZARQAA_OS", etc. */
    char mount_point[32];            /* "/hd0", "/", etc. */
    uint64_t start_lba;
    uint64_t total_sectors;
    uint64_t size_bytes;
    bool is_bootable;
    bool is_mounted;
    uint8_t sys_id;                  /* MBR type byte (0x0C, 0x83, etc.) */
};

struct storage_device_info {
    int dev_id;                      /* 0, 1, 2... */
    enum storage_bus_type bus_type;
    char bus_name[32];               /* "SATA III (AHCI 1.0)", "IDE / PATA Master", etc. */
    char model[48];                  /* "QEMU HARDDISK", "SAMSUNG SSD 870", etc. */
    char serial[32];                 /* Serial number */
    char firmware[16];               /* Firmware revision */
    uint64_t total_sectors;
    uint32_t sector_size;            /* 512, 2048 */
    uint64_t capacity_bytes;
    bool is_read_only;
    bool dma_enabled;
    enum storage_media_type media_type;
    bool hardware_identified;
    uint16_t rotation_rate_rpm; /* ATA IDENTIFY word 217, zero when unknown/SSD. */

    /* Hardware PCI coordinates & registers */
    uint8_t pci_bus;
    uint8_t pci_device;
    uint8_t pci_function;
    uint16_t pci_vendor;
    uint16_t pci_dev_id;
    uint32_t mmio_base;
    int port_or_channel;

    /* Partition layout */
    char part_scheme[24];            /* "MBR (Master Boot Record)", "GPT (GUID Partition)", etc. */
    int partition_count;
    struct storage_partition_info partitions[MAX_PARTITIONS_PER_DEVICE];

    /* Real-time Diagnostics & Benchmark */
    bool has_benchmark;
    uint32_t read_speed_mb_s;        /* Throughput in MB/s */
    uint32_t latency_us;             /* Latency in microseconds */
};

/* Core Subsystem APIs */
void storage_detector_init(void);
void storage_detector_scan_all(void);
int storage_detector_get_device_count(void);
const struct storage_device_info *storage_detector_get_device(int index);
bool storage_detector_benchmark(int device_index, uint32_t *mb_per_sec, uint32_t *latency_us);

#endif /* STORAGE_DETECTOR_H */
