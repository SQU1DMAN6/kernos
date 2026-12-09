#ifndef KERNOS_USER_H
#define KERNOS_USER_H

#include <stddef.h>
#include <stdint.h>

#define KERNOS_ABI_VERSION 1
#define KERNOS_AGAIN (-18)

enum
{
    KERNOS_WRITE = 1,
    KERNOS_READ,
    KERNOS_EXIT,
    KERNOS_GETPID
};

static inline int64_t kernos_call (
    uint64_t call,
    uint64_t fd,
    const void *buffer,
    size_t size
)
{
    __asm__ volatile("int $0x80"
                     : "+a"(call)
                     : "D"(fd), "S"(buffer), "d"(size)
                     : "memory", "cc");
    return call;
}

#endif
