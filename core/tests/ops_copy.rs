//! Copying: what arrives, what stays, and what a taken name means.

// Many of these tests need a trash or a second disk, which they only have on Linux.
#![cfg_attr(not(target_os = "linux"), allow(dead_code, unused_imports))]

mod ops_common;

use std::ffi::OsStr;
use std::fs;
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::{MetadataExt, symlink};
use std::path::Path;
use std::slice;

use nc_core::ops::{
    Answer, FailureKind, JobState, Manner, NoteKind, PlanState, ProblemKind, Refused, Relation,
    Request, TransferKind,
};
use ops_common::*;
use rustix::fs::{XattrFlags, getxattr, setxattr};

#[test]
fn a_folder_arrives_with_everything_that_belongs_to_it() {
    let world = World::new();
    world.write("a/f/one.txt", "one");
    world.write("a/f/sub/two.txt", "two");
    world.write("a/f/sub/empty", "");
    fs::create_dir(world.path("a/f/nothing")).unwrap();
    symlink("one.txt", world.path("a/f/link")).unwrap();
    symlink("/not/there", world.path("a/f/broken")).unwrap();
    fs::hard_link(world.path("a/f/one.txt"), world.path("a/f/same")).unwrap();
    set_mode(&world.path("a/f/one.txt"), 0o640);
    set_mode(&world.path("a/f/sub/two.txt"), 0o755);
    set_mode(&world.path("a/f/sub"), 0o500);
    for path in ["a/f/one.txt", "a/f/sub/two.txt", "a/f/sub", "a/f"] {
        set_time(&world.path(path), 1_000_000_000);
    }
    let before = everything_in(&world.path("a"));

    let job = world.copy(&[world.path("a/f")], &world.path("b"));
    assert_eq!(job.state, JobState::Done, "{job:#?}");
    assert_eq!(everything_in(&world.path("a")), before);
    let after = everything_in(&world.path("b"));
    for (path, seen) in &before {
        let copy = &after[path];
        if seen.what == "link to /not/there" || seen.what == "link to one.txt" {
            assert_eq!(copy.what, seen.what);
        }
        assert_eq!(copy, seen, "{path:?}");
    }
    assert_eq!(after.len(), before.len());
    assert_eq!((job.files.total, job.files.done), (6, 6));
    assert_eq!((job.bytes.total, job.bytes.done), (9, 9));
    assert_eq!(job.created, [world.path("b/f")]);
    assert!(job.notes.is_empty(), "{:?}", job.notes);
    world.assert_tidy();
    set_mode(&world.path("a/f/sub"), 0o700);
    set_mode(&world.path("b/f/sub"), 0o700);
}

#[test]
fn what_is_read_only_keeps_its_attributes() {
    let world = World::new();
    let file = world.write("a/f/file", "x");
    let folder = world.path("a/f");
    for path in [&file, &folder] {
        if setxattr(path, "user.note", b"kept", XattrFlags::empty()).is_err() {
            return; // Not every file system has attributes.
        }
    }
    set_mode(&file, 0o400);
    set_mode(&folder, 0o500);

    let job = world.copy(slice::from_ref(&folder), &world.path("b"));
    assert_eq!(job.state, JobState::Done, "{job:#?}");
    assert!(job.notes.is_empty(), "{:?}", job.notes);
    for (path, mode) in [("b/f/file", 0o400), ("b/f", 0o500)] {
        let copy = world.path(path);
        let mut value = [0; 16];
        let length = getxattr(&copy, "user.note", &mut value).unwrap();
        assert_eq!(&value[..length], b"kept", "{path}");
        assert_eq!(fs::metadata(&copy).unwrap().mode() & 0o7777, mode, "{path}");
    }
    set_mode(&folder, 0o700);
    set_mode(&world.path("b/f"), 0o700);
}

#[test]
fn a_name_that_is_no_text_arrives_as_it_is() {
    let world = World::new();
    let odd = OsStr::from_bytes(b"bad \xff\xfe name\n.txt");
    let source = world.path("a").join(odd);
    if fs::write(&source, "x").is_err() {
        return; // macOS refuses such names.
    }
    let job = world.copy(&[source], &world.path("b"));
    assert_eq!(job.state, JobState::Done);
    assert_eq!(read(world.path("b").join(odd)), "x");
}

