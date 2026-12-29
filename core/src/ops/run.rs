//! What the thread of a job does from its first to its last moment.

use std::collections::HashSet;
use std::ffi::OsString;
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::path::PathBuf;
use std::sync::atomic::Ordering::Relaxed;
use std::sync::{Arc, mpsc};
use std::thread;
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use super::compare::{Comparison, Order, compare, default_answer};
use super::engine::Shared;
use super::history::{Entry, Way};
use super::job::{Halt, Job, Worker, lock};
use super::journal::{Decided, End, Fact, Header, Held, Journal, Record, Selected, Start, token};
use super::plan::{Outcome, Plan, Ready, pattern_of};
use super::sys::{self, Item};
use super::transfer::{Options, Transfer, decisions};
use super::tree::{Depth, Found, Look, Tree, split};
use super::types::{
    Answer, Failure, FailureKind, JobKind, JobState, ModeChange, NoteKind, PackRequest,
    TransferKind,
};
use super::undo::{Handled, undo};
use super::volume::Attached;
use super::{delete, make, mode, pack, recover, rename};

/// What a job is about.
pub enum Task {
    /// A copy or a move that a person has planned. The plan may still be counting.
    Planned(Arc<Plan>),
    /// The same as soon as the plan is ready, with the answers.
    Ready(Arc<Ready>, Vec<Option<Answer>>, Options),
    /// The same without a plan, for a second try.
    Transfer(Order, Options),
    Trash(Vec<PathBuf>),
    Delete(Vec<PathBuf>),
    Rename(Vec<(PathBuf, OsString)>),
    Mode(Vec<PathBuf>, ModeChange),
    MakeFolder(PathBuf, PathBuf),
    MakeFile(PathBuf, OsString),
    WriteFile(PathBuf, OsString, Vec<u8>),
    Pack(Box<PackRequest>),
    TurnBack(Way, Entry),
    /// An interrupted job, by the number of its journal.
    Resume(u64),
    CleanUp(u64),
}

/// Does the job. Whatever happens, the job has an end afterwards.
pub fn run(shared: &Arc<Shared>, job: &Arc<Job>, task: Task) {
    let done = catch_unwind(AssertUnwindSafe(|| {
        let mut away = match task {
            Task::Resume(number) => again(shared, job, number, true),
            Task::CleanUp(number) => again(shared, job, number, false),
            task => first_time(shared, job, task),
        };
        while let Some(Away { journal, volumes }) = away {
            away = match wait_until_back(shared, job, &volumes) {
                Ok(()) => again(shared, job, journal, true),
                Err(Halt::Quitting) => {
                    job.finish(JobState::Interrupted);
                    None
                }
                Err(_) => again(shared, job, journal, false),
            };
        }
    }));
    if done.is_err() {
        // The journal has no end, so the next start of the program can clean up.
        let failure = Failure::because(
            &job.folder,
            FailureKind::System,
            "an error in the program stopped the job",
        );
        job.fail(failure, 0);
        job.finish(JobState::DoneWithFailures);
    }
}

/// A job whose disk or network folder is not there any more.
struct Away {
    journal: u64,
    volumes: Vec<Attached>,
}

/// Waits until all volumes are attached again.
fn wait_until_back(shared: &Shared, job: &Job, volumes: &[Attached]) -> Result<(), Halt> {
    while find_lost(shared, job, volumes)?.is_some() {
        job.rest(shared.look_again);
    }
    Ok(())
}

/// The first of the volumes that is not there. A server that does not answer can hold up whoever asks, and
/// nobody can interrupt that, so it is asked on a thread that can be left behind.
fn find_lost(shared: &Shared, job: &Job, wanted: &[Attached]) -> Result<Option<Attached>, Halt> {
    let (done, result) = mpsc::channel();
    let (volumes, wanted) = (shared.volumes.clone(), wanted.to_vec());
    thread::spawn(move || {
        let lost = wanted.iter().find(|volume| !volumes.is_there(volume));
        let _ = done.send(lost.cloned());
    });
    loop {
        if let Some(halt) = job.halt_by_person() {
            return Err(halt);
        }
        match result.recv_timeout(Duration::from_millis(20)) {
            Ok(lost) => return Ok(lost),
            Err(mpsc::RecvTimeoutError::Timeout) => {}
            Err(mpsc::RecvTimeoutError::Disconnected) => return Ok(None),
        }
    }
}

