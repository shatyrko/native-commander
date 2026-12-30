//! What is different between two folders with everything in them, and what a person wants to do about it.
//!
//! Both folders are read at the same time and then matched by name. Nothing is changed here: the copying
//! is a plan like any other, which looks at everything once more. See [`super::Engine::plan_differences`].

use std::collections::HashMap;
use std::ffi::{OsStr, OsString};
use std::os::fd::AsFd;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::{self, JoinHandle};
use std::time::Duration;

use super::compare::{as_compared, same_time};
use super::job::lock;
use super::plan::same_contents;
use super::sys::{self, Item};
use super::tree::{Depth, Found, Look, Tree};
use super::types::{Answer, Conflict, Relation};
use super::volume::{SystemVolumes, Volume, Volumes};
use crate::entry::{Kind, Timestamp};
use crate::names::{fold, natural_key_into};
use crate::pattern::Pattern;

/// One of the two folders.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u8)]
pub enum Hand {
    /// The first one.
    Left = 0,
    /// The second one.
    Right = 1,
}

impl Hand {
    fn other(self) -> Self {
        match self {
            Self::Left => Self::Right,
            Self::Right => Self::Left,
        }
    }
}

/// How two things with the same name compare.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u8)]
pub enum Difference {
    /// None.
    Same = 0,
    /// The right folder does not have it.
    OnlyLeft = 1,
    /// The left folder does not have it.
    OnlyRight = 2,
    /// Both have it, and the left one was changed later.
    LeftNewer = 3,
    /// Both have it, and the right one was changed later.
    RightNewer = 4,
    /// They are not the same, and nobody can say which one is newer.
    Different = 5,
    /// A file on one side is a folder or a link on the other.
    Kinds = 6,
    /// It cannot be read on at least one side, so nobody knows.
    Unreadable = 7,
}

/// How many kinds of [`Difference`] there are.
const DIFFERENCES: usize = 8;

/// What to do with one line.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
#[repr(u8)]
pub enum Wish {
    /// Both sides stay as they are.
    #[default]
    Nothing = 0,
    /// The left one goes to the right side. What was there goes to the trash.
    ToRight = 1,
    /// The right one goes to the left side. What was there goes to the trash.
    ToLeft = 2,
    /// The one on the left goes to the trash.
    DeleteLeft = 3,
    /// The one on the right goes to the trash.
    DeleteRight = 4,
}

/// How many kinds of [`Wish`] there are.
const WISHES: usize = 5;

/// What the lines get as their first wish.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
#[repr(u8)]
pub enum Course {
    /// The right folder gets what is new on the left.
    #[default]
    ToRight = 0,
    /// Each folder gets what is new in the other one.
    BothWays = 1,
    /// The left folder gets what is new on the right.
    ToLeft = 2,
}

/// What one side of a line is.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Fact {
    /// File, folder, link or something else.
    pub kind: Kind,
    /// Bytes; of a folder: of everything in it.
    pub size: u64,
    /// 1 for everything that is not a folder; of a folder: how many of those are in it.
    pub files: u64,
    /// The last change.
    pub modified: Timestamp,
}

/// One thing that is in at least one of the folders.
#[derive(Clone, Debug)]
pub struct Line {
    /// Its path from the folders.
    pub below: PathBuf,
    /// How the sides compare.
    pub difference: Difference,
    /// The contents still have to be read, so `difference` may change.
    pub is_open: bool,
    /// What will be done.
    pub wish: Wish,
    /// The left side, if it is there.
    pub left: Option<Fact>,
    /// The right side, if it is there.
    pub right: Option<Fact>,
}

/// How many lines, and how much is in them.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Tally {
    /// Lines.
    pub lines: u64,
    /// Files, also those in folders.
    pub files: u64,
    /// Their bytes.
    pub bytes: u64,
}

