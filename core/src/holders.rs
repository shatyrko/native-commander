//! Which programs use a disk, so that it cannot be removed.

use std::path::{Path, PathBuf};

use crate::process;

/// A program that uses something on a disk. Several processes of the same name are one program.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Holder {
    /// Its short name, for example `vlc`.
    pub name: String,
    /// The numbers of its processes.
    pub processes: Vec<u32>,
    /// A few of the files and folders it has open there. On macOS the system does not tell.
    pub files: Vec<PathBuf>,
    /// Whether it is this program, or something that was started in it, such as a shell in a terminal.
    pub whose: Whose,
}

/// See [`Holder::whose`].
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u8)]
pub enum Whose {
    /// Another program.
    Other = 0,
    /// This one itself.
    Ours = 1,
    /// Something that was started from this one, for example in a terminal.
    Started = 2,
}

/// Files that are kept of one program.
const MOST_FILES: usize = 5;

/// Which programs have something open on the disk that is mounted at this folder. Programs of other
/// people and of the system cannot be seen, so nobody may be found although the disk is in use.
///
/// It asks every program, which can take a tenth of a second.
pub fn who_holds(mounted: &Path) -> Vec<Holder> {
    let us = std::process::id();
    let mut holders: Vec<Holder> = Vec::new();
    for (process, files) in system::processes_on(mounted) {
        let whose = if process == us {
            Whose::Ours
        } else if was_started_by(process, us) {
            Whose::Started
        } else {
            Whose::Other
        };
        let name = i32::try_from(process).map_or_else(|_| String::new(), process::name);
        let known = holders
            .iter_mut()
            .find(|holder| holder.name == name && holder.whose == whose);
        if let Some(known) = known {
            known.processes.push(process);
            for file in files {
                keep(&mut known.files, file);
            }
        } else {
            holders.push(Holder {
                name,
                processes: vec![process],
                files,
                whose,
            });
        }
    }
    holders
}

fn keep(files: &mut Vec<PathBuf>, file: PathBuf) {
    if files.len() < MOST_FILES && !files.contains(&file) {
        files.push(file);
    }
}

fn was_started_by(process: u32, first: u32) -> bool {
    let (Ok(mut process), Ok(first)) = (i32::try_from(process), i32::try_from(first)) else {
        return false;
    };
    // The numbers may change hands meanwhile, so this must not run in a circle.
    for _ in 0..64 {
        match process::parent(process) {
            Some(parent) if parent == first => return true,
            Some(parent) if parent > 1 => process = parent,
            _ => return false,
        }
    }
    false
}

#[cfg(not(target_os = "macos"))]
mod system {
    use std::ffi::OsStr;
    use std::fs;
    use std::os::unix::ffi::OsStrExt;
    use std::path::{Path, PathBuf};

    use super::keep;

    pub fn processes_on(mounted: &Path) -> Vec<(u32, Vec<PathBuf>)> {
        let Ok(all) = fs::read_dir("/proc") else {
            return Vec::new();
        };
        let numbers = all.filter_map(|entry| entry.ok()?.file_name().to_str()?.parse().ok());
        let mut found: Vec<(u32, Vec<PathBuf>)> = numbers
            .filter_map(|process| {
                let files = files_of(process, mounted);
                (!files.is_empty()).then_some((process, files))
            })
            .collect();
        found.sort_unstable();
        found
    }

    fn files_of(process: u32, mounted: &Path) -> Vec<PathBuf> {
        let about = PathBuf::from(format!("/proc/{process}"));
        let mut files = Vec::new();
        // Reading a link asks only the kernel, so a disk that does not answer stops nothing here.
        let mut look = |link: &Path| {
            if let Ok(path) = fs::read_link(link) {
                if let Some(path) = on_disk(path.as_os_str(), mounted) {
                    keep(&mut files, path);
                }
            }
        };
        for link in ["cwd", "root", "exe"] {
            look(&about.join(link));
        }
        for open in fs::read_dir(about.join("fd"))
            .into_iter()
            .flatten()
            .flatten()
        {
            look(&open.path());
        }
        if files.is_empty() {
            // Libraries, and files that are read as if they were memory.
            for line in fs::read(about.join("maps"))
                .unwrap_or_default()
                .split(|&byte| byte == b'\n')
            {
                // Numbers stand before the path, and none of them has a slash.
                if let Some(start) = line.iter().position(|&byte| byte == b'/') {
                    if let Some(path) = on_disk(OsStr::from_bytes(&line[start..]), mounted) {
                        keep(&mut files, path);
                    }
                }
            }
        }
        files
    }

    fn on_disk(path: &OsStr, mounted: &Path) -> Option<PathBuf> {
        let path = path.as_bytes();
        let path = path.strip_suffix(b" (deleted)").unwrap_or(path);
        let path = Path::new(OsStr::from_bytes(path));
        path.starts_with(mounted).then(|| path.to_owned())
    }
}

#[cfg(target_os = "macos")]
mod system {
    use std::ffi::{CString, c_char, c_int, c_void};
    use std::os::unix::ffi::OsStrExt;
    use std::path::{Path, PathBuf};

    /// From `libproc.h`.
    const ALL_PROCESSES: u32 = 1;
    const PATH_IS_VOLUME: u32 = 1;

    unsafe extern "C" {
        fn proc_listpidspath(
            kind: u32,
            info: u32,
            path: *const c_char,
            flags: u32,
            buffer: *mut c_void,
            size: c_int,
        ) -> c_int;
    }

    pub fn processes_on(mounted: &Path) -> Vec<(u32, Vec<PathBuf>)> {
        let Ok(path) = CString::new(mounted.as_os_str().as_bytes()) else {
            return Vec::new();
        };
        let mut processes = vec![0_i32; 4_096];
        let size = c_int::try_from(size_of_val(processes.as_slice())).unwrap_or(0);
        // SAFETY: the path ends with a zero, and the system writes at most `size` bytes.
        let written = unsafe {
            proc_listpidspath(
                ALL_PROCESSES,
                0,
                path.as_ptr(),
                PATH_IS_VOLUME,
                processes.as_mut_ptr().cast(),
                size,
            )
        };
        let count = usize::try_from(written).unwrap_or(0) / size_of::<i32>();
        processes.truncate(count);
        processes.sort_unstable();
        processes.dedup();
        let numbers = processes.into_iter().filter(|&process| process > 0);
        numbers
            .filter_map(|process| Some((u32::try_from(process).ok()?, Vec::new())))
            .collect()
    }
}