fn first_time(shared: &Arc<Shared>, job: &Arc<Job>, task: Task) -> Option<Away> {
    let mut worker = Worker::new(shared.clone(), job.clone(), token());
    let undoes = match &task {
        Task::TurnBack(_, entry) => entry.journals.last().copied(),
        _ => None,
    };
    let header = Header {
        kind: job.kind,
        token: worker.token.clone(),
        started: SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map_or(0, |passed| passed.as_secs()),
        items: job.items,
        first_name: job.first_name.clone(),
        undoes,
        boot: shared.boot.clone(),
    };
    let (task, plan) = match task {
        // As long as it is counting, nothing happens that a journal has to know.
        Task::Planned(plan) => match wait_for(&mut worker, &plan) {
            Ok(Some(task)) => (task, Some(plan)),
            other => return end(worker, &header, other.map(|_| ())),
        },
        task => (task, None),
    };
    worker.journal = begin_journal(shared, &header, &task, job);
    if worker.journal.is_none() {
        job.note(NoteKind::NoJournal, &shared.state_dir);
    }
    if let Task::TurnBack(way, entry) = &task {
        // Without a journal there is no number. Zero belongs to no journal.
        let number = worker.journal.as_ref().map_or(0, |journal| journal.number);
        lock(&shared.history).begin(number, *way, entry.clone());
    }
    let result = work(&mut worker, task);
    if let Some(plan) = plan {
        plan.join();
    }
    end(worker, &header, result)
}

fn begin_journal(shared: &Shared, header: &Header, task: &Task, job: &Job) -> Option<Journal> {
    let decided = match task {
        Task::Ready(ready, answers, _) => decisions(&ready.comparison, answers, ready.order.kind),
        _ => Vec::new(),
    };
    let start = Start {
        header,
        selected: &selected_by(task, job),
        decided: &decided,
        replace_for_good: match task {
            Task::Ready(_, _, options) | Task::Transfer(_, options) => options.replace_for_good,
            _ => false,
        },
        manner: match task {
            Task::Ready(ready, ..) => Some(&ready.order.manner),
            Task::Transfer(order, _) => Some(&order.manner),
            _ => None,
        },
        mode: match task {
            Task::Mode(_, change) => Some(*change),
            _ => None,
        },
    };
    shared.library.as_ref()?.create(&start).ok()
}

/// What the journal has to know to go on after a crash.
fn selected_by(task: &Task, job: &Job) -> Vec<Selected> {
    let transfer = |order: Order| {
        let pairs = order.sources.into_iter().zip(order.goals);
        pairs
            .map(|(path, goal)| Selected {
                path,
                goal: Some((goal.folder, goal.name)),
                item: None,
            })
            .collect()
    };
    match task {
        Task::Planned(plan) => transfer(plan.order()),
        Task::Ready(ready, ..) => transfer(ready.order.clone()),
        Task::Transfer(order, _) => transfer(order.clone()),
        Task::Trash(paths) | Task::Delete(paths) | Task::Mode(paths, _) => {
            let items = items_of(paths);
            let pairs = paths.iter().zip(items);
            pairs
                .map(|(path, item)| Selected {
                    path: path.clone(),
                    goal: None,
                    item,
                })
                .collect()
        }
        Task::Rename(changes) => changes
            .iter()
            .map(|(path, name)| Selected {
                goal: path
                    .parent()
                    .map(|folder| (folder.to_owned(), name.clone())),
                path: path.clone(),
                item: None,
            })
            .collect(),
        Task::MakeFolder(parent, inside) => vec![Selected {
            path: parent.join(inside),
            goal: Some((parent.clone(), inside.clone().into_os_string())),
            item: None,
        }],
        Task::MakeFile(parent, name) | Task::WriteFile(parent, name, _) => vec![Selected {
            path: parent.join(name),
            goal: Some((parent.clone(), name.clone())),
            item: None,
        }],
        Task::Pack(request) => {
            let goal = |path: &PathBuf| Selected {
                path: path.clone(),
                goal: Some((request.folder.clone(), request.name.clone())),
                item: None,
            };
            request.sources.iter().map(goal).collect()
        }
        Task::TurnBack(..) | Task::Resume(_) | Task::CleanUp(_) => job
            .selected
            .iter()
            .map(|path| Selected {
                path: path.clone(),
                goal: None,
                item: None,
            })
            .collect(),
    }
}

