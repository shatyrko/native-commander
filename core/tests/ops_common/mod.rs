//! What the tests of the file operations share: temporary folders, an engine, and waiting.
//!
//! Everything happens in new temporary folders. The trash of the person is a folder among them.
//!
//! All tests can also run as if they were on another file system:
//! - `NC_TEST_PLAIN=1`: without the calls that only some file systems know (Linux only);
//! - `NC_TEST_VAGUE=1`: the numbers of files (inodes) prove nothing;
//! - `NC_TEST_REBOOT=1`: each start of the engine is one after a restart of the computer;
//! - `NC_TEST_TRASH=finder`: the system has a trash of its own, as macOS does, and `NC_TEST_TRASH=odd`: it
//!   never keeps the name of what it gets;
//! - `TMPDIR` chooses a real one.

#![allow(dead_code, clippy::unwrap_used)] // Each test file uses its own part of this.

use std::collections::BTreeMap;
use std::ffi::OsStr;
use std::fs;
use std::os::fd::{AsFd, BorrowedFd};
use std::os::unix::fs::{MetadataExt, PermissionsExt};
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::sync::atomic::{AtomicUsize, Ordering};
use std::time::{Duration, Instant};

use nc_core::ops::{
    Attached, Config, Engine, JobId, JobSnapshot, JobState, Manner, PlanId, PlanSnapshot,
    PlanState, Request, SystemTrash, SystemVolumes, TransferKind, Volume, Volumes,
};
use tempfile::TempDir;

/// Longer than anything here should take, also on a busy machine.
const PATIENCE: Duration = Duration::from_secs(60);

type Tweak = Box<dyn Fn(&Path, &mut Volume) + Send + Sync>;

/// The real answers of the system, except that the second disk ends at its temporary folder. So its
/// trash is in there as well.
struct TestVolumes {
    second: Option<(PathBuf, u64)>,
    is_vague: bool,
    tweak: Option<Tweak>,
}

impl Volumes for TestVolumes {
    fn of(&self, folder: BorrowedFd<'_>, path: &Path) -> Volume {
        let mut volume = SystemVolumes.of(folder.as_fd(), path);
        match &self.second {
            Some((root, device)) if volume.device == *device => volume.root.clone_from(root),
            // No test may ever put a trash at the top of a real disk.
            _ => volume.root = PathBuf::from("/nowhere"),
        }
        if self.is_vague {
            volume.stable_ids = false;
        }
        if let Some(tweak) = &self.tweak {
            tweak(path, &mut volume);
        }
        volume
    }

    /// The temporary folder stands for the whole disk. Tests take it away by giving it another name.
    fn is_there(&self, volume: &Attached) -> bool {
        volume.root == Path::new("/nowhere") || volume.root.exists()
    }
}

/// A trash like the one of macOS, but in the temporary folders of the test.
struct TestTrash {
    /// Each disk by its number, with its trash.
    folders: Vec<(u64, PathBuf)>,
    /// Also gives another name to what could keep its own.
    is_odd: bool,
    count: AtomicUsize,
}

impl SystemTrash for TestTrash {
    fn folder_for(&self, folder: &Path) -> Option<PathBuf> {
        let device = fs::metadata(folder).ok()?.dev();
        let known = self.folders.iter().find(|(known, _)| *known == device);
        known.map(|(_, trash)| trash.clone())
    }

    fn put(&self, path: &Path) -> std::io::Result<PathBuf> {
        let trash = self
            .folder_for(path.parent().unwrap())
            .ok_or(std::io::ErrorKind::CrossesDevices)?;
        fs::create_dir_all(&trash)?;
        let name = path.file_name().unwrap();
        let mut place = trash.join(name);
        if self.is_odd || exists(&place) {
            let mut other = name.to_owned();
            // Several processes may use the same trash, one after the other.
            loop {
                let number = self.count.fetch_add(1, Ordering::Relaxed);
                other.push(format!(" 12.30.{number}"));
                place = trash.join(&other);
                if !exists(&place) {
                    break;
                }
                other = name.to_owned();
            }
        }
        fs::rename(path, &place)?;
        Ok(place)
    }
}

/// Which trash the engine of a test finds.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum TrashKind {
    /// The one of freedesktop.org, on Linux.
    Ours,
    /// One of the system, which keeps a name if it can.
    Finder,
    /// One of the system that always chooses another name.
    Odd,
}

