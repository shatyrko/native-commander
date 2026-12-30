//! The questions and commands to the system that the standard library does not have.
//!
//! Everything here works with an open folder and a name in it, never with a long path. A path can lead
//! somewhere else a moment later; an open folder stays the same folder.

use std::ffi::{CStr, OsStr};
use std::os::fd::{AsFd, BorrowedFd, OwnedFd};
use std::path::Path;
use std::time::Duration;

use rustix::fs::{self, Access, AtFlags, FileType, Mode, OFlags, RenameFlags};
use rustix::io::Errno;

use crate::disguised::hides_links;
use crate::entry::{Kind, Timestamp};

pub type Result<T> = std::result::Result<T, Errno>;

/// What the system knows about a file, a link or a folder.
#[derive(Clone, Copy, Debug)]
pub struct Info {
    pub kind: Kind,
    /// The permission bits, without the kind.
    pub mode: u32,
    pub owner: u32,
    pub group: u32,
    /// Bytes that belong to the file on the disk. Less than the size for a file with holes.
    pub on_disk: u64,
    pub accessed: Timestamp,
    pub device: u64,
    pub item: Item,
}

/// What tells one file from another, and from an earlier state of itself.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Item {
    pub inode: u64,
    pub size: u64,
    pub modified: Timestamp,
}

impl Info {
    /// The two numbers that only one file of the running system has.
    pub fn id(&self) -> (u64, u64) {
        (self.device, self.item.inode)
    }

    pub fn is_folder(&self) -> bool {
        self.kind == Kind::Folder
    }
}

// The numbers have other types on macOS, so some of these conversions do nothing on Linux.
#[allow(clippy::unnecessary_cast, clippy::useless_conversion)]
impl From<fs::Stat> for Info {
    fn from(stat: fs::Stat) -> Self {
        let kind = match FileType::from_raw_mode(stat.st_mode) {
            FileType::Directory => Kind::Folder,
            FileType::RegularFile => Kind::File,
            FileType::Symlink => Kind::Symlink,
            _ => Kind::Other,
        };
        Self {
            kind,
            mode: u32::from(stat.st_mode) & 0o7777,
            owner: stat.st_uid,
            group: stat.st_gid,
            on_disk: (stat.st_blocks as u64).saturating_mul(512),
            accessed: Timestamp {
                seconds: stat.st_atime as i64,
                nanos: stat.st_atime_nsec as u32,
            },
            device: stat.st_dev as u64,
            item: Item {
                inode: stat.st_ino as u64,
                size: stat.st_size as u64,
                modified: Timestamp {
                    seconds: stat.st_mtime as i64,
                    nanos: stat.st_mtime_nsec as u32,
                },
            },
        }
    }
}

/// Describes a name in a folder. A link is described itself, not what it leads to.
pub fn info_at(folder: impl AsFd, name: &OsStr) -> Result<Info> {
    fs::statat(folder, name, AtFlags::SYMLINK_NOFOLLOW).map(Info::from)
}

/// Describes something that is open.
pub fn info_of(file: impl AsFd) -> Result<Info> {
    fs::fstat(file).map(Info::from)
}

/// Whether another disk, or another part of one, is attached at this folder.
#[cfg(target_os = "linux")]
pub fn is_attached(folder: impl AsFd) -> bool {
    use rustix::fs::{StatxAttributes, StatxFlags, statx};
    let root = StatxAttributes::MOUNT_ROOT;
    statx(folder, "", AtFlags::EMPTY_PATH, StatxFlags::empty())
        .is_ok_and(|found| found.stx_attributes.contains(root))
}

/// Whether another disk is attached at this folder: then the folder above has another number.
#[cfg(not(target_os = "linux"))]
pub fn is_attached(folder: impl AsFd) -> bool {
    let above = info_at_followed(&folder, OsStr::new(".."));
    match (info_of(&folder), above) {
        (Ok(here), Ok(above)) => here.device != above.device,
        _ => false,
    }
}

