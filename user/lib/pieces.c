#include "pieces.h"
#include "../../kernel/include/status.h"
#include "../../kernel/include/string.h"
#include "../../kernel/include/user_memory.h"
#include "../../kernel/include/user_services.h"
#include "files.h"
#include "process.h"

static int64_t edit_memory (
    unsigned operation, uintptr_t value
)
{
    const user_memory_request_t request = {
        .header = {USER_MEMORY_VERSION, sizeof(request), 0},
        .value = value};
    return kernos_call(
        USER_MEMORY_V1, operation, &request, sizeof(request)
    );
}

void document_clear_edits (
    document_t *doc
)
{
    for (unsigned i = 0; i < EDIT_BLOCKS; i++)
    {
        if (doc->edits[i])
        {
            edit_memory(USER_MEMORY_FREE,
                        (uintptr_t)doc->edits[i]);
            doc->edits[i] = 0;
        }
    }
    doc->used = 0;
}

static int allocate_edits (
    document_t *doc, unsigned size
)
{
    for (unsigned i = doc->used / EDIT_BLOCK_SIZE;
         i * EDIT_BLOCK_SIZE < doc->used + size;
         i++)
    {
        if (!doc->edits[i])
        {
            int64_t address =
                edit_memory(USER_MEMORY_ALLOCATE,
                            EDIT_BLOCK_SIZE);
            if (address < 0)
            {
                return address;
            }
            doc->edits[i] = (void *)(uintptr_t)address;
        }
    }
    return 0;
}

static void copy_edits (
    const document_t *doc,
    unsigned offset,
    void *data,
    size_t size,
    int write
)
{
    uint8_t *bytes = data;
    while (size)
    {
        uint8_t *block =
            doc->edits[offset / EDIT_BLOCK_SIZE];
        unsigned within = offset % EDIT_BLOCK_SIZE;
        size_t count = EDIT_BLOCK_SIZE - within;
        if (count > size)
        {
            count = size;
        }
        if (write)
        {
            memcpy(block + within, bytes, count);
        }
        else
        {
            memcpy(bytes, block + within, count);
        }
        offset += count;
        bytes += count;
        size -= count;
    }
}

int document_open (
    document_t *doc, const char *path
)
{
    fs_info_t info = {0};
    char source[FS_MAX_PATH];
    int status =
        kernos_call(USER_PATH, (uintptr_t)path, source, 0);
    if (!status)
    {
        status = kernos_call(
            USER_FILE_STAT, (uintptr_t)source, &info, 0
        );
    }
    if (status < 0)
    {
        return status;
    }
    if (info.type != FS_FILE)
    {
        return K_ISDIR;
    }
    uint64_t revision;
    status = file_revision(source, &revision);
    if (status < 0)
    {
        return status;
    }
    strcpy(doc->source, source);
    doc->size = info.size;
    doc->source_revision = revision;
    document_clear_edits(doc);
    doc->count = !!info.size;
    doc->pieces[0] = (piece_t){.length = info.size};
    return 0;
}

static int64_t read_pieces (
    const document_t *doc,
    int fd,
    uint64_t offset,
    uint8_t *bytes,
    size_t count
)
{
    size_t read = 0;
    for (unsigned i = 0; i < doc->count && read < count;
         i++)
    {
        const piece_t *piece = &doc->pieces[i];
        if (offset >= piece->length)
        {
            offset -= piece->length;
            continue;
        }
        uint64_t left = piece->length - offset;
        size_t chunk = count - read;
        if (chunk > left)
        {
            chunk = left;
        }
        if (piece->edited)
        {
            copy_edits(doc,
                       piece->offset + offset,
                       bytes + read,
                       chunk,
                       0);
        }
        else
        {
            int64_t copied =
                file_read_at(fd,
                             piece->offset + offset,
                             bytes + read,
                             chunk);
            if (copied != (int64_t)chunk)
            {
                return copied < 0 ? copied : K_CHANGED;
            }
        }
        read += chunk;
        offset = 0;
    }
    return read;
}

int64_t document_read (
    const document_t *doc,
    uint64_t offset,
    uint8_t *bytes,
    size_t count
)
{
    if (count > EDIT_PAGE)
    {
        return K_RANGE;
    }
    int64_t fd = -1;
    if (*doc->source)
    {
        uint64_t revision;
        int status = file_revision(doc->source, &revision);
        if (status < 0 || revision != doc->source_revision)
        {
            return status < 0 ? status : K_CHANGED;
        }
        fd = kernos_call(
            USER_FILE_OPEN, (uintptr_t)doc->source, 0, 0
        );
        if (fd < 0)
        {
            return fd;
        }
    }
    int64_t read =
        read_pieces(doc, fd, offset, bytes, count);
    if (fd >= 0)
    {
        kernos_call(USER_FILE_CLOSE, fd, 0, 0);
    }
    return read;
}

