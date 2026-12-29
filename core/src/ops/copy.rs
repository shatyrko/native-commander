//! Copying one file: first the contents in small steps, then everything else that belongs to it.

use std::ffi::OsStr;
use std::os::fd::{AsFd, OwnedFd};
use std::time::{Duration, Instant};

use rustix::fs::{
    AtFlags, Gid, Timespec, Timestamps, Uid, XattrFlags, chownat, fchmod, fchown, fgetxattr,
    flistxattr, fsetxattr, ftruncate, futimens, utimensat,
};
use rustix::io::{Errno, pread, pwrite};

use super::sys::{self, Info, Result};
use super::tree::next_data;
use crate::entry::{Kind, Timestamp};

const SMALLEST_STEP: usize = 128 << 10;
const LARGEST_STEP: usize = 8 << 20;

/// How much to copy between two questions whether to go on: as much as takes a few hundredths of a
/// second, because a slow disk cannot be interrupted in the middle of a request.
#[derive(Debug)]
pub struct Pace {
    step: usize,
}

impl Default for Pace {
    fn default() -> Self {
        Self { step: 1 << 20 }
    }
}

impl Pace {
    fn took(&mut self, bytes: usize, time: Duration) {
        if time > Duration::from_millis(80) {
            self.step = (self.step / 2).max(SMALLEST_STEP);
        } else if time < Duration::from_millis(20) && bytes == self.step {
            self.step = (self.step * 2).min(LARGEST_STEP);
        }
    }
}

/// The contents of a file on their way.
#[derive(Debug)]
pub struct Contents {
    size: u64,
    /// The part that is being copied: from here to there.
    at: u64,
    end: u64,
    /// Whether nothing has been looked for yet.
    is_new: bool,
    /// Whether the file may have holes that have to be found.
    holes: bool,
    /// Whether the system may copy by itself, without this program in between.
    by_system: bool,
    refused: bool,
}

impl Contents {
    /// `start`: how much of it is there already.
    pub fn new(info: &Info, start: u64, by_system: bool) -> Self {
        let size = info.item.size;
        Self {
            size,
            at: start,
            end: start,
            is_new: true,
            holes: info.on_disk < size,
            by_system,
            refused: false,
        }
    }

    /// Whether the system cannot copy by itself between these two places.
    pub fn was_refused(&self) -> bool {
        self.refused
    }

    /// Copies the next piece, at most `largest` bytes. Returns where it starts and its length, or
    /// `None` when everything is copied.
    pub fn step(
        &mut self,
        from: &OwnedFd,
        to: &OwnedFd,
        pace: &mut Pace,
        largest: usize,
        buffer: &mut Vec<u8>,
    ) -> Result<Option<(u64, u64)>> {
        if self.at >= self.end && !self.next_part(from, to)? {
            return Ok(None);
        }
        let left = usize::try_from(self.end - self.at).unwrap_or(usize::MAX);
        let length = pace.step.min(largest).min(left);
        let started = Instant::now();
        let copied = self.copy_some(from, to, length, buffer)?;
        pace.took(copied, started.elapsed());
        if copied == 0 {
            // Somebody made the file shorter.
            self.size = self.at;
            self.end = self.at;
            return Ok(None);
        }
        let start = self.at;
        self.at += copied as u64;
        // Files like those in /proc say that they are empty and are not. They are read to their end.
        if self.size == 0 {
            self.end = self.at + LARGEST_STEP as u64;
        }
        Ok(Some((start, copied as u64)))
    }

    /// Finds the next part that is not a hole.
    fn next_part(&mut self, from: &OwnedFd, to: &OwnedFd) -> Result<bool> {
        let is_new = std::mem::take(&mut self.is_new);
        if !self.holes {
            // Also what says that it is empty is read once.
            self.end = self.size.max(1);
            return Ok(is_new && self.at < self.end);
        }
        match next_data(from, self.at, self.size) {
            Ok(Some((start, end))) => {
                (self.at, self.end) = (start, end);
                Ok(true)
            }
            Ok(None) => {
                // The hole at the end, if there is one.
                ftruncate(to, self.size)?;
                self.at = self.size;
                self.end = self.size;
                Ok(false)
            }
            Err(Errno::INVAL | Errno::OPNOTSUPP) if is_new => {
                (self.holes, self.is_new) = (false, true);
                self.next_part(from, to)
            }
            Err(error) => Err(error),
        }
    }

