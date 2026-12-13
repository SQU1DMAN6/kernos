#ifndef KERNOS_SURFACE_API_H
#define KERNOS_SURFACE_API_H

#include <stdint.h>

// Provisional 0.9.2 request layouts used by USER_SURFACE.
enum
{
    SURFACE_DISPLAY = 1,
    SURFACE_CREATE,
    SURFACE_MAP,
    SURFACE_DESTROY,
    SURFACE_COMMIT,
    SURFACE_ACQUIRE,
    SURFACE_RELEASE
};

#define SURFACE_BGRA8888 1

typedef struct
{
    uint32_t width, height, pitch;
    uint8_t bits_per_pixel;
    uint8_t red_position, red_size;
    uint8_t green_position, green_size;
    uint8_t blue_position, blue_size;
    uint8_t reserved;
} surface_display_t;

typedef struct
{
    uint32_t width, height, format, reserved;
} surface_create_t;

typedef struct
{
    int32_t x, y;
    uint32_t width, height;
} surface_rect_t;

typedef struct
{
    uint64_t handle;
    surface_rect_t rect;
} surface_commit_t;

#endif
