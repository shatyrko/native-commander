//! What the tests of the file operations share: temporary folders, an engine, and waiting.
//!
//! Everything happens in new temporary folders. The trash of the person is a folder among them.
//!
//! All tests can also run as if they were on another file system:
//! - `NC_TEST_PLAIN=1`: without the calls that only some file systems know (Linux only);
//! - `NC_TEST_VAGUE=1`: the numbers of files (inodes) prove nothing;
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
    Config, Engine, JobId, JobSnapshot, JobState, PlanId, PlanSnapshot, PlanState, Request,
    SystemVolumes, TransferKind, Volume, Volumes,
};
use tempfile::TempDir;

/// Longer than anything here should take, also on a busy machine.
const PATIENCE: Duration = Duration::from_secs(60);

type Tweak = Box<dyn Fn(&Path, &mut Volume) + Send + Sync>;

/// The real answers of the system, except that the second disk ends at its temporary folder. So its
/// trash is in there as well.
struct TestVolumes {
    second: Option<(PathBuf, u64)>,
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
        if std::env::var_os("NC_TEST_VAGUE").is_some() {
            volume.stable_ids = false;
        }
        if let Some(tweak) = &self.tweak {
            tweak(path, &mut volume);
        }
        volume
    }
}

pub struct World {
    first: PathBuf,
    second: Option<PathBuf>,
    /// The same folders, which disappear with this.
    temp: Vec<TempDir>,
    engine: Option<Engine>,
    pub notes: Arc<AtomicUsize>,
}

impl World {
    pub fn new() -> Self {
        let first = tempfile::tempdir().unwrap();
        for name in ["a", "b", "state", "data"] {
            fs::create_dir(first.path().join(name)).unwrap();
        }
        let mut world = Self {
            first: first.path().to_owned(),
            second: None,
            temp: vec![first],
            engine: None,
            notes: Arc::default(),
        };
        world.start(None);
        world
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
            first,
            second,
            temp: Vec::new(),
            engine: None,
            notes: Arc::default(),
        };
        world.start(None);
        world
    }

    /// Ends the engine and starts a new one, as if the program was closed and opened again.
    pub fn restart(&mut self) {
        self.start(None);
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
        let second = self.second.clone();
        config.volumes = Arc::new(TestVolumes {
            second: second.map(|path| {
                let device = fs::metadata(&path).unwrap().dev();
                (path, device)
            }),
            tweak,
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
        assert_eq!(names("files"), names("info"), "the trash is not in order");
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

/// Everything in a folder, by its path in there.
pub fn everything_in(folder: &Path) -> BTreeMap<PathBuf, Seen> {
    fn add(root: &Path, folder: &Path, all: &mut BTreeMap<PathBuf, Seen>) {
        for entry in fs::read_dir(folder).unwrap() {
            let path = entry.unwrap().path();
            let info = fs::symlink_metadata(&path).unwrap();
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
                mode: info.permissions().mode() & 0o7777,
                modified: (info.mtime(), info.mtime_nsec()),
            };
            all.insert(path.strip_prefix(root).unwrap().to_owned(), seen);
            if info.is_dir() {
                add(root, &path, all);
            }
        }
    }
    let mut all = BTreeMap::new();
    add(folder, folder, &mut all);
    all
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
mod plain {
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
