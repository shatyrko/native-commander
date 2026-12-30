//! Copying and moving.
//!
//! Every file takes the same way:
//!
//! 1. Its contents and details are written under an unfinished name in the destination folder.
//! 2. It waits in a short line until its data has left the memory for the disk. The line is kept so
//!    short that it holds about a fifth of a second of work. This is what the progress counts.
//! 3. It gets its real name, in one step that fails if the name is taken.
//! 4. If it is a move, it waits with others until the disk has confirmed everything. Then it is read back
//!    from the disk. Only if it is the same, and the source has not changed, the source is removed.
//!    A copy that has to be checked goes the same way, but its source stays.
//!
//! Folders wait in the same lines behind their contents. What comes out of an archive has already done the
//! first two steps in [`unpack`] when its turn comes.

mod unpack;

use std::collections::{BTreeSet, HashMap, HashSet, VecDeque};
use std::ffi::{CString, OsStr, OsString};
use std::os::fd::OwnedFd;
use std::os::unix::ffi::{OsStrExt, OsStringExt};
use std::path::{Path, PathBuf};
use std::rc::Rc;
use std::sync::atomic::Ordering::Relaxed;
use std::sync::{Arc, mpsc};
use std::thread;
use std::time::{Duration, Instant};

use rustix::fs::{readlinkat, symlinkat};
use rustix::io::Errno;

use super::compare::{
    Comparison, Goal, Named, Order, default_answer, folders_above, is_only_another_case, relate,
    relate_packed, side_of,
};
use super::copy::{Contents, Pace, copy_details, copy_link_details};
use super::delete::remove_tree;
use super::job::{Again, Halt, Outcome, View, Worker, lock};
use super::journal::{Decided, Fact, Part};
use super::names::free_names;
use super::plan::{same_bytes, same_contents};
use super::rename::change_case;
use super::sys::{self, Info, Item};
use super::tree::{Found, Key, OUTSIDE, OpenFolders, SourceWay, Tree, Way, parent_of, split};
use super::types::{
    Answer, Check, Conflict, Failure, FailureKind, JobState, Manner, NoteKind, Relation,
    TransferKind,
};
use crate::entry::Kind;
use unpack::Unpacked;

/// A copy that needs less than this may start while others use the disk.
const SMALL_BYTES: u64 = 64 << 20;
const SMALL_FILES: u64 = 500;

/// How much may be on its way to the disk: a fifth of a second of work, within these limits.
const LEAST_IN_FLIGHT: u64 = 1 << 20;
const MOST_IN_FLIGHT: u64 = 64 << 20;
/// Each file in the line is open.
const MOST_FILES_IN_FLIGHT: usize = 64;

/// After this much, a move asks the disk to confirm and removes the sources.
const SETTLE_BYTES: u64 = 256 << 20;
const SETTLE_FILES: usize = 500;

/// After this much, a copy does the same to know what it need not look at again after a power cut.
const MARK_BYTES: u64 = 4 << 30;
const MARK_FILES: usize = 20_000;

/// A slow disk makes the beginning of a large file safe this often.
const PART_TIME: Duration = Duration::from_secs(10);

/// How long copies are still read back after a person has cancelled the job.
const LAST_CHECKS: Duration = Duration::from_secs(3);

/// Up to this many new files are confirmed one by one. Asking for the whole disk would also wait for
/// what other programs have written.
const FEW_FILES: usize = 16;

/// How a transfer behaves when it is not a person who watches it.
#[derive(Clone, Debug, Default)]
pub struct Options {
    /// A name that is taken unexpectedly is a failure and not a question.
    pub never_ask: bool,
    /// The person agreed that what is replaced is deleted where there is no trash.
    pub replace_for_good: bool,
    /// What an earlier, interrupted run has already put at the destination, by its path there.
    pub ours: HashMap<PathBuf, Ours>,
    /// Sources that already got another name, with their new path.
    pub aliases: HashMap<PathBuf, PathBuf>,
    /// Those of `ours` that the disk may have lost, because the system was restarted before it had
    /// confirmed them.
    pub doubtful: HashSet<PathBuf>,
    /// Large files of an earlier run that can be continued, by their source.
    pub parts: HashMap<PathBuf, Part>,
    /// Folders around the sources of a second try. The first one could not remove them, because these
    /// sources were still in them.
    pub around: BTreeSet<PathBuf>,
    /// What the same job has counted before.
    pub before: Found,
    /// The sources were not looked into. A folder that turns out to need more than a new name is left
    /// for a second transfer.
    pub is_shallow: bool,
}

/// What a person has decided, for the journal. The usual answers need not be written down.
pub fn decisions(
    comparison: &Comparison,
    answers: &[Option<Answer>],
    kind: TransferKind,
) -> Vec<Decided> {
    let pairs = comparison.taken.iter().zip(answers);
    pairs
        .filter(|(taken, answer)| **answer != default_answer(taken.conflict.relation, kind))
        .filter_map(|(taken, answer)| {
            Some(Decided {
                target: taken.conflict.target.clone(),
                answer: (*answer)?,
                item: taken.item,
            })
        })
        .collect()
}

/// Something that an earlier run of the same job made.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Ours {
    File(Item),
    Folder(u64),
}

/// Why something ends early: everything, or one item.
enum Stop {
    Halt(Halt),
    Fail(Failure),
}

impl From<Halt> for Stop {
    fn from(halt: Halt) -> Self {
        Self::Halt(halt)
    }
}

type Step<T> = Result<T, Stop>;

/// Which name something should get.
#[derive(Clone, Debug)]
enum Want {
    /// The expected one.
    Expected,
    /// The expected one or, if it is taken, the next free one.
    Free,
    /// The expected one, and exactly this thing that has it now goes to the trash.
    Replace(Item),
}

/// A complete file or link that has no name yet.
struct Finished {
    node: u32,
    unfinished: OsString,
    /// The new file.
    item: Item,
    /// The source as it was when it was opened.
    source: Item,
    /// It has the same blocks on the disk as its source.
    is_shared: bool,
    want: Want,
}

/// Something in the line to the disk.
enum Flying {
    Part {
        node: u32,
        file: Rc<OwnedFd>,
        offset: u64,
        length: u64,
    },
    File(Finished),
    /// Everything in this folder is in the line before it.
    Folder(u32),
}

/// What is left to do when the disk has confirmed a copy: to read it back, and to remove its source.
enum Leaving {
    File(Copied),
    Folder(u32),
}

/// A copy that has its name.
struct Copied {
    node: u32,
    source: Item,
    copy: Item,
    is_shared: bool,
    /// The number of the fact about it.
    fact: usize,
}

/// A question that a person has to answer.
struct Pending {
    node: u32,
    /// What has the name. The answer is about this and nothing else.
    target: Item,
    /// The copy, if it was complete before the name was found taken.
    file: Option<Finished>,
}

/// A folder that will replace another one as a whole. It has an unfinished name until it is complete.
struct Whole {
    node: u32,
    unfinished: OsString,
    target: Item,
    first_fact: usize,
}

/// A folder at the destination.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
enum Place {
    Destination(usize),
    Inside(u32),
}

/// Goes into a folder, or past it.
#[derive(Clone, Copy, PartialEq, Eq)]
enum Next {
    Into,
    Past,
}

/// What an attempt to rename came to.
enum Renamed {
    Done,
    /// It is on another file system and has to be copied.
    Far,
    /// The name is taken by a folder, and this is a folder too.
    Merge,
    /// It was asked about or left out.
    Settled,
}

pub struct Transfer<'w> {
    worker: &'w mut Worker,
    kind: TransferKind,
    manner: Manner,
    tree: Arc<Tree>,
    view: Arc<View>,
    comparison: Arc<Comparison>,
    options: Options,
    sources: OpenFolders,
    targets: OpenFolders,
    /// By source: whether its files keep their numbers; the same for its destination.
    stable_from: Vec<bool>,
    stable_to: Vec<bool>,
    /// Folders at the destination, by node. They must stay the same folders until the end.
    target_ids: HashMap<u32, (u64, u64)>,
    /// Folders that this job made. They get the details of their sources at the end.
    made: HashSet<u32>,
    /// Folders in which nothing can be yet, because this run has just made them.
    empty: HashSet<u32>,
    /// What to do about names that are known to be taken.
    choices: HashMap<u32, (Option<Answer>, Item)>,
    questions: HashMap<u32, Pending>,
    /// Folders whose contents are being worked on.
    open: Vec<u32>,
    /// Folders that cannot be completed before a question is answered.
    held: Vec<u32>,
    whole: Option<Whole>,
    line: VecDeque<Flying>,
    in_flight: u64,
    files_in_flight: usize,
    /// Files of which a part could not be written.
    bad: HashMap<u32, Errno>,
    /// The large file that is being copied.
    large: Option<Large>,
    /// How much the disk has taken since when, to choose the length of the line.
    landed: (Instant, u64),
    most_in_flight: u64,
    leaving: VecDeque<Leaving>,
    leaving_bytes: u64,
    /// Until when copies are read back, if the job has to end.
    check_until: Option<Instant>,
    /// New files that the disk has not confirmed, up to `FEW_FILES`, and whether there are more.
    fresh: Vec<u32>,
    many_fresh: bool,
    /// Files and bytes since the last mark of a copy.
    unmarked: (usize, u64),
    pace: Pace,
    buffer: Vec<u8>,
    /// Pairs of devices between which files cannot share blocks or be copied by the system.
    no_clones: HashSet<(u64, u64)>,
    no_ranges: HashSet<(u64, u64)>,
    again: Vec<(PathBuf, Goal)>,
    again_ours: HashMap<PathBuf, Ours>,
    again_around: BTreeSet<PathBuf>,
    left: Vec<usize>,
    /// What came out of archives.
    unpacked: Unpacked,
    /// Folders that the journal knows as places with something unfinished.
    known_places: HashSet<Place>,
}

