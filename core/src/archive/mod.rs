//! Archives, seen as folders.
//!
//! The path `/home/me/photos.zip/2026/beach.jpg` means a file in an archive. [`split`] takes such a path apart.
//! What is in an archive is read once and kept as long as the archive does not change.
//!
//! What comes out of an archive is somebody else's work. `docs/archives.md` has the rules for that.

mod about;
mod formats;
mod index;
mod letters;
mod library;
mod outside;
#[cfg(any(target_os = "macos", test))]
mod squeezed;

use std::collections::BTreeSet;
use std::collections::hash_map::DefaultHasher;
use std::ffi::OsStr;
use std::fs::{self, OpenOptions, Permissions};
use std::hash::{Hash, Hasher};
use std::io;
use std::os::unix::fs::{DirBuilderExt, FileExt, MetadataExt, OpenOptionsExt, PermissionsExt};
use std::path::{Path, PathBuf};
use std::sync::atomic::Ordering::Relaxed;
use std::sync::atomic::{AtomicBool, AtomicU64};
use std::sync::{Arc, Mutex, MutexGuard, PoisonError, TryLockError};
use std::time::Duration;
use std::{fmt, thread};

use rustix::io::Errno;

pub use about::{About, Sort, Top, about, is_told_name};
pub(crate) use formats::{is_later_part, stem};
pub(crate) use index::{Index, ROOT, stays_inside};
pub(crate) use library::{GoOn, Reader, Writer, Written};
pub use outside::{give_out, places_outside};

use crate::entry::{Entry, Kind, Timestamp};
use formats::{Named, named, parts};

/// Why something with an archive did not work.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Trouble {
    /// The file is something else.
    NotAnArchive,
    /// The library says this about it.
    Damaged(String),
    /// Something about it cannot be read by this program.
    NotSupported(String),
    /// It needs a password.
    Locked,
    /// This is not the password.
    WrongPassword,
    /// The archive was changed since it was read.
    Changed,
    /// There is no such file in the archive.
    Missing,
    /// It is larger than what was asked for.
    TooLarge,
    /// Nobody wanted to wait for the end.
    Stopped,
    /// An error of the system.
    System(io::ErrorKind, String),
}

impl From<io::Error> for Trouble {
    fn from(error: io::Error) -> Self {
        let text = match error.raw_os_error() {
            // Without the number, which means nothing to a person.
            Some(number) => {
                let text = error.to_string();
                let end = format!(" (os error {number})");
                text.strip_suffix(&end).unwrap_or(&text).to_lowercase()
            }
            None => error.to_string(),
        };
        Self::System(error.kind(), text)
    }
}

impl From<Errno> for Trouble {
    fn from(error: Errno) -> Self {
        io::Error::from(error).into()
    }
}

impl fmt::Display for Trouble {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::NotAnArchive => f.write_str("this is not an archive, or it is damaged"),
            Self::Damaged(why) | Self::System(_, why) => f.write_str(why),
            Self::NotSupported(what) => f.write_str(what),
            Self::Locked => f.write_str("it needs a password"),
            Self::WrongPassword => f.write_str("the password is wrong"),
            Self::Changed => f.write_str("the archive was changed in the meantime"),
            Self::Missing => f.write_str("it is not in the archive"),
            Self::TooLarge => f.write_str("it is too large"),
            Self::Stopped => f.write_str("it was stopped"),
        }
    }
}

impl std::error::Error for Trouble {}

impl From<Trouble> for io::Error {
    fn from(trouble: Trouble) -> Self {
        let kind = match &trouble {
            Trouble::System(kind, _) => *kind,
            Trouble::NotAnArchive | Trouble::Damaged(_) | Trouble::Changed => {
                io::ErrorKind::InvalidData
            }
            Trouble::NotSupported(_) => io::ErrorKind::Unsupported,
            Trouble::Locked | Trouble::WrongPassword => io::ErrorKind::PermissionDenied,
            Trouble::Missing => io::ErrorKind::NotFound,
            Trouble::TooLarge => io::ErrorKind::FileTooLarge,
            Trouble::Stopped => io::ErrorKind::Interrupted,
        };
        Self::new(kind, trouble)
    }
}

// ---- Paths -------------------------------------------------------------------------------------

/// Whether the name is one of an archive that a person expects to look into, like into a folder. A program
/// file or a document can be an archive too, but opening it means something else.
pub fn is_archive_name(name: &OsStr) -> bool {
    named(name) != Named::Other
}

