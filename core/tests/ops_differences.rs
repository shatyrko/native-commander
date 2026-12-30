//! Comparing two folders, and making them alike.

#![allow(clippy::unwrap_used)]
// Many of these tests need a trash, which they only have on Linux.
#![cfg_attr(not(target_os = "linux"), allow(dead_code, unused_imports))]

mod ops_common;

use std::fs;
use std::os::unix::fs::{PermissionsExt, symlink};
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant, SystemTime};

use nc_core::ops::{
    Answer, Check, Comparing, Course, Difference, Differences, Hand, Hopeless, JobState, Overview,
    Refused, Relation, Wish,
};
use ops_common::*;

/// Sets the time of a change, in minutes before a fixed moment.
fn aged(path: &Path, minutes: u64) {
    let moment = SystemTime::UNIX_EPOCH + Duration::from_secs(1_700_000_000 - minutes * 60);
    fs::File::open(path).unwrap().set_modified(moment).unwrap();
}

/// Everything in a folder, without the times of the folders: those that got something new have a new one.
fn contents(folder: &Path) -> Vec<(PathBuf, String)> {
    let all = everything_in(folder).into_iter();
    all.map(|(path, seen)| {
        let time = (seen.what != "folder").then_some(seen.modified);
        (path, format!("{} {:?}", seen.what, time))
    })
    .collect()
}

fn compared(world: &World, comparing: Comparing) -> Differences {
    let differences = Differences::start(&world.path("l"), &world.path("r"), comparing).unwrap();
    finished(&differences);
    differences
}

fn finished(differences: &Differences) -> Overview {
    let started = Instant::now();
    loop {
        let overview = differences.overview();
        if !overview.is_running {
            return overview;
        }
        assert!(started.elapsed() < Duration::from_secs(20), "never ready");
        std::thread::sleep(Duration::from_millis(1));
    }
}

/// What is different, by path, without what is the same.
fn lines(differences: &Differences) -> Vec<(String, Difference, Wish)> {
    differences.show(!(1 << Difference::Same as u32));
    let lines = differences.lines(0, usize::MAX);
    assert_eq!(lines.len(), differences.count());
    let shown = lines.into_iter();
    shown
        .map(|line| {
            let below = line.below.to_str().unwrap().to_owned();
            (below, line.difference, line.wish)
        })
        .collect()
}

fn wishes(differences: &Differences) -> Vec<(String, Wish)> {
    let lines = lines(differences).into_iter();
    lines.map(|(below, _, wish)| (below, wish)).collect()
}

/// One of each kind.
fn filled() -> World {
    let world = World::with_some_trash();
    for (path, text, minutes) in [
        ("l/same", "same", 5),
        ("r/same", "same", 5),
        ("l/new-left", "left", 1),
        ("r/new-left", "old", 9),
        ("l/new-right", "old", 9),
        ("r/new-right", "right", 1),
        ("l/unclear", "a", 5),
        ("r/unclear", "bb", 5),
        ("l/sub/deep/only-left", "1", 5),
        ("r/sub/deep/only-right", "22", 5),
        ("l/whole/a", "a", 5),
        ("l/whole/b/c", "c", 5),
        ("r/extra/x", "x", 5),
        ("l/kind", "file", 5),
        ("r/kind/file", "folder", 5),
    ] {
        aged(&world.write(path, text), minutes);
    }
    world
}

