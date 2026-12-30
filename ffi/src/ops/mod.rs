//! The file operations for C. `include/native_commander_ops.h` is the contract; this only keeps it.

mod comparing;
mod types;
mod views;

use std::error::Error;
use std::ffi::{OsStr, c_void};
use std::os::unix::ffi::OsStrExt;
use std::path::{Path, PathBuf};
use std::ptr;

use nc_core::ops::{
    Check, Config, Engine, JobId, Manner, ModeChange, PackRequest, PlanId, Request, TransferKind,
    proposed_name, summary_of_modes,
};

use crate::bytes;
use crate::error::NcError;
use crate::guard::guarded;
use crate::marks::NcBytes;
pub use comparing::*;
pub use types::{
    NcAmount, NcConflict, NcExpected, NcFailure, NcJob, NcLabel, NcManner, NcModeChange,
    NcModeSummary, NcNote, NcPlan, NcProblem, NcStep, NcText, NcVolume,
};
pub use views::*;

/// The engine of a program. C code sees only a pointer to it.
pub struct NcEngine(Engine);

// The header allows calls from every thread at the same time.
const _: () = {
    const fn is_for_all_threads<T: Send + Sync>() {}
    is_for_all_threads::<NcEngine>();
};

/// Called when something changed.
pub type NcNotify = Option<unsafe extern "C" fn(context: *mut c_void)>;

/// The pointer that the caller wants back in every call of `notify`.
struct Context(*mut c_void);

// SAFETY: the library never looks behind the pointer. The header says that `notify` runs on a thread
// of the library, so the caller has to give something that can be used there.
unsafe impl Send for Context {}
// SAFETY: the same.
unsafe impl Sync for Context {}

impl Context {
    fn pointer(&self) -> *mut c_void {
        self.0
    }
}

/// Starts the engine.
///
/// # Safety
/// The two paths are null or point to that many readable bytes. `notify` may be called on another thread
/// with `context` until [`nc_engine_free`] returns. `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_engine_new(
    state_folder: *const u8,
    state_folder_length: usize,
    trash_home: *const u8,
    trash_home_length: usize,
    notify: NcNotify,
    context: *mut c_void,
    error: *mut NcError,
) -> *mut NcEngine {
    // SAFETY: the caller promises that the bytes are readable.
    let (state, trash) = unsafe {
        (
            path(state_folder, state_folder_length),
            path(trash_home, trash_home_length),
        )
    };
    let context = Context(context);
    let start = || {
        if !state.is_absolute() || !trash.is_absolute() {
            return Err("a full path is needed for both folders".into());
        }
        let config = Config::new(state, trash, move || {
            if let Some(notify) = notify {
                // SAFETY: the caller promises that it can be called with this pointer.
                unsafe { notify(context.pointer()) };
            }
        });
        Ok(Box::into_raw(Box::new(NcEngine(Engine::new(config)))))
    };
    // SAFETY: the caller promises that `error` is null or writable.
    unsafe { report(ptr::null_mut(), error, start) }
}

/// Stops everything and ends the engine.
///
/// # Safety
/// `engine` is null or came from [`nc_engine_new`], was not freed before, and nobody else uses it.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_engine_free(engine: *mut NcEngine) {
    guarded((), || {
        if !engine.is_null() {
            // SAFETY: the pointer came from `Box::into_raw`, and the caller frees it only once.
            drop(unsafe { Box::from_raw(engine) });
        }
    });
}

fn check_of(number: u8) -> Option<Check> {
    match number {
        0 => Some(Check::Never),
        1 => Some(Check::Moves),
        2 => Some(Check::Always),
        _ => None,
    }
}

// ---- Plans -------------------------------------------------------------------------------------

