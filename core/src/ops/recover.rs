//! Bringing order into what a crash has left behind.
//!
//! A fact is written before it is made true, so after a crash the newest ones may not have happened.
//! One look at the disk tells: something with the right number has the right name, or it has not.

use std::collections::{HashMap, HashSet};
use std::ffi::{OsStr, OsString};
use std::os::fd::{AsFd, OwnedFd};
use std::os::unix::ffi::OsStrExt;
use std::path::{Path, PathBuf};

use rustix::fs::fchmod;
use rustix::io::Errno;

use super::compare::{Goal, Order};
use super::copy::copy_details;
use super::delete::remove_tree;
use super::job::{Halt, Worker};
use super::journal::{Fact, Part, Record, Selected};
use super::names::{free_names, is_aside, is_unfinished_of};
use super::sys::{self, Info, Item};
use super::transfer::{Options, Ours, is_same};
use super::trash::{Place, describes};
use super::tree::{names_in, split};
use super::types::{JobKind, TransferKind};

/// Looks at many paths, usually in the same few folders.
///
/// It goes through the facts from the newest to the oldest. A name may have been used several times, so
/// each fact is compared with how things were before all newer ones.
struct Look<'a> {
    worker: &'a Worker,
    last: Option<(PathBuf, Option<OwnedFd>, bool)>,
    /// Names that newer facts have changed, with the number of what had them before. `None`: nothing.
    before: HashMap<PathBuf, Option<u64>>,
    /// The same for permissions.
    modes: HashMap<PathBuf, u32>,
    /// Names whose owner went to the trash to make room.
    made_room: HashSet<PathBuf>,
    /// The beginning of the unfinished names of this job.
    token: String,
}

impl<'a> Look<'a> {
    fn new(worker: &'a Worker, record: &Record) -> Self {
        let made_room = record.facts.iter().flatten().filter_map(|fact| match fact {
            Fact::Trashed { from, .. } => Some(from.clone()),
            _ => None,
        });
        Self {
            worker,
            last: None,
            before: HashMap::new(),
            modes: HashMap::new(),
            made_room: made_room.collect(),
            token: record.header.token.clone(),
        }
    }

    /// What has this name now, with whether files keep their numbers there.
    fn on_disk(&mut self, path: &Path) -> Option<(Info, bool)> {
        let (folder, name) = split(path)?;
        if self.last.as_ref().is_none_or(|(known, ..)| known != folder) {
            let open = self.worker.open_folder(folder).ok();
            let volumes = &self.worker.shared.volumes;
            let stable = open
                .as_ref()
                .is_some_and(|open| volumes.of(open.as_fd(), folder).stable_ids);
            self.last = Some((folder.to_owned(), open, stable));
        }
        let (_, open, stable) = self.last.as_ref()?;
        let info = sys::info_at(open.as_ref()?, name).ok()?;
        Some((info, *stable))
    }

    fn is_file(&mut self, path: &Path, item: &Item) -> bool {
        if let Some(before) = self.before.get(path) {
            return *before == Some(item.inode);
        }
        self.on_disk(path)
            .is_some_and(|(info, stable)| match (stable, info.is_folder()) {
                // Size and date may have changed since, but it is the same file.
                (true, _) => info.item.inode == item.inode,
                (false, true) => true,
                (false, false) => is_same(&info.item, item, false),
            })
    }

    /// The same for the old place of something that was thrown away. Another folder can have the name by
    /// now, so where files do not keep their numbers, a folder has to look the same too.
    fn never_left(&mut self, path: &Path, item: &Item) -> bool {
        match self.before.get(path) {
            Some(before) => *before == Some(item.inode),
            None => self
                .on_disk(path)
                .is_some_and(|(info, stable)| is_it(&info, item, stable)),
        }
    }

    /// Whether something was not moved although its new name is taken by something that looks the same.
    ///
    /// Where files do not keep their numbers, that can be an old file with the same size and date, which made
    /// room and has come back. Then what was to be moved is still in its old place.
    fn is_left_behind(&mut self, from: &Path, to: &Path, item: &Item) -> bool {
        if self.before.contains_key(to) {
            return false;
        }
        let Some((there, false)) = self.on_disk(to) else {
            return false;
        };
        // With the same number it is one file with two names, or one name written in two ways.
        self.never_left(from, item)
            && self
                .on_disk(from)
                .is_some_and(|(here, _)| here.id() != there.id())
    }

