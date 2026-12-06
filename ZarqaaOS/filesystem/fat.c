#include "filesystem/fat.h"
#include "filesystem/vfs.h"
#include "drivers/ata.h"
#include "drivers/ahci.h"
#include "drivers/nvme.h"
#include "kernel/heap.h"
#include "zarqaa/types.h"
#include "zarqaa/string.h"
#include "kernel/early_boot_log.h"

#pragma pack(push, 1)
struct fat_bpb {
    uint8_t  jmp[3];
    char     oem[8];
    uint16_t bytes_per_sector;
    uint8_t  sectors_per_cluster;
    uint16_t reserved_sectors;
    uint8_t  fat_count;
    uint16_t root_dir_entries;
    uint16_t total_sectors_16;
    uint8_t  media_descriptor;
    uint16_t sectors_per_fat_16;
    uint16_t sectors_per_track;
    uint16_t head_count;
    uint32_t hidden_sectors;
    uint32_t total_sectors_32;
    
    /* FAT32 Extended fields */
    uint32_t sectors_per_fat_32;
    uint16_t ext_flags;
    uint16_t fs_version;
    uint32_t root_cluster;
    uint16_t fs_info;
    uint16_t backup_boot_sector;
    uint8_t  reserved[12];
    uint8_t  drive_number;
    uint8_t  reserved1;
    uint8_t  boot_signature;
    uint32_t volume_id;
    char     volume_label[11];
    char     fs_type[8];
};

struct fat_dir_entry {
    char     name[11];
    uint8_t  attr;
    uint8_t  nt_reserved;
    uint8_t  creation_time_tenth;
    uint16_t creation_time;
    uint16_t creation_date;
    uint16_t last_access_date;
    uint16_t cluster_high;
    uint16_t last_write_time;
    uint16_t last_write_date;
    uint16_t cluster_low;
    uint32_t size;
};
#pragma pack(pop)

#define FAT_ATTR_READ_ONLY 0x01
#define FAT_ATTR_HIDDEN    0x02
#define FAT_ATTR_SYSTEM    0x04
#define FAT_ATTR_VOLUME_ID 0x08
#define FAT_ATTR_DIRECTORY 0x10
#define FAT_ATTR_ARCHIVE   0x20
#define FAT_ATTR_LFN       (FAT_ATTR_READ_ONLY | FAT_ATTR_HIDDEN | FAT_ATTR_SYSTEM | FAT_ATTR_VOLUME_ID)

static uint32_t partition_lba = 0;
static struct fat_bpb bpb;
static uint32_t fat_start_lba;
static uint32_t data_start_lba;
static uint32_t root_dir_lba;
static uint32_t root_dir_sectors;
static bool is_fat32 = false;

static bool is_mounted = false;
static uint32_t fat_total_clusters = 0;
static bool fat_writable = false;
#ifdef ZARQAA_FAT_SELFTEST
static void fat_selftest(void);
#endif
static char volume_name[12] = "USB Drive";

static uint32_t cluster_to_lba(uint32_t cluster) {
    if (is_fat32) {
        return data_start_lba + (cluster - 2) * bpb.sectors_per_cluster;
    } else {
        return data_start_lba + (cluster - 2) * bpb.sectors_per_cluster;
    }
}

static storage_backend_t active_backend = STORAGE_BACKEND_AUTO;

bool storage_read_sectors_from(storage_backend_t backend, uint32_t lba, uint32_t sector_count, uint8_t *buffer) {
    switch (backend) {
    case STORAGE_BACKEND_NVME: return nvme_read_sectors(lba, sector_count, buffer);
    case STORAGE_BACKEND_AHCI: return ahci_read_sectors(lba, sector_count, buffer);
    case STORAGE_BACKEND_ATA:  return ata_read_sectors(lba, sector_count, buffer);
    default:
        /* Try AHCI first, if it fails fall back to ATA/PIO */
        if (ahci_is_available() && ahci_read_sectors(lba, sector_count, buffer))
            return true;
        return ata_read_sectors(lba, sector_count, buffer);
    }
}

bool storage_read_sectors(uint32_t lba, uint32_t sector_count, uint8_t *buffer) {
    return storage_read_sectors_from(active_backend, lba, sector_count, buffer);
}

bool storage_write_sectors_from(storage_backend_t backend, uint32_t lba, uint32_t sector_count, const uint8_t *buffer) {
    switch (backend) {
    case STORAGE_BACKEND_NVME: return nvme_write_sectors(lba, sector_count, buffer);
    case STORAGE_BACKEND_AHCI: return ahci_write_sectors(lba, sector_count, buffer);
    default:                   return false;
    }
}

storage_backend_t storage_mounted_backend(void) {
    return is_mounted ? active_backend : STORAGE_BACKEND_AUTO;
}