/// How far it is.
#[derive(Clone, Debug, Default)]
pub struct Overview {
    /// Whether something is still being read.
    pub is_running: bool,
    /// Whether the lines are there. While contents are compared, some of them may still change.
    pub is_matched: bool,
    /// What was found on each side.
    pub files: [u64; 2],
    /// Bytes of the files whose contents have to be read, and how many of those were read.
    pub contents: (u64, u64),
    /// By [`Difference`].
    pub differences: [u64; DIFFERENCES],
    /// By [`Wish`]. For what is replaced or deleted: how much of the new or the old one.
    pub wishes: [Tally; WISHES],
    /// How many of the files that would be replaced or deleted are newer than what replaces them.
    pub newer_lost: u64,
    /// Grows with every change of the lines.
    pub version: u64,
}

/// How to compare.
#[derive(Clone, Debug, Default)]
pub struct Comparing {
    /// Reads files of the same size, whatever their times say. Otherwise size and time decide.
    pub contents: bool,
    /// What is left out, as in `node_modules; .*`.
    pub without: String,
}

/// Why two folders cannot be compared.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Hopeless {
    /// It is the same folder twice.
    SameFolder,
    /// One of them is in the other one.
    OneInTheOther,
    /// This one cannot be read, for this reason.
    Unreadable(PathBuf, String),
}

impl std::fmt::Display for Hopeless {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::SameFolder => write!(f, "both sides are the same folder"),
            Self::OneInTheOther => write!(f, "one of the folders is inside the other"),
            Self::Unreadable(path, reason) => write!(f, "{}: {reason}", path.display()),
        }
    }
}

impl std::error::Error for Hopeless {}

/// There is nothing on this side.
const NOWHERE: u32 = u32::MAX;

/// A line as it is kept: the nodes in both trees.
#[derive(Clone, Copy, Debug)]
struct Kept {
    nodes: [u32; 2],
    difference: Difference,
    wish: Wish,
    is_open: bool,
    /// A person has chosen the wish, so nothing else changes it.
    by_hand: bool,
    /// Something in it was left out, so nobody has seen all that would go away with it.
    has_gaps: bool,
}

#[derive(Default)]
struct State {
    trees: Option<Arc<[Tree; 2]>>,
    lines: Vec<Kept>,
    /// The lines that are shown, by the bits of the differences in `mask`.
    shown: Vec<u32>,
    mask: u32,
    course: Course,
    mirror: bool,
    version: u64,
}

struct Shared {
    roots: [PathBuf; 2],
    volumes: [Volume; 2],
    comparing: Comparing,
    pattern: Option<Pattern>,
    stop: AtomicBool,
    running: AtomicBool,
    found: [AtomicU64; 2],
    to_read: AtomicU64,
    read: AtomicU64,
    state: Mutex<State>,
}

/// Two folders that are being compared, or that were. Dropping it ends the work.
pub struct Differences {
    shared: Arc<Shared>,
    worker: Option<JoinHandle<()>>,
}

/// What a person has seen at the destination when they decided to replace it.
#[derive(Clone, Debug, Default)]
pub struct Seen {
    /// The folder from which the sources keep their way.
    pub base: PathBuf,
    /// By source: what was at its place on the other side.
    taken: HashMap<PathBuf, (Kind, Item)>,
}

impl Seen {
    /// The answer for a name that is taken by exactly what the person saw there. Whatever is new since then
    /// is a question again.
    pub fn answer(&self, conflict: &Conflict, item: &Item) -> Option<Answer> {
        let &(kind, seen) = self.taken.get(&conflict.source)?;
        let is_same = match kind {
            // A folder counts with everything in it here, and the disk gives it another size.
            Kind::Folder => (seen.inode, seen.modified) == (item.inode, item.modified),
            _ => seen == *item,
        };
        let is_expected = kind == conflict.to.kind && is_same;
        let is_possible =
            conflict.relation != Relation::BothFolders && conflict.allows(Answer::Replace);
        (is_expected && is_possible).then_some(Answer::Replace)
    }

    /// Where a source goes below the destination.
    pub fn way_of(&self, source: &Path) -> PathBuf {
        let folder = source.parent().unwrap_or(source);
        folder
            .strip_prefix(&self.base)
            .unwrap_or(Path::new(""))
            .to_owned()
    }
}

