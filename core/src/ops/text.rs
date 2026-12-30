//! Texts that a person changes in the window: opening a file and saving it again.
//!
//! What the person has not changed stays as it is in the file: the ends of the lines, the mark at the
//! beginning, permissions, the owner, attributes, and whether it is a link or has a second name.

use std::ffi::{OsStr, OsString};
use std::fmt;
use std::io;
use std::os::fd::OwnedFd;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

use rustix::fs::{Timespec, Timestamps, UTIME_NOW, ftruncate, futimens};
use rustix::io::{Errno, pread, pwrite};

use super::copy::copy_details;
use super::names;
use super::sys::{self, Info};

/// Bytes that some programs put before a text to say that it is UTF-8.
const MARK: &[u8] = b"\xEF\xBB\xBF";

/// A text file that somebody changes. It knows what was in the file when it was read or saved last.
#[derive(Debug)]
pub struct TextFile {
    /// As the person knows it; may be a link.
    path: PathBuf,
    /// Where it led.
    real: PathBuf,
    bytes: Vec<u8>,
    info: Info,
}

/// Why a file cannot be changed as a text.
#[derive(Debug)]
pub enum Unfit {
    /// It is larger than the caller wants.
    TooLarge,
    /// It is not UTF-8, or has bytes that no text has.
    NotText,
    /// A folder, a pipe or something else that is not a file.
    NotAFile,
    /// The system says no.
    System(io::Error),
}

/// Why a text was not saved. The file is then as it was.
#[derive(Debug)]
pub enum NotSaved {
    /// Somebody else has written something into the file.
    Changed,
    /// The file is not there any more.
    Gone,
    /// The system says no.
    System(io::Error),
}

impl fmt::Display for Unfit {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::TooLarge => f.write_str("the file is too large to be changed here"),
            Self::NotText => f.write_str("this is not a text in UTF-8"),
            Self::NotAFile => f.write_str("this is not a file"),
            Self::System(error) => error.fmt(f),
        }
    }
}

impl fmt::Display for NotSaved {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::Changed => f.write_str("somebody else has changed the file"),
            Self::Gone => f.write_str("the file is not there any more"),
            Self::System(error) => error.fmt(f),
        }
    }
}

impl std::error::Error for Unfit {}
impl std::error::Error for NotSaved {}

impl From<Errno> for Unfit {
    fn from(error: Errno) -> Self {
        match error {
            Errno::ISDIR | Errno::OPNOTSUPP => Self::NotAFile,
            other => Self::System(other.into()),
        }
    }
}

impl From<Errno> for NotSaved {
    fn from(error: Errno) -> Self {
        match error {
            Errno::NOENT => Self::Gone,
            other => Self::System(other.into()),
        }
    }
}

/// How a line ends.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum End {
    Unix,
    Windows,
    OldMac,
    /// The last line has none.
    None,
}

impl End {
    fn bytes(self) -> &'static [u8] {
        match self {
            Self::Unix => b"\n",
            Self::Windows => b"\r\n",
            Self::OldMac => b"\r",
            Self::None => b"",
        }
    }
}

impl TextFile {
    /// Reads a file of at most `largest` bytes. The text has only `\n` between its lines, whatever the
    /// file has.
    pub fn open(path: &Path, largest: u64) -> Result<(Self, String), Unfit> {
        let real = path.canonicalize().map_err(Unfit::System)?;
        let (folder, name) = place_of(&real)?;
        let file = sys::open_to_read(&folder, &name)?;
        let mut info = sys::info_of(&file)?;
        let bytes = loop {
            if info.item.size > largest {
                return Err(Unfit::TooLarge);
            }
            let bytes = read(&file, largest)?;
            let now = sys::info_of(&file)?;
            // Somebody is writing. What was read may be half of the old and half of the new text.
            if now.item == info.item && bytes.len() as u64 == info.item.size {
                break bytes;
            }
            if bytes.len() as u64 > largest {
                return Err(Unfit::TooLarge);
            }
            // Files of the system, such as those in /proc, say that they are empty.
            if now.item == info.item {
                break bytes;
            }
            info = now;
        };
        let text = std::str::from_utf8(without_mark(&bytes)).map_err(|_| Unfit::NotText)?;
        if text.contains('\0') {
            return Err(Unfit::NotText);
        }
        let text = text.replace("\r\n", "\n").replace('\r', "\n");
        let opened = Self {
            path: path.to_owned(),
            real,
            bytes,
            info,
        };
        Ok((opened, text))
    }

