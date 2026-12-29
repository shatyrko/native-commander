//! A job as the window sees it, and the thread that works on it.

use std::collections::{BTreeSet, HashMap};
use std::ffi::{OsStr, OsString};
use std::os::fd::{AsFd, OwnedFd};
use std::path::{Path, PathBuf};
use std::rc::Rc;
use std::sync::atomic::{AtomicBool, AtomicU8, AtomicU32, AtomicU64, Ordering};
use std::sync::{Arc, Condvar, Mutex, MutexGuard, PoisonError};
use std::time::{Duration, Instant};

use rustix::io::Errno;

use super::compare::Goal;
use super::engine::Shared;
use super::journal::{Fact, Journal};
use super::meter::{Bell, Meter};
use super::queue::Wish;
use super::sys::{self, Item};
use super::transfer::Options;
use super::trash::{AnyCan, Place, Trash, Witness};
use super::tree::{Found, Tree};
use super::types::{
    Amount, Answer, Conflict, Expected, Failure, FailureKind, JobId, JobKind, JobSnapshot,
    JobState, Manner, ModeChange, Note, NoteKind, Question, TransferKind,
};
use super::volume::{Attached, Disk, Volume};

/// Why a job stops in the middle.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Halt {
    /// A person cancelled it. Everything unfinished is cleaned up.
    Cancelled,
    /// The program ends. What takes long stays for the next start.
    Quitting,
    /// A disk or a network folder went away. The job goes on when it is back.
    Away,
}

const PAUSE: u8 = 1;
const CANCEL: u8 = 2;
const QUIT: u8 = 4;
const AWAY: u8 = 8;

/// What a second try would be about.
#[derive(Clone, Debug)]
pub enum Again {
    Nothing,
    Transfer(TransferKind, Manner, Vec<(PathBuf, Goal)>, Box<Options>),
    Paths(Vec<PathBuf>),
    Rename(Vec<(PathBuf, OsString)>),
    Mode(Vec<PathBuf>, ModeChange),
}

/// One job. The window reads it while its thread works.
pub struct Job {
    pub id: JobId,
    pub kind: JobKind,
    pub folder: PathBuf,
    pub first_name: OsString,
    pub items: u64,
    /// What a person selected.
    pub selected: Vec<PathBuf>,
    flags: AtomicU8,
    start_now: AtomicBool,
    pub files: Counter,
    pub bytes: Counter,
    /// Copies that were read back and are right, and whether that is going on.
    pub checked: AtomicU64,
    pub checking: AtomicBool,
    inner: Mutex<Inner>,
    wake: Condvar,
    bell: Arc<Bell>,
}

/// An [`Amount`] that several threads can read while one changes it.
#[derive(Debug, Default)]
pub struct Counter {
    pub total: AtomicU64,
    pub done: AtomicU64,
    pub skipped: AtomicU64,
    pub failed: AtomicU64,
}

impl Counter {
    fn read(&self) -> Amount {
        Amount {
            total: self.total.load(Ordering::Relaxed),
            done: self.done.load(Ordering::Relaxed),
            skipped: self.skipped.load(Ordering::Relaxed),
            failed: self.failed.load(Ordering::Relaxed),
        }
    }
}

struct Inner {
    state: JobState,
    counting: bool,
    current: Option<PathBuf>,
    failures: Vec<Arc<Failure>>,
    /// By their place among the selected items.
    failed_sources: BTreeSet<usize>,
    notes: Vec<Note>,
    questions: Vec<Question>,
    /// Answers that the thread has not seen yet.
    answers: Vec<(u32, Answer)>,
    next_question: u32,
    created: Vec<PathBuf>,
    again: Again,
    view: Option<Arc<View>>,
    meter: Meter,
    /// The journal of an interrupted job.
    interrupted: Option<u64>,
    /// How often the connection to a server broke at the same file.
    breaks: HashMap<PathBuf, u8>,
}

/// How often a file is tried again by itself after the connection to its server broke.
const MOST_BREAKS: u8 = 3;

