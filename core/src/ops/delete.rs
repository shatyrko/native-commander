//! Deleting for good. A link is removed, never followed.

use std::ffi::{OsStr, OsString};
use std::os::fd::{AsFd, OwnedFd};
use std::path::PathBuf;
use std::sync::atomic::Ordering::Relaxed;

use rustix::io::Errno;

use super::job::{Again, Halt, Worker};
use super::sys::{self, Item, Result};
use super::tree::{Depth, OpenFolders, SourceWay, Tree, Way, parent_of};
use super::types::{Failure, FailureKind};
use super::volume::Disk;

/// Many files take a while, and then other jobs on the disk come first or wait.
pub const SMALL: u64 = 500;

/// Removes something of our own with everything in it, for example an unfinished folder.
pub fn remove_tree(folder: &OwnedFd, name: &OsStr) -> Result<()> {
    struct FromHere<'a>(&'a Tree, &'a OwnedFd);

    impl Way for FromHere<'_> {
        fn outside(&self, _: usize) -> Result<OwnedFd> {
            self.1
                .try_clone()
                .map_err(|error| Errno::from_io_error(&error).unwrap_or(Errno::MFILE))
        }

        fn name(&self, node: u32) -> OsString {
            self.0.name(node).to_owned()
        }

        fn is_right(&self, node: u32, info: &sys::Info) -> bool {
            info.id() == self.0.node(node).id()
        }
    }

    if !sys::info_at(folder, name)?.is_folder() {
        return sys::remove_file(folder, name);
    }
    let tree = Tree::read_here(folder, name);
    let way = FromHere(&tree, folder);
    let mut folders = OpenFolders::default();
    let mut result = Ok(());
    for node in (0..tree.len()).rev() {
        let removed = folders
            .get(&tree, parent_of(&tree, node), &way)
            .and_then(|parent| {
                if tree.disguised(node).is_some() {
                    sys::remove_disguised(&*parent, tree.name(node))
                } else if tree.node(node).is_folder() {
                    sys::remove_folder(&*parent, tree.name(node))
                } else {
                    sys::remove_file(&*parent, tree.name(node))
                }
            });
        result = result.and(removed);
    }
    result
}

/// Deletes everything that was selected. `known` is what the items were when the person decided; an
/// item that is something else by now stays.
pub fn delete(
    worker: &mut Worker,
    sources: Vec<PathBuf>,
    known: &[Option<Item>],
) -> std::result::Result<(), Halt> {
    let job = worker.job.clone();
    // Another disk may be attached somewhere inside. Nobody means that one.
    let tree = Tree::read(&sources, Depth::OneDisk, &mut |found| {
        job.set_totals(found, true);
        job.halt().is_none()
    });
    let Some(tree) = tree else {
        return Err(job.halt().unwrap_or(Halt::Cancelled));
    };
    job.set_totals(tree.total(), false);
    if tree.total().files + tree.total().folders >= SMALL {
        let disks = disks_of(worker, &sources);
        worker.use_disks(disks)?;
    }

    let volumes = worker.shared.volumes.clone();
    let mut last = None;
    let stable_ids: Vec<bool> = (0..tree.tops().len())
        .map(|top| {
            let path = tree.outside(top);
            // Usually everything is in one folder.
            if let Some((_, stable)) = last.filter(|(known, _)| *known == path) {
                return stable;
            }
            let volume = sys::open_folder(path).map(|open| volumes.of(open.as_fd(), path));
            worker.needs(volume.iter());
            let stable = volume.is_ok_and(|volume| volume.stable_ids);
            last = Some((path, stable));
            stable
        })
        .collect();
    let mut removal = Removal {
        worker,
        tree: &tree,
        stable_ids: &stable_ids,
        folders: OpenFolders::default(),
        failed: Vec::new(),
    };
    let result = removal.run(known);
    let failed = removal.failed;
    if !failed.is_empty() {
        let mut again: Vec<PathBuf> = failed.into_iter().map(|top| sources[top].clone()).collect();
        again.dedup();
        job.try_again_with(Again::Paths(again));
    }
    result
}

