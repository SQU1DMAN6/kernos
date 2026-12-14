#ifndef IO_H
#define IO_H

#include <stdint.h>

static inline uint8_t read_port (
    uint16_t port
)
{
    uint8_t value;
    __asm__ volatile("inb %1, %0"
                     : "=a"(value)
                     : "Nd"(port));
    return value;
}

static inline void write_port (
    uint16_t port, uint8_t value
)
{
    __asm__ volatile("outb %0, %1" ::"a"(value),
                     "Nd"(port));
}

static inline uint16_t read_port16 (
    uint16_t port
)
{
    uint16_t value;
    __asm__ volatile("inw %1, %0"
                     : "=a"(value)
                     : "Nd"(port));
    return value;
}

static inline void write_port16 (
    uint16_t port, uint16_t value
)
{
    __asm__ volatile("outw %0, %1" ::"a"(value),
                     "Nd"(port));
}

static inline uint32_t read_port32 (
    uint16_t port
)
{
    uint32_t value;
    __asm__ volatile("inl %1, %0"
                     : "=a"(value)
                     : "Nd"(port));
    return value;
}

static inline void write_port32 (
    uint16_t port, uint32_t value
)
{
    __asm__ volatile("outl %0, %1" ::"a"(value),
                     "Nd"(port));
}

static inline uint64_t interrupts_save (
    void
)
{
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0; cli"
                     : "=r"(flags)::"memory");
    return flags;
}

static inline void interrupts_restore (
    uint64_t flags
)
{
    __asm__ volatile("pushq %0; popfq" ::"r"(flags)
                     : "cc", "memory");
}

#endif
