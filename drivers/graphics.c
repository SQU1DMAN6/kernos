#include "../include/graphics.h"

static const graphics_driver_t *active;
static void *context;
static framebuffer_mode_t mode;

void graphics_bind (
    const graphics_driver_t *driver,
    void *driver_context,
    const framebuffer_mode_t *display
)
{
    context = driver_context;
    mode = *display;
    active = driver;
}

uint32_t graphics_width (
    void
)
{
    return mode.width;
}

uint32_t graphics_height (
    void
)
{
    return mode.height;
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
    if (!active || !bitmap_width || x >= mode.width ||
        bitmap_width > mode.width - x || y >= mode.height)
    {
        return;
    }
    if (row_count > mode.height - y)
    {
        row_count = mode.height - y;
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

const framebuffer_mode_t *graphics_mode (
    void
)
{
    return active && active->blit_bgra ? &mode : 0;
}

void graphics_blit_bgra (
    uint32_t x,
    uint32_t y,
    const uint32_t *source,
    uint32_t stride,
    uint32_t width,
    uint32_t height
)
{
    if (!graphics_mode() || !width || stride < width ||
        x >= mode.width || y >= mode.height)
    {
        return;
    }
    if (width > mode.width - x)
    {
        width = mode.width - x;
    }
    if (height > mode.height - y)
    {
        height = mode.height - y;
    }
    active->blit_bgra(
        context, x, y, source, stride, width, height
    );
}
