#include "../kernos.h"

static volatile unsigned char data[8192] = {7};

int main (
    void
)
{
    if (data[0] != 7 || data[4096] || data[8191])
    {
        return 1;
    }
    for (size_t i = 0; i < sizeof(data); i++)
    {
        data[i] = (unsigned char)i;
    }
    if (data[4097] != 1 || data[8191] != 255)
    {
        return 2;
    }
    static const char text[] = "Writable pages verified\n";
    return kernos_call(
               KERNOS_WRITE, 1, text, sizeof(text) - 1
           ) == sizeof(text) - 1
               ? 0
               : 3;
}
