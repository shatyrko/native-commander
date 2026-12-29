//! Moving: a source may only go away when its copy is safe, and only if it is still what was copied.

#![allow(clippy::unwrap_used)]
// Many of these tests need a trash or a second disk, which they only have on Linux.
#![cfg_attr(not(target_os = "linux"), allow(dead_code, unused_imports))]

mod ops_common;

use std::fs;
use std::os::unix::fs::MetadataExt;
use std::slice;

use nc_core::ops::{Answer, FailureKind, JobState, NoteKind, ProblemKind, TransferKind};
use ops_common::*;

fn inode(path: impl AsRef<std::path::Path>) -> u64 {
    fs::symlink_metadata(path).unwrap().ino()
}

#[test]
fn a_move_on_one_disk_only_changes_the_place() {
    let world = World::new();
    world.write("a/f/sub/one", "1");
    let top = world.write("a/two", "22");
    let (folder, file) = (inode(world.path("a/f")), inode(&top));
    let before = everything_in(&world.path("a"));
    let plan = world.plan(
        TransferKind::Move,
        &[world.path("a/f"), top],
        &world.path("b"),
    );
    let snapshot = world.ready(plan);
    assert_eq!(snapshot.bytes_needed, 0);
    let job = world.done(world.engine().start(plan).unwrap());
    assert_eq!(names_in(&world.path("a")), [""; 0]);
    assert_eq!(everything_in(&world.path("b")), before);
    assert_eq!(inode(world.path("b/f")), folder);
    assert_eq!(inode(world.path("b/two")), file);
    assert_eq!(job.created, [world.path("b/f"), world.path("b/two")]);
    assert_eq!((job.files.total, job.files.done), (2, 2));
    assert_eq!((job.bytes.total, job.bytes.done), (3, 3));

    world.done(world.engine().undo().unwrap());
    assert_eq!(everything_in(&world.path("a")), before);
    assert_eq!(names_in(&world.path("b")), [""; 0]);
    world.done(world.engine().redo().unwrap());
    assert_eq!(everything_in(&world.path("b")), before);
}

#[test]
fn folders_become_one_and_only_empty_ones_disappear() {
    let world = World::new();
    world.write("a/f/new", "new");
    world.write("a/f/sub/deep", "deep");
    set_time(&world.write("a/f/kept/both", "from a"), 1000);
    world.write("b/f/sub/other", "other");
    set_time(&world.write("b/f/kept/both", "from b"), 2000);
    let plan = world.plan(TransferKind::Move, &[world.path("a/f")], &world.path("b"));
    world.ready(plan);
    let engine = world.engine();
    engine.answer_all_conflicts(plan, 0, Answer::Skip);
    engine.answer_all_conflicts(plan, 0, Answer::Merge);
    let job = world.done(engine.start(plan).unwrap());
    assert_eq!((job.files.done, job.files.skipped), (2, 1));
    assert_eq!(read(world.path("a/f/kept/both")), "from a");
    assert_eq!(names_in(&world.path("a/f")), ["kept"]);
    assert_eq!(names_in(&world.path("b/f")), ["kept", "new", "sub"]);
    assert_eq!(names_in(&world.path("b/f/sub")), ["deep", "other"]);
    assert_eq!(read(world.path("b/f/kept/both")), "from b");
    world.assert_tidy();

    world.done(world.engine().undo().unwrap());
    assert_eq!(names_in(&world.path("a/f")), ["kept", "new", "sub"]);
    assert_eq!(read(world.path("a/f/sub/deep")), "deep");
    assert_eq!(names_in(&world.path("b/f/sub")), ["other"]);
}