/// What a copy or a move will create, so that the window can already show it.
pub struct View {
    pub tree: Arc<Tree>,
    pub goals: Vec<Goal>,
    /// By source: the number of the folder it goes to.
    pub places: Vec<(u64, u64)>,
    /// By node: 0, or its [`Outcome`] plus one.
    outcomes: Vec<AtomicU8>,
    /// By node: bytes that have reached the disk; of a folder: of everything in it.
    done: Vec<AtomicU64>,
    /// The node that is being copied, or `u32::MAX`.
    pub current: AtomicU32,
    /// Folders that exist at the destination, by their number there.
    pub folders: Mutex<HashMap<(u64, u64), u32>>,
    /// Nodes that got another name than expected.
    pub names: Mutex<HashMap<u32, OsString>>,
}

/// What became of a node.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Outcome {
    Done,
    Skipped,
    Failed,
}

impl View {
    pub fn new(tree: Arc<Tree>, goals: Vec<Goal>, places: Vec<(u64, u64)>) -> Self {
        let length = tree.nodes().len();
        Self {
            goals,
            places,
            outcomes: (0..length).map(|_| AtomicU8::new(0)).collect(),
            done: (0..length).map(|_| AtomicU64::new(0)).collect(),
            current: AtomicU32::new(u32::MAX),
            folders: Mutex::default(),
            names: Mutex::default(),
            tree,
        }
    }

    /// Adds bytes to a file and to every folder it is in.
    pub fn add(&self, node: u32, bytes: u64) {
        let mut at = node;
        while at != super::tree::OUTSIDE {
            self.done[at as usize].fetch_add(bytes, Ordering::Relaxed);
            at = self.tree.node(at).parent;
        }
    }

    /// Takes back all bytes of a file that did not work after all. Returns how many.
    pub fn take_back(&self, node: u32) -> u64 {
        let bytes = self.done[node as usize].load(Ordering::Relaxed);
        let mut at = node;
        while at != super::tree::OUTSIDE {
            self.done[at as usize].fetch_sub(bytes, Ordering::Relaxed);
            at = self.tree.node(at).parent;
        }
        bytes
    }

    pub fn done(&self, node: u32) -> u64 {
        self.done[node as usize].load(Ordering::Relaxed)
    }

    /// The node exists now, or it will not be created: the window need not announce it any more.
    pub fn finish(&self, node: u32, outcome: Outcome) {
        self.outcomes[node as usize].store(outcome as u8 + 1, Ordering::Relaxed);
    }

    pub fn outcome(&self, node: u32) -> Option<Outcome> {
        match self.outcomes[node as usize].load(Ordering::Relaxed) {
            0 => None,
            1 => Some(Outcome::Done),
            2 => Some(Outcome::Skipped),
            _ => Some(Outcome::Failed),
        }
    }

    pub fn name(&self, node: u32) -> OsString {
        if let Some(name) = lock(&self.names).get(&node) {
            return name.clone();
        }
        match super::tree::parent_of(&self.tree, node) {
            super::tree::Key::Outside(top) => self.goals[top].name.clone(),
            super::tree::Key::Node(_) => self.tree.name(node).to_owned(),
        }
    }

    /// What this job will create directly in the folder with this number.
    fn expected_in(&self, job: JobId, folder: (u64, u64), out: &mut Vec<Expected>) {
        let expected = |node: u32| Expected {
            job,
            name: self.name(node),
            is_folder: self.tree.node(node).is_folder(),
            bytes_total: self.tree.node(node).size,
            bytes_done: self.done(node),
        };
        let tops = self.tree.tops().iter().zip(&self.places);
        out.extend(
            tops.filter(|&(&node, &place)| place == folder && self.outcome(node).is_none())
                .map(|(&node, _)| expected(node)),
        );
        let parent = lock(&self.folders).get(&folder).copied();
        if let Some(parent) = parent {
            let children = self.tree.children(parent);
            out.extend(
                children
                    .filter(|&node| self.outcome(node).is_none())
                    .map(expected),
            );
        }
    }
}

pub fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    // Every change under these locks is complete before anything can panic, so what a panicking
    // thread left behind is still right.
    mutex.lock().unwrap_or_else(PoisonError::into_inner)
}

