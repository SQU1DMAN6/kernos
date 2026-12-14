#include "../include/framebuffer.h"
#include "../include/graphics.h"
#include "../include/paging.h"
#include "../include/serial.h"

typedef struct
{
    framebuffer_mode_t mode;
    volatile uint8_t *address;
    uint32_t white;
    uint8_t pixel_size;
    int native_rgb;
} linear_framebuffer_t;

static linear_framebuffer_t linear;

static uint32_t channel_mask (
    framebuffer_channel_t channel, uint8_t bpp
)
{
    if (!channel.size || channel.size > 30 ||
        channel.position + channel.size > bpp)
    {
        return 0;
    }
    return ((1U << channel.size) - 1U) << channel.position;
}

uint64_t framebuffer_size (
    const framebuffer_mode_t *mode
)
{
    if (mode->bpp != 15 && mode->bpp != 16 &&
        mode->bpp != 24 && mode->bpp != 32)
    {
        return 0;
    }

    uint64_t size = (uint64_t)mode->pitch * mode->height;
    uint64_t limit = physical_address_limit();
    if (mode->physical_address < PAGE_SIZE ||
        !mode->width || !mode->height ||
        (uint64_t)mode->width * ((mode->bpp + 7U) / 8U) >
            mode->pitch ||
        mode->physical_address >= limit ||
        size > limit - mode->physical_address)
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
    if (!colour)
    {
        return 0;
    }
    if (colour == 0xFFFFFF)
    {
        return fb->white;
    }
    return pack_channel(colour >> 16, fb->mode.red) |
           pack_channel(colour >> 8, fb->mode.green) |
           pack_channel(colour, fb->mode.blue);
}

struct pixel16
{
    uint16_t value;
} __attribute__((packed));

struct pixel32
{
    uint32_t value;
} __attribute__((packed));

static inline void store_rgb24 (
    volatile uint8_t *pixel, uint32_t colour
)
{
    pixel[0] = colour;
    pixel[1] = colour >> 8;
    pixel[2] = colour >> 16;
}

static void fill_black (
    volatile uint8_t *start, size_t bytes
)
{
    size_t words = bytes / 8;
    size_t tail = bytes % 8;
    __asm__ volatile("rep stosq"
                     : "+D"(start), "+c"(words)
                     : "a"(0ULL)
                     : "memory");
    __asm__ volatile("rep stosb"
                     : "+D"(start), "+c"(tail)
                     : "a"(0)
                     : "memory");
}

static void fill_row (
    volatile uint8_t *row,
    size_t pixels,
    unsigned pixel_size,
    uint32_t packed
)
{
    // Keep the framebuffer writes explicit and confined to
    // this row.
    if (!packed)
    {
        fill_black(row, pixels * pixel_size);
    }
    else if (pixel_size == 4)
    {
        __asm__ volatile("rep stosl"
                         : "+D"(row), "+c"(pixels)
                         : "a"(packed)
                         : "memory");
    }
    else if (pixel_size == 2)
    {
        __asm__ volatile("rep stosw"
                         : "+D"(row), "+c"(pixels)
                         : "a"(packed)
                         : "memory");
    }
    else
    {
        for (size_t x = 0; x < pixels; x++)
        {
            store_rgb24(row + x * 3, packed);
        }
    }
}

static void fill (
    void *context, uint32_t colour
)
{
    const linear_framebuffer_t *fb = context;
    uint32_t packed = pack_colour(fb, colour);
    size_t row_bytes =
        (size_t)fb->mode.width * fb->pixel_size;
    if (!packed && row_bytes == fb->mode.pitch)
    {
        fill_black(fb->address,
                   row_bytes * fb->mode.height);
    }
    else
    {
        for (uint32_t y = 0; y < fb->mode.height; y++)
        {
            volatile uint8_t *row =
                fb->address + (uint64_t)y * fb->mode.pitch;
            fill_row(
                row, fb->mode.width, fb->pixel_size, packed
            );
        }
    }
    __asm__ volatile("sfence" ::: "memory");
}

