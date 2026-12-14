#include "../../kernel/include/user_services.h"
#include "../kernos.h"

#define PRINT(text)                                        \
    kernos_call(KERNOS_WRITE, 1, text, sizeof(text) - 1)

int main (
    void
)
{
    PRINT("Input probe ready\n");
    unsigned buttons = 0;
    for (;;)
    {
        user_event_t event = {0};
        int64_t status = kernos_call(
            USER_EVENT, 0, &event, sizeof(event)
        );
        if (status == KERNOS_AGAIN)
        {
            __asm__ volatile("pause");
            continue;
        }
        if (status < 0)
        {
            return 1;
        }
        if (event.type == INPUT_POINTER)
        {
            if (event.x || event.y)
            {
                PRINT("Pointer moved\n");
            }
            if (event.buttons != buttons)
            {
                if (event.buttons)
                {
                    PRINT("Pointer pressed\n");
                }
                else
                {
                    PRINT("Pointer released\n");
                }
                buttons = event.buttons;
            }
        }
        if (event.type == INPUT_KEY && event.code == 0x14)
        {
            if (event.flags & INPUT_PRESS)
            {
                if ((event.modifiers &
                     (INPUT_CTRL | INPUT_ALT)) ==
                    (INPUT_CTRL | INPUT_ALT))
                {
                    PRINT("Control Alt T pressed\n");
                }
            }
            else
            {
                PRINT("T released\n");
            }
        }
        if (event.type == INPUT_KEY && event.code == 1 &&
            (event.flags & INPUT_PRESS))
        {
            return 0;
        }
    }
}
