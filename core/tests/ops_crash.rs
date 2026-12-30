//! What is left when the program dies in the middle.
//!
//! A second process does the work and is killed right before one of its changes to the disk: before the
//! first one, before the second one, and so on until it comes to its end. After every single one of
//! these deaths no file may be lost or half, and a new engine must be able to go on, to clean up, and to
//! undo.

#![cfg(all(target_os = "linux", target_env = "gnu"))]
#![allow(clippy::unwrap_used)]

mod ops_common;

use std::collections::{BTreeMap, BTreeSet};
use std::env;
use std::ffi::OsString;
use std::fs;
use std::io;
use std::mem;
use std::os::unix::fs::symlink;
use std::os::unix::process::CommandExt;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};

use nc_core::archive;
use nc_core::ops::{
    Answer, JobKind, JobState, ModeChange, PackFormat, PackLevel, PackRequest, TransferKind,
};
use nc_core::{Listing, ReadOptions};
use ops_common::*;

/// One thing to do, and what has to be there for it.
struct Scenario {
    name: &'static str,
    two_disks: bool,
    prepare: fn(&World),
    act: fn(&World),
}

const SCENARIOS: &[Scenario] = &[
    Scenario {
        name: "copy",
        two_disks: false,
        prepare: many_things,
        act: |world| transfer(world, TransferKind::Copy),
    },
    Scenario {
        name: "copy to another disk",
        two_disks: true,
        prepare: many_things,
        act: |world| transfer(world, TransferKind::Copy),
    },
    Scenario {
        name: "move",
        two_disks: false,
        prepare: many_things,
        act: |world| transfer(world, TransferKind::Move),
    },
    Scenario {
        name: "move to another disk",
        two_disks: true,
        prepare: many_things,
        act: |world| transfer(world, TransferKind::Move),
    },
    Scenario {
        name: "move from another disk",
        two_disks: true,
        prepare: |world| many_things_between(world, &there(world), &world.path("b")),
        act: |world| {
            transfer_between(world, &there(world), &world.path("b"), TransferKind::Move);
        },
    },
    Scenario {
        name: "replace a whole folder",
        two_disks: true,
        prepare: many_things,
        act: |world| {
            let plan = world.plan(TransferKind::Move, &[world.path("a/f")], &there(world));
            let snapshot = world.ready(plan);
            let target = there(world).join("f");
            let place = snapshot
                .conflicts
                .iter()
                .position(|state| state.conflict.target == target);
            assert!(
                world
                    .engine()
                    .answer_conflict(plan, 0, place.unwrap(), Answer::ReplaceWhole)
            );
            world.done(world.engine().start(plan).unwrap());
        },
    },
    Scenario {
        name: "unpack",
        two_disks: false,
        prepare: many_things_in_an_archive,
        act: |world| transfer_from(world, &world.path("c/x.tar"), TransferKind::Copy),
    },
    Scenario {
        name: "undo of unpacking to another disk",
        two_disks: true,
        prepare: |world| {
            many_things_in_an_archive(world);
            transfer_from(world, &world.path("c/x.tar"), TransferKind::Copy);
        },
        act: undo,
    },
    Scenario {
        name: "trash",
        two_disks: false,
        prepare: many_things,
        act: |world| {
            let paths = vec![
                world.path("a/f"),
                world.path("a/two"),
                world.path("b/f/other"),
            ];
            world.done(world.engine().trash(paths).unwrap());
        },
    },
    Scenario {
        name: "delete",
        two_disks: false,
        prepare: many_things,
        act: |world| {
            let paths = vec![world.path("a/f"), world.path("a/two")];
            world.done(world.engine().delete_for_good(paths).unwrap());
        },
    },
    Scenario {
        name: "rename",
        two_disks: false,
        prepare: |world| {
            things_with_short_names(world, &world.path("a"));
        },
        act: |world| give_new_names(world, &world.path("a")),
    },
    // Only for disks that go away. Whether there is a second disk makes no difference for a crash.
    Scenario {
        name: "trash on another disk",
        two_disks: true,
        prepare: |world| many_things_between(world, &there(world), &world.path("b")),
        act: |world| {
            let paths = vec![there(world).join("f"), there(world).join("two")];
            world.done(world.engine().trash(paths).unwrap());
        },
    },
    Scenario {
        name: "delete on another disk",
        two_disks: true,
        prepare: |world| many_things_between(world, &there(world), &world.path("b")),
        act: |world| {
            let paths = vec![there(world).join("f"), there(world).join("two")];
            world.done(world.engine().delete_for_good(paths).unwrap());
        },
    },
    Scenario {
        name: "rename on another disk",
        two_disks: true,
        prepare: |world| things_with_short_names(world, &there(world)),
        act: |world| give_new_names(world, &there(world)),
    },
    Scenario {
        name: "lock",
        two_disks: false,
        prepare: many_things,
        act: |world| change_modes(world, &world.path("a"), LOCK),
    },
    Scenario {
        name: "open",
        two_disks: false,
        prepare: |world| {
            many_things(world);
            change_modes(world, &world.path("a"), LOCK);
        },
        act: |world| change_modes(world, &world.path("a"), OPEN),
    },
    Scenario {
        name: "undo a lock",
        two_disks: false,
        prepare: |world| {
            many_things(world);
            change_modes(world, &world.path("a"), LOCK);
        },
        act: undo,
    },
    Scenario {
        name: "lock on another disk",
        two_disks: true,
        prepare: |world| many_things_between(world, &there(world), &world.path("b")),
        act: |world| change_modes(world, &there(world), LOCK),
    },
    Scenario {
        name: "open on another disk",
        two_disks: true,
        prepare: |world| {
            many_things_between(world, &there(world), &world.path("b"));
            change_modes(world, &there(world), LOCK);
        },
        act: |world| change_modes(world, &there(world), OPEN),
    },
    Scenario {
        name: "undo a copy",
        two_disks: false,
        prepare: |world| {
            many_things(world);
            transfer(world, TransferKind::Copy);
        },
        act: undo,
    },
    Scenario {
        name: "undo a move to another disk",
        two_disks: true,
        prepare: |world| {
            many_things(world);
            transfer(world, TransferKind::Move);
        },
        act: undo,
    },
    Scenario {
        name: "redo a move to another disk",
        two_disks: true,
        prepare: |world| {
            many_things(world);
            transfer(world, TransferKind::Move);
            undo(world);
        },
        act: |world| {
            world.done(world.engine().redo().unwrap());
        },
    },
];

