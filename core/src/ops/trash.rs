//! The trash as freedesktop.org describes it, so that every other program finds what we put there.
//!
//! <https://specifications.freedesktop.org/trash-spec/latest/>
//!
//! macOS has a trash of its own, which only the system may fill: see [`SystemTrash`].
//!
//! Nothing is ever copied into a trash: a file goes to a trash on its own file system or to none. The
//! caller then has to ask the person. Nothing here deletes instead.

use std::collections::HashMap;
use std::ffi::{OsStr, OsString};
use std::os::fd::OwnedFd;
use std::os::unix::ffi::OsStrExt;
use std::path::{Path, PathBuf};
use std::rc::Rc;
use std::sync::Arc;

use rustix::fs::{Access, AtFlags, accessat};
use rustix::io::Errno;

use super::names::{free_names, shortened};
use super::sys::{self, Info, Result};
use super::volume::Volume;

const INFO_ENDING: &str = ".trashinfo";
/// So that the name with its ending and a number still fits.
const LONGEST_NAME: usize = 255 - INFO_ENDING.len();

/// A trash that belongs to the system. It takes things by their path, chooses the name in the trash
/// itself, and tells only afterwards where they are.
pub trait SystemTrash: Send + Sync {
    /// The trash for the things in this folder. `None` if there is none for them.
    fn folder_for(&self, folder: &Path) -> Option<PathBuf>;

    /// Moves something there and returns where it is now. A link is moved itself, not what it leads to.
    /// The error `CrossesDevices` says that there is no trash for it.
    fn put(&self, path: &Path) -> std::io::Result<PathBuf>;
}

/// The trash of this system, if it has one of its own.
#[cfg(target_os = "macos")]
pub fn of_the_system() -> Option<Arc<dyn SystemTrash>> {
    Some(Arc::new(super::trash_mac::FinderTrash))
}

/// The trash of this system, if it has one of its own.
#[cfg(not(target_os = "macos"))]
pub fn of_the_system() -> Option<Arc<dyn SystemTrash>> {
    None
}

/// Where deleted things go.
#[derive(Clone)]
pub struct Trashes {
    /// The folder in which the trash of the person is: `XDG_DATA_HOME`. Not used if the system has its
    /// own trash.
    pub home: PathBuf,
    pub system: Option<Arc<dyn SystemTrash>>,
}

/// All trash folders that were needed so far.
pub struct Trash {
    trashes: Trashes,
    /// By the number of the file system. An error says why it has none.
    cans: HashMap<u64, Result<Rc<AnyCan>>>,
    /// The last folder something was taken from, and its path without links.
    last: Option<(PathBuf, PathBuf)>,
}

/// A trash folder that is filled by us or by the system.
pub enum AnyCan {
    Ours(Can),
    System(SystemCan),
}

/// A trash folder that only the system fills.
pub struct SystemCan {
    trash: Arc<dyn SystemTrash>,
    folder: PathBuf,
}

/// One trash folder.
#[derive(Debug)]
pub struct Can {
    files: OwnedFd,
    info: OwnedFd,
    path: PathBuf,
    /// Where its file system is attached. `None` for the trash of the person, which stores full paths.
    top: Option<PathBuf>,
}

/// Where something is in the trash.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Place {
    pub file: PathBuf,
    /// Its description. Empty in a trash of the system, which has none.
    pub info: PathBuf,
}

impl Place {
    fn without_description(file: PathBuf) -> Self {
        Self {
            file,
            info: PathBuf::new(),
        }
    }
}

/// Hears where something will be before it goes there, and that it did not go there after all.
pub trait Witness {
    fn before(&mut self, place: &Place);
    /// After this error nobody knows whether it went there, because the disk did not answer any more. Then
    /// everything stays as it is.
    fn is_unsure(&mut self, error: Errno) -> bool;
    fn not_after_all(&mut self);
    /// It went to another place than was said before.
    fn in_fact(&mut self, place: &Place);
}

