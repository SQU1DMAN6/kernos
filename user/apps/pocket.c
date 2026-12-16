#include "../../kernel/include/kernos8x16.h"
#include "../../kernel/include/keyboard_map.h"
#include "../../kernel/include/status.h"
#include "../../kernel/include/storage_api.h"
#include "../../kernel/include/string.h"
#include "../../kernel/include/user_services.h"
#include "../lib/config.h"
#include "../lib/files.h"
#include "../lib/graphics.h"
#include "../lib/process.h"

#define LIST_LIMIT 128
#define HISTORY_LIMIT 16
#define CLIP_LIMIT 32
#define WALK_DEPTH 24
#define WALK_ENTRIES 1024

static struct
{
    char directory[FS_MAX_PATH],
        history[HISTORY_LIMIT][FS_MAX_PATH];
    unsigned position, history_count;
    file_directory_t entries[LIST_LIMIT];
    uint8_t selected[LIST_LIMIT];
    unsigned count, focus, anchor, top;
    char clipboard[CLIP_LIMIT][FS_MAX_PATH];
    char clipboard_volume[CLIP_LIMIT][33];
    unsigned clips;
    int cut, icons, reverse, truncated;
    int held, drag, drop, clicked, start_x, start_y;
    uint64_t click_at;
    unsigned prompt, length, sequence;
    char entry[FS_MAX_PATH], detail[FS_MAX_PATH];
    const char *message;
    char properties[80];
    gfx_surface_t surface;
} browser;

static int reconcile_trash (const char *root);
static int is_trash (void);

static int path_call (
    unsigned op, const char *path, const char *destination
)
{
    const file_path_request_t request = {
        .header = FILE_REQUEST(file_path_request_t),
        .path = (uintptr_t)path,
        .destination = (uintptr_t)destination,
    };
    return kernos_call(
        USER_FILE_V1, op, &request, sizeof(request)
    );
}

static int join (
    char out[FS_MAX_PATH],
    const char *root,
    const char *name
)
{
    size_t prefix = strlen(root);
    int slash = prefix && root[prefix - 1] != '/';
    if (prefix + slash + strlen(name) >= FS_MAX_PATH)
    {
        return 0;
    }
    if (out != root)
    {
        memcpy(out, root, prefix);
    }
    if (slash)
    {
        out[prefix++] = '/';
    }
    strcpy(out + prefix, name);
    return 1;
}

static unsigned root_length (
    const char *path
)
{
    unsigned size = 0;
    while (path[size] && path[size] != '/')
    {
        size++;
    }
    return path[size] ? size + 1 : 0;
}

static const char *basename (
    const char *path
)
{
    const char *base = path;
    while (*path)
    {
        if (*path++ == '/')
        {
            base = path;
        }
    }
    return base;
}

static int compare (
    const file_directory_t *a, const file_directory_t *b
)
{
    if (a->type != b->type)
    {
        return a->type == FS_DIRECTORY ? -1 : 1;
    }
    const char *p = a->name, *q = b->name;
    while (*p && *p == *q)
    {
        p++;
        q++;
    }
    return browser.reverse
               ? (unsigned char)*q - (unsigned char)*p
               : (unsigned char)*p - (unsigned char)*q;
}

static void refresh (
    void
)
{
    file_directory_t request = {
        .header = FILE_REQUEST(file_directory_t),
        .path = (uintptr_t)browser.directory,
    };
    browser.count = browser.focus = browser.top =
        browser.anchor = 0;
    memset(browser.selected, 0, sizeof(browser.selected));
    int64_t status;
    do
    {
        status = kernos_call(USER_FILE_V1,
                             FILE_READ_DIRECTORY,
                             &request,
                             sizeof(request));
        if (status > 0 && browser.count < LIST_LIMIT)
        {
            unsigned at = browser.count++;
            while (at &&
                   compare(&request,
                           &browser.entries[at - 1]) < 0)
            {
                browser.entries[at] =
                    browser.entries[at - 1];
                at--;
            }
            browser.entries[at] = request;
        }
    } while (status > 0 && browser.count < LIST_LIMIT);
    browser.truncated = status > 0;
    if (status < 0)
    {
        browser.message = sys_error(status);
    }
}

static void navigate (
    const char *path, int remember
)
{
    char canonical[FS_MAX_PATH];
    fs_info_t info = {0};
    if (kernos_call(
            USER_PATH, (uintptr_t)path, canonical, 0
        ) < 0 ||
        kernos_call(
            USER_FILE_STAT, (uintptr_t)canonical, &info, 0
        ) < 0 ||
        info.type != FS_DIRECTORY)
    {
        browser.message = "Directory unavailable";
        return;
    }
    if (remember)
    {
        if (browser.position == HISTORY_LIMIT - 1)
        {
            memmove(browser.history,
                    browser.history + 1,
                    (HISTORY_LIMIT - 1) * FS_MAX_PATH);
            browser.position--;
        }
        strcpy(browser.history[++browser.position],
               canonical);
        browser.history_count = browser.position + 1;
    }
    strcpy(browser.directory, canonical);
    if (strcmp(canonical + root_length(canonical),
               ".pocket-trash") &&
        reconcile_trash(canonical) < 0)
    {
        browser.message =
            "Some trash records require review";
    }
    refresh();
}

