//! Taking files out of an archive.
//!
//! An archive has its own order, and most formats can only be read from the start to the end. So everything
//! that is wanted first comes into one folder with an unfinished name at the destination, under plain numbers
//! and without anybody else seeing it. From there each file gets its place like a finished copy, which only
//! takes a new name. All questions, the journal and the undo are the same as for a copy.

use std::collections::{BTreeMap, HashMap};
use std::ffi::OsString;
use std::os::fd::{AsFd, OwnedFd};
use std::path::Path;
use std::rc::Rc;
use std::sync::Arc;
use std::sync::atomic::Ordering::Relaxed;

use rustix::fs::{AtFlags, Timespec, Timestamps, fchmod, ftruncate, futimens, linkat};
use rustix::io::{Errno, pwrite};

use super::super::delete::remove_tree;
use super::super::job::{Halt, Outcome};
use super::super::plan::{open_file, same_bytes};
use super::super::sys::{self, Info};
use super::super::tree::OUTSIDE;
use super::super::types::{Answer, Failure, FailureKind, TransferKind};
use super::{Place, Step, Stop, Transfer};
use crate::archive::{self, Index, Reader, Trouble};
use crate::entry::{Kind, Timestamp};

/// After so many bytes, the disk gets time to store them. Otherwise the memory would fill up, and the end of
/// the job would take long without any sign of progress.
const LET_LAND: u64 = 32 << 20;

/// How often an archive with damaged places is read again from its start.
const MOST_STARTS: u32 = 50;

/// How many entries with bad names are listed one by one.
const MOST_REFUSED: usize = 100;

/// What came out of archives and has no place yet.
#[derive(Default)]
pub struct Unpacked {
    /// By destination: a folder with an unfinished name, in the folder of the destination.
    folders: HashMap<usize, Waiting>,
    /// Files that did not come out, and why.
    failed: HashMap<u32, Failure>,
    /// Permissions that new files do not get here.
    mask: u32,
}

struct Waiting {
    destination: Rc<OwnedFd>,
    name: OsString,
    folder: Rc<OwnedFd>,
}

/// The name of a file while it waits.
fn number(node: u32) -> OsString {
    OsString::from(node.to_string())
}

/// Gives a file or a folder the time that the archive knows for it.
fn set_time(file: impl AsFd, modified: Option<Timestamp>) -> bool {
    let Some(modified) = modified else {
        return true;
    };
    let modified = Timespec {
        tv_sec: modified.seconds,
        tv_nsec: modified.nanos.into(),
    };
    let times = Timestamps {
        last_access: modified,
        last_modification: modified,
    };
    futimens(file, &times).is_ok()
}

