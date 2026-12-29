use std::path::PathBuf;
use std::ptr;

use nc_core::ops::{Expected, JobSnapshot, Label, PlanId, PlanSnapshot, Step};

use super::types::{
    NcConflict, NcExpected, NcFailure, NcJob, NcLabel, NcNote, NcPlan, NcProblem, NcStep, NcText,
    NcVolume,
};
use super::{NcEngine, ask, path};
use crate::guard::guarded;

/// A plan as it was at one moment.
#[derive(Debug)]
pub struct NcPlanView(PlanSnapshot);

/// All jobs as they were at one moment.
#[derive(Debug)]
pub struct NcJobsView {
    jobs: Vec<JobSnapshot>,
    undo: Option<Label>,
    redo: Option<Label>,
}

/// Everything that was done.
#[derive(Debug)]
pub struct NcStepsView(Vec<Step>);

/// What will be in a folder.
#[derive(Debug)]
pub struct NcExpectedView(Vec<Expected>);

/// Takes a picture of a plan.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_plan_view(engine: *mut NcEngine, plan: u64) -> *mut NcPlanView {
    let look = |engine: &nc_core::ops::Engine| {
        engine
            .plan_snapshot(PlanId(plan))
            .map_or(ptr::null_mut(), |plan| give(NcPlanView(plan)))
    };
    // SAFETY: the same promise.
    unsafe { ask(engine, ptr::null_mut(), look) }
}

/// Ends the life of a view.
///
/// # Safety
/// `view` is null or came from [`nc_plan_view`] and was not freed before.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_plan_view_free(view: *mut NcPlanView) {
    // SAFETY: the same promise.
    unsafe { free(view) }
}

/// The numbers of the plan.
///
/// # Safety
/// `view` is null or a living view. `out` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_plan_view_plan(view: *const NcPlanView, out: *mut NcPlan) -> bool {
    // SAFETY: the same promises.
    unsafe { fill(view, out, |view| Some((&view.0).into())) }
}

/// The file system of the destination.
///
/// # Safety
/// `view` is null or a living view. `out` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_plan_view_to(view: *const NcPlanView, out: *mut NcVolume) -> bool {
    // SAFETY: the same promises.
    unsafe { fill(view, out, |view| view.0.to.as_ref().map(Into::into)) }
}

/// A file system of the sources.
///
/// # Safety
/// `view` is null or a living view. `out` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_plan_view_from(
    view: *const NcPlanView,
    index: usize,
    out: *mut NcVolume,
) -> bool {
    // SAFETY: the same promises.
    unsafe { fill(view, out, |view| view.0.from.get(index).map(Into::into)) }
}

/// Something that will not work.
///
/// # Safety
/// `view` is null or a living view. `out` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_plan_view_problem(
    view: *const NcPlanView,
    index: usize,
    out: *mut NcProblem,
) -> bool {
    // SAFETY: the same promises.
    unsafe { fill(view, out, |view| view.0.problems.get(index).map(Into::into)) }
}

/// Describes many conflicts at once.
///
/// # Safety
/// `view` is null or a living view. `out` is null or an array of `count` entries that can be written to.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_plan_view_conflicts(
    view: *const NcPlanView,
    first: usize,
    count: usize,
    out: *mut NcConflict,
) -> usize {
    // SAFETY: the same promise.
    let Some(view) = (unsafe { view.as_ref() }) else {
        return 0;
    };
    if out.is_null() {
        return 0;
    }
    guarded(0, || {
        let conflicts = view.0.conflicts.iter().skip(first).take(count);
        let mut written = 0;
        for found in conflicts {
            let conflict = NcConflict {
                vanishing: found.vanishing.unwrap_or(0),
                has_vanishing: found.vanishing.is_some(),
                answer: found.answer.map_or(0, |answer| answer as u8),
                contents: found.contents as u8,
                ..(&found.conflict).into()
            };
            // SAFETY: `written` is less than `count`, and the caller promises that many entries.
            unsafe { out.add(written).write(conflict) };
            written += 1;
        }
        written
    })
}