impl Trashes {
    /// Whether there would be a trash for the things in a folder. Makes nothing.
    pub fn is_possible(&self, folder: &Path, volume: &Volume) -> bool {
        if let Some(system) = &self.system {
            return system.folder_for(folder).is_some();
        }
        if !cfg!(target_os = "linux") {
            return false;
        }
        if device_near(&self.home) == Some(volume.device) {
            return true;
        }
        if !volume.may_have_trash() {
            return false;
        }
        let Ok(top) = sys::open_folder(&volume.root) else {
            return false;
        };
        if !sys::info_of(&top).is_ok_and(|info| info.device == volume.device) {
            return false;
        }
        if shared_folder(&top).is_some() {
            return true;
        }
        match sys::info_at(&top, &own_name()) {
            Ok(info) => is_mine(&info),
            Err(_) => accessat(
                &top,
                ".",
                Access::WRITE_OK | Access::EXEC_OK,
                AtFlags::EACCESS,
            )
            .is_ok(),
        }
    }
}

impl Trash {
    pub fn new(trashes: Trashes) -> Self {
        Self {
            trashes,
            cans: HashMap::new(),
            last: None,
        }
    }

    /// The trash for the things in this folder. Made if it can be made.
    pub fn for_folder(
        &mut self,
        device: u64,
        path: &Path,
        volume: impl FnOnce() -> Volume,
    ) -> Result<Rc<AnyCan>> {
        let Trashes { home, system } = &self.trashes;
        self.cans
            .entry(device)
            .or_insert_with(|| {
                if let Some(trash) = system {
                    let none = || sys::open_folder(path).err().unwrap_or(Errno::OPNOTSUPP);
                    let can = SystemCan {
                        trash: trash.clone(),
                        folder: trash.folder_for(path).ok_or_else(none)?,
                    };
                    return Ok(Rc::new(AnyCan::System(can)));
                }
                let can = if device_near(home) == Some(device) {
                    open_home(home)
                } else {
                    match volume() {
                        volume if volume.may_have_trash() => open_top(&volume.root, device),
                        _ => Err(Errno::OPNOTSUPP),
                    }
                };
                can.map(|can| Rc::new(AnyCan::Ours(can)))
            })
            .clone()
    }

    /// The path without links of something in a folder.
    pub fn real_path(&mut self, folder: &Path, name: &OsStr) -> PathBuf {
        if self.last.as_ref().is_none_or(|(known, _)| known != folder) {
            let real = folder.canonicalize().unwrap_or_else(|_| folder.to_owned());
            self.last = Some((folder.to_owned(), real));
        }
        match &self.last {
            Some((_, real)) => real.join(name),
            None => folder.join(name),
        }
    }
}

/// The file system of a folder, or of the closest one above it that exists.
fn device_near(path: &Path) -> Option<u64> {
    path.ancestors()
        .find_map(|folder| sys::open_folder(folder).ok())
        .and_then(|folder| sys::info_of(folder).ok())
        .map(|info| info.device)
}

fn user() -> u32 {
    rustix::process::getuid().as_raw()
}

fn own_name() -> OsString {
    OsString::from(format!(".Trash-{}", user()))
}

fn is_mine(info: &Info) -> bool {
    info.is_folder() && info.owner == user()
}

#[cfg(target_os = "linux")]
fn open_home(home: &Path) -> Result<Can> {
    use std::os::unix::fs::DirBuilderExt;
    std::fs::DirBuilder::new()
        .recursive(true)
        .mode(0o700)
        .create(home)
        .map_err(|error| Errno::from_io_error(&error).unwrap_or(Errno::IO))?;
    let folder = sys::open_folder(home)?;
    let name = OsStr::new("Trash");
    make_if_missing(&folder, name)?;
    // The person may have made this one a link to another place, as long as it is the same disk.
    let path = home.join(name);
    let trash = sys::open_folder(&path)?;
    if sys::info_of(&trash)?.device != sys::info_of(&folder)?.device {
        return Err(Errno::XDEV);
    }
    Can::open(&trash, path, None)
}