/// Takes the path of something in an archive apart: the archive, and the path in it, which is empty for the
/// archive itself. `None` if no file is on the way, so that this is an ordinary path.
pub fn split(path: &Path) -> Option<(PathBuf, PathBuf)> {
    let mut inside = Vec::new();
    let mut at = path;
    loop {
        match fs::metadata(at) {
            Ok(found) if found.is_file() => {
                return Some((at.to_owned(), inside.iter().rev().collect()));
            }
            // A file is on the way, but this is not yet it.
            Err(error) if error.raw_os_error() == Some(libc::ENOTDIR) => {
                inside.push(at.file_name()?);
                at = at.parent()?;
            }
            _ => return None,
        }
    }
}

/// Whether the path leads into an archive. The archive itself is a file, and not in an archive.
pub fn is_inside(path: &Path) -> bool {
    split(path).is_some_and(|(_, inside)| !inside.as_os_str().is_empty())
}

// ---- What is known -----------------------------------------------------------------------------

/// How many archives stay in memory.
const MOST_KNOWN: usize = 8;

/// What tells one state of a file from another.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
struct Stamp {
    device: u64,
    inode: u64,
    size: u64,
    modified: (i64, i64),
}

impl Stamp {
    fn of(path: &Path) -> io::Result<Self> {
        let found = fs::metadata(path)?;
        Ok(Self {
            device: found.dev(),
            inode: found.ino(),
            size: found.size(),
            modified: (found.mtime(), found.mtime_nsec()),
        })
    }
}

/// All files of an archive, and the state of each.
fn stamps(path: &Path) -> io::Result<(Vec<PathBuf>, Vec<Stamp>)> {
    let parts = parts(path);
    let stamps = parts
        .iter()
        .map(|part| Stamp::of(part))
        .collect::<Result<_, _>>()?;
    Ok((parts, stamps))
}

/// The state of an archive at some moment, to see later whether it is still the same.
#[derive(Clone, Debug, PartialEq, Eq)]
pub(crate) struct State(Vec<Stamp>);

/// `None` if the archive is not there.
pub(crate) fn state(path: &Path) -> Option<State> {
    stamps(path).ok().map(|(_, stamps)| State(stamps))
}

/// One archive in one state.
struct Known {
    path: PathBuf,
    stamps: Vec<Stamp>,
    index: Mutex<Option<Result<Arc<Index>, Trouble>>>,
    /// While it is being read: how many bytes are done. A folder on the screen that nobody wants any more can
    /// stop it.
    done: AtomicU64,
    is_unwanted: AtomicBool,
}

impl Known {
    fn is_being_read(&self) -> bool {
        matches!(self.index.try_lock(), Err(TryLockError::WouldBlock))
    }
}

/// The most recently used one is last.
static KNOWN: Mutex<Vec<Arc<Known>>> = Mutex::new(Vec::new());

/// A password is for one state of an archive too: another file under the same name is another archive.
struct Password {
    archive: PathBuf,
    stamps: Vec<Stamp>,
    password: String,
}

/// Only in memory, and only until the program ends.
static PASSWORDS: Mutex<Vec<Password>> = Mutex::new(Vec::new());

fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    // Nothing under these locks is ever half changed.
    mutex.lock().unwrap_or_else(PoisonError::into_inner)
}

fn known(path: &Path) -> io::Result<Arc<Known>> {
    let (_, stamps) = stamps(path)?;
    let mut all = lock(&KNOWN);
    let place = all
        .iter()
        .position(|known| known.path == path && known.stamps == stamps);
    let found = match place {
        Some(place) => all.remove(place),
        None => {
            all.retain(|known| known.path != path);
            // One that is being read stays, or nobody could watch or stop that any more.
            let mut oldest = all.iter().take(all.len().saturating_sub(MOST_KNOWN - 1));
            if let Some(place) = oldest.position(|known| !known.is_being_read()) {
                all.remove(place);
            }
            Arc::new(Known {
                path: path.to_owned(),
                stamps,
                index: Mutex::new(None),
                done: AtomicU64::new(0),
                is_unwanted: AtomicBool::new(false),
            })
        }
    };
    all.push(found.clone());
    Ok(found)
}

/// What is in an archive. Reading it for the first time can take long, for example for a large `.tar.xz`,
/// which has to be read to its end.
pub(crate) fn index(path: &Path, go_on: &mut GoOn<'_>) -> Result<Arc<Index>, Trouble> {
    let known = known(path)?;
    let mut index = loop {
        match known.index.try_lock() {
            Ok(index) => break index,
            Err(TryLockError::Poisoned(index)) => break index.into_inner(),
            // Somebody else is reading it already.
            Err(TryLockError::WouldBlock) => {
                if !go_on(0) {
                    return Err(Trouble::Stopped);
                }
                thread::sleep(Duration::from_millis(5));
            }
        }
    };
    if let Some(index) = &*index {
        return index.clone();
    }
    let count = &mut |bytes| {
        known.done.store(bytes, Relaxed);
        go_on(bytes)
    };
    let read = Index::read(path, count).map(Arc::new);
    if !matches!(read, Err(Trouble::Stopped)) {
        *index = Some(read.clone());
    }
    read
}

