//! Neither a shell that cannot be started nor one whose window is gone may end the program. This is a test
//! program of its own, because it changes what a signal does for all threads.

use std::io;
use std::time::{Duration, Instant};

use nc_core::terminal::{Palette, Size, Start, Terminal};

fn open(program: &str) -> io::Result<Terminal> {
    Terminal::open(Start {
        folder: std::env::temp_dir(),
        program: Some(program.to_owned()),
        size: Size {
            columns: 60,
            rows: 10,
            cell_width: 8,
            cell_height: 16,
        },
        history: 10,
        palette: Palette {
            named: [0x80_80_80; 16],
            foreground: 0xDD_DD_DD,
            background: 0x10_10_10,
            cursor: 0xFF_CC_00,
        },
    })
}

fn wait_for_the_end(terminal: &mut Terminal) {
    let start = Instant::now();
    while terminal.status().ended.is_none() {
        assert!(start.elapsed() < Duration::from_secs(20));
        std::thread::sleep(Duration::from_millis(5));
        terminal.screen();
    }
}

#[test]
fn the_program_lives_on_without_a_shell() {
    // SAFETY: no other test runs in this program. Programs that do not begin in Rust are like this, and both
    // windows are such programs.
    unsafe { libc::signal(libc::SIGPIPE, libc::SIG_DFL) };
    if let Ok(mut terminal) = open("/no/such/shell") {
        wait_for_the_end(&mut terminal);
    }
    // The end of this one is also told to whoever has listened to the first one.
    let program = ["/usr/bin/false", "/bin/false"]
        .into_iter()
        .find(|path| std::path::Path::new(path).exists())
        .expect("a program that gives up at once");
    wait_for_the_end(&mut open(program).unwrap());
    // Here the window goes away while its thread still has something to say.
    for _ in 0..20 {
        drop(open(program).unwrap());
    }
    std::thread::sleep(Duration::from_millis(300));
}