impl TrashKind {
    fn of_these_tests() -> Self {
        match std::env::var("NC_TEST_TRASH").as_deref() {
            Ok("finder") => Self::Finder,
            Ok("odd") => Self::Odd,
            Ok(other) => panic!("NC_TEST_TRASH={other}?"),
            Err(_) => Self::Ours,
        }
    }

    /// What another process of the test has to have in `NC_TEST_TRASH`.
    pub fn name(self) -> Option<&'static str> {
        match self {
            Self::Ours => None,
            Self::Finder => Some("finder"),
            Self::Odd => Some("odd"),
        }
    }
}

pub struct World {
    pub trash_kind: TrashKind,
    first: PathBuf,
    second: Option<PathBuf>,
    /// The same folders, which disappear with this.
    temp: Vec<TempDir>,
    engine: Option<Engine>,
    pub notes: Arc<AtomicUsize>,
    /// How long a copy rests after each part of a file.
    pub rest: Duration,
    /// How much of a large file is made safe at once. `None`: as usual.
    pub part_size: Option<u64>,
    is_other_boot: bool,
    /// The numbers of files prove nothing, also for other processes.
    pub is_vague: bool,
}

impl World {
    pub fn new() -> Self {
        let first = tempfile::tempdir().unwrap();
        for name in ["a", "b", "state", "data"] {
            fs::create_dir(first.path().join(name)).unwrap();
        }
        let mut world = Self {
            trash_kind: TrashKind::of_these_tests(),
            first: first.path().to_owned(),
            second: None,
            temp: vec![first],
            engine: None,
            notes: Arc::default(),
            rest: Duration::ZERO,
            part_size: None,
            is_other_boot: false,
            is_vague: std::env::var_os("NC_TEST_VAGUE").is_some(),
        };
        world.start(None);
        world
    }

    /// With a trash on every system. The usual one of these tests does not exist on macOS.
    pub fn with_some_trash() -> Self {
        let world = Self::new();
        if cfg!(target_os = "macos") && world.trash_kind == TrashKind::Ours {
            world.with_trash(TrashKind::Finder)
        } else {
            world
        }
    }

    /// With another trash than the other tests of this run.
    pub fn with_trash(mut self, kind: TrashKind) -> Self {
        self.trash_kind = kind;
        self.start(None);
        self
    }

    /// With a second file system in the memory of the computer.
    #[cfg(target_os = "linux")]
    pub fn with_two_disks() -> Self {
        let mut world = Self::new();
        let second = tempfile::tempdir_in("/dev/shm").unwrap();
        let device = |path: &Path| fs::metadata(path).unwrap().dev();
        assert_ne!(device(second.path()), device(&world.first));
        world.second = Some(second.path().to_owned());
        world.temp.push(second);
        world.start(None);
        world
    }

    /// The world of another process, which also removes the folders.
    pub fn of_somebody_else(first: PathBuf, second: Option<PathBuf>) -> Self {
        let mut world = Self {
            trash_kind: TrashKind::of_these_tests(),
            first,
            second,
            temp: Vec::new(),
            engine: None,
            notes: Arc::default(),
            rest: Duration::ZERO,
            part_size: None,
            is_other_boot: false,
            is_vague: std::env::var_os("NC_TEST_VAGUE").is_some(),
        };
        world.start(None);
        world
    }

    /// Ends the engine and starts a new one, as if the program was closed and opened again.
    pub fn restart(&mut self) {
        self.start(None);
    }

    /// The same, but the computer was restarted in between: the disk may have lost what it had not
    /// confirmed.
    pub fn restart_computer(&mut self) {
        self.is_other_boot = true;
        self.start(None);
        self.is_other_boot = false;
    }

    /// The same with other answers about disks.
    pub fn restart_with(&mut self, tweak: impl Fn(&Path, &mut Volume) + Send + Sync + 'static) {
        self.start(Some(Box::new(tweak)));
    }

