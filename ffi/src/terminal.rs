//! The terminal for C. `include/native_commander_terminal.h` is the contract; this only keeps it.

use std::ffi::OsStr;
use std::io::{self, ErrorKind};
use std::mem::{offset_of, size_of};
use std::os::fd::{AsRawFd, RawFd};
use std::os::unix::ffi::{OsStrExt, OsStringExt};
use std::path::{Path, PathBuf};
use std::ptr;

use nc_core::terminal::{
    CannotGo, Cursor, Foreground, Grab, Held, Key, LinkGuess, LinkTarget, MouseAct, MouseButton,
    Palette, ScreenCell, Shape, Size, Spot, Start, Status, Terminal, flag, shape,
};

use crate::guard::guarded;
use crate::{NcBytes, NcError, bytes};

/// A shell and its screen. C code sees only a pointer to it.
pub struct NcTerminal {
    terminal: Terminal,
    /// Keeps the texts of the last status alive.
    status: Status,
}

/// The colours of a theme.
#[derive(Clone, Copy, Debug)]
#[repr(C)]
#[allow(missing_docs)] // The header describes every field, here and below.
pub struct NcPalette {
    pub named: [u32; 16],
    pub foreground: u32,
    pub background: u32,
    pub cursor: u32,
}

/// How large a screen is.
#[derive(Clone, Copy, Debug)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcTerminalSize {
    pub columns: u16,
    pub rows: u16,
    pub cell_width: u16,
    pub cell_height: u16,
}

/// How to start.
#[derive(Clone, Copy, Debug)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcTerminalStart {
    pub folder: *const u8,
    pub folder_length: usize,
    pub program: *const u8,
    pub program_length: usize,
    pub size: NcTerminalSize,
    pub history: u32,
    pub palette: NcPalette,
}

/// One place on the screen.
pub type NcCell = ScreenCell;

/// What there is to see.
#[derive(Clone, Copy, Debug)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcScreen {
    pub cells: *const NcCell,
    pub columns: u32,
    pub rows: u32,
    pub cursor_column: u32,
    pub cursor_row: u32,
    pub cursor_color: u32,
    pub background: u32,
    pub history: u32,
    pub scrolled: u32,
    pub cursor: u8,
    pub wants_mouse: bool,
}

/// What is going on.
#[derive(Clone, Copy, Debug)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcTerminalStatus {
    pub title: *const u8,
    pub title_length: usize,
    pub program: *const u8,
    pub program_length: usize,
    pub folder: *const u8,
    pub folder_length: usize,
    pub bells: u64,
    pub exit_code: i32,
    pub is_busy: bool,
    pub has_ended: bool,
}

/// How to draw a character that is a line or a block.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcShape {
    pub kind: u8,
    pub arms: [u8; 4],
    pub is_round: bool,
    pub blocks: [[u8; 4]; 2],
    pub shade: u8,
}

const _: () = {
    assert!(size_of::<NcTerminalStart>() == 120);
    assert!(offset_of!(NcTerminalStart, palette) == 44);
    assert!(size_of::<NcCell>() == 20);
    assert!(size_of::<NcScreen>() == 48);
    assert!(size_of::<NcTerminalStatus>() == 64);
    assert!(offset_of!(NcTerminalStatus, has_ended) == 61);
    assert!(size_of::<NcShape>() == 15);
    assert!(flag::BOLD == 1 && flag::STRUCK_OUT == 1 << 7 && flag::WIDE == 1 << 8);
    assert!(flag::PLAIN == 1 << 9 && flag::SELECTED == 1 << 10 && flag::FOUND == 1 << 11);
    assert!(flag::FOUND_NOW == 1 << 12 && flag::JOINED == 1 << 13);
};

impl From<NcPalette> for Palette {
    fn from(palette: NcPalette) -> Self {
        let color = |color| color & 0xFF_FF_FF;
        Self {
            named: palette.named.map(color),
            foreground: color(palette.foreground),
            background: color(palette.background),
            cursor: color(palette.cursor),
        }
    }
}

impl From<NcTerminalSize> for Size {
    fn from(size: NcTerminalSize) -> Self {
        Self {
            columns: size.columns,
            rows: size.rows,
            cell_width: size.cell_width,
            cell_height: size.cell_height,
        }
    }
}

fn held(bits: u8) -> Held {
    Held {
        shift: bits & 1 != 0,
        alt: bits & 2 != 0,
        ctrl: bits & 4 != 0,
    }
}