impl Differences {
    /// Begins to compare.
    pub fn start(left: &Path, right: &Path, comparing: Comparing) -> Result<Self, Hopeless> {
        let place = |path: &Path| {
            let hopeless = |reason: String| Hopeless::Unreadable(path.to_owned(), reason);
            // A link to a folder means that folder.
            let real = std::fs::canonicalize(path).map_err(|error| hopeless(error.to_string()))?;
            let folder = sys::open_folder(&real).map_err(|error| hopeless(error.to_string()))?;
            let info = sys::info_of(&folder).map_err(|error| hopeless(error.to_string()))?;
            if real.parent().is_none() {
                return Err(hopeless("the whole file system is too much".to_owned()));
            }
            let volume = SystemVolumes.of(folder.as_fd(), &real);
            Ok((real, volume, info.id()))
        };
        let (left, right) = (place(left)?, place(right)?);
        if left.0 == right.0 || left.2 == right.2 {
            return Err(Hopeless::SameFolder);
        }
        if left.0.starts_with(&right.0) || right.0.starts_with(&left.0) {
            return Err(Hopeless::OneInTheOther);
        }
        let pattern = Pattern::of_names(&comparing.without);
        let shared = Arc::new(Shared {
            roots: [left.0, right.0],
            volumes: [left.1, right.1],
            pattern: Some(pattern).filter(|pattern| !pattern.is_empty()),
            comparing,
            stop: AtomicBool::new(false),
            running: AtomicBool::new(true),
            found: Default::default(),
            to_read: AtomicU64::new(0),
            read: AtomicU64::new(0),
            state: Mutex::new(State {
                mask: u32::MAX,
                ..State::default()
            }),
        });
        let worker = thread::spawn({
            let shared = shared.clone();
            move || {
                if shared.match_all().is_some() && shared.comparing.contents {
                    shared.read_contents();
                }
                shared.running.store(false, Ordering::Release);
                lock(&shared.state).version += 1;
            }
        });
        Ok(Self {
            shared,
            worker: Some(worker),
        })
    }

    /// Ends the work. What is known so far stays.
    pub fn stop(&self) {
        self.shared.stop.store(true, Ordering::Relaxed);
    }

    /// One of the folders, without links on the way to it.
    pub fn root(&self, hand: Hand) -> &Path {
        &self.shared.roots[hand as usize]
    }

    /// How far it is, and what is to be done.
    pub fn overview(&self) -> Overview {
        let shared = &*self.shared;
        // Asked first, or the last lines could be missed.
        let is_running = shared.running.load(Ordering::Acquire);
        let state = lock(&shared.state);
        let mut overview = Overview {
            is_running,
            is_matched: state.trees.is_some(),
            files: [0, 1].map(|side: usize| shared.found[side].load(Ordering::Relaxed)),
            contents: (
                shared.to_read.load(Ordering::Relaxed),
                shared.read.load(Ordering::Relaxed),
            ),
            version: state.version,
            ..Overview::default()
        };
        let Some(trees) = &state.trees else {
            return overview;
        };
        for line in &state.lines {
            overview.differences[line.difference as usize] += 1;
            let side = match line.wish {
                Wish::Nothing => continue,
                Wish::ToRight | Wish::DeleteLeft => 0,
                Wish::ToLeft | Wish::DeleteRight => 1,
            };
            let node = trees[side].node(line.nodes[side]);
            let tally = &mut overview.wishes[line.wish as usize];
            tally.lines += 1;
            tally.files += node.files;
            tally.bytes += node.size;
            overview.newer_lost += u64::from(matches!(
                (line.difference, line.wish),
                (Difference::LeftNewer, Wish::ToLeft) | (Difference::RightNewer, Wish::ToRight)
            ));
        }
        overview
    }

    /// Which differences are shown, as bits: `1 << Difference::OnlyLeft` and so on.
    pub fn show(&self, mask: u32) {
        let mut state = lock(&self.shared.state);
        state.mask = mask;
        state.look_through();
    }

    /// How many lines are shown.
    pub fn count(&self) -> usize {
        lock(&self.shared.state).shown.len()
    }