    fn start(&mut self, tweak: Option<Tweak>) {
        // The old one first: two engines at once would be two windows of the program.
        self.engine = None;
        #[cfg(target_os = "linux")]
        if std::env::var_os("NC_TEST_PLAIN").is_some() {
            plain::only_plain_calls();
        }
        let notes = self.notes.clone();
        let mut config = Config::new(self.path("state"), self.path("data"), move || {
            notes.fetch_add(1, Ordering::Relaxed);
        });
        config.rest = self.rest;
        config.part_size = self.part_size.unwrap_or(config.part_size);
        config.look_again = Duration::from_millis(1);
        if self.is_other_boot || std::env::var_os("NC_TEST_REBOOT").is_some() {
            static STARTS: AtomicUsize = AtomicUsize::new(0);
            let number = STARTS.fetch_add(1, Ordering::Relaxed);
            config.boot = format!("{} {number}", std::process::id());
        }
        let second = self.second.clone();
        config.volumes = Arc::new(TestVolumes {
            second: second.map(|path| {
                // Some tests hide it under this other name.
                let found = fs::metadata(&path)
                    .or_else(|_| fs::metadata(path.with_extension("away")))
                    .unwrap();
                (path, found.dev())
            }),
            is_vague: self.is_vague,
            tweak,
        });
        // Never the real one: on macOS that would be the trash of whoever runs the tests.
        config.system_trash = (self.trash_kind != TrashKind::Ours).then(|| {
            let device = |path: &Path| fs::metadata(path).unwrap().dev();
            let mut folders = vec![(device(&self.first), self.path("data/Trash/files"))];
            if let Some(second) = self.second.as_ref().filter(|it| it.exists()) {
                let open = fs::File::open(second).unwrap();
                // A test that takes the root away means a disk without a trash.
                if config.volumes.of(open.as_fd(), second).root != Path::new("/nowhere") {
                    folders.push((device(second), second.join(".Trashes/501")));
                }
            }
            let trash: Arc<dyn SystemTrash> = Arc::new(TestTrash {
                folders,
                is_odd: self.trash_kind == TrashKind::Odd,
                count: AtomicUsize::new(0),
            });
            trash
        });
        self.engine = Some(Engine::new(config));
    }

    /// The folder on the second disk.
    pub fn second(&self) -> Option<&Path> {
        self.second.as_deref()
    }

    pub fn stop(&mut self) {
        self.engine = None;
    }

    pub fn engine(&self) -> &Engine {
        self.engine.as_ref().unwrap()
    }

    pub fn path(&self, path: impl AsRef<Path>) -> PathBuf {
        self.first.join(path)
    }

    /// A path on the second disk.
    pub fn far(&self, path: impl AsRef<Path>) -> PathBuf {
        self.second.as_ref().unwrap().join(path)
    }

    pub fn write(&self, path: impl AsRef<Path>, text: &str) -> PathBuf {
        write(&self.path(path), text)
    }

    pub fn plan(&self, kind: TransferKind, sources: &[PathBuf], to: &Path) -> PlanId {
        let request = Request {
            kind,
            sources: sources.to_vec(),
            destination: to.to_owned(),
            new_name: None,
            manner: Manner::default(),
        };
        self.engine().plan(request).unwrap()
    }

    /// A plan that is not the usual one.
    pub fn plan_with(
        &self,
        kind: TransferKind,
        sources: &[PathBuf],
        to: &Path,
        manner: Manner,
    ) -> PlanId {
        let request = Request {
            kind,
            sources: sources.to_vec(),
            destination: to.to_owned(),
            new_name: None,
            manner,
        };
        self.engine().plan(request).unwrap()
    }

    /// Waits until a plan knows everything.
    pub fn ready(&self, plan: PlanId) -> PlanSnapshot {
        let started = Instant::now();
        loop {
            let snapshot = self.engine().plan_snapshot(plan).unwrap();
            if snapshot.state != PlanState::Counting {
                return snapshot;
            }
            assert!(started.elapsed() < PATIENCE, "the plan is never ready");
            std::thread::sleep(Duration::from_millis(1));
        }
    }

    pub fn wait_until(&self, job: JobId, wanted: impl Fn(&JobSnapshot) -> bool) -> JobSnapshot {
        let started = Instant::now();
        loop {
            let snapshot = self.engine().job(job).unwrap();
            if wanted(&snapshot) {
                return snapshot;
            }
            assert!(started.elapsed() < PATIENCE, "still waiting: {snapshot:#?}");
            std::thread::sleep(Duration::from_millis(1));
        }
    }

    /// Waits until a job has ended or needs an answer.
    pub fn wait(&self, job: JobId) -> JobSnapshot {
        self.wait_until(job, |job| {
            job.state.is_finished() || job.state == JobState::NeedsAnswer
        })
    }