#[cfg(not(target_os = "linux"))]
fn info_at_followed(folder: impl AsFd, name: &OsStr) -> Result<Info> {
    fs::statat(folder, name, AtFlags::empty()).map(Info::from)
}

const FOLDER: OFlags = OFlags::RDONLY
    .union(OFlags::DIRECTORY)
    .union(OFlags::CLOEXEC);

/// Opens a folder only to work with names in it, not to list them.
#[cfg(target_vendor = "apple")]
#[allow(clippy::cast_sign_loss)] // It is a set of bits.
fn only_enter() -> OFlags {
    OFlags::from_bits_retain(libc::O_SEARCH as _)
}

/// Opens a folder that a person named. Links on the way are followed: they are part of the name.
pub fn open_folder(path: &Path) -> Result<OwnedFd> {
    if !path.is_absolute() {
        return Err(Errno::INVAL);
    }
    let opened = fs::open(path, FOLDER, Mode::empty());
    // A folder that may be entered but not listed is still good enough to work in.
    #[cfg(target_os = "linux")]
    if matches!(opened, Err(Errno::ACCESS)) {
        return fs::open(path, FOLDER | OFlags::PATH, Mode::empty());
    }
    // macOS also protects some folders of the person, for example the trash.
    #[cfg(target_vendor = "apple")]
    if matches!(opened, Err(Errno::ACCESS | Errno::PERM)) {
        return fs::open(path, FOLDER | only_enter(), Mode::empty());
    }
    opened
}

/// Opens a folder inside an open folder. Only for a name that a person typed: a link is followed.
pub fn open_named_folder_at(folder: impl AsFd, name: &OsStr) -> Result<OwnedFd> {
    fs::openat(folder, name, FOLDER, Mode::empty())
}

/// Opens a folder inside an open folder. Fails if the name is a link, wherever it leads.
pub fn open_folder_at(folder: impl AsFd, name: &OsStr) -> Result<OwnedFd> {
    let folder = folder.as_fd();
    let opened = fs::openat(folder, name, FOLDER | OFlags::NOFOLLOW, Mode::empty());
    #[cfg(target_os = "linux")]
    if matches!(opened, Err(Errno::ACCESS)) {
        let flags = FOLDER | OFlags::NOFOLLOW | OFlags::PATH;
        return fs::openat(folder, name, flags, Mode::empty());
    }
    #[cfg(target_vendor = "apple")]
    if matches!(opened, Err(Errno::ACCESS | Errno::PERM)) {
        let flags = FOLDER | OFlags::NOFOLLOW | only_enter();
        return fs::openat(folder, name, flags, Mode::empty());
    }
    opened
}

/// Opens a file for reading, never a link, and without waiting for the other end of a named pipe.
pub fn open_to_read(folder: impl AsFd, name: &OsStr) -> Result<OwnedFd> {
    let flags = OFlags::RDONLY | OFlags::NOFOLLOW | OFlags::NONBLOCK | OFlags::CLOEXEC;
    let file = fs::openat(folder, name, flags, Mode::empty())?;
    match info_of(&file)?.kind {
        Kind::File => Ok(file),
        Kind::Folder => Err(Errno::ISDIR),
        _ => Err(Errno::OPNOTSUPP),
    }
}

/// Makes a file that did not exist and opens it for writing.
pub fn create_file(folder: impl AsFd, name: &OsStr, mode: u32) -> Result<OwnedFd> {
    let flags = OFlags::WRONLY | OFlags::CREATE | OFlags::EXCL | OFlags::NOFOLLOW | OFlags::CLOEXEC;
    fs::openat(folder, name, flags, mode_bits(mode))
}

/// Opens a file for writing at any place, and cuts off everything after `size`.
pub fn open_to_go_on(folder: impl AsFd, name: &OsStr, size: u64) -> Result<OwnedFd> {
    let flags = OFlags::RDWR | OFlags::NOFOLLOW | OFlags::NONBLOCK | OFlags::CLOEXEC;
    let file = fs::openat(folder, name, flags, Mode::empty())?;
    let info = info_of(&file)?;
    if info.kind != Kind::File || info.item.size < size {
        return Err(Errno::INVAL);
    }
    fs::ftruncate(&file, size)?;
    Ok(file)
}

