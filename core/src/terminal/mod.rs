//! A terminal: a shell, and the screen it writes to.
//!
//! The window sends keys and shows the [`Screen`]. Everything between them happens here, so that both
//! windows behave the same: what the bytes of a program mean (the library of the terminal Alacritty knows
//! that), which bytes belong to a key, colours, selecting, searching, and what is running.
//!
//! A thread reads what the programs write. It makes [`Terminal::signal`] readable when there is something
//! new; the window then asks for the screen when it wants to draw. However much a program writes, the window
//! never has more to do than one screen for each picture.

mod colors;
mod keys;
mod links;
mod process;
mod shapes;

use std::collections::HashMap;
use std::ffi::OsStr;
use std::fs::File;
use std::io::{self, Read, Write};
use std::ops::Range;
use std::os::fd::{AsFd, BorrowedFd};
use std::os::unix::ffi::OsStrExt;
use std::os::unix::net::UnixStream;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, MutexGuard, Once, OnceLock, PoisonError};

use alacritty_terminal::event::{Event, EventListener, OnResize, WindowSize};
use alacritty_terminal::event_loop::{EventLoop, EventLoopSender, Msg};
use alacritty_terminal::grid::{Dimensions, Scroll};
use alacritty_terminal::index::{Column, Direction, Line, Point, Side};
use alacritty_terminal::selection::{Selection, SelectionType};
use alacritty_terminal::sync::FairMutex;
use alacritty_terminal::term::cell::Flags;
use alacritty_terminal::term::search::{Match, RegexIter, RegexSearch};
use alacritty_terminal::term::{ClipboardType, Config, Term, TermMode, viewport_to_point};
use alacritty_terminal::tty::{self, ChildEvent, EventedPty, EventedReadWrite, Pty};
use alacritty_terminal::vte::ansi::CursorShape;
use polling::{PollMode, Poller};

pub use colors::{Paint, Palette};
pub use keys::{Held, Key, MouseAct, MouseButton};
pub use links::Target as LinkTarget;
pub use process::Foreground;
pub use shapes::{Block, Shape, shape};

/// No program may put more than this into the clipboard.
const LARGEST_COPY: usize = 8 << 20;

/// Longer titles than this only cost time.
const LONGEST_TITLE: usize = 400;

/// A link may be wrapped, but not over more lines than this in each direction.
const MOST_WRAPPED: i32 = 20;

/// How large the screen is, in cells, and how large a cell is, in pixels.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[allow(missing_docs)]
pub struct Size {
    pub columns: u16,
    pub rows: u16,
    pub cell_width: u16,
    pub cell_height: u16,
}

impl Size {
    /// The library cannot work with less.
    fn at_least_a_little(self) -> Self {
        Self {
            columns: self.columns.clamp(2, 2000),
            rows: self.rows.clamp(1, 1000),
            ..self
        }
    }
}

impl From<Size> for WindowSize {
    fn from(size: Size) -> Self {
        Self {
            num_lines: size.rows,
            num_cols: size.columns,
            cell_width: size.cell_width,
            cell_height: size.cell_height,
        }
    }
}

impl Dimensions for Size {
    fn total_lines(&self) -> usize {
        self.screen_lines()
    }

    fn screen_lines(&self) -> usize {
        usize::from(self.rows)
    }

    fn columns(&self) -> usize {
        usize::from(self.columns)
    }
}

/// How to start.
#[derive(Clone, Debug)]
pub struct Start {
    /// Where the shell begins. If it is gone, the shell begins somewhere else.
    pub folder: PathBuf,
    /// Another program than the shell of the person.
    pub program: Option<String>,
    /// How large the screen is.
    pub size: Size,
    /// How many lines above the screen are kept.
    pub history: usize,
    /// The colours of the theme.
    pub palette: Palette,
}

/// One place on the screen.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
#[repr(C)]
pub struct ScreenCell {
    /// The character. Zero is an empty cell.
    pub text: u32,
    /// The colour of the character, `0xRRGGBB`.
    pub foreground: Paint,
    /// The colour behind it.
    pub background: Paint,
    /// The colour of a line below it.
    pub underline: Paint,
    /// The numbers in [`flag`], added.
    pub flags: u32,
}

/// What a [`ScreenCell`] can be.
#[allow(missing_docs)]
pub mod flag {
    pub const BOLD: u32 = 1;
    pub const ITALIC: u32 = 1 << 1;
    pub const UNDERLINE: u32 = 1 << 2;
    pub const DOUBLE_UNDERLINE: u32 = 1 << 3;
    pub const CURLY_UNDERLINE: u32 = 1 << 4;
    pub const DOTTED_UNDERLINE: u32 = 1 << 5;
    pub const DASHED_UNDERLINE: u32 = 1 << 6;
    pub const STRUCK_OUT: u32 = 1 << 7;
    /// The character needs this cell and the next one.
    pub const WIDE: u32 = 1 << 8;
    /// The background is the one of the whole terminal, so nothing has to be drawn.
    pub const PLAIN: u32 = 1 << 9;
    pub const SELECTED: u32 = 1 << 10;
    /// The search has found this.
    pub const FOUND: u32 = 1 << 11;
    /// The search is at this one.
    pub const FOUND_NOW: u32 = 1 << 12;
    /// More characters belong into this cell, for example an accent: see `Screen::joined`.
    pub const JOINED: u32 = 1 << 13;
}

