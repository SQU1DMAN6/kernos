#ifndef KERNOS_USER_ADMIN_H
#define KERNOS_USER_ADMIN_H

#include "../../kernel/include/admin_api.h"
#include "../../kernel/include/status.h"
#include "../kernos.h"

static inline int64_t admin_request (
    unsigned action, uint64_t target
)
{
    const admin_submit_t request = {
        .header = ADMIN_REQUEST(admin_submit_t),
        .action = action,
        .target = target};
    return kernos_call(USER_ADMIN_V1,
                       ADMIN_SUBMIT,
                       &request,
                       sizeof(request));
}

static inline int admin_result (
    uint64_t id, int cancel
)
{
    const admin_status_t request = {
        .header = ADMIN_REQUEST(admin_status_t),
        .request = id};
    return kernos_call(USER_ADMIN_V1,
                       cancel ? ADMIN_CANCEL : ADMIN_STATUS,
                       &request,
                       sizeof(request));
}

static inline const char *admin_message (
    int64_t result
)
{
    if (result == K_NOENT)
    {
        return "Administrator password or target "
               "unavailable";
    }
    if (result == K_AGAIN)
    {
        return "Wait before retrying administrator "
               "approval";
    }
    return sys_error(result);
}

#endif