#[cfg(target_os = "linux")]
#[test]
fn a_move_replaces_and_the_old_file_is_in_the_trash() {
    let world = World::new();
    world.write("a/one", "from a");
    set_time(&world.write("b/one", "from b"), 1000);
    let plan = world.plan(TransferKind::Move, &[world.path("a/one")], &world.path("b"));
    world.ready(plan);
    assert_eq!(
        world
            .engine()
            .answer_all_conflicts(plan, 0, Answer::Replace),
        1
    );
    world.done(world.engine().start(plan).unwrap());
    assert_eq!(read(world.path("b/one")), "from a");
    assert!(!exists(world.path("a/one")));
    assert_eq!(world.trash(), ["one"]);
    world.assert_tidy();
    world.done(world.engine().undo().unwrap());
    assert_eq!(read(world.path("a/one")), "from a");
    assert_eq!(read(world.path("b/one")), "from b");
    assert_eq!(world.trash(), [""; 0]);
    world.done(world.engine().redo().unwrap());
    assert_eq!(read(world.path("b/one")), "from a");
    assert_eq!(world.trash(), ["one"]);
}

#[cfg(target_os = "linux")]
#[test]
fn a_whole_folder_is_replaced_by_a_move() {
    let mut worlds = [World::new(), World::with_two_disks()];
    for world in &mut worlds {
        let there = match world.second() {
            Some(second) => second.to_owned(),
            None => world.path("b"),
        };
        world.write("a/f/new", "new");
        world.write("a/f/sub/both", "new");
        write(&there.join("f/old"), "old");
        write(&there.join("f/sub/both"), "old");
        let plan = world.plan(TransferKind::Move, &[world.path("a/f")], &there);
        let snapshot = world.ready(plan);
        let top = snapshot
            .conflicts
            .iter()
            .position(|state| state.conflict.target == there.join("f"));
        let engine = world.engine();
        assert!(engine.answer_conflict(plan, 0, top.unwrap(), Answer::ReplaceWhole));
        world.done(engine.start(plan).unwrap());
        for _ in 0..2 {
            assert_eq!(names_in(&there.join("f")), ["new", "sub"]);
            assert_eq!(read(there.join("f/sub/both")), "new");
            assert_eq!(names_in(&world.path("a")), [""; 0]);
            world.done(engine.undo().unwrap());
            assert_eq!(names_in(&there.join("f")), ["old", "sub"]);
            assert_eq!(read(there.join("f/sub/both")), "old");
            assert_eq!(names_in(&world.path("a/f")), ["new", "sub"]);
            assert_eq!(read(world.path("a/f/sub/both")), "new");
            world.done(engine.redo().unwrap());
        }
        world.assert_tidy();
    }
}

#[test]
fn what_is_there_already_stays() {
    let world = World::new();
    let one = world.write("a/one", "1");
    let plan = world.plan(TransferKind::Move, slice::from_ref(&one), &world.path("a"));
    let snapshot = world.ready(plan);
    assert_eq!(snapshot.problems[0].kind, ProblemKind::AlreadyThere);
    let job = world.wait(world.engine().start(plan).unwrap());
    assert!(job.state.is_finished());
    assert_eq!(names_in(&world.path("a")), ["one"]);
    assert_eq!(read(one), "1");
}

#[test]
fn the_same_file_by_two_names_is_never_lost() {
    let world = World::new();
    let one = world.write("a/one", "1");
    fs::hard_link(&one, world.path("b/one")).unwrap();
    let plan = world.plan(TransferKind::Move, slice::from_ref(&one), &world.path("b"));
    let snapshot = world.ready(plan);
    assert_eq!(snapshot.conflicts[0].answer, Some(Answer::Skip));
    assert!(!world.engine().answer_conflict(plan, 0, 0, Answer::Replace));
    world.wait(world.engine().start(plan).unwrap());
    assert_eq!(read(&one), "1");
    assert_eq!(read(world.path("b/one")), "1");
}

#[cfg(target_os = "linux")]
mod far {
    use super::*;

