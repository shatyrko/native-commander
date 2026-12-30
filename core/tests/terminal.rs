//! A real shell in a real terminal, seen the way a window sees it.

use std::fs;
use std::os::fd::AsFd;
use std::os::unix::fs::PermissionsExt;
use std::path::Path;
use std::time::{Duration, Instant};

use nc_core::terminal::{
    CannotGo, Cursor, Grab, Held, Key, LinkTarget, MouseAct, MouseButton, Palette, Screen, Size,
    Spot, Start, Terminal, flag,
};
use tempfile::TempDir;

const NONE: Held = Held {
    shift: false,
    alt: false,
    ctrl: false,
};

const PALETTE: Palette = Palette {
    named: [
        0x00_00_00, 0xAA_00_00, 0x00_AA_00, 0xAA_55_00, 0x00_00_AA, 0xAA_00_AA, 0x00_AA_AA,
        0xAA_AA_AA, 0x55_55_55, 0xFF_55_55, 0x55_FF_55, 0xFF_FF_55, 0x55_55_FF, 0xFF_55_FF,
        0x55_FF_FF, 0xFF_FF_FF,
    ],
    foreground: 0xDD_DD_DD,
    background: 0x10_10_10,
    cursor: 0xFF_CC_00,
};

const SIZE: Size = Size {
    columns: 60,
    rows: 10,
    cell_width: 8,
    cell_height: 16,
};

struct Shell {
    folder: TempDir,
    terminal: Terminal,
}

/// Waits for the thread of the terminal like the loop of a window does.
fn wait_for_signal(terminal: &Terminal, longest: Duration) {
    use rustix::event::{PollFd, PollFlags, Timespec, poll};
    let time = Timespec {
        tv_sec: 0,
        tv_nsec: i64::from(longest.subsec_nanos()),
    };
    let fd = terminal.signal();
    let fds = &mut [PollFd::from_borrowed_fd(fd.as_fd(), PollFlags::IN)];
    // The end of another shell interrupts it.
    match poll(fds, Some(&time)) {
        Ok(_) | Err(rustix::io::Errno::INTR) => {}
        Err(error) => panic!("{error}"),
    }
}

/// A shell that behaves the same on every computer: no files of the person, and a short prompt.
fn script(folder: &Path) -> String {
    let path = folder.join("shell");
    let text = "#!/bin/sh\nunset ENV\nexport BASH_SILENCE_DEPRECATION_WARNING=1\nPS1='$ ' HISTFILE=/dev/null exec /bin/sh -i\n";
    fs::write(&path, text).unwrap();
    fs::set_permissions(&path, fs::Permissions::from_mode(0o755)).unwrap();
    path.into_os_string().into_string().unwrap()
}

impl Shell {
    fn open() -> Self {
        Self::with(SIZE, 1000)
    }

    fn with(size: Size, history: usize) -> Self {
        let folder = tempfile::tempdir().unwrap();
        let program = script(folder.path());
        fs::create_dir(folder.path().join("work")).unwrap();
        let terminal = Terminal::open(Start {
            folder: folder.path().join("work"),
            program: Some(program),
            size,
            history,
            palette: PALETTE,
        })
        .unwrap();
        let mut shell = Self { folder, terminal };
        shell.until(|screen| line(screen, 0).ends_with('$'));
        shell
    }

    /// The screen, as soon as it is as described.
    fn until(&mut self, is_done: impl Fn(&Screen) -> bool) -> Screen {
        let start = Instant::now();
        loop {
            let screen = self.terminal.screen();
            if is_done(screen) {
                return screen.clone();
            }
            let text = all(screen);
            assert!(start.elapsed() < Duration::from_secs(20), "it says\n{text}");
            wait_for_signal(&self.terminal, Duration::from_millis(100));
        }
    }

    fn until_says(&mut self, text: &str) -> Screen {
        self.until(|screen| all(screen).contains(text))
    }

    /// Until a program has written "go". The command itself contains it too, but never alone in a line.
    fn until_ready(&mut self) -> Screen {
        self.until(|screen| (0..screen.rows).any(|row| line(screen, row) == "go"))
    }

    fn run(&mut self, command: &str) {
        self.terminal.type_letters(command, NONE);
        self.terminal.press(Key::Enter, NONE);
    }
}

