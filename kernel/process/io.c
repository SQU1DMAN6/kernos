#include "io.h"
#include "../include/exec_path.h"
#include "../include/file_api.h"
#include "../include/serial.h"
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
    if (io->stage.active)
    {
        file_issue_t issue = {0};
        file_stage_abort(&io->stage, &issue);
        if (issue.path[0])
        {
            serial_write_string("[ FILE ] Retained stage ");
            serial_write_string(issue.path);
            serial_write_char('\n');
        }
    }
}

static int64_t data_request (
    user_io_t *io,
    const vm_space_t *space,
    uint64_t operation,
    uintptr_t address,
    size_t size
)
{
    file_data_request_t request;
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
    if (request.size > PAGE_SIZE ||
        !user_buffer(space,
                     request.address,
                     request.size,
                     operation == FILE_READ_AT
                         ? VM_USER_WRITE
                         : 0))
    {
        return K_RANGE;
    }
    if (operation == FILE_STAGE_APPEND)
    {
        if (request.handle || request.offset)
        {
            return K_INVALID;
        }
        return file_stage_append(
            &io->stage,
            (const void *)request.address,
            request.size
        );
    }
    int *slot = file_slot(io, request.handle);
    if (!slot || request.offset > UINT64_MAX - request.size)
    {
        return K_INVALID;
    }
    return vfs_read_at(*slot - 1,
                       request.offset,
                       (void *)request.address,
                       request.size);
}

static int64_t stage_request (
    user_io_t *io,
    const vm_space_t *space,
    uint64_t operation,
    uintptr_t address,
    size_t size
)
{
    file_stage_request_t request;
    int status = user_request(space,
                              address,
                              size,
                              &request,
                              sizeof(request),
                              FILE_API_VERSION,
                              0);
    if (status < 0 || request.reserved ||
        request.replace > 1)
    {
        return status < 0 ? status : K_INVALID;
    }
    if (operation == FILE_STAGE_BEGIN)
    {
        char path[FS_MAX_PATH], canonical[FS_MAX_PATH];
        status = user_copy_path(space, request.path, path);
        if (!status)
        {
            status = sys_path(path, canonical, 1);
        }
        if (!status)
        {
            status =
                file_stage_begin(&io->stage,
                                 canonical,
                                 request.replace,
                                 request.expected_revision);
        }
        if (!status)
        {
            uint32_t volume;
            io->stage.record_recovery =
                vfs_volume(canonical, &volume) == 0 &&
                volume != VFS_RAM;
        }
        return status;
    }
    if (request.expected_revision || request.replace ||
        !user_buffer(space,
                     request.path,
                     sizeof(file_issue_t),
                     VM_USER_WRITE))
    {
        return K_INVALID;
    }
    file_issue_t issue = {0};
    status = operation == FILE_STAGE_COMMIT
                 ? file_stage_commit(&io->stage, &issue)
                 : file_stage_abort(&io->stage, &issue);
    memcpy((void *)request.path, &issue, sizeof(issue));
    return status;
}

static int64_t path_request (
    const vm_space_t *space,
    uint64_t operation,
    uintptr_t address,
    size_t size
)
{
    file_path_request_t request;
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
    if (operation != FILE_RENAME &&
        operation != FILE_FIND_EXECUTABLE &&
        request.destination)
    {
        return K_INVALID;
    }
    char path[FS_MAX_PATH];
    status = user_copy_path(space, request.path, path);
    if (status < 0)
    {
        return status;
    }
    switch (operation)
    {
    case FILE_CREATE:
        return sys_create(path);
    case FILE_MKDIR:
        return sys_mkdir(path);
    case FILE_DELETE:
        return sys_delete(path);
    case FILE_RMDIR:
        return sys_rmdir(path);
    case FILE_REMOVE_TREE:
    {
        file_issue_t issue = {0};
        return file_remove(path, 1, &issue);
    }
    case FILE_RENAME:
    {
        char destination[FS_MAX_PATH];
        status = user_copy_path(space,
                                request.destination,
                                destination);
        return status < 0 ? status
                          : sys_rename(path, destination);
    }
    case FILE_FIND_EXECUTABLE:
    {
        if (!user_buffer(space,
                         request.destination,
                         FS_MAX_PATH,
                         VM_USER_WRITE))
        {
            return K_RANGE;
        }
        char candidate[FS_MAX_PATH];
        status = exec_find_program(path, candidate, 0);
        if (!status)
        {
            memcpy((void *)request.destination,
                   candidate,
                   strlen(candidate) + 1);
        }
        return status;
    }
    default:
        return K_INVALID;
    }
}

int64_t user_file_v1 (
    user_io_t *io,
    const vm_space_t *space,
    uint64_t operation,
    uintptr_t address,
    size_t size
)
{
    switch (operation)
    {
    case FILE_READ_AT:
    case FILE_STAGE_APPEND:
        return data_request(
            io, space, operation, address, size
        );
    case FILE_STAGE_BEGIN:
    case FILE_STAGE_COMMIT:
    case FILE_STAGE_ABORT:
        return stage_request(
            io, space, operation, address, size
        );
    case FILE_CREATE:
    case FILE_MKDIR:
    case FILE_DELETE:
    case FILE_RMDIR:
    case FILE_RENAME:
    case FILE_REMOVE_TREE:
    case FILE_FIND_EXECUTABLE:
        return path_request(
            space, operation, address, size
        );
    case FILE_MOVE_VERIFIED_DELETE:
    case FILE_MOVE_VERIFIED_TREE:
    {
        file_move_verified_t request;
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
        char input[FS_MAX_PATH], source[FS_MAX_PATH],
            destination[FS_MAX_PATH];
        status =
            user_copy_path(space, request.source, input);
        if (!status)
        {
            status = sys_path(input, source, 0);
        }
        if (!status)
        {
            status = user_copy_path(space,
                                    request.destination,
                                    input);
        }
        if (!status)
        {
            status = sys_path(input, destination, 0);
        }
        if (status < 0 || strcmp(source, destination))
        {
            return status < 0 ? status : K_INVALID;
        }
        uint64_t source_revision, destination_revision;
        status = vfs_revision(source, &source_revision);
        if (!status)
        {
            status = vfs_revision(destination,
                                  &destination_revision);
        }
        if (status < 0)
        {
            return status;
        }
        if (source_revision != request.source_revision ||
            destination_revision !=
                request.destination_revision)
        {
            return K_CHANGED;
        }
        if (operation == FILE_MOVE_VERIFIED_TREE)
        {
            uint32_t from, to;
            if (vfs_volume(source, &from) ||
                vfs_volume(destination, &to) || from == to)
            {
                return K_INVALID;
            }
            file_issue_t issue = {0};
            return file_remove(source, 1, &issue);
        }
        return sys_delete(source);
    }
    case FILE_REVISION:
    {
        file_revision_request_t request;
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
        char path[FS_MAX_PATH], canonical[FS_MAX_PATH];
        status = user_copy_path(space, request.path, path);
        if (!status)
        {
            status = sys_path(path, canonical, 1);
        }
        if (!status)
        {
            status =
                vfs_revision(canonical, &request.revision);
        }
        if (!status)
        {
            memcpy((void *)address,
                   &request,
                   sizeof(request));
        }
        return status;
    }
    }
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