/// Other systems have no such trash.
#[cfg(not(target_os = "linux"))]
fn open_home(_: &Path) -> Result<Can> {
    Err(Errno::OPNOTSUPP)
}

/// The trash of a file system that is not the one of the home folder.
fn open_top(root: &Path, device: u64) -> Result<Can> {
    if !cfg!(target_os = "linux") {
        return Err(Errno::OPNOTSUPP);
    }
    let top = sys::open_folder(root)?;
    // Part of a file system that is attached somewhere else has no top folder of its own.
    if sys::info_of(&top)?.device != device {
        return Err(Errno::XDEV);
    }
    if let Some(shared) = shared_folder(&top) {
        let name = OsString::from(user().to_string());
        let path = root.join(".Trash").join(&name);
        if let Ok(can) = open_own(&shared, &name, path, root) {
            return Ok(can);
        }
    }
    let name = own_name();
    let path = root.join(&name);
    open_own(&top, &name, path, root)
}

/// The `.Trash` that an administrator made for everybody. It must be a real folder with the sticky bit,
/// otherwise somebody could have put it there to collect the files of others.
fn shared_folder(top: &OwnedFd) -> Option<OwnedFd> {
    let shared = sys::open_folder_at(top, OsStr::new(".Trash")).ok()?;
    let info = sys::info_of(&shared).ok()?;
    (info.mode & 0o1000 != 0).then_some(shared)
}

fn open_own(folder: &OwnedFd, name: &OsStr, path: PathBuf, root: &Path) -> Result<Can> {
    make_if_missing(folder, name)?;
    let own = sys::open_folder_at(folder, name)?;
    if !is_mine(&sys::info_of(&own)?) {
        return Err(Errno::PERM);
    }
    Can::open(&own, path, Some(root.to_owned()))
}

fn make_if_missing(folder: &OwnedFd, name: &OsStr) -> Result<()> {
    match sys::create_folder(folder, name, 0o700) {
        Err(Errno::EXIST) => Ok(()),
        other => other,
    }
}

impl AnyCan {
    /// Whether a path is in this trash already, or has this trash inside.
    pub fn touches(&self, path: &Path) -> bool {
        let trash = match self {
            Self::Ours(can) => &can.path,
            Self::System(can) => &can.folder,
        };
        let trash = trash.canonicalize().unwrap_or_else(|_| trash.clone());
        path.starts_with(&trash) || trash.starts_with(path)
    }

    /// Moves something to the trash. `path` is its full path without links.
    pub fn put(
        &self,
        folder: &OwnedFd,
        name: &OsStr,
        path: &Path,
        witness: &mut dyn Witness,
    ) -> Result<Place> {
        match self {
            Self::Ours(can) => can.put(folder, name, path, witness),
            Self::System(can) => can.put(name, path, witness),
        }
    }

    /// See [`Can::exchange`]. The system knows no such thing.
    pub fn exchange(
        &self,
        folder: &OwnedFd,
        new: &OsStr,
        name: &OsStr,
        path: &Path,
        witness: &mut dyn Witness,
    ) -> Result<Option<Place>> {
        match self {
            Self::Ours(can) => can.exchange(folder, new, name, path, witness),
            Self::System(_) => Ok(None),
        }
    }
}

impl SystemCan {
    /// The journal has to say where something goes before it goes there, but the system tells the name
    /// only afterwards. So the journal gets the likely name first and the right one then. If a crash
    /// comes in between, the recovery looks through the trash.
    fn put(&self, name: &OsStr, path: &Path, witness: &mut dyn Witness) -> Result<Place> {
        let likely = Place::without_description(self.folder.join(name));
        witness.before(&likely);
        match self.trash.put(path) {
            // An empty answer: the system does not say where it is.
            Ok(file) if file == likely.file || file.as_os_str().is_empty() => Ok(likely),
            Ok(file) => {
                let place = Place::without_description(file);
                witness.in_fact(&place);
                Ok(place)
            }
            Err(error) => {
                // The system works with the path. If the disk has just gone away, it may give any reason.
                let error = match std::fs::symlink_metadata(path) {
                    Err(gone) => Errno::from_io_error(&gone),
                    Ok(_) => Errno::from_io_error(&error),
                };
                let error = error.unwrap_or(Errno::IO);
                if !witness.is_unsure(error) {
                    witness.not_after_all();
                }
                Err(error)
            }
        }
    }
}

