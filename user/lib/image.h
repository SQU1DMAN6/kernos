#ifndef KERNOS_IMAGE_H
#define KERNOS_IMAGE_H

#include <stdint.h>

typedef struct
{
    uint32_t *pixels;
    unsigned width, height;
} image_t;

// Positive dimensions and tightly packed straight-alpha
// BGRA8888.
int image_load (const char *path, image_t *image);
void image_release (image_t *image);

#endif