    /// The path with which it was opened.
    pub fn path(&self) -> &Path {
        &self.path
    }

    /// Whether the file on the disk may have changed since it was read or saved. Asks the disk, but does
    /// not read the file.
    pub fn is_outdated(&self) -> bool {
        let real = self.path.canonicalize();
        let info = real.as_deref().map_err(|_| Errno::NOENT).and_then(|real| {
            let (folder, name) = place_of(real)?;
            sys::info_at(&folder, &name)
        });
        !info.is_ok_and(|info| info.item == self.info.item)
    }

    /// Writes the text into the file and waits until it is safe on the disk. Only `anyway` replaces what
    /// somebody else has written meanwhile, or makes a file again that is gone.
    ///
    /// The new text is written beside the file and takes its place in one step, so there is never half a
    /// file. That is not possible if the file has a second name, or if something would be lost with it that
    /// only its owner can give; then it is written into the file itself.
    pub fn save(&mut self, text: &str, anyway: bool) -> Result<(), NotSaved> {
        let bytes = self.written(text);
        let real = match self.path.canonicalize() {
            Ok(real) => real,
            Err(_) if anyway => self.real.clone(),
            Err(error) if error.kind() == io::ErrorKind::NotFound => return Err(NotSaved::Gone),
            Err(error) => return Err(NotSaved::System(error)),
        };
        let (folder, name) = place_of(&real)?;
        match sys::open_to_read(&folder, &name) {
            Ok(file) => {
                let info = sys::info_of(&file)?;
                let there = if info.item == self.info.item {
                    None
                } else {
                    // Only its time may be new, or another program has replaced it by the same.
                    let limit = self.bytes.len() as u64;
                    Some(read(&file, limit)?)
                };
                let is_other = there.as_ref().is_some_and(|there| *there != self.bytes);
                if is_other && !anyway {
                    return Err(NotSaved::Changed);
                }
                if is_other || bytes != self.bytes {
                    write(&folder, &name, &file, &info, &bytes)?;
                }
            }
            Err(Errno::NOENT) if anyway => {
                let mut new = beside(&folder, self.info.mode, &bytes)?;
                finish(&folder, &new, &name)?;
                new.is_done = true;
            }
            Err(error) => return Err(error.into()),
        }
        self.info = sys::info_at(&folder, &name)?;
        self.real = real;
        self.bytes = bytes;
        Ok(())
    }

    /// The text as it belongs into the file. Lines at the beginning and at the end that are the same as before
    /// keep their ends, and what is between gets the usual end of this file.
    fn written(&self, text: &str) -> Vec<u8> {
        let has_mark = self.bytes.starts_with(MARK);
        let old = lines_of(without_mark(&self.bytes));
        let count = |end| old.iter().filter(|line| line.1 == end).count();
        let usual = [End::Unix, End::Windows, End::OldMac]
            .into_iter()
            .rev()
            .max_by_key(|&end| count(end))
            .unwrap_or(End::Unix);
        let new: Vec<&[u8]> = text.as_bytes().split(|&byte| byte == b'\n').collect();
        let same = |(old, new): &(&(&[u8], End), &&[u8])| old.0 == **new;
        let first = old.iter().zip(&new).take_while(same).count();
        let room = old.len().min(new.len()) - first;
        let last = old.iter().rev().zip(new.iter().rev());
        let last = last.take(room).take_while(same).count();

        let mut bytes = Vec::with_capacity(text.len() + old.len() + MARK.len());
        if has_mark {
            bytes.extend_from_slice(MARK);
        }
        for (number, line) in new.iter().enumerate() {
            bytes.extend_from_slice(line);
            if number + 1 == new.len() {
                break;
            }
            let from_end = new.len() - number;
            let before = if number < first {
                Some(old[number].1)
            } else if from_end <= last {
                Some(old[old.len() - from_end].1)
            } else {
                None
            };
            let end = before.filter(|&end| end != End::None).unwrap_or(usual);
            bytes.extend_from_slice(end.bytes());
        }
        bytes
    }
}

