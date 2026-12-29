//! Making an archive.
//!
//! It is written under an unfinished name and gets its own when it is complete and safe on the disk. So
//! nobody ever finds half an archive.

use std::collections::HashSet;
use std::ffi::{OsStr, OsString};
use std::os::fd::{AsFd, OwnedFd};
use std::os::unix::ffi::OsStrExt;
use std::path::{Path, PathBuf};
use std::sync::atomic::Ordering::Relaxed;

use rustix::fs::readlinkat;
use rustix::io::{Errno, pread};

use super::job::{Halt, Worker};
use super::journal::Fact;
use super::names::free_names;
use super::sys;
use super::tree::{Depth, OUTSIDE, OpenFolders, SourceWay, Tree, parent_of, split};
use super::types::{Failure, FailureKind, JobState, NoteKind, PackFormat, PackLevel, PackRequest};
use crate::archive::{Trouble, Writer, Written};
use crate::entry::Kind;

const STEP: usize = 1 << 20;

/// Why it ends early: the person, one file, or the archive itself.
enum Stop {
    Halt(Halt),
    File(Failure),
    Archive(Trouble),
}

impl From<Halt> for Stop {
    fn from(halt: Halt) -> Self {
        Self::Halt(halt)
    }
}

impl From<Trouble> for Stop {
    fn from(trouble: Trouble) -> Self {
        Self::Archive(trouble)
    }
}

/// What the library calls the format, how hard it should try, and with how many threads. The best levels need
/// much memory for each thread.
fn settings(format: PackFormat, level: PackLevel) -> (Written, Option<u32>, usize) {
    let pick = |fast, normal, best| match level {
        PackLevel::Fast => fast,
        PackLevel::Normal => normal,
        PackLevel::Best => best,
    };
    match format {
        PackFormat::Zip => (Written::Zip, Some(pick(1, 6, 9)), 1),
        PackFormat::SevenZip => (Written::SevenZip, Some(pick(1, 5, 9)), 1),
        PackFormat::TarGz => (Written::TarGz, Some(pick(1, 6, 9)), 1),
        PackFormat::TarXz => (Written::TarXz, Some(pick(1, 6, 8)), pick(8, 4, 2) as usize),
        PackFormat::TarZst => (
            Written::TarZst,
            Some(pick(1, 5, 19)),
            pick(16, 16, 8) as usize,
        ),
        PackFormat::Tar => (Written::Tar, None, 1),
    }
}

/// Makes the archive.
pub fn pack(worker: &mut Worker, request: &PackRequest) -> Result<(), Halt> {
    let job = worker.job.clone();
    let tree = Tree::read(&request.sources, Depth::All, &mut |found| {
        job.set_totals(found, true);
        job.halt().is_none()
    });
    let Some(tree) = tree else {
        return Err(job.halt().unwrap_or(Halt::Cancelled));
    };
    job.set_totals(tree.total(), false);
    let target = request.folder.join(&request.name);
    let failed = |trouble: Trouble| Failure::archive(&target, &trouble);
    let folder = match sys::open_folder(&request.folder) {
        Ok(folder) => folder,
        Err(error) => {
            job.fail(Failure::system(&request.folder, error), 0);
            return Ok(());
        }
    };
    take_turn(worker, &tree, &folder, &request.folder)?;
    if let Some(journal) = &mut worker.journal {
        journal.works_in(&request.folder);
    }
    let unfinished = worker.unfinished_name();
    // The system takes away the permissions that new files do not get.
    let file = match sys::create_file(&folder, &unfinished, 0o666) {
        Ok(file) => file,
        Err(error) => {
            job.fail(Failure::system(&target, error), 0);
            return Ok(());
        }
    };
    let written = write_all(worker, request, &tree, &file);
    let placed = match written {
        Err(Stop::Halt(halt)) => Err(halt),
        Err(Stop::File(failure)) => Ok(Err(failure)),
        Err(Stop::Archive(trouble)) => Ok(Err(failed(trouble))),
        Ok(()) => {
            job.set_state(JobState::Finishing);
            match sys::make_durable(&file) {
                Ok(()) => Ok(give_name(worker, request, &folder, &unfinished, &file)),
                Err(error) => Ok(Err(Failure::system(&target, error))),
            }
        }
    };
    match placed {
        Ok(Ok(())) => Ok(()),
        Ok(Err(failure)) => {
            let _ = sys::remove_file(&folder, &unfinished);
            job.fail(failure, 0);
            Ok(())
        }
        Err(halt) => {
            let _ = sys::remove_file(&folder, &unfinished);
            Err(halt)
        }
    }
}