#[test]
fn a_link_is_copied_and_never_followed() {
    let world = World::new();
    world.write("a/secret/file", "far away");
    symlink(world.path("a/secret"), world.path("a/way")).unwrap();
    let job = world.copy(&[world.path("a/way")], &world.path("b"));
    assert_eq!(job.state, JobState::Done);
    assert!(
        fs::symlink_metadata(world.path("b/way"))
            .unwrap()
            .is_symlink()
    );
    assert_eq!(names_in(&world.path("b")), ["way"]);
}

#[test]
fn a_file_with_holes_stays_small() {
    let world = World::new();
    let file = fs::File::create(world.path("a/holes")).unwrap();
    file.set_len(300 << 20).unwrap();
    std::os::unix::fs::FileExt::write_all_at(&file, b"middle", 100 << 20).unwrap();
    drop(file);
    let plan = world.plan(
        TransferKind::Copy,
        &[world.path("a/holes")],
        &world.path("b"),
    );
    let snapshot = world.ready(plan);
    assert_eq!(snapshot.bytes, 300 << 20);
    let job = world.done(world.engine().start(plan).unwrap());
    let copy = fs::metadata(world.path("b/holes")).unwrap();
    assert_eq!(copy.len(), 300 << 20);
    if cfg!(target_os = "linux") {
        assert!(snapshot.bytes_needed < 2 << 20, "{}", snapshot.bytes_needed);
        assert!(copy.blocks() * 512 < 2 << 20, "{}", copy.blocks());
    }
    assert_eq!(job.bytes.done, job.bytes.total);
}

#[test]
fn special_files_are_reported_and_the_rest_is_copied() {
    let world = World::new();
    world.write("a/f/one", "1");
    let made = std::process::Command::new("mkfifo")
        .arg(world.path("a/f/pipe"))
        .status();
    assert!(made.unwrap().success());
    let plan = world.plan(TransferKind::Copy, &[world.path("a/f")], &world.path("b"));
    let problems = world.ready(plan).problems;
    assert_eq!(problems[0].kind, ProblemKind::NotAFile);
    let job = world.wait(world.engine().start(plan).unwrap());
    assert_eq!(job.state, JobState::DoneWithFailures);
    assert_eq!(job.failures[0].path, world.path("a/f/pipe"));
    assert_eq!(job.failures[0].kind, FailureKind::NotPossible);
    assert_eq!(job.failed_sources, [world.path("a/f")]);
    assert_eq!(names_in(&world.path("b/f")), ["one"]);
    assert_eq!((job.files.done, job.files.failed), (1, 1));
}

#[test]
fn one_file_that_cannot_be_read_does_not_stop_the_others() {
    if is_root() {
        return;
    }
    let world = World::new();
    world.write("a/f/1", "1");
    let closed = world.write("a/f/2", "2");
    world.write("a/f/3", "3");
    world.write("a/f/closed/4", "4");
    set_mode(&closed, 0);
    set_mode(&world.path("a/f/closed"), 0);
    let plan = world.plan(TransferKind::Copy, &[world.path("a/f")], &world.path("b"));
    let mut problems = world.ready(plan).problems.to_vec();
    problems.sort_by(|a, b| a.path.cmp(&b.path));
    let problems: Vec<_> = problems.iter().map(|p| (p.kind, p.path.clone())).collect();
    assert_eq!(
        problems,
        [
            (ProblemKind::Unreadable, closed.clone()),
            (ProblemKind::Unreadable, world.path("a/f/closed")),
        ]
    );
    let job = world.wait(world.engine().start(plan).unwrap());
    assert_eq!(job.state, JobState::DoneWithFailures);
    assert_eq!(job.failures.len(), 2, "{:#?}", job.failures);
    assert_eq!(names_in(&world.path("b/f")), ["1", "3"]);
    world.assert_tidy();

    // The second try does only what is missing.
    set_mode(&closed, 0o600);
    set_mode(&world.path("a/f/closed"), 0o700);
    assert!(job.can_retry);
    let again = world.engine().retry_failed(job.id).unwrap();
    let again = world.done(again);
    assert_eq!(again.files.done, 2);
    assert_eq!(names_in(&world.path("b/f")), ["1", "2", "3", "closed"]);
    assert_eq!(read(world.path("b/f/closed/4")), "4");
    assert!(world.engine().retry_failed(job.id).is_none(), "only once");
}