impl Can {
    fn open(trash: &OwnedFd, path: PathBuf, top: Option<PathBuf>) -> Result<Self> {
        let part = |name: &str| {
            make_if_missing(trash, OsStr::new(name))?;
            sys::open_folder_at(trash, OsStr::new(name))
        };
        Ok(Self {
            files: part("files")?,
            info: part("info")?,
            path,
            top,
        })
    }

    /// Moves something to the trash. `path` is its full path without links.
    pub fn put(
        &self,
        folder: &OwnedFd,
        name: &OsStr,
        path: &Path,
        witness: &mut dyn Witness,
    ) -> Result<Place> {
        let is_folder = sys::info_at(folder, name)?.is_folder();
        self.with_a_free_name(name, is_folder, path, witness, |place| {
            sys::rename_new(folder, name, &self.files, place)
        })
    }

    /// Puts a finished new file, which has the name `new`, in the place of an old one and the old one
    /// into the trash.
    ///
    /// The new one waits in the trash under the name that the old one will have there. Then the two
    /// change places in one step. So at every moment there is a whole file under `name`, and the old
    /// file is never under a name that looks like something to clean up.
    ///
    /// `Ok(None)` if the file system cannot do that. Then nothing has changed.
    pub fn exchange(
        &self,
        folder: &OwnedFd,
        new: &OsStr,
        name: &OsStr,
        path: &Path,
        witness: &mut dyn Witness,
    ) -> Result<Option<Place>> {
        let is_folder = sys::info_at(folder, name)?.is_folder();
        let mut back = Ok(());
        let done = self.with_a_free_name(name, is_folder, path, witness, |place| {
            sys::rename_new(folder, new, &self.files, place)?;
            let failure = match sys::exchange(&self.files, place, folder, name) {
                Ok(true) => return Ok(()),
                Ok(false) => Errno::NOSYS,
                Err(error) => error,
            };
            back = sys::rename_new(&self.files, place, folder, new);
            Err(failure)
        });
        back?;
        match done {
            Ok(place) => Ok(Some(place)),
            Err(Errno::NOSYS) => Ok(None),
            Err(error) => Err(error),
        }
    }

    /// Claims a name by writing the description first, as the specification demands, then moves.
    fn with_a_free_name(
        &self,
        name: &OsStr,
        is_folder: bool,
        path: &Path,
        witness: &mut dyn Witness,
        mut fill: impl FnMut(&OsStr) -> Result<()>,
    ) -> Result<Place> {
        let short = OsStr::from_bytes(shortened(name.as_bytes(), LONGEST_NAME - 16));
        let first = std::iter::once(short.to_owned());
        for candidate in first.chain(free_names(short, is_folder)) {
            let mut info_name = candidate.clone();
            info_name.push(INFO_ENDING);
            // Only to keep taken names out of the journal. The claim itself is made below. A file without
            // a description was left behind by some other program.
            if sys::info_at(&self.info, &info_name).is_ok()
                || sys::info_at(&self.files, &candidate).is_ok()
            {
                continue;
            }
            let place = Place {
                file: self.path.join("files").join(&candidate),
                info: self.path.join("info").join(&info_name),
            };
            // Before the description, so that a crash leaves none that nobody knows of.
            witness.before(&place);
            let description = match sys::create_file(&self.info, &info_name, 0o600) {
                Ok(description) => description,
                Err(error) => {
                    if witness.is_unsure(error) {
                        return Err(error);
                    }
                    witness.not_after_all();
                    if error == Errno::EXIST {
                        continue;
                    }
                    return Err(error);
                }
            };
            let result =
                write_all(&description, &self.describe(path)).and_then(|()| fill(&candidate));
            match result {
                Ok(()) => return Ok(place),
                Err(error) => {
                    if witness.is_unsure(error) {
                        return Err(error);
                    }
                    // In this order, so that a crash leaves no description that nobody knows of.
                    let _ = sys::remove_file(&self.info, &info_name);
                    witness.not_after_all();
                    if error != Errno::EXIST {
                        return Err(error);
                    }
                }
            }
        }
        Err(Errno::EXIST)
    }