fn line(screen: &Screen, row: usize) -> String {
    let cells = &screen.cells[row * screen.columns..][..screen.columns];
    let letters = cells
        .iter()
        .map(|cell| char::from_u32(cell.text).filter(|&letter| letter != '\0'));
    let text: String = letters.map(|letter| letter.unwrap_or(' ')).collect();
    text.trim_end().to_owned()
}

fn all(screen: &Screen) -> String {
    let lines: Vec<_> = (0..screen.rows).map(|row| line(screen, row)).collect();
    lines.join("\n").trim_end().to_owned()
}

/// Where this text is on the screen: column and row.
fn find(screen: &Screen, text: &str) -> (usize, usize) {
    let place = (0..screen.rows).find_map(|row| {
        let line = line(screen, row);
        let bytes = line.find(text)?;
        Some((line[..bytes].chars().count(), row))
    });
    place.unwrap_or_else(|| panic!("no {text} in\n{}", all(screen)))
}

fn cell(screen: &Screen, (column, row): (usize, usize)) -> nc_core::terminal::ScreenCell {
    screen.cells[row * screen.columns + column]
}

fn spot((column, row): (usize, usize), is_right_half: bool) -> Spot {
    Spot {
        column,
        row,
        is_right_half,
    }
}

#[test]
fn a_command_runs_and_its_output_appears() {
    let mut shell = Shell::open();
    let screen = shell.until(|screen| screen.cursor_at == (2, 0));
    assert_eq!((screen.columns, screen.rows), (60, 10));
    assert_eq!(screen.cursor, Cursor::Block);
    assert_eq!(screen.background, PALETTE.background);
    shell.run("echo $((40 + 2)) $TERM $COLORTERM; pwd -P");
    let screen = shell.until_says("42 xterm-256color truecolor");
    let work = shell.folder.path().join("work").canonicalize().unwrap();
    let start: String = work.to_str().unwrap().chars().take(20).collect();
    shell.until_says(&start);
    let plain = cell(&screen, (0, 0));
    assert_eq!(plain.foreground, PALETTE.foreground);
    assert_ne!(plain.flags & flag::PLAIN, 0);
}

#[test]
fn colours_and_styles_are_the_ones_of_the_theme() {
    let mut shell = Shell::open();
    shell.run(
        r"clear; printf '\033[31mred\033[0m \033[1;4;58;5;196mline\033[0m \033[7mback\033[0m \033[38;2;1;2;3;48;5;21mown\033[0m \344\275\240 e\314\201 \033[9mout\033[0m|\n'",
    );
    let screen = shell.until_says("out|");
    let at = |text| cell(&screen, find(&screen, text));
    assert_eq!(at("red").foreground, PALETTE.named[1]);
    let line = at("line");
    assert_eq!(line.flags & flag::BOLD, flag::BOLD);
    assert_eq!(line.flags & flag::UNDERLINE, flag::UNDERLINE);
    assert_eq!(line.underline, 0xFF_00_00);
    let back = at("back");
    assert_eq!(back.foreground, PALETTE.background);
    assert_eq!(back.background, PALETTE.foreground);
    assert_eq!(back.flags & flag::PLAIN, 0);
    let own = at("own");
    assert_eq!((own.foreground, own.background), (0x01_02_03, 0x00_00_FF));
    assert_eq!(at("你").flags & flag::WIDE, flag::WIDE);
    assert_eq!(at("out").flags & flag::STRUCK_OUT, flag::STRUCK_OUT);
    let joined: Vec<_> = screen.joined.values().collect();
    assert_eq!(joined, ["e\u{301}"]);

    let mut other = PALETTE;
    other.named[1] = 0x12_34_56;
    shell.terminal.set_palette(other);
    let red = find(&screen, "red");
    shell.until(|screen| cell(screen, red).foreground == 0x12_34_56);
}