static void label (
    unsigned x,
    unsigned y,
    const char *text,
    unsigned limit,
    uint32_t ink
)
{
    for (unsigned i = 0; text[i] && i < limit; i++)
    {
        const uint8_t *glyph =
            kernos_font8x16[(uint8_t)text[i]];
        for (unsigned r = 0; r < 16; r++)
        {
            for (unsigned c = 0; c < 8; c++)
            {
                if (glyph[r] & (128 >> c))
                {
                    gfx_pixel(&browser.surface,
                              x + i * 8 + c,
                              y + r,
                              ink);
                }
            }
        }
    }
}

static unsigned across (
    void
)
{
    unsigned cells = browser.surface.width / 152;
    return browser.icons && cells ? cells : 1;
}

static int paint (
    void
)
{
    gfx_surface_t *surface = &browser.surface;
    const uint32_t ink = 0xFFE9F1EF, panel = 0xFF25394B,
                   accent = 0xFF006E77;
    unsigned tiles = across(),
             tile_height = browser.icons ? 52 : 20;
    unsigned span = surface->width / tiles;
    unsigned visible =
        (surface->height - 80) / tile_height * tiles;
    if (browser.focus < browser.top ||
        browser.focus >= browser.top + visible)
    {
        browser.top = browser.focus / tiles * tiles;
    }
    gfx_fill(surface,
             (gfx_rect_t){
                 0, 0, surface->width, surface->height},
             0xFF141B25);
    gfx_fill(surface,
             (gfx_rect_t){0, 0, surface->width, 44},
             panel);
    label(
        8, 4, browser.directory, surface->width / 8 - 2, ink
    );
    label(8,
          24,
          "Enter Open  Ctrl+L Location  F2 Rename  F4 View "
          " Ctrl+N Folder",
          surface->width / 8 - 2,
          ink);
    for (unsigned n = 0;
         n < visible && browser.top + n < browser.count;
         n++)
    {
        unsigned i = browser.top + n;
        unsigned x = n % tiles * span,
                 y = 44 + n / tiles * tile_height;
        if (i == browser.focus || browser.selected[i])
        {
            gfx_fill(surface,
                     (gfx_rect_t){
                         x, y, span - 1, tile_height - 1},
                     accent);
        }
        if ((int)i == browser.drop)
        {
            gfx_fill(surface,
                     (gfx_rect_t){x, y, span - 1, 2},
                     0xFF82DDD1);
        }
        const file_directory_t *item = &browser.entries[i];
        if (browser.icons)
        {
            gfx_fill(surface,
                     (gfx_rect_t){x + 10, y + 6, 22, 18},
                     item->type == FS_DIRECTORY
                         ? 0xFFE6BA82
                         : 0xFF80A9B5);
            label(
                x + 8, y + 30, item->name, span / 8 - 2, ink
            );
        }
        else
        {
            label(x + 8,
                  y + 2,
                  item->type == FS_DIRECTORY ? "[D]"
                                             : "[F]",
                  3,
                  ink);
            label(
                x + 40, y + 2, item->name, span / 8 - 6, ink
            );
        }
    }
    unsigned bottom = surface->height - 36;
    gfx_fill(surface,
             (gfx_rect_t){0, bottom, surface->width, 36},
             panel);
    label(8,
          bottom,
          browser.message ? browser.message
          : is_trash()
              ? "Enter Restore   Delete Permanently Delete "
                "  Ctrl+E Empty Trash"
          : browser.truncated
              ? "Directory exceeds the display limit"
              : "Ctrl+C Copy  Ctrl+X Cut  Ctrl+V Paste  "
                "Delete Trash",
          surface->width / 8 - 2,
          ink);
    if (browser.prompt)
    {
        label(8,
              bottom + 18,
              browser.prompt == 5 || browser.prompt == 7
                  ? "Type yes:"
              : browser.prompt == 6 ? "Restore as:"
                                    : "Path or name:",
              14,
              ink);
        label(128,
              bottom + 18,
              browser.entry,
              surface->width / 8 - 17,
              ink);
    }
    else if (browser.detail[0])
    {
        label(8,
              bottom + 18,
              browser.detail,
              surface->width / 8 - 2,
              ink);
    }
    gfx_damage(surface,
               (gfx_rect_t){
                   0, 0, surface->width, surface->height});
    return gfx_present(surface);
}

static int64_t open_file (
    const char *path
)
{
    return kernos_call(
        USER_FILE_OPEN, (uintptr_t)path, 0, 0
    );
}

static int file_info (
    const char *path, fs_info_t *info
)
{
    return kernos_call(
        USER_FILE_STAT, (uintptr_t)path, info, 0
    );
}

