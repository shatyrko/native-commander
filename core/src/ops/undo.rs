//! Turning back what a job did, from the facts in its journal.
//!
//! The opposite of every fact is again a fact, written into the journal of the undo. So a redo is the
//! undo of an undo, and there is only one piece of code for both.
//!
//! Nothing is overwritten and nothing is deleted for good here, except folders and files that are
//! empty. What somebody has changed since stays, and the person hears about it.

use std::collections::{HashMap, HashSet};
use std::ffi::OsStr;
use std::os::fd::{AsFd, OwnedFd};
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::sync::atomic::Ordering::Relaxed;

use rustix::fs::{Timespec, Timestamps, fchmod, futimens};
use rustix::io::Errno;

use super::compare::{Goal, Order, compare};
use super::job::{Halt, Worker};
use super::journal::Fact;
use super::mode::set_mode;
use super::sys::{self, Info, Item, Result};
use super::transfer::{Options, Ours, Transfer, is_same};
use super::trash::Place;
use super::tree::{Depth, Found, Tree, split};
use super::types::{Failure, FailureKind, Manner, TransferKind};
use crate::entry::Timestamp;

/// Brings something back from the trash. Fails if the name is taken.
pub fn restore(worker: &Worker, place: &Place, folder: &OwnedFd, name: &OsStr) -> Result<()> {
    let (files, file) = split(&place.file).ok_or(Errno::INVAL)?;
    sys::rename_new(worker.open_folder(files)?, file, folder, name)?;
    if let Some((infos, info)) = split(&place.info) {
        // Without its file, a description only confuses.
        let _ = sys::open_folder(infos).and_then(|infos| sys::remove_file(infos, info));
    }
    Ok(())
}

/// What an interrupted or cancelled undo has already done, as seen from the facts it turns back.
#[derive(Debug, Default)]
pub struct Handled {
    done: HashSet<(Step, PathBuf)>,
    /// Files that were copied back to another disk, while the copy is perhaps still there.
    ours: HashMap<PathBuf, Ours>,
}

/// The opposites of facts, as far as they have to be told apart.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
enum Step {
    ToTrash,
    FromTrash,
    Back,
    FromOtherDisk,
    Swapped,
    FolderRemoved,
    FolderMade,
    FileRemoved,
    FileMade,
    /// With the permissions it has got.
    Mode(u32),
}

impl Handled {
    /// `facts` are those that the earlier tries have written.
    pub fn of(facts: &[Option<Fact>]) -> Self {
        let mut handled = Self::default();
        for fact in facts.iter().flatten() {
            let (step, path) = match fact {
                Fact::Trashed { from, .. } => (Step::ToTrash, from),
                Fact::Placed { path, item } => {
                    handled.ours.insert(path.clone(), Ours::File(*item));
                    (Step::FromTrash, path)
                }
                Fact::Moved { from, .. } => (Step::Back, from),
                Fact::SourceGone { from, .. } => (Step::FromOtherDisk, from),
                Fact::Swapped { b, .. } => (Step::Swapped, b),
                Fact::RemovedFolder { path, .. } => (Step::FolderRemoved, path),
                Fact::MadeFolder { path, .. } => (Step::FolderMade, path),
                Fact::RemovedFile { path, .. } => (Step::FileRemoved, path),
                Fact::MadeFile { path, .. } => (Step::FileMade, path),
                Fact::Mode { path, after, .. } => (Step::Mode(*after), path),
            };
            handled.done.insert((step, path.clone()));
        }
        handled
    }

    fn has(&self, step: Step, path: &Path) -> bool {
        self.done.contains(&(step, path.to_owned()))
    }

    /// Whether this fact has been turned back.
    fn covers(&self, fact: &Fact) -> bool {
        if self.done.is_empty() {
            return false;
        }
        let in_trash = |path: &Path| path.ancestors().any(|above| self.has(Step::ToTrash, above));
        match fact {
            Fact::Placed { path, .. } => self.has(Step::FromOtherDisk, path) || in_trash(path),
            Fact::SourceGone { to, .. } => self.has(Step::FromOtherDisk, to),
            Fact::Moved { to, .. } => self.has(Step::Back, to),
            Fact::Swapped { b, .. } => self.has(Step::Swapped, b),
            Fact::Trashed { from, .. } => self.has(Step::FromTrash, from),
            Fact::MadeFolder { path, .. } => self.has(Step::FolderRemoved, path) || in_trash(path),
            Fact::MadeFile { path, .. } => self.has(Step::FileRemoved, path),
            Fact::RemovedFolder { path, .. } => self.has(Step::FolderMade, path),
            Fact::RemovedFile { path, .. } => self.has(Step::FileMade, path),
            Fact::Mode { path, before, .. } => self.has(Step::Mode(*before), path),
        }
    }
}