    /// The same for a copy, which waits under an unfinished name before it gets its own.
    fn is_unfinished(&mut self, path: &Path, item: &Item) -> bool {
        if self.before.contains_key(path) || !self.made_room.contains(path) {
            return false;
        }
        let Some((there, false)) = self.on_disk(path) else {
            return false;
        };
        let open = split(path).and_then(|(folder, _)| self.worker.open_folder(folder).ok());
        let Some((folder, names)) = open.and_then(|open| {
            let names = names_in(&open).ok()?;
            Some((open, names))
        }) else {
            return false;
        };
        let mut unfinished = names
            .iter()
            .filter(|name| is_unfinished_of(name, &self.token))
            .filter_map(|name| sys::info_at(&folder, name).ok());
        unfinished.any(|here| here.id() != there.id() && is_same(&here.item, item, false))
    }

    /// Whether these are two names of one file.
    fn is_one_file(&mut self, a: &Path, b: &Path) -> bool {
        let Some((a, _)) = self.on_disk(a) else {
            return false;
        };
        self.on_disk(b).is_some_and(|(b, _)| a.id() == b.id())
    }

    /// The same if only the number is known.
    fn has(&mut self, path: &Path, inode: u64) -> bool {
        match self.before.get(path) {
            Some(before) => *before == Some(inode),
            None => self
                .on_disk(path)
                .is_some_and(|(info, stable)| info.item.inode == inode || !stable),
        }
    }

    fn is_gone(&mut self, path: &Path) -> bool {
        match self.before.get(path) {
            Some(before) => before.is_none(),
            None => self.on_disk(path).is_none(),
        }
    }

    fn has_mode(&mut self, path: &Path, inode: u64, mode: u32) -> bool {
        if let Some(before) = self.modes.get(path) {
            return *before == mode;
        }
        let Some((folder, name)) = split(path) else {
            return false;
        };
        let folder = self.worker.open_folder(folder);
        match folder.and_then(|folder| sys::info_at(folder, name)) {
            Ok(info) => info.mode == mode && self.has(path, inode),
            // Changing permissions can lock a folder, and that comes last. So what is in it is done.
            Err(error) => error == Errno::ACCESS,
        }
    }

    fn has_happened(&mut self, fact: &Fact) -> bool {
        match fact {
            Fact::Placed { path, item } => {
                self.is_file(path, item) && !self.is_unfinished(path, item)
            }
            Fact::MadeFile { path, item } => self.is_file(path, item),
            Fact::Moved { from, to, item } => {
                self.is_file(to, item) && !self.is_left_behind(from, to, item)
            }
            // In a trash of the system, something else can have had the likely name before. Where files do
            // not keep their numbers, only the old place tells the difference.
            Fact::Trashed {
                from,
                file,
                info,
                item,
            } => {
                if !info.as_os_str().is_empty() {
                    return self.is_file(file, item);
                }
                // If the number is another one, `find_in_trash` looks closer.
                let has_number = |(found, _): (Info, bool)| found.item.inode == item.inode;
                self.on_disk(file).is_some_and(has_number) && !self.never_left(from, item)
            }
            Fact::MadeFolder { path, inode } => {
                let is_folder = |(info, _): (Info, bool)| info.is_folder();
                self.has(path, *inode) && self.on_disk(path).is_none_or(is_folder)
            }
            Fact::Swapped {
                a,
                b,
                inode_a,
                inode_b,
            } => self.has(a, *inode_a) && self.has(b, *inode_b),
            Fact::SourceGone { from: path, .. }
            | Fact::RemovedFolder { path, .. }
            | Fact::RemovedFile { path, .. } => self.is_gone(path),
            Fact::Mode {
                path, inode, after, ..
            } => self.has_mode(path, *inode, *after),
        }
    }

    /// Goes back to the time before a fact.
    fn go_before(&mut self, fact: &Fact) {
        match fact {
            Fact::Placed { path, .. }
            | Fact::MadeFile { path, .. }
            | Fact::MadeFolder { path, .. } => {
                self.before.insert(path.clone(), None);
            }
            Fact::Moved { from, to, item } => {
                self.before.insert(to.clone(), None);
                self.before.insert(from.clone(), Some(item.inode));
            }
            Fact::Swapped {
                a,
                b,
                inode_a,
                inode_b,
            } => {
                self.before.insert(a.clone(), Some(*inode_b));
                self.before.insert(b.clone(), Some(*inode_a));
            }
            Fact::Mode { path, before, .. } => {
                self.modes.insert(path.clone(), *before);
            }
            // What had the name before does not matter for any older fact.
            Fact::Trashed { .. }
            | Fact::SourceGone { .. }
            | Fact::RemovedFolder { .. }
            | Fact::RemovedFile { .. } => {}
        }
    }
}

