//! The one object a program needs for everything that changes files.

use std::collections::BTreeMap;
use std::ffi::OsString;
use std::path::{Component, Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use super::compare::Order;
use super::differences::{Differences, Hand};
use super::history::{History, Way};
use super::job::{Again, Job, lock};
use super::journal::{Fact, Library, Peek};
use super::meter::Bell;
use super::names::is_plain;
use super::plan::{Plan, pattern_of};
use super::queue::Queue;
use super::run::{Task, run};
use super::sys;
use super::trash::{SystemTrash, Trashes};
use super::tree::split;
use super::types::{
    Answer, Check, Expected, JobId, JobKind, JobSnapshot, JobState, Label, Manner, ModeChange,
    PackFormat, PackRequest, PlanId, PlanSnapshot, Refused, Relation, Request, Step, TransferKind,
};
use super::volume::{SystemVolumes, Volumes};
use crate::archive;

/// How long a small job and turning back wait for small jobs that are about to end. It must not be
/// felt, also when a disk hangs.
const ABOUT_TO_END: Duration = Duration::from_millis(250);

/// A job that is usually over before anybody sees it.
fn is_small(kind: JobKind) -> bool {
    matches!(
        kind,
        JobKind::Rename
            | JobKind::MakeFolder
            | JobKind::MakeFile
            | JobKind::WriteFile
            | JobKind::Mode
            | JobKind::Undo
            | JobKind::Redo
    )
}

/// Waits until the small ones of these jobs have ended, but not long.
fn let_small_ones_end(jobs: &[Arc<Job>]) {
    let until = Instant::now() + ABOUT_TO_END;
    let ends_soon = |job: &Arc<Job>| is_small(job.kind) && matches!(job.state(), JobState::Running);
    while Instant::now() < until && jobs.iter().any(ends_soon) {
        thread::sleep(Duration::from_millis(1));
    }
}

/// What the engine needs to know about the program and the system.
pub struct Config {
    /// A folder of the program for its journals. Made if it is missing.
    pub state_dir: PathBuf,
    /// The folder in which the trash of the person is: `XDG_DATA_HOME`, usually `~/.local/share`.
    pub trash_home: PathBuf,
    /// Called from a thread of the engine whenever something changed, at most about twenty times in a
    /// second. It says only that; the caller then asks for what it shows. It must return quickly.
    pub notify: Box<dyn Fn() + Send + Sync>,
    /// Who answers questions about disks and file systems.
    pub volumes: Arc<dyn Volumes>,
    /// The trash of the system, if it has one of its own. Then `trash_home` is not used.
    pub system_trash: Option<Arc<dyn SystemTrash>>,
    /// How long a copy rests after each part of a file, which has at most 8 MiB. Only for tests: they
    /// have to look at jobs that are at work, also where the disk is very fast.
    pub rest: Duration,
    /// After how many bytes the beginning of a large file is made safe, so that a copy can go on there.
    /// Smaller files start again. Only tests change it.
    pub part_size: u64,
    /// How often a job looks whether its disk is back. Only tests change it.
    pub look_again: Duration,
    /// Which run of the system this is, or empty if not known. Only tests change it: they cannot restart
    /// the computer.
    pub boot: String,
}

impl Config {
    /// The usual configuration, which asks the system about disks.
    pub fn new(
        state_dir: impl Into<PathBuf>,
        trash_home: impl Into<PathBuf>,
        notify: impl Fn() + Send + Sync + 'static,
    ) -> Self {
        Self {
            state_dir: state_dir.into(),
            trash_home: trash_home.into(),
            notify: Box::new(notify),
            volumes: Arc::new(SystemVolumes),
            system_trash: super::trash::of_the_system(),
            rest: Duration::ZERO,
            part_size: 256 << 20,
            look_again: Duration::from_secs(2),
            boot: super::journal::boot(),
        }
    }
}

/// What all jobs have in common.
pub struct Shared {
    pub state_dir: PathBuf,
    pub trashes: Trashes,
    pub volumes: Arc<dyn Volumes>,
    pub queue: Queue,
    /// `None` if the state folder cannot be used. Jobs then work without a journal and say so.
    pub library: Option<Library>,
    pub history: Mutex<History>,
    pub bell: Arc<Bell>,
    pub rest: Duration,
    pub part_size: u64,
    pub look_again: Duration,
    pub boot: String,
}

/// Copies, moves, trashes, deletes, renames and creates, and turns all of that back.
///
/// Commands return at once; the work happens on threads of the engine. What is going on is read as
/// snapshots, which are plain copies. Dropping the engine stops everything at the next safe point:
/// jobs that were not finished are offered by [`Engine::interrupted`] of the next one.
pub struct Engine {
    shared: Arc<Shared>,
    plans: Mutex<BTreeMap<PlanId, Arc<Plan>>>,
    jobs: Mutex<Vec<Arc<Job>>>,
    threads: Mutex<Vec<JoinHandle<()>>>,
    next_id: AtomicU64,
    stopping: AtomicBool,
    notifier: Option<JoinHandle<()>>,
}

impl Engine {
    /// Reads the journals of the past and starts to listen for commands.
    pub fn new(config: Config) -> Self {
        let Config {
            state_dir,
            trash_home,
            notify,
            volumes,
            system_trash,
            rest,
            part_size,
            look_again,
            boot,
        } = config;
        let library = Library::open(&state_dir).ok();
        let past = library
            .as_ref()
            .and_then(|library| library.peek_all().ok())
            .unwrap_or_default();
        let bell = Arc::new(Bell::default());
        let notifier = {
            let bell = bell.clone();
            thread::spawn(move || bell.listen(&*notify))
        };
        let shared = Arc::new(Shared {
            state_dir,
            trashes: Trashes {
                home: trash_home,
                system: system_trash,
            },
            volumes,
            queue: Queue::default(),
            library,
            history: Mutex::new(History::of(&past)),
            bell,
            rest,
            part_size,
            look_again,
            boot,
        });
        let engine = Self {
            shared,
            plans: Mutex::default(),
            jobs: Mutex::default(),
            threads: Mutex::default(),
            next_id: AtomicU64::new(1),
            stopping: AtomicBool::new(false),
            notifier: Some(notifier),
        };
        for peek in past.iter().filter(|peek| peek.end.is_none()) {
            engine.add_interrupted(peek);
        }
        engine
    }

    /// Lists a job that a crash cut off.
    fn add_interrupted(&self, peek: &Peek) {
        let Some(library) = &self.shared.library else {
            return;
        };
        // Another window of this program may be working on it right now.
        if !matches!(library.lock(peek.number), Ok(Some(_))) {
            return;
        }
        let Ok(record) = library.read(peek.number) else {
            return;
        };
        let selected: Vec<PathBuf> = record.selected.iter().map(|s| s.path.clone()).collect();
        let goal = record.selected.first().and_then(|s| s.goal.clone());
        let folder = goal
            .map(|(folder, _)| folder)
            .unwrap_or_else(|| folder_of(&selected));
        let mut job = Job::new(
            self.new_job_id(),
            peek.header.kind,
            folder,
            selected,
            self.shared.bell.clone(),
        );
        job.items = peek.header.items;
        job.first_name.clone_from(&peek.header.first_name);
        for fact in record.facts.iter().flatten() {
            if let Fact::Placed { item, .. } | Fact::Moved { item, .. } = fact {
                job.files.done.fetch_add(1, Ordering::Relaxed);
                job.bytes.done.fetch_add(item.size, Ordering::Relaxed);
            }
        }
        lock(&self.jobs).push(Arc::new(job.interrupted(peek.number)));
    }

    fn new_id(&self) -> u64 {
        self.next_id.fetch_add(1, Ordering::Relaxed)
    }

    fn new_job_id(&self) -> JobId {
        JobId(self.new_id())
    }

    // ---- Plans ---------------------------------------------------------------------------------

    /// Starts to count what a copy or a move would mean. Nothing is changed.
    pub fn plan(&self, request: Request) -> Result<PlanId, Refused> {
        check_paths(&request.sources)?;
        check_folder(&request.destination)?;
        refuse_archive(&request.destination)?;
        if request.kind == TransferKind::Move {
            refuse_archives(&request.sources)?;
            if pattern_of(&request.manner).is_some() {
                return Err(Refused::NotForMoves);
            }
        }
        if let Some(name) = &request.new_name {
            if request.sources.len() > 1 {
                return Err(Refused::OneNameForMany);
            }
            check_name(name)?;
        }
        let id = PlanId(self.new_id());
        let plan = Arc::new(Plan::new(request));
        plan.begin(&self.shared);
        lock(&self.plans).insert(id, plan);
        Ok(id)
    }

    /// Plans to copy what a comparison of two folders wants on one of its sides. Everything keeps its place, and
    /// what the person has seen there is replaced without another question.
    pub fn plan_differences(
        &self,
        differences: &Differences,
        to: Hand,
        check: Check,
    ) -> Result<PlanId, Refused> {
        let (sources, seen) = differences.sources_to(to);
        check_paths(&sources)?;
        let request = Request {
            kind: TransferKind::Copy,
            sources,
            destination: differences.root(to).to_owned(),
            new_name: None,
            manner: Manner {
                check,
                without: differences.without().to_owned(),
                make_destination: false,
            },
        };
        let id = PlanId(self.new_id());
        let plan = Arc::new(Plan::new(request).with_seen(seen));
        plan.begin(&self.shared);
        lock(&self.plans).insert(id, plan);
        Ok(id)
    }

    fn find_plan(&self, plan: PlanId) -> Option<Arc<Plan>> {
        lock(&self.plans).get(&plan).cloned()
    }

    /// A plan as it is now. `None` after it was started or discarded.
    pub fn plan_snapshot(&self, plan: PlanId) -> Option<PlanSnapshot> {
        Some(self.find_plan(plan)?.snapshot())
    }

    /// Another destination folder. The sources are not counted again. Answers are forgotten.
    pub fn set_destination(&self, plan: PlanId, folder: &Path) -> Result<(), Refused> {
        check_folder(folder)?;
        refuse_archive(folder)?;
        if let Some(plan) = self.find_plan(plan) {
            plan.change(|destination, _| folder.clone_into(destination));
            self.shared.bell.ring();
        }
        Ok(())
    }

    /// Compares again, because something is different now: an archive got its password.
    pub fn look_again(&self, plan: PlanId) {
        if let Some(plan) = self.find_plan(plan) {
            plan.change(|_, _| {});
            self.shared.bell.ring();
        }
    }

    /// Another name at the destination, for a plan with one source. `None`: the name of the source.
    pub fn set_new_name(&self, plan: PlanId, new_name: Option<OsString>) -> Result<(), Refused> {
        if let Some(name) = &new_name {
            check_name(name)?;
        }
        if let Some(plan) = self.find_plan(plan) {
            if new_name.is_some() && plan.sources.len() > 1 {
                return Err(Refused::OneNameForMany);
            }
            plan.change(|_, name| *name = new_name);
            self.shared.bell.ring();
        }
        Ok(())
    }

    /// Decides about one taken name, by its place in [`PlanSnapshot::conflicts`]. `false` if the
    /// answer is not possible there, or if the plan has another [`PlanSnapshot::version`] by now.
    pub fn answer_conflict(
        &self,
        plan: PlanId,
        version: u64,
        conflict: usize,
        answer: Answer,
    ) -> bool {
        self.with_plan(plan, |plan| plan.answer(version, conflict, answer))
            .unwrap_or(false)
    }

    /// Decides about all taken names of one kind. Returns how many.
    pub fn answer_relation(
        &self,
        plan: PlanId,
        version: u64,
        relation: Relation,
        answer: Answer,
    ) -> usize {
        self.with_plan(plan, |plan| {
            plan.answer_where(version, answer, |_, found| found == relation)
        })
        .unwrap_or(0)
    }

    /// Decides about all taken names for which the answer is possible. Returns how many.
    pub fn answer_all_conflicts(&self, plan: PlanId, version: u64, answer: Answer) -> usize {
        self.with_plan(plan, |plan| plan.answer_where(version, answer, |_, _| true))
            .unwrap_or(0)
    }

    /// Which copies will be read back from the disk. The answers stay.
    pub fn set_check(&self, plan: PlanId, check: Check) {
        if let Some(plan) = self.find_plan(plan) {
            plan.set_check(check);
        }
    }

    /// Whether what is replaced may be deleted for good where there is no trash. Without this, nothing
    /// can be replaced there.
    pub fn allow_replacing_for_good(&self, plan: PlanId, allow: bool) {
        self.with_plan(plan, |plan| plan.allow_replacing_for_good(allow));
    }

    /// Reads both files of a conflict to find out whether they are equal. The result comes with a later
    /// snapshot. `false` if this conflict is not about two files.
    pub fn compare_contents(&self, plan: PlanId, version: u64, conflict: usize) -> bool {
        self.find_plan(plan)
            .is_some_and(|plan| plan.compare_contents(&self.shared, version, conflict))
    }

    fn with_plan<T>(&self, plan: PlanId, act: impl FnOnce(&Plan) -> T) -> Option<T> {
        let result = act(&*self.find_plan(plan)?);
        self.shared.bell.ring();
        Some(result)
    }

    /// Forgets a plan that nobody wants to start.
    pub fn discard_plan(&self, plan: PlanId) {
        let plan = lock(&self.plans).remove(&plan);
        if let Some(plan) = plan {
            plan.stop();
            // Its threads end by themselves; nobody has to wait for them now.
            self.spawn(move || plan.join());
        }
    }

    /// Starts a plan, also one that is still counting. Names that nobody has decided about become
    /// questions of the job. `None` if there is no such plan.
    pub fn start(&self, plan: PlanId) -> Option<JobId> {
        let plan = lock(&self.plans).remove(&plan)?;
        let kind = job_kind(plan.kind());
        let (folder, sources) = (plan.destination(), plan.sources.clone());
        self.begin(kind, folder, sources, Task::Planned(plan))
    }

    // ---- Jobs without a plan -------------------------------------------------------------------

    /// Moves things to the trash. Where there is none, they stay and are failures of the kind
    /// [`FailureKind::NoTrash`](super::FailureKind::NoTrash).
    pub fn trash(&self, paths: Vec<PathBuf>) -> Result<JobId, Refused> {
        check_paths(&paths)?;
        refuse_archives(&paths)?;
        self.begin_with(JobKind::Trash, paths, Task::Trash)
    }

    /// Deletes things. There is no way back.
    pub fn delete_for_good(&self, paths: Vec<PathBuf>) -> Result<JobId, Refused> {
        check_paths(&paths)?;
        refuse_archives(&paths)?;
        self.begin_with(JobKind::Delete, paths, Task::Delete)
    }

    fn begin_with(
        &self,
        kind: JobKind,
        paths: Vec<PathBuf>,
        task: impl FnOnce(Vec<PathBuf>) -> Task,
    ) -> Result<JobId, Refused> {
        self.begin(kind, folder_of(&paths), paths.clone(), task(paths))
            .ok_or(Refused::Stopping)
    }

    /// Gives things new names in their folders. A new name may be one that another item of the list has
    /// now.
    pub fn rename(&self, changes: Vec<(PathBuf, OsString)>) -> Result<JobId, Refused> {
        let paths: Vec<PathBuf> = changes.iter().map(|(path, _)| path.clone()).collect();
        check_paths(&paths)?;
        refuse_archives(&paths)?;
        for (_, name) in &changes {
            check_name(name)?;
        }
        self.begin(
            JobKind::Rename,
            folder_of(&paths),
            paths,
            Task::Rename(changes),
        )
        .ok_or(Refused::Stopping)
    }

    /// Gives and takes permissions. Links are left out: they have none of their own.
    pub fn change_mode(&self, paths: Vec<PathBuf>, change: ModeChange) -> Result<JobId, Refused> {
        check_paths(&paths)?;
        refuse_archives(&paths)?;
        let change = ModeChange {
            give: change.give & 0o7777,
            take: change.take & 0o7777,
            ..change
        };
        if change.give | change.take == 0 {
            return Err(Refused::Nothing);
        }
        self.begin(
            JobKind::Mode,
            folder_of(&paths),
            paths.clone(),
            Task::Mode(paths, change),
        )
        .ok_or(Refused::Stopping)
    }

    /// Makes a folder, with all folders on the way: `a/b/c`.
    pub fn make_folder(&self, parent: &Path, inside: &Path) -> Result<JobId, Refused> {
        check_folder(parent)?;
        refuse_archive(parent)?;
        let bad = || Refused::BadName(inside.as_os_str().to_owned());
        let mut names = inside.components();
        let all_plain = names.all(|name| matches!(name, Component::Normal(name) if is_plain(name)));
        if inside.as_os_str().is_empty() || !all_plain {
            return Err(bad());
        }
        // Without doubled slashes.
        let inside: PathBuf = inside.components().collect();
        let first = inside.iter().next().ok_or_else(bad)?;
        self.begin(
            JobKind::MakeFolder,
            parent.to_owned(),
            vec![parent.join(first)],
            Task::MakeFolder(parent.to_owned(), inside),
        )
        .ok_or(Refused::Stopping)
    }

    /// Makes an empty file.
    pub fn make_file(&self, parent: &Path, name: OsString) -> Result<JobId, Refused> {
        check_folder(parent)?;
        refuse_archive(parent)?;
        check_name(&name)?;
        self.begin(
            JobKind::MakeFile,
            parent.to_owned(),
            vec![parent.join(&name)],
            Task::MakeFile(parent.to_owned(), name),
        )
        .ok_or(Refused::Stopping)
    }

    /// Makes a file with these contents, all of it or nothing. If the name is taken, it gets a free one.
    pub fn write_file(
        &self,
        parent: &Path,
        name: OsString,
        contents: Vec<u8>,
    ) -> Result<JobId, Refused> {
        check_folder(parent)?;
        refuse_archive(parent)?;
        check_name(&name)?;
        self.begin(
            JobKind::WriteFile,
            parent.to_owned(),
            vec![parent.join(&name)],
            Task::WriteFile(parent.to_owned(), name, contents),
        )
        .ok_or(Refused::Stopping)
    }

    /// Makes an archive.
    pub fn pack(&self, request: PackRequest) -> Result<JobId, Refused> {
        check_paths(&request.sources)?;
        refuse_archives(&request.sources)?;
        check_folder(&request.folder)?;
        refuse_archive(&request.folder)?;
        check_name(&request.name)?;
        if request.password.is_some() && request.format != PackFormat::Zip {
            return Err(Refused::NoPasswordHere);
        }
        self.begin(
            JobKind::Pack,
            request.folder.clone(),
            request.sources.clone(),
            Task::Pack(Box::new(request)),
        )
        .ok_or(Refused::Stopping)
    }

    /// Turns back the last job. `None` if there is nothing to turn back.
    pub fn undo(&self) -> Option<JobId> {
        self.turn_back(Way::Undo, None)
    }

    /// Does again what was undone last.
    pub fn redo(&self) -> Option<JobId> {
        self.turn_back(Way::Redo, None)
    }

    /// Everything that was done, also in earlier runs of the program, the newest first.
    pub fn steps(&self) -> Vec<Step> {
        lock(&self.shared.history).steps()
    }

    /// Turns back one step of [`Engine::steps`], whatever was done after it. What that has changed stays
    /// as it is. `None` if this step cannot be undone.
    pub fn undo_step(&self, step: u64) -> Option<JobId> {
        self.turn_back(Way::Undo, Some(step))
    }

    /// Does one step again that was undone.
    pub fn redo_step(&self, step: u64) -> Option<JobId> {
        self.turn_back(Way::Redo, Some(step))
    }

    /// What [`Engine::undo`] would turn back.
    pub fn undo_label(&self) -> Option<Label> {
        lock(&self.shared.history).label(Way::Undo)
    }

    /// What [`Engine::redo`] would do again.
    pub fn redo_label(&self) -> Option<Label> {
        lock(&self.shared.history).label(Way::Redo)
    }

    fn turn_back(&self, way: Way, step: Option<u64>) -> Option<JobId> {
        // A new name can be seen in its folder before its job has ended. Whoever turns back at that
        // moment means this change and not the one before.
        let_small_ones_end(&self.all_jobs());
        let entry = lock(&self.shared.history).take(way, step)?;
        let label = entry.label();
        let mut job = Job::new(
            self.new_job_id(),
            way.kind(),
            PathBuf::new(),
            Vec::new(),
            self.shared.bell.clone(),
        );
        job.items = label.items;
        job.first_name = label.first_name;
        let started = self.begin_job(job, Task::TurnBack(way, entry.clone()));
        if started.is_none() {
            lock(&self.shared.history).give_back(way, entry);
        }
        started
    }

    // ---- Threads -------------------------------------------------------------------------------

    fn begin(
        &self,
        kind: JobKind,
        folder: PathBuf,
        selected: Vec<PathBuf>,
        task: Task,
    ) -> Option<JobId> {
        let bell = self.shared.bell.clone();
        self.begin_job(
            Job::new(self.new_job_id(), kind, folder, selected, bell),
            task,
        )
    }

    fn begin_job(&self, job: Job, task: Task) -> Option<JobId> {
        if self.stopping.load(Ordering::Relaxed) {
            return None;
        }
        let (id, job) = (job.id, Arc::new(job));
        let before = {
            let mut jobs = lock(&self.jobs);
            let before = if is_small(job.kind) {
                jobs.clone()
            } else {
                Vec::new()
            };
            jobs.push(job.clone());
            before
        };
        let shared = self.shared.clone();
        self.spawn(move || {
            // Two small changes in a row belong together: the second may take a name that the first one
            // gives up, and it is the first one to be turned back.
            let_small_ones_end(&before);
            drop(before);
            run(&shared, &job, task);
        });
        self.shared.bell.ring();
        Some(id)
    }

    fn work_on(&self, job: Arc<Job>, task: Task) {
        let shared = self.shared.clone();
        self.spawn(move || run(&shared, &job, task));
        self.shared.bell.ring();
    }

    fn spawn(&self, work: impl FnOnce() + Send + 'static) {
        let mut threads = lock(&self.threads);
        threads.retain(|thread| !thread.is_finished());
        threads.push(thread::spawn(work));
    }

    // ---- Jobs ----------------------------------------------------------------------------------

    fn find_job(&self, job: JobId) -> Option<Arc<Job>> {
        lock(&self.jobs)
            .iter()
            .find(|known| known.id == job)
            .cloned()
    }

    fn all_jobs(&self) -> Vec<Arc<Job>> {
        lock(&self.jobs).clone()
    }

    /// All jobs in the order in which they were started, also finished ones until they are cleared.
    pub fn jobs(&self) -> Vec<JobSnapshot> {
        self.all_jobs().iter().map(|job| job.snapshot()).collect()
    }

    /// One job as it is now.
    pub fn job(&self, job: JobId) -> Option<JobSnapshot> {
        Some(self.find_job(job)?.snapshot())
    }

    /// Jobs of an earlier run of the program that did not come to their end. They wait for
    /// [`Engine::resume`] or [`Engine::clean_up`].
    pub fn interrupted(&self) -> Vec<JobSnapshot> {
        let mut jobs = self.jobs();
        jobs.retain(|job| job.state == JobState::Interrupted);
        jobs
    }

    /// Lets a job stand still. Another one may use its disk in the meantime.
    pub fn pause(&self, job: JobId) {
        self.command(job, Job::pause);
    }

    /// Lets a paused or an interrupted job go on.
    pub fn resume(&self, job: JobId) {
        let Some(job) = self.find_job(job) else {
            return;
        };
        match job.take_interrupted() {
            Some(journal) => self.work_on(job, Task::Resume(journal)),
            None => {
                job.go_on();
                self.shared.queue.look_again();
            }
        }
    }

    /// Ends a job early. What is complete stays, what is unfinished is removed.
    pub fn cancel(&self, job: JobId) {
        self.command(job, Job::cancel);
    }

    /// Starts a waiting job although its disk is busy.
    pub fn start_now(&self, job: JobId) {
        self.command(job, Job::start_now);
    }

    fn command(&self, job: JobId, act: impl FnOnce(&Job)) {
        if let Some(job) = self.find_job(job) {
            act(&job);
            self.shared.queue.look_again();
        }
    }

    /// Removes the unfinished files of an interrupted job. What was complete stays and can be undone.
    pub fn clean_up(&self, job: JobId) {
        if let Some(job) = self.find_job(job) {
            if let Some(journal) = job.take_interrupted() {
                self.work_on(job, Task::CleanUp(journal));
            }
        }
    }

    /// Answers a question of a job. `false` if the answer is not possible or the question is gone.
    pub fn answer(&self, job: JobId, question: u32, answer: Answer) -> bool {
        self.find_job(job)
            .is_some_and(|job| job.answer(question, answer))
    }

    /// Gives all open questions of a job the same answer where it is possible. Returns how many.
    pub fn answer_all(&self, job: JobId, answer: Answer) -> usize {
        self.find_job(job).map_or(0, |job| job.answer_all(answer))
    }

    /// Starts a new job with only what did not work in a finished one. `None` if there is nothing, or
    /// if it was done already.
    pub fn retry_failed(&self, job: JobId) -> Option<JobId> {
        let old = self.find_job(job)?;
        let folder = old.folder.clone();
        match old.take_again() {
            Again::Nothing => None,
            Again::Transfer(kind, manner, pairs, options) => {
                let (sources, goals): (Vec<_>, Vec<_>) = pairs.into_iter().unzip();
                let order = Order {
                    kind,
                    sources: sources.clone(),
                    goals,
                    manner,
                };
                let task = Task::Transfer(order, *options);
                self.begin(job_kind(kind), folder, sources, task)
            }
            Again::Paths(paths) => {
                let task = match old.kind {
                    JobKind::Delete => Task::Delete(paths.clone()),
                    _ => Task::Trash(paths.clone()),
                };
                self.begin(old.kind, folder, paths, task)
            }
            Again::Rename(changes) => {
                let paths = changes.iter().map(|(path, _)| path.clone()).collect();
                self.begin(old.kind, folder, paths, Task::Rename(changes))
            }
            Again::Mode(paths, change) => {
                self.begin(old.kind, folder, paths.clone(), Task::Mode(paths, change))
            }
        }
    }

    /// Removes finished jobs from the list.
    pub fn clear_finished(&self) {
        lock(&self.jobs).retain(|job| !job.state().is_finished());
        self.shared.bell.ring();
    }

    /// Removes one finished job from the list.
    pub fn clear(&self, job: JobId) {
        lock(&self.jobs).retain(|known| known.id != job || !known.state().is_finished());
        self.shared.bell.ring();
    }

    /// What jobs that are not finished will create directly in this folder.
    pub fn expected_in(&self, folder: &Path) -> Vec<Expected> {
        let mut expected = Vec::new();
        let jobs = self.all_jobs();
        // Most of the time nothing is going on.
        if jobs.iter().any(|job| job.has_view()) {
            if let Ok(info) = sys::open_folder(folder).and_then(sys::info_of) {
                for job in jobs {
                    job.expected_in(info.id(), &mut expected);
                }
            }
        }
        expected
    }
}

impl Drop for Engine {
    fn drop(&mut self) {
        self.stopping.store(true, Ordering::Relaxed);
        for job in self.all_jobs() {
            job.quit();
        }
        let plans = std::mem::take(&mut *lock(&self.plans));
        for plan in plans.values() {
            plan.stop();
        }
        self.shared.queue.look_again();
        for thread in std::mem::take(&mut *lock(&self.threads)) {
            let _ = thread.join();
        }
        for plan in plans.values() {
            plan.join();
        }
        self.shared.bell.stop();
        if let Some(notifier) = self.notifier.take() {
            // If the engine is dropped inside `notify`, the thread ends after that by itself.
            if notifier.thread().id() != thread::current().id() {
                let _ = notifier.join();
            }
        }
    }
}

fn job_kind(kind: TransferKind) -> JobKind {
    match kind {
        TransferKind::Copy => JobKind::Copy,
        TransferKind::Move => JobKind::Move,
        TransferKind::Unpack => JobKind::Unpack,
    }
}

fn folder_of(paths: &[PathBuf]) -> PathBuf {
    let folder = paths.first().and_then(|path| path.parent());
    folder.map_or_else(PathBuf::new, Path::to_owned)
}

fn check_paths(paths: &[PathBuf]) -> Result<(), Refused> {
    if paths.is_empty() {
        return Err(Refused::Nothing);
    }
    match paths.iter().find(|path| !is_good_path(path)) {
        Some(path) => Err(Refused::BadPath(path.clone())),
        None => Ok(()),
    }
}

/// A full path with a name at its end, and without `..`, which could lead anywhere.
fn is_good_path(path: &Path) -> bool {
    split(path).is_some() && is_good_folder(path)
}

fn is_good_folder(path: &Path) -> bool {
    use std::os::unix::ffi::OsStrExt;
    path.is_absolute()
        && !path.as_os_str().as_bytes().contains(&0)
        && !path.components().any(|part| part == Component::ParentDir)
}

fn check_folder(path: &Path) -> Result<(), Refused> {
    if is_good_folder(path) {
        Ok(())
    } else {
        Err(Refused::BadPath(path.to_owned()))
    }
}

/// Nothing can be changed in an archive. The archive itself is a file like any other, but no folder.
fn refuse_archive(folder: &Path) -> Result<(), Refused> {
    match archive::split(folder) {
        Some(_) => Err(Refused::InArchive(folder.to_owned())),
        None => Ok(()),
    }
}

fn refuse_archives(paths: &[PathBuf]) -> Result<(), Refused> {
    let mut last = None;
    for folder in paths.iter().filter_map(|path| path.parent()) {
        // Usually all are in one folder.
        if last != Some(folder) {
            refuse_archive(folder)?;
            last = Some(folder);
        }
    }
    Ok(())
}

fn check_name(name: &std::ffi::OsStr) -> Result<(), Refused> {
    if is_plain(name) {
        Ok(())
    } else {
        Err(Refused::BadName(name.to_owned()))
    }
}

// These checks stand between a mistake and somebody's files, so they are tested here as plain
// questions. No test hands such a path to an engine.
#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_a_full_path_with_a_name_is_accepted() {
        let refused =
            |path: &str| check_paths(&[path.into()]) == Err(Refused::BadPath(path.into()));
        for path in [
            "", "/", "//", ".", "..", "x", "./x", "/x/..", "/x/../y", "/..", "/x\0y",
        ] {
            assert!(refused(path), "{path:?}");
        }
        for path in ["/x", "/x/", "/x/y", "/x/..y", "/x/y..", "/x/./y"] {
            assert!(!refused(path), "{path:?}");
        }
        assert_eq!(check_paths(&[]), Err(Refused::Nothing));
        let mixed = ["/x".into(), "".into(), "/y".into()];
        assert_eq!(
            check_paths(&mixed),
            Err(Refused::BadPath("".into())),
            "one is enough"
        );
    }

    #[test]
    fn a_destination_may_be_the_top_folder_but_not_relative() {
        assert!(check_folder(Path::new("/")).is_ok());
        for path in ["", ".", "x", "/x/..", "/x\0"] {
            assert!(check_folder(Path::new(path)).is_err(), "{path:?}");
        }
    }
}
