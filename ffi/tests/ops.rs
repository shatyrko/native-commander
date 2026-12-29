//! The C interface of the file operations, called the way a foreign caller would call it.
//!
//! Every path here is inside a new temporary folder, also those that should be refused.

use std::ffi::{CStr, c_void};
use std::fs;
use std::path::{Path, PathBuf};
use std::ptr::{null, null_mut};
use std::slice;
use std::sync::atomic::{AtomicUsize, Ordering};
use std::thread;
use std::time::{Duration, Instant};

use native_commander::*;
use tempfile::{TempDir, tempdir};

/// An engine with folders of its own. Its trash is in there as well.
struct World {
    temp: TempDir,
    engine: *mut NcEngine,
    calls: Box<AtomicUsize>,
}

unsafe extern "C" fn count_calls(context: *mut c_void) {
    // SAFETY: the tests pass a counter that lives longer than the engine.
    unsafe { &*context.cast::<AtomicUsize>() }.fetch_add(1, Ordering::Relaxed);
}

impl World {
    fn new() -> Self {
        let temp = tempdir().unwrap();
        for name in ["a", "b", "state", "data"] {
            fs::create_dir(temp.path().join(name)).unwrap();
        }
        let calls = Box::new(AtomicUsize::new(0));
        let (state, data) = (temp.path().join("state"), temp.path().join("data"));
        let (state, data) = (bytes(&state), bytes(&data));
        let mut error = empty_error();
        // SAFETY: the texts are readable and the counter outlives the engine.
        let engine = unsafe {
            nc_engine_new(
                state.as_ptr(),
                state.len(),
                data.as_ptr(),
                data.len(),
                Some(count_calls),
                (&raw const *calls).cast_mut().cast(),
                &mut error,
            )
        };
        assert!(!engine.is_null(), "{}", message(&error));
        Self {
            temp,
            engine,
            calls,
        }
    }

    fn path(&self, path: &str) -> PathBuf {
        self.temp.path().join(path)
    }

    fn write(&self, path: &str, text: &str) -> PathBuf {
        let path = self.path(path);
        fs::create_dir_all(path.parent().unwrap()).unwrap();
        fs::write(&path, text).unwrap();
        path
    }

    fn plan(&self, kind: u32, sources: &[&Path], to: &Path) -> u64 {
        self.plan_with(kind, sources, to, None)
    }

    fn plan_with(&self, kind: u32, sources: &[&Path], to: &Path, manner: Option<&NcManner>) -> u64 {
        let (sources, to) = (list(sources), bytes(to));
        let mut error = empty_error();
        // SAFETY: the engine is alive and the texts are readable.
        let plan = unsafe {
            nc_plan_new(
                self.engine,
                kind,
                sources.as_ptr(),
                sources.len(),
                to.as_ptr(),
                to.len(),
                null(),
                0,
                manner.map_or(null(), |manner| manner),
                &mut error,
            )
        };
        assert_ne!(plan, 0, "{}", message(&error));
        assert_eq!(error.code, 0);
        plan
    }

    /// Waits until a plan knows everything.
    fn ready(&self, plan: u64) -> (*mut NcPlanView, NcPlan) {
        let started = Instant::now();
        loop {
            // SAFETY: the engine is alive, and the view is freed here or by the caller.
            unsafe {
                let view = nc_plan_view(self.engine, plan);
                let mut out = NcPlan::default();
                assert!(nc_plan_view_plan(view, &mut out));
                if out.state != 0 {
                    return (view, out);
                }
                nc_plan_view_free(view);
            }
            assert!(started.elapsed() < Duration::from_secs(60));
            thread::sleep(Duration::from_millis(1));
        }
    }

    /// Waits until a job has ended or needs an answer. Returns the view, its place in it, and the job.
    fn wait(&self, id: u64) -> (*mut NcJobsView, usize, NcJob) {
        assert_ne!(id, 0);
        let started = Instant::now();
        loop {
            // SAFETY: the engine is alive, and the view is freed here or by the caller.
            unsafe {
                let view = nc_jobs_view(self.engine);
                for place in 0..nc_jobs_view_count(view) {
                    let mut job = NcJob::default();
                    assert!(nc_jobs_view_job(view, place, &mut job));
                    if job.id == id && (4..8).contains(&job.state) {
                        return (view, place, job);
                    }
                }
                nc_jobs_view_free(view);
            }
            assert!(started.elapsed() < Duration::from_secs(60));
            thread::sleep(Duration::from_millis(1));
        }
    }

