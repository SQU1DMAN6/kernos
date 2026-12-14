#ifndef KERNOS_USER_GRAPHICS_H
#define KERNOS_USER_GRAPHICS_H

#include "../../kernel/include/graphics_api.h"

#define GFX_DAMAGE_LIMIT 8

typedef struct
{
    uint64_t handle;
    uint32_t *pixels;
    uint32_t width, height;
    gfx_rect_t damage[GFX_DAMAGE_LIMIT];
    unsigned damage_count;
} gfx_surface_t;

int gfx_display_info (gfx_display_t *display);
int gfx_create (gfx_surface_t *surface,
                uint32_t width,
                uint32_t height);
int gfx_destroy (gfx_surface_t *surface);
int gfx_acquire (const gfx_surface_t *surface);
int gfx_release (const gfx_surface_t *surface);
int gfx_info (uint64_t handle, gfx_info_request_t *info);
int64_t gfx_session (unsigned operation);
int64_t gfx_publish (unsigned operation,
                     uint64_t handle,
                     uint64_t session);
int64_t gfx_next_view (uint64_t after);
int gfx_view_map (uint64_t handle, const uint32_t **pixels);
int gfx_view_unmap (uint64_t handle);
int gfx_view_read (uint64_t handle,
                   gfx_rect_t source,
                   void *destination,
                   uint64_t capacity,
                   uint32_t pitch);
uint32_t gfx_bgra (uint8_t red,
                   uint8_t green,
                   uint8_t blue,
                   uint8_t alpha);
void gfx_damage (gfx_surface_t *surface, gfx_rect_t rect);
int gfx_present (gfx_surface_t *surface);
void gfx_pixel (gfx_surface_t *surface,
                int32_t x,
                int32_t y,
                uint32_t colour);
void gfx_fill (gfx_surface_t *surface,
               gfx_rect_t rect,
               uint32_t colour);
void gfx_copy (gfx_surface_t *destination,
               int32_t x,
               int32_t y,
               const gfx_surface_t *source,
               gfx_rect_t rect,
               int blend);
int gfx_scale (gfx_surface_t *destination,
               gfx_rect_t area,
               const gfx_surface_t *source,
               gfx_rect_t rect,
               int blend);

#endif
