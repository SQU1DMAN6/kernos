#include "../../kernel/include/string.h"
#include "../../kernel/include/user_services.h"
#include "../lib/graphics.h"
#include "../lib/image.h"
#include "../lib/process.h"

#define DEFAULT_IMAGE "RAM:/scallop/wallpaper.jpg"
#define DEFAULT_CONFIG "RAM:/scallop/wallpaper.conf"

typedef struct
{
    char image[FS_MAX_PATH];
    uint32_t background;
    unsigned mode, origin;
} wallpaper_t;

static const char *const modes[] = {
    "fill", "fit", "stretch", "tile"};
static const char *const origins[] = {"centre", "top-left"};

static int choice (
    const char *value,
    const char *const names[],
    unsigned count,
    unsigned *out
)
{
    for (unsigned i = 0; i < count; i++)
    {
        if (strcmp(value, names[i]))
        {
            *out = i;
            return 1;
        }
    }
    return 0;
}

static void print (
    const char *text
)
{
    kernos_call(KERNOS_WRITE, 1, text, strlen(text));
}

static int colour (
    const char *text, uint32_t *out
)
{
    if (strlen(text) != 6)
    {
        return 0;
    }
    unsigned value = 0;
    for (unsigned i = 0; i < 6; i++)
    {
        unsigned digit = text[i];
        if (digit >= 'a' && digit <= 'f')
        {
            digit -= 'a' - 10;
        }
        else if (digit >= 'A' && digit <= 'F')
        {
            digit -= 'A' - 10;
        }
        else if (digit >= '0' && digit <= '9')
        {
            digit -= '0';
        }
        else
        {
            return 0;
        }
        value = (value << 4) | digit;
    }
    *out = 0xFF000000U | value;
    return 1;
}

static int setting (
    wallpaper_t *config, const char *key, const char *value
)
{
    if (strcmp(key, "image"))
    {
        if (!*value ||
            (size_t)strlen(value) >= sizeof(config->image))
        {
            return 0;
        }
        strcpy(config->image,
               strcmp(value, "default") ? DEFAULT_IMAGE
                                        : value);
        return 1;
    }
    if (strcmp(key, "mode"))
    {
        return choice(value, modes, 4, &config->mode);
    }
    if (strcmp(key, "position"))
    {
        return choice(value, origins, 2, &config->origin);
    }
    return strcmp(key, "background") &&
           colour(value, &config->background);
}

#define CONFIG_LIMIT 1024
#define RECOVERY_SUFFIX ".recovery"

static int recovery_path (
    const char *path, char recovery[FS_MAX_PATH]
)
{
    size_t length = strlen(path);
    if (length + sizeof(RECOVERY_SUFFIX) > FS_MAX_PATH)
    {
        return 0;
    }
    memcpy(recovery, path, length);
    memcpy(recovery + length,
           RECOVERY_SUFFIX,
           sizeof(RECOVERY_SUFFIX));
    return 1;
}

static int read_text (
    const char *path, char text[CONFIG_LIMIT]
)
{
    int64_t fd =
        kernos_call(USER_FILE_OPEN, (uintptr_t)path, 0, 0);
    if (fd < 0)
    {
        return -1;
    }
    size_t used = 0;
    int64_t result = 0;
    while (used < CONFIG_LIMIT)
    {
        result = kernos_call(USER_FILE_READ,
                             fd,
                             text + used,
                             CONFIG_LIMIT - used);
        if (result <= 0)
        {
            break;
        }
        for (int64_t i = 0; i < result; i++)
        {
            if (!text[used + i])
            {
                result = -1;
                break;
            }
        }
        if (result < 0)
        {
            break;
        }
        used += result;
    }
    kernos_call(USER_FILE_CLOSE, fd, 0, 0);
    if (result < 0 || used == CONFIG_LIMIT)
    {
        return -1;
    }
    text[used] = 0;
    return used;
}

static int parse_config (
    wallpaper_t *config, char *text
)
{
    *config = (wallpaper_t){.image = DEFAULT_IMAGE,
                            .background = 0xFF183745};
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
            if (!setting(config, line, equals + 1))
            {
                return 0;
            }
        }
        line = next;
    }
    return 1;
}

static int read_config (
    wallpaper_t *config, const char *path
)
{
    char text[CONFIG_LIMIT], recovery[FS_MAX_PATH];
    if (read_text(path, text) >= 0 &&
        parse_config(config, text))
    {
        return 1;
    }
    if (recovery_path(path, recovery) &&
        read_text(recovery, text) >= 0 &&
        parse_config(config, text))
    {
        return 1;
    }
    return 0;
}

static int write_config (
    const char *path, const char *contents, size_t used
)
{
    const user_save_request_t save = {
        .data = contents, .size = used, .replace = 1};
    file_issue_t issue = {0};
    if (kernos_call(USER_FILE_SAVE,
                    (uintptr_t)path,
                    &save,
                    (uintptr_t)&issue) < 0)
    {
        print("Wallpaper configuration save failed\n");
        if (issue.path[0])
        {
            print(issue.path);
            print("\n");
        }
        return 0;
    }
    return 1;
}