/// The same for somebody who goes through many archives: it is not remembered, so that what the panes show
/// stays in memory.
pub(crate) fn index_once(path: &Path, go_on: &mut GoOn<'_>) -> Result<Arc<Index>, Trouble> {
    let (_, stamps) = stamps(path)?;
    let is_known = |known: &Arc<Known>| known.path == path && known.stamps == stamps;
    if lock(&KNOWN).iter().any(is_known) {
        return index(path, go_on);
    }
    Index::read(path, go_on).map(Arc::new)
}

/// The entries of a folder in an archive, or of the archive itself. `None` if the path has nothing to do with
/// an archive.
pub(crate) fn list(path: &Path) -> Option<io::Result<Vec<Entry>>> {
    let (archive, inside) = split(path)?;
    let listed = known(&archive).map_err(Trouble::from).and_then(|known| {
        known.is_unwanted.store(false, Relaxed);
        let index = index(&archive, &mut |_| !known.is_unwanted.load(Relaxed))?;
        let folder = index.folder(&inside).ok_or(Trouble::Missing)?;
        Ok(index.list(folder))
    });
    let is_none = matches!(listed, Err(Trouble::NotAnArchive));
    if is_none && !archive.file_name().is_some_and(is_archive_name) {
        // An ordinary file. Nobody has said that it is anything else.
        return None;
    }
    Some(listed.map_err(io::Error::from))
}

/// How far the reading of an archive for a listing has come, in bytes: done, and all. `None` if nobody reads it
/// just now.
pub fn progress(path: &Path) -> Option<(u64, u64)> {
    let known = being_read(path)?;
    let all = known.stamps.iter().map(|stamp| stamp.size).sum();
    Some((known.done.load(Relaxed).min(all), all))
}

/// Nobody wants to see this archive any more: a listing that waits for it ends with an error. What else reads
/// it, for example a copy, goes on.
pub fn stop_listing(path: &Path) {
    if let Some(known) = being_read(path) {
        known.is_unwanted.store(true, Relaxed);
    }
}

fn being_read(path: &Path) -> Option<Arc<Known>> {
    let all = lock(&KNOWN);
    let known = all.iter().find(|known| path.starts_with(&known.path))?;
    known.is_being_read().then(|| known.clone())
}

// ---- Passwords ---------------------------------------------------------------------------------

/// The password that a person has given for this archive.
pub(crate) fn password(archive: &Path) -> Option<String> {
    let (_, stamps) = stamps(archive).ok()?;
    let all = lock(&PASSWORDS);
    let known = all
        .iter()
        .find(|known| known.archive == archive && known.stamps == stamps);
    known.map(|known| known.password.clone())
}

fn remember_password(archive: &Path, password: &str) -> io::Result<()> {
    let (_, stamps) = stamps(archive)?;
    let mut all = lock(&PASSWORDS);
    all.retain(|known| known.archive != archive);
    all.push(Password {
        archive: archive.to_owned(),
        stamps,
        password: password.to_owned(),
    });
    Ok(())
}

/// Whether something in the archive needs a password that nobody has given yet.
pub fn needs_password(path: &Path) -> Result<bool, Trouble> {
    let Some((archive, inside)) = split(path) else {
        return Ok(false);
    };
    let index = index(&archive, &mut |_| true)?;
    let is_locked = if inside.as_os_str().is_empty() {
        index.smallest_locked().is_some()
    } else {
        let mut open = vec![index.find(&inside).ok_or(Trouble::Missing)?];
        let mut is_locked = false;
        while let (Some(id), false) = (open.pop(), is_locked) {
            is_locked = index.node(id).is_locked;
            open.extend(index.children(id));
        }
        is_locked
    };
    Ok(is_locked && password(&archive).is_none())
}