    fn done(&self, id: u64) {
        let (view, _, job) = self.wait(id);
        assert_eq!(job.state, 5);
        // SAFETY: came from the library and is freed once.
        unsafe { nc_jobs_view_free(view) };
    }
}

impl Drop for World {
    fn drop(&mut self) {
        // SAFETY: the engine is alive and nobody uses it any more.
        unsafe { nc_engine_free(self.engine) };
        let calls = self.calls.load(Ordering::Relaxed);
        thread::sleep(Duration::from_millis(120));
        if !thread::panicking() {
            assert_eq!(
                self.calls.load(Ordering::Relaxed),
                calls,
                "called after the end"
            );
        }
    }
}

fn empty_error() -> NcError {
    NcError {
        code: 99,
        os_code: 99,
        message: [0; 248],
    }
}

fn bytes(path: &Path) -> &[u8] {
    path.as_os_str().as_encoded_bytes()
}

fn list(paths: &[&Path]) -> Vec<u8> {
    let paths: Vec<&[u8]> = paths.iter().map(|path| bytes(path)).collect();
    paths.join(&0)
}

fn message(error: &NcError) -> &str {
    // SAFETY: the library always writes a zero byte at the end.
    unsafe { CStr::from_ptr(error.message.as_ptr()) }
        .to_str()
        .unwrap()
}

/// Copies a text. Its view must not be freed yet.
fn text(text: NcText) -> String {
    // SAFETY: the tests free the views later.
    let bytes = unsafe { slice::from_raw_parts(text.bytes, text.length) };
    String::from_utf8(bytes.to_vec()).unwrap()
}