    /// Some of the lines that are shown.
    pub fn lines(&self, from: usize, count: usize) -> Vec<Line> {
        let state = lock(&self.shared.state);
        let Some(trees) = state.trees.clone() else {
            return Vec::new();
        };
        let shown = state.shown.iter().skip(from).take(count);
        shown
            .map(|&index| line_of(&trees, &state.lines[index as usize]))
            .collect()
    }

    /// New first wishes for all lines. With `mirror` the destination becomes the same as the other side: what
    /// is only there goes away, and what is newer there is replaced. That is not possible both ways.
    pub fn arrange(&self, course: Course, mirror: bool) {
        let mut state = lock(&self.shared.state);
        state.course = course;
        state.mirror = mirror && course != Course::BothWays;
        for index in 0..state.lines.len() {
            state.lines[index].by_hand = false;
            state.wish_first(index);
        }
        state.version += 1;
    }

    /// A wish for some of the shown lines. Lines that cannot have it stay as they are. Returns how many have
    /// it now.
    pub fn wish(&self, shown: &[usize], wish: Wish) -> usize {
        let mut state = lock(&self.shared.state);
        let mut count = 0;
        for &place in shown {
            let Some(&index) = state.shown.get(place) else {
                continue;
            };
            let line = &mut state.lines[index as usize];
            if line.allows(wish) {
                line.wish = wish;
                line.by_hand = true;
                count += 1;
            }
        }
        state.version += 1;
        count
    }

    /// The next wish that a shown line can have.
    pub fn wish_next(&self, shown: usize) -> Option<Wish> {
        let mut state = lock(&self.shared.state);
        let index = *state.shown.get(shown)? as usize;
        let line = &mut state.lines[index];
        let order = [
            Wish::Nothing,
            Wish::ToRight,
            Wish::ToLeft,
            Wish::DeleteLeft,
            Wish::DeleteRight,
        ];
        let now = order.iter().position(|&wish| wish == line.wish)?;
        let next = (1..=order.len())
            .map(|step| order[(now + step) % order.len()])
            .find(|&wish| line.allows(wish))?;
        line.wish = next;
        line.by_hand = true;
        state.version += 1;
        Some(next)
    }

    /// What goes to one side: the sources, and what the person has seen in their places there.
    pub(super) fn sources_to(&self, hand: Hand) -> (Vec<PathBuf>, Seen) {
        let wish = match hand {
            Hand::Right => Wish::ToRight,
            Hand::Left => Wish::ToLeft,
        };
        let from = hand.other() as usize;
        let mut seen = Seen {
            base: self.shared.roots[from].clone(),
            taken: HashMap::new(),
        };
        let mut sources = Vec::new();
        self.each_with(wish, |trees, line| {
            let source = trees[from].path(line.nodes[from]);
            let there = line.nodes[hand as usize];
            if there != NOWHERE {
                let node = trees[hand as usize].node(there);
                seen.taken.insert(source.clone(), (node.kind, node.item()));
            }
            sources.push(source);
        });
        (sources, seen)
    }

    /// What is to go away on one side.
    pub fn unwanted(&self, hand: Hand) -> Vec<PathBuf> {
        let wish = match hand {
            Hand::Left => Wish::DeleteLeft,
            Hand::Right => Wish::DeleteRight,
        };
        let mut paths = Vec::new();
        self.each_with(wish, |trees, line| {
            paths.push(trees[hand as usize].path(line.nodes[hand as usize]));
        });
        paths
    }

    /// What was left out when comparing, and so has to be left out when copying.
    pub(super) fn without(&self) -> &str {
        &self.shared.comparing.without
    }

    fn each_with(&self, wish: Wish, mut each: impl FnMut(&[Tree; 2], &Kept)) {
        let state = lock(&self.shared.state);
        if let Some(trees) = &state.trees {
            for line in state.lines.iter().filter(|line| line.wish == wish) {
                each(trees, line);
            }
        }
    }
}

impl Drop for Differences {
    fn drop(&mut self) {
        self.stop();
        if let Some(worker) = self.worker.take() {
            let _ = worker.join();
        }
    }
}

