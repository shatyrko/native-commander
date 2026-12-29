//! How exactly to copy: reading copies back, leaving things out, and making the destination.

#![allow(clippy::unwrap_used)]
// Many of these tests need a trash or a second disk, which they only have on Linux.
#![cfg_attr(not(target_os = "linux"), allow(dead_code, unused_imports))]

mod ops_common;

use std::fs;
use std::path::{Path, PathBuf};
use std::slice;
use std::time::Duration;

use nc_core::ops::{
    Check, FailureKind, JobSnapshot, JobState, Manner, PlanState, ProblemKind, Refused, Request,
    TransferKind,
};
use ops_common::*;

fn checking(check: Check) -> Manner {
    Manner {
        check,
        ..Manner::default()
    }
}

fn without(names: &str) -> Manner {
    Manner {
        without: names.to_owned(),
        ..Manner::default()
    }
}

fn making() -> Manner {
    Manner {
        make_destination: true,
        ..Manner::default()
    }
}

/// Other bytes in a file that looks the same from outside.
fn damage(path: &Path) {
    let modified = fs::metadata(path).unwrap().modified().unwrap();
    let mut bytes = fs::read(path).unwrap();
    bytes[0] ^= 1;
    let file = fs::OpenOptions::new().write(true).open(path).unwrap();
    std::os::unix::fs::FileExt::write_all_at(&file, &bytes[..1], 0).unwrap();
    file.set_modified(modified).unwrap();
}

/// Starts a job with a small and a large file and damages the copy of the small one while the large one
/// is still on its way.
#[cfg(target_os = "linux")]
fn job_with_damage(world: &mut World, kind: TransferKind, check: Check) -> JobSnapshot {
    world.rest = Duration::from_millis(5);
    world.restart();
    let sources = [
        world.write("a/small", "small"),
        world.write("a/z-large", &"x".repeat(32 << 20)),
    ];
    let plan = world.plan_with(kind, &sources, &world.far(""), checking(check));
    let engine = world.engine();
    let job = engine.start(plan).unwrap();
    world.wait_until(job, |job| job.files.done == 1);
    engine.pause(job);
    world.wait_until(job, |job| job.state == JobState::Paused);
    assert!(!exists(world.far("z-large")), "too late for this test");
    damage(&world.far("small"));
    engine.resume(job);
    world.wait(job)
}

#[cfg(target_os = "linux")]
#[test]
fn a_move_to_another_disk_reads_every_copy_back() {
    let world = World::with_two_disks();
    world.write("a/f/one", "1");
    world.write("a/f/sub/two", "22");
    world.write("a/f/empty", "");
    std::os::unix::fs::symlink("one", world.path("a/f/link")).unwrap();
    let before = everything_in(&world.path("a"));
    let job = world.move_to(&[world.path("a/f")], &world.far(""));
    assert_eq!(job.state, JobState::Done, "{job:#?}");
    assert_eq!((job.checked, job.files.done), (3, 4));
    assert!(!job.checking && !exists(world.path("a/f")));
    world.done(world.engine().undo().unwrap());
    assert_eq!(everything_in(&world.path("a")), before);
    world.assert_tidy();
}

#[cfg(target_os = "linux")]
#[test]
fn a_copy_is_read_back_only_if_somebody_wants_it() {
    let world = World::with_two_disks();
    let sources = [world.write("a/one", "1"), world.write("a/two", "2")];
    for (check, expected) in [(Check::Never, 0), (Check::Moves, 0), (Check::Always, 2)] {
        let to = world.far(format!("{expected}{}", check as u8));
        fs::create_dir(&to).unwrap();
        let plan = world.plan_with(TransferKind::Copy, &sources, &to, checking(check));
        let job = world.done(world.engine().start(plan).unwrap());
        assert_eq!((job.checked, job.files.done), (expected, 2), "{check:?}");
        assert_eq!(names_in(&world.path("a")), ["one", "two"]);
    }
    // Another decision after the plan is ready.
    let plan = world.plan(TransferKind::Move, &sources, &world.far(""));
    world.ready(plan);
    world.engine().set_check(plan, Check::Never);
    let job = world.done(world.engine().start(plan).unwrap());
    assert_eq!((job.checked, job.files.done), (0, 2));
}