    fn describe(&self, path: &Path) -> Vec<u8> {
        let path = match &self.top {
            Some(top) => {
                let top = top.canonicalize().unwrap_or_else(|_| top.clone());
                path.strip_prefix(&top).unwrap_or(path)
            }
            None => path,
        };
        let mut text = b"[Trash Info]\nPath=".to_vec();
        text.extend_from_slice(encoded(path).as_bytes());
        text.extend_from_slice(format!("\nDeletionDate={}\n", now_here()).as_bytes());
        text
    }
}

/// Whether a description in a trash is about something with this name, or was never written.
pub fn describes(info: &Path, name: &OsStr) -> bool {
    let Ok(text) = std::fs::read(info) else {
        return false;
    };
    let mut lines = text.split(|&byte| byte == b'\n');
    let path = lines.find_map(|line| line.strip_prefix(b"Path="));
    text.is_empty() || path.is_some_and(|path| path.ends_with(encoded(Path::new(name)).as_bytes()))
}

fn write_all(file: &OwnedFd, mut text: &[u8]) -> Result<()> {
    while !text.is_empty() {
        let written = rustix::io::write(file, text)?;
        text = &text[written..];
    }
    Ok(())
}

/// The path as it stands in a web address.
fn encoded(path: &Path) -> String {
    use std::fmt::Write;
    let mut out = String::new();
    for &byte in path.as_os_str().as_bytes() {
        if byte.is_ascii_alphanumeric() || b"/-_.~!$&'()*+,;=:@".contains(&byte) {
            out.push(char::from(byte));
        } else {
            let _ = write!(out, "%{byte:02X}");
        }
    }
    out
}

/// The time on the wall here, as the specification wants it: `2004-08-31T22:32:08`.
fn now_here() -> String {
    let now = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map_or(0, |passed| passed.as_secs());
    let mut parts = std::mem::MaybeUninit::<libc::tm>::uninit();
    let now = libc::time_t::try_from(now).unwrap_or(0);
    // SAFETY: both pointers are valid for the call. The function fills `parts` or returns null.
    let parts = unsafe {
        if libc::localtime_r(&now, parts.as_mut_ptr()).is_null() {
            return "1970-01-01T00:00:00".to_owned();
        }
        parts.assume_init()
    };
    format!(
        "{:04}-{:02}-{:02}T{:02}:{:02}:{:02}",
        parts.tm_year + 1900,
        parts.tm_mon + 1,
        parts.tm_mday,
        parts.tm_hour,
        parts.tm_min,
        parts.tm_sec
    )
}

/// Reads the path back from a description. Only the tests need it: the journal knows more.
#[cfg(all(test, target_os = "linux"))]
pub fn decoded(text: &str) -> PathBuf {
    use std::os::unix::ffi::OsStringExt;
    let mut out = Vec::new();
    let mut bytes = text.bytes();
    while let Some(byte) = bytes.next() {
        if byte == b'%' {
            let digits = [bytes.next().unwrap(), bytes.next().unwrap()];
            let digits = std::str::from_utf8(&digits).unwrap().to_owned();
            out.push(u8::from_str_radix(&digits, 16).unwrap());
        } else {
            out.push(byte);
        }
    }
    PathBuf::from(OsString::from_vec(out))
}