impl<'w> Transfer<'w> {
    /// `answers` are in the order of the taken names in `comparison`.
    pub fn new(
        worker: &'w mut Worker,
        order: Order,
        tree: Arc<Tree>,
        comparison: Arc<Comparison>,
        answers: &[Option<Answer>],
        options: Options,
    ) -> Self {
        let places = comparison
            .destination_of
            .iter()
            .map(|&place| comparison.destinations[place].id)
            .collect();
        let view = Arc::new(View::new(tree.clone(), order.goals, places));
        worker.needs(comparison.all_volumes());
        let mut choices: HashMap<u32, (Option<Answer>, Item)> = HashMap::new();
        for (taken, answer) in comparison.taken.iter().zip(answers) {
            choices.insert(taken.node, (*answer, taken.item));
        }
        let stable_from = comparison
            .volume_of
            .iter()
            .map(|&volume| comparison.volumes[volume].stable_ids)
            .collect();
        let stable_to = comparison
            .destination_of
            .iter()
            .map(|&place| comparison.destinations[place].volume.stable_ids)
            .collect();
        Self {
            worker,
            kind: order.kind,
            manner: order.manner,
            view,
            options,
            sources: OpenFolders::default(),
            targets: OpenFolders::default(),
            stable_from,
            stable_to,
            target_ids: HashMap::new(),
            made: HashSet::new(),
            empty: HashSet::new(),
            choices,
            questions: HashMap::new(),
            open: Vec::new(),
            held: Vec::new(),
            whole: None,
            line: VecDeque::new(),
            in_flight: 0,
            files_in_flight: 0,
            bad: HashMap::new(),
            large: None,
            landed: (Instant::now(), 0),
            most_in_flight: LEAST_IN_FLIGHT,
            leaving: VecDeque::new(),
            leaving_bytes: 0,
            check_until: None,
            fresh: Vec::new(),
            many_fresh: false,
            unmarked: (0, 0),
            pace: Pace::default(),
            buffer: Vec::new(),
            no_clones: HashSet::new(),
            no_ranges: HashSet::new(),
            again: Vec::new(),
            again_ours: HashMap::new(),
            again_around: BTreeSet::new(),
            left: Vec::new(),
            unpacked: Unpacked::default(),
            known_places: HashSet::new(),
            tree,
            comparison,
        }
    }

    /// Does everything. The failures are in the job afterwards. Returns the sources that are left for a
    /// second transfer.
    pub fn run(mut self, answers: &[Option<Answer>]) -> Result<Vec<usize>, Halt> {
        let result = self.run_all(answers);
        // The last thing that did not work may have been the end of the disk.
        let result = match self.worker.job.halt() {
            Some(Halt::Away) => Err(Halt::Away),
            _ => result,
        };
        if let Err(halt) = result {
            self.wind_down(halt);
        }
        if !matches!(result, Err(Halt::Quitting | Halt::Away)) {
            self.remove_unpacked();
        }
        let again = std::mem::take(&mut self.again);
        if !again.is_empty() && !self.options.never_ask {
            let options = Options {
                ours: std::mem::take(&mut self.again_ours),
                replace_for_good: self.options.replace_for_good,
                around: std::mem::take(&mut self.again_around),
                ..Options::default()
            };
            let again = Again::Transfer(self.kind, self.manner.clone(), again, Box::new(options));
            self.worker.job.try_again_with(again);
        }
        result.map(|()| self.left)
    }

    fn run_all(&mut self, answers: &[Option<Answer>]) -> Result<(), Halt> {
        let (now, before) = (self.tree.total(), self.options.before);
        let total = Found {
            files: now.files + before.files,
            folders: now.folders + before.folders,
            bytes: now.bytes + before.bytes,
            ..now
        };
        self.worker.job.set_totals(total, false);
        self.worker.job.set_view(self.view.clone());
        self.take_turn(answers)?;
        self.unpack_archives()?;
        for index in 0..self.tree.tops().len() {
            self.walk(self.tree.tops()[index])?;
        }
        self.land_all()?;
        self.settle()?;
        while !self.questions.is_empty() {
            for (question, answer) in self.worker.wait_for_answers()? {
                if let Some(pending) = self.questions.remove(&question) {
                    self.answered(pending, answer)?;
                }
            }
            self.land_all()?;
            self.complete_held()?;
            self.land_all()?;
            self.settle()?;
        }
        self.remove_folders_around();
        self.report_refused();
        self.confirm_the_rest()
    }

    /// Small copies and everything that only renames start at once. Others take turns.
    fn take_turn(&mut self, answers: &[Option<Answer>]) -> Result<(), Halt> {
        let tops = 0..self.tree.tops().len();
        let far: Vec<usize> = tops.filter(|&top| !self.comparison.near[top]).collect();
        let to_do = self.comparison.to_do(&self.tree, answers);
        if far.is_empty() || (to_do.bytes < SMALL_BYTES && to_do.files < SMALL_FILES) {
            return self.worker.check();
        }
        if let Some(journal) = &mut self.worker.journal {
            journal.save();
        }
        let mut disks = Vec::new();
        for top in far {
            let from = &self.comparison.volumes[self.comparison.volume_of[top]];
            let to = &self.comparison.destinations[self.comparison.destination_of[top]].volume;
            for disk in from.disks.iter().chain(&to.disks) {
                if !disks.contains(disk) {
                    disks.push(disk.clone());
                }
            }
        }
        self.worker.use_disks(disks)
    }

    // ---- Folders, names and paths --------------------------------------------------------------

    fn top(&self, node: u32) -> usize {
        self.tree.top_of(node)
    }

    /// The folder in which the source of a node is.
    fn source_folder(&mut self, node: u32) -> Step<Rc<OwnedFd>> {
        debug_assert!(!self.is_packed(node), "it is in an archive");
        let way = SourceWay {
            tree: &self.tree,
            stable_ids: &self.stable_from,
        };
        self.sources
            .get(&self.tree, parent_of(&self.tree, node), &way)
            .map_err(|error| self.source_failed(node, error))
    }

    /// The folder in which the copy of a node will be.
    fn target_folder(&mut self, node: u32) -> Step<Rc<OwnedFd>> {
        self.target_of(parent_of(&self.tree, node))
            .map_err(|error| self.target_failed(node, error))
    }

    fn target_of(&mut self, key: Key) -> sys::Result<Rc<OwnedFd>> {
        let way = TargetWay {
            worker: self.worker,
            view: &self.view,
            whole: self.whole.as_ref(),
            ids: &self.target_ids,
            stable: &self.stable_to,
        };
        self.targets.get(&self.tree, key, &way)
    }

    /// The full path that a node has, or will have, at the destination.
    fn target_path(&self, node: u32) -> PathBuf {
        let mut names = Vec::new();
        let mut at = node;
        loop {
            names.push(self.view.name(at));
            match parent_of(&self.tree, at) {
                Key::Node(parent) => at = parent,
                Key::Outside(top) => {
                    let mut path = self.view.goals[top].folder.clone();
                    path.extend(names.iter().rev());
                    return path;
                }
            }
        }
    }

    fn target_folder_path(&self, node: u32) -> PathBuf {
        match parent_of(&self.tree, node) {
            Key::Outside(top) => self.view.goals[top].folder.clone(),
            Key::Node(parent) => self.target_path(parent),
        }
    }

    /// A name for the unfinished copy of a node. After a crash, the journal says where to look for it.
    fn unfinished_name(&mut self, node: u32) -> OsString {
        let place = match parent_of(&self.tree, node) {
            Key::Outside(top) => Place::Destination(self.comparison.destination_of[top]),
            Key::Node(parent) => Place::Inside(parent),
        };
        if self.known_places.insert(place) {
            let path = self.target_folder_path(node);
            if let Some(journal) = &mut self.worker.journal {
                journal.works_in(&path);
            }
        }
        self.worker.unfinished_name()
    }

    fn source_failed(&self, node: u32, error: Errno) -> Stop {
        Stop::Fail(Failure::system(self.tree.path(node), error))
    }

    fn target_failed(&self, node: u32, error: Errno) -> Stop {
        Stop::Fail(Failure::system(self.target_path(node), error))
    }

    /// The node will get this name if it is free. If it is not the expected one, the journal has to know
    /// before: after a crash nobody could tell whose file `photo (2).jpg` is.
    fn try_name(&mut self, node: u32, name: &OsStr) {
        if self.view.name(node) != name {
            let target = self.target_folder_path(node).join(name);
            if let Some(journal) = &mut self.worker.journal {
                journal.alias(&self.tree.path(node), &target);
            }
        }
    }

    /// The node has got this name.
    fn rename_node(&mut self, node: u32, name: &OsStr) {
        if self.view.name(node) != name {
            lock(&self.view.names).insert(node, name.to_owned());
        }
    }

    // ---- What became of a node -----------------------------------------------------------------

    fn finished(&mut self, node: u32) {
        self.view.finish(node, Outcome::Done);
        if self.tree.node(node).parent == OUTSIDE {
            self.worker.job.add_created(self.target_path(node));
        }
        self.worker.job.moved_on();
    }

    /// The node with everything in it is left out.
    fn skip(&mut self, node: u32) {
        if self.is_packed(node) {
            self.forget_bytes(node);
        }
        let found = self.tree.node(node);
        self.worker
            .job
            .files
            .skipped
            .fetch_add(found.files, Relaxed);
        self.worker.job.bytes.skipped.fetch_add(found.size, Relaxed);
        self.view.finish(node, Outcome::Skipped);
        self.worker.job.moved_on();
    }

    /// The node with everything in it did not work.
    fn fail(&mut self, node: u32, failure: Failure) {
        if self.worker.went_away(&failure) {
            return;
        }
        if self.is_packed(node) {
            self.forget_bytes(node);
        }
        let found = self.tree.node(node);
        self.view.take_back(node);
        self.worker.job.files.failed.fetch_add(found.files, Relaxed);
        self.worker.job.bytes.failed.fetch_add(found.size, Relaxed);
        self.view.finish(node, Outcome::Failed);
        self.remember_for_again(node);
        self.worker.job.fail(failure, self.top(node));
    }

    /// Something around a node did not work, although the node itself was counted already.
    fn fail_afterwards(&mut self, node: u32, failure: Failure) {
        if self.worker.went_away(&failure) {
            return;
        }
        self.remember_for_again(node);
        self.worker.job.fail(failure, self.top(node));
    }

    fn remember_for_again(&mut self, node: u32) {
        let goal = Goal {
            folder: self.target_folder_path(node),
            name: self.view.name(node),
        };
        self.again.push((self.tree.path(node), goal));
        if self.kind == TransferKind::Move {
            let mut above = self.tree.node(node).parent;
            while above != OUTSIDE && self.again_around.insert(self.tree.path(above)) {
                above = self.tree.node(above).parent;
            }
            // What this second try could not do is left for a third one.
            self.again_around.append(&mut self.options.around.clone());
        }
    }

    // ---- The walk ------------------------------------------------------------------------------

    /// Works on a node and everything in it.
    fn walk(&mut self, top: u32) -> Result<(), Halt> {
        let base = self.open.len();
        let end = self.tree.node(top).end;
        let mut node = top;
        while node < end {
            self.close_until(base, node)?;
            self.settle_if_much()?;
            node = match self.visit(node) {
                Ok(Next::Into) => {
                    self.open.push(node);
                    node + 1
                }
                Ok(Next::Past) => self.tree.node(node).end,
                Err(Stop::Halt(halt)) => return Err(halt),
                Err(Stop::Fail(failure)) => {
                    self.fail(node, failure);
                    self.tree.node(node).end
                }
            };
        }
        self.close_until(base, end)
    }

