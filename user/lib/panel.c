#include "panel.h"
#include "../../kernel/include/kernos8x16.h"

void panel_text (
    gfx_surface_t *surface,
    unsigned x,
    unsigned y,
    const char *text,
    uint32_t colour
)
{
    for (; *text && x + 8 <= surface->width; x += 8, text++)
    {
        const uint8_t *glyph =
            kernos_font8x16[(uint8_t)*text];
        for (unsigned r = 0; r < 16; r++)
        {
            for (unsigned c = 0; c < 8; c++)
            {
                if (glyph[r] & (128 >> c))
                {
                    gfx_pixel(
                        surface, x + c, y + r, colour
                    );
                }
            }
        }
    }
}

void panel_value (
    gfx_surface_t *surface,
    unsigned x,
    unsigned y,
    uint64_t value,
    uint32_t colour
)
{
    char bytes[21];
    unsigned i = sizeof(bytes) - 1;
    bytes[i] = 0;
    do
    {
        bytes[--i] = '0' + value % 10;
        value /= 10;
    } while (value);
    panel_text(surface, x, y, bytes + i, colour);
}

int panel_present (
    gfx_surface_t *surface
)
{
    gfx_damage(surface,
               (gfx_rect_t){
                   0, 0, surface->width, surface->height});
    return gfx_present(surface);
}

int panel_open (
    gfx_surface_t *surface, unsigned width, unsigned height
)
{
    int64_t session = gfx_session(GFX_SESSION_GET);
    gfx_display_t display;
    if (session <= 0 || gfx_display_info(&display) ||
        gfx_create(surface,
                   width < display.width ? width
                                         : display.width,
                   height < display.height
                       ? height
                       : display.height))
    {
        return 0;
    }
    gfx_fill(surface,
             (gfx_rect_t){
                 0, 0, surface->width, surface->height},
             0xFF141B25);
    return !panel_present(surface) &&
           gfx_publish(GFX_SURFACE_PUBLISH,
                       surface->handle,
                       session) > 0;
}
