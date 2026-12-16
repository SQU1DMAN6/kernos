#include "../../kernel/include/kernos16x32.h"
#include "../../kernel/include/kernos8x16.h"
#include "../../kernel/include/status.h"
#include "desktop.h"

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
    int width = d->large_font ? 16 : 8;
    int height = width * 2;
    int cell_width = ui_px(d, 8),
        cell_height = ui_px(d, 16);
    for (int n = 0; n < cells && text[n]; n++)
    {
        const uint8_t *glyph =
            d->large_font
                ? kernos_font16x32[(uint8_t)text[n]]
                : kernos_font8x16[(uint8_t)text[n]];
        for (int r = 0; r < height; r++)
        {
            int top = r * cell_height / height;
            int bottom = (r + 1) * cell_height / height;
            for (int c = 0; c < width; c++)
            {
                if (glyph[r * (width / 8) + c / 8] &
                    (0x80 >> (c % 8)))
                {
                    int left = c * cell_width / width;
                    int right =
                        (c + 1) * cell_width / width;
                    fill(
                        d,
                        (rect_t){x + n * cell_width + left,
                                 y + top,
                                 right - left,
                                 bottom - top},
                        desktop_colours[d->appearance.theme]
                            .text
                    );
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
    fill(d,
         (rect_t){f.x, f.y, ui_px(d, BORDER), f.h},
         desktop_colours[d->appearance.theme].frame);
    fill(d,
         (rect_t){f.x + f.w - ui_px(d, BORDER),
                  f.y,
                  ui_px(d, BORDER),
                  f.h},
         desktop_colours[d->appearance.theme].frame);
    fill(d,
         (rect_t){f.x,
                  f.y + f.h - ui_px(d, BORDER),
                  f.w,
                  ui_px(d, BORDER)},
         desktop_colours[d->appearance.theme].frame);
    fill(d,
         (rect_t){
             f.x, f.y, f.w, ui_px(d, d->appearance.title)},
         desktop_colours[d->appearance.theme].frame);
    fill(d,
         (rect_t){f.x + ui_px(d, BORDER),
                  f.y + ui_px(d, BORDER),
                  f.w - 2 * ui_px(d, BORDER),
                  ui_px(d, d->appearance.title) -
                      ui_px(d, BORDER)},
         w->view == d->focus
             ? desktop_colours[d->appearance.theme].accent
             : desktop_colours[d->appearance.theme].frame);
    label(d,
          f.x + ui_px(d, 8),
          f.y + ui_px(d, 4),
          child_name(d, w->pid),
          (f.w - ui_px(d, 64)) / ui_px(d, 8));
    label(d,
          f.x + f.w - ui_px(d, 40),
          f.y + ui_px(d, 4),
          "-  X",
          4);
    rect_t content = {f.x + ui_px(d, BORDER),
                      f.y + ui_px(d, d->appearance.title),
                      f.w - 2 * ui_px(d, BORDER),
                      f.h - ui_px(d, d->appearance.title) -
                          ui_px(d, BORDER)};
    if (!w->width)
    {
        fill(
            d,
            content,
            desktop_colours[d->appearance.theme].background
        );
        label(d,
              content.x + ui_px(d, 8),
              content.y + ui_px(d, 8),
              "Waiting for application",
              (content.w - ui_px(d, 16)) / ui_px(d, 8));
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
    return (d->canvas.height -
            ui_px(d, d->appearance.panel)) /
           ui_px(d, 24);
}

static void chrome (
    desktop_t *d
)
{
    fill(d,
         (rect_t){0,
                  0,
                  d->canvas.width,
                  ui_px(d, d->appearance.panel)},
         desktop_colours[d->appearance.theme].panel);
    if (d->menu == 1)
    {
        fill(d,
             (rect_t){0,
                      0,
                      ui_px(d, 92),
                      ui_px(d, d->appearance.panel)},
             desktop_colours[d->appearance.theme].accent);
    }
    else if (d->menu == 2)
    {
        fill(d,
             (rect_t){ui_px(d, 92),
                      0,
                      ui_px(d, 178) - ui_px(d, 92),
                      ui_px(d, d->appearance.panel)},
             desktop_colours[d->appearance.theme].accent);
    }
    label(d, ui_px(d, 10), ui_px(d, 7), "Scallop", 10);
    label(d, ui_px(d, 104), ui_px(d, 7), "Windows", 9);
    if (d->message)
    {
        label(d,
              ui_px(d, 189),
              ui_px(d, 7),
              d->message,
              (d->canvas.width - ui_px(d, 190)) /
                  ui_px(d, 8));
    }
    if (!d->menu)
    {
        return;
    }
    int total = d->menu == 1 ? d->app_count + 1 : d->used;
    int rows = min(max(1, total - d->first), menu_rows(d));
    int x = d->menu == 1 ? 0 : ui_px(d, 92);
    fill(d,
         (rect_t){x,
                  ui_px(d, d->appearance.panel),
                  ui_px(d, 248),
                  rows * ui_px(d, 24)},
         d->appearance.theme
             ? desktop_colours[d->appearance.theme].frame
             : 0xFF283642);
    for (int r = 0; r < rows; r++)
    {
        int i = r + d->first;
        int y = ui_px(d, d->appearance.panel) +
                r * ui_px(d, 24);
        if (i == d->selected)
        {
            fill(
                d,
                (rect_t){x, y, ui_px(d, 248), ui_px(d, 24)},
                desktop_colours[d->appearance.theme].accent
            );
        }
        if (d->menu == 1)
        {
            label(d,
                  x + ui_px(d, 8),
                  y + ui_px(d, 4),
                  i == (int)d->app_count ? "Exit Scallop"
                                         : d->apps[i].name,
                  29);
        }
        else
        {
            label(d,
                  x + ui_px(d, 8),
                  y + ui_px(d, 4),
                  total ? child_name(d, d->windows[i].pid)
                        : "No windows",
                  27);
            if (total && d->windows[i].hidden)
            {
                label(d,
                      x + ui_px(d, 232),
                      y + ui_px(d, 4),
                      "-",
                      1);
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
        fill(
            d,
            background,
            desktop_colours[d->appearance.theme].background
        );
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
            int w = pointer_px(d, 1 + y / 2);
            int top = pointer_px(d, y);
            int height = pointer_px(d, y + 1) - top;
            fill(d,
                 (rect_t){d->x, d->y + top, w, height},
                 0xFF080D10);
            if (w > pointer_px(d, 2) && y < 13)
            {
                fill(d,
                     (rect_t){d->x + pointer_px(d, 1),
                              d->y + top,
                              w - pointer_px(d, 2),
                              height},
                     desktop_colours[d->appearance.theme]
                         .text);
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
