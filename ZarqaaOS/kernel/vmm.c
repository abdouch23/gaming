/*
 * Zarqaa OS 0.1 - Virtual Memory Manager
 * Creator: Abdelhak Chabbi
 */

#include "kernel/vmm.h"
#include "kernel/pmm.h"
#include "kernel/spinlock.h"
#include "zarqaa/string.h"

extern uint64_t hhdm_offset;
uint64_t *kernel_pml4 = NULL;
static spinlock_t vmm_lock = SPINLOCK_INIT;
volatile uint32_t g_tlb_ack = 0;
extern int get_cpu_count(void);
extern void apic_broadcast_ipi(uint8_t vector, _Bool exclude_self);

void vmm_init(void) {
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    kernel_pml4 = (uint64_t *)((cr3 & ~0xFFF) + hhdm_offset);

    /* Pre-create every upper-half PML4 slot so page tables allocated later for
     * kernel/MMIO mappings are shared by every address space. Copying PML4
     * entries by value into a new PML4 would miss those later allocations. */
    for (int i = 256; i < 512; i++) {
        if (kernel_pml4[i] & PTE_PRESENT) continue;
        uint64_t p = pmm_alloc();
        if (!p) panic("vmm_init: out of memory");
        memset((void *)(p + hhdm_offset), 0, PAGE_SIZE);
        kernel_pml4[i] = p | PTE_PRESENT | PTE_WRITABLE;
    }
}

static uint64_t *get_next_level(uint64_t *table, uint64_t index, uint64_t leaf_flags) {
    if ((table[index] & PTE_PRESENT) != 0) {
        if ((table[index] & PTE_HUGE) != 0) {
            /* A huge mapping cannot be descended into as a page table. */
            return NULL;
        }
        /* Upper-level permissions participate in the effective page rights. */
        table[index] |= PTE_WRITABLE;
        if (leaf_flags & PTE_USER) table[index] |= PTE_USER;
        return (uint64_t *)((table[index] & 0x000FFFFFFFFFF000ULL) + hhdm_offset);
    }

    uint64_t phys = pmm_alloc();
    if (phys == 0) return NULL;

    uint64_t *next = (uint64_t *)(phys + hhdm_offset);
    memset(next, 0, PAGE_SIZE);

    table[index] = phys | PTE_PRESENT | PTE_WRITABLE;
    if (leaf_flags & PTE_USER) table[index] |= PTE_USER;
    return next;
}

bool vmm_map_page(uint64_t *pml4, uint64_t virt, uint64_t phys, uint64_t flags) {
    if (!pml4 || (virt & (PAGE_SIZE - 1)) || (phys & (PAGE_SIZE - 1))) return false;

    uint64_t pml4_idx = PML4_INDEX(virt);
    uint64_t pdpt_idx = PDPT_INDEX(virt);
    uint64_t pd_idx   = PD_INDEX(virt);
    uint64_t pt_idx   = PT_INDEX(virt);

    spin_lock(&vmm_lock);

    uint64_t *pdpt = get_next_level(pml4, pml4_idx, flags);
    if (!pdpt) { spin_unlock(&vmm_lock); return false; }

    uint64_t *pd = get_next_level(pdpt, pdpt_idx, flags);
    if (!pd) { spin_unlock(&vmm_lock); return false; }

    uint64_t *pt = get_next_level(pd, pd_idx, flags);
    if (!pt) { spin_unlock(&vmm_lock); return false; }

    /* Never silently replace a mapping: callers must explicitly unmap first. */
    if (pt[pt_idx] & PTE_PRESENT) {
        spin_unlock(&vmm_lock);
        return false;
    }

    pt[pt_idx] = (phys & 0x000FFFFFFFFFF000ULL) | flags | PTE_PRESENT;
    __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
    spin_unlock(&vmm_lock);
    return true;
}