#[cfg(all(test, target_os = "linux"))]
mod tests {
    use super::*;
    use crate::ops::volume::{SystemVolumes, Volumes};
    use std::fs;
    use std::os::fd::AsFd;
    use std::os::unix::fs::{PermissionsExt, symlink};
    use tempfile::{TempDir, tempdir};

    struct Nobody;
    impl Witness for Nobody {
        fn before(&mut self, _: &Place) {}
        fn is_unsure(&mut self, _: Errno) -> bool {
            false
        }
        fn not_after_all(&mut self) {}
        fn in_fact(&mut self, _: &Place) {}
    }

    /// A folder that plays the top folder of a disk.
    struct Fixture {
        temp: TempDir,
        device: u64,
    }

    impl Fixture {
        fn new() -> Self {
            let temp = tempdir().unwrap();
            let folder = sys::open_folder(temp.path()).unwrap();
            let device = sys::info_of(&folder).unwrap().device;
            Self { temp, device }
        }

        fn top(&self) -> Option<Can> {
            open_top(self.temp.path(), self.device).ok()
        }

        fn own(&self) -> PathBuf {
            self.temp.path().join(own_name())
        }

        fn put(&self, can: &Can, name: &OsStr) -> Place {
            let folder = sys::open_folder(self.temp.path()).unwrap();
            let path = self.temp.path().canonicalize().unwrap().join(name);
            can.put(&folder, name, &path, &mut Nobody).unwrap()
        }
    }

    fn path_in(info: &Path) -> PathBuf {
        let text = fs::read_to_string(info).unwrap();
        let mut lines = text.lines();
        assert_eq!(lines.next(), Some("[Trash Info]"));
        let path = decoded(lines.next().unwrap().strip_prefix("Path=").unwrap());
        let date = lines.next().unwrap().strip_prefix("DeletionDate=").unwrap();
        assert_eq!(date.len(), 19);
        assert_eq!(&date[10..11], "T");
        assert_eq!(lines.next(), None);
        path
    }

    #[test]
    fn a_trash_at_the_top_of_a_disk_stores_relative_paths() {
        let fixture = Fixture::new();
        let can = fixture.top().unwrap();
        assert_eq!(can.path, fixture.own());
        let mode = fs::metadata(fixture.own()).unwrap().permissions().mode();
        assert_eq!(mode & 0o777, 0o700);

        let name = OsStr::from_bytes(b"100% \xff\nnew");
        fs::write(fixture.temp.path().join(name), "text").unwrap();
        let place = fixture.put(&can, name);
        assert_eq!(fs::read_to_string(&place.file).unwrap(), "text");
        assert_eq!(path_in(&place.info), Path::new(name));
        assert!(!fixture.temp.path().join(name).exists());
    }

    #[test]
    fn the_shared_folder_counts_only_if_it_is_sticky_and_no_link() {
        let fixture = Fixture::new();
        let shared = fixture.temp.path().join(".Trash");
        fs::create_dir(&shared).unwrap();
        fs::set_permissions(&shared, fs::Permissions::from_mode(0o777)).unwrap();
        assert_eq!(fixture.top().unwrap().path, fixture.own());

        fs::set_permissions(&shared, fs::Permissions::from_mode(0o1777)).unwrap();
        assert_eq!(fixture.top().unwrap().path, shared.join(user().to_string()));

        let elsewhere = fixture.temp.path().join("elsewhere");
        fs::rename(&shared, &elsewhere).unwrap();
        symlink(&elsewhere, &shared).unwrap();
        assert_eq!(fixture.top().unwrap().path, fixture.own());
    }

    #[test]
    fn a_link_in_the_place_of_the_own_trash_is_refused() {
        let fixture = Fixture::new();
        let elsewhere = fixture.temp.path().join("elsewhere");
        fs::create_dir(&elsewhere).unwrap();
        symlink(&elsewhere, fixture.own()).unwrap();
        assert!(fixture.top().is_none());
        assert_eq!(fs::read_dir(&elsewhere).unwrap().count(), 0);
    }