#[test]
fn a_folder_does_not_go_into_itself() {
    let world = World::new();
    world.write("a/f/sub/x", "x");
    let link = world.path("a/other way");
    symlink(world.path("a/f/sub"), &link).unwrap();
    for to in [world.path("a/f"), world.path("a/f/sub"), link] {
        for kind in [TransferKind::Copy, TransferKind::Move] {
            let plan = world.plan(kind, &[world.path("a/f")], &to);
            assert_eq!(world.ready(plan).problems[0].kind, ProblemKind::IntoItself);
            let job = world.wait(world.engine().start(plan).unwrap());
            assert_eq!(job.state, JobState::DoneWithFailures);
            assert_eq!(names_in(&world.path("a/f/sub")), ["x"]);
        }
    }
}

#[test]
fn a_copy_in_the_same_folder_gets_a_free_name() {
    let world = World::new();
    let file = world.write("a/photo.jpg", "x");
    world.write("a/photo (2).jpg", "y");
    let job = world.copy(&[file], &world.path("a"));
    assert_eq!(job.state, JobState::Done);
    assert_eq!(job.created, [world.path("a/photo (3).jpg")]);
    assert_eq!(read(world.path("a/photo (3).jpg")), "x");
    assert_eq!(read(world.path("a/photo (2).jpg")), "y");

    world.write("a/f/x", "x");
    let job = world.copy(&[world.path("a/f")], &world.path("a"));
    assert_eq!(job.created, [world.path("a/f (2)")]);
    assert_eq!(read(world.path("a/f (2)/x")), "x");
}

#[test]
fn two_sources_of_one_name_both_arrive() {
    let world = World::new();
    let one = world.write("a/1/x.txt", "1");
    let two = world.write("a/2/x.txt", "2");
    let plan = world.plan(TransferKind::Copy, &[one, two], &world.path("b"));
    assert_eq!(world.ready(plan).problems[0].kind, ProblemKind::SameName);
    world.done(world.engine().start(plan).unwrap());
    assert_eq!(read(world.path("b/x.txt")), "1");
    assert_eq!(read(world.path("b/x (2).txt")), "2");
}

/// Sources and targets for every kind of conflict.
fn conflicts(world: &World) -> std::path::PathBuf {
    for (path, text, time) in [
        ("a/f/same", "12345", 1000),
        ("a/f/newer", "new", 3000),
        ("a/f/older", "old", 1000),
        ("a/f/size", "longer", 1000),
        ("b/f/same", "12345", 1000),
        ("b/f/newer", "NEW", 2000),
        ("b/f/older", "OLD", 2000),
        ("b/f/size", "short", 1000),
        ("b/f/other", "not in the source", 1000),
        ("b/f/sub/deep", "also not", 1000),
        ("a/f/sub/x", "x", 1000),
        ("a/f/folder/x", "x", 1000),
        ("b/f/folder", "a file", 1000),
        ("a/f/file", "a file", 1000),
        ("b/f/file/x", "x", 1000),
    ] {
        set_time(&world.write(path, text), time);
    }
    world.path("a/f")
}

