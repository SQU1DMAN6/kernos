#include "../kernos.h"
static volatile unsigned char bss[5000];

int main (
    int argc, char **argv
)
{
    for (size_t i = 0; i < sizeof(bss); i++)
    {
        if (bss[i])
        {
            return 2;
        }
    }
    if (argc < 1 || !argv[0] || argv[argc])
    {
        return 3;
    }
    static const char message[] =
        "Hello from the Kernos userspace!\n";
    return kernos_call(
               KERNOS_WRITE, 1, message, sizeof(message) - 1
           ) == sizeof(message) - 1
               ? 0
               : 4;
}