static uint32_t fat_get_next_cluster(uint32_t cluster) {
    if (cluster < 2) return 0x0FFFFFFF;
    
    uint8_t *fat_buf = (uint8_t *)kmalloc(512);
    if (!fat_buf) return 0x0FFFFFFF;
    
    uint32_t next = 0x0FFFFFFF;
    if (is_fat32) {
        uint32_t fat_offset = cluster * 4;
        uint32_t fat_sector = fat_start_lba + (fat_offset / 512);
        uint32_t ent_offset = fat_offset % 512;
        if (storage_read_sectors(fat_sector, 1, fat_buf)) {
            next = (*(uint32_t *)(fat_buf + ent_offset)) & 0x0FFFFFFF;
            if (next >= 0x0FFFFFF8 || next == 0) next = 0x0FFFFFFF;
        }
    } else {
        uint32_t fat_offset = cluster * 2;
        uint32_t fat_sector = fat_start_lba + (fat_offset / 512);
        uint32_t ent_offset = fat_offset % 512;
        if (storage_read_sectors(fat_sector, 1, fat_buf)) {
            next = *(uint16_t *)(fat_buf + ent_offset);
            if (next >= 0xFFF8 || next == 0) next = 0x0FFFFFFF;
        }
    }
    
    kfree(fat_buf);
    return next;
}

static struct vfs_node *fat_add_node(struct vfs_node *parent, const char *name, int type,
                                     uint32_t size, uint32_t cluster, uint32_t lba, uint32_t off) {
    struct vfs_node *n = vfs_create_fat_node(parent, name, type, size, cluster);
    if (n) {
        n->on_fat = 1;
        n->fat_dirent_lba = lba;
        n->fat_dirent_off = (uint16_t)off;
    }
    return n;
}

void fat_parse_dir(uint32_t start_cluster, struct vfs_node *parent) {
    uint8_t *sector_buf = (uint8_t *)kmalloc(512);
    if (!sector_buf) return;
    
    if (start_cluster == 0 && !is_fat32) {
        uint32_t current_lba = root_dir_lba;
        for (uint32_t s = 0; s < root_dir_sectors; s++) {
            if (!storage_read_sectors(current_lba + s, 1, sector_buf)) {
                kfree(sector_buf);
                return;
            }
            
            struct fat_dir_entry *entries = (struct fat_dir_entry *)sector_buf;
            for (int i = 0; i < 512 / sizeof(struct fat_dir_entry); i++) {
                if (entries[i].name[0] == 0x00) {
                    kfree(sector_buf);
                    return; // End of directory
                }
                if ((uint8_t)entries[i].name[0] == 0xE5) continue; // Deleted
                if (entries[i].attr == FAT_ATTR_LFN) continue; // Skip LFN
                if (entries[i].attr & FAT_ATTR_VOLUME_ID) {
                    int k = 0;
                    for (int j = 0; j < 11; j++) {
                        if (entries[i].name[j] != ' ') volume_name[k++] = entries[i].name[j];
                    }
                    volume_name[k] = '\0';
                    continue;
                }
                
                // Parse 8.3 name
                char filename[13];
                int j, k = 0;
                for (j = 0; j < 8 && entries[i].name[j] != ' '; j++) {
                    filename[k++] = entries[i].name[j];
                }
                if (entries[i].name[8] != ' ') {
                    filename[k++] = '.';
                    for (j = 8; j < 11 && entries[i].name[j] != ' '; j++) {
                        filename[k++] = entries[i].name[j];
                    }
                }
                filename[k] = '\0';
                
                uint32_t cluster = entries[i].cluster_low | (entries[i].cluster_high << 16);
                int type = (entries[i].attr & FAT_ATTR_DIRECTORY) ? VFS_DIRECTORY : VFS_FILE;
                fat_add_node(parent, filename, type, entries[i].size, cluster, current_lba + s, i * 32u);
            }
        }
    } else {
        // FAT32 root directory or FAT12/16/32 subdirectories (walking cluster chain)
        uint32_t cur_cluster = start_cluster;
        while (cur_cluster < 0x0FFFFFF8 && cur_cluster >= 2) {
            uint32_t current_lba = cluster_to_lba(cur_cluster);
            
            for (uint32_t s = 0; s < bpb.sectors_per_cluster; s++) {
                if (!storage_read_sectors(current_lba + s, 1, sector_buf)) {
                    kfree(sector_buf);
                    return;
                }
                
                struct fat_dir_entry *entries = (struct fat_dir_entry *)sector_buf;
                for (int i = 0; i < 512 / sizeof(struct fat_dir_entry); i++) {
                    if (entries[i].name[0] == 0x00) {
                        kfree(sector_buf);
                        return; // End of directory
                    }
                    if ((uint8_t)entries[i].name[0] == 0xE5) continue;
                    if (entries[i].attr == FAT_ATTR_LFN) continue;
                    if (entries[i].attr & FAT_ATTR_VOLUME_ID) {
                        int k = 0;
                        for (int j = 0; j < 11; j++) {
                            if (entries[i].name[j] != ' ') volume_name[k++] = entries[i].name[j];
                        }
                        volume_name[k] = '\0';
                        continue;
                    }
                    
                    char filename[13];
                    int j, k = 0;
                    for (j = 0; j < 8 && entries[i].name[j] != ' '; j++) {
                        filename[k++] = entries[i].name[j];
                    }
                    if (entries[i].name[8] != ' ') {
                        filename[k++] = '.';
                        for (j = 8; j < 11 && entries[i].name[j] != ' '; j++) {
                            filename[k++] = entries[i].name[j];
                        }
                    }
                    filename[k] = '\0';
                    
                    uint32_t cluster = entries[i].cluster_low | (entries[i].cluster_high << 16);
                    int type = (entries[i].attr & FAT_ATTR_DIRECTORY) ? VFS_DIRECTORY : VFS_FILE;
                    
                    if (strcmp(filename, ".") != 0 && strcmp(filename, "..") != 0) {
                        fat_add_node(parent, filename, type, entries[i].size, cluster, current_lba + s, i * 32u);
                    }
                }
            }
            
            cur_cluster = fat_get_next_cluster(cur_cluster);
        }
    }
    kfree(sector_buf);
}

