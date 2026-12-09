#include "../kernos.h"

int main (
    void
)
{
    static const char intro[] =
        "Type anything to start. Hit enter to get it back. "
        "Hit the backslash to quit.\n";
    kernos_call(KERNOS_WRITE, 1, intro, sizeof(intro) - 1);
    for (;;)
    {
        uint64_t length = 0;
        uint8_t bytes[256];
        while (length < sizeof(bytes))
        {
            char byte = 0;
            int64_t result =
                kernos_call(KERNOS_READ, 0, &byte, 1);
            if (result == KERNOS_AGAIN)
            {
                __asm__ volatile("pause");
                continue;
            }

            if (byte == '\\')
            {
                return 0;
            }

            if (result != 1 ||
                kernos_call(KERNOS_WRITE, 1, &byte, 1) != 1)
            {
                return 1;
            }
            else
            {
                bytes[length] = byte;
                length++;
            }

            if (byte == '\n')
            {
                break;
            }
        }

        kernos_call(KERNOS_WRITE, 1, bytes, length);
    }
}
