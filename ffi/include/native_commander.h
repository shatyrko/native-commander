/*
 * The C interface of the Native Commander core.
 *
 * A listing is one folder read into memory, with the order and the filter in which it is shown, the
 * folders that were opened inside of it, and the marks. A window asks for the rows it draws, one at a
 * time; the listing as a whole is never copied.
 *
 * Ownership
 *   nc_listing_open gives the listing to the caller, who ends its life with nc_listing_free.
 *   The texts in an NcRow belong to the listing: do not free them. They stay valid until
 *   nc_listing_free, also after a sort or a filter. The texts of rows inside of an opened folder end
 *   earlier: when that folder is closed or refreshed.
 *   An NcBytes belongs to the caller, who frees it with nc_bytes_free.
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
    NC_ERROR_OTHER = 6,    /* see os_code and message */
    NC_ERROR_LOCKED = 7,   /* an archive that needs a password */
    NC_ERROR_WRONG_PASSWORD = 8,
    NC_ERROR_TOO_LARGE = 9,
    NC_ERROR_STOPPED = 10,  /* the caller has ended it */
    NC_ERROR_NOT_TEXT = 11, /* a file that is no text in UTF-8 */
    NC_ERROR_CHANGED = 12,  /* by somebody else */
    NC_ERROR_DAMAGED = 13,  /* a document that is something else than its name says */
    NC_ERROR_MISSING = 14,  /* a program that is needed, see message, is not installed */
    NC_ERROR_NO_TEXT = 15   /* a document that has only pictures of texts */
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
    bool marked;
    bool opened;                 /* a folder whose contents are shown below it */
    uint8_t depth;               /* 0 in the folder itself, 1 in a folder opened in it, ... */
} NcRow;

/* bytes is never NULL in a text that was filled in, also if length is 0. */
typedef struct NcText {
    const uint8_t *bytes;
    size_t length;
} NcText;

/* Bytes that the caller frees with nc_bytes_free. data is NULL if there are none. */
typedef struct NcBytes {
    uint8_t *data; /* not zero-terminated */
    size_t length;
} NcBytes;

typedef struct NcMarks {
    size_t count;   /* all marked entries */
    size_t folders; /* how many of them are folders */
    uint64_t bytes; /* of all that have a known size */
    size_t packed;  /* how many of them lie in an archive */
} NcMarks;

typedef enum NcMarkAll {
    NC_UNMARK_ALL = 0,
    NC_MARK_ALL = 1,
    NC_MARK_OPPOSITE = 2, /* mark what is not marked and the other way round */
    NC_MARK_AGAIN = 3     /* bring back the marks that were taken away last */
} NcMarkAll;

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

/* Shows or leaves out entries whose name starts with a dot. At first they are shown. */
void nc_listing_show_hidden(NcListing *listing, bool shown);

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

/* Describes an entry, shown or not; false, with an empty NcRow, if there is no such entry. */
bool nc_listing_entry(const NcListing *listing, uint32_t id, NcRow *out);

/* Whether the entry lies in an archive, where it can be read and copied but not changed. A search finds
 * such entries next to ordinary ones. */
bool nc_listing_is_packed(const NcListing *listing, uint32_t id);

/* ---- Folders opened inside of the listing ---- */

/*
 * Shows the contents of a folder below its row. contents comes from nc_listing_open with the path of
 * that folder; it belongs to the library after this call, also if the call returns false.
 */
bool nc_listing_open_folder(NcListing *listing, uint32_t id, NcListing *contents);

/* Replaces the contents of an opened folder by what was read now. Marks and opened folders stay. */
bool nc_listing_refresh_folder(NcListing *listing, uint32_t id, NcListing *contents);

/* Hides the contents of a folder again, with everything opened and marked in it. */
bool nc_listing_close_folder(NcListing *listing, uint32_t id);

/*
 * Writes the ids of the opened folders to out, outer ones first, but not more than capacity. Returns
 * how many there are, so a first call with NULL and 0 tells how much room is needed.
 */
size_t nc_listing_opened_folders(const NcListing *listing, uint32_t *out, size_t capacity);

/*
 * After the folder was read again: takes over the order, the filter, the marks and the opened folders
 * of the old listing and frees it. Ids change; find the cursor again by its path. The opened folders
 * keep what was read before, until nc_listing_refresh_folder.
 */