fn without_mark(bytes: &[u8]) -> &[u8] {
    bytes.strip_prefix(MARK).unwrap_or(bytes)
}

fn lines_of(bytes: &[u8]) -> Vec<(&[u8], End)> {
    let mut lines = Vec::new();
    let mut rest = bytes;
    while let Some(at) = rest.iter().position(|&byte| byte == b'\n' || byte == b'\r') {
        let end = match (rest[at], rest.get(at + 1)) {
            (b'\n', _) => End::Unix,
            (_, Some(b'\n')) => End::Windows,
            _ => End::OldMac,
        };
        lines.push((&rest[..at], end));
        rest = &rest[at + end.bytes().len()..];
    }
    lines.push((rest, End::None));
    lines
}

fn place_of(real: &Path) -> Result<(OwnedFd, OsString), Errno> {
    let (Some(folder), Some(name)) = (real.parent(), real.file_name()) else {
        return Err(Errno::ISDIR);
    };
    Ok((sys::open_folder(folder)?, name.to_owned()))
}

/// Everything in a file, or one byte more than `most` if there is more.
fn read(file: &OwnedFd, most: u64) -> Result<Vec<u8>, Errno> {
    let most = usize::try_from(most).unwrap_or(usize::MAX - 1) + 1;
    let mut bytes = Vec::new();
    let mut buffer = vec![0; 1 << 16];
    while bytes.len() < most {
        let room = buffer.len().min(most - bytes.len());
        match pread(file, &mut buffer[..room], bytes.len() as u64) {
            Ok(0) => break,
            Ok(length) => bytes.extend_from_slice(&buffer[..length]),
            Err(Errno::INTR) => {}
            Err(error) => return Err(error),
        }
    }
    Ok(bytes)
}

fn write_at(file: &OwnedFd, mut bytes: &[u8], mut offset: u64) -> Result<(), Errno> {
    while !bytes.is_empty() {
        match pwrite(file, bytes, offset) {
            Ok(0) => return Err(Errno::IO),
            Ok(length) => {
                bytes = &bytes[length..];
                offset += length as u64;
            }
            Err(Errno::INTR) => {}
            Err(error) => return Err(error),
        }
    }
    Ok(())
}

/// A new file in the folder that removes itself unless it gets the name for which it was made.
struct New<'a> {
    folder: &'a OwnedFd,
    name: OsString,
    file: OwnedFd,
    is_done: bool,
}

impl Drop for New<'_> {
    fn drop(&mut self) {
        if !self.is_done {
            let _ = sys::remove_file(self.folder, &self.name);
        }
    }
}

fn beside<'a>(folder: &'a OwnedFd, mode: u32, bytes: &[u8]) -> Result<New<'a>, Errno> {
    static NUMBER: AtomicU64 = AtomicU64::new(1);
    let token = format!("{:08x}", std::process::id());
    let (name, file) = loop {
        let name = names::unfinished(&token, NUMBER.fetch_add(1, Ordering::Relaxed));
        match sys::create_file(folder, &name, 0o600) {
            Err(Errno::EXIST) => {}
            made => break (name, made?),
        }
    };
    let new = New {
        folder,
        name,
        file,
        is_done: false,
    };
    write_at(&new.file, bytes, 0)?;
    // Not every file system has permissions.
    let _ = rustix::fs::fchmod(&new.file, sys::mode_bits(mode & 0o777));
    Ok(new)
}

fn finish(folder: &OwnedFd, new: &New<'_>, name: &OsStr) -> Result<(), Errno> {
    sys::make_durable(&new.file)?;
    sys::rename_over_file(folder, &new.name, name)
}

