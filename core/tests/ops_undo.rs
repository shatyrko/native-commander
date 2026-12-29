//! Turning back: never over something else, never what somebody has changed, and not forgotten when
//! the program ends.

#![allow(clippy::unwrap_used)]
// Many of these tests need a trash or a second disk, which they only have on Linux.
#![cfg_attr(not(target_os = "linux"), allow(dead_code, unused_imports))]

mod ops_common;

use std::fs;
use std::path::Path;
use std::slice;

use nc_core::ops::{Answer, FailureKind, JobKind, JobState, StepState, TransferKind};
use ops_common::*;

#[test]
fn there_is_nothing_to_undo_at_first() {
    let world = World::new();
    assert_eq!(world.engine().undo_label(), None);
    assert_eq!(world.engine().undo(), None);
    assert_eq!(world.engine().redo(), None);
}

#[cfg(target_os = "linux")]
#[test]
fn copies_go_to_the_trash_and_nothing_is_deleted() {
    let world = World::new();
    world.write("a/f/sub/one", "1");
    let two = world.write("a/two", "2");
    let sources = [world.path("a/f"), two];
    world.copy(&sources, &world.path("b"));
    let label = world.engine().undo_label().unwrap();
    assert_eq!((label.kind, label.items), (JobKind::Copy, 2));
    assert_eq!(label.first_name, "f");
    let job = world.done(world.engine().undo().unwrap());
    assert_eq!((job.kind, job.items), (JobKind::Undo, 2));
    assert_eq!(names_in(&world.path("b")), [""; 0]);
    assert_eq!(world.trash(), ["f", "two"]);
    assert_eq!(read(world.path("data/Trash/files/f/sub/one")), "1");
    assert_eq!(world.engine().undo_label(), None);
    assert_eq!(world.engine().redo_label(), Some(label));

    world.done(world.engine().redo().unwrap());
    assert_eq!(read(world.path("b/f/sub/one")), "1");
    assert_eq!(world.trash(), [""; 0]);
    assert_eq!(world.engine().redo_label(), None);
    world.done(world.engine().undo().unwrap());
    assert_eq!(names_in(&world.path("b")), [""; 0]);
    world.assert_tidy();
}

#[cfg(target_os = "linux")]
#[test]
fn what_somebody_has_changed_since_stays() {
    let world = World::new();
    for name in ["same", "changed", "sub/deep"] {
        world.write(Path::new("a/f").join(name), "from a");
    }
    world.copy(&[world.path("a/f")], &world.path("b"));
    world.write("b/f/changed", "worked on it");
    world.write("b/f/added", "new");
    let job = world.wait(world.engine().undo().unwrap());
    assert_eq!(job.state, JobState::DoneWithFailures);
    assert_eq!(job.failures.len(), 1, "{:#?}", job.failures);
    assert_eq!(job.failures[0].path, world.path("b/f/changed"));
    assert_eq!(job.failures[0].kind, FailureKind::Changed);
    assert_eq!(names_in(&world.path("b/f")), ["added", "changed"]);
    assert_eq!(read(world.path("b/f/changed")), "worked on it");
    assert_eq!(read(world.path("a/f/changed")), "from a");
    world.assert_tidy();
}

#[cfg(target_os = "linux")]
#[test]
fn an_undo_never_overwrites() {
    let world = World::new();
    let one = world.write("a/one", "old");
    world.done(world.engine().trash(vec![one.clone()]).unwrap());
    fs::write(&one, "new").unwrap();
    let job = world.wait(world.engine().undo().unwrap());
    assert_eq!(job.state, JobState::DoneWithFailures);
    assert_eq!(job.failures[0].kind, FailureKind::Taken);
    assert_eq!(read(&one), "new");
    assert_eq!(read(world.path("data/Trash/files/one")), "old");
    world.assert_tidy();
}

