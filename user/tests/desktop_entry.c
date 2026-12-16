#include "../../kernel/include/status.h"
#include "../../kernel/include/string.h"
#include "../../kernel/include/user_services.h"
#include "../lib/process.h"

int main (
    int argc, char **argv
)
{
    fs_info_t info = {0};
    if (argc != 2 ||
        !strcmp(argv[1], "from desktop metadata") ||
        kernos_call(
            USER_FILE_STAT, (uintptr_t)"Root.txt", &info, 0
        ) < 0 ||
        info.type != FS_FILE)
    {
        return 1;
    }
    process_window_request_t config = {
        .header = PROCESS_REQUEST(process_window_request_t),
    };
    for (unsigned attempt = 0; attempt < 100; attempt++)
    {
        int64_t status = kernos_call(USER_PROCESS_V1,
                                     PROCESS_WINDOW_GET,
                                     &config,
                                     sizeof(config));
        if (!status)
        {
            return config.revision &&
                           config.content_width &&
                           config.content_height &&
                           config.scale == 100
                       ? 73
                       : 2;
        }
        if (status != K_AGAIN)
        {
            return 3;
        }
        proc_idle();
    }
    return 4;
}
