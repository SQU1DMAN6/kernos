#include "../include/word_edit.h"

static int is_word_byte (
    unsigned char c
)
{
    return (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

size_t previous_word (
    const char *text, size_t start, size_t cursor
)
{
    while (cursor > start &&
           !is_word_byte(text[cursor - 1]))
    {
        cursor--;
    }

    while (cursor > start && is_word_byte(text[cursor - 1]))
    {
        cursor--;
    }

    return cursor;
}

size_t next_word (
    const char *text, size_t cursor, size_t end
)
{
    while (cursor < end && is_word_byte(text[cursor]))
    {
        cursor++;
    }

    while (cursor < end && !is_word_byte(text[cursor]))
    {
        cursor++;
    }

    return cursor;
}

size_t word_delete_end (
    const char *text, size_t cursor, size_t end
)
{
    // Delete the next word even when starting on a
    // separator.
    while (cursor < end && !is_word_byte(text[cursor]))
    {
        cursor++;
    }

    return next_word(text, cursor, end);
}
