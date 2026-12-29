//! What the system tells about running programs.

#[cfg(not(target_os = "macos"))]
pub use linux::{folder, name, parent};
#[cfg(target_os = "macos")]
pub use macos::{folder, name, parent};

#[cfg(not(target_os = "macos"))]
mod linux {
    use std::fs;
    use std::path::PathBuf;

    pub fn name(process: i32) -> String {
        let name = fs::read(format!("/proc/{process}/comm")).unwrap_or_default();
        String::from_utf8_lossy(&name).trim().to_owned()
    }

    /// The folder it works in.
    pub fn folder(process: i32) -> Option<PathBuf> {
        fs::read_link(format!("/proc/{process}/cwd")).ok()
    }

    pub fn parent(process: i32) -> Option<i32> {
        let about = fs::read(format!("/proc/{process}/stat")).ok()?;
        // The name stands in brackets and may have any letter in it, also a bracket.
        let after = about.iter().rposition(|&byte| byte == b')')? + 1;
        let after = std::str::from_utf8(&about[after..]).ok()?;
        after.split_ascii_whitespace().nth(1)?.parse().ok()
    }
}

#[cfg(target_os = "macos")]
mod macos {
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