/// What the selected things are now, so that nothing else is deleted in their place after a crash.
fn items_of(paths: &[PathBuf]) -> Vec<Option<Item>> {
    let mut last = None;
    let mut items = Vec::with_capacity(paths.len());
    for path in paths {
        let item = split(path).and_then(|(folder, name)| {
            if last.as_ref().is_none_or(|(known, _)| *known != folder) {
                last = Some((folder, sys::open_folder(folder).ok()));
            }
            let (_, open) = last.as_ref()?;
            Some(sys::info_at(open.as_ref()?, name).ok()?.item)
        });
        items.push(item);
    }
    items
}

fn work(worker: &mut Worker, task: Task) -> Result<(), Halt> {
    match task {
        Task::Ready(ready, answers, options) => planned(worker, &ready, &answers, &options),
        Task::Transfer(order, options) => transfer(worker, order, options, &[]),
        Task::Trash(paths) => {
            worker.job.set_counted();
            make::trash(worker, &paths, &[])
        }
        Task::Delete(paths) => delete::delete(worker, paths, &[]),
        Task::Rename(changes) => {
            worker.job.set_counted();
            rename::rename(worker, changes)
        }
        Task::Mode(paths, change) => mode::change(worker, &paths, change, &[], HashSet::new()),
        Task::MakeFolder(parent, inside) => {
            worker.job.set_counted();
            make::make_folder(worker, &parent, &inside);
            Ok(())
        }
        Task::MakeFile(parent, name) => {
            worker.job.set_counted();
            make::make_file(worker, &parent, &name);
            Ok(())
        }
        Task::WriteFile(parent, name, contents) => {
            worker.job.set_counted();
            make::write_file(worker, &parent, &name, &contents)
        }
        Task::Pack(request) => pack::pack(worker, &request),
        Task::TurnBack(_, entry) => turn_back(worker, &entry, &[]),
        Task::Planned(_) | Task::Resume(_) | Task::CleanUp(_) => Ok(()),
    }
}

// ---- Copy and move -----------------------------------------------------------------------------

/// Waits until a plan is ready. `None` if it cannot be, which is a failure of the job then.
fn wait_for(worker: &mut Worker, plan: &Plan) -> Result<Option<Task>, Halt> {
    let job = worker.job.clone();
    let result = loop {
        match plan.outcome(Duration::from_millis(50)) {
            Outcome::Ready {
                ready,
                answers,
                replace_for_good,
            } => {
                let options = Options {
                    replace_for_good,
                    is_shallow: ready.is_shallow,
                    ..Options::default()
                };
                let answers = if ready.is_shallow {
                    Vec::new()
                } else {
                    answers
                };
                break Ok(Some(Task::Ready(ready, answers, options)));
            }
            Outcome::Failed(failure) => {
                job.fail(failure, 0);
                break Ok(None);
            }
            Outcome::Counting(found) => {
                job.set_totals(found, true);
                if let Err(halt) = worker.check() {
                    break Err(halt);
                }
            }
        }
    };
    plan.stop();
    if !matches!(result, Ok(Some(_))) {
        plan.join();
    }
    result
}

