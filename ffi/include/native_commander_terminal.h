/*
 * The terminal of the Native Commander core.
 *
 * A terminal is a shell and the screen it writes to. The window tells what a person does with the keys and the
 * mouse, and draws the screen. What the bytes of a program mean and which bytes belong to a key is known here.
 *
 * Ownership
 *   nc_terminal_open gives the terminal to the caller, who ends its life with nc_terminal_free.
 *   The cells in an NcScreen belong to the terminal and stay as they are until the next nc_terminal_screen or
 *   nc_terminal_free. The texts in an NcTerminalStatus last until the next nc_terminal_status.
 *
 * Threads
 *   A terminal is used by one thread, usually the one of the window. No call waits for a program.
 *
 * Errors
 *   As in native_commander.h: every pointer may be null, and every number may be nonsense.
 *
 * Colours are 0xRRGGBB. Columns and rows are counted from 0.
 */
#ifndef NATIVE_COMMANDER_TERMINAL_H
#define NATIVE_COMMANDER_TERMINAL_H

#include "native_commander.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NcTerminal NcTerminal;

/* The colours of a theme. named is black, red, green, yellow, blue, magenta, cyan and white, then the same in
 * bright. A program can replace them for itself. */
typedef struct NcPalette {
    uint32_t named[16];
    uint32_t foreground;
    uint32_t background;
    uint32_t cursor;
} NcPalette;

/* A cell is measured in pixels. Only a few programs want to know that, those that draw pictures. */
typedef struct NcTerminalSize {
    uint16_t columns;
    uint16_t rows;
    uint16_t cell_width;
    uint16_t cell_height;
} NcTerminalSize;

typedef struct NcTerminalStart {
    const uint8_t *folder; /* where the shell begins */
    size_t folder_length;
    const uint8_t *program; /* NULL for the shell that the person has chosen in the system */
    size_t program_length;
    NcTerminalSize size;
    uint32_t history; /* how many lines above the screen are kept */
    NcPalette palette;
} NcTerminalStart;

NcTerminal *nc_terminal_open(const NcTerminalStart *start, NcError *error);

/* Closes the terminal, which ends the shell and what runs in it. Does not wait for that. */
void nc_terminal_free(NcTerminal *terminal);

/*
 * A file descriptor that becomes readable when the screen or the status has changed, for the loop of the
 * window. Do not read from it and do not close it: nc_terminal_screen makes it quiet again. A window that draws
 * at most once for each picture of the monitor keeps up with every program. -1 for NULL.
 */
int nc_terminal_signal(const NcTerminal *terminal);

/* What a cell can be: NcCell.flags */
enum {
    NC_CELL_BOLD = 1 << 0,
    NC_CELL_ITALIC = 1 << 1,
    NC_CELL_UNDERLINE = 1 << 2,
    NC_CELL_DOUBLE_UNDERLINE = 1 << 3,
    NC_CELL_CURLY_UNDERLINE = 1 << 4,
    NC_CELL_DOTTED_UNDERLINE = 1 << 5,
    NC_CELL_DASHED_UNDERLINE = 1 << 6,
    NC_CELL_STRUCK_OUT = 1 << 7,
    NC_CELL_WIDE = 1 << 8,      /* the character also needs the next cell */
    NC_CELL_PLAIN = 1 << 9,     /* the background is the one of the screen: nothing to draw */
    NC_CELL_SELECTED = 1 << 10,
    NC_CELL_FOUND = 1 << 11,
    NC_CELL_FOUND_NOW = 1 << 12, /* the search is at this one */
    NC_CELL_JOINED = 1 << 13    /* more characters belong to it: nc_terminal_joined */
};

typedef struct NcCell {
    uint32_t text; /* a Unicode character; 0 for an empty cell */
    uint32_t foreground;
    uint32_t background;
    uint32_t underline;
    uint32_t flags;
} NcCell;

typedef enum NcCursor {
    NC_CURSOR_HIDDEN = 0,
    NC_CURSOR_BLOCK = 1,
    NC_CURSOR_UNDERLINE = 2,
    NC_CURSOR_BAR = 3
} NcCursor;

typedef struct NcScreen {
    const NcCell *cells; /* row by row */
    uint32_t columns;
    uint32_t rows;
    uint32_t cursor_column;
    uint32_t cursor_row;
    uint32_t cursor_color;
    uint32_t background;
    uint32_t history;  /* lines above the screen */
    uint32_t scrolled; /* how many of them have been scrolled into view */
    uint8_t cursor;    /* an NcCursor */
    bool wants_mouse;  /* clicks go to the program; with Shift they still select */
} NcScreen;

