#include "../include/graphics.h"

static const graphics_driver_t *active;
static void *context;
static uint32_t width, height;

void graphics_bind (
    const graphics_driver_t *driver,
    void *driver_context,
    uint32_t surface_width,
    uint32_t surface_height
)
{
    context = driver_context;
    width = surface_width;
    height = surface_height;
    active = driver;
}

uint32_t graphics_width (
    void
)
{
    return width;
}

uint32_t graphics_height (
    void
)
{
    return height;
}

void graphics_fill (
    uint32_t colour
)
{
    if (active)
    {
        active->fill(context, colour);
    }
}

void graphics_present (
    void
)
{
    if (active && active->present)
    {
        active->present(context);
    }
}

void graphics_blit_mono (
    uint32_t x,
    uint32_t y,
    const uint8_t *rows,
    uint32_t bitmap_width,
    uint32_t row_count,
    uint32_t foreground,
    uint32_t background
)
{
    if (!active || !bitmap_width || x > width ||
        bitmap_width > width - x || y >= height)
    {
        return;
    }
    if (row_count > height - y)
    {
        row_count = height - y;
    }
    active->blit_mono(context,
                      x,
                      y,
                      rows,
                      bitmap_width,
                      row_count,
                      foreground,
                      background);
}