static bool fat_mount_current(void) {
    /* Use heap buffer - stack buffers break AHCI DMA on real hardware */
    extern void *kmalloc(size_t size);
    extern void kfree(void *ptr);
    uint8_t *sector_buf = (uint8_t *)kmalloc(512);
    if (!sector_buf) {
        early_blog(BLOG_FAIL, "FAT", "kmalloc(512) failed!");
        return false;
    }
    
    early_blog(BLOG_INFO, "FAT", "Reading MBR (sector 0)...");
    // Read MBR (Sector 0)
    if (!storage_read_sectors(0, 1, sector_buf)) {
        early_blog(BLOG_WARN, "FAT", "MBR read failed (no disk?)");
        kfree(sector_buf);
        return false;
    }
    early_blog(BLOG_OK, "FAT", "MBR read successful");
    
    // Check boot signature
    if (sector_buf[510] != 0x55 || sector_buf[511] != 0xAA) {
        kprintf("[FAT] No boot signature found on drive 0.\n");
        kfree(sector_buf);
        return false;
    }
    
    // Very simple check: Is this already a FAT BPB or an MBR?
    if ((sector_buf[0] == 0xEB && sector_buf[2] == 0x90) || sector_buf[0] == 0xE9) {
        partition_lba = 0;
    } else {
        // It's an MBR. Find first partition
        uint8_t *part_table = &sector_buf[0x1BE];
        uint8_t sys_id = part_table[4];
        if (sys_id == 0x00) {
            kprintf("[FAT] No partition found.\n");
            kfree(sector_buf);
            return false;
        }
        
        if (sys_id == 0xEE) {
            early_blog(BLOG_INFO, "FAT", "GPT Protective MBR found, parsing GPT...");
            if (!storage_read_sectors(1, 1, sector_buf)) {
                kprintf("[FAT] Failed to read GPT header.\n");
                kfree(sector_buf);
                return false;
            }
            if (memcmp(sector_buf, "EFI PART", 8) != 0) {
                kprintf("[FAT] Invalid GPT signature.\n");
                kfree(sector_buf);
                return false;
            }
            
            uint64_t part_array_lba = *(uint64_t *)&sector_buf[72];
            uint32_t num_parts = *(uint32_t *)&sector_buf[80];
            uint32_t part_size = *(uint32_t *)&sector_buf[84];
            
            bool found = false;
            uint32_t sectors_to_read = (num_parts * part_size + 511) / 512;
            
            for (uint32_t s = 0; s < sectors_to_read; s++) {
                if (!storage_read_sectors(part_array_lba + s, 1, sector_buf)) break;
                for (uint32_t i = 0; i < 512 / part_size; i++) {
                    uint8_t *entry = sector_buf + (i * part_size);
                    uint8_t efi_guid[16] = {0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11, 0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B};
                    uint8_t data_guid[16] = {0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44, 0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7};
                    
                    if (memcmp(entry, efi_guid, 16) == 0 || memcmp(entry, data_guid, 16) == 0) {
                        partition_lba = (uint32_t)(*(uint64_t *)&entry[32]);
                        found = true;
                        break;
                    }
                }
                if (found) break;
            }
            
            if (!found) {
                kprintf("[FAT] No FAT GPT partition found.\n");
                kfree(sector_buf);
                return false;
            }
        } else {
            partition_lba = *(uint32_t *)&part_table[8];
        }
        kprintf("[FAT] Partition at LBA %u\n", partition_lba);
    }
    
    // Read BPB
    if (!storage_read_sectors(partition_lba, 1, sector_buf)) {
        kfree(sector_buf);
        return false;
    }
    memcpy(&bpb, sector_buf, sizeof(struct fat_bpb));
    kfree(sector_buf);
    
    early_blog(BLOG_INFO, "FAT", "Parsing BPB geometry...");
    fat_start_lba = partition_lba + bpb.reserved_sectors;
    
    uint32_t fat_size = (bpb.sectors_per_fat_16 != 0) ? bpb.sectors_per_fat_16 : bpb.sectors_per_fat_32;
    
    if (bpb.bytes_per_sector == 0 || bpb.sectors_per_cluster == 0) {
        early_blog(BLOG_FAIL, "FAT", "Invalid BPB: sector or cluster size is 0");
        return false;
    }
    
    root_dir_lba = fat_start_lba + (bpb.fat_count * fat_size);
    root_dir_sectors = ((bpb.root_dir_entries * 32) + (bpb.bytes_per_sector - 1)) / bpb.bytes_per_sector;
    
    data_start_lba = root_dir_lba + root_dir_sectors;
    
    uint32_t total_sectors = (bpb.total_sectors_16 != 0) ? bpb.total_sectors_16 : bpb.total_sectors_32;
    uint32_t data_sectors = total_sectors - (bpb.reserved_sectors + (bpb.fat_count * fat_size) + root_dir_sectors);
    uint32_t total_clusters = data_sectors / bpb.sectors_per_cluster;
    
    char fmt_msg[64];
    if (total_clusters < 4085) {
        is_fat32 = false;
        sprintf(fmt_msg, "Detected FAT12 (%u clusters)", total_clusters);
    } else if (total_clusters < 65525) {
        is_fat32 = false;
        sprintf(fmt_msg, "Detected FAT16 (%u clusters)", total_clusters);
    } else {
        is_fat32 = true;
        sprintf(fmt_msg, "Detected FAT32 (%u clusters)", total_clusters);
    }
    early_blog(BLOG_OK, "FAT", fmt_msg);
    
    early_blog(BLOG_INFO, "FAT", "Creating /hd0 VFS node...");
    struct vfs_node *hd0 = vfs_create_dir(vfs_get_root(), "hd0");
    if (!hd0) {
        early_blog(BLOG_FAIL, "FAT", "Failed to create /hd0 node");
        return false;
    }
    
    early_blog(BLOG_INFO, "FAT", "Parsing root directory...");
    if (is_fat32) {
        fat_parse_dir(bpb.root_cluster, hd0);
    } else {
        fat_parse_dir(0, hd0);
    }
    
    early_blog(BLOG_OK, "FAT", "Root directory parsed");
    hd0->on_fat = 1;                      /* dirent_lba 0 marks the volume root */
    fat_total_clusters = total_clusters;
    fat_writable = total_clusters >= 4085 && bpb.bytes_per_sector == 512 &&
                   (active_backend == STORAGE_BACKEND_NVME || active_backend == STORAGE_BACKEND_AHCI);
    is_mounted = true;
    kprintf("[FAT] Mounted successfully to /hd0 (%s)\n",
            fat_writable ? "read-write" : "read-only: FAT12, non-512 sectors or PIO disk");
#ifdef ZARQAA_FAT_SELFTEST
    fat_selftest();
#endif
    return true;
}