/// Turns back all facts, except those that an earlier try has turned back.
pub fn undo(
    worker: &mut Worker,
    facts: Vec<Option<Fact>>,
    handled: Handled,
) -> std::result::Result<(), Halt> {
    let (done, facts): (Vec<Fact>, Vec<Fact>) = facts
        .into_iter()
        .flatten()
        .partition(|fact| handled.covers(fact));
    // Folders that an earlier try has made again still wait for their details.
    let folders = done.into_iter().filter_map(|fact| match fact {
        Fact::RemovedFolder {
            path,
            mode,
            modified,
        } => Some((path, mode, modified)),
        _ => None,
    });
    let gone: HashMap<PathBuf, PathBuf> = facts
        .iter()
        .filter_map(|fact| match fact {
            Fact::SourceGone { from, to } => Some((to.clone(), from.clone())),
            _ => None,
        })
        .collect();
    let steps = facts.len() - gone.len();
    worker.job.files.total.store(steps as u64, Relaxed);
    worker.job.set_counted();
    let mut work = Work {
        worker,
        failed: Vec::new(),
        folders: folders.collect(),
        ours: handled.ours,
    };
    let result = work.all_steps(&facts, &gone);
    work.finish_folders();
    result
}

struct Work<'a> {
    worker: &'a mut Worker,
    failed: Vec<PathBuf>,
    /// Folders that exist again, with their permissions and dates.
    folders: Vec<(PathBuf, u32, Timestamp)>,
    ours: HashMap<PathBuf, Ours>,
}

