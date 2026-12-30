/*
 * The C interface to everything that changes files: copy, move, trash, delete, rename, create, pack, undo.
 *
 * A program has one NcEngine. It gives commands, which return at once, and looks at what is going on
 * through views. A view is a picture of one moment: it never changes, and the caller frees it.
 *
 * A copy or a move starts as a plan. The plan counts in the background and finds every taken name
 * before anything is touched. nc_plan_start turns it into a job. All other commands make a job at once.
 *
 * Ownership
 *   nc_engine_new, nc_plan_view, nc_jobs_view and nc_expected_view give an object to the caller, who
 *   ends its life with the function of the same name and _free.
 *   Every NcText belongs to the view it came from and is valid until that view is freed.
 *   Texts passed in are read during the call and not kept.
 *
 * Texts
 *   Paths and names are the exact bytes of the system. They need not be valid UTF-8 and have no zero
 *   byte at the end. Reasons and the names of disks are valid UTF-8.
 *   A list of paths or names is one text with a zero byte between two of them. One more zero byte at
 *   the end is allowed.
 *
 * Threads
 *   All functions may be called on any thread, also at the same time, except the _free functions:
 *   nobody may use an object while or after it is freed.
 *   No function waits for a disk, except nc_engine_new, nc_engine_free, nc_expected_view and
 *   nc_mode_summary, which may wait for a short moment.
 *
 * Errors
 *   Every function accepts a null pointer for every parameter and any number for an id, a place in a
 *   list or a kind. It then does nothing and returns NULL, 0 or false. No Rust panic leaves the
 *   library. A function that returns false has filled its out with zeros.
 *   The number of a plan or a job is never 0, so 0 means that there is none.
 *   A command that is refused says why in its NcError: code NC_ERROR_INVALID_ARGUMENT and a message.
 */
#ifndef NATIVE_COMMANDER_OPS_H
#define NATIVE_COMMANDER_OPS_H

#include "native_commander.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NcEngine NcEngine;
typedef struct NcPlanView NcPlanView;
typedef struct NcJobsView NcJobsView;
typedef struct NcExpectedView NcExpectedView;
typedef struct NcStepsView NcStepsView;

/* What a plan does. */
typedef enum NcTransferKind {
    NC_TRANSFER_COPY = 0,
    NC_TRANSFER_MOVE = 1,
    NC_TRANSFER_UNPACK = 2 /* the sources are archives, and what is in them is copied. An archive with several
                              things gets a folder with its name */
} NcTransferKind;

/* NcPlan.state */
typedef enum NcPlanState {
    NC_PLAN_COUNTING = 0, /* the numbers still grow, conflicts are not known yet */
    NC_PLAN_READY = 1,
    NC_PLAN_FAILED = 2    /* the destination cannot be used, see NcPlan.failure */
} NcPlanState;

/* How what has a name compares to what wants it: NcConflict.relation */
typedef enum NcRelation {
    NC_RELATION_IDENTICAL = 0,           /* two files of the same size and time */
    NC_RELATION_SOURCE_NEWER = 1,
    NC_RELATION_SOURCE_OLDER = 2,
    NC_RELATION_DIFFERENT_SAME_TIME = 3,
    NC_RELATION_FOLDER_OVER_FILE = 4,    /* a folder wants the name of a file */
    NC_RELATION_FILE_OVER_FOLDER = 5,
    NC_RELATION_BOTH_FOLDERS = 6,
    NC_RELATION_SAME_ITEM = 7            /* both paths lead to the very same thing */
} NcRelation;

/* What to do about a taken name. */
typedef enum NcAnswer {
    NC_ANSWER_NONE = 0,         /* nobody has decided: the job will ask. Not to be passed in. */
    NC_ANSWER_SKIP = 1,
    NC_ANSWER_REPLACE = 2,      /* the target goes to the trash; not for two folders */
    NC_ANSWER_KEEP_BOTH = 3,    /* the source gets a free name like "photo (2).jpg" */
    NC_ANSWER_MERGE = 4,        /* only for two folders */
    NC_ANSWER_REPLACE_WHOLE = 5 /* only for two folders: the old one goes to the trash as a whole */
} NcAnswer;

/* What is known about the contents of two files: NcConflict.contents */
typedef enum NcContents {
    NC_CONTENTS_UNKNOWN = 0, /* nobody asked */
    NC_CONTENTS_COMPARING = 1,
    NC_CONTENTS_SAME = 2,
    NC_CONTENTS_DIFFERENT = 3,
    NC_CONTENTS_UNREADABLE = 4
} NcContents;

