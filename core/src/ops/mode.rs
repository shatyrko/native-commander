//! Changing who may do what with files and folders.

use std::collections::HashSet;
use std::ffi::OsStr;
use std::os::fd::{AsFd, OwnedFd};
use std::path::{Path, PathBuf};
use std::sync::atomic::Ordering::Relaxed;

use rustix::io::Errno;

use super::delete::{SMALL, disks_of};
use super::job::{Again, Halt, Worker};
use super::journal::{Fact, Record};
use super::sys::{self, Info, Item};
use super::tree::{Depth, OUTSIDE, OpenFolders, SourceWay, Tree, parent_of, split};
use super::types::{Failure, FailureKind, ModeChange, ModeSummary};
use crate::entry::Kind;

/// To list a folder and to enter it.
const OPEN: u32 = 0o500;

impl ModeChange {
    /// What becomes of a mode. `is_inner`: it is not one of those that a person selected, but something in it.
    fn of(&self, mode: u32, is_folder: bool, is_inner: bool) -> u32 {
        // Whoever opens a folder for others does not mean to make programs out of all the texts in it.
        let touched = if is_inner && !is_folder {
            0o666
        } else {
            0o7777
        };
        (mode & !(self.take & touched)) | (self.give & touched)
    }
}

/// What the permissions of these files and folders have in common. Links are only counted: they have no
/// permissions of their own.
pub fn summary_of_modes(paths: &[PathBuf]) -> ModeSummary {
    let mut summary = ModeSummary {
        all: 0o7777,
        ..ModeSummary::default()
    };
    let me = rustix::process::geteuid();
    for path in paths {
        let info = split(path)
            .ok_or(Errno::INVAL)
            .and_then(|(folder, name)| sys::info_at(sys::open_folder(folder)?, name));
        let Ok(info) = info else {
            summary.unknown += 1;
            continue;
        };
        match info.kind {
            Kind::Symlink => {
                summary.links += 1;
                continue;
            }
            Kind::Folder => summary.folders += 1,
            _ => summary.files += 1,
        }
        summary.all &= info.mode;
        summary.any |= info.mode;
        if !me.is_root() && me.as_raw() != info.owner {
            summary.foreign += 1;
        }
    }
    if summary.files + summary.folders == 0 {
        summary.all = 0;
    }
    summary
}

/// Changes the permissions of one thing and writes it down.
pub fn set_mode(
    worker: &mut Worker,
    folder: &OwnedFd,
    path: &Path,
    name: &OsStr,
    info: &Info,
    mode: u32,
) -> Result<(), Failure> {
    let fact = |after| Fact::Mode {
        path: path.to_owned(),
        inode: info.item.inode,
        before: info.mode,
        after,
    };
    let number = worker.fact(&fact(mode));
    let result =
        sys::change_mode(folder, name, info, mode).and_then(|()| sys::info_at(folder, name));
    let now = match result {
        Ok(now) => now.mode,
        Err(error) => {
            worker.void_after(number, path, error);
            return Err(Failure::system(path, error));
        }
    };
    if now == mode {
        return Ok(());
    }
    // Some file systems have no permissions and say nothing about it. And the system does not let everybody
    // give the special ones.
    worker.void(number);
    if now != info.mode {
        worker.fact(&fact(now));
    }
    let reason = if now == info.mode {
        "this file system does not keep permissions"
    } else {
        "the system has allowed only a part of it"
    };
    Err(Failure::because(path, FailureKind::NotPossible, reason))
}

/// Changes the permissions of everything that was selected, and of what is in the folders if the person wants
/// it. `known` is what the items were when the person decided, and `closed` are folders that an earlier run has
/// locked after it was done with them.
///
/// A second run only does what the first one has left, because what is right already is not touched.
pub fn change(
    worker: &mut Worker,
    sources: &[PathBuf],
    change: ModeChange,
    known: &[Option<Item>],
    closed: HashSet<PathBuf>,
) -> Result<(), Halt> {
    let mut work = Work {
        worker,
        change,
        closed,
        failed: Vec::new(),
    };
    let result = work.run(sources, known);
    let failed = work.failed;
    if !failed.is_empty() {
        let mut again: Vec<PathBuf> = failed.into_iter().map(|top| sources[top].clone()).collect();
        again.dedup();
        worker.job.try_again_with(Again::Mode(again, change));
    }
    result
}

/// Folders that an interrupted job has locked. That comes last, so everything in them is done.
pub fn closed_by(record: &Record) -> HashSet<PathBuf> {
    let facts = record.facts.iter().flatten();
    facts
        .filter_map(|fact| match fact {
            Fact::Mode {
                path,
                before,
                after,
                ..
            } if before & !after & OPEN != 0 => Some(path.clone()),
            _ => None,
        })
        .collect()
}