/* Split a 1-GiB mapping into a page directory containing 512 2-MiB leaves. */
static uint64_t *split_1g_mapping(uint64_t *pdpt, uint64_t index) {
    uint64_t old = pdpt[index];
    if (!(old & PTE_PRESENT) || !(old & PTE_HUGE)) return NULL;

    uint64_t phys = pmm_alloc();
    if (!phys) return NULL;
    uint64_t *pd = (uint64_t *)(phys + hhdm_offset);
    memset(pd, 0, PAGE_SIZE);

    const uint64_t base = old & 0x000FFFFFC0000000ULL;
    /* Preserve permissions/cache/access state. Bit 12 remains large-page PAT. */
    const uint64_t leaf_flags = old & 0x8000000000001FFFULL;
    for (uint64_t i = 0; i < 512; ++i) {
        pd[i] = (base + (i << 21)) | leaf_flags | PTE_HUGE;
    }

    /* The former huge-page PAT/PS bits do not belong in a table pointer. */
    uint64_t parent_flags = old & 0x8000000000000FFFULL;
    parent_flags &= ~(PTE_HUGE | (1ULL << 12));
    pdpt[index] = phys | parent_flags | PTE_PRESENT | PTE_WRITABLE;
    return pd;
}

/* Split a 2-MiB mapping into 512 ordinary 4-KiB leaves. */
static uint64_t *split_2m_mapping(uint64_t *pd, uint64_t index) {
    uint64_t old = pd[index];
    if (!(old & PTE_PRESENT) || !(old & PTE_HUGE)) return NULL;

    uint64_t phys = pmm_alloc();
    if (!phys) return NULL;
    uint64_t *pt = (uint64_t *)(phys + hhdm_offset);
    memset(pt, 0, PAGE_SIZE);

    const uint64_t base = old & 0x000FFFFFFFE00000ULL;
    uint64_t leaf_flags = old & 0x8000000000001FFFULL;
    bool large_pat = (leaf_flags & (1ULL << 12)) != 0;
    leaf_flags &= ~(PTE_HUGE | (1ULL << 12));
    if (large_pat) leaf_flags |= (1ULL << 7); /* PAT moves from bit 12 to bit 7. */

    for (uint64_t i = 0; i < 512; ++i) {
        pt[i] = (base + (i << 12)) | leaf_flags | PTE_PRESENT;
    }

    uint64_t parent_flags = old & 0x8000000000000FFFULL;
    parent_flags &= ~(PTE_HUGE | (1ULL << 12));
    pd[index] = phys | parent_flags | PTE_PRESENT | PTE_WRITABLE;
    return pt;
}

void vmm_map_mmio(uint64_t *pml4, uint64_t virt, uint64_t phys, uint64_t flags) {
    if (!pml4 || (virt & (PAGE_SIZE - 1)) || (phys & (PAGE_SIZE - 1))) return;

    uint64_t pml4_idx = PML4_INDEX(virt);
    uint64_t pdpt_idx = PDPT_INDEX(virt);
    uint64_t pd_idx = PD_INDEX(virt);
    uint64_t pt_idx = PT_INDEX(virt);

    spin_lock(&vmm_lock);

    uint64_t *pdpt = get_next_level(pml4, pml4_idx, flags);
    if (!pdpt) { spin_unlock(&vmm_lock); return; }

    if ((pdpt[pdpt_idx] & PTE_PRESENT) && (pdpt[pdpt_idx] & PTE_HUGE)) {
        pdpt = split_1g_mapping(pdpt, pdpt_idx);
        if (!pdpt) { spin_unlock(&vmm_lock); return; }
    }
    uint64_t *pd = get_next_level(pdpt, pdpt_idx, flags);
    if (!pd) { spin_unlock(&vmm_lock); return; }

    if ((pd[pd_idx] & PTE_PRESENT) && (pd[pd_idx] & PTE_HUGE)) {
        pd = split_2m_mapping(pd, pd_idx);
        if (!pd) { spin_unlock(&vmm_lock); return; }
    }
    uint64_t *pt = get_next_level(pd, pd_idx, flags);
    if (!pt) { spin_unlock(&vmm_lock); return; }

    /* MMIO deliberately replaces the existing HHDM leaf to set cache policy. */
    pt[pt_idx] = (phys & 0x000FFFFFFFFFF000ULL) | flags | PTE_PRESENT;
    __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
    spin_unlock(&vmm_lock);
}