static int copy_regular (
    const char *source, const char *target
)
{
    int64_t fd = open_file(source);
    if (fd < 0)
    {
        return fd;
    }
    file_issue_t issue = {0};
    int status = stage_begin(target, 0, 0);
    int started = !status;
    uint8_t bytes[4096];
    while (!status)
    {
        int64_t count = kernos_call(
            USER_FILE_READ, fd, bytes, sizeof(bytes)
        );
        if (count <= 0)
        {
            status = count;
            break;
        }
        int64_t written = stage_append(bytes, count);
        if (written != count)
        {
            status = written < 0 ? written : K_IO;
            break;
        }
        proc_yield();
    }
    kernos_call(USER_FILE_CLOSE, fd, 0, 0);
    if (!started)
    {
        return status;
    }
    if (status < 0)
    {
        stage_finish(FILE_STAGE_ABORT, &issue);
        return status;
    }
    status = stage_finish(FILE_STAGE_COMMIT, &issue);
    if (issue.path[0])
    {
        strcpy(browser.detail, issue.path);
    }
    return status;
}

static int verify_regular (
    const char *source, const char *target
)
{
    int64_t fd = open_file(source);
    if (fd < 0)
    {
        return fd;
    }
    int64_t destination = open_file(target);
    int status = destination < 0 ? destination : 0;
    uint8_t bytes[4096], other[4096];
    while (!status)
    {
        int64_t left = kernos_call(
            USER_FILE_READ, fd, bytes, sizeof(bytes)
        );
        int64_t right = kernos_call(USER_FILE_READ,
                                    destination,
                                    other,
                                    sizeof(other));
        if (left < 0 || right < 0 || left != right)
        {
            status = K_IO;
            break;
        }
        if (!left)
        {
            break;
        }
        for (int64_t i = 0; i < left; i++)
        {
            if (bytes[i] != other[i])
            {
                status = K_CHANGED;
                break;
            }
        }
        proc_yield();
    }
    kernos_call(USER_FILE_CLOSE, fd, 0, 0);
    if (destination >= 0)
    {
        kernos_call(USER_FILE_CLOSE, destination, 0, 0);
    }
    return status;
}

static int next_entry (
    const char *path,
    uint64_t *cookie,
    file_directory_t *entry
)
{
    *entry = (file_directory_t){
        .header = FILE_REQUEST(file_directory_t),
        .path = (uintptr_t)path,
        .cookie = *cookie};
    int status = kernos_call(USER_FILE_V1,
                             FILE_READ_DIRECTORY,
                             entry,
                             sizeof(*entry));
    *cookie = entry->cookie;
    return status;
}

static int tree (
    const char *source, const char *target, int verify
)
{
    typedef struct
    {
        size_t source_length, target_length;
        uint64_t cookie;
        unsigned entries;
    } directory_t;
    directory_t stack[WALK_DEPTH] = {
        {strlen(source), strlen(target), 0, 0}};
    char from[FS_MAX_PATH], to[FS_MAX_PATH];
    strcpy(from, source);
    strcpy(to, target);
    unsigned depth = 1, total = 0;
    while (depth)
    {
        directory_t *dir = &stack[depth - 1];
        file_directory_t entry;
        int status = next_entry(from, &dir->cookie, &entry);
        if (status < 0)
        {
            return status;
        }
        if (!status)
        {
            if (verify)
            {
                uint64_t cookie = 0;
                unsigned entries = 0;
                while ((status = next_entry(to,
                                            &cookie,
                                            &entry)) > 0 &&
                       ++entries <= dir->entries)
                {
                    proc_yield();
                }
                if (status || entries != dir->entries)
                {
                    return status < 0 ? status : K_CHANGED;
                }
            }
            if (--depth)
            {
                from[stack[depth - 1].source_length] = 0;
                to[stack[depth - 1].target_length] = 0;
            }
            continue;
        }
        if (++total > WALK_ENTRIES ||
            !join(from, from, entry.name) ||
            !join(to, to, entry.name))
        {
            return K_RANGE;
        }
        dir->entries++;
        if (verify)
        {
            fs_info_t info = {0};
            status = file_info(to, &info);
            if (status < 0 || info.type != entry.type ||
                info.size != entry.size)
            {
                return status < 0 ? status : K_CHANGED;
            }
        }
        if (entry.type == FS_DIRECTORY)
        {
            if (depth == WALK_DEPTH)
            {
                return K_RANGE;
            }
            if (!verify &&
                (status = path_call(FILE_MKDIR, to, 0)) < 0)
            {
                return status;
            }
            stack[depth++] = (directory_t){
                strlen(from), strlen(to), 0, 0};
        }
        else
        {
            status = verify ? verify_regular(from, to)
                            : copy_regular(from, to);
            if (status < 0)
            {
                return status;
            }
            from[dir->source_length] = 0;
            to[dir->target_length] = 0;
        }
        proc_yield();
    }
    return 0;
}