fn planned(
    worker: &mut Worker,
    ready: &Ready,
    answers: &[Option<Answer>],
    options: &Options,
) -> Result<(), Halt> {
    let mut comparison = ready.comparison.clone();
    let mut answers = answers.to_vec();
    worker.needs(comparison.all_volumes());
    match make::make_destinations(worker, &ready.order) {
        Ok(false) => {}
        Ok(true) => {
            // Now there is something to compare with. As a rule it is empty.
            let Some(now) = compare_now(worker, &ready.tree, &ready.order)? else {
                return Ok(());
            };
            answers = default_answers(&now, ready.order.kind);
            comparison = Arc::new(now);
        }
        Err(failure) => return did_not_work(worker, failure),
    }
    let transfer_of_plan = Transfer::new(
        worker,
        ready.order.clone(),
        ready.tree.clone(),
        comparison,
        &answers,
        options.clone(),
    );
    let left = transfer_of_plan.run(&answers)?;
    if left.is_empty() {
        return Ok(());
    }
    // Some folders met something at their destination in the last moment. Now their contents matter.
    let rest = Order {
        kind: ready.order.kind,
        sources: left
            .iter()
            .map(|&top| ready.order.sources[top].clone())
            .collect(),
        goals: left
            .iter()
            .map(|&top| ready.order.goals[top].clone())
            .collect(),
        manner: ready.order.manner.clone(),
    };
    let all = ready.tree.total();
    let options = Options {
        is_shallow: false,
        before: Found {
            files: all.files - left.len() as u64,
            ..all
        },
        ..options.clone()
    };
    transfer(worker, rest, options, &[])
}

/// A copy or a move without a plan. What a person has `decided` before still counts; new questions
/// come up while it works.
fn transfer(
    worker: &mut Worker,
    order: Order,
    options: Options,
    decided: &[Decided],
) -> Result<(), Halt> {
    let job = worker.job.clone();
    let before = options.before;
    let without = pattern_of(&order.manner);
    let look = Look {
        depth: Depth::All,
        unpack: order.kind == TransferKind::Unpack,
        without: without.as_ref(),
    };
    let tree = Tree::read_with(&order.sources, look, &mut |found| {
        let sum = Found {
            files: before.files + found.files,
            folders: before.folders + found.folders,
            bytes: before.bytes + found.bytes,
            ..found
        };
        job.set_totals(sum, true);
        job.halt().is_none()
    });
    let Some(tree) = tree else {
        return Err(job.halt().unwrap_or(Halt::Cancelled));
    };
    if let Err(failure) = make::make_destinations(worker, &order) {
        return did_not_work(worker, failure);
    }
    let Some(comparison) = compare_now(worker, &tree, &order)? else {
        return Ok(());
    };
    let answers: Vec<_> = comparison
        .taken
        .iter()
        .map(|taken| {
            let earlier = decided.iter().rev().find(|decided| {
                decided.target == taken.conflict.target && decided.item == taken.item
            });
            earlier
                .map(|decided| decided.answer)
                .filter(|&answer| taken.conflict.allows(answer))
                .or_else(|| default_answer(taken.conflict.relation, order.kind))
        })
        .collect();
    let (tree, comparison) = (Arc::new(tree), Arc::new(comparison));
    Transfer::new(worker, order, tree, comparison, &answers, options)
        .run(&answers)
        .map(|_| ())
}

/// Compares in the middle of a job. `None` if that is impossible, which is a failure of the job then.
fn compare_now(
    worker: &mut Worker,
    tree: &Tree,
    order: &Order,
) -> Result<Option<Comparison>, Halt> {
    let (shared, job) = (worker.shared.clone(), worker.job.clone());
    let go_on = &mut || job.halt().is_none();
    match compare(tree, order, &*shared.volumes, &shared.trashes, go_on) {
        Ok(Some(comparison)) => Ok(Some(comparison)),
        Ok(None) => Err(job.halt().unwrap_or(Halt::Cancelled)),
        Err(failure) => did_not_work(worker, failure).map(|()| None),
    }
}

/// The whole job cannot be done, or not now.
fn did_not_work(worker: &mut Worker, failure: Failure) -> Result<(), Halt> {
    if worker.went_away(&failure) {
        return Err(Halt::Away);
    }
    worker.job.fail(failure, 0);
    Ok(())
}

fn default_answers(comparison: &Comparison, kind: TransferKind) -> Vec<Option<Answer>> {
    let taken = comparison.taken.iter();
    taken
        .map(|taken| default_answer(taken.conflict.relation, kind))
        .collect()
}

// ---- Undo and redo -----------------------------------------------------------------------------