/* User-facing mapping: never the kernel half, never unaligned. */
int vmm_map_user_page(uint64_t *pml4, uint64_t virt, uint64_t phys, uint64_t flags) {
    if (!pml4 || virt >= USER_TOP || (virt & 0xFFF) || (phys & 0xFFF)) return -1;
    return vmm_map_page(pml4, virt, phys, flags | PTE_PRESENT | PTE_USER) ? 0 : -1;
}

/* Validate a user range against a specific PML4 (the syscall path uses the
 * current CR3 variant below it). Huge pages are accepted if user-accessible. */
bool vmm_check_user(uint64_t *pml4, uint64_t addr, size_t len, bool write) {
    if (!pml4 || len == 0) return len == 0;
    if (addr >= USER_TOP || addr + len < addr || addr + len > USER_TOP) return false;

    uint64_t end = addr + len;
    uint64_t page = addr & ~(PAGE_SIZE - 1ULL);
    bool valid = true;

    spin_lock(&vmm_lock);
    while (page < end) {
        uint64_t e1 = pml4[PML4_INDEX(page)];
        if (!(e1 & PTE_PRESENT) || !(e1 & PTE_USER) || (write && !(e1 & PTE_WRITABLE))) {
            valid = false; break;
        }
        uint64_t *pdpt = (uint64_t *)((e1 & 0x000FFFFFFFFFF000ULL) + hhdm_offset);
        uint64_t e2 = pdpt[PDPT_INDEX(page)];
        if (!(e2 & PTE_PRESENT) || !(e2 & PTE_USER) || (write && !(e2 & PTE_WRITABLE))) {
            valid = false; break;
        }
        if (!(e2 & PTE_HUGE)) {
            uint64_t *pd = (uint64_t *)((e2 & 0x000FFFFFFFFFF000ULL) + hhdm_offset);
            uint64_t e3 = pd[PD_INDEX(page)];
            if (!(e3 & PTE_PRESENT) || !(e3 & PTE_USER) || (write && !(e3 & PTE_WRITABLE))) {
                valid = false; break;
            }
            if (!(e3 & PTE_HUGE)) {
                uint64_t *pt = (uint64_t *)((e3 & 0x000FFFFFFFFFF000ULL) + hhdm_offset);
                uint64_t e4 = pt[PT_INDEX(page)];
                if (!(e4 & PTE_PRESENT) || !(e4 & PTE_USER) || (write && !(e4 & PTE_WRITABLE))) {
                    valid = false; break;
                }
            }
        }
        if (page > UINT64_MAX - PAGE_SIZE) { valid = false; break; }
        page += PAGE_SIZE;
    }
    spin_unlock(&vmm_lock);
    return valid;
}

void vmm_unmap_page(uint64_t *pml4, uint64_t virt) {
    uint64_t pml4_idx = PML4_INDEX(virt);
    uint64_t pdpt_idx = PDPT_INDEX(virt);
    uint64_t pd_idx   = PD_INDEX(virt);
    uint64_t pt_idx   = PT_INDEX(virt);

    uint64_t f = spin_lock_irqsave(&vmm_lock);

    uint64_t old = 0;
    bool found = false;
    if (pml4[pml4_idx] & PTE_PRESENT) {
        uint64_t *pdpt = (uint64_t *)((pml4[pml4_idx] & ~0xFFF & ~PTE_NX) + hhdm_offset);
        if (pdpt[pdpt_idx] & PTE_PRESENT) {
            uint64_t *pd = (uint64_t *)((pdpt[pdpt_idx] & ~0xFFF & ~PTE_NX) + hhdm_offset);
            if (pd[pd_idx] & PTE_PRESENT) {
                uint64_t *pt = (uint64_t *)((pd[pd_idx] & ~0xFFF & ~PTE_NX) + hhdm_offset);
                if (pt[pt_idx] & PTE_PRESENT) {
                    old = pt[pt_idx];
                    pt[pt_idx] = 0;
                    __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
                    found = true;
                }
            }
        }
    }

    spin_unlock_irqrestore(&vmm_lock, f);
    if (!found) return;

    /* Wait for the other CPUs to flush, then free only frames we own. A page
     * mapped by firmware/MMIO (no PTE_OWNED) is never returned to the pool. */
    int others = get_cpu_count() - 1;
    if (others > 0) {
        g_tlb_ack = 0;
        apic_broadcast_ipi(253, 1);
        for (volatile uint32_t spins = 0;
             spins < 500000 && g_tlb_ack < (uint32_t)others; spins++)
            __asm__ volatile("pause");
    }

    if (old & PTE_OWNED) pmm_free(old & 0x000FFFFFFFFFF000ULL);
}

