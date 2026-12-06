#include "kernel/syscall.h"
#include "kernel/scheduler.h"
#include "kernel/vmm.h"
#include "zarqaa/types.h"
#include "zarqaa/string.h"
#include "drivers/usb/usb_hid.h"
#include "drivers/pit.h"
#include "filesystem/vfs.h"

#define SYSCALL_IO_CHUNK 256U
#define SYSCALL_MAX_TRANSFER (1024U * 1024U)

static uint64_t syscall_current_cr3(void) {
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    return cr3 & ~0xFFFULL;
}

static bool copy_from_user(void *dst, const void *src, size_t length) {
    if (length == 0) return true;
    if (!dst || !src || !vmm_user_range_valid(syscall_current_cr3(), src, length, false)) return false;
    memcpy(dst, src, length);
    return true;
}

static bool copy_to_user(void *dst, const void *src, size_t length) {
    if (length == 0) return true;
    if (!dst || !src || !vmm_user_range_valid(syscall_current_cr3(), dst, length, true)) return false;
    memcpy(dst, src, length);
    return true;
}

/* Copy a bounded NUL-terminated string without trusting the user address. */
static bool copy_user_string(char *dst, size_t dst_size, const char *src) {
    if (!dst || dst_size == 0 || !src) return false;
    uint64_t base = (uint64_t)src;
    for (size_t i = 0; i < dst_size; ++i) {
        if (base > UINT64_MAX - i) return false;
        const char *user_byte = (const char *)(base + i);
        if (!vmm_user_range_valid(syscall_current_cr3(), user_byte, 1, false)) return false;
        dst[i] = *user_byte;
        if (dst[i] == '\0') return true;
    }
    dst[dst_size - 1] = '\0';
    return false; /* No terminator within the permitted bound. */
}

typedef void (*stdout_hook_t)(const char *str, size_t len);
static stdout_hook_t g_stdout_hook = NULL;

void terminal_register_stdout_hook(stdout_hook_t hook) {
    g_stdout_hook = hook;
}