/// Afterwards nobody can look into the folders.
const LOCK: ModeChange = ModeChange {
    give: 0,
    take: 0o577,
    inside: true,
};

const OPEN: ModeChange = ModeChange {
    give: 0o750,
    take: 0,
    inside: true,
};

fn change_modes(world: &World, folder: &Path, change: ModeChange) {
    let paths = vec![folder.join("f"), folder.join("two")];
    world.done(world.engine().change_mode(paths, change).unwrap());
}

fn things_with_short_names(world: &World, folder: &Path) {
    for name in ["1", "2", "3", "x", "y", "p", "q", "alone"] {
        put(world, &folder.join(name));
    }
}

/// A circle, an exchange, a chain, and another case.
fn give_new_names(world: &World, folder: &Path) {
    let changes = [
        "1 2",
        "2 3",
        "3 1",
        "x y",
        "y x",
        "p q",
        "q r",
        "alone Alone",
    ];
    let changes = changes.iter().map(|change| {
        let (from, to) = change.split_once(' ').unwrap();
        (folder.join(from), OsString::from(to))
    });
    world.done(world.engine().rename(changes.collect()).unwrap());
}

/// Where copies and moves go.
fn there(world: &World) -> PathBuf {
    world
        .second()
        .map_or_else(|| world.path("b"), |second| second.join("x"))
}

/// Every file has another text. It is long enough to be half in several ways.
const LINES: usize = 500;

fn put(world: &World, path: &Path) {
    let roots = [Some(world.path("")), world.second().map(Path::to_owned)];
    let name = roots
        .iter()
        .flatten()
        .find_map(|root| path.strip_prefix(root).ok())
        .unwrap()
        .to_string_lossy();
    let text = format!("{name}\n").repeat(LINES);
    set_time(&write(path, &text), 1000 + name.len() as u64);
}

/// The line that a file consists of, or a complaint if it is not complete.
fn line_of(text: &str) -> String {
    let line = text
        .trim_matches('"')
        .split("\\n")
        .next()
        .unwrap()
        .to_owned();
    let complete = format!("{:?}", format!("{line}\n").repeat(LINES));
    if text == complete {
        line
    } else {
        format!("half of {line:?}")
    }
}

fn many_things(world: &World) {
    many_things_between(world, &world.path("a"), &there(world));
}

fn many_things_between(world: &World, here: &Path, there: &Path) {
    for name in [
        "f/new",
        "f/sub/replaced",
        "f/sub/both",
        "f/skipped",
        "f/deep/er/one",
        "two",
    ] {
        put(world, &here.join(name));
    }
    symlink("../two", here.join("f/link")).unwrap();
    fs::create_dir(here.join("f/empty")).unwrap();
    for name in ["f/sub/replaced", "f/sub/both", "f/skipped", "f/other"] {
        put(world, &there.join(name));
    }
}

/// The same things are also in an archive outside of the folders that these tests look at.
fn many_things_in_an_archive(world: &World) {
    many_things(world);
    fs::create_dir(world.path("c")).unwrap();
    pack(world, "x.tar", PackFormat::Tar);
}

fn pack(world: &World, name: &str, format: PackFormat) {
    let request = PackRequest {
        sources: vec![world.path("a/f"), world.path("a/two")],
        folder: world.path("c"),
        name: name.into(),
        format,
        level: PackLevel::Normal,
        password: None,
        replace: true,
    };
    world.done(world.engine().pack(request).unwrap());
}

fn transfer(world: &World, kind: TransferKind) {
    transfer_from(world, &world.path("a"), kind);
}

fn transfer_from(world: &World, folder: &Path, kind: TransferKind) {
    transfer_between(world, folder, &there(world), kind);
}

fn transfer_between(world: &World, here: &Path, there: &Path, kind: TransferKind) {
    let sources = [here.join("f"), here.join("two")];
    let plan = world.plan(kind, &sources, there);
    let snapshot = world.ready(plan);
    for (place, state) in snapshot.conflicts.iter().enumerate() {
        let name = state.conflict.target.file_name().unwrap().to_str().unwrap();
        let answer = match name {
            "replaced" => Answer::Replace,
            "both" => Answer::KeepBoth,
            "skipped" => Answer::Skip,
            _ => continue,
        };
        assert!(world.engine().answer_conflict(plan, 0, place, answer));
    }
    world.done(world.engine().start(plan).unwrap());
}

fn undo(world: &World) {
    world.done(world.engine().undo().unwrap());
}

fn go_on(world: &World) {
    for job in world.engine().interrupted() {
        world.engine().resume(job.id);
        world.done(job.id);
    }
}

/// Everything a person sees, except the trash.
type State = BTreeMap<PathBuf, (String, u32, i64)>;

