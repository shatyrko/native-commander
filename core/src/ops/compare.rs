//! What a copy or a move will meet at its destination: names that are taken, names that are not
//! possible, a folder that would go into itself. All of it is known before anything is touched.
//!
//! Only names inside folders that exist on both sides have to be looked up, so changing the destination
//! costs little even for a large selection.

use std::collections::{HashMap, HashSet};
use std::ffi::{OsStr, OsString};
use std::os::fd::{AsFd, OwnedFd};
use std::os::unix::ffi::OsStrExt;
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::time::Duration;

use rustix::fs::{Mode, OFlags, openat, readlinkat};
use rustix::io::Errno;

use super::sys::{self, Info, Item, Result};
use super::trash::Trashes;
use super::tree::{Key, OpenFolders, Tree, Way, parent_of};
use super::types::{
    Answer, Conflict, Failure, FailureKind, Manner, Problem, ProblemKind, Relation, Side,
    TransferKind,
};
use super::volume::{Volume, Volumes};
use crate::archive::{self, Index, stays_inside};
use crate::entry::{Kind, Timestamp};
use crate::names::fold;

/// Where one source goes.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Goal {
    pub folder: PathBuf,
    pub name: OsString,
}

/// A copy or a move, whoever wants it: a person, a second try, or an undo.
#[derive(Clone, Debug)]
pub struct Order {
    pub kind: TransferKind,
    pub sources: Vec<PathBuf>,
    /// One for each source.
    pub goals: Vec<Goal>,
    pub manner: Manner,
}

/// One folder into which sources go.
#[derive(Clone, Debug)]
pub struct Destination {
    pub path: PathBuf,
    pub id: (u64, u64),
    pub volume: Volume,
    pub has_trash: bool,
    /// It does not exist yet. Everything else here is about the folder in which it will be.
    pub is_missing: bool,
}

/// A taken name, for the program.
#[derive(Clone, Debug)]
pub struct Taken {
    pub node: u32,
    /// What has the name now. Only this may be replaced, not something that comes later.
    pub item: Item,
    pub conflict: Arc<Conflict>,
}

/// Something that is left out, and why.
#[derive(Clone, Copy, Debug)]
pub struct Blocked {
    pub kind: FailureKind,
    pub reason: &'static str,
}

/// The sources seen against their destinations.
#[derive(Clone, Debug, Default)]
pub struct Comparison {
    /// Different folders, and for each source which of them.
    pub destinations: Vec<Destination>,
    pub destination_of: Vec<usize>,
    /// Different file systems of the sources, and for each source which of them.
    pub volumes: Vec<Volume>,
    pub volume_of: Vec<usize>,
    /// By source: whether renaming is enough.
    pub near: Vec<bool>,
    pub taken: Vec<Taken>,
    pub by_node: HashMap<u32, usize>,
    pub blocked: HashMap<u32, Blocked>,
    /// Sources whose name another source has already. They get a free name.
    pub doubles: HashSet<u32>,
    pub problems: Arc<Vec<Problem>>,
}

impl Comparison {
    /// The volumes of all sources and destinations.
    pub fn all_volumes(&self) -> impl Iterator<Item = &Volume> {
        let destinations = self.destinations.iter().map(|it| &it.volume);
        self.volumes.iter().chain(destinations)
    }
}

/// What is left to do with some answers.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct ToDo {
    pub files: u64,
    pub bytes: u64,
    /// Bytes that need space at the destination.
    pub needed: u64,
}

/// Compares two moments as exactly as both file systems can store them.
pub fn same_time(a: Timestamp, b: Timestamp, step: Option<Duration>) -> bool {
    let nanos = |t: Timestamp| i128::from(t.seconds) * 1_000_000_000 + i128::from(t.nanos);
    let apart = nanos(a).abs_diff(nanos(b));
    match step {
        Some(step) => apart < step.as_nanos().max(1),
        // Nobody knows how exact it is. A time without any fraction was probably cut.
        None if a.nanos == 0 || b.nanos == 0 => a.seconds == b.seconds,
        None => apart < 1_000,
    }
}

