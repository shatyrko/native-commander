//! Who may do what with files and folders.

#![allow(clippy::unwrap_used)]

mod ops_common;

use std::fs;
use std::os::unix::fs::{PermissionsExt, symlink};
use std::path::{Path, PathBuf};

use nc_core::ops::{
    Engine, FailureKind, JobKind, JobSnapshot, JobState, ModeChange, ModeSummary, Refused,
    summary_of_modes,
};
use ops_common::*;

fn mode(path: impl AsRef<Path>) -> u32 {
    fs::symlink_metadata(path).unwrap().permissions().mode() & 0o7777
}

/// Makes files and folders with these permissions. A name with `/` at its end is a folder.
fn make(world: &World, all: &[(&str, u32)]) {
    for (name, _) in all {
        match name.strip_suffix('/') {
            Some(folder) => fs::create_dir_all(world.path(folder)).unwrap(),
            None => drop(world.write(name, name)),
        }
    }
    // What is in a folder comes first: afterwards it may be locked.
    for (name, mode) in all.iter().rev() {
        set_mode(&world.path(name), *mode);
    }
}

/// The permissions that these things have now. Opens locked folders for the look.
fn modes(world: &World, names: &[&str]) -> Vec<(String, u32)> {
    let all = everything_in(&world.path("a"));
    names
        .iter()
        .map(|name| {
            let path = name.trim_start_matches("a/").trim_end_matches('/');
            ((*name).to_owned(), all[Path::new(path)].mode)
        })
        .collect()
}

fn assert_modes(world: &World, wanted: &[(&str, u32)]) {
    let names: Vec<&str> = wanted.iter().map(|(name, _)| *name).collect();
    for ((name, now), (_, wanted)) in modes(world, &names).iter().zip(wanted) {
        assert_eq!(now, wanted, "{name}: {now:o} and not {wanted:o}");
    }
}

fn give(bits: u32) -> ModeChange {
    ModeChange {
        give: bits,
        ..ModeChange::default()
    }
}

fn take(bits: u32) -> ModeChange {
    ModeChange {
        take: bits,
        ..ModeChange::default()
    }
}

fn inside(change: ModeChange) -> ModeChange {
    ModeChange {
        inside: true,
        ..change
    }
}

fn change(world: &World, names: &[&str], change: ModeChange) -> JobSnapshot {
    let paths = names.iter().map(|name| world.path(name)).collect();
    world.done(world.engine().change_mode(paths, change).unwrap())
}

fn undo(engine: &Engine) -> nc_core::ops::JobId {
    engine.undo().unwrap()
}

#[test]
fn bits_are_given_and_taken_and_the_others_stay() {
    let world = World::new();
    let before = [("a/one", 0o644), ("a/two", 0o4700), ("a/f/", 0o755)];
    make(&world, &before);
    let both = ModeChange {
        give: 0o020,
        take: 0o005,
        inside: false,
    };
    let job = change(&world, &["a/one", "a/two", "a/f"], both);
    assert_eq!((job.kind, job.files.done), (JobKind::Mode, 3));
    let after = [("a/one", 0o660), ("a/two", 0o4720), ("a/f/", 0o770)];
    assert_modes(&world, &after);

    world.done(undo(world.engine()));
    assert_modes(&world, &before);
    world.done(world.engine().redo().unwrap());
    assert_modes(&world, &after);
    world.done(undo(world.engine()));
    assert_modes(&world, &before);
    world.assert_tidy();
}

#[test]
fn an_exact_mode_is_both_at_once() {
    let world = World::new();
    make(&world, &[("a/one", 0o4755), ("a/two", 0o200)]);
    let exact = ModeChange {
        give: 0o640,
        take: 0o7777,
        inside: false,
    };
    change(&world, &["a/one", "a/two"], exact);
    assert_modes(&world, &[("a/one", 0o640), ("a/two", 0o640)]);
}

