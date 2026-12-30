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

enum {
    /* nc_document_read cannot do it. */
    NC_READING_UNKNOWN = 0,
    /* It is read in a moment. */
    NC_READING_DOCUMENT = 1,
    /* A PDF. If its pages are only pictures, the letters have to be recognized. */
    NC_READING_PRINTED = 2,
    /* A picture, in which letters can be recognized. */
    NC_READING_PICTURE = 3,
};

/* How a file with this name would be read. Does not look at the file. */
uint32_t nc_document_reading(const uint8_t *path, size_t path_length);

/* The languages in which letters can be recognized, such as "eng", each ended by a zero. Asks another program. */
NcBytes nc_recognized_languages(void);

typedef struct NcReadWish {
    /* Everything, and not only as much as somebody looks at. */
    bool whole;
    /* Letters in pictures may be recognized. That can take minutes. */
    bool recognize;
    /* The languages for that, such as "eng+ukr", or nothing. */
    const uint8_t *languages;
    size_t languages_length;
    /*
     * Is asked many times a second, on the same thread, whether to go on; may be NULL. While letters are recognized
     * it is told how many pages are done, and how many there are; otherwise both are 0.
     */
    bool (*go_on)(void *context, size_t done, size_t of);
    void *context;
} NcReadWish;

/*
 * Reads a document, which can take seconds. wish may be NULL for a look. Nothing of a document is ever run or
 * fetched. For PDF files on Linux, and for recognizing letters, other programs are used: those of Poppler, and
 * Tesseract. NULL with an error: NC_ERROR_DAMAGED, NC_ERROR_LOCKED, NC_ERROR_TOO_LARGE, NC_ERROR_NOT_TEXT for a
 * kind it does not know, NC_ERROR_MISSING, NC_ERROR_NO_TEXT, NC_ERROR_STOPPED, or one of the system.
 */
NcDocument *nc_document_read(const uint8_t *path, size_t path_length, const NcReadWish *wish, NcError *error);

/* A document out of a text that is Markdown already, to save it like the others. */
NcDocument *nc_document_from_text(const uint8_t *text, size_t length);

/* The text. It belongs to the document. Pictures stand in it by the names that nc_document_picture gives. */
const uint8_t *nc_document_markdown(const NcDocument *document, size_t *length);

size_t nc_document_picture_count(const NcDocument *document);
/* The contents of the file of a picture. Both it and the name belong to the document. */
const uint8_t *nc_document_picture(const NcDocument *document, size_t index, const uint8_t **name,
                                   size_t *name_length, size_t *length);

/*
 * Writes the document into a folder as "name.md", and its pictures into a folder "name files" beside it. If a name
 * is taken, it gets a number: nothing is overwritten. The result is the path of the Markdown file, and then the one of
 * the folder with the pictures if there are any, each ended by a zero; or nothing with an error. The caller frees it.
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
    /* It was recognized in a picture, so its height depends on its letters. */
    NC_PIECE_SEEN = 8,
};