void nc_listing_take_over(NcListing *listing, NcListing *old);

/* The opened folder in which an entry lies; false for an entry of the folder itself. */
bool nc_listing_parent(const NcListing *listing, uint32_t id, uint32_t *out);

/* The path of an entry inside of the folder of the listing, for example "photos/2026/sea.jpg". */
NcBytes nc_listing_path(const NcListing *listing, uint32_t id);

/* Finds an entry by that path. */
bool nc_listing_find(const NcListing *listing, const uint8_t *path, size_t path_length, uint32_t *out);

void nc_bytes_free(NcBytes bytes);

/* ---- Finding and marking ---- */

/* The next row, from from_row on and round the end, whose name starts with the text (UTF-8). */
bool nc_listing_find_start(const NcListing *listing, const uint8_t *text, size_t text_length,
                           size_t from_row, size_t *out_row);

bool nc_listing_mark(NcListing *listing, uint32_t id, bool marked);

/* Marks or unmarks the rows from first to last, both included. */
void nc_listing_mark_rows(NcListing *listing, size_t first, size_t last, bool marked);

/*
 * how is an NcMarkAll. Marking all leaves out what is shown in opened folders: a marked folder already
 * stands for its contents.
 */
bool nc_listing_mark_all(NcListing *listing, uint32_t how);

/*
 * Marks or unmarks the shown entries of the folder itself whose names fit a pattern such as
 * "*.jpg; *.png | draft*": several patterns, and behind the bar what to leave out. Text without * and ?
 * fits anywhere in a name. Returns how many fit.
 */
size_t nc_listing_mark_pattern(NcListing *listing, const uint8_t *pattern, size_t pattern_length,
                               bool with_folders, bool marked);

/* The same for all files with the extension of this one. */
size_t nc_listing_mark_same_extension(NcListing *listing, uint32_t id, bool marked);

/*
 * Marks in each of the two listings what the other one does not have, or has in an older state. All
 * earlier marks go. Returns how many are marked.
 */
size_t nc_listing_mark_differences(NcListing *one, NcListing *other);

NcMarks nc_listing_marks(const NcListing *listing);

/*
 * Writes the ids of the marked entries to out, like nc_listing_opened_folders. What lies in a marked
 * folder is left out.
 */
size_t nc_listing_chosen(const NcListing *listing, uint32_t *out, size_t capacity);

/* ---- Looking for files ---- */

/*
 * Looks for files in a folder and everything below it, on threads of its own. What it finds becomes a
 * listing, in which the name of an entry (NcRow.name) is its path below the folder that was searched.
 * All functions for a search may be called from any thread, also while it runs.
 */
typedef struct NcSearch NcSearch;

typedef enum NcKinds {
    NC_KINDS_ALL = 0,
    NC_KINDS_FILES = 1,  /* everything except folders */
    NC_KINDS_FOLDERS = 2
} NcKinds;

/* What to look for. All texts are UTF-8. Full of zeros it finds everything except hidden files. */
typedef struct NcQuery {
    /* Words that all have to be in the path, one of them in the name; or a pattern like that of
       nc_listing_mark_pattern; or a regular expression for the whole path. */
    const uint8_t *name;
    size_t name_length;
    const uint8_t *contents;   /* text in the file; with it only files are found */
    size_t contents_length;
    const uint8_t *extensions; /* such as "pdf, tar.gz" */
    size_t extensions_length;
    uint64_t min_size;         /* bytes; 0 means no limit, here and in the next three */
    uint64_t max_size;
    int64_t changed_after;     /* seconds since 1970-01-01 UTC */
    int64_t changed_before;
    uint8_t kinds;             /* NcKinds */
    bool regex;                /* name and contents are regular expressions */
    bool case_sensitive;
    bool only_here;            /* do not look into the folders below */
    bool hidden;               /* also hidden files */
    bool skip_ignored;         /* leave out what git is told to ignore */
    bool archives;             /* look into archives too; in a folder of an archive this is no question */
} NcQuery;

typedef struct NcSearchProgress {
    uint64_t looked_at;  /* entries of any kind */
    uint64_t found;
    uint64_t unreadable; /* folders and files that could not be read */
    uint64_t version;    /* grows whenever nc_search_listing would give another listing */
    bool running;
    bool cut_off;        /* there was more than is kept */
} NcSearchProgress;