/// Tries a password. If it is right, it is remembered for this archive until the program ends or the archive
/// changes. It is never written to the disk.
pub fn unlock(path: &Path, password: &str) -> Result<(), Trouble> {
    let (archive, _) = split(path).ok_or(Trouble::NotAnArchive)?;
    let index = index(&archive, &mut |_| true)?;
    let Some(wanted) = index.smallest_locked().and_then(|node| node.entry) else {
        return Ok(());
    };
    let go_on: &mut GoOn<'_> = &mut |_| true;
    let mut reader = Reader::open(&index.parts, index.is_one_file, Some(password), go_on)?;
    let mut number = 0;
    while reader.next()?.is_some() {
        if number == wanted {
            // The old kind of encryption lets one wrong password of 256 pass at first. Only the sum at the end
            // of the file tells the truth.
            loop {
                match reader.block() {
                    Ok(Some(_)) => {}
                    Ok(None) => {
                        remember_password(&archive, password)?;
                        return Ok(());
                    }
                    Err(Trouble::Damaged(_)) => return Err(Trouble::WrongPassword),
                    Err(trouble) => return Err(trouble),
                }
            }
        }
        number += 1;
    }
    Err(Trouble::Changed)
}

// ---- One file, for a look ----------------------------------------------------------------------

/// Goes to one entry of an archive.
fn reader_at<'a>(
    index: &Index,
    wanted: u32,
    go_on: &'a mut GoOn<'a>,
) -> Result<Reader<'a>, Trouble> {
    let password = password(&index.path);
    let mut reader = Reader::open(&index.parts, index.is_one_file, password.as_deref(), go_on)?;
    for _ in 0..=wanted {
        if reader.next()?.is_none() {
            return Err(Trouble::Changed);
        }
    }
    Ok(reader)
}

/// The contents of the entry at which a reader stands.
struct Contents<'r, 'a> {
    reader: &'r mut Reader<'a>,
    /// What was read and not yet given away.
    piece: Vec<u8>,
    used: usize,
    /// How many zero bytes come before it.
    zeros: u64,
    /// The end of the piece in the file.
    end: u64,
}

impl io::Read for Contents<'_, '_> {
    fn read(&mut self, to: &mut [u8]) -> io::Result<usize> {
        loop {
            if self.zeros > 0 {
                let count =
                    usize::try_from(self.zeros).map_or(to.len(), |zeros| zeros.min(to.len()));
                to[..count].fill(0);
                self.zeros -= count as u64;
                return Ok(count);
            }
            let left = &self.piece[self.used..];
            if !left.is_empty() || to.is_empty() {
                let count = left.len().min(to.len());
                to[..count].copy_from_slice(&left[..count]);
                self.used += count;
                return Ok(count);
            }
            // Not "interrupted": whoever reads would only try again.
            let Some((offset, bytes)) = self.reader.block().map_err(io::Error::other)? else {
                return Ok(0);
            };
            self.zeros = offset.saturating_sub(self.end);
            self.end = offset + bytes.len() as u64;
            self.piece.clear();
            self.piece.extend_from_slice(bytes);
            self.used = 0;
        }
    }
}

/// Reads several files of an archive on one way from its start to its end. `each` gets the number of the entry
/// and what is in it. Files that cannot be read are left out, and the result says how many.
pub(crate) fn read_files(
    index: &Index,
    wanted: &BTreeSet<u32>,
    go_on: &mut GoOn<'_>,
    each: &mut dyn FnMut(u32, &mut dyn io::Read) -> io::Result<()>,
) -> Result<u64, Trouble> {
    let password = password(&index.path);
    let mut reader = Reader::open(&index.parts, index.is_one_file, password.as_deref(), go_on)?;
    let mut failed = 0;
    let mut number = 0;
    let Some(&last) = wanted.last() else {
        return Ok(0);
    };
    while number <= last {
        if reader.next()?.is_none() {
            return Err(Trouble::Changed);
        }
        if wanted.contains(&number) {
            let mut contents = Contents {
                reader: &mut reader,
                piece: Vec::new(),
                used: 0,
                zeros: 0,
                end: 0,
            };
            failed += u64::from(each(number, &mut contents).is_err());
        }
        number += 1;
    }
    Ok(failed)
}

