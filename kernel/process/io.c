#include "io.h"
#include "../include/exec_path.h"
#include "../include/file_api.h"
#include "../include/status.h"
#include "../include/string.h"
#include "../include/terminal.h"
#include "../include/user_services.h"

#define FILE_HANDLE_BASE 3
#define SAVE_LIMIT (128 * 1024)

int user_buffer (
    const vm_space_t *space,
    uintptr_t address,
    size_t size,
    unsigned flags
)
{
    if (!size)
    {
        return 1;
    }
    if (address < VM_USER_BASE ||
        address >= VM_USER_LIMIT ||
        size > VM_USER_LIMIT - address)
    {
        return 0;
    }
    uintptr_t end = address + size;
    for (uintptr_t page = address & ~(PAGE_SIZE - 1);
         page < end;
         page += PAGE_SIZE)
    {
        if (!vm_user_translate(space, page, flags))
        {
            return 0;
        }
    }
    return 1;
}

int user_request (
    const vm_space_t *space,
    uintptr_t address,
    size_t size,
    void *request,
    size_t expected,
    unsigned version,
    unsigned permissions
)
{
    if (size != expected)
    {
        return K_INVALID;
    }
    if (!user_buffer(space, address, size, permissions))
    {
        return K_RANGE;
    }
    memcpy(request, (const void *)address, size);
    const user_request_header_t *header = request;
    if (header->size != size || header->flags)
    {
        return K_INVALID;
    }
    return header->version == version ? 0 : K_UNSUPPORTED;
}

int user_copy_path (
    const vm_space_t *space,
    uintptr_t address,
    char path[FS_MAX_PATH]
)
{
    for (size_t used = 0; used < FS_MAX_PATH;)
    {
        if (!vm_user_translate(space, address + used, 0))
        {
            return K_RANGE;
        }
        const char *page = (const char *)(address + used);
        size_t limit = PAGE_SIZE -
                       ((address + used) & (PAGE_SIZE - 1));
        for (size_t i = 0; i < limit && used < FS_MAX_PATH;
             i++)
        {
            path[used++] = page[i];
            if (!page[i])
            {
                return 0;
            }
        }
    }
    return K_PATH;
}

static int *file_slot (
    user_io_t *io, uint64_t handle
)
{
    if (handle < FILE_HANDLE_BASE ||
        handle - FILE_HANDLE_BASE >=
            sizeof(io->files) / sizeof(*io->files))
    {
        return 0;
    }
    int *slot = &io->files[handle - FILE_HANDLE_BASE];
    return *slot ? slot : 0;
}

static int open_file (
    user_io_t *io, const char *path
)
{
    for (unsigned i = 0;
         i < sizeof(io->files) / sizeof(*io->files);
         i++)
    {
        if (!io->files[i])
        {
            int fd = sys_open(path, VFS_READ);
            if (fd < 0)
            {
                return fd;
            }
            io->files[i] = fd + 1;
            return FILE_HANDLE_BASE + i;
        }
    }
    return K_NOSPACE;
}

static int save_file (
    const vm_space_t *space,
    const char *path,
    uintptr_t request,
    uintptr_t issue_address
)
{
    user_save_request_t input;
    file_issue_t issue = {0};
    if (!user_buffer(space, request, sizeof(input), 0) ||
        !user_buffer(space,
                     issue_address,
                     sizeof(issue),
                     VM_USER_WRITE))
    {
        return K_RANGE;
    }
    memcpy(&input, (const void *)request, sizeof(input));
    if (input.replace > 1 || input.size > SAVE_LIMIT ||
        !user_buffer(
            space, (uintptr_t)input.data, input.size, 0
        ))
    {
        return K_RANGE;
    }
    char canonical[FS_MAX_PATH];
    int status = sys_path(path, canonical, 1);
    if (!status)
    {
        status = file_save(canonical,
                           input.data,
                           input.size,
                           input.replace,
                           &issue);
    }
    memcpy((void *)issue_address, &issue, sizeof(issue));
    return status;
}

static int64_t file_call (
    user_io_t *io,
    const vm_space_t *space,
    uint64_t call,
    uintptr_t a,
    uintptr_t b,
    uintptr_t c
)
{
    if (call == USER_FILE_READ || call == USER_FILE_CLOSE)
    {
        int *slot = file_slot(io, a);
        if (!slot)
        {
            return K_INVALID;
        }
        if (call == USER_FILE_CLOSE)
        {
            int status = sys_close(*slot - 1);
            *slot = 0;
            return status;
        }
        if (!user_buffer(space, b, c, VM_USER_WRITE))
        {
            return K_RANGE;
        }
        return sys_read(*slot - 1,
                        (void *)b,
                        c < PAGE_SIZE ? c : PAGE_SIZE);
    }
    char path[FS_MAX_PATH];
    int status = user_copy_path(space, a, path);
    if (status < 0)
    {
        return status;
    }
    switch (call)
    {
    case USER_FILE_OPEN:
        return open_file(io, path);
    case USER_FILE_STAT:
    {
        fs_info_t info = {0};
        if (!user_buffer(
                space, b, sizeof(info), VM_USER_WRITE
            ))
        {
            return K_RANGE;
        }
        status = sys_stat(path, &info);
        if (!status)
        {
            memcpy((void *)b, &info, sizeof(info));
        }
        return status;
    }
    case USER_PATH:
    {
        char resolved[FS_MAX_PATH];
        if (c > 1 || !user_buffer(space,
                                  b,
                                  sizeof(resolved),
                                  VM_USER_WRITE))
        {
            return K_RANGE;
        }
        status = sys_path(path, resolved, c);
        if (!status)
        {
            memcpy((void *)b,
                   resolved,
                   strlen(resolved) + 1);
        }
        return status;
    }
    case USER_FILE_SAVE:
        return save_file(space, path, b, c);
    default:
        return K_UNSUPPORTED;
    }
}

