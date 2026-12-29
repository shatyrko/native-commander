//! A trash that belongs to the system, as on macOS: it takes things by their path, chooses the names, and
//! tells only afterwards where they are.

#![allow(clippy::unwrap_used)]

mod ops_common;

use std::fs;

use nc_core::ops::{Answer, JobKind, TransferKind};
use ops_common::*;

fn world() -> World {
    World::new().with_trash(TrashKind::Odd)
}

#[test]
fn things_come_back_although_the_trash_gave_them_other_names() {
    let world = world();
    let one = world.write("a/one", "1");
    let deep = world.write("a/f/deep", "2");
    let paths = vec![one.clone(), world.path("a/f")];
    let job = world.done(world.engine().trash(paths).unwrap());
    assert_eq!((job.kind, job.files.done), (JobKind::Trash, 2));
    assert_eq!(names_in(&world.path("a")), [""; 0]);
    assert_eq!(world.trash(), ["f 12.30.1", "one 12.30.0"]);

    for _ in 0..2 {
        world.done(world.engine().undo().unwrap());
        assert_eq!((read(&one), read(&deep)), ("1".into(), "2".into()));
        assert_eq!(world.trash(), [""; 0]);
        world.done(world.engine().redo().unwrap());
        assert!(!exists(&one) && !exists(world.path("a/f")));
        assert_eq!(world.trash().len(), 2);
    }
    world.assert_tidy();
}

#[test]
fn the_history_knows_the_right_names_after_a_restart() {
    let mut world = world();
    let one = world.write("a/one", "1");
    world.done(world.engine().trash(vec![one.clone()]).unwrap());
    world.restart();
    assert!(world.engine().interrupted().is_empty());
    world.done(world.engine().undo().unwrap());
    assert_eq!(read(&one), "1");
}

#[test]
fn what_is_replaced_is_in_the_trash_and_comes_back() {
    let world = world();
    world.write("a/one", "new");
    let old = world.write("b/one", "old one");
    let plan = world.plan(TransferKind::Copy, &[world.path("a/one")], &world.path("b"));
    assert!(world.ready(plan).has_trash);
    world
        .engine()
        .answer_all_conflicts(plan, 0, Answer::Replace);
    world.done(world.engine().start(plan).unwrap());
    assert_eq!(read(&old), "new");
    assert_eq!(world.trash().len(), 1);
    world.done(world.engine().undo().unwrap());
    assert_eq!(read(&old), "old one");
    // The copy went there instead.
    assert_eq!(world.trash().len(), 1);
    world.assert_tidy();
}

#[test]
fn a_file_with_the_likely_name_was_there_before() {
    let world = World::new().with_trash(TrashKind::Finder);
    let one = world.write("a/one", "first");
    world.done(world.engine().trash(vec![one.clone()]).unwrap());
    fs::write(&one, "second").unwrap();
    world.done(world.engine().trash(vec![one.clone()]).unwrap());
    assert_eq!(world.trash().len(), 2);
    world.done(world.engine().undo().unwrap());
    assert_eq!(read(&one), "second");
    fs::remove_file(&one).unwrap();
    world.done(world.engine().undo().unwrap());
    assert_eq!(read(&one), "first");
}

#[test]
fn what_the_trash_refuses_stays() {
    let world = world();
    let one = world.write("a/one", "1");
    // A file where the trash should be.
    world.write("data/Trash/files", "no folder");
    let job = world.wait(world.engine().trash(vec![one.clone()]).unwrap());
    assert_eq!(job.failures.len(), 1);
    assert_eq!(read(&one), "1");
    // Nothing happened, so there is nothing to undo.
    assert!(world.engine().undo_label().is_none());
}
