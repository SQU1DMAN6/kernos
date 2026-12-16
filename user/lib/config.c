#include "config.h"
#include "../../kernel/include/status.h"
#include "../../kernel/include/user_services.h"
#include "../kernos.h"

int config_read (
    const char *path, char *text, size_t capacity
)
{
    if (!capacity || capacity > INT32_MAX)
    {
        return K_RANGE;
    }
    int64_t fd =
        kernos_call(USER_FILE_OPEN, (uintptr_t)path, 0, 0);
    if (fd < 0)
    {
        return fd;
    }
    size_t used = 0;
    int status = 0;
    while (used < capacity)
    {
        int64_t count = kernos_call(
            USER_FILE_READ, fd, text + used, capacity - used
        );
        if (count <= 0)
        {
            status = count;
            break;
        }
        for (int64_t i = 0; i < count; i++)
        {
            if (!text[used + i])
            {
                status = K_INVALID;
                break;
            }
        }
        if (status < 0)
        {
            break;
        }
        used += count;
    }
    int64_t closed = kernos_call(USER_FILE_CLOSE, fd, 0, 0);
    if (status < 0 || closed < 0)
    {
        return status < 0 ? status : closed;
    }
    if (used == capacity)
    {
        return K_RANGE;
    }
    text[used] = 0;
    return used;
}
