/* Documents of other programs as Markdown: Word, Excel, PowerPoint, OpenDocument, books, RTF, pages of the web,
 * notebooks, tables, and printed pages. The rules of native_commander.h apply here too. */
#ifndef NATIVE_COMMANDER_DOCUMENTS_H
#define NATIVE_COMMANDER_DOCUMENTS_H

#include "native_commander.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A document that was read. It does not change, so many threads may use it at once. */
typedef struct NcDocument NcDocument;

/* Whether nc_document_read knows files with such a name. Does not look at the file. */
bool nc_document_is_known(const uint8_t *path, size_t path_length);

/*
 * Reads a document, which can take seconds. Without whole only as much as somebody looks at. Nothing of a document
 * is ever run or fetched. NULL with an error: NC_ERROR_DAMAGED, NC_ERROR_LOCKED, NC_ERROR_TOO_LARGE,
 * NC_ERROR_NOT_TEXT for a kind it does not know, or one of the system.
 */
NcDocument *nc_document_read(const uint8_t *path, size_t path_length, bool whole, NcError *error);

/* The text. It belongs to the document. Pictures stand in it by the names that nc_document_picture gives. */
const uint8_t *nc_document_markdown(const NcDocument *document, size_t *length);

size_t nc_document_picture_count(const NcDocument *document);
/* The contents of the file of a picture. Both it and the name belong to the document. */
const uint8_t *nc_document_picture(const NcDocument *document, size_t index, const uint8_t **name,
                                   size_t *name_length, size_t *length);

/*
 * Writes the document into a folder as "name.md", and its pictures into a folder "name files" beside it. If a name
 * is taken, it gets a number: nothing is overwritten. The result is the path of the Markdown file, which the
 * caller frees, or nothing with an error.
 */
NcBytes nc_document_save(const NcDocument *document, const uint8_t *folder, size_t folder_length,
                         const uint8_t *name, size_t name_length, NcError *error);
void nc_document_free(NcDocument *document);

/* ---- Printed pages, from a PDF or a scan ---- */

enum {
    NC_PIECE_BOLD = 1,
    NC_PIECE_ITALIC = 2,
    /* All letters are equally wide. */
    NC_PIECE_CODE = 4,
};

/* Letters that stand beside each other and look the same. Lengths are of any kind, from the top left corner. */
typedef struct NcPiece {
    const uint8_t *text;
    size_t text_length;
    float left;
    float top;
    float width;
    float height;
    /* The size of the font, or 0 if only the height is known. */
    float size;
    uint32_t look;
} NcPiece;

typedef struct NcPages NcPages;

NcPages *nc_pages_new(void);
/* Adds the next page. The pieces may come in any order, and are copied. */
void nc_pages_add(NcPages *pages, float height, const NcPiece *pieces, size_t count);
/* Puts headings, paragraphs, columns, lists and tables together again. Frees the pages. */
NcDocument *nc_pages_end(NcPages *pages);

/*
 * The folders of notes in the list that Obsidian keeps (obsidian.json), each ended by a zero. The one that is open
 * comes first, then the one used last.
 */
NcBytes nc_obsidian_vaults(const uint8_t *list, size_t list_length);

#if defined(__cplusplus)
#define NC_CHECK(condition) static_assert(condition, #condition)
#else
#define NC_CHECK(condition) _Static_assert(condition, #condition)
#endif
#if UINTPTR_MAX == UINT64_MAX
NC_CHECK(sizeof(NcPiece) == 40);
NC_CHECK(offsetof(NcPiece, look) == 36);
#endif
#undef NC_CHECK

#ifdef __cplusplus
}
#endif

#endif /* NATIVE_COMMANDER_DOCUMENTS_H */
