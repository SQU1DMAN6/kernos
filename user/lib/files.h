#ifndef KERNOS_USER_FILES_H
#define KERNOS_USER_FILES_H

#include "../../kernel/include/file_api.h"
#include "../../kernel/include/file_ops.h"
#include "../kernos.h"

static inline int file_revision (
    const char *path, uint64_t *revision
)
{
    file_revision_request_t request = {
        .header = FILE_REQUEST(file_revision_request_t),
        .path = (uintptr_t)path,
    };
    int status = kernos_call(USER_FILE_V1,
                             FILE_REVISION,
                             &request,
                             sizeof(request));
    if (!status)
    {
        *revision = request.revision;
    }
    return status;
}

static inline int64_t file_read_at (
    uint64_t fd, uint64_t offset, void *buffer, size_t size
)
{
    const file_data_request_t request = {
        .header = FILE_REQUEST(file_data_request_t),
        .handle = fd,
        .offset = offset,
        .address = (uintptr_t)buffer,
        .size = size,
    };
    return kernos_call(USER_FILE_V1,
                       FILE_READ_AT,
                       &request,
                       sizeof(request));
}

static inline int stage_begin (
    const char *path,
    int replace,
    uint64_t expected_revision
)
{
    const file_stage_request_t request = {
        .header = FILE_REQUEST(file_stage_request_t),
        .path = (uintptr_t)path,
        .replace = replace,
        .expected_revision = expected_revision,
    };
    return kernos_call(USER_FILE_V1,
                       FILE_STAGE_BEGIN,
                       &request,
                       sizeof(request));
}

static inline int64_t stage_append (
    const void *bytes, size_t size
)
{
    const file_data_request_t request = {
        .header = FILE_REQUEST(file_data_request_t),
        .address = (uintptr_t)bytes,
        .size = size,
    };
    return kernos_call(USER_FILE_V1,
                       FILE_STAGE_APPEND,
                       &request,
                       sizeof(request));
}

static inline int stage_finish (
    unsigned op, file_issue_t *issue
)
{
    const file_stage_request_t request = {
        .header = FILE_REQUEST(file_stage_request_t),
        .path = (uintptr_t)issue,
    };
    return kernos_call(
        USER_FILE_V1, op, &request, sizeof(request)
    );
}

#endif