/// Makes a folder that did not exist.
pub fn create_folder(folder: impl AsFd, name: &OsStr, mode: u32) -> Result<()> {
    fs::mkdirat(folder, name, mode_bits(mode))
}

/// The permissions that new files do not get (the umask). There is no way to ask for it without changing it
/// for a moment, but a new folder shows it. `folder` has to be a folder of this program.
pub fn kept_from_others(folder: impl AsFd) -> Result<u32> {
    let folder = folder.as_fd();
    let probe = OsStr::new("permissions");
    create_folder(folder, probe, 0o777)?;
    let made = info_at(folder, probe);
    remove_folder(folder, probe)?;
    Ok(!made?.mode & 0o777)
}

#[allow(clippy::unnecessary_cast)] // The type is shorter on macOS.
pub fn mode_bits(mode: u32) -> Mode {
    Mode::from_raw_mode(mode as fs::RawMode)
}

/// Changes the permissions of a file or a folder, which must still be the one that was looked at. Never what
/// a link leads to.
#[cfg(target_os = "linux")]
pub fn change_mode(folder: impl AsFd, name: &OsStr, info: &Info, mode: u32) -> Result<()> {
    use std::os::fd::AsRawFd;
    let folder = folder.as_fd();
    // Opened this way, it also works for a file that its owner may not read.
    let flags = OFlags::PATH | OFlags::NOFOLLOW | OFlags::CLOEXEC;
    let file = fs::openat(folder, name, flags, Mode::empty())?;
    if info_of(&file)?.id() != info.id() {
        return Err(Errno::NOENT);
    }
    let path = format!("/proc/self/fd/{}", file.as_raw_fd());
    match fs::chmod(path, mode_bits(mode)) {
        // This system hides `/proc`.
        Err(Errno::NOENT) => fs::chmodat(folder, name, mode_bits(mode), AtFlags::empty()),
        result => result,
    }
}

/// Changes the permissions of a file or a folder. Never what a link leads to.
#[cfg(not(target_os = "linux"))]
pub fn change_mode(folder: impl AsFd, name: &OsStr, _info: &Info, mode: u32) -> Result<()> {
    fs::chmodat(folder, name, mode_bits(mode), AtFlags::SYMLINK_NOFOLLOW)
}

/// Whether the contents may be read by the person who runs the program.
pub fn may_read(folder: impl AsFd, name: &OsStr) -> bool {
    fs::accessat(folder, name, Access::READ_OK, AtFlags::EACCESS) != Err(Errno::ACCESS)
}

/// Makes a link. Some file systems have none, and say so in different ways.
pub fn create_link(text: &CStr, folder: impl AsFd, name: &OsStr) -> Result<()> {
    match fs::symlinkat(text, &folder, name) {
        Err(Errno::PERM) => Err(Errno::OPNOTSUPP),
        Err(Errno::IO) if hides_links(folder.as_fd()) => Err(Errno::OPNOTSUPP),
        other => other,
    }
}

/// Removes a file or a link. Never what a link leads to, and never a folder.
pub fn remove_file(folder: impl AsFd, name: &OsStr) -> Result<()> {
    fs::unlinkat(folder, name, AtFlags::empty())
}

/// Removes a link that its file system shows as something else. Such a one that leads to a folder is taken
/// for a folder here too, but only the link goes.
pub fn remove_disguised(folder: impl AsFd, name: &OsStr) -> Result<()> {
    /// The kernel believes for a second what it has heard about a name.
    const PATIENCE: [Duration; 4] = [
        Duration::ZERO,
        Duration::from_millis(300),
        Duration::from_millis(500),
        Duration::from_millis(700),
    ];
    let mut result = Ok(());
    for wait in PATIENCE {
        std::thread::sleep(wait);
        result = match remove_file(&folder, name) {
            Err(Errno::ISDIR) => remove_folder(&folder, name),
            other => other,
        };
        // If the folder to which it leads has just been removed, the kernel still says that this is a
        // folder, and the file system already says that it is none.
        if result != Err(Errno::NOTDIR) {
            break;
        }
    }
    result
}