/* What will not work, known before the start: NcProblem.kind */
typedef enum NcProblemKind {
    NC_PROBLEM_INTO_ITSELF = 0,       /* the destination is inside this folder; left out */
    NC_PROBLEM_ALREADY_THERE = 1,     /* it is where it should be moved to; left out */
    NC_PROBLEM_NAME_NOT_POSSIBLE = 2, /* the disk cannot store this name; left out */
    NC_PROBLEM_SAME_NAME = 3,         /* another source has this name there; gets a free name */
    NC_PROBLEM_UNREADABLE = 4,
    NC_PROBLEM_TOO_LARGE = 5,         /* larger than the file system allows; left out */
    NC_PROBLEM_NOT_A_FILE = 6,        /* a named pipe, a socket, a device; left out */
    NC_PROBLEM_MISSING = 7,
    NC_PROBLEM_NO_TRASH = 8,          /* what is replaced there would be deleted for good, see
                                         nc_plan_allow_replacing_for_good */
    NC_PROBLEM_LEADS_OUT = 9,         /* a link or a path in an archive that leads out of it; left out */
    NC_PROBLEM_LOCKED = 10,           /* an archive that needs a password: nc_archive_unlock, then
                                         nc_plan_look_again. Without it, only what is not locked comes out */
    NC_PROBLEM_NOT_AN_ARCHIVE = 11    /* or a damaged one; left out */
} NcProblemKind;

/* NcJob.kind and NcLabel.kind */
typedef enum NcJobKind {
    NC_JOB_COPY = 0,
    NC_JOB_MOVE = 1,
    NC_JOB_TRASH = 2,
    NC_JOB_DELETE = 3,
    NC_JOB_RENAME = 4,
    NC_JOB_MAKE_FOLDER = 5,
    NC_JOB_MAKE_FILE = 6,
    NC_JOB_UNDO = 7,
    NC_JOB_REDO = 8,
    NC_JOB_UNPACK = 9,
    NC_JOB_PACK = 10,
    NC_JOB_WRITE_FILE = 11,
    NC_JOB_MODE = 12
} NcJobKind;

/* NcJob.state */
typedef enum NcJobState {
    NC_STATE_WAITING = 0,            /* another job uses the disk NcJob.waits_for */
    NC_STATE_RUNNING = 1,
    NC_STATE_PAUSED = 2,
    NC_STATE_FINISHING = 3,          /* everything is copied, the disk is still storing it */
    NC_STATE_NEEDS_ANSWER = 4,       /* everything that needs no answer is done */
    NC_STATE_DONE = 5,
    NC_STATE_DONE_WITH_FAILURES = 6,
    NC_STATE_CANCELLED = 7,
    NC_STATE_INTERRUPTED = 8,        /* cut off when the program ended or crashed: waits for
                                        nc_job_resume or nc_job_clean_up */
    NC_STATE_AWAY = 9                /* the disk or network folder NcJob.waits_for is not there any
                                        more. The job goes on by itself when it is back; nc_job_resume
                                        looks at once, nc_job_cancel gives up */
} NcJobState;

/* NcFailure.kind */
typedef enum NcFailureKind {
    NC_FAILURE_SYSTEM = 0,       /* see os_code */
    NC_FAILURE_NO_TRASH = 1,     /* there is no trash on this disk; nothing was deleted */
    NC_FAILURE_CHANGED = 2,      /* somebody else has changed or replaced it in the meantime */
    NC_FAILURE_TAKEN = 3,        /* the name is taken */
    NC_FAILURE_NOT_POSSIBLE = 4,
    NC_FAILURE_MISSING = 5,      /* it is not there any more */
    NC_FAILURE_LOCKED = 6,       /* it needs a password */
    NC_FAILURE_DAMAGED = 7       /* the copy was not the same as the source */
} NcFailureKind;

/* Something that is not quite as it should be, although the file is fine: NcNote.kind */
typedef enum NcNoteKind {
    NC_NOTE_DETAILS = 0,           /* permissions, dates or the like could not be copied */
    NC_NOTE_CHANGED_MEANWHILE = 1, /* the source was changed while it was copied */
    NC_NOTE_NO_JOURNAL = 2,        /* the job cannot be undone or continued after a crash */
    NC_NOTE_NOT_CONFIRMED = 3,     /* the disk did not confirm in time that everything is stored */
    NC_NOTE_LEFT_BEHIND = 4        /* ended while the disk was away: something unfinished may still be in
                                      this folder */
} NcNoteKind;

typedef struct NcFailure {
    NcText path;
    NcText reason;   /* for people, in English */
    int32_t os_code; /* errno, or 0 */
    uint8_t kind;    /* NcFailureKind */
} NcFailure;

typedef struct NcVolume {
    NcText name;        /* for people, for example the name of a USB stick */
    NcText file_system; /* for example "btrfs" */
    NcText root;        /* the folder where it is attached */
    NcText disk;        /* the name of the (first) physical disk; empty if not known */
    uint64_t free;      /* bytes that this person can still store */
} NcVolume;