#[test]
fn a_move_back_never_overwrites_either() {
    let world = World::new();
    let one = world.write("a/one", "1");
    let two = world.write("a/two", "2");
    world.move_to(&[one.clone(), two.clone()], &world.path("b"));
    fs::write(&one, "in the way").unwrap();
    let job = world.wait(world.engine().undo().unwrap());
    assert_eq!(job.state, JobState::DoneWithFailures);
    assert_eq!(job.failures.len(), 1);
    assert_eq!(job.failures[0].kind, FailureKind::Taken);
    assert_eq!(read(&one), "in the way");
    assert_eq!(read(world.path("b/one")), "1");
    assert_eq!(read(&two), "2");
}

#[cfg(target_os = "linux")]
#[test]
fn an_empty_trash_is_told() {
    let world = World::new();
    let (one, two) = (world.write("a/one", "1"), world.write("a/two", "2"));
    world.done(
        world
            .engine()
            .trash(vec![one.clone(), two.clone()])
            .unwrap(),
    );
    fs::remove_file(world.path("data/Trash/files/one")).unwrap();
    if world.trash_kind == TrashKind::Ours {
        fs::remove_file(world.path("data/Trash/info/one.trashinfo")).unwrap();
    }
    let job = world.wait(world.engine().undo().unwrap());
    assert_eq!(job.failures.len(), 1);
    assert_eq!(job.failures[0].kind, FailureKind::Missing);
    assert_eq!(job.failures[0].path, one);
    assert_eq!(read(two), "2");
}

#[test]
fn the_last_job_comes_first_and_a_new_job_ends_the_redo() {
    let world = World::new();
    let engine = world.engine();
    for name in ["one", "two", "three"] {
        world.done(
            engine
                .make_folder(&world.path("a"), Path::new(name))
                .unwrap(),
        );
    }
    world.done(engine.undo().unwrap());
    assert_eq!(names_in(&world.path("a")), ["one", "two"]);
    world.done(engine.undo().unwrap());
    assert_eq!(names_in(&world.path("a")), ["one"]);
    world.done(engine.redo().unwrap());
    assert_eq!(names_in(&world.path("a")), ["one", "two"]);
    assert_eq!(engine.redo_label().unwrap().first_name, "three");
    world.done(
        engine
            .make_folder(&world.path("a"), Path::new("four"))
            .unwrap(),
    );
    assert_eq!(engine.redo_label(), None);
    // What cannot be undone does not count, and it does not hide what can.
    world.done(engine.delete_for_good(vec![world.path("a/four")]).unwrap());
    assert_eq!(engine.undo_label().unwrap().first_name, "four");
}

#[cfg(target_os = "linux")]
#[test]
fn the_program_can_end_in_between() {
    let mut world = World::with_two_disks();
    let one = world.write("a/one", "1");
    let two = world.write("a/f/two", "2");
    world.copy(slice::from_ref(&one), &world.path("b"));
    world.move_to(&[world.path("a/f")], &world.far(""));
    world.done(world.engine().trash(vec![one.clone()]).unwrap());
    world.restart();
    let label = world.engine().undo_label().unwrap();
    assert_eq!(
        (label.kind, label.first_name),
        (JobKind::Trash, "one".into())
    );
    world.done(world.engine().undo().unwrap());
    assert_eq!(read(&one), "1");
    world.restart();
    assert_eq!(world.engine().redo_label().unwrap().kind, JobKind::Trash);
    world.done(world.engine().undo().unwrap());
    assert_eq!(read(&two), "2");
    assert_eq!(names_in(&world.far("")), [""; 0]);
    world.restart();
    world.done(world.engine().redo().unwrap());
    assert_eq!(read(world.far("f/two")), "2");
    world.done(world.engine().undo().unwrap());
    world.done(world.engine().undo().unwrap());
    assert_eq!(names_in(&world.path("b")), [""; 0]);
    assert_eq!(world.engine().undo_label(), None);
    assert!(world.engine().interrupted().is_empty());
    world.assert_tidy();
}