/// Removes a folder, only if it is empty.
pub fn remove_folder(folder: impl AsFd, name: &OsStr) -> Result<()> {
    match fs::unlinkat(folder, name, AtFlags::REMOVEDIR) {
        // The two numbers mean the same here; which one comes depends on the file system.
        Err(Errno::EXIST) => Err(Errno::NOTEMPTY),
        other => other,
    }
}

/// How many names a file has.
#[allow(clippy::unnecessary_cast, clippy::useless_conversion)] // The types differ between systems.
pub fn count_names(folder: impl AsFd, name: &OsStr) -> Result<u64> {
    let stat = fs::statat(folder, name, AtFlags::SYMLINK_NOFOLLOW)?;
    Ok(stat.st_nlink as u64)
}

/// Whether an error says that the file system does not know this way of renaming.
fn is_unknown_flag(error: Errno) -> bool {
    matches!(error, Errno::INVAL | Errno::NOSYS | Errno::OPNOTSUPP)
}

/// Gives something a new name or folder in one step. Fails with `EXIST` if the name is taken: nothing
/// is ever replaced.
pub fn rename_new(
    from: impl AsFd,
    old_name: &OsStr,
    to: impl AsFd,
    new_name: &OsStr,
) -> Result<()> {
    let (from, to) = (from.as_fd(), to.as_fd());
    match fs::renameat_with(from, old_name, to, new_name, RenameFlags::NOREPLACE) {
        Err(error) if is_unknown_flag(error) => rename_new_slowly(from, old_name, to, new_name),
        other => other,
    }
}

/// The same for file systems that cannot rename without replacing: NFS and some FUSE programs.
fn rename_new_slowly(
    from: BorrowedFd<'_>,
    old_name: &OsStr,
    to: BorrowedFd<'_>,
    new_name: &OsStr,
) -> Result<()> {
    if info_at(from, old_name)?.is_folder() {
        // The system replaces a folder only if it is empty, so even a folder that appears between
        // these two lines loses nothing.
        return match info_at(to, new_name) {
            Ok(_) => Err(Errno::EXIST),
            Err(Errno::NOENT) => fs::renameat(from, old_name, to, new_name),
            Err(error) => Err(error),
        };
    }
    // A second name for the same file is refused if the name is taken. Then the first name goes.
    match fs::linkat(from, old_name, to, new_name, AtFlags::empty()) {
        Ok(()) => {
            let removed = remove_file(from, old_name);
            if removed.is_err() {
                let _ = remove_file(to, new_name);
            }
            return removed;
        }
        Err(Errno::PERM | Errno::NOSYS | Errno::OPNOTSUPP | Errno::INVAL | Errno::MLINK) => {}
        Err(error) => return Err(error),
    }
    // No second names here. An empty file claims the name, and only that empty file is replaced.
    let claim = create_file(to, new_name, 0o600)?;
    let renamed = match (info_of(&claim), info_at(to, new_name)) {
        (Ok(mine), Ok(there)) if mine.id() == there.id() && there.item.size == 0 => {
            fs::renameat(from, old_name, to, new_name)
        }
        _ => return Err(Errno::EXIST),
    };
    if renamed.is_err() {
        let _ = remove_file(to, new_name);
    }
    renamed
}

/// Puts a file in the place of another file, which is gone for good. Only for what a person has agreed
/// to lose.
pub fn rename_over_file(folder: impl AsFd, new: &OsStr, name: &OsStr) -> Result<()> {
    let folder = folder.as_fd();
    fs::renameat(folder, new, folder, name)
}