fn number(number: usize) -> u32 {
    u32::try_from(number).unwrap_or(u32::MAX)
}

/// Does something with a terminal, or returns `T::default()` for a null pointer or after a panic.
///
/// # Safety
/// `terminal` is null or a living terminal that nobody else uses during the call.
unsafe fn with<T: Default>(terminal: *mut NcTerminal, act: impl FnOnce(&mut NcTerminal) -> T) -> T {
    // SAFETY: promised by the caller.
    match unsafe { terminal.as_mut() } {
        Some(terminal) => guarded(T::default(), || act(terminal)),
        None => T::default(),
    }
}

/// Starts a shell.
///
/// # Safety
/// `start` is null or readable, and so are its texts. `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_open(
    start: *const NcTerminalStart,
    error: *mut NcError,
) -> *mut NcTerminal {
    let result = guarded(None, || {
        // SAFETY: the caller promises that it can be read.
        let Some(start) = (unsafe { start.as_ref() }) else {
            let kind = ErrorKind::InvalidInput;
            return Some(Err(io::Error::new(kind, "nothing to start")));
        };
        // SAFETY: the same for the texts in it.
        let (folder, program) = unsafe {
            (
                bytes(start.folder, start.folder_length),
                bytes(start.program, start.program_length),
            )
        };
        Some(Terminal::open(Start {
            folder: PathBuf::from(OsStr::from_bytes(folder)),
            program: (!program.is_empty()).then(|| String::from_utf8_lossy(program).into_owned()),
            size: start.size.into(),
            history: start.history as usize,
            palette: start.palette.into(),
        }))
    });
    let (terminal, report) = match result {
        Some(Ok(terminal)) => {
            let terminal = NcTerminal {
                terminal,
                status: Status::default(),
            };
            (Box::into_raw(Box::new(terminal)), NcError::none())
        }
        Some(Err(error)) => (ptr::null_mut(), NcError::from(&error)),
        None => (ptr::null_mut(), NcError::internal()),
    };
    if !error.is_null() {
        // SAFETY: the caller promises that it can be written to; the old value is not read.
        unsafe { error.write(report) };
    }
    terminal
}

/// Closes a terminal.
///
/// # Safety
/// `terminal` is null or came from [`nc_terminal_open`] and was not freed before.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_free(terminal: *mut NcTerminal) {
    if !terminal.is_null() {
        // SAFETY: it came from a box, and the caller frees it only once.
        let terminal = unsafe { Box::from_raw(terminal) };
        guarded((), || drop(terminal));
    }
}

/// What a window watches.
///
/// # Safety
/// `terminal` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_signal(terminal: *const NcTerminal) -> RawFd {
    // SAFETY: the same promise.
    match unsafe { terminal.as_ref() } {
        Some(terminal) => terminal.terminal.signal().as_raw_fd(),
        None => -1,
    }
}

/// What there is to see now.
///
/// # Safety
/// `terminal` is null or living. `out` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_screen(terminal: *mut NcTerminal, out: *mut NcScreen) -> bool {
    let show = |shell: &mut NcTerminal| {
        let screen = shell.terminal.screen();
        let seen = NcScreen {
            cells: screen.cells.as_ptr(),
            columns: number(screen.columns),
            rows: number(screen.rows),
            cursor_column: number(screen.cursor_at.0),
            cursor_row: number(screen.cursor_at.1),
            cursor_color: screen.cursor_paint,
            background: screen.background,
            history: number(screen.history),
            scrolled: number(screen.scrolled),
            cursor: match screen.cursor {
                Cursor::Hidden => 0,
                Cursor::Block => 1,
                Cursor::Underline => 2,
                Cursor::Bar => 3,
            },
            wants_mouse: screen.wants_mouse,
        };
        Some(seen)
    };
    // SAFETY: the same promise.
    let seen = unsafe { with(terminal, show) };
    match seen {
        Some(seen) if !out.is_null() => {
            // SAFETY: not null, and the caller promises that it can be written to.
            unsafe { out.write(seen) };
            true
        }
        _ => false,
    }
}

/// All characters of a cell.
///
/// # Safety
/// `terminal` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_joined(
    terminal: *const NcTerminal,
    column: u32,
    row: u32,
) -> NcBytes {
    // SAFETY: the same promise.
    let Some(terminal) = (unsafe { terminal.as_ref() }) else {
        return NcBytes::empty();
    };
    guarded(NcBytes::empty(), || {
        let text = terminal.terminal.joined(column as usize, row as usize);
        NcBytes::new(text.unwrap_or_default().as_bytes().to_vec())
    })
}