/// The disks on which the sources are.
pub fn disks_of(worker: &Worker, sources: &[PathBuf]) -> Vec<Disk> {
    let mut disks: Vec<Disk> = Vec::new();
    let mut last = None;
    for folder in sources.iter().filter_map(|source| source.parent()) {
        if last == Some(folder) {
            continue;
        }
        last = Some(folder);
        if let Ok(open) = sys::open_folder(folder) {
            for disk in worker.shared.volumes.of(open.as_fd(), folder).disks {
                if !disks.contains(&disk) {
                    disks.push(disk);
                }
            }
        }
    }
    disks
}

struct Removal<'a> {
    worker: &'a mut Worker,
    tree: &'a Tree,
    stable_ids: &'a [bool],
    folders: OpenFolders,
    /// Selected items that are not gone completely.
    failed: Vec<usize>,
}

impl Removal<'_> {
    fn run(&mut self, known: &[Option<Item>]) -> std::result::Result<(), Halt> {
        for (top, &node) in self.tree.tops().iter().enumerate() {
            let found = self.tree.node(node);
            if let Some(Some(known)) = known.get(top) {
                let is_other = self.stable_ids[top] && known.inode != found.inode;
                if is_other && found.trouble() != Some(Errno::NOENT) {
                    let failure = Failure::because(
                        self.tree.path(node),
                        FailureKind::Changed,
                        "something else has this name now",
                    );
                    self.fail(node, failure);
                    continue;
                }
            }
            // From the end to the beginning: what is in a folder comes before the folder.
            for node in (node..found.end).rev() {
                self.worker.check()?;
                if node % 64 == 0 {
                    let path = self.tree.path(node);
                    self.worker.job.set_current(Some(path));
                }
                self.remove(node);
            }
        }
        Ok(())
    }

    fn remove(&mut self, node: u32) {
        let found = self.tree.node(node);
        let result = self.try_to_remove(node);
        let job = &self.worker.job;
        match result {
            Ok(()) => {
                if !found.is_folder() {
                    job.files.done.fetch_add(1, Relaxed);
                    job.bytes.done.fetch_add(found.size, Relaxed);
                }
                job.moved_on();
            }
            // The folder cannot go because of something in it that has been reported.
            Err(Errno::NOTEMPTY) if self.has_failed_inside(node) => {}
            Err(error) => {
                let error = found
                    .trouble()
                    .filter(|_| found.is_folder())
                    .unwrap_or(error);
                let failure = Failure::system(self.tree.path(node), error);
                if self.worker.went_away(&failure) {
                    // The next `check` ends this, and it goes on later.
                    return;
                }
                if found.is_folder() {
                    self.failed.push(self.tree.top_of(node));
                    self.worker.job.fail(failure, self.tree.top_of(node));
                } else {
                    self.fail(node, failure);
                }
            }
        }
    }

    fn has_failed_inside(&self, node: u32) -> bool {
        self.failed.last() == Some(&self.tree.top_of(node))
    }

    fn fail(&mut self, node: u32, failure: Failure) {
        let found = self.tree.node(node);
        let job = &self.worker.job;
        job.files.failed.fetch_add(found.files, Relaxed);
        job.bytes.failed.fetch_add(found.size, Relaxed);
        self.failed.push(self.tree.top_of(node));
        job.fail(failure, self.tree.top_of(node));
    }

    fn try_to_remove(&mut self, node: u32) -> Result<()> {
        let found = self.tree.node(node);
        if found.trouble() == Some(Errno::NOENT) {
            return Err(Errno::NOENT);
        }
        let way = SourceWay {
            tree: self.tree,
            stable_ids: self.stable_ids,
        };
        let folder = self
            .folders
            .get(self.tree, parent_of(self.tree, node), &way)?;
        let name = self.tree.name(node);
        if found.is_folder() {
            self.folders.forget(super::tree::Key::Node(node));
            sys::remove_folder(&*folder, name)
        } else {
            let removed = match self.tree.disguised(node) {
                Some(_) => sys::remove_disguised(&*folder, name),
                None => sys::remove_file(&*folder, name),
            };
            match removed {
                // It is gone already, which is what the person wants.
                Err(Errno::NOENT) => Ok(()),
                other => other,
            }
        }
    }
}
