//! Links that their file system shows as the thing they lead to.
//!
//! GVfs, which connects servers on Linux, says "folder" when it is asked about a link to a folder. Whoever
//! believes that deletes the contents of the folder instead of the link, or walks in a circle. Only GIO
//! knows the truth, and this core does not use GIO. So the front end tells it, see [`tell_links_with`].

use std::collections::HashMap;
use std::ffi::{OsStr, OsString};
use std::os::fd::{AsFd, BorrowedFd, OwnedFd};
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex, OnceLock, PoisonError};

use rustix::fs::{Mode, OFlags};

/// The links in a folder: the name, and the text that says where it leads.
pub type Links = HashMap<OsString, OsString>;

/// Somebody who knows the truth about links.
pub trait LinkTeller: Send + Sync {
    /// Whether the links in this folder look like something else, so that [`LinkTeller::links_in`] has to be
    /// asked.
    fn is_needed(&self, folder: BorrowedFd<'_>) -> bool {
        hides_links(folder)
    }

    /// All links in a folder, or `None` if that cannot be found out. Called on any thread.
    fn links_in(&self, folder: &Path) -> Option<Links>;
}

static TELLER: OnceLock<Box<dyn LinkTeller>> = OnceLock::new();

/// Says who knows the truth about links. Only the first one counts; `false` if there was one already.
///
/// Without anybody, nothing goes into a folder of a file system that hides its links.
pub fn tell_links_with(teller: Box<dyn LinkTeller>) -> bool {
    TELLER.set(teller).is_ok()
}

/// What is known about the links in one folder.
#[derive(Clone, Debug)]
pub(crate) enum Truth {
    /// The file system says itself what is a link.
    Plain,
    /// These are links, whatever the file system says.
    Links(Links),
    /// There may be links that look like folders.
    Unknown,
}

impl Truth {
    pub fn of(folder: impl AsFd) -> Self {
        let folder = folder.as_fd();
        let teller = TELLER.get();
        let is_needed = match teller {
            Some(teller) => teller.is_needed(folder),
            None => hides_links(folder),
        };
        if !is_needed {
            return Self::Plain;
        }
        let links = teller
            .zip(path_of(folder))
            .and_then(|(teller, path)| teller.links_in(&path));
        links.map_or(Self::Unknown, Self::Links)
    }

    pub fn of_path(folder: &Path) -> Self {
        match open(folder) {
            Some(folder) => Self::of(folder),
            None => Self::Unknown,
        }
    }

    /// The text in the link with this name, if it is one.
    pub fn link(&self, name: &OsStr) -> Option<&OsStr> {
        match self {
            Self::Links(links) => links.get(name).map(OsString::as_os_str),
            Self::Plain | Self::Unknown => None,
        }
    }
}

/// The truth about all folders on one walk. Each is asked about once.
#[derive(Debug, Default)]
pub(crate) struct Truths(Mutex<HashMap<PathBuf, Arc<OnceLock<Truth>>>>);

impl Truths {
    /// Whether something that looks like a folder is one for sure.
    pub fn is_folder(&self, path: &Path) -> bool {
        let is_plain = || {
            let folder = open(path)?;
            Some(match TELLER.get() {
                Some(teller) => !teller.is_needed(folder.as_fd()),
                None => !hides_links(folder.as_fd()),
            })
        };
        // If it cannot even be opened, nobody gets into it.
        if is_plain().unwrap_or(true) {
            return true;
        }
        let (Some(around), Some(name)) = (path.parent(), path.file_name()) else {
            return true;
        };
        let truth = {
            let mut known = self.0.lock().unwrap_or_else(PoisonError::into_inner);
            known.entry(around.to_owned()).or_default().clone()
        };
        match truth.get_or_init(|| Truth::of_path(around)) {
            // The folder around is an ordinary one: the disk of the other kind begins here.
            Truth::Plain => true,
            Truth::Links(links) => !links.contains_key(name),
            Truth::Unknown => false,
        }
    }
}

fn open(folder: &Path) -> Option<OwnedFd> {
    #[cfg(target_os = "linux")]
    let only_know = OFlags::PATH;
    #[cfg(not(target_os = "linux"))]
    let only_know = OFlags::RDONLY;
    let flags = only_know | OFlags::DIRECTORY | OFlags::CLOEXEC;
    rustix::fs::open(folder, flags, Mode::empty()).ok()
}

/// The real path of an open folder.
#[cfg(target_os = "linux")]
pub(crate) fn path_of(folder: BorrowedFd<'_>) -> Option<PathBuf> {
    use std::os::fd::AsRawFd;
    std::fs::read_link(format!("/proc/self/fd/{}", folder.as_raw_fd())).ok()
}

/// The real path of an open folder.
#[cfg(target_os = "macos")]
pub(crate) fn path_of(folder: BorrowedFd<'_>) -> Option<PathBuf> {
    use std::os::unix::ffi::OsStringExt;
    let path = rustix::fs::getpath(folder).ok()?;
    Some(PathBuf::from(OsString::from_vec(path.into_bytes())))
}

/// The kind of file system by which programs that know nothing of GVfs see its servers.
pub(crate) const GVFS: &str = "fuse.gvfsd-fuse";

/// Whether the file system of this folder is known for hiding its links.
#[cfg(target_os = "linux")]
pub(crate) fn hides_links(folder: BorrowedFd<'_>) -> bool {
    use rustix::fs::{fstat, fstatfs, major, minor};

    /// All file systems that are programs have this number, so most folders need no more than this look.
    const FUSE: u64 = 0x6573_5546;
    if !fstatfs(folder).is_ok_and(|found| found.f_type as u64 == FUSE) {
        return false;
    }
    let Ok(device) = fstat(folder).map(|info| info.st_dev) else {
        return true;
    };
    let table = std::fs::read("/proc/self/mountinfo").unwrap_or_default();
    let device = format!("{}:{}", major(device), minor(device));
    table.split(|&byte| byte == b'\n').any(|line| {
        line.split(|&byte| byte == b' ').nth(2) == Some(device.as_bytes()) && is_gvfs(line)
    })
}

#[cfg(target_os = "linux")]
fn is_gvfs(line: &[u8]) -> bool {
    let mut words = line.split(|&byte| byte == b' ');
    // The name of the file system comes after a lonely dash.
    words.any(|word| word == b"-") && words.next() == Some(GVFS.as_bytes())
}

#[cfg(not(target_os = "linux"))]
pub(crate) fn hides_links(_: BorrowedFd<'_>) -> bool {
    false
}

#[cfg(all(test, target_os = "linux"))]
mod tests {
    use super::*;

    #[test]
    fn only_gvfs_hides_links() {
        let gvfs = b"99 27 0:77 / /run/user/1/gvfs rw,nosuid - fuse.gvfsd-fuse gvfsd-fuse rw";
        let other = b"99 27 0:77 / /home/me/fuse.gvfsd-fuse rw,nosuid - fuse.sshfs me@there: rw";
        assert!(is_gvfs(gvfs));
        assert!(!is_gvfs(other));
        assert!(!hides_links(open(Path::new("/")).unwrap().as_fd()));
    }
}