fn state(world: &World) -> State {
    let mut state = State::new();
    for folder in [world.path("a"), world.path("b"), there(world)] {
        for (path, seen) in everything_in(&folder) {
            let path = Path::new(folder.file_name().unwrap()).join(path);
            // The date of a folder changes with everything that happens in it, and a link has the time
            // of its making.
            let (what, time) = match seen.what.as_str() {
                text if text.starts_with('"') => (line_of(text), seen.modified.0),
                _ => (seen.what, 0),
            };
            state.insert(path, (what, seen.mode, time));
        }
    }
    state
}

/// Says only what is different.
fn assert_same(now: &State, wanted: &State, at: &str) {
    let only = |some: &State, others: &State| -> Vec<String> {
        let own = some
            .iter()
            .filter(|(path, seen)| others.get(*path) != Some(*seen));
        own.map(|(path, seen)| format!("{}: {seen:?}", path.display()))
            .collect()
    };
    let (extra, missing) = (only(now, wanted), only(wanted, now));
    assert!(
        now == wanted,
        "{at}: there is {extra:#?} instead of {missing:#?}"
    );
}

/// The texts of all files, in the trash as well. Unfinished files do not count.
fn texts(world: &World) -> BTreeSet<String> {
    let roots = [world.path("a"), world.path("b"), world.path("data")];
    let roots = roots.into_iter().chain(world.second().map(Path::to_owned));
    let mut texts = BTreeSet::new();
    for root in roots {
        for (path, seen) in everything_in(&root) {
            let name = path.file_name().unwrap().to_string_lossy();
            // What comes out of an archive waits in a folder with such a name.
            let is_unfinished = path.iter().any(|name| {
                name.to_string_lossy()
                    .starts_with(".native-commander-part-")
            });
            if seen.what.starts_with('"') && !is_unfinished && !name.ends_with(".trashinfo") {
                texts.insert(line_of(&seen.what));
            }
        }
    }
    texts
}

// ---- The other process -------------------------------------------------------------------------

/// Not a test, but what the other process does.
#[test]
fn helper() {
    let Ok(task) = env::var("NC_TEST_TASK") else {
        return;
    };
    let second = env::var_os("NC_TEST_SECOND").map(PathBuf::from);
    let world = World::of_somebody_else(env::var_os("NC_TEST_FIRST").unwrap().into(), second);
    match SCENARIOS.iter().find(|scenario| scenario.name == task) {
        Some(scenario) => (scenario.act)(&world),
        None if task == "pack" => pack(&world, "x.tar.gz", PackFormat::TarGz),
        None if task == "write" => {
            let (folder, text) = (world.path("a"), "written ".repeat(300_000));
            let made = world
                .engine()
                .write_file(&folder, "new.txt".into(), text.into());
            world.done(made.unwrap());
        }
        None => go_on(&world),
    }
    std::process::exit(0);
}

/// Lets another process do something and kills it before its change number `last`. Returns whether it
/// came to its end before that.
fn run_until(world: &World, task: &str, last: usize) -> bool {
    let mut die = |child: i32| {
        // SAFETY: this process was started by this test and has not been waited for.
        unsafe { libc::kill(child, libc::SIGKILL) };
    };
    run_with(world, task, last, &mut die, &mut |_| {})
}

/// Lets another process do something. `at_last` is called with its number before its change number `last`,
/// and `at_call` with the number of the thread at the beginning and at the end of each system call after
/// that. Returns whether the process came to its end by itself.
fn run_with(
    world: &World,
    task: &str,
    last: usize,
    at_last: &mut dyn FnMut(i32),
    at_call: &mut dyn FnMut(i32),
) -> bool {
    let mut command = Command::new(env::current_exe().unwrap());
    command
        .args(["--exact", "helper", "--nocapture"])
        .env("NC_TEST_TASK", task)
        .env("NC_TEST_FIRST", world.path(""))
        .stdout(Stdio::null());
    if let Some(second) = world.second() {
        command.env("NC_TEST_SECOND", second);
    }
    if let Some(trash) = world.trash_kind.name() {
        command.env("NC_TEST_TRASH", trash);
    }
    if world.is_vague {
        command.env("NC_TEST_VAGUE", "1");
    }
    // SAFETY: the closure makes one system call, which is allowed between fork and exec.
    unsafe {
        command.pre_exec(|| match libc::ptrace(libc::PTRACE_TRACEME, 0, 0, 0) {
            -1 => Err(io::Error::last_os_error()),
            _ => Ok(()),
        });
    }
    let child = i32::try_from(command.spawn().unwrap().id()).unwrap();
    let mut changes = 0;
    let mut is_first_stop = true;
    loop {
        let mut status = 0;
        // Only the process that this thread has started, and its threads.
        // SAFETY: `status` can be written to.
        let thread = unsafe { libc::waitpid(-1, &mut status, libc::__WALL | libc::__WNOTHREAD) };
        assert!(thread > 0, "{}", io::Error::last_os_error());
        if !libc::WIFSTOPPED(status) {
            if thread != child {
                continue;
            }
            if libc::WIFEXITED(status) {
                assert_eq!(libc::WEXITSTATUS(status), 0, "{task} did not work");
                return true;
            }
            assert_eq!(libc::WTERMSIG(status), libc::SIGKILL);
            return false;
        }
        if mem::take(&mut is_first_stop) {
            let options =
                libc::PTRACE_O_TRACESYSGOOD | libc::PTRACE_O_TRACECLONE | libc::PTRACE_O_EXITKILL;
            // SAFETY: only sets options of the stopped process.
            unsafe { libc::ptrace(libc::PTRACE_SETOPTIONS, thread, 0, options) };
        }
        let signal = match libc::WSTOPSIG(status) {
            stop if stop == libc::SIGTRAP | 0x80 => {
                if changes < last {
                    changes += usize::from(is_about_to_change_something(thread));
                    if changes == last {
                        at_last(child);
                    }
                }
                if changes == last {
                    at_call(thread);
                }
                0
            }
            // New threads, and the start of the program.
            libc::SIGTRAP | libc::SIGSTOP => 0,
            other => other,
        };
        // SAFETY: only lets the stopped thread go on. If it was killed, this fails, which is fine.
        unsafe { libc::ptrace(libc::PTRACE_SYSCALL, thread, 0, signal) };
    }
}

