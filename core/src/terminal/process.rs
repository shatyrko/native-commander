//! What runs in a terminal just now.

use std::os::fd::AsFd;
use std::path::PathBuf;

use crate::process;

/// The program that gets the keys.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Foreground {
    /// Its short name, for example `vim`.
    pub name: String,
    /// The folder it works in. For a shell this is where the person is.
    pub folder: Option<PathBuf>,
    /// The shell itself waits for a command, and nothing else runs.
    pub is_shell: bool,
}

/// `first` is the process that the terminal was started with: the shell itself, or a program that logs the
/// person in and starts the shell.
pub fn foreground(terminal: impl AsFd, first: u32, logs_in: bool) -> Option<Foreground> {
    let group = rustix::termios::tcgetpgrp(terminal).ok()?;
    // The group has the number of its first process.
    let current = group.as_raw_nonzero().get();
    let first = i32::try_from(first).ok()?;
    Some(Foreground {
        name: process::name(current),
        folder: process::folder(current),
        is_shell: current == first || (logs_in && process::parent(current) == Some(first)),
    })
}