/* Mount the first disk that carries a FAT volume: NVMe, then SATA, then IDE. */
bool fat_init(void) {
    static const struct { storage_backend_t backend; const char *name; } disks[] = {
        { STORAGE_BACKEND_NVME, "NVMe" },
        { STORAGE_BACKEND_AHCI, "AHCI" },
        { STORAGE_BACKEND_ATA,  "ATA"  },
    };
    for (unsigned i = 0; i < sizeof(disks) / sizeof(disks[0]); i++) {
        storage_backend_t b = disks[i].backend;
        if ((b == STORAGE_BACKEND_NVME && !nvme_is_available()) ||
            (b == STORAGE_BACKEND_AHCI && !ahci_is_available()) ||
            (b == STORAGE_BACKEND_ATA  && !ata_is_available()))
            continue;
        kprintf("[FAT] Probing %s disk...\n", disks[i].name);
        active_backend = b;
        if (fat_mount_current()) return true;
    }
    active_backend = STORAGE_BACKEND_AUTO;
    return false;
}

bool fat_is_mounted(char *label_out) {
    if (!is_mounted) return false;
    if (label_out) strcpy(label_out, volume_name);
    return true;
}

bool fat_get_volume_info(uint32_t *part_lba, bool *is_fat32_out, char *vol_name_out, uint32_t *total_sec_out, uint32_t *cluster_sz_out) {
    if (!is_mounted) return false;
    if (part_lba) *part_lba = partition_lba;
    if (is_fat32_out) *is_fat32_out = is_fat32;
    if (vol_name_out) {
        strncpy(vol_name_out, volume_name, 12);
        vol_name_out[11] = '\0';
    }
    if (total_sec_out) {
        *total_sec_out = (bpb.total_sectors_16 != 0) ? bpb.total_sectors_16 : bpb.total_sectors_32;
    }
    if (cluster_sz_out) {
        *cluster_sz_out = bpb.sectors_per_cluster * bpb.bytes_per_sector;
    }
    return true;
}

int fat_read_file(struct vfs_node *node, void *buffer, size_t size, size_t offset) {
    if (!node || !buffer || size == 0) return 0;
    if (offset >= node->size) return 0;
    
    uint8_t *sector_buf = (uint8_t *)kmalloc(512);
    if (!sector_buf) return 0;
    
    uint32_t cluster_size = bpb.sectors_per_cluster * 512;
    if (cluster_size == 0) {
        kfree(sector_buf);
        return 0;
    }
    
    uint32_t current_cluster = node->fat_cluster;
    uint32_t clusters_to_skip = offset / cluster_size;
    
    // Skip to target cluster
    for (uint32_t k = 0; k < clusters_to_skip; k++) {
        current_cluster = fat_get_next_cluster(current_cluster);
        if (current_cluster >= 0x0FFFFFF8 || current_cluster < 2) {
            kfree(sector_buf);
            return 0;
        }
    }
    
    uint32_t offset_in_cluster = offset % cluster_size;
    uint32_t current_offset = offset;
    uint8_t *out = (uint8_t *)buffer;
    size_t bytes_read = 0;
    
    while (bytes_read < size && current_offset < node->size && current_cluster < 0x0FFFFFF8 && current_cluster >= 2) {
        uint32_t lba = cluster_to_lba(current_cluster);
        
        for (int i = 0; i < bpb.sectors_per_cluster; i++) {
            if (!storage_read_sectors(lba + i, 1, sector_buf)) {
                kfree(sector_buf);
                return bytes_read;
            }
            
            uint32_t start_copy = 0;
            if (offset_in_cluster > 0) {
                if (offset_in_cluster >= 512) {
                    offset_in_cluster -= 512;
                    continue;
                }
                start_copy = offset_in_cluster;
                offset_in_cluster = 0;
            }
            
            uint32_t to_copy = 512 - start_copy;
            if (bytes_read + to_copy > size) to_copy = size - bytes_read;
            if (current_offset + to_copy > node->size) to_copy = node->size - current_offset;
            
            memcpy(out + bytes_read, sector_buf + start_copy, to_copy);
            bytes_read += to_copy;
            current_offset += to_copy;
            
            if (bytes_read >= size || current_offset >= node->size) break;
        }
        
        current_cluster = fat_get_next_cluster(current_cluster);
    }
    
    kfree(sector_buf);
    return bytes_read;
}