int64_t user_io_call (
    user_io_t *io,
    const vm_space_t *space,
    uint64_t call,
    uintptr_t a,
    uintptr_t b,
    uintptr_t c
)
{
    if (call >= USER_FILE_OPEN && call <= USER_FILE_SAVE)
    {
        return file_call(io, space, call, a, b, c);
    }
    switch (call)
    {
    case USER_TERMINAL_STATE:
    {
        terminal_state_t state;
        if (!user_buffer(
                space, a, sizeof(state), VM_USER_WRITE
            ))
        {
            return K_RANGE;
        }
        int status = terminal_get_state(&state);
        if (!status)
        {
            memcpy((void *)a, &state, sizeof(state));
        }
        return status;
    }
    case USER_TERMINAL_ALTERNATE:
    {
        if (a > 1)
        {
            return K_INVALID;
        }
        if ((int)a == io->alternate)
        {
            return 0;
        }
        int status = terminal_alternate(a);
        if (!status)
        {
            io->alternate = a;
        }
        return status;
    }
    case USER_TERMINAL_PRESENT:
    {
        if (!io->alternate)
        {
            return K_INVALID;
        }
        terminal_state_t state;
        terminal_get_state(&state);
        terminal_cursor_t cursor;
        if (b != (size_t)state.columns * state.rows ||
            !user_buffer(space, a, b, 0) ||
            (c &&
             !user_buffer(space, c, sizeof(cursor), 0)))
        {
            return K_RANGE;
        }
        if (c)
        {
            memcpy(&cursor,
                   (const void *)c,
                   sizeof(cursor));
        }
        int status = terminal_present((const char *)a,
                                      b,
                                      c ? &cursor : 0);
        if (!status)
        {
            render_terminal();
        }
        return status;
    }
    case USER_TERMINAL_KEY:
    {
        if (!io->alternate)
        {
            return K_INVALID;
        }
        int key = terminal_read_key();
        if (key == K_AGAIN)
        {
            // The shell loop is suspended during this
            // process. Keep the idle caret ticking here.
            render_terminal();
        }
        return key;
    }
    default:
        return K_UNSUPPORTED;
    }
}

void user_io_close (
    user_io_t *io
)
{
    for (unsigned i = 0;
         i < sizeof(io->files) / sizeof(*io->files);
         i++)
    {
        if (io->files[i])
        {
            sys_close(io->files[i] - 1);
        }
    }
    if (io->alternate)
    {
        terminal_alternate(0);
    }
}

int64_t user_file_v1 (
    const vm_space_t *space,
    uint64_t operation,
    uintptr_t address,
    size_t size
)
{
    if (operation == FILE_PATH_SNAPSHOT)
    {
        file_path_snapshot_t request;
        int status = user_request(space,
                                  address,
                                  size,
                                  &request,
                                  sizeof(request),
                                  FILE_API_VERSION,
                                  0);
        if (status < 0)
        {
            return status;
        }
        const char *value = exec_path_value();
        size_t bytes = strlen(value) + 1;
        if (bytes > request.capacity ||
            !user_buffer(
                space, request.address, bytes, VM_USER_WRITE
            ))
        {
            return K_RANGE;
        }
        memcpy((void *)(uintptr_t)request.address,
               value,
               bytes);
        return bytes - 1;
    }
    if (operation == FILE_READ_DIRECTORY)
    {
        file_directory_t request;
        int status = user_request(space,
                                  address,
                                  size,
                                  &request,
                                  sizeof(request),
                                  FILE_API_VERSION,
                                  VM_USER_WRITE);
        if (status < 0)
        {
            return status;
        }
        char path[FS_MAX_PATH];
        status = user_copy_path(space, request.path, path);
        if (status < 0)
        {
            return status;
        }
        fs_info_t info = {0};
        status = sys_readdir(path, &request.cookie, &info);
        if (status > 0)
        {
            request.size = info.size;
            request.type = info.type;
            request.readonly = info.readonly;
            memcpy(request.name,
                   info.name,
                   sizeof(request.name));
            memcpy((void *)address,
                   &request,
                   sizeof(request));
        }
        return status;
    }
    return K_INVALID;
}