/// What is going on.
///
/// # Safety
/// `terminal` is null or living. `out` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_status(
    terminal: *mut NcTerminal,
    out: *mut NcTerminalStatus,
) -> bool {
    let ask = |shell: &mut NcTerminal| {
        shell.status = shell.terminal.status();
        let status = &shell.status;
        let running = status.foreground.as_ref();
        let name = running.map_or("", |running| running.name.as_str());
        let folder: &[u8] = running
            .and_then(|Foreground { folder, .. }| folder.as_ref())
            .map_or(&[], |folder| folder.as_os_str().as_bytes());
        Some(NcTerminalStatus {
            title: status.title.as_ptr(),
            title_length: status.title.len(),
            program: name.as_ptr(),
            program_length: name.len(),
            folder: folder.as_ptr(),
            folder_length: folder.len(),
            bells: status.bells,
            exit_code: status.ended.flatten().unwrap_or(-1),
            is_busy: running.is_some_and(|running| !running.is_shell),
            has_ended: status.ended.is_some(),
        })
    };
    // SAFETY: the same promise.
    let status = unsafe { with(terminal, ask) };
    match status {
        Some(status) if !out.is_null() => {
            // SAFETY: not null, and the caller promises that it can be written to.
            unsafe { out.write(status) };
            true
        }
        _ => false,
    }
}

/// What a program wants to have in the clipboard.
///
/// # Safety
/// `terminal` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_take_copied(terminal: *mut NcTerminal) -> NcBytes {
    // SAFETY: the same promise.
    let text = unsafe { with(terminal, |shell| shell.terminal.take_copied()) };
    NcBytes::new(text.unwrap_or_default().into_bytes())
}

/// Another size.
///
/// # Safety
/// `terminal` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_resize(terminal: *mut NcTerminal, size: NcTerminalSize) {
    // SAFETY: the same promise.
    unsafe { with(terminal, |shell| shell.terminal.resize(size.into())) }
}

/// Another theme.
///
/// # Safety
/// `terminal` is null or living. `palette` is null or readable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_set_palette(
    terminal: *mut NcTerminal,
    palette: *const NcPalette,
) {
    // SAFETY: the same promises.
    unsafe {
        if let Some(palette) = palette.as_ref() {
            with(terminal, |shell| {
                shell.terminal.set_palette((*palette).into())
            });
        }
    }
}

/// Whether it has the keys.
///
/// # Safety
/// `terminal` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_set_focused(terminal: *mut NcTerminal, is_focused: bool) {
    // SAFETY: the same promise.
    unsafe { with(terminal, |shell| shell.terminal.set_focused(is_focused)) }
}

/// A key that writes no letter.
///
/// # Safety
/// `terminal` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_press(terminal: *mut NcTerminal, key: u8, held: u8) {
    let key = match key {
        0 => Key::Enter,
        1 => Key::Tab,
        2 => Key::Backspace,
        3 => Key::Escape,
        4 => Key::Up,
        5 => Key::Down,
        6 => Key::Right,
        7 => Key::Left,
        8 => Key::Home,
        9 => Key::End,
        10 => Key::PageUp,
        11 => Key::PageDown,
        12 => Key::Insert,
        13 => Key::Delete,
        101..=120 => Key::F(key - 100),
        _ => return,
    };
    // SAFETY: the same promise.
    unsafe {
        with(terminal, |shell| {
            shell.terminal.press(key, self::held(held))
        });
    }
}

/// Letters from the keyboard.
///
/// # Safety
/// `terminal` is null or living. `text` is null or points to `text_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_type(
    terminal: *mut NcTerminal,
    text: *const u8,
    text_length: usize,
    held: u8,
) {
    // SAFETY: the same promises.
    unsafe {
        let text = String::from_utf8_lossy(bytes(text, text_length));
        with(terminal, |shell| {
            shell.terminal.type_letters(&text, self::held(held));
        });
    }
}

/// Text from the clipboard.
///
/// # Safety
/// `terminal` is null or living. `text` is null or points to `text_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_paste(
    terminal: *mut NcTerminal,
    text: *const u8,
    text_length: usize,
) {
    // SAFETY: the same promises.
    unsafe {
        let text = String::from_utf8_lossy(bytes(text, text_length));
        with(terminal, |shell| shell.terminal.paste(&text));
    }
}

