#include "../kernos.h"

int main (
    void
)
{
    static const char prompt[] = "Type a line: ";
    kernos_call(
        KERNOS_WRITE, 1, prompt, sizeof(prompt) - 1
    );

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

    return 0;
}