#[test]
fn every_kind_of_difference_is_found() {
    let world = filled();
    let differences = compared(&world, Comparing::default());
    use Difference as D;
    let expected = [
        ("new-left", D::LeftNewer, Wish::ToRight),
        ("new-right", D::RightNewer, Wish::Nothing),
        ("unclear", D::Different, Wish::Nothing),
        // Folders come after the files, and what is a folder on one side counts as one.
        ("extra", D::OnlyRight, Wish::Nothing),
        ("kind", D::Kinds, Wish::Nothing),
        ("whole", D::OnlyLeft, Wish::ToRight),
        ("sub/deep/only-left", D::OnlyLeft, Wish::ToRight),
        ("sub/deep/only-right", D::OnlyRight, Wish::Nothing),
    ];
    let expected = expected.map(|(below, difference, wish)| (below.to_owned(), difference, wish));
    assert_eq!(lines(&differences), expected);

    let overview = differences.overview();
    assert_eq!(overview.differences, [1, 2, 2, 1, 1, 1, 1, 0]);
    let to_right = overview.wishes[Wish::ToRight as usize];
    assert_eq!((to_right.lines, to_right.files, to_right.bytes), (3, 4, 7));
    assert_eq!(overview.files, [8, 7]);
    let whole = &differences.lines(5, 1)[0];
    assert_eq!(whole.left.unwrap().files, 2);
    assert_eq!(whole.right, None);

    // Only some of them, and in the same order.
    differences.show(1 << D::OnlyLeft as u32);
    let shown = differences.lines(0, 9);
    let shown: Vec<_> = shown
        .iter()
        .map(|line| line.below.to_str().unwrap())
        .collect();
    assert_eq!(shown, ["whole", "sub/deep/only-left"]);
}

#[test]
fn wishes_follow_the_course() {
    let world = filled();
    let differences = compared(&world, Comparing::default());
    let wished = |course, mirror| {
        differences.arrange(course, mirror);
        let all = wishes(&differences).into_iter();
        all.filter(|(_, wish)| *wish != Wish::Nothing)
            .collect::<Vec<_>>()
    };
    let named = |wishes: &[(&str, Wish)]| -> Vec<(String, Wish)> {
        let all = wishes.iter();
        all.map(|&(below, wish)| (below.to_owned(), wish)).collect()
    };
    let (right, left) = (Wish::ToRight, Wish::ToLeft);
    assert_eq!(
        wished(Course::BothWays, true),
        named(&[
            ("new-left", right),
            ("new-right", left),
            ("extra", left),
            ("whole", right),
            ("sub/deep/only-left", right),
            ("sub/deep/only-right", left),
        ])
    );
    assert_eq!(
        wished(Course::ToLeft, false),
        named(&[
            ("new-right", left),
            ("extra", left),
            ("sub/deep/only-right", left)
        ])
    );
    assert_eq!(
        wished(Course::ToRight, true),
        named(&[
            ("new-left", right),
            ("new-right", right),
            ("unclear", right),
            ("extra", Wish::DeleteRight),
            ("kind", right),
            ("whole", right),
            ("sub/deep/only-left", right),
            ("sub/deep/only-right", Wish::DeleteRight),
        ])
    );
    // A newer file would be lost.
    assert_eq!(differences.overview().newer_lost, 1);

    // By hand, only what is possible.
    differences.arrange(Course::ToRight, false);
    assert_eq!(differences.wish(&[0, 3, 5], Wish::ToLeft), 2);
    let now = wishes(&differences);
    assert_eq!((now[0].1, now[3].1, now[5].1), (left, left, right));
    let around: Vec<_> = (0..4).map(|_| differences.wish_next(5).unwrap()).collect();
    let expected = [Wish::DeleteLeft, Wish::Nothing, right, Wish::DeleteLeft];
    assert_eq!(around, expected);
}

/// A comparison follows links to its folders, and macOS has one on the way to its temporary files.
fn real(world: &World, path: &str) -> PathBuf {
    world.path("").canonicalize().unwrap().join(path)
}

#[test]
fn both_sides_are_alike_after_a_mirror() {
    let world = filled();
    let before = contents(&world.path("l"));
    let differences = compared(&world, Comparing::default());
    differences.arrange(Course::ToRight, true);
    let engine = world.engine();
    let plan = engine
        .plan_differences(&differences, Hand::Right, Check::Always)
        .unwrap();
    let ready = world.ready(plan);
    let unanswered = ready.conflicts.iter().filter(|it| it.answer.is_none());
    assert_eq!(unanswered.count(), 0);
    assert_eq!(
        world.wait(engine.start(plan).unwrap()).state,
        JobState::Done
    );
    let unwanted = differences.unwanted(Hand::Right);
    assert_eq!(
        unwanted,
        [
            real(&world, "r/extra"),
            real(&world, "r/sub/deep/only-right")
        ]
    );
    assert_eq!(
        world.wait(engine.trash(unwanted).unwrap()).state,
        JobState::Done
    );
    assert_eq!(contents(&world.path("r")), before);
    assert_eq!(contents(&world.path("l")), before);

    let again = compared(&world, Comparing::default());
    assert_eq!(lines(&again), []);
    let nothing = engine.plan_differences(&again, Hand::Right, Check::Never);
    assert_eq!(nothing, Err(Refused::Nothing));
    world.assert_tidy();
}