/// Paths for a command.
///
/// # Safety
/// `terminal` is null or living. `paths` is null or points to `paths_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_insert_paths(
    terminal: *mut NcTerminal,
    paths: *const u8,
    paths_length: usize,
) -> bool {
    // SAFETY: the same promises.
    unsafe {
        let paths: Vec<_> = bytes(paths, paths_length)
            .split(|&byte| byte == 0)
            .filter(|path| !path.is_empty())
            .map(|path| Path::new(OsStr::from_bytes(path)))
            .collect();
        !paths.is_empty() && with(terminal, |shell| shell.terminal.insert_paths(&paths))
    }
}

/// Sends the shell to a folder.
///
/// # Safety
/// `terminal` is null or living. `folder` is null or points to `folder_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_go_to(
    terminal: *mut NcTerminal,
    folder: *const u8,
    folder_length: usize,
) -> u8 {
    // SAFETY: the same promises.
    let went = unsafe {
        let folder = Path::new(OsStr::from_bytes(bytes(folder, folder_length)));
        with(terminal, |shell| Some(shell.terminal.go_to(folder)))
    };
    match went {
        Some(Ok(())) => 0,
        Some(Err(CannotGo::Name)) => 2,
        Some(Err(CannotGo::Busy)) | None => 1,
    }
}

/// Tells the program what the mouse does.
///
/// # Safety
/// `terminal` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_mouse(
    terminal: *mut NcTerminal,
    act: u8,
    button: u8,
    column: u32,
    row: u32,
    held: u8,
) -> bool {
    let act = match act {
        0 => MouseAct::Press,
        1 => MouseAct::Release,
        2 => MouseAct::Move,
        _ => return false,
    };
    let button = match button {
        0 => MouseButton::Left,
        1 => MouseButton::Middle,
        2 => MouseButton::Right,
        _ => MouseButton::None,
    };
    let at = (column as usize, row as usize);
    // SAFETY: the same promise.
    unsafe {
        with(terminal, |shell| {
            shell.terminal.mouse(act, button, at, self::held(held))
        })
    }
}

/// The wheel of the mouse.
///
/// # Safety
/// `terminal` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_wheel(
    terminal: *mut NcTerminal,
    lines: i32,
    column: u32,
    row: u32,
    held: u8,
) {
    let at = (column as usize, row as usize);
    // SAFETY: the same promise.
    unsafe {
        with(terminal, |shell| {
            shell.terminal.wheel(lines, at, self::held(held));
        });
    }
}

/// Moves the view.
///
/// # Safety
/// `terminal` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_scroll(terminal: *mut NcTerminal, lines: i32) {
    // SAFETY: the same promise.
    unsafe { with(terminal, |shell| shell.terminal.scroll(lines)) }
}

/// Moves the view to a place.
///
/// # Safety
/// `terminal` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_scroll_to(terminal: *mut NcTerminal, scrolled: u32) {
    // SAFETY: the same promise.
    unsafe {
        with(terminal, |shell| {
            shell.terminal.scroll_to(scrolled as usize)
        });
    }
}

fn spot(column: u32, row: u32, is_right_half: bool) -> Spot {
    Spot {
        column: column as usize,
        row: row as usize,
        is_right_half,
    }
}

/// Begins to select.
///
/// # Safety
/// `terminal` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_select(
    terminal: *mut NcTerminal,
    grab: u8,
    column: u32,
    row: u32,
    is_right_half: bool,
) {
    let grab = match grab {
        0 => Grab::Letters,
        1 => Grab::Words,
        2 => Grab::Lines,
        3 => Grab::Block,
        _ => return,
    };
    let spot = spot(column, row, is_right_half);
    // SAFETY: the same promise.
    unsafe { with(terminal, |shell| shell.terminal.select(grab, spot)) }
}

/// Selects up to here.
///
/// # Safety
/// `terminal` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_extend_selection(
    terminal: *mut NcTerminal,
    column: u32,
    row: u32,
    is_right_half: bool,
) {
    let spot = spot(column, row, is_right_half);
    // SAFETY: the same promise.
    unsafe { with(terminal, |shell| shell.terminal.extend_selection(spot)) }
}

