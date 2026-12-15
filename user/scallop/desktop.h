#ifndef SCALLOP_DESKTOP_H
#define SCALLOP_DESKTOP_H

#include "../../kernel/include/vfs.h"
#include "../lib/graphics.h"

#define WINDOW_LIMIT 16
#define APP_LIMIT 64
#define PANEL 30
#define TITLE 24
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
} desktop_t;

rect_t intersection (rect_t a, rect_t b);
void damage (desktop_t *d, rect_t rect);
int paint (desktop_t *d);
int discover (desktop_t *d);
const char *child_name (const desktop_t *d, uint64_t pid);
void surface_changes (desktop_t *d);

#endif
