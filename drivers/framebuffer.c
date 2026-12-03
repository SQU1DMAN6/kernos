#include "../include/framebuffer.h"
#include "../include/graphics.h"
#include "../include/paging.h"

typedef struct
{
    framebuffer_mode_t mode;
    volatile uint8_t *address;
    uint8_t pixel_size;
} linear_framebuffer_t;

static linear_framebuffer_t linear;

static uint32_t channel_mask (
    framebuffer_channel_t channel, uint8_t bpp
)
{
    if (!channel.size || channel.size > 30 ||
        channel.position + channel.size > bpp)
        return 0;
    return ((1U << channel.size) - 1U) << channel.position;
}

uint64_t framebuffer_size (
    const framebuffer_mode_t *mode
)
{
    if (mode->bpp != 15 && mode->bpp != 16 &&
        mode->bpp != 24 && mode->bpp != 32)
        return 0;

    uint64_t size = (uint64_t)mode->pitch * mode->height;
    uint64_t limit = physical_address_limit();
    if (mode->physical_address < PAGE_SIZE ||
        !mode->width || !mode->height ||
        (uint64_t)mode->width * ((mode->bpp + 7U) / 8U) >
            mode->pitch ||
        mode->physical_address >= limit ||
        size > limit - mode->physical_address)
        return 0;

    uint32_t red = channel_mask(mode->red, mode->bpp);
    uint32_t green = channel_mask(mode->green, mode->bpp);
    uint32_t blue = channel_mask(mode->blue, mode->bpp);
    if (!red || !green || !blue || (red & green) ||
        (red & blue) || (green & blue))
        return 0;
    return size;
}

static uint32_t pack_channel (
    uint8_t value, framebuffer_channel_t channel
)
{
    uint32_t maximum = (1U << channel.size) - 1U;
    return ((value * (uint64_t)maximum + 127) / 255)
           << channel.position;
}

static uint32_t pack_colour (
    const linear_framebuffer_t *fb, uint32_t colour
)
{
    return pack_channel(colour >> 16, fb->mode.red) |
           pack_channel(colour >> 8, fb->mode.green) |
           pack_channel(colour, fb->mode.blue);
}

static inline void write_pixel (
    volatile uint8_t *pixel, uint8_t size, uint32_t packed
)
{
    struct pixel16
    {
        uint16_t value;
    } __attribute__((packed));
    struct pixel32
    {
        uint32_t value;
    } __attribute__((packed));

    switch (size)
    {
    case 2:
        ((volatile struct pixel16 *)pixel)->value = packed;
        break;
    case 3:
        pixel[0] = packed;
        pixel[1] = packed >> 8;
        pixel[2] = packed >> 16;
        break;
    case 4:
        ((volatile struct pixel32 *)pixel)->value = packed;
        break;
    }
}

static void fill (
    void *context, uint32_t colour
)
{
    const linear_framebuffer_t *fb = context;
    uint32_t packed = pack_colour(fb, colour);
    for (uint32_t y = 0; y < fb->mode.height; y++)
    {
        volatile uint8_t *row =
            fb->address + (uint64_t)y * fb->mode.pitch;
        for (uint32_t x = 0; x < fb->mode.width; x++)
            write_pixel(row + (uint64_t)x * fb->pixel_size,
                        fb->pixel_size,
                        packed);
    }
}

static void blit_mono (
    void *context,
    uint32_t x,
    uint32_t y,
    const uint8_t *rows,
    uint32_t height,
    uint32_t foreground,
    uint32_t background
)
{
    const linear_framebuffer_t *fb = context;
    uint32_t colours[] = {pack_colour(fb, background),
                          pack_colour(fb, foreground)};
    for (uint32_t row = 0; row < height; row++)
    {
        volatile uint8_t *pixels =
            fb->address +
            (uint64_t)(y + row) * fb->mode.pitch +
            (uint64_t)x * fb->pixel_size;
        for (unsigned col = 0; col < 8;
             col++, pixels += fb->pixel_size)
            write_pixel(
                pixels,
                fb->pixel_size,
                colours[(rows[row] >> (7 - col)) & 1]
            );
    }
}

int framebuffer_init (
    const framebuffer_mode_t *mode
)
{
    uint64_t size = framebuffer_size(mode);
    if (!size)
        return 0;

    volatile uint8_t *address;
    if (mode->physical_address + size <=
        BOOT_IDENTITY_LIMIT)
        address = (void *)(uintptr_t)mode->physical_address;
    else
        address = vm_map_physical(mode->physical_address,
                                  size,
                                  VM_DEVICE);
    if (!address)
        return 0;

    static const graphics_driver_t driver = {fill,
                                             blit_mono};
    linear = (linear_framebuffer_t){
        *mode, address, (mode->bpp + 7U) / 8U};
    graphics_bind(
        &driver, &linear, mode->width, mode->height
    );
    return 1;
}
