/*
 * The C interface of the Native Commander core.
 *
 * A listing is one folder read into memory, with the order and the filter in which it is shown.
 * A window asks for the rows it draws, one at a time; the listing as a whole is never copied.
 *
 * Ownership
 *   nc_listing_open gives the listing to the caller, who ends its life with nc_listing_free.
 *   The texts in an NcRow belong to the listing: do not free them. They stay valid until
 *   nc_listing_free, also after a sort or a filter.
 *   Texts passed in are read during the call and not kept.
 *
 * Threads
 *   A listing may be opened on one thread and used on another, for example read in the background
 *   and handed to the thread of the window. Two threads may read it at the same time. While one
 *   thread sorts, filters or frees it, no other thread may use it: the caller sees to that.
 *
 * Errors
 *   Every function accepts a null pointer for every parameter and any number for a row, an id, a key
 *   or a direction. It then does nothing and returns NULL, 0 or false. Only a listing pointer that
 *   was already freed, or a length longer than its text, cannot be recognised.
 *   No Rust panic leaves the library: such a call also returns NULL, 0 or false. After a panic in a
 *   call that changes a listing, free that listing.
 */
#ifndef NATIVE_COMMANDER_H
#define NATIVE_COMMANDER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NcListing NcListing;

/* What an entry is by itself: NcRow.kind */
typedef enum NcKind {
    NC_KIND_FOLDER = 0,
    NC_KIND_FILE = 1,
    NC_KIND_SYMLINK = 2,
    NC_KIND_OTHER = 3 /* device, socket, named pipe */
} NcKind;

/* Where a symbolic link leads: NcRow.target */
typedef enum NcTarget {
    NC_TARGET_NOT_A_LINK = 0,
    NC_TARGET_FOLDER = 1,
    NC_TARGET_FILE = 2,
    NC_TARGET_BROKEN = 3
} NcTarget;

typedef enum NcSortKey {
    NC_SORT_NAME = 0,
    NC_SORT_SIZE = 1,
    NC_SORT_MODIFIED = 2,
    NC_SORT_KIND = 3
} NcSortKey;

/* Folders come before files in both directions, and equal rows always come in name order. */
typedef enum NcDirection {
    NC_ASCENDING = 0,
    NC_DESCENDING = 1
} NcDirection;

typedef enum NcErrorCode {
    NC_OK = 0,
    NC_ERROR_NOT_FOUND = 1,
    NC_ERROR_PERMISSION_DENIED = 2,
    NC_ERROR_NOT_A_FOLDER = 3,
    NC_ERROR_INVALID_ARGUMENT = 4,
    NC_ERROR_INTERNAL = 5, /* a panic inside the library */
    NC_ERROR_OTHER = 6     /* see os_code and message */
} NcErrorCode;

typedef struct NcError {
    uint32_t code;     /* NcErrorCode */
    int32_t os_code;   /* errno, or 0 */
    char message[248]; /* UTF-8, ends with a zero byte, in English */
} NcError;

typedef struct NcRow {
    const uint8_t *name;         /* the exact bytes, for file operations; not zero-terminated */
    size_t name_length;
    const uint8_t *display_name; /* always valid UTF-8, for people; not zero-terminated */
    size_t display_name_length;
    uint64_t size;               /* bytes; 0 unless has_size */
    int64_t modified_seconds;    /* since 1970-01-01 UTC; 0 unless has_modified */
    uint32_t modified_nanos;     /* below one second */
    uint32_t id;                 /* names the same entry as long as the listing lives */
    uint8_t kind;                /* NcKind */
    uint8_t target;              /* NcTarget */
    bool hidden;                 /* the name starts with a dot */
    bool has_size;
    bool has_modified;
} NcRow;

/*
 * Reads a folder and puts it in name order. This can take long, so call it on a background thread.
 *
 *   path, path_length  the folder, as bytes, without a zero byte at the end
 *   threads            threads that ask the system for sizes and dates; 0 lets the library choose
 *   error              filled in on success (NC_OK) and on failure; may be NULL
 *
 * Returns NULL if the folder cannot be read. An entry whose details are not accessible is no error:
 * it is listed without size and date.
 */
NcListing *nc_listing_open(const uint8_t *path, size_t path_length, uint32_t threads, NcError *error);

/* Ends the life of a listing and of every text that came from it. */
void nc_listing_free(NcListing *listing);

/* Changes the order. key is an NcSortKey, direction an NcDirection. The filter stays. */
bool nc_listing_sort(NcListing *listing, uint32_t key, uint32_t direction);

/*
 * Shows only entries whose name contains the text (UTF-8), ignoring case. No text shows everything.
 * The order stays.
 */
bool nc_listing_filter(NcListing *listing, const uint8_t *text, size_t text_length);

/* The number of rows that are shown. */
size_t nc_listing_count(const NcListing *listing);

/* The number of entries in the folder, shown or not. */
size_t nc_listing_total(const NcListing *listing);

/* How many of all entries are folders or links to folders. */
size_t nc_listing_total_folders(const NcListing *listing);

/* false if the system stopped with an error in the middle of the folder, so entries may be missing. */
bool nc_listing_is_complete(const NcListing *listing);

/* Describes the row; false, with an empty NcRow, if there is no such row. */
bool nc_listing_row(const NcListing *listing, size_t row, NcRow *out);

/* Finds the row in which an entry is shown now; false if the filter hides it. */
bool nc_listing_row_of_id(const NcListing *listing, uint32_t id, size_t *out_row);

/*
 * The library is built from ffi/src/lib.rs, which checks the same numbers. A change on one side only
 * does not compile.
 */
#if defined(__cplusplus)
#define NC_CHECK(condition) static_assert(condition, #condition)
#else
#define NC_CHECK(condition) _Static_assert(condition, #condition)
#endif
#if UINTPTR_MAX == UINT64_MAX
NC_CHECK(sizeof(NcError) == 256);
NC_CHECK(offsetof(NcError, message) == 8);
NC_CHECK(sizeof(NcRow) == 64);
NC_CHECK(offsetof(NcRow, size) == 32);
NC_CHECK(offsetof(NcRow, id) == 52);
NC_CHECK(offsetof(NcRow, kind) == 56);
NC_CHECK(offsetof(NcRow, has_modified) == 60);
#endif
#undef NC_CHECK

#ifdef __cplusplus
}
#endif

#endif /* NATIVE_COMMANDER_H */