/// The system call that a stopped thread is about to make: its number and what it is given.
fn call_of(thread: i32) -> Option<(i64, [u64; 6])> {
    // SAFETY: a struct of plain numbers, for which zeros are valid.
    let mut info: libc::ptrace_syscall_info = unsafe { mem::zeroed() };
    let size = mem::size_of_val(&info);
    // SAFETY: the system writes at most `size` bytes to `info`.
    unsafe { libc::ptrace(libc::PTRACE_GET_SYSCALL_INFO, thread, size, &raw mut info) };
    if info.op != libc::PTRACE_SYSCALL_INFO_ENTRY {
        return None;
    }
    // SAFETY: at the beginning of a call it is this part of the union.
    let call = unsafe { info.u.entry };
    Some((i64::try_from(call.nr).unwrap(), call.args))
}

/// Whether a stopped thread is at the beginning of a system call that changes files.
fn is_about_to_change_something(thread: i32) -> bool {
    let Some((number, args)) = call_of(thread) else {
        return false;
    };
    match number {
        libc::SYS_openat => args[2] & libc::O_CREAT as u64 != 0,
        libc::SYS_write | libc::SYS_pwrite64 => args[0] > 2,
        _ => [
            libc::SYS_renameat,
            libc::SYS_renameat2,
            libc::SYS_unlinkat,
            libc::SYS_mkdirat,
            libc::SYS_symlinkat,
            libc::SYS_linkat,
            libc::SYS_copy_file_range,
            libc::SYS_ioctl,
            libc::SYS_ftruncate,
            libc::SYS_fallocate,
            libc::SYS_fchmod,
            libc::SYS_fchmodat,
            libc::SYS_utimensat,
        ]
        .contains(&number),
    }
}

// ---- The tests ---------------------------------------------------------------------------------

/// The world before the scenario and how it looks then.
fn new_world(scenario: &Scenario) -> (World, State) {
    new_world_with(scenario, None)
}

fn new_world_with(scenario: &Scenario, trash: Option<TrashKind>) -> (World, State) {
    let mut world = if scenario.two_disks {
        World::with_two_disks()
    } else {
        World::new()
    };
    if let Some(trash) = trash {
        world = world.with_trash(trash);
    }
    (scenario.prepare)(&world);
    let before = state(&world);
    world.stop();
    (world, before)
}

/// What is true after every death, before anybody has done anything about it.
fn check_the_dead(world: &World, before: &BTreeSet<String>, deletes: bool, at: &str) {
    let now = texts(world);
    let odd: Vec<_> = now.difference(before).collect();
    assert!(odd.is_empty(), "{at}: a half file has a real name: {odd:?}");
    let lost: Vec<_> = before.difference(&now).collect();
    assert!(deletes || lost.is_empty(), "{at}: lost {lost:?}");
}

/// Kills the process before every single change.
fn die_everywhere(name: &str) {
    die_everywhere_with(name, None);
}

fn die_everywhere_with(name: &str, trash: Option<TrashKind>) {
    let scenario = SCENARIOS
        .iter()
        .find(|scenario| scenario.name == name)
        .unwrap();
    let deletes = name == "delete";
    let wanted = {
        let (mut world, _) = new_world_with(scenario, trash);
        world.restart();
        (scenario.act)(&world);
        state(&world)
    };
    for last in 1.. {
        let at = At(format!("{name}, dead before change {last}"));
        let (mut world, before) = new_world_with(scenario, trash);
        let known = texts(&world);
        let is_over = run_until(&world, name, last);
        check_the_dead(&world, &known, deletes, &at.0);
        world.restart();
        let found = world.engine().interrupted();
        assert!(found.len() <= 1, "{at}: {found:#?}");
        assert!(!is_over || found.is_empty(), "{at}: {found:#?}");
        let was_found = !found.is_empty();
        go_on(&world);
        assert!(world.engine().interrupted().is_empty(), "{at}");
        world.assert_tidy();
        check_the_dead(&world, &known, deletes, &at.0);
        let now = state(&world);
        if was_found || is_over {
            assert_same(&now, &wanted, &format!("{at}: not finished"));
        } else {
            // It died before it had begun, or after everything was done.
            assert!(now == before || now == wanted, "{at}: {now:#?}");
        }
        if now != before && !deletes {
            turn_back(&world, name);
            assert_same(&state(&world), &before, &format!("{at}: not undone"));
            world.assert_tidy();
        }
        if is_over {
            // A trash of the system needs no descriptions, so there is less to do.
            let least = match world.trash_kind {
                TrashKind::Ours => 15,
                _ => 6,
            };
            assert!(last > least, "{name} made only {last} changes");
            return;
        }

        // The same death, but now the person does not want to go on.
        let (mut world, before) = new_world_with(scenario, trash);
        run_until(&world, name, last);
        world.restart();
        for job in world.engine().interrupted() {
            world.engine().clean_up(job.id);
            let job = world.wait_until(job.id, |job| job.state.is_finished());
            assert_eq!(job.state, JobState::Cancelled, "{at}");
            assert!(job.failures.is_empty(), "{at}: {:#?}", job.failures);
        }
        world.assert_tidy();
        check_the_dead(&world, &known, deletes, &at.0);
        world.restart();
        assert!(world.engine().interrupted().is_empty(), "{at}");
        if !deletes {
            if state(&world) != before {
                turn_back(&world, name);
            }
            assert_same(
                &state(&world),
                &before,
                &format!("{at}: not undone after cleaning up"),
            );
        }
    }
}

