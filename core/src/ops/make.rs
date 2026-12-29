//! Making folders and empty files, and moving things to the trash.

use std::ffi::OsStr;
use std::os::fd::{AsFd, OwnedFd};
use std::path::{Path, PathBuf};
use std::sync::atomic::Ordering::Relaxed;

use rustix::io::Errno;

use super::compare::{Order, open_or_above};
use super::job::{Again, Halt, Worker};
use super::journal::Fact;
use super::names::free_names;
use super::sys::{self, Item};
use super::types::{Failure, FailureKind, JobState};

/// Makes a folder in a folder, and all folders on the way: `a/b/c`.
pub fn make_folder(worker: &mut Worker, parent: &Path, inside: &Path) {
    let job = worker.job.clone();
    job.files.total.store(1, Relaxed);
    // What is on the way may exist, but not the last one: that would make nothing.
    match make_way(worker, parent, inside, false) {
        Ok(()) => {
            job.files.done.store(1, Relaxed);
            if let Some(first) = inside.iter().next() {
                job.add_created(parent.join(first));
            }
        }
        Err(failure) => {
            job.files.failed.store(1, Relaxed);
            job.fail(failure, 0);
        }
    }
}

fn make_way(
    worker: &mut Worker,
    parent: &Path,
    inside: &Path,
    may_exist: bool,
) -> Result<(), Failure> {
    let mut path = parent.to_owned();
    let mut folder = worker
        .open_folder(parent)
        .map_err(|error| Failure::system(parent, error))?;
    let mut names = inside.iter().peekable();
    while let Some(name) = names.next() {
        path.push(name);
        let failed = |error| Failure::system(&path, error);
        match worker.create_folder(&folder, &path, name, 0o777) {
            Ok(_) => {}
            Err(Errno::EXIST) if may_exist || names.peek().is_some() => {}
            Err(error) => return Err(failed(error)),
        }
        if names.peek().is_some() {
            folder = sys::open_named_folder_at(&folder, name).map_err(failed)?;
        }
    }
    Ok(())
}

/// Makes the folders to which a copy or a move goes, if it may. Whether there was anything to make.
pub fn make_destinations(worker: &mut Worker, order: &Order) -> Result<bool, Failure> {
    let mut made = false;
    let mut last = None;
    for goal in order.goals.iter().filter(|_| order.manner.make_destination) {
        if last == Some(&goal.folder) {
            continue;
        }
        last = Some(&goal.folder);
        let failed = |error| Failure::system(&goal.folder, error);
        let there = open_or_above(&goal.folder, true).map_err(failed)?.0;
        if there != goal.folder {
            let missing = goal.folder.strip_prefix(there).unwrap_or(&goal.folder);
            make_way(worker, there, missing, true)?;
            made = true;
        }
    }
    Ok(made)
}

/// Makes an empty file.
pub fn make_file(worker: &mut Worker, parent: &Path, name: &OsStr) {
    let job = worker.job.clone();
    job.files.total.store(1, Relaxed);
    let path = parent.join(name);
    let made =
        sys::open_folder(parent).and_then(|folder| worker.create_file(&folder, &path, name, 0o666));
    match made {
        Ok(_) => {
            job.files.done.store(1, Relaxed);
            job.add_created(path);
        }
        Err(error) => {
            job.files.failed.store(1, Relaxed);
            job.fail(Failure::system(path, error), 0);
        }
    }
}

/// Makes a file with contents that are in the memory. Nobody ever finds half of it under its name.
pub fn write_file(
    worker: &mut Worker,
    parent: &Path,
    name: &OsStr,
    contents: &[u8],
) -> Result<(), Halt> {
    let job = worker.job.clone();
    job.files.total.store(1, Relaxed);
    job.bytes.total.store(contents.len() as u64, Relaxed);
    let failed = |error| Failure::system(parent.join(name), error);
    let written = match sys::open_folder(parent) {
        Ok(folder) => {
            if let Some(journal) = &mut worker.journal {
                journal.works_in(parent);
            }
            let unfinished = worker.unfinished_name();
            let written = write_whole(worker, &folder, &unfinished, contents).map(|written| {
                let item = written.map_err(failed)?;
                place_new(worker, (&folder, parent), &unfinished, name, item)
            });
            if !matches!(written, Ok(Ok(()))) {
                let _ = sys::remove_file(&folder, &unfinished);
            }
            written?
        }
        Err(error) => Err(Failure::system(parent, error)),
    };
    match written {
        Ok(()) => {
            job.files.done.store(1, Relaxed);
        }
        Err(failure) => {
            job.files.failed.store(1, Relaxed);
            job.fail(failure, 0);
        }
    }
    Ok(())
}