#[test]
fn a_plan_with_a_conflict_becomes_a_job_and_is_undone() {
    let world = World::new();
    let one = world.write("a/one", "new");
    let two = world.write("a/two", "two");
    world.write("b/one", "older");
    let old = fs::File::options()
        .write(true)
        .open(world.path("b/one"))
        .unwrap();
    old.set_modified(std::time::UNIX_EPOCH).unwrap();
    let plan = world.plan(0, &[&one, &two], &world.path("b"));
    let (view, numbers) = world.ready(plan);
    assert_eq!((numbers.state, numbers.files, numbers.bytes), (1, 2, 6));
    assert_eq!((numbers.conflict_count, numbers.undecided_count), (1, 1));
    assert!(numbers.fits);

    let mut conflicts = [NcConflict::default(); 3];
    let mut volume = NcVolume::default();
    let out = conflicts.as_mut_ptr();
    // SAFETY: the view is alive until it is freed below, and the array has three places.
    unsafe {
        assert_eq!(nc_plan_view_conflicts(view, 0, 3, out), 1);
        assert_eq!(nc_plan_view_conflicts(view, 1, 2, out.add(1)), 0);
        assert_eq!(nc_plan_view_conflicts(view, usize::MAX, 3, out.add(1)), 0);
        assert!(nc_plan_view_to(view, &mut volume));
        assert!(volume.free > 0);
        assert!(nc_plan_view_from(view, 0, &mut volume));
        assert!(!nc_plan_view_from(view, 1, &mut volume));
        assert!(volume.name.bytes.is_null(), "zeros when there is nothing");
    }
    let conflict = conflicts[0];
    assert_eq!(text(conflict.source), one.to_str().unwrap());
    assert_eq!(text(conflict.target), world.path("b/one").to_str().unwrap());
    assert_eq!((conflict.relation, conflict.answer), (1, 0));
    assert_eq!((conflict.source_size, conflict.target_size), (3, 5));
    assert_eq!(conflict.target_modified_seconds, 0);

    let (engine, version) = (world.engine, numbers.version);
    // SAFETY: the engine is alive, and the view is freed once.
    let job = unsafe {
        nc_plan_view_free(view);
        assert!(!nc_plan_answer(engine, plan, version + 1, 0, 1), "too old");
        assert!(!nc_plan_answer(engine, plan, version, 0, 0), "no answer");
        assert!(!nc_plan_answer(engine, plan, version, 0, 4), "no folders");
        assert!(nc_plan_answer(engine, plan, version, 0, 1));
        assert_eq!(nc_plan_answer_relation(engine, plan, version, 1, 1), 1);
        assert_eq!(nc_plan_answer_all(engine, plan, version, 3), 1);
        nc_plan_start(engine, plan)
    };
    let (view, place, job) = world.wait(job);
    assert_eq!((job.kind, job.state), (0, 5));
    assert_eq!((job.files.done, job.bytes.done), (2, 6));
    assert_eq!(job.created_count, 2);
    let (mut created, mut label) = (NcText::default(), NcLabel::default());
    // SAFETY: the view is alive until the last line.
    unsafe {
        assert!(nc_jobs_view_created(view, place, 0, &mut created));
        assert_eq!(text(created), world.path("b/one (2)").to_str().unwrap());
        assert!(!nc_jobs_view_created(view, place, 2, &mut created));
        assert!(nc_jobs_view_undo(view, &mut label));
        assert_eq!(text(label.first_name), "one");
        assert_eq!((label.items, label.kind), (2, 0));
        assert!(!nc_jobs_view_redo(view, &mut label));
        nc_jobs_view_free(view);
    }
    assert_eq!(fs::read_to_string(world.path("b/one (2)")).unwrap(), "new");
    // An undo needs a trash, which the core has only on Linux so far.
    if cfg!(target_os = "linux") {
        // SAFETY: the engine is alive.
        world.done(unsafe { nc_engine_undo(engine) });
        assert!(!world.path("b/one (2)").exists() && !world.path("b/two").exists());
        // SAFETY: the engine is alive.
        world.done(unsafe { nc_engine_redo(engine) });
        assert_eq!(fs::read_to_string(world.path("b/two")).unwrap(), "two");

        // The same by the name of the step.
        // SAFETY: the engine is alive, and the view until it is freed.
        unsafe {
            let view = nc_steps_view(engine);
            assert_eq!(nc_steps_view_count(view), 1);
            let mut step = NcStep::default();
            assert!(!nc_steps_view_step(view, 1, &mut step));
            assert!(nc_steps_view_step(view, 0, &mut step));
            let folder = slice::from_raw_parts(step.to.bytes, step.to.length);
            assert_eq!(folder, world.path("b").as_os_str().as_encoded_bytes());
            assert_eq!((step.kind, step.state, step.items), (0, 0, 2));
            assert_eq!(nc_engine_redo_step(engine, step.id), 0);
            world.done(nc_engine_undo_step(engine, step.id));
            nc_steps_view_free(view);
        }
        assert!(!world.path("b/two").exists());
    }
    assert!(world.calls.load(Ordering::Relaxed) > 0);
}

#[test]
fn a_copy_in_a_special_manner() {
    let world = World::new();
    world.write("a/f/one", "1");
    let folder = world.write("a/f/two.tmp", "2");
    let folder = folder.parent().unwrap();
    let without = "*.tmp";
    let manner = NcManner {
        without: NcText {
            bytes: without.as_ptr(),
            length: without.len(),
        },
        check: 2,
        make_destination: true,
    };
    let to = world.path("b/new/deep");
    let plan = world.plan_with(0, &[folder], &to, Some(&manner));
    let (view, numbers) = world.ready(plan);
    assert_eq!((numbers.files, numbers.left_out), (1, 1));
    assert!(numbers.makes_destination && numbers.state == 1);
    // SAFETY: the engine is alive.
    unsafe {
        assert!(
            nc_plan_set_check(world.engine, plan, 0) && nc_plan_set_check(world.engine, plan, 2)
        );
        assert!(
            !nc_plan_set_check(world.engine, plan, 3) && !nc_plan_set_check(null_mut(), plan, 1)
        );
    }
    // SAFETY: the engine is alive, and the view is freed once.
    unsafe {
        nc_plan_view_free(view);
        world.done(nc_plan_start(world.engine, plan));
    }
    assert_eq!(fs::read_to_string(to.join("f/one")).unwrap(), "1");
    assert!(!to.join("f/two.tmp").exists());
    // SAFETY: the engine is alive.
    let jobs = unsafe { nc_jobs_view(world.engine) };
    let mut job = NcJob::default();
    // SAFETY: the view is alive until it is freed.
    unsafe {
        assert!(nc_jobs_view_job(jobs, 0, &mut job));
        nc_jobs_view_free(jobs);
    }
    assert!(!job.checking && job.checked <= 1);
}

