#include "../kernos.h"

static volatile unsigned private_value;

int main (
    void
)
{
    if (private_value != 0 ||
        kernos_call(KERNOS_GETPID, 0, 0, 0) <= 0)
    {
        return 1;
    }
    private_value = 99;
    return private_value != 99;
}