fn write_whole(
    worker: &mut Worker,
    folder: &OwnedFd,
    name: &OsStr,
    contents: &[u8],
) -> Result<sys::Result<Item>, Halt> {
    let job = worker.job.clone();
    // The system takes away the permissions that new files do not get.
    let file = match sys::create_file(folder, name, 0o666) {
        Ok(file) => file,
        Err(error) => return Ok(Err(error)),
    };
    let mut rest = contents;
    while !rest.is_empty() {
        match rustix::io::write(&file, &rest[..rest.len().min(1 << 20)]) {
            Ok(length) => {
                rest = &rest[length..];
                job.bytes.done.fetch_add(length as u64, Relaxed);
                job.moved_on();
            }
            Err(Errno::INTR) => {}
            Err(error) => return Ok(Err(error)),
        }
        worker.check_part()?;
    }
    job.set_state(JobState::Finishing);
    Ok(sys::make_durable(&file)
        .and_then(|()| sys::info_of(&file))
        .map(|info| info.item))
}

/// Gives a complete file its name, or the first free one after it.
pub fn place_new(
    worker: &mut Worker,
    (folder, path): (&OwnedFd, &Path),
    unfinished: &OsStr,
    wanted: &OsStr,
    item: Item,
) -> Result<(), Failure> {
    for name in std::iter::once(wanted.to_owned()).chain(free_names(wanted, false)) {
        let path = path.join(&name);
        let fact = Fact::Placed {
            path: path.clone(),
            item,
        };
        match worker.rename_new(&fact, (folder, unfinished), (folder, &name)) {
            Ok(_) => {
                let _ = sys::make_durable(folder);
                worker.job.add_created(path);
                return Ok(());
            }
            Err(Errno::EXIST) => {}
            Err(error) => return Err(Failure::system(path, error)),
        }
    }
    Err(Failure::system(path.join(wanted), Errno::EXIST))
}

/// Moves everything that was selected to the trash. `known` is what the items were when the person
/// decided; an item that is something else by now stays.
pub fn trash(worker: &mut Worker, sources: &[PathBuf], known: &[Option<Item>]) -> Result<(), Halt> {
    let job = worker.job.clone();
    job.files.total.store(sources.len() as u64, Relaxed);
    let mut again = Vec::new();
    let mut result = Ok(());
    let mut open = None;
    for (index, source) in sources.iter().enumerate() {
        result = worker.check();
        if result.is_err() {
            break;
        }
        let Some((path, name)) = super::tree::split(source) else {
            continue;
        };
        job.set_current(Some(source.clone()));
        // Usually everything is in one folder.
        if open.as_ref().is_none_or(|(known, _)| *known != path) {
            open = Some((path, worker.open_folder(path)));
            if let Some((_, Ok(folder))) = &open {
                let volume = worker.shared.volumes.of(folder.as_fd(), path);
                worker.needs(std::iter::once(&volume));
            }
        }
        let done = match &open {
            Some((_, Ok(folder))) => trash_one(worker, folder, path, name, known.get(index)),
            Some((_, Err(error))) => Err(Failure::system(source, *error)),
            None => Ok(()),
        };
        match done {
            Ok(()) => {
                job.files.done.fetch_add(1, Relaxed);
                job.moved_on();
            }
            // The next `check` ends this, and it goes on later.
            Err(failure) if worker.went_away(&failure) => {}
            Err(failure) => {
                job.files.failed.fetch_add(1, Relaxed);
                job.fail(failure, index);
                again.push(source.clone());
            }
        }
    }
    if !again.is_empty() {
        job.try_again_with(Again::Paths(again));
    }
    result
}

fn trash_one(
    worker: &mut Worker,
    folder: &std::os::fd::OwnedFd,
    path: &Path,
    name: &OsStr,
    known: Option<&Option<Item>>,
) -> Result<(), Failure> {
    if let Some(Some(known)) = known {
        let now =
            sys::info_at(folder, name).map_err(|error| Failure::system(path.join(name), error))?;
        if now.item.inode != known.inode {
            return Err(Failure::because(
                path.join(name),
                FailureKind::Changed,
                "something else has this name now",
            ));
        }
    }
    worker.put_in_trash(folder, path, name).map(|_| ())
}