    #[test]
    fn two_things_of_the_same_name_both_fit() {
        let fixture = Fixture::new();
        let can = fixture.top().unwrap();
        let path = fixture.temp.path().join("a.txt");
        let mut places = Vec::new();
        for text in ["1", "2", "3"] {
            fs::write(&path, text).unwrap();
            places.push(fixture.put(&can, OsStr::new("a.txt")));
        }
        assert!(places[1].file.ends_with("files/a (2).txt"));
        assert!(places[2].info.ends_with("info/a (3).txt.trashinfo"));
        for (place, text) in places.iter().zip(["1", "2", "3"]) {
            assert_eq!(fs::read_to_string(&place.file).unwrap(), text);
            assert_eq!(path_in(&place.info), Path::new("a.txt"));
        }
    }

    #[test]
    fn a_file_without_a_description_is_not_replaced() {
        let fixture = Fixture::new();
        let can = fixture.top().unwrap();
        let orphan = fixture.own().join("files/a");
        fs::write(&orphan, "old").unwrap();
        fs::write(fixture.temp.path().join("a"), "new").unwrap();
        let place = fixture.put(&can, OsStr::new("a"));
        assert!(place.file.ends_with("a (2)"));
        assert_eq!(fs::read_to_string(orphan).unwrap(), "old");
        assert!(!fixture.own().join("info/a.trashinfo").exists());
    }

    #[test]
    fn a_very_long_name_is_shortened_only_in_the_trash() {
        let fixture = Fixture::new();
        let can = fixture.top().unwrap();
        let name = "x".repeat(255);
        fs::write(fixture.temp.path().join(&name), "").unwrap();
        let place = fixture.put(&can, OsStr::new(&name));
        assert!(place.file.exists());
        assert_eq!(path_in(&place.info), Path::new(&name));
    }

    #[test]
    fn the_new_file_and_the_old_one_change_places() {
        let fixture = Fixture::new();
        let can = fixture.top().unwrap();
        let root = fixture.temp.path();
        fs::write(root.join("a"), "old").unwrap();
        fs::write(root.join("unfinished"), "new").unwrap();
        let folder = sys::open_folder(root).unwrap();
        let (new, name) = (OsStr::new("unfinished"), OsStr::new("a"));
        let place = can
            .exchange(&folder, new, name, &root.join("a"), &mut Nobody)
            .unwrap()
            .expect("tmpfs, btrfs, ext4 and xfs can exchange");
        assert_eq!(fs::read_to_string(root.join("a")).unwrap(), "new");
        assert_eq!(fs::read_to_string(&place.file).unwrap(), "old");
        assert!(!root.join("unfinished").exists());
    }

    #[test]
    fn the_home_trash_is_used_on_its_own_disk_and_stores_full_paths() {
        let fixture = Fixture::new();
        let home = fixture.temp.path().join("data");
        let trashes = Trashes {
            home: home.clone(),
            system: None,
        };
        let mut trash = Trash::new(trashes.clone());
        let folder = sys::open_folder(fixture.temp.path()).unwrap();
        let volume = || SystemVolumes.of(folder.as_fd(), fixture.temp.path());
        assert!(trashes.is_possible(fixture.temp.path(), &volume()));
        assert!(!home.exists());
        let can = trash
            .for_folder(fixture.device, fixture.temp.path(), volume)
            .unwrap();
        fs::write(fixture.temp.path().join("a b"), "").unwrap();
        let AnyCan::Ours(ours) = &*can else {
            panic!("there is no trash of the system here");
        };
        let place = fixture.put(ours, OsStr::new("a b"));
        assert_eq!(place.file, home.join("Trash/files/a b"));
        let real = fixture.temp.path().canonicalize().unwrap();
        assert_eq!(path_in(&place.info), real.join("a b"));
        assert!(can.touches(&home.canonicalize().unwrap()));
        assert!(!can.touches(&real.join("other")));
    }
}