#[test]
fn it_says_where_the_shell_is_and_what_runs() {
    let mut shell = Shell::open();
    let work = shell.folder.path().join("work").canonicalize().unwrap();
    let running = shell.terminal.status().foreground.unwrap();
    assert!(running.is_shell, "{running:?}");
    assert_eq!(running.folder.as_deref(), Some(work.as_path()));

    let odd = work.join("it's (a) $folder; ~&");
    fs::create_dir(&odd).unwrap();
    shell.terminal.type_letters("half a command", NONE);
    shell.until_says("half a command");
    shell.terminal.go_to(&odd).unwrap();
    let start = Instant::now();
    loop {
        let folder = shell.terminal.status().foreground.unwrap().folder;
        if folder.as_deref() == Some(odd.as_path()) {
            break;
        }
        let text = all(shell.terminal.screen());
        assert!(start.elapsed() < Duration::from_secs(20), "{text}");
        wait_for_signal(&shell.terminal, Duration::from_millis(50));
    }

    shell.run("clear; printf '\\033]0;busy now\\007'; echo here; cat");
    shell.until_says("here");
    let start = Instant::now();
    let status = loop {
        let status = shell.terminal.status();
        let runs = status.foreground.as_ref().map(|it| it.name.as_str());
        if runs == Some("cat") && status.title == "busy now" {
            break status;
        }
        assert!(start.elapsed() < Duration::from_secs(20), "{status:?}");
        std::thread::sleep(Duration::from_millis(10));
    };
    assert!(!status.foreground.unwrap().is_shell);
    assert_eq!(shell.terminal.go_to(&work), Err(CannotGo::Busy));
    // Ctrl+C ends the program, and the shell is there again.
    let ctrl = Held { ctrl: true, ..NONE };
    shell.terminal.type_letters("c", ctrl);
    shell.until(|screen| all(screen).ends_with('$'));
    assert_eq!(
        shell.terminal.go_to(Path::new("/a\nb")),
        Err(CannotGo::Name)
    );
}

/// There it is started by another program, which must not be taken for something that runs.
#[cfg(target_os = "macos")]
#[test]
fn the_shell_of_the_person_is_recognised() {
    let folder = tempfile::tempdir().unwrap();
    let work = folder.path().canonicalize().unwrap();
    let terminal = Terminal::open(Start {
        folder: work.clone(),
        program: None,
        size: SIZE,
        history: 100,
        palette: PALETTE,
    })
    .unwrap();
    let start = Instant::now();
    loop {
        let status = terminal.status();
        let is_there = |it: &nc_core::terminal::Foreground| {
            it.is_shell && it.folder.as_ref() == Some(&work) && it.name != "login"
        };
        if status.foreground.as_ref().is_some_and(is_there) {
            break;
        }
        assert!(start.elapsed() < Duration::from_secs(20), "{status:?}");
        std::thread::sleep(Duration::from_millis(20));
    }
}

#[test]
fn the_end_of_the_shell_is_told() {
    let mut shell = Shell::open();
    shell.run("exit 3");
    let start = Instant::now();
    while shell.terminal.status().ended.is_none() {
        assert!(start.elapsed() < Duration::from_secs(20));
        wait_for_signal(&shell.terminal, Duration::from_millis(100));
        shell.terminal.screen();
    }
    let status = shell.terminal.status();
    assert_eq!(status.ended, Some(Some(3)));
    assert_eq!(status.foreground, None);
    // Nothing of this has an effect any more, and nothing breaks.
    shell.run("echo too late");
    shell.terminal.resize(Size {
        columns: 40,
        ..SIZE
    });
    assert_eq!(shell.terminal.screen().columns, 40);
}

#[test]
fn closing_ends_what_runs_and_does_not_wait() {
    let mut shell = Shell::open();
    shell.run("echo $$ > pid; echo ready; exec sleep 1000");
    shell.until_says("\nready");
    let file = shell.folder.path().join("work/pid");
    let process: i32 = fs::read_to_string(file).unwrap().trim().parse().unwrap();
    let process = rustix::process::Pid::from_raw(process).unwrap();
    let start = Instant::now();
    drop(shell.terminal);
    assert!(start.elapsed() < Duration::from_millis(200));
    until_ended(process);
}

fn until_ended(process: rustix::process::Pid) {
    let start = Instant::now();
    while rustix::process::test_kill_process(process).is_ok() {
        assert!(start.elapsed() < Duration::from_secs(20), "it still runs");
        std::thread::sleep(Duration::from_millis(10));
    }
}

/// On macOS a program that has written something waits until somebody reads it, also at its end.
#[test]
fn closing_ends_a_program_that_writes_without_an_end() {
    for command in ["exec yes", "yes"] {
        let mut shell = Shell::open();
        shell.run(&format!("echo $$ > pid; echo ready; {command}"));
        shell.until_says("\ny\ny");
        let file = shell.folder.path().join("work/pid");
        let process: i32 = fs::read_to_string(file).unwrap().trim().parse().unwrap();
        drop(shell.terminal);
        until_ended(rustix::process::Pid::from_raw(process).unwrap());
    }
}

