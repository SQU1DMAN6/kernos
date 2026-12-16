#ifndef KERNOS_PIECES_H
#define KERNOS_PIECES_H

#include "../../kernel/include/file_ops.h"

#define PIECE_LIMIT 1024
#define EDIT_BLOCK_SIZE (64 * 1024)
#define EDIT_BLOCKS 12
#define EDIT_LIMIT (EDIT_BLOCK_SIZE * EDIT_BLOCKS)
#define EDIT_PAGE 4096

typedef struct
{
    uint64_t offset, length;
    int edited;
} piece_t;

typedef struct
{
    piece_t pieces[PIECE_LIMIT];
    uint8_t *edits[EDIT_BLOCKS];
    char source[FS_MAX_PATH];
    uint64_t size, source_revision;
    unsigned count, used;
} document_t;

void document_clear_edits (document_t *doc);
int document_open (document_t *doc, const char *path);
int64_t document_read (const document_t *doc,
                       uint64_t offset,
                       uint8_t *bytes,
                       size_t count);
int document_edit (document_t *doc,
                   uint64_t offset,
                   unsigned remove,
                   const uint8_t *bytes,
                   unsigned size);
int document_save (document_t *doc,
                   const char *path,
                   file_issue_t *issue);

#endif