fn line_of(trees: &[Tree; 2], line: &Kept) -> Line {
    let fact = |side: usize| {
        (line.nodes[side] != NOWHERE).then(|| {
            let node = trees[side].node(line.nodes[side]);
            Fact {
                kind: node.kind,
                size: node.size,
                files: node.files,
                modified: node.modified,
            }
        })
    };
    let side = usize::from(line.nodes[0] == NOWHERE);
    Line {
        below: below(&trees[side], line.nodes[side]),
        difference: line.difference,
        is_open: line.is_open,
        wish: line.wish,
        left: fact(0),
        right: fact(1),
    }
}

/// The path from the top folder.
fn below(tree: &Tree, node: u32) -> PathBuf {
    let mut names = Vec::new();
    let mut at = node;
    while at != 0 {
        names.push(tree.name(at));
        at = tree.node(at).parent;
    }
    names.iter().rev().collect()
}

impl Kept {
    fn allows(&self, wish: Wish) -> bool {
        if self.difference == Difference::Unreadable {
            return wish == Wish::Nothing;
        }
        let is_there = |hand: Hand| self.nodes[hand as usize] != NOWHERE;
        match wish {
            Wish::Nothing => true,
            Wish::ToRight => is_there(Hand::Left) && self.difference != Difference::Same,
            Wish::ToLeft => is_there(Hand::Right) && self.difference != Difference::Same,
            Wish::DeleteLeft => is_there(Hand::Left),
            Wish::DeleteRight => is_there(Hand::Right),
        }
    }
}

impl State {
    fn look_through(&mut self) {
        let mask = self.mask;
        let lines = self.lines.iter().enumerate();
        self.shown = lines
            .filter(|(_, line)| mask & (1 << line.difference as u32) != 0)
            .map(|(index, _)| index as u32)
            .collect();
        self.version += 1;
    }

    fn wish_first(&mut self, index: usize) {
        let (course, mirror) = (self.course, self.mirror);
        let line = &mut self.lines[index];
        if !line.by_hand {
            let wish = first_wish(line.difference, course, mirror);
            let deletes = matches!(wish, Wish::DeleteLeft | Wish::DeleteRight);
            line.wish = if deletes && line.has_gaps {
                Wish::Nothing
            } else {
                wish
            };
        }
    }
}

/// What nobody has to think about: without a mirror nothing is lost that is newer, or that nobody can judge.
fn first_wish(difference: Difference, course: Course, mirror: bool) -> Wish {
    use Difference as D;
    // Seen from the side that gives.
    let (give, only_here, only_there, here_newer, there_newer, delete) = match course {
        Course::BothWays => {
            return match difference {
                D::OnlyLeft | D::LeftNewer => Wish::ToRight,
                D::OnlyRight | D::RightNewer => Wish::ToLeft,
                _ => Wish::Nothing,
            };
        }
        Course::ToRight => (
            Wish::ToRight,
            D::OnlyLeft,
            D::OnlyRight,
            D::LeftNewer,
            D::RightNewer,
            Wish::DeleteRight,
        ),
        Course::ToLeft => (
            Wish::ToLeft,
            D::OnlyRight,
            D::OnlyLeft,
            D::RightNewer,
            D::LeftNewer,
            Wish::DeleteLeft,
        ),
    };
    match difference {
        found if found == only_here || found == here_newer => give,
        found if found == there_newer && mirror => give,
        found if found == only_there && mirror => delete,
        D::Different | D::Kinds if mirror => give,
        _ => Wish::Nothing,
    }
}

/// The folders of both sides that belong together, of which the contents are matched next.
type Pair = [u32; 2];

impl Shared {
    fn is_stopped(&self) -> bool {
        self.stop.load(Ordering::Relaxed)
    }

    fn read_side(&self, side: usize) -> Option<Tree> {
        let look = Look {
            depth: Depth::All,
            unpack: false,
            without: self.pattern.as_ref(),
        };
        let go_on = &mut |found: Found| {
            self.found[side].store(found.files, Ordering::Relaxed);
            !self.is_stopped()
        };
        Tree::read_with(std::slice::from_ref(&self.roots[side]), look, go_on)
    }

