//! A shell through the C interface.

use std::mem::MaybeUninit;
use std::ptr::{null, null_mut};
use std::slice;
use std::time::{Duration, Instant};

use native_commander::*;

fn start(folder: &[u8], program: &[u8]) -> NcTerminalStart {
    NcTerminalStart {
        folder: folder.as_ptr(),
        folder_length: folder.len(),
        program: program.as_ptr(),
        program_length: program.len(),
        size: NcTerminalSize {
            columns: 40,
            rows: 5,
            cell_width: 8,
            cell_height: 16,
        },
        history: 100,
        palette: NcPalette {
            named: [0xFF_FF_FF_FF; 16],
            foreground: 0x12_34_56,
            background: 0,
            cursor: 1,
        },
    }
}

fn text(screen: &NcScreen) -> String {
    let count = (screen.columns * screen.rows) as usize;
    // SAFETY: the header promises that many cells until the next screen.
    let cells = unsafe { slice::from_raw_parts(screen.cells, count) };
    let letters = cells.iter().map(|cell| match cell.text {
        0 => ' ',
        text => char::from_u32(text).unwrap(),
    });
    letters.collect()
}

#[test]
fn a_shell_runs_and_tells_what_it_does() {
    let folder = tempfile::tempdir().unwrap();
    let folder = folder.path().canonicalize().unwrap();
    let path = folder.as_os_str().as_encoded_bytes();
    let start = start(path, b"/bin/cat");
    // SAFETY: every pointer is readable or writable, and the terminal lives until it is freed at the end.
    unsafe {
        let mut error = MaybeUninit::uninit();
        let terminal = nc_terminal_open(&start, error.as_mut_ptr());
        assert_eq!(error.assume_init().code, NcErrorCode::Ok as u32);
        assert!(!terminal.is_null());
        assert!(nc_terminal_signal(terminal) >= 0);
        let typed = "hello e\u{301}";
        nc_terminal_type(terminal, typed.as_ptr(), typed.len(), 0);
        nc_terminal_press(terminal, 0, 0);
        let begin = Instant::now();
        let mut screen = MaybeUninit::uninit();
        // Once from the terminal itself and once from the program.
        while !nc_terminal_screen(terminal, screen.as_mut_ptr())
            || text(&screen.assume_init()).matches("hello").count() < 2
        {
            assert!(begin.elapsed() < Duration::from_secs(20));
            std::thread::sleep(Duration::from_millis(5));
        }
        let screen = screen.assume_init();
        assert_eq!((screen.columns, screen.rows), (40, 5));
        assert_eq!((screen.cursor, screen.cursor_color), (1, 1));
        let first = *screen.cells;
        assert_eq!((first.text, first.foreground), (104, 0x12_34_56));
        let accent = nc_terminal_joined(terminal, 6, 0);
        assert_eq!(
            slice::from_raw_parts(accent.data, accent.length),
            "e\u{301}".as_bytes()
        );
        nc_bytes_free(accent);
        assert_eq!(nc_terminal_joined(terminal, u32::MAX, u32::MAX).length, 0);

        let mut status = MaybeUninit::uninit();
        assert!(nc_terminal_status(terminal, status.as_mut_ptr()));
        let status = status.assume_init();
        assert!(!status.is_busy && !status.has_ended);
        let program = slice::from_raw_parts(status.program, status.program_length);
        assert_eq!(program, b"cat");
        let place = slice::from_raw_parts(status.folder, status.folder_length);
        assert_eq!(place, path);

        nc_terminal_select(terminal, 1, 0, 0, false);
        let selected = nc_terminal_selected(terminal);
        assert_eq!(
            slice::from_raw_parts(selected.data, selected.length),
            b"hello"
        );
        nc_bytes_free(selected);
        assert!(!nc_terminal_find(terminal, b"HELL".as_ptr(), 4, true));
        assert!(nc_terminal_find(terminal, b"hell".as_ptr(), 4, true));
        nc_terminal_free(terminal);
    }
}

#[test]
fn nothing_breaks_without_a_terminal() {
    let folder = b"/";
    // SAFETY: the header allows null for every pointer.
    unsafe {
        let mut error = MaybeUninit::uninit();
        assert!(nc_terminal_open(null(), error.as_mut_ptr()).is_null());
        assert_eq!(
            error.assume_init().code,
            NcErrorCode::InvalidArgument as u32
        );
        let none: *mut NcTerminal = null_mut();
        nc_terminal_free(none);
        assert_eq!(nc_terminal_signal(none), -1);
        assert!(!nc_terminal_screen(none, null_mut()));
        assert!(!nc_terminal_status(none, null_mut()));
        assert_eq!(nc_terminal_go_to(none, folder.as_ptr(), 1), 1);
        assert!(!nc_terminal_insert_paths(none, null(), 0));
        assert!(!nc_terminal_mouse(none, 9, 9, 0, 0, 255));
        nc_terminal_press(none, 255, 255);
        nc_terminal_set_palette(none, null());
        assert_eq!(nc_terminal_selected(none).length, 0);
        assert_eq!(nc_terminal_take_copied(none).length, 0);

        let mut shape = NcShape::default();
        assert!(nc_cell_shape(u32::from('┌'), &mut shape));
        assert_eq!((shape.kind, shape.arms), (0, [0, 1, 1, 0]));
        assert!(nc_cell_shape(u32::from('▄'), &mut shape));
        assert_eq!((shape.kind, shape.blocks[0]), (1, [0, 4, 8, 8]));
        assert!(!nc_cell_shape(u32::from('a'), null_mut()));
        assert!(!nc_cell_shape(u32::MAX, &mut shape));
    }
}
