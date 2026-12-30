//! A copy or a move before it starts: counting, and all questions at once.

use std::collections::HashMap;
use std::ffi::{OsStr, OsString};
use std::os::fd::{AsFd, OwnedFd};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Condvar, Mutex, PoisonError};
use std::thread::{self, JoinHandle};
use std::time::Duration;

use rustix::io::pread;

use super::compare::{Comparison, Goal, Order, ToDo, compare, default_answer};
use super::differences::Seen;
use super::engine::Shared;
use super::job::lock;
use super::sys;
use super::tree::{Depth, Found, Look, Tree, split};
use super::types::{
    Answer, Check, ConflictState, Contents, Failure, Manner, PlanSnapshot, PlanState, Relation,
    Request, TransferKind,
};
use super::volume::Volume;
use crate::archive::{self, Trouble};
use crate::pattern::Pattern;

/// Everything a job needs to start.
#[derive(Clone, Debug)]
pub struct Ready {
    pub order: Order,
    pub tree: Arc<Tree>,
    pub comparison: Arc<Comparison>,
    /// Whether only the sources themselves were looked at, and not what is in them.
    pub is_shallow: bool,
}

/// What a waiting job gets.
pub enum Outcome {
    Ready {
        ready: Arc<Ready>,
        answers: Vec<Option<Answer>>,
        replace_for_good: bool,
    },
    Failed(Failure),
    /// Nothing yet, but this much was found.
    Counting(Found),
}

pub struct Plan {
    kind: TransferKind,
    /// What a person has selected.
    pub sources: Vec<PathBuf>,
    without: Option<Pattern>,
    /// If the sources come from a comparison of two folders.
    seen: Option<Seen>,
    inner: Mutex<Inner>,
    wake: Condvar,
    stop: AtomicBool,
    /// Grows with every change of the destination. Work for an earlier one is thrown away.
    generation: AtomicU64,
    helpers: Mutex<Vec<JoinHandle<()>>>,
}

struct Inner {
    manner: Manner,
    destination: PathBuf,
    name: Option<OsString>,
    /// By source: what really comes out of an archive, and its name there. Empty while nobody knows, and for
    /// everything that is not unpacked.
    unpacked: Vec<(PathBuf, OsString)>,
    state: PlanState,
    found: Found,
    from: Vec<Volume>,
    to: Option<Volume>,
    has_trash: bool,
    makes_destination: bool,
    ready: Option<Arc<Ready>>,
    /// Enough to start, if renaming the sources is all there is to do.
    easy: Option<Arc<Ready>>,
    answers: Vec<Option<Answer>>,
    contents: Vec<Contents>,
    vanishing: Vec<Option<u64>>,
    /// Counted once after each change of the answers.
    to_do: Option<ToDo>,
    replace_for_good: bool,
}

impl Plan {
    pub fn new(request: Request) -> Self {
        Self {
            kind: request.kind,
            sources: request.sources,
            without: pattern_of(&request.manner),
            seen: None,
            inner: Mutex::new(Inner {
                manner: request.manner,
                destination: request.destination,
                name: request.new_name,
                unpacked: Vec::new(),
                state: PlanState::Counting,
                found: Found::default(),
                from: Vec::new(),
                to: None,
                has_trash: true,
                makes_destination: false,
                ready: None,
                easy: None,
                answers: Vec::new(),
                contents: Vec::new(),
                vanishing: Vec::new(),
                to_do: None,
                replace_for_good: false,
            }),
            wake: Condvar::new(),
            stop: AtomicBool::new(false),
            generation: AtomicU64::new(0),
            helpers: Mutex::default(),
        }
    }

    /// The sources keep their way below a folder, and what a person has seen there may be replaced.
    pub fn with_seen(self, seen: Seen) -> Self {
        Self {
            seen: Some(seen),
            ..self
        }
    }

