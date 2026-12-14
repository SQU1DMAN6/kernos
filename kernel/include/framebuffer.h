#ifndef FRAMEBUFFER_H
#define FRAMEBUFFER_H

#include <stdint.h>

typedef struct
{
    uint8_t position;
    uint8_t size;
} framebuffer_channel_t;

typedef struct
{
    uint64_t physical_address;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint8_t bpp;
    framebuffer_channel_t red;
    framebuffer_channel_t green;
    framebuffer_channel_t blue;
} framebuffer_mode_t;

uint64_t framebuffer_size (const framebuffer_mode_t *mode);
int framebuffer_init (const framebuffer_mode_t *mode);

#endif