/* Which copies are read back from the disk and compared with their sources. Not those that share their
 * blocks with the source, and nothing that comes out of an archive. */
typedef enum NcCheck {
    NC_CHECK_NEVER = 0,
    NC_CHECK_MOVES = 1, /* of a move to another disk, before the sources are removed; the usual one */
    NC_CHECK_ALWAYS = 2,
} NcCheck;

/* How exactly to copy or to move. */
typedef struct NcManner {
    NcText without;        /* UTF-8: names inside the sources that are left out, with * and ?, separated by
                              semicolons; empty for a move */
    uint8_t check;         /* NcCheck */
    bool make_destination; /* the destination is made if it does not exist, with the folders above it */
} NcManner;

typedef struct NcPlan {
    uint64_t version;      /* changes with the destination and the name; needed for answers */
    uint64_t files;        /* in all sources: everything that is not a folder */
    uint64_t folders;
    uint64_t bytes;
    uint64_t left_out;     /* files and folders that NcManner.without leaves out */
    uint64_t files_to_do;  /* what is left with the answers given so far */
    uint64_t bytes_to_do;
    uint64_t bytes_needed; /* at the destination; 0 for a move on one disk */
    size_t conflict_count;
    size_t undecided_count; /* conflicts without an answer */
    size_t problem_count;
    size_t from_count;     /* file systems on which the sources are */
    NcFailure failure;     /* only with NC_PLAN_FAILED */
    uint8_t kind;          /* NcTransferKind */
    uint8_t state;         /* NcPlanState */
    bool fits;             /* bytes_needed are free now */
    bool has_trash;        /* what is replaced can go to a trash */
    bool makes_destination; /* it does not exist yet */
} NcPlan;

/* A taken name: in a plan, or as a question of a job. */
typedef struct NcConflict {
    NcText source;                 /* full path of what wants the name */
    NcText target;                 /* full path of what has it */
    uint64_t source_size;          /* bytes; of a folder: with everything in it */
    uint64_t target_size;          /* bytes; 0 for a folder */
    int64_t source_modified_seconds;
    int64_t target_modified_seconds;
    uint64_t vanishing;            /* two folders: files that only the target has, which
                                      NC_ANSWER_REPLACE_WHOLE would take away; needs has_vanishing */
    uint32_t source_modified_nanos;
    uint32_t target_modified_nanos;
    uint32_t question;             /* for nc_job_answer; 0 in a plan */
    uint8_t relation;              /* NcRelation */
    uint8_t answer;                /* NcAnswer; always NC_ANSWER_NONE in a question */
    uint8_t contents;              /* NcContents */
    uint8_t source_kind;           /* NcKind */
    uint8_t target_kind;           /* NcKind */
    bool has_vanishing;            /* false while it is being counted, and in a question */
    bool holds_source;             /* the target contains the source: it cannot be replaced */
} NcConflict;

typedef struct NcProblem {
    NcText path;
    uint8_t kind; /* NcProblemKind */
} NcProblem;

typedef struct NcAmount {
    uint64_t total;   /* grows while NcJob.counting */
    uint64_t done;    /* bytes count once they have reached the disk */
    uint64_t skipped;
    uint64_t failed;
} NcAmount;

typedef struct NcJob {
    uint64_t id;
    uint64_t items;             /* how many a person selected */
    NcAmount files;
    NcAmount bytes;
    uint64_t checked;           /* copies that were read back and are right */
    uint64_t speed;             /* bytes per second; 0 while unknown */
    uint64_t remaining_seconds; /* needs has_remaining */
    NcText folder;              /* the destination, or the folder of the items; empty for an undo */
    NcText first_name;          /* the name of the first item */
    NcText current;             /* full path of what it works on; may be empty */
    NcText waits_for;           /* the name of a disk, only with NC_STATE_WAITING and NC_STATE_AWAY */
    size_t failure_count;
    size_t failed_source_count; /* selected items that did not work completely */
    size_t note_count;
    size_t question_count;
    size_t created_count;       /* new things directly in the destination */
    uint8_t kind;               /* NcJobKind */
    uint8_t state;              /* NcJobState */
    bool counting;
    bool has_remaining;
    bool can_retry;             /* nc_job_retry_failed has something to do */
    bool checking;              /* it is reading copies back just now */
} NcJob;

typedef struct NcNote {
    NcText first;   /* the path of the first file it is about */
    uint64_t count; /* how many there are */
    uint8_t kind;   /* NcNoteKind */
} NcNote;

/* What an undo or a redo would be about. */
typedef struct NcLabel {
    NcText first_name;
    uint64_t items;
    uint8_t kind; /* NcJobKind of the job that would be undone or repeated */
} NcLabel;