#[test]
fn a_question_is_answered_and_a_failure_is_told() {
    let world = World::new();
    let one = world.write("a/one", "1");
    let missing = world.path("a/missing");
    world.write("b/one", "other");
    let plan = world.plan(0, &[&one, &missing], &world.path("b"));
    // SAFETY: the engine is alive.
    let id = unsafe { nc_plan_start(world.engine, plan) };
    let (view, place, job) = world.wait(id);
    assert_eq!((job.state, job.question_count), (4, 1));
    let mut question = NcConflict::default();
    // SAFETY: the view is alive until it is freed.
    unsafe {
        assert!(nc_jobs_view_question(view, place, 0, &mut question));
        assert_eq!(text(question.source), one.to_str().unwrap());
        nc_jobs_view_free(view);
        assert!(nc_job_answer(world.engine, id, question.question, 1));
        assert!(!nc_job_answer(world.engine, id, question.question, 1));
        assert_eq!(nc_job_answer_all(world.engine, id, 1), 0);
    }
    let (view, place, job) = world.wait(id);
    assert_eq!((job.state, job.files.skipped, job.files.failed), (6, 1, 1));
    assert!(job.can_retry);
    let (mut failure, mut source) = (NcFailure::default(), NcText::default());
    // SAFETY: the view is alive until it is freed.
    unsafe {
        assert!(nc_jobs_view_failure(view, place, 0, &mut failure));
        assert_eq!(failure.kind, 5);
        assert!(!text(failure.reason).is_empty());
        assert!(nc_jobs_view_failed_source(view, place, 0, &mut source));
        assert_eq!(text(source), missing.to_str().unwrap());
        nc_jobs_view_free(view);
        assert_ne!(nc_job_retry_failed(world.engine, id), 0);
        assert_eq!(nc_job_retry_failed(world.engine, id), 0);
        nc_job_clear(world.engine, id);
    }
}

#[test]
fn small_commands_do_what_they_say() {
    let world = World::new();
    let engine = world.engine;
    let (a, b) = (world.write("a/a", "A"), world.write("a/b", "B"));
    let paths = list(&[&a, &b]);
    let rename = |names: &[u8], error: &mut NcError| {
        // SAFETY: the engine is alive and the texts are readable.
        unsafe {
            nc_engine_rename(
                engine,
                paths.as_ptr(),
                paths.len(),
                names.as_ptr(),
                names.len(),
                error,
            )
        }
    };
    let mut error = empty_error();
    world.done(rename(b"b\0a\0", &mut error));
    assert_eq!(fs::read_to_string(&a).unwrap(), "B");
    assert_eq!(rename(b"only one", &mut error), 0);
    assert_eq!(error.code, NcErrorCode::InvalidArgument as u32);
    assert!(!message(&error).is_empty());

    let folder = world.path("a");
    let (start, length) = (bytes(&folder).as_ptr(), bytes(&folder).len());
    // SAFETY: the engine is alive and the texts are readable.
    unsafe {
        let inside = b"x/y".as_ptr();
        let made = nc_engine_make_folder(engine, start, length, inside, 3, null_mut());
        world.done(made);
        assert!(world.path("a/x/y").is_dir());
        let name = b"file".as_ptr();
        let made = nc_engine_make_file(engine, start, length, name, 4, &mut error);
        world.done(made);
        assert_eq!(error.code, 0);
        assert!(world.path("a/file").is_file());
        let (name, text) = (b"file".as_ptr(), b"text".as_ptr());
        let made = nc_engine_write_file(engine, start, length, name, 4, text, 4, &mut error);
        world.done(made);
        assert_eq!(fs::read(world.path("a/file (2)")).unwrap(), b"text");

        let mut summary = NcModeSummary::default();
        let private = NcModeChange {
            give: 0o600,
            take: 0o7777,
            inside: false,
        };
        let (list, length) = (paths.as_ptr(), paths.len());
        let changed = nc_engine_change_mode(engine, list, length, &private, &mut error);
        world.done(changed);
        assert!(nc_mode_summary(list, length, &mut summary));
        assert_eq!((summary.all, summary.any), (0o600, 0o600));
        assert_eq!((summary.files, summary.folders), (2, 0));

        let gone = self::list(&[&world.path("a/x")]);
        let id = nc_engine_delete_for_good(engine, gone.as_ptr(), gone.len(), &mut error);
        world.done(id);
        assert!(!world.path("a/x").exists());
        if cfg!(target_os = "linux") {
            let id = nc_engine_trash(engine, paths.as_ptr(), paths.len(), &mut error);
            world.done(id);
            assert!(!a.exists() && !b.exists());
            assert!(world.path("data/Trash/files/a").exists());
        }
        nc_engine_clear_finished(engine);
        let view = nc_jobs_view(engine);
        assert_eq!(nc_jobs_view_count(view), 0);
        nc_jobs_view_free(view);
    }
}