    /// Sends the folders that are complete into the line.
    fn close_until(&mut self, base: usize, node: u32) -> Result<(), Halt> {
        while self.open.len() > base {
            let folder = self.open[self.open.len() - 1];
            if node < self.tree.node(folder).end {
                break;
            }
            self.open.pop();
            self.line.push_back(Flying::Folder(folder));
            self.shorten_line()?;
        }
        Ok(())
    }

    fn visit(&mut self, node: u32) -> Step<Next> {
        self.worker.check()?;
        if let Some(blocked) = self.comparison.blocked.get(&node) {
            let path = self.tree.path(node);
            return Err(Stop::Fail(Failure::because(
                path,
                blocked.kind,
                blocked.reason,
            )));
        }
        if let Some(failure) = self.unpack_failure(node) {
            return Err(Stop::Fail(failure));
        }
        if let Some(error) = self.tree.node(node).trouble() {
            let is_folder = self.tree.node(node).is_folder();
            // Renaming needs no permission to read.
            if error == Errno::NOENT || (is_folder && !self.is_near(node)) {
                return Err(self.source_failed(node, error));
            }
        }
        if !self.options.aliases.is_empty() {
            let alias = self.options.aliases.get(&self.tree.path(node)).cloned();
            if let Some(name) = alias.as_deref().and_then(Path::file_name) {
                lock(&self.view.names).insert(node, name.to_owned());
                self.choices.remove(&node);
            }
        }
        if !self.options.ours.is_empty() {
            if let Some(next) = self.is_there_already(node)? {
                return Ok(next);
            }
        }
        let mut choice = self.choices.remove(&node);
        if matches!(parent_of(&self.tree, node), Key::Node(parent) if self.empty.contains(&parent))
        {
            // The answer was about something in a folder that will not be touched after all.
            choice = None;
        }
        let want = match choice {
            None if self.comparison.doubles.contains(&node) => Want::Free,
            None => Want::Expected,
            Some((None, target)) => {
                self.ask(node, target, None)?;
                return Ok(Next::Past);
            }
            Some((Some(Answer::Skip), _)) => {
                self.skip(node);
                return Ok(Next::Past);
            }
            Some((Some(Answer::KeepBoth), _)) => Want::Free,
            Some((Some(Answer::Merge), _)) => return self.merge(node),
            Some((Some(Answer::Replace | Answer::ReplaceWhole), target)) => Want::Replace(target),
        };
        if self.is_near(node) {
            match self.rename(node, &want)? {
                Renamed::Done | Renamed::Settled => return Ok(Next::Past),
                Renamed::Merge | Renamed::Far if self.options.is_shallow => {
                    self.left.push(self.top(node));
                    return Ok(Next::Past);
                }
                Renamed::Merge => return self.merge(node),
                Renamed::Far => {}
            }
        }
        match self.tree.node(node).kind {
            Kind::Folder => self.make_folder(node, want),
            Kind::File => self.copy_file(node, want).map(|()| Next::Past),
            Kind::Symlink => self.copy_link(node, want).map(|()| Next::Past),
            Kind::Other => match self.tree.node(node).trouble() {
                Some(error) => Err(self.source_failed(node, error)),
                None => Err(Stop::Fail(Failure::because(
                    self.tree.path(node),
                    FailureKind::NotPossible,
                    "a named pipe, a socket or a device cannot be copied",
                ))),
            },
        }
    }

    fn is_near(&self, node: u32) -> bool {
        self.comparison.near[self.top(node)]
    }

    /// Recognises what an earlier run of this job has finished.
    fn is_there_already(&mut self, node: u32) -> Step<Option<Next>> {
        let path = self.target_path(node);
        let Some(&ours) = self.options.ours.get(&path) else {
            return Ok(None);
        };
        let folder = self.target_folder(node)?;
        let Ok(there) = sys::info_at(&*folder, &self.view.name(node)) else {
            return Ok(None);
        };
        let stable = self.stable_to[self.top(node)];
        match ours {
            Ours::Folder(inode) => {
                if there.is_folder() && (there.item.inode == inode || !stable) {
                    self.made.insert(node);
                    return self.merge(node).map(Some);
                }
            }
            Ours::File(item) => {
                let name = self.view.name(node);
                let (source, relation) = self.relate_source(node, (&folder, &name, &there))?;
                let is_ours = is_same(&there.item, &item, stable);
                if self.options.doubtful.contains(&path) && self.is_damaged(node, &path, is_ours)? {
                    // Where numbers prove nothing, the same size and time have to do. Without this it
                    // would pass for a file that is there already.
                    let is_our_own = if stable {
                        there.item.inode == item.inode
                    } else {
                        is_ours
                    };
                    if is_our_own {
                        // Our own copy, which the disk has not kept. A new one takes its place.
                        self.choices
                            .insert(node, (Some(Answer::Replace), there.item));
                    }
                    return Ok(None);
                }
                if is_ours && relation == Relation::Identical {
                    self.choices.remove(&node);
                    self.worker.job.files.done.fetch_add(1, Relaxed);
                    self.add_bytes(node, self.tree.node(node).size);
                    self.finished(node);
                    let copied = Copied {
                        node,
                        source,
                        copy: there.item,
                        is_shared: false,
                        fact: usize::MAX,
                    };
                    self.leave_file(copied);
                    return Ok(Some(Next::Past));
                }
            }
        }
        Ok(None)
    }

    /// Whether a copy from before a restart of the system is not what it should be.
    fn is_damaged(&mut self, node: u32, copy: &Path, looks_right: bool) -> Step<bool> {
        if !looks_right || self.tree.node(node).kind != Kind::File {
            return Ok(!looks_right);
        }
        let job = self.worker.job.clone();
        let go_on = &mut || job.halt().is_none();
        let same = if self.is_packed(node) {
            self.is_like_unpacked(node, copy, go_on)
        } else {
            same_contents(&self.tree.path(node), copy, go_on)
        };
        self.worker.check()?;
        Ok(!same.unwrap_or(false))
    }

    fn volumes(&self, node: u32) -> (&super::volume::Volume, &super::volume::Volume) {
        let top = self.top(node);
        (
            &self.comparison.volumes[self.comparison.volume_of[top]],
            &self.comparison.destinations[self.comparison.destination_of[top]].volume,
        )
    }

    fn add_bytes(&self, node: u32, bytes: u64) {
        self.view.add(node, bytes);
        self.worker.job.bytes.done.fetch_add(bytes, Relaxed);
    }

    // ---- Folders -------------------------------------------------------------------------------

    /// The contents go into a folder that is there.
    fn merge(&mut self, node: u32) -> Step<Next> {
        let folder = self.target_folder(node)?;
        let name = self.view.name(node);
        let info = match sys::info_at(&*folder, &name) {
            // Somebody has removed it since.
            Err(Errno::NOENT) => return self.make_folder(node, Want::Expected),
            other => other.map_err(|error| self.target_failed(node, error))?,
        };
        if !info.is_folder() {
            // It was a folder when the plan was made.
            self.ask(node, info.item, None)?;
            return Ok(Next::Past);
        }
        if let Some(error) = self.tree.node(node).trouble() {
            return Err(self.source_failed(node, error));
        }
        self.enter_target(node, info.id());
        Ok(Next::Into)
    }

    fn enter_target(&mut self, node: u32, id: (u64, u64)) {
        self.target_ids.insert(node, id);
        lock(&self.view.folders).insert(id, node);
    }

    fn make_folder(&mut self, node: u32, want: Want) -> Step<Next> {
        if let Some(error) = self.tree.node(node).trouble() {
            return Err(self.source_failed(node, error));
        }
        let folder = self.target_folder(node)?;
        let expected = self.view.name(node);
        let info = match want {
            Want::Replace(target) => {
                let unfinished = self.unfinished_name(node);
                sys::create_folder(&*folder, &unfinished, 0o700)
                    .map_err(|error| self.target_failed(node, error))?;
                let path = self.target_folder_path(node).join(&unfinished);
                let first_fact = match &mut self.worker.journal {
                    Some(journal) => {
                        journal.whole_starts(&path);
                        journal.next_fact()
                    }
                    None => 0,
                };
                let info = sys::info_at(&*folder, &unfinished)
                    .map_err(|error| self.target_failed(node, error))?;
                self.whole = Some(Whole {
                    node,
                    unfinished,
                    target,
                    first_fact,
                });
                let path = self.target_path(node);
                self.worker.fact(&Fact::MadeFolder {
                    path,
                    inode: info.item.inode,
                });
                info
            }
            Want::Expected => {
                let path = self.target_folder_path(node).join(&expected);
                match self.worker.create_folder(&folder, &path, &expected, 0o700) {
                    Ok(info) => info,
                    Err(Errno::EXIST) => {
                        return match self.meet(node, None)? {
                            true => self.merge(node),
                            false => Ok(Next::Past),
                        };
                    }
                    Err(error) => return Err(self.target_failed(node, error)),
                }
            }
            Want::Free => {
                let names = std::iter::once(expected.clone()).chain(free_names(&expected, true));
                let around = self.target_folder_path(node);
                let mut made = Err(Errno::EXIST);
                for name in names {
                    let path = around.join(&name);
                    self.try_name(node, &name);
                    made = self.worker.create_folder(&folder, &path, &name, 0o700);
                    if !matches!(made, Err(Errno::EXIST)) {
                        self.rename_node(node, &name);
                        break;
                    }
                }
                made.map_err(|error| self.target_failed(node, error))?
            }
        };
        self.made.insert(node);
        self.empty.insert(node);
        self.enter_target(node, info.id());
        Ok(Next::Into)
    }

    /// Everything that was to go into the folder is there.
    fn complete_folder(&mut self, node: u32) -> Result<(), Halt> {
        let end = self.tree.node(node).end;
        if self
            .questions
            .values()
            .any(|q| (node..end).contains(&q.node))
        {
            self.held.push(node);
            return Ok(());
        }
        if self.made.contains(&node) {
            self.finish_details(node);
        }
        if self.whole.as_ref().is_some_and(|whole| whole.node == node) {
            if let Err(stop) = self.place_whole(node) {
                return self.absorb(node, stop);
            }
        }
        self.finished(node);
        self.leave_folder(node);
        Ok(())
    }

    /// A failure belongs to one item; everything else ends the job.
    fn absorb(&mut self, node: u32, stop: Stop) -> Result<(), Halt> {
        match stop {
            Stop::Halt(halt) => Err(halt),
            Stop::Fail(failure) => {
                self.fail(node, failure);
                Ok(())
            }
        }
    }