    /// Reads both sides and makes the lines. `None` if it was stopped.
    fn match_all(&self) -> Option<()> {
        let (left, right) = thread::scope(|scope| {
            let left = scope.spawn(|| self.read_side(0));
            let right = self.read_side(1);
            (left.join().ok().flatten(), right)
        });
        let trees = [left?, right?];
        let mut lines = Vec::new();
        let mut pairs: Vec<Pair> = vec![[0, 0]];
        while let Some(pair) = pairs.pop() {
            if self.is_stopped() {
                return None;
            }
            self.match_folder(&trees, pair, &mut lines, &mut pairs);
        }
        for side in 0..2 {
            let gaps = trees[side].with_gaps();
            for line in lines.iter_mut().filter(|_| !gaps.is_empty()) {
                line.has_gaps |= gaps.contains(&line.nodes[side]);
            }
        }
        let to_read = lines.iter().filter(|line| line.is_open);
        let to_read = to_read.map(|line| trees[0].node(line.nodes[0]).size).sum();
        self.to_read.store(to_read, Ordering::Relaxed);

        let mut state = lock(&self.state);
        state.trees = Some(Arc::new(trees));
        state.lines = lines;
        for index in 0..state.lines.len() {
            state.wish_first(index);
        }
        state.look_through();
        Some(())
    }

    /// Makes the lines of one folder that is on both sides: first its files, then the folders. Folders that
    /// are on both sides again come later, after this one.
    fn match_folder(
        &self,
        trees: &[Tree; 2],
        pair: Pair,
        lines: &mut Vec<Kept>,
        pairs: &mut Vec<Pair>,
    ) {
        if (0..2).any(|side| trees[side].node(pair[side]).trouble().is_some()) {
            // What is not known on one side would look as if it were only on the other.
            lines.push(Kept::of(pair, Difference::Unreadable));
            return;
        }
        let mut found = self.pairs_in(trees, pair);
        let key = |nodes: &Pair| {
            let side = usize::from(nodes[0] == NOWHERE);
            let mut key = Vec::new();
            let name = trees[side].name(nodes[side]).to_string_lossy();
            natural_key_into(&fold(&name), &mut key);
            let is_folder =
                |side: usize| nodes[side] != NOWHERE && trees[side].node(nodes[side]).is_folder();
            (is_folder(0) || is_folder(1), key)
        };
        found.sort_by_cached_key(key);
        let mut inside = Vec::new();
        for nodes in found {
            let both = nodes[0] != NOWHERE && nodes[1] != NOWHERE;
            if both && (0..2).all(|side| trees[side].node(nodes[side]).is_folder()) {
                inside.push(nodes);
            } else {
                lines.push(self.line(trees, nodes));
            }
        }
        // The last one is taken first.
        pairs.extend(inside.into_iter().rev());
    }

    /// Everything in a folder of both sides, by name.
    fn pairs_in(&self, trees: &[Tree; 2], pair: Pair) -> Vec<Pair> {
        let mut there: HashMap<&OsStr, u32> = trees[1]
            .children(pair[1])
            .map(|node| (trees[1].name(node), node))
            .collect();
        let mut found = Vec::new();
        let mut alone = Vec::new();
        for node in trees[0].children(pair[0]) {
            match there.remove(trees[0].name(node)) {
                Some(other) => found.push([node, other]),
                None => alone.push(node),
            }
        }
        // One of the disks may take `Readme` and `README` for the same name.
        if self.volumes.iter().any(|volume| volume.ignores_case) && !there.is_empty() {
            let mut folded: HashMap<OsString, u32> = there
                .iter()
                .map(|(name, &node)| (as_compared(name, true), node))
                .collect();
            alone.retain(|&node| {
                let other = folded.remove(&as_compared(trees[0].name(node), true));
                if let Some(other) = other {
                    there.remove(trees[1].name(other));
                    found.push([node, other]);
                }
                other.is_none()
            });
        }
        found.extend(alone.into_iter().map(|node| [node, NOWHERE]));
        found.extend(there.into_values().map(|node| [NOWHERE, node]));
        found
    }

