//! New names, new folders and files, the trash, and deleting for good.

#![allow(clippy::unwrap_used)]
// Many of these tests need a trash or a second disk, which they only have on Linux.
#![cfg_attr(not(target_os = "linux"), allow(dead_code, unused_imports))]

mod ops_common;

use std::ffi::OsString;
use std::fs;
use std::os::unix::ffi::OsStringExt;
use std::os::unix::fs::{MetadataExt, symlink};
use std::path::{Path, PathBuf};

use nc_core::ops::{Engine, FailureKind, JobId, JobKind, JobState, Refused};
use ops_common::*;

fn rename(engine: &Engine, folder: &Path, changes: &[(&str, &str)]) -> JobId {
    let changes = changes
        .iter()
        .map(|(from, to)| (folder.join(from), OsString::from(to)))
        .collect();
    engine.rename(changes).unwrap()
}

#[test]
fn names_can_be_exchanged_in_every_way() {
    let world = World::new();
    let folder = world.path("a");
    for name in ["1", "2", "3", "x", "y", "p", "q", "r", "alone"] {
        world.write(format!("a/{name}"), name);
    }
    let changes = [
        // A circle of three, two that change places, a chain, and one alone.
        ("1", "2"),
        ("2", "3"),
        ("3", "1"),
        ("x", "y"),
        ("y", "x"),
        ("p", "q"),
        ("q", "r"),
        ("r", "s"),
        ("alone", "together"),
    ];
    let job = world.done(rename(world.engine(), &folder, &changes));
    assert_eq!((job.kind, job.files.done), (JobKind::Rename, 9));
    for (from, to) in changes {
        assert_eq!(read(folder.join(to)), from);
    }
    assert_eq!(names_in(&folder).len(), 9);
    world.assert_tidy();

    world.done(world.engine().undo().unwrap());
    for name in names_in(&folder) {
        assert_eq!(read(folder.join(&name)), name);
    }
    assert_eq!(names_in(&folder).len(), 9);
    world.done(world.engine().redo().unwrap());
    for (from, to) in changes {
        assert_eq!(read(folder.join(to)), from);
    }
}

#[test]
fn small_jobs_follow_each_other() {
    let world = World::new();
    let folder = world.path("a");
    // The first one takes much longer than those that follow it.
    let many: Vec<String> = (0..300).map(|i| format!("many {i}")).collect();
    for name in many.iter().map(String::as_str).chain(["old", "next"]) {
        world.write(format!("a/{name}"), name);
    }
    let new: Vec<String> = many.iter().map(|name| format!("{name} new")).collect();
    let mut changes: Vec<(&str, &str)> = many.iter().zip(&new).map(|(a, b)| (&**a, &**b)).collect();
    changes.push(("old", "older"));
    let jobs = [
        rename(world.engine(), &folder, &changes),
        // This name is free only when the first job is over.
        rename(world.engine(), &folder, &[("next", "old")]),
        world.engine().make_file(&folder, "next".into()).unwrap(),
    ];
    for job in jobs {
        world.done(job);
    }
    assert_eq!(read(folder.join("old")), "next");
    assert_eq!(read(folder.join("next")), "");
    for name in ["next", "next", "many 0"] {
        assert_eq!(world.engine().undo_label().unwrap().first_name, name);
        world.done(world.engine().undo().unwrap());
    }
    assert_eq!(names_in(&folder).len(), 302);
}

#[test]
fn a_new_name_never_hits_another_file() {
    let world = World::new();
    let folder = world.path("a");
    for name in ["one", "two", "three"] {
        world.write(format!("a/{name}"), name);
    }
    let job = world.wait(rename(
        world.engine(),
        &folder,
        &[("one", "three"), ("two", "zwei")],
    ));
    assert_eq!(job.state, JobState::DoneWithFailures);
    assert_eq!(job.failures.len(), 1);
    assert_eq!(job.failures[0].kind, FailureKind::Taken);
    assert_eq!(names_in(&folder), ["one", "three", "zwei"]);
    assert_eq!(read(folder.join("three")), "three");
    // Once the name is free, the second try works.
    fs::remove_file(folder.join("three")).unwrap();
    world.done(world.engine().retry_failed(job.id).unwrap());
    assert_eq!(read(folder.join("three")), "one");
}

