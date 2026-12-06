#ifndef ZARQAA_SYSCALL_NUMBERS_H
#define ZARQAA_SYSCALL_NUMBERS_H

/*
 * Stable ZarqaaOS system-call ABI.
 * This header is shared by the kernel and user-space headers. Do not define
 * syscall numbers independently in either environment.
 */
#define ZR_SYS_EXIT       0
#define ZR_SYS_READ       1
#define ZR_SYS_WRITE      2
#define ZR_SYS_OPEN       3
#define ZR_SYS_CLOSE      4
#define ZR_SYS_SOCKET     5  /* Reserved until the socket syscall is implemented. */
#define ZR_SYS_CONNECT    6  /* Reserved until the socket syscall is implemented. */
#define ZR_SYS_SEND       7  /* Reserved until the socket syscall is implemented. */
#define ZR_SYS_RECV       8  /* Reserved until the socket syscall is implemented. */
#define ZR_SYS_EXEC       9
#define ZR_SYS_YIELD     10
#define ZR_SYS_MMAP      11
#define ZR_SYS_POLLKEY   12
#define ZR_SYS_SLEEP     13

#endif /* ZARQAA_SYSCALL_NUMBERS_H */