fn write(
    folder: &OwnedFd,
    name: &OsStr,
    file: &OwnedFd,
    info: &Info,
    bytes: &[u8],
) -> Result<(), Errno> {
    let has_other_names = sys::count_names(folder, name)? > 1;
    if !has_other_names && replace(folder, name, file, info, bytes)? {
        return Ok(());
    }
    match write_into(folder, name, info, bytes) {
        // Some servers only take whole files. Then a few details are lost, but not the text.
        Err(Errno::OPNOTSUPP | Errno::NOSYS | Errno::INVAL | Errno::SPIPE) if !has_other_names => {
            let mut new = beside(folder, info.mode, bytes)?;
            finish(folder, &new, name)?;
            new.is_done = true;
            Ok(())
        }
        other => other,
    }
}

/// Puts a new file in the place of the old one. `false`, and nothing has happened, if it could not be the
/// same in everything but the text.
fn replace(
    folder: &OwnedFd,
    name: &OsStr,
    file: &OwnedFd,
    info: &Info,
    bytes: &[u8],
) -> Result<bool, Errno> {
    let mut new = match beside(folder, info.mode, bytes) {
        Ok(new) => new,
        // The file may be writable all the same.
        Err(Errno::ACCESS | Errno::PERM | Errno::ROFS) => return Ok(false),
        Err(error) => return Err(error),
    };
    // Renaming needs no right to write into the file, but a person who took that away means it.
    if rustix::fs::accessat(
        folder,
        name,
        rustix::fs::Access::WRITE_OK,
        rustix::fs::AtFlags::EACCESS,
    )
    .is_err()
    {
        return Err(Errno::ACCESS);
    }
    if !copy_details(file, &new.file, info) {
        return Ok(false);
    }
    let now = sys::info_of(&new.file)?;
    if (now.owner, now.group, now.mode) != (info.owner, info.group, info.mode) {
        return Ok(false);
    }
    let moment = Timespec {
        tv_sec: 0,
        tv_nsec: UTIME_NOW,
    };
    let _ = futimens(
        &new.file,
        &Timestamps {
            last_access: moment,
            last_modification: moment,
        },
    );
    match finish(folder, &new, name) {
        Ok(()) => {}
        // Another file or disk is attached at this very name.
        Err(Errno::BUSY | Errno::XDEV) => return Ok(false),
        Err(error) => return Err(error),
    }
    new.is_done = true;
    // The text is there. If only this fails, a power cut could bring the old one back, which is whole too.
    let _ = sys::make_durable(folder);
    Ok(true)
}

/// Writes into the file itself. If that fails, it gets its old text back.
fn write_into(folder: &OwnedFd, name: &OsStr, info: &Info, bytes: &[u8]) -> Result<(), Errno> {
    let size = info.item.size;
    let file = sys::open_to_go_on(folder, name, size)?;
    let before = read(&file, size)?;
    let old_size = usize::try_from(size).unwrap_or(usize::MAX);
    // What is longer than before comes first: if the disk is full, nothing has been touched.
    let (start, rest) = bytes.split_at(bytes.len().min(old_size));
    let done = write_at(&file, rest, size)
        .and_then(|()| write_at(&file, start, 0))
        .and_then(|()| ftruncate(&file, bytes.len() as u64))
        .and_then(|()| sys::make_durable(&file));
    if done.is_err() {
        let _ = write_at(&file, &before, 0);
        let _ = ftruncate(&file, size);
    }
    done
}

#[cfg(test)]
mod tests {
    use std::fs;
    use std::os::unix::fs::{MetadataExt, PermissionsExt, symlink};
    use std::time::{Duration, SystemTime};

    use rustix::fs::{XattrFlags, getxattr, setxattr};
    use tempfile::{TempDir, tempdir};

    use super::*;

    fn world(bytes: &[u8]) -> (TempDir, PathBuf) {
        let temp = tempdir().unwrap();
        let path = temp.path().join("note.txt");
        fs::write(&path, bytes).unwrap();
        (temp, path)
    }