/* ======================================================================
 * Write support (FAT16 / FAT32, 8.3 names)
 *
 * Every FAT update is written to all FAT copies. Directory entries are
 * located through vfs_node.fat_dirent_lba/off recorded at parse/create
 * time. No journal: a power cut mid-write can leave lost clusters, which
 * fsck/chkdsk reclaims, but never cross-links existing files.
 * ====================================================================== */

#include "kernel/spinlock.h"

/* Plain lock: storage drivers sleep on MSI completions with interrupts on. */
static spinlock_t fat_lock = SPINLOCK_INIT;
static uint32_t alloc_hint = 2;
static uint8_t  fat_cache[512];
static uint32_t fat_cache_lba = 0xFFFFFFFFu;
static bool     fsinfo_dirty_marked = false;

/* No RTC driver yet: stamp new entries with 2026-01-01 00:00. */
#define FAT_STAMP_DATE ((uint16_t)(((2026 - 1980) << 9) | (1 << 5) | 1))
#define FAT_STAMP_TIME ((uint16_t)0)

static bool wr_sectors(uint32_t lba, uint32_t n, const uint8_t *buf) {
    return storage_write_sectors_from(active_backend, lba, n, buf);
}

static uint32_t fat_size_sectors(void) {
    return bpb.sectors_per_fat_16 ? bpb.sectors_per_fat_16 : bpb.sectors_per_fat_32;
}

static bool is_eoc(uint32_t v) { return is_fat32 ? v >= 0x0FFFFFF8u : v >= 0xFFF8u; }
static uint32_t eoc_value(void) { return is_fat32 ? 0x0FFFFFFFu : 0xFFFFu; }

static bool fat_get(uint32_t cluster, uint32_t *out) {
    uint32_t off = cluster * (is_fat32 ? 4u : 2u);
    uint32_t lba = fat_start_lba + off / 512u, in = off % 512u;
    if (lba != fat_cache_lba) {
        if (!storage_read_sectors(lba, 1, fat_cache)) { fat_cache_lba = 0xFFFFFFFFu; return false; }
        fat_cache_lba = lba;
    }
    *out = is_fat32 ? (*(uint32_t *)(fat_cache + in) & 0x0FFFFFFFu) : *(uint16_t *)(fat_cache + in);
    return true;
}

static bool fat_set(uint32_t cluster, uint32_t value) {
    uint32_t dummy;
    if (!fat_get(cluster, &dummy)) return false;          /* loads the sector into the cache */
    uint32_t off = cluster * (is_fat32 ? 4u : 2u), in = off % 512u;
    if (is_fat32) {
        uint32_t *e = (uint32_t *)(fat_cache + in);
        *e = (*e & 0xF0000000u) | (value & 0x0FFFFFFFu);  /* top 4 bits are reserved */
    } else {
        *(uint16_t *)(fat_cache + in) = (uint16_t)value;
    }
    for (uint32_t f = 0; f < bpb.fat_count; f++)
        if (!wr_sectors(fat_cache_lba + f * fat_size_sectors(), 1, fat_cache)) return false;
    return true;
}

/* The free-cluster count in FSInfo becomes stale; mark it unknown once. */
static void fsinfo_invalidate(void) {
    if (fsinfo_dirty_marked || !is_fat32 || !bpb.fs_info || bpb.fs_info == 0xFFFF) return;
    uint8_t s[512];
    uint32_t lba = partition_lba + bpb.fs_info;
    if (storage_read_sectors(lba, 1, s) && *(uint32_t *)s == 0x41615252u &&
        *(uint32_t *)(s + 484) == 0x61417272u) {
        *(uint32_t *)(s + 488) = 0xFFFFFFFFu;
        *(uint32_t *)(s + 492) = 0xFFFFFFFFu;
        wr_sectors(lba, 1, s);
    }
    fsinfo_dirty_marked = true;
}

static bool zero_cluster(uint32_t cluster) {
    uint8_t z[512];
    memset(z, 0, sizeof(z));
    uint32_t lba = cluster_to_lba(cluster);
    for (uint32_t i = 0; i < bpb.sectors_per_cluster; i++)
        if (!wr_sectors(lba + i, 1, z)) return false;
    return true;
}

/* Allocate a free cluster, terminate it, and link it after `prev` (if any). */
static uint32_t alloc_cluster(uint32_t prev, bool zero) {
    fsinfo_invalidate();
    for (uint32_t n = 0; n < fat_total_clusters; n++) {
        uint32_t c = 2u + (alloc_hint - 2u + n) % fat_total_clusters;
        uint32_t v;
        if (!fat_get(c, &v)) return 0;
        if (v != 0) continue;
        if (!fat_set(c, eoc_value())) return 0;
        if (zero && !zero_cluster(c)) return 0;
        if (prev && !fat_set(prev, c)) return 0;
        alloc_hint = c + 1u;
        if (alloc_hint >= fat_total_clusters + 2u) alloc_hint = 2;
        return c;
    }
    kprintf("[FAT] volume full\n");
    return 0;
}