/// `own` are facts that an interrupted run of this very job has written.
fn turn_back(worker: &mut Worker, entry: &Entry, own: &[Option<Fact>]) -> Result<(), Halt> {
    let shared = worker.shared.clone();
    let mut volumes = Vec::new();
    let mut read = |numbers: &[u64]| {
        let library = shared.library.as_ref()?;
        let mut facts = Vec::new();
        for &number in numbers {
            let record = library.read(number).ok()?;
            facts.extend(record.facts);
            volumes.extend(record.volumes);
        }
        Some(facts)
    };
    let (Some(facts), Some(mut done)) = (read(&entry.journals), read(&entry.tried)) else {
        let failure = Failure::because(
            &shared.state_dir,
            FailureKind::Missing,
            "the journal of this job cannot be read",
        );
        worker.job.fail(failure, 0);
        return Ok(());
    };
    worker.needs_again(volumes.into_iter());
    done.extend_from_slice(own);
    undo(worker, facts, Handled::of(&done))
}

// ---- After a crash -----------------------------------------------------------------------------

fn again(shared: &Arc<Shared>, job: &Arc<Job>, number: u64, go_on: bool) -> Option<Away> {
    let Some((lock, mut record)) = open_again(shared, number) else {
        // Another window of the program works on it.
        job.give_back_interrupted(number);
        return None;
    };
    let lost = match find_lost(shared, job, &record.volumes) {
        Ok(lost) => lost,
        Err(Halt::Quitting) => {
            job.finish(JobState::Interrupted);
            return None;
        }
        // The person wants to end it, and nobody knows yet whether the disk is there.
        Err(_) => record.volumes.first().cloned(),
    };
    if let (Some(lost), true) = (&lost, go_on && job.halt_by_person().is_none()) {
        // What cannot be seen must not be taken for something that did not happen.
        job.goes_away(&lost.name);
        return Some(Away {
            journal: number,
            volumes: record.volumes,
        });
    }
    let mut worker = Worker::new(shared.clone(), job.clone(), record.header.token.clone());
    let journal = shared
        .library
        .as_ref()
        .and_then(|library| library.go_on(number, lock, &record).ok());
    if journal.is_none() {
        job.note(NoteKind::NoJournal, &shared.state_dir);
    }
    worker.journal = journal;
    worker.volumes.clone_from(&record.volumes);
    if lost.is_some() {
        if let Some(folder) = record.folders.first() {
            job.note(NoteKind::LeftBehind, folder);
        }
        return end(worker, &record.header, Err(Halt::Cancelled));
    }
    job.start_over();
    if !go_on {
        record.parts.clear();
    }
    recover::settle(&mut worker, &mut record);
    let result = if let Some(halt) = job.halt() {
        Err(halt)
    } else if go_on {
        rest(&mut worker, &record)
    } else {
        if matches!(
            record.header.kind,
            JobKind::Copy | JobKind::Move | JobKind::Unpack
        ) {
            recover::finish_folders(&record);
        }
        Err(Halt::Cancelled)
    };
    end(worker, &record.header, result)
}

fn open_again(shared: &Shared, number: u64) -> Option<(Held, Record)> {
    let library = shared.library.as_ref()?;
    let lock = library.lock(number).ok()??;
    Some((lock, library.read(number).ok()?))
}