    #[test]
    fn a_move_to_another_disk_copies_everything_and_then_removes_it() {
        let world = World::with_two_disks();
        world.write("a/f/sub/one", "1");
        world.write("a/f/empty", "");
        fs::create_dir(world.path("a/f/nothing")).unwrap();
        std::os::unix::fs::symlink("../nowhere", world.path("a/f/link")).unwrap();
        set_mode(&world.path("a/f/sub"), 0o500);
        set_time(&world.path("a/f"), 1000);
        let before = everything_in(&world.path("a"));
        set_mode(&world.path("a/f/sub"), 0o700);
        let plan = world.plan(TransferKind::Move, &[world.path("a/f")], &world.far(""));
        assert_eq!(world.ready(plan).from.len(), 1);
        // A folder without the right to change it cannot be emptied, so only this test lends it.
        let job = world.done(world.engine().start(plan).unwrap());
        assert_eq!(names_in(&world.path("a")), [""; 0]);
        let mut after = everything_in(&world.far(""));
        after.get_mut(std::path::Path::new("f/sub")).unwrap().mode = 0o500;
        assert_eq!(after, before);
        assert_eq!((job.files.total, job.files.done), (3, 3));
        world.assert_tidy();

        world.done(world.engine().undo().unwrap());
        assert_eq!(names_in(&world.far("")), [""; 0]);
        assert_eq!(read(world.path("a/f/sub/one")), "1");
        assert!(world.path("a/f/nothing").is_dir());
        world.done(world.engine().redo().unwrap());
        assert_eq!(names_in(&world.path("a")), [""; 0]);
        assert_eq!(read(world.far("f/sub/one")), "1");
    }

    #[test]
    fn what_cannot_be_read_stays_and_so_does_its_folder() {
        if is_root() {
            return;
        }
        let world = World::with_two_disks();
        world.write("a/f/good", "good");
        let secret = world.write("a/f/sub/secret", "secret");
        set_mode(&secret, 0o000);
        let job = world.move_to(&[world.path("a/f")], &world.far(""));
        assert_eq!(job.state, JobState::DoneWithFailures);
        assert_eq!(job.failures[0].path, secret);
        assert_eq!(job.failed_sources, [world.path("a/f")]);
        assert_eq!(names_in(&world.path("a/f")), ["sub"]);
        assert_eq!(read(world.far("f/good")), "good");
        assert!(!exists(world.far("f/sub/secret")));
        world.assert_tidy();

        // Once the reason is gone, a second try finishes the rest.
        set_mode(&secret, 0o600);
        world.done(world.engine().retry_failed(job.id).unwrap());
        assert_eq!(names_in(&world.path("a")), [""; 0]);
        assert_eq!(read(world.far("f/sub/secret")), "secret");
        world.done(world.engine().undo().unwrap());
        assert_eq!(read(world.path("a/f/sub/secret")), "secret");
        world.done(world.engine().undo().unwrap());
        assert_eq!(read(world.path("a/f/good")), "good");
        assert_eq!(names_in(&world.far("")), [""; 0]);
    }

    #[test]
    fn a_source_that_cannot_be_removed_is_a_failure_and_both_are_complete() {
        if is_root() {
            return;
        }
        let world = World::with_two_disks();
        world.write("a/locked/one", "1");
        set_mode(&world.path("a/locked"), 0o500);
        let job = world.move_to(&[world.path("a/locked/one")], &world.far(""));
        set_mode(&world.path("a/locked"), 0o700);
        assert_eq!(job.state, JobState::DoneWithFailures);
        assert_eq!(read(world.path("a/locked/one")), "1");
        assert!(!exists(world.far("one")) || read(world.far("one")) == "1");
        world.assert_tidy();
    }

    #[test]
    fn a_source_that_changes_while_it_is_moved_stays() {
        let world = World::with_two_disks();
        let source = world.path("a/growing");
        fs::write(&source, vec![1; 200 << 20]).unwrap();
        let plan = world.plan(TransferKind::Move, slice::from_ref(&source), &world.far(""));
        let job = world.engine().start(plan).unwrap();
        world.wait_until(job, |job| job.bytes.done > 0 || job.state.is_finished());
        fs::OpenOptions::new()
            .append(true)
            .open(&source)
            .and_then(|mut file| std::io::Write::write_all(&mut file, b"more"))
            .unwrap();
        let job = world.wait(job);
        // Whatever was written last is still somewhere.
        assert_eq!(fs::metadata(&source).unwrap().len(), (200 << 20) + 4);
        let told = job.failures.iter().any(|f| f.kind == FailureKind::Changed)
            || job
                .notes
                .iter()
                .any(|n| n.kind == NoteKind::ChangedMeanwhile);
        assert!(told, "{job:#?}");
    }