/// The coarser of the steps of two file systems.
fn common_step(a: &Volume, b: &Volume) -> Option<Duration> {
    Some(a.time_step?.max(b.time_step?))
}

/// One side of a comparison: an open folder and a name in it.
pub type Named<'a> = (&'a OwnedFd, &'a OsStr, &'a Info);

/// How two things compare, of which one wants the name of the other.
pub fn relate(from: Named<'_>, to: Named<'_>, volumes: (&Volume, &Volume)) -> Relation {
    relate_with(from.2, to.2, volumes, || {
        let read = |side: Named<'_>| readlinkat(side.0, side.1, Vec::new());
        matches!((read(from), read(to)), (Ok(a), Ok(b)) if a == b)
    })
}

/// The same for something in an archive.
pub fn relate_packed(
    (index, id): (&Index, u32),
    source: &Info,
    to: Named<'_>,
    volumes: (&Volume, &Volume),
) -> Relation {
    relate_with(source, to.2, volumes, || {
        let there = readlinkat(to.0, to.1, Vec::new());
        let link = index.node(id).link.as_deref();
        there.is_ok_and(|there| link.map(OsStr::as_bytes) == Some(there.as_bytes()))
    })
}

fn relate_with(
    source: &Info,
    target: &Info,
    volumes: (&Volume, &Volume),
    are_same_links: impl FnOnce() -> bool,
) -> Relation {
    if source.id() == target.id() {
        return Relation::SameItem;
    }
    match (source.is_folder(), target.is_folder()) {
        (true, true) => return Relation::BothFolders,
        (true, false) => return Relation::FolderOverFile,
        (false, true) => return Relation::FileOverFolder,
        (false, false) => {}
    }
    let (new, old) = (source.item.modified, target.item.modified);
    let same = same_time(new, old, common_step(volumes.0, volumes.1));
    let equal = match (source.kind, target.kind) {
        (Kind::File, Kind::File) => same && source.item.size == target.item.size,
        (Kind::Symlink, Kind::Symlink) => are_same_links(),
        _ => false,
    };
    if equal {
        Relation::Identical
    } else if same {
        Relation::DifferentSameTime
    } else if new > old {
        Relation::SourceNewer
    } else {
        Relation::SourceOlder
    }
}

/// What happens if nobody says anything. `None`: nobody may decide this but a person.
pub fn default_answer(relation: Relation, kind: TransferKind) -> Option<Answer> {
    match (relation, kind) {
        (Relation::Identical, _) | (Relation::SameItem, TransferKind::Move) => Some(Answer::Skip),
        (Relation::SameItem, TransferKind::Copy) => Some(Answer::KeepBoth),
        (Relation::BothFolders, _) => Some(Answer::Merge),
        _ => None,
    }
}

impl Conflict {
    /// Whether an answer is possible here.
    pub fn allows(&self, answer: Answer) -> bool {
        let takes_away = matches!(answer, Answer::Replace | Answer::ReplaceWhole);
        answer.fits(self.relation) && !(takes_away && self.holds_source)
    }
}

/// Opens a folder or, if it does not exist and may be missing, the nearest one above it that does.
pub fn open_or_above(folder: &Path, may_miss: bool) -> Result<(&Path, OwnedFd)> {
    let mut there = folder;
    loop {
        match (sys::open_folder(there), there.parent()) {
            (Err(Errno::NOENT), Some(above)) if may_miss => there = above,
            (other, _) => return other.map(|open| (there, open)),
        }
    }
}