/// Starts to count what a copy or a move would mean.
///
/// # Safety
/// `engine` is null or a living engine. The texts are null or point to that many readable bytes. `manner`
/// is null or readable. `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_plan_new(
    engine: *mut NcEngine,
    kind: u32,
    sources: *const u8,
    sources_length: usize,
    destination: *const u8,
    destination_length: usize,
    new_name: *const u8,
    new_name_length: usize,
    manner: *const NcManner,
    error: *mut NcError,
) -> u64 {
    // SAFETY: the caller promises that the bytes are readable, also those of `manner`.
    let (sources, destination, new_name, manner) = unsafe {
        (
            paths(sources, sources_length),
            path(destination, destination_length),
            name(new_name, new_name_length),
            manner.as_ref().map(|manner| {
                let without = bytes(manner.without.bytes, manner.without.length);
                (manner, without)
            }),
        )
    };
    let plan = |engine: &Engine| {
        let request = Request {
            kind: match kind {
                0 => TransferKind::Copy,
                1 => TransferKind::Move,
                2 => TransferKind::Unpack,
                _ => return Err("neither a copy nor a move nor unpacking".into()),
            },
            sources: sources.iter().map(PathBuf::from).collect(),
            destination: destination.to_owned(),
            new_name: (!new_name.is_empty()).then(|| new_name.to_owned()),
            manner: match manner {
                None => Manner::default(),
                Some((manner, without)) => Manner {
                    check: check_of(manner.check).ok_or("nobody knows this way to check")?,
                    without: String::from_utf8_lossy(without).into_owned(),
                    make_destination: manner.make_destination,
                },
            },
        };
        Ok(engine.plan(request)?.0)
    };
    // SAFETY: the same promises.
    unsafe { command(engine, 0, error, plan) }
}

/// Another destination for a plan.
///
/// # Safety
/// `engine` is null or a living engine. `path` is null or points to `path_length` readable bytes. `error`
/// is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_plan_set_destination(
    engine: *mut NcEngine,
    plan: u64,
    path: *const u8,
    path_length: usize,
    error: *mut NcError,
) -> bool {
    // SAFETY: the caller promises that the bytes are readable.
    let path = unsafe { self::path(path, path_length) };
    let change = |engine: &Engine| {
        engine.set_destination(PlanId(plan), path)?;
        Ok(true)
    };
    // SAFETY: the same promises.
    unsafe { command(engine, false, error, change) }
}

/// Which copies will be read back from the disk.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_plan_set_check(engine: *mut NcEngine, plan: u64, check: u32) -> bool {
    let change = |engine: &Engine| {
        let check = u8::try_from(check).ok().and_then(check_of);
        check
            .map(|check| engine.set_check(PlanId(plan), check))
            .is_some()
    };
    // SAFETY: the same promise.
    unsafe { ask(engine, false, change) }
}

/// Another name at the destination for a plan with one source.
///
/// # Safety
/// `engine` is null or a living engine. `name` is null or points to `name_length` readable bytes. `error`
/// is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_plan_set_new_name(
    engine: *mut NcEngine,
    plan: u64,
    name: *const u8,
    name_length: usize,
    error: *mut NcError,
) -> bool {
    // SAFETY: the caller promises that the bytes are readable.
    let name = unsafe { self::name(name, name_length) };
    let change = |engine: &Engine| {
        engine.set_new_name(PlanId(plan), (!name.is_empty()).then(|| name.to_owned()))?;
        Ok(true)
    };
    // SAFETY: the same promises.
    unsafe { command(engine, false, error, change) }
}

/// Decides about one taken name.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_plan_answer(
    engine: *mut NcEngine,
    plan: u64,
    version: u64,
    conflict: usize,
    answer: u32,
) -> bool {
    let decide = |engine: &Engine| {
        types::answer(answer)
            .is_some_and(|answer| engine.answer_conflict(PlanId(plan), version, conflict, answer))
    };
    // SAFETY: the same promise.
    unsafe { ask(engine, false, decide) }
}

/// Decides about all taken names of one kind.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_plan_answer_relation(
    engine: *mut NcEngine,
    plan: u64,
    version: u64,
    relation: u32,
    answer: u32,
) -> usize {
    let decide = |engine: &Engine| match (types::relation(relation), types::answer(answer)) {
        (Some(relation), Some(answer)) => {
            engine.answer_relation(PlanId(plan), version, relation, answer)
        }
        _ => 0,
    };
    // SAFETY: the same promise.
    unsafe { ask(engine, 0, decide) }
}