#[test]
fn all_conflicts_are_known_before_the_start() {
    let world = World::new();
    let source = conflicts(&world);
    let plan = world.plan(TransferKind::Copy, &[source], &world.path("b"));
    let snapshot = world.ready(plan);
    let mut found: Vec<_> = snapshot
        .conflicts
        .iter()
        .map(|c| {
            let name = c.conflict.target.strip_prefix(world.path("b")).unwrap();
            (
                name.to_str().unwrap().to_owned(),
                c.conflict.relation,
                c.answer,
            )
        })
        .collect();
    found.sort_by(|a, b| a.0.cmp(&b.0));
    let expected = [
        ("f", Relation::BothFolders, Some(Answer::Merge)),
        ("f/file", Relation::FileOverFolder, None),
        ("f/folder", Relation::FolderOverFile, None),
        ("f/newer", Relation::SourceNewer, None),
        ("f/older", Relation::SourceOlder, None),
        ("f/same", Relation::Identical, Some(Answer::Skip)),
        ("f/size", Relation::DifferentSameTime, None),
        ("f/sub", Relation::BothFolders, Some(Answer::Merge)),
    ];
    let expected = expected.map(|(name, relation, answer)| (name.to_owned(), relation, answer));
    assert_eq!(found, expected);
    assert_eq!(snapshot.files, 7);
    assert_eq!(snapshot.files_to_do, 6);

    // Counted a moment later.
    let started = std::time::Instant::now();
    let vanishing = loop {
        let snapshot = world.engine().plan_snapshot(plan).unwrap();
        let counts: Vec<_> = snapshot
            .conflicts
            .iter()
            .filter_map(|c| c.vanishing)
            .collect();
        if counts.len() == 2 {
            break counts;
        }
        assert!(started.elapsed().as_secs() < 20);
    };
    // "other", "sub/deep" and "file/x"; in "sub" only "deep".
    assert_eq!(vanishing.iter().max(), Some(&3));
    assert_eq!(vanishing.iter().min(), Some(&1));
}

#[cfg(target_os = "linux")]
#[test]
fn every_answer_does_what_it_says_and_nothing_is_lost() {
    let world = World::new();
    let source = conflicts(&world);
    let plan = world.plan(TransferKind::Copy, &[source], &world.path("b"));
    world.ready(plan);
    let engine = world.engine();
    assert_eq!(engine.answer_all_conflicts(plan, 0, Answer::Replace), 6);
    assert_eq!(
        engine.answer_relation(plan, 0, Relation::SourceOlder, Answer::Skip),
        1
    );
    assert_eq!(
        engine.answer_relation(plan, 0, Relation::DifferentSameTime, Answer::KeepBoth),
        1
    );
    assert_eq!(
        engine.answer_relation(plan, 0, Relation::Identical, Answer::Merge),
        0
    );
    let job = world.done(engine.start(plan).unwrap());
    let there = world.path("b/f");
    assert_eq!(read(there.join("newer")), "new");
    assert_eq!(read(there.join("older")), "OLD");
    assert_eq!(read(there.join("size")), "short");
    assert_eq!(read(there.join("size (2)")), "longer");
    assert_eq!(read(there.join("other")), "not in the source");
    assert_eq!(read(there.join("sub/deep")), "also not");
    assert_eq!(read(there.join("sub/x")), "x");
    assert_eq!(read(there.join("folder/x")), "x");
    assert_eq!(read(there.join("file")), "a file");
    assert_eq!(world.trash(), ["file", "folder", "newer", "same"]);
    assert_eq!(read(world.path("data/Trash/files/newer")), "NEW");
    assert_eq!(read(world.path("data/Trash/files/file/x")), "x");
    assert_eq!((job.files.done, job.files.skipped), (6, 1));
    world.assert_tidy();

    world.done(world.engine().undo().unwrap());
    assert_eq!(read(there.join("newer")), "NEW");
    assert_eq!(read(there.join("file/x")), "x");
    assert_eq!(read(there.join("folder")), "a file");
    assert!(!exists(there.join("size (2)")) && !exists(there.join("sub/x")));
}

#[cfg(target_os = "linux")]
#[test]
fn a_whole_folder_can_be_replaced() {
    let world = World::new();
    world.write("a/f/new", "new");
    world.write("a/f/sub/both", "new");
    world.write("b/f/old", "old");
    world.write("b/f/sub/both", "old");
    let plan = world.plan(TransferKind::Copy, &[world.path("a/f")], &world.path("b"));
    let snapshot = world.ready(plan);
    let top = snapshot
        .conflicts
        .iter()
        .position(|c| c.conflict.target == world.path("b/f"))
        .unwrap();
    assert!(
        !world
            .engine()
            .answer_conflict(plan, 0, top, Answer::Replace)
    );
    assert!(
        world
            .engine()
            .answer_conflict(plan, 0, top, Answer::ReplaceWhole)
    );
    let job = world.done(world.engine().start(plan).unwrap());
    assert_eq!(job.files.done, 2);
    assert_eq!(names_in(&world.path("b/f")), ["new", "sub"]);
    assert_eq!(read(world.path("b/f/sub/both")), "new");
    assert_eq!(read(world.path("data/Trash/files/f/old")), "old");
    world.assert_tidy();
    world.done(world.engine().undo().unwrap());
    assert_eq!(names_in(&world.path("b/f")), ["old", "sub"]);
    assert_eq!(read(world.path("b/f/sub/both")), "old");
    world.done(world.engine().redo().unwrap());
    assert_eq!(names_in(&world.path("b/f")), ["new", "sub"]);
}