/// Takes a picture of all jobs.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_jobs_view(engine: *mut NcEngine) -> *mut NcJobsView {
    let look = |engine: &nc_core::ops::Engine| {
        give(NcJobsView {
            jobs: engine.jobs(),
            undo: engine.undo_label(),
            redo: engine.redo_label(),
        })
    };
    // SAFETY: the same promise.
    unsafe { ask(engine, ptr::null_mut(), look) }
}

/// Ends the life of a view.
///
/// # Safety
/// `view` is null or came from [`nc_jobs_view`] and was not freed before.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_jobs_view_free(view: *mut NcJobsView) {
    // SAFETY: the same promise.
    unsafe { free(view) }
}

/// How many jobs there are.
///
/// # Safety
/// `view` is null or a living view.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_jobs_view_count(view: *const NcJobsView) -> usize {
    // SAFETY: the same promise.
    unsafe { view.as_ref() }.map_or(0, |view| view.jobs.len())
}

/// One job.
///
/// # Safety
/// `view` is null or a living view. `out` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_jobs_view_job(
    view: *const NcJobsView,
    job: usize,
    out: *mut NcJob,
) -> bool {
    // SAFETY: the same promises.
    unsafe { fill(view, out, |view| view.jobs.get(job).map(Into::into)) }
}

/// Something that did not work.
///
/// # Safety
/// `view` is null or a living view. `out` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_jobs_view_failure(
    view: *const NcJobsView,
    job: usize,
    index: usize,
    out: *mut NcFailure,
) -> bool {
    let find = |view: &NcJobsView| Some((&**view.jobs.get(job)?.failures.get(index)?).into());
    // SAFETY: the same promises.
    unsafe { fill(view, out, find) }
}

/// A selected item that did not work completely.
///
/// # Safety
/// `view` is null or a living view. `out` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_jobs_view_failed_source(
    view: *const NcJobsView,
    job: usize,
    index: usize,
    out: *mut NcText,
) -> bool {
    let find = |view: &NcJobsView| text_of(&view.jobs.get(job)?.failed_sources, index);
    // SAFETY: the same promises.
    unsafe { fill(view, out, find) }
}

/// Small shortcomings of one kind.
///
/// # Safety
/// `view` is null or a living view. `out` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_jobs_view_note(
    view: *const NcJobsView,
    job: usize,
    index: usize,
    out: *mut NcNote,
) -> bool {
    let find = |view: &NcJobsView| Some(view.jobs.get(job)?.notes.get(index)?.into());
    // SAFETY: the same promises.
    unsafe { fill(view, out, find) }
}

/// An open question.
///
/// # Safety
/// `view` is null or a living view. `out` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_jobs_view_question(
    view: *const NcJobsView,
    job: usize,
    index: usize,
    out: *mut NcConflict,
) -> bool {
    let find = |view: &NcJobsView| {
        let question = view.jobs.get(job)?.questions.get(index)?;
        Some(NcConflict {
            question: question.id,
            ..(&question.conflict).into()
        })
    };
    // SAFETY: the same promises.
    unsafe { fill(view, out, find) }
}

/// The path of something new.
///
/// # Safety
/// `view` is null or a living view. `out` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_jobs_view_created(
    view: *const NcJobsView,
    job: usize,
    index: usize,
    out: *mut NcText,
) -> bool {
    let find = |view: &NcJobsView| text_of(&view.jobs.get(job)?.created, index);
    // SAFETY: the same promises.
    unsafe { fill(view, out, find) }
}

/// What an undo would turn back.
///
/// # Safety
/// `view` is null or a living view. `out` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_jobs_view_undo(view: *const NcJobsView, out: *mut NcLabel) -> bool {
    // SAFETY: the same promises.
    unsafe { fill(view, out, |view| view.undo.as_ref().map(Into::into)) }
}

/// What a redo would do again.
///
/// # Safety
/// `view` is null or a living view. `out` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_jobs_view_redo(view: *const NcJobsView, out: *mut NcLabel) -> bool {
    // SAFETY: the same promises.
    unsafe { fill(view, out, |view| view.redo.as_ref().map(Into::into)) }
}