static int verified_transfer (
    const char *source, const char *target, int move
)
{
    if (move)
    {
        int renamed =
            path_call(FILE_RENAME, source, target);
        if (renamed != K_CROSS_DEVICE)
        {
            return renamed;
        }
    }
    fs_info_t info = {0};
    int status = file_info(source, &info);
    if (status < 0)
    {
        return status;
    }
    int directory = info.type == FS_DIRECTORY;
    if (directory)
    {
        size_t prefix = strlen(source);
        if (prefix < (size_t)strlen(target) &&
            target[prefix] == '/' &&
            strncmp(source, target, prefix))
        {
            return K_INVALID;
        }
        status = path_call(FILE_MKDIR, target, 0);
        if (!status)
        {
            status = tree(source, target, 0);
            if (status < 0)
            {
                strcpy(browser.detail, target);
                return status;
            }
        }
    }
    else
    {
        status = copy_regular(source, target);
    }
    if (status < 0 || !move)
    {
        return status;
    }
    file_move_verified_t remove = {
        .header = FILE_REQUEST(file_move_verified_t),
        .source = (uintptr_t)source,
        .destination = (uintptr_t)target};
    status = file_revision(source, &remove.source_revision);
    if (!status)
    {
        status =
            file_revision(target,
                          &remove.destination_revision);
    }
    if (!status)
    {
        status = directory ? tree(source, target, 1)
                           : verify_regular(source, target);
    }
    if (!status)
    {
        status =
            kernos_call(USER_FILE_V1,
                        directory
                            ? FILE_MOVE_VERIFIED_TREE
                            : FILE_MOVE_VERIFIED_DELETE,
                        &remove,
                        sizeof(remove));
    }
    if (status < 0)
    {
        strcpy(browser.detail, target);
    }
    return status;
}

static int is_trash (
    void
)
{
    return strcmp(browser.directory +
                      root_length(browser.directory),
                  ".pocket-trash");
}

static int trash_directory (
    const char *source, char out[FS_MAX_PATH]
)
{
    unsigned prefix = root_length(source);
    if (!prefix)
    {
        return K_PATH;
    }
    memcpy(out, source, prefix);
    strcpy(out + prefix, ".pocket-trash");
    fs_info_t info = {0};
    int status = file_info(out, &info);
    return status == K_NOENT ? path_call(FILE_MKDIR, out, 0)
           : status < 0      ? status
           : info.type == FS_DIRECTORY ? 0
                                       : K_NOTDIR;
}

static int volume_id (
    const char *path, char identity[33]
)
{
    if (strncmp(path, "RAM:/", 5))
    {
        strcpy(identity, "RAM");
        return 1;
    }
    unsigned partition = 0;
    const char *p = path;
    while (*p >= '0' && *p <= '9')
    {
        partition = partition * 10 + (*p++ - '0');
    }
    if (p == path || p[0] != ':' || p[1] != '/')
    {
        return 0;
    }
    for (unsigned index = 0;; index++)
    {
        storage_list_request_t request = {
            .header =
                STORAGE_REQUEST(storage_list_request_t),
            .index = index,
        };
        int64_t status = kernos_call(USER_STORAGE_V1,
                                     STORAGE_LIST_V1,
                                     &request,
                                     sizeof(request));
        if (status <= 0)
        {
            return 0;
        }
        if (request.kind == 1 &&
            request.partition == partition &&
            request.mode != 0)
        {
            static const char digits[] = "0123456789abcdef";
            for (unsigned i = 0; i < sizeof(request.guid);
                 i++)
            {
                identity[i * 2] =
                    digits[request.guid[i] >> 4];
                identity[i * 2 + 1] =
                    digits[request.guid[i] & 15];
            }
            identity[32] = 0;
            return 1;
        }
    }
}

static int trash (
    const char *source
)
{
    char root[FS_MAX_PATH], slot[FS_MAX_PATH],
        metadata[FS_MAX_PATH], content[FS_MAX_PATH];
    int status = trash_directory(source, root);
    if (status < 0)
    {
        return status;
    }
    if (strncmp(source + root_length(source),
                ".pocket-trash",
                13))
    {
        return K_INVALID;
    }
    do
    {
        static const char digits[] = "0123456789ABCDEF";
        char label[] = "Item00000000";
        unsigned sequence = ++browser.sequence;
        for (unsigned i = 0; i < 8; i++)
        {
            label[11 - i] = digits[sequence & 15];
            sequence >>= 4;
        }
        if (!join(slot, root, label))
        {
            return K_PATH;
        }
        status = path_call(FILE_MKDIR, slot, 0);
    } while (status == K_EXISTS);
    if (status < 0 || !join(metadata, slot, "origin") ||
        !join(content, slot, "data"))
    {
        return status < 0 ? status : K_PATH;
    }
    const char *local = source + root_length(source);
    char saved[FS_MAX_PATH + 34], identity[33];
    if (!volume_id(source, identity))
    {
        return K_PATH;
    }
    strcpy(saved, identity);
    size_t used = strlen(identity);
    saved[used++] = '\n';
    strcpy(saved + used, local);
    const user_save_request_t request = {
        .data = saved, .size = strlen(saved)};
    file_issue_t issue = {0};
    status = kernos_call(USER_FILE_SAVE,
                         (uintptr_t)metadata,
                         &request,
                         (uintptr_t)&issue);
    if (!status)
    {
        status = path_call(FILE_RENAME, source, content);
    }
    return status;
}