    fn copy_some(
        &mut self,
        from: &OwnedFd,
        to: &OwnedFd,
        length: usize,
        buffer: &mut Vec<u8>,
    ) -> Result<usize> {
        if self.by_system {
            match retry(|| sys::copy_range(from, to, self.at, length)) {
                Ok(0) => {}
                Ok(copied) => return Ok(copied),
                Err(
                    Errno::XDEV
                    | Errno::INVAL
                    | Errno::NOSYS
                    | Errno::OPNOTSUPP
                    | Errno::PERM
                    | Errno::BADF,
                ) => self.refused = true,
                Err(error) => return Err(error),
            }
            // The usual way works everywhere, and also says better what is wrong.
            self.by_system = false;
        }
        if buffer.len() < length {
            buffer.resize(length, 0);
        }
        let read = retry(|| pread(from, &mut buffer[..length], self.at))?;
        let mut written = 0;
        while written < read {
            let part = &buffer[written..read];
            let count = retry(|| pwrite(to, part, self.at + written as u64))?;
            if count == 0 {
                return Err(Errno::NOSPC);
            }
            written += count;
        }
        Ok(read)
    }
}

fn retry<T>(mut call: impl FnMut() -> Result<T>) -> Result<T> {
    loop {
        match call() {
            Err(Errno::INTR) => {}
            other => return other,
        }
    }
}

/// Gives a copy the owner, permissions, extended attributes and dates of its source, as far as the
/// file system and the rights of the person allow. `false` if something was lost that the person might
/// miss.
pub fn copy_details(from: &OwnedFd, to: &OwnedFd, source: &Info) -> bool {
    let mut complete = true;
    let same_owner = keep_owner(to, source);
    // A program that runs with the rights of its owner must not get another owner.
    let mode = match (same_owner, source.kind) {
        (true, _) => source.mode,
        (false, Kind::Folder) => source.mode & 0o1777,
        (false, _) => source.mode & 0o777,
    };
    // The attributes come before the permissions, because nothing can be added to what is read-only. An
    // access list agrees with the permissions of its source, so setting those afterwards keeps it.
    complete &= copy_attributes(from, to);
    complete &= fchmod(to, sys::mode_bits(mode)).is_ok();
    complete &= futimens(to, &times(source)).is_ok();
    complete
}

/// Whether the copy belongs to the same person and group afterwards.
fn keep_owner(to: &OwnedFd, source: &Info) -> bool {
    let Ok(now) = sys::info_of(to) else {
        return false;
    };
    let owner = (now.owner != source.owner).then(|| Uid::from_raw(source.owner));
    let group = (now.group != source.group).then(|| Gid::from_raw(source.group));
    match (owner, group) {
        (None, None) => true,
        (None, group) => fchown(to, None, group).is_ok(),
        (owner, group) => {
            // Only an administrator can give files away, but anybody can use the groups they are in.
            fchown(to, owner, group).is_ok() || {
                if group.is_some() {
                    let _ = fchown(to, None, group);
                }
                false
            }
        }
    }
}

fn times(source: &Info) -> Timestamps {
    let time = |time: Timestamp| Timespec {
        tv_sec: time.seconds,
        tv_nsec: time.nanos.into(),
    };
    Timestamps {
        last_access: time(source.accessed),
        last_modification: time(source.item.modified),
    }
}

/// `false` if an attribute of the person was lost.
fn copy_attributes(from: &OwnedFd, to: &OwnedFd) -> bool {
    let mut names = vec![0; 1024];
    let length = match with_room(&mut names, |room| flistxattr(from, room)) {
        Ok(length) => length,
        Err(Errno::OPNOTSUPP | Errno::NOSYS | Errno::BADF) => return true,
        Err(_) => return false,
    };
    let mut complete = true;
    let mut value = Vec::new();
    for name in names[..length].split(|&byte| byte == 0) {
        if name.is_empty() || belongs_to_the_place(name) {
            continue;
        }
        value.resize(value.len().max(256), 0);
        let copied = with_room(&mut value, |room| fgetxattr(from, name, room))
            .and_then(|length| fsetxattr(to, name, &value[..length], XattrFlags::empty()));
        // What the system keeps for itself often cannot be set and is no loss for a person.
        let matters = name.starts_with(b"user.")
            || name.starts_with(b"system.posix_acl")
            || cfg!(target_vendor = "apple");
        complete &= copied.is_ok() || !matters;
    }
    complete
}