#[test]
fn a_shell_that_does_not_exist_is_told() {
    let folder = tempfile::tempdir().unwrap();
    let start = Start {
        folder: folder.path().join("gone"),
        program: Some("/no/such/shell".to_owned()),
        size: SIZE,
        history: 10,
        palette: PALETTE,
    };
    // Either at once or as a shell that ends at once with a message.
    let Ok(mut terminal) = Terminal::open(start) else {
        return;
    };
    let start = Instant::now();
    while terminal.status().ended.is_none() {
        assert!(start.elapsed() < Duration::from_secs(20));
        wait_for_signal(&terminal, Duration::from_millis(100));
        terminal.screen();
    }
    assert_ne!(terminal.status().ended, Some(Some(0)));
}

#[test]
fn what_is_above_the_screen_can_be_seen_and_found() {
    let mut shell = Shell::open();
    shell.run("clear; for n in 1 2 3 4 5 6 7 8 9; do echo Line.$n; echo; done; echo end");
    let screen = shell.until_says("\nend");
    assert!(screen.history >= 9, "{}", screen.history);
    assert_eq!(screen.scrolled, 0);
    shell.terminal.wheel(5, (0, 0), NONE);
    let screen = shell.until(|screen| screen.scrolled == 5);
    assert_eq!(screen.cursor, Cursor::Hidden);
    // Somebody who types wants to see it.
    shell.terminal.type_letters("x", NONE);
    let screen = shell.until(|screen| screen.scrolled == 0);
    assert_eq!(screen.cursor, Cursor::Block);
    shell.terminal.press(Key::Backspace, NONE);

    // Dots are dots, and small letters find large ones.
    assert!(shell.terminal.find("line.9", true));
    let screen = shell.terminal.screen().clone();
    let at = cell(&screen, find(&screen, "Line.9"));
    assert_eq!(at.flags & flag::FOUND_NOW, flag::FOUND_NOW);
    assert!(shell.terminal.find("line.", true));
    let now = |screen: &Screen| {
        let row = screen
            .cells
            .iter()
            .position(|cell| cell.flags & flag::FOUND_NOW != 0);
        line(screen, row.unwrap() / screen.columns)
    };
    assert_eq!(now(shell.terminal.screen()), "Line.9");
    for number in (1..9).rev() {
        assert!(shell.terminal.find("line.", true));
        assert_eq!(now(shell.terminal.screen()), format!("Line.{number}"));
    }
    assert!(shell.terminal.screen().scrolled > 0);
    // Down again, and around the end.
    assert!(shell.terminal.find("line.", false));
    assert_eq!(now(shell.terminal.screen()), "Line.2");
    assert!(!shell.terminal.find("nowhere", true));
    assert!(!shell.terminal.find("Lin3", true));
    assert!(!shell.terminal.find("", true));
    let is_found = |screen: &Screen| screen.cells.iter().any(|it| it.flags & flag::FOUND != 0);
    assert!(!is_found(shell.terminal.screen()));
}

#[test]
fn text_can_be_selected() {
    let mut shell = Shell::open();
    shell.run("clear; echo one two-three four; echo five");
    let screen = shell.until_says("\nfive");
    let (column, row) = find(&screen, "two-three");
    let terminal = &mut shell.terminal;
    assert_eq!(terminal.selected(), None);
    terminal.select(Grab::Letters, spot((column, row), false));
    terminal.extend_selection(spot((column + 2, row), true));
    assert_eq!(terminal.selected().as_deref(), Some("two"));
    let is_selected = |screen: &Screen, column| {
        cell(screen, (column, row)).flags & flag::SELECTED == flag::SELECTED
    };
    let screen = terminal.screen().clone();
    let selected: Vec<_> = (0..screen.columns)
        .filter(|&column| is_selected(&screen, column))
        .collect();
    assert_eq!(selected, [column, column + 1, column + 2]);
    terminal.select(Grab::Words, spot((column + 1, row), false));
    assert_eq!(terminal.selected().as_deref(), Some("two-three"));
    terminal.select(Grab::Lines, spot((column, row), false));
    assert_eq!(terminal.selected().as_deref(), Some("one two-three four\n"));
    terminal.select_all();
    assert!(terminal.selected().unwrap().contains("four\nfive\n"));
    // Far outside is the last cell.
    terminal.select(Grab::Letters, spot((0, row + 1), false));
    terminal.extend_selection(spot((5000, row + 1), true));
    assert_eq!(terminal.selected().as_deref(), Some("five"));
    // Typing ends it.
    terminal.type_letters("x", NONE);
    assert_eq!(terminal.selected(), None);
}