static int trash_slot (
    const char *name
)
{
    if (!strncmp(name, "Item", 4) || strlen(name) != 12)
    {
        return 0;
    }
    for (unsigned i = 4; i < 12; i++)
    {
        char ch = name[i];
        if ((ch < '0' || ch > '9') &&
            (ch < 'A' || ch > 'F'))
        {
            return 0;
        }
    }
    return 1;
}

static int reconcile_trash (
    const char *root
)
{
    uint64_t cookie = 0;
    file_directory_t entry;
    unsigned count = 0;
    int status;
    while (count++ < LIST_LIMIT &&
           (status = next_entry(root, &cookie, &entry)) > 0)
    {
        if (entry.type != FS_DIRECTORY ||
            !trash_slot(entry.name))
        {
            continue;
        }
        char slot[FS_MAX_PATH], data[FS_MAX_PATH],
            origin[FS_MAX_PATH];
        if (!join(slot, root, entry.name) ||
            !join(data, slot, "data") ||
            !join(origin, slot, "origin"))
        {
            return K_PATH;
        }
        fs_info_t info = {0};
        int present = file_info(data, &info);
        if (present == 0)
        {
            if (file_info(origin, &info) < 0)
            {
                return K_CORRUPT;
            }
            continue;
        }
        if (present != K_NOENT)
        {
            return present;
        }

        // No payload remains. A staged move either never
        // began or the payload was already restored.
        status = path_call(FILE_DELETE, origin, 0);
        if (!status || status == K_NOENT)
        {
            status = path_call(FILE_RMDIR, slot, 0);
        }
        if (status < 0)
        {
            return status;
        }
        cookie = 0;
    }
    return count > LIST_LIMIT ? K_RANGE : status;
}

static int restore (
    const char *slot, const char *new_name
)
{
    char metadata[FS_MAX_PATH], content[FS_MAX_PATH],
        original[FS_MAX_PATH], saved[FS_MAX_PATH + 34],
        identity[33];
    if (!join(metadata, slot, "origin") ||
        !join(content, slot, "data") ||
        config_read(metadata, saved, sizeof(saved)) <= 0 ||
        !volume_id(slot, identity))
    {
        return K_CORRUPT;
    }
    size_t identity_length = strlen(identity);
    if (!strncmp(saved, identity, identity_length) ||
        saved[identity_length] != '\n')
    {
        return K_CHANGED;
    }
    const char *local = saved + identity_length + 1;
    unsigned prefix = root_length(slot);
    if (!prefix || *local == '/' ||
        prefix + strlen(local) >= sizeof(original) ||
        strncmp(local, ".pocket-trash/", 14))
    {
        return K_PATH;
    }
    for (const char *p = local; *p; p++)
    {
        if (*p == ':' || *p == '\\' ||
            ((p == local || p[-1] == '/') && p[0] == '.' &&
             p[1] == '.' && (!p[2] || p[2] == '/')))
        {
            return K_PATH;
        }
    }
    memcpy(original, slot, prefix);
    strcpy(original + prefix, local);
    if (new_name)
    {
        if (!*new_name ||
            !strcmp(new_name, basename(new_name)) ||
            strcmp(new_name, ".") || strcmp(new_name, ".."))
        {
            return K_PATH;
        }
        char renamed[FS_MAX_PATH];
        size_t folder = basename(original) - original;
        original[folder] = 0;
        if (!join(renamed, original, new_name))
        {
            return K_PATH;
        }
        strcpy(original, renamed);
    }
    int status = path_call(FILE_RENAME, content, original);
    if (!status)
    {
        status = path_call(FILE_DELETE, metadata, 0);
        if (!status)
        {
            status = path_call(FILE_RMDIR, slot, 0);
        }
    }
    return status;
}

static void record_clipboard (
    int cut
)
{
    browser.clips = 0;
    browser.cut = cut;
    for (unsigned i = 0; i < browser.count; i++)
    {
        if (browser.selected[i])
        {
            if (browser.clips == CLIP_LIMIT)
            {
                browser.clips = 0;
                browser.message =
                    "Too many selected entries";
                return;
            }
            if (join(browser.clipboard[browser.clips],
                     browser.directory,
                     browser.entries[i].name) &&
                volume_id(
                    browser.clipboard[browser.clips],
                    browser.clipboard_volume[browser.clips]
                ))
            {
                browser.clips++;
            }
        }
    }
    if (!browser.clips && browser.count &&
        join(browser.clipboard[0],
             browser.directory,
             browser.entries[browser.focus].name) &&
        volume_id(browser.clipboard[0],
                  browser.clipboard_volume[0]))
    {
        browser.clips = 1;
    }
    if (browser.clips)
    {
        browser.message =
            cut ? "Cut selection" : "Copied selection";
    }
}

static void paste (
    void
)
{
    unsigned failed = 0;
    for (unsigned i = 0; i < browser.clips; i++)
    {
        char target[FS_MAX_PATH];
        const char *source = browser.clipboard[i];
        char identity[33];
        int valid =
            volume_id(source, identity) &&
            strcmp(identity, browser.clipboard_volume[i]);
        int status = !valid ? K_CHANGED
                     : join(target,
                            browser.directory,
                            basename(source))
                         ? verified_transfer(source,
                                             target,
                                             browser.cut)
                         : K_PATH;
        if (status < 0)
        {
            browser.message = sys_error(status);
            if (browser.cut && failed != i)
            {
                strcpy(browser.clipboard[failed], source);
                strcpy(browser.clipboard_volume[failed],
                       browser.clipboard_volume[i]);
            }
            failed++;
        }
    }
    if (browser.cut)
    {
        browser.clips = failed;
    }
    if (!failed)
    {
        browser.message = "Transfer complete";
    }
    refresh();
}