/// Selects everything.
///
/// # Safety
/// `terminal` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_select_all(terminal: *mut NcTerminal) {
    // SAFETY: the same promise.
    unsafe { with(terminal, |shell| shell.terminal.select_all()) }
}

/// Selects nothing.
///
/// # Safety
/// `terminal` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_clear_selection(terminal: *mut NcTerminal) {
    // SAFETY: the same promise.
    unsafe { with(terminal, |shell| shell.terminal.clear_selection()) }
}

/// The selected text.
///
/// # Safety
/// `terminal` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_selected(terminal: *const NcTerminal) -> NcBytes {
    // SAFETY: the same promise.
    let Some(shell) = (unsafe { terminal.as_ref() }) else {
        return NcBytes::empty();
    };
    guarded(NcBytes::empty(), || {
        NcBytes::new(shell.terminal.selected().unwrap_or_default().into_bytes())
    })
}

/// A link in the text of a terminal.
#[derive(Debug)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcLink {
    pub target: NcBytes,
    pub line: u32,
    pub first_column: u32,
    pub last_column: u32,
    pub first_row: i32,
    pub last_row: i32,
    pub kind: u8,
}

/// What the text at a place could mean. C code sees only a pointer to it.
pub struct NcLinkGuess(LinkGuess);

/// Reads the text at a cell of the screen.
///
/// # Safety
/// `terminal` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_guess_link(
    terminal: *const NcTerminal,
    column: u32,
    row: u32,
) -> *mut NcLinkGuess {
    // SAFETY: the same promise.
    let Some(shell) = (unsafe { terminal.as_ref() }) else {
        return ptr::null_mut();
    };
    guarded(ptr::null_mut(), || {
        let guess = shell.terminal.guess_link(column as usize, row as usize);
        guess.map_or(ptr::null_mut(), |guess| {
            Box::into_raw(Box::new(NcLinkGuess(guess)))
        })
    })
}

/// Finds out whether a guess is right, and takes it.
///
/// # Safety
/// `guess` is null or comes from [`nc_terminal_guess_link`], and is not used afterwards.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_link_guess_check(guess: *mut NcLinkGuess) -> NcLink {
    let nothing = || NcLink {
        target: NcBytes::empty(),
        line: 0,
        first_column: 0,
        last_column: 0,
        first_row: 0,
        last_row: 0,
        kind: 0,
    };
    if guess.is_null() {
        return nothing();
    }
    // SAFETY: the caller promises that it comes from `Box::into_raw` and is given away here.
    let guess = unsafe { Box::from_raw(guess) };
    guarded(nothing(), || {
        let Some(link) = guess.0.check() else {
            return nothing();
        };
        let (kind, target, line) = match link.target {
            LinkTarget::Address(address) => (1, address.into_bytes(), None),
            LinkTarget::File { path, line } => (2, path.into_os_string().into_vec(), line),
        };
        let column = |column: usize| u32::try_from(column).unwrap_or(u32::MAX);
        NcLink {
            target: NcBytes::new(target),
            line: line.unwrap_or(0),
            first_column: column(link.first.0),
            last_column: column(link.last.0),
            first_row: link.first.1,
            last_row: link.last.1,
            kind,
        }
    })
}

/// Goes to the next place with this text.
///
/// # Safety
/// `terminal` is null or living. `text` is null or points to `text_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_terminal_find(
    terminal: *mut NcTerminal,
    text: *const u8,
    text_length: usize,
    is_upwards: bool,
) -> bool {
    // SAFETY: the same promises.
    unsafe {
        let text = String::from_utf8_lossy(bytes(text, text_length));
        with(terminal, |shell| shell.terminal.find(&text, is_upwards))
    }
}

/// How to draw a character.
///
/// # Safety
/// `out` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_cell_shape(text: u32, out: *mut NcShape) -> bool {
    let empty = NcShape::default();
    let found = match char::from_u32(text).and_then(shape) {
        Some(Shape::Lines { arms, is_round }) => NcShape {
            kind: 0,
            arms,
            is_round,
            ..empty
        },
        Some(Shape::Blocks(blocks)) => NcShape {
            kind: 1,
            blocks,
            ..empty
        },
        Some(Shape::Shade(shade)) => NcShape {
            kind: 2,
            shade,
            ..empty
        },
        None => return false,
    };
    if !out.is_null() {
        // SAFETY: not null, and the caller promises that it can be written to.
        unsafe { out.write(found) };
    }
    true
}