/// Goes back to the world before the scenario.
fn turn_back(world: &World, name: &str) {
    let engine = world.engine();
    if name.starts_with("undo") {
        // An undo that was given up in the middle is still in the list. It comes to its end first.
        let job = engine.redo().unwrap_or_else(|| {
            undo(world);
            engine.redo().unwrap()
        });
        world.done(job);
    } else {
        if let (true, Some(job)) = (name.starts_with("redo"), engine.redo()) {
            world.done(job);
        }
        undo(world);
    }
}

/// Where a test is. Says so if it fails.
struct At(String);

impl std::fmt::Display for At {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.0)
    }
}

impl Drop for At {
    fn drop(&mut self) {
        if std::thread::panicking() {
            eprintln!("this was: {}", self.0);
        }
    }
}

/// The person lets the job go on, and it dies again.
fn die_twice(name: &str) {
    // All pairs would take minutes. NC_TEST_ALL=1 tries them all.
    let is_all = env::var_os("NC_TEST_ALL").is_some();
    die_twice_with(name, if is_all { 1 } else { 7 }, usize::MAX, false, None);
}

/// Every `step`th moment for the two deaths, the second one at most before change `most`. `is_vague`: the
/// numbers of files prove nothing. `trash`: another one than usual.
fn die_twice_with(name: &str, step: usize, most: usize, is_vague: bool, trash: Option<TrashKind>) {
    let scenario = SCENARIOS
        .iter()
        .find(|scenario| scenario.name == name)
        .unwrap();
    let deletes = name == "delete";
    let wanted = {
        let (mut world, _) = new_world_with(scenario, trash);
        world.restart();
        (scenario.act)(&world);
        state(&world)
    };
    for first in (step..).step_by(step) {
        for second in (1 + first % step..=most).step_by(step) {
            let at = At(format!(
                "{name}, dead before change {first} and then {second}"
            ));
            let (mut world, before) = new_world_with(scenario, trash);
            world.is_vague |= is_vague;
            let known = texts(&world);
            if run_until(&world, name, first) {
                return;
            }
            let is_over = run_until(&world, "go on", second);
            check_the_dead(&world, &known, deletes, &at.0);
            world.restart();
            let had_begun = !world.engine().interrupted().is_empty();
            go_on(&world);
            world.assert_tidy();
            let now = state(&world);
            if had_begun {
                assert_same(&now, &wanted, &at.0);
            } else {
                assert!(now == before || now == wanted, "{at}: {now:#?}");
            }
            if now != before && !deletes {
                turn_back(&world, name);
                assert_same(&state(&world), &before, &at.0);
            }
            if is_over {
                break;
            }
        }
    }
}

/// The first recovery brings back what had made room, and dies before it has written that down. Then the old
/// file has the name of the new one, and here also its size and date.
#[test]
fn what_came_back_is_not_taken_for_what_did_not_come() {
    die_twice_with("move", 1, 8, true, None);
}

#[test]
fn what_came_back_is_not_taken_for_a_copy() {
    die_twice_with("copy", 1, 8, true, None);
}

/// A trash of the system tells the name only afterwards. When the first recovery has found it, there is
/// never a moment in which no name is written down.
#[test]
fn what_was_found_in_the_trash_is_not_forgotten() {
    die_twice_with("undo a copy", 1, usize::MAX, false, Some(TrashKind::Finder));
}

/// Where a file gets its new name as a second one first, the first recovery can die just when the old file has
/// both its place and the trash.
#[cfg(target_os = "linux")]
#[test]
fn what_has_only_half_come_back_comes_back() {
    ops_common::plain::only_plain_calls();
    die_twice_with("move", 1, 8, true, None);
}

macro_rules! die_everywhere {
    ($($test:ident: $name:literal,)*) => {
        $(#[test]
        fn $test() {
            die_everywhere($name);
            die_twice($name);
        })*
    };
}

die_everywhere! {
    a_copy_survives_every_death: "copy",
    a_copy_to_another_disk_survives_every_death: "copy to another disk",
    a_move_survives_every_death: "move",
    a_move_to_another_disk_survives_every_death: "move to another disk",
    replacing_a_whole_folder_survives_every_death: "replace a whole folder",
    unpacking_survives_every_death: "unpack",
    the_undo_of_unpacking_survives_every_death: "undo of unpacking to another disk",
    the_trash_survives_every_death: "trash",
    deleting_survives_every_death: "delete",
    new_names_survive_every_death: "rename",
    locking_survives_every_death: "lock",
    opening_survives_every_death: "open",
    the_undo_of_locking_survives_every_death: "undo a lock",
    the_undo_of_a_copy_survives_every_death: "undo a copy",
    the_undo_of_a_move_survives_every_death: "undo a move to another disk",
    a_redo_survives_every_death: "redo a move to another disk",
}

/// A trash that chooses the names itself, as the one of macOS does, and tells them only afterwards.
macro_rules! die_everywhere_with_a_system_trash {
    ($($test:ident: $name:literal,)*) => {
        $(#[test]
        fn $test() {
            die_everywhere_with($name, Some(TrashKind::Odd));
        })*
    };
}

die_everywhere_with_a_system_trash! {
    the_trash_of_the_system_survives_every_death: "trash",
    a_move_survives_every_death_with_a_trash_of_the_system: "move",
    replacing_survives_every_death_with_a_trash_of_the_system: "replace a whole folder",
    an_undo_survives_every_death_with_a_trash_of_the_system: "undo a copy",
}