/// Finds out which facts are true, and removes or brings back everything that is half done.
///
/// Afterwards every file has a proper name, no unfinished one is left, and the journal is right. If a disk
/// goes away meanwhile, the journal stays as it was, and the next try begins again.
pub fn settle(worker: &mut Worker, record: &mut Record) {
    check_facts(worker, record);
    if worker.job.halt() == Some(Halt::Away) {
        return;
    }
    if record.unfinished_whole.is_none() {
        find_new(worker, record);
    }
    if let Some((path, place)) = record.restoring.take() {
        finish_renaming(&place.file, &path);
        if std::fs::symlink_metadata(&place.file).is_err() {
            remove_description(&path, &place);
        }
    }
    if let Some((first, unfinished)) = record.unfinished_whole.take() {
        // The first of these facts is the folder itself. If it is not true, the folder never got its
        // name, and everything in it is removed below. Where files do not keep their numbers, that fact
        // looks true if any folder is there, but the unfinished one is still there as well.
        let mut look = Look::new(worker, record);
        let is_waiting = matches!(look.on_disk(&unfinished), Some((_, false)));
        if is_waiting || matches!(record.facts.get(first), Some(None)) {
            for fact in &mut record.facts[first..] {
                *fact = None;
            }
            if let Some(journal) = &mut worker.journal {
                journal.void_all(first..record.facts.len());
            }
        }
        if let Some(journal) = &mut worker.journal {
            journal.whole_ends();
        }
    }
    let mut seen = HashSet::new();
    for path in &record.folders {
        if seen.insert(path) {
            remove_unfinished(path, &record.header.token, &record.parts);
        }
    }
    bring_back_asides(worker, record);
}

fn check_facts(worker: &mut Worker, record: &mut Record) {
    let is_transfer = matches!(
        record.header.kind,
        JobKind::Copy | JobKind::Move | JobKind::Unpack
    );
    let mut wrong = Vec::new();
    let mut look = Look::new(worker, record);
    let mut is_newest = true;
    let mut moved_further = Vec::new();
    for index in (record.durable..record.facts.len()).rev() {
        let Some(fact) = record.facts[index].clone() else {
            continue;
        };
        let mut is_true = look.has_happened(&fact);
        if let (true, Fact::Moved { from, to, .. } | Fact::Trashed { from, file: to, .. }) =
            (is_true && (is_newest || record.was_away), &fact)
        {
            finish_renaming(from, to);
        }
        is_newest = false;
        if let Fact::Trashed {
            from, file, info, ..
        } = &fact
        {
            let place = Place {
                file: file.clone(),
                info: info.clone(),
            };
            let is_uncertain = !is_true && info.as_os_str().is_empty();
            let found = is_uncertain.then(|| find_in_trash(&mut look, &fact));
            let found = found.flatten();
            is_true = is_true || found.as_ref() == Some(file);
            if !is_true && is_uncertain {
                let is_known = |found: &PathBuf| {
                    let mut known = record.facts.iter().flatten();
                    known.any(|fact| matches!(fact, Fact::Trashed { file, .. } if file == found))
                };
                // The right name may have been written down already, but the likely one not yet crossed out.
                if let Some(found) = found.filter(|found| !is_known(found)) {
                    let place = Place {
                        file: found.clone(),
                        info: PathBuf::new(),
                    };
                    let is_back = is_transfer
                        && look.on_disk(from).is_none()
                        && matches!(bring_back(look.worker, from, &place), Some(Ok(())));
                    if !is_back {
                        moved_further.push(with_place(&fact, found));
                    }
                }
            } else if !is_true {
                clean_trash(&mut look, record, from, &place);
            } else if is_transfer {
                // The last recovery may have died just when it brought this back.
                if look.is_one_file(from, file) {
                    finish_renaming(from, file);
                }
                if look.on_disk(from).is_none() {
                    // It made room for something that then did not come.
                    is_true = !matches!(bring_back(look.worker, from, &place), Some(Ok(())));
                }
            }
        }
        if is_true {
            look.go_before(&fact);
        } else {
            record.facts[index] = None;
            wrong.push(index);
        }
    }
    // What cannot be seen must not be taken for something that did not happen.
    if worker.has_lost_a_disk() {
        return;
    }
    // The right names first: another crash must not leave none at all.
    for fact in moved_further {
        worker.fact(&fact);
        record.facts.push(Some(fact));
    }
    for index in wrong {
        worker.void(index);
    }
}