/// What the cursor looks like.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
#[allow(missing_docs)]
pub enum Cursor {
    #[default]
    Hidden,
    Block,
    Underline,
    Bar,
}

/// The visible part of a terminal at one moment.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Screen {
    /// The number of cells in a row.
    pub columns: usize,
    /// The number of rows.
    pub rows: usize,
    /// All cells, row by row.
    pub cells: Vec<ScreenCell>,
    /// The complete text of the cells that are [`flag::JOINED`], by their number in `cells`.
    pub joined: HashMap<usize, String>,
    /// What the cursor looks like.
    pub cursor: Cursor,
    /// Where it is: column and row.
    pub cursor_at: (usize, usize),
    /// Its colour.
    pub cursor_paint: Paint,
    /// The colour behind everything. A program can change it.
    pub background: Paint,
    /// How many lines there are above the first one of the screen when it is not scrolled.
    pub history: usize,
    /// How many of them have been scrolled into view.
    pub scrolled: usize,
    /// The program wants to know what the mouse does.
    pub wants_mouse: bool,
}

/// What a terminal is doing.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Status {
    /// What the program calls itself. Often empty.
    pub title: String,
    /// What runs, if that can be found out.
    pub foreground: Option<Foreground>,
    /// How often it wanted attention since the start.
    pub bells: u64,
    /// The shell has ended, with this number if it ended by itself.
    pub ended: Option<Option<i32>>,
}

/// What a click selects.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[allow(missing_docs)]
pub enum Grab {
    Letters,
    Words,
    Lines,
    /// A rectangle.
    Block,
}

/// A place under the mouse. Rows above and below the screen are taken for the nearest one.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[allow(missing_docs)]
pub struct Spot {
    pub column: usize,
    pub row: usize,
    /// The mouse is over the right half of the cell. Selecting begins between two letters.
    pub is_right_half: bool,
}

/// A link in the text, and the cells it covers: from the first to the last one, as column and row. The rows
/// count from the top of the screen, but it may begin above and end below it.
#[derive(Clone, Debug, PartialEq, Eq)]
#[allow(missing_docs)]
pub struct Link {
    pub target: LinkTarget,
    pub first: (usize, i32),
    pub last: (usize, i32),
}

/// What the text under the mouse could mean. It needs the terminal no longer, so another thread can find out
/// whether it is right.
#[derive(Clone, Debug)]
pub struct LinkGuess {
    guesses: links::Guesses,
    /// Where each letter of the text is.
    places: Vec<(usize, i32)>,
}

impl LinkGuess {
    /// The link, if it leads somewhere. This asks the disk, and that can take long in a network folder.
    pub fn check(self) -> Option<Link> {
        let found = self.guesses.check()?;
        let covered = self.places.get(found.letters)?;
        Some(Link {
            target: found.target,
            first: *covered.first()?,
            last: *covered.last()?,
        })
    }
}

/// Why a terminal cannot go to a folder.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum CannotGo {
    /// Something else than the shell runs, and it would get the text.
    Busy,
    /// The name has characters that no terminal can take.
    Name,
}

// ---- What the programs say ---------------------------------------------------------------------

#[derive(Default)]
struct Said {
    title: String,
    bells: u64,
    copied: Option<String>,
    ended: Option<Option<i32>>,
}

struct Shared {
    said: Mutex<Said>,
    /// For the answers to programs that ask.
    known: Mutex<(Palette, Size)>,
    sender: OnceLock<EventLoopSender>,
    signal: UnixStream,
    is_signalled: AtomicBool,
}

fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    mutex.lock().unwrap_or_else(PoisonError::into_inner)
}

impl Shared {
    fn send(&self, message: Msg) {
        if let Some(sender) = self.sender.get() {
            // It fails when the shell has ended, and then nobody misses it.
            let _ = sender.send(message);
        }
    }

    fn write(&self, bytes: impl Into<Vec<u8>>) {
        let bytes: Vec<u8> = bytes.into();
        if !bytes.is_empty() {
            self.send(Msg::Input(bytes.into()));
        }
    }

    fn tell(&self) {
        if !self.is_signalled.swap(true, Ordering::AcqRel) {
            let _ = (&self.signal).write(&[1]);
        }
    }
}

/// Hears what the library finds in the output of the programs. The screen is locked during that.
#[derive(Clone)]
struct Ear(Arc<Shared>);