#[test]
fn a_question_that_nobody_answered_is_asked_while_everything_else_goes_on() {
    let world = World::new();
    let source = conflicts(&world);
    let plan = world.plan(TransferKind::Copy, &[source], &world.path("b"));
    world.ready(plan);
    let engine = world.engine();
    engine.answer_all_conflicts(plan, 0, Answer::Skip);
    // The folder itself was skipped as well: nothing is left to do.
    let snapshot = engine.plan_snapshot(plan).unwrap();
    assert_eq!((snapshot.files_to_do, snapshot.bytes_to_do), (0, 0));
    engine.answer_relation(plan, 0, Relation::BothFolders, Answer::Merge);
    let job = world.done(engine.start(plan).unwrap());
    assert_eq!((job.files.done, job.files.skipped), (1, 6));

    let plan = world.plan(TransferKind::Copy, &[world.path("a/f")], &world.path("b"));
    let job = world.wait(world.engine().start(plan).unwrap());
    assert_eq!(job.state, JobState::NeedsAnswer);
    assert_eq!(job.questions.len(), 5, "{:#?}", job.questions);
    assert!(
        world
            .engine()
            .answer(job.id, job.questions[0].id, Answer::KeepBoth)
    );
    assert!(
        !world
            .engine()
            .answer(job.id, job.questions[0].id, Answer::Skip)
    );
    assert_eq!(world.engine().answer_all(job.id, Answer::Skip), 4);
    let job = world.done(job.id);
    assert_eq!((job.files.done, job.files.skipped), (1, 6));
    world.assert_tidy();
}

#[test]
fn a_name_taken_after_the_plan_is_never_overwritten() {
    let world = World::new();
    world.write("a/f/one", "from a");
    world.write("a/f/two", "from a");
    let plan = world.plan(TransferKind::Copy, &[world.path("a/f")], &world.path("b"));
    assert!(world.ready(plan).conflicts.is_empty());
    set_time(&world.write("b/f/one", "in the way"), 1000);
    let job = world.wait(world.engine().start(plan).unwrap());
    assert_eq!(job.state, JobState::NeedsAnswer);
    assert_eq!(read(world.path("b/f/two")), "from a");
    assert_eq!(read(world.path("b/f/one")), "in the way");
    assert_eq!(job.questions[0].conflict.relation, Relation::SourceNewer);
    world.engine().answer_all(job.id, Answer::KeepBoth);
    world.done(job.id);
    assert_eq!(read(world.path("b/f/one")), "in the way");
    assert_eq!(read(world.path("b/f/one (2)")), "from a");
    world.assert_tidy();
}

#[test]
fn a_cancelled_question_leaves_nothing_unfinished() {
    let world = World::new();
    world.write("a/one", "from a");
    let plan = world.plan(TransferKind::Copy, &[world.path("a/one")], &world.path("b"));
    world.ready(plan);
    world.write("b/one", "in the way!");
    let job = world.wait(world.engine().start(plan).unwrap());
    assert_eq!(job.state, JobState::NeedsAnswer);
    world.engine().cancel(job.id);
    let job = world.wait_until(job.id, |job| job.state.is_finished());
    assert_eq!(job.state, JobState::Cancelled);
    assert_eq!(read(world.path("b/one")), "in the way!");
    world.assert_tidy();
}

