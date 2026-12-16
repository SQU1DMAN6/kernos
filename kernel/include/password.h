#ifndef KERNOS_PASSWORD_H
#define KERNOS_PASSWORD_H

#include <stddef.h>
#include <stdint.h>

#define PASSWORD_DIGEST_SIZE 32

void password_derive (const void *password,
                      size_t length,
                      const void *salt,
                      size_t salt_size,
                      uint32_t rounds,
                      uint8_t out[PASSWORD_DIGEST_SIZE]);
void password_clear (void *data, size_t size);
int password_equal (const void *a,
                    const void *b,
                    size_t size);

#endif