/* What can still be done about a step of the past. */
typedef enum NcStepState {
    NC_STEP_CAN_UNDO = 0,
    NC_STEP_CAN_REDO = 1, /* it was undone */
    NC_STEP_UNDONE = 2,   /* it was undone, and something else was done after that */
    NC_STEP_FINAL = 3,    /* it cannot be undone, for example because it deleted something for good */
    NC_STEP_BUSY = 4,     /* it is being undone or repeated right now */
} NcStepState;

/* Something that was done with files, now or in an earlier run of the program. */
typedef struct NcStep {
    NcText first_name;
    NcText new_name;  /* the name that the first item was to get in the folder to */
    NcText from;      /* the folder of the first item */
    NcText to;        /* empty for a job that brings nothing anywhere */
    uint64_t id;      /* names the step, also after a restart of the program */
    uint64_t items;
    uint64_t started; /* in seconds since 1970 */
    uint8_t kind;     /* NcJobKind */
    uint8_t state;    /* NcStepState */
} NcStep;

/* Something that a job will create in a folder. */
typedef struct NcExpected {
    NcText name;
    uint64_t job;
    uint64_t bytes_total;
    uint64_t bytes_done;
    bool is_folder;
} NcExpected;

/* ---- The engine ------------------------------------------------------------------------------- */

/*
 * Called on a thread of the library whenever something changed, at most about twenty times in a second.
 * It says only that: ask for a new view then, best on the thread of the window. Return quickly.
 */
typedef void (*NcNotify)(void *context);

/*
 * Starts the engine. Jobs that were cut off earlier are in the first nc_jobs_view.
 *
 *   state_folder  a folder of the program for its journals; made if it is missing
 *   trash_home    the folder in which the trash of the person is: XDG_DATA_HOME, or ~/.local/share.
 *                 Not used on macOS, where the system has its own trash, but not to be left out
 *   notify        may be NULL; context is handed to it as it is
 *   error         filled in on success (NC_OK) and on failure; may be NULL
 *
 * Returns NULL if a path is missing or relative. If the state folder cannot be written, everything
 * works but nothing can be undone, and every job has the note NC_NOTE_NO_JOURNAL.
 */
NcEngine *nc_engine_new(const uint8_t *state_folder, size_t state_folder_length,
                        const uint8_t *trash_home, size_t trash_home_length,
                        NcNotify notify, void *context, NcError *error);

/*
 * Stops all jobs at the next safe point and ends the engine. Unfinished jobs are offered again after
 * the next start. notify is not called any more after this returns. Views stay valid until they are
 * freed. Not to be called while notify runs and waits for this very call.
 */
void nc_engine_free(NcEngine *engine);

/* ---- Plans ------------------------------------------------------------------------------------ */

/*
 * Starts to count what a copy or a move would mean. Nothing is changed.
 *
 *   kind         NcTransferKind
 *   sources      a list of full paths
 *   destination  the full path of an existing folder
 *   new_name     another name there, only for a single source; NULL or empty for the same name
 *
 * `manner` may be NULL for the usual one: a move to another disk is checked, nothing is left out, and
 * the destination must exist.
 *
 * Returns the number of the plan, or 0 if it was refused.
 */
uint64_t nc_plan_new(NcEngine *engine, uint32_t kind,
                     const uint8_t *sources, size_t sources_length,
                     const uint8_t *destination, size_t destination_length,
                     const uint8_t *new_name, size_t new_name_length,
                     const NcManner *manner, NcError *error);

/*
 * Another destination or name. Cheap enough for every key that a person types: the sources are not
 * counted again. All answers are forgotten and NcPlan.version changes. If it is refused, the plan
 * stays as it was. An empty name means the name of the source again.
 */
bool nc_plan_set_destination(NcEngine *engine, uint64_t plan, const uint8_t *path, size_t path_length,
                             NcError *error);
bool nc_plan_set_new_name(NcEngine *engine, uint64_t plan, const uint8_t *name, size_t name_length,
                          NcError *error);

/* Another NcCheck. Nothing else changes and the answers stay. False if there is no such check. */
bool nc_plan_set_check(NcEngine *engine, uint64_t plan, uint32_t check);

/*
 * Decides about taken names: one, all of one NcRelation, or all. version is the one of the NcPlan that
 * the person has seen; with an old one nothing happens. Only conflicts for which the answer is
 * possible are changed: NC_ANSWER_REPLACE for all leaves two folders merged.
 *
 * nc_plan_answer returns whether the answer was accepted, the others return for how many it was.
 */
bool nc_plan_answer(NcEngine *engine, uint64_t plan, uint64_t version, size_t conflict,
                    uint32_t answer);
size_t nc_plan_answer_relation(NcEngine *engine, uint64_t plan, uint64_t version, uint32_t relation,
                               uint32_t answer);
size_t nc_plan_answer_all(NcEngine *engine, uint64_t plan, uint64_t version, uint32_t answer);