static void present (
    void *context
)
{
    (void)context;
    __asm__ volatile("sfence" ::: "memory");
}

static void blit_mono (
    void *context,
    uint32_t x,
    uint32_t y,
    const uint8_t *rows,
    uint32_t width,
    uint32_t height,
    uint32_t foreground,
    uint32_t background
)
{
    const linear_framebuffer_t *fb = context;
    uint32_t colours[] = {pack_colour(fb, background),
                          pack_colour(fb, foreground)};
    uint32_t stride = (width + 7) / 8;
    for (uint32_t row = 0; row < height;
         row++, rows += stride)
    {
        volatile uint8_t *pixels =
            fb->address +
            (uint64_t)(y + row) * fb->mode.pitch +
            (uint64_t)x * fb->pixel_size;
        switch (fb->pixel_size)
        {
        case 2:
            for (unsigned col = 0; col < width; col++)
            {
                ((volatile struct pixel16 *)pixels)[col]
                    .value = colours[(rows[col / 8] >>
                                      (7 - col % 8)) &
                                     1];
            }
            break;
        case 3:
            for (unsigned col = 0; col < width; col++)
            {
                store_rgb24(pixels + col * 3,
                            colours[(rows[col / 8] >>
                                     (7 - col % 8)) &
                                    1]);
            }
            break;
        case 4:
            for (unsigned col = 0; col < width; col++)
            {
                ((volatile struct pixel32 *)pixels)[col]
                    .value = colours[(rows[col / 8] >>
                                      (7 - col % 8)) &
                                     1];
            }
            break;
        }
    }
}

static void blit_bgra (
    void *context,
    uint32_t x,
    uint32_t y,
    const uint32_t *source,
    uint32_t stride,
    uint32_t width,
    uint32_t height
)
{
    const linear_framebuffer_t *fb = context;
    for (uint32_t row = 0; row < height; row++)
    {
        volatile uint8_t *pixels =
            fb->address +
            (uint64_t)(y + row) * fb->mode.pitch +
            (uint64_t)x * fb->pixel_size;
        for (uint32_t col = 0; col < width; col++)
        {
            uint32_t rgb = source[col] & 0xFFFFFF;
            uint32_t packed =
                fb->native_rgb ? rgb : pack_colour(fb, rgb);
            if (fb->pixel_size == 4)
            {
                ((volatile struct pixel32 *)pixels)[col]
                    .value = packed;
            }
            else if (fb->pixel_size == 3)
            {
                store_rgb24(pixels + (size_t)col * 3,
                            packed);
            }
            else
            {
                ((volatile struct pixel16 *)pixels)[col]
                    .value = packed;
            }
        }
        source += stride;
    }
}

int framebuffer_init (
    const framebuffer_mode_t *mode
)
{
    uint64_t size = framebuffer_size(mode);
    if (!size)
    {
        return 0;
    }

    int write_combining;
    volatile uint8_t *address = vm_map_framebuffer(
        mode->physical_address, size, &write_combining
    );
    if (!address)
    {
        return 0;
    }

    serial_write_string(
        write_combining
            ? "[ FB ] Write-combining PAT mapping\n"
            : "[ FB ] Firmware cache mapping\n"
    );
    static const graphics_driver_t driver = {
        .fill = fill,
        .blit_mono = blit_mono,
        .blit_bgra = blit_bgra,
        .present = present};
    linear = (linear_framebuffer_t){
        .mode = *mode,
        .address = address,
        .white = channel_mask(mode->red, mode->bpp) |
                 channel_mask(mode->green, mode->bpp) |
                 channel_mask(mode->blue, mode->bpp),
        .pixel_size = (mode->bpp + 7U) / 8U,
        .native_rgb = mode->red.position == 16 &&
                      mode->green.position == 8 &&
                      mode->blue.position == 0 &&
                      mode->red.size == 8 &&
                      mode->green.size == 8 &&
                      mode->blue.size == 8};
    graphics_bind(&driver, &linear, mode);
    return 1;
}
