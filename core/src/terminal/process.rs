//! What runs in a terminal just now.

use std::os::fd::AsFd;
use std::path::PathBuf;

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
    let process = group.as_raw_nonzero().get();
    let first = i32::try_from(first).ok()?;
    Some(Foreground {
        name: system::name(process),
        folder: system::folder(process),
        is_shell: process == first || (logs_in && system::parent(process) == Some(first)),
    })
}

#[cfg(not(target_os = "macos"))]
mod system {
    use std::fs;
    use std::path::PathBuf;

    pub fn name(process: i32) -> String {
        let name = fs::read(format!("/proc/{process}/comm")).unwrap_or_default();
        String::from_utf8_lossy(&name).trim().to_owned()
    }

    pub fn folder(process: i32) -> Option<PathBuf> {
        fs::read_link(format!("/proc/{process}/cwd")).ok()
    }

    /// Nobody is between the terminal and the shell here.
    pub fn parent(_: i32) -> Option<i32> {
        None
    }
}

/// On macOS the terminal starts `login`, and that starts the shell of the person.
#[cfg(target_os = "macos")]
mod system {
    use std::ffi::{CStr, OsStr, c_int, c_void};
    use std::mem::MaybeUninit;
    use std::os::unix::ffi::OsStrExt;
    use std::path::PathBuf;

    /// Asks the system for one of its descriptions of a process.
    ///
    /// # Safety
    /// `T` is the type that belongs to `kind`.
    unsafe fn ask<T>(process: i32, kind: c_int) -> Option<T> {
        let mut answer = MaybeUninit::<T>::zeroed();
        let size = c_int::try_from(size_of::<T>()).ok()?;
        // SAFETY: the system writes at most `size` bytes into the answer, which has as many.
        let written = unsafe {
            let place = answer.as_mut_ptr().cast::<c_void>();
            libc::proc_pidinfo(process, kind, 0, place, size)
        };
        // SAFETY: it is completely written, and the caller promises that it is a `T`.
        (written == size).then(|| unsafe { answer.assume_init() })
    }

    pub fn name(process: i32) -> String {
        let mut name = [0_u8; 256];
        // SAFETY: the system writes at most as many bytes as the array has.
        let length = unsafe {
            let size = u32::try_from(name.len()).unwrap_or(0);
            libc::proc_name(process, name.as_mut_ptr().cast(), size)
        };
        let length = usize::try_from(length).unwrap_or(0).min(name.len());
        String::from_utf8_lossy(&name[..length]).into_owned()
    }

    pub fn folder(process: i32) -> Option<PathBuf> {
        // SAFETY: this is the type for this kind.
        let paths: libc::proc_vnodepathinfo = unsafe { ask(process, libc::PROC_PIDVNODEPATHINFO) }?;
        let path = &raw const paths.pvi_cdir.vip_path;
        // SAFETY: the system ends the path with a zero, and the whole text is in the answer.
        let path = unsafe { CStr::from_ptr(path.cast()) }.to_bytes();
        (!path.is_empty()).then(|| PathBuf::from(OsStr::from_bytes(path)))
    }

    pub fn parent(process: i32) -> Option<i32> {
        // SAFETY: this is the type for this kind.
        let about: libc::proc_bsdinfo = unsafe { ask(process, libc::PROC_PIDTBSDINFO) }?;
        i32::try_from(about.pbi_ppid).ok()
    }
}
