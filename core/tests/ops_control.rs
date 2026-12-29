//! Pause, cancel, the order of jobs, and what the window hears about them.

#![allow(clippy::unwrap_used)]
// Many of these tests need a trash or a second disk, which they only have on Linux.
#![cfg_attr(not(target_os = "linux"), allow(dead_code, unused_imports))]

mod ops_common;

use std::ffi::OsString;
use std::fs;
use std::path::{Path, PathBuf};
use std::slice;
use std::sync::atomic::Ordering;
use std::sync::{Mutex, MutexGuard, PoisonError};
use std::thread;
use std::time::{Duration, Instant};

use nc_core::ops::{Answer, Disk, JobId, JobKind, JobSnapshot, JobState, TransferKind};
use ops_common::*;

/// What a person still calls "at once", with a reserve for a busy machine.
const AT_ONCE: Duration = Duration::from_millis(200);

/// How large the large files are. `/dev/shm` needs 1 GiB for these tests; in a container it has only 64 MiB
/// without `--shm-size`.
const LARGE: u64 = 200 << 20;

/// One after the other, because these tests need much memory and measure time.
fn alone() -> MutexGuard<'static, ()> {
    static ALONE: Mutex<()> = Mutex::new(());
    ALONE.lock().unwrap_or_else(PoisonError::into_inner)
}

fn large(path: &Path) -> PathBuf {
    fs::create_dir_all(path.parent().unwrap()).unwrap();
    let block: Vec<u8> = (0..=255).cycle().take(1 << 20).collect();
    fs::write(path, block.repeat((LARGE >> 20) as usize)).unwrap();
    path.to_owned()
}

/// Two disks on which a large file takes the better part of a second, however fast the machine is.
#[cfg(target_os = "linux")]
fn slow_disks() -> World {
    let mut world = World::with_two_disks();
    world.rest = Duration::from_millis(8);
    world.restart();
    world
}

/// Whether it is really copying. A job that has just been started only looks what there is to do.
fn is_busy(job: &JobSnapshot) -> bool {
    job.bytes.done > 0 && matches!(job.state, JobState::Running | JobState::Finishing)
}

#[cfg(target_os = "linux")]
#[test]
fn cancel_ends_a_large_file_at_once_and_removes_it() {
    let _alone = alone();
    let world = slow_disks();
    let source = large(&world.path("a/large"));
    let plan = world.plan(TransferKind::Copy, slice::from_ref(&source), &world.far(""));
    let job = world.engine().start(plan).unwrap();
    let before = world.wait_until(job, |job| job.bytes.done > 0);
    assert!(!before.state.is_finished(), "too fast for this test");
    let started = Instant::now();
    world.engine().cancel(job);
    let after = world.wait_until(job, |job| job.state.is_finished());
    let took = started.elapsed();
    assert_eq!(after.state, JobState::Cancelled);
    assert!(took < AT_ONCE, "{took:?}");
    assert_eq!(names_in(&world.far("")), [""; 0]);
    assert_eq!(fs::metadata(source).unwrap().len(), LARGE);
}

#[cfg(target_os = "linux")]
#[test]
fn pause_stops_a_large_file_at_once_and_it_goes_on_where_it_was() {
    let _alone = alone();
    let world = slow_disks();
    let source = large(&world.path("a/large"));
    let plan = world.plan(TransferKind::Copy, slice::from_ref(&source), &world.far(""));
    let job = world.engine().start(plan).unwrap();
    world.wait_until(job, |job| job.bytes.done > 0);
    let started = Instant::now();
    world.engine().pause(job);
    let paused = world.wait_until(job, |job| job.state == JobState::Paused);
    assert!(started.elapsed() < AT_ONCE, "{:?}", started.elapsed());
    thread::sleep(Duration::from_millis(150));
    let later = world.engine().job(job).unwrap();
    assert_eq!(later.state, JobState::Paused);
    assert!(later.bytes.done < LARGE);
    assert!(later.bytes.done >= paused.bytes.done);
    // The window can show the file that is on its way.
    let expected = world.engine().expected_in(&world.far(""));
    assert_eq!(expected.len(), 1);
    assert_eq!(expected[0].name, OsString::from("large"));
    assert_eq!((expected[0].job, expected[0].is_folder), (job, false));
    assert_eq!(expected[0].bytes_total, LARGE);
    assert!(
        !exists(world.far("large")),
        "it has its name only when it is complete"
    );

    world.engine().resume(job);
    let done = world.done(job);
    assert_eq!(done.bytes.done, LARGE);
    assert!(fs::read(source).unwrap() == fs::read(world.far("large")).unwrap());
    assert!(world.engine().expected_in(&world.far("")).is_empty());
    world.assert_tidy();
}

/// Puts the folders on disks of their own: `a/1` on the disk "1", and so on.
fn disk_by_folder(path: &Path, volume: &mut nc_core::ops::Volume) {
    let mut names = path.iter().map(|name| name.to_string_lossy());
    let id = names
        .find(|name| name.len() == 1 && name.chars().all(|c| c.is_ascii_digit()))
        .map_or_else(|| "other".to_owned(), |name| name.into_owned());
    let name = format!("Disk {id}");
    volume.disks = vec![Disk { id, name }];
}

