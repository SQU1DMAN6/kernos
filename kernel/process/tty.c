#include "tty.h"
#include "../include/memory.h"
#include "../include/status.h"
#include "../include/string.h"
#include "../include/tty_api.h"
#include "../include/user_services.h"
#include "io.h"

#define TTY_LIMIT 16
#define TTY_PER_OWNER 8
#define INPUT_LIMIT 512
#define OUTPUT_LIMIT 16384
#define TRANSFER_LIMIT 4096

struct tty
{
    uint64_t owner, child, id, revision;
    unsigned columns, rows, grid_columns, grid_rows;
    unsigned in_read, in_write, out_read, out_write;
    int resize_enabled, resize_pending, cursor_visible;
    terminal_cursor_t cursor;
    char *cells;
    uint16_t input[INPUT_LIMIT];
    uint8_t output[OUTPUT_LIMIT];
};

static tty_t terminals[TTY_LIMIT];
static uint64_t next_id = 1;

static tty_t *owned (
    uint64_t owner, uint64_t id
)
{
    for (unsigned i = 0; i < TTY_LIMIT; i++)
    {
        if (terminals[i].owner == owner &&
            terminals[i].id == id)
        {
            return &terminals[i];
        }
    }
    return 0;
}

static void clear_grid (
    tty_t *tty
)
{
    kfree(tty->cells);
    tty->cells = 0;
    tty->cursor_visible = 0;
    tty->resize_pending = 0;
}

tty_t *tty_prepare_child (
    uint64_t owner, uint64_t handle
)
{
    tty_t *tty = owned(owner, handle);
    return tty && !tty->child &&
                   tty->out_read == tty->out_write
               ? tty
               : 0;
}

void tty_attach (
    tty_t *tty, uint64_t child
)
{
    tty->child = child;
    tty->in_read = tty->in_write = 0;
    tty->resize_enabled = 0;
}

void tty_task_exit (
    uint64_t pid
)
{
    for (unsigned i = 0; i < TTY_LIMIT; i++)
    {
        tty_t *tty = &terminals[i];
        if (tty->owner == pid)
        {
            clear_grid(tty);
            tty->owner = 0;
        }
        else if (tty->owner && tty->child == pid)
        {
            clear_grid(tty);
            tty->child = 0;
            tty->revision++;
        }
    }
}

int64_t tty_write (
    tty_t *tty, const void *bytes, size_t count
)
{
    if (!tty->owner)
    {
        return K_IO;
    }
    size_t room =
        OUTPUT_LIMIT - (tty->out_write - tty->out_read);
    if (count > room)
    {
        count = room;
    }
    const uint8_t *input = bytes;
    for (size_t i = 0; i < count; i++)
    {
        tty->output[tty->out_write++ % OUTPUT_LIMIT] =
            input[i];
    }
    return count ? (int64_t)count : K_AGAIN;
}

int64_t tty_read (
    tty_t *tty, void *bytes, size_t count
)
{
    if (!tty->owner)
    {
        return K_IO;
    }
    size_t used = 0;
    uint8_t *out = bytes;
    while (used < count && tty->in_read != tty->in_write)
    {
        uint16_t key =
            tty->input[tty->in_read++ % INPUT_LIMIT];
        if (key < 128)
        {
            out[used++] = key;
        }
    }
    return used ? (int64_t)used : K_AGAIN;
}

static int valid_grid (
    unsigned columns, unsigned rows
)
{
    return columns && columns <= TERMINAL_COLUMNS_LIMIT &&
           rows && rows <= TERMINAL_ROWS_LIMIT;
}

static int set_grid (
    tty_t *tty, unsigned columns, unsigned rows
)
{
    char *cells = kmalloc((size_t)columns * rows);
    if (!cells)
    {
        return K_NOMEM;
    }
    memset(cells, ' ', (size_t)columns * rows);
    kfree(tty->cells);
    tty->cells = cells;
    tty->grid_columns = columns;
    tty->grid_rows = rows;
    tty->cursor_visible = 0;
    return 0;
}