void syscall_dispatcher(struct interrupt_frame *frame) {
    if (!frame) return;

    uint64_t syscall_num = frame->rax;

    switch (syscall_num) {
        case SYS_EXIT:
            task_exit();
            frame->rax = 0;
            break;

        case SYS_OPEN: {
            char path[VFS_MAX_PATH];
            if (!copy_user_string(path, sizeof(path), (const char *)frame->rdi)) {
                frame->rax = (uint64_t)-1;
                break;
            }
            struct vfs_node *node = vfs_open(path);
            if (!node || node->type != VFS_FILE) {
                frame->rax = (uint64_t)-1;
                break;
            }
            int fd = scheduler_allocate_fd(node);
            if (fd >= 0) {
                struct file_descriptor *fdesc = scheduler_get_fd(fd);
                if (fdesc) fdesc->flags = (int)frame->rsi;
            }
            frame->rax = (uint64_t)(int64_t)fd;
            break;
        }

        case SYS_READ: {
            int fd = (int)frame->rdi;
            uint8_t *user_buf = (uint8_t *)frame->rsi;
            size_t length = (size_t)frame->rdx;
            if (length == 0) { frame->rax = 0; break; }
            if (!user_buf || length > SYSCALL_MAX_TRANSFER ||
                !vmm_user_range_valid(syscall_current_cr3(), user_buf, length, true)) {
                frame->rax = (uint64_t)-1;
                break;
            }

            uint8_t temp[SYSCALL_IO_CHUNK];
            size_t total = 0;

            if (fd == 0) {
                while (total < length) {
                    size_t chunk = 0;
                    while (chunk < sizeof(temp) && total + chunk < length) {
                        char c = keyboard_getchar();
                        temp[chunk++] = (uint8_t)c;
                        if (c == '\n') break;
                    }
                    if (!copy_to_user(user_buf + total, temp, chunk)) break;
                    total += chunk;
                    if (chunk > 0 && temp[chunk - 1] == '\n') break;
                }
                frame->rax = total ? total : (uint64_t)-1;
                break;
            }

            struct file_descriptor *fdesc = scheduler_get_fd(fd);
            if (!fdesc || !fdesc->node) {
                frame->rax = (uint64_t)-1;
                break;
            }

            while (total < length) {
                size_t chunk = length - total;
                if (chunk > sizeof(temp)) chunk = sizeof(temp);
                int got = vfs_read(fdesc->node, temp, chunk, fdesc->offset);
                if (got <= 0) break;
                if (!copy_to_user(user_buf + total, temp, (size_t)got)) break;
                fdesc->offset += (size_t)got;
                total += (size_t)got;
                if ((size_t)got < chunk) break;
            }
            frame->rax = total;
            break;
        }

        case SYS_WRITE: {
            int fd = (int)frame->rdi;
            const uint8_t *user_buf = (const uint8_t *)frame->rsi;
            size_t length = (size_t)frame->rdx;
            if (length == 0) { frame->rax = 0; break; }
            if (!user_buf || length > SYSCALL_MAX_TRANSFER ||
                !vmm_user_range_valid(syscall_current_cr3(), user_buf, length, false)) {
                frame->rax = (uint64_t)-1;
                break;
            }

            uint8_t temp[SYSCALL_IO_CHUNK + 1];
            size_t total = 0;
            struct file_descriptor *fdesc = NULL;
            if (fd != 1 && fd != 2) {
                fdesc = scheduler_get_fd(fd);
                if (!fdesc || !fdesc->node) {
                    frame->rax = (uint64_t)-1;
                    break;
                }
            }

            while (total < length) {
                size_t chunk = length - total;
                if (chunk > SYSCALL_IO_CHUNK) chunk = SYSCALL_IO_CHUNK;
                if (!copy_from_user(temp, user_buf + total, chunk)) break;

                if (fd == 1 || fd == 2) {
                    temp[chunk] = '\0';
                    kprintf("%s", (const char *)temp);
                    if (g_stdout_hook) g_stdout_hook((const char *)temp, chunk);
                } else {
                    int written = vfs_write_at(fdesc->node, temp, chunk, fdesc->offset);
                    if (written <= 0) break;
                    fdesc->offset += (size_t)written;
                    total += (size_t)written;
                    if ((size_t)written < chunk) break;
                    continue;
                }
                total += chunk;
            }
            frame->rax = total;
            break;
        }

        case SYS_CLOSE: {
            int fd = (int)frame->rdi;
            struct file_descriptor *fdesc = scheduler_get_fd(fd);
            if (fdesc) {
                scheduler_free_fd(fd);
                frame->rax = 0;
            } else {
                frame->rax = (uint64_t)-1;
            }
            break;
        }

        case SYS_YIELD:
            task_yield();
            frame->rax = 0;
            break;

        case SYS_MMAP: {
            uint64_t req_addr = frame->rdi;
            size_t length = (size_t)frame->rsi;
            int prot = (int)frame->rdx;
            if (length == 0 || (prot & ~0x7) != 0) {
                frame->rax = (uint64_t)-1;
                break;
            }
            extern uint64_t scheduler_mmap(uint64_t req_addr, size_t length, int prot);
            uint64_t mapped_addr = scheduler_mmap(req_addr, length, prot);
            frame->rax = mapped_addr ? mapped_addr : (uint64_t)-1;
            break;
        }

        case SYS_EXEC: {
            char path[VFS_MAX_PATH];
            char name[32] = "app";
            if (!copy_user_string(path, sizeof(path), (const char *)frame->rdi)) {
                frame->rax = (uint64_t)-1;
                break;
            }
            if (frame->rsi && !copy_user_string(name, sizeof(name), (const char *)frame->rsi)) {
                frame->rax = (uint64_t)-1;
                break;
            }
            frame->rax = (uint64_t)(int64_t)process_exec(path, name);
            break;
        }

        case SYS_POLLKEY: {
            char c = 0;
            frame->rax = keyboard_poll(&c) ? (uint8_t)c : 0;
            break;
        }

        case SYS_SLEEP: {
            uint64_t ms = frame->rdi;
            uint64_t frequency = pit_get_frequency();
            uint64_t start_ticks = pit_get_ticks();
            if (frequency == 0 || ms > (UINT64_MAX - 999) / frequency) {
                frame->rax = (uint64_t)-1;
                break;
            }
            uint64_t needed_ticks = (ms * frequency + 999) / 1000;
            while (pit_get_ticks() - start_ticks < needed_ticks) task_yield();
            frame->rax = 0;
            break;
        }

        /* Socket numbers are reserved in the ABI but not implemented yet. */
        default:
            kprintf("[SYSCALL] Unsupported syscall: %lu\n", (unsigned long)syscall_num);
            frame->rax = (uint64_t)-1;
            break;
    }
}