impl EventListener for Ear {
    fn send_event(&self, event: Event) {
        let shared = &self.0;
        match event {
            Event::Title(title) => {
                let clean = title.chars().filter(|letter| !letter.is_control());
                lock(&shared.said).title = clean.take(LONGEST_TITLE).collect();
            }
            Event::ResetTitle => lock(&shared.said).title.clear(),
            Event::Bell => lock(&shared.said).bells += 1,
            Event::ClipboardStore(ClipboardType::Clipboard, text) => {
                if text.len() <= LARGEST_COPY {
                    lock(&shared.said).copied = Some(text);
                }
            }
            Event::PtyWrite(text) => return shared.write(text),
            Event::ColorRequest(number, answer) => {
                let color = colors::to_rgb(lock(&shared.known).0.numbered(number));
                return shared.write(answer(color));
            }
            Event::TextAreaSizeRequest(answer) => {
                let size = lock(&shared.known).1.into();
                return shared.write(answer(size));
            }
            Event::ChildExit(status) => lock(&shared.said).ended = Some(status.code()),
            Event::Exit => {
                lock(&shared.said).ended.get_or_insert(None);
            }
            Event::Wakeup => {}
            // Nobody may read the clipboard, and the rest is of no interest here.
            _ => return,
        }
        shared.tell();
    }
}

/// The shell with its end of the line. The library would end the whole program if the size could not be
/// changed, for example because the shell has just ended.
struct Child(Pty);

impl Drop for Child {
    /// The library waits for the shell, and closes the line only then. On macOS a program does not end
    /// before somebody has read what it wrote, or the line is closed, so each would wait for the other. A
    /// closed line also tells every program in the terminal that it is over, and not only the first one.
    fn drop(&mut self) {
        if let Ok(nothing) = File::open("/dev/null") {
            drop(std::mem::replace(self.0.reader(), nothing));
        }
    }
}

impl OnResize for Child {
    fn on_resize(&mut self, size: WindowSize) {
        let size = rustix::termios::Winsize {
            ws_row: size.num_lines,
            ws_col: size.num_cols,
            ws_xpixel: size.num_cols.saturating_mul(size.cell_width),
            ws_ypixel: size.num_lines.saturating_mul(size.cell_height),
        };
        let _ = rustix::termios::tcsetwinsize(self.0.file(), size);
    }
}

impl EventedReadWrite for Child {
    type Reader = File;
    type Writer = File;

    unsafe fn register(
        &mut self,
        poller: &Arc<Poller>,
        event: polling::Event,
        mode: PollMode,
    ) -> io::Result<()> {
        // SAFETY: the same promise as here.
        unsafe { self.0.register(poller, event, mode) }
    }

    fn reregister(
        &mut self,
        poller: &Arc<Poller>,
        event: polling::Event,
        mode: PollMode,
    ) -> io::Result<()> {
        self.0.reregister(poller, event, mode)
    }

    fn deregister(&mut self, poller: &Arc<Poller>) -> io::Result<()> {
        self.0.deregister(poller)
    }

    fn reader(&mut self) -> &mut File {
        self.0.reader()
    }

    fn writer(&mut self) -> &mut File {
        self.0.writer()
    }
}

impl EventedPty for Child {
    fn next_child_event(&mut self) -> Option<ChildEvent> {
        self.0.next_child_event()
    }
}

/// Writing to something that nobody reads any more is an error, but the system ends the whole program for
/// it unless the program says otherwise. The library of the terminal does that: when a shell could not be
/// started, it tells a closed pipe about the end of every process that comes after it.
fn survive_broken_pipes() {
    static ONCE: Once = Once::new();
    ONCE.call_once(|| {
        // SAFETY: `signal` only changes what a signal does, and ignoring one runs no code. A handler that the
        // program has is put back at once. New processes get the usual behavior again from `Command`.
        unsafe {
            let before = libc::signal(libc::SIGPIPE, libc::SIG_IGN);
            if before != libc::SIG_DFL && before != libc::SIG_ERR {
                libc::signal(libc::SIGPIPE, before);
            }
        }
    });
}

// ---- The terminal ------------------------------------------------------------------------------

struct Search {
    text: String,
    pattern: RegexSearch,
    now: Option<Match>,
}

/// A shell and its screen. Dropping it closes the line, which ends the shell and what runs in it, unless a
/// program has asked to stay.
pub struct Terminal {
    term: Arc<FairMutex<Term<Ear>>>,
    shared: Arc<Shared>,
    heard: UnixStream,
    /// The own end of the line, to ask who is at the other one.
    line: File,
    first: u32,
    /// The first process is not the shell but its parent.
    logs_in: bool,
    search: Option<Search>,
    screen: Screen,
}