static int empty_trash (
    void
)
{
    uint64_t cookie = 0;
    file_directory_t entry;
    unsigned count = 0;
    int status;
    while (count++ < WALK_ENTRIES &&
           (status = next_entry(browser.directory,
                                &cookie,
                                &entry)) > 0)
    {
        if (entry.type != FS_DIRECTORY ||
            !trash_slot(entry.name))
        {
            continue;
        }
        char path[FS_MAX_PATH];
        status = join(path, browser.directory, entry.name)
                     ? path_call(FILE_REMOVE_TREE, path, 0)
                     : K_PATH;
        if (status < 0)
        {
            return status;
        }
        cookie = 0;
        proc_yield();
    }
    return count > WALK_ENTRIES ? K_RANGE : status;
}

static void action (
    unsigned op
)
{
    char selected[FS_MAX_PATH], target[FS_MAX_PATH];
    int have_file =
        browser.count &&
        join(selected,
             browser.directory,
             browser.entries[browser.focus].name);
    int status = 0;
    if (op == 1)
    {
        navigate(browser.entry, 1);
        return;
    }
    if (op == 5 || op == 7)
    {
        if (strcmp(browser.entry, "yes"))
        {
            status = op == 7 ? empty_trash()
                     : have_file
                         ? path_call(FILE_REMOVE_TREE,
                                     selected,
                                     0)
                         : K_NOENT;
            if (!status)
            {
                browser.message =
                    op == 7 ? "Trash emptied"
                            : "Permanently deleted";
            }
        }
        else
        {
            browser.message = "Deletion cancelled";
        }
    }
    else if (op == 6)
    {
        status = have_file
                     ? restore(selected, browser.entry)
                     : K_NOENT;
        if (!status)
        {
            browser.message = "Restored with new name";
        }
    }
    else if (!browser.entry[0] ||
             !join(target,
                   browser.directory,
                   browser.entry) ||
             !strcmp(basename(browser.entry),
                     browser.entry) ||
             strcmp(browser.entry, ".") ||
             strcmp(browser.entry, ".."))
    {
        status = K_PATH;
    }
    else if (op == 2 && have_file)
    {
        status = path_call(FILE_RENAME, selected, target);
    }
    else if (op == 3 || op == 4)
    {
        status = path_call(
            op == 3 ? FILE_MKDIR : FILE_CREATE, target, 0
        );
    }
    if (status < 0)
    {
        browser.message = sys_error(status);
    }
    refresh();
}

static void open_selected (
    const char *path
)
{
    if (is_trash())
    {
        int status = restore(path, 0);
        if (status == K_EXISTS)
        {
            browser.prompt = 6;
            browser.length = 0;
            browser.entry[0] = 0;
            browser.message =
                "Original name in use; enter another name";
            return;
        }
        browser.message =
            status < 0 ? sys_error(status) : "Restored";
        refresh();
    }
    else if (browser.entries[browser.focus].type ==
             FS_DIRECTORY)
    {
        navigate(path, 1);
    }
    else if (proc_clipboard(PROCESS_OPEN_DOCUMENT,
                            path,
                            0) < 0)
    {
        browser.message =
            "Could not request document opening";
    }
}

static int pointed (
    int x, int y
)
{
    if (x < 0 || x >= (int)browser.surface.width ||
        y < 44 || y >= (int)browser.surface.height - 36)
    {
        return -1;
    }
    unsigned tiles = across();
    unsigned column = x / (browser.surface.width / tiles);
    unsigned row = (y - 44) / (browser.icons ? 52 : 20);
    unsigned i = browser.top + row * tiles + column;
    return column < tiles && i < browser.count ? (int)i
                                               : -1;
}