/// An archive cannot be continued. But there is never half of one, and an old one with this name is not lost.
#[test]
fn there_is_never_half_an_archive() {
    let new_world = || {
        let mut world = World::new();
        many_things_in_an_archive(&world);
        put(&world, &world.path("c/x.tar.gz"));
        world.stop();
        world
    };
    let archive = |world: &World| world.path("c/x.tar.gz");
    // Either the old one or a complete new one, and if that is there, the old one is in the trash.
    let check = |world: &World, before: &BTreeSet<String>, at: &str| {
        let lost: Vec<_> = before.difference(&texts(world)).cloned().collect();
        assert!(lost.is_empty(), "{at}: lost {lost:?}");
        if !exists(archive(world)) {
            return false;
        }
        let Ok(listing) = Listing::open(&archive(world), ReadOptions::default()) else {
            assert!(read(archive(world)).starts_with("c/x.tar.gz\n"), "{at}");
            return false;
        };
        assert_eq!(listing.len(), 2, "{at}");
        assert_eq!(
            archive::take_out(
                &archive(world).join("two"),
                &world.path("look"),
                1 << 20,
                &mut || true
            )
            .map(read),
            Ok(read(world.path("a/two"))),
            "{at}"
        );
        true
    };
    for last in 1.. {
        let at = format!("pack, dead before change {last}");
        let mut world = new_world();
        // The old archive is in none of the folders that are looked at. In the trash it is.
        let known = texts(&world);
        let is_over = run_until(&world, "pack", last);
        check(&world, &known, &at);
        world.restart();
        for job in world.engine().interrupted() {
            assert_eq!(job.kind, JobKind::Pack);
            world.engine().resume(job.id);
            let job = world.wait(job.id);
            assert!(job.state.is_finished(), "{at}: {job:#?}");
        }
        world.assert_tidy();
        let is_new = check(&world, &known, &at);
        if !is_new && !exists(archive(&world)) {
            assert_eq!(world.trash(), ["x.tar.gz"], "{at}");
        }
        if is_over {
            assert!(is_new);
            assert!(last > 8, "only {last} changes");
            return;
        }
    }
}

#[test]
fn a_file_from_the_memory_is_there_or_not() {
    for last in 1.. {
        let at = format!("write, dead before change {last}");
        let mut world = World::new();
        fs::create_dir_all(world.path("a")).unwrap();
        let is_over = run_until(&world, "write", last);
        world.restart();
        for job in world.engine().interrupted() {
            assert_eq!(job.kind, JobKind::WriteFile);
            world.engine().resume(job.id);
            let job = world.wait(job.id);
            assert!(job.state.is_finished(), "{at}: {job:#?}");
        }
        world.assert_tidy();
        let new = world.path("a/new.txt");
        if exists(&new) {
            assert_eq!(fs::metadata(new).unwrap().len(), 2_400_000, "{at}");
            world.done(world.engine().undo().unwrap());
        }
        assert!(names_in(&world.path("a")).is_empty(), "{at}");
        if is_over {
            assert!(last > 5, "only {last} changes");
            return;
        }
    }
}

// ---- A disk that goes away ---------------------------------------------------------------------

/// Takes the second disk away while another process works, and gives it back after a moment.
///
/// Its folder gets another name, so no path leads there. What the process has open there does not work
/// either: the tracer answers instead of the system that the disk cannot be read or written.
#[cfg(target_arch = "x86_64")]
mod away {
    use super::*;
    use std::collections::HashSet;
    use std::os::unix::ffi::OsStrExt;
    use std::os::unix::fs::FileExt;
    use std::time::{Duration, Instant};

    #[derive(Clone, Copy, PartialEq, Eq)]
    pub enum Trouble {
        /// It is not there for a moment, and nothing works.
        Away,
        /// It is a server, and the connection breaks in one single call.
        Break,
        /// Nothing is found there for a moment, but it is back as soon as somebody asks for it.
        Blink,
        /// It is back when somebody asks again, and goes away once more while the job looks at what it has
        /// done before.
        Twice,
    }

    pub struct Disk {
        trouble: Trouble,
        folder: PathBuf,
        hidden: PathBuf,
        /// Since when it is not there. `None` before and after that.
        since: Option<Instant>,
        /// How often somebody has asked whether it is there.
        asked: usize,
        /// The thread that asks just now.
        asking: Option<i32>,
        /// Threads in a call that must not work.
        refused: HashSet<i32>,
        pub refusals: usize,
    }

    impl Disk {
        pub fn new(folder: &Path, trouble: Trouble) -> Self {
            Self {
                trouble,
                folder: folder.to_owned(),
                hidden: folder.with_extension("away"),
                since: None,
                asked: 0,
                asking: None,
                refused: HashSet::new(),
                refusals: 0,
            }
        }

        pub fn go(&mut self) {
            if self.trouble != Trouble::Break {
                fs::rename(&self.folder, &self.hidden).unwrap();
            } else {
                self.hidden.clone_from(&self.folder);
            }
            self.since = Some(Instant::now());
        }

        pub fn come_back(&mut self) {
            if self.since.take().is_some() && self.trouble != Trouble::Break {
                fs::rename(&self.hidden, &self.folder).unwrap();
            }
        }

        /// The test itself answers whether the disk is there, by looking at its folder.
        fn is_asked_for(&self, thread: i32, number: i64, path: u64) -> bool {
            let mut text = vec![0; self.folder.as_os_str().len() + 1];
            number == libc::SYS_statx
                && fs::File::open(format!("/proc/{thread}/mem"))
                    .and_then(|memory| memory.read_exact_at(&mut text, path))
                    .is_ok()
                && text.pop() == Some(0)
                && text == self.folder.as_os_str().as_bytes()
        }

