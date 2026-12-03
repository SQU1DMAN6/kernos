#include "../include/framebuffer.h"
#include "../include/paging.h"

framebuffer_mode_t framebuffer;

static volatile uint8_t *framebuffer_address;
static uint8_t bytes_per_pixel;

static uint32_t channel_mask (
    framebuffer_channel_t channel, uint8_t bpp
)
{
    // Each of the other two channels needs at least one
    // bit.
    if (!channel.size || channel.size > 30 ||
        channel.position + channel.size > bpp)
    {
        return 0;
    }

    return ((1U << channel.size) - 1U) << channel.position;
}

int framebuffer_init (
    const framebuffer_mode_t *mode
)
{
    if (mode->bpp != 15 && mode->bpp != 16 &&
        mode->bpp != 24 && mode->bpp != 32)
    {
        return 0;
    }

    uint8_t pixel_size = (mode->bpp + 7U) / 8U;
    uint64_t size = (uint64_t)mode->pitch * mode->height;

    if (!mode->physical_address || !mode->width ||
        !mode->height ||
        (uint64_t)mode->width * pixel_size > mode->pitch ||
        size > UINT32_MAX ||
        mode->physical_address > UINT64_MAX - (size - 1))
    {
        return 0;
    }

    uint32_t red = channel_mask(mode->red, mode->bpp);
    uint32_t green = channel_mask(mode->green, mode->bpp);
    uint32_t blue = channel_mask(mode->blue, mode->bpp);
    if (!red || !green || !blue || (red & green) ||
        (red & blue) || (green & blue))
    {
        return 0;
    }

    volatile uint8_t *address;
    if (mode->physical_address + (size - 1) <= UINT32_MAX)
    {
        address = (volatile uint8_t *)(uintptr_t)
                      mode->physical_address;
    }
    else
    {
        address =
            map_high_framebuffer(mode->physical_address,
                                 size);
        if (!address)
        {
            return 0;
        }
    }

    framebuffer = *mode;
    framebuffer_address = address;
    bytes_per_pixel = pixel_size;
    return 1;
}

static uint32_t pack_channel (
    uint8_t value, framebuffer_channel_t channel
)
{
    uint32_t maximum = (1U << channel.size) - 1U;

    // Split the scale into quotient and remainder to keep
    // wide channels within 32-bit arithmetic.
    uint32_t scaled =
        value * (maximum / 255U) +
        (value * (maximum % 255U) + 127U) / 255U;
    return scaled << channel.position;
}

static uint32_t pack_colour (
    uint32_t colour
)
{
    return pack_channel(colour >> 16, framebuffer.red) |
           pack_channel(colour >> 8, framebuffer.green) |
           pack_channel(colour, framebuffer.blue);
}

static inline void write_pixel (
    volatile uint8_t *pixel, uint32_t packed
)
{
    // Packed stores also handle unaligned rows on x86.
    struct pixel16
    {
        uint16_t value;
    } __attribute__((packed));
    struct pixel32
    {
        uint32_t value;
    } __attribute__((packed));

    switch (bytes_per_pixel)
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

void framebuffer_fill (
    uint32_t colour
)
{
    uint32_t packed = pack_colour(colour);

    for (uint32_t y = 0; y < framebuffer.height; y++)
    {
        volatile uint8_t *row =
            framebuffer_address + y * framebuffer.pitch;

        for (uint32_t x = 0; x < framebuffer.width; x++)
        {
            write_pixel(row + x * bytes_per_pixel, packed);
        }
    }
}

void put_pixel (
    uint32_t x, uint32_t y, uint32_t colour
)
{
    if (x >= framebuffer.width || y >= framebuffer.height)
    {
        return;
    }

    volatile uint8_t *pixel = framebuffer_address +
                              y * framebuffer.pitch +
                              x * bytes_per_pixel;
    write_pixel(pixel, pack_colour(colour));
}