    fn open(path: &Path) -> (TextFile, String) {
        TextFile::open(path, 1000).unwrap()
    }

    fn is_tidy(temp: &TempDir, count: usize) -> bool {
        fs::read_dir(temp.path()).unwrap().count() == count
    }

    #[test]
    fn what_nobody_has_changed_stays_the_same() {
        for bytes in [
            &b""[..],
            b"\n",
            b"one",
            b"one\ntwo\n",
            b"one\r\ntwo\r\n",
            b"one\rtwo\r",
            b"\xEF\xBB\xBFone\r\ntwo",
            b"a\r\nb\nc\rd\n\r\n\n",
        ] {
            let (temp, path) = world(bytes);
            let (mut file, text) = open(&path);
            assert!(!text.contains('\r'));
            assert_eq!(file.written(&text), bytes);
            let before = fs::metadata(&path).unwrap();
            file.save(&text, false).unwrap();
            // Nothing was written at all.
            assert_eq!(fs::metadata(&path).unwrap().ino(), before.ino());
            assert!(is_tidy(&temp, 1));
        }
    }

    #[test]
    fn new_lines_end_like_the_others() {
        let changed = |bytes: &[u8], change: fn(&str) -> String| {
            let (_temp, path) = world(bytes);
            let (mut file, text) = open(&path);
            file.save(&change(&text), false).unwrap();
            let saved = fs::read(&path).unwrap();
            // The second time it knows what it has written.
            let (again, _) = open(&path);
            assert_eq!(again.bytes, file.bytes);
            assert_eq!(file.bytes, saved);
            String::from_utf8(saved).unwrap()
        };
        let add = |text: &str| text.replace("two", "two\nnew");
        assert_eq!(changed(b"one\ntwo\n", add), "one\ntwo\nnew\n");
        assert_eq!(
            changed(b"one\r\ntwo\r\nthree", add),
            "one\r\ntwo\r\nnew\r\nthree"
        );
        assert_eq!(
            changed(b"\xEF\xBB\xBFtwo\r\n", add),
            "\u{feff}two\r\nnew\r\n"
        );
        // Only the lines around the change get the usual end.
        assert_eq!(
            changed(b"a\nb\r\ntwo\r\nc\r\nd\n", add),
            "a\nb\r\ntwo\r\nnew\r\nc\r\nd\n"
        );
        assert_eq!(changed(b"one", |text| text.to_owned() + "\n\n"), "one\n\n");
        assert_eq!(changed(b"one\r\n", |_| String::new()), "");
        assert_eq!(changed(b"x\r\nx\r\nx\r\n", |_| "x\n".to_owned()), "x\r\n");
    }

    #[test]
    fn not_everything_is_a_text() {
        let unfit = |bytes: &[u8]| {
            let (_temp, path) = world(bytes);
            TextFile::open(&path, 1000).unwrap_err()
        };
        assert!(matches!(unfit(b"\xFF\xFEo\0n\0"), Unfit::NotText));
        assert!(matches!(unfit(b"a\0b"), Unfit::NotText));
        assert!(matches!(unfit(b"caf\xE9"), Unfit::NotText));
        assert!(matches!(unfit(&[b'a'; 1001]), Unfit::TooLarge));
        let (temp, path) = world(&[b'a'; 1000]);
        assert_eq!(open(&path).1.len(), 1000);
        let folder = TextFile::open(temp.path(), 1000).unwrap_err();
        assert!(matches!(folder, Unfit::NotAFile));
        let missing = TextFile::open(&temp.path().join("no"), 1000).unwrap_err();
        assert!(matches!(missing, Unfit::System(_)));
    }