    fn line(&self, trees: &[Tree; 2], nodes: Pair) -> Kept {
        if nodes[1] == NOWHERE {
            return Kept::of(nodes, Difference::OnlyLeft);
        }
        if nodes[0] == NOWHERE {
            return Kept::of(nodes, Difference::OnlyRight);
        }
        let [left, right] = [0, 1].map(|side: usize| trees[side].node(nodes[side]));
        if left.trouble().is_some() || right.trouble().is_some() {
            return Kept::of(nodes, Difference::Unreadable);
        }
        if left.id() == right.id() {
            return Kept::of(nodes, Difference::Same);
        }
        let by_time = || self.by_time(left.modified, right.modified);
        let difference = match (left.kind, right.kind) {
            (Kind::File, Kind::File) if left.size != right.size => by_time(),
            (Kind::File, Kind::File) => {
                let found = match by_time() {
                    Difference::Different => Difference::Same,
                    newer => newer,
                };
                let mut line = Kept::of(nodes, found);
                // Two empty files are the same whatever their times are.
                line.is_open = self.comparing.contents && left.size > 0;
                if self.comparing.contents && left.size == 0 {
                    line.difference = Difference::Same;
                }
                return line;
            }
            (Kind::Symlink, Kind::Symlink) => {
                let text = |side: usize| text_of_link(&trees[side], nodes[side]);
                match (text(0), text(1)) {
                    (Some(a), Some(b)) if a == b => Difference::Same,
                    (Some(_), Some(_)) => by_time(),
                    _ => Difference::Unreadable,
                }
            }
            (a, b) if a == b => Difference::Same,
            _ => Difference::Kinds,
        };
        Kept::of(nodes, difference)
    }

    fn by_time(&self, left: Timestamp, right: Timestamp) -> Difference {
        let steps = [0, 1].map(|side: usize| self.volumes[side].time_step);
        let step: Option<Duration> = match steps {
            [Some(a), Some(b)] => Some(a.max(b)),
            _ => None,
        };
        if same_time(left, right, step) {
            Difference::Different
        } else if left > right {
            Difference::LeftNewer
        } else {
            Difference::RightNewer
        }
    }

    /// Reads the files that have the same size on both sides.
    fn read_contents(&self) {
        let Some(trees) = lock(&self.state).trees.clone() else {
            return;
        };
        let count = lock(&self.state).lines.len();
        let mut before = 0;
        for index in 0..count {
            let line = lock(&self.state).lines[index];
            if !line.is_open {
                continue;
            }
            let [left, right] = [0, 1].map(|side: usize| trees[side].path(line.nodes[side]));
            let node = trees[0].node(line.nodes[0]);
            let mut steps = 0;
            let result = same_contents(&left, &right, &mut || {
                let read = (steps << 20).min(node.size);
                self.read.store(before + read, Ordering::Relaxed);
                steps += 1;
                !self.is_stopped()
            });
            if self.is_stopped() {
                return;
            }
            before += node.size;
            self.read.store(before, Ordering::Relaxed);
            let times = [0, 1].map(|side: usize| trees[side].node(line.nodes[side]).modified);
            let difference = match result {
                Ok(true) => Difference::Same,
                Ok(false) => self.by_time(times[0], times[1]),
                Err(_) => Difference::Unreadable,
            };
            let mut state = lock(&self.state);
            let line = &mut state.lines[index];
            line.is_open = false;
            line.difference = difference;
            if !line.allows(line.wish) {
                line.by_hand = false;
            }
            state.wish_first(index);
            state.version += 1;
        }
        lock(&self.state).look_through();
    }
}

impl Kept {
    fn of(nodes: Pair, difference: Difference) -> Self {
        Self {
            nodes,
            difference,
            wish: Wish::Nothing,
            is_open: false,
            by_hand: false,
            has_gaps: false,
        }
    }
}

fn text_of_link(tree: &Tree, node: u32) -> Option<OsString> {
    match tree.disguised(node) {
        Some(text) => Some(text.to_owned()),
        None => Some(std::fs::read_link(tree.path(node)).ok()?.into_os_string()),
    }
}