    /// Waits for a job that should have no trouble.
    pub fn done(&self, job: JobId) -> JobSnapshot {
        let snapshot = self.wait(job);
        assert_eq!(snapshot.state, JobState::Done, "{snapshot:#?}");
        snapshot
    }

    /// Plans, starts at once, and waits.
    pub fn transfer(&self, kind: TransferKind, sources: &[PathBuf], to: &Path) -> JobSnapshot {
        let plan = self.plan(kind, sources, to);
        self.wait(self.engine().start(plan).unwrap())
    }

    pub fn copy(&self, sources: &[PathBuf], to: &Path) -> JobSnapshot {
        self.transfer(TransferKind::Copy, sources, to)
    }

    pub fn move_to(&self, sources: &[PathBuf], to: &Path) -> JobSnapshot {
        self.transfer(TransferKind::Move, sources, to)
    }

    /// No unfinished file is anywhere, and every file in the trash has its description.
    pub fn assert_tidy(&self) {
        for root in [Some(&self.first), self.second.as_ref()] {
            root.into_iter()
                .for_each(|root| assert_nothing_unfinished(root));
        }
        let names = |folder: &str| {
            let mut names: Vec<String> = fs::read_dir(self.path("data/Trash").join(folder))
                .into_iter()
                .flatten()
                .map(|entry| entry.unwrap().file_name().to_string_lossy().into_owned())
                .map(|name| name.trim_end_matches(".trashinfo").to_owned())
                .collect();
            names.sort();
            names
        };
        if self.trash_kind == TrashKind::Ours {
            assert_eq!(names("files"), names("info"), "the trash is not in order");
        }
    }

    /// The names of the things in the trash of the person.
    pub fn trash(&self) -> Vec<String> {
        names_in(&self.path("data/Trash/files"))
    }
}

fn assert_nothing_unfinished(folder: &Path) {
    // Some tests make folders that cannot be read.
    for entry in fs::read_dir(folder).into_iter().flatten() {
        let entry = entry.unwrap();
        let name = entry.file_name().to_string_lossy().into_owned();
        assert!(
            !name.starts_with(".native-commander-"),
            "left over: {:?}",
            entry.path()
        );
        if entry.file_type().unwrap().is_dir() {
            assert_nothing_unfinished(&entry.path());
        }
    }
}

pub fn write(path: &Path, text: &str) -> PathBuf {
    fs::create_dir_all(path.parent().unwrap()).unwrap();
    fs::write(path, text).unwrap();
    path.to_owned()
}

pub fn read(path: impl AsRef<Path>) -> String {
    let path = path.as_ref();
    fs::read_to_string(path).unwrap_or_else(|error| panic!("{}: {error}", path.display()))
}

/// Whether there is anything with this name, also a link that leads nowhere.
pub fn exists(path: impl AsRef<Path>) -> bool {
    fs::symlink_metadata(path).is_ok()
}

pub fn names_in(folder: &Path) -> Vec<String> {
    let mut names: Vec<String> = fs::read_dir(folder)
        .into_iter()
        .flatten()
        .map(|entry| entry.unwrap().file_name().to_string_lossy().into_owned())
        .collect();
    names.sort();
    names
}

/// One thing in a folder as a person would describe it.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Seen {
    pub what: String,
    pub mode: u32,
    pub modified: (i64, i64),
}

/// Everything in a folder, by its path in there. What is locked is opened for the look.
pub fn everything_in(folder: &Path) -> BTreeMap<PathBuf, Seen> {
    fn add(root: &Path, folder: &Path, all: &mut BTreeMap<PathBuf, Seen>) {
        for entry in fs::read_dir(folder).unwrap() {
            let path = entry.unwrap().path();
            let info = fs::symlink_metadata(&path).unwrap();
            let mode = info.permissions().mode() & 0o7777;
            let is_locked = !info.is_symlink() && mode & 0o400 == 0;
            let is_locked = is_locked || info.is_dir() && mode & 0o100 == 0;
            if is_locked {
                set_mode(&path, 0o700);
            }
            let what = if info.is_symlink() {
                format!("link to {}", fs::read_link(&path).unwrap().display())
            } else if info.is_dir() {
                "folder".to_owned()
            } else if info.is_file() {
                format!("{:?}", String::from_utf8_lossy(&fs::read(&path).unwrap()))
            } else {
                "special".to_owned()
            };
            let seen = Seen {
                what,
                mode,
                modified: (info.mtime(), info.mtime_nsec()),
            };
            all.insert(path.strip_prefix(root).unwrap().to_owned(), seen);
            if info.is_dir() {
                add(root, &path, all);
            }
            if is_locked {
                set_mode(&path, mode);
            }
        }
    }
    let mut all = BTreeMap::new();
    add(folder, folder, &mut all);
    all
}