#[test]
fn one_copy_goes_each_way() {
    let world = filled();
    let differences = compared(&world, Comparing::default());
    differences.arrange(Course::BothWays, false);
    let engine = world.engine();
    for hand in [Hand::Right, Hand::Left] {
        let plan = engine
            .plan_differences(&differences, hand, Check::Never)
            .unwrap();
        world.ready(plan);
        assert_eq!(
            world.wait(engine.start(plan).unwrap()).state,
            JobState::Done
        );
    }
    let again = compared(&world, Comparing::default());
    let left: Vec<_> = lines(&again).into_iter().map(|line| line.0).collect();
    assert_eq!(left, ["unclear", "kind"]);
    assert_eq!(read(world.path("l/new-right")), "right");
    assert_eq!(read(world.path("r/new-left")), "left");
}

#[test]
fn what_has_changed_since_then_is_a_question() {
    let world = filled();
    let differences = compared(&world, Comparing::default());
    differences.arrange(Course::ToRight, true);
    // Somebody works on the right side meanwhile.
    world.write("r/new-left", "somebody has written this");
    world.write("r/whole", "and this is new");
    let engine = world.engine();
    let plan = engine
        .plan_differences(&differences, Hand::Right, Check::Never)
        .unwrap();
    let ready = world.ready(plan);
    let open: Vec<_> = ready
        .conflicts
        .iter()
        .filter(|it| it.answer.is_none())
        .map(|it| it.conflict.target.clone())
        .collect();
    assert_eq!(open, [real(&world, "r/new-left"), real(&world, "r/whole")]);
    let agreed = ready.conflicts.iter().filter(|it| it.answer.is_some());
    for conflict in agreed {
        assert_eq!(conflict.answer, Some(Answer::Replace));
        assert_ne!(conflict.conflict.relation, Relation::BothFolders);
    }
}

#[test]
fn contents_decide_if_somebody_wants_that() {
    let world = World::with_some_trash();
    let large = "x".repeat(3 << 20);
    for (path, text, minutes) in [
        ("l/other-time", large.as_str(), 1),
        ("r/other-time", large.as_str(), 9),
        ("l/same-look", "abc", 5),
        ("r/same-look", "abd", 5),
        ("l/empty", "", 1),
        ("r/empty", "", 9),
        ("l/size", "a", 1),
        ("r/size", "aa", 9),
    ] {
        aged(&world.write(path, text), minutes);
    }
    let names = |differences: &Differences| -> Vec<(String, Difference)> {
        let all = lines(differences).into_iter();
        all.map(|(below, difference, _)| (below, difference))
            .collect()
    };
    let (newer, different) = (Difference::LeftNewer, Difference::Different);
    let quick = compared(&world, Comparing::default());
    let expected = [("empty", newer), ("other-time", newer), ("size", newer)];
    assert_eq!(
        names(&quick),
        expected.map(|(name, it)| (name.to_owned(), it))
    );

    let exact = compared(
        &world,
        Comparing {
            contents: true,
            ..Comparing::default()
        },
    );
    let expected = [("same-look", different), ("size", newer)];
    assert_eq!(
        names(&exact),
        expected.map(|(name, it)| (name.to_owned(), it))
    );
    let overview = exact.overview();
    let bytes = large.len() as u64 + 3;
    assert_eq!(overview.contents, (bytes, bytes));
}