    fn finish_details(&mut self, node: u32) {
        let done: Step<bool> = (|| {
            let to = self
                .target_of(Key::Node(node))
                .map_err(|error| self.target_failed(node, error))?;
            if self.is_packed(node) {
                return Ok(self.finish_unpacked_folder(node, &to));
            }
            let outside = self.source_folder(node)?;
            let (from, info) = sys::open_folder_at(&*outside, self.tree.name(node))
                .and_then(|from| sys::info_of(&from).map(|info| (from, info)))
                .map_err(|error| self.source_failed(node, error))?;
            Ok(copy_details(&from, &to, &info))
        })();
        match done {
            Ok(true) => {}
            // It is done again when the disk is back.
            Err(Stop::Fail(failure)) if self.worker.went_away(&failure) => {}
            _ => self.details_lost(node),
        }
    }

    fn details_lost(&mut self, node: u32) {
        // FAT has no owners and permissions, and everybody who uses it knows.
        if self.volumes(node).1.names != super::volume::NameRules::Windows {
            let path = self.target_path(node);
            self.worker.job.note(NoteKind::Details, &path);
        }
    }

    /// Puts a complete new folder in the place of the old one, which goes to the trash.
    fn place_whole(&mut self, node: u32) -> Step<()> {
        let Some(whole) = self.whole.take() else {
            return Ok(());
        };
        let name = self.view.name(node);
        let folder = self.target_folder(node)?;
        let result = self.replace(node, &folder, &name, &whole.unfinished, whole.target, None);
        match result {
            Ok(_) => {
                if let Some(journal) = &mut self.worker.journal {
                    journal.whole_ends();
                }
                Ok(())
            }
            Err(Stop::Fail(failure)) if self.worker.went_away(&failure) => {
                Err(Stop::Halt(Halt::Away))
            }
            Err(stop) => {
                self.discard_whole(&folder, &whole);
                Err(stop)
            }
        }
    }

    /// Removes a new folder that will not replace anything after all.
    fn discard_whole(&mut self, folder: &OwnedFd, whole: &Whole) {
        let end = self.tree.node(whole.node).end;
        // What was in it was counted already and is gone again. Its sources are all still there.
        for node in whole.node..end {
            let job = &self.worker.job;
            let found = self.tree.node(node);
            match self.view.outcome(node) {
                Some(Outcome::Done) if !found.is_folder() => {
                    job.files.done.fetch_sub(1, Relaxed);
                    let bytes = self.view.take_back(node);
                    job.bytes.done.fetch_sub(bytes, Relaxed);
                }
                Some(Outcome::Failed) => {
                    job.files.failed.fetch_sub(found.files, Relaxed);
                    job.bytes.failed.fetch_sub(found.size, Relaxed);
                }
                _ => {}
            }
        }
        self.leaving.retain(|leaving| {
            let node = match leaving {
                Leaving::File(copied) => copied.node,
                Leaving::Folder(node) => *node,
            };
            !(whole.node..end).contains(&node)
        });
        self.fresh.retain(|node| !(whole.node..end).contains(node));
        let _ = remove_tree(folder, &whole.unfinished);
        if let Some(journal) = &mut self.worker.journal {
            let facts = whole.first_fact..journal.next_fact();
            journal.void_all(facts);
            journal.whole_ends();
        }
    }

    /// Works on the folders that waited for answers.
    fn complete_held(&mut self) -> Result<(), Halt> {
        for node in std::mem::take(&mut self.held) {
            self.complete_folder(node)?;
        }
        Ok(())
    }

    // ---- Taken names ---------------------------------------------------------------------------

    /// The expected name is taken although nobody knew. `true` if both are folders, so that the
    /// contents go into the one that is there. Otherwise the node is taken care of.
    fn meet(&mut self, node: u32, file: Option<Finished>) -> Step<bool> {
        let folder = self.target_folder(node)?;
        let name = self.view.name(node);
        let target =
            sys::info_at(&*folder, &name).map_err(|error| self.target_failed(node, error))?;
        let relation = self.relation(node, &folder, &name, &target)?;
        match default_answer(relation, self.kind) {
            Some(Answer::Merge) => return Ok(true),
            Some(Answer::Skip) => {
                self.discard(file);
                self.skip(node);
            }
            _ => self.ask(node, target.item, file)?,
        }
        Ok(false)
    }

    fn relation(
        &mut self,
        node: u32,
        folder: &OwnedFd,
        name: &OsStr,
        target: &Info,
    ) -> Step<Relation> {
        let related = self.relate_source(node, (folder, name, target))?;
        Ok(related.1)
    }

    /// How the source of a node compares to something at the destination, and what the source is now.
    fn relate_source(&mut self, node: u32, to: Named<'_>) -> Step<(Item, Relation)> {
        if let (Some(info), Some(packed)) = (self.packed_info(node), self.tree.packed_node(node)) {
            let relation = relate_packed((packed.0, packed.1), &info, to, self.volumes(node));
            return Ok((info.item, relation));
        }
        let folder = self.source_folder(node)?;
        let name = self.tree.name(node);
        let source =
            sys::info_at(&*folder, name).map_err(|error| self.source_failed(node, error))?;
        let relation = relate((&folder, name, &source), to, self.volumes(node));
        Ok((source.item, relation))
    }

    /// Puts a question to the person. Everything else goes on.
    fn ask(&mut self, node: u32, expected: Item, file: Option<Finished>) -> Step<()> {
        let folder = self.target_folder(node)?;
        let name = self.view.name(node);
        let target = match sys::info_at(&*folder, &name) {
            Ok(target) => target,
            Err(Errno::NOENT) => {
                // Whoever had the name is gone. So there is nothing to ask.
                self.choices.remove(&node);
                return match file {
                    Some(file) => Ok(self.place(Finished {
                        want: Want::Expected,
                        ..file
                    })?),
                    None => self.walk_again(node),
                };
            }
            Err(error) => {
                self.discard(file);
                return Err(self.target_failed(node, error));
            }
        };
        let _ = expected;
        if self.options.never_ask {
            self.discard(file);
            return Err(Stop::Fail(Failure::because(
                self.target_path(node),
                FailureKind::Taken,
                "the name is taken",
            )));
        }
        let relation = self.relation(node, &folder, &name, &target)?;
        let source_folder = self.real_folder(node)?;
        let holds_source =
            target.is_folder() && folders_above(&*source_folder).contains(&target.id());
        let found = self.tree.node(node);
        let mut from = side_of(&Info {
            kind: found.kind,
            item: found.item(),
            ..target
        });
        from.size = found.size;
        let conflict = Conflict {
            source: self.tree.path(node),
            target: self.target_path(node),
            relation,
            from,
            to: side_of(&target),
            holds_source,
        };
        let question = self.worker.job.ask(Arc::new(conflict));
        self.questions.insert(
            question,
            Pending {
                node,
                target: target.item,
                file,
            },
        );
        Ok(())
    }

    fn walk_again(&mut self, node: u32) -> Step<()> {
        Ok(self.walk(node)?)
    }

    fn answered(&mut self, pending: Pending, answer: Answer) -> Result<(), Halt> {
        let Pending { node, target, file } = pending;
        let path = self.target_path(node);
        if let Some(journal) = &mut self.worker.journal {
            journal.decided(&Decided {
                target: path,
                answer,
                item: target,
            });
        }
        let Some(file) = file else {
            self.choices.insert(node, (Some(answer), target));
            return self.walk(node);
        };
        let want = match answer {
            Answer::Skip | Answer::Merge => {
                self.discard(Some(file));
                self.skip(node);
                return Ok(());
            }
            Answer::KeepBoth => Want::Free,
            Answer::Replace | Answer::ReplaceWhole => Want::Replace(target),
        };
        self.place(Finished { want, ..file })
    }

    /// Removes a complete copy that nobody wants.
    fn discard(&mut self, file: Option<Finished>) {
        let Some(file) = file else {
            return;
        };
        if let Ok(folder) = self.target_folder(file.node) {
            let _ = sys::remove_file(&*folder, &file.unfinished);
        }
        let bytes = self.view.take_back(file.node);
        self.worker.job.bytes.done.fetch_sub(bytes, Relaxed);
    }

    // ---- Moving by renaming --------------------------------------------------------------------

    fn rename(&mut self, node: u32, want: &Want) -> Step<Renamed> {
        let from = self.source_folder(node)?;
        let old = self.tree.name(node).to_owned();
        let info = sys::info_at(&*from, &old).map_err(|error| self.source_failed(node, error))?;
        let to = self.target_folder(node)?;
        let expected = self.view.name(node);
        let source = self.tree.path(node);

        if let Want::Replace(target) = want {
            return self.rename_over(node, &info, (&from, &old), (&to, &expected), *target);
        }
        let is_free = matches!(want, Want::Free);
        let more = is_free.then(|| free_names(&expected, info.is_folder()));
        let names = std::iter::once(expected.clone()).chain(more.into_iter().flatten());
        for name in names {
            self.try_name(node, &name);
            let target = self.target_folder_path(node).join(&name);
            let fact = Fact::Moved {
                from: source.clone(),
                to: target,
                item: info.item,
            };
            let renamed = self.worker.rename_new(&fact, (&from, &old), (&to, &name));
            let mut result = renamed.map(|_| ());
            // The name may be taken by the file itself, written with other capital letters.
            if result == Err(Errno::EXIST)
                && is_same_folder(&from, &to)
                && is_only_another_case(&to, &old, &name)
            {
                let path = self.target_folder_path(node);
                result = change_case(self.worker, &to, &path, &old, &name);
            }
            if result.is_ok() {
                self.rename_node(node, &name);
                self.renamed(node);
                return Ok(Renamed::Done);
            }
            match result {
                Err(Errno::EXIST) if is_free => {}
                Err(Errno::EXIST) => {
                    return Ok(match self.meet(node, None)? {
                        true => Renamed::Merge,
                        false => Renamed::Settled,
                    });
                }
                Err(Errno::XDEV) => return Ok(Renamed::Far),
                Err(error) => return Err(self.source_failed(node, error)),
                Ok(()) => {}
            }
        }
        Err(self.target_failed(node, Errno::EXIST))
    }

    fn renamed(&mut self, node: u32) {
        let found = self.tree.node(node);
        self.worker.job.files.done.fetch_add(found.files, Relaxed);
        self.add_bytes(node, found.size);
        self.finished(node);
    }