#[test]
fn two_files_do_not_get_the_same_name() {
    let world = World::new();
    let folder = world.path("a");
    world.write("a/one", "1");
    world.write("a/two", "2");
    let job = world.wait(rename(
        world.engine(),
        &folder,
        &[("one", "same"), ("two", "same")],
    ));
    assert_eq!(job.state, JobState::DoneWithFailures);
    assert_eq!(names_in(&folder).len(), 2);
    let texts: Vec<String> = names_in(&folder)
        .iter()
        .map(|name| read(folder.join(name)))
        .collect();
    assert!(texts.contains(&"1".to_owned()) && texts.contains(&"2".to_owned()));
    world.assert_tidy();
}

#[test]
fn a_circle_with_a_file_that_is_gone_loses_nothing() {
    let world = World::new();
    let folder = world.path("a");
    world.write("a/one", "1");
    world.write("a/two", "2");
    let job = world.wait(rename(
        world.engine(),
        &folder,
        &[("one", "two"), ("two", "gone"), ("gone", "one")],
    ));
    assert_eq!(job.state, JobState::DoneWithFailures);
    let mut texts: Vec<String> = names_in(&folder)
        .iter()
        .map(|name| read(folder.join(name)))
        .collect();
    texts.sort();
    assert_eq!(texts, ["1", "2"]);
    world.assert_tidy();
}

#[test]
fn only_the_case_changes_and_bytes_are_names_too() {
    let world = World::new();
    world.write("a/photo", "p");
    world.done(rename(
        world.engine(),
        &world.path("a"),
        &[("photo", "Photo")],
    ));
    assert_eq!(names_in(&world.path("a")), ["Photo"]);

    if cfg!(target_os = "linux") {
        let name = OsString::from_vec(b"caf\xe9".to_vec());
        let changes = vec![(world.path("a/Photo"), name.clone())];
        world.done(world.engine().rename(changes).unwrap());
        assert_eq!(read(world.path("a").join(&name)), "p");
        let job = world.done(world.engine().undo().unwrap());
        assert_eq!(job.created, [world.path("a/Photo")]);
    }
}

#[test]
fn bad_names_are_refused_before_anything_happens() {
    let world = World::new();
    let one = world.write("a/one", "1");
    let two = world.write("a/two", "2");
    for bad in ["", ".", "..", "a/b"] {
        let changes = vec![(one.clone(), "new".into()), (two.clone(), bad.into())];
        let refused = world.engine().rename(changes);
        assert_eq!(refused, Err(Refused::BadName(bad.into())));
        assert!(
            world
                .engine()
                .make_file(&world.path("a"), bad.into())
                .is_err()
        );
    }
    for bad in ["", "..", "x/../y", "/x"] {
        let refused = world.engine().make_folder(&world.path("a"), Path::new(bad));
        assert!(refused.is_err(), "{bad:?}");
    }
    assert_eq!(names_in(&world.path("a")), ["one", "two"]);
    assert!(world.engine().jobs().is_empty());
}

#[test]
fn folders_and_files_are_made_and_taken_back() {
    let world = World::new();
    let a = world.path("a");
    let job = world.done(world.engine().make_folder(&a, Path::new("x//y/z")).unwrap());
    assert!(world.path("a/x/y/z").is_dir());
    assert_eq!(job.created, [world.path("a/x")]);
    let label = world.engine().undo_label().unwrap();
    assert_eq!(
        (label.kind, label.first_name),
        (JobKind::MakeFolder, "x".into())
    );

    world.done(world.engine().make_file(&a, "file".into()).unwrap());
    assert_eq!(read(world.path("a/file")), "");
    // What exists is not touched.
    world.write("a/file", "text");
    let job = world.wait(world.engine().make_file(&a, "file".into()).unwrap());
    assert_eq!(job.failures[0].kind, FailureKind::Taken);
    let job = world.wait(world.engine().make_folder(&a, Path::new("x")).unwrap());
    assert_eq!(job.failures[0].kind, FailureKind::Taken);
    assert_eq!(read(world.path("a/file")), "text");

    // It is no longer empty, so an undo leaves it.
    let job = world.wait(world.engine().undo().unwrap());
    assert_eq!(job.state, JobState::DoneWithFailures);
    assert_eq!(job.failures[0].kind, FailureKind::Changed);
    assert_eq!(job.failures[0].path, world.path("a/file"));
    assert_eq!(read(world.path("a/file")), "text");
    world.done(world.engine().undo().unwrap());
    assert_eq!(names_in(&a), ["file"]);
}