/// Decides about all taken names.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_plan_answer_all(
    engine: *mut NcEngine,
    plan: u64,
    version: u64,
    answer: u32,
) -> usize {
    let decide = |engine: &Engine| {
        types::answer(answer).map_or(0, |answer| {
            engine.answer_all_conflicts(PlanId(plan), version, answer)
        })
    };
    // SAFETY: the same promise.
    unsafe { ask(engine, 0, decide) }
}

/// Whether what is replaced may be deleted where there is no trash.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_plan_allow_replacing_for_good(
    engine: *mut NcEngine,
    plan: u64,
    allow: bool,
) {
    // SAFETY: the same promise.
    unsafe {
        ask(engine, (), |engine| {
            engine.allow_replacing_for_good(PlanId(plan), allow);
        });
    }
}

/// Reads both files of a conflict.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_plan_compare_contents(
    engine: *mut NcEngine,
    plan: u64,
    version: u64,
    conflict: usize,
) -> bool {
    // SAFETY: the same promise.
    unsafe {
        ask(engine, false, |engine| {
            engine.compare_contents(PlanId(plan), version, conflict)
        })
    }
}

/// Compares again.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_plan_look_again(engine: *mut NcEngine, plan: u64) {
    // SAFETY: the same promise.
    unsafe { ask(engine, (), |engine| engine.look_again(PlanId(plan))) }
}

/// Forgets a plan.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_plan_discard(engine: *mut NcEngine, plan: u64) {
    // SAFETY: the same promise.
    unsafe { ask(engine, (), |engine| engine.discard_plan(PlanId(plan))) }
}

/// Turns a plan into a job.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_plan_start(engine: *mut NcEngine, plan: u64) -> u64 {
    // SAFETY: the same promise.
    unsafe { ask(engine, 0, |engine| number(engine.start(PlanId(plan)))) }
}

// ---- Jobs without a plan -----------------------------------------------------------------------

/// Moves things to the trash.
///
/// # Safety
/// `engine` is null or a living engine. `paths` is null or points to `paths_length` readable bytes.
/// `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_engine_trash(
    engine: *mut NcEngine,
    paths: *const u8,
    paths_length: usize,
    error: *mut NcError,
) -> u64 {
    // SAFETY: the caller promises that the bytes are readable.
    let paths = unsafe { self::paths(paths, paths_length) };
    let begin = |engine: &Engine| Ok(engine.trash(paths.iter().map(PathBuf::from).collect())?.0);
    // SAFETY: the same promises.
    unsafe { command(engine, 0, error, begin) }
}

/// Deletes things without a way back.
///
/// # Safety
/// `engine` is null or a living engine. `paths` is null or points to `paths_length` readable bytes.
/// `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_engine_delete_for_good(
    engine: *mut NcEngine,
    paths: *const u8,
    paths_length: usize,
    error: *mut NcError,
) -> u64 {
    // SAFETY: the caller promises that the bytes are readable.
    let paths = unsafe { self::paths(paths, paths_length) };
    let begin = |engine: &Engine| {
        let paths = paths.iter().map(PathBuf::from).collect();
        Ok(engine.delete_for_good(paths)?.0)
    };
    // SAFETY: the same promises.
    unsafe { command(engine, 0, error, begin) }
}

/// Gives things new names.
///
/// # Safety
/// `engine` is null or a living engine. `paths` and `new_names` are null or point to that many readable
/// bytes. `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_engine_rename(
    engine: *mut NcEngine,
    paths: *const u8,
    paths_length: usize,
    new_names: *const u8,
    new_names_length: usize,
    error: *mut NcError,
) -> u64 {
    // SAFETY: the caller promises that the bytes are readable.
    let (paths, names) = unsafe {
        (
            self::paths(paths, paths_length),
            self::paths(new_names, new_names_length),
        )
    };
    let begin = |engine: &Engine| {
        if paths.len() != names.len() {
            return Err("not one new name for each path".into());
        }
        let pairs = paths.iter().zip(&names);
        let changes = pairs.map(|(path, &name)| (PathBuf::from(path), name.to_owned()));
        Ok(engine.rename(changes.collect())?.0)
    };
    // SAFETY: the same promises.
    unsafe { command(engine, 0, error, begin) }
}