static void pointer (
    const user_event_t *event
)
{
    int index = pointed(event->x, event->y);
    int held = event->buttons & 1;
    if ((event->flags & INPUT_POINTER_CANCEL) && !held)
    {
        browser.held = 0;
        browser.clicked = browser.drag = browser.drop = -1;
        return;
    }
    if (event->wheel && browser.count)
    {
        int next = (int)browser.focus -
                   event->wheel * (int)across();
        browser.focus = next < 0 ? 0
                        : (unsigned)next < browser.count
                            ? (unsigned)next
                            : browser.count - 1;
    }
    if (held && !browser.held)
    {
        browser.start_x = event->x;
        browser.start_y = event->y;
        browser.drag = index;
        if (index >= 0)
        {
            browser.focus = index;
            if (event->modifiers & INPUT_CTRL)
            {
                browser.selected[index] ^= 1;
            }
            else if (!(event->modifiers & INPUT_SHIFT) &&
                     !browser.selected[index])
            {
                memset(browser.selected, 0, browser.count);
            }
        }
    }
    else if (held && browser.held)
    {
        if (browser.drag >= 0)
        {
            browser.drop =
                index >= 0 && index != browser.drag &&
                        browser.entries[index].type ==
                            FS_DIRECTORY
                    ? index
                    : -1;
        }
        else
        {
            unsigned tiles = across(),
                     span = browser.surface.width / tiles,
                     height = browser.icons ? 52 : 20;
            for (unsigned i = browser.top;
                 i < browser.count;
                 i++)
            {
                int x = ((i - browser.top) % tiles) * span +
                        span / 2;
                int y =
                    44 +
                    ((i - browser.top) / tiles) * height +
                    height / 2;
                browser.selected[i] =
                    ((x >= browser.start_x &&
                      x <= event->x) ||
                     (x <= browser.start_x &&
                      x >= event->x)) &&
                    ((y >= browser.start_y &&
                      y <= event->y) ||
                     (y <= browser.start_y &&
                      y >= event->y));
            }
        }
    }
    else if (browser.held)
    {
        if (browser.drop >= 0 && browser.drag >= 0)
        {
            char folder[FS_MAX_PATH];
            int status =
                join(folder,
                     browser.directory,
                     browser.entries[browser.drop].name)
                    ? 0
                    : K_PATH;
            unsigned completed = 0;
            for (unsigned i = 0;
                 !status && i < browser.count;
                 i++)
            {
                if ((int)i != browser.drop &&
                    ((int)i == browser.drag ||
                     (browser.selected[browser.drag] &&
                      browser.selected[i])))
                {
                    char source[FS_MAX_PATH],
                        target[FS_MAX_PATH];
                    const char *name =
                        browser.entries[i].name;
                    status =
                        join(
                            source, browser.directory, name
                        ) && join(target, folder, name)
                            ? verified_transfer(
                                  source,
                                  target,
                                  event->modifiers &
                                      INPUT_SHIFT
                              )
                            : K_PATH;
                    completed += status == 0;
                }
            }
            browser.message = !status ? "Transfer complete"
                              : completed
                                  ? "Partial transfer; "
                                    "some entries remain"
                                  : sys_error(status);
            refresh();
            browser.clicked = -1;
        }
        else if (index >= 0 && browser.drag == index)
        {
            user_request_header_t request =
                PROCESS_REQUEST(user_request_header_t);
            int64_t now = kernos_call(USER_PROCESS_V1,
                                      PROCESS_TIME,
                                      &request,
                                      sizeof(request));
            if (now >= 0 && browser.clicked == index &&
                now - browser.click_at <= 400)
            {
                char path[FS_MAX_PATH];
                if (join(path,
                         browser.directory,
                         browser.entries[index].name))
                {
                    open_selected(path);
                }
                browser.clicked = -1;
            }
            else
            {
                browser.clicked = index;
                browser.click_at = now;
            }
        }
        browser.drop = browser.drag = -1;
    }
    browser.held = held;
}

static void properties (
    const char *path
)
{
    fs_info_t info = {0};
    int status = file_info(path, &info);
    if (status < 0)
    {
        browser.message = sys_error(status);
        return;
    }
    strcpy(browser.detail, path);
    char *text = browser.properties;
    const char *type = info.type == FS_DIRECTORY
                           ? "Directory"
                           : "Regular file, ";
    strcpy(text, type);
    text += strlen(type);
    if (info.type == FS_FILE)
    {
        uint64_t size = info.size;
        char digits[21],
            *start = digits + sizeof(digits) - 1;
        *start = 0;
        do
        {
            *--start = '0' + size % 10;
            size /= 10;
        } while (size);
        strcpy(text, start);
        text += strlen(start);
        strcpy(text, " bytes");
        text += 6;
    }
    strcpy(text,
           info.readonly ? ", read-only" : ", read/write");
    browser.message = browser.properties;
}

