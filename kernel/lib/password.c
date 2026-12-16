#include "../include/password.h"
#include "../include/string.h"

typedef struct
{
    uint32_t state[8];
    uint64_t length;
    uint8_t block[64];
    unsigned used;
} sha256_t;

static const uint32_t constants[] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5,
    0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
    0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
    0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

void password_clear (
    void *data, size_t size
)
{
    volatile uint8_t *bytes = data;
    for (size_t i = 0; i < size; i++)
    {
        bytes[i] = 0;
    }
}

int password_equal (
    const void *a, const void *b, size_t size
)
{
    const uint8_t *left = a, *right = b;
    unsigned difference = 0;
    for (size_t i = 0; i < size; i++)
    {
        difference |= left[i] ^ right[i];
    }
    return difference == 0;
}

static uint32_t rotate (
    uint32_t word, unsigned places
)
{
    return (word >> places) | (word << (32 - places));
}

static void initialise (
    sha256_t *hash
)
{
    *hash = (sha256_t){.state = {0x6a09e667,
                                 0xbb67ae85,
                                 0x3c6ef372,
                                 0xa54ff53a,
                                 0x510e527f,
                                 0x9b05688c,
                                 0x1f83d9ab,
                                 0x5be0cd19}};
}

static void compress (
    sha256_t *hash
)
{
    uint32_t words[64];
    for (unsigned i = 0; i < 16; i++)
    {
        const uint8_t *p = hash->block + i * 4;
        words[i] = (uint32_t)p[0] << 24 |
                   (uint32_t)p[1] << 16 |
                   (uint32_t)p[2] << 8 | p[3];
    }
    for (unsigned i = 16; i < 64; i++)
    {
        uint32_t a = words[i - 15], b = words[i - 2];
        words[i] =
            words[i - 16] + words[i - 7] +
            (rotate(a, 7) ^ rotate(a, 18) ^ (a >> 3)) +
            (rotate(b, 17) ^ rotate(b, 19) ^ (b >> 10));
    }
    uint32_t a = hash->state[0], b = hash->state[1];
    uint32_t c = hash->state[2], d = hash->state[3];
    uint32_t e = hash->state[4], f = hash->state[5];
    uint32_t g = hash->state[6], h = hash->state[7];
    for (unsigned i = 0; i < 64; i++)
    {
        uint32_t choose = (e & f) ^ (~e & g);
        uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t =
            h + choose + constants[i] + words[i] +
            (rotate(e, 6) ^ rotate(e, 11) ^ rotate(e, 25));
        uint32_t s =
            majority +
            (rotate(a, 2) ^ rotate(a, 13) ^ rotate(a, 22));
        h = g;
        g = f;
        f = e;
        e = d + t;
        d = c;
        c = b;
        b = a;
        a = t + s;
    }
    hash->state[0] += a;
    hash->state[1] += b;
    hash->state[2] += c;
    hash->state[3] += d;
    hash->state[4] += e;
    hash->state[5] += f;
    hash->state[6] += g;
    hash->state[7] += h;
    password_clear(words, sizeof(words));
}

static void update (
    sha256_t *hash, const void *data, size_t size
)
{
    const uint8_t *bytes = data;
    hash->length += size;
    while (size)
    {
        size_t room = sizeof(hash->block) - hash->used;
        size_t take = size < room ? size : room;
        memcpy(hash->block + hash->used, bytes, take);
        hash->used += take;
        bytes += take;
        size -= take;
        if (hash->used == sizeof(hash->block))
        {
            compress(hash);
            hash->used = 0;
        }
    }
}

static void finish (
    sha256_t *hash, uint8_t out[32]
)
{
    uint8_t padding[64] = {0x80}, length[8];
    uint64_t bits = hash->length * 8;
    for (unsigned i = 0; i < sizeof(length); i++)
    {
        length[7 - i] = bits >> (8 * i);
    }
    update(hash,
           padding,
           hash->used < 56 ? 56 - hash->used
                           : 120 - hash->used);
    update(hash, length, sizeof(length));
    for (unsigned i = 0; i < 32; i++)
    {
        out[i] = hash->state[i / 4] >> (24 - 8 * (i % 4));
    }
    password_clear(hash, sizeof(*hash));
}

static void hmac_finish (
    sha256_t *inner,
    const sha256_t *outer_base,
    uint8_t out[32]
)
{
    sha256_t outer = *outer_base;
    finish(inner, out);
    update(&outer, out, 32);
    finish(&outer, out);
}

void password_derive (
    const void *password,
    size_t length,
    const void *salt,
    size_t salt_size,
    uint32_t rounds,
    uint8_t out[PASSWORD_DIGEST_SIZE]
)
{
    // One 256-bit PBKDF2 output block with HMAC-SHA-256.
    sha256_t inner, inner_base, outer_base;
    uint8_t key[64] = {0}, block[32];
    if (length > sizeof(key))
    {
        initialise(&inner);
        update(&inner, password, length);
        finish(&inner, key);
    }
    else
    {
        memcpy(key, password, length);
    }
    for (unsigned i = 0; i < sizeof(key); i++)
    {
        key[i] ^= 0x36;
    }
    initialise(&inner_base);
    update(&inner_base, key, sizeof(key));
    for (unsigned i = 0; i < sizeof(key); i++)
    {
        key[i] ^= 0x36 ^ 0x5c;
    }
    initialise(&outer_base);
    update(&outer_base, key, sizeof(key));
    password_clear(key, sizeof(key));

    inner = inner_base;
    const uint8_t index[] = {0, 0, 0, 1};
    update(&inner, salt, salt_size);
    update(&inner, index, sizeof(index));
    hmac_finish(&inner, &outer_base, block);
    memcpy(out, block, sizeof(block));
    for (uint32_t i = 1; i < rounds; i++)
    {
        inner = inner_base;
        update(&inner, block, sizeof(block));
        hmac_finish(&inner, &outer_base, block);
        for (unsigned n = 0; n < sizeof(block); n++)
        {
            out[n] ^= block[n];
        }
    }
    password_clear(block, sizeof(block));
    password_clear(&inner_base, sizeof(inner_base));
    password_clear(&outer_base, sizeof(outer_base));
}