    pub fn stop(&self) {
        let inner = lock(&self.inner);
        self.stop.store(true, Ordering::Relaxed);
        drop(inner);
        self.wake.notify_all();
    }

    pub fn is_stopped(&self) -> bool {
        self.stop.load(Ordering::Relaxed)
    }

    fn is_current(&self, generation: u64) -> bool {
        !self.is_stopped() && self.generation.load(Ordering::Relaxed) == generation
    }

    /// Waits until all threads of the plan have ended.
    pub fn join(&self) {
        for helper in std::mem::take(&mut *lock(&self.helpers)) {
            let _ = helper.join();
        }
    }

    pub fn kind(&self) -> TransferKind {
        self.kind
    }

    pub fn destination(&self) -> PathBuf {
        lock(&self.inner).destination.clone()
    }

    /// The order as it is now.
    pub fn order(&self) -> Order {
        let inner = lock(&self.inner);
        let usual = |source: &PathBuf| match split(source) {
            Some((_, name)) if self.kind == TransferKind::Unpack => archive::stem(name),
            Some((_, name)) => name.to_owned(),
            None => OsString::new(),
        };
        let (sources, names) = if inner.unpacked.is_empty() {
            let names = self.sources.iter().map(usual).collect();
            (self.sources.clone(), names)
        } else {
            let pairs: (Vec<PathBuf>, Vec<OsString>) = inner.unpacked.iter().cloned().unzip();
            pairs
        };
        let goals = names.into_iter().zip(&sources).map(|(name, source)| Goal {
            folder: match &self.seen {
                Some(seen) => inner.destination.join(seen.way_of(source)),
                None => inner.destination.clone(),
            },
            name: inner.name.clone().unwrap_or(name),
        });
        let goals = goals.collect();
        Order {
            kind: self.kind,
            goals,
            sources,
            manner: inner.manner.clone(),
        }
    }

    /// Finds out whether an archive needs a folder for its contents. One with a single file or folder at its
    /// top does not. `false` if the plan was stopped.
    fn look_into_archives(&self, shared: &Shared) -> bool {
        if self.kind != TransferKind::Unpack {
            return true;
        }
        let mut unpacked = Vec::with_capacity(self.sources.len());
        for source in &self.sources {
            let name = split(source).map_or_else(OsString::new, |(_, name)| archive::stem(name));
            let index = archive::index(source, &mut |_| !self.is_stopped());
            if matches!(index, Err(Trouble::Stopped)) {
                return false;
            }
            let single = index
                .ok()
                .and_then(|index| match index.children(archive::ROOT) {
                    &[single] if index.refused.is_empty() => Some(index.node(single).name.clone()),
                    _ => None,
                });
            unpacked.push(match single {
                Some(single) => (source.join(&single), single),
                None => (source.clone(), name),
            });
        }
        lock(&self.inner).unpacked = unpacked;
        shared.bell.ring();
        true
    }

    /// Another folder or name. What is known about the sources stays.
    pub fn change(&self, change: impl FnOnce(&mut PathBuf, &mut Option<OsString>)) {
        let mut inner = lock(&self.inner);
        let Inner {
            destination, name, ..
        } = &mut *inner;
        change(destination, name);
        inner.forget_comparison();
        inner.to = None;
        self.generation.fetch_add(1, Ordering::Relaxed);
        drop(inner);
        self.wake.notify_all();
    }

    /// Which copies will be read back. Nothing else changes, so the answers stay.
    pub fn set_check(&self, check: Check) {
        let mut inner = lock(&self.inner);
        let Inner {
            manner,
            ready,
            easy,
            ..
        } = &mut *inner;
        manner.check = check;
        for ready in [ready, easy].into_iter().flatten() {
            Arc::make_mut(ready).order.manner.check = check;
        }
    }

    pub fn allow_replacing_for_good(&self, allow: bool) {
        lock(&self.inner).replace_for_good = allow;
    }