#[test]
fn changing_the_destination_or_the_name_does_not_count_again() {
    let world = World::new();
    let one = world.write("a/one", "1");
    world.write("b/one", "other");
    let plan = world.plan(TransferKind::Copy, &[one], &world.path("b"));
    assert_eq!(world.ready(plan).conflicts.len(), 1);
    let engine = world.engine();
    engine.set_new_name(plan, Some("two".into())).unwrap();
    let snapshot = world.ready(plan);
    assert!(snapshot.conflicts.is_empty());
    assert_eq!(snapshot.files, 1);

    engine
        .set_destination(plan, &world.path("not there"))
        .unwrap();
    let snapshot = world.ready(plan);
    assert!(matches!(snapshot.state, PlanState::Failed(ref f) if f.kind == FailureKind::Missing));
    assert!(engine.set_destination(plan, Path::new("relative")).is_err());
    engine.set_destination(plan, &world.path("b")).unwrap();
    assert_eq!(world.ready(plan).state, PlanState::Ready);
    let job = world.done(engine.start(plan).unwrap());
    assert_eq!(job.created, [world.path("b/two")]);
    assert_eq!(read(world.path("b/two")), "1");
    assert!(engine.plan_snapshot(plan).is_none());
    assert!(engine.start(plan).is_none());
}

#[test]
fn contents_are_compared_when_somebody_asks() {
    use nc_core::ops::Contents;
    let world = World::new();
    let big = "x".repeat(3 << 20);
    set_time(&world.write("a/f/one", &big), 1);
    set_time(&world.write("b/f/one", &big), 2);
    set_time(&world.write("a/f/two", "abc"), 1);
    set_time(&world.write("b/f/two", "abd"), 1);
    let plan = world.plan(TransferKind::Copy, &[world.path("a/f")], &world.path("b"));
    let snapshot = world.ready(plan);
    let find = |name: &str| {
        let target = world.path("b/f").join(name);
        let place = |c: &nc_core::ops::ConflictState| c.conflict.target == target;
        snapshot.conflicts.iter().position(place).unwrap()
    };
    let (one, two) = (find("one"), find("two"));
    // Same size and time: nobody would know without reading.
    assert_eq!(
        snapshot.conflicts[two].conflict.relation,
        Relation::Identical
    );
    assert!(world.engine().compare_contents(plan, 0, one));
    assert!(world.engine().compare_contents(plan, 0, two));
    let started = std::time::Instant::now();
    loop {
        let now = world.engine().plan_snapshot(plan).unwrap();
        let (one, two) = (now.conflicts[one].contents, now.conflicts[two].contents);
        if one != Contents::Comparing && two != Contents::Comparing {
            assert_eq!((one, two), (Contents::Same, Contents::Different));
            break;
        }
        assert!(started.elapsed().as_secs() < 20);
    }
}

#[test]
fn bad_requests_are_refused_at_once() {
    let world = World::new();
    let file = world.write("a/x", "x");
    let request = |sources: &[&Path], to: &Path, name: Option<&str>| Request {
        kind: TransferKind::Copy,
        sources: sources.iter().map(|&path| path.to_owned()).collect(),
        destination: to.to_owned(),
        new_name: name.map(Into::into),
        manner: Manner::default(),
    };
    let engine = world.engine();
    let (b, empty) = (world.path("b"), Path::new(""));
    let relative = Path::new("x");
    let up = world.path("a/../a/x");
    for (request, why) in [
        (request(&[], &b, None), Refused::Nothing),
        (request(&[empty], &b, None), Refused::BadPath(empty.into())),
        (
            request(&[relative], &b, None),
            Refused::BadPath(relative.into()),
        ),
        (request(&[&up], &b, None), Refused::BadPath(up.clone())),
        (
            request(&[&file], empty, None),
            Refused::BadPath(empty.into()),
        ),
        (request(&[&file], &b, Some("")), Refused::BadName("".into())),
        (
            request(&[&file], &b, Some("a/b")),
            Refused::BadName("a/b".into()),
        ),
        (
            request(&[&file], &b, Some("..")),
            Refused::BadName("..".into()),
        ),
        (
            request(&[&file, &file], &b, Some("n")),
            Refused::OneNameForMany,
        ),
    ] {
        assert_eq!(engine.plan(request).unwrap_err(), why);
    }
    assert_eq!(engine.trash(vec![]), Err(Refused::Nothing));
    assert!(names_in(&b).is_empty());
}