static unsigned split (
    document_t *doc, uint64_t offset
)
{
    unsigned i = 0;
    while (i < doc->count &&
           offset >= doc->pieces[i].length)
    {
        offset -= doc->pieces[i++].length;
    }
    if (!offset)
    {
        return i;
    }
    piece_t *piece = &doc->pieces[i];
    memmove(piece + 1,
            piece,
            (doc->count - i) * sizeof(*piece));
    piece[0].length = offset;
    piece[1].offset += offset;
    piece[1].length -= offset;
    doc->count++;
    return i + 1;
}

static void coalesce (
    document_t *doc
)
{
    unsigned kept = 0;
    for (unsigned i = 0; i < doc->count; i++)
    {
        piece_t current = doc->pieces[i];
        piece_t *previous =
            kept ? &doc->pieces[kept - 1] : 0;
        if (previous &&
            previous->edited == current.edited &&
            previous->offset + previous->length ==
                current.offset)
        {
            previous->length += current.length;
        }
        else
        {
            doc->pieces[kept++] = current;
        }
    }
    doc->count = kept;
}

int document_edit (
    document_t *doc,
    uint64_t offset,
    unsigned remove,
    const uint8_t *bytes,
    unsigned size
)
{
    if (offset > doc->size || remove > doc->size - offset ||
        size > UINT64_MAX - (doc->size - remove))
    {
        return K_RANGE;
    }
    if (doc->count + 3 > PIECE_LIMIT ||
        size > EDIT_LIMIT - doc->used)
    {
        return K_NOSPACE;
    }
    int status = allocate_edits(doc, size);
    if (status < 0)
    {
        return status;
    }
    unsigned first = split(doc, offset);
    unsigned end = split(doc, offset + remove);
    memmove(doc->pieces + first + !!size,
            doc->pieces + end,
            (doc->count - end) * sizeof(piece_t));
    doc->count = doc->count - (end - first) + !!size;
    if (size)
    {
        copy_edits(doc, doc->used, (void *)bytes, size, 1);
        doc->pieces[first] = (piece_t){.offset = doc->used,
                                       .length = size,
                                       .edited = 1};
        doc->used += size;
    }
    doc->size = doc->size - remove + size;
    coalesce(doc);
    return 0;
}

int document_save (
    document_t *doc, const char *path, file_issue_t *issue
)
{
    char destination[FS_MAX_PATH];
    int status = kernos_call(
        USER_PATH, (uintptr_t)path, destination, 1
    );
    if (status < 0)
    {
        return status;
    }
    int64_t fd = -1;
    if (*doc->source)
    {
        uint64_t revision;
        status = file_revision(doc->source, &revision);
        if (status < 0 || revision != doc->source_revision)
        {
            return status < 0 ? status : K_CHANGED;
        }
        fd = kernos_call(
            USER_FILE_OPEN, (uintptr_t)doc->source, 0, 0
        );
        if (fd < 0)
        {
            return fd;
        }
    }
    int replacing = strcmp(doc->source, destination);
    status =
        stage_begin(destination,
                    replacing,
                    replacing ? doc->source_revision : 0);
    if (status < 0)
    {
        if (fd >= 0)
        {
            kernos_call(USER_FILE_CLOSE, fd, 0, 0);
        }
        return status;
    }
    uint8_t buffer[EDIT_PAGE];
    for (uint64_t offset = 0; offset < doc->size;)
    {
        int64_t count = read_pieces(
            doc, fd, offset, buffer, sizeof(buffer)
        );
        if (count <= 0)
        {
            status = count < 0 ? count : K_CHANGED;
            break;
        }
        int64_t written = stage_append(buffer, count);
        if (written != count)
        {
            status = written < 0 ? written : K_IO;
            break;
        }
        offset += count;
        proc_yield();
    }
    if (fd >= 0)
    {
        kernos_call(USER_FILE_CLOSE, fd, 0, 0);
    }
    if (status < 0)
    {
        stage_finish(FILE_STAGE_ABORT, issue);
        return status;
    }
    status = stage_finish(FILE_STAGE_COMMIT, issue);
    return status < 0 ? status
                      : document_open(doc, destination);
}