/// Two jobs that were busy at the same time.
type Pair = (JobId, JobId);

/// Watches until all jobs have ended. Returns every pair that was busy at the same time, and every
/// disk that somebody waited for.
fn watch(world: &World) -> (Vec<Pair>, Vec<(JobId, String)>) {
    let (mut together, mut waited) = (Vec::new(), Vec::new());
    let started = Instant::now();
    loop {
        let jobs = world.engine().jobs();
        // Whoever is busy in both lists was busy for all the time between them.
        let busy: Vec<JobId> = world
            .engine()
            .jobs()
            .iter()
            .zip(&jobs)
            .filter(|(now, before)| is_busy(now) && is_busy(before))
            .map(|(now, _)| now.id)
            .collect();
        for (index, &one) in busy.iter().enumerate() {
            together.extend(busy[index + 1..].iter().map(|&other| (one, other)));
        }
        waited.extend(jobs.iter().filter_map(|job| match &job.state {
            JobState::Waiting { disk } => Some((job.id, disk.clone())),
            _ => None,
        }));
        if jobs.iter().all(|job| job.state.is_finished()) {
            together.sort();
            together.dedup();
            waited.sort();
            waited.dedup();
            return (together, waited);
        }
        assert!(started.elapsed() < Duration::from_secs(60), "{jobs:#?}");
        thread::sleep(Duration::from_micros(200));
    }
}

#[cfg(target_os = "linux")]
#[test]
fn one_disk_works_for_one_job_and_different_disks_at_the_same_time() {
    let _alone = alone();
    let mut world = slow_disks();
    world.restart_with(disk_by_folder);
    let start = |from: &str, to: &str| {
        let source = world.path(format!("a/{from}/large"));
        if !source.exists() {
            large(&source);
        }
        let to = world.far(to);
        fs::create_dir_all(&to).unwrap();
        world.plan(TransferKind::Copy, &[source], &to)
    };
    let plans = [start("1", "1/x"), start("2", "1/y"), start("3", "4/z")];
    for plan in plans {
        world.ready(plan);
    }
    let jobs = plans.map(|plan| {
        let job = world.engine().start(plan).unwrap();
        // Who comes first is only sure when the first one has the disk.
        if plan == plans[0] {
            world.wait_until(job, is_busy);
        }
        job
    });
    let (together, waited) = watch(&world);
    assert!(!together.contains(&(jobs[0], jobs[1])), "{together:?}");
    assert!(together.contains(&(jobs[0], jobs[2])), "{together:?}");
    assert_eq!(waited, [(jobs[1], "Disk 1".to_owned())]);
    for job in jobs {
        assert_eq!(world.engine().job(job).unwrap().state, JobState::Done);
    }
}

#[cfg(target_os = "linux")]
#[test]
fn a_waiting_job_can_start_now_or_be_cancelled_and_a_paused_one_makes_room() {
    let _alone = alone();
    let mut world = slow_disks();
    world.restart_with(disk_by_folder);
    let source = large(&world.path("a/1/large"));
    let start = |to: &str| {
        fs::create_dir_all(world.far(to)).unwrap();
        let plan = world.plan(TransferKind::Copy, slice::from_ref(&source), &world.far(to));
        world.ready(plan);
        world.engine().start(plan).unwrap()
    };
    let first = start("1/a");
    world.wait_until(first, is_busy);
    let second = start("1/b");
    let third = start("1/c");
    world.wait_until(third, |job| matches!(job.state, JobState::Waiting { .. }));
    // What a waiting job will bring is known as well.
    let expected = world.engine().expected_in(&world.far("1/c"));
    assert_eq!(expected.len(), 1);
    assert_eq!(
        (expected[0].bytes_total, expected[0].bytes_done),
        (LARGE, 0)
    );

    let asked = Instant::now();
    world.engine().cancel(third);
    let gone = world.wait_until(third, |job| job.state.is_finished());
    assert_eq!(gone.state, JobState::Cancelled);
    assert!(asked.elapsed() < AT_ONCE);

    // The second one gets the disk while the first one stands still.
    world.engine().pause(first);
    world.wait_until(first, |job| job.state == JobState::Paused);
    world.wait_until(second, |job| is_busy(job) || job.state.is_finished());
    // And the first one waits until it is free again, or it does not.
    world.engine().resume(first);
    world.engine().start_now(first);
    let (together, _) = watch(&world);
    assert!(together.contains(&(first, second)), "{together:?}");
    for job in [first, second] {
        assert_eq!(world.engine().job(job).unwrap().state, JobState::Done);
    }
    world.assert_tidy();
}