#[test]
fn a_source_that_is_gone_is_a_failure_and_no_disaster() {
    let world = World::new();
    let one = world.write("a/one", "1");
    let two = world.write("a/two", "2");
    let plan = world.plan(TransferKind::Copy, &[one.clone(), two], &world.path("b"));
    world.ready(plan);
    fs::remove_file(&one).unwrap();
    let job = world.wait(world.engine().start(plan).unwrap());
    assert_eq!(job.state, JobState::DoneWithFailures);
    assert_eq!(job.failures[0].kind, FailureKind::Missing);
    assert_eq!(job.failed_sources, [one]);
    assert_eq!(names_in(&world.path("b")), ["two"]);
}

#[test]
fn a_disk_that_cannot_store_a_name_or_a_size_says_so_before() {
    let mut world = World::new();
    let to = world.path("b");
    world.restart_with(move |path, volume| {
        if path == to {
            volume.names = nc_core::ops::NameRules::Windows;
            volume.ignores_case = true;
            volume.largest_file = Some(4);
        }
    });
    world.write("a/f/a:b", "1");
    world.write("a/f/large", "12345");
    world.write("a/f/Same", "1");
    world.write("a/f/fine", "1");
    let plan = world.plan(TransferKind::Copy, &[world.path("a/f")], &world.path("b"));
    let problems = world.ready(plan).problems;
    let kind_of = |name: &str| {
        let path = world.path("a/f").join(name);
        problems.iter().find(|p| p.path == path).map(|p| p.kind)
    };
    assert_eq!(kind_of("a:b"), Some(ProblemKind::NameNotPossible));
    assert_eq!(kind_of("large"), Some(ProblemKind::TooLarge));
    assert_eq!(kind_of("fine"), None);
    let job = world.wait(world.engine().start(plan).unwrap());
    assert_eq!(job.failures.len(), 2);
    assert_eq!(names_in(&world.path("b/f")), ["Same", "fine"]);

    // Two names that differ only in their capital letters are one name there.
    let sources = [world.write("a/1/x", "1"), world.write("a/2/X", "2")];
    let plan = world.plan(TransferKind::Copy, &sources, &world.path("b"));
    assert_eq!(world.ready(plan).problems[0].kind, ProblemKind::SameName);
}

#[cfg(target_os = "linux")]
#[test]
fn a_source_that_changes_while_it_is_copied_is_noted() {
    let world = World::with_two_disks();
    let source = world.path("a/growing");
    fs::write(&source, vec![1; 200 << 20]).unwrap();
    let plan = world.plan(TransferKind::Copy, slice::from_ref(&source), &world.far(""));
    let job = world.engine().start(plan).unwrap();
    world.wait_until(job, |job| job.bytes.done > 0 || job.state.is_finished());
    set_time(&source, 5);
    let job = world.done(job);
    assert_eq!(job.notes[0].kind, NoteKind::ChangedMeanwhile);
}

#[test]
fn copies_that_the_disk_has_lost_in_a_power_cut_are_made_again() {
    let mut world = World::with_some_trash();
    world.write("a/f/a", "new");
    for name in ["b", "c", "d"] {
        world.write(Path::new("a/f").join(name), "good");
    }
    world.write("b/f/a", "old");
    let job = world.copy(&[world.path("a/f")], &world.path("b"));
    assert_eq!(job.state, JobState::NeedsAnswer);
    // One file has its name, size and time, but not what was in it. Another one is empty.
    let lost = world.path("b/f/b");
    let time = fs::metadata(&lost).unwrap().modified().unwrap();
    fs::write(&lost, "\0\0\0\0").unwrap();
    let file = fs::File::options().write(true).open(&lost).unwrap();
    file.set_modified(time).unwrap();
    drop(file);
    fs::write(world.path("b/f/c"), "").unwrap();
    world.restart_computer();
    let interrupted = world.engine().interrupted();
    world.engine().resume(interrupted[0].id);
    world.wait_until(interrupted[0].id, |job| job.state == JobState::NeedsAnswer);
    // "a" was never answered. Where the numbers of files prove nothing, "c" could be somebody else's.
    world
        .engine()
        .answer_all(interrupted[0].id, Answer::Replace);
    world.done(interrupted[0].id);
    for name in ["b", "c", "d"] {
        assert_eq!(read(world.path("b/f").join(name)), "good", "{name}");
    }
    assert_eq!(read(world.path("b/f/a")), "new");
    assert_eq!(names_in(&world.path("b/f")), ["a", "b", "c", "d"]);
    world.assert_tidy();
}