impl Job {
    pub fn new(
        id: JobId,
        kind: JobKind,
        folder: PathBuf,
        selected: Vec<PathBuf>,
        bell: Arc<Bell>,
    ) -> Self {
        Self {
            id,
            kind,
            folder,
            first_name: super::journal::first_name(&selected),
            items: selected.len() as u64,
            selected,
            flags: AtomicU8::new(0),
            start_now: AtomicBool::new(false),
            files: Counter::default(),
            bytes: Counter::default(),
            checked: AtomicU64::new(0),
            checking: AtomicBool::new(false),
            inner: Mutex::new(Inner {
                state: JobState::Running,
                counting: true,
                current: None,
                failures: Vec::new(),
                failed_sources: BTreeSet::new(),
                notes: Vec::new(),
                questions: Vec::new(),
                answers: Vec::new(),
                next_question: 0,
                created: Vec::new(),
                again: Again::Nothing,
                view: None,
                meter: Meter::default(),
                interrupted: None,
                breaks: HashMap::new(),
            }),
            wake: Condvar::new(),
            bell,
        }
    }

    /// A job of an earlier run of the program that was cut off.
    pub fn interrupted(self, journal: u64) -> Self {
        {
            let mut inner = lock(&self.inner);
            inner.state = JobState::Interrupted;
            inner.counting = false;
            inner.interrupted = Some(journal);
        }
        self
    }

    /// The journal of an interrupted job, only once: two threads must not work on it.
    pub fn take_interrupted(&self) -> Option<u64> {
        let mut inner = lock(&self.inner);
        let journal = inner.interrupted.take()?;
        inner.state = JobState::Running;
        inner.counting = true;
        Some(journal)
    }

    /// The job stays interrupted, because it could not be continued now.
    pub fn give_back_interrupted(&self, journal: u64) {
        let mut inner = lock(&self.inner);
        inner.interrupted = Some(journal);
        inner.state = JobState::Interrupted;
        inner.counting = false;
        drop(inner);
        self.bell.ring();
    }

    pub fn state(&self) -> JobState {
        lock(&self.inner).state.clone()
    }

    pub fn set_state(&self, state: JobState) {
        lock(&self.inner).state = state;
        self.bell.ring();
    }

    fn set_flag(&self, flag: u8, on: bool) {
        let inner = lock(&self.inner);
        if on {
            self.flags.fetch_or(flag, Ordering::Relaxed);
        } else {
            self.flags.fetch_and(!flag, Ordering::Relaxed);
        }
        drop(inner);
        self.wake.notify_all();
        self.bell.ring();
    }

    pub fn pause(&self) {
        self.set_flag(PAUSE, true);
    }

    pub fn go_on(&self) {
        self.set_flag(PAUSE, false);
    }

    pub fn cancel(&self) {
        self.set_flag(CANCEL, true);
    }

    pub fn quit(&self) {
        self.set_flag(QUIT, true);
    }

    pub fn start_now(&self) {
        self.start_now.store(true, Ordering::Relaxed);
        self.set_flag(PAUSE, false);
    }

    /// What stops the job now, apart from a pause.
    pub fn halt(&self) -> Option<Halt> {
        let flags = self.flags.load(Ordering::Relaxed);
        if flags & QUIT != 0 {
            Some(Halt::Quitting)
        } else if flags & CANCEL != 0 {
            Some(Halt::Cancelled)
        } else if flags & AWAY != 0 {
            Some(Halt::Away)
        } else {
            None
        }
    }

    /// The same without what no person has decided.
    pub fn halt_by_person(&self) -> Option<Halt> {
        self.halt().filter(|halt| *halt != Halt::Away)
    }

    /// One of the volumes is not there any more. The thread stops as soon as it sees that.
    pub fn goes_away(&self, disk: &str) {
        self.set_state(JobState::Away {
            disk: disk.to_owned(),
        });
        self.set_flag(AWAY, true);
    }

    /// Whether a file deserves another try, because only the connection to its server broke, or because it
    /// is there again after it was missing.
    fn may_try_again(&self, failure: &Failure) -> bool {
        if !failure.is_broken_connection() && !failure.is_over() {
            return false;
        }
        let mut inner = lock(&self.inner);
        let times = inner.breaks.entry(failure.path.clone()).or_default();
        *times = times.saturating_add(1);
        *times <= MOST_BREAKS
    }

    /// Stands still for some time, or until a person wants something.
    pub fn rest(&self, time: Duration) {
        let inner = lock(&self.inner);
        let _ = self.wake.wait_timeout(inner, time);
    }