#[test]
fn what_is_left_out_stays_where_it_is() {
    let world = World::with_some_trash();
    world.write("l/a", "a");
    world.write("l/new/.hidden", "h");
    world.write("l/new/seen", "s");
    world.write("r/.secret", "s");
    world.write("r/old/.hidden", "h");
    world.write("r/old/seen", "s");
    world.write("r/plain/seen", "s");
    let comparing = Comparing {
        contents: false,
        without: ".*".to_owned(),
    };
    let differences = compared(&world, comparing);
    differences.arrange(Course::ToRight, true);
    // Nobody has seen what else is in `old`.
    let expected = [
        ("a", Wish::ToRight),
        ("new", Wish::ToRight),
        ("old", Wish::Nothing),
        ("plain", Wish::DeleteRight),
    ];
    let expected = expected.map(|(name, wish)| (name.to_owned(), wish));
    assert_eq!(wishes(&differences), expected);
    let engine = world.engine();
    let plan = engine
        .plan_differences(&differences, Hand::Right, Check::Never)
        .unwrap();
    world.ready(plan);
    world.wait(engine.start(plan).unwrap());
    assert!(exists(world.path("r/new/seen")) && !exists(world.path("r/new/.hidden")));
}

#[test]
fn a_folder_that_cannot_be_read_is_never_empty() {
    let world = World::with_some_trash();
    world.write("l/closed/a", "a");
    world.write("r/closed/a", "a");
    world.write("r/closed/b", "b");
    let closed = world.path("l/closed");
    fs::set_permissions(&closed, fs::Permissions::from_mode(0o000)).unwrap();
    let is_root = fs::read_dir(&closed).is_ok();
    let differences = compared(&world, Comparing::default());
    differences.arrange(Course::ToRight, true);
    let found = lines(&differences);
    fs::set_permissions(&closed, fs::Permissions::from_mode(0o755)).unwrap();
    if is_root {
        return;
    }
    let expected = ("closed".to_owned(), Difference::Unreadable, Wish::Nothing);
    assert_eq!(found, [expected]);
    assert_eq!(differences.wish(&[0], Wish::DeleteRight), 0);
}

#[test]
fn links_are_compared_by_where_they_lead() {
    let world = World::with_some_trash();
    fs::create_dir_all(world.path("l")).unwrap();
    fs::create_dir_all(world.path("r")).unwrap();
    for (name, left, right) in [("same", "a", "a"), ("other", "a", "b")] {
        symlink(left, world.path("l").join(name)).unwrap();
        symlink(right, world.path("r").join(name)).unwrap();
    }
    symlink("/", world.path("l/world")).unwrap();
    let differences = compared(&world, Comparing::default());
    let names: Vec<_> = lines(&differences).into_iter().map(|it| it.0).collect();
    assert_eq!(names, ["other", "world"]);
}

#[test]
fn some_folders_cannot_be_compared() {
    let world = World::with_some_trash();
    world.write("l/in/a", "a");
    symlink(world.path("l"), world.path("link")).unwrap();
    let start = |left: &str, right: &str| {
        let (left, right) = (world.path(left), world.path(right));
        Differences::start(&left, &right, Comparing::default()).err()
    };
    assert_eq!(start("l", "l"), Some(Hopeless::SameFolder));
    assert_eq!(start("l", "link"), Some(Hopeless::SameFolder));
    assert_eq!(start("l", "l/in"), Some(Hopeless::OneInTheOther));
    assert_eq!(start("l/in", "link"), Some(Hopeless::OneInTheOther));
    for (left, right) in [("l", "missing"), ("l/in/a", "l")] {
        assert!(matches!(start(left, right), Some(Hopeless::Unreadable(..))));
    }
}

#[test]
fn stopping_does_not_wait_for_the_end() {
    let world = World::with_some_trash();
    for number in 0..3000 {
        world.write(format!("l/{number}"), "");
        world.write(format!("r/{number}"), "");
    }
    let started = Instant::now();
    for _ in 0..20 {
        let (left, right) = (world.path("l"), world.path("r"));
        drop(Differences::start(&left, &right, Comparing::default()).unwrap());
    }
    assert!(started.elapsed() < Duration::from_secs(5));
}