/*
 * Whether what is replaced may be deleted for good, because the destination has no trash (NcPlan.
 * has_trash). Without it, nothing is replaced there. Forgotten when the destination changes.
 */
void nc_plan_allow_replacing_for_good(NcEngine *engine, uint64_t plan, bool allow);

/* Reads both files of a conflict. The result comes in NcConflict.contents of a later view. */
bool nc_plan_compare_contents(NcEngine *engine, uint64_t plan, uint64_t version, size_t conflict);

/* Compares again, after something else has changed: an archive got its password. The answers are forgotten. */
void nc_plan_look_again(NcEngine *engine, uint64_t plan);

/* Forgets a plan. */
void nc_plan_discard(NcEngine *engine, uint64_t plan);

/*
 * Turns a plan into a job, also one that is still counting. The plan is gone afterwards. Names that
 * nobody has decided about become questions of the job. Returns the number of the job, or 0 if there
 * is no such plan.
 */
uint64_t nc_plan_start(NcEngine *engine, uint64_t plan);

/* The plan as it is now. NULL if there is no such plan, for example because it was started. */
NcPlanView *nc_plan_view(NcEngine *engine, uint64_t plan);
void nc_plan_view_free(NcPlanView *view);

bool nc_plan_view_plan(const NcPlanView *view, NcPlan *out);
/* The file system of the destination. false while it is not known or if there is none. */
bool nc_plan_view_to(const NcPlanView *view, NcVolume *out);
/* The file systems of the sources, from 0 to NcPlan.from_count. */
bool nc_plan_view_from(const NcPlanView *view, size_t index, NcVolume *out);
bool nc_plan_view_problem(const NcPlanView *view, size_t index, NcProblem *out);
/*
 * Describes up to count conflicts, beginning with the one at first, in an array of at least that
 * length. Returns how many were written. The place of a conflict in the whole list is its number for
 * nc_plan_answer.
 */
size_t nc_plan_view_conflicts(const NcPlanView *view, size_t first, size_t count, NcConflict *out);

/* ---- Jobs without a plan ---------------------------------------------------------------------- */

/* Each returns the number of the job, or 0 if it was refused. paths is a list of full paths. */

/* Moves things to the trash. Where there is none, they stay and fail with NC_FAILURE_NO_TRASH. */
uint64_t nc_engine_trash(NcEngine *engine, const uint8_t *paths, size_t paths_length, NcError *error);
/* There is no way back from this. */
uint64_t nc_engine_delete_for_good(NcEngine *engine, const uint8_t *paths, size_t paths_length,
                                   NcError *error);
/*
 * Gives each path the new name at the same place in the second list, in the same folder. Names may
 * change places: "a" to "b" and "b" to "a".
 */
uint64_t nc_engine_rename(NcEngine *engine, const uint8_t *paths, size_t paths_length,
                          const uint8_t *new_names, size_t new_names_length, NcError *error);
/* inside may be "a/b/c": all folders on the way are made as well. */
uint64_t nc_engine_make_folder(NcEngine *engine, const uint8_t *parent, size_t parent_length,
                               const uint8_t *inside, size_t inside_length, NcError *error);
uint64_t nc_engine_make_file(NcEngine *engine, const uint8_t *parent, size_t parent_length,
                             const uint8_t *name, size_t name_length, NcError *error);
/*
 * Makes a file with contents that the caller has in its memory, which are copied. If the name is taken, the
 * file gets a free one; the job says which in what it has created.
 */
uint64_t nc_engine_write_file(NcEngine *engine, const uint8_t *parent, size_t parent_length,
                              const uint8_t *name, size_t name_length, const uint8_t *contents,
                              size_t contents_length, NcError *error);

/*
 * Which permissions to give and which to take, with the bits of chmod: 0644, and 07000 for the special ones.
 * All other bits stay as they are, so it fits many files that are not alike. An exact mode: give it and take
 * 07777.
 */
typedef struct NcModeChange {
    uint32_t give; /* set afterwards, also if they are in take */
    uint32_t take;
    bool inside;   /* also for everything in the folders; files in there keep their x and special bits */
} NcModeChange;

/* What the permissions of several files and folders have in common. */
typedef struct NcModeSummary {
    uint32_t all;     /* bits that all of them have */
    uint32_t any;     /* bits that at least one of them has */
    uint64_t files;   /* everything that is neither a folder nor a link */
    uint64_t folders; /* without what is in them */
    uint64_t links;   /* they have no permissions of their own, and nothing changes them */
    uint64_t foreign; /* belong to somebody else, so that only an administrator can change them */
    uint64_t unknown; /* are not there any more */
} NcModeSummary;

/* Links are left out. */
uint64_t nc_engine_change_mode(NcEngine *engine, const uint8_t *paths, size_t paths_length,
                               const NcModeChange *change, NcError *error);