/* Where an entry was found. The texts are UTF-8 and live until the listing changes. */
typedef struct NcFound {
    const uint8_t *place; /* its folder, seen from the one that was searched; empty for that one */
    size_t place_length;
    const uint8_t *line;  /* the first line that fits, or NULL if nobody looked for contents */
    size_t line_length;
    uint64_t line_number; /* the first line of a file has the number 1 */
    uint64_t line_count;  /* how many lines fit; counting ends at 1000 */
} NcFound;

/*
 * Starts to look and returns at once. Returns NULL, with a sentence for the person in error, if a
 * regular expression is wrong. Free it with nc_search_free.
 */
NcSearch *nc_search_start(const uint8_t *folder, size_t folder_length, const NcQuery *query,
                          NcError *error);

/* Ends the search too. Listings that came from it live on. */
void nc_search_free(NcSearch *search);

/* Ends the search. What was found stays. */
void nc_search_stop(const NcSearch *search);

NcSearchProgress nc_search_progress(const NcSearch *search);

/*
 * Everything that was found until now, as a new listing that the caller frees. With many files this
 * takes a moment, so call it on a background thread.
 */
NcListing *nc_search_listing(const NcSearch *search);

/*
 * After something was done with files: what is gone leaves the search, and what an undo has brought
 * back returns. It reads the disk, so call it on a background thread.
 */
void nc_search_look_again(const NcSearch *search);

/* Something that was found has another name now. Both are paths below the folder of the search. */
void nc_search_renamed(const NcSearch *search, const uint8_t *old_path, size_t old_length,
                       const uint8_t *new_path, size_t new_length);

/* Tells where the entry of a listing was found; false, with an empty NcFound, without such an entry. */
bool nc_listing_found(const NcListing *listing, uint32_t id, NcFound *out);

/* ---- What is in a folder ---- */

/* Counts what is in a folder and everything below it, on threads of its own. */
typedef struct NcDigest NcDigest;

/* What a file is for, as far as the ending of its name tells. */
typedef enum NcFileClass {
    NC_CLASS_PICTURES = 0,
    NC_CLASS_VIDEO = 1,
    NC_CLASS_AUDIO = 2,
    NC_CLASS_DOCUMENTS = 3,
    NC_CLASS_CODE = 4,
    NC_CLASS_ARCHIVES = 5,
    NC_CLASS_PROGRAMS = 6,
    NC_CLASS_OTHER = 7
} NcFileClass;

typedef struct NcSum {
    uint64_t files; /* everything except folders */
    uint64_t bytes; /* the sizes of the files; one with several names counts once */
} NcSum;

typedef struct NcDigestEntry {
    const uint8_t *below; /* the path from the folder, in the exact bytes */
    size_t below_length;
    NcSum sum;
    int64_t modified;     /* seconds since 1970-01-01 UTC; 0 for a part */
    bool is_folder;       /* only a part can be one */
} NcDigestEntry;

/* What was known at one moment. The arrays and texts belong to it. */
typedef struct NcDigestView {
    NcSum total;
    uint64_t on_disk;     /* what the files take there */
    uint64_t folders;
    uint64_t unreadable;  /* folders and files that could not be read, so there may be more */
    uint64_t other_disks; /* folders inside that belong to another disk and are not counted */
    NcSum classes[8];     /* by NcFileClass */
    const NcDigestEntry *parts;   /* the largest things that lie directly in the folder */
    size_t part_count;
    const NcDigestEntry *largest; /* the largest files at any depth */
    size_t largest_count;
    const NcDigestEntry *latest;  /* the files that were changed last, without hidden ones */
    size_t latest_count;
    bool running;         /* still counting; until then the numbers only grow */
} NcDigestView;

/* Returns at once. NULL, with a sentence for the person in error, if the folder cannot be read. */
NcDigest *nc_digest_start(const uint8_t *folder, size_t folder_length, NcError *error);

/*
 * Counts only how large some folders inside are, which nc_digest_sum_of and nc_listing_take_sizes then
 * tell. They are paths from the folder. Links are left out, and folders that belong to another disk
 * too, unless other_disks is set. Of a view of it only running and total.files have a meaning.
 */
NcDigest *nc_digest_start_of(const uint8_t *folder, size_t folder_length, const NcText *inside,
                             size_t inside_count, bool other_disks, NcError *error);