    /// Decides about one taken name.
    pub fn answer(&self, version: u64, conflict: usize, answer: Answer) -> bool {
        self.answer_where(version, answer, |place, _| place == conflict) == 1
    }

    /// Decides about all taken names for which `wanted` says yes. Returns how many of them can have
    /// this answer.
    pub fn answer_where(
        &self,
        version: u64,
        answer: Answer,
        wanted: impl Fn(usize, Relation) -> bool,
    ) -> usize {
        let mut inner = lock(&self.inner);
        let ready = inner.ready.clone().filter(|_| self.is_current(version));
        let Some(ready) = ready else {
            return 0;
        };
        let mut count = 0;
        for (place, taken) in ready.comparison.taken.iter().enumerate() {
            if wanted(place, taken.conflict.relation) && taken.conflict.allows(answer) {
                inner.answers[place] = Some(answer);
                count += 1;
            }
        }
        if count > 0 {
            inner.to_do = None;
        }
        count
    }

    pub fn snapshot(&self) -> PlanSnapshot {
        let mut inner = lock(&self.inner);
        let found = inner.found;
        let (to_do, problems, conflicts) = match inner.ready.clone() {
            None => (
                ToDo {
                    files: found.files,
                    bytes: found.bytes,
                    needed: if inner.is_near(self.kind) {
                        0
                    } else {
                        found.bytes
                    },
                },
                Arc::default(),
                Vec::new(),
            ),
            Some(ready) => {
                let to_do = match inner.to_do {
                    Some(to_do) => to_do,
                    None => ready.comparison.to_do(&ready.tree, &inner.answers),
                };
                inner.to_do = Some(to_do);
                let conflicts = ready.comparison.taken.iter().enumerate();
                let conflicts = conflicts.map(|(place, taken)| ConflictState {
                    conflict: taken.conflict.clone(),
                    answer: inner.answers[place],
                    contents: inner.contents[place],
                    vanishing: inner.vanishing[place],
                });
                (
                    to_do,
                    ready.comparison.problems.clone(),
                    conflicts.collect(),
                )
            }
        };
        PlanSnapshot {
            version: self.generation.load(Ordering::Relaxed),
            kind: self.kind,
            state: inner.state.clone(),
            files: found.files,
            folders: found.folders,
            bytes: found.bytes,
            left_out: found.left_out,
            files_to_do: to_do.files,
            bytes_to_do: to_do.bytes,
            bytes_needed: to_do.needed,
            fits: inner.to.as_ref().is_none_or(|to| to_do.needed <= to.free),
            from: inner.from.clone(),
            to: inner.to.clone(),
            makes_destination: inner.makes_destination,
            has_trash: inner.has_trash,
            problems,
            conflicts,
        }
    }

    /// Waits a moment for the result.
    pub fn outcome(&self, patience: Duration) -> Outcome {
        let inner = lock(&self.inner);
        let waiting = |inner: &mut Inner| {
            inner.ready.is_none() && inner.easy.is_none() && inner.state == PlanState::Counting
        };
        let (inner, _) = self
            .wake
            .wait_timeout_while(inner, patience, waiting)
            .unwrap_or_else(PoisonError::into_inner);
        match (inner.ready.as_ref().or(inner.easy.as_ref()), &inner.state) {
            (Some(ready), _) => Outcome::Ready {
                ready: ready.clone(),
                answers: inner.answers.clone(),
                replace_for_good: inner.replace_for_good,
            },
            (None, PlanState::Failed(failure)) => Outcome::Failed(failure.clone()),
            (None, _) => Outcome::Counting(inner.found),
        }
    }

    // ---- The threads ---------------------------------------------------------------------------

    /// Starts to count.
    pub fn begin(self: &Arc<Self>, shared: &Arc<Shared>) {
        let (plan, shared) = (self.clone(), shared.clone());
        let helper = thread::spawn(move || plan.work(&shared));
        lock(&self.helpers).push(helper);
    }