/// Lets two names change places in one step. `false` if the file system cannot do it.
pub fn exchange(a: impl AsFd, a_name: &OsStr, b: impl AsFd, b_name: &OsStr) -> Result<bool> {
    match fs::renameat_with(a, a_name, b, b_name, RenameFlags::EXCHANGE) {
        Ok(()) => Ok(true),
        Err(error) if is_unknown_flag(error) => Ok(false),
        Err(error) => Err(error),
    }
}

/// Shares the blocks of a file with a new, empty file, which takes no time and no space.
#[cfg(target_os = "linux")]
pub fn clone_file(from: impl AsFd, to: impl AsFd) -> Result<()> {
    fs::ioctl_ficlone(to, from)
}

/// Shares the blocks of a file with a new, empty file. Not used on this system yet.
#[cfg(not(target_os = "linux"))]
pub fn clone_file(_from: impl AsFd, _to: impl AsFd) -> Result<()> {
    Err(Errno::OPNOTSUPP)
}

/// Lets the system copy without bringing the data into this program.
#[cfg(target_os = "linux")]
pub fn copy_range(from: impl AsFd, to: impl AsFd, offset: u64, length: usize) -> Result<usize> {
    let (mut read, mut written) = (offset, offset);
    fs::copy_file_range(from, Some(&mut read), to, Some(&mut written), length)
}

/// Lets the system copy without bringing the data into this program. This system has no such call.
#[cfg(not(target_os = "linux"))]
pub fn copy_range(_: impl AsFd, _: impl AsFd, _: u64, _: usize) -> Result<usize> {
    Err(Errno::OPNOTSUPP)
}

/// Asks the disk to start writing a part of a file, without waiting.
#[cfg(target_os = "linux")]
pub fn start_writing(file: impl AsFd, offset: u64, length: u64) -> Result<()> {
    match sync_range(file.as_fd(), offset, length, libc::SYNC_FILE_RANGE_WRITE) {
        Err(error) if is_unknown_flag(error) => Ok(()),
        other => other,
    }
}

/// Asks the disk to start writing a part of a file. This system has no such call.
#[cfg(not(target_os = "linux"))]
pub fn start_writing(_: impl AsFd, _: u64, _: u64) -> Result<()> {
    Ok(())
}

/// Waits until a part of a file has left the memory for the disk.
#[cfg(target_os = "linux")]
pub fn wait_until_written(file: impl AsFd, offset: u64, length: u64) -> Result<()> {
    let flags = libc::SYNC_FILE_RANGE_WAIT_BEFORE
        | libc::SYNC_FILE_RANGE_WRITE
        | libc::SYNC_FILE_RANGE_WAIT_AFTER;
    match sync_range(file.as_fd(), offset, length, flags) {
        Err(error) if is_unknown_flag(error) => fs::fdatasync(file),
        other => other,
    }
}

/// Waits until a part of a file has left the memory for the disk.
#[cfg(not(target_os = "linux"))]
pub fn wait_until_written(file: impl AsFd, _: u64, _: u64) -> Result<()> {
    fs::fsync(file)
}

#[cfg(target_os = "linux")]
fn sync_range(
    file: BorrowedFd<'_>,
    offset: u64,
    length: u64,
    flags: std::ffi::c_uint,
) -> Result<()> {
    use std::os::fd::AsRawFd;
    let offset = i64::try_from(offset).map_err(|_| Errno::INVAL)?;
    let length = i64::try_from(length).map_err(|_| Errno::INVAL)?;
    // SAFETY: the call takes an open file and three numbers and touches no memory of this program.
    let result = unsafe { libc::sync_file_range(file.as_raw_fd(), offset, length, flags) };
    if result == 0 {
        Ok(())
    } else {
        let code = std::io::Error::last_os_error().raw_os_error();
        Err(Errno::from_raw_os_error(code.unwrap_or(libc::EIO)))
    }
}