#[test]
fn a_file_is_written_from_the_memory() {
    let world = World::with_some_trash();
    let a = world.path("a");
    let write = |name: &str, contents: &str| {
        let made = world.engine().write_file(&a, name.into(), contents.into());
        world.done(made.unwrap())
    };
    let job = write("text.txt", "from the clipboard");
    assert_eq!(job.created, [world.path("a/text.txt")]);
    assert_eq!((job.files.done, job.bytes.done), (1, 18));
    assert_eq!(read(world.path("a/text.txt")), "from the clipboard");
    // The next one takes nothing away from the first.
    let job = write("text.txt", "again");
    assert_eq!(job.created, [world.path("a/text (2).txt")]);
    assert_eq!(read(world.path("a/text.txt")), "from the clipboard");

    // It has contents, so an undo puts it into the trash, and a redo brings it back.
    world.done(world.engine().undo().unwrap());
    assert_eq!(names_in(&a), ["text.txt"]);
    assert_eq!(world.trash(), ["text (2).txt"]);
    world.done(world.engine().redo().unwrap());
    assert_eq!(read(world.path("a/text (2).txt")), "again");
    // Somebody has worked on it since.
    world.write("a/text (2).txt", "more than that");
    let job = world.wait(world.engine().undo().unwrap());
    assert_eq!(job.failures[0].kind, FailureKind::Changed);
    assert_eq!(read(world.path("a/text (2).txt")), "more than that");
    world.assert_tidy();

    for bad in ["", "..", "x/y"] {
        let refused = world.engine().write_file(&a, bad.into(), Vec::new());
        assert!(refused.is_err(), "{bad:?}");
    }
}

#[test]
fn a_part_of_a_new_folder_may_exist() {
    let world = World::new();
    world.write("a/x/there", "1");
    let made = world
        .engine()
        .make_folder(&world.path("a"), Path::new("x/y"));
    world.done(made.unwrap());
    assert!(world.path("a/x/y").is_dir());
    world.done(world.engine().undo().unwrap());
    assert_eq!(names_in(&world.path("a/x")), ["there"]);
}

#[cfg(target_os = "linux")]
#[test]
fn the_trash_follows_the_specification() {
    let world = World::new();
    if world.trash_kind != TrashKind::Ours {
        return; // The system decides about its own trash.
    }
    let odd = world.path("a").join("100% größer");
    fs::write(&odd, "1").unwrap();
    world.write("a/f/deep", "2");
    symlink("f", world.path("a/link")).unwrap();
    let paths = vec![odd.clone(), world.path("a/f"), world.path("a/link")];
    let job = world.done(world.engine().trash(paths).unwrap());
    assert_eq!((job.kind, job.files.done), (JobKind::Trash, 3));
    assert_eq!(names_in(&world.path("a")), [""; 0]);
    assert_eq!(world.trash(), ["100% größer", "f", "link"]);
    assert_eq!(
        fs::read_link(world.path("data/Trash/files/link")).unwrap(),
        Path::new("f")
    );
    let info = read(world.path("data/Trash/info/100% größer.trashinfo"));
    let lines: Vec<&str> = info.lines().collect();
    assert_eq!(lines[0], "[Trash Info]");
    assert!(
        lines[1].ends_with("/a/100%25%20gr%C3%B6%C3%9Fer"),
        "{}",
        lines[1]
    );
    assert!(lines[1].starts_with("Path=/"));
    let date = lines[2].strip_prefix("DeletionDate=").unwrap();
    assert_eq!((date.len(), &date[4..5], &date[10..11]), (19, "-", "T"));
    let mode = fs::metadata(world.path("data/Trash")).unwrap().mode();
    assert_eq!(mode & 0o777, 0o700);
    world.assert_tidy();

    // The same name again gets another place.
    fs::write(&odd, "again").unwrap();
    world.done(world.engine().trash(vec![odd.clone()]).unwrap());
    assert_eq!(world.trash().len(), 4);
    assert_eq!(read(world.path("data/Trash/files/100% größer")), "1");
    world.assert_tidy();

    world.done(world.engine().undo().unwrap());
    assert_eq!(read(&odd), "again");
    fs::remove_file(&odd).unwrap();
    world.done(world.engine().undo().unwrap());
    assert_eq!(read(&odd), "1");
    assert_eq!(read(world.path("a/f/deep")), "2");
    assert!(world.path("a/link").is_symlink());
    assert_eq!(world.trash(), [""; 0]);
    world.assert_tidy();
}