/* Ends the counting too, without waiting for the disk. Views live on. */
void nc_digest_free(NcDigest *digest);

/* What is known so far, with at most so many parts. The caller frees it. */
NcDigestView *nc_digest_view(const NcDigest *digest, size_t parts);
void nc_digest_view_free(NcDigestView *view);

/*
 * How much is in one folder that lies directly in this one, or in one of those that were named at the
 * start; false if nothing is known about it.
 */
bool nc_digest_sum_of(const NcDigest *digest, const uint8_t *name, size_t name_length, NcSum *out);

/*
 * Puts what is known by now into the sizes of the folders of a listing. The digest has to be about the
 * same folder. Returns whether something is new. The rows stay where they are, also if they are sorted
 * by size: sort again at the end. A listing that is refreshed keeps the sizes of its folders, except of
 * those in which something came or went.
 */
bool nc_listing_take_sizes(NcListing *listing, const NcDigest *digest);

/* ---- Who uses a disk ---- */

/* NcHolder.whose */
typedef enum NcWhose {
    NC_WHOSE_OTHER = 0,
    NC_WHOSE_OURS = 1,    /* this program itself */
    NC_WHOSE_STARTED = 2  /* something that was started from it, such as a shell in a terminal */
} NcWhose;

/* A program that uses something on a disk. */
typedef struct NcHolder {
    NcText name;          /* its short name, for example "vlc" */
    NcText file;          /* the path of something it has open there; empty on macOS */
    size_t process_count; /* several processes of the same name are one program */
    uint8_t whose;        /* NcWhose */
} NcHolder;

typedef struct NcHolders {
    const NcHolder *holders;
    size_t count;
} NcHolders;

/*
 * Which programs have something open on the disk that is mounted at this folder. Programs of other people
 * and of the system cannot be seen. Asks every program, which can take a tenth of a second. The caller
 * frees the answer.
 */
NcHolders *nc_who_holds(const uint8_t *mounted, size_t mounted_length);
void nc_holders_free(NcHolders *found);

/* ---- Checksums ---- */

typedef enum NcChecksumWay {
    NC_CHECKSUM_MD5 = 0,
    NC_CHECKSUM_SHA1 = 1,
    NC_CHECKSUM_SHA256 = 2,
    NC_CHECKSUM_SHA512 = 3,
} NcChecksumWay;

typedef struct NcChecksum {
    uint8_t bytes[64];
    uint8_t length; /* so many of the bytes count; 0 if there is no sum */
    uint8_t way;    /* an NcChecksumWay */
} NcChecksum;

/*
 * Counts a file in several ways at once; ways has the bit 1 << way for each of them. out has room for four sums, one
 * for each way, and those that were not wanted have the length 0. go_on hears often how many bytes are done and may say
 * no; it may be NULL. Returns false with an error, which is NC_ERROR_STOPPED after a no. Takes long.
 */
bool nc_checksums(const uint8_t *path, size_t path_length, uint32_t ways, NcChecksum *out,
                  bool (*go_on)(void *context, uint64_t done), void *context, NcError *error);

/* The checksum in a text that somebody has copied from a page. false if there is none, or more than one. */
bool nc_checksum_find(const uint8_t *text, size_t text_length, NcChecksum *out);

/* What a list of checksums says about a file. */
typedef struct NcClaim {
    NcText path; /* seen from the folder of the list; empty if there is only a sum */
    NcChecksum sum;
} NcClaim;

typedef struct NcClaims {
    const NcClaim *claims;
    size_t count;
} NcClaims;

/* Whether a file with this name is such a list: SHA256SUMS, film.mkv.md5. */
bool nc_claims_is_name(const uint8_t *name, size_t name_length);
/* Reads such a list. Free it with nc_claims_free. */
NcClaims *nc_claims_read(const uint8_t *text, size_t text_length);
void nc_claims_free(NcClaims *claims);
/* The text of a list, as sha256sum writes it. */
NcBytes nc_claims_write(const NcClaim *claims, size_t count);

/* ---- Links on servers ---- */

/*
 * GVfs, which connects servers on Linux, shows a link to a folder as that folder. The core cannot see the
 * difference, and without the truth it never goes into a folder there: nothing in it could be deleted or
 * copied. So the front end tells it.
 */