#[test]
fn files_in_a_folder_do_not_become_programs() {
    let world = World::new();
    let before = [
        ("a/f/", 0o700),
        ("a/f/text", 0o600),
        ("a/f/program", 0o4700),
        ("a/f/sub/", 0o700),
        ("a/f/sub/text", 0o600),
    ];
    make(&world, &before);
    change(&world, &["a/f"], inside(give(0o2055)));
    let after = [
        ("a/f/", 0o2755),
        ("a/f/text", 0o644),
        ("a/f/program", 0o4744),
        ("a/f/sub/", 0o2755),
        ("a/f/sub/text", 0o644),
    ];
    assert_modes(&world, &after);
    // Nor do programs stop being some.
    let private = inside(take(0o7177));
    change(&world, &["a/f"], private);
    assert_modes(&world, &[("a/f/program", 0o4700), ("a/f/sub/", 0o600)]);
    world.done(undo(world.engine()));
    assert_modes(&world, &after);
    world.done(undo(world.engine()));
    assert_modes(&world, &before);
}

#[test]
fn only_the_folder_itself_without_the_word_inside() {
    let world = World::new();
    make(&world, &[("a/f/", 0o700), ("a/f/text", 0o600)]);
    let job = change(&world, &["a/f"], give(0o055));
    assert_eq!((job.files.total, job.files.done), (1, 1));
    assert_modes(&world, &[("a/f/", 0o755), ("a/f/text", 0o600)]);
}

#[test]
fn links_are_left_alone_and_so_is_what_they_lead_to() {
    let world = World::new();
    make(
        &world,
        &[("a/f/", 0o755), ("a/f/text", 0o644), ("b/other", 0o644)],
    );
    for link in ["a/link", "a/f/link"] {
        symlink(world.path("b/other"), world.path(link)).unwrap();
    }
    symlink(world.path("b"), world.path("a/f/folder")).unwrap();
    let job = change(&world, &["a/link", "a/f"], inside(take(0o044)));
    assert_eq!(job.files.skipped, 1);
    assert_modes(&world, &[("a/f/", 0o711), ("a/f/text", 0o600)]);
    assert_eq!(mode(world.path("b/other")), 0o644);

    let job = change(&world, &["a/link"], take(0o004));
    assert_eq!((job.files.skipped, job.files.done), (1, 0));
    assert_eq!(mode(world.path("b/other")), 0o644);
}

#[test]
fn a_folder_is_locked_after_everything_in_it_and_opened_before() {
    let world = World::new();
    let open = [
        ("a/f/", 0o755),
        ("a/f/text", 0o644),
        ("a/f/sub/", 0o755),
        ("a/f/sub/deep/", 0o755),
        ("a/f/sub/deep/text", 0o644),
        ("a/f/z", 0o644),
    ];
    make(&world, &open);
    let job = change(&world, &["a/f"], inside(take(0o7577)));
    assert_eq!((job.files.total, job.files.done), (6, 6));
    let locked = open.map(|(name, _)| (name, 0o200));
    assert_modes(&world, &locked);

    world.done(undo(world.engine()));
    assert_modes(&world, &open);
    world.done(world.engine().redo().unwrap());
    assert_modes(&world, &locked);

    let job = change(&world, &["a/f"], inside(give(0o755)));
    assert_eq!((job.files.total, job.files.done), (6, 6));
    assert_modes(&world, &open);
    world.done(undo(world.engine()));
    assert_modes(&world, &locked);
    world.done(world.engine().redo().unwrap());
    assert_modes(&world, &open);
}

#[test]
fn a_locked_folder_is_reported_if_the_change_does_not_open_it() {
    if is_root() {
        return;
    }
    let world = World::new();
    make(
        &world,
        &[("a/f/", 0o755), ("a/f/locked/", 0o000), ("a/f/text", 0o644)],
    );
    let paths = vec![world.path("a/f")];
    let engine = world.engine();
    let job = world.wait(engine.change_mode(paths, inside(give(0o020))).unwrap());
    assert_eq!(job.state, JobState::DoneWithFailures);
    assert_eq!(job.failures.len(), 1);
    assert_eq!(job.failures[0].path, world.path("a/f/locked"));
    assert_eq!(job.failed_sources, [world.path("a/f")]);
    // It has got what it could get.
    assert_modes(
        &world,
        &[("a/f/", 0o775), ("a/f/locked/", 0o020), ("a/f/text", 0o664)],
    );

    set_mode(&world.path("a/f/locked"), 0o700);
    let job = world.done(engine.retry_failed(job.id).unwrap());
    assert_eq!(job.kind, JobKind::Mode);
    assert_modes(&world, &[("a/f/locked/", 0o720)]);
}

