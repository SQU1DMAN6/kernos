#include "../../kernel/include/kernos8x16.h"
#include "../../kernel/include/status.h"
#include "desktop.h"

#define BACKGROUND 0xFF183745
#define PANEL_BG 0xFF202932
#define FRAME 0xFF354653
#define ACTIVE 0xFF006E77
#define LIGHT 0xFFE9F1EF
#define MENU_BG 0xFF283642

static uint32_t scratch[4096];

static int max (
    int a, int b
)
{
    return a > b ? a : b;
}

static int min (
    int a, int b
)
{
    return a < b ? a : b;
}

rect_t intersection (
    rect_t a, rect_t b
)
{
    int x = max(a.x, b.x);
    int y = max(a.y, b.y);
    return (rect_t){x,
                    y,
                    max(0, min(a.x + a.w, b.x + b.w) - x),
                    max(0, min(a.y + a.h, b.y + b.h) - y)};
}

void damage (
    desktop_t *d, rect_t rect
)
{
    rect = intersection(
        rect,
        (rect_t){0, 0, d->canvas.width, d->canvas.height}
    );
    if (!rect.w || !rect.h)
    {
        return;
    }
    if (!d->dirty.w)
    {
        d->dirty = rect;
        return;
    }
    rect_t a = d->dirty;
    int x = min(a.x, rect.x);
    int y = min(a.y, rect.y);
    d->dirty =
        (rect_t){x,
                 y,
                 max(a.x + a.w, rect.x + rect.w) - x,
                 max(a.y + a.h, rect.y + rect.h) - y};
}

static void fill (
    desktop_t *d, rect_t rect, uint32_t colour
)
{
    rect = intersection(rect, d->dirty);
    for (int y = rect.y; y < rect.y + rect.h; y++)
    {
        uint32_t *row =
            d->canvas.pixels + (size_t)y * d->canvas.width;
        for (int x = rect.x; x < rect.x + rect.w; x++)
        {
            row[x] = colour;
        }
    }
}

static void label (
    desktop_t *d, int x, int y, const char *text, int cells
)
{
    for (int n = 0; n < cells && text[n]; n++)
    {
        const uint8_t *glyph =
            kernos_font8x16[(uint8_t)text[n]];
        for (int r = 0; r < 16; r++)
        {
            for (int c = 0; c < 8; c++)
            {
                if ((glyph[r] & (0x80 >> c)))
                {
                    fill(d,
                         (rect_t){
                             x + n * 8 + c, y + r, 1, 1},
                         LIGHT);
                }
            }
        }
    }
}

static uint32_t over (
    uint32_t fg, uint32_t bg
)
{
    unsigned a = fg >> 24;
    if (a == 255)
    {
        return fg;
    }
    if (!a)
    {
        return bg;
    }
    uint32_t result = 0xFF000000;
    for (unsigned shift = 0; shift < 24; shift += 8)
    {
        unsigned s = (fg >> shift) & 255;
        unsigned b = (bg >> shift) & 255;
        result |= ((s * a + b * (255 - a) + 127) / 255)
                  << shift;
    }
    return result;
}

static int window (
    desktop_t *d, const window_t *w
)
{
    rect_t f = w->frame;
    fill(d, (rect_t){f.x, f.y, BORDER, f.h}, FRAME);
    fill(d,
         (rect_t){f.x + f.w - BORDER, f.y, BORDER, f.h},
         FRAME);
    fill(d,
         (rect_t){f.x, f.y + f.h - BORDER, f.w, BORDER},
         FRAME);
    fill(d, (rect_t){f.x, f.y, f.w, TITLE}, FRAME);
    fill(d,
         (rect_t){f.x + BORDER,
                  f.y + BORDER,
                  f.w - 2 * BORDER,
                  TITLE - BORDER},
         w->view == d->focus ? ACTIVE : FRAME);
    label(d,
          f.x + 8,
          f.y + 4,
          child_name(d, w->pid),
          (f.w - 64) / 8);
    label(d, f.x + f.w - 40, f.y + 4, "-  X", 4);
    rect_t content = {f.x + BORDER,
                      f.y + TITLE,
                      f.w - 2 * BORDER,
                      f.h - TITLE - BORDER};
    if (!w->width)
    {
        fill(d, content, BACKGROUND);
        label(d,
              content.x + 8,
              content.y + 8,
              "Waiting for application",
              (content.w - 16) / 8);
        return 0;
    }
    rect_t clip = intersection(content, d->dirty);
    if (!clip.w || !clip.h)
    {
        return 0;
    }
    unsigned first =
        (clip.x - content.x) * w->width / content.w;
    unsigned last = (clip.x + clip.w - 1 - content.x) *
                    w->width / content.w;
    int previous = -1;
    for (int y = clip.y; y < clip.y + clip.h; y++)
    {
        int sy = (y - content.y) * w->height / content.h;
        if (sy != previous)
        {
            int result = gfx_view_read(
                w->view,
                (gfx_rect_t){
                    first, sy, last - first + 1, 1},
                scratch,
                sizeof(scratch),
                (last - first + 1) * 4
            );
            if (result)
            {
                return result;
            }
            previous = sy;
        }
        uint32_t *row =
            d->canvas.pixels + (size_t)y * d->canvas.width;
        for (int x = clip.x; x < clip.x + clip.w; x++)
        {
            unsigned sx =
                (x - content.x) * w->width / content.w;
            row[x] = over(scratch[sx - first], row[x]);
        }
    }
    return 0;
}

