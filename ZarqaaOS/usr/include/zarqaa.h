#ifndef ZARQAA_USR_H
#define ZARQAA_USR_H

#include <stddef.h>
#include <stdint.h>

#include <zarqaa/syscall_numbers.h>

#define SYS_EXIT     ZR_SYS_EXIT
#define SYS_OPEN     ZR_SYS_OPEN
#define SYS_READ     ZR_SYS_READ
#define SYS_WRITE    ZR_SYS_WRITE
#define SYS_CLOSE    ZR_SYS_CLOSE
#define SYS_EXEC     ZR_SYS_EXEC
#define SYS_YIELD    ZR_SYS_YIELD
#define SYS_MMAP     ZR_SYS_MMAP
#define SYS_POLLKEY  ZR_SYS_POLLKEY
#define SYS_SLEEP    ZR_SYS_SLEEP

static inline uint64_t syscall0(uint64_t num) {
    uint64_t ret;
    __asm__ volatile("int $128" : "=a"(ret) : "a"(num) : "rcx", "r11", "memory");
    return ret;
}

static inline uint64_t syscall1(uint64_t num, uint64_t arg1) {
    uint64_t ret;
    __asm__ volatile("int $128" : "=a"(ret) : "a"(num), "D"(arg1) : "rcx", "r11", "memory");
    return ret;
}

static inline uint64_t syscall2(uint64_t num, uint64_t arg1, uint64_t arg2) {
    uint64_t ret;
    __asm__ volatile("int $128" : "=a"(ret) : "a"(num), "D"(arg1), "S"(arg2) : "rcx", "r11", "memory");
    return ret;
}

static inline uint64_t syscall3(uint64_t num, uint64_t arg1, uint64_t arg2, uint64_t arg3) {
    uint64_t ret;
    __asm__ volatile("int $128" : "=a"(ret) : "a"(num), "D"(arg1), "S"(arg2), "d"(arg3) : "rcx", "r11", "memory");
    return ret;
}

static inline void exit(void) {
    syscall0(SYS_EXIT);
    while (1);
}

static inline int open(const char *path, int flags) {
    return (int)syscall2(SYS_OPEN, (uint64_t)path, (uint64_t)flags);
}

static inline int close(int fd) {
    return (int)syscall1(SYS_CLOSE, (uint64_t)fd);
}

static inline int write(int fd, const void *buf, size_t count) {
    return (int)syscall3(SYS_WRITE, (uint64_t)fd, (uint64_t)buf, (uint64_t)count);
}

static inline int read(int fd, void *buf, size_t count) {
    return (int)syscall3(SYS_READ, (uint64_t)fd, (uint64_t)buf, (uint64_t)count);
}

static inline int pollkey(void) {
    return (int)syscall0(SYS_POLLKEY);
}

static inline void sleep_ms(uint64_t ms) {
    syscall1(SYS_SLEEP, ms);
}

static inline void yield(void) {
    syscall0(SYS_YIELD);
}

#endif
