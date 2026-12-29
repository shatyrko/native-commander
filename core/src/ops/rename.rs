//! Giving many things new names at once, also names that others of them have now.

use std::collections::HashMap;
use std::ffi::{OsStr, OsString};
use std::os::fd::{AsFd, OwnedFd};
use std::path::{Path, PathBuf};
use std::sync::atomic::Ordering::Relaxed;

use rustix::io::Errno;

use super::compare::{as_compared, is_only_another_case};
use super::job::{Again, Halt, Worker};
use super::journal::Fact;
use super::sys::{self, Result};
use super::types::{Failure, FailureKind};

/// One new name.
struct Change {
    /// Its place in the list of the person.
    index: usize,
    /// The name it has now. In a circle of names this is not always the first one.
    now: OsString,
    to: OsString,
}

/// Renames everything. Each path keeps its folder.
///
/// A name that another item of the list still has is not taken: that item goes first. `a` to `b` and
/// `b` to `a` change places in one step.
pub fn rename(
    worker: &mut Worker,
    changes: Vec<(PathBuf, OsString)>,
) -> std::result::Result<(), Halt> {
    let job = worker.job.clone();
    job.files.total.store(changes.len() as u64, Relaxed);
    let mut failed = Vec::new();
    // Items of one folder together, in the order in which the folders first come up.
    let mut folders: Vec<(&Path, Vec<Change>)> = Vec::new();
    let mut place_of: HashMap<&Path, usize> = HashMap::new();
    for (index, (path, to)) in changes.iter().enumerate() {
        let (Some(folder), Some(now)) = (path.parent(), path.file_name()) else {
            continue;
        };
        let place = *place_of.entry(folder).or_insert_with(|| {
            folders.push((folder, Vec::new()));
            folders.len() - 1
        });
        folders[place].1.push(Change {
            index,
            now: now.to_owned(),
            to: to.clone(),
        });
    }
    let mut result = Ok(());
    for (path, changes) in folders {
        let mut work = InFolder {
            worker,
            path,
            ignores_case: false,
            stable_ids: false,
            left: HashMap::new(),
            failed: &mut failed,
        };
        result = work.run(changes);
        if result.is_err() {
            break;
        }
    }
    if !failed.is_empty() {
        let again = failed.iter().map(|&index| changes[index].clone());
        job.try_again_with(Again::Rename(again.collect()));
    }
    result
}

struct InFolder<'a> {
    worker: &'a mut Worker,
    path: &'a Path,
    ignores_case: bool,
    /// Whether files keep their numbers here. Without that nobody could tell after a crash whether two
    /// of them have changed places.
    stable_ids: bool,
    /// What still has to be done, by the name that the item has now, as the file system compares names.
    left: HashMap<OsString, Change>,
    failed: &'a mut Vec<usize>,
}

