#ifndef KERNOS_GRAPHICS_API_H
#define KERNOS_GRAPHICS_API_H

#include "user_abi.h"

#define GFX_API_VERSION 1U
#define GFX_REQUEST(type) {GFX_API_VERSION, sizeof(type), 0}

enum
{
    GFX_DISPLAY_INFO = 1,
    GFX_SURFACE_CREATE = 2,
    GFX_SURFACE_INFO = 3,
    GFX_SURFACE_MAP = 4,
    GFX_SURFACE_COMMIT = 5,
    GFX_SURFACE_DESTROY = 6,
    GFX_DISPLAY_ACQUIRE = 7,
    GFX_DISPLAY_RELEASE = 8,
    GFX_SESSION_BEGIN = 9,
    GFX_SESSION_GET = 10,
    GFX_SESSION_END = 11,
    GFX_SURFACE_PUBLISH = 12,
    GFX_SURFACE_UNPUBLISH = 13,
    GFX_VIEW_NEXT = 14,
    GFX_VIEW_UNMAP = 15,
    GFX_VIEW_READ = 16,
    GFX_SURFACE_REPLACE = 17
};

enum
{
    GFX_BGRA8888 = 1,
    GFX_ACCESS_DRAWING = 1,
    GFX_ACCESS_COMMITTED = 2
};

typedef struct
{
    uint32_t width, height, pitch;
    uint8_t bits_per_pixel;
    uint8_t red_position, red_size;
    uint8_t green_position, green_size;
    uint8_t blue_position, blue_size;
    uint8_t reserved;
} gfx_display_t;

typedef struct
{
    int32_t x, y;
    uint32_t width, height;
} gfx_rect_t;

typedef struct
{
    user_request_header_t header;
    gfx_display_t display;
    uint32_t reserved;
} gfx_display_request_t;

typedef struct
{
    user_request_header_t header;
    uint32_t width, height, format, reserved;
} gfx_create_request_t;

typedef struct
{
    user_request_header_t header;
    uint64_t handle;
} gfx_handle_request_t;

typedef struct
{
    user_request_header_t header;
    uint64_t handle;
    uint64_t owner_pid, byte_length, revision;
    uint32_t width, height, pitch, format, access, reserved;
} gfx_info_request_t;

typedef struct
{
    user_request_header_t header;
    uint64_t handle;
    gfx_rect_t damage;
} gfx_commit_request_t;

typedef struct
{
    user_request_header_t header;
    uint64_t handle, session;
} gfx_publish_request_t;

typedef struct
{
    user_request_header_t header;
    uint64_t previous, replacement, session;
} gfx_replace_request_t;

_Static_assert(sizeof(gfx_replace_request_t) == 32,
               "Surface replacement request");

typedef struct
{
    user_request_header_t header;
    uint64_t handle, destination, capacity;
    gfx_rect_t source;
    uint32_t pitch, reserved;
} gfx_read_request_t;

_Static_assert(sizeof(gfx_read_request_t) == 56,
               "View read request layout");
_Static_assert(sizeof(gfx_display_request_t) == 32,
               "Display request layout");
_Static_assert(sizeof(gfx_create_request_t) == 24,
               "Create request layout");
_Static_assert(sizeof(gfx_handle_request_t) == 16,
               "Handle request layout");
_Static_assert(sizeof(gfx_info_request_t) == 64,
               "Info request layout");
_Static_assert(sizeof(gfx_commit_request_t) == 32,
               "Commit request layout");
_Static_assert(sizeof(gfx_publish_request_t) == 24,
               "Publish request layout");

#endif
