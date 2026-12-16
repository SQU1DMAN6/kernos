#ifndef KERNOS_USER_PREFERENCES_H
#define KERNOS_USER_PREFERENCES_H

#include <stdint.h>

#define DISPLAY_DEFAULT "RAM:/config/system/display.conf"
#define DISPLAY_CONFIG "X:/config/system/display.conf"
#define DISPLAY_OVERRIDE                                   \
    "RAM:/config/system/display.override"
#define APPEARANCE_DEFAULT                                 \
    "RAM:/config/scallop/appearance.conf"
#define APPEARANCE_CONFIG                                  \
    "X:/config/scallop/appearance.conf"
#define APPEARANCE_OVERRIDE                                \
    "RAM:/config/scallop/appearance.override"
#define TERMINAL_DEFAULT                                   \
    "RAM:/config/users/default/terminal.conf"
#define TERMINAL_CONFIG                                    \
    "X:/config/users/default/terminal.conf"
#define TERMINAL_OVERRIDE                                  \
    "RAM:/config/users/default/terminal.override"
#define WALLPAPER_DEFAULT                                  \
    "RAM:/config/scallop/wallpaper.conf"
#define WALLPAPER_CONFIG "X:/config/scallop/wallpaper.conf"
#define WALLPAPER_OVERRIDE                                 \
    "RAM:/config/scallop/wallpaper.override"
#define ASSOCIATION_DEFAULT                                \
    "RAM:/config/applications/associations.conf"
#define ASSOCIATION_CONFIG                                 \
    "X:/config/applications/associations.conf"
#define ASSOCIATION_OVERRIDE                               \
    "RAM:/config/applications/associations.override"

enum
{
    PREF_DISPLAY,
    PREF_APPEARANCE,
    PREF_TERMINAL,
};

typedef struct
{
    unsigned scale, font, panel, title, pointer, theme,
        scrollback;
} preferences_t;

typedef struct
{
    uint32_t background, panel, frame, accent, text;
} preference_colours_t;

extern const char *const preference_themes[3];
extern const char *const preference_fonts[2];
extern const preference_colours_t desktop_colours[3];
extern const preference_colours_t terminal_colours[3];

void preferences_load (unsigned category,
                       preferences_t *values);
int preferences_save (unsigned category,
                      const preferences_t *values,
                      int persistent);
int configuration_save (const char *path, const char *text);
unsigned preference_decimal (const char *text);

#endif