/// Opens all folders again, so that they can be removed.
fn open_all(folder: &Path) {
    for entry in fs::read_dir(folder).into_iter().flatten().flatten() {
        if entry.file_type().is_ok_and(|kind| kind.is_dir()) {
            let path = entry.path();
            if fs::metadata(&path).is_ok_and(|info| info.permissions().mode() & 0o700 != 0o700) {
                set_mode(&path, 0o700);
            }
            open_all(&path);
        }
    }
}

impl Drop for World {
    fn drop(&mut self) {
        self.stop();
        for folder in &self.temp {
            open_all(folder.path());
        }
    }
}

/// Sets the time of the last change, in seconds since 1970.
pub fn set_time(path: &Path, seconds: u64) {
    let time = std::time::UNIX_EPOCH + Duration::new(seconds, 123_456_789);
    fs::File::open(path).unwrap().set_modified(time).unwrap();
}

pub fn set_mode(path: &Path, mode: u32) {
    fs::set_permissions(path, fs::Permissions::from_mode(mode)).unwrap();
}

/// Tests that need a file nobody may read make no sense for the administrator, who may read all.
pub fn is_root() -> bool {
    fs::metadata("/proc/self").is_ok_and(|info| info.uid() == 0)
}

pub fn name(text: &str) -> &OsStr {
    OsStr::new(text)
}

#[cfg(target_os = "linux")]
pub mod plain {
    use std::cell::Cell;
    use std::io;
    use std::mem::offset_of;

    use libc::{seccomp_data, sock_filter, sock_fprog};

    /// From now on, this thread and all that it starts live on a system that cannot rename without
    /// replacing, exchange names, share blocks, or copy by itself.
    pub fn only_plain_calls() {
        thread_local!(static DONE: Cell<bool> = const { Cell::new(false) });
        if DONE.replace(true) {
            return;
        }
        let step = |code: u32, k: usize, yes: u8, no: u8| sock_filter {
            code: u16::try_from(code).unwrap(),
            jt: yes,
            jf: no,
            k: u32::try_from(k).unwrap(),
        };
        let load = |offset: usize| step(libc::BPF_LD | libc::BPF_W | libc::BPF_ABS, offset, 0, 0);
        let is =
            |what: usize, yes, no| step(libc::BPF_JMP | libc::BPF_JEQ | libc::BPF_K, what, yes, no);
        let answer = |what: u32| step(libc::BPF_RET | libc::BPF_K, what as usize, 0, 0);
        let fail = |error: i32| answer(libc::SECCOMP_RET_ERRNO | error.unsigned_abs());
        let number = |call: libc::c_long| usize::try_from(call).unwrap();
        // The lower half of an argument, on computers that store that half first.
        let argument = |index: usize| offset_of!(seccomp_data, args) + 8 * index;
        let mut filter = [
            load(offset_of!(seccomp_data, nr)),
            is(number(libc::SYS_renameat2), 3, 0),
            is(number(libc::SYS_ioctl), 5, 0),
            is(number(libc::SYS_copy_file_range), 7, 0),
            answer(libc::SECCOMP_RET_ALLOW),
            // A renaming with any wish.
            load(argument(4)),
            is(0, 6, 0),
            fail(libc::EINVAL),
            // Only the ioctl that shares blocks.
            load(argument(1)),
            is(libc::FICLONE as usize, 0, 3),
            fail(libc::EOPNOTSUPP),
            fail(libc::ENOSYS),
            fail(libc::ENOSYS),
            answer(libc::SECCOMP_RET_ALLOW),
        ];
        let program = sock_fprog {
            len: u16::try_from(filter.len()).unwrap(),
            filter: filter.as_mut_ptr(),
        };
        // SAFETY: `program` and the filter in it are alive during the calls. They only take rights away
        // from this thread.
        let result = unsafe {
            libc::prctl(libc::PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)
                | libc::prctl(libc::PR_SET_SECCOMP, libc::SECCOMP_MODE_FILTER, &program)
        };
        assert_eq!(result, 0, "{}", io::Error::last_os_error());
    }
}