/// Gives and takes permissions.
///
/// # Safety
/// `engine` is null or a living engine. `paths` is null or points to `paths_length` readable bytes.
/// `change` is null or readable. `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_engine_change_mode(
    engine: *mut NcEngine,
    paths: *const u8,
    paths_length: usize,
    change: *const NcModeChange,
    error: *mut NcError,
) -> u64 {
    // SAFETY: the caller promises that the bytes and the change are readable.
    let (paths, change) = unsafe { (self::paths(paths, paths_length), change.as_ref()) };
    let change = change.copied().unwrap_or_default();
    let begin = |engine: &Engine| {
        let paths = paths.iter().map(PathBuf::from).collect();
        let change = ModeChange {
            give: change.give,
            take: change.take,
            inside: change.inside,
        };
        Ok(engine.change_mode(paths, change)?.0)
    };
    // SAFETY: the same promises.
    unsafe { command(engine, 0, error, begin) }
}

/// Asks the disk for the permissions of these files and folders.
///
/// # Safety
/// `paths` is null or points to `paths_length` readable bytes. `out` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_mode_summary(
    paths: *const u8,
    paths_length: usize,
    out: *mut NcModeSummary,
) -> bool {
    // SAFETY: the caller promises that the bytes are readable and that `out` is writable.
    let (paths, out) = unsafe { (self::paths(paths, paths_length), out.as_mut()) };
    let Some(out) = out else {
        return false;
    };
    *out = guarded(NcModeSummary::default(), || {
        let paths: Vec<PathBuf> = paths.iter().map(PathBuf::from).collect();
        summary_of_modes(&paths).into()
    });
    out.files + out.folders + out.links > 0
}

/// Makes an archive.
///
/// # Safety
/// `engine` is null or a living engine. The texts are null or point to that many readable bytes. `error`
/// is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_engine_pack(
    engine: *mut NcEngine,
    sources: *const u8,
    sources_length: usize,
    folder: *const u8,
    folder_length: usize,
    name: *const u8,
    name_length: usize,
    password: *const u8,
    password_length: usize,
    format: u32,
    level: u32,
    replace: bool,
    error: *mut NcError,
) -> u64 {
    // SAFETY: the caller promises that the bytes are readable.
    let (sources, folder, name, password) = unsafe {
        (
            paths(sources, sources_length),
            path(folder, folder_length),
            self::name(name, name_length),
            bytes(password, password_length),
        )
    };
    let begin = |engine: &Engine| {
        let request = PackRequest {
            sources: sources.iter().map(PathBuf::from).collect(),
            folder: folder.to_owned(),
            name: name.to_owned(),
            format: types::pack_format(format).ok_or("there is no such kind of archive")?,
            level: types::pack_level(level).ok_or("there is no such level")?,
            password: match password {
                [] => None,
                text => Some(String::from_utf8(text.to_vec())?),
            },
            replace,
        };
        Ok(engine.pack(request)?.0)
    };
    // SAFETY: the same promises.
    unsafe { command(engine, 0, error, begin) }
}

/// A name for a new archive, without its ending.
///
/// # Safety
/// `sources` is null or points to `sources_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_pack_proposed_name(
    sources: *const u8,
    sources_length: usize,
) -> NcBytes {
    // SAFETY: the same promise.
    let sources = unsafe { paths(sources, sources_length) };
    guarded(NcBytes::empty(), || {
        let sources: Vec<PathBuf> = sources.iter().map(PathBuf::from).collect();
        NcBytes::new(proposed_name(&sources).into_encoded_bytes())
    })
}

/// Makes a folder with all folders on the way.
///
/// # Safety
/// `engine` is null or a living engine. The texts are null or point to that many readable bytes. `error`
/// is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_engine_make_folder(
    engine: *mut NcEngine,
    parent: *const u8,
    parent_length: usize,
    inside: *const u8,
    inside_length: usize,
    error: *mut NcError,
) -> u64 {
    // SAFETY: the caller promises that the bytes are readable.
    let (parent, inside) = unsafe { (path(parent, parent_length), path(inside, inside_length)) };
    let begin = |engine: &Engine| Ok(engine.make_folder(parent, inside)?.0);
    // SAFETY: the same promises.
    unsafe { command(engine, 0, error, begin) }
}

