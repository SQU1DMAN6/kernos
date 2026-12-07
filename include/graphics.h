#ifndef GRAPHICS_H
#define GRAPHICS_H

#include <stdint.h>

typedef struct
{
    void (*fill)(void *context, uint32_t colour);
    // Rows are byte-aligned, with the leftmost pixel in
    // bit 7.
    void (*blit_mono)(void *context,
                      uint32_t x,
                      uint32_t y,
                      const uint8_t *rows,
                      uint32_t width,
                      uint32_t height,
                      uint32_t foreground,
                      uint32_t background);
    void (*present)(void *context);
} graphics_driver_t;

void graphics_bind (const graphics_driver_t *driver,
                    void *context,
                    uint32_t width,
                    uint32_t height);
uint32_t graphics_width (void);
uint32_t graphics_height (void);
void graphics_fill (uint32_t colour);
void graphics_present (void);
void graphics_blit_mono (uint32_t x,
                         uint32_t y,
                         const uint8_t *rows,
                         uint32_t width,
                         uint32_t height,
                         uint32_t foreground,
                         uint32_t background);

#endif
