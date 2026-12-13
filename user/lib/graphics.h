#ifndef KERNOS_USER_GRAPHICS_H
#define KERNOS_USER_GRAPHICS_H

#include "../../include/surface_api.h"

#define GFX_DAMAGE_LIMIT 8

typedef struct
{
    uint64_t handle;
    uint32_t *pixels;
    uint32_t width, height;
    surface_rect_t damage[GFX_DAMAGE_LIMIT];
    unsigned damage_count;
} gfx_surface_t;

int gfx_display_info (surface_display_t *display);
int gfx_create (gfx_surface_t *surface,
                uint32_t width,
                uint32_t height);
int gfx_destroy (gfx_surface_t *surface);
int gfx_acquire (const gfx_surface_t *surface);
int gfx_release (const gfx_surface_t *surface);
uint32_t gfx_bgra (uint8_t red,
                   uint8_t green,
                   uint8_t blue,
                   uint8_t alpha);
void gfx_damage (gfx_surface_t *surface,
                 surface_rect_t rect);
int gfx_present (gfx_surface_t *surface);
void gfx_pixel (gfx_surface_t *surface,
                int32_t x,
                int32_t y,
                uint32_t colour);
void gfx_fill (gfx_surface_t *surface,
               surface_rect_t rect,
               uint32_t colour);
void gfx_copy (gfx_surface_t *destination,
               int32_t x,
               int32_t y,
               const gfx_surface_t *source,
               surface_rect_t rect,
               int blend);
int gfx_scale (gfx_surface_t *destination,
               surface_rect_t area,
               const gfx_surface_t *source,
               surface_rect_t rect,
               int blend);

#endif