impl Terminal {
    /// Starts a shell.
    pub fn open(start: Start) -> io::Result<Self> {
        let size = start.size.at_least_a_little();
        let (heard, signal) = UnixStream::pair()?;
        heard.set_nonblocking(true)?;
        signal.set_nonblocking(true)?;
        let shared = Arc::new(Shared {
            said: Mutex::default(),
            known: Mutex::new((start.palette, size)),
            sender: OnceLock::new(),
            signal,
            is_signalled: AtomicBool::new(false),
        });
        let ear = Ear(shared.clone());
        let config = Config {
            scrolling_history: start.history.min(1_000_000),
            ..Config::default()
        };
        let term = Arc::new(FairMutex::new(Term::new(config, &size, ear.clone())));
        survive_broken_pipes();
        let child = tty::new(&how_to_start(&start), size.into(), 0)?;
        let line = child.file().try_clone()?;
        let first = child.child().id();
        let events = EventLoop::new(term.clone(), ear, Child(child), true, false)?;
        // Nobody has it yet, so this cannot fail.
        let _ = shared.sender.set(events.channel());
        // The thread is on its own: at the end it waits for the shell, which can take its time.
        drop(events.spawn());
        Ok(Self {
            term,
            shared,
            heard,
            line,
            first,
            logs_in: cfg!(target_os = "macos") && start.program.is_none(),
            search: None,
            screen: Screen::default(),
        })
    }