static void free_chain(uint32_t c) {
    fsinfo_invalidate();
    for (uint32_t guard = 0; c >= 2 && !is_eoc(c) && guard < fat_total_clusters; guard++) {
        uint32_t next;
        if (!fat_get(c, &next) || !fat_set(c, 0)) return;
        c = next;
    }
}

/* Cut a chain after `keep` clusters so a shrunk file stays fsck-clean. */
static void truncate_chain(uint32_t first, uint32_t keep) {
    if (first < 2) return;
    if (keep == 0) { free_chain(first); return; }

    uint32_t c = first;
    for (uint32_t i = 0; i + 1 < keep; i++) {
        uint32_t next;
        if (!fat_get(c, &next) || is_eoc(next) || next < 2) return;
        c = next;
    }

    uint32_t tail;
    if (fat_get(c, &tail) && tail >= 2 && !is_eoc(tail)) {
        fat_set(c, eoc_value());
        free_chain(tail);
    }
}

/* First cluster of a directory; 0 means the fixed FAT12/16 root region. */
static uint32_t dir_first_cluster(struct vfs_node *dir) {
    if (dir->fat_dirent_lba == 0) return is_fat32 ? bpb.root_cluster : 0;
    return dir->fat_cluster;
}

/* "notes.txt" -> "NOTES   TXT". Only strict 8.3 names; no long-name entries yet. */
static bool make_83(const char *name, char out[11]) {
    static const char extra[] = "!#$%&'()-@^_`{}~";
    memset(out, ' ', 11);
    if (!name[0] || name[0] == '.') return false;
    const char *dot = strrchr(name, '.');
    int base_len = dot ? (int)(dot - name) : (int)strlen(name);
    int ext_len = dot ? (int)strlen(dot + 1) : 0;
    if (base_len < 1 || base_len > 8 || ext_len > 3 || (dot && ext_len == 0)) return false;
    for (int i = 0; name[i]; i++) {
        if (name + i == dot) continue;
        char c = name[i];
        if (c >= 'a' && c <= 'z') c -= 32;
        bool ok = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c & 0x80);
        for (const char *e = extra; !ok && *e; e++) ok = (c == *e);
        if (!ok) return false;
        if (i < base_len) out[i] = c;
        else out[8 + (i - base_len - 1)] = c;
    }
    return true;
}

static void format_83(const char n11[11], char *out) {
    int k = 0;
    for (int j = 0; j < 8 && n11[j] != ' '; j++) out[k++] = n11[j];
    if (n11[8] != ' ') {
        out[k++] = '.';
        for (int j = 8; j < 11 && n11[j] != ' '; j++) out[k++] = n11[j];
    }
    out[k] = '\0';
}

/* Find a free 32-byte slot in `dir`, growing a cluster-chained directory if full. */
static bool dir_alloc_slot(struct vfs_node *dir, uint32_t *lba_out, uint16_t *off_out) {
    uint8_t s[512];
    uint32_t c = dir_first_cluster(dir);
    if (c == 0) {
        for (uint32_t i = 0; i < root_dir_sectors; i++) {
            if (!storage_read_sectors(root_dir_lba + i, 1, s)) return false;
            for (uint32_t o = 0; o < 512; o += 32)
                if (s[o] == 0x00 || s[o] == 0xE5) { *lba_out = root_dir_lba + i; *off_out = (uint16_t)o; return true; }
        }
        kprintf("[FAT] root directory full\n");
        return false;
    }
    uint32_t last = c;
    for (uint32_t guard = 0; c >= 2 && !is_eoc(c) && guard < fat_total_clusters; guard++) {
        uint32_t lba = cluster_to_lba(c);
        for (uint32_t i = 0; i < bpb.sectors_per_cluster; i++) {
            if (!storage_read_sectors(lba + i, 1, s)) return false;
            for (uint32_t o = 0; o < 512; o += 32)
                if (s[o] == 0x00 || s[o] == 0xE5) { *lba_out = lba + i; *off_out = (uint16_t)o; return true; }
        }
        last = c;
        if (!fat_get(c, &c)) return false;
    }
    uint32_t grown = alloc_cluster(last, true);
    if (!grown) return false;
    *lba_out = cluster_to_lba(grown);
    *off_out = 0;
    return true;
}

static bool write_dirent(uint32_t lba, uint16_t off, const struct fat_dir_entry *e) {
    uint8_t s[512];
    if (!storage_read_sectors(lba, 1, s)) return false;
    memcpy(s + off, e, sizeof(*e));
    return wr_sectors(lba, 1, s);
}

/* Push node->size / node->fat_cluster back into its directory entry. */
static bool update_dirent(struct vfs_node *node) {
    uint8_t s[512];
    if (node->fat_dirent_lba == 0) return true;
    if (!storage_read_sectors(node->fat_dirent_lba, 1, s)) return false;
    struct fat_dir_entry *e = (struct fat_dir_entry *)(s + node->fat_dirent_off);
    e->cluster_low = (uint16_t)node->fat_cluster;
    e->cluster_high = is_fat32 ? (uint16_t)(node->fat_cluster >> 16) : 0;
    e->size = node->type == VFS_DIRECTORY ? 0 : (uint32_t)node->size;
    e->last_write_date = FAT_STAMP_DATE;
    e->last_write_time = FAT_STAMP_TIME;
    e->last_access_date = FAT_STAMP_DATE;
    if (node->type == VFS_FILE) e->attr |= FAT_ATTR_ARCHIVE;
    return wr_sectors(node->fat_dirent_lba, 1, s);
}