/// Everything that was done, the newest first.
///
/// # Safety
/// `engine` is null or a living engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_steps_view(engine: *mut NcEngine) -> *mut NcStepsView {
    let look = |engine: &nc_core::ops::Engine| give(NcStepsView(engine.steps()));
    // SAFETY: the same promise.
    unsafe { ask(engine, ptr::null_mut(), look) }
}

/// Ends the life of a view.
///
/// # Safety
/// `view` is null or came from [`nc_steps_view`] and was not freed before.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_steps_view_free(view: *mut NcStepsView) {
    // SAFETY: the same promise.
    unsafe { free(view) }
}

/// How many steps there are.
///
/// # Safety
/// `view` is null or a living view.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_steps_view_count(view: *const NcStepsView) -> usize {
    // SAFETY: the same promise.
    unsafe { view.as_ref() }.map_or(0, |view| view.0.len())
}

/// One step.
///
/// # Safety
/// `view` is null or a living view. `out` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_steps_view_step(
    view: *const NcStepsView,
    index: usize,
    out: *mut NcStep,
) -> bool {
    // SAFETY: the same promises.
    unsafe { fill(view, out, |view| view.0.get(index).map(Into::into)) }
}

/// What jobs will create in a folder.
///
/// # Safety
/// `engine` is null or a living engine. `folder` is null or points to `folder_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_expected_view(
    engine: *mut NcEngine,
    folder: *const u8,
    folder_length: usize,
) -> *mut NcExpectedView {
    // SAFETY: the caller promises that the bytes are readable.
    let folder = unsafe { path(folder, folder_length) };
    let look = |engine: &nc_core::ops::Engine| {
        let expected = engine.expected_in(folder);
        if expected.is_empty() {
            ptr::null_mut()
        } else {
            give(NcExpectedView(expected))
        }
    };
    // SAFETY: the same promise.
    unsafe { ask(engine, ptr::null_mut(), look) }
}

/// Ends the life of a view.
///
/// # Safety
/// `view` is null or came from [`nc_expected_view`] and was not freed before.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_expected_view_free(view: *mut NcExpectedView) {
    // SAFETY: the same promise.
    unsafe { free(view) }
}

/// How many things are expected.
///
/// # Safety
/// `view` is null or a living view.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_expected_view_count(view: *const NcExpectedView) -> usize {
    // SAFETY: the same promise.
    unsafe { view.as_ref() }.map_or(0, |view| view.0.len())
}

/// One expected thing.
///
/// # Safety
/// `view` is null or a living view. `out` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_expected_view_item(
    view: *const NcExpectedView,
    index: usize,
    out: *mut NcExpected,
) -> bool {
    // SAFETY: the same promises.
    unsafe { fill(view, out, |view| view.0.get(index).map(Into::into)) }
}

fn text_of(paths: &[PathBuf], index: usize) -> Option<NcText> {
    paths.get(index).map(|path| path.as_path().into())
}

fn give<T>(view: T) -> *mut T {
    Box::into_raw(Box::new(view))
}

/// # Safety
/// `view` is null or came from [`give`] and was not freed before.
unsafe fn free<T>(view: *mut T) {
    guarded((), || {
        if !view.is_null() {
            // SAFETY: the pointer came from `Box::into_raw`, and the caller frees it only once.
            drop(unsafe { Box::from_raw(view) });
        }
    });
}

/// Writes what `find` finds to `out`, or zeros and returns `false`.
///
/// # Safety
/// `view` is null or a living view. `out` is null or writable.
unsafe fn fill<V, T: Copy + Default>(
    view: *const V,
    out: *mut T,
    find: impl FnOnce(&V) -> Option<T>,
) -> bool {
    if out.is_null() {
        return false;
    }
    // SAFETY: promised by the caller. A view never changes, so any number of threads may read it.
    let view = unsafe { view.as_ref() };
    let found = view.and_then(|view| guarded(None, || find(view)));
    // SAFETY: not null, and the caller promises that it can be written to.
    unsafe { out.write(found.unwrap_or_default()) };
    found.is_some()
}
