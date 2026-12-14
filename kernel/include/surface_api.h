#ifndef KERNOS_SURFACE_API_H
#define KERNOS_SURFACE_API_H

#include "graphics_api.h"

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

typedef gfx_display_t surface_display_t;
typedef gfx_rect_t surface_rect_t;

typedef struct
{
    uint32_t width, height, format, reserved;
} surface_create_t;

typedef struct
{
    uint64_t handle;
    surface_rect_t rect;
} surface_commit_t;

#endif
