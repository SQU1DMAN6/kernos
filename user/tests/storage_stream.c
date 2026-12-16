#include "../../kernel/include/file_api.h"
#include "../../kernel/include/status.h"
#include "../../kernel/include/string.h"
#include "../../kernel/include/user_services.h"
#include "../kernos.h"

#define CHUNK 4096
#define CHUNKS 40

static uint8_t buffer[CHUNK];

static int64_t file_call (
    uint64_t operation, const void *request, size_t size
)
{
    return kernos_call(
        USER_FILE_V1, operation, request, size
    );
}

int main (
    int argc, char **argv
)
{
    if (argc < 2 || argc > 3)
    {
        return 1;
    }
    uint64_t path = (uintptr_t)argv[1];
    file_revision_request_t revision = {
        .header = FILE_REQUEST(file_revision_request_t),
        .path = path};
    if (file_call(FILE_REVISION,
                  &revision,
                  sizeof(revision)) < 0)
    {
        return 2;
    }
    file_stage_request_t begin = {
        .header = FILE_REQUEST(file_stage_request_t),
        .path = path,
        .expected_revision = revision.revision,
        .replace = 1,
    };
    int64_t status =
        file_call(FILE_STAGE_BEGIN, &begin, sizeof(begin));
    if (argc == 3 && strcmp(argv[2], "readonly"))
    {
        return status == K_READONLY ? 0 : 3;
    }
    if (status < 0)
    {
        return 4;
    }
    file_data_request_t data = {
        .header = FILE_REQUEST(file_data_request_t),
        .address = (uintptr_t)buffer,
        .size = sizeof(buffer),
    };
    for (unsigned chunk = 0; chunk < CHUNKS; chunk++)
    {
        memset(buffer, chunk, sizeof(buffer));
        if (file_call(FILE_STAGE_APPEND,
                      &data,
                      sizeof(data)) != CHUNK)
        {
            return 5;
        }
    }
    if (argc == 3 && strcmp(argv[2], "abandon"))
    {
        return 0;
    }
    file_issue_t issue = {0};
    file_stage_request_t finish = {
        .header = FILE_REQUEST(file_stage_request_t),
        .path = (uintptr_t)&issue,
    };
    if (argc == 3 && strcmp(argv[2], "conflict"))
    {
        file_path_request_t create = {
            .header = FILE_REQUEST(file_path_request_t),
            .path = (uintptr_t)"RAM:/Change",
        };
        if (file_call(FILE_CREATE,
                      &create,
                      sizeof(create)) < 0)
        {
            return 6;
        }
        status = file_call(FILE_STAGE_COMMIT,
                           &finish,
                           sizeof(finish));
        return status == K_CHANGED && !issue.path[0] ? 0
                                                     : 7;
    }
    if (file_call(FILE_STAGE_COMMIT,
                  &finish,
                  sizeof(finish)) < 0 ||
        issue.path[0])
    {
        return 8;
    }
    int64_t fd = kernos_call(USER_FILE_OPEN, path, 0, 0);
    if (fd < 0)
    {
        return 9;
    }
    data.handle = fd;
    data.offset = CHUNK * 18 - 2;
    data.size = 4;
    status = file_call(FILE_READ_AT, &data, sizeof(data));
    kernos_call(USER_FILE_CLOSE, fd, 0, 0);
    return status == 4 && buffer[0] == 17 &&
                   buffer[1] == 17 && buffer[2] == 18 &&
                   buffer[3] == 18
               ? 0
               : 10;
}