typedef struct NcLinks NcLinks;

/* Adds every link of the folder. Returns false if they cannot be known. Called on any thread. */
typedef bool (*NcTellLinks)(const uint8_t *folder, size_t folder_length, NcLinks *links);

/* text is what the link says about where it leads. */
void nc_links_add(NcLinks *links, const uint8_t *name, size_t name_length, const uint8_t *text,
                  size_t text_length);

/* Only the first call counts; the others return false. */
bool nc_links_tell_with(NcTellLinks tell);

/* ---- The folders a person goes to ---- */

/* Remembers visited folders, so that a few letters are enough to find one again. One thread only. */
typedef struct NcVisits NcVisits;

/* Reads them from a file; a missing file is an empty beginning. Free with nc_visits_free. */
NcVisits *nc_visits_open(const uint8_t *file, size_t file_length);
void nc_visits_free(NcVisits *visits);

/* now is in seconds since 1970. */
void nc_visits_add(NcVisits *visits, const uint8_t *folder, size_t folder_length, uint64_t now);
void nc_visits_forget(NcVisits *visits, const uint8_t *folder, size_t folder_length);

/* The best folders for a text, the best one first, with a zero byte after each path. */
NcBytes nc_visits_search(const NcVisits *visits, const uint8_t *text, size_t text_length, uint64_t now,
                         size_t most);

/* Writes the file. The old one stays until the new one is complete. */
bool nc_visits_save(const NcVisits *visits);

/* ---- Archives ---- */

/*
 * An archive is shown like a folder: nc_listing_open and the operations take paths that lead into one, for
 * example "/home/me/photos.zip/2026/sea.jpg". Nothing can be changed in there. The first look at an archive
 * can take long; the listing is then opened on another thread than the one of the window.
 */

/* Whether a file with this name should be opened like a folder. A program or a document may be an archive
 * too, but there it is not what a person expects. Does not look at the disk. */
bool nc_archive_is_name(const uint8_t *name, size_t name_length);

/* The path of the archive that this path leads to or into. Nothing for an ordinary folder. For a file that is
 * no archive, the answer is the file. */
NcBytes nc_archive_of(const uint8_t *path, size_t path_length);

/* How many bytes of an archive are read for a listing that is still being opened, and how many there are.
 * false if nobody reads it just now. path may also lead into the archive, here and in the next one. */
bool nc_archive_progress(const uint8_t *path, size_t path_length, uint64_t *done, uint64_t *all);

/* Nobody wants to see the archive any more: nc_listing_open ends with NC_ERROR_STOPPED. */
void nc_archive_stop_listing(const uint8_t *path, size_t path_length);

/* Whether something in the archive, or in the folder or the file in it, needs a password that nobody has given
 * yet. May wait for the disk, like the two below. */
bool nc_archive_needs_password(const uint8_t *path, size_t path_length, NcError *error);

/* Tries a password. The right one is remembered for this archive until the program ends, and never written to
 * the disk. false with NC_ERROR_WRONG_PASSWORD, or with NC_ERROR_OTHER if this kind of archive cannot be
 * unlocked at all. */
bool nc_archive_unlock(const uint8_t *path, size_t path_length,
                       const uint8_t *password, size_t password_length, NcError *error);

/* Asked again and again during a long call, on its thread; false ends the call. */
typedef bool (*NcGoOn)(void *context);

/*
 * Copies one file out of an archive into a folder for temporary files, to show it or to open it with a
 * program. Returns the path of the copy, which keeps its name and cannot be written to. Asking again gives
 * the same copy. The folder is made if it is missing; the caller removes it at the end.
 *
 *   largest  files with more bytes are refused with NC_ERROR_TOO_LARGE
 *   go_on    may be NULL
 */
NcBytes nc_archive_take_out(const uint8_t *path, size_t path_length,
                            const uint8_t *folder, size_t folder_length,
                            uint64_t largest, NcGoOn go_on, void *context, NcError *error);

/*
 * For other programs, which can only read what is on the disk: files and folders, also from several archives.
 *
 * nc_archive_places_outside tells at once where the copies are going to be, one path for each of paths with a
 * zero byte between them. What is in no archive keeps its path. nc_archive_give_out puts the copies there. A
 * place has everything or nothing, so another program may look at it at any time. What is there already stays.
 *
 *   largest  more bytes together are refused with NC_ERROR_TOO_LARGE
 *   go_on    may be NULL
 */