    /// The old thing goes to the trash first. If the new one then cannot come, the old one comes back.
    fn rename_over(
        &mut self,
        node: u32,
        info: &Info,
        (from, old): (&OwnedFd, &OsStr),
        (to, name): (&OwnedFd, &OsStr),
        target: Item,
    ) -> Step<Renamed> {
        if !self.is_still(node, to, name, target)? {
            return Ok(Renamed::Settled);
        }
        // Before anything goes away: is this really the same file system?
        let probe = sys::info_of(to).map_err(|error| self.target_failed(node, error))?;
        if probe.device != info.device && !info.is_folder() {
            return Ok(Renamed::Far);
        }
        let path = self.target_folder_path(node);
        let aside = self.take_away(node, to, &path, name)?;
        let fact = Fact::Moved {
            from: self.tree.path(node),
            to: path.join(name),
            item: info.item,
        };
        match self.worker.rename_new(&fact, (from, old), (to, name)) {
            Ok(_) => {
                self.forget_aside(to, aside);
                self.renamed(node);
                Ok(Renamed::Done)
            }
            Err(error) => {
                self.bring_back(to, name, aside);
                match error {
                    Errno::XDEV => {
                        self.choices.insert(node, (Some(Answer::Replace), target));
                        Ok(Renamed::Far)
                    }
                    error => Err(self.source_failed(node, error)),
                }
            }
        }
    }

    /// Whether the name still belongs to what the person has seen. If not, the person is asked again.
    fn is_still(&mut self, node: u32, folder: &OwnedFd, name: &OsStr, target: Item) -> Step<bool> {
        match sys::info_at(folder, name) {
            Ok(now) if self.is_seen(node, &now, target) => Ok(true),
            Ok(now) => {
                self.ask(node, now.item, None)?;
                Ok(false)
            }
            Err(error) => Err(self.target_failed(node, error)),
        }
    }

    /// A folder is still the one that was seen when something in it has changed.
    fn is_seen(&self, node: u32, now: &Info, target: Item) -> bool {
        let stable = self.stable_to[self.top(node)];
        if now.is_folder() {
            now.item.inode == target.inode || !stable
        } else {
            is_same(&now.item, &target, stable)
        }
    }

    // ---- Replacing -----------------------------------------------------------------------------

    /// Takes something away from its name: into the trash or, if the person agreed to delete it, aside
    /// until the new one is there.
    fn take_away(&mut self, node: u32, folder: &OwnedFd, path: &Path, name: &OsStr) -> Step<Aside> {
        let info = sys::info_at(folder, name).map_err(|error| self.target_failed(node, error))?;
        if info.is_folder() && folders_above(&*self.real_folder(node)?).contains(&info.id()) {
            return Err(Stop::Fail(Failure::because(
                path.join(name),
                FailureKind::NotPossible,
                "it contains the source",
            )));
        }
        match self.worker.put_in_trash(folder, path, name) {
            Ok(place) => Ok(Aside::Trash(place, self.worker.last_trashed)),
            Err(failure) if self.may_delete(&failure) => {
                let aside = self.worker.aside_name();
                // After a crash, this line says that the old one has to come back.
                let fact = Fact::Moved {
                    from: path.join(name),
                    to: path.join(&aside),
                    item: info.item,
                };
                match self
                    .worker
                    .rename_new(&fact, (folder, name), (folder, &aside))
                {
                    Ok(fact) => Ok(Aside::Unfinished(aside, fact)),
                    Err(error) => Err(self.target_failed(node, error)),
                }
            }
            Err(failure) => Err(Stop::Fail(failure)),
        }
    }

    /// Whether the only trouble is that there is no trash, and the person has agreed to do without.
    fn may_delete(&self, failure: &Failure) -> bool {
        failure.kind == FailureKind::NoTrash && self.options.replace_for_good
    }

    fn forget_aside(&mut self, folder: &OwnedFd, aside: Aside) {
        if let Aside::Unfinished(name, fact) = aside {
            let _ = remove_tree(folder, &name);
            self.worker.void(fact);
        }
    }

    /// Whether the old one has its name again.
    fn bring_back(&mut self, folder: &OwnedFd, name: &OsStr, aside: Aside) -> bool {
        let (result, fact) = match aside {
            Aside::Unfinished(aside, fact) => (sys::rename_new(folder, &aside, folder, name), fact),
            Aside::Trash(place, fact) => (
                super::undo::restore(self.worker, &place, folder, name),
                fact,
            ),
        };
        if result.is_ok() {
            self.worker.void(fact);
        }
        result.is_ok()
    }

    /// Gives a complete new file or folder the name of an old one. A new folder has its fact already.
    /// Returns the number of the fact.
    fn replace(
        &mut self,
        node: u32,
        folder: &OwnedFd,
        name: &OsStr,
        new: &OsStr,
        target: Item,
        fact: Option<&Fact>,
    ) -> Step<usize> {
        let is_there = match sys::info_at(folder, name) {
            Err(Errno::NOENT) => false,
            Err(error) => return Err(self.target_failed(node, error)),
            Ok(now) if !self.is_seen(node, &now, target) => {
                return Err(Stop::Fail(Failure::because(
                    self.target_path(node),
                    FailureKind::Changed,
                    "it was changed in the meantime and was not replaced",
                )));
            }
            Ok(_) => true,
        };
        let path = self.target_folder_path(node);
        // Where files do not keep their numbers, nobody could tell after a crash whether two of them
        // have changed places. There, the old one has to leave before the new one comes.
        if is_there && self.stable_to[self.top(node)] {
            let number = fact.map(|fact| self.worker.fact(fact));
            let result = self.exchange(node, folder, &path, name, new);
            if let Ok(true) = result {
                return Ok(number.unwrap_or(usize::MAX));
            }
            let is_unsure =
                matches!(&result, Err(Stop::Fail(failure)) if self.worker.went_away(failure));
            if let (Some(number), false) = (number, is_unsure) {
                self.worker.void(number);
            }
            result?;
        }
        let aside = match is_there {
            true => Some(self.take_away(node, folder, &path, name)?),
            false => None,
        };
        let first = self.worker.next_fact();
        let renamed = match fact {
            Some(fact) => self.worker.rename_new(fact, (folder, new), (folder, name)),
            None => sys::rename_new(folder, new, folder, name).map(|()| usize::MAX),
        };
        let unsure = first..self.worker.next_fact();
        if let Some(aside) = aside {
            match renamed {
                Ok(_) => self.forget_aside(folder, aside),
                Err(_) => {
                    let is_back = self.bring_back(folder, name, aside);
                    if is_back && self.worker.job.halt() == Some(Halt::Away) {
                        // The name was free for the old one, so the new one never got it. Later they could
                        // be mistaken for each other.
                        for fact in unsure {
                            self.worker.void(fact);
                        }
                    }
                }
            }
        }
        renamed.map_err(|error| self.target_failed(node, error))
    }

    /// Lets the new one and the old one change places in one step. The old one is in the trash then, or
    /// gone if the person has agreed to that. `false` if the file system cannot do it.
    fn exchange(
        &mut self,
        node: u32,
        folder: &OwnedFd,
        path: &Path,
        name: &OsStr,
        new: &OsStr,
    ) -> Step<bool> {
        match self.worker.exchange_with_trash(folder, path, name, new) {
            Ok(place) => return Ok(place.is_some()),
            Err(failure) if self.may_delete(&failure) => {}
            Err(failure) => return Err(Stop::Fail(failure)),
        }
        let failed = |error| self.target_failed(node, error);
        if sys::exchange(folder, new, folder, name).map_err(failed)? {
            // The old one has the unfinished name of the new one now.
            let _ = remove_tree(folder, new);
            return Ok(true);
        }
        let is_file = |name| sys::info_at(folder, name).is_ok_and(|info| !info.is_folder());
        if is_file(name) && is_file(new) {
            sys::rename_over_file(folder, new, name).map_err(failed)?;
            return Ok(true);
        }
        Ok(false)
    }

    // ---- Files and links -----------------------------------------------------------------------

    /// Whether the name is free as far as anybody can tell now, so that a copy is worth its time.
    fn looks_free(&mut self, node: u32, folder: &OwnedFd, want: &Want) -> Step<bool> {
        let is_new = matches!(parent_of(&self.tree, node), Key::Node(parent) if self.empty.contains(&parent));
        if is_new || !matches!(want, Want::Expected) {
            return Ok(true);
        }
        match sys::info_at(folder, &self.view.name(node)) {
            Ok(_) => {
                self.meet(node, None)?;
                Ok(false)
            }
            Err(_) => Ok(true),
        }
    }

    fn copy_link(&mut self, node: u32, want: Want) -> Step<()> {
        let folder = self.target_folder(node)?;
        if !self.looks_free(node, &folder, &want)? {
            return Ok(());
        }
        let (info, text) = match (self.packed_info(node), self.tree.packed_node(node)) {
            (Some(info), Some((archive, id))) => {
                let link = archive.node(id).link.clone().unwrap_or_default();
                let link = CString::new(link.into_vec());
                (
                    info,
                    link.map_err(|_| self.source_failed(node, Errno::INVAL))?,
                )
            }
            _ => {
                let outside = self.source_folder(node)?;
                let name = self.tree.name(node);
                let from = |error| self.source_failed(node, error);
                let info = sys::info_at(&*outside, name).map_err(from)?;
                let text = match self.tree.disguised(node) {
                    Some(text) => CString::new(text.as_bytes()).map_err(|_| Errno::INVAL),
                    None => readlinkat(&*outside, name, Vec::new()),
                };
                (info, text.map_err(from)?)
            }
        };
        let unfinished = self.unfinished_name(node);
        symlinkat(text.as_c_str(), &*folder, &unfinished)
            .map_err(|error| self.target_failed(node, error))?;
        if !self.is_packed(node) && !copy_link_details(&*folder, &unfinished, &info) {
            self.details_lost(node);
        }
        let item = match sys::info_at(&*folder, &unfinished) {
            Ok(made) => made.item,
            Err(error) => return Err(self.target_failed(node, error)),
        };
        self.send(Finished {
            node,
            unfinished,
            item,
            source: info.item,
            is_shared: false,
            want,
        })
    }

