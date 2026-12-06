#ifndef KERNEL_SYSCALL_H
#define KERNEL_SYSCALL_H

#include "kernel/idt.h"
#include "zarqaa/syscall_numbers.h"

#define SYS_EXIT     ZR_SYS_EXIT
#define SYS_READ     ZR_SYS_READ
#define SYS_WRITE    ZR_SYS_WRITE
#define SYS_OPEN     ZR_SYS_OPEN
#define SYS_CLOSE    ZR_SYS_CLOSE
#define SYS_SOCKET   ZR_SYS_SOCKET
#define SYS_CONNECT  ZR_SYS_CONNECT
#define SYS_SEND     ZR_SYS_SEND
#define SYS_RECV     ZR_SYS_RECV
#define SYS_EXEC     ZR_SYS_EXEC
#define SYS_YIELD    ZR_SYS_YIELD
#define SYS_MMAP     ZR_SYS_MMAP
#define SYS_POLLKEY  ZR_SYS_POLLKEY
#define SYS_SLEEP    ZR_SYS_SLEEP

void syscall_dispatcher(struct interrupt_frame *frame);

#endif