impl Work<'_> {
    fn done(&self, facts: u64) {
        self.worker.job.files.done.fetch_add(facts, Relaxed);
        self.worker.job.moved_on();
    }

    fn fail(&mut self, failure: Failure) {
        if self.worker.went_away(&failure) {
            // The next `check` ends this, and all of it goes on later.
            return;
        }
        self.worker.job.files.failed.fetch_add(1, Relaxed);
        self.failed.push(failure.path.clone());
        self.worker.job.fail(failure, 0);
    }

    fn settle(&mut self, result: std::result::Result<(), Failure>) {
        match result {
            Ok(()) => self.done(1),
            Err(failure) => self.fail(failure),
        }
    }

    /// Whether files keep their numbers in this folder.
    fn is_stable(&self, folder: &OwnedFd, path: &Path) -> bool {
        self.worker
            .shared
            .volumes
            .of(folder.as_fd(), path)
            .stable_ids
    }

    /// Opens the folder of a path and looks at what has the name now.
    fn look<'p>(&self, path: &'p Path) -> std::result::Result<There<'p>, Failure> {
        let failed = |error| Failure::system(path, error);
        let (folder_path, name) = split(path).ok_or_else(|| failed(Errno::INVAL))?;
        let folder = self
            .worker
            .open_folder(folder_path)
            .map_err(|error| match error {
                Errno::NOENT => Failure {
                    reason: "the folder it was in is not there any more".to_owned(),
                    ..failed(error)
                },
                error => failed(error),
            })?;
        let info = match sys::info_at(&folder, name) {
            Ok(info) => Some(info),
            Err(Errno::NOENT) => None,
            Err(error) => return Err(failed(error)),
        };
        Ok(There {
            stable_ids: self.is_stable(&folder, folder_path),
            path,
            folder,
            folder_path,
            name,
            info,
        })
    }

    // ---- The steps, in the only order that works for all kinds of jobs --------------------------

    fn all_steps(
        &mut self,
        facts: &[Fact],
        gone: &HashMap<PathBuf, PathBuf>,
    ) -> std::result::Result<(), Halt> {
        let made_room = self.make_room(facts, gone)?;
        self.make_folders_again(facts)?;
        self.move_back(facts)?;
        self.bring_back_from_other_disks(facts, gone)?;
        let in_trash = self.trash_copies(facts, gone, &made_room)?;
        self.remove_folders(facts, &in_trash)?;
        self.restore_from_trash(facts)?;
        self.empty_files(facts)?;
        self.change_modes_back(facts)
    }

    /// A redo of something that has replaced a file: the undo has first moved the new one away and then
    /// brought the old one back, so the old one has to go before the new one can come. Returns the
    /// places of these facts.
    fn make_room(
        &mut self,
        facts: &[Fact],
        gone: &HashMap<PathBuf, PathBuf>,
    ) -> std::result::Result<HashSet<usize>, Halt> {
        let mut left: HashSet<&Path> = HashSet::new();
        let mut made_room = HashSet::new();
        for (index, fact) in facts.iter().enumerate() {
            match fact {
                Fact::Moved { from, .. } | Fact::SourceGone { from, .. } => {
                    left.insert(from);
                }
                Fact::RemovedFolder { path, .. } => {
                    left.insert(path);
                }
                Fact::Placed { path, item }
                    if left.contains(path.as_path()) && !gone.contains_key(path) =>
                {
                    self.worker.check()?;
                    let result = self.trash_copy(path, item);
                    self.settle(result);
                    made_room.insert(index);
                }
                _ => {}
            }
        }
        Ok(made_room)
    }

    fn trash_copy(&mut self, path: &Path, item: &Item) -> std::result::Result<(), Failure> {
        let found = self.look(path)?;
        found.unchanged(item)?;
        self.worker
            .put_in_trash(&found.folder, found.folder_path, found.name)
            .map(|_| ())
    }

    /// Folders that were removed when they had become empty. What comes back needs them.
    fn make_folders_again(&mut self, facts: &[Fact]) -> std::result::Result<(), Halt> {
        for fact in facts.iter().rev() {
            let Fact::RemovedFolder {
                path,
                mode,
                modified,
            } = fact
            else {
                continue;
            };
            self.worker.check()?;
            let result = (|| {
                let found = self.look(path)?;
                let made = self
                    .worker
                    .create_folder(&found.folder, path, found.name, mode | 0o700);
                match (made, &found.info) {
                    // Somebody has made it again, which is just as good.
                    (Err(Errno::EXIST), Some(info)) if info.is_folder() => return Ok(()),
                    (made, _) => made.map_err(|error| Failure::system(path, error))?,
                };
                self.folders.push((path.clone(), *mode, *modified));
                Ok(())
            })();
            self.settle(result);
        }
        Ok(())
    }

    /// Everything that was renamed, the last one first, because names may have been used twice.
    fn move_back(&mut self, facts: &[Fact]) -> std::result::Result<(), Halt> {
        for fact in facts.iter().rev() {
            self.worker.check()?;
            let result = match fact {
                Fact::Moved { from, to, item } => self.move_one_back(from, to, item),
                Fact::Swapped {
                    a,
                    b,
                    inode_a,
                    inode_b,
                } => self.swap_back(a, b, *inode_a, *inode_b),
                _ => continue,
            };
            if let (Ok(()), Fact::Moved { from, .. }) = (&result, fact) {
                self.show(from);
            }
            self.settle(result);
        }
        Ok(())
    }

    fn move_one_back(
        &mut self,
        from: &Path,
        to: &Path,
        item: &Item,
    ) -> std::result::Result<(), Failure> {
        let now = self.look(to)?;
        let info = now.the_same_file(item)?;
        let back = self.look(from)?;
        let fact = Fact::Moved {
            from: to.to_owned(),
            to: from.to_owned(),
            item: info.item,
        };
        let there = (&back.folder, back.name);
        match self
            .worker
            .rename_new(&fact, (&now.folder, now.name), there)
        {
            Err(Errno::EXIST)
                if now.folder_path == back.folder_path
                    && super::compare::is_only_another_case(&now.folder, now.name, back.name) =>
            {
                super::rename::change_case(
                    self.worker,
                    &now.folder,
                    now.folder_path,
                    now.name,
                    back.name,
                )
            }
            other => other.map(|_| ()),
        }
        .map_err(|error| Failure::system(from, error))
    }

    fn swap_back(
        &mut self,
        a: &Path,
        b: &Path,
        inode_a: u64,
        inode_b: u64,
    ) -> std::result::Result<(), Failure> {
        let (at_a, at_b) = (self.look(a)?, self.look(b)?);
        let right = |found: &There<'_>, inode: u64| {
            let info = found.info.as_ref();
            info.is_some_and(|info| info.item.inode == inode || !found.stable_ids)
        };
        if !right(&at_a, inode_a) || !right(&at_b, inode_b) {
            return Err(changed(a));
        }
        let fact = self.worker.fact(&Fact::Swapped {
            a: a.to_owned(),
            b: b.to_owned(),
            inode_a: inode_b,
            inode_b: inode_a,
        });
        match sys::exchange(&at_a.folder, at_a.name, &at_b.folder, at_b.name) {
            Ok(true) => Ok(()),
            other => {
                let error = other.err().unwrap_or(Errno::OPNOTSUPP);
                self.worker.void_after(fact, a, error);
                Err(Failure::system(a, error))
            }
        }
    }

    /// Files that were moved to another disk are moved back like any other move, with the same care.
    fn bring_back_from_other_disks(
        &mut self,
        facts: &[Fact],
        gone: &HashMap<PathBuf, PathBuf>,
    ) -> std::result::Result<(), Halt> {
        let mut sources = Vec::new();
        let mut goals = Vec::new();
        for fact in facts {
            let Fact::Placed { path, item } = fact else {
                continue;
            };
            let Some(from) = gone.get(path) else {
                continue;
            };
            self.worker.check()?;
            let checked = self.look(path).and_then(|found| {
                found.the_same_file(item)?;
                self.look(from)?;
                split(from).ok_or_else(|| Failure::system(from, Errno::INVAL))
            });
            match checked {
                Ok((folder, name)) => {
                    sources.push(path.clone());
                    goals.push(Goal {
                        folder: folder.to_owned(),
                        name: name.to_owned(),
                    });
                }
                Err(failure) => self.fail(failure),
            }
        }
        if sources.is_empty() {
            return Ok(());
        }
        // The transfer counts them itself.
        let total = &self.worker.job.files.total;
        total.fetch_sub(sources.len() as u64, Relaxed);
        let order = Order {
            kind: TransferKind::Move,
            sources,
            goals,
            manner: Manner::default(),
        };
        let job = self.worker.job.clone();
        let tree = Tree::read(&order.sources, Depth::All, &mut |_| job.halt().is_none());
        let Some(tree) = tree else {
            return Err(job.halt().unwrap_or(Halt::Cancelled));
        };
        let shared = self.worker.shared.clone();
        let compared = compare(
            &tree,
            &order,
            &*shared.volumes,
            &shared.trashes,
            &mut || job.halt().is_none(),
        );
        let comparison = match compared {
            Ok(Some(comparison)) => comparison,
            Ok(None) => return Err(job.halt().unwrap_or(Halt::Cancelled)),
            Err(failure) => {
                self.fail(failure);
                return Ok(());
            }
        };
        // Nobody has decided anything about taken names, so they are all failures.
        let answers = vec![None; comparison.taken.len()];
        let options = Options {
            never_ask: true,
            ours: std::mem::take(&mut self.ours),
            before: Found {
                files: total.load(Relaxed),
                ..Found::default()
            },
            ..Options::default()
        };
        Transfer::new(
            self.worker,
            order,
            Arc::new(tree),
            Arc::new(comparison),
            &answers,
            options,
        )
        .run(&answers)
        .map(|_| ())
    }

    /// Copies go to the trash, a folder that holds nothing else in one piece. Returns the folders that
    /// went there.
    fn trash_copies(
        &mut self,
        facts: &[Fact],
        gone: &HashMap<PathBuf, PathBuf>,
        made_room: &HashSet<usize>,
    ) -> std::result::Result<HashSet<PathBuf>, Halt> {
        let mut copies: HashMap<&Path, &Item> = HashMap::new();
        let mut folders: HashMap<&Path, u64> = HashMap::new();
        for (index, fact) in facts.iter().enumerate() {
            match fact {
                Fact::Placed { path, item }
                    if !gone.contains_key(path) && !made_room.contains(&index) =>
                {
                    copies.insert(path, item);
                }
                Fact::MadeFolder { path, inode } => {
                    folders.insert(path, *inode);
                }
                _ => {}
            }
        }
        let mut in_trash = HashSet::new();
        for fact in facts {
            let Fact::MadeFolder { path, .. } = fact else {
                continue;
            };
            let is_inner = path
                .parent()
                .is_some_and(|parent| folders.contains_key(parent));
            if is_inner || in_trash.contains(path) {
                continue;
            }
            self.worker.check()?;
            let Some(inside) = self.is_untouched(path, &copies, &folders) else {
                continue;
            };
            // If this does not work, the files below get their own chance and say what is wrong.
            let Ok(found) = self.look(path) else {
                continue;
            };
            let trashed = self
                .worker
                .put_in_trash(&found.folder, found.folder_path, found.name);
            if trashed.is_ok() {
                self.done(inside);
                in_trash.insert(path.clone());
            }
        }
        let is_in_trash = |path: &Path| path.ancestors().any(|above| in_trash.contains(above));
        for (index, fact) in facts.iter().enumerate().rev() {
            let Fact::Placed { path, item } = fact else {
                continue;
            };
            if gone.contains_key(path) || is_in_trash(path) || made_room.contains(&index) {
                continue;
            }
            self.worker.check()?;
            let result = self.trash_copy(path, item);
            self.settle(result);
        }
        Ok(in_trash)
    }

    /// Whether a folder that we made holds nothing but unchanged copies of ours, and at least one of
    /// them. Returns how many facts that are.
    fn is_untouched(
        &self,
        path: &Path,
        copies: &HashMap<&Path, &Item>,
        folders: &HashMap<&Path, u64>,
    ) -> Option<u64> {
        let found = self.look(path).ok()?;
        let tree = Tree::read(&[path.to_owned()], Depth::OneDisk, &mut |_| true)?;
        let mut files = 0;
        for (index, node) in tree.nodes().iter().enumerate() {
            let path = tree.path(u32::try_from(index).ok()?);
            if node.trouble().is_some_and(|error| error != Errno::ACCESS) {
                return None;
            }
            if node.is_folder() {
                let inode = *folders.get(path.as_path())?;
                if found.stable_ids && inode != node.inode {
                    return None;
                }
            } else {
                let item = copies.get(path.as_path())?;
                if !is_same(&node.item(), item, found.stable_ids) {
                    return None;
                }
                files += 1;
            }
        }
        (files > 0).then_some(tree.nodes().len() as u64)
    }

    /// Folders that we made and that are empty now.
    fn remove_folders(
        &mut self,
        facts: &[Fact],
        in_trash: &HashSet<PathBuf>,
    ) -> std::result::Result<(), Halt> {
        for fact in facts.iter().rev() {
            let Fact::MadeFolder { path, inode } = fact else {
                continue;
            };
            if path.ancestors().any(|above| in_trash.contains(above)) {
                continue;
            }
            self.worker.check()?;
            let result = self.remove_one_folder(path, *inode);
            match result {
                // What is in it has been reported already.
                Err(failure)
                    if failure.os_code == Errno::NOTEMPTY.raw_os_error()
                        && self.failed.iter().any(|failed| failed.starts_with(path)) =>
                {
                    self.worker.job.files.failed.fetch_add(1, Relaxed);
                }
                result => self.settle(result),
            }
        }
        Ok(())
    }

    fn remove_one_folder(&mut self, path: &Path, inode: u64) -> std::result::Result<(), Failure> {
        let found = self.look(path)?;
        let Some(info) = found.info else {
            return Ok(());
        };
        if !info.is_folder() || (found.stable_ids && info.item.inode != inode) {
            return Err(changed(path));
        }
        let fact = self.worker.fact(&Fact::RemovedFolder {
            path: path.to_owned(),
            mode: info.mode,
            modified: info.item.modified,
        });
        sys::remove_folder(&found.folder, found.name).map_err(|error| {
            self.worker.void_after(fact, path, error);
            Failure::system(path, error)
        })
    }

    fn restore_from_trash(&mut self, facts: &[Fact]) -> std::result::Result<(), Halt> {
        for fact in facts.iter().rev() {
            let Fact::Trashed {
                from,
                file,
                info,
                item,
            } = fact
            else {
                continue;
            };
            self.worker.check()?;
            let place = Place {
                file: file.clone(),
                info: info.clone(),
            };
            let result = self.restore_one(from, &place, item);
            if result.is_ok() {
                self.show(from);
            }
            self.settle(result);
        }
        Ok(())
    }

    fn restore_one(
        &mut self,
        from: &Path,
        place: &Place,
        item: &Item,
    ) -> std::result::Result<(), Failure> {
        let in_trash = match self.look(&place.file) {
            Ok(found) => found
                .info
                .filter(|info| info.item.inode == item.inode || !found.stable_ids),
            Err(failure) if failure.kind == FailureKind::Missing => None,
            Err(failure) => {
                return Err(Failure {
                    path: from.to_owned(),
                    ..failure
                });
            }
        };
        let Some(info) = in_trash else {
            return Err(Failure::because(
                from,
                FailureKind::Missing,
                "it is not in the trash any more",
            ));
        };
        let found = self.look(from)?;
        if found.info.is_some() {
            return Err(Failure::system(from, Errno::EXIST));
        }
        self.worker.restores(from, place);
        let fact = self.worker.fact(&Fact::Placed {
            path: from.to_owned(),
            item: info.item,
        });
        restore(self.worker, place, &found.folder, found.name).map_err(|error| {
            self.worker.void_after(fact, from, error);
            Failure::system(from, error)
        })
    }

    /// Empty files that were made, and in a redo those that were removed.
    fn empty_files(&mut self, facts: &[Fact]) -> std::result::Result<(), Halt> {
        for fact in facts.iter().rev() {
            self.worker.check()?;
            let result = match fact {
                Fact::MadeFile { path, item } => self.remove_empty_file(path, item),
                Fact::RemovedFile { path, mode } => self.make_file_again(path, *mode),
                _ => continue,
            };
            self.settle(result);
        }
        Ok(())
    }

    /// The last one first: a folder that was locked at the end has to be opened before what is in it.
    fn change_modes_back(&mut self, facts: &[Fact]) -> std::result::Result<(), Halt> {
        for fact in facts.iter().rev() {
            let Fact::Mode {
                path,
                inode,
                before,
                after,
            } = fact
            else {
                continue;
            };
            self.worker.check()?;
            let result = self.change_mode_back(path, *inode, *before, *after);
            self.settle(result);
        }
        Ok(())
    }

    fn change_mode_back(
        &mut self,
        path: &Path,
        inode: u64,
        before: u32,
        after: u32,
    ) -> std::result::Result<(), Failure> {
        let found = self.look(path)?;
        let info = found
            .info
            .ok_or_else(|| Failure::system(path, Errno::NOENT))?;
        if info.mode != after || (found.stable_ids && info.item.inode != inode) {
            return Err(changed(path));
        }
        set_mode(self.worker, &found.folder, path, found.name, &info, before)
    }

    fn remove_empty_file(&mut self, path: &Path, item: &Item) -> std::result::Result<(), Failure> {
        let found = self.look(path)?;
        let info = found.the_same_file(item)?;
        if info.is_folder() || info.item.size > 0 {
            return Err(Failure::because(
                path,
                FailureKind::Changed,
                "something was written into it, so it stays",
            ));
        }
        let fact = self.worker.fact(&Fact::RemovedFile {
            path: path.to_owned(),
            mode: info.mode,
        });
        sys::remove_file(&found.folder, found.name).map_err(|error| {
            self.worker.void_after(fact, path, error);
            Failure::system(path, error)
        })
    }

    fn make_file_again(&mut self, path: &Path, mode: u32) -> std::result::Result<(), Failure> {
        let found = self.look(path)?;
        self.worker
            .create_file(&found.folder, path, found.name, mode)
            .map_err(|error| Failure::system(path, error))?;
        self.show(path);
        Ok(())
    }

    /// The window puts its cursor on what came back.
    fn show(&self, path: &Path) {
        self.worker.job.add_created(path.to_owned());
    }

    /// Now that everything is in them, the folders get their old dates and permissions.
    fn finish_folders(&mut self) {
        for (path, mode, modified) in &self.folders {
            if let Ok(folder) = self.worker.open_folder(path) {
                let time = Timespec {
                    tv_sec: modified.seconds,
                    tv_nsec: modified.nanos.into(),
                };
                let _ = fchmod(&folder, sys::mode_bits(*mode));
                let _ = futimens(
                    &folder,
                    &Timestamps {
                        last_access: time,
                        last_modification: time,
                    },
                );
            }
        }
    }
}

/// A path as it is now.
struct There<'p> {
    path: &'p Path,
    folder: OwnedFd,
    folder_path: &'p Path,
    name: &'p OsStr,
    /// `None` if nothing has this name.
    info: Option<Info>,
    stable_ids: bool,
}

impl There<'_> {
    /// The file that the job left here. Somebody may have written into it since.
    fn the_same_file(&self, item: &Item) -> std::result::Result<Info, Failure> {
        let info = self
            .info
            .ok_or_else(|| Failure::system(self.path, Errno::NOENT))?;
        if self.stable_ids && info.item.inode != item.inode {
            return Err(changed(self.path));
        }
        Ok(info)
    }

    /// The same, but nobody has written into it.
    fn unchanged(&self, item: &Item) -> std::result::Result<Info, Failure> {
        let info = self.the_same_file(item)?;
        if !info.is_folder() && !is_same(&info.item, item, self.stable_ids) {
            return Err(changed(self.path));
        }
        Ok(info)
    }
}

fn changed(path: &Path) -> Failure {
    Failure::because(
        path,
        FailureKind::Changed,
        "it was changed since, so it stays as it is",
    )
}