/// Labels that say where a file is, not what it is. A copy gets those of its new place.
fn belongs_to_the_place(name: &[u8]) -> bool {
    matches!(
        name,
        b"security.selinux" | b"security.ima" | b"security.evm"
    )
}

/// Calls again with more room as long as there is too little.
fn with_room(
    buffer: &mut Vec<u8>,
    mut read: impl FnMut(&mut [u8]) -> Result<usize>,
) -> Result<usize> {
    loop {
        match read(buffer) {
            Err(Errno::RANGE) if buffer.len() < 1 << 24 => buffer.resize(buffer.len() * 4, 0),
            other => return other,
        }
    }
}

/// The same for a link, which has only an owner and dates.
pub fn copy_link_details(folder: impl AsFd, name: &OsStr, source: &Info) -> bool {
    let folder = folder.as_fd();
    let flags = AtFlags::SYMLINK_NOFOLLOW;
    if sys::info_at(folder, name).is_ok_and(|now| now.owner != source.owner) {
        let owner = Some(Uid::from_raw(source.owner));
        let _ = chownat(
            folder,
            name,
            owner,
            Some(Gid::from_raw(source.group)),
            flags,
        );
    }
    utimensat(folder, name, &times(source), flags).is_ok()
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs::{self, File};
    use std::os::unix::fs::MetadataExt;
    use tempfile::tempdir;

    fn copy(from: &OwnedFd, to: &OwnedFd, by_system: bool) -> Vec<(u64, u64)> {
        let info = sys::info_of(from).unwrap();
        let mut contents = Contents::new(&info, 0, by_system);
        let (mut pace, mut buffer) = (Pace::default(), Vec::new());
        let mut steps = Vec::new();
        while let Some(step) = contents
            .step(from, to, &mut pace, 1 << 20, &mut buffer)
            .unwrap()
        {
            steps.push(step);
        }
        steps
    }

    #[test]
    fn copies_every_byte_with_and_without_the_help_of_the_system() {
        let temp = tempdir().unwrap();
        for size in [0, 1, 4096, (3 << 20) + 17] {
            for by_system in [false, true] {
                let data: Vec<u8> = (0..size).map(|n: usize| (n * 7 % 251) as u8).collect();
                fs::write(temp.path().join("from"), &data).unwrap();
                let from = File::open(temp.path().join("from")).unwrap().into();
                let to = File::create(temp.path().join("to")).unwrap().into();
                let steps = copy(&from, &to, by_system);
                assert_eq!(steps.iter().map(|step| step.1).sum::<u64>(), size as u64);
                assert!(fs::read(temp.path().join("to")).unwrap() == data);
            }
        }
    }

    #[test]
    fn holes_stay_holes() {
        let temp = tempdir().unwrap();
        let source = File::create_new(temp.path().join("from")).unwrap();
        let size = 64 << 20;
        source.set_len(size).unwrap();
        std::os::unix::fs::FileExt::write_all_at(&source, b"middle", 10 << 20).unwrap();
        let from = File::open(temp.path().join("from")).unwrap().into();
        let to = File::create(temp.path().join("to")).unwrap().into();
        let steps = copy(&from, &to, true);
        assert!(steps.iter().map(|step| step.1).sum::<u64>() < 4 << 20);
        let copy = fs::metadata(temp.path().join("to")).unwrap();
        assert_eq!(copy.len(), size);
        assert!(copy.blocks() * 512 < 4 << 20);
        assert!(
            fs::read(temp.path().join("from")).unwrap()
                == fs::read(temp.path().join("to")).unwrap()
        );
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn a_file_that_hides_its_size_is_read_to_its_end() {
        let temp = tempdir().unwrap();
        let from = File::open("/proc/self/status").unwrap().into();
        let to = File::create(temp.path().join("to")).unwrap().into();
        copy(&from, &to, true);
        let text = fs::read_to_string(temp.path().join("to")).unwrap();
        assert!(text.starts_with("Name:") && text.ends_with('\n'));
    }

    #[test]
    fn a_slow_disk_gets_smaller_steps() {
        let mut pace = Pace::default();
        for _ in 0..10 {
            pace.took(pace.step, Duration::from_millis(1));
        }
        assert_eq!(pace.step, LARGEST_STEP);
        for _ in 0..10 {
            pace.took(pace.step, Duration::from_millis(500));
        }
        assert_eq!(pace.step, SMALLEST_STEP);
    }
}