NcBytes nc_archive_places_outside(const NcText *paths, size_t count,
                                  const uint8_t *folder, size_t folder_length);
bool nc_archive_give_out(const NcText *paths, size_t count,
                         const uint8_t *folder, size_t folder_length,
                         uint64_t largest, NcGoOn go_on, void *context, NcError *error);

/* What an archive or a package says about itself. */

typedef enum NcSort {
    NC_SORT_ARCHIVE = 0,  /* files that somebody has packed */
    NC_SORT_ONE_FILE = 1, /* one compressed file */
    NC_SORT_DEBIAN = 2,
    NC_SORT_RPM = 3,
    NC_SORT_ARCH = 4,
    NC_SORT_JAVA = 5,
    NC_SORT_ANDROID = 6,
    NC_SORT_PYTHON = 7,
    NC_SORT_DISC = 8,
} NcSort;

/* Something that lies directly in the archive. */
typedef struct NcTop {
    NcText name;
    uint64_t files; /* itself included if it is one */
    uint64_t size;  /* bytes of all of them */
    bool is_folder;
} NcTop;

/* Texts that it does not have are empty. All of them are UTF-8 except the names and the paths. */
typedef struct NcAbout {
    NcText name;
    NcText version;
    NcText summary;     /* one line */
    NcText description; /* several lines */
    NcText maker;
    NcText license;
    NcText homepage;
    NcText architecture;
    const NcText *needs; /* other packages, or what an app may do on a phone */
    size_t need_count;
    const NcTop *top; /* the first level, the largest first */
    size_t top_count;
    const NcText *paths; /* the first files of a package */
    size_t path_count;
    uint64_t installed; /* bytes that it says it will take; 0 if it does not */
    uint64_t files;
    uint64_t folders;
    uint64_t size;  /* bytes of all files */
    uint8_t sort;   /* NcSort */
    bool is_locked; /* something in it needs a password */
    bool is_cut;    /* there is more that was not read */
} NcAbout;

/* Whether nc_about_read can say something about a file with this name. */
bool nc_about_is_name(const uint8_t *name, size_t name_length);
/*
 * Reads all of it once, which can take long for a large one. After a no of go_on the rest is left out, and what was
 * found until then is the answer. The caller frees it.
 */
NcAbout *nc_about_read(const uint8_t *path, size_t path_length, NcGoOn go_on, void *context, NcError *error);
void nc_about_free(NcAbout *about);

/* ---- Changing texts ---- */

/* A text file that somebody changes in the window. Use it on one thread at a time. */
typedef struct NcTextFile NcTextFile;

/*
 * Reads a file of at most so many bytes. The text is UTF-8 with only \n between its lines, whatever the file
 * has; the caller frees it. Error codes besides those of the system: NC_ERROR_TOO_LARGE, NC_ERROR_NOT_TEXT.
 */
NcTextFile *nc_text_open(const uint8_t *path, size_t path_length, uint64_t largest, NcBytes *text,
                         NcError *error);

/*
 * Writes the whole text into the file and waits until it is safe on the disk. The ends of the lines, the mark at
 * the beginning, permissions, attributes and the owner stay as they are, and so do links. If it fails, the file
 * has its old text.
 *
 * NC_ERROR_CHANGED if somebody else has written something into the file since it was read or saved, and
 * NC_ERROR_NOT_FOUND if it is gone. With anyway the text is written in these cases too.
 */
bool nc_text_save(NcTextFile *file, const uint8_t *text, size_t text_length, bool anyway, NcError *error);

/* Whether the file may have changed since it was read or saved. Asks the disk, but does not read the file. */
bool nc_text_is_outdated(const NcTextFile *file);
void nc_text_free(NcTextFile *file);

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
NC_CHECK(offsetof(NcRow, depth) == 63);
NC_CHECK(sizeof(NcBytes) == 16);
NC_CHECK(sizeof(NcTop) == 40);
NC_CHECK(sizeof(NcAbout) == 216);
NC_CHECK(offsetof(NcAbout, sort) == 208);
NC_CHECK(sizeof(NcMarks) == 32);
#endif
#undef NC_CHECK

#ifdef __cplusplus
}
#endif

#endif /* NATIVE_COMMANDER_H */