fn bring_back(worker: &Worker, from: &Path, place: &Place) -> Option<sys::Result<()>> {
    let (folder, name) = split(from)?;
    let folder = worker.open_folder(folder);
    Some(folder.and_then(|folder| super::undo::restore(worker, place, &folder, name)))
}

/// Something went to the trash of the system, but the program died before it could write down the name
/// that the system chose. Its number still tells which one it is.
fn find_in_trash(look: &mut Look<'_>, fact: &Fact) -> Option<PathBuf> {
    let Fact::Trashed {
        from, file, item, ..
    } = fact
    else {
        return None;
    };
    if look.never_left(from, item) {
        return None;
    }
    let folder = file.parent()?;
    let names = names_in(&sys::open_folder(folder).ok()?).ok()?;
    let start = from.file_stem()?.as_bytes();
    let mut alike = Vec::new();
    for name in &names {
        let path = folder.join(name);
        let Some((info, stable)) = look
            .on_disk(&path)
            .filter(|(info, stable)| is_it(info, item, *stable))
        else {
            continue;
        };
        let has_number = info.item.inode == item.inode;
        if has_number && stable {
            return Some(path);
        }
        // Where numbers may change, it also needs nearly the same name, and nothing else may look like it.
        // If something does, the number is still a good hint.
        if name.as_bytes().starts_with(start) {
            alike.push((has_number, path));
        }
    }
    alike.sort();
    let is_clear = match &alike[..] {
        [.., (second, _), (first, _)] => first != second,
        _ => true,
    };
    alike.pop().filter(|_| is_clear).map(|(_, path)| path)
}

fn is_it(info: &Info, item: &Item, stable: bool) -> bool {
    info.item.inode == item.inode || (!stable && is_same(&info.item, item, false))
}

fn with_place(fact: &Fact, place: PathBuf) -> Fact {
    let mut fact = fact.clone();
    if let Fact::Trashed { file, .. } = &mut fact {
        *file = place;
    }
    fact
}

/// Some file systems cannot refuse a taken name. There, a file gets its new name as a second one before
/// the old one goes, and the crash may have come in between. The new name was free before, so this
/// cannot be a file that always had both.
fn finish_renaming(from: &Path, to: &Path) {
    let look = |path| {
        let (folder, name) = split(path)?;
        let folder = sys::open_folder(folder).ok()?;
        let info = sys::info_at(&folder, name).ok()?;
        // The folder has to know exactly this name. Otherwise both paths may be one name, written in two
        // ways, and removing one would remove the file.
        let is_listed = names_in(&folder).is_ok_and(|names| names.iter().any(|n| n == name));
        (is_listed && !info.is_folder()).then_some((folder, name, info))
    };
    if let (Some((folder, name, old)), Some((_, _, new))) = (look(from), look(to)) {
        let has_two = sys::count_names(&folder, name).is_ok_and(|count| count > 1);
        if old.id() == new.id() && has_two {
            let _ = sys::remove_file(&folder, name);
        }
    }
}

/// Something new was announced, but its fact is missing. If it is there and empty, it is ours.
fn find_new(worker: &mut Worker, record: &mut Record) {
    let Some(path) = record.making.take() else {
        return;
    };
    let found = split(&path).and_then(|(folder, name)| {
        let folder = sys::open_folder(folder).ok()?;
        let info = sys::info_at(&folder, name).ok()?;
        let is_empty = if info.is_folder() {
            let inside = sys::open_folder_at(&folder, name).and_then(|open| names_in(&open));
            inside.is_ok_and(|names| names.is_empty())
        } else {
            info.item.size == 0
        };
        is_empty.then_some(info)
    });
    let fact = match found {
        Some(info) if info.is_folder() => Fact::MadeFolder {
            path,
            inode: info.item.inode,
        },
        Some(info) => Fact::MadeFile {
            path,
            item: info.item,
        },
        None => return,
    };
    worker.fact(&fact);
    record.facts.push(Some(fact));
}