/// The numbers of a folder and of all folders above it.
pub fn folders_above(folder: impl AsFd) -> Vec<(u64, u64)> {
    let mut ids = Vec::new();
    let Ok(info) = sys::info_of(&folder) else {
        return ids;
    };
    ids.push(info.id());
    let up = OFlags::RDONLY | OFlags::DIRECTORY | OFlags::CLOEXEC;
    #[cfg(target_os = "linux")]
    let up = up | OFlags::PATH;
    let mut at = openat(folder, "..", up, Mode::empty());
    // The folder above the top folder is the top folder.
    while let Ok(folder) = at {
        match sys::info_of(&folder) {
            Ok(info) if ids.last() != Some(&info.id()) => ids.push(info.id()),
            _ => break,
        }
        at = openat(&folder, "..", up, Mode::empty());
    }
    ids
}

/// The way through the destination, with the names that the sources will have there.
struct TargetWay<'a> {
    tree: &'a Tree,
    goals: &'a [Goal],
}

impl Way for TargetWay<'_> {
    fn outside(&self, top: usize) -> Result<OwnedFd> {
        sys::open_folder(&self.goals[top].folder)
    }

    fn name(&self, node: u32) -> OsString {
        name_at_goal(self.tree, self.goals, node).to_owned()
    }

    fn is_right(&self, _: u32, _: &Info) -> bool {
        true
    }
}

fn name_at_goal<'a>(tree: &'a Tree, goals: &'a [Goal], node: u32) -> &'a OsStr {
    match parent_of(tree, node) {
        Key::Outside(top) => &goals[top].name,
        Key::Node(_) => tree.name(node),
    }
}

/// Looks at the destination of everything in the tree. `Ok(None)` if `go_on` said no.
pub fn compare(
    tree: &Tree,
    order: &Order,
    volumes: &dyn Volumes,
    trashes: &Trashes,
    go_on: &mut dyn FnMut() -> bool,
) -> std::result::Result<Option<Comparison>, Failure> {
    let mut work = Work {
        tree,
        order,
        result: Comparison::default(),
        problems: Vec::new(),
        above_destination: Vec::new(),
        above_source: Vec::new(),
        locked: HashSet::new(),
        go_on,
    };
    work.find_places(volumes, trashes)?;
    work.check_sources();
    if !work.check_everything() || !work.look_up() {
        return Ok(None);
    }
    let Work {
        mut result,
        mut problems,
        ..
    } = work;
    if !result.taken.is_empty() {
        for destination in result.destinations.iter().filter(|place| !place.has_trash) {
            problems.push(Problem {
                kind: ProblemKind::NoTrash,
                path: destination.path.clone(),
            });
        }
    }
    result.problems = Arc::new(problems);
    Ok(Some(result))
}

struct Work<'a> {
    tree: &'a Tree,
    order: &'a Order,
    result: Comparison,
    problems: Vec<Problem>,
    /// By destination: the numbers of the folder and of all above it.
    above_destination: Vec<Vec<(u64, u64)>>,
    /// The numbers of the folders in which the sources are, and of all above them.
    above_source: Vec<(u64, u64)>,
    /// Archives with something in them that needs a password.
    locked: HashSet<PathBuf>,
    go_on: &'a mut dyn FnMut() -> bool,
}

/// The place of an archive, for what is in it: nothing there has a number, and times are not exact.
fn of_archive(volume: Volume) -> Volume {
    Volume {
        stable_ids: false,
        time_step: Some(Duration::from_secs(2)),
        ..volume
    }
}