static int64_t controls (
    uint64_t owner,
    uint64_t op,
    const tty_control_t *request
)
{
    if (op == TTY_CREATE)
    {
        if (request->handle ||
            !valid_grid(request->columns, request->rows))
        {
            return K_INVALID;
        }
        unsigned count = 0;
        tty_t *free = 0;
        for (unsigned i = 0; i < TTY_LIMIT; i++)
        {
            if (terminals[i].owner == owner)
            {
                count++;
            }
            if (!free && !terminals[i].owner)
            {
                free = &terminals[i];
            }
        }
        if (!free || count >= TTY_PER_OWNER ||
            next_id > INT64_MAX)
        {
            return K_NOSPACE;
        }
        // Indices start empty. Unused bytes are never
        // returned.
        memset(free, 0, offsetof(tty_t, input));
        free->owner = owner;
        free->id = next_id++;
        free->revision = 1;
        free->columns = request->columns;
        free->rows = request->rows;
        return free->id;
    }
    tty_t *tty = owned(owner, request->handle);
    if (!tty)
    {
        return K_NOENT;
    }
    if (op == TTY_CLOSE)
    {
        if (request->rows || request->columns)
        {
            return K_INVALID;
        }
        if (tty->child)
        {
            return K_BUSY;
        }
        clear_grid(tty);
        tty->owner = 0;
        return 0;
    }
    if (!valid_grid(request->columns, request->rows))
    {
        return K_INVALID;
    }
    if (request->columns == tty->columns &&
        request->rows == tty->rows)
    {
        return 0;
    }
    if (tty->cells && tty->resize_enabled)
    {
        int status =
            set_grid(tty, request->columns, request->rows);
        if (status < 0)
        {
            return status;
        }
        tty->resize_pending = 1;
    }
    tty->columns = request->columns;
    tty->rows = request->rows;
    tty->revision++;
    return 0;
}

static int64_t transfer (
    const vm_space_t *space,
    tty_t *tty,
    uint64_t op,
    const tty_buffer_t *request
)
{
    int writing = op == TTY_SEND_KEYS;
    size_t bytes = (size_t)request->count *
                   (writing ? sizeof(uint16_t) : 1);
    if (request->reserved || bytes > TRANSFER_LIMIT ||
        (writing && (request->address & 1)) ||
        !user_buffer(space,
                     request->address,
                     bytes,
                     writing ? 0 : VM_USER_WRITE))
    {
        return K_RANGE;
    }
    if (!bytes)
    {
        return 0;
    }
    unsigned count = request->count;
    if (writing)
    {
        if (!tty->child)
        {
            return K_NOENT;
        }
        unsigned room =
            INPUT_LIMIT - (tty->in_write - tty->in_read);
        if (count > room)
        {
            return K_AGAIN;
        }
        const uint16_t *keys =
            (const void *)request->address;
        for (unsigned i = 0; i < count; i++)
        {
            uint16_t key = keys[i];
            if (key >= 128 && (key < TERM_KEY_LEFT ||
                               key >= TERM_KEY_RESIZE))
            {
                return K_INVALID;
            }
        }
        for (unsigned i = 0; i < count; i++)
        {
            tty->input[tty->in_write++ % INPUT_LIMIT] =
                keys[i];
        }
    }
    else
    {
        unsigned pending = tty->out_write - tty->out_read;
        if (count > pending)
        {
            count = pending;
        }
        uint8_t *bytes_out = (void *)request->address;
        for (unsigned i = 0; i < count; i++)
        {
            bytes_out[i] =
                tty->output[tty->out_read++ % OUTPUT_LIMIT];
        }
    }
    return count ? (int64_t)count : K_AGAIN;
}

static int64_t snapshot (
    const vm_space_t *space,
    tty_t *tty,
    tty_snapshot_t *request
)
{
    if (request->reserved)
    {
        return K_INVALID;
    }
    if (request->revision == tty->revision)
    {
        return K_AGAIN;
    }
    size_t cells = tty->cells ? (size_t)tty->grid_columns *
                                    tty->grid_rows
                              : 0;
    if (cells > request->capacity ||
        !user_buffer(
            space, request->address, cells, VM_USER_WRITE
        ))
    {
        return K_RANGE;
    }
    if (cells)
    {
        memcpy((void *)request->address, tty->cells, cells);
    }
    request->revision = tty->revision;
    request->columns =
        cells ? tty->grid_columns : tty->columns;
    request->rows = cells ? tty->grid_rows : tty->rows;
    request->alternate = !!cells;
    request->cursor_visible = tty->cursor_visible;
    request->cursor_column = tty->cursor.column;
    request->cursor_row = tty->cursor.row;
    return cells;
}