    fn work(&self, shared: &Shared) {
        if !self.look_into_archives(shared) {
            return;
        }
        self.look_at_places(shared);
        shared.bell.ring();
        let mut generation = self.generation.load(Ordering::Relaxed);
        let (sources, unpack) = (self.order().sources, self.kind == TransferKind::Unpack);
        let look = Look {
            depth: Depth::All,
            unpack,
            without: self.without.as_ref(),
        };
        let tree = Tree::read_with(&sources, look, &mut |found| {
            lock(&self.inner).found = found;
            shared.bell.ring();
            let now = self.generation.load(Ordering::Relaxed);
            if now != generation {
                generation = now;
                self.look_at_places(shared);
            }
            !self.is_stopped()
        });
        let Some(tree) = tree else {
            return;
        };
        let tree = Arc::new(tree);
        loop {
            let generation = self.generation.load(Ordering::Relaxed);
            self.compare(shared, &tree, generation);
            shared.bell.ring();
            self.count_vanishing(&tree, generation, &shared.bell);
            let mut inner = lock(&self.inner);
            while self.is_current(generation) {
                inner = self
                    .wake
                    .wait(inner)
                    .unwrap_or_else(PoisonError::into_inner);
            }
            if self.is_stopped() {
                return;
            }
        }
    }

    /// Free space and the like can be shown before anything is counted. If the sources only have to be
    /// renamed and no name is taken, then a job can start without knowing what is in them.
    fn look_at_places(&self, shared: &Shared) {
        let generation = self.generation.load(Ordering::Relaxed);
        let order = self.order();
        let look = Look {
            depth: Depth::Sources,
            unpack: self.kind == TransferKind::Unpack,
            without: None,
        };
        let go_on = &mut |_| !self.is_stopped();
        let Some(tree) = Tree::read_with(&order.sources, look, go_on) else {
            return;
        };
        let tree = Arc::new(tree);
        let Some(compared) = self.compare_with(shared, &tree, &order, generation) else {
            return;
        };
        let mut inner = lock(&self.inner);
        if !self.is_current(generation) {
            return;
        }
        let comparison = match compared {
            Ok(comparison) => comparison,
            Err(failure) => {
                inner.state = PlanState::Failed(failure);
                return;
            }
        };
        inner.set_places(&comparison);
        let easy = comparison.near.iter().all(|&near| near)
            && comparison.taken.is_empty()
            && comparison.doubles.is_empty()
            && comparison.problems.is_empty();
        inner.easy = easy.then(|| {
            Arc::new(Ready {
                order,
                tree,
                comparison: Arc::new(comparison),
                is_shallow: true,
            })
        });
        drop(inner);
        self.wake.notify_all();
    }

    /// `None` if there is another destination by now.
    fn compare_with(
        &self,
        shared: &Shared,
        tree: &Tree,
        order: &Order,
        generation: u64,
    ) -> Option<Result<Comparison, Failure>> {
        let go_on = &mut || self.is_current(generation);
        let compared = compare(tree, order, &*shared.volumes, &shared.trashes, go_on);
        compared.transpose()
    }

    fn compare(&self, shared: &Shared, tree: &Arc<Tree>, generation: u64) {
        let order = self.order();
        let Some(compared) = self.compare_with(shared, tree, &order, generation) else {
            return;
        };
        let mut inner = lock(&self.inner);
        if !self.is_current(generation) {
            return;
        }
        match compared {
            Err(failure) => inner.state = PlanState::Failed(failure),
            Ok(comparison) => {
                inner.set_places(&comparison);
                let taken = &comparison.taken;
                let answer = |taken: &super::compare::Taken| {
                    let seen = self.seen.as_ref();
                    let agreed = seen.and_then(|seen| seen.answer(&taken.conflict, &taken.item));
                    agreed.or_else(|| default_answer(taken.conflict.relation, self.kind))
                };
                inner.answers = taken.iter().map(answer).collect();
                inner.contents = vec![Contents::Unknown; taken.len()];
                inner.vanishing = vec![None; taken.len()];
                inner.to_do = None;
                inner.state = PlanState::Ready;
                inner.ready = Some(Arc::new(Ready {
                    order,
                    tree: tree.clone(),
                    comparison: Arc::new(comparison),
                    is_shallow: false,
                }));
            }
        }
        drop(inner);
        self.wake.notify_all();
    }

