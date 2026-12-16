#include "preferences.h"
#include "../../kernel/include/status.h"
#include "../../kernel/include/string.h"
#include "config.h"
#include "files.h"

#define PREFERENCE_SIZE 256
#define BACKUP ".recovery"

typedef struct
{
    const char *defaults, *persistent, *override;
} locations_t;

static const locations_t locations[] = {
    {DISPLAY_DEFAULT, DISPLAY_CONFIG, DISPLAY_OVERRIDE},
    {APPEARANCE_DEFAULT,
     APPEARANCE_CONFIG,
     APPEARANCE_OVERRIDE},
    {TERMINAL_DEFAULT, TERMINAL_CONFIG, TERMINAL_OVERRIDE},
};
const char *const preference_themes[] = {
    "ocean", "slate", "ember"};
const char *const preference_fonts[] = {"kernos8x16",
                                        "kernos16x32"};
const preference_colours_t desktop_colours[] = {
    {0xFF183745,
     0xFF202932,
     0xFF354653,
     0xFF006E77,
     0xFFE9F1EF},
    {0xFF303640,
     0xFF262D36,
     0xFF495163,
     0xFF525A77,
     0xFFE9F1EF},
    {0xFF382724,
     0xFF332521,
     0xFF604139,
     0xFF873F2C,
     0xFFFFE9D5},
};
const preference_colours_t terminal_colours[] = {
    {0xFF111820,
     0xFF273846,
     0xFF25394B,
     0xFF006E77,
     0xFFE9F1EF},
    {0xFF222329,
     0xFF353742,
     0xFF424553,
     0xFF525A77,
     0xFFE8EAF4},
    {0xFF261B17,
     0xFF372820,
     0xFF433229,
     0xFF873F2C,
     0xFFFFE9D5},
};

unsigned preference_decimal (
    const char *text
)
{
    unsigned value = 0;
    for (; *text; text++)
    {
        if (*text < '0' || *text > '9' || value > 1000)
        {
            return 0;
        }
        value = value * 10 + *text - '0';
    }
    return value;
}

static int choice (
    const char *text,
    const char *const list[],
    unsigned count,
    unsigned *found
)
{
    for (unsigned i = 0; i < count; i++)
    {
        if (strcmp(text, list[i]))
        {
            *found = i;
            return 1;
        }
    }
    return 0;
}

static int setting (
    unsigned category,
    preferences_t *values,
    const char *key,
    const char *text
)
{
    unsigned number = preference_decimal(text);
    if (category == PREF_DISPLAY && strcmp(key, "scale") &&
        number >= 100 && number <= 200 && number % 25 == 0)
    {
        values->scale = number;
        return 1;
    }
    if (category != PREF_APPEARANCE && strcmp(key, "font"))
    {
        return choice(
            text, preference_fonts, 2, &values->font
        );
    }
    if (category != PREF_DISPLAY && strcmp(key, "theme"))
    {
        return choice(
            text, preference_themes, 3, &values->theme
        );
    }
    if (category == PREF_TERMINAL &&
        strcmp(key, "scrollback") && number >= 32 &&
        number <= 256)
    {
        values->scrollback = number;
        return 1;
    }
    if (category == PREF_APPEARANCE)
    {
        if (strcmp(key, "panel") && number >= 24 &&
            number <= 48)
        {
            values->panel = number;
            return 1;
        }
        if (strcmp(key, "title") && number >= 24 &&
            number <= 40)
        {
            values->title = number;
            return 1;
        }
        if (strcmp(key, "pointer") && number >= 100 &&
            number <= 200)
        {
            values->pointer = number;
            return 1;
        }
    }
    return 0;
}

static int decode (
    unsigned category, preferences_t *values, char *text
)
{
    preferences_t result = *values;
    for (char *line = text; *line;)
    {
        char *end = line, *equals = 0;
        while (*end && *end != '\n')
        {
            if (*end == '=' && !equals)
            {
                equals = end;
            }
            end++;
        }
        char *next = *end ? end + 1 : end;
        if (end > line && end[-1] == '\r')
        {
            end--;
        }
        *end = 0;
        if (*line && *line != '#')
        {
            if (!equals)
            {
                return 0;
            }
            *equals = 0;
            if (!setting(
                    category, &result, line, equals + 1
                ))
            {
                return 0;
            }
        }
        line = next;
    }
    *values = result;
    return 1;
}

