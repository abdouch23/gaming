#include "kernel/elf.h"
#include "filesystem/vfs.h"
#include "kernel/vmm.h"
#include "kernel/pmm.h"
#include "kernel/cpu_local.h"
#include "zarqaa/string.h"

extern uint64_t hhdm_offset;
extern void kprintf(const char *fmt, ...);

#define ELFCLASS64 2
#define ELFDATA2LSB 1
#define EV_CURRENT 1
#define ET_EXEC 2
#define EM_X86_64 0x3E
#define PT_LOAD 1
#define PF_X 1
#define PF_W 2
#define USER_ADDRESS_LIMIT 0x0000800000000000ULL
#define ELF_MAX_PHDRS 128

static bool elf_add_overflow_u64(uint64_t a, uint64_t b, uint64_t *out) {
    if (a > UINT64_MAX - b) return true;
    *out = a + b;
    return false;
}

static bool elf_read_exact(struct vfs_node *node, void *dst, size_t length, uint64_t offset) {
    if (!node || !dst || offset > node->size || length > node->size - offset) return false;
    return vfs_read(node, dst, length, (size_t)offset) == (int)length;
}

int elf_load(const char *path, uint64_t *out_entry_point, uint64_t cr3) {
    if (!path || !cr3 || (cr3 & 0xFFFULL)) return -1;

    struct vfs_node *node = vfs_open(path);
    if (!node || node->type != VFS_FILE || node->size < sizeof(Elf64_Ehdr)) {
        kprintf("ELF: Not a readable file: %s\n", path);
        return -1;
    }

    Elf64_Ehdr ehdr;
    if (!elf_read_exact(node, &ehdr, sizeof(ehdr), 0)) {
        kprintf("ELF: Failed to read header\n");
        return -1;
    }

    if (ehdr.e_ident[0] != 0x7F || ehdr.e_ident[1] != 'E' ||
        ehdr.e_ident[2] != 'L' || ehdr.e_ident[3] != 'F' ||
        ehdr.e_ident[4] != ELFCLASS64 || ehdr.e_ident[5] != ELFDATA2LSB ||
        ehdr.e_ident[6] != EV_CURRENT || ehdr.e_type != ET_EXEC ||
        ehdr.e_machine != EM_X86_64 || ehdr.e_version != EV_CURRENT ||
        ehdr.e_ehsize != sizeof(Elf64_Ehdr) ||
        ehdr.e_phentsize != sizeof(Elf64_Phdr) ||
        ehdr.e_phnum == 0 || ehdr.e_phnum > ELF_MAX_PHDRS) {
        kprintf("ELF: Unsupported or malformed ELF64 executable\n");
        return -1;
    }

    uint64_t phdr_bytes = (uint64_t)ehdr.e_phnum * sizeof(Elf64_Phdr);
    if (ehdr.e_phoff > node->size || phdr_bytes > node->size - ehdr.e_phoff) {
        kprintf("ELF: Program header table exceeds file bounds\n");
        return -1;
    }
    if (ehdr.e_entry < 0x1000ULL || ehdr.e_entry >= USER_ADDRESS_LIMIT) {
        kprintf("ELF: Entry point is outside user address space\n");
        return -1;
    }

    uint64_t *pml4 = (uint64_t *)((cr3 & ~0xFFFULL) + hhdm_offset);
    bool entry_is_executable = false;

    for (uint16_t i = 0; i < ehdr.e_phnum; ++i) {
        Elf64_Phdr phdr;
        uint64_t phdr_offset = ehdr.e_phoff + (uint64_t)i * sizeof(Elf64_Phdr);
        if (!elf_read_exact(node, &phdr, sizeof(phdr), phdr_offset)) {
            kprintf("ELF: Failed to read program header %u\n", (unsigned)i);
            return -1;
        }
        if (phdr.p_type != PT_LOAD) continue;
        if (phdr.p_memsz == 0) {
            if (phdr.p_filesz != 0) {
                kprintf("ELF: PT_LOAD has file bytes but zero memory size\n");
                return -1;
            }
            continue;
        }

        uint64_t segment_end;
        if (phdr.p_filesz > phdr.p_memsz ||
            phdr.p_offset > node->size || phdr.p_filesz > node->size - phdr.p_offset ||
            elf_add_overflow_u64(phdr.p_vaddr, phdr.p_memsz, &segment_end) ||
            phdr.p_vaddr < 0x1000ULL || segment_end > USER_ADDRESS_LIMIT ||
            (phdr.p_align > 1 && ((phdr.p_align & (phdr.p_align - 1)) != 0)) ||
            (phdr.p_align > 1 && ((phdr.p_vaddr - phdr.p_offset) & (phdr.p_align - 1)) != 0)) {
            kprintf("ELF: Invalid PT_LOAD segment %u\n", (unsigned)i);
            return -1;
        }

        if ((phdr.p_flags & PF_X) && ehdr.e_entry >= phdr.p_vaddr && ehdr.e_entry < segment_end) {
            entry_is_executable = true;
        }

        uint64_t page_start = phdr.p_vaddr & ~(PAGE_SIZE - 1ULL);
        uint64_t rounded_end;
        if (elf_add_overflow_u64(segment_end, PAGE_SIZE - 1ULL, &rounded_end)) return -1;
        uint64_t page_end = rounded_end & ~(PAGE_SIZE - 1ULL);

        uint64_t page_flags = PTE_PRESENT | PTE_USER | PTE_OWNED;
        if (phdr.p_flags & PF_W) page_flags |= PTE_WRITABLE;
        if (!(phdr.p_flags & PF_X) && cpu_nx_enabled()) page_flags |= PTE_NX;

        for (uint64_t virt = page_start; virt < page_end; virt += PAGE_SIZE) {
            uint64_t phys_with_offset = vmm_get_phys(pml4, virt);
            if (phys_with_offset == 0) {
                uint64_t phys = pmm_alloc();
                if (!phys) {
                    kprintf("ELF: Out of physical memory\n");
                    return -1;
                }
                if (!vmm_map_page(pml4, virt, phys, page_flags)) {
                    pmm_free(phys);
                    kprintf("ELF: Could not map segment page at %p\n", (void *)virt);
                    return -1;
                }
                memset((void *)(phys + hhdm_offset), 0, PAGE_SIZE);
            }

            /* Copy only the file-backed bytes belonging to this segment/page. */
            uint64_t page_end_addr = virt + PAGE_SIZE;
            uint64_t file_end;
            if (elf_add_overflow_u64(phdr.p_vaddr, phdr.p_filesz, &file_end)) return -1;
            uint64_t copy_start = virt > phdr.p_vaddr ? virt : phdr.p_vaddr;
            uint64_t copy_end = page_end_addr < file_end ? page_end_addr : file_end;
            if (copy_end > copy_start) {
                uint64_t copy_len = copy_end - copy_start;
                uint64_t dst_off = copy_start - virt;
                uint64_t src_off = phdr.p_offset + (copy_start - phdr.p_vaddr);
                uint64_t phys_addr = vmm_get_phys(pml4, virt);
                if (!phys_addr || copy_len > 0x7FFFFFFFULL ||
                    !elf_read_exact(node, (void *)(phys_addr + hhdm_offset + dst_off),
                                    (size_t)copy_len, src_off)) {
                    kprintf("ELF: Failed to copy segment data\n");
                    return -1;
                }
            }
        }

        /* Explicitly zero the BSS tail, including when it shares a mapped page. */
        if (phdr.p_memsz > phdr.p_filesz) {
            uint64_t bss_start = phdr.p_vaddr + phdr.p_filesz;
            uint64_t bss_end = segment_end;
            while (bss_start < bss_end) {
                uint64_t phys_addr = vmm_get_phys(pml4, bss_start);
                if (!phys_addr) return -1;
                size_t chunk = (size_t)(PAGE_SIZE - (bss_start & (PAGE_SIZE - 1ULL)));
                if ((uint64_t)chunk > bss_end - bss_start) chunk = (size_t)(bss_end - bss_start);
                memset((void *)(phys_addr + hhdm_offset), 0, chunk);
                bss_start += chunk;
            }
        }
    }

    if (!entry_is_executable) {
        kprintf("ELF: Entry point is not inside an executable segment\n");
        return -1;
    }

    if (out_entry_point) *out_entry_point = ehdr.e_entry;
    return 0;
}