/// Whether a file on the disk has the same bytes as one in an archive.
pub(crate) fn has_contents(
    path: &Path,
    file: &Path,
    go_on: &mut dyn FnMut() -> bool,
) -> Result<bool, Trouble> {
    let (archive, inside) = split(path).ok_or(Trouble::NotAnArchive)?;
    let go_on: &mut GoOn<'_> = &mut |_| go_on();
    let index = index(&archive, go_on)?;
    let node = index.node(index.find(&inside).ok_or(Trouble::Missing)?);
    let file = fs::File::open(file)?;
    let size = file.metadata()?.len();
    let mut reader = reader_at(&index, node.entry.ok_or(Trouble::Missing)?, go_on)?;
    let mut there = Vec::new();
    let mut at = 0;
    // What lies between two pieces is zero.
    let is_zero = |mut from: u64, to: u64| -> io::Result<bool> {
        let mut piece = [0; 4096];
        while from < to {
            let length = usize::try_from(to - from).unwrap_or(usize::MAX).min(4096);
            file.read_exact_at(&mut piece[..length], from)?;
            if piece[..length].iter().any(|&byte| byte != 0) {
                return Ok(false);
            }
            from += length as u64;
        }
        Ok(true)
    };
    while let Some((offset, bytes)) = reader.block()? {
        let end = offset + bytes.len() as u64;
        if end > size || !is_zero(at, offset)? {
            return Ok(false);
        }
        there.resize(bytes.len(), 0);
        file.read_exact_at(&mut there, offset)?;
        if there != bytes {
            return Ok(false);
        }
        at = end;
    }
    Ok(node.size.unwrap_or(at) == size && is_zero(at, size)?)
}

/// Puts one file of an archive into a folder for temporary files, to look at it or to open it with a
/// program. Asking again for the same file gives the same copy.
///
/// The copy cannot be written to, because no change would come back into the archive.
pub fn take_out(
    path: &Path,
    to: &Path,
    largest: u64,
    go_on: &mut dyn FnMut() -> bool,
) -> Result<PathBuf, Trouble> {
    let (archive, inside) = split(path).ok_or(Trouble::NotAnArchive)?;
    let go_on: &mut GoOn<'_> = &mut |_| go_on();
    let stamp = Stamp::of(&archive)?;
    let index = index(&archive, go_on)?;
    let id = index.find(&inside).ok_or(Trouble::Missing)?;
    let node = index.node(id);
    let (Kind::File, Some(wanted)) = (node.kind, node.entry) else {
        return Err(Trouble::Missing);
    };
    if node.size.is_some_and(|size| size > largest) {
        return Err(Trouble::TooLarge);
    }
    let mut state = DefaultHasher::new();
    (&archive, stamp).hash(&mut state);
    let folder = to
        .join(format!("{:016x}", state.finish()))
        .join(id.to_string());
    let target = folder.join(&node.name);
    if target.is_file() {
        return Ok(target);
    }
    // Nobody else may look into it.
    fs::DirBuilder::new()
        .recursive(true)
        .mode(0o700)
        .create(&folder)?;
    let mut reader = reader_at(&index, wanted, go_on)?;
    // Complete or not there at all: another thread may ask for the same file.
    let unfinished = folder.join(format!(".{:?}.unfinished", thread::current().id()));
    let _ = fs::remove_file(&unfinished);
    let written = (|| {
        let file = OpenOptions::new()
            .write(true)
            .create_new(true)
            .mode(0o600)
            .open(&unfinished)?;
        while let Some((offset, bytes)) = reader.block()? {
            if offset + bytes.len() as u64 > largest {
                return Err(Trouble::TooLarge);
            }
            file.write_all_at(bytes, offset)?;
        }
        if let Some(size) = node.size {
            file.set_len(size)?;
        }
        set_time(&file, node.modified);
        file.set_permissions(Permissions::from_mode(0o400 | (node.mode & 0o100)))?;
        came_from(&archive, &file);
        Ok(fs::rename(&unfinished, &target)?)
    })();
    if written.is_err() {
        let _ = fs::remove_file(&unfinished);
    }
    written.map(|()| target)
}

fn set_time(file: &fs::File, modified: Option<Timestamp>) {
    let Some(modified) = modified else {
        return;
    };
    let modified = rustix::fs::Timespec {
        tv_sec: modified.seconds,
        tv_nsec: modified.nanos.into(),
    };
    let times = rustix::fs::Timestamps {
        last_access: modified,
        last_modification: modified,
    };
    let _ = rustix::fs::futimens(file, &times);
}

/// macOS marks what was loaded from the network, and asks before it starts such a program. The contents of a
/// marked archive have to get the same mark.
#[cfg(target_vendor = "apple")]
pub(crate) fn came_from(archive: &Path, file: impl std::os::fd::AsFd) {
    use rustix::fs::{XattrFlags, fsetxattr, getxattr};
    const MARK: &str = "com.apple.quarantine";
    let mut mark = vec![0; 1024];
    if let Ok(length) = getxattr(archive, MARK, &mut mark[..]) {
        let _ = fsetxattr(file, MARK, &mark[..length], XattrFlags::empty());
    }
}

/// Linux has no such mark.
#[cfg(not(target_vendor = "apple"))]
pub(crate) fn came_from(_: &Path, _: impl std::os::fd::AsFd) {}