/// A selected item as it is now.
struct There {
    folder: OwnedFd,
    info: Info,
    stable_ids: bool,
}

struct Work<'a> {
    worker: &'a mut Worker,
    change: ModeChange,
    closed: HashSet<PathBuf>,
    /// Selected items that did not work completely.
    failed: Vec<usize>,
}

/// A folder with everything in it.
struct Inside<'a> {
    /// Which of the selected items it is.
    top: usize,
    tree: &'a Tree,
    way: SourceWay<'a>,
    folders: OpenFolders,
}

/// What became of one thing in a folder.
#[derive(Clone, Copy, PartialEq, Eq)]
enum Turn {
    Over,
    /// Nobody can look into this folder any more afterwards, so what is in it comes first.
    Later,
    /// Somebody has deleted it meanwhile.
    Gone,
}

impl Work<'_> {
    fn run(&mut self, sources: &[PathBuf], known: &[Option<Item>]) -> Result<(), Halt> {
        let job = self.worker.job.clone();
        // What is in another selected folder gets its turn there.
        let selected: HashSet<&Path> = sources.iter().map(PathBuf::as_path).collect();
        let is_inner = |path: &Path| {
            let mut above = path.ancestors().skip(1);
            self.change.inside && above.any(|above| selected.contains(above))
        };
        let tops: Vec<usize> = (0..sources.len())
            .filter(|&top| !is_inner(&sources[top]))
            .collect();
        job.files.total.store(tops.len() as u64, Relaxed);
        for top in tops {
            self.worker.check()?;
            let path = &sources[top];
            job.set_current(Some(path.clone()));
            let found = match self.look(path, known.get(top).copied().flatten()) {
                Ok(found) => found,
                Err(failure) => {
                    self.settle(top, Err(failure));
                    continue;
                }
            };
            if found.info.kind == Kind::Symlink {
                // It has no permissions of its own, and nobody means the file it leads to.
                job.files.skipped.fetch_add(1, Relaxed);
            } else if self.change.inside && found.info.is_folder() {
                self.folder(top, path, &found)?;
            } else {
                let name = path.file_name().unwrap_or_default();
                let result = self.one(&found.folder, path, name, &found.info, false);
                self.settle(top, result);
            }
        }
        Ok(())
    }

    /// Opens the folder of a selected item and looks whether it is still the same.
    fn look(&mut self, path: &Path, known: Option<Item>) -> Result<There, Failure> {
        let failed = |error| Failure::system(path, error);
        let (folder_path, name) = split(path).ok_or_else(|| failed(Errno::INVAL))?;
        let folder = self.worker.open_folder(folder_path).map_err(failed)?;
        let volume = self.worker.shared.volumes.of(folder.as_fd(), folder_path);
        self.worker.needs(std::iter::once(&volume));
        let info = sys::info_at(&folder, name).map_err(failed)?;
        if volume.stable_ids && known.is_some_and(|known| known.inode != info.item.inode) {
            return Err(Failure::because(
                path,
                FailureKind::Changed,
                "something else has this name now",
            ));
        }
        Ok(There {
            folder,
            info,
            stable_ids: volume.stable_ids,
        })
    }

    fn one(
        &mut self,
        folder: &OwnedFd,
        path: &Path,
        name: &OsStr,
        info: &Info,
        is_inner: bool,
    ) -> Result<(), Failure> {
        let mode = self.change.of(info.mode, info.is_folder(), is_inner);
        if mode == info.mode {
            return Ok(());
        }
        set_mode(self.worker, folder, path, name, info, mode)
    }

    fn settle(&mut self, top: usize, result: Result<(), Failure>) {
        let job = &self.worker.job;
        match result {
            Ok(()) => {
                job.files.done.fetch_add(1, Relaxed);
                job.moved_on();
            }
            Err(failure) => {
                if self.worker.went_away(&failure) {
                    // The next `check` ends this, and it goes on later.
                    return;
                }
                let job = &self.worker.job;
                job.files.failed.fetch_add(1, Relaxed);
                job.fail(failure, top);
                self.failed.push(top);
            }
        }
    }

    /// A folder with everything in it.
    ///
    /// Folders that become easier to open come before what is in them, and those that become harder to open
    /// after it. An undo goes through the same list backwards, and finds every door open too.
    fn folder(&mut self, top: usize, path: &Path, found: &There) -> Result<(), Halt> {
        let job = self.worker.job.clone();
        let sources = [path.to_owned()];
        // Another disk may be attached somewhere inside. Nobody means that one, unless it was selected itself.
        let is_disk = sys::open_folder_at(&found.folder, path.file_name().unwrap_or_default())
            .is_ok_and(|open| sys::is_attached(&open));
        let depth = if is_disk { Depth::All } else { Depth::OneDisk };
        let mut opened = HashSet::new();
        let tree = loop {
            let tree = Tree::read(&sources, depth, &mut |_| job.halt().is_none());
            let tree = tree.ok_or_else(|| job.halt().unwrap_or(Halt::Cancelled))?;
            let locked = self.locked(&tree, &opened);
            if locked.is_empty() {
                break tree;
            }
            for path in locked {
                self.worker.check()?;
                let name = path.file_name().unwrap_or_default();
                let result = self
                    .look(&path, None)
                    .and_then(|found| self.one(&found.folder, &path, name, &found.info, false));
                if let Err(failure) = result {
                    // Its own turn will say so, unless it is only the disk that is not there.
                    self.worker.went_away(&failure);
                }
                opened.insert(path);
            }
        };
        let count = u64::from(tree.len());
        job.files.total.fetch_add(count - 1, Relaxed);
        if count >= SMALL {
            let disks = disks_of(self.worker, &sources);
            self.worker.use_disks(disks)?;
        }
        let mut inside = Inside {
            top,
            tree: &tree,
            way: SourceWay {
                tree: &tree,
                stable_ids: &[found.stable_ids],
            },
            folders: OpenFolders::default(),
        };
        let mut later = Vec::new();
        let mut node = 0;
        while node < tree.len() {
            self.worker.check()?;
            let turn = self.node(&mut inside, node, false);
            if turn == Turn::Later {
                later.push(node);
            }
            node = match turn {
                Turn::Gone => tree.node(node).end,
                _ => node + 1,
            };
        }
        for node in later.into_iter().rev() {
            self.worker.check()?;
            self.node(&mut inside, node, true);
        }
        Ok(())
    }

    /// Folders that nobody could look into, although the change will allow it. There may be more of them inside.
    fn locked(&self, tree: &Tree, opened: &HashSet<PathBuf>) -> Vec<PathBuf> {
        if self.change.give & OPEN == 0 {
            return Vec::new();
        }
        let mut locked = Vec::new();
        for node in 0..tree.len() {
            let found = tree.node(node);
            // A file that nobody can read can still get other permissions.
            if found.trouble() != Some(Errno::ACCESS) || found.kind == Kind::File {
                continue;
            }
            // Of a folder that may be listed but not entered, only the names are known.
            let folder = match found.parent {
                parent if !found.is_folder() && parent != OUTSIDE => parent,
                _ => node,
            };
            let path = tree.path(folder);
            if !opened.contains(&path) && locked.last() != Some(&path) {
                locked.push(path);
            }
        }
        locked
    }

    /// `is_last`: everything in it is done.
    fn node(&mut self, inside: &mut Inside<'_>, node: u32, is_last: bool) -> Turn {
        let (tree, found) = (inside.tree, inside.tree.node(node));
        let (path, name) = (tree.path(node), tree.name(node));
        let job = self.worker.job.clone();
        if node % 64 == 0 {
            job.set_current(Some(path.clone()));
        }
        let is_inner = found.parent != OUTSIDE;
        if is_inner && found.is_folder() && found.trouble() == Some(Errno::BUSY) {
            // Another disk.
            job.files.skipped.fetch_add(1, Relaxed);
            return Turn::Over;
        }
        let key = parent_of(tree, node);
        let folder = match inside.folders.get(tree, key, &inside.way) {
            Ok(folder) => folder,
            Err(error) => {
                self.settle(inside.top, Err(Failure::system(path, error)));
                return Turn::Over;
            }
        };
        let result = match sys::info_at(&*folder, name) {
            Err(Errno::NOENT) if is_inner => {
                let gone = u64::from(found.end - node);
                job.files.done.fetch_add(gone, Relaxed);
                return Turn::Gone;
            }
            Err(error) => Err(Failure::system(&path, error)),
            Ok(info) if info.kind == Kind::Symlink => Ok(()),
            Ok(info) => {
                let mode = self.change.of(info.mode, info.is_folder(), is_inner);
                if !is_last && info.is_folder() && info.mode & !mode & OPEN != 0 {
                    return Turn::Later;
                }
                self.one(&folder, &path, name, &info, is_inner)
            }
        };
        // If nobody can look into a folder, there is more in it than what was changed. Of a file, trouble only
        // says that its contents cannot be read.
        let is_done = found.kind == Kind::File || self.closed.contains(&path);
        let trouble = found.trouble().filter(|_| !is_done);
        let result = match trouble {
            Some(error) => result.and(Err(Failure::system(&path, error))),
            None => result,
        };
        self.settle(inside.top, result);
        Turn::Over
    }
}