impl InFolder<'_> {
    fn run(&mut self, changes: Vec<Change>) -> std::result::Result<(), Halt> {
        let folder = match self.worker.open_folder(self.path) {
            Ok(folder) => folder,
            Err(error) => {
                for change in changes {
                    self.fail(&change, Failure::system(self.path.join(&change.now), error));
                }
                return Ok(());
            }
        };
        let volume = self.worker.shared.volumes.of(folder.as_fd(), self.path);
        self.worker.needs(std::iter::once(&volume));
        self.ignores_case = volume.ignores_case;
        self.stable_ids = volume.stable_ids;
        let mut wanted: HashMap<OsString, usize> = HashMap::new();
        let mut order = Vec::new();
        for change in changes {
            *wanted.entry(self.key(&change.to)).or_default() += 1;
            let now = self.key(&change.now);
            order.push(now.clone());
            self.left.insert(now, change);
        }
        // Two items that want one name: neither gets it, because nobody can know which one should.
        for name in &order {
            let count = self
                .left
                .get(name)
                .and_then(|c| wanted.get(&self.key(&c.to)));
            if count.is_some_and(|&count| count > 1) {
                if let Some(change) = self.left.remove(name) {
                    let path = self.path.join(&change.now);
                    let reason = "two items would get this name";
                    self.fail(&change, Failure::because(path, FailureKind::Taken, reason));
                }
            }
        }
        for name in order {
            self.worker.check()?;
            self.follow(&folder, name);
        }
        Ok(())
    }

    fn key(&self, name: &OsStr) -> OsString {
        as_compared(name, self.ignores_case)
    }

    /// Renames one item, but first those that stand in its way: `a` to `b`, `b` to `c`, `c` to `d`.
    fn follow(&mut self, folder: &OwnedFd, start: OsString) {
        let mut chain = vec![start];
        while let Some(change) = self.left.get(&chain[chain.len() - 1]) {
            let next = self.key(&change.to);
            if let Some(start) = chain.iter().position(|name| *name == next) {
                // A circle, or an item that only changes its capital letters. Whatever comes before a
                // circle in the chain waits for a name that will be taken again, so it fails below
                // like any other taken name.
                self.turn_circle(folder, &chain[start..]);
                break;
            }
            if !self.left.contains_key(&next) {
                break;
            }
            chain.push(next);
        }
        for name in chain.into_iter().rev() {
            if let Some(change) = self.left.remove(&name) {
                self.rename_one(folder, &change);
            }
        }
    }

    /// `a` to `b`, `b` to `c`, `c` to `a`.
    ///
    /// The first name changes places with each of the others in turn. Each exchange brings the item that
    /// has the first name now to its place, so no item ever has a name that nobody knows.
    fn turn_circle(&mut self, folder: &OwnedFd, circle: &[OsString]) {
        if !self.stable_ids {
            return self.turn_circle_slowly(folder, &circle[0]);
        }
        for name in circle.iter().skip(1) {
            match self.exchange(folder, &circle[0], name) {
                Ok(true) => {}
                Ok(false) => return self.turn_circle_slowly(folder, &circle[0]),
                Err(error) => {
                    for name in circle {
                        if let Some(change) = self.left.remove(name) {
                            let path = self.path.join(&change.now);
                            self.fail(&change, Failure::system(path, error));
                        }
                    }
                    return;
                }
            }
        }
    }

    /// Lets two items change places. An item that is in its place then is done.
    fn exchange(&mut self, folder: &OwnedFd, a: &OsString, b: &OsString) -> Result<bool> {
        let (Some(at_a), Some(at_b)) = (self.left.get(a), self.left.get(b)) else {
            return Err(Errno::NOENT);
        };
        let (name_a, name_b) = (at_a.now.clone(), at_b.now.clone());
        let info_a = sys::info_at(folder, &name_a)?;
        let info_b = sys::info_at(folder, &name_b)?;
        let fact = self.worker.fact(&Fact::Swapped {
            a: self.path.join(&name_a),
            b: self.path.join(&name_b),
            inode_a: info_b.item.inode,
            inode_b: info_a.item.inode,
        });
        let result = sys::exchange(folder, &name_a, folder, &name_b);
        match result {
            Ok(true) => {}
            Ok(false) => self.worker.void(fact),
            Err(error) => {
                let path = self.path.join(&name_a);
                self.worker.void_after(fact, &path, error);
            }
        }
        if !matches!(result, Ok(true)) {
            return result;
        }
        let (at_a, at_b) = (self.left.remove(a), self.left.remove(b));
        for (change, now) in [(at_a, name_b), (at_b, name_a)] {
            if let Some(mut change) = change {
                change.now = now;
                if self.key(&change.now) == self.key(&change.to) {
                    // At most the capital letters are still wrong.
                    self.rename_one(folder, &change);
                } else {
                    self.left.insert(self.key(&change.now), change);
                }
            }
        }
        Ok(true)
    }

    /// Without exchanges, one item makes room with an unfinished name, and the others follow as a chain.
    /// After a crash the journal says whose name that was.
    fn turn_circle_slowly(&mut self, folder: &OwnedFd, first: &OsString) {
        let Some(mut change) = self.left.remove(first) else {
            return;
        };
        let aside = self.worker.aside_name();
        match move_name(self.worker, folder, self.path, &change.now, &aside) {
            Ok(()) => {
                change.now = aside.clone();
                let aside = self.key(&aside);
                self.left.insert(aside.clone(), change);
                // Now it is a chain that ends at the free name.
                self.follow(folder, aside);
            }
            Err(error) => {
                let path = self.path.join(&change.now);
                self.fail(&change, Failure::system(path, error));
            }
        }
    }

    fn rename_one(&mut self, folder: &OwnedFd, change: &Change) {
        if change.to == change.now {
            self.done(change);
            return;
        }
        let mut result = move_name(self.worker, folder, self.path, &change.now, &change.to);
        if result == Err(Errno::EXIST) && is_only_another_case(folder, &change.now, &change.to) {
            result = change_case(self.worker, folder, self.path, &change.now, &change.to);
        }
        match result {
            Ok(()) => self.done(change),
            Err(error) => {
                self.fail(change, Failure::system(self.path.join(&change.now), error));
            }
        }
    }

    fn done(&mut self, change: &Change) {
        let job = &self.worker.job;
        job.files.done.fetch_add(1, Relaxed);
        job.add_created(self.path.join(&change.to));
        job.moved_on();
    }

    fn fail(&mut self, change: &Change, failure: Failure) {
        if self.worker.went_away(&failure) {
            // The next `check` ends this, and it goes on later.
            return;
        }
        self.worker.job.files.failed.fetch_add(1, Relaxed);
        self.worker.job.fail(failure, change.index);
        self.failed.push(change.index);
    }
}

/// Renames within a folder and writes it down.
fn move_name(
    worker: &mut Worker,
    folder: &OwnedFd,
    path: &Path,
    from: &OsStr,
    to: &OsStr,
) -> Result<()> {
    let info = sys::info_at(folder, from)?;
    let fact = Fact::Moved {
        from: path.join(from),
        to: path.join(to),
        item: info.item,
    };
    worker.rename_new(&fact, (folder, from), (folder, to))?;
    Ok(())
}

/// `photo.JPG` to `photo.jpg` where the file system takes both for the same name: goes over a third
/// name, because the direct way changes nothing or is refused.
pub fn change_case(
    worker: &mut Worker,
    folder: &OwnedFd,
    path: &Path,
    from: &OsStr,
    to: &OsStr,
) -> Result<()> {
    let aside = worker.aside_name();
    move_name(worker, folder, path, from, &aside)?;
    let result = move_name(worker, folder, path, &aside, to);
    if result.is_err() {
        // Back to where it was.
        let _ = move_name(worker, folder, path, &aside, from);
    }
    result
}