    #[test]
    fn everything_but_the_text_stays() {
        let (temp, path) = world(b"#!/bin/sh\n");
        fs::set_permissions(&path, fs::Permissions::from_mode(0o751)).unwrap();
        let has_attributes = setxattr(&path, "user.mine", b"yes", XattrFlags::empty()).is_ok();
        let link = temp.path().join("link");
        symlink("note.txt", &link).unwrap();
        let old = SystemTime::UNIX_EPOCH + Duration::from_secs(1000);
        fs::File::open(&path).unwrap().set_modified(old).unwrap();

        let (mut file, _) = open(&link);
        file.save("#!/bin/sh\necho\n", false).unwrap();
        assert!(fs::symlink_metadata(&link).unwrap().is_symlink());
        assert_eq!(fs::read(&path).unwrap(), b"#!/bin/sh\necho\n");
        let now = fs::metadata(&path).unwrap();
        assert_eq!(now.mode() & 0o7777, 0o751);
        assert!(now.modified().unwrap() > old + Duration::from_secs(1000));
        if has_attributes {
            let mut value = [0; 9];
            let length = getxattr(&path, "user.mine", &mut value[..]).unwrap();
            assert_eq!(&value[..length], b"yes");
        }
        assert!(!file.is_outdated());
        assert!(is_tidy(&temp, 2));
    }

    #[test]
    fn a_file_with_two_names_keeps_both() {
        let (temp, path) = world(b"one\n");
        let twin = temp.path().join("twin");
        fs::hard_link(&path, &twin).unwrap();
        let (mut file, _) = open(&path);
        for text in ["one\ntwo\nthree\n", "1\n", ""] {
            file.save(text, false).unwrap();
            assert_eq!(fs::read(&twin).unwrap(), text.as_bytes());
        }
        assert!(is_tidy(&temp, 2));
    }

    #[test]
    fn nothing_of_somebody_else_is_lost() {
        let (temp, path) = world(b"one\n");
        let (mut file, _) = open(&path);
        assert!(!file.is_outdated());
        // The same text at another time is no change.
        fs::remove_file(&path).unwrap();
        fs::write(&path, "one\n").unwrap();
        assert!(file.is_outdated());
        file.save("mine\n", false).unwrap();

        fs::write(&path, "from somebody else\n").unwrap();
        assert!(matches!(file.save("two\n", false), Err(NotSaved::Changed)));
        assert_eq!(fs::read(&path).unwrap(), b"from somebody else\n");
        file.save("two\n", true).unwrap();
        assert_eq!(fs::read(&path).unwrap(), b"two\n");

        fs::remove_file(&path).unwrap();
        assert!(matches!(file.save("three\n", false), Err(NotSaved::Gone)));
        assert!(!path.exists());
        file.save("three\n", true).unwrap();
        assert_eq!(fs::read(&path).unwrap(), b"three\n");
        assert!(is_tidy(&temp, 1));
        // Also if there was nothing to change in the text.
        fs::write(&path, "again somebody else\n").unwrap();
        assert!(matches!(
            file.save("three\n", false),
            Err(NotSaved::Changed)
        ));
        file.save("three\n", true).unwrap();
        assert_eq!(fs::read(&path).unwrap(), b"three\n");
    }

    #[test]
    fn a_locked_file_is_not_changed() {
        let (temp, path) = world(b"one\n");
        let (mut file, _) = open(&path);
        fs::set_permissions(&path, fs::Permissions::from_mode(0o444)).unwrap();
        if fs::OpenOptions::new().write(true).open(&path).is_ok() {
            return; // An administrator may do everything.
        }
        let refused = file.save("two\n", false);
        assert!(matches!(refused, Err(NotSaved::System(_))), "{refused:?}");
        assert_eq!(fs::read(&path).unwrap(), b"one\n");
        // In a locked folder the file itself can still be written.
        fs::set_permissions(&path, fs::Permissions::from_mode(0o644)).unwrap();
        fs::set_permissions(temp.path(), fs::Permissions::from_mode(0o555)).unwrap();
        let saved = file.save("two and more\n", false);
        fs::set_permissions(temp.path(), fs::Permissions::from_mode(0o755)).unwrap();
        saved.unwrap();
        assert_eq!(fs::read(&path).unwrap(), b"two and more\n");
        assert!(is_tidy(&temp, 1));
    }
}