#[cfg(target_os = "linux")]
#[test]
fn a_damaged_copy_never_costs_the_original() {
    let mut world = World::with_two_disks();
    let job = job_with_damage(&mut world, TransferKind::Move, Check::Moves);
    assert_eq!(job.state, JobState::DoneWithFailures, "{job:#?}");
    assert_eq!(job.failures.len(), 1);
    assert_eq!(job.failures[0].kind, FailureKind::Damaged);
    assert_eq!(job.failures[0].path, world.far("small"));
    assert_eq!(job.failed_sources, [world.path("a/small")]);
    assert_eq!((job.files.done, job.files.failed, job.checked), (1, 1, 1));
    assert_eq!(
        job.bytes.done + job.bytes.failed,
        job.bytes.total,
        "{job:#?}"
    );
    // The bad copy is gone, the original is there, and the other file has moved.
    assert_eq!(names_in(&world.path("a")), ["small"]);
    assert_eq!(read(world.path("a/small")), "small");
    assert!(!exists(world.far("small")) && exists(world.far("z-large")));

    let again = world.engine().retry_failed(job.id).unwrap();
    let again = world.done(again);
    assert_eq!((again.files.done, again.checked), (1, 1));
    assert_eq!(read(world.far("small")), "small");
    assert!(!exists(world.path("a/small")));
    world.assert_tidy();
    // Both jobs can be undone: the first one knows that it has not made the small file.
    world.done(world.engine().undo().unwrap());
    world.done(world.engine().undo().unwrap());
    assert_eq!(names_in(&world.path("a")), ["small", "z-large"]);
    assert_eq!(read(world.path("a/small")), "small");
}

#[cfg(target_os = "linux")]
#[test]
fn a_damaged_copy_is_noticed_in_a_copy_too() {
    let mut world = World::with_two_disks();
    let job = job_with_damage(&mut world, TransferKind::Copy, Check::Always);
    assert_eq!(job.state, JobState::DoneWithFailures, "{job:#?}");
    assert_eq!(job.failures[0].kind, FailureKind::Damaged);
    assert_eq!((job.files.done, job.files.failed, job.checked), (1, 1, 1));
    assert!(!exists(world.far("small")) && exists(world.far("z-large")));
    let again = world.engine().retry_failed(job.id).unwrap();
    assert_eq!(world.done(again).checked, 1, "it is still checked");
    assert_eq!(read(world.far("small")), "small");
    world.assert_tidy();

    // And without a check nobody would have noticed. This says that the test does what it should.
    let mut world = World::with_two_disks();
    let job = job_with_damage(&mut world, TransferKind::Copy, Check::Moves);
    assert_eq!(job.state, JobState::Done);
    assert_ne!(read(world.far("small")), "small");
}

#[cfg(target_os = "linux")]
#[test]
fn a_job_that_is_cancelled_while_it_checks_leaves_every_file_somewhere() {
    let mut world = World::with_two_disks();
    world.rest = Duration::from_millis(5);
    world.restart();
    let text = "0123456789abcdef".repeat(1 << 20);
    let sources = [world.write("a/one", &text), world.write("a/two", &text)];
    let plan = world.plan(TransferKind::Move, &sources, &world.far(""));
    let job = world.engine().start(plan).unwrap();
    world.wait_until(job, |job| job.checking || job.state.is_finished());
    world.engine().cancel(job);
    let job = world.wait(job);
    assert!(!job.checking);
    for name in ["one", "two"] {
        let (from, to) = (world.path("a").join(name), world.far(name));
        assert!(exists(&from) || read(&to) == text, "{name}");
        assert!(!exists(&to) || read(&to) == text, "{name}");
    }
    world.assert_tidy();
}

/// The project of somebody who writes programs.
fn project(world: &World) -> PathBuf {
    world.write("a/app/main.js", "main");
    world.write("a/app/.gitignore", "node_modules");
    world.write("a/app/.git/config", "git");
    world.write("a/app/node_modules/left/index.js", "left");
    world.write("a/app/lib/Node_Modules/right.js", "right");
    world.write("a/app/lib/notes.tmp", "tmp");
    world.write("a/app/lib/code.js", "code");
    world.path("a/app")
}

#[test]
fn a_copy_can_leave_things_out() {
    let world = World::new();
    let app = project(&world);
    let plan = world.plan_with(
        TransferKind::Copy,
        slice::from_ref(&app),
        &world.path("b"),
        without("node_modules/; .git; *.tmp"),
    );
    let found = world.ready(plan);
    assert_eq!((found.files, found.folders, found.left_out), (3, 2, 4));
    let job = world.done(world.engine().start(plan).unwrap());
    assert_eq!(job.files.done, 3);
    let there: Vec<PathBuf> = everything_in(&world.path("b/app")).into_keys().collect();
    let expected = [".gitignore", "lib", "lib/code.js", "main.js"].map(PathBuf::from);
    assert_eq!(there, expected);
    assert!(exists(app.join("node_modules/left/index.js")));

    // What a person has selected is always wanted.
    let plan = world.plan_with(
        TransferKind::Copy,
        &[app.join("node_modules")],
        &world.path("b"),
        without("node_modules"),
    );
    let job = world.done(world.engine().start(plan).unwrap());
    assert_eq!(job.files.done, 1);
    assert_eq!(read(world.path("b/node_modules/left/index.js")), "left");
}