    /// Everything is counted again from the beginning, because the job goes on with what is left.
    pub fn start_over(&self) {
        let counters = [&self.files, &self.bytes];
        for counter in counters {
            for number in [
                &counter.total,
                &counter.done,
                &counter.skipped,
                &counter.failed,
            ] {
                number.store(0, Ordering::Relaxed);
            }
        }
        self.checked.store(0, Ordering::Relaxed);
        self.checking.store(false, Ordering::Relaxed);
        let mut inner = lock(&self.inner);
        inner.failures.clear();
        inner.failed_sources.clear();
        inner.notes.clear();
        inner.questions.clear();
        inner.answers.clear();
        inner.created.clear();
        inner.again = Again::Nothing;
        inner.view = None;
        inner.meter.forget();
        drop(inner);
        self.set_flag(AWAY, false);
    }

    fn is_paused(&self) -> bool {
        self.flags.load(Ordering::Relaxed) & PAUSE != 0
    }

    /// Whether anything at all wants the attention of the thread.
    pub fn is_disturbed(&self) -> bool {
        self.flags.load(Ordering::Relaxed) != 0
    }

    pub fn answer(&self, question: u32, answer: Answer) -> bool {
        let mut inner = lock(&self.inner);
        let Some(place) = inner.questions.iter().position(|q| q.id == question) else {
            return false;
        };
        if !inner.questions[place].conflict.allows(answer) {
            return false;
        }
        inner.questions.remove(place);
        inner.answers.push((question, answer));
        if inner.questions.is_empty() && inner.state == JobState::NeedsAnswer {
            // The thread needs a moment to wake up, and until then nobody should look for a question.
            inner.state = JobState::Running;
        }
        drop(inner);
        self.wake.notify_all();
        self.bell.ring();
        true
    }

    pub fn answer_all(&self, answer: Answer) -> usize {
        let questions: Vec<u32> = lock(&self.inner).questions.iter().map(|q| q.id).collect();
        questions
            .into_iter()
            .filter(|&question| self.answer(question, answer))
            .count()
    }

    pub fn set_totals(&self, found: Found, counting: bool) {
        self.files.total.store(found.files, Ordering::Relaxed);
        self.bytes.total.store(found.bytes, Ordering::Relaxed);
        lock(&self.inner).counting = counting;
        self.bell.ring();
    }

    /// The totals will not grow any more.
    pub fn set_counted(&self) {
        lock(&self.inner).counting = false;
    }

    pub fn set_view(&self, view: Arc<View>) {
        lock(&self.inner).view = Some(view);
    }

    pub fn set_current(&self, path: Option<PathBuf>) {
        lock(&self.inner).current = path;
        self.bell.ring();
    }

    pub fn add_created(&self, path: PathBuf) {
        lock(&self.inner).created.push(path);
    }

    /// Something did not work. `source` is the selected item it belongs to.
    pub fn fail(&self, failure: Failure, source: usize) {
        let mut inner = lock(&self.inner);
        inner.failures.push(Arc::new(failure));
        inner.failed_sources.insert(source);
        drop(inner);
        self.bell.ring();
    }

    pub fn has_failures(&self) -> bool {
        !lock(&self.inner).failures.is_empty()
    }

    pub fn note(&self, kind: NoteKind, path: &Path) {
        let mut inner = lock(&self.inner);
        match inner.notes.iter_mut().find(|note| note.kind == kind) {
            Some(note) => note.count += 1,
            None => inner.notes.push(Note {
                kind,
                count: 1,
                first: path.to_owned(),
            }),
        }
    }

    pub fn ask(&self, conflict: Arc<Conflict>) -> u32 {
        let mut inner = lock(&self.inner);
        let id = inner.next_question;
        inner.next_question += 1;
        inner.questions.push(Question { id, conflict });
        drop(inner);
        self.bell.ring();
        id
    }

    pub fn try_again_with(&self, again: Again) {
        lock(&self.inner).again = again;
    }

    /// Hands out the second try, once.
    pub fn take_again(&self) -> Again {
        let mut inner = lock(&self.inner);
        if !inner.state.is_finished() {
            return Again::Nothing;
        }
        std::mem::replace(&mut inner.again, Again::Nothing)
    }