bool vmm_is_mapped(uint64_t *pml4, uint64_t virt) {
    uint64_t pml4_idx = PML4_INDEX(virt);
    uint64_t pdpt_idx = PDPT_INDEX(virt);
    uint64_t pd_idx   = PD_INDEX(virt);
    uint64_t pt_idx   = PT_INDEX(virt);

    if (!(pml4[pml4_idx] & PTE_PRESENT)) return false;
    uint64_t *pdpt = (uint64_t *)((pml4[pml4_idx] & ~0xFFF & ~PTE_NX) + hhdm_offset);

    if (!(pdpt[pdpt_idx] & PTE_PRESENT)) return false;
    if (pdpt[pdpt_idx] & PTE_HUGE) return true; // 1GB page
    uint64_t *pd = (uint64_t *)((pdpt[pdpt_idx] & ~0xFFF & ~PTE_NX) + hhdm_offset);

    if (!(pd[pd_idx] & PTE_PRESENT)) return false;
    if (pd[pd_idx] & PTE_HUGE) return true; // 2MB page
    uint64_t *pt = (uint64_t *)((pd[pd_idx] & ~0xFFF & ~PTE_NX) + hhdm_offset);

    return (pt[pt_idx] & PTE_PRESENT) != 0;
}

uint64_t vmm_get_phys(uint64_t *pml4, uint64_t virt) {
    if (!pml4) return 0;

    uint64_t e1 = pml4[PML4_INDEX(virt)];
    if (!(e1 & PTE_PRESENT)) return 0;
    uint64_t *pdpt = (uint64_t *)((e1 & 0x000FFFFFFFFFF000ULL) + hhdm_offset);

    uint64_t e2 = pdpt[PDPT_INDEX(virt)];
    if (!(e2 & PTE_PRESENT)) return 0;
    if (e2 & PTE_HUGE) return (e2 & 0x000FFFFFC0000000ULL) | (virt & 0x3FFFFFFFULL);
    uint64_t *pd = (uint64_t *)((e2 & 0x000FFFFFFFFFF000ULL) + hhdm_offset);

    uint64_t e3 = pd[PD_INDEX(virt)];
    if (!(e3 & PTE_PRESENT)) return 0;
    if (e3 & PTE_HUGE) return (e3 & 0x000FFFFFFFE00000ULL) | (virt & 0x1FFFFFULL);
    uint64_t *pt = (uint64_t *)((e3 & 0x000FFFFFFFFFF000ULL) + hhdm_offset);

    uint64_t e4 = pt[PT_INDEX(virt)];
    if (!(e4 & PTE_PRESENT)) return 0;
    return (e4 & 0x000FFFFFFFFFF000ULL) | (virt & (PAGE_SIZE - 1));
}