impl Work<'_> {
    fn find_places(
        &mut self,
        volumes: &dyn Volumes,
        trashes: &Trashes,
    ) -> std::result::Result<(), Failure> {
        let mut destinations: HashMap<&Path, usize> = HashMap::new();
        for goal in &self.order.goals {
            let known = destinations.get(goal.folder.as_path()).copied();
            let index = match known {
                Some(index) => index,
                None => {
                    let failed = |error| Failure::system(&goal.folder, error);
                    let may_miss = self.order.manner.make_destination;
                    let (there, folder) = open_or_above(&goal.folder, may_miss).map_err(failed)?;
                    let is_missing = there != goal.folder;
                    let info = sys::info_of(&folder).map_err(failed)?;
                    let volume = volumes.of(folder.as_fd(), there);
                    let missing = goal.folder.strip_prefix(there).unwrap_or(Path::new(""));
                    if !missing.iter().all(|name| volume.names.allow(name)) {
                        return Err(Failure::because(
                            &goal.folder,
                            FailureKind::NotPossible,
                            "the disk cannot store this name",
                        ));
                    }
                    self.above_destination.push(folders_above(&folder));
                    self.result.destinations.push(Destination {
                        path: goal.folder.clone(),
                        // No folder has this number.
                        id: if is_missing { (0, 0) } else { info.id() },
                        has_trash: trashes.is_possible(there, &volume),
                        volume,
                        is_missing,
                    });
                    let index = self.result.destinations.len() - 1;
                    destinations.insert(&goal.folder, index);
                    index
                }
            };
            self.result.destination_of.push(index);
        }

        let mut outside: HashMap<&Path, usize> = HashMap::new();
        for top in 0..self.tree.tops().len() {
            let path = self.tree.outside(top);
            let index = match outside.get(path) {
                Some(&index) => index,
                None => {
                    let packed = self.tree.packed(top);
                    let archive = packed.and_then(|index| index.as_ref().ok());
                    let real = archive.and_then(|index| index.path.parent());
                    let real = real.unwrap_or(path);
                    let volume = match sys::open_folder(real) {
                        Ok(folder) => {
                            self.above_source.extend(folders_above(&folder));
                            let volume = volumes.of(folder.as_fd(), real);
                            if packed.is_some() {
                                of_archive(volume)
                            } else {
                                volume
                            }
                        }
                        // The sources in it cannot be read either and are problems themselves.
                        Err(_) => self.result.destinations[self.result.destination_of[top]]
                            .volume
                            .clone(),
                    };
                    let known = self.result.volumes.iter().position(|v| {
                        (v.mount, v.device, v.stable_ids)
                            == (volume.mount, volume.device, volume.stable_ids)
                    });
                    let index = known.unwrap_or_else(|| {
                        self.result.volumes.push(volume);
                        self.result.volumes.len() - 1
                    });
                    outside.insert(path, index);
                    index
                }
            };
            self.result.volume_of.push(index);
            let (from, to) = (
                &self.result.volumes[index],
                &self.result.destinations[self.result.destination_of[top]].volume,
            );
            let near = self.order.kind == TransferKind::Move
                && (from.mount, from.device) == (to.mount, to.device);
            self.result.near.push(near);
        }
        Ok(())
    }

    fn problem(&mut self, kind: ProblemKind, node: u32) {
        self.problems.push(Problem {
            kind,
            path: self.tree.path(node),
        });
    }

    fn block(&mut self, node: u32, problem: ProblemKind, kind: FailureKind, reason: &'static str) {
        self.problem(problem, node);
        self.result.blocked.insert(node, Blocked { kind, reason });
    }

    fn refuse_inside_itself(&mut self, node: u32) {
        self.block(
            node,
            ProblemKind::IntoItself,
            FailureKind::NotPossible,
            "a folder cannot go into itself",
        );
    }

    /// Two sources with one name, and a folder whose destination is inside it.
    fn check_sources(&mut self) {
        let mut names: HashSet<(usize, OsString)> = HashSet::new();
        for (top, &node) in self.tree.tops().iter().enumerate() {
            let place = self.result.destination_of[top];
            if self.tree.node(node).is_folder()
                && self.above_destination[place].contains(&self.tree.node(node).id())
            {
                self.refuse_inside_itself(node);
                continue;
            }
            let ignores_case = self.result.destinations[place].volume.ignores_case;
            let name = as_compared(&self.order.goals[top].name, ignores_case);
            if !names.insert((place, name)) {
                self.result.doubles.insert(node);
                self.problem(ProblemKind::SameName, node);
            }
        }
    }

    /// What can be said without looking at the destination again. `false` if it was stopped.
    fn check_everything(&mut self) -> bool {
        let end = self.tree.len();
        let mut node = 0;
        while node < end {
            if node % 4096 == 0 && !(self.go_on)() {
                return false;
            }
            node = if self.check(node) {
                node + 1
            } else {
                self.tree.node(node).end
            };
        }
        true
    }

    /// `false` if the node is left out with everything in it.
    fn check(&mut self, index: u32) -> bool {
        let tree = self.tree;
        let node = tree.node(index);
        let top = tree.top_of(index);
        let place = self.result.destination_of[top];
        if self.result.blocked.contains_key(&index) {
            return false;
        }
        if node.is_folder() && node.id() == self.result.destinations[place].id {
            // Found by its number, so also if the destination was reached on another way.
            self.refuse_inside_itself(tree.tops()[top]);
            return true;
        }
        if node.trouble() == Some(Errno::NOENT) {
            self.problem(ProblemKind::Missing, index);
            return true;
        }
        if self.result.near[top] {
            return true;
        }
        if node.trouble().is_some() {
            let is_archive = matches!(tree.packed(top), Some(Err(_)));
            self.problem(
                if is_archive {
                    ProblemKind::NotAnArchive
                } else {
                    ProblemKind::Unreadable
                },
                index,
            );
            return true;
        }
        if !self.check_packed(index) {
            return false;
        }
        let (ignores_case, rules, largest) = {
            let volume = &self.result.destinations[place].volume;
            (volume.ignores_case, volume.names, volume.largest_file)
        };
        if !rules.allow(name_at_goal(tree, &self.order.goals, index)) {
            self.block(
                index,
                ProblemKind::NameNotPossible,
                FailureKind::NotPossible,
                "the disk cannot store this name",
            );
            return false;
        }
        match node.kind {
            Kind::Other => {
                self.block(
                    index,
                    ProblemKind::NotAFile,
                    FailureKind::NotPossible,
                    "a named pipe, a socket or a device cannot be copied",
                );
            }
            Kind::File if largest.is_some_and(|largest| node.size > largest) => {
                self.block(
                    index,
                    ProblemKind::TooLarge,
                    FailureKind::NotPossible,
                    "the file is too large for this file system",
                );
            }
            Kind::Folder if ignores_case => {
                let mut names = HashSet::new();
                for child in tree.children(index) {
                    if !names.insert(as_compared(tree.name(child), true)) {
                        self.result.doubles.insert(child);
                        self.problem(ProblemKind::SameName, child);
                    }
                }
            }
            _ => {}
        }
        true
    }

    /// Somebody else has made the archive. Nothing in it may lead out of the folder that a person has chosen.
    fn check_packed(&mut self, node: u32) -> bool {
        let tree = self.tree;
        let Some((archive, id)) = tree.packed_node(node) else {
            return true;
        };
        if id == archive::ROOT {
            for name in &archive.refused {
                self.problems.push(Problem {
                    kind: ProblemKind::LeadsOut,
                    path: archive
                        .path
                        .join(Path::new(name).strip_prefix("/").unwrap_or(name.as_ref())),
                });
            }
        }
        let packed = archive.node(id);
        if packed.is_locked
            && self.locked.insert(archive.path.clone())
            && archive::password(&archive.path).is_none()
        {
            self.problems.push(Problem {
                kind: ProblemKind::Locked,
                path: archive.path.clone(),
            });
        }
        if let (Kind::Symlink, Some(link)) = (packed.kind, &packed.link) {
            let top = tree.tops()[tree.top_of(node)];
            let is_whole = tree
                .packed_node(top)
                .is_some_and(|(_, id)| id == archive::ROOT);
            if !stays_inside(link, tree.depth(node) - usize::from(is_whole)) {
                self.block(
                    node,
                    ProblemKind::LeadsOut,
                    FailureKind::NotPossible,
                    "a link in the archive that leads out of the folder",
                );
                return false;
            }
        }
        true
    }

    /// Asks the destination for every name that could be taken.
    fn look_up(&mut self) -> bool {
        let tree = self.tree;
        let way = TargetWay {
            tree,
            goals: &self.order.goals,
        };
        let mut targets = OpenFolders::default();
        let mut inside_source: Option<HashSet<(u64, u64)>> = None;
        let end = tree.len();
        let mut index = 0;
        while index < end {
            let node = tree.node(index);
            let left_out = self.result.blocked.contains_key(&index)
                || self.result.doubles.contains(&index)
                || node.trouble() == Some(Errno::NOENT);
            if left_out {
                index = node.end;
                continue;
            }
            if !(self.go_on)() {
                return false;
            }
            let name = way.name(index);
            let Ok(folder) = targets.get(tree, parent_of(tree, index), &way) else {
                index = node.end;
                continue;
            };
            let Ok(info) = sys::info_at(&*folder, &name) else {
                index = node.end;
                continue;
            };
            let taken = self.taken(index, &folder, &name, &info);
            let relation = taken.conflict.relation;
            if self.is_change_of_case(index, &folder, &name, relation) {
                index = node.end;
                continue;
            }
            if relation == Relation::SameItem && self.order.kind == TransferKind::Move {
                self.problem(ProblemKind::AlreadyThere, index);
            }
            if relation == Relation::BothFolders {
                let ids = inside_source.get_or_insert_with(|| {
                    let folders = tree.nodes().iter().filter(|node| node.is_folder());
                    folders.map(|node| node.id()).collect()
                });
                if ids.contains(&info.id()) {
                    self.refuse_inside_itself(index);
                    index = node.end;
                    continue;
                }
            }
            self.result.by_node.insert(index, self.result.taken.len());
            self.result.taken.push(taken);
            index = if relation == Relation::BothFolders {
                index + 1
            } else {
                node.end
            };
        }
        true
    }

    fn taken(&self, index: u32, folder: &OwnedFd, name: &OsStr, info: &Info) -> Taken {
        let tree = self.tree;
        let node = tree.node(index);
        let top = tree.top_of(index);
        let source = Info {
            kind: node.kind,
            mode: 0,
            owner: 0,
            group: 0,
            on_disk: node.stored,
            accessed: node.modified,
            device: node.device,
            item: node.item(),
        };
        let volumes = (
            &self.result.volumes[self.result.volume_of[top]],
            &self.result.destinations[self.result.destination_of[top]].volume,
        );
        let target = (folder, name, info);
        // Only two links are compared by their contents, and then the folder of the source is needed.
        let packed = tree.packed_node(index);
        let both_links =
            node.kind == Kind::Symlink && info.kind == Kind::Symlink && packed.is_none();
        let path = tree.path(index);
        let outside = both_links
            .then(|| path.parent().map(sys::open_folder))
            .flatten()
            .and_then(Result::ok);
        let from = (
            outside.as_ref().unwrap_or(folder),
            tree.name(index),
            &source,
        );
        let relation = match packed {
            Some((archive, id)) => relate_packed((archive, id), &source, target, volumes),
            None => relate(from, target, volumes),
        };
        let parent = match parent_of(tree, index) {
            Key::Outside(top) => self.order.goals[top].folder.clone(),
            Key::Node(parent) => target_path(tree, &self.order.goals, parent),
        };
        Taken {
            node: index,
            item: info.item,
            conflict: Arc::new(Conflict {
                source: path,
                target: parent.join(name),
                relation,
                from: Side {
                    kind: node.kind,
                    size: node.size,
                    modified: node.modified,
                },
                to: side_of(info),
                holds_source: info.is_folder() && self.above_source.contains(&info.id()),
            }),
        }
    }

    /// `photo.JPG` moved to `photo.jpg` in the same folder: the target is there only because the file
    /// system does not see the difference.
    fn is_change_of_case(
        &self,
        index: u32,
        folder: &OwnedFd,
        name: &OsStr,
        relation: Relation,
    ) -> bool {
        relation == Relation::SameItem
            && self.order.kind == TransferKind::Move
            && self.tree.node(index).parent == super::tree::OUTSIDE
            && is_only_another_case(folder, self.tree.name(index), name)
    }
}

