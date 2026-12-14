#include "../../kernel/include/user_services.h"
#include "../kernos.h"

static int collect (
    int64_t pid, int status, int faulted
)
{
    if (pid <= 0)
    {
        return 0;
    }
    user_exit_t result = {0};
    int64_t wait;
    do
    {
        wait = kernos_call(
            USER_WAIT, pid, &result, sizeof(result)
        );
    } while (wait == KERNOS_AGAIN);
    return wait == 0 && result.status == status &&
           result.faulted == faulted;
}

int main (
    int argc, char **argv
)
{
    static const char probe[] =
        "RAM:/apps/tests/cpu_probe.elf";
    static const char fault[] =
        "RAM:/apps/tests/invalid_access.elf";
    (void)argv;
    static const char input[] =
        "RAM:/apps/tests/input_probe.elf";
    static const char absent[] =
        "RAM:/apps/tests/missing.elf";
    static const char passed[] =
        "Concurrent tasks and exit reporting passed\n";
    int64_t first =
        kernos_call(USER_SPAWN, (uintptr_t)probe, 0, 0);
    int64_t second =
        kernos_call(USER_SPAWN, (uintptr_t)probe, 0, 0);
    int64_t third =
        kernos_call(USER_SPAWN, (uintptr_t)fault, 0, 0);
    if (argc > 1)
    {
        int64_t listener =
            kernos_call(USER_SPAWN, (uintptr_t)input, 0, 0);
        if (listener <= 0 ||
            kernos_call(USER_FOCUS, listener, 0, 0) ||
            !collect(listener, 0, 0))
        {
            return 2;
        }
    }
    if (kernos_call(USER_SPAWN, (uintptr_t)absent, 0, 0) >=
            0 ||
        !collect(first, 19, 0) || !collect(second, 19, 0) ||
        !collect(third, 0, 1))
    {
        return 1;
    }
    kernos_call(
        KERNOS_WRITE, 1, passed, sizeof(passed) - 1
    );
    return 0;
}