/* Asks the disk. False if none of them is there. */
bool nc_mode_summary(const uint8_t *paths, size_t paths_length, NcModeSummary *out);

/* The kinds of archives that can be made. */
typedef enum NcPackFormat {
    NC_PACK_ZIP = 0,
    NC_PACK_7Z = 1,
    NC_PACK_TAR_GZ = 2,
    NC_PACK_TAR_XZ = 3,
    NC_PACK_TAR_ZST = 4,
    NC_PACK_TAR = 5
} NcPackFormat;

typedef enum NcPackLevel {
    NC_PACK_FAST = 0,
    NC_PACK_NORMAL = 1,
    NC_PACK_BEST = 2
} NcPackLevel;

/*
 * Makes an archive. It appears with its name only when it is complete.
 *
 *   sources   a list of full paths
 *   folder    the full path of an existing folder for the archive
 *   name      with its ending
 *   password  UTF-8; NULL or empty for none. Only for NC_PACK_ZIP
 *   format    NcPackFormat
 *   level     NcPackLevel
 *   replace   what has the name now goes to the trash; otherwise the archive gets a free name
 */
uint64_t nc_engine_pack(NcEngine *engine, const uint8_t *sources, size_t sources_length,
                        const uint8_t *folder, size_t folder_length,
                        const uint8_t *name, size_t name_length,
                        const uint8_t *password, size_t password_length,
                        uint32_t format, uint32_t level, bool replace, NcError *error);

/* A name for a new archive of these things, without its ending. */
NcBytes nc_pack_proposed_name(const uint8_t *sources, size_t sources_length);

/* Return the number of the job, or 0 if there is nothing to undo or to repeat. */
uint64_t nc_engine_undo(NcEngine *engine);
uint64_t nc_engine_redo(NcEngine *engine);

/*
 * The same for one step of nc_steps_view, whatever was done after it. What later jobs have changed
 * stays as it is, and the job says so. 0 if this is not possible for the step.
 */
uint64_t nc_engine_undo_step(NcEngine *engine, uint64_t step);
uint64_t nc_engine_redo_step(NcEngine *engine, uint64_t step);

/* ---- Comparing two folders --------------------------------------------------------------------- */

/*
 * What is different between two folders with everything in them, and what to do about it. All of it happens on
 * threads of its own; ask for the view until it no longer runs. Every thread may call these functions, but
 * nobody may use a comparison while it is freed.
 */
typedef struct NcComparison NcComparison;

typedef enum NcHand {
    NC_HAND_LEFT = 0,
    NC_HAND_RIGHT = 1
} NcHand;

/* How two things with the same name compare. */
typedef enum NcDifference {
    NC_DIFFERENCE_SAME = 0,
    NC_DIFFERENCE_ONLY_LEFT = 1,
    NC_DIFFERENCE_ONLY_RIGHT = 2,
    NC_DIFFERENCE_LEFT_NEWER = 3,
    NC_DIFFERENCE_RIGHT_NEWER = 4,
    NC_DIFFERENCE_DIFFERENT = 5, /* and nobody can say which one is newer */
    NC_DIFFERENCE_KINDS = 6,     /* a file on one side is a folder or a link on the other */
    NC_DIFFERENCE_UNREADABLE = 7 /* on at least one side, so nobody knows; no wish is possible */
} NcDifference;

/* What to do with one line. Whatever is replaced or deleted goes to the trash. */
typedef enum NcWish {
    NC_WISH_NOTHING = 0,
    NC_WISH_TO_RIGHT = 1,
    NC_WISH_TO_LEFT = 2,
    NC_WISH_DELETE_LEFT = 3,
    NC_WISH_DELETE_RIGHT = 4
} NcWish;

/* What the lines get as their first wish. */
typedef enum NcCourse {
    NC_COURSE_TO_RIGHT = 0, /* the right folder gets what is new on the left */
    NC_COURSE_BOTH_WAYS = 1,
    NC_COURSE_TO_LEFT = 2
} NcCourse;

typedef struct NcSide {
    uint64_t size;    /* bytes; of a folder: of everything in it */
    uint64_t files;   /* 1 for everything that is not a folder; of a folder: how many are in it */
    int64_t modified; /* seconds since 1970-01-01 UTC */
    uint8_t kind;     /* NcKind */
    bool is_there;    /* if not, everything else is 0 */
} NcSide;

/* A folder that is only on one side is one line, with everything in it. */
typedef struct NcComparisonLine {
    NcText below;     /* the path from the folders */
    NcSide left;
    NcSide right;
    uint8_t difference; /* NcDifference */
    uint8_t wish;       /* NcWish */
    bool is_open;       /* the contents still have to be read, so the difference may change */
} NcComparisonLine;

typedef struct NcComparisonLines {
    const NcComparisonLine *lines;
    size_t count;
} NcComparisonLines;