/// Whether two names of one file in one folder are only two ways to write the same name. If the folder
/// really has an entry with the new name, the file has two names (hard links) and the name is taken.
pub fn is_only_another_case(folder: &OwnedFd, old: &OsStr, new: &OsStr) -> bool {
    old != new
        && as_compared(old, true) == as_compared(new, true)
        && super::tree::names_in(folder).is_ok_and(|names| !names.iter().any(|name| name == new))
}

/// A name in the form in which the file system compares it.
pub fn as_compared(name: &OsStr, ignores_case: bool) -> OsString {
    match name.to_str() {
        Some(text) if ignores_case => fold(text).into(),
        _ => name.to_owned(),
    }
}

pub fn side_of(info: &Info) -> Side {
    Side {
        kind: info.kind,
        size: if info.kind == Kind::File {
            info.item.size
        } else {
            0
        },
        modified: info.item.modified,
    }
}

/// Where a node goes if every name is free.
pub fn target_path(tree: &Tree, goals: &[Goal], node: u32) -> PathBuf {
    let mut names = Vec::new();
    let mut at = node;
    loop {
        names.push(name_at_goal(tree, goals, at));
        match parent_of(tree, at) {
            Key::Node(parent) => at = parent,
            Key::Outside(top) => {
                let mut path = goals[top].folder.clone();
                path.extend(names.iter().rev());
                return path;
            }
        }
    }
}