    /// Becomes readable when the screen or the status has changed. [`Terminal::screen`] ends that.
    pub fn signal(&self) -> BorrowedFd<'_> {
        self.heard.as_fd()
    }

    /// What there is to see now.
    pub fn screen(&mut self) -> &Screen {
        let mut bytes = [0; 16];
        while matches!((&self.heard).read(&mut bytes), Ok(1..)) {}
        self.shared.is_signalled.store(false, Ordering::Release);

        let palette = lock(&self.shared.known).0;
        let term = self.term.lock();
        let found = self.search.as_mut().map_or_else(Vec::new, |search| {
            let mut found = visible_matches(&term, &mut search.pattern);
            found.sort_by_key(|(_, end)| *end);
            found
        });
        let now = self.search.as_ref().and_then(|search| search.now.clone());
        let content = term.renderable_content();
        let screen = &mut self.screen;
        let (columns, rows) = (term.columns(), term.screen_lines());
        (screen.columns, screen.rows) = (columns, rows);
        screen.cells.clear();
        screen.cells.reserve(columns * rows);
        screen.joined.clear();
        screen.history = term.history_size();
        screen.scrolled = content.display_offset;
        screen.wants_mouse = content.mode.intersects(TermMode::MOUSE_MODE);
        screen.background = palette.background(content.colors);
        screen.cursor_paint = palette.cursor(content.colors);
        for indexed in content.display_iter {
            let (cell, point) = (indexed.cell, indexed.point);
            let (foreground, background, underline, is_plain) = palette.cell(content.colors, cell);
            let mut flags = flags_of(cell.flags);
            if is_plain {
                flags |= flag::PLAIN;
            }
            if content
                .selection
                .is_some_and(|selection| selection.contains(point))
            {
                flags |= flag::SELECTED;
            }
            // They are in order and do not overlap.
            let next = found.partition_point(|(_, end)| *end < point);
            if found.get(next).is_some_and(|(start, _)| *start <= point) {
                flags |= flag::FOUND;
                if now.as_ref().is_some_and(|now| now.contains(&point)) {
                    flags |= flag::FOUND_NOW;
                }
            }
            let is_rest = Flags::WIDE_CHAR_SPACER | Flags::LEADING_WIDE_CHAR_SPACER;
            let is_empty = cell.flags.intersects(is_rest) || matches!(cell.c, ' ' | '\t');
            if let Some(more) = cell
                .zerowidth()
                .filter(|more| !is_empty && !more.is_empty())
            {
                flags |= flag::JOINED;
                let text = std::iter::once(cell.c).chain(more.iter().copied());
                screen.joined.insert(screen.cells.len(), text.collect());
            }
            screen.cells.push(ScreenCell {
                text: if is_empty { 0 } else { u32::from(cell.c) },
                foreground,
                background,
                underline,
                flags,
            });
        }
        let row = content.cursor.point.line.0 + to_i32(content.display_offset);
        screen.cursor = match content.cursor.shape {
            // Scrolled out of view.
            _ if usize::try_from(row).map_or(true, |row| row >= rows) => Cursor::Hidden,
            CursorShape::Block | CursorShape::HollowBlock => Cursor::Block,
            CursorShape::Underline => Cursor::Underline,
            CursorShape::Beam => Cursor::Bar,
            CursorShape::Hidden => Cursor::Hidden,
        };
        screen.cursor_at = (
            content.cursor.point.column.0,
            usize::try_from(row).unwrap_or(0),
        );
        screen
    }

    /// All characters of a cell that is [`flag::JOINED`] on the last screen.
    pub fn joined(&self, column: usize, row: usize) -> Option<&str> {
        let place = row.checked_mul(self.screen.columns)?.checked_add(column)?;
        self.screen.joined.get(&place).map(String::as_str)
    }

    /// What is going on.
    pub fn status(&self) -> Status {
        let said = lock(&self.shared.said);
        Status {
            title: said.title.clone(),
            foreground: match said.ended {
                None => process::foreground(&self.line, self.first, self.logs_in),
                Some(_) => None,
            },
            bells: said.bells,
            ended: said.ended,
        }
    }

    /// What a program wants to have in the clipboard, once.
    pub fn take_copied(&self) -> Option<String> {
        lock(&self.shared.said).copied.take()
    }

    /// Another size of the window or of the letters.
    pub fn resize(&mut self, size: Size) {
        let size = size.at_least_a_little();
        {
            let mut known = lock(&self.shared.known);
            if known.1 == size {
                return;
            }
            known.1 = size;
        }
        self.term.lock().resize(size);
        self.shared.send(Msg::Resize(size.into()));
        self.shared.tell();
    }

    /// Another theme.
    pub fn set_palette(&self, palette: Palette) {
        lock(&self.shared.known).0 = palette;
        self.shared.tell();
    }

    /// Whether this terminal has the keys. Some programs want to know.
    pub fn set_focused(&self, is_focused: bool) {
        let mode = {
            let mut term = self.term.lock();
            term.is_focused = is_focused;
            *term.mode()
        };
        if mode.contains(TermMode::FOCUS_IN_OUT) {
            self.shared
                .write(if is_focused { "\x1b[I" } else { "\x1b[O" });
        }
    }

    // ---- Keys and text ---------------------------------------------------------------------------

    /// What a person types belongs at the end, and nobody types into a selection.
    fn mode_for_typing(&self) -> TermMode {
        let mut term = self.term.lock();
        let was_changed = term.selection.take().is_some() || term.grid().display_offset() > 0;
        term.scroll_display(Scroll::Bottom);
        let mode = *term.mode();
        drop(term);
        if was_changed {
            self.shared.tell();
        }
        mode
    }

    /// A key that writes no letter.
    pub fn press(&self, key: Key, held: Held) {
        let mode = self.mode_for_typing();
        self.shared.write(keys::press(key, held, mode));
    }

    /// One or more letters from the keyboard.
    pub fn type_letters(&self, text: &str, held: Held) {
        self.mode_for_typing();
        self.shared.write(keys::letters(text, held));
    }

    /// Text from the clipboard.
    pub fn paste(&self, text: &str) {
        let mode = self.mode_for_typing();
        self.shared.write(keys::paste(text, mode));
    }

    /// Writes the paths behind the cursor, ready to be used in a command. `false`, and nothing is written, if
    /// one of them has characters that no terminal can take.
    pub fn insert_paths(&self, paths: &[&Path]) -> bool {
        let quoted: Option<Vec<_>> = paths.iter().map(|path| quoted(path.as_os_str())).collect();
        let Some(quoted) = quoted else {
            return false;
        };
        let mode = self.mode_for_typing();
        let mut bytes = quoted.join(&b' ');
        bytes.push(b' ');
        if mode.contains(TermMode::BRACKETED_PASTE) {
            bytes = [b"\x1b[200~", bytes.as_slice(), b"\x1b[201~"].concat();
        }
        self.shared.write(bytes);
        true
    }

    /// Tells the shell to go to this folder.
    pub fn go_to(&self, folder: &Path) -> Result<(), CannotGo> {
        let path = quoted(folder.as_os_str()).ok_or(CannotGo::Name)?;
        let status = self.status();
        if !status.foreground.is_some_and(|running| running.is_shell) {
            return Err(CannotGo::Busy);
        }
        self.mode_for_typing();
        // To the end of the line and then everything before the cursor away: a half typed command must not
        // run. Many shells do not keep what begins with a space in their history.
        let command = [b"\x05\x15 cd ".as_slice(), &path, b"\r"].concat();
        self.shared.write(command);
        Ok(())
    }

    // ---- The mouse -------------------------------------------------------------------------------

    /// Tells the program what the mouse does in a cell. `false` if it does not want to know; then the mouse
    /// selects.
    pub fn mouse(
        &self,
        act: MouseAct,
        button: MouseButton,
        at: (usize, usize),
        held: Held,
    ) -> bool {
        let mode = *self.term.lock().mode();
        match keys::mouse(act, button, at, held, mode) {
            Some(bytes) => {
                self.shared.write(bytes);
                true
            }
            None => mode.intersects(TermMode::MOUSE_MODE),
        }
    }

    /// The wheel. A positive number goes back to what is above. Programs that fill the whole screen get
    /// arrow keys if they do not ask for the mouse.
    pub fn wheel(&mut self, lines: i32, at: (usize, usize), held: Held) {
        let mode = *self.term.lock().mode();
        let act = if lines > 0 {
            MouseAct::WheelUp
        } else {
            MouseAct::WheelDown
        };
        let steps = usize::try_from(lines.unsigned_abs()).unwrap_or(0).min(100);
        if let Some(bytes) = keys::mouse(act, MouseButton::None, at, held, mode) {
            self.shared.write(bytes.repeat(steps));
        } else if mode.contains(TermMode::ALT_SCREEN | TermMode::ALTERNATE_SCROLL) {
            let key = if lines > 0 { Key::Up } else { Key::Down };
            let bytes = keys::press(key, Held::default(), mode);
            self.shared.write(bytes.repeat(steps));
        } else {
            self.scroll(lines);
        }
    }

    /// Moves the view by this many lines. A positive number goes back.
    pub fn scroll(&mut self, lines: i32) {
        self.term.lock().scroll_display(Scroll::Delta(lines));
        self.shared.tell();
    }

    /// Shows the place with this many lines below the screen.
    pub fn scroll_to(&mut self, scrolled: usize) {
        let now = self.term.lock().grid().display_offset();
        self.scroll(to_i32(scrolled) - to_i32(now));
    }

    /// Begins to select.
    pub fn select(&mut self, grab: Grab, at: Spot) {
        let mut term = self.term.lock();
        let (point, side) = place(&term, at);
        let kind = match grab {
            Grab::Letters => SelectionType::Simple,
            Grab::Words => SelectionType::Semantic,
            Grab::Lines => SelectionType::Lines,
            Grab::Block => SelectionType::Block,
        };
        term.selection = Some(Selection::new(kind, point, side));
        drop(term);
        self.shared.tell();
    }

    /// Selects up to here.
    pub fn extend_selection(&mut self, at: Spot) {
        let mut term = self.term.lock();
        let (point, side) = place(&term, at);
        if let Some(selection) = &mut term.selection {
            selection.update(point, side);
        }
        drop(term);
        self.shared.tell();
    }

    /// Selects everything, also what is above the screen.
    pub fn select_all(&mut self) {
        let mut term = self.term.lock();
        let start = Point::new(term.topmost_line(), Column(0));
        let end = Point::new(term.bottommost_line(), term.last_column());
        let mut selection = Selection::new(SelectionType::Simple, start, Side::Left);
        selection.update(end, Side::Right);
        term.selection = Some(selection);
        drop(term);
        self.shared.tell();
    }

    /// Selects nothing.
    pub fn clear_selection(&mut self) {
        self.term.lock().selection = None;
        self.shared.tell();
    }

    /// Reads the text at a cell of the screen. `None` if there cannot be a link.
    pub fn guess_link(&self, column: usize, row: usize) -> Option<LinkGuess> {
        let spot = Spot {
            column,
            row,
            is_right_half: false,
        };
        let term = self.term.lock();
        let (point, _) = place(&term, spot);
        let text = wrapped_text(&term, point.line);
        let scrolled = to_i32(term.grid().display_offset());
        let marked = marked_link(&term, &text, point);
        drop(term);

        // The second half of a wide letter has no letter of its own.
        let at = text.iter().rposition(|(_, place)| *place <= point)?;
        let guesses = match marked {
            Some((address, letters)) => links::Guesses::marked(&address, letters),
            None => {
                let letters: Vec<char> = text.iter().map(|(letter, _)| *letter).collect();
                let home = std::env::var_os("HOME").unwrap_or_default();
                let folder = self.status().foreground.and_then(|now| {
                    // The names on another computer mean nothing here.
                    let is_far = matches!(now.name.as_str(), "ssh" | "mosh-client" | "telnet");
                    now.folder.filter(|_| !is_far)
                });
                links::Guesses::at(&letters, at, folder.as_deref(), Path::new(&home))
            }
        };
        let place = |point: &Point| (point.column.0, point.line.0 + scrolled);
        (!guesses.is_empty()).then(|| LinkGuess {
            guesses,
            places: text.iter().map(|(_, point)| place(point)).collect(),
        })
    }

    /// The selected text.
    pub fn selected(&self) -> Option<String> {
        let text = self.term.lock().selection_to_string()?;
        (!text.is_empty()).then_some(text)
    }

    // ---- Searching -------------------------------------------------------------------------------

    /// Goes to the next place with this text: upwards first, because the newest is below. Small letters also
    /// find large ones. An empty text ends the search. `false` if it is nowhere.
    pub fn find(&mut self, text: &str, is_upwards: bool) -> bool {
        if text.is_empty() {
            self.search = None;
            self.shared.tell();
            return false;
        }
        let mut term = self.term.lock();
        let is_new = self.search.as_ref().is_none_or(|known| known.text != text);
        if is_new {
            let Ok(pattern) = RegexSearch::new(&literally(text)) else {
                return false;
            };
            self.search = Some(Search {
                text: text.to_owned(),
                pattern,
                now: None,
            });
        }
        let Some(search) = &mut self.search else {
            return false;
        };
        let bottom = viewport_to_point(
            term.grid().display_offset(),
            Point::new(term.screen_lines() - 1, term.last_column()),
        );
        let (direction, side) = if is_upwards {
            (Direction::Left, Side::Right)
        } else {
            (Direction::Right, Side::Left)
        };
        let origin = match &search.now {
            None => bottom,
            Some(now) if is_upwards => before(&term, *now.start()),
            Some(now) => after(&term, *now.end()),
        };
        search.now = term.search_next(&mut search.pattern, origin, direction, side, None);
        let found = search.now.clone();
        if let Some(found) = &found {
            term.scroll_to_point(*found.start());
        }
        drop(term);
        self.shared.tell();
        found.is_some()
    }
}

