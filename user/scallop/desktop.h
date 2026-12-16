#ifndef SCALLOP_DESKTOP_H
#define SCALLOP_DESKTOP_H

#include "../../kernel/include/process_api.h"
#include "../../kernel/include/vfs.h"
#include "../lib/graphics.h"
#include "../lib/preferences.h"

#define WINDOW_LIMIT 16
#define APP_LIMIT 64
#define BORDER 2

typedef struct
{
    int x, y, w, h;
} rect_t;

typedef struct
{
    uint64_t pid;
    char name[40];
    rect_t remembered;
    int hidden;
} child_t;

typedef struct
{
    uint64_t view, pid, revision;
    unsigned width, height;
    rect_t frame;
    int hidden, seen;
} window_t;

typedef struct
{
    char name[FS_MAX_NAME], path[FS_MAX_PATH];
    char id[FS_MAX_NAME];
    char directory[FS_MAX_PATH];
    char arguments[FS_MAX_PATH];
    char icon[40], comment[128], categories[96];
    uint16_t argument_offsets[PROCESS_ARGUMENT_LIMIT];
    unsigned argument_count;
} app_t;

typedef struct
{
    gfx_surface_t canvas;
    window_t windows[WINDOW_LIMIT];
    child_t children[WINDOW_LIMIT];
    app_t apps[APP_LIMIT];
    unsigned used, app_count;
    uint64_t focus, drag_view, capture;
    rect_t dirty, original;
    int menu, selected, first, drag, pointer, x, y, buttons,
        quitting;
    int anchor_x, anchor_y;
    uint8_t consumed[384];
    const char *message, *terminal;
    uint64_t wallpaper_pid, wallpaper_view,
        wallpaper_revision;
    uint64_t frames, pixels, cycles;
    unsigned scale, large_font;
    preferences_t appearance;
} desktop_t;

static inline int scale_px (
    const desktop_t *d, int value
)
{
    return (value * (int)d->scale +
            (value < 0 ? -50 : 50)) /
           100;
}

static inline int ui_px (
    const desktop_t *d, int value
)
{
    return scale_px(d, value * (d->large_font ? 2 : 1));
}

static inline int pointer_px (
    const desktop_t *d, int value
)
{
    return (value * (int)d->scale *
                (int)d->appearance.pointer +
            5000) /
           10000;
}

rect_t intersection (rect_t a, rect_t b);
void damage (desktop_t *d, rect_t rect);
int paint (desktop_t *d);
int discover (desktop_t *d);
void metadata_discover (desktop_t *d);
int metadata_claims (const char *id);
int executable (const char *path);
const char *child_name (const desktop_t *d, uint64_t pid);
void surface_changes (desktop_t *d);

#endif