impl Comparison {
    /// What the job will do with these answers, given in the order of `taken`.
    pub fn to_do(&self, tree: &Tree, answers: &[Option<Answer>]) -> ToDo {
        let mut sum = ToDo::default();
        let mut next = 0;
        while next < tree.len() {
            let index = next;
            let node = tree.node(index);
            next = node.end;
            let taken = self.by_node.get(&index);
            match taken.map(|&taken| answers.get(taken).copied().flatten()) {
                _ if self.blocked.contains_key(&index) => continue,
                Some(Some(Answer::Skip)) => continue,
                Some(Some(Answer::Merge)) => {
                    next = index + 1;
                    continue;
                }
                _ => {}
            }
            sum.files += node.files;
            sum.bytes += node.size;
            if !self.is_free_of_charge(tree.top_of(index)) {
                sum.needed += node.stored;
            }
        }
        sum
    }

    /// Whether the data of a source needs no new space.
    pub fn is_free_of_charge(&self, top: usize) -> bool {
        let from = &self.volumes[self.volume_of[top]];
        let to = &self.destinations[self.destination_of[top]].volume;
        self.near[top] || (to.clones && from.clones && from.pool == to.pool)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn at(seconds: i64, nanos: u32) -> Timestamp {
        Timestamp { seconds, nanos }
    }

    #[test]
    fn times_are_compared_as_exactly_as_the_file_system_stores_them() {
        let nano = Some(Duration::from_nanos(1));
        assert!(same_time(at(5, 1), at(5, 1), nano));
        assert!(!same_time(at(5, 1), at(5, 2), nano));
        // FAT stores even seconds.
        let fat = Some(Duration::from_secs(2));
        assert!(same_time(at(5, 999_999_999), at(4, 0), fat));
        assert!(!same_time(at(6, 0), at(4, 0), fat));
        assert!(same_time(at(-1, 5), at(-2, 0), fat));
    }

    #[test]
    fn an_unknown_file_system_may_have_cut_the_fraction() {
        assert!(same_time(at(5, 123), at(5, 0), None));
        assert!(!same_time(at(6, 123), at(5, 0), None));
        assert!(!same_time(at(5, 500_000_000), at(5, 1), None));
    }
}