impl Drop for Terminal {
    fn drop(&mut self) {
        self.shared.send(Msg::Shutdown);
    }
}

// ---- Small things ------------------------------------------------------------------------------

fn to_i32(number: usize) -> i32 {
    i32::try_from(number).unwrap_or(i32::MAX)
}

fn flags_of(cell: Flags) -> u32 {
    const PAIRS: [(Flags, u32); 9] = [
        (Flags::BOLD, flag::BOLD),
        (Flags::ITALIC, flag::ITALIC),
        (Flags::UNDERLINE, flag::UNDERLINE),
        (Flags::DOUBLE_UNDERLINE, flag::DOUBLE_UNDERLINE),
        (Flags::UNDERCURL, flag::CURLY_UNDERLINE),
        (Flags::DOTTED_UNDERLINE, flag::DOTTED_UNDERLINE),
        (Flags::DASHED_UNDERLINE, flag::DASHED_UNDERLINE),
        (Flags::STRIKEOUT, flag::STRUCK_OUT),
        (Flags::WIDE_CHAR, flag::WIDE),
    ];
    let mine = PAIRS.iter().filter(|(theirs, _)| cell.contains(*theirs));
    mine.fold(0, |sum, (_, mine)| sum | mine)
}

/// All places on the screen that the search has found, each from its start to its end.
fn visible_matches<T>(term: &Term<T>, pattern: &mut RegexSearch) -> Vec<(Point, Point)> {
    let offset = term.grid().display_offset();
    let start = viewport_to_point(offset, Point::new(0, Column(0)));
    let end = Point::new(term.screen_lines() - 1, term.last_column());
    let end = viewport_to_point(offset, end);
    // A long line may begin above the screen.
    let start = term.line_search_left(start);
    RegexIter::new(start, end, Direction::Right, term, pattern)
        .map(|found| (*found.start(), *found.end()))
        .collect()
}