    #[test]
    fn a_file_that_appears_during_the_move_stays_with_its_folder() {
        let world = World::with_two_disks();
        fs::create_dir(world.path("a/f")).unwrap();
        fs::write(world.path("a/f/large"), vec![1; 200 << 20]).unwrap();
        let plan = world.plan(TransferKind::Move, &[world.path("a/f")], &world.far(""));
        world.ready(plan);
        let job = world.engine().start(plan).unwrap();
        world.wait_until(job, |job| job.bytes.done > 0 || job.state.is_finished());
        world.write("a/f/late", "late");
        world.wait(job);
        assert_eq!(read(world.path("a/f/late")), "late");
        assert_eq!(names_in(&world.path("a/f")), ["late"]);
        assert_eq!(fs::metadata(world.far("f/large")).unwrap().len(), 200 << 20);
    }

    #[test]
    fn without_a_trash_nothing_is_replaced_unless_somebody_allows_it() {
        let mut world = World::with_two_disks();
        // The second disk has its trash nowhere.
        world.restart_with(|_, volume| volume.root = "/nowhere".into());
        world.write("a/one", "from a");
        set_time(&write(&world.far("one"), "from b"), 1000);
        let plan = world.plan(TransferKind::Copy, &[world.path("a/one")], &world.far(""));
        let snapshot = world.ready(plan);
        assert!(!snapshot.has_trash);
        assert!(
            snapshot
                .problems
                .iter()
                .any(|p| p.kind == ProblemKind::NoTrash)
        );
        world
            .engine()
            .answer_all_conflicts(plan, 0, Answer::Replace);
        let job = world.wait(world.engine().start(plan).unwrap());
        assert_eq!(job.state, JobState::DoneWithFailures);
        assert_eq!(job.failures[0].kind, FailureKind::NoTrash);
        assert_eq!(read(world.far("one")), "from b");
        world.assert_tidy();

        let plan = world.plan(TransferKind::Copy, &[world.path("a/one")], &world.far(""));
        world.ready(plan);
        world
            .engine()
            .answer_all_conflicts(plan, 0, Answer::Replace);
        world.engine().allow_replacing_for_good(plan, true);
        world.done(world.engine().start(plan).unwrap());
        assert_eq!(read(world.far("one")), "from a");
        assert_eq!(names_in(&world.far("")), ["one"]);
        world.assert_tidy();
    }

    #[test]
    fn what_is_replaced_on_another_disk_goes_to_the_trash_of_that_disk() {
        let world = World::with_two_disks();
        world.write("a/one", "from a");
        set_time(&write(&world.far("x/one"), "from b"), 1000);
        let plan = world.plan(TransferKind::Move, &[world.path("a/one")], &world.far("x"));
        assert!(world.ready(plan).has_trash);
        world
            .engine()
            .answer_all_conflicts(plan, 0, Answer::Replace);
        world.done(world.engine().start(plan).unwrap());
        assert_eq!(read(world.far("x/one")), "from a");
        if world.trash_kind == TrashKind::Ours {
            let user = fs::metadata(world.path("")).unwrap().uid();
            let trash = world.far(format!(".Trash-{user}"));
            assert_eq!(read(trash.join("files/one")), "from b");
            let info = read(trash.join("info/one.trashinfo"));
            assert!(
                info.starts_with("[Trash Info]\nPath=x/one\nDeletionDate=2"),
                "{info}"
            );
            assert_eq!(fs::metadata(&trash).unwrap().mode() & 0o777, 0o700);
        } else {
            assert_eq!(names_in(&world.far(".Trashes/501")).len(), 1);
        }
        world.done(world.engine().undo().unwrap());
        assert_eq!(read(world.path("a/one")), "from a");
        assert_eq!(read(world.far("x/one")), "from b");
    }
}
