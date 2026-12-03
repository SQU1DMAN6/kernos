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

extern framebuffer_mode_t framebuffer;

int framebuffer_init (const framebuffer_mode_t *mode);
void framebuffer_fill (uint32_t colour);
void put_pixel (uint32_t x, uint32_t y, uint32_t colour);

#endif