int64_t tty_call (
    const vm_space_t *space,
    uint64_t pid,
    tty_t *attached,
    uint64_t op,
    uintptr_t address,
    size_t size
)
{
    switch (op)
    {
    case TTY_CREATE:
    case TTY_CLOSE:
    case TTY_RESIZE:
    case TTY_ENABLE_RESIZE:
    {
        tty_control_t request;
        int status = user_request(space,
                                  address,
                                  size,
                                  &request,
                                  sizeof(request),
                                  TTY_API_VERSION,
                                  0);
        if (status < 0)
        {
            return status;
        }
        if (op == TTY_ENABLE_RESIZE)
        {
            if (!attached || !attached->owner ||
                request.handle || request.rows ||
                request.columns)
            {
                return K_INVALID;
            }
            attached->resize_enabled = 1;
            return 0;
        }
        return controls(pid, op, &request);
    }
    case TTY_SEND_KEYS:
    case TTY_DRAIN:
    {
        tty_buffer_t request;
        int status = user_request(space,
                                  address,
                                  size,
                                  &request,
                                  sizeof(request),
                                  TTY_API_VERSION,
                                  0);
        if (status < 0)
        {
            return status;
        }
        tty_t *tty = owned(pid, request.handle);
        return tty ? transfer(space, tty, op, &request)
                   : K_NOENT;
    }
    case TTY_SNAPSHOT:
    {
        tty_snapshot_t request;
        int status = user_request(space,
                                  address,
                                  size,
                                  &request,
                                  sizeof(request),
                                  TTY_API_VERSION,
                                  VM_USER_WRITE);
        if (status < 0)
        {
            return status;
        }
        tty_t *tty = owned(pid, request.handle);
        if (!tty)
        {
            return K_NOENT;
        }
        int64_t cells = snapshot(space, tty, &request);
        if (cells >= 0)
        {
            memcpy((void *)address,
                   &request,
                   sizeof(request));
        }
        return cells;
    }
    default:
        return K_INVALID;
    }
}

int64_t tty_legacy (
    tty_t *tty,
    const vm_space_t *space,
    uint64_t call,
    uintptr_t a,
    uintptr_t b,
    uintptr_t c
)
{
    if (!tty->owner)
    {
        return K_IO;
    }
    switch (call)
    {
    case USER_TERMINAL_STATE:
    {
        terminal_state_t state = {
            .columns = tty->cells ? tty->grid_columns
                                  : tty->columns,
            .rows = tty->cells ? tty->grid_rows : tty->rows,
        };
        if (!user_buffer(
                space, a, sizeof(state), VM_USER_WRITE
            ))
        {
            return K_RANGE;
        }
        memcpy((void *)a, &state, sizeof(state));
        return 0;
    }
    case USER_TERMINAL_ALTERNATE:
        if (a > 1)
        {
            return K_INVALID;
        }
        if (!!a == !!tty->cells)
        {
            return 0;
        }
        if (a)
        {
            int status =
                set_grid(tty, tty->columns, tty->rows);
            if (status < 0)
            {
                return status;
            }
        }
        else
        {
            clear_grid(tty);
        }
        tty->revision++;
        return 0;
    case USER_TERMINAL_PRESENT:
    {
        size_t cells =
            (size_t)tty->grid_columns * tty->grid_rows;
        if (!tty->cells || b != cells ||
            !user_buffer(space, a, cells, 0) ||
            (c && !user_buffer(
                      space, c, sizeof(tty->cursor), 0
                  )))
        {
            return K_RANGE;
        }
        tty->cursor_visible = 0;
        if (c)
        {
            memcpy(&tty->cursor,
                   (const void *)c,
                   sizeof(tty->cursor));
            tty->cursor_visible =
                tty->cursor.column < tty->grid_columns &&
                tty->cursor.row < tty->grid_rows;
        }
        memcpy(tty->cells, (const void *)a, cells);
        tty->revision++;
        return 0;
    }
    case USER_TERMINAL_KEY:
        if (!tty->cells)
        {
            return K_INVALID;
        }
        if (tty->resize_pending)
        {
            tty->resize_pending = 0;
            return TERM_KEY_RESIZE;
        }
        return tty->in_read == tty->in_write
                   ? K_AGAIN
                   : tty->input[tty->in_read++ %
                                INPUT_LIMIT];
    default:
        return K_INVALID;
    }
}