fn take_turn(worker: &mut Worker, tree: &Tree, folder: &OwnedFd, path: &Path) -> Result<(), Halt> {
    let volumes = worker.shared.volumes.clone();
    let mut disks = volumes.of(folder.as_fd(), path).disks;
    let mut last = None;
    for top in 0..tree.tops().len() {
        let outside = tree.outside(top);
        if last == Some(outside) {
            continue;
        }
        last = Some(outside);
        if let Ok(open) = sys::open_folder(outside) {
            for disk in volumes.of(open.as_fd(), outside).disks {
                if !disks.contains(&disk) {
                    disks.push(disk);
                }
            }
        }
    }
    worker.use_disks(disks)
}

/// The names of the sources in the archive. They may come from several folders.
fn names_of(tree: &Tree) -> Vec<OsString> {
    let mut taken = HashSet::new();
    let tops = tree.tops().iter();
    tops.map(|&top| {
        let name = tree.name(top);
        let mut names =
            std::iter::once(name.to_owned()).chain(free_names(name, tree.node(top).is_folder()));
        let free = names.find(|name| !taken.contains(name));
        let free = free.unwrap_or_else(|| name.to_owned());
        taken.insert(free.clone());
        free
    })
    .collect()
}

fn write_all(
    worker: &mut Worker,
    request: &PackRequest,
    tree: &Tree,
    file: &OwnedFd,
) -> Result<(), Stop> {
    let job = worker.job.clone();
    let (format, level, threads) = settings(request.format, request.level);
    let password = request
        .password
        .as_deref()
        .filter(|password| !password.is_empty());
    let mut writer = Writer::new(file.as_fd(), format, level, threads, password)?;
    let names = names_of(tree);
    let stable_ids: Vec<bool> = (0..tree.tops().len())
        .map(|top| {
            let path = tree.outside(top);
            sys::open_folder(path)
                .is_ok_and(|open| worker.shared.volumes.of(open.as_fd(), path).stable_ids)
        })
        .collect();
    let way = SourceWay {
        tree,
        stable_ids: &stable_ids,
    };
    let mut folders = OpenFolders::default();
    let mut buffer = vec![0; STEP];
    // The path of the last folder, which most files share.
    let mut around: Vec<(u32, PathBuf)> = Vec::new();
    let mut node = 0;
    while node < tree.len() {
        worker.check()?;
        let found = tree.node(node);
        while around
            .last()
            .is_some_and(|&(folder, _)| tree.node(folder).end <= node)
        {
            around.pop();
        }
        let path = match around.last() {
            Some((_, folder)) => folder.join(tree.name(node)),
            None => PathBuf::from(&names[tree.top_of(node)]),
        };
        debug_assert_eq!(found.parent == OUTSIDE, around.is_empty());
        let one = One {
            node,
            path: &path,
            folder: folders.get(tree, parent_of(tree, node), &way),
        };
        match write_one(worker, &mut writer, tree, one, &mut buffer) {
            Ok(()) => {
                if found.is_folder() {
                    around.push((node, path));
                } else {
                    job.files.done.fetch_add(1, Relaxed);
                }
                job.moved_on();
                node += 1;
            }
            Err(Stop::File(failure)) => {
                job.files.failed.fetch_add(found.files, Relaxed);
                job.bytes.failed.fetch_add(found.size, Relaxed);
                job.fail(failure, tree.top_of(node));
                node = found.end;
            }
            Err(stop) => return Err(stop),
        }
    }
    writer.close()?;
    Ok(())
}

struct One<'a> {
    node: u32,
    /// The path in the archive.
    path: &'a Path,
    /// The folder it is in on the disk.
    folder: sys::Result<std::rc::Rc<OwnedFd>>,
}

fn write_one(
    worker: &mut Worker,
    writer: &mut Writer<'_>,
    tree: &Tree,
    one: One<'_>,
    buffer: &mut [u8],
) -> Result<(), Stop> {
    let node = tree.node(one.node);
    let failed = |error| Stop::File(Failure::system(tree.path(one.node), error));
    if let Some(error) = node.trouble() {
        return Err(failed(error));
    }
    let folder = one.folder.map_err(failed)?;
    let name = tree.name(one.node);
    let path = one.path.as_os_str();
    match node.kind {
        Kind::Folder => {
            let info = sys::info_at(&*folder, name).map_err(failed)?;
            writer.begin(path, node.kind, 0, (info.mode, info.item.modified), None)?;
        }
        Kind::Symlink => {
            let info = sys::info_at(&*folder, name).map_err(failed)?;
            let link = readlinkat(&*folder, name, Vec::new()).map_err(failed)?;
            let link = OsStr::from_bytes(link.as_bytes());
            let details = (0o777, info.item.modified);
            writer.begin(path, node.kind, 0, details, Some(link))?;
        }
        Kind::Other => {
            return Err(Stop::File(Failure::because(
                tree.path(one.node),
                FailureKind::NotPossible,
                "a named pipe, a socket or a device cannot go into an archive",
            )));
        }
        Kind::File => {
            let from = sys::open_to_read(&*folder, name).map_err(failed)?;
            write_file(worker, writer, tree, (one.node, path), &from, buffer)?;
        }
    }
    writer.finish()?;
    Ok(())
}