static void fill_dirent(struct fat_dir_entry *e, const char n11[11], uint8_t attr, uint32_t cluster) {
    memset(e, 0, sizeof(*e));
    memcpy(e->name, n11, 11);
    e->attr = attr;
    e->creation_date = e->last_write_date = e->last_access_date = FAT_STAMP_DATE;
    e->creation_time = e->last_write_time = FAT_STAMP_TIME;
    e->cluster_low = (uint16_t)cluster;
    e->cluster_high = is_fat32 ? (uint16_t)(cluster >> 16) : 0;
}

struct vfs_node *fat_create(struct vfs_node *parent, const char *name, int type) {
    char n11[11], display[13];
    if (!fat_writable || !parent || !parent->on_fat || !make_83(name, n11)) return NULL;
    format_83(n11, display);

    spin_lock(&fat_lock);
    struct vfs_node *node = NULL;
    uint32_t cluster = 0, lba;
    uint16_t off;

    if (type == VFS_DIRECTORY) {
        cluster = alloc_cluster(0, true);
        if (!cluster) goto out;
        struct fat_dir_entry dots[2];
        char dot[11], dotdot[11];
        memset(dot, ' ', 11); dot[0] = '.';
        memset(dotdot, ' ', 11); dotdot[0] = dotdot[1] = '.';
        uint32_t pc = dir_first_cluster(parent);
        if (parent->fat_dirent_lba == 0) pc = 0;            /* ".." to the root is 0 */
        fill_dirent(&dots[0], dot, FAT_ATTR_DIRECTORY, cluster);
        fill_dirent(&dots[1], dotdot, FAT_ATTR_DIRECTORY, pc);
        uint32_t first = cluster_to_lba(cluster);
        if (!write_dirent(first, 0, &dots[0]) || !write_dirent(first, 32, &dots[1])) {
            free_chain(cluster);
            goto out;
        }
    }

    if (!dir_alloc_slot(parent, &lba, &off)) {
        if (cluster) free_chain(cluster);
        goto out;
    }
    struct fat_dir_entry e;
    fill_dirent(&e, n11, type == VFS_DIRECTORY ? FAT_ATTR_DIRECTORY : FAT_ATTR_ARCHIVE, cluster);
    if (!write_dirent(lba, off, &e)) {
        if (cluster) free_chain(cluster);
        goto out;
    }
    node = fat_add_node(parent, display, type, 0, cluster, lba, off);
    if (node && type == VFS_DIRECTORY) node->data = (void *)1;   /* new dir: nothing to parse */
out:
    spin_unlock(&fat_lock);
    return node;
}

static int write_at_locked(struct vfs_node *node, const uint8_t *data, size_t size, size_t offset) {
    uint32_t cs = bpb.sectors_per_cluster * 512u;
    size_t old_size = node->size;
    size_t end = offset + size;
    size_t new_size = end > old_size ? end : old_size;
    /* Bytes [wstart, end) are rewritten; [old_size, offset) is a zero-filled gap. */
    size_t wstart = offset > old_size ? old_size : offset;
    if (new_size > 0xFFFFFFFFull) return -1;

    uint8_t *cbuf = (uint8_t *)kmalloc(cs);
    if (!cbuf) return -1;

    if (!node->fat_cluster) {
        node->fat_cluster = alloc_cluster(0, false);
        if (!node->fat_cluster) { kfree(cbuf); return -1; }
    }

    uint32_t need = (uint32_t)((new_size + cs - 1) / cs);
    uint32_t c = node->fat_cluster;
    int rc = (int)size;
    for (uint32_t idx = 0; idx < need; idx++) {
        if (idx > 0) {
            uint32_t next;
            if (!fat_get(c, &next)) { rc = -1; break; }
            if (next < 2 || is_eoc(next)) next = alloc_cluster(c, false);
            if (!next) { rc = -1; break; }
            c = next;
        }
        size_t cstart = (size_t)idx * cs, cend = cstart + cs;
        if (cend <= wstart || cstart >= end) continue;

        uint32_t lba = cluster_to_lba(c);
        bool full = wstart <= cstart && end >= cend;
        if (!full && cstart < old_size) {
            if (!storage_read_sectors(lba, bpb.sectors_per_cluster, cbuf)) { rc = -1; break; }
        } else if (!full) {
            memset(cbuf, 0, cs);       /* fresh cluster: never expose stale disk data */
        }
        size_t from = wstart > cstart ? wstart : cstart;
        size_t to = end < cend ? end : cend;
        for (size_t p = from; p < to; ) {
            if (p < offset) {
                size_t z = (offset < to ? offset : to) - p;
                memset(cbuf + (p - cstart), 0, z);
                p += z;
            } else {
                memcpy(cbuf + (p - cstart), data + (p - offset), to - p);
                p = to;
            }
        }
        if (!wr_sectors(lba, bpb.sectors_per_cluster, cbuf)) { rc = -1; break; }
    }
    kfree(cbuf);

    if (rc >= 0) {
        node->size = new_size;
        if (!update_dirent(node)) rc = -1;
    }
    return rc;
}

