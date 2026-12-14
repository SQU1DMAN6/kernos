#include "../../kernel/include/status.h"
#include "../../kernel/include/string.h"
#include "../lib/graphics.h"
#include "../lib/process.h"

static const uint32_t palette[] = {
    0xFFCE764F, 0xFF4DAA90, 0xFF7392CB, 0xFFE0B458};

static int update (
    gfx_surface_t *surface,
    unsigned selected,
    int pad,
    int button
)
{
    gfx_fill(surface,
             (gfx_rect_t){
                 0, 0, surface->width, surface->height},
             pad ? (surface->width == 320 ? 0xFF48516F
                                          : 0xFF30344B)
                 : palette[selected]);
    for (unsigned i = 0; i < 4; i++)
    {
        gfx_fill(surface,
                 (gfx_rect_t){16 + 50 * i, 66, 43, 32},
                 palette[i]);
        if (selected == i)
        {
            gfx_fill(surface,
                     (gfx_rect_t){16 + 50 * i, 104, 43, 4},
                     0xFFECF6F2);
        }
    }
    if (!pad)
    {
        gfx_fill(surface,
                 (gfx_rect_t){20, 14, 14, 14},
                 0x80FFFFFF);
    }
    if (pad)
    {
        gfx_fill(surface,
                 (gfx_rect_t){18, 15, 30, 30},
                 button ? palette[1] : palette[2]);
    }
    return gfx_present(surface);
}

static int create (
    gfx_surface_t *surface,
    unsigned width,
    int pad,
    uint64_t session
)
{
    return gfx_create(surface, width, 132) ||
           update(surface, 0, pad, 0) ||
           gfx_publish(GFX_SURFACE_PUBLISH,
                       surface->handle,
                       session) <= 0;
}

int main (
    int argc, char **argv
)
{
    (void)argc;
    const char *base = argv[0];
    for (const char *p = base; *p; p++)
    {
        if (*p == '/')
        {
            base = p + 1;
        }
    }
    int fixture = strcmp(base, "scallop-fixture.elf");
    int pad = fixture || strcmp(base, "InputPad.elf");
    int64_t session = gfx_session(GFX_SESSION_GET);
    gfx_surface_t surface;
    if (session <= 0 || create(&surface, 240, pad, session))
    {
        return 1;
    }
    int button = 0;
    unsigned selected = 0;
    for (;;)
    {
        user_event_t event;
        int status = proc_event(&event);
        if (status == K_AGAIN)
        {
            proc_idle();
            continue;
        }
        if (status)
        {
            return 2;
        }
        if (event.type == INPUT_RESET)
        {
            button = 0;
        }
        else if (event.type == INPUT_POINTER)
        {
            if ((event.buttons & 1) && !button)
            {
                selected = (selected + 1) % 4;
            }
            button = event.buttons & 1;
        }
        else if (event.type == INPUT_KEY &&
                 event.flags == INPUT_PRESS)
        {
            if (event.code == 1)
            {
                return 0;
            }
            if (fixture && event.code == 0x21)
            {
                __asm__ volatile("ud2");
            }
            if (fixture && event.code == 0x13)
            {
                if (gfx_destroy(&surface) ||
                    create(&surface, 320, pad, session))
                {
                    return 3;
                }
            }
            if (event.code == 0x39)
            {
                selected = (selected + 1) % 4;
            }
        }
        else
        {
            continue;
        }
        if (update(&surface, selected, pad, button))
        {
            return 4;
        }
    }
}