fn write_file(
    worker: &mut Worker,
    writer: &mut Writer<'_>,
    tree: &Tree,
    (node, path): (u32, &OsStr),
    from: &OwnedFd,
    buffer: &mut [u8],
) -> Result<(), Stop> {
    let job = worker.job.clone();
    let source = tree.path(node);
    let failed = |error| Stop::File(Failure::system(&source, error));
    let info = sys::info_of(from).map_err(failed)?;
    let size = info.item.size;
    let known = tree.node(node).size;
    if size > known {
        job.bytes.total.fetch_add(size - known, Relaxed);
    } else {
        job.bytes.total.fetch_sub(known - size, Relaxed);
    }
    job.set_current(Some(source.clone()));
    // The first piece comes before the entry, so that a file that cannot be read leaves nothing behind.
    let mut read = |at: u64| {
        let wanted = usize::try_from(size - at)
            .unwrap_or(usize::MAX)
            .min(buffer.len());
        loop {
            match pread(from, &mut buffer[..wanted], at) {
                Err(Errno::INTR) => {}
                other => return other.map(|length| buffer[..length].to_vec()),
            }
        }
    };
    let mut piece = read(0).map_err(failed)?;
    writer.begin(
        path,
        Kind::File,
        size,
        (info.mode, info.item.modified),
        None,
    )?;
    let mut at = 0;
    let mut trouble = None;
    while at < size {
        if piece.is_empty() {
            // The archive has promised so many bytes.
            trouble.get_or_insert_with(|| {
                Failure::because(
                    &source,
                    FailureKind::Changed,
                    "it became shorter while it was read, so its copy in the archive is damaged",
                )
            });
            piece = vec![0; usize::try_from(size - at).unwrap_or(STEP).min(STEP)];
        }
        writer.write(&piece)?;
        at += piece.len() as u64;
        job.bytes.done.fetch_add(piece.len() as u64, Relaxed);
        job.moved_on();
        worker.check_part()?;
        if at < size {
            piece = if trouble.is_some() {
                Vec::new()
            } else {
                read(at).unwrap_or_else(|error| {
                    trouble = Some(Failure::system(&source, error));
                    Vec::new()
                })
            };
        }
    }
    if let Some(failure) = trouble {
        writer.finish()?;
        job.bytes.done.fetch_sub(size, Relaxed);
        return Err(Stop::File(failure));
    }
    if sys::info_of(from).is_ok_and(|now| now.item != info.item) {
        job.note(NoteKind::ChangedMeanwhile, &source);
    }
    Ok(())
}

/// The archive is complete.
fn give_name(
    worker: &mut Worker,
    request: &PackRequest,
    folder: &OwnedFd,
    unfinished: &OsStr,
    file: &OwnedFd,
) -> Result<(), Failure> {
    let job = worker.job.clone();
    let target = |name: &OsStr| request.folder.join(name);
    let failed = |name: &OsStr, error| Failure::system(target(name), error);
    let item = sys::info_of(file)
        .map_err(|error| failed(&request.name, error))?
        .item;
    if request.replace && sys::info_at(folder, &request.name).is_ok() {
        // If the old one cannot go to the trash, it stays, and the new one gets another name.
        if let Err(failure) = worker.put_in_trash(folder, &request.folder, &request.name) {
            job.fail(failure, 0);
        }
    }
    let names = std::iter::once(request.name.clone()).chain(free_names(&request.name, false));
    for name in names {
        let path = target(&name);
        let fact = Fact::Placed {
            path: path.clone(),
            item,
        };
        match worker.rename_new(&fact, (folder, unfinished), (folder, &name)) {
            Ok(_) => {
                let _ = sys::make_durable(folder);
                job.add_created(path);
                return Ok(());
            }
            Err(Errno::EXIST) => {}
            Err(error) => return Err(failed(&name, error)),
        }
    }
    Err(failed(&request.name, Errno::EXIST))
}

/// The name of a new archive, as a proposal: after the only source, or after the folder they are in.
pub fn proposed_name(sources: &[PathBuf]) -> OsString {
    let name = match sources {
        [source] => split(source).map(|(_, name)| (name.to_owned(), source.is_dir())),
        [first, ..] => {
            let folder = first.parent().and_then(Path::file_name);
            folder.map(|name| (name.to_owned(), true))
        }
        [] => None,
    };
    match name {
        Some((name, true)) => name,
        // `report.pdf` becomes `report.zip`.
        Some((name, false)) => Path::new(&name)
            .file_stem()
            .map_or_else(|| name.clone(), OsStr::to_owned),
        None => OsString::from("Archive"),
    }
}