bool vmm_user_range_valid(uint64_t cr3, const void *ptr, size_t length, bool write_access) {
    const uint64_t user_limit = 0x0000800000000000ULL;
    uint64_t start = (uint64_t)ptr;
    if (length == 0) return true;
    if (!cr3 || !ptr || start >= user_limit || length > user_limit - start) return false;

    uint64_t end = start + (uint64_t)length;
    uint64_t page = start & ~(PAGE_SIZE - 1ULL);
    uint64_t *pml4 = (uint64_t *)((cr3 & ~0xFFFULL) + hhdm_offset);
    bool valid = true;

    spin_lock(&vmm_lock);
    while (page < end) {
        uint64_t e1 = pml4[PML4_INDEX(page)];
        if (!(e1 & PTE_PRESENT) || !(e1 & PTE_USER) || (write_access && !(e1 & PTE_WRITABLE))) {
            valid = false;
            break;
        }

        uint64_t *pdpt = (uint64_t *)((e1 & 0x000FFFFFFFFFF000ULL) + hhdm_offset);
        uint64_t e2 = pdpt[PDPT_INDEX(page)];
        if (!(e2 & PTE_PRESENT) || !(e2 & PTE_USER) || (write_access && !(e2 & PTE_WRITABLE))) {
            valid = false;
            break;
        }
        if (!(e2 & PTE_HUGE)) {
            uint64_t *pd = (uint64_t *)((e2 & 0x000FFFFFFFFFF000ULL) + hhdm_offset);
            uint64_t e3 = pd[PD_INDEX(page)];
            if (!(e3 & PTE_PRESENT) || !(e3 & PTE_USER) || (write_access && !(e3 & PTE_WRITABLE))) {
                valid = false;
                break;
            }
            if (!(e3 & PTE_HUGE)) {
                uint64_t *pt = (uint64_t *)((e3 & 0x000FFFFFFFFFF000ULL) + hhdm_offset);
                uint64_t e4 = pt[PT_INDEX(page)];
                if (!(e4 & PTE_PRESENT) || !(e4 & PTE_USER) || (write_access && !(e4 & PTE_WRITABLE))) {
                    valid = false;
                    break;
                }
            }
        }

        if (page > UINT64_MAX - PAGE_SIZE) { valid = false; break; }
        page += PAGE_SIZE;
    }
    spin_unlock(&vmm_lock);
    return valid;
}

uint64_t vmm_create_pml4(void) {
    uint64_t phys = pmm_alloc();
    if (!phys) return 0;
    
    uint64_t *pml4 = (uint64_t *)(phys + hhdm_offset);
    memset(pml4, 0, PAGE_SIZE);
    
    // Copy kernel mappings (upper half: indices 256 to 511)
    for (int i = 256; i < 512; i++) {
        pml4[i] = kernel_pml4[i];
    }
    
    return phys;
}

void vmm_destroy_pml4(uint64_t cr3) {
    if (!cr3) return;

    uint64_t *pml4 = (uint64_t *)(cr3 + hhdm_offset);

    /* Only the lower half belongs to the address space. Free a leaf frame only
     * when it was allocated by us (PTE_OWNED); huge mappings are skipped, not
     * treated as table pointers. */
    for (int i = 0; i < 256; i++) {
        uint64_t e4 = pml4[i];
        if (!(e4 & PTE_PRESENT)) continue;
        uint64_t *pdpt = (uint64_t *)((e4 & ~0xFFF & ~PTE_NX) + hhdm_offset);

        for (int j = 0; j < 512; j++) {
            uint64_t e3 = pdpt[j];
            if (!(e3 & PTE_PRESENT)) continue;
            if (e3 & PTE_HUGE) continue;
            uint64_t *pd = (uint64_t *)((e3 & ~0xFFF & ~PTE_NX) + hhdm_offset);

            for (int k = 0; k < 512; k++) {
                uint64_t e2 = pd[k];
                if (!(e2 & PTE_PRESENT)) continue;
                if (e2 & PTE_HUGE) continue;
                uint64_t *pt = (uint64_t *)((e2 & ~0xFFF & ~PTE_NX) + hhdm_offset);

                for (int l = 0; l < 512; l++) {
                    uint64_t e1 = pt[l];
                    if ((e1 & PTE_PRESENT) && (e1 & PTE_OWNED))
                        pmm_free(e1 & 0x000FFFFFFFFFF000ULL);
                }
                pmm_free(e2 & ~0xFFF & ~PTE_NX);
            }
            pmm_free(e3 & ~0xFFF & ~PTE_NX);
        }
        pmm_free(e4 & ~0xFFF & ~PTE_NX);
    }

    pmm_free(cr3);
}