    fn copy_file(&mut self, node: u32, want: Want) -> Step<()> {
        let folder = self.target_folder(node)?;
        if !self.looks_free(node, &folder, &want)? {
            return Ok(());
        }
        self.view.current.store(node, Relaxed);
        let unfinished = self.unfinished_name(node);
        let (outside, name) = if self.is_packed(node) {
            if self.take_unpacked(node, &folder, &unfinished)? {
                let made = sys::info_at(&*folder, &unfinished);
                let item = made.map_err(|error| self.target_failed(node, error))?.item;
                return self.send(Finished {
                    node,
                    unfinished,
                    item,
                    source: item,
                    is_shared: false,
                    want,
                });
            }
            self.forget_bytes(node);
            self.unpacked_file(node)?
        } else {
            (self.source_folder(node)?, self.tree.name(node).to_owned())
        };
        let from =
            sys::open_to_read(&*outside, &name).map_err(|error| self.source_failed(node, error))?;
        let info = sys::info_of(&from).map_err(|error| self.source_failed(node, error))?;
        if !self.is_packed(node) {
            self.correct_total(self.tree.node(node).size, info.item.size);
        }
        let begun = self.begun(node, &folder, &from, &info);
        let (unfinished, to, start) = match begun {
            Some(begun) => begun,
            None => {
                let to = sys::create_file(&*folder, &unfinished, 0o600)
                    .map_err(|error| self.target_failed(node, error))?;
                (unfinished, to, 0)
            }
        };
        let to = Rc::new(to);
        if info.item.size >= self.worker.shared.part_size && !self.is_packed(node) {
            self.large = Some(Large {
                node,
                path: self.target_folder_path(node).join(&unfinished),
                source: info.item,
                landed: start,
                safe: start,
                since: Instant::now(),
            });
        }
        let filled = self.fill(node, &from, &to, &info, start);
        let safe = self.large.take().map_or(0, |large| large.safe);
        match filled {
            Ok((item, is_shared)) => self.send(Finished {
                node,
                unfinished,
                item,
                source: info.item,
                is_shared,
                want,
            }),
            Err(stop) => {
                self.forget_parts(node);
                drop(to);
                let stop = match stop {
                    Stop::Fail(failure) if self.worker.went_away(&failure) => {
                        Stop::Halt(Halt::Away)
                    }
                    other => other,
                };
                // What can be continued stays. The journal knows it.
                if !matches!(stop, Stop::Halt(Halt::Quitting | Halt::Away)) || safe == 0 {
                    let _ = sys::remove_file(&*folder, &unfinished);
                }
                let bytes = self.view.take_back(node);
                self.worker.job.bytes.done.fetch_sub(bytes, Relaxed);
                self.correct_total(info.item.size, self.tree.node(node).size);
                Err(stop)
            }
        }
    }

    /// The beginning of a large file that an earlier run has left. `None` if there is none, or if it is not
    /// sure that it still belongs to this source.
    fn begun(
        &mut self,
        node: u32,
        folder: &OwnedFd,
        from: &OwnedFd,
        info: &Info,
    ) -> Option<(OsString, OwnedFd, u64)> {
        let part = self.options.parts.remove(&self.tree.path(node))?;
        let (place, name) = split(&part.path)?;
        let stable = self.stable_from[self.top(node)];
        let is_right = place == self.target_folder_path(node)
            && part.bytes <= info.item.size
            && is_same(&info.item, &part.source, stable);
        let to = is_right
            .then(|| sys::open_to_go_on(folder, name, part.bytes).ok())
            .flatten()
            .filter(|to| ends_the_same(from, to, part.bytes));
        match to {
            Some(to) => Some((name.to_owned(), to, part.bytes)),
            None => {
                let _ = sys::open_folder(place).and_then(|place| sys::remove_file(place, name));
                None
            }
        }
    }

    /// From time to time, the beginning of a large file is made safe. After a crash, or when the disk comes
    /// back, the copy goes on there.
    fn mark_large(&mut self, node: u32, to: &OwnedFd) -> Step<()> {
        let part_size = self.worker.shared.part_size;
        let Some(large) = &self.large else {
            return Ok(());
        };
        let new = large.landed - large.safe;
        let is_slow = new >= part_size / 16 && large.since.elapsed() >= PART_TIME;
        if new < part_size && !is_slow {
            return Ok(());
        }
        let file = to
            .try_clone()
            .map_err(|_| self.target_failed(node, Errno::MFILE))?;
        self.wait_for_disk(vec![file], false)?
            .map_err(|error| self.target_failed(node, error))?;
        if let (Some(large), Some(journal)) = (&mut self.large, &mut self.worker.journal) {
            (large.safe, large.since) = (large.landed, Instant::now());
            let part = Part {
                path: large.path.clone(),
                source: large.source,
                bytes: large.safe,
            };
            journal.part(&self.tree.path(node), &part);
        }
        Ok(())
    }

    /// The file has another size than when the sources were counted.
    fn correct_total(&self, known: u64, size: u64) {
        let total = &self.worker.job.bytes.total;
        if size > known {
            total.fetch_add(size - known, Relaxed);
        } else {
            total.fetch_sub(known - size, Relaxed);
        }
    }

    /// Writes the contents and the details of a file. The second result says whether both files have the
    /// same blocks.
    fn fill(
        &mut self,
        node: u32,
        from: &OwnedFd,
        to: &Rc<OwnedFd>,
        info: &Info,
        start: u64,
    ) -> Step<(Item, bool)> {
        let made = sys::info_of(&**to).map_err(|error| self.target_failed(node, error))?;
        let devices = (info.device, made.device);
        // Blocks can also be shared between two parts of one btrfs, which have different numbers.
        let volumes = self.volumes(node);
        let may_clone = info.item.size > 0
            && start == 0
            && (devices.0 == devices.1 || volumes.0.pool == volumes.1.pool)
            && !self.no_clones.contains(&devices);
        let mut cloned = false;
        if may_clone {
            match sys::clone_file(from, &**to) {
                Ok(()) => cloned = true,
                Err(Errno::NOSPC | Errno::DQUOT) => {
                    return Err(self.target_failed(node, Errno::NOSPC));
                }
                Err(_) => {
                    self.no_clones.insert(devices);
                }
            }
        }
        if cloned {
            self.add_bytes(node, info.item.size);
        } else {
            let by_system = !self.no_ranges.contains(&devices);
            let mut contents = Contents::new(info, start, by_system);
            self.add_bytes(node, start);
            let mut holes = info.item.size - start;
            loop {
                self.worker.check_part()?;
                let largest = usize::try_from(self.most_in_flight / 4).unwrap_or(usize::MAX);
                let step = contents
                    .step(
                        from,
                        to,
                        &mut self.pace,
                        largest.max(256 << 10),
                        &mut self.buffer,
                    )
                    .map_err(|error| self.copy_failed(node, from, error))?;
                let Some((offset, length)) = step else {
                    break;
                };
                holes = holes.saturating_sub(length);
                sys::start_writing(&**to, offset, length)
                    .map_err(|error| self.target_failed(node, error))?;
                self.line.push_back(Flying::Part {
                    node,
                    file: to.clone(),
                    offset,
                    length,
                });
                self.in_flight += length;
                self.shorten_line()?;
                if let Some(error) = self.bad.remove(&node) {
                    return Err(self.target_failed(node, error));
                }
                self.mark_large(node, to)?;
            }
            if contents.was_refused() {
                self.no_ranges.insert(devices);
            }
            // Holes need no work, but they belong to the size that everybody sees.
            self.add_bytes(node, holes);
        }

        let after = sys::info_of(from).map_err(|error| self.source_failed(node, error))?;
        if after.item != info.item {
            if self.kind == TransferKind::Move {
                return Err(Stop::Fail(Failure::because(
                    self.tree.path(node),
                    FailureKind::Changed,
                    "it was changed while it was being moved, so it stays where it was",
                )));
            }
            let path = self.tree.path(node);
            self.worker.job.note(NoteKind::ChangedMeanwhile, &path);
        }
        if !copy_details(from, to, info) {
            self.details_lost(node);
        }
        let made = sys::info_of(&**to).map_err(|error| self.target_failed(node, error))?;
        Ok((made.item, cloned))
    }

    /// Finds out which of the two sides an error belongs to.
    fn copy_failed(&self, node: u32, from: &OwnedFd, error: Errno) -> Stop {
        let mut byte = [0];
        let is_source = error == Errno::IO && rustix::io::pread(from, &mut byte, 0).is_err();
        if is_source {
            self.source_failed(node, error)
        } else {
            self.target_failed(node, error)
        }
    }

    // ---- The line to the disk ------------------------------------------------------------------

    fn send(&mut self, file: Finished) -> Step<()> {
        self.line.push_back(Flying::File(file));
        self.files_in_flight += 1;
        Ok(self.shorten_line()?)
    }

    fn shorten_line(&mut self) -> Result<(), Halt> {
        while self.in_flight > self.most_in_flight || self.files_in_flight > MOST_FILES_IN_FLIGHT {
            self.land_first()?;
            if self.worker.job.halt().is_some() {
                break;
            }
        }
        Ok(())
    }

    fn land_all(&mut self) -> Result<(), Halt> {
        while !self.line.is_empty() {
            self.worker.check()?;
            self.land_first()?;
        }
        Ok(())
    }

    /// Waits until the first in the line has reached the disk.
    fn land_first(&mut self) -> Result<(), Halt> {
        match self.line.pop_front() {
            None => {}
            Some(Flying::Part {
                node,
                file,
                offset,
                length,
            }) => {
                self.in_flight -= length;
                match sys::wait_until_written(&*file, offset, length) {
                    Ok(()) => {
                        self.add_bytes(node, length);
                        self.worker.job.moved_on();
                        // The parts of a file come one after the other, so everything before is there too.
                        if let Some(large) = self.large.as_mut().filter(|it| it.node == node) {
                            large.landed = offset + length;
                        }
                    }
                    Err(error) => {
                        self.bad.insert(node, error);
                    }
                }
                self.measure(length);
            }
            Some(Flying::Folder(node)) => self.complete_folder(node)?,
            Some(Flying::File(file)) => {
                self.files_in_flight -= 1;
                match self.bad.remove(&file.node) {
                    Some(error) => {
                        let node = file.node;
                        self.discard(Some(file));
                        let failure = Failure::system(self.target_path(node), error);
                        self.fail(node, failure);
                    }
                    None => self.place(file)?,
                }
            }
        }
        Ok(())
    }

    /// Makes the line as long as the disk is fast.
    fn measure(&mut self, length: u64) {
        self.landed.1 += length;
        let passed = self.landed.0.elapsed();
        if passed >= Duration::from_millis(40) {
            let fifth = self.landed.1 as f64 / passed.as_secs_f64() / 5.0;
            // Not all at once: one lucky moment says little.
            let next = (self.most_in_flight as f64 * 0.3 + fifth * 0.7) as u64;
            let next = next.max(self.most_in_flight / 2);
            self.most_in_flight = next.clamp(LEAST_IN_FLIGHT, MOST_IN_FLIGHT);
            self.landed = (Instant::now(), 0);
        }
    }

    fn forget_parts(&mut self, of: u32) {
        let mut length_gone = 0;
        self.line.retain(|flying| match flying {
            Flying::Part { node, length, .. } if *node == of => {
                length_gone += length;
                false
            }
            _ => true,
        });
        self.in_flight -= length_gone;
        self.bad.remove(&of);
    }

    // ---- Giving names --------------------------------------------------------------------------

    /// Gives a complete copy its real name.
    fn place(&mut self, file: Finished) -> Result<(), Halt> {
        let node = file.node;
        match self.try_to_place(file) {
            Ok(()) => Ok(()),
            Err(stop) => self.absorb(node, stop),
        }
    }