/// Makes an empty file.
///
/// # Safety
/// `engine` is null or a living engine. The texts are null or point to that many readable bytes. `error`
/// is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_engine_make_file(
    engine: *mut NcEngine,
    parent: *const u8,
    parent_length: usize,
    name: *const u8,
    name_length: usize,
    error: *mut NcError,
) -> u64 {
    // SAFETY: the caller promises that the bytes are readable.
    let (parent, name) = unsafe { (path(parent, parent_length), self::name(name, name_length)) };
    let begin = |engine: &Engine| Ok(engine.make_file(parent, name.to_owned())?.0);
    // SAFETY: the same promises.
    unsafe { command(engine, 0, error, begin) }
}

/// Makes a file with these contents.
///
/// # Safety
/// `engine` is null or a living engine. The texts and `contents` are null or point to that many readable
/// bytes. `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_engine_write_file(
    engine: *mut NcEngine,
    parent: *const u8,
    parent_length: usize,
    name: *const u8,
    name_length: usize,
    contents: *const u8,
    contents_length: usize,
    error: *mut NcError,
) -> u64 {
    // SAFETY: the caller promises that the bytes are readable.
    let (parent, name) = unsafe { (path(parent, parent_length), self::name(name, name_length)) };
    // SAFETY: the same promise.
    let contents = unsafe { bytes(contents, contents_length) }.to_vec();
    let begin = |engine: &Engine| {
        let job = engine.write_file(parent, name.to_owned(), contents);
        Ok(job?.0)
    };
    // SAFETY: the same promises.
    unsafe { command(engine, 0, error, begin) }
}

/// Turns back the last job.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_engine_undo(engine: *mut NcEngine) -> u64 {
    // SAFETY: the same promise.
    unsafe { ask(engine, 0, |engine| number(engine.undo())) }
}

/// Does again what was undone last.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_engine_redo(engine: *mut NcEngine) -> u64 {
    // SAFETY: the same promise.
    unsafe { ask(engine, 0, |engine| number(engine.redo())) }
}

/// Turns back one step, whatever was done after it.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_engine_undo_step(engine: *mut NcEngine, step: u64) -> u64 {
    // SAFETY: the same promise.
    unsafe { ask(engine, 0, |engine| number(engine.undo_step(step))) }
}

/// Does one step again that was undone.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_engine_redo_step(engine: *mut NcEngine, step: u64) -> u64 {
    // SAFETY: the same promise.
    unsafe { ask(engine, 0, |engine| number(engine.redo_step(step))) }
}

// ---- Commands for jobs -------------------------------------------------------------------------

/// Lets a job stand still.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_job_pause(engine: *mut NcEngine, job: u64) {
    // SAFETY: the same promise.
    unsafe { ask(engine, (), |engine| engine.pause(JobId(job))) }
}

/// Lets a paused or an interrupted job go on.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_job_resume(engine: *mut NcEngine, job: u64) {
    // SAFETY: the same promise.
    unsafe { ask(engine, (), |engine| engine.resume(JobId(job))) }
}

/// Ends a job early.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_job_cancel(engine: *mut NcEngine, job: u64) {
    // SAFETY: the same promise.
    unsafe { ask(engine, (), |engine| engine.cancel(JobId(job))) }
}

/// Starts a waiting job although its disk is busy.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_job_start_now(engine: *mut NcEngine, job: u64) {
    // SAFETY: the same promise.
    unsafe { ask(engine, (), |engine| engine.start_now(JobId(job))) }
}

/// Removes the unfinished files of an interrupted job.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_job_clean_up(engine: *mut NcEngine, job: u64) {
    // SAFETY: the same promise.
    unsafe { ask(engine, (), |engine| engine.clean_up(JobId(job))) }
}

/// Answers one question of a job.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_job_answer(
    engine: *mut NcEngine,
    job: u64,
    question: u32,
    answer: u32,
) -> bool {
    let decide = |engine: &Engine| {
        types::answer(answer).is_some_and(|answer| engine.answer(JobId(job), question, answer))
    };
    // SAFETY: the same promise.
    unsafe { ask(engine, false, decide) }
}

