//! Disks that go away in the middle of a job, and large files that do not start again.
//!
//! [`ops_crash.rs`](ops_crash.rs) takes a disk away at every possible moment. This is about what people do
//! meanwhile.

#![cfg(target_os = "linux")]
#![allow(clippy::unwrap_used)]

mod ops_common;

use std::fs;
use std::os::unix::fs::FileExt;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::time::Duration;

use nc_core::ops::{
    Check, Config, Engine, JobId, JobSnapshot, JobState, Manner, NoteKind, Request, TransferKind,
};
use ops_common::*;

const MIB: usize = 1 << 20;

/// Different at every place, so that nothing can be mistaken for something else.
fn contents(size: usize) -> Vec<u8> {
    let numbers = (0..size as u64 / 8).map(|number| number.wrapping_mul(0x9E37_79B9_7F4A_7C15));
    numbers.flat_map(u64::to_le_bytes).collect()
}

/// A world in which a copy of a large file takes long enough to be disturbed.
fn slow_world() -> World {
    let mut world = World::with_two_disks();
    world.rest = Duration::from_millis(40);
    world.part_size = Some(MIB as u64);
    world.restart();
    world
}

fn put(path: &Path, bytes: &[u8]) {
    fs::create_dir_all(path.parent().unwrap()).unwrap();
    fs::write(path, bytes).unwrap();
}

fn start(world: &World, kind: TransferKind, sources: &[PathBuf], to: &Path) -> JobId {
    // Reading back would find out what these tests do to a copy.
    let manner = Manner {
        check: Check::Never,
        ..Manner::default()
    };
    let plan = world.plan_with(kind, sources, to, manner);
    world.ready(plan);
    world.engine().start(plan).unwrap()
}

fn unfinished_in(folder: &Path) -> Vec<PathBuf> {
    let names = names_in(folder).into_iter();
    names
        .filter(|name| name.starts_with(".native-commander-part-"))
        .map(|name| folder.join(name))
        .collect()
}

/// Waits until so much of the job is done.
fn wait_for_bytes(world: &World, job: JobId, bytes: usize) -> JobSnapshot {
    world.wait_until(job, |job| job.bytes.done >= bytes as u64)
}

/// Changes a byte that a copy has already behind it. If it is still different at the end, that part was
/// not copied a second time.
fn leave_a_mark(file: &Path, before: &[u8]) -> Vec<u8> {
    let place = 100;
    let open = fs::OpenOptions::new().write(true).open(file).unwrap();
    let modified = open.metadata().unwrap().modified().unwrap();
    open.write_all_at(&[!before[place]], place as u64).unwrap();
    open.set_modified(modified).unwrap();
    let mut marked = before.to_vec();
    marked[place] = !before[place];
    marked
}

/// What a plugged-out disk looks like to paths. What is open on it still works here, so the job is caught
/// at the first path that it needs.
struct Hidden(PathBuf, PathBuf);

impl Hidden {
    fn new(folder: &Path) -> Self {
        let hidden = folder.with_extension("away");
        fs::rename(folder, &hidden).unwrap();
        Self(folder.to_owned(), hidden)
    }
}

impl Drop for Hidden {
    fn drop(&mut self) {
        let _ = fs::rename(&self.1, &self.0);
    }
}

#[test]
fn a_large_file_goes_on_where_it_was_after_a_restart() {
    let mut world = slow_world();
    let bytes = contents(48 * MIB);
    let source = world.path("a/large");
    put(&source, &bytes);
    fs::create_dir(world.far("to")).unwrap();
    let job = start(&world, TransferKind::Copy, &[source], &world.far("to"));
    wait_for_bytes(&world, job, 16 * MIB);
    world.stop();
    let parts = unfinished_in(&world.far("to"));
    assert_eq!(parts.len(), 1);
    let marked = leave_a_mark(&parts[0], &bytes);
    world.restart();
    let job = world.engine().interrupted()[0].id;
    world.engine().resume(job);
    let seen = wait_for_bytes(&world, job, 1);
    assert!(seen.bytes.done >= 14 * MIB as u64, "{:?}", seen.bytes);
    let end = world.done(job);
    assert_eq!(end.bytes.done, bytes.len() as u64);
    assert_eq!(fs::read(world.far("to/large")).unwrap(), marked);
    world.assert_tidy();
}