bool nc_terminal_screen(NcTerminal *terminal, NcScreen *out);

/* All characters of a cell with NC_CELL_JOINED, for the screen that was asked for last. */
NcBytes nc_terminal_joined(const NcTerminal *terminal, uint32_t column, uint32_t row);

typedef struct NcTerminalStatus {
    const uint8_t *title; /* what the program calls itself; often empty */
    size_t title_length;
    const uint8_t *program; /* the short name of what runs, for example "vim" */
    size_t program_length;
    const uint8_t *folder; /* where that program, or the shell, is; empty if nobody knows */
    size_t folder_length;
    uint64_t bells;    /* how often a program wanted attention */
    int32_t exit_code; /* once it has ended; -1 if it was killed */
    bool is_busy;      /* something else than the shell runs */
    bool has_ended;    /* the shell has ended */
} NcTerminalStatus;

/* Asks the system what runs, so do not call it for every picture. */
bool nc_terminal_status(NcTerminal *terminal, NcTerminalStatus *out);

/* What a program wants to have in the clipboard, once. No program can read the clipboard. */
NcBytes nc_terminal_take_copied(NcTerminal *terminal);

void nc_terminal_resize(NcTerminal *terminal, NcTerminalSize size);
void nc_terminal_set_palette(NcTerminal *terminal, const NcPalette *palette);
void nc_terminal_set_focused(NcTerminal *terminal, bool is_focused);

/* ---- Keys and text ---- */

/* Keys that write no letter. F1 is NC_KEY_F + 1, up to F20. */
typedef enum NcKey {
    NC_KEY_ENTER = 0,
    NC_KEY_TAB = 1,
    NC_KEY_BACKSPACE = 2,
    NC_KEY_ESCAPE = 3,
    NC_KEY_UP = 4,
    NC_KEY_DOWN = 5,
    NC_KEY_RIGHT = 6,
    NC_KEY_LEFT = 7,
    NC_KEY_HOME = 8,
    NC_KEY_END = 9,
    NC_KEY_PAGE_UP = 10,
    NC_KEY_PAGE_DOWN = 11,
    NC_KEY_INSERT = 12,
    NC_KEY_DELETE = 13,
    NC_KEY_F = 100
} NcKey;

/* What is held during that, added. NC_HELD_CTRL is the Control key, also on a Mac. */
enum {
    NC_HELD_SHIFT = 1 << 0,
    NC_HELD_ALT = 1 << 1,
    NC_HELD_CTRL = 1 << 2
};

void nc_terminal_press(NcTerminal *terminal, uint8_t key, uint8_t held);

/* Letters, UTF-8, as the keyboard gives them. With Ctrl give the letter itself, not the control character. */
void nc_terminal_type(NcTerminal *terminal, const uint8_t *text, size_t text_length, uint8_t held);

/* Text from the clipboard. Programs that want to know learn that nobody has typed it. */
void nc_terminal_paste(NcTerminal *terminal, const uint8_t *text, size_t text_length);

/* Writes paths so that every usual shell takes each for one word. paths is a list like in
 * native_commander_ops.h, with a zero byte between two paths. false, and nothing is written, if a name has
 * characters that no terminal can take. */
bool nc_terminal_insert_paths(NcTerminal *terminal, const uint8_t *paths, size_t paths_length);

typedef enum NcWent {
    NC_WENT = 0,
    NC_WENT_NOT_BUSY = 1, /* something else than the shell runs, and it would get the text */
    NC_WENT_NOT_NAME = 2  /* the name has characters that no terminal can take */
} NcWent;

/* Tells the shell to go to a folder. A command that is only half typed is thrown away. Returns an NcWent. */
uint8_t nc_terminal_go_to(NcTerminal *terminal, const uint8_t *folder, size_t folder_length);

/* ---- The mouse ---- */

typedef enum NcMouseAct { NC_MOUSE_PRESS = 0, NC_MOUSE_RELEASE = 1, NC_MOUSE_MOVE = 2 } NcMouseAct;

typedef enum NcMouseButton {
    NC_BUTTON_LEFT = 0,
    NC_BUTTON_MIDDLE = 1,
    NC_BUTTON_RIGHT = 2,
    NC_BUTTON_NONE = 3
} NcMouseButton;

/* Tells the program what the mouse does. false if it does not care for the mouse. */
bool nc_terminal_mouse(NcTerminal *terminal, uint8_t act, uint8_t button, uint32_t column, uint32_t row,
                       uint8_t held);

/* The wheel over a cell. A positive number of lines goes back to what is above. A program that fills the whole
 * screen gets it instead. */