    fn try_to_place(&mut self, file: Finished) -> Step<()> {
        let node = file.node;
        let folder = self.target_folder(node)?;
        let expected = self.view.name(node);
        let path = self.target_folder_path(node);
        let is_free = matches!(file.want, Want::Free);
        let fact = |name: &OsStr| Fact::Placed {
            path: path.join(name),
            item: file.item,
        };
        if let Want::Replace(target) = file.want {
            let now = sys::info_at(&*folder, &expected);
            if now.is_ok_and(|now| !self.is_seen(node, &now, target)) {
                return self.ask(node, target, Some(file));
            }
            let (new, fact) = (&file.unfinished, fact(&expected));
            return match self.replace(node, &folder, &expected, new, target, Some(&fact)) {
                Ok(fact) => {
                    self.placed(&file, fact);
                    Ok(())
                }
                Err(stop) => {
                    self.discard(Some(file));
                    Err(stop)
                }
            };
        }
        let more = is_free.then(|| free_names(&expected, false));
        let names = std::iter::once(expected.clone()).chain(more.into_iter().flatten());
        for name in names {
            self.try_name(node, &name);
            let now = (&*folder, file.unfinished.as_os_str());
            let renamed = self.worker.rename_new(&fact(&name), now, (&folder, &name));
            match renamed {
                Ok(fact) => {
                    self.rename_node(node, &name);
                    self.placed(&file, fact);
                    return Ok(());
                }
                Err(Errno::EXIST) => {
                    if !is_free {
                        self.meet(node, Some(file))?;
                        return Ok(());
                    }
                }
                Err(error) => {
                    self.discard(Some(file));
                    return Err(self.target_failed(node, error));
                }
            }
        }
        Err(self.target_failed(node, Errno::EXIST))
    }

    fn placed(&mut self, file: &Finished, fact: usize) {
        self.worker.job.files.done.fetch_add(1, Relaxed);
        self.unmarked.0 += 1;
        self.unmarked.1 += file.item.size;
        if self.fresh.len() < FEW_FILES {
            self.fresh.push(file.node);
        } else {
            self.many_fresh = true;
        }
        self.finished(file.node);
        self.leave_file(Copied {
            node: file.node,
            source: file.source,
            copy: file.item,
            is_shared: file.is_shared,
            fact,
        });
    }

    // ---- The end of a move ---------------------------------------------------------------------

    fn leave_file(&mut self, copied: Copied) {
        if self.kind == TransferKind::Move || self.has_to_be_checked(&copied) {
            self.leaving_bytes += copied.source.size;
            self.leaving.push_back(Leaving::File(copied));
        }
    }

    fn leave_folder(&mut self, node: u32) {
        if self.kind == TransferKind::Move {
            self.leaving.push_back(Leaving::Folder(node));
        }
    }

    /// Between two files of a large job: lets the sources of what is safe go. A copy only marks how far
    /// it is safe, for the case that the power fails.
    fn settle_if_much(&mut self) -> Result<(), Halt> {
        if self.leaving_bytes >= SETTLE_BYTES || self.leaving.len() >= SETTLE_FILES {
            return self.settle();
        }
        let much = self.unmarked.0 >= MARK_FILES || self.unmarked.1 >= MARK_BYTES;
        if much && self.whole.is_none() && self.leaving.is_empty() {
            self.unmarked = (0, 0);
            // If the disk is in trouble, the next file or the end will say so.
            let _ = self.confirm()?;
        }
        Ok(())
    }

    /// Waits until the disk has confirmed all copies, reads them back, and removes the sources of a move.
    fn settle(&mut self) -> Result<(), Halt> {
        // A folder that replaces another one may still be thrown away, so its sources must stay.
        if self.leaving.is_empty() || self.whole.is_some() {
            return Ok(());
        }
        let confirmed = self.confirm()?;
        self.leaving_bytes = 0;
        self.unmarked = (0, 0);
        let result = self.settle_all(confirmed);
        self.worker.job.checking.store(false, Relaxed);
        result
    }

    fn settle_all(&mut self, confirmed: sys::Result<()>) -> Result<(), Halt> {
        while let Some(leaving) = self.leaving.pop_front() {
            match (leaving, confirmed) {
                (Leaving::File(copied), Ok(())) => {
                    let is_good = match self.is_good(&copied) {
                        Ok(is_good) => is_good,
                        Err(halt) => {
                            // Whoever cleans up decides about it.
                            self.leaving.push_front(Leaving::File(copied));
                            return Err(halt);
                        }
                    };
                    if is_good && self.kind == TransferKind::Move {
                        self.remove_source(copied.node, copied.source);
                    }
                }
                (Leaving::Folder(node), Ok(())) => self.remove_source_folder(node),
                (Leaving::File(copied), Err(error)) => {
                    let failure = Failure::system(self.target_path(copied.node), error);
                    self.fail_afterwards(copied.node, failure);
                }
                (Leaving::Folder(_), Err(_)) => {}
            }
        }
        Ok(())
    }

    // ---- Reading copies back -------------------------------------------------------------------

    fn has_to_be_checked(&self, copied: &Copied) -> bool {
        let wanted = match self.manner.check {
            Check::Never => false,
            Check::Moves => self.kind == TransferKind::Move,
            Check::Always => true,
        };
        wanted
            && !copied.is_shared
            && !self.is_packed(copied.node)
            && self.tree.node(copied.node).kind == Kind::File
    }

    /// Whether a copy can be trusted. One that is not the same as its source is removed, and both that and
    /// a copy that cannot be read are failures.
    fn is_good(&mut self, copied: &Copied) -> Result<bool, Halt> {
        if !self.has_to_be_checked(copied) {
            return Ok(true);
        }
        let node = copied.node;
        self.view.current.store(node, Relaxed);
        self.worker.job.checking.store(true, Relaxed);
        let same = self.compare_with_source(copied)?;
        let path = self.target_path(node);
        match same {
            Ok(true) => {
                self.worker.job.checked.fetch_add(1, Relaxed);
                self.worker.job.moved_on();
                Ok(true)
            }
            Ok(false) => {
                let removed = self
                    .target_folder(node)
                    .is_ok_and(|folder| sys::remove_file(&*folder, &self.view.name(node)).is_ok());
                if removed {
                    self.worker.void(copied.fact);
                }
                self.take_back_done(node);
                let reason = if removed {
                    "the copy was not the same as the original and was removed"
                } else {
                    "the copy is not the same as the original"
                };
                let failure = Failure::because(path, FailureKind::Damaged, reason);
                self.fail_afterwards(node, failure);
                Ok(false)
            }
            Err(error) => {
                let mut failure = Failure::system(&path, error);
                failure.reason = format!("the copy could not be read back: {}", failure.reason);
                self.again_ours.insert(path, Ours::File(copied.copy));
                self.fail_afterwards(node, failure);
                Ok(false)
            }
        }
    }

    /// Reads both files. Where one of them has changed since, there is nothing to say about the copy.
    fn compare_with_source(&mut self, copied: &Copied) -> Result<sys::Result<bool>, Halt> {
        let node = copied.node;
        let opened = (|| {
            let copy = sys::open_to_read(&*self.target_folder(node)?, &self.view.name(node))
                .map_err(|error| self.target_failed(node, error))?;
            let source = sys::open_to_read(&*self.source_folder(node)?, self.tree.name(node))
                .map_err(|error| self.source_failed(node, error))?;
            Ok::<_, Stop>((copy, source))
        })();
        let (copy, source) = match opened {
            Ok(files) => files,
            Err(Stop::Halt(halt)) => return Err(halt),
            Err(Stop::Fail(failure)) => {
                return Ok(Err(Errno::from_raw_os_error(failure.os_code)));
            }
        };
        let top = self.top(node);
        let is_still = |file: &OwnedFd, item: &Item, stable: bool| {
            sys::info_of(file).map(|now| is_same(&now.item, item, stable))
        };
        let copy_is_still = is_still(&copy, &copied.copy, self.stable_to[top]);
        let source_is_still = is_still(&source, &copied.source, self.stable_from[top]);
        match (copy_is_still, source_is_still) {
            (Ok(true), Ok(true)) => {}
            (Err(error), _) | (_, Err(error)) => return Ok(Err(error)),
            _ => return Ok(Ok(true)),
        }
        sys::forget_contents(&copy, copied.copy.size);
        let (until, worker) = (self.check_until, &mut *self.worker);
        let mut halted = None;
        let same = same_bytes(&source, &copy, &mut || {
            match until {
                Some(until) if Instant::now() < until => {}
                Some(_) => halted = Some(Halt::Cancelled),
                None => halted = worker.check_part().err(),
            }
            halted.is_none()
        });
        // What was read just now would only push out what others need.
        sys::forget_contents(&copy, copied.copy.size);
        match halted {
            Some(halt) => Err(halt),
            None => Ok(same),
        }
    }

    /// A file that was counted as done is not.
    fn take_back_done(&mut self, node: u32) {
        let job = &self.worker.job;
        job.files.done.fetch_sub(1, Relaxed);
        job.files.failed.fetch_add(1, Relaxed);
        let bytes = self.view.take_back(node);
        job.bytes.done.fetch_sub(bytes, Relaxed);
        job.bytes.failed.fetch_add(bytes, Relaxed);
        self.view.finish(node, Outcome::Failed);
    }

    // ---- Removing sources ----------------------------------------------------------------------

    fn remove_source(&mut self, node: u32, source: Item) {
        let removed = self.try_to_remove_source(node, source);
        if let Err(Stop::Fail(mut failure)) = removed {
            failure.reason = format!("the source was not removed: {}", failure.reason);
            let path = self.target_path(node);
            if let Ok(folder) = self.target_folder(node) {
                if let Ok(there) = sys::info_at(&*folder, &self.view.name(node)) {
                    self.again_ours.insert(path, Ours::File(there.item));
                }
            }
            self.fail_afterwards(node, failure);
        }
    }

    fn try_to_remove_source(&mut self, node: u32, source: Item) -> Step<()> {
        let folder = self.source_folder(node)?;
        let name = self.tree.name(node);
        let now = match sys::info_at(&*folder, name) {
            // Somebody else has removed it. That is what we wanted to do.
            Err(Errno::NOENT) => return Ok(()),
            other => other.map_err(|error| self.source_failed(node, error))?,
        };
        if !is_same(&now.item, &source, self.stable_from[self.top(node)]) {
            return Err(Stop::Fail(Failure::because(
                self.tree.path(node),
                FailureKind::Changed,
                "it was changed after it had been copied",
            )));
        }
        let fact = self.worker.fact(&Fact::SourceGone {
            from: self.tree.path(node),
            to: self.target_path(node),
        });
        let removed = match self.tree.disguised(node) {
            Some(_) => sys::remove_disguised(&*folder, name),
            None => sys::remove_file(&*folder, name),
        };
        removed.map_err(|error| {
            let path = self.tree.path(node);
            self.worker.void_after(fact, &path, error);
            self.source_failed(node, error)
        })
    }