#[test]
fn a_large_file_starts_again_if_its_source_was_changed() {
    let mut world = slow_world();
    let source = world.path("a/large");
    put(&source, &contents(48 * MIB));
    fs::create_dir(world.far("to")).unwrap();
    let job = start(
        &world,
        TransferKind::Copy,
        std::slice::from_ref(&source),
        &world.far("to"),
    );
    wait_for_bytes(&world, job, 16 * MIB);
    world.stop();
    let mut other = contents(48 * MIB);
    other.reverse();
    put(&source, &other);
    world.restart();
    let job = world.engine().interrupted()[0].id;
    world.engine().resume(job);
    world.done(job);
    assert!(fs::read(world.far("to/large")).unwrap() == other);
    world.assert_tidy();
}

#[test]
fn cleaning_up_removes_the_beginning_of_a_large_file() {
    let mut world = slow_world();
    let source = world.path("a/large");
    put(&source, &contents(48 * MIB));
    fs::create_dir(world.far("to")).unwrap();
    let job = start(
        &world,
        TransferKind::Copy,
        std::slice::from_ref(&source),
        &world.far("to"),
    );
    wait_for_bytes(&world, job, 16 * MIB);
    world.restart();
    assert_eq!(unfinished_in(&world.far("to")).len(), 1);
    let job = world.engine().interrupted()[0].id;
    world.engine().clean_up(job);
    world.wait_until(job, |job| job.state == JobState::Cancelled);
    world.assert_tidy();

    // The same if a person goes on, but the source is gone.
    let job = start(
        &world,
        TransferKind::Copy,
        std::slice::from_ref(&source),
        &world.far("to"),
    );
    wait_for_bytes(&world, job, 16 * MIB);
    world.stop();
    fs::remove_file(source).unwrap();
    world.restart();
    let job = world.engine().interrupted()[0].id;
    world.engine().resume(job);
    let end = world.wait(job);
    assert_eq!(end.state, JobState::DoneWithFailures);
    world.assert_tidy();
}

#[test]
fn a_file_with_holes_goes_on_too() {
    let mut world = slow_world();
    // Most of the file is quickly done, and yet it must not be finished before it is interrupted.
    world.rest = Duration::from_millis(25);
    world.restart();
    let source = world.path("a/holes");
    let bytes = contents(8 * MIB);
    fs::create_dir_all(source.parent().unwrap()).unwrap();
    let file = fs::File::create(&source).unwrap();
    for place in [0, 40, 80, 120] {
        file.write_all_at(&bytes, place * MIB as u64).unwrap();
    }
    file.set_len(140 * MIB as u64).unwrap();
    drop(file);
    fs::create_dir(world.far("to")).unwrap();
    let job = start(
        &world,
        TransferKind::Copy,
        std::slice::from_ref(&source),
        &world.far("to"),
    );
    wait_for_bytes(&world, job, 12 * MIB);
    world.restart();
    let job = world.engine().interrupted()[0].id;
    world.engine().resume(job);
    let end = world.done(job);
    assert_eq!(end.bytes.done, 140 * MIB as u64);
    assert!(fs::read(world.far("to/holes")).unwrap() == fs::read(source).unwrap());
}

/// Two hundred files, of which the disk has some when it goes away.
fn a_disk_goes_away(kind: TransferKind) -> (World, JobId, Hidden) {
    let mut world = slow_world();
    world.rest = Duration::from_millis(1);
    world.restart();
    for number in 0..200 {
        put(&world.path(format!("a/many/{number}")), &contents(64 << 10));
    }
    fs::create_dir(world.far("to")).unwrap();
    let job = start(&world, kind, &[world.path("a/many")], &world.far("to"));
    world.wait_until(job, |job| job.files.done >= 40);
    let hidden = Hidden::new(world.second().unwrap());
    (world, job, hidden)
}

fn is_away(job: &JobSnapshot) -> bool {
    matches!(job.state, JobState::Away { .. })
}