/// Lets the system forget what it keeps in the memory of a file that is safe on the disk, so that the next
/// one who reads it gets what the disk has. Not every file system can do it.
#[cfg(not(target_vendor = "apple"))]
pub fn forget_contents(file: impl AsFd, _size: u64) {
    let _ = fs::fadvise(file, 0, None, fs::Advice::DontNeed);
}

/// Lets the system forget what it keeps in the memory of a file that is safe on the disk, so that the next
/// one who reads it gets what the disk has. Not every file system can do it.
#[cfg(target_vendor = "apple")]
pub fn forget_contents(file: impl AsFd, size: u64) {
    use std::os::fd::AsRawFd;
    let _ = fs::fcntl_nocache(&file, true);
    let Some(length) = usize::try_from(size).ok().filter(|&length| length > 0) else {
        return;
    };
    let file = file.as_fd().as_raw_fd();
    // SAFETY: the system chooses a free address for a new mapping of an open file. Nobody reads or writes
    // through it, and it is gone at the end of the block.
    unsafe {
        let shared = libc::MAP_SHARED;
        let start = libc::mmap(
            std::ptr::null_mut(),
            length,
            libc::PROT_READ,
            shared,
            file,
            0,
        );
        if start != libc::MAP_FAILED {
            libc::msync(start, length, libc::MS_INVALIDATE);
            libc::munmap(start, length);
        }
    }
}

/// Waits until a file, or the names in a folder, are safe on the disk.
pub fn make_durable(file: impl AsFd) -> Result<()> {
    #[cfg(target_vendor = "apple")]
    if fs::fcntl_fullfsync(&file).is_ok() {
        return Ok(());
    }
    match fs::fsync(file) {
        // Some file systems have nothing to do for a folder and say so in this way.
        Err(Errno::INVAL) => Ok(()),
        other => other,
    }
}

/// Waits until everything on the file system of `folder` is safe on the disk. `false` if this system
/// cannot do that, so that every file has to be asked for.
pub fn make_all_durable(folder: impl AsFd) -> Result<bool> {
    #[cfg(target_os = "linux")]
    return fs::syncfs(folder).map(|()| true);
    #[cfg(not(target_os = "linux"))]
    {
        let _ = folder;
        Ok(false)
    }
}

#[cfg(test)]
mod tests {
    use std::io::Write;
    use std::os::fd::AsRawFd;

    use super::*;

    /// How many parts of a file are in the memory, and how many there are.
    fn in_memory(file: &std::fs::File, size: usize) -> (usize, usize) {
        // SAFETY: a question without anything to go wrong.
        let page = usize::try_from(unsafe { libc::sysconf(libc::_SC_PAGESIZE) }).unwrap();
        let mut parts = vec![0; size.div_ceil(page)];
        // SAFETY: a new mapping of an open file, which nobody reads, and a list with a place for each part.
        unsafe {
            let (read, shared) = (libc::PROT_READ, libc::MAP_SHARED);
            let start = libc::mmap(
                std::ptr::null_mut(),
                size,
                read,
                shared,
                file.as_raw_fd(),
                0,
            );
            assert_ne!(start, libc::MAP_FAILED);
            assert_eq!(libc::mincore(start, size, parts.as_mut_ptr()), 0);
            libc::munmap(start, size);
        }
        (
            parts.iter().filter(|&part| part & 1 == 1).count(),
            parts.len(),
        )
    }

    #[test]
    fn what_is_forgotten_comes_from_the_disk_again() {
        const SIZE: usize = 4 << 20;
        let mut file = tempfile::tempfile().unwrap();
        file.write_all(&vec![7; SIZE]).unwrap();
        make_durable(&file).unwrap();
        let (before, all) = in_memory(&file, SIZE);
        assert_eq!(before, all, "what was just written is still there");
        forget_contents(&file, SIZE as u64);
        #[cfg(target_os = "linux")]
        if fs::fstatfs(&file).unwrap().f_type == 0x0102_1994 {
            // This file system has nothing but the memory.
            return;
        }
        let (after, _) = in_memory(&file, SIZE);
        assert!(after < all / 8, "{after} of {all}");
    }
}