impl Transfer<'_> {
    /// Brings everything that is wanted out of all archives among the sources.
    pub(super) fn unpack_archives(&mut self) -> Result<(), Halt> {
        let tree = self.tree.clone();
        let mut archives: Vec<(Arc<Index>, Vec<usize>)> = Vec::new();
        for top in 0..tree.tops().len() {
            if let Some(Ok(index)) = tree.packed(top) {
                match archives
                    .iter_mut()
                    .find(|(known, _)| Arc::ptr_eq(known, index))
                {
                    Some((_, tops)) => tops.push(top),
                    None => archives.push((index.clone(), vec![top])),
                }
            }
        }
        for (index, tops) in archives {
            let mut wanted: BTreeMap<u32, Vec<u32>> = BTreeMap::new();
            for top in tops {
                self.want(&index, top, &mut wanted);
            }
            if !wanted.is_empty() {
                self.unpack(&index, wanted)?;
            }
        }
        Ok(())
    }

    /// Collects the files of a source that a person has not left out, by their place in the archive.
    fn want(&mut self, index: &Arc<Index>, top: usize, wanted: &mut BTreeMap<u32, Vec<u32>>) {
        let tree = self.tree.clone();
        let has_password = archive::password(&index.path).is_some();
        let mut node = tree.tops()[top];
        let end = tree.node(node).end;
        while node < end {
            // A copy that the disk may have lost is there already, but it has to be compared.
            let is_doubtful = !self.options.doubtful.is_empty()
                && self.options.doubtful.contains(&self.target_path(node));
            let is_left_out = !is_doubtful
                && (self.comparison.blocked.contains_key(&node)
                    || matches!(self.choices.get(&node), Some((Some(Answer::Skip), _))));
            if is_left_out {
                node = tree.node(node).end;
                continue;
            }
            if let Some((index, id)) = tree.packed_node(node) {
                let packed = index.node(id);
                match packed.entry {
                    Some(_) if packed.is_locked && !has_password => {
                        let failure = Failure::archive(tree.path(node), &Trouble::Locked);
                        self.unpacked.failed.insert(node, failure);
                    }
                    Some(entry) if packed.kind == Kind::File => {
                        wanted.entry(entry).or_default().push(node);
                    }
                    _ => {}
                }
            }
            node += 1;
        }
    }

    /// Reads an archive once and writes what is wanted. After a damaged place, the library often refuses to
    /// go on, although the next files may be fine. Then this starts again and goes past it.
    fn unpack(
        &mut self,
        index: &Arc<Index>,
        mut wanted: BTreeMap<u32, Vec<u32>>,
    ) -> Result<(), Halt> {
        let job = self.worker.job.clone();
        let mut starts = 0;
        // The entry that the last attempt ended with.
        let mut last = None;
        loop {
            let mut entry = 0;
            let trouble = match self.unpack_from(index, &mut wanted, &mut entry) {
                Ok(()) => return Ok(()),
                Err(Ending::Halt(halt)) => return Err(halt),
                Err(Ending::Archive(Trouble::Stopped)) => {
                    return Err(job.halt().unwrap_or(Halt::Cancelled));
                }
                Err(Ending::Archive(trouble)) => trouble,
            };
            starts += 1;
            let is_further = last.is_none_or(|last| entry > last);
            last = Some(entry);
            if matches!(trouble, Trouble::Damaged(_)) && is_further && starts < MOST_STARTS {
                continue;
            }
            // Nothing after this place can be read.
            for node in wanted.into_values().flatten() {
                let failure = Failure::archive(self.tree.path(node), &trouble);
                self.unpacked.failed.insert(node, failure);
            }
            return Ok(());
        }
    }

    /// Goes through the archive until nothing is wanted any more. `entry` says how far it came.
    fn unpack_from(
        &mut self,
        index: &Arc<Index>,
        wanted: &mut BTreeMap<u32, Vec<u32>>,
        entry: &mut u32,
    ) -> Result<(), Ending> {
        if !index.is_current() {
            return Err(Trouble::Changed.into());
        }
        let password = archive::password(&index.path);
        let job = self.worker.job.clone();
        let go_on: &mut archive::GoOn<'_> = &mut |_| job.halt().is_none();
        let mut reader = Reader::open(&index.parts, index.is_one_file, password.as_deref(), go_on)?;
        while !wanted.is_empty() {
            let Some(_) = reader.next()? else {
                return Err(Trouble::Changed.into());
            };
            if let Some(nodes) = wanted.remove(entry) {
                self.unpack_entry(index, &mut reader, &nodes)?;
            }
            *entry += 1;
        }
        Ok(())
    }

    /// Writes one entry. More than one node wants it if the archive has several names for one file.
    fn unpack_entry(
        &mut self,
        index: &Arc<Index>,
        reader: &mut Reader<'_>,
        nodes: &[u32],
    ) -> Result<(), Ending> {
        let mut first: Option<(u32, Rc<OwnedFd>)> = None;
        for &node in nodes {
            let result = match &first {
                None => self.write_out(index, reader, node),
                Some((first, folder)) => self.write_again(*first, folder, node),
            };
            match result {
                Ok(folder) => {
                    first.get_or_insert((node, folder));
                }
                Err(Written::Ending(ending)) => {
                    self.forget_bytes(node);
                    // Everything that cannot be read any more fails for the same reason.
                    if let Ending::Archive(trouble) = &ending {
                        let failure = Failure::archive(self.tree.path(node), trouble);
                        self.unpacked.failed.insert(node, failure);
                        if matches!(
                            trouble,
                            Trouble::Damaged(_) | Trouble::WrongPassword | Trouble::Locked
                        ) {
                            // The next entries may still be fine.
                            return Ok(());
                        }
                    }
                    return Err(ending);
                }
                Err(Written::Failed(failure)) => {
                    self.forget_bytes(node);
                    let is_full = failure.os_code == Errno::NOSPC.raw_os_error()
                        || failure.os_code == Errno::DQUOT.raw_os_error();
                    self.unpacked.failed.insert(node, failure.clone());
                    if is_full {
                        return Err(Ending::Archive(Trouble::from(Errno::NOSPC)));
                    }
                }
            }
        }
        Ok(())
    }

    /// Writes the contents of the entry that the reader is at.
    fn write_out(
        &mut self,
        index: &Arc<Index>,
        reader: &mut Reader<'_>,
        node: u32,
    ) -> Result<Rc<OwnedFd>, Written> {
        let tree = self.tree.clone();
        let failed = |error| Written::Failed(Failure::system(tree.path(node), error));
        let folder = self.waiting_folder(node).map_err(failed)?;
        let name = number(node);
        let file = sys::create_file(&*folder, &name, 0o600).map_err(failed)?;
        self.view.current.store(node, Relaxed);
        let result = self.fill_from(index, reader, node, &file);
        if result.is_err() {
            let _ = sys::remove_file(&*folder, &name);
        }
        result.map(|()| folder)
    }

    fn fill_from(
        &mut self,
        index: &Arc<Index>,
        reader: &mut Reader<'_>,
        node: u32,
        file: &OwnedFd,
    ) -> Result<(), Written> {
        let tree = self.tree.clone();
        let failed = |error| Written::Failed(Failure::system(tree.path(node), error));
        // What the archive says about the size, until there turns out to be more.
        let mut counted = tree.node(node).size;
        let (mut end, mut landed, mut added) = (0, 0, 0);
        while let Some((offset, bytes)) = reader.block().map_err(Written::trouble)? {
            let mut at = offset;
            let mut left = bytes;
            while !left.is_empty() {
                match pwrite(file, left, at) {
                    Ok(0) => return Err(failed(Errno::IO)),
                    Ok(written) => {
                        at += written as u64;
                        left = &left[written..];
                    }
                    Err(Errno::INTR) => {}
                    Err(error) => return Err(failed(error)),
                }
            }
            end = end.max(at);
            if end > counted {
                self.correct_total(counted, end);
                counted = end;
            }
            // Holes count when the data after them has come.
            self.add_bytes(node, end - added);
            added = end;
            if end - landed >= LET_LAND {
                sys::wait_until_written(file, landed, end - landed).map_err(failed)?;
                landed = end;
            }
            self.worker.job.moved_on();
            self.worker.check_part().map_err(Written::halt)?;
        }
        let (_, id) = tree.packed_node(node).ok_or_else(|| failed(Errno::NOENT))?;
        let packed = index.node(id);
        let size = packed.size.unwrap_or(end);
        if size != end {
            // A hole at the end, or fewer bytes than the archive has promised.
            ftruncate(file, size.max(end)).map_err(failed)?;
            self.add_bytes(node, size.max(end) - added);
        }
        archive::came_from(&index.path, file);
        let mode = if packed.mode == 0 {
            0o644
        } else {
            packed.mode & 0o777
        };
        let mode = sys::mode_bits((mode & !self.unpacked.mask) | 0o400);
        if fchmod(file, mode).is_err() | !set_time(file, packed.modified) {
            self.details_lost(node);
        }
        Ok(())
    }

    /// Another name for a file that has just come out.
    fn write_again(
        &mut self,
        first: u32,
        there: &Rc<OwnedFd>,
        node: u32,
    ) -> Result<Rc<OwnedFd>, Written> {
        let tree = self.tree.clone();
        let failed = |error| Written::Failed(Failure::system(tree.path(node), error));
        let folder = self.waiting_folder(node).map_err(failed)?;
        let (old, new) = (number(first), number(node));
        if linkat(&**there, &old, &*folder, &new, AtFlags::empty()).is_err() {
            // This file system knows no second names.
            let from = sys::open_to_read(&**there, &old).map_err(failed)?;
            let to = sys::create_file(&*folder, &new, 0o600).map_err(failed)?;
            let info = sys::info_of(&from).map_err(failed)?;
            let mut contents = super::Contents::new(&info, 0, true);
            let mut pace = super::Pace::default();
            let mut buffer = Vec::new();
            while contents
                .step(&from, &to, &mut pace, 8 << 20, &mut buffer)
                .map_err(failed)?
                .is_some()
            {
                self.worker.check().map_err(Written::halt)?;
            }
            super::copy_details(&from, &to, &info);
        }
        let known = tree.node(node).size;
        let size = sys::info_at(&*folder, &new).map_err(failed)?.item.size;
        self.correct_total(known, size);
        self.add_bytes(node, size);
        Ok(folder)
    }

    /// The folder in which the files for one destination wait.
    fn waiting_folder(&mut self, node: u32) -> sys::Result<Rc<OwnedFd>> {
        let top = self.top(node);
        let place = self.comparison.destination_of[top];
        if let Some(waiting) = self.unpacked.folders.get(&place) {
            return Ok(waiting.folder.clone());
        }
        let destination = Rc::new(self.worker.open_folder(&self.view.goals[top].folder)?);
        if self.known_places.insert(Place::Destination(place)) {
            if let Some(journal) = &mut self.worker.journal {
                journal.works_in(&self.view.goals[top].folder);
            }
        }
        let name = self.worker.unfinished_name();
        sys::create_folder(&*destination, &name, 0o700)?;
        let folder = Rc::new(sys::open_folder_at(&*destination, &name)?);
        self.unpacked.mask = sys::kept_from_others(&folder)?;
        self.unpacked.folders.insert(
            place,
            Waiting {
                destination,
                name,
                folder: folder.clone(),
            },
        );
        Ok(folder)
    }

    /// Why a file did not come out of its archive.
    pub(super) fn unpack_failure(&mut self, node: u32) -> Option<Failure> {
        if let Some(Err(trouble)) = self.tree.packed(self.top(node)) {
            return Some(Failure::archive(self.tree.path(node), trouble));
        }
        self.unpacked.failed.remove(&node)
    }

    /// Whether a node comes from an archive.
    pub(super) fn is_packed(&self, node: u32) -> bool {
        self.tree.packed_node(node).is_some()
    }

    /// Gives a file that waits an unfinished name in the folder where it belongs. `false` if that is on
    /// another disk, so that it has to be copied.
    pub(super) fn take_unpacked(
        &mut self,
        node: u32,
        folder: &OwnedFd,
        unfinished: &OsString,
    ) -> Step<bool> {
        let (waiting, name) = self.unpacked_file(node)?;
        match sys::rename_new(&*waiting, &name, folder, unfinished) {
            Ok(()) => Ok(true),
            Err(Errno::XDEV) => Ok(false),
            Err(error) => Err(self.target_failed(node, error)),
        }
    }

    /// Where a file waits.
    pub(super) fn unpacked_file(&self, node: u32) -> Step<(Rc<OwnedFd>, OsString)> {
        let place = self.comparison.destination_of[self.top(node)];
        match self.unpacked.folders.get(&place) {
            Some(waiting) => Ok((waiting.folder.clone(), number(node))),
            None => Err(self.source_failed(node, Errno::NOENT)),
        }
    }

    /// The folder that a source is really in: for something in an archive, the one with the archive.
    pub(super) fn real_folder(&mut self, node: u32) -> Step<Rc<OwnedFd>> {
        let Some((archive, _)) = self.tree.packed_node(node) else {
            return self.source_folder(node);
        };
        let folder = sys::open_folder(archive.path.parent().unwrap_or(Path::new("/")));
        folder
            .map(Rc::new)
            .map_err(|error| self.source_failed(node, error))
    }

    /// Whether an earlier copy has the same bytes as the file that waits.
    pub(super) fn is_like_unpacked(
        &self,
        node: u32,
        copy: &Path,
        go_on: &mut dyn FnMut() -> bool,
    ) -> sys::Result<bool> {
        let (folder, name) = self.unpacked_file(node).map_err(|_| Errno::NOENT)?;
        let waiting = sys::open_to_read(&*folder, &name)?;
        same_bytes(&waiting, &open_file(copy)?, go_on)
    }

    /// What the archive says about a node.
    pub(super) fn packed_info(&self, node: u32) -> Option<Info> {
        let (index, id) = self.tree.packed_node(node)?;
        Some(super::super::tree::info_of_packed(index, id))
    }

    /// Permissions and time of a folder from an archive. A person can always use the new folder.
    pub(super) fn finish_unpacked_folder(&mut self, node: u32, to: &OwnedFd) -> bool {
        let Some((index, id)) = self.tree.packed_node(node) else {
            return true;
        };
        let packed = index.node(id);
        let mode = sys::mode_bits((packed.mode & 0o777 & !self.mask()) | 0o700);
        fchmod(to, mode).is_ok() & set_time(to, packed.modified)
    }

    /// Known only after something has come out. An archive can also have nothing but empty folders.
    fn mask(&self) -> u32 {
        if self.unpacked.folders.is_empty() {
            0o022
        } else {
            self.unpacked.mask
        }
    }

    /// Bytes of a file that came out for nothing do not count any more.
    pub(super) fn forget_bytes(&mut self, node: u32) {
        let end = self.tree.node(node).end;
        for node in node..end {
            let is_file = self.tree.node(node).kind == Kind::File;
            if is_file && self.view.outcome(node) != Some(Outcome::Done) {
                let bytes = self.view.take_back(node);
                self.worker.job.bytes.done.fetch_sub(bytes, Relaxed);
            }
        }
    }

    /// Entries whose names lead out of the archive. They are not even in the tree.
    pub(super) fn report_refused(&mut self) {
        if self.kind != TransferKind::Unpack {
            return;
        }
        let tree = self.tree.clone();
        for (top, &node) in tree.tops().iter().enumerate() {
            debug_assert_eq!(tree.node(node).parent, OUTSIDE);
            let Some((index, archive::ROOT)) = tree.packed_node(node) else {
                continue;
            };
            for name in index.refused.iter().take(MOST_REFUSED) {
                let failure = Failure::because(
                    index
                        .path
                        .join(Path::new(name).strip_prefix("/").unwrap_or(name.as_ref())),
                    FailureKind::NotPossible,
                    "its path leads out of the archive, so it was left out",
                );
                self.worker.job.fail(failure, top);
            }
        }
    }

    /// Removes the folders in which files have waited, with everything that nobody wanted.
    pub(super) fn remove_unpacked(&mut self) {
        for (_, waiting) in self.unpacked.folders.drain() {
            drop(waiting.folder);
            let _ = remove_tree(&waiting.destination, &waiting.name);
        }
    }
}

/// Why reading an archive ends early.
enum Ending {
    Halt(Halt),
    Archive(Trouble),
}

impl From<Trouble> for Ending {
    fn from(trouble: Trouble) -> Self {
        Self::Archive(trouble)
    }
}

/// Why one file did not come out.
enum Written {
    /// The archive or the person ends it.
    Ending(Ending),
    /// The disk does not want this file.
    Failed(Failure),
}

impl Written {
    fn trouble(trouble: Trouble) -> Self {
        Self::Ending(Ending::Archive(trouble))
    }

    fn halt(halt: Halt) -> Self {
        Self::Ending(Ending::Halt(halt))
    }
}

impl From<Failure> for Stop {
    fn from(failure: Failure) -> Self {
        Self::Fail(failure)
    }
}