    /// Only an empty folder goes. In one that is not empty is something that stays on purpose.
    fn remove_source_folder(&mut self, node: u32) {
        self.sources.forget(Key::Node(node));
        let found = self.source_folder(node).and_then(|folder| {
            let info = sys::info_at(&*folder, self.tree.name(node))
                .map_err(|error| self.source_failed(node, error))?;
            Ok((folder, info))
        });
        let (folder, info) = match found {
            Ok(found) => found,
            // Somebody else has removed it, or something around it.
            Err(Stop::Fail(failure)) if failure.kind == FailureKind::Missing => {
                self.worker.went_away(&failure);
                return;
            }
            Err(Stop::Fail(failure)) => return self.fail_afterwards(node, failure),
            Err(Stop::Halt(_)) => return,
        };
        let fact = self.worker.fact(&Fact::RemovedFolder {
            path: self.tree.path(node),
            mode: info.mode,
            modified: self.tree.node(node).modified,
        });
        let result = sys::remove_folder(&*folder, self.tree.name(node));
        if let Err(error) = result {
            let path = self.tree.path(node);
            self.worker.void_after(fact, &path, error);
        }
        match result {
            Ok(()) | Err(Errno::NOTEMPTY | Errno::NOENT) => {}
            Err(error) => {
                let failure = Failure::system(self.tree.path(node), error);
                self.fail_afterwards(node, failure);
            }
        }
    }

    /// The inner ones first. The first try has looked into them, so nothing but these sources and
    /// what stays on purpose was left in there.
    fn remove_folders_around(&mut self) {
        for path in std::mem::take(&mut self.options.around).iter().rev() {
            let Some((parent, name)) = split(path) else {
                continue;
            };
            let Ok(parent) = sys::open_folder(parent) else {
                continue;
            };
            let Ok(info) = sys::info_at(&parent, name) else {
                continue;
            };
            let fact = self.worker.fact(&Fact::RemovedFolder {
                path: path.clone(),
                mode: info.mode,
                modified: info.item.modified,
            });
            // If it is not empty, it stays, and that is no failure.
            if let Err(error) = sys::remove_folder(&parent, name) {
                self.worker.void_after(fact, path, error);
            }
        }
    }

    // ---- Waiting for the disk ------------------------------------------------------------------

    /// Waits until the disk has confirmed everything that is new since the last time. The outer error
    /// ends the job, the inner one comes from the disk.
    fn confirm(&mut self) -> Result<sys::Result<()>, Halt> {
        let few = std::mem::take(&mut self.fresh);
        let many = std::mem::take(&mut self.many_fresh);
        let mut files = Vec::new();
        let mut whole = many;
        for node in few.into_iter().filter(|_| !many) {
            let Ok(folder) = self.target_of(parent_of(&self.tree, node)) else {
                whole = true;
                break;
            };
            // A link has no contents. Its folder says that it is there.
            if self.tree.node(node).kind == Kind::File {
                match sys::open_to_read(&*folder, &self.view.name(node)) {
                    Ok(file) => files.push(file),
                    // For example a file that nobody may read.
                    Err(_) => whole = true,
                }
            }
            files.extend(folder.try_clone().ok());
        }
        if whole || cfg!(not(target_os = "linux")) {
            for top in 0..self.tree.tops().len() {
                if let Ok(folder) = self.target_of(Key::Outside(top)) {
                    let known = self.comparison.destination_of[..top]
                        .contains(&self.comparison.destination_of[top]);
                    if !known {
                        files.extend(folder.try_clone().ok());
                    }
                }
            }
        }
        if files.is_empty() {
            return Ok(Ok(()));
        }
        let result = self.wait_for_disk(files, whole)?;
        if self.worker.job.halt() == Some(Halt::Away) {
            // Nobody knows about the last change before that.
            return Err(Halt::Away);
        }
        if let (Ok(()), Some(journal)) = (&result, &mut self.worker.journal) {
            journal.durable();
        }
        Ok(result)
    }

    /// The system does not let anybody interrupt this, so it happens on a thread that can be left
    /// behind.
    fn wait_for_disk(&mut self, files: Vec<OwnedFd>, whole: bool) -> Result<sys::Result<()>, Halt> {
        let (done, result) = mpsc::channel();
        thread::spawn(move || {
            let result = files.iter().try_for_each(|file| {
                if whole && sys::make_all_durable(file)? {
                    Ok(())
                } else {
                    sys::make_durable(file)
                }
            });
            let _ = done.send(result);
        });
        let started = Instant::now();
        loop {
            match result.recv_timeout(Duration::from_millis(20)) {
                Ok(result) => return Ok(result),
                Err(mpsc::RecvTimeoutError::Disconnected) => return Ok(Err(Errno::IO)),
                Err(mpsc::RecvTimeoutError::Timeout) => match self.worker.job.halt() {
                    Some(Halt::Quitting) => return Err(Halt::Quitting),
                    Some(Halt::Cancelled) if started.elapsed() > Duration::from_secs(3) => {
                        return Err(Halt::Cancelled);
                    }
                    _ => {}
                },
            }
        }
    }

    fn confirm_the_rest(&mut self) -> Result<(), Halt> {
        self.view.current.store(u32::MAX, Relaxed);
        if self.fresh.is_empty() && !self.many_fresh {
            return Ok(());
        }
        self.worker.job.set_state(JobState::Finishing);
        match self.confirm() {
            Ok(Ok(())) => Ok(()),
            Ok(Err(error)) => {
                let mut failure = Failure::system(&self.view.goals[0].folder, error);
                failure.reason = format!(
                    "the disk did not store everything, look at the copies: {}",
                    failure.reason
                );
                if self.worker.went_away(&failure) {
                    return Err(Halt::Away);
                }
                self.worker.job.fail(failure, 0);
                Ok(())
            }
            // Everything is copied, and a person does not want to wait for the disk.
            Err(Halt::Cancelled) => {
                let path = self.view.goals[0].folder.clone();
                self.worker.job.note(NoteKind::NotConfirmed, &path);
                Ok(())
            }
            Err(halt) => Err(halt),
        }
    }

    // ---- Ending early --------------------------------------------------------------------------

    /// Leaves complete files and removes everything unfinished.
    fn wind_down(&mut self, halt: Halt) {
        self.view.current.store(u32::MAX, Relaxed);
        if halt == Halt::Away {
            // Nothing can be done there now. The journal knows what is unfinished.
            return;
        }
        let pending: Vec<Pending> = self.questions.drain().map(|(_, pending)| pending).collect();
        for file in pending.into_iter().filter_map(|pending| pending.file) {
            self.discard(Some(file));
        }
        let mut folders = Vec::new();
        for flying in std::mem::take(&mut self.line) {
            match flying {
                Flying::File(file) => self.discard(Some(file)),
                Flying::Folder(node) => folders.push(node),
                Flying::Part { .. } => {}
            }
        }
        if halt == Halt::Quitting {
            // The rest is found again in the journal.
            return;
        }
        if let Some(whole) = self.whole.take() {
            let end = self.tree.node(whole.node).end;
            folders.retain(|node| !(whole.node..end).contains(node));
            self.open.retain(|node| !(whole.node..end).contains(node));
            if let Ok(folder) = self.target_folder(whole.node) {
                self.discard_whole(&folder, &whole);
            }
        }
        folders.extend(std::mem::take(&mut self.held));
        folders.extend(self.open.drain(..).rev());
        for node in folders {
            if self.made.contains(&node) {
                self.finish_details(node);
            }
            self.leave_folder(node);
        }
        // What is complete should be in one place, not in two.
        self.check_until = Some(Instant::now() + LAST_CHECKS);
        if self.settle().is_err() {
            let path = self.view.goals[0].folder.clone();
            self.worker.job.note(NoteKind::NotConfirmed, &path);
        }
    }
}

/// A large file on its way.
struct Large {
    node: u32,
    /// Its unfinished name.
    path: PathBuf,
    source: Item,
    /// Up to here the disk has taken it, and up to here it is safe.
    landed: u64,
    safe: u64,
    since: Instant,
}

/// Whether two files are the same right before a place. That costs little, and says that the beginning of a
/// copy was not mistaken for the one of another file.
fn ends_the_same(source: &OwnedFd, copy: &OwnedFd, end: u64) -> bool {
    let length = usize::try_from(end).map_or(1 << 20, |end| end.min(1 << 20));
    let read = |file: &OwnedFd| {
        let mut bytes = vec![0; length];
        let mut done = 0;
        while done < length {
            let at = end - (length - done) as u64;
            match rustix::io::pread(file, &mut bytes[done..], at) {
                Ok(0) => return None,
                Ok(count) => done += count,
                Err(Errno::INTR) => {}
                Err(_) => return None,
            }
        }
        Some(bytes)
    };
    match (read(source), read(copy)) {
        (Some(a), Some(b)) => a == b,
        _ => false,
    }
}

/// Where something waits that made room for something else, with the number of the fact about it.
enum Aside {
    Trash(super::trash::Place, usize),
    Unfinished(OsString, usize),
}

/// Whether a file is unchanged. Where files do not keep their numbers, size and date have to do.
pub fn is_same(now: &Item, then: &Item, stable_ids: bool) -> bool {
    now.size == then.size
        && now.modified == then.modified
        && (now.inode == then.inode || !stable_ids)
}

fn is_same_folder(a: &OwnedFd, b: &OwnedFd) -> bool {
    match (sys::info_of(a), sys::info_of(b)) {
        (Ok(a), Ok(b)) => a.id() == b.id(),
        _ => false,
    }
}

/// The way through the destination.
struct TargetWay<'a> {
    worker: &'a Worker,
    view: &'a View,
    whole: Option<&'a Whole>,
    ids: &'a HashMap<u32, (u64, u64)>,
    stable: &'a [bool],
}

impl Way for TargetWay<'_> {
    fn outside(&self, top: usize) -> sys::Result<OwnedFd> {
        let folder = self.worker.open_folder(&self.view.goals[top].folder)?;
        // Nobody may put another folder in its place while the job works.
        if self.stable[top] && sys::info_of(&folder)?.id() != self.view.places[top] {
            return Err(Errno::NOENT);
        }
        Ok(folder)
    }

    fn name(&self, node: u32) -> OsString {
        match self.whole {
            Some(whole) if whole.node == node => whole.unfinished.clone(),
            _ => self.view.name(node),
        }
    }

    fn is_right(&self, node: u32, info: &Info) -> bool {
        let stable = self.stable[self.view.tree.top_of(node)];
        !stable || self.ids.get(&node).is_none_or(|&id| id == info.id())
    }
}
