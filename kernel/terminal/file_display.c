#include "../include/file_display.h"
#include "../include/clock.h"
#include "../include/keyboard.h"
#include "../include/status.h"
#include "../include/system.h"
#include "../include/terminal.h"

enum
{
    STREAM_BYTES = 4096,
    SAMPLE_BYTES = 512,
    DUMP_BYTES = 16,
    FRAME_INTERVAL_MS = 80
};

_Static_assert(
    STREAM_BYTES >= SAMPLE_BYTES &&
        STREAM_BYTES % DUMP_BYTES == 0,
    "Stream buffer must hold the sample and whole dump rows"
);

typedef struct
{
    int binary, hide_offset, hide_ascii;
} dump_options_t;

static int64_t read_chunk (
    int fd, uint8_t *out, size_t limit
)
{
    size_t used = 0;
    while (used < limit)
    {
        int64_t count =
            sys_read(fd, out + used, limit - used);
        if (count < 0)
        {
            return count;
        }
        if (!count)
        {
            break;
        }
        used += count;
    }
    return used;
}

static int binary_sample (
    const uint8_t *bytes, size_t count
)
{
    size_t controls = 0;
    for (size_t i = 0; i < count; i++)
    {
        unsigned byte = bytes[i];
        if (!byte)
        {
            return 1;
        }
        controls += (byte < 32 && byte != '\n' &&
                     byte != '\r' && byte != '\t') ||
                    byte == 127 || byte >= 254;
    }
    return controls * 16 > count;
}

// Refresh at a bounded cadence, while accepting Escape
// between reads.
static int output_progress (
    uint64_t *next_frame, int at_line_start
)
{
    if (keyboard_check_cancel())
    {
        if (!at_line_start)
        {
            kprintln();
        }
        kprint("Output interrupted\n");
        return 0;
    }
    uint64_t now = clock_ms();
    if (now >= *next_frame)
    {
        render_terminal();
        *next_frame = clock_ms() + FRAME_INTERVAL_MS;
    }
    return 1;
}

int file_cat (
    const char *path
)
{
    int fd = sys_open(path, VFS_READ);
    if (fd < 0)
    {
        return fd;
    }

    uint8_t bytes[STREAM_BYTES];
    clock_init();
    uint64_t next_frame = clock_ms() + FRAME_INTERVAL_MS;
    size_t limit = SAMPLE_BYTES;
    int64_t count = read_chunk(fd, bytes, limit);
    int at_line_start = 1;
    while (count > 0)
    {
        if (binary_sample(bytes, count))
        {
            if (!at_line_start)
            {
                kprintln();
            }
            at_line_start = 1;
            kprint(path);
            kprint(" appears to be a binary file.\n"
                   "Use bd to inspect binary contents.\n");
            count = 0;
            break;
        }

        sys_terminal_write(bytes, count);
        at_line_start = bytes[count - 1] == '\n';
        if ((size_t)count < limit)
        {
            break;
        }
        if (!output_progress(&next_frame, at_line_start))
        {
            at_line_start = 1;
            break;
        }
        limit = sizeof(bytes);
        count = read_chunk(fd, bytes, limit);
    }
    if (!at_line_start)
    {
        kprintln();
    }
    int status = sys_close(fd);
    return count < 0 ? count : status;
}

static size_t format_row (
    char *row,
    const uint8_t *bytes,
    unsigned count,
    uint64_t offset,
    dump_options_t options
)
{
    static const char hex[] = "0123456789abcdef";
    char *out = row;
    if (!options.hide_offset)
    {
        unsigned digits = offset > UINT32_MAX ? 16 : 8;
        for (unsigned n = digits; n; n--)
        {
            *out++ = hex[(offset >> (4 * (n - 1))) & 15];
        }
        *out++ = ':';
        *out++ = ' ';
    }
    for (unsigned i = 0; i < count; i++)
    {
        if (i)
        {
            *out++ = ' ';
        }
        unsigned byte = bytes[i];
        if (options.binary)
        {
            for (unsigned bit = 8; bit; bit--)
            {
                *out++ = '0' + ((byte >> (bit - 1)) & 1);
            }
        }
        else
        {
            *out++ = hex[byte >> 4];
            *out++ = hex[byte & 15];
        }
    }
    if (!options.hide_ascii)
    {
        unsigned padding = 2 + (DUMP_BYTES - count) *
                                   (options.binary ? 9 : 3);
        while (padding--)
        {
            *out++ = ' ';
        }
        for (unsigned i = 0; i < count; i++)
        {
            *out++ = bytes[i] >= 32 && bytes[i] < 127
                         ? bytes[i]
                         : '.';
        }
    }
    *out++ = '\n';
    return out - row;
}

static int dump_file (
    const char *path, dump_options_t options
)
{
    int fd = sys_open(path, VFS_READ);
    if (fd < 0)
    {
        return fd;
    }

    uint8_t bytes[STREAM_BYTES];
    uint64_t offset = 0;
    int64_t count;
    clock_init();
    uint64_t next_frame = clock_ms() + FRAME_INTERVAL_MS;
    while ((count = read_chunk(fd, bytes, sizeof(bytes))) >
           0)
    {
        for (unsigned i = 0; i < count; i += DUMP_BYTES)
        {
            char row[18 + DUMP_BYTES * 10 + 2];
            unsigned length = count - i;
            if (length > DUMP_BYTES)
            {
                length = DUMP_BYTES;
            }
            size_t used = format_row(
                row, bytes + i, length, offset, options
            );
            sys_terminal_write(row, used);
            offset += length;
        }
        if ((size_t)count < sizeof(bytes) ||
            !output_progress(&next_frame, 1))
        {
            break;
        }
    }
    int status = sys_close(fd);
    return count < 0 ? count : status;
}

int file_dump (
    int argc, char *argv[]
)
{
    dump_options_t options = {0};
    char mode = 0;
    int index = 1;
    for (; index < argc && argv[index][0] == '-'; index++)
    {
        const char *option = argv[index] + 1;
        if (!*option)
        {
            goto usage;
        }
        for (; *option; option++)
        {
            switch (*option)
            {
            case 'H':
            case 'B':
                if (mode && mode != *option)
                {
                    goto usage;
                }
                mode = *option;
                break;
            case '1':
                options.hide_offset = 1;
                break;
            case '3':
                options.hide_ascii = 1;
                break;
            case '2':
                kprint(
                    "The data column cannot be omitted.\n"
                );
                goto usage;
            default:
                goto usage;
            }
        }
    }
    if (index != argc - 1)
    {
        goto usage;
    }
    options.binary = mode == 'B';
    return dump_file(argv[index], options);

usage:
    kprint("Usage: bd [-H|-B] [-1] [-3] <file>\n");
    return 0;
}