static int menu_rows (
    const desktop_t *d
)
{
    return (d->canvas.height - PANEL) / 24;
}

static void chrome (
    desktop_t *d
)
{
    fill(d,
         (rect_t){0, 0, d->canvas.width, PANEL},
         PANEL_BG);
    if (d->menu == 1)
    {
        fill(d, (rect_t){0, 0, 92, PANEL}, ACTIVE);
    }
    else if (d->menu == 2)
    {
        fill(d, (rect_t){92, 0, 86, PANEL}, ACTIVE);
    }
    label(d, 10, 7, "Scallop", 10);
    label(d, 104, 7, "Windows", 9);
    if (d->message)
    {
        label(d,
              189,
              7,
              d->message,
              (d->canvas.width - 190) / 8);
    }
    if (!d->menu)
    {
        return;
    }
    int total = d->menu == 1 ? d->app_count + 1 : d->used;
    int rows = min(max(1, total - d->first), menu_rows(d));
    int x = d->menu == 1 ? 0 : 92;
    fill(d, (rect_t){x, PANEL, 248, rows * 24}, MENU_BG);
    for (int r = 0; r < rows; r++)
    {
        int i = r + d->first;
        int y = PANEL + r * 24;
        if (i == d->selected)
        {
            fill(d, (rect_t){x, y, 248, 24}, ACTIVE);
        }
        if (d->menu == 1)
        {
            label(d,
                  x + 8,
                  y + 4,
                  i == (int)d->app_count ? "Exit Scallop"
                                         : d->apps[i].name,
                  29);
        }
        else
        {
            label(d,
                  x + 8,
                  y + 4,
                  total ? child_name(d, d->windows[i].pid)
                        : "No windows",
                  27);
            if (total && d->windows[i].hidden)
            {
                label(d, x + 232, y + 4, "-", 1);
            }
        }
    }
}

int paint (
    desktop_t *d
)
{
    if (!d->dirty.w)
    {
        return 0;
    }
    rect_t background = d->dirty;
    uint32_t pitch = d->canvas.width * sizeof(uint32_t);
    uint32_t *destination =
        d->canvas.pixels +
        (size_t)background.y * d->canvas.width +
        background.x;
    if (!d->wallpaper_view ||
        gfx_view_read(d->wallpaper_view,
                      (gfx_rect_t){background.x,
                                   background.y,
                                   background.w,
                                   background.h},
                      destination,
                      (uint64_t)(background.h - 1) * pitch +
                          background.w * sizeof(uint32_t),
                      pitch))
    {
        fill(d, background, BACKGROUND);
    }
    for (unsigned i = 0; i < d->used; i++)
    {
        window_t *w = &d->windows[i];
        if (w->hidden)
        {
            continue;
        }
        int status = window(d, w);
        if (status)
        {
            return status;
        }
    }
    chrome(d);
    if (d->pointer)
    {
        for (int y = 0; y < 15; y++)
        {
            int w = 1 + y / 2;
            fill(d,
                 (rect_t){d->x, d->y + y, w, 1},
                 0xFF080D10);
            if (w > 2 && y < 13)
            {
                fill(d,
                     (rect_t){d->x + 1, d->y + y, w - 2, 1},
                     LIGHT);
            }
        }
    }
    rect_t r = d->dirty;
    gfx_damage(&d->canvas,
               (gfx_rect_t){r.x, r.y, r.w, r.h});
    int status = gfx_present(&d->canvas);
    if (!status)
    {
        d->frames++;
        d->pixels += (uint64_t)r.w * r.h;
        d->dirty = (rect_t){0};
    }
    return status;
}