#[cfg(target_os = "linux")]
#[test]
fn small_jobs_do_not_wait_for_a_large_one() {
    let _alone = alone();
    let world = slow_disks();
    let source = large(&world.path("a/large"));
    let small = world.write("a/small", "small");
    let plan = world.plan(TransferKind::Copy, &[source], &world.far(""));
    world.ready(plan);
    let long = world.engine().start(plan).unwrap();
    world.wait_until(long, |job| job.bytes.done > 0);
    fs::create_dir(world.far("x")).unwrap();
    world.done(
        world
            .engine()
            .make_folder(&world.far(""), Path::new("y"))
            .unwrap(),
    );
    let changes = vec![(world.far("x"), OsString::from("z"))];
    world.done(world.engine().rename(changes).unwrap());
    let job = world.move_to(slice::from_ref(&small), &world.far("y"));
    assert_eq!(job.state, JobState::Done);
    let long = world.engine().job(long).unwrap();
    assert!(
        !long.state.is_finished(),
        "they came too late to prove anything"
    );
    assert_eq!(read(world.far("y/small")), "small");
    world.engine().cancel(long.id);
    world.wait_until(long.id, |job| job.state.is_finished());
}

#[cfg(target_os = "linux")]
#[test]
fn the_window_hears_about_the_end_but_not_too_often() {
    let _alone = alone();
    let world = World::with_two_disks();
    for number in 0..3000 {
        world.write(format!("a/f/{number}"), "some text");
    }
    let heard = || world.notes.load(Ordering::Relaxed);
    thread::sleep(Duration::from_millis(120));
    let (before, started) = (heard(), Instant::now());
    let plan = world.plan(TransferKind::Copy, &[world.path("a/f")], &world.far(""));
    let job = world.engine().start(plan).unwrap();
    // A window that looks only when it is told must see the end.
    let mut last = usize::MAX;
    loop {
        if heard() != last {
            last = heard();
            if world.engine().job(job).unwrap().state == JobState::Done {
                break;
            }
        }
        assert!(
            started.elapsed() < Duration::from_secs(30),
            "nobody told the end"
        );
        thread::sleep(Duration::from_micros(500));
    }
    let most = started.elapsed().as_millis() / 50 + 2;
    let told = heard() - before;
    assert!(
        told as u128 <= most,
        "{told} times in {:?}",
        started.elapsed()
    );
    // Then it is quiet.
    thread::sleep(Duration::from_millis(150));
    let quiet = heard();
    thread::sleep(Duration::from_millis(150));
    assert_eq!(heard(), quiet);
}

#[cfg(target_os = "linux")]
#[test]
fn the_end_of_the_program_does_not_wait_for_a_large_file() {
    let _alone = alone();
    let mut world = slow_disks();
    let source = large(&world.path("a/f/large"));
    world.write("a/f/small", "small");
    let plan = world.plan(TransferKind::Copy, &[world.path("a/f")], &world.far(""));
    let job = world.engine().start(plan).unwrap();
    world.wait_until(job, |job| job.bytes.done > 0);
    let started = Instant::now();
    world.stop();
    let took = started.elapsed();
    assert!(took < 2 * AT_ONCE, "{took:?}");
    assert!(!exists(world.far("f/large")));

    world.restart();
    let found = world.engine().interrupted();
    assert_eq!(found.len(), 1);
    assert_eq!((found[0].kind, found[0].items), (JobKind::Copy, 1));
    assert_eq!(found[0].first_name, "f");
    assert_eq!(found[0].folder, world.far(""));
    world.engine().resume(found[0].id);
    world.done(found[0].id);
    assert!(fs::read(source).unwrap() == fs::read(world.far("f/large")).unwrap());
    assert_eq!(names_in(&world.far("f")), ["large", "small"]);
    world.assert_tidy();
    world.done(world.engine().undo().unwrap());
    assert_eq!(names_in(&world.far("")).len(), 1, "only the trash");
}

#[test]
fn finished_jobs_stay_in_the_list_until_somebody_clears_them() {
    let world = World::new();
    let engine = world.engine();
    let make = |name: &str| {
        world.done(
            engine
                .make_folder(&world.path("a"), Path::new(name))
                .unwrap(),
        );
    };
    make("one");
    make("two");
    make("three");
    let ids: Vec<JobId> = engine.jobs().iter().map(|job| job.id).collect();
    assert_eq!(ids.len(), 3);
    assert!(ids.is_sorted());
    engine.clear(ids[1]);
    assert_eq!(engine.jobs().len(), 2);
    engine.clear_finished();
    assert!(engine.jobs().is_empty());
    assert_eq!(engine.job(ids[0]).map(|job| job.id), None);
    // Clearing the list does not take away the undo.
    world.done(engine.undo().unwrap());
    assert_eq!(names_in(&world.path("a")), ["one", "two"]);
}

#[test]
fn commands_for_jobs_that_are_gone_do_nothing() {
    let world = World::new();
    let engine = world.engine();
    let job = engine
        .make_folder(&world.path("a"), Path::new("x"))
        .unwrap();
    world.done(job);
    for id in [job, JobId(777)] {
        engine.pause(id);
        engine.resume(id);
        engine.start_now(id);
        engine.clean_up(id);
        engine.cancel(id);
        assert!(!engine.answer(id, 0, Answer::Skip));
        assert_eq!(engine.answer_all(id, Answer::Skip), 0);
        assert_eq!(engine.retry_failed(id), None);
    }
    assert_eq!(engine.job(job).unwrap().state, JobState::Done);
}