#[test]
fn the_destination_and_the_name_change_while_a_person_types() {
    let world = World::new();
    let engine = world.engine;
    let one = world.write("a/one", "1");
    let plan = world.plan(1, &[&one], &world.path("a"));
    let (view, before) = world.ready(plan);
    let mut problem = NcProblem::default();
    let mut error = empty_error();
    let to = list(&[&world.path("b")]);
    // SAFETY: the engine is alive, the texts are readable, and the view is freed once.
    unsafe {
        assert!(nc_plan_view_problem(view, 0, &mut problem));
        assert_eq!(problem.kind, 1, "it is there already");
        nc_plan_view_free(view);
        assert!(nc_plan_set_destination(
            engine,
            plan,
            to.as_ptr(),
            to.len(),
            &mut error
        ));
        for length in 1..=3 {
            let name = b"two".as_ptr();
            assert!(nc_plan_set_new_name(engine, plan, name, length, &mut error));
        }
        let bad = b"t/o".as_ptr();
        assert!(!nc_plan_set_new_name(engine, plan, bad, 3, &mut error));
        assert_eq!(error.code, NcErrorCode::InvalidArgument as u32);
        assert!(!nc_plan_set_destination(
            engine,
            plan,
            null(),
            0,
            &mut error
        ));
    }
    let (view, after) = world.ready(plan);
    assert_ne!(before.version, after.version);
    assert_eq!((after.state, after.problem_count), (1, 0));
    assert_eq!(after.bytes_needed, 0, "it only gets another name");
    // SAFETY: the view is freed once, and the engine is alive.
    unsafe {
        nc_plan_view_free(view);
        world.done(nc_plan_start(engine, plan));
        assert!(nc_plan_view(engine, plan).is_null());
    }
    assert!(!one.exists() && world.path("b/two").exists());
}