fn place<T>(term: &Term<T>, spot: Spot) -> (Point, Side) {
    let column = Column(spot.column.min(term.columns() - 1));
    let row = spot.row.min(term.screen_lines() - 1);
    let side = if spot.is_right_half {
        Side::Right
    } else {
        Side::Left
    };
    let point = viewport_to_point(term.grid().display_offset(), Point::new(row, column));
    (point, side)
}

/// A line with those before and after it that are the same line for the program, letter by letter.
fn wrapped_text<T>(term: &Term<T>, line: Line) -> Vec<(char, Point)> {
    let grid = term.grid();
    let goes_on = |line: Line| {
        grid[line][term.last_column()]
            .flags
            .contains(Flags::WRAPLINE)
    };
    let (mut first, mut last) = (line, line);
    while first > term.topmost_line() && line - first < MOST_WRAPPED && goes_on(first - 1) {
        first -= 1;
    }
    while last < term.bottommost_line() && last - line < MOST_WRAPPED && goes_on(last) {
        last += 1;
    }
    let is_rest = Flags::WIDE_CHAR_SPACER | Flags::LEADING_WIDE_CHAR_SPACER;
    let mut text = Vec::new();
    let mut now = first;
    while now <= last {
        for column in 0..term.columns() {
            let cell = &grid[now][Column(column)];
            if cell.flags.intersects(is_rest) {
                continue;
            }
            let point = Point::new(now, Column(column));
            text.push((cell.c, point));
            let more = cell.zerowidth().unwrap_or_default();
            text.extend(more.iter().map(|&letter| (letter, point)));
        }
        now += 1;
    }
    text
}

/// A link that a program has marked at this place, and which letters belong to it.
fn marked_link<T>(
    term: &Term<T>,
    text: &[(char, Point)],
    at: Point,
) -> Option<(String, Range<usize>)> {
    let link_at = |point: Point| term.grid()[point].hyperlink();
    let link = link_at(at)?;
    let is_same = |place: &usize| link_at(text[*place].1).as_ref() == Some(&link);
    let here = text.iter().rposition(|(_, place)| *place <= at)?;
    let first = (0..=here).rev().take_while(is_same).last()?;
    let last = (here..text.len()).take_while(is_same).last()?;
    Some((link.uri().to_owned(), first..last + 1))
}

/// The place before this one. The first one is followed by the last one, so that a search goes around.
fn before<T>(term: &Term<T>, point: Point) -> Point {
    if point.column > Column(0) {
        Point::new(point.line, point.column - 1)
    } else if point.line > term.topmost_line() {
        Point::new(point.line - 1, term.last_column())
    } else {
        Point::new(term.bottommost_line(), term.last_column())
    }
}

fn after<T>(term: &Term<T>, point: Point) -> Point {
    if point.column < term.last_column() {
        Point::new(point.line, point.column + 1)
    } else if point.line < term.bottommost_line() {
        Point::new(point.line + 1, Column(0))
    } else {
        Point::new(Line(term.topmost_line().0), Column(0))
    }
}

