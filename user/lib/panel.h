#ifndef KERNOS_USER_PANEL_H
#define KERNOS_USER_PANEL_H

#include "graphics.h"

void panel_text (gfx_surface_t *surface,
                 unsigned x,
                 unsigned y,
                 const char *text,
                 uint32_t colour);
void panel_value (gfx_surface_t *surface,
                  unsigned x,
                  unsigned y,
                  uint64_t value,
                  uint32_t colour);
int panel_open (gfx_surface_t *surface,
                unsigned width,
                unsigned height);
int panel_present (gfx_surface_t *surface);

#endif