        /// The thread is at the beginning or at the end of a system call.
        pub fn watch(&mut self, thread: i32) {
            let Some((number, args)) = call_of(thread) else {
                if self.asking == Some(thread) {
                    self.asking = None;
                    if self.trouble == Trouble::Twice && self.asked == 3 {
                        self.go();
                    }
                }
                if self.refused.remove(&thread) {
                    let error = match self.trouble {
                        Trouble::Away => libc::EIO,
                        _ => libc::ETIMEDOUT,
                    };
                    change_registers(thread, |all| all.rax = -i64::from(error) as u64);
                }
                return;
            };
            if matches!(self.trouble, Trouble::Blink | Trouble::Twice) {
                if self.is_asked_for(thread, number, args[1]) {
                    self.asked += 1;
                    self.asking = Some(thread);
                    self.refusals += usize::from(self.since.is_some());
                    if self.trouble == Trouble::Blink || matches!(self.asked, 2 | 5) {
                        self.come_back();
                    }
                }
                return;
            }
            match self.since {
                None => return,
                Some(since) if since.elapsed() > Duration::from_millis(30) => {
                    return self.come_back();
                }
                Some(_) => {}
            }
            let is_there = |file: i32| {
                let link = format!("/proc/{thread}/fd/{file}");
                fs::read_link(link).is_ok_and(|path| path.starts_with(&self.hidden))
            };
            // Details that cannot be copied are a note and not a failure, so nobody would try again.
            let is_detail = [
                libc::SYS_fchmod,
                libc::SYS_fchown,
                libc::SYS_utimensat,
                libc::SYS_flistxattr,
                libc::SYS_fgetxattr,
                libc::SYS_fsetxattr,
            ]
            .contains(&number);
            if self.trouble == Trouble::Break && is_detail {
                return;
            }
            let of_mode = (number == libc::SYS_fchmodat)
                .then(|| file_behind(thread, args[1]))
                .flatten();
            let files = files_in(number).iter().map(|place| args[*place] as i32);
            if files.chain(of_mode).any(is_there) {
                // There is no call with this number, so nothing happens.
                change_registers(thread, |all| all.orig_rax = u64::MAX);
                self.refused.insert(thread);
                self.refusals += 1;
                if self.trouble == Trouble::Break {
                    self.since = None;
                }
            }
        }
    }

    impl Drop for Disk {
        fn drop(&mut self) {
            // So that the folder is removed even if the test has failed.
            if self.since.is_some() && self.trouble != Trouble::Break {
                let _ = fs::rename(&self.hidden, &self.folder);
            }
        }
    }

    /// The open file of a path like `/proc/self/fd/7`.
    fn file_behind(thread: i32, path: u64) -> Option<i32> {
        let mut text = [0; 32];
        let memory = fs::File::open(format!("/proc/{thread}/mem")).ok()?;
        memory.read_at(&mut text, path).ok()?;
        let text = text.split(|byte| *byte == 0).next()?;
        let number = text.strip_prefix(b"/proc/self/fd/")?;
        std::str::from_utf8(number).ok()?.parse().ok()
    }

    /// Which arguments of a system call are open files.
    fn files_in(number: i64) -> &'static [usize] {
        match number {
            libc::SYS_close | libc::SYS_dup | libc::SYS_fcntl => &[],
            libc::SYS_symlinkat => &[1],
            libc::SYS_renameat
            | libc::SYS_renameat2
            | libc::SYS_linkat
            | libc::SYS_copy_file_range => &[0, 2],
            libc::SYS_openat
            | libc::SYS_openat2
            | libc::SYS_read
            | libc::SYS_write
            | libc::SYS_pread64
            | libc::SYS_pwrite64
            | libc::SYS_getdents64
            | libc::SYS_newfstatat
            | libc::SYS_statx
            | libc::SYS_fstat
            | libc::SYS_fstatfs
            | libc::SYS_unlinkat
            | libc::SYS_mkdirat
            | libc::SYS_readlinkat
            | libc::SYS_utimensat
            | libc::SYS_ftruncate
            | libc::SYS_fallocate
            | libc::SYS_fchmod
            | libc::SYS_fchown
            | libc::SYS_fsync
            | libc::SYS_fdatasync
            | libc::SYS_syncfs
            | libc::SYS_sync_file_range
            | libc::SYS_ioctl
            | libc::SYS_lseek
            | libc::SYS_flistxattr
            | libc::SYS_fgetxattr
            | libc::SYS_fsetxattr => &[0],
            _ => &[],
        }
    }

    fn change_registers(thread: i32, change: impl FnOnce(&mut libc::user_regs_struct)) {
        // SAFETY: a struct of plain numbers, for which zeros are valid.
        let mut all: libc::user_regs_struct = unsafe { mem::zeroed() };
        // SAFETY: the thread is stopped, and the system writes exactly this struct.
        let got = unsafe { libc::ptrace(libc::PTRACE_GETREGS, thread, 0, &raw mut all) };
        assert_eq!(got, 0, "{}", io::Error::last_os_error());
        change(&mut all);
        // SAFETY: the same.
        let set = unsafe { libc::ptrace(libc::PTRACE_SETREGS, thread, 0, &raw const all) };
        assert_eq!(set, 0, "{}", io::Error::last_os_error());
    }

    /// Makes trouble before every single change. The job has to come to the same end by itself.
    pub fn go_away_everywhere(name: &str, trouble: Trouble) {
        let scenario = SCENARIOS
            .iter()
            .find(|scenario| scenario.name == name)
            .unwrap();
        let wanted = {
            let (mut world, _) = new_world(scenario);
            world.restart();
            (scenario.act)(&world);
            state(&world)
        };
        let mut refusals = 0;
        for last in 1.. {
            let at = At(format!("{name}, the disk went away before change {last}"));
            let (mut world, before) = new_world(scenario);
            let known = texts(&world);
            let disk = std::cell::RefCell::new(Disk::new(world.second().unwrap(), trouble));
            let (mut was_away, mut is_early) = (false, false);
            let jobs = world.path("state/jobs");
            let earlier = names_in(&jobs);
            let ended = run_with(
                &world,
                name,
                last,
                &mut |_| {
                    // Before the job has looked at its folder, a person is told that it is not there.
                    let mut new = names_in(&jobs);
                    new.retain(|name| !earlier.contains(name));
                    is_early = !new.iter().any(|name| {
                        let text = fs::read(jobs.join(name)).unwrap();
                        String::from_utf8_lossy(&text).contains(" volume ")
                    });
                    if !is_early {
                        was_away = true;
                        disk.borrow_mut().go();
                    }
                },
                &mut |thread| disk.borrow_mut().watch(thread),
            );
            if is_early {
                continue;
            }
            disk.borrow_mut().come_back();
            refusals += disk.borrow().refusals;
            assert!(ended, "{at}: it did not end");
            world.restart();
            assert!(world.engine().interrupted().is_empty(), "{at}");
            world.assert_tidy();
            let deletes = name.starts_with("delete");
            check_the_dead(&world, &known, deletes, &at.0);
            assert_same(&state(&world), &wanted, &at.0);
            if !deletes {
                turn_back(&world, name);
                assert_same(&state(&world), &before, &format!("{at}: not undone"));
                world.assert_tidy();
            }
            if !was_away {
                assert!(last > 8, "{name} made only {last} changes");
                // A trash of the system works with paths, and those do not lead anywhere then.
                let by_path = world.trash_kind != TrashKind::Ours && name.starts_with("trash");
                let least = match trouble {
                    Trouble::Blink | Trouble::Twice => 0,
                    _ => last / 2,
                };
                assert!(
                    by_path || refusals > least,
                    "{name}: only {refusals} calls were refused"
                );
                return;
            }
        }
    }
}