    /// Something was done; the window should hear it.
    pub fn moved_on(&self) {
        let (bytes, files) = (
            self.bytes.done.load(Ordering::Relaxed),
            self.files.done.load(Ordering::Relaxed),
        );
        lock(&self.inner).meter.tick(Instant::now(), bytes, files);
        self.bell.ring();
    }

    pub fn finish(&self, state: JobState) {
        let mut inner = lock(&self.inner);
        inner.state = state;
        inner.counting = false;
        inner.current = None;
        inner.questions.clear();
        inner.view = None;
        drop(inner);
        self.bell.ring();
    }

    /// Whether it creates something.
    pub fn has_view(&self) -> bool {
        lock(&self.inner).view.is_some()
    }

    pub fn expected_in(&self, folder: (u64, u64), out: &mut Vec<Expected>) {
        let view = lock(&self.inner).view.clone();
        if let Some(view) = view {
            view.expected_in(self.id, folder, out);
        }
    }

    pub fn snapshot(&self) -> JobSnapshot {
        let (files, bytes) = (self.files.read(), self.bytes.read());
        let mut inner = lock(&self.inner);
        let running = matches!(inner.state, JobState::Running | JobState::Finishing);
        if running {
            // Also without progress, so that the speed of a disk that hangs goes down.
            inner.meter.tick(Instant::now(), bytes.done, files.done);
        }
        let left = |amount: Amount| {
            amount
                .total
                .saturating_sub(amount.done + amount.skipped + amount.failed)
        };
        let current = match &inner.view {
            Some(view) => match view.current.load(Ordering::Relaxed) {
                u32::MAX => None,
                node => Some(view.tree.path(node)),
            },
            None => inner.current.clone(),
        };
        JobSnapshot {
            id: self.id,
            kind: self.kind,
            state: inner.state.clone(),
            counting: inner.counting,
            folder: self.folder.clone(),
            first_name: self.first_name.clone(),
            items: self.items,
            files,
            bytes,
            checked: self.checked.load(Ordering::Relaxed),
            checking: running && self.checking.load(Ordering::Relaxed),
            current: current.filter(|_| running),
            speed: if running { inner.meter.speed() } else { 0 },
            remaining: (running && !inner.counting)
                .then(|| inner.meter.remaining(left(bytes), left(files)))
                .flatten(),
            failures: inner.failures.clone(),
            failed_sources: inner
                .failed_sources
                .iter()
                .filter_map(|&source| self.selected.get(source).cloned())
                .collect(),
            notes: inner.notes.clone(),
            questions: inner.questions.clone(),
            created: inner.created.clone(),
            can_retry: inner.state.is_finished() && !matches!(inner.again, Again::Nothing),
        }
    }
}

impl Drop for Worker {
    fn drop(&mut self) {
        // Also after a panic, others must get their turn.
        self.leave_queue();
    }
}

/// What the thread of a job carries with it.
pub struct Worker {
    pub shared: Arc<Shared>,
    pub job: Arc<Job>,
    pub journal: Option<Journal>,
    trash: Trash,
    /// Marks the unfinished files of this job.
    pub token: String,
    unfinished: u64,
    /// The number of the fact about the last thing that went to the trash.
    pub last_trashed: usize,
    /// The disks this job uses, once it needs a turn.
    disks: Option<Vec<Disk>>,
    has_turn: bool,
    /// What the job cannot do without.
    pub volumes: Vec<Attached>,
}