/// Something did not get into the trash. Its description may be there already, and perhaps the new file
/// that was to change places with it.
fn clean_trash(look: &mut Look<'_>, record: &Record, from: &Path, place: &Place) {
    if let Some((found, _)) = look.on_disk(&place.file) {
        let is_ours = record.facts.iter().flatten().any(|fact| match fact {
            Fact::Placed { path, item } => path == from && item.inode == found.item.inode,
            Fact::MadeFolder { path, inode } => path == from && *inode == found.item.inode,
            _ => false,
        });
        if !is_ours {
            return;
        }
        let removed =
            split(&place.file).map(|(folder, name)| remove_tree(&sys::open_folder(folder)?, name));
        if !matches!(removed, Some(Ok(()))) {
            return;
        }
    }
    remove_description(from, place);
}

/// Removes the description of something that is not in the trash, but only if it is about `path`.
fn remove_description(path: &Path, place: &Place) {
    let is_ours = path
        .file_name()
        .is_some_and(|name| describes(&place.info, name));
    if let (Some((folder, name)), true) = (split(&place.info), is_ours) {
        let _ = sys::open_folder(folder).and_then(|folder| sys::remove_file(folder, name));
    }
}

/// Large files that can be continued stay.
fn remove_unfinished(path: &Path, token: &str, parts: &HashMap<PathBuf, Part>) {
    let Ok(folder) = sys::open_folder(path) else {
        return;
    };
    for name in names_in(&folder).unwrap_or_default() {
        let is_kept = || {
            let mut parts = parts.values();
            parts.any(|part| split(&part.path) == Some((path, &name)))
        };
        if is_unfinished_of(&name, token) && !is_kept() {
            let _ = remove_tree(&folder, &name);
        }
    }
}

/// Things that had to make room for a moment get their old name again, or one that is close to it.
fn bring_back_asides(worker: &mut Worker, record: &mut Record) {
    for index in (0..record.facts.len()).rev() {
        let Some(Fact::Moved { from, to, item }) = record.facts[index].clone() else {
            continue;
        };
        let (Some((path, aside)), Some(old)) = (split(&to), from.file_name()) else {
            continue;
        };
        if !is_aside(aside) {
            continue;
        }
        let Ok(folder) = sys::open_folder(path) else {
            continue;
        };
        let Ok(info) = sys::info_at(&folder, aside) else {
            continue;
        };
        if sys::rename_new(&folder, aside, &folder, old).is_ok() {
            record.facts[index] = None;
            worker.void(index);
            continue;
        }
        for name in free_names(old, info.is_folder()) {
            let fact = Fact::Moved {
                from: to.clone(),
                to: path.join(&name),
                item,
            };
            let number = worker.fact(&fact);
            match sys::rename_new(&folder, aside, &folder, &name) {
                Ok(()) => {
                    record.facts.push(Some(fact));
                    break;
                }
                Err(error) => {
                    record.facts.push(None);
                    worker.void(number);
                    if error != Errno::EXIST {
                        break;
                    }
                }
            }
        }
    }
}

/// Folders are private while they are being filled. Those that stay get the details of their sources.
pub fn finish_folders(record: &Record) {
    let goals: HashMap<PathBuf, &Path> = record
        .selected
        .iter()
        .filter_map(|selected| {
            let (folder, name) = selected.goal.as_ref()?;
            Some((folder.join(name), selected.path.as_path()))
        })
        .chain(
            record
                .aliases
                .iter()
                .map(|(source, target)| (target.clone(), source.as_path())),
        )
        .collect();
    for fact in record.facts.iter().flatten().rev() {
        let Fact::MadeFolder { path, inode } = fact else {
            continue;
        };
        let source = path.ancestors().find_map(|above| {
            let inside = path.strip_prefix(above).ok()?;
            Some(goals.get(above)?.join(inside))
        });
        let (Some(source), Ok(to)) = (source, sys::open_folder(path)) else {
            continue;
        };
        let is_ours = |now: Info| now.item.inode == *inode && now.mode == 0o700;
        if !sys::info_of(&to).is_ok_and(is_ours) {
            continue;
        }
        match sys::open_folder(&source) {
            Ok(from) => {
                if let Ok(info) = sys::info_of(&from) {
                    let _ = copy_details(&from, &to, &info);
                }
            }
            // From an archive. Reading it again only for the details would take too long.
            Err(Errno::NOTDIR) => {
                if let Ok(mask) = sys::kept_from_others(&to) {
                    let _ = fchmod(&to, sys::mode_bits(0o777 & !mask));
                }
            }
            Err(_) => {}
        }
    }
}