macro_rules! make_trouble_everywhere {
    ($($test:ident: $name:literal, $trouble:ident,)*) => {
        $(#[cfg(target_arch = "x86_64")]
        #[test]
        fn $test() {
            away::go_away_everywhere($name, away::Trouble::$trouble);
        })*
    };
}

make_trouble_everywhere! {
    a_copy_waits_for_its_disk: "copy to another disk", Away,
    a_move_waits_for_its_disk: "move to another disk", Away,
    a_move_waits_for_the_disk_of_its_sources: "move from another disk", Away,
    replacing_a_whole_folder_waits_for_its_disk: "replace a whole folder", Away,
    the_trash_waits_for_its_disk: "trash on another disk", Away,
    deleting_waits_for_its_disk: "delete on another disk", Away,
    new_names_wait_for_their_disk: "rename on another disk", Away,
    the_trash_survives_a_broken_connection: "trash on another disk", Break,
    deleting_survives_a_broken_connection: "delete on another disk", Break,
    new_names_survive_a_broken_connection: "rename on another disk", Break,
    an_undo_of_a_move_waits_for_its_disk: "undo a move to another disk", Away,
    a_redo_of_a_move_waits_for_its_disk: "redo a move to another disk", Away,
    an_undo_of_a_move_survives_a_broken_connection: "undo a move to another disk", Break,
    a_redo_of_a_move_survives_a_broken_connection: "redo a move to another disk", Break,
    a_copy_survives_a_short_absence: "copy to another disk", Blink,
    a_move_survives_a_short_absence: "move to another disk", Blink,
    a_move_survives_a_short_absence_of_its_sources: "move from another disk", Blink,
    replacing_a_whole_folder_survives_a_short_absence: "replace a whole folder", Blink,
    the_trash_survives_a_short_absence: "trash on another disk", Blink,
    deleting_survives_a_short_absence: "delete on another disk", Blink,
    an_undo_of_a_move_survives_a_short_absence: "undo a move to another disk", Blink,
    a_redo_of_a_move_survives_a_short_absence: "redo a move to another disk", Blink,
    a_copy_waits_twice: "copy to another disk", Twice,
    a_move_waits_twice: "move to another disk", Twice,
    a_move_waits_twice_for_its_sources: "move from another disk", Twice,
    replacing_a_whole_folder_waits_twice: "replace a whole folder", Twice,
    the_trash_waits_twice: "trash on another disk", Twice,
    deleting_waits_twice: "delete on another disk", Twice,
    an_undo_of_a_move_waits_twice: "undo a move to another disk", Twice,
    a_redo_of_a_move_waits_twice: "redo a move to another disk", Twice,
    locking_waits_for_its_disk: "lock on another disk", Away,
    opening_waits_for_its_disk: "open on another disk", Away,
    locking_survives_a_short_absence: "lock on another disk", Blink,
    opening_survives_a_short_absence: "open on another disk", Blink,
    locking_waits_twice: "lock on another disk", Twice,
    opening_waits_twice: "open on another disk", Twice,
    locking_survives_a_broken_connection: "lock on another disk", Break,
    opening_survives_a_broken_connection: "open on another disk", Break,
    a_copy_survives_a_broken_connection: "copy to another disk", Break,
    a_move_survives_a_broken_connection: "move to another disk", Break,
    a_move_survives_a_broken_connection_to_its_sources: "move from another disk", Break,
    replacing_a_whole_folder_survives_a_broken_connection: "replace a whole folder", Break,
}