    // ---- Looking closer at conflicts -----------------------------------------------------------

    /// For every folder that exists on both sides: how many files would be lost if the new one took the
    /// place of the old one.
    fn count_vanishing(&self, tree: &Tree, generation: u64, bell: &super::meter::Bell) {
        let Some(ready) = lock(&self.inner).ready.clone() else {
            return;
        };
        let taken = &ready.comparison.taken;
        let mut done_until = 0;
        for place in 0..taken.len() {
            let taken = &taken[place];
            // Folders inside a folder are counted together with it.
            if taken.conflict.relation != Relation::BothFolders || taken.node < done_until {
                continue;
            }
            done_until = tree.node(taken.node).end;
            let target = [taken.conflict.target.clone()];
            let there = Tree::read(&target, Depth::OneDisk, &mut |_| {
                self.is_current(generation)
            });
            let Some(there) = there else {
                return;
            };
            let counted = vanishing(tree, taken.node, &there);
            let mut inner = lock(&self.inner);
            if !self.is_current(generation) {
                return;
            }
            for (node, count) in counted {
                if let Some(&place) = ready.comparison.by_node.get(&node) {
                    inner.vanishing[place] = Some(count);
                }
            }
            drop(inner);
            bell.ring();
        }
    }

    /// Reads both files of a conflict and says whether they are equal.
    pub fn compare_contents(
        self: &Arc<Self>,
        shared: &Arc<Shared>,
        version: u64,
        conflict: usize,
    ) -> bool {
        let mut inner = lock(&self.inner);
        let ready = inner.ready.clone().filter(|_| self.is_current(version));
        let Some(ready) = ready else {
            return false;
        };
        let Some(taken) = ready.comparison.taken.get(conflict) else {
            return false;
        };
        let both = [taken.conflict.from.kind, taken.conflict.to.kind];
        if both != [crate::entry::Kind::File; 2] || inner.contents[conflict] == Contents::Comparing
        {
            return false;
        }
        inner.contents[conflict] = Contents::Comparing;
        drop(inner);
        let (plan, shared, conflict_of) = (self.clone(), shared.clone(), taken.conflict.clone());
        let helper = thread::spawn(move || {
            let go_on = &mut || plan.is_current(version);
            let (source, target) = (&conflict_of.source, &conflict_of.target);
            let result = match archive::is_inside(source) {
                true => archive::has_contents(source, target, go_on).map_err(|_| ()),
                false => same_contents(source, target, go_on).map_err(|_| ()),
            };
            let mut inner = lock(&plan.inner);
            if plan.is_current(version) {
                inner.contents[conflict] = match result {
                    Ok(true) => Contents::Same,
                    Ok(false) => Contents::Different,
                    Err(_) => Contents::Unreadable,
                };
                drop(inner);
                shared.bell.ring();
            }
        });
        let mut helpers = lock(&self.helpers);
        helpers.retain(|helper| !helper.is_finished());
        helpers.push(helper);
        true
    }
}

impl Inner {
    fn forget_comparison(&mut self) {
        self.state = PlanState::Counting;
        self.ready = None;
        self.easy = None;
        self.answers.clear();
        self.contents.clear();
        self.vanishing.clear();
        self.to_do = None;
        self.replace_for_good = false;
    }

    fn set_places(&mut self, comparison: &Comparison) {
        self.from.clone_from(&comparison.volumes);
        // All sources go to one folder.
        if let Some(destination) = comparison.destinations.first() {
            self.to = Some(destination.volume.clone());
            self.has_trash = destination.has_trash;
            self.makes_destination = destination.is_missing;
        }
    }