#[cfg(target_os = "linux")]
#[test]
fn a_cancelled_copy_can_be_undone() {
    let world = World::new();
    world.write("a/one", "1");
    world.write("a/two", "2");
    let sources = [world.path("a/one"), world.path("a/two")];
    let plan = world.plan(TransferKind::Copy, &sources, &world.path("b"));
    world.ready(plan);
    set_time(&world.write("b/two", "other"), 1000);
    let job = world.wait(world.engine().start(plan).unwrap());
    assert_eq!(job.state, JobState::NeedsAnswer);
    world.engine().cancel(job.id);
    world.wait_until(job.id, |job| job.state == JobState::Cancelled);
    assert_eq!(names_in(&world.path("b")), ["one", "two"]);
    world.done(world.engine().undo().unwrap());
    assert_eq!(names_in(&world.path("b")), ["two"]);
    assert_eq!(read(world.path("b/two")), "other");
}

#[cfg(target_os = "linux")]
#[test]
fn everything_at_once_and_back_again() {
    let world = World::with_two_disks();
    for (path, text, time) in [
        ("a/f/new", "new", 1000),
        ("a/f/sub/replaces", "from a", 2000),
        ("a/f/sub/both", "from a", 2000),
        ("a/f/skipped", "from a", 1000),
        ("a/f/empty/deep/file", "file", 1000),
    ] {
        set_time(&world.write(path, text), time);
    }
    for (path, text) in [
        ("x/f/sub/replaces", "from b"),
        ("x/f/sub/both", "from b!"),
        ("x/f/skipped", "from b"),
        ("x/f/other", "other"),
    ] {
        set_time(&write(&world.far(path), text), 1500);
    }
    let texts = |folder: &Path| -> Vec<_> {
        let all = everything_in(folder).into_iter();
        all.map(|(path, seen)| (path, seen.what)).collect()
    };
    let (a, x) = (world.path("a"), world.far("x"));
    let before = (texts(&a), texts(&x));
    let plan = world.plan(TransferKind::Move, &[world.path("a/f")], &x);
    let snapshot = world.ready(plan);
    for (place, state) in snapshot.conflicts.iter().enumerate() {
        let target = &state.conflict.target;
        let answer = if target.ends_with("replaces") {
            Answer::Replace
        } else if target.ends_with("both") {
            Answer::KeepBoth
        } else if target.ends_with("skipped") {
            Answer::Skip
        } else {
            continue;
        };
        let version = snapshot.version;
        assert!(world.engine().answer_conflict(plan, version, place, answer));
    }
    world.done(world.engine().start(plan).unwrap());
    let after = (texts(&a), texts(&x));
    assert_eq!(names_in(&world.path("a/f")), ["skipped"]);
    assert_eq!(names_in(&x.join("f/sub")), ["both", "both (2)", "replaces"]);
    assert_eq!(read(x.join("f/sub/replaces")), "from a");
    for _ in 0..3 {
        world.done(world.engine().undo().unwrap());
        assert_eq!((texts(&a), texts(&x)), before);
        world.done(world.engine().redo().unwrap());
        assert_eq!((texts(&a), texts(&x)), after);
    }
    world.assert_tidy();
}

/// The list of files may show a new name before the job that gave it has ended.
#[test]
fn an_undo_at_once_means_the_newest_change() {
    let world = World::new();
    let engine = world.engine();
    for round in 0..200 {
        let folder = world.path("a").join(round.to_string());
        world.write(folder.join("one"), "1");
        world.write(folder.join("two"), "2");
        let rename = |from: &str, to: &str| {
            let change = (folder.join(from), to.into());
            engine.rename(vec![change]).unwrap()
        };
        world.done(rename("one", "first"));
        rename("two", "second");
        world.done(engine.undo().unwrap());
        assert_eq!(names_in(&folder), ["first", "two"], "round {round}");
        // Two in a row, without waiting for the first.
        rename("two", "second");
        engine.undo().unwrap();
        world.done(engine.undo().unwrap());
        assert_eq!(names_in(&folder), ["one", "two"], "round {round}");
    }
}