/// What is left of a copy or a move, with everything that the first run has found out.
pub fn rest_of_transfer(record: &Record, boot: &str) -> (Order, Options) {
    let kind = match record.header.kind {
        JobKind::Move => TransferKind::Move,
        JobKind::Unpack => TransferKind::Unpack,
        _ => TransferKind::Copy,
    };
    let mut options = Options {
        aliases: record.aliases.iter().cloned().collect(),
        replace_for_good: record.replace_for_good,
        parts: record.parts.clone(),
        ..Options::default()
    };
    let was_restarted = record.header.boot.is_empty() || record.header.boot != boot;
    let may_be_lost = was_restarted || record.was_away;
    let mut gone: HashSet<&Path> = HashSet::new();
    for (index, fact) in record.facts.iter().enumerate() {
        match fact {
            Some(Fact::Placed { path, item }) => {
                options.ours.insert(path.clone(), Ours::File(*item));
                if may_be_lost && index >= record.durable {
                    options.doubtful.insert(path.clone());
                }
            }
            Some(Fact::MadeFolder { path, inode }) => {
                options.ours.insert(path.clone(), Ours::Folder(*inode));
            }
            Some(Fact::Moved { from, .. } | Fact::SourceGone { from, .. }) => {
                gone.insert(from);
            }
            Some(Fact::RemovedFolder { path, .. }) => {
                gone.insert(path);
            }
            _ => {}
        }
    }
    let mut order = Order {
        kind,
        sources: Vec::new(),
        goals: Vec::new(),
        manner: record.manner.clone(),
    };
    for selected in &record.selected {
        if let (Some((folder, name)), false) =
            (&selected.goal, gone.contains(selected.path.as_path()))
        {
            order.sources.push(selected.path.clone());
            order.goals.push(Goal {
                folder: folder.clone(),
                name: name.clone(),
            });
        }
    }
    (order, options)
}

/// Selected items that are still there. The others are deleted or in the trash already.
pub fn rest_of_selection(worker: &Worker, record: &Record) -> Vec<Selected> {
    let in_trash: HashSet<&Path> = record
        .facts
        .iter()
        .flatten()
        .filter_map(|fact| match fact {
            Fact::Trashed { from, .. } => Some(from.as_path()),
            _ => None,
        })
        .collect();
    let is_left = |selected: &&Selected| {
        !in_trash.contains(selected.path.as_path())
            && split(&selected.path).is_some_and(|(folder, name)| {
                let folder = worker.open_folder(folder);
                let found = folder.and_then(|open| sys::info_at(open, name));
                !matches!(found, Err(Errno::NOENT))
            })
    };
    record.selected.iter().filter(is_left).cloned().collect()
}

/// New names that are still to be given: the present path of each item and its new name.
pub fn rest_of_renames(record: &Record) -> Vec<(PathBuf, OsString)> {
    // Who is where now.
    let mut now: HashMap<PathBuf, usize> = record
        .selected
        .iter()
        .enumerate()
        .map(|(index, selected)| (selected.path.clone(), index))
        .collect();
    for fact in record.facts.iter().flatten() {
        match fact {
            Fact::Moved { from, to, .. } => {
                if let Some(index) = now.remove(from) {
                    now.insert(to.clone(), index);
                }
            }
            Fact::Swapped { a, b, .. } => {
                let (at_a, at_b) = (now.remove(a), now.remove(b));
                now.extend(at_a.map(|index| (b.clone(), index)));
                now.extend(at_b.map(|index| (a.clone(), index)));
            }
            _ => {}
        }
    }
    let mut rest: Vec<(usize, PathBuf, OsString)> = now
        .into_iter()
        .filter_map(|(path, index)| {
            let (_, name) = record.selected[index].goal.as_ref()?;
            let is_done = path.file_name() == Some(OsStr::new(name));
            (!is_done).then(|| (index, path, name.clone()))
        })
        .collect();
    rest.sort_unstable_by_key(|(index, ..)| *index);
    rest.into_iter()
        .map(|(_, path, name)| (path, name))
        .collect()
}
