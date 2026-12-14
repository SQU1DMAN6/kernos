#ifndef STRING_H
#define STRING_H

#include <stddef.h>

int strcmp (const char *a, const char *b);
void strcpy (char *dest, const char *src);

int strlen (const char *str);

int strncmp (const char *a, const char *b, int n);

void *memcpy (void *dest, const void *src, size_t count);
void *memmove (void *dest, const void *src, size_t count);
void *memset (void *dest, int value, size_t count);

#endif