static int save_config (
    int argc, char **argv
)
{
    if (argc != 7)
    {
        print("Usage: wallpaper --save CONFIG IMAGE MODE "
              "POSITION RGB\n");
        return 1;
    }
    const char *keys[] = {
        "image", "mode", "position", "background"};
    wallpaper_t config = {0};
    char contents[768];
    size_t used = 0;
    for (unsigned i = 0; i < 4; i++)
    {
        const char *value = argv[3 + i];
        if (!setting(&config, keys[i], value))
        {
            return 1;
        }
        size_t key_size = strlen(keys[i]),
               size = strlen(value);
        if (key_size + size + 2 > sizeof(contents) - used)
        {
            return 1;
        }
        for (size_t j = 0; j < size; j++)
        {
            if (value[j] == '\n' || value[j] == '\r')
            {
                return 1;
            }
        }
        memcpy(contents + used, keys[i], key_size);
        used += key_size;
        contents[used++] = '=';
        memcpy(contents + used, value, size);
        used += size;
        contents[used++] = '\n';
    }
    char recovery[FS_MAX_PATH], previous[CONFIG_LIMIT],
        check[CONFIG_LIMIT];
    if (!recovery_path(argv[2], recovery))
    {
        return 1;
    }
    int bytes = read_text(argv[2], previous);
    if (bytes >= 0)
    {
        memcpy(check, previous, bytes + 1);
    }
    int main_valid =
        bytes >= 0 && parse_config(&config, check);
    int recovery_valid = 0;
    if (!main_valid)
    {
        // Keep the last recoverable contents if a previous
        // save left the main filename missing.
        bytes = read_text(recovery, previous);
        if (bytes >= 0)
        {
            memcpy(check, previous, bytes + 1);
            recovery_valid = parse_config(&config, check);
        }
    }
    // Leave a valid recovery file in place while repairing
    // the main configuration. Replacing it would open a gap
    // where neither filename contains usable settings.
    if ((main_valid || !recovery_valid) &&
        !write_config(recovery,
                      main_valid ? previous : contents,
                      main_valid ? (size_t)bytes : used))
    {
        return 1;
    }
    if (!write_config(argv[2], contents, used))
    {
        return 1;
    }
    print("Wallpaper configuration saved\n");
    return 0;
}

static uint32_t over (
    uint32_t fg, uint32_t bg
)
{
    unsigned a = fg >> 24, inverse = 255 - a;
    uint32_t colour = 0xFF000000;
    for (unsigned shift = 0; shift < 24; shift += 8)
    {
        unsigned blend =
            (((fg >> shift) & 255) * a +
             ((bg >> shift) & 255) * inverse + 127) /
            255;
        colour |= blend << shift;
    }
    return colour;
}

static void paint (
    gfx_surface_t *surface,
    const wallpaper_t *config,
    const image_t *image
)
{
    int w = surface->width, h = surface->height;
    int iw = image->width, ih = image->height;
    int dw = w, dh = h;
    if (config->mode < 2)
    {
        int wider = w * ih >= h * iw;
        if (wider == (config->mode == 0))
        {
            dh = (w * ih + iw - 1) / iw;
        }
        else
        {
            dw = (h * iw + ih - 1) / ih;
        }
    }
    if (config->mode == 3)
    {
        dw = iw;
        dh = ih;
    }
    int left = config->origin ? 0 : (w - dw) / 2;
    int top = config->origin ? 0 : (h - dh) / 2;
    for (int y = 0; y < h; y++)
    {
        uint32_t *row =
            (void *)((uint8_t *)surface->pixels +
                     (size_t)y * surface->width *
                         sizeof(uint32_t));
        int sy = y - top;
        if (config->mode == 3)
        {
            sy = ((sy % dh) + dh) % dh;
        }
        for (int x = 0; x < w; x++)
        {
            int sx = x - left;
            if (config->mode == 3)
            {
                sx = ((sx % dw) + dw) % dw;
            }
            row[x] = config->background;
            if (sx >= 0 && sx < dw && sy >= 0 && sy < dh)
            {
                size_t index = (size_t)sy * ih / dh * iw +
                               (size_t)sx * iw / dw;
                row[x] = over(image->pixels[index],
                              config->background);
            }
        }
    }
    gfx_damage(surface, (gfx_rect_t){0, 0, w, h});
}

int main (
    int argc, char **argv
)
{
    if (argc > 1 && strcmp(argv[1], "--save"))
    {
        return save_config(argc, argv);
    }
    int64_t session = gfx_session(GFX_SESSION_GET);
    if (session <= 0)
    {
        print("Wallpaper needs a Scallop session\n");
        return 1;
    }
    wallpaper_t config;
    image_t image;
    if (!read_config(&config,
                     argc > 1 ? argv[1] : DEFAULT_CONFIG) ||
        !image_load(config.image, &image))
    {
        return 2;
    }
    gfx_display_t mode;
    gfx_surface_t surface;
    if (gfx_display_info(&mode) ||
        gfx_create(&surface, mode.width, mode.height))
    {
        image_release(&image);
        return 3;
    }
    paint(&surface, &config, &image);
    image_release(&image);
    if (gfx_present(&surface) ||
        gfx_publish(GFX_SURFACE_PUBLISH,
                    surface.handle,
                    session) < 0)
    {
        return 3;
    }
    for (;;)
    {
        proc_idle();
    }
}