/// Answers all open questions of a job.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_job_answer_all(engine: *mut NcEngine, job: u64, answer: u32) -> usize {
    let decide = |engine: &Engine| {
        types::answer(answer).map_or(0, |answer| engine.answer_all(JobId(job), answer))
    };
    // SAFETY: the same promise.
    unsafe { ask(engine, 0, decide) }
}

/// Starts a new job with what did not work.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_job_retry_failed(engine: *mut NcEngine, job: u64) -> u64 {
    // SAFETY: the same promise.
    unsafe { ask(engine, 0, |engine| number(engine.retry_failed(JobId(job)))) }
}

/// Removes one finished job from the list.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_job_clear(engine: *mut NcEngine, job: u64) {
    // SAFETY: the same promise.
    unsafe { ask(engine, (), |engine| engine.clear(JobId(job))) }
}

/// Removes all finished jobs from the list.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_engine_clear_finished(engine: *mut NcEngine) {
    // SAFETY: the same promise.
    unsafe { ask(engine, (), Engine::clear_finished) }
}

// ---- What all of them need ---------------------------------------------------------------------

/// Why a command was refused, before it becomes the large struct for C.
type Refusal = Box<dyn Error>;

fn number(job: Option<JobId>) -> u64 {
    job.map_or(0, |job| job.0)
}

/// Runs `act` on the engine, or returns `otherwise` for a null pointer or after a panic.
///
/// # Safety
/// `engine` is null or a living engine.
unsafe fn ask<T>(engine: *mut NcEngine, otherwise: T, act: impl FnOnce(&Engine) -> T) -> T {
    // SAFETY: promised by the caller. The engine is only ever shared, never borrowed for writing.
    match unsafe { engine.as_ref() } {
        Some(engine) => guarded(otherwise, || act(&engine.0)),
        None => otherwise,
    }
}

/// The same for a command that can be refused.
///
/// # Safety
/// `engine` is null or a living engine. `error` is null or writable.
unsafe fn command<T: Copy>(
    engine: *mut NcEngine,
    otherwise: T,
    error: *mut NcError,
    act: impl FnOnce(&Engine) -> Result<T, Refusal>,
) -> T {
    // SAFETY: promised by the caller.
    let engine = unsafe { engine.as_ref() };
    let act = || match engine {
        Some(engine) => act(&engine.0),
        None => Err("there is no engine".into()),
    };
    // SAFETY: promised by the caller.
    unsafe { report(otherwise, error, act) }
}

/// Runs `act` and tells the caller how it went.
///
/// # Safety
/// `error` is null or writable.
unsafe fn report<T: Copy>(
    otherwise: T,
    error: *mut NcError,
    act: impl FnOnce() -> Result<T, Refusal>,
) -> T {
    let (result, told) = match guarded(None, || Some(act())) {
        Some(Ok(result)) => (result, NcError::none()),
        Some(Err(refused)) => (otherwise, NcError::refused(&refused.to_string())),
        None => (otherwise, NcError::internal()),
    };
    if !error.is_null() {
        // SAFETY: not null, and the caller promises that it can be written to.
        unsafe { error.write(told) };
    }
    result
}

/// # Safety
/// As for [`bytes`].
unsafe fn name<'a>(start: *const u8, length: usize) -> &'a OsStr {
    // SAFETY: promised by the caller.
    OsStr::from_bytes(unsafe { bytes(start, length) })
}

/// # Safety
/// As for [`bytes`].
unsafe fn path<'a>(start: *const u8, length: usize) -> &'a Path {
    // SAFETY: promised by the caller.
    Path::new(unsafe { name(start, length) })
}

/// A list with a zero byte between two entries.
///
/// # Safety
/// As for [`bytes`].
unsafe fn paths<'a>(start: *const u8, length: usize) -> Vec<&'a OsStr> {
    // SAFETY: promised by the caller.
    let list = unsafe { bytes(start, length) };
    if list.is_empty() {
        return Vec::new();
    }
    let list = list.strip_suffix(&[0]).unwrap_or(list);
    // An empty entry stays in the list, so that the engine refuses it.
    list.split(|&byte| byte == 0)
        .map(OsStr::from_bytes)
        .collect()
}