#[cfg(target_os = "linux")]
#[test]
fn where_there_is_no_trash_things_stay() {
    let mut world = World::with_two_disks();
    world.restart_with(|_, volume| volume.root = "/nowhere".into());
    let one = write(&world.far("one"), "1");
    let near = world.write("a/near", "2");
    let paths = vec![one.clone(), near.clone(), world.path("a/missing")];
    let job = world.wait(world.engine().trash(paths).unwrap());
    assert_eq!(job.state, JobState::DoneWithFailures);
    let kinds: Vec<FailureKind> = job.failures.iter().map(|failure| failure.kind).collect();
    assert_eq!(kinds, [FailureKind::NoTrash, FailureKind::Missing]);
    assert_eq!(read(&one), "1");
    assert!(!exists(&near));
    assert_eq!(names_in(&world.far("")), ["one"]);
}

#[cfg(target_os = "linux")]
#[test]
fn a_shared_trash_must_be_safe() {
    let world = World::with_two_disks();
    if world.trash_kind != TrashKind::Ours {
        return; // The system decides about its own trash.
    }
    let user = fs::metadata(world.path("")).unwrap().uid();
    // Without the sticky bit everybody could take things out of it.
    fs::create_dir(world.far(".Trash")).unwrap();
    set_mode(&world.far(".Trash"), 0o777);
    let one = write(&world.far("one"), "1");
    world.done(world.engine().trash(vec![one]).unwrap());
    assert_eq!(names_in(&world.far(".Trash")), [""; 0]);
    assert_eq!(read(world.far(format!(".Trash-{user}/files/one"))), "1");

    set_mode(&world.far(".Trash"), 0o1777);
    let two = write(&world.far("f/two"), "2");
    world.done(world.engine().trash(vec![two.clone()]).unwrap());
    assert_eq!(read(world.far(format!(".Trash/{user}/files/two"))), "2");
    let info = read(world.far(format!(".Trash/{user}/info/two.trashinfo")));
    assert!(info.contains("\nPath=f/two\n"), "{info}");
    world.done(world.engine().undo().unwrap());
    assert_eq!(read(&two), "2");

    // A link in its place could lead anywhere.
    fs::remove_dir_all(world.far(".Trash")).unwrap();
    symlink(world.path("b"), world.far(".Trash")).unwrap();
    world.done(world.engine().trash(vec![two]).unwrap());
    assert_eq!(names_in(&world.path("b")), [""; 0]);
    assert_eq!(read(world.far(format!(".Trash-{user}/files/two"))), "2");
}

#[test]
fn deleting_does_not_follow_links() {
    let world = World::new();
    world.write("b/precious/file", "precious");
    world.write("a/f/sub/one", "1");
    symlink(world.path("b/precious"), world.path("a/f/link")).unwrap();
    symlink(world.path("b/precious"), world.path("a/top")).unwrap();
    symlink("..", world.path("a/f/sub/up")).unwrap();
    let paths = vec![world.path("a/f"), world.path("a/top")];
    let job = world.done(world.engine().delete_for_good(paths).unwrap());
    assert_eq!((job.kind, job.files.done), (JobKind::Delete, 4));
    assert_eq!(names_in(&world.path("a")), [""; 0]);
    assert_eq!(read(world.path("b/precious/file")), "precious");
    assert_eq!(world.engine().undo_label(), None);
}

#[test]
fn a_folder_that_cannot_be_emptied_keeps_only_what_had_to_stay() {
    if is_root() {
        return;
    }
    let world = World::new();
    world.write("a/f/one", "1");
    world.write("a/f/locked/two", "2");
    world.write("a/f/sub/three", "3");
    set_mode(&world.path("a/f/locked"), 0o500);
    let job = world.wait(
        world
            .engine()
            .delete_for_good(vec![world.path("a/f")])
            .unwrap(),
    );
    set_mode(&world.path("a/f/locked"), 0o700);
    assert_eq!(job.state, JobState::DoneWithFailures);
    assert_eq!(job.failures[0].path, world.path("a/f/locked/two"));
    assert_eq!(job.failed_sources, [world.path("a/f")]);
    assert_eq!(names_in(&world.path("a/f")), ["locked"]);
    world.done(world.engine().retry_failed(job.id).unwrap());
    assert!(!exists(world.path("a/f")));
}

#[test]
fn small_jobs_are_instant() {
    let world = World::new();
    let one = world.write("a/one", "1");
    world.write("a/f/two", "2");
    let started = std::time::Instant::now();
    for number in 0..20 {
        let folder: PathBuf = format!("folder {number}").into();
        world.done(
            world
                .engine()
                .make_folder(&world.path("b"), &folder)
                .unwrap(),
        );
    }
    let job = world.copy(&[one, world.path("a/f")], &world.path("b"));
    assert_eq!(job.state, JobState::Done);
    let took = started.elapsed();
    assert!(took.as_millis() < 2000, "{took:?}");
}