    /// Whether nothing but names will change, as far as anybody can tell already.
    fn is_near(&self, kind: TransferKind) -> bool {
        let same = |from: &Volume, to: &Volume| (from.mount, from.device) == (to.mount, to.device);
        kind == TransferKind::Move
            && self.to.as_ref().is_some_and(|to| {
                !self.from.is_empty() && self.from.iter().all(|from| same(from, to))
            })
    }
}

/// What an order leaves out.
pub fn pattern_of(manner: &Manner) -> Option<Pattern> {
    Some(Pattern::of_names(&manner.without)).filter(|pattern| !pattern.is_empty())
}

/// Files in a folder at the destination that the source does not have: for the folder itself and for
/// each folder in it that is on both sides, by the node of the source.
fn vanishing(tree: &Tree, top: u32, there: &Tree) -> Vec<(u32, u64)> {
    let mut same: Vec<Option<u32>> = vec![None; there.nodes().len()];
    let mut missing: Vec<u64> = vec![0; there.nodes().len()];
    same[0] = Some(top);
    for index in 0..there.len() {
        let is_folder = there.node(index).is_folder();
        let source = same[index as usize].filter(|&node| tree.node(node).is_folder());
        match source {
            Some(source) if is_folder => {
                let names: HashMap<&OsStr, u32> = tree
                    .children(source)
                    .map(|child| (tree.name(child), child))
                    .collect();
                for child in there.children(index) {
                    same[child as usize] = names.get(there.name(child)).copied();
                }
            }
            _ => {}
        }
        if !is_folder && same[index as usize].is_none() {
            missing[index as usize] = 1;
        }
    }
    for index in (1..there.len()).rev() {
        let count = missing[index as usize];
        missing[there.node(index).parent as usize] += count;
    }
    let folders = (0..there.len()).filter(|&index| there.node(index).is_folder());
    folders
        .filter_map(|index| {
            let source = same[index as usize].filter(|&node| tree.node(node).is_folder())?;
            Some((source, missing[index as usize]))
        })
        .collect()
}

/// Opens a file that is no link.
pub fn open_file(path: &Path) -> sys::Result<OwnedFd> {
    let (folder, name) = split(path).ok_or(rustix::io::Errno::INVAL)?;
    sys::open_to_read(sys::open_folder(folder)?, name)
}

/// Whether two files have the same bytes. An error if `go_on` said no.
pub fn same_contents(a: &Path, b: &Path, go_on: &mut dyn FnMut() -> bool) -> sys::Result<bool> {
    let (a, b) = (open_file(a)?, open_file(b)?);
    same_bytes(&a, &b, go_on)
}

/// The same for two open files.
pub fn same_bytes(a: &OwnedFd, b: &OwnedFd, go_on: &mut dyn FnMut() -> bool) -> sys::Result<bool> {
    const STEP: usize = 1 << 20;
    if sys::info_of(a.as_fd())?.item.size != sys::info_of(b.as_fd())?.item.size {
        return Ok(false);
    }
    let read = |file: &OwnedFd, buffer: &mut [u8], at: u64| {
        let mut length = 0;
        while length < buffer.len() {
            match pread(file, &mut buffer[length..], at + length as u64) {
                Ok(0) => break,
                Ok(count) => length += count,
                Err(rustix::io::Errno::INTR) => {}
                Err(error) => return Err(error),
            }
        }
        Ok(length)
    };
    let (mut left, mut right) = (vec![0; STEP], vec![0; STEP]);
    let mut at = 0;
    loop {
        if !go_on() {
            return Err(rustix::io::Errno::CANCELED);
        }
        let length = read(a, &mut left, at)?;
        if read(b, &mut right, at)? != length || left[..length] != right[..length] {
            return Ok(false);
        }
        if length < STEP {
            return Ok(true);
        }
        at += length as u64;
    }
}