int fat_write_at(struct vfs_node *node, const void *data, size_t size, size_t offset) {
    if (!fat_writable || !node || !node->on_fat || node->type != VFS_FILE) return -1;
    if (size == 0) return 0;
    spin_lock(&fat_lock);
    int rc = write_at_locked(node, (const uint8_t *)data, size, offset);
    spin_unlock(&fat_lock);
    return rc;
}

/* Replace the whole file contents (vfs_write semantics). */
int fat_write_file(struct vfs_node *node, const void *data, size_t size) {
    if (!fat_writable || !node || !node->on_fat || node->type != VFS_FILE) return -1;
    spin_lock(&fat_lock);

    if (size == 0) {
        if (node->fat_cluster) free_chain(node->fat_cluster);
        node->fat_cluster = 0;
        node->size = 0;
        int ok = update_dirent(node) ? 0 : -1;
        spin_unlock(&fat_lock);
        return ok;
    }

    if (node->fat_cluster) {
        /* Overwrite in place instead of freeing and reallocating the whole
         * chain on every save. Shrinking still truncates the tail so the
         * volume remains consistent for fsck.fat. */
        int rc = write_at_locked(node, (const uint8_t *)data, size, 0);
        if (rc >= 0 && size < node->size) {
            uint32_t cs = bpb.sectors_per_cluster * 512u;
            uint32_t keep = cs ? (uint32_t)((size + cs - 1) / cs) : 1;
            truncate_chain(node->fat_cluster, keep);
            node->size = size;
            if (!update_dirent(node)) rc = -1;
        }
        spin_unlock(&fat_lock);
        return rc;
    }

    node->size = 0;
    int rc = update_dirent(node) ? 0 : -1;
    if (rc == 0) rc = write_at_locked(node, (const uint8_t *)data, size, 0);
    spin_unlock(&fat_lock);
    return rc;
}

int fat_delete(struct vfs_node *node) {
    if (!fat_writable || !node || !node->on_fat || node->fat_dirent_lba == 0) return -1;
    spin_lock(&fat_lock);
    int rc = -1;
    uint8_t s[512];
    if (storage_read_sectors(node->fat_dirent_lba, 1, s)) {
        s[node->fat_dirent_off] = 0xE5;
        /* Long-name entries written by other systems precede the short entry. */
        for (int o = (int)node->fat_dirent_off - 32; o >= 0 && s[o + 11] == FAT_ATTR_LFN; o -= 32)
            s[o] = 0xE5;
        if (wr_sectors(node->fat_dirent_lba, 1, s)) {
            if (node->fat_cluster) free_chain(node->fat_cluster);
            rc = 0;
        }
    }
    spin_unlock(&fat_lock);
    return rc;
}

#ifdef ZARQAA_FAT_SELFTEST
/*
 * Test builds only. Exercises create/overwrite/append-with-gap/mkdir/delete
 * through the VFS; tools/verify_fat_write.py checks the image on the host.
 */
static void fat_selftest(void) {
    bool ok = true;
    const char *msg = "written by ZarqaaOS\n";
    struct vfs_node *f = vfs_create("/hd0/zqnew.txt", VFS_FILE);
    ok = ok && f && vfs_write(f, msg, strlen(msg)) == (int)strlen(msg);

    struct vfs_node *d = vfs_create("/hd0/ZQDIR", VFS_DIRECTORY);
    struct vfs_node *g = d ? vfs_create("/hd0/ZQDIR/BIG.BIN", VFS_FILE) : NULL;
    uint8_t *big = (uint8_t *)kmalloc(12004);
    ok = ok && g && big;
    if (ok) {
        for (uint32_t i = 0; i < 9000; i++) big[i] = (uint8_t)(i * 31u + 7u);
        ok = vfs_write(g, big, 9000) == 9000 && vfs_write_at(g, "TAIL", 4, 12000) == 4 && g->size == 12004;
        memset(big + 9000, 0, 3000);
        memcpy(big + 12000, "TAIL", 4);
        uint8_t *back = (uint8_t *)kmalloc(12004);
        ok = ok && back && vfs_read(g, back, 12004, 0) == 12004 && memcmp(back, big, 12004) == 0;
        if (back) kfree(back);
    }

    /* Multi-cluster file shrunk in place: the tail chain must be freed and
     * the new length visible to a fresh read. */
    struct vfs_node *sh = vfs_create("/hd0/ZQSHRINK.TXT", VFS_FILE);
    ok = ok && sh && big && vfs_write(sh, big, 12004) == 12004;
    ok = ok && vfs_write(sh, "shrunk", 6) == 6 && sh->size == 6;
    uint8_t small[8];
    memset(small, 0, sizeof(small));
    ok = ok && vfs_read(sh, small, 6, 0) == 6 && memcmp(small, "shrunk", 6) == 0;

    if (big) kfree(big);

    struct vfs_node *t = vfs_create("/hd0/ZQDEL.TXT", VFS_FILE);
    ok = ok && t && vfs_write(t, "temporary", 9) == 9 && vfs_delete("/hd0/ZQDEL.TXT") == 0;

    struct vfs_node *old = vfs_resolve_path("/hd0/DISK_OK.TXT");
    ok = ok && old && vfs_write(old, "rewritten\n", 10) == 10;

    ok = ok && vfs_create("/hd0/not-8.3-name.text", VFS_FILE) == NULL;   /* rejected, not mangled */
    kprintf("[FAT] write selftest %s\n", ok ? "PASS" : "FAIL");
}
#endif