typedef struct NcTally {
    uint64_t lines;
    uint64_t files; /* also those in folders */
    uint64_t bytes;
} NcTally;

typedef struct NcComparisonView {
    uint64_t files[2];       /* what was found on each side, by NcHand */
    uint64_t to_read;        /* bytes of the files whose contents are compared */
    uint64_t read;
    uint64_t differences[8]; /* lines, by NcDifference */
    NcTally wishes[5];       /* by NcWish: what will be copied or deleted */
    uint64_t newer_lost;     /* lines whose wish replaces something newer by something older */
    uint64_t version;        /* grows with every change of the lines */
    bool running;
    bool matched;            /* the lines are there; before that there are none */
} NcComparisonView;

/*
 * Returns at once. NULL, with a sentence for the person in error, if one of the folders cannot be read, if
 * one is inside the other, or if both are the same.
 *   contents  reads files of the same size, whatever their times say; otherwise size and time decide
 *   without   what is left out, as in "node_modules; .*"; NULL or empty for nothing. Copying leaves it out
 *             too, and a folder with something in it that was left out is never deleted by a first wish
 */
NcComparison *nc_comparison_start(const uint8_t *left, size_t left_length,
                                  const uint8_t *right, size_t right_length, bool contents,
                                  const uint8_t *without, size_t without_length, NcError *error);
void nc_comparison_free(NcComparison *comparison);

NcComparisonView nc_comparison_view(const NcComparison *comparison);

/* Which differences are shown, as bits: 1 << NC_DIFFERENCE_ONLY_LEFT. Returns how many lines that are. */
size_t nc_comparison_show(const NcComparison *comparison, uint32_t mask);
size_t nc_comparison_count(const NcComparison *comparison);

/* Some of the lines that are shown. The caller frees them. */
NcComparisonLines *nc_comparison_lines(const NcComparison *comparison, size_t from, size_t count);
void nc_comparison_lines_free(NcComparisonLines *lines);

/*
 * New first wishes for all lines, by NcCourse. Without mirror nothing is replaced that is newer or that nobody
 * can judge, and nothing is deleted. With it one side becomes the same as the other. There is no mirror
 * both ways.
 */
bool nc_comparison_arrange(const NcComparison *comparison, uint32_t course, bool mirror);

/* A wish for some of the shown lines. Returns how many of them can have it. */
size_t nc_comparison_wish(const NcComparison *comparison, const size_t *lines, size_t count,
                          uint32_t wish);
/* The next wish that a shown line can have. */
bool nc_comparison_wish_next(const NcComparison *comparison, size_t line);

/*
 * A plan for everything that is wanted on one side (NcHand); 0 if that is nothing. It is a plan like any other.
 * Everything keeps its way below the folder. What is replaced is what the comparison has seen: if something
 * else is there by now, it is a conflict without an answer.
 */
uint64_t nc_comparison_plan(NcEngine *engine, const NcComparison *comparison, uint32_t hand,
                            uint32_t check, NcError *error);

/* What is to be deleted on one side, as a list of paths for nc_engine_trash. */
NcBytes nc_comparison_unwanted(const NcComparison *comparison, uint32_t hand);

/* ---- Commands for jobs ------------------------------------------------------------------------ */

void nc_job_pause(NcEngine *engine, uint64_t job);
/* Lets a paused or an interrupted job go on, and one whose disk is away look for it at once. */
void nc_job_resume(NcEngine *engine, uint64_t job);
/* What is complete stays, what is unfinished is removed. */
void nc_job_cancel(NcEngine *engine, uint64_t job);
/* Starts a waiting job although its disk is busy. */
void nc_job_start_now(NcEngine *engine, uint64_t job);
/* Ends an interrupted job: removes its unfinished files. The rest stays and can be undone. */
void nc_job_clean_up(NcEngine *engine, uint64_t job);

/* Answers one question (NcConflict.question). false if the answer is not possible. */
bool nc_job_answer(NcEngine *engine, uint64_t job, uint32_t question, uint32_t answer);
/* The same answer for all open questions for which it is possible. Returns how many. */
size_t nc_job_answer_all(NcEngine *engine, uint64_t job, uint32_t answer);

/* Starts a new job with only what did not work. Possible once. Returns its number, or 0. */
uint64_t nc_job_retry_failed(NcEngine *engine, uint64_t job);

/* Removes one finished job, or all of them, from the list. */
void nc_job_clear(NcEngine *engine, uint64_t job);
void nc_engine_clear_finished(NcEngine *engine);

/* ---- Looking at jobs -------------------------------------------------------------------------- */

/*
 * All jobs in the order in which they were started, with finished ones until they are cleared and with
 * interrupted ones of the last run (NC_STATE_INTERRUPTED). Also what undo and redo would do.
 */