/// A pattern that finds exactly this text.
fn literally(text: &str) -> String {
    let mut pattern = String::with_capacity(text.len() * 2);
    for letter in text.chars() {
        if letter.is_ascii_punctuation() {
            pattern.push('\\');
        }
        pattern.push(letter);
    }
    pattern
}

/// A name so that every usual shell takes it for one word: sh, bash, zsh and fish. `None` if it has control
/// characters. These have no form that all shells know, and could do anything in a terminal.
fn quoted(name: &OsStr) -> Option<Vec<u8>> {
    let bytes = name.as_bytes();
    let has_control = match std::str::from_utf8(bytes) {
        Ok(text) => text.chars().any(char::is_control),
        Err(_) => bytes.iter().any(|byte| byte.is_ascii_control()),
    };
    if has_control {
        return None;
    }
    let is_simple = |byte: &u8| {
        byte.is_ascii_alphanumeric() || !byte.is_ascii() || b"/._-+,:@%=".contains(byte)
    };
    let mut quoted = Vec::with_capacity(bytes.len() + 8);
    for byte in bytes {
        if !is_simple(byte) {
            quoted.push(b'\\');
        }
        quoted.push(*byte);
    }
    Some(quoted)
}

/// Variables of other terminals. Programs would take this one for that other one, if Native Commander was
/// started from there. The last ones belong to an AppImage and mean nothing outside of it.
#[cfg(not(target_os = "macos"))]
const OF_OTHERS: [&str; 24] = [
    "ALACRITTY_LOG",
    "ALACRITTY_SOCKET",
    "ALACRITTY_WINDOW_ID",
    "COLUMNS",
    "GHOSTTY_BIN_DIR",
    "GHOSTTY_RESOURCES_DIR",
    "GHOSTTY_SHELL_FEATURES",
    "KITTY_LISTEN_ON",
    "KITTY_PID",
    "KITTY_WINDOW_ID",
    "KONSOLE_VERSION",
    "LINES",
    "STY",
    "TERMINFO",
    "TMUX",
    "TMUX_PANE",
    "VTE_VERSION",
    "WEZTERM_EXECUTABLE",
    "WEZTERM_PANE",
    "WINDOWID",
    "APPDIR",
    "APPIMAGE",
    "ARGV0",
    "OWD",
];

fn how_to_start(start: &Start) -> tty::Options {
    let mut env = vec![
        ("TERM", "xterm-256color"),
        ("COLORTERM", "truecolor"),
        ("TERM_PROGRAM", "NativeCommander"),
        ("TERM_PROGRAM_VERSION", env!("CARGO_PKG_VERSION")),
    ];
    // A program that macOS has opened gets no language, and then a shell takes a letter with an accent for
    // several characters.
    let is_set = |name| std::env::var_os(name).is_some_and(|value| !value.is_empty());
    let knows_language = ["LC_ALL", "LC_CTYPE", "LANG"].into_iter().any(is_set);
    if cfg!(target_os = "macos") && !knows_language {
        env.push(("LANG", "en_US.UTF-8"));
    }
    tty::Options {
        shell: which_shell(start),
        working_directory: Some(start.folder.clone()),
        drain_on_exit: true,
        env: env
            .into_iter()
            .map(|(name, value)| (name.into(), value.into()))
            .collect(),
    }
}

#[cfg(not(target_os = "macos"))]
fn which_shell(start: &Start) -> Option<tty::Shell> {
    let own = || std::env::var("SHELL").ok().filter(|own| !own.is_empty());
    let shell = start.program.clone().or_else(own);
    let mut words: Vec<String> = Vec::new();
    for name in OF_OTHERS {
        words.extend(["-u".to_owned(), name.to_owned()]);
    }
    words.push(shell.unwrap_or_else(|| "/bin/sh".to_owned()));
    Some(tty::Shell::new("/usr/bin/env".to_owned(), words))
}

/// macOS wants a shell that has logged in, and the library knows how. Programs there do not get the variables
/// of whoever opened them.
#[cfg(target_os = "macos")]
fn which_shell(start: &Start) -> Option<tty::Shell> {
    let program = start.program.clone()?;
    Some(tty::Shell::new(program, vec!["-l".to_owned()]))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn names_are_one_word_for_every_shell() {
        let quoted = |name: &str| quoted(OsStr::new(name)).map(|it| String::from_utf8(it).unwrap());
        assert_eq!(quoted("/a/b-c_1.txt").unwrap(), "/a/b-c_1.txt");
        assert_eq!(quoted("/a b/it's $5").unwrap(), r"/a\ b/it\'s\ \$5");
        assert_eq!(quoted("/~x;rm *&").unwrap(), r"/\~x\;rm\ \*\&");
        assert_eq!(quoted("/фото/é").unwrap(), "/фото/é");
        assert_eq!(quoted("/a\nb"), None);
        assert_eq!(quoted("/a\u{9b}31mb"), None);
    }

    #[test]
    fn a_text_is_searched_as_it_is() {
        assert_eq!(literally("a.b*[é]"), r"a\.b\*\[é\]");
    }
}
