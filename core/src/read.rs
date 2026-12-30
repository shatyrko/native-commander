//! Reading a folder from the disk.

use std::ffi::OsString;
use std::fs::{self, DirEntry, FileType, Metadata};
use std::io;
use std::os::unix::fs::MetadataExt;
use std::path::Path;
use std::thread;

use crate::disguised::Truth;
use crate::entry::{Entry, Kind, Target, Timestamp};

/// Below this many entries per thread, starting a thread costs more than it saves.
const ENTRIES_PER_THREAD: usize = 2_000;

/// How to read a folder.
#[derive(Clone, Copy, Debug, Default)]
pub struct ReadOptions {
    /// Threads that ask the system for the size and date of each file. 0 chooses the fastest way:
    /// [`default_threads`], and on macOS one question for many files.
    pub threads: usize,
}

/// The number of threads that `ReadOptions { threads: 0 }` stands for, for a large folder.
pub fn default_threads() -> usize {
    let cores = thread::available_parallelism().map_or(1, usize::from);
    cores.min(MOST_USEFUL_THREADS)
}

const MOST_USEFUL_THREADS: usize = 4;

pub struct Folder {
    pub entries: Vec<Entry>,
    /// `false` if the system stopped with an error before the end of the folder.
    pub complete: bool,
}

pub fn read_folder(path: &Path, options: ReadOptions) -> io::Result<Folder> {
    #[cfg(target_os = "macos")]
    if options.threads == 0 {
        if let Ok(folder) = crate::read_bulk::read_folder(path) {
            return Ok(folder);
        }
    }
    let mut found = Vec::new();
    let mut complete = true;
    let truth = Truth::of_path(path);
    let items = match fs::read_dir(path) {
        // A file is on the way: this may be a folder in an archive.
        Err(error) if error.raw_os_error() == Some(libc::ENOTDIR) => {
            let entries = crate::archive::list(path).unwrap_or(Err(error))?;
            return Ok(Folder { entries, complete });
        }
        items => items?,
    };
    for item in items {
        match item {
            Ok(item) => found.push(item),
            Err(_) => {
                complete = false;
                break;
            }
        }
    }

    let wanted = match options.threads {
        0 => default_threads(),
        threads => threads,
    };
    let threads = wanted.min(found.len() / ENTRIES_PER_THREAD).max(1);
    let mut entries = if threads == 1 {
        describe_all(path, &found)
    } else {
        let part = found.len().div_ceil(threads);
        thread::scope(|scope| {
            let workers: Vec<_> = found
                .chunks(part)
                .map(|items| scope.spawn(move || describe_all(path, items)))
                .collect();
            let mut entries = Vec::with_capacity(found.len());
            for worker in workers {
                match worker.join() {
                    Ok(part) => entries.extend(part),
                    Err(panic) => std::panic::resume_unwind(panic),
                }
            }
            entries
        })
    };
    if let Truth::Links(_) = truth {
        for entry in &mut entries {
            if truth.link(entry.name()).is_some() {
                reveal(entry);
            }
        }
    }
    Ok(Folder { entries, complete })
}

/// Its file system shows this link as the thing it leads to.
fn reveal(entry: &mut Entry) {
    entry.target = match entry.kind {
        Kind::Folder => Target::Folder,
        Kind::Symlink => entry.target,
        Kind::File | Kind::Other => Target::File,
    };
    entry.kind = Kind::Symlink;
    entry.size = None;
}

fn describe_all(folder: &Path, items: &[DirEntry]) -> Vec<Entry> {
    let mut entries = Vec::with_capacity(items.len());
    entries.extend(items.iter().filter_map(|item| {
        let kind = || item.file_type().map_or(Kind::Other, kind_of);
        describe_with(folder, item.file_name(), item.metadata(), kind)
    }));
    entries
}

/// Asks the system about one file. `kind` is what is known already, for a file that may not be looked at.
pub fn describe(folder: &Path, name: OsString, kind: impl FnOnce() -> Kind) -> Option<Entry> {
    let metadata = fs::symlink_metadata(folder.join(&name));
    describe_with(folder, name, metadata, kind)
}

/// `None` if the file was deleted after the folder had been read.
fn describe_with(
    folder: &Path,
    name: OsString,
    metadata: io::Result<Metadata>,
    kind: impl FnOnce() -> Kind,
) -> Option<Entry> {
    let metadata = match metadata {
        Ok(metadata) => Some(metadata),
        Err(error) if error.kind() == io::ErrorKind::NotFound => return None,
        // The folder may be read but not entered: the names are known and the details are not.
        Err(_) => None,
    };
    let kind = match &metadata {
        Some(metadata) => kind_of(metadata.file_type()),
        None => kind(),
    };

    let mut entry = Entry::new(name, kind);
    if kind == Kind::Symlink {
        entry.target = target_of(&folder.join(entry.name()));
    }
    if let Some(metadata) = metadata {
        entry.size = (kind == Kind::File).then_some(metadata.len());
        entry.modified = Some(modified(&metadata));
    }
    Some(entry)
}

/// Where a link leads.
pub fn target_of(link: &Path) -> Target {
    match fs::metadata(link) {
        Ok(target) if target.is_dir() => Target::Folder,
        Ok(_) => Target::File,
        Err(_) => Target::Broken,
    }
}

pub fn kind_of(file_type: FileType) -> Kind {
    if file_type.is_dir() {
        Kind::Folder
    } else if file_type.is_file() {
        Kind::File
    } else if file_type.is_symlink() {
        Kind::Symlink
    } else {
        Kind::Other
    }
}

pub fn modified(metadata: &Metadata) -> Timestamp {
    Timestamp {
        seconds: metadata.mtime(),
        nanos: u32::try_from(metadata.mtime_nsec()).unwrap_or(0),
    }
}