NcJobsView *nc_jobs_view(NcEngine *engine);
void nc_jobs_view_free(NcJobsView *view);

size_t nc_jobs_view_count(const NcJobsView *view);
/* job is a place in the list, from 0 to the count, here and in the functions below. */
bool nc_jobs_view_job(const NcJobsView *view, size_t job, NcJob *out);
bool nc_jobs_view_failure(const NcJobsView *view, size_t job, size_t index, NcFailure *out);
bool nc_jobs_view_failed_source(const NcJobsView *view, size_t job, size_t index, NcText *out);
bool nc_jobs_view_note(const NcJobsView *view, size_t job, size_t index, NcNote *out);
bool nc_jobs_view_question(const NcJobsView *view, size_t job, size_t index, NcConflict *out);
/* The full path of something new. Of a rename: what has a new name. Of an undo: what came back. */
bool nc_jobs_view_created(const NcJobsView *view, size_t job, size_t index, NcText *out);

/* false if there is nothing to undo or to repeat. */
bool nc_jobs_view_undo(const NcJobsView *view, NcLabel *out);
bool nc_jobs_view_redo(const NcJobsView *view, NcLabel *out);

/* Everything that was done, the newest first. As much as the journals hold: up to 500 jobs. */
NcStepsView *nc_steps_view(NcEngine *engine);
void nc_steps_view_free(NcStepsView *view);

size_t nc_steps_view_count(const NcStepsView *view);
bool nc_steps_view_step(const NcStepsView *view, size_t index, NcStep *out);

/*
 * What jobs that are not finished will create directly in a folder, so that a window can show it before
 * it is there. NULL if there is nothing, which is the usual case and costs nothing.
 */
NcExpectedView *nc_expected_view(NcEngine *engine, const uint8_t *folder, size_t folder_length);
void nc_expected_view_free(NcExpectedView *view);

size_t nc_expected_view_count(const NcExpectedView *view);
bool nc_expected_view_item(const NcExpectedView *view, size_t index, NcExpected *out);

/*
 * The library is built from ffi/src/ops, which checks the same numbers. A change on one side only does
 * not compile.
 */
#if defined(__cplusplus)
#define NC_CHECK(condition) static_assert(condition, #condition)
#else
#define NC_CHECK(condition) _Static_assert(condition, #condition)
#endif
#if UINTPTR_MAX == UINT64_MAX
NC_CHECK(sizeof(NcText) == 16);
NC_CHECK(sizeof(NcFailure) == 40);
NC_CHECK(offsetof(NcFailure, kind) == 36);
NC_CHECK(sizeof(NcVolume) == 72);
NC_CHECK(sizeof(NcPlan) == 144);
NC_CHECK(offsetof(NcPlan, conflict_count) == 64);
NC_CHECK(offsetof(NcPlan, failure) == 96);
NC_CHECK(offsetof(NcPlan, makes_destination) == 140);
NC_CHECK(sizeof(NcManner) == 24);
NC_CHECK(offsetof(NcManner, make_destination) == 17);
NC_CHECK(sizeof(NcModeChange) == 12);
NC_CHECK(offsetof(NcModeChange, inside) == 8);
NC_CHECK(sizeof(NcModeSummary) == 48);
NC_CHECK(offsetof(NcModeSummary, files) == 8);
NC_CHECK(sizeof(NcConflict) == 96);
NC_CHECK(offsetof(NcConflict, vanishing) == 64);
NC_CHECK(offsetof(NcConflict, question) == 80);
NC_CHECK(offsetof(NcConflict, holds_source) == 90);
NC_CHECK(sizeof(NcProblem) == 24);
NC_CHECK(sizeof(NcAmount) == 32);
NC_CHECK(sizeof(NcJob) == 216);
NC_CHECK(offsetof(NcJob, speed) == 88);
NC_CHECK(offsetof(NcJob, folder) == 104);
NC_CHECK(offsetof(NcJob, failure_count) == 168);
NC_CHECK(offsetof(NcJob, checking) == 213);
NC_CHECK(sizeof(NcNote) == 32);
NC_CHECK(sizeof(NcLabel) == 32);
NC_CHECK(sizeof(NcStep) == 96);
NC_CHECK(offsetof(NcStep, kind) == 88);
NC_CHECK(sizeof(NcExpected) == 48);
NC_CHECK(sizeof(NcSide) == 32);
NC_CHECK(sizeof(NcComparisonLine) == 88);
NC_CHECK(offsetof(NcComparisonLine, difference) == 80);
NC_CHECK(sizeof(NcComparisonView) == 240);
NC_CHECK(offsetof(NcComparisonView, newer_lost) == 216);
#endif
#undef NC_CHECK

#ifdef __cplusplus
}
#endif

#endif /* NATIVE_COMMANDER_OPS_H */