/* Letters that stand beside each other and look the same. Lengths are of any kind, from the top left corner. */
typedef struct NcPiece {
    const uint8_t *text;
    size_t text_length;
    /* Where a click on it leads, or NULL. */
    const uint8_t *link;
    size_t link_length;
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

/* ---- Pages of PDF files ---- */

/* A PDF file whose pages can be taken. It does not change, so many threads may use it at once. */
typedef struct NcPdf NcPdf;

/*
 * Reads a whole file. The password may be nothing. NULL with an error: NC_ERROR_LOCKED if it needs a password,
 * NC_ERROR_WRONG_PASSWORD, NC_ERROR_DAMAGED, NC_ERROR_TOO_LARGE for more than 1 GB, or one of the system.
 */
NcPdf *nc_pdf_open(const uint8_t *path, size_t path_length, const uint8_t *password, size_t password_length,
                   NcError *error);
size_t nc_pdf_page_count(const NcPdf *pdf);
/* It has a password, or does not want to be printed or changed. A new file has neither. */
bool nc_pdf_is_locked(const NcPdf *pdf);
void nc_pdf_free(NcPdf *pdf);

/* One page of a new file. */
typedef struct NcTake {
    /* Which of the files, and which of its pages. The first ones are 0. */
    uint32_t source;
    uint32_t page;
    /* How often it is turned to the right by 90 degrees. */
    uint32_t turns;
} NcTake;

/*
 * The contents of a new PDF file with these pages. Links between them, chapters, forms and layers come along, and
 * nothing of a page that was left out. go_on may be NULL; it is asked often, on the same thread. Nothing with an
 * error: NC_ERROR_STOPPED, NC_ERROR_DAMAGED, or NC_ERROR_INVALID_ARGUMENT if there is no such page.
 */
NcBytes nc_pdf_assemble(const NcPdf *const *sources, size_t source_count, const NcTake *takes, size_t take_count,
                        bool (*go_on)(void *context), void *context, NcError *error);

/* What became of a file that was made smaller. */
typedef struct NcShrunk {
    /* So many pictures have changed. If there are none, the rest is 0. */
    uint64_t pictures;
    /* The page with the largest of them; the first one is 0. */
    uint32_t page;
    /* Where it is there, as parts of the visible page from its left and its top edge. */
    float left;
    float top;
    float width;
    float height;
    uint32_t reserved;
} NcShrunk;

/*
 * The contents of a smaller file with the same pages. Pictures get as many dots for each inch of paper as said, and
 * photographs the quality of a JPEG file from 1 to 100. Letters, lines, links and forms stay as they are. The result
 * can also be longer than the old file, if there was nothing to gain. facts may be NULL, and go_on is as above.
 */
NcBytes nc_pdf_shrink(const NcPdf *pdf, uint32_t dots, uint32_t quality, NcShrunk *facts,
                      bool (*go_on)(void *context), void *context, NcError *error);

/*
 * The folders of notes in the list that Obsidian keeps, each ended by a zero. list is the path of that file,
 * obsidian.json. The one that is open
 * comes first, then the one used last.
 */
NcBytes nc_obsidian_vaults(const uint8_t *list, size_t list_length);

/*
 * A text such as JSON or XML that a program has written without line breaks, with a line for every part of it. Only the
 * spaces between the parts change. Nothing if the text is of another kind, or damaged, or easy to read already.
 */
NcBytes nc_text_tidy(const uint8_t *name, size_t name_length, const uint8_t *text, size_t text_length);

/* ---- Things in three dimensions ---- */

/* A model from an STL, OBJ or glTF file. It does not change, so many threads may use it at once. */
typedef struct NcModel NcModel;

/* From where somebody looks at it. */
typedef struct NcView {
    float turn;     /* around the upright axis, in radians */
    float tilt;     /* from above, in radians */
    float zoom;     /* 1 shows the whole model */
    float shift_x;  /* how far the middle is moved to the right, in parts of the smaller side of the picture */
    float shift_y;  /* the same downwards */
    uint32_t color; /* for surfaces that have no color of their own, as 0xffrrggbb */
    bool is_fine;   /* smooth edges, which takes longer; not needed while somebody turns it */
} NcView;

/* Whether a file with this name can be a model. */
bool nc_model_is_name(const uint8_t *path, size_t path_length);
/* go_on is asked now and then and may be NULL. The caller frees the model. */
NcModel *nc_model_open(const uint8_t *path, size_t path_length, NcGoOn go_on, void *context, NcError *error);
/* How many triangles it has. size gets the width, the height and the depth; it may be NULL. */
size_t nc_model_triangles(const NcModel *model, float *size);
/* Draws it on nothing, row by row, as 0xaarrggbb with colors that are multiplied by their strength. */
void nc_model_draw(const NcModel *model, const NcView *view, uint32_t *pixels, size_t width, size_t height);
void nc_model_free(NcModel *model);

#if defined(__cplusplus)
#define NC_CHECK(condition) static_assert(condition, #condition)
#else
#define NC_CHECK(condition) _Static_assert(condition, #condition)
#endif
#if UINTPTR_MAX == UINT64_MAX
NC_CHECK(sizeof(NcReadWish) == 40);
NC_CHECK(sizeof(NcPiece) == 56);
NC_CHECK(offsetof(NcPiece, look) == 52);
NC_CHECK(sizeof(NcTake) == 12);
NC_CHECK(sizeof(NcView) == 28);
#endif
#undef NC_CHECK

#ifdef __cplusplus
}
#endif

#endif /* NATIVE_COMMANDER_DOCUMENTS_H */