#[test]
fn pasted_text_and_paths_arrive_as_they_are() {
    let mut shell = Shell::open();
    // It asks for the marks, and shows what it gets.
    shell.run("clear; printf '\\033[?2004hgo\\n'; stty -echo -icanon; cat -v");
    shell.until_ready();
    shell.terminal.paste("a\nb\x1b[201~");
    shell.until_says("^[[200~a");
    shell.until_says("b[201~^[[201~");
    let paths = [Path::new("/a b/c"), Path::new("/d")];
    assert!(shell.terminal.insert_paths(&paths));
    shell.until_says(r"^[[200~/a\ b/c /d ^[[201~");
    assert!(!shell.terminal.insert_paths(&[Path::new("/a\x1bb")]));
}

#[test]
fn programs_get_the_keys_and_the_mouse_they_ask_for() {
    let mut shell = Shell::open();
    assert!(!shell.terminal.screen().wants_mouse);
    let (press, left) = (MouseAct::Press, MouseButton::Left);
    assert!(!shell.terminal.mouse(press, left, (4, 2), NONE));
    // Another screen, keys for programs, the mouse, and news about the focus.
    shell.run("printf '\\033[?1049h\\033[?1h\\033[?1000;1006h\\033[?1004hgo\\n'; stty -echo -icanon; cat -v");
    let screen = shell.until_ready();
    assert!(screen.wants_mouse);
    assert_eq!(screen.history, 0);
    assert!(shell.terminal.mouse(press, left, (4, 2), NONE));
    shell.until_says("^[[<0;5;3M");
    shell.terminal.wheel(-2, (0, 0), NONE);
    shell.until_says("^[[<65;1;1M^[[<65;1;1M");
    shell.terminal.press(Key::Up, NONE);
    shell.until_says("^[OA");
    shell.terminal.set_focused(false);
    shell.until_says("^[[O");
}

#[test]
fn a_pager_scrolls_with_the_wheel() {
    let mut shell = Shell::open();
    shell.run("printf '\\033[?1049hgo\\n'; stty -echo -icanon; cat -v");
    shell.until_ready();
    shell.terminal.wheel(-3, (0, 0), NONE);
    shell.until_says("^[[B^[[B^[[B");
    shell.terminal.wheel(1, (0, 0), NONE);
    shell.until_says("^[[A");
}

#[test]
fn programs_get_answers_but_never_the_clipboard() {
    let mut shell = Shell::open();
    // Where is the cursor, what is the background, how large is a cell, and what is in the clipboard?
    shell.run(
        "clear; stty -echo -icanon min 0 time 10; printf '\\033[6n\\033]11;?\\007\\033[14t\\033]52;c;?\\007'; cat -v; echo; echo done",
    );
    let screen = shell.until_says("\ndone");
    let text = all(&screen);
    assert!(text.contains("^[[1;1R"), "{text}");
    assert!(text.contains("^[]11;rgb:1010/1010/1010"), "{text}");
    assert!(text.contains("^[[4;160;480t"), "{text}");
    assert!(!text.contains("52;"), "{text}");
    assert_eq!(shell.terminal.take_copied(), None);
    // But they may put something there.
    shell.run("clear; printf '\\033]52;c;aGVsbG8=\\007'; echo copied");
    shell.until_says("copied\n");
    assert_eq!(shell.terminal.take_copied().as_deref(), Some("hello"));
    assert_eq!(shell.terminal.take_copied(), None);
}

#[test]
fn another_size_reaches_the_programs() {
    let mut shell = Shell::open();
    shell.terminal.resize(Size {
        columns: 33,
        rows: 7,
        ..SIZE
    });
    shell.run("clear; stty size");
    let screen = shell.until_says("7 33");
    assert_eq!((screen.columns, screen.rows), (33, 7));
    assert_eq!(screen.cells.len(), 33 * 7);
    // Nonsense is brought to what is possible.
    shell.terminal.resize(Size {
        columns: 0,
        rows: 0,
        ..SIZE
    });
    let screen = shell.terminal.screen();
    assert_eq!((screen.columns, screen.rows), (2, 1));
}