/// Files that are open still work after the disk of these tests was hidden, so a job only stops when it looks
/// for a path. A new start does that.
fn start_again_without_the_disk(world: &mut World) -> JobId {
    world.restart();
    let job = world.engine().interrupted()[0].id;
    world.engine().resume(job);
    let seen = world.wait_until(job, is_away);
    assert!(seen.failures.is_empty(), "{seen:#?}");
    job
}

#[test]
fn a_job_also_waits_for_its_disk_after_a_restart() {
    let (mut world, _, hidden) = a_disk_goes_away(TransferKind::Move);
    start_again_without_the_disk(&mut world);
    // The program is closed once more while it waits.
    let job = start_again_without_the_disk(&mut world);
    drop(hidden);
    let end = world.done(job);
    assert_eq!((end.files.done, end.files.total), (200, 200));
    assert_eq!(names_in(&world.far("to/many")).len(), 200);
    assert!(!exists(world.path("a/many")));
    world.assert_tidy();
    let undo = world.engine().undo().unwrap();
    world.done(undo);
    assert_eq!(names_in(&world.path("a/many")).len(), 200);
    assert_eq!(names_in(&world.far("to")).len(), 0);
}

#[test]
fn whoever_does_not_want_to_wait_can_stop() {
    let (mut world, _, hidden) = a_disk_goes_away(TransferKind::Copy);
    let job = start_again_without_the_disk(&mut world);
    world.engine().cancel(job);
    let end = world.wait_until(job, |job| job.state.is_finished());
    assert_eq!(end.state, JobState::Cancelled);
    assert!(end.failures.is_empty(), "{end:#?}");
    assert!(
        end.notes
            .iter()
            .any(|note| note.kind == NoteKind::LeftBehind)
    );
    world.restart();
    assert!(world.engine().interrupted().is_empty());
    drop(hidden);
    // What was copied can still be undone when the disk is back.
    world.restart();
    let copied = names_in(&world.far("to/many")).len();
    assert!(copied >= 40, "{copied}");
    let undo = world.engine().undo().unwrap();
    let undone = world.wait(undo);
    assert!(undone.files.done >= 40, "{undone:#?}");
    let left = names_in(&world.far("to/many"));
    let real = left
        .iter()
        .filter(|name| !name.starts_with(".native-commander-"));
    assert_eq!(real.count(), 0, "{left:?}");
}

#[test]
fn others_do_not_wait_for_a_job_without_its_disk() {
    let (mut world, _, hidden) = a_disk_goes_away(TransferKind::Copy);
    let job = start_again_without_the_disk(&mut world);
    // So many files would wait for a job that uses the same disk.
    for number in 0..600 {
        put(&world.path(format!("a/others/{number}")), b"other");
    }
    let other = start(
        &world,
        TransferKind::Copy,
        &[world.path("a/others")],
        &world.path("b"),
    );
    let end = world.done(other);
    assert_eq!(end.files.done, 600);
    assert!(is_away(&world.engine().job(job).unwrap()));
    drop(hidden);
    world.done(job);
}

#[test]
fn cleaning_up_without_the_disk_says_what_stays() {
    let (mut world, _, hidden) = a_disk_goes_away(TransferKind::Copy);
    world.restart();
    let job = world.engine().interrupted()[0].id;
    world.engine().clean_up(job);
    let end = world.wait_until(job, |job| job.state.is_finished());
    assert_eq!(end.state, JobState::Cancelled);
    assert!(
        end.notes
            .iter()
            .any(|note| note.kind == NoteKind::LeftBehind)
    );
    drop(hidden);
}

#[test]
fn a_folder_that_somebody_deletes_is_not_a_lost_disk() {
    let mut world = slow_world();
    world.rest = Duration::from_millis(1);
    world.restart();
    for number in 0..200 {
        put(&world.path(format!("a/many/{number}")), &contents(64 << 10));
    }
    let job = start(
        &world,
        TransferKind::Copy,
        &[world.path("a/many")],
        &world.far(""),
    );
    world.wait_until(job, |job| job.files.done >= 40);
    fs::remove_dir_all(world.path("a/many")).unwrap();
    let end = world.wait(job);
    assert_eq!(end.state, JobState::DoneWithFailures);
    assert!(end.files.failed > 0);
    world.assert_tidy();
}