void nc_terminal_wheel(NcTerminal *terminal, int32_t lines, uint32_t column, uint32_t row, uint8_t held);

/* Moves the view, whatever runs. A positive number goes back. */
void nc_terminal_scroll(NcTerminal *terminal, int32_t lines);

/* Moves the view so that NcScreen.scrolled is this. */
void nc_terminal_scroll_to(NcTerminal *terminal, uint32_t scrolled);

typedef enum NcGrab {
    NC_GRAB_LETTERS = 0,
    NC_GRAB_WORDS = 1,
    NC_GRAB_LINES = 2,
    NC_GRAB_BLOCK = 3 /* a rectangle */
} NcGrab;

/* Begins to select. is_right_half tells which half of the cell the mouse is over. */
void nc_terminal_select(NcTerminal *terminal, uint8_t grab, uint32_t column, uint32_t row, bool is_right_half);
void nc_terminal_extend_selection(NcTerminal *terminal, uint32_t column, uint32_t row, bool is_right_half);
void nc_terminal_select_all(NcTerminal *terminal);
void nc_terminal_clear_selection(NcTerminal *terminal);

/* The selected text. Empty if nothing is selected. */
NcBytes nc_terminal_selected(const NcTerminal *terminal);

/* ---- Searching ---- */

/* Goes to the next place with this text, upwards or downwards, and around the end. Small letters also find
 * large ones. An empty text ends the search. false if the text is nowhere. */
bool nc_terminal_find(NcTerminal *terminal, const uint8_t *text, size_t text_length, bool is_upwards);

/* ---- Links ---- */

typedef enum NcLinkKind {
    NC_LINK_NONE = 0,
    NC_LINK_ADDRESS = 1, /* For the browser or the mail program: http, https, ftp, mailto. */
    NC_LINK_FILE = 2     /* A file or folder that exists. */
} NcLinkKind;

typedef struct NcLink {
    NcBytes target;     /* The address, or the absolute path. Free it with nc_bytes_free. */
    uint32_t line;      /* The line named after the file, as compilers do it, counted from 1. 0: none. */
    uint32_t first_column;
    uint32_t last_column;
    int32_t first_row;  /* Like the rows of the screen, but it may begin above or end below it. */
    int32_t last_row;
    uint8_t kind;       /* NcLinkKind */
} NcLink;

/* What the text at a place could mean. */
typedef struct NcLinkGuess NcLinkGuess;

/* Reads the text at a cell of the screen. NULL if there cannot be a link. This is quick. */
NcLinkGuess *nc_terminal_guess_link(const NcTerminal *terminal, uint32_t column, uint32_t row);

/* Finds out whether the guess is right, and takes it. This asks the disk and can take long in a network folder,
 * so it is best called on another thread; the terminal is not needed for it. */
NcLink nc_link_guess_check(NcLinkGuess *guess);

/* ---- Characters that a window draws itself ---- */

typedef enum NcShapeKind {
    NC_SHAPE_LINES = 0,
    NC_SHAPE_BLOCKS = 1,
    NC_SHAPE_SHADE = 2
} NcShapeKind;

/* Lines and blocks that must touch those of the next cell, which the glyphs of a font seldom do. */
typedef struct NcShape {
    uint8_t kind;    /* an NcShapeKind */
    uint8_t arms[4]; /* lines from the middle to the top, right, bottom, left: 0 none, 1 thin, 2 thick, 3 double */
    bool is_round;   /* the two lines meet in a curve */
    uint8_t blocks[2][4]; /* left, top, right, bottom in eighths of the cell; all 0 for none */
    uint8_t shade;   /* the whole cell, in this many quarters of the colour */
} NcShape;

/* false for every character that is better left to the font. */
bool nc_cell_shape(uint32_t text, NcShape *out);

#if defined(__cplusplus)
#define NC_CHECK(condition) static_assert(condition, #condition)
#else
#define NC_CHECK(condition) _Static_assert(condition, #condition)
#endif
#if UINTPTR_MAX == UINT64_MAX
NC_CHECK(sizeof(NcTerminalStart) == 120);
NC_CHECK(offsetof(NcTerminalStart, palette) == 44);
NC_CHECK(sizeof(NcCell) == 20);
NC_CHECK(sizeof(NcScreen) == 48);
NC_CHECK(sizeof(NcTerminalStatus) == 64);
NC_CHECK(offsetof(NcTerminalStatus, has_ended) == 61);
NC_CHECK(sizeof(NcShape) == 15);
#endif
#undef NC_CHECK

#ifdef __cplusplus
}
#endif

#endif /* NATIVE_COMMANDER_TERMINAL_H */