#[test]
fn much_output_does_not_pile_up() {
    let mut shell = Shell::with(SIZE, 200);
    shell.run(
        "clear; i=0; while [ $i -lt 20000 ]; do echo number $i; i=$((i+1)); done; echo finished",
    );
    // A window that is slow: it still sees the end soon, because it never sees what is gone already.
    let start = Instant::now();
    let mut pictures = 0;
    loop {
        std::thread::sleep(Duration::from_millis(16));
        pictures += 1;
        if all(shell.terminal.screen()).contains("\nfinished") {
            break;
        }
        assert!(start.elapsed() < Duration::from_secs(60));
    }
    assert!(pictures < 60 * 60, "{pictures}");
    assert_eq!(shell.terminal.screen().history, 200);
}

/// The text that a link covers, and where it leads.
fn link_at(shell: &mut Shell, text: &str) -> Option<(String, LinkTarget)> {
    let screen = shell.terminal.screen().clone();
    let (column, row) = find(&screen, text);
    let link = shell.terminal.guess_link(column, row)?.check()?;
    let place = |(column, row): (usize, i32)| row * screen.columns as i32 + column as i32;
    let covered = place(link.first)..=place(link.last);
    let letters = covered.filter_map(|place| {
        let cell = usize::try_from(place).ok()?;
        char::from_u32(screen.cells.get(cell)?.text).filter(|&letter| letter != '\0')
    });
    Some((letters.collect(), link.target))
}

#[test]
fn links_are_found() {
    let mut shell = Shell::open();
    let folder = shell.folder.path().canonicalize().unwrap().join("work");
    fs::write(folder.join("notes.txt"), "").unwrap();
    fs::write(folder.join("東京 .txt"), "").unwrap();
    let address = format!("https://example.org/{}", "long/".repeat(22));
    shell.run(&format!("clear; echo {address} notes.txt:7; ls; echo go"));
    shell.until_ready();

    // It is wrapped, and the same from each of its lines.
    let web = Some((address.clone(), LinkTarget::Address(address.clone())));
    assert_eq!(link_at(&mut shell, "https"), web);
    let screen = shell.terminal.screen().clone();
    let (_, row) = find(&screen, "https://example.org/long");
    assert!(address.len() > screen.columns * 2);
    let last = shell.terminal.guess_link(0, row + 2).unwrap();
    assert_eq!(last.check().unwrap().first.1, row as i32);

    let file = |name: &str, line| LinkTarget::File {
        path: folder.join(name),
        line,
    };
    let notes = link_at(&mut shell, "notes.txt:7").unwrap();
    assert_eq!(
        notes,
        ("notes.txt:7".to_owned(), file("notes.txt", Some(7)))
    );
    // Also from the second half of a wide letter.
    let (column, row) = find(&screen, "東");
    for column in column..column + 4 {
        let link = shell.terminal.guess_link(column, row).unwrap().check();
        assert_eq!(link.unwrap().target, file("東京 .txt", None), "{column}");
    }
    assert_eq!(link_at(&mut shell, "go"), None);
}

#[test]
fn links_that_a_program_has_marked_are_found() {
    let mut shell = Shell::open();
    shell.run(
        r"clear; printf 'see \033]8;;https://example.org/x\033\\the site\033]8;;\033\\ now\ngo\n'",
    );
    shell.until_ready();
    let wanted = LinkTarget::Address("https://example.org/x".to_owned());
    for text in ["the site", "ite now"] {
        // Blanks have no letter on the screen.
        assert_eq!(
            link_at(&mut shell, text),
            Some(("thesite".to_owned(), wanted.clone()))
        );
    }
    assert_eq!(link_at(&mut shell, "now"), None);
}

#[cfg(target_os = "linux")]
#[test]
fn names_on_another_computer_are_no_links() {
    let mut shell = Shell::open();
    let program = shell.folder.path().join("ssh");
    fs::write(shell.folder.path().join("work/notes.txt"), "").unwrap();
    fs::write(
        &program,
        "#!/bin/sh\necho notes.txt https://example.org\necho go\nread x\n",
    )
    .unwrap();
    fs::set_permissions(&program, fs::Permissions::from_mode(0o755)).unwrap();
    shell.run("clear; ../ssh");
    shell.until_ready();
    assert_eq!(link_at(&mut shell, "notes.txt"), None);
    assert!(link_at(&mut shell, "https").is_some());
    shell.terminal.press(Key::Enter, NONE);
    shell.until(|screen| all(screen).ends_with("$"));
    assert!(link_at(&mut shell, "notes.txt").is_some());
}