static int load (
    unsigned category,
    preferences_t *values,
    const char *path
)
{
    char text[PREFERENCE_SIZE];
    return config_read(path, text, sizeof(text)) >= 0 &&
           decode(category, values, text);
}

void preferences_load (
    unsigned category, preferences_t *values
)
{
    *values = (preferences_t){.scale = 100,
                              .panel = 30,
                              .title = 24,
                              .pointer = 100,
                              .scrollback = 256};
    const locations_t *location = &locations[category];
    load(category, values, location->defaults);
    if (!load(category, values, location->persistent))
    {
        char recovery[FS_MAX_PATH];
        strcpy(recovery, location->persistent);
        strcpy(recovery + strlen(recovery), BACKUP);
        load(category, values, recovery);
    }
    load(category, values, location->override);
}

int configuration_save (
    const char *path, const char *text
)
{
    // Make only the parents of the documented destination.
    char parent[FS_MAX_PATH];
    size_t start = 0;
    while (path[start] && path[start] != '/')
    {
        start++;
    }
    for (size_t i = start + 1; path[i]; i++)
    {
        if (path[i] != '/')
        {
            continue;
        }
        memcpy(parent, path, i);
        parent[i] = 0;
        const file_path_request_t directory = {
            .header = FILE_REQUEST(file_path_request_t),
            .path = (uintptr_t)parent};
        int status = kernos_call(USER_FILE_V1,
                                 FILE_MKDIR,
                                 &directory,
                                 sizeof(directory));
        if (status < 0 && status != K_EXISTS)
        {
            return status;
        }
    }
    int status = stage_begin(path, 1, 0);
    if (status < 0)
    {
        return status;
    }
    file_issue_t issue = {0};
    int64_t count = stage_append(text, strlen(text));
    if (count < 0)
    {
        stage_finish(FILE_STAGE_ABORT, &issue);
        return count;
    }
    status = stage_finish(FILE_STAGE_COMMIT, &issue);
    return !status && issue.path[0] ? K_IO : status;
}

static void text_field (
    char *out, const char *key, const char *text
)
{
    char *end = out + strlen(out);
    strcpy(end, key);
    end += strlen(key);
    *end++ = '=';
    strcpy(end, text);
    strcpy(end + strlen(text), "\n");
}

static void number_field (
    char *out, const char *key, unsigned value
)
{
    char digits[12], *start = digits + sizeof(digits) - 1;
    *start = 0;
    do
    {
        *--start = '0' + value % 10;
        value /= 10;
    } while (value);
    text_field(out, key, start);
}

int preferences_save (
    unsigned category,
    const preferences_t *values,
    int persistent
)
{
    char text[PREFERENCE_SIZE] = {0};
    switch (category)
    {
    case PREF_DISPLAY:
        number_field(text, "scale", values->scale);
        text_field(text,
                   "font",
                   preference_fonts[values->font]);
        break;
    case PREF_APPEARANCE:
        number_field(text, "panel", values->panel);
        number_field(text, "title", values->title);
        number_field(text, "pointer", values->pointer);
        text_field(text,
                   "theme",
                   preference_themes[values->theme]);
        break;
    case PREF_TERMINAL:
        text_field(text,
                   "font",
                   preference_fonts[values->font]);
        text_field(text,
                   "theme",
                   preference_themes[values->theme]);
        number_field(text,
                     "scrollback",
                     values->scrollback);
        break;
    default:
        return K_INVALID;
    }
    const locations_t *location = &locations[category];
    if (persistent)
    {
        char recovery[FS_MAX_PATH],
            previous[PREFERENCE_SIZE],
            copy[PREFERENCE_SIZE];
        strcpy(recovery, location->persistent);
        strcpy(recovery + strlen(recovery), BACKUP);
        preferences_t check = *values;
        int size = config_read(location->persistent,
                               previous,
                               sizeof(previous));
        int valid = 0;
        if (size >= 0)
        {
            memcpy(copy, previous, size + 1);
            valid = decode(category, &check, copy);
        }
        int status = 0;
        if (valid || !load(category, &check, recovery))
        {
            status =
                configuration_save(recovery,
                                   valid ? previous : text);
        }
        if (!status)
        {
            status =
                configuration_save(location->persistent,
                                   text);
        }
        if (status < 0)
        {
            return status;
        }
    }
    return configuration_save(location->override, text);
}