impl Worker {
    pub fn new(shared: Arc<Shared>, job: Arc<Job>, token: String) -> Self {
        let trash = Trash::new(shared.trashes.clone());
        // A job that goes on after a crash has the same token, and must not find a name of the first run.
        let clock = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH);
        let seconds = clock.map_or(0, |passed| passed.as_secs());
        Self {
            shared,
            job,
            journal: None,
            trash,
            token,
            unfinished: (seconds & 0xFFFF_FFFF) << 24,
            last_trashed: usize::MAX,
            disks: None,
            has_turn: false,
            volumes: Vec::new(),
        }
    }

    /// The job needs these volumes. If one of them goes away, it waits.
    pub fn needs<'a>(&mut self, volumes: impl Iterator<Item = &'a Volume>) {
        self.needs_again(volumes.map(Volume::attached));
    }

    /// The same for volumes that another job has used.
    pub fn needs_again(&mut self, volumes: impl Iterator<Item = Attached>) {
        for volume in volumes {
            // If the system itself goes away, nobody is left to wait for it.
            if volume.root != Path::new("/") && !self.volumes.contains(&volume) {
                if let Some(journal) = &mut self.journal {
                    journal.needs(&volume);
                }
                self.volumes.push(volume);
            }
        }
    }

    /// Whether something failed only because a disk or a network folder is not there any more. Then it is
    /// no failure, and the job stops until the disk is back.
    pub fn went_away(&mut self, failure: &Failure) -> bool {
        if self.job.halt() == Some(Halt::Away) {
            return true;
        }
        // Without a journal nobody would know where to go on.
        if self.journal.is_none() || !failure.may_mean_a_lost_disk() {
            return false;
        }
        let volumes = &self.shared.volumes;
        let lost = self.volumes.iter().find(|it| !volumes.is_there(it));
        let lost = lost.or_else(|| {
            // It is back already, but what was open is lost, or what was looked for was not found.
            let around = |it: &&Attached| failure.path.starts_with(&it.root);
            let volume = self.volumes.iter().find(around);
            // What is on no known disk cannot have come back with one.
            let any = || self.volumes.first().filter(|_| !failure.is_over());
            let volume = volume.or_else(any)?;
            self.job.may_try_again(failure).then_some(volume)
        });
        let Some(lost) = lost else {
            return false;
        };
        self.job.goes_away(&lost.name);
        true
    }

    /// Opens a folder that the job needs, by its path. If it is not found, the disk is asked at once and not
    /// when somebody tells about the failure, because it may be back by then.
    pub fn open_folder(&self, path: &Path) -> super::sys::Result<OwnedFd> {
        let opened = super::sys::open_folder(path);
        if !matches!(opened, Err(Errno::NOENT)) || self.journal.is_none() {
            return opened;
        }
        if self.has_lost_a_disk() {
            return opened;
        }
        super::sys::open_folder(path)
    }

    /// Asks whether everything the job needs is there. If not, the job stops until it is back.
    pub fn has_lost_a_disk(&self) -> bool {
        if self.job.halt() == Some(Halt::Away) {
            return true;
        }
        let volumes = &self.shared.volumes;
        let lost = self.volumes.iter().find(|it| !volumes.is_there(it));
        if let Some(lost) = lost {
            self.job.goes_away(&lost.name);
        }
        lost.is_some()
    }

    /// The same as [`Worker::check`] between two parts of a file.
    pub fn check_part(&mut self) -> Result<(), Halt> {
        if !self.shared.rest.is_zero() {
            std::thread::sleep(self.shared.rest);
        }
        self.check()
    }

    /// Between two small steps: goes on, waits while the job is paused, or ends the job.
    pub fn check(&mut self) -> Result<(), Halt> {
        if !self.job.is_disturbed() {
            return Ok(());
        }
        if let Some(halt) = self.job.halt() {
            return Err(halt);
        }
        if self.job.is_paused() {
            // Others may use the disk in the meantime.
            self.leave_queue();
            return self.enter_queue();
        }
        Ok(())
    }

    /// From now on the job uses these disks and takes turns with others that do.
    pub fn use_disks(&mut self, disks: Vec<Disk>) -> Result<(), Halt> {
        self.disks = Some(disks);
        self.enter_queue()
    }

    fn enter_queue(&mut self) -> Result<(), Halt> {
        loop {
            self.wait_while_paused()?;
            let Some(disks) = &self.disks else {
                break;
            };
            let job = &self.job;
            let waits = |disk: &str| {
                let disk = disk.to_owned();
                job.set_state(JobState::Waiting { disk });
            };
            let wish = || {
                if job.is_disturbed() {
                    Wish::GiveUp
                } else if job.start_now.load(Ordering::Relaxed) {
                    Wish::StartNow
                } else {
                    Wish::Wait
                }
            };
            if self.shared.queue.enter(job.id, disks, waits, wish) {
                self.has_turn = true;
                break;
            }
        }
        lock(&self.job.inner).meter.forget();
        self.job.set_state(JobState::Running);
        Ok(())
    }

    fn wait_while_paused(&self) -> Result<(), Halt> {
        let job = &self.job;
        if job.is_paused() && job.halt().is_none() {
            job.set_state(JobState::Paused);
        }
        let mut inner = lock(&job.inner);
        while job.is_paused() && job.halt().is_none() {
            inner = job.wake.wait(inner).unwrap_or_else(PoisonError::into_inner);
        }
        job.halt().map_or(Ok(()), Err)
    }

    pub fn leave_queue(&mut self) {
        if std::mem::take(&mut self.has_turn) {
            self.shared.queue.leave(self.job.id);
        }
    }

    /// Waits until a person has answered something. Others may use the disk in the meantime.
    pub fn wait_for_answers(&mut self) -> Result<Vec<(u32, Answer)>, Halt> {
        let job = self.job.clone();
        let take = |inner: &mut Inner| std::mem::take(&mut inner.answers);
        let mut answers = take(&mut lock(&job.inner));
        if answers.is_empty() {
            self.leave_queue();
            job.set_state(JobState::NeedsAnswer);
            let mut inner = lock(&job.inner);
            while inner.answers.is_empty() && job.halt().is_none() {
                inner = job.wake.wait(inner).unwrap_or_else(PoisonError::into_inner);
            }
            answers = take(&mut inner);
            drop(inner);
            self.enter_queue()?;
        }
        self.check()?;
        Ok(answers)
    }

    /// A new name for something unfinished.
    pub fn unfinished_name(&mut self) -> OsString {
        self.unfinished += 1;
        super::names::unfinished(&self.token, self.unfinished)
    }

    /// A name for something of the person that has to make room for a moment.
    pub fn aside_name(&mut self) -> OsString {
        self.unfinished += 1;
        super::names::aside(&self.token, self.unfinished)
    }

    /// Writes down what is about to happen. The number is for [`Worker::void`].
    pub fn fact(&mut self, fact: &Fact) -> usize {
        self.journal
            .as_mut()
            .map_or(usize::MAX, |journal| journal.fact(fact))
    }

    /// Gives something a name that has to be free, and writes it down before. Returns the number of the
    /// fact.
    pub fn rename_new(
        &mut self,
        fact: &Fact,
        (from, old): (&OwnedFd, &OsStr),
        (to, new): (&OwnedFd, &OsStr),
    ) -> sys::Result<usize> {
        // The renaming itself refuses a taken name too. But if the program died just before that, what
        // has the name already could be taken for what was to get it, where files do not keep their
        // numbers.
        match sys::info_at(to, new) {
            Ok(_) => return Err(Errno::EXIST),
            Err(Errno::NOENT) => {}
            Err(error) => return Err(error),
        }
        let number = self.fact(fact);
        match sys::rename_new(from, old, to, new) {
            Ok(()) => Ok(number),
            Err(error) => {
                self.void_after(number, fact.path(), error);
                Err(error)
            }
        }
    }

    /// Makes a folder that did not exist and writes it down. `path` is the full path of `name`.
    pub fn create_folder(
        &mut self,
        folder: &OwnedFd,
        path: &Path,
        name: &OsStr,
        mode: u32,
    ) -> sys::Result<sys::Info> {
        self.makes(path);
        let made = sys::create_folder(folder, name, mode).and_then(|()| sys::info_at(folder, name));
        match &made {
            Ok(info) => {
                self.fact(&Fact::MadeFolder {
                    path: path.to_owned(),
                    inode: info.item.inode,
                });
            }
            Err(_) => self.makes(Path::new("")),
        }
        made
    }

    /// The same for an empty file.
    pub fn create_file(
        &mut self,
        folder: &OwnedFd,
        path: &Path,
        name: &OsStr,
        mode: u32,
    ) -> sys::Result<sys::Info> {
        self.makes(path);
        let made = sys::create_file(folder, name, mode).and_then(sys::info_of);
        match &made {
            Ok(info) => {
                self.fact(&Fact::MadeFile {
                    path: path.to_owned(),
                    item: info.item,
                });
            }
            Err(_) => self.makes(Path::new("")),
        }
        made
    }

    /// Something is about to come back from the trash.
    pub fn restores(&mut self, path: &Path, place: &Place) {
        if let Some(journal) = &mut self.journal {
            journal.restores(path, place);
        }
    }

    fn makes(&mut self, path: &Path) {
        if let Some(journal) = &mut self.journal {
            journal.makes(path);
        }
    }

    /// The number that the next fact gets.
    pub fn next_fact(&self) -> usize {
        self.journal.as_ref().map_or(0, Journal::next_fact)
    }

    /// It did not happen.
    pub fn void(&mut self, fact: usize) {
        if let Some(journal) = &mut self.journal {
            journal.void(fact);
        }
    }

    /// It ended with an error, so it did not happen, unless the disk or the server went away before it could
    /// answer. Then the fact stays, and a look at the disk will tell when that is back.
    pub fn void_after(&mut self, fact: usize, path: &Path, error: Errno) {
        if !self.went_away(&Failure::system(path, error)) {
            self.void(fact);
        }
    }

    /// The trash for the things in a folder.
    fn can_for(&mut self, folder: &OwnedFd, path: &Path) -> sys::Result<Rc<AnyCan>> {
        let device = sys::info_of(folder)?.device;
        let volumes = self.shared.volumes.clone();
        self.trash
            .for_folder(device, path, || volumes.of(folder.as_fd(), path))
    }

    /// Moves something to the trash. `path` is the folder it is in.
    pub fn put_in_trash(
        &mut self,
        folder: &OwnedFd,
        path: &Path,
        name: &OsStr,
    ) -> Result<Place, Failure> {
        self.trash_with(folder, path, name, None).map(|place| {
            // Without `new` there is always a place.
            place.unwrap_or_else(|| Place {
                file: PathBuf::new(),
                info: PathBuf::new(),
            })
        })
    }

    /// Lets a finished file with the name `new` and an old one change places, and the old one is in the
    /// trash afterwards. `None` if the file system cannot do that in one step.
    pub fn exchange_with_trash(
        &mut self,
        folder: &OwnedFd,
        path: &Path,
        name: &OsStr,
        new: &OsStr,
    ) -> Result<Option<Place>, Failure> {
        self.trash_with(folder, path, name, Some(new))
    }

    fn trash_with(
        &mut self,
        folder: &OwnedFd,
        path: &Path,
        name: &OsStr,
        new: Option<&OsStr>,
    ) -> Result<Option<Place>, Failure> {
        let full = path.join(name);
        let no_trash = |reason: &str| Failure::because(&full, FailureKind::NoTrash, reason);
        let item = sys::info_at(folder, name)
            .map_err(|error| Failure::system(&full, error))?
            .item;
        let can = self.can_for(folder, path).map_err(|error| Failure {
            // It may only be that the disk did not answer.
            os_code: error.raw_os_error(),
            ..no_trash("there is no trash on this disk")
        })?;
        let real = self.trash.real_path(path, name);
        if can.touches(&real) {
            return Err(Failure::because(
                &full,
                FailureKind::NotPossible,
                "it is in the trash already, or the trash is in it",
            ));
        }
        let mut witness = TrashWitness {
            worker: self,
            from: &full,
            item,
            fact: usize::MAX,
        };
        let result = match new {
            None => can.put(folder, name, &real, &mut witness).map(Some),
            Some(new) => can.exchange(folder, new, name, &real, &mut witness),
        };
        result.map_err(|error| match error {
            // The same number can be another part of the disk, for example a subvolume.
            Errno::XDEV => no_trash("this part of the disk has no trash"),
            error => Failure::system(&full, error),
        })
    }
}

/// Writes into the journal where something goes in the trash.
struct TrashWitness<'a> {
    worker: &'a mut Worker,
    from: &'a Path,
    item: Item,
    fact: usize,
}

impl Witness for TrashWitness<'_> {
    fn before(&mut self, place: &Place) {
        self.fact = self.worker.fact(&Fact::Trashed {
            from: self.from.to_owned(),
            file: place.file.clone(),
            info: place.info.clone(),
            item: self.item,
        });
        self.worker.last_trashed = self.fact;
    }

    fn in_fact(&mut self, place: &Place) {
        // The right one first: a crash must not leave none at all.
        let likely = self.fact;
        self.before(place);
        self.worker.void(likely);
    }

    fn is_unsure(&mut self, error: Errno) -> bool {
        self.worker.went_away(&Failure::system(self.from, error))
    }

    fn not_after_all(&mut self) {
        self.worker.void(self.fact);
    }
}