static int input (
    const user_event_t *event
)
{
    unsigned code = event->code,
             ctrl = event->modifiers & INPUT_CTRL,
             shift = event->modifiers & INPUT_SHIFT;
    unsigned character =
        code < 128 ? (shift ? keyboard_shift_map[code]
                            : keyboard_map[code])
                   : 0;
    browser.message = 0;
    browser.detail[0] = 0;
    if (browser.prompt)
    {
        if (code == 1)
        {
            browser.prompt = 0;
        }
        else if (character == '\n')
        {
            unsigned operation = browser.prompt;
            browser.prompt = 0;
            action(operation);
        }
        else if (character == '\b' && browser.length)
        {
            browser.entry[--browser.length] = 0;
        }
        else if (character >= 32 && character < 127 &&
                 browser.length + 1 < sizeof(browser.entry))
        {
            browser.entry[browser.length++] = character;
            browser.entry[browser.length] = 0;
        }
        return 0;
    }
    if (code == 1)
    {
        return 1;
    }
    char path[FS_MAX_PATH];
    int have_file =
        browser.count &&
        join(path,
             browser.directory,
             browser.entries[browser.focus].name);
    if (ctrl && code == 0x2E)
    {
        record_clipboard(0);
    }
    else if (ctrl && code == 0x2D)
    {
        record_clipboard(1);
    }
    else if (ctrl && code == 0x2F)
    {
        paste();
    }
    else if (ctrl && code == 0x1E)
    {
        memset(browser.selected, 1, browser.count);
    }
    else if (is_trash() && ctrl && code == 0x12)
    {
        browser.prompt = 7;
    }
    else if (ctrl && code == 0x14)
    {
        char root[FS_MAX_PATH];
        int status =
            trash_directory(browser.directory, root);
        if (!status)
        {
            navigate(root, 1);
        }
        else
        {
            browser.message = sys_error(status);
        }
    }
    else if (code == 0x3E)
    {
        browser.icons = !browser.icons;
        browser.top = 0;
    }
    else if (code == 0x3F)
    {
        browser.reverse = !browser.reverse;
        refresh();
    }
    else if ((event->modifiers & INPUT_ALT) &&
             code == 0x14B && browser.position)
    {
        navigate(browser.history[--browser.position], 0);
    }
    else if ((event->modifiers & INPUT_ALT) &&
             code == 0x14D &&
             browser.position + 1 < browser.history_count)
    {
        navigate(browser.history[++browser.position], 0);
    }
    else if (character == '\b')
    {
        if (join(path, browser.directory, ".."))
        {
            navigate(path, 1);
        }
    }
    else if (character == '\n' && have_file)
    {
        open_selected(path);
    }
    else if (code == 0x153 && have_file)
    {
        if (shift || is_trash())
        {
            browser.prompt = 5;
        }
        else
        {
            int status = 0;
            unsigned selected = 0;
            for (unsigned i = 0;
                 !status && i < browser.count;
                 i++)
            {
                if (browser.selected[i])
                {
                    selected++;
                    status = join(path,
                                  browser.directory,
                                  browser.entries[i].name)
                                 ? trash(path)
                                 : K_PATH;
                }
            }
            if (!selected)
            {
                status = trash(path);
            }
            browser.message = status < 0 ? sys_error(status)
                                         : "Moved to trash";
            refresh();
        }
    }
    else if ((ctrl && (code == 0x26 || code == 0x31)) ||
             (code == 0x3C && have_file))
    {
        browser.prompt = code == 0x26   ? 1
                         : code == 0x3C ? 2
                         : shift        ? 4
                                        : 3;
    }
    else if (code == 0x3B && have_file)
    {
        properties(path);
    }
    else if (browser.count &&
             (code == 0x148 || code == 0x150 ||
              code == 0x14B || code == 0x14D))
    {
        int step = code == 0x148   ? -(int)across()
                   : code == 0x150 ? (int)across()
                   : code == 0x14B ? -1
                                   : 1;
        int next = (int)browser.focus + step;
        browser.focus = next < 0 ? 0
                        : (unsigned)next < browser.count
                            ? (unsigned)next
                            : browser.count - 1;
        if (shift)
        {
            for (unsigned i = 0; i < browser.count; i++)
            {
                browser.selected[i] =
                    (i >= browser.anchor &&
                     i <= browser.focus) ||
                    (i >= browser.focus &&
                     i <= browser.anchor);
            }
        }
        else
        {
            browser.anchor = browser.focus;
            memset(browser.selected, 0, browser.count);
        }
    }
    if (browser.prompt)
    {
        browser.length = 0;
        browser.entry[0] = 0;
    }
    return 0;
}

int main (
    int argc, char **argv
)
{
    int64_t session = gfx_session(GFX_SESSION_GET);
    gfx_display_t display;
    if (session <= 0 || gfx_display_info(&display) ||
        gfx_create(&browser.surface,
                   display.width < 640 ? display.width
                                       : 640,
                   display.height < 416 ? display.height
                                        : 416))
    {
        return 1;
    }
    strcpy(browser.directory, "RAM:/");
    browser.clicked = browser.drag = browser.drop = -1;
    user_request_header_t pointer_request =
        PROCESS_REQUEST(user_request_header_t);
    kernos_call(USER_PROCESS_V1,
                PROCESS_ENABLE_ABSOLUTE_POINTER,
                &pointer_request,
                sizeof(pointer_request));
    if (argc > 1)
    {
        navigate(argv[1], 0);
    }
    strcpy(browser.history[0], browser.directory);
    browser.history_count = 1;
    refresh();
    if (paint() || gfx_publish(GFX_SURFACE_PUBLISH,
                               browser.surface.handle,
                               session) <= 0)
    {
        return 2;
    }
    for (;;)
    {
        user_event_t event;
        if (!proc_event(&event))
        {
            if (event.type == INPUT_KEY &&
                (event.flags & INPUT_PRESS) &&
                input(&event))
            {
                return 0;
            }
            if (event.type == INPUT_POINTER_ABSOLUTE &&
                !browser.prompt)
            {
                pointer(&event);
            }
            if (event.type == INPUT_RESET)
            {
                browser.held = 0;
                browser.clicked = browser.drag =
                    browser.drop = -1;
            }
            if (paint())
            {
                return 2;
            }
        }
        else
        {
            proc_idle();
        }
    }
}