fn rest(worker: &mut Worker, record: &Record) -> Result<(), Halt> {
    let job = worker.job.clone();
    let first = record.selected.first();
    let goal = first.and_then(|selected| selected.goal.clone());
    match (record.header.kind, goal) {
        (JobKind::Copy | JobKind::Move | JobKind::Unpack, _) => {
            let (order, options) = recover::rest_of_transfer(record, &worker.shared.boot);
            if order.sources.is_empty() {
                return Ok(());
            }
            let result = transfer(worker, order, options, &record.decided);
            if !matches!(result, Err(Halt::Quitting | Halt::Away)) {
                // Those that nobody has gone on with, for example because their source is gone.
                for part in record.parts.values() {
                    let _ = std::fs::remove_file(&part.path);
                }
            }
            result
        }
        (JobKind::Trash, _) => {
            let (paths, items) = pairs(recover::rest_of_selection(worker, record));
            job.set_counted();
            make::trash(worker, &paths, &items)
        }
        (JobKind::Delete, _) => {
            let (paths, items) = pairs(recover::rest_of_selection(worker, record));
            delete::delete(worker, paths, &items)
        }
        (JobKind::Mode, _) => {
            let (paths, items) = pairs(recover::rest_of_selection(worker, record));
            mode::change(worker, &paths, record.mode, &items, mode::closed_by(record))
        }
        (JobKind::Rename, _) => {
            job.set_counted();
            rename::rename(worker, recover::rest_of_renames(record))
        }
        (JobKind::MakeFolder, Some((parent, inside))) => {
            job.set_counted();
            if parent.join(&inside).is_dir() {
                job.files.done.store(1, Relaxed);
            } else {
                make::make_folder(worker, &parent, &PathBuf::from(inside));
            }
            Ok(())
        }
        (JobKind::MakeFile, Some((parent, name))) => {
            job.set_counted();
            if record.facts.iter().flatten().next().is_none() {
                make::make_file(worker, &parent, &name);
            }
            Ok(())
        }
        (JobKind::Undo | JobKind::Redo, _) => {
            let number = worker.journal.as_ref().map_or(0, |journal| journal.number);
            let busy = lock(&worker.shared.history).busy_with(number);
            match busy {
                Some((_, entry)) => turn_back(worker, &entry, &record.facts),
                None => {
                    let failure = Failure::because(
                        &worker.shared.state_dir,
                        FailureKind::Missing,
                        "the journal of this job cannot be read",
                    );
                    job.fail(failure, 0);
                    Ok(())
                }
            }
        }
        (kind @ (JobKind::Pack | JobKind::WriteFile), _) => {
            let mut facts = record.facts.iter().flatten();
            if facts.any(|fact| matches!(fact, Fact::Placed { .. })) {
                return Ok(());
            }
            let reason = if kind == JobKind::Pack {
                // Its end is written last, and the password was never stored.
                "an archive cannot be continued, please make it again"
            } else {
                "its contents were only in the memory of the program"
            };
            let failure = Failure::because(&job.folder, FailureKind::NotPossible, reason);
            job.fail(failure, 0);
            Ok(())
        }
        (JobKind::MakeFolder | JobKind::MakeFile, None) => Ok(()),
    }
}

fn pairs(selected: Vec<Selected>) -> (Vec<PathBuf>, Vec<Option<Item>>) {
    selected
        .into_iter()
        .map(|selected| (selected.path, selected.item))
        .unzip()
}

// ---- The end -----------------------------------------------------------------------------------

fn end(mut worker: Worker, header: &Header, result: Result<(), Halt>) -> Option<Away> {
    let (shared, job) = (worker.shared.clone(), worker.job.clone());
    worker.leave_queue();
    // It may have been the last thing it did.
    let result = match job.halt() {
        Some(Halt::Away) => Err(Halt::Away),
        _ => result,
    };
    let (end, state) = match result {
        Err(Halt::Quitting) => {
            // The journal has no end, so the next start of the program finds the job.
            if let Some(journal) = &mut worker.journal {
                journal.save();
            }
            job.finish(JobState::Interrupted);
            return None;
        }
        Err(Halt::Away) => {
            let mut journal = worker.journal.take()?;
            journal.went_away();
            return Some(Away {
                journal: journal.number,
                volumes: std::mem::take(&mut worker.volumes),
            });
        }
        Err(Halt::Cancelled) => (End::Cancelled, JobState::Cancelled),
        Ok(()) if job.has_failures() => (End::Failed, JobState::DoneWithFailures),
        Ok(()) => (End::Done, JobState::Done),
    };
    let journal = worker.journal.take();
    let is_broken = journal.as_ref().is_some_and(|journal| journal.is_broken());
    let number = journal.as_ref().map_or(0, |journal| journal.number);
    let can_undo = journal.is_some_and(|journal| journal.end(end));
    if is_broken {
        job.note(NoteKind::NoJournal, &shared.state_dir);
    }
    {
        let first = shared.library.as_ref().and_then(|it| it.first_of(number));
        let mut history = lock(&shared.history);
        match header.kind {
            JobKind::Undo | JobKind::Redo => history.end(number, can_undo, end),
            _ => history.add(number, header, first.as_ref(), can_undo),
        }
        if let Some(library) = &shared.library {
            let gone = library.tidy(&history.in_use());
            history.forget(&gone);
        }
    }
    // Last, because whoever sees the end may ask for an undo at once.
    job.finish(state);
    None
}