/// Runs a program and needs it to work.
fn run(program: &str, arguments: &[&std::ffi::OsStr]) {
    let output = Command::new(program).args(arguments).output().unwrap();
    assert!(
        output.status.success(),
        "{program} {arguments:?}: {output:?}"
    );
}

/// With file systems that are really attached and taken away, in a process that has a table of them for
/// itself.
#[test]
fn it_is_the_same_disk_that_has_to_come_back() {
    const INSIDE: &str = "NC_TEST_OWN_TABLE";
    if std::env::var_os(INSIDE).is_none() {
        let own = ["--user", "--map-root-user", "--mount"];
        let may = Command::new("unshare").args(own).arg("true").output();
        if !may.is_ok_and(|output| output.status.success()) {
            eprintln!("skipped: this system does not let people attach file systems");
            return;
        }
        let output = Command::new("unshare")
            .args(own)
            .arg(std::env::current_exe().unwrap())
            .args(["--exact", "it_is_the_same_disk_that_has_to_come_back"])
            .env(INSIDE, "1")
            .output()
            .unwrap();
        assert!(output.status.success(), "{output:#?}");
        return;
    }

    let temp = tempfile::tempdir().unwrap();
    let at = |name: &str| temp.path().join(name);
    for name in ["one", "two", "stick", "from"] {
        fs::create_dir(at(name)).unwrap();
    }
    let new = |name: &str| {
        let kind = ["-t", "tmpfs", name].map(std::ffi::OsStr::new);
        run("mount", &[&kind[..], &[at(name).as_os_str()]].concat());
    };
    new("one");
    new("two");
    let attach = |name: &str| {
        let (disk, place) = (at(name), at("stick"));
        run(
            "mount",
            &["--bind".as_ref(), disk.as_os_str(), place.as_os_str()],
        );
    };
    let detach = || run("umount", &["--lazy".as_ref(), at("stick").as_os_str()]);

    for number in 0..200 {
        put(&at(&format!("from/{number}")), &contents(64 << 10));
    }
    attach("one");
    let begin = || {
        let mut config = Config::new(at("state"), at("data"), || {});
        config.rest = Duration::from_millis(3);
        config.look_again = Duration::from_millis(1);
        Engine::new(config)
    };
    let engine = begin();
    let request = Request {
        kind: TransferKind::Copy,
        sources: vec![at("from")],
        destination: at("stick"),
        new_name: None,
        manner: Manner::default(),
    };
    let plan = engine.plan(request).unwrap();
    let job = engine.start(plan).unwrap();
    let wait = |engine: &Engine, job: JobId, until: &dyn Fn(&JobSnapshot) -> bool| {
        let start = std::time::Instant::now();
        loop {
            let seen = engine.job(job).unwrap();
            if until(&seen) {
                return seen;
            }
            assert!(!seen.state.is_finished(), "{seen:#?}");
            assert!(start.elapsed() < Duration::from_secs(60), "{seen:#?}");
            std::thread::sleep(Duration::from_millis(1));
        }
    };
    wait(&engine, job, &|job| job.files.done >= 20);
    // Folders that are open still work after this, unlike those of a disk that was unplugged. A new start
    // has none.
    drop(engine);
    detach();
    let engine = begin();
    let job = engine.interrupted()[0].id;
    engine.resume(job);
    let away = wait(&engine, job, &is_away);
    assert!(matches!(&away.state, JobState::Away { disk } if disk == "stick"));
    attach("two");
    std::thread::sleep(Duration::from_millis(100));
    assert!(is_away(&engine.job(job).unwrap()));
    assert_eq!(names_in(&at("two")).len(), 0);
    detach();
    attach("one");
    let end = wait(&engine, job, &|job| job.state.is_finished());
    assert_eq!(end.state, JobState::Done, "{end:#?}");
    assert_eq!(names_in(&at("one/from")).len(), 200);
}