#[test]
fn a_move_leaves_nothing_out() {
    let world = World::new();
    let request = Request {
        kind: TransferKind::Move,
        sources: vec![project(&world)],
        destination: world.path("b"),
        new_name: None,
        manner: without("*.tmp"),
    };
    let refused = world.engine().plan(request.clone());
    assert_eq!(refused, Err(Refused::NotForMoves));
    let nothing = Request {
        manner: without(" ; "),
        ..request
    };
    assert!(world.engine().plan(nothing).is_ok());
}

#[test]
fn a_destination_is_made_and_an_undo_removes_it() {
    for kind in [TransferKind::Copy, TransferKind::Move] {
        let world = World::with_some_trash();
        let file = world.write("a/one", "1");
        let to = world.path("b/new/deep");
        let plan = world.plan_with(kind, slice::from_ref(&file), &to, making());
        let found = world.ready(plan);
        assert_eq!(found.state, PlanState::Ready);
        assert!(found.makes_destination && found.to.is_some() && found.problems.is_empty());
        assert_eq!(
            names_in(&world.path("b")),
            [""; 0],
            "a plan changes nothing"
        );
        let job = world.done(world.engine().start(plan).unwrap());
        assert_eq!(job.folder, to);
        assert_eq!(read(to.join("one")), "1");
        assert_eq!(exists(&file), kind == TransferKind::Copy);

        world.done(world.engine().undo().unwrap());
        assert_eq!(names_in(&world.path("b")), [""; 0]);
        assert_eq!(read(&file), "1");
        world.done(world.engine().redo().unwrap());
        assert_eq!(read(to.join("one")), "1");
    }
}

#[test]
fn a_destination_is_made_only_if_that_is_wanted_and_possible() {
    let world = World::new();
    let file = world.write("a/one", "1");
    let folder = world.write("a/f/two", "2").parent().unwrap().to_owned();
    let state = |sources: &[PathBuf], to: &str, manner: Manner| {
        let plan = world.plan_with(TransferKind::Copy, sources, &world.path(to), manner);
        world.ready(plan)
    };
    let one = slice::from_ref(&file);
    let failure = |snapshot: nc_core::ops::PlanSnapshot| match snapshot.state {
        PlanState::Failed(failure) => failure.kind,
        other => panic!("{other:?}"),
    };
    let missing = state(one, "b/new", Manner::default());
    assert_eq!(failure(missing), FailureKind::Missing);
    // A file is in the way.
    let blocked = world.engine().plan(Request {
        kind: TransferKind::Copy,
        sources: vec![folder.clone()],
        destination: world.path("a/one/new"),
        new_name: None,
        manner: making(),
    });
    assert!(matches!(blocked, Err(Refused::InArchive(_))), "{blocked:?}");
    // It would be inside of what is copied.
    let inside = state(&[folder], "a/f/new/deep", making());
    assert_eq!(inside.problems[0].kind, ProblemKind::IntoItself);
    // One that exists is nothing special.
    let there = state(one, "b", making());
    assert!(!there.makes_destination);
}

#[cfg(target_os = "linux")]
#[test]
fn an_interrupted_copy_goes_on_in_the_same_manner() {
    let mut world = World::with_two_disks();
    world.rest = Duration::from_millis(5);
    world.restart();
    world.write("a/f/a.tmp", "tmp");
    world.write("a/f/sub/b.tmp", "tmp");
    world.write("a/f/large", &"x".repeat(64 << 20));
    world.write("a/f/z", "z");
    let manner = Manner {
        check: Check::Always,
        without: "*.tmp".to_owned(),
        make_destination: true,
    };
    let to = world.far("new/deep");
    let plan = world.plan_with(TransferKind::Copy, &[world.path("a/f")], &to, manner);
    let job = world.engine().start(plan).unwrap();
    world.wait_until(job, |job| job.bytes.done > 0);
    world.stop();
    assert!(!exists(to.join("f/z")), "too late for this test");
    world.restart();
    let found = world.engine().interrupted();
    world.engine().resume(found[0].id);
    let job = world.done(found[0].id);
    assert_eq!(names_in(&to.join("f")), ["large", "sub", "z"]);
    assert_eq!(names_in(&to.join("f/sub")), [""; 0]);
    assert_eq!(job.checked, 2);
    world.assert_tidy();
}
