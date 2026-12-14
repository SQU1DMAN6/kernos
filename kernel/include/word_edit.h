#ifndef KERNOS_WORD_EDIT_H
#define KERNOS_WORD_EDIT_H

#include <stddef.h>

size_t previous_word (const char *text,
                      size_t start,
                      size_t cursor);
size_t
next_word (const char *text, size_t cursor, size_t end);
size_t word_delete_end (const char *text,
                        size_t cursor,
                        size_t end);

#endif