/// The kind, the first name and the state of every step.
#[cfg(target_os = "linux")]
fn steps(world: &World) -> Vec<(JobKind, String, StepState)> {
    let steps = world.engine().steps();
    let tell = |step: &nc_core::ops::Step| {
        let name = step.label.first_name.to_string_lossy().into_owned();
        (step.label.kind, name, step.state)
    };
    steps.iter().map(tell).collect()
}

#[cfg(target_os = "linux")]
#[test]
fn any_step_can_be_undone_also_after_a_restart() {
    let mut world = World::new();
    let one = world.write("a/one", "1");
    let two = world.write("a/two", "2");
    world.copy(slice::from_ref(&one), &world.path("b"));
    world.done(world.engine().rename(vec![(two, "zwei".into())]).unwrap());
    world.done(world.engine().trash(vec![one.clone()]).unwrap());
    let all = [
        (JobKind::Trash, "one".to_owned(), StepState::CanUndo),
        (JobKind::Rename, "two".to_owned(), StepState::CanUndo),
        (JobKind::Copy, "one".to_owned(), StepState::CanUndo),
    ];
    assert_eq!(steps(&world), all);

    world.restart();
    assert_eq!(steps(&world), all, "the history is on the disk");
    let step = world.engine().steps()[2].clone();
    assert_eq!((step.from, step.to), (world.path("a"), world.path("b")));
    assert_eq!(world.engine().steps()[1].new_name, "zwei");
    assert!(step.started > 1_700_000_000);

    // The oldest one, although two others came after it.
    world.done(world.engine().undo_step(step.id).unwrap());
    assert!(names_in(&world.path("b")).is_empty());
    assert_eq!(names_in(&world.path("a")), ["zwei"], "nothing else changes");
    assert_eq!(steps(&world)[2].2, StepState::CanRedo);
    assert_eq!(world.engine().undo_step(step.id), None, "only once");
    world.done(world.engine().redo_step(step.id).unwrap());
    assert_eq!(names_in(&world.path("b")), ["one"]);
    assert_eq!(steps(&world), all);
    assert_eq!(world.engine().undo_step(999), None);

    // An undo without a name still means the newest, which is the repeated one now.
    let label = world.engine().undo_label().unwrap();
    assert_eq!(label.kind, JobKind::Copy);
}

#[cfg(target_os = "linux")]
#[test]
fn a_step_that_depends_on_a_later_one_waits_for_it() {
    let world = World::new();
    let one = world.write("a/one", "1");
    world.move_to(slice::from_ref(&one), &world.path("b"));
    let there = world.path("b/one");
    world.done(world.engine().rename(vec![(there, "uno".into())]).unwrap());
    let ids: Vec<u64> = world.engine().steps().iter().map(|step| step.id).collect();

    // The file that was moved has another name now, so it is left alone.
    let job = world.wait(world.engine().undo_step(ids[1]).unwrap());
    assert_eq!(job.state, JobState::DoneWithFailures);
    assert_eq!(read(world.path("b/uno")), "1");
    assert_eq!(steps(&world)[1].2, StepState::CanUndo, "it is not lost");
    // It is not in the way either.
    assert_eq!(world.engine().undo_label().unwrap().kind, JobKind::Rename);
    world.done(world.engine().undo().unwrap());
    world.done(world.engine().undo_step(ids[1]).unwrap());
    assert_eq!(read(one), "1");
    world.assert_tidy();
}

#[test]
fn what_is_gone_for_good_is_in_the_history_too() {
    let world = World::new();
    let one = world.write("a/one", "1");
    world.done(world.engine().delete_for_good(vec![one]).unwrap());
    let step = world.engine().steps()[0].clone();
    assert_eq!(step.label.kind, JobKind::Delete);
    assert_eq!(step.state, StepState::Final);
    assert_eq!(world.engine().undo_step(step.id), None);
    assert_eq!(step.from, world.path("a"));
}