#[test]
fn what_is_selected_twice_is_changed_once() {
    let world = World::new();
    make(&world, &[("a/f/", 0o755), ("a/f/program", 0o755)]);
    let job = change(&world, &["a/f/program", "a/f"], inside(take(0o011)));
    assert_eq!(job.files.total, 2);
    assert_modes(&world, &[("a/f/", 0o744), ("a/f/program", 0o755)]);
    // Without "inside" the two have nothing to do with each other.
    change(&world, &["a/f/program", "a/f"], take(0o044));
    assert_modes(&world, &[("a/f/", 0o700), ("a/f/program", 0o711)]);
}

#[test]
fn an_undo_leaves_alone_what_has_other_permissions_by_now() {
    let world = World::new();
    make(
        &world,
        &[("a/one", 0o644), ("a/two", 0o644), ("a/3", 0o644)],
    );
    change(&world, &["a/one", "a/two", "a/3"], take(0o044));
    set_mode(&world.path("a/one"), 0o640);
    fs::remove_file(world.path("a/3")).unwrap();
    let job = world.wait(undo(world.engine()));
    assert_eq!(job.state, JobState::DoneWithFailures);
    let kinds: Vec<FailureKind> = job.failures.iter().map(|failure| failure.kind).collect();
    assert_eq!(kinds.len(), 2);
    assert!(kinds.contains(&FailureKind::Changed) && kinds.contains(&FailureKind::Missing));
    assert_modes(&world, &[("a/one", 0o640), ("a/two", 0o644)]);
}

#[test]
fn what_is_right_already_leaves_no_trace() {
    let world = World::new();
    make(&world, &[("a/one", 0o644)]);
    change(&world, &["a/one"], give(0o444));
    assert_modes(&world, &[("a/one", 0o644)]);
    assert!(world.engine().undo().is_none());
}

#[test]
fn nothing_to_do_is_refused() {
    let world = World::new();
    make(&world, &[("a/one", 0o644)]);
    let one = vec![world.path("a/one")];
    let engine = world.engine();
    let nothing = |paths, change| engine.change_mode(paths, change).unwrap_err();
    assert_eq!(nothing(one.clone(), give(0)), Refused::Nothing);
    assert_eq!(nothing(one, give(0o100_000)), Refused::Nothing);
    assert_eq!(nothing(Vec::new(), give(0o4)), Refused::Nothing);
}

#[cfg(target_os = "linux")]
#[test]
fn a_file_system_that_refuses_is_a_failure() {
    let world = World::new();
    // The system does not let anybody change this one.
    let paths = vec![PathBuf::from("/proc/self/comm")];
    let engine = world.engine();
    let job = world.wait(engine.change_mode(paths, take(0o044)).unwrap());
    assert_eq!(job.state, JobState::DoneWithFailures);
    assert_eq!(job.failures.len(), 1);
    assert!(job.can_retry && world.engine().undo().is_none());
}

#[test]
fn many_things_have_a_summary() {
    let world = World::new();
    make(
        &world,
        &[("a/one", 0o640), ("a/two", 0o4755), ("a/f/", 0o750)],
    );
    symlink("one", world.path("a/link")).unwrap();
    let names = ["a/one", "a/two", "a/f", "a/link", "a/missing"];
    let paths: Vec<PathBuf> = names.iter().map(|name| world.path(name)).collect();
    let summary = ModeSummary {
        all: 0o640,
        any: 0o4755,
        files: 2,
        folders: 1,
        links: 1,
        foreign: 0,
        unknown: 1,
    };
    assert_eq!(summary_of_modes(&paths), summary);
    let only_a_link = summary_of_modes(&paths[3..4]);
    assert_eq!((only_a_link.all, only_a_link.links), (0, 1));
}