#[test]
fn null_and_unknown_numbers_are_harmless() {
    let world = World::new();
    let mut error = empty_error();
    // SAFETY: null is allowed everywhere, and the engine is alive.
    unsafe {
        assert!(nc_engine_new(null(), 0, null(), 9, None, null_mut(), &mut error).is_null());
        assert_eq!(error.code, NcErrorCode::InvalidArgument as u32);
        assert!(nc_engine_new(null(), 0, null(), 0, None, null_mut(), null_mut()).is_null());
        nc_engine_free(null_mut());
        for engine in [null_mut(), world.engine] {
            let e = null_mut();
            assert_eq!(
                nc_plan_new(engine, 0, null(), 0, null(), 0, null(), 0, null(), e),
                0
            );
            assert_eq!(
                nc_plan_new(engine, 7, null(), 5, null(), 5, null(), 5, null(), e),
                0
            );
            assert!(!nc_plan_answer(engine, 77, 0, usize::MAX, u32::MAX));
            assert_eq!(nc_plan_answer_relation(engine, 77, 0, 99, 1), 0);
            assert_eq!(nc_plan_answer_all(engine, 77, 0, 1), 0);
            assert!(!nc_plan_compare_contents(engine, 77, 0, 0));
            nc_plan_allow_replacing_for_good(engine, 77, true);
            nc_plan_discard(engine, 77);
            assert_eq!(nc_plan_start(engine, 77), 0);
            assert!(nc_plan_view(engine, 77).is_null());
            // An empty list is all that a command without a path can mean.
            assert_eq!(nc_engine_trash(engine, null(), 0, e), 0);
            assert_eq!(nc_engine_delete_for_good(engine, null(), 9, e), 0);
            assert_eq!(nc_engine_rename(engine, null(), 0, null(), 0, e), 0);
            assert_eq!(nc_engine_change_mode(engine, null(), 9, null(), e), 0);
            assert!(!nc_mode_summary(null(), 9, null_mut()));
            let mut summary = NcModeSummary::default();
            assert!(!nc_mode_summary(null(), 9, &mut summary));
            assert_eq!(nc_engine_make_folder(engine, null(), 0, null(), 0, e), 0);
            assert_eq!(nc_engine_make_file(engine, null(), 0, null(), 0, e), 0);
            let none = nc_engine_write_file(engine, null(), 0, null(), 0, null(), 9, e);
            assert_eq!(none, 0);
            assert_eq!(nc_engine_undo(engine), 0);
            assert_eq!(nc_engine_redo(engine), 0);
            assert_eq!(nc_engine_undo_step(engine, 77), 0);
            assert_eq!(nc_engine_redo_step(engine, 77), 0);
            nc_steps_view_free(nc_steps_view(engine));
            nc_steps_view_free(null_mut());
            nc_job_pause(engine, 77);
            nc_job_resume(engine, 77);
            nc_job_cancel(engine, 77);
            nc_job_start_now(engine, 77);
            nc_job_clean_up(engine, 77);
            nc_job_clear(engine, 77);
            nc_engine_clear_finished(engine);
            assert!(!nc_job_answer(engine, 77, 0, 1));
            assert_eq!(nc_job_answer_all(engine, 77, 1), 0);
            assert_eq!(nc_job_retry_failed(engine, 77), 0);
            assert!(nc_expected_view(engine, null(), 0).is_null());
        }
        assert!(nc_jobs_view(null_mut()).is_null());
        nc_plan_view_free(null_mut());
        nc_jobs_view_free(null_mut());
        nc_expected_view_free(null_mut());
        assert!(!nc_plan_view_plan(null(), null_mut()));
        assert!(!nc_plan_view_to(null(), null_mut()));
        assert!(!nc_plan_view_from(null(), 0, null_mut()));
        assert!(!nc_plan_view_problem(null(), 0, null_mut()));
        assert_eq!(nc_plan_view_conflicts(null(), 0, 9, null_mut()), 0);
        assert_eq!(nc_jobs_view_count(null()), 0);
        assert_eq!(nc_expected_view_count(null()), 0);
        assert!(!nc_expected_view_item(null(), 0, null_mut()));

        let all = nc_jobs_view(world.engine);
        for view in [null(), all.cast_const()] {
            let mut job = NcJob {
                id: 5,
                ..NcJob::default()
            };
            assert!(!nc_jobs_view_job(view, 0, null_mut()));
            assert!(!nc_jobs_view_job(view, 9, &mut job));
            assert_eq!(job.id, 0);
            assert!(!nc_jobs_view_failure(view, 0, 0, null_mut()));
            assert!(!nc_jobs_view_failed_source(view, 0, 0, null_mut()));
            assert!(!nc_jobs_view_note(view, 0, 0, null_mut()));
            assert!(!nc_jobs_view_question(view, 0, 0, null_mut()));
            assert!(!nc_jobs_view_created(view, 0, 0, null_mut()));
            assert!(!nc_jobs_view_undo(view, null_mut()));
            assert!(!nc_jobs_view_redo(view, null_mut()));
        }
        nc_jobs_view_free(all);
    }
}
