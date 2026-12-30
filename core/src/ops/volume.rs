//! What is special about the file system a folder is on, and on which physical disks it lies.

use std::os::fd::BorrowedFd;
use std::path::{Path, PathBuf};
use std::time::Duration;

use rustix::fs;

pub use super::names::NameRules;
use super::sys;
use crate::disguised::GVFS;

/// One physical disk, or something that behaves like one: a network server, the memory.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Disk {
    /// Tells disks apart, for example `nvme0n1`.
    pub id: String,
    /// For people: the model if it is known.
    pub name: String,
}

/// The file system of a folder.
#[derive(Clone, Debug)]
pub struct Volume {
    /// The name of its kind, for example `btrfs`.
    pub file_system: String,
    /// The name of the place for people, for example the name of a USB stick.
    pub name: String,
    /// The folder where it is attached.
    pub root: PathBuf,
    /// The disks it lies on.
    pub disks: Vec<Disk>,
    /// Two folders with the same number and the same `device` can exchange files by renaming.
    pub mount: u64,
    /// The number of the file system, as every file on it reports it.
    pub device: u64,
    /// File systems with the same text here can share the blocks of files if they can `clone`.
    pub pool: String,
    /// Whether a copy inside the pool needs no space of its own.
    pub clones: bool,
    /// Whether `a` and `A` are the same name.
    pub ignores_case: bool,
    /// Which names are possible.
    pub names: NameRules,
    /// The size of the largest possible file, if it is a limit that matters.
    pub largest_file: Option<u64>,
    /// How exactly it stores the time of a change. `None` if that is not known.
    pub time_step: Option<Duration>,
    /// Whether a file keeps its number (inode) for as long as it exists.
    pub stable_ids: bool,
    /// Whether it survives a power cut without damaged files that were already finished.
    pub journaled: bool,
    /// Bytes that this person can still store.
    pub free: u64,
}

impl Volume {
    /// Whether it can have a trash folder of its own. Nobody expects one on a server that GVfs connects,
    /// and other programs do not make one there either.
    pub fn may_have_trash(&self) -> bool {
        self.file_system != GVFS
    }

    /// What has to be known to find it again.
    pub fn attached(&self) -> Attached {
        Attached {
            root: self.root.clone(),
            name: self.name.clone(),
            identity: system::identity_of(&self.root),
            file_system: self.file_system.clone(),
            on_disk: self.disks.iter().any(system::is_real),
        }
    }
}

/// Where a volume was attached, to see later whether it still is.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Attached {
    /// The folder.
    pub root: PathBuf,
    /// The name of the place for people.
    pub name: String,
    /// Tells it from another one of the same name: its own number, or the address of a folder on a server.
    /// Empty if there is none.
    pub identity: String,
    /// The name of its kind.
    pub file_system: String,
    /// Whether it was on a disk of this computer that the system knows by its name.
    pub on_disk: bool,
}

impl Attached {
    /// Whether what is there now can be the same volume. Another stick may have the same name.
    fn can_be(&self, file_system: &str, identity: &str) -> bool {
        self.file_system == file_system
            && (self.identity == identity || self.identity.is_empty() || identity.is_empty())
    }
}

/// Answers which volume a folder is on. Tests put their own in place of [`SystemVolumes`].
pub trait Volumes: Send + Sync {
    /// Whether a volume is still attached where it was, or again. If a server does not answer, this may
    /// take long.
    fn is_there(&self, volume: &Attached) -> bool {
        system::is_there(volume)
    }

    /// Describes the volume of an open folder. `path` is the same folder, for messages.
    fn of(&self, folder: BorrowedFd<'_>, path: &Path) -> Volume;
}

/// The real answers of the system.
#[derive(Clone, Copy, Debug, Default)]
pub struct SystemVolumes;

impl Volumes for SystemVolumes {
    fn of(&self, folder: BorrowedFd<'_>, path: &Path) -> Volume {
        let device = sys::info_of(folder).map_or(0, |info| info.device);
        let free = fs::fstatvfs(folder).map_or(u64::MAX, |found| {
            found.f_bavail.saturating_mul(found.f_frsize)
        });
        let mount = system::mount_of(folder, path, device);
        let traits = match mount.file_system.as_str() {
            GVFS => Traits::of_server(&mount.root),
            other => Traits::of(other),
        };
        let ignores_case = match traits.case {
            Case::Matters => system::ignores_case(folder),
            Case::Ignored => true,
            Case::Unknown => system::ignores_case(folder) || seems_to_ignore_case(folder),
        };
        let name = match mount.root.file_name() {
            Some(name) if mount.file_system == GVFS => server_name(&name.to_string_lossy()),
            Some(name) => name.to_string_lossy().into_owned(),
            None => mount
                .disks
                .first()
                .map_or_else(|| "/".to_owned(), |disk| disk.name.clone()),
        };
        Volume {
            name,
            root: mount.root,
            disks: mount.disks,
            mount: mount.id,
            device,
            pool: mount.pool,
            clones: traits.clones,
            ignores_case,
            names: traits.names,
            largest_file: traits.largest_file,
            time_step: traits.time_step,
            stable_ids: traits.stable_ids,
            journaled: traits.journaled,
            free,
            file_system: mount.file_system,
        }
    }
}

/// The name for people of a server, from the name of the folder in which GVfs shows it, for example
/// `smb-share:server=attic,share=films,user=me`.
fn server_name(folder: &str) -> String {
    let Some((_, facts)) = folder.split_once(':') else {
        return folder.to_owned();
    };
    let fact = |wanted: &str| {
        let mut facts = facts.split(',').filter_map(|fact| fact.split_once('='));
        let (_, value) = facts.find(|(name, _)| *name == wanted)?;
        Some(percent_decoded(value))
    };
    match (fact("host").or_else(|| fact("server")), fact("share")) {
        (Some(server), Some(share)) => format!("{share} on {server}"),
        (Some(server), None) => server,
        (None, _) => folder.to_owned(),
    }
}

/// Turns `%20` into a space.
fn percent_decoded(text: &str) -> String {
    let mut out = Vec::with_capacity(text.len());
    let mut rest = text.as_bytes();
    while let Some((&byte, after)) = rest.split_first() {
        let code = after
            .get(..2)
            .filter(|_| byte == b'%')
            .and_then(|digits| std::str::from_utf8(digits).ok())
            .and_then(|digits| u8::from_str_radix(digits, 16).ok());
        out.push(code.unwrap_or(byte));
        rest = if code.is_some() { &after[2..] } else { after };
    }
    String::from_utf8_lossy(&out).into_owned()
}

/// What the system says about the place where a volume is attached.
struct Mount {
    id: u64,
    file_system: String,
    root: PathBuf,
    pool: String,
    disks: Vec<Disk>,
}

enum Case {
    Matters,
    Ignored,
    Unknown,
}

/// What follows from the kind of a file system alone.
struct Traits {
    case: Case,
    clones: bool,
    names: NameRules,
    largest_file: Option<u64>,
    time_step: Option<Duration>,
    stable_ids: bool,
    journaled: bool,
}

impl Traits {
    /// A server that GVfs has connected, by the folder in which it shows it.
    fn of_server(root: &Path) -> Self {
        let is_windows = root
            .file_name()
            .is_some_and(|name| name.as_encoded_bytes().starts_with(b"smb-share:"));
        Self {
            names: match is_windows {
                true => NameRules::Windows,
                false => NameRules::Any,
            },
            ..Self::of(GVFS)
        }
    }

    fn of(file_system: &str) -> Self {
        let solid = Self {
            case: Case::Matters,
            clones: false,
            names: NameRules::Any,
            largest_file: None,
            time_step: Some(Duration::from_nanos(1)),
            stable_ids: true,
            journaled: true,
        };
        let windows = Self {
            case: Case::Ignored,
            names: NameRules::Windows,
            stable_ids: false,
            journaled: false,
            ..solid
        };
        match file_system {
            "btrfs" | "bcachefs" | "apfs" => Self {
                clones: true,
                ..solid
            },
            // XFS can share blocks only if it was made with that ability, so nothing is promised.
            "ext4" | "xfs" | "f2fs" | "zfs" | "tmpfs" => solid,
            "ext2" | "ext3" => Self {
                time_step: Some(Duration::from_secs(1)),
                journaled: file_system == "ext3",
                ..solid
            },
            "hfs" | "hfsplus" => Self {
                case: Case::Unknown,
                time_step: Some(Duration::from_secs(1)),
                ..solid
            },
            "vfat" | "msdos" => Self {
                largest_file: Some(u64::from(u32::MAX)),
                time_step: Some(Duration::from_secs(2)),
                ..windows
            },
            "exfat" => Self {
                time_step: Some(Duration::from_millis(10)),
                ..windows
            },
            "ntfs" | "ntfs3" | "fuseblk" => Self {
                case: Case::Unknown,
                time_step: Some(Duration::from_nanos(100)),
                ..windows
            },
            // Network and FUSE file systems: nothing can be known, so nothing is assumed.
            _ => Self {
                case: Case::Unknown,
                time_step: None,
                stable_ids: false,
                journaled: false,
                ..solid
            },
        }
    }
}

/// Asks for something in the folder by its name with the other case. Writes nothing.
fn seems_to_ignore_case(folder: BorrowedFd<'_>) -> bool {
    use std::ffi::OsStr;
    use std::os::unix::ffi::OsStrExt;

    let Ok(entries) = fs::Dir::read_from(folder) else {
        return false;
    };
    for entry in entries.take(200).flatten() {
        let name = entry.file_name().to_bytes();
        let other: Vec<u8> = name
            .iter()
            .map(|byte| match byte {
                b'a'..=b'z' => byte.to_ascii_uppercase(),
                _ => byte.to_ascii_lowercase(),
            })
            .collect();
        if other == name {
            continue;
        }
        let same = sys::info_at(folder, OsStr::from_bytes(name)).map(|info| info.id());
        return match (same, sys::info_at(folder, OsStr::from_bytes(&other))) {
            (Ok(id), Ok(found)) => found.id() == id,
            _ => false,
        };
    }
    false
}

#[cfg(target_os = "linux")]
mod system {
    use std::ffi::OsString;
    use std::fs;
    use std::hash::{DefaultHasher, Hash, Hasher};
    use std::os::fd::{AsRawFd, BorrowedFd};
    use std::os::unix::ffi::{OsStrExt, OsStringExt};
    use std::os::unix::fs::{FileTypeExt, MetadataExt};
    use std::path::{Path, PathBuf};

    use rustix::fs::{ioctl_getflags, major, minor};

    use super::{Attached, Disk, Mount};
    use crate::disguised::{GVFS, path_of};

    /// `FS_CASEFOLD_FL`: this folder of an ext4 or f2fs ignores case.
    const CASE_FOLD: u32 = 0x4000_0000;

    pub fn ignores_case(folder: BorrowedFd<'_>) -> bool {
        ioctl_getflags(folder).is_ok_and(|flags| flags.bits() & CASE_FOLD != 0)
    }

    pub fn mount_of(folder: BorrowedFd<'_>, path: &Path, device: u64) -> Mount {
        let id = mount_id(folder);
        let table = fs::read("/proc/self/mountinfo").unwrap_or_default();
        let line = id.and_then(|id| lines(&table).find(|line| line.id == id));
        let Some(line) = line else {
            return Mount {
                id: id.unwrap_or(device),
                file_system: String::new(),
                root: path.to_owned(),
                pool: device.to_string(),
                disks: vec![unknown_disk(device, "")],
            };
        };
        if let Some(server) = server_of(&line, folder) {
            return server;
        }
        let (disks, pool) = disks_of(&line, device);
        Mount {
            id: line.id,
            file_system: line.file_system,
            root: line.root,
            pool,
            disks,
        }
    }

    /// GVfs shows all servers in one folder, as if they were one disk. Renaming from one to another would
    /// be a copy of which nobody hears anything. So each of them counts as a disk of its own.
    fn server_of(line: &Line, folder: BorrowedFd<'_>) -> Option<Mount> {
        if line.file_system != GVFS {
            return None;
        }
        let path = path_of(folder)?;
        let name = path.strip_prefix(&line.root).ok()?.iter().next()?;
        let id = format!("gvfs:{}", name.to_string_lossy());
        let mut number = DefaultHasher::new();
        name.hash(&mut number);
        Some(Mount {
            id: number.finish(),
            file_system: line.file_system.clone(),
            root: line.root.join(name),
            disks: vec![Disk {
                id: id.clone(),
                name: super::server_name(&name.to_string_lossy()),
            }],
            pool: id,
        })
    }

    /// The table of the system says what is attached, and `/sys` whether the disk is still plugged in. A
    /// folder on a server also has to answer.
    pub fn is_there(volume: &Attached) -> bool {
        let answers =
            || fs::metadata(&volume.root).is_ok() && rustix::fs::statvfs(&volume.root).is_ok();
        // GVfs takes the folder of a server away when the connection ends.
        if volume.file_system.is_empty() || volume.file_system == GVFS {
            return answers();
        }
        let table = fs::read("/proc/self/mountinfo").unwrap_or_default();
        let Some(line) = attached_at(&table, &volume.root) else {
            return false;
        };
        if !volume.can_be(&line.file_system, &identity(&line)) {
            return false;
        }
        if volume.on_disk {
            let device = fs::metadata(&volume.root).map_or(0, |found| found.dev());
            if !disks_of(&line, device).0.iter().any(is_real) {
                return false;
            }
        }
        answers()
    }

    /// Whether it is a disk of this computer, and still plugged in.
    pub fn is_real(disk: &Disk) -> bool {
        !disk.id.contains('/') && Path::new("/sys/class/block").join(&disk.id).exists()
    }

    /// The last one at a place hides those before it.
    fn attached_at(table: &[u8], root: &Path) -> Option<Line> {
        lines(table).filter(|line| line.root == root).last()
    }

    pub fn identity_of(root: &Path) -> String {
        let table = fs::read("/proc/self/mountinfo").unwrap_or_default();
        attached_at(&table, root).map_or_else(String::new, |line| identity(&line))
    }

    /// Every file system on a disk has a number of its own, for which there is a link to its disk.
    fn identity(line: &Line) -> String {
        let source = Path::new(&line.source);
        let is_disk = fs::metadata(source).is_ok_and(|found| found.file_type().is_block_device());
        if !is_disk {
            return line.source.to_string_lossy().into_owned();
        }
        let Ok(disk) = source.canonicalize() else {
            return String::new();
        };
        let links = fs::read_dir("/dev/disk/by-uuid").into_iter().flatten();
        links
            .flatten()
            .find(|link| link.path().canonicalize().is_ok_and(|to| to == disk))
            .map_or_else(String::new, |link| {
                link.file_name().to_string_lossy().into_owned()
            })
    }

    fn mount_id(folder: BorrowedFd<'_>) -> Option<u64> {
        let path = format!("/proc/self/fdinfo/{}", folder.as_raw_fd());
        let text = fs::read_to_string(path).ok()?;
        let line = text.lines().find_map(|line| line.strip_prefix("mnt_id:"))?;
        line.trim().parse().ok()
    }

    struct Line {
        id: u64,
        root: PathBuf,
        file_system: String,
        source: OsString,
    }

    /// The lines of `/proc/self/mountinfo`.
    fn lines(table: &[u8]) -> impl Iterator<Item = Line> {
        table.split(|&b| b == b'\n').filter_map(parse)
    }

    /// One line: `36 35 98:0 /inside /attached/here rw,noatime master:1 - ext4 /dev/sda1 rw`.
    fn parse(line: &[u8]) -> Option<Line> {
        let mut fields = line.split(|&b| b == b' ');
        let id = std::str::from_utf8(fields.next()?).ok()?.parse().ok()?;
        let root = unescape(fields.nth(3)?);
        let mut rest = fields.skip_while(|field| *field != b"-").skip(1);
        Some(Line {
            id,
            root: PathBuf::from(root),
            file_system: String::from_utf8_lossy(rest.next()?).into_owned(),
            source: unescape(rest.next()?),
        })
    }

    /// The kernel writes a space as `\040`.
    fn unescape(field: &[u8]) -> OsString {
        let mut out = Vec::with_capacity(field.len());
        let mut rest = field;
        while let Some((&byte, after)) = rest.split_first() {
            let code = after
                .get(..3)
                .filter(|_| byte == b'\\')
                .and_then(|digits| std::str::from_utf8(digits).ok())
                .and_then(|digits| u8::from_str_radix(digits, 8).ok());
            match code {
                Some(code) => {
                    out.push(code);
                    rest = &after[3..];
                }
                None => {
                    out.push(byte);
                    rest = after;
                }
            }
        }
        OsString::from_vec(out)
    }

    /// The physical disks, and the name of the pool that shares blocks.
    fn disks_of(line: &Line, device: u64) -> (Vec<Disk>, String) {
        // Btrfs gives every subvolume a number of its own that belongs to no disk. The source of the
        // mount is a real device.
        let block = block_folder(device).or_else(|| {
            let source = Path::new(&line.source);
            let found = fs::metadata(source).ok().filter(|_| source.is_absolute())?;
            block_folder(found.rdev())
        });
        let Some(block) = block else {
            let source = line.source.to_string_lossy();
            let disk = match line.file_system.as_str() {
                "tmpfs" | "ramfs" => unknown_disk(device, "memory"),
                // Two folders of one server wait for the same cable.
                _ if !source.is_empty() && source != "none" => Disk {
                    id: format!("{}:{source}", line.file_system),
                    name: source.into_owned(),
                },
                _ => unknown_disk(device, &line.file_system),
            };
            return (vec![disk], device.to_string());
        };

        let mut disks = Vec::new();
        let members = btrfs_members(line, &block);
        for member in members.iter().chain([&block]) {
            physical(member, &mut disks, 0);
        }
        let pool = match line.file_system.as_str() {
            "btrfs" => format!("btrfs:{}", block.display()),
            _ => device.to_string(),
        };
        (disks, pool)
    }

    fn unknown_disk(device: u64, name: &str) -> Disk {
        Disk {
            id: format!("device {}:{}", major(device), minor(device)),
            name: name.to_owned(),
        }
    }

    fn block_folder(device: u64) -> Option<PathBuf> {
        let link = format!("/sys/dev/block/{}:{}", major(device), minor(device));
        fs::canonicalize(link).ok()
    }

    /// All devices of a btrfs that lies on several.
    fn btrfs_members(line: &Line, block: &Path) -> Vec<PathBuf> {
        if line.file_system != "btrfs" {
            return Vec::new();
        }
        let every = fs::read_dir("/sys/fs/btrfs")
            .into_iter()
            .flatten()
            .flatten();
        for file_system in every {
            let devices = fs::read_dir(file_system.path().join("devices"));
            let members: Vec<PathBuf> = devices
                .into_iter()
                .flatten()
                .flatten()
                .filter_map(|device| fs::canonicalize(device.path()).ok())
                .collect();
            if members.iter().any(|member| member == block) {
                return members;
            }
        }
        Vec::new()
    }

    /// Follows partitions, encrypted volumes, logical volumes, RAIDs and disk images down to the disks.
    fn physical(block: &Path, disks: &mut Vec<Disk>, depth: u8) {
        // Nothing real is this deep; a loop in /sys would be.
        if depth > 16 {
            return;
        }
        if block.join("partition").exists() {
            if let Some(disk) = block.parent() {
                return physical(disk, disks, depth + 1);
            }
        }
        let below: Vec<PathBuf> = fs::read_dir(block.join("slaves"))
            .into_iter()
            .flatten()
            .flatten()
            .filter_map(|slave| fs::canonicalize(slave.path()).ok())
            .collect();
        if !below.is_empty() {
            for slave in below {
                physical(&slave, disks, depth + 1);
            }
            return;
        }
        let image = fs::read(block.join("loop/backing_file"))
            .ok()
            .and_then(|path| {
                let path = std::ffi::OsStr::from_bytes(path.trim_ascii_end()).to_owned();
                block_folder(fs::metadata(path).ok()?.dev())
            });
        if let Some(below) = image {
            return physical(&below, disks, depth + 1);
        }

        let id = block
            .file_name()
            .map_or_else(String::new, |name| name.to_string_lossy().into_owned());
        if disks.iter().any(|disk| disk.id == id) {
            return;
        }
        let model = ["device/model", "device/name"].iter().find_map(|file| {
            let text = fs::read_to_string(block.join(file)).ok()?;
            Some(text.trim().to_owned()).filter(|text| !text.is_empty())
        });
        disks.push(Disk {
            name: model.unwrap_or_else(|| id.clone()),
            id,
        });
    }

    #[cfg(test)]
    mod tests {
        use super::*;

        #[test]
        fn finds_its_line_in_the_table() {
            let line =
                b"36 35 98:0 /in /media/my\\040stick rw,noatime shared:1 - vfat /dev/sdb1 rw";
            let found = parse(line).unwrap();
            assert_eq!(found.id, 36);
            assert_eq!(found.root, Path::new("/media/my stick"));
            assert_eq!(found.file_system, "vfat");
            assert_eq!(found.source, "/dev/sdb1");
            assert!(parse(b"").is_none());
        }

        #[test]
        fn a_backslash_that_starts_no_code_stays() {
            assert_eq!(unescape(b"a\\zz\\"), "a\\zz\\");
        }
    }
}

#[cfg(not(target_os = "linux"))]
mod system {
    use std::ffi::{CString, OsStr, c_char};
    use std::os::fd::{AsRawFd, BorrowedFd};
    use std::os::unix::ffi::OsStrExt;
    use std::path::{Path, PathBuf};

    use super::{Attached, Disk, Mount};

    pub fn ignores_case(folder: BorrowedFd<'_>) -> bool {
        // SAFETY: the call takes an open file and a number and touches no memory of this program.
        unsafe { libc::fpathconf(folder.as_raw_fd(), libc::_PC_CASE_SENSITIVE) == 0 }
    }

    pub fn mount_of(folder: BorrowedFd<'_>, path: &Path, device: u64) -> Mount {
        let Ok(found) = rustix::fs::fstatfs(folder) else {
            return Mount {
                id: device,
                file_system: String::new(),
                root: path.to_owned(),
                pool: device.to_string(),
                disks: Vec::new(),
            };
        };
        let source = text(&found.f_mntfromname);
        let source = String::from_utf8_lossy(&source).into_owned();
        let id = whole_disk(&source).to_owned();
        Mount {
            id: device,
            file_system: String::from_utf8_lossy(&text(&found.f_fstypename)).into_owned(),
            root: shown_root(PathBuf::from(OsStr::from_bytes(&text(&found.f_mntonname)))),
            pool: device.to_string(),
            disks: vec![Disk {
                name: id.clone(),
                id,
            }],
        }
    }

    /// A volume that is not attached any more leaves an empty folder of another one, or none.
    pub fn is_there(volume: &Attached) -> bool {
        let Ok(found) = rustix::fs::statfs(&volume.root) else {
            return false;
        };
        let root = PathBuf::from(OsStr::from_bytes(&text(&found.f_mntonname)));
        let file_system = String::from_utf8_lossy(&text(&found.f_fstypename)).into_owned();
        let source = String::from_utf8_lossy(&text(&found.f_mntfromname)).into_owned();
        volume.file_system.is_empty()
            || (volume.can_be(&file_system, &identity(&root, &source))
                && shown_root(root) == volume.root
                && std::fs::metadata(&volume.root).is_ok())
    }

    pub fn identity_of(root: &Path) -> String {
        rustix::fs::statfs(root).map_or_else(
            |_| String::new(),
            |found| {
                let source = String::from_utf8_lossy(&text(&found.f_mntfromname)).into_owned();
                identity(root, &source)
            },
        )
    }

    /// Every file system on a disk has a number of its own.
    fn identity(root: &Path, source: &str) -> String {
        if !source.starts_with("/dev/") {
            return source.to_owned();
        }
        let bytes = uuid(root).unwrap_or_default();
        bytes.iter().map(|byte| format!("{byte:02x}")).collect()
    }

    fn uuid(root: &Path) -> Option<Vec<u8>> {
        #[repr(C)]
        struct Found {
            length: u32,
            uuid: [u8; 16],
        }

        let path = CString::new(root.as_os_str().as_bytes()).ok()?;
        let mut wanted = libc::attrlist {
            bitmapcount: libc::ATTR_BIT_MAP_COUNT,
            reserved: 0,
            commonattr: 0,
            volattr: libc::ATTR_VOL_INFO | libc::ATTR_VOL_UUID,
            dirattr: 0,
            fileattr: 0,
            forkattr: 0,
        };
        let mut found = Found {
            length: 0,
            uuid: [0; 16],
        };
        // SAFETY: the path ends with a zero, `wanted` is complete, and the call writes at most as many
        // bytes to `found` as that has.
        let result = unsafe {
            libc::getattrlist(
                path.as_ptr(),
                (&raw mut wanted).cast(),
                (&raw mut found).cast(),
                size_of::<Found>(),
                0,
            )
        };
        (result == 0 && found.length as usize == size_of::<Found>()).then(|| found.uuid.to_vec())
    }

    /// This system takes a volume away as soon as its disk is unplugged, so nobody has to look at disks.
    pub fn is_real(_: &Disk) -> bool {
        false
    }

    /// The files of people are on a volume of their own, but the system shows it and its own one as a
    /// single disk: `/Users` is really `/System/Volumes/Data/Users`.
    fn shown_root(root: PathBuf) -> PathBuf {
        if root == Path::new("/System/Volumes/Data") {
            return PathBuf::from("/");
        }
        root
    }

    /// `/dev/disk3s1s1` is a part of `disk3`.
    fn whole_disk(source: &str) -> &str {
        let Some(name) = source.strip_prefix("/dev/") else {
            return source;
        };
        match name.strip_prefix("disk").and_then(|rest| rest.find('s')) {
            Some(end) => &name[.."disk".len() + end],
            None => name,
        }
    }

    fn text(field: &[c_char]) -> Vec<u8> {
        let end = field.iter().position(|&c| c == 0).unwrap_or(field.len());
        field[..end].iter().map(|&c| c as u8).collect()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::fd::AsFd;

    #[test]
    fn describes_a_real_folder() {
        let temp = tempfile::tempdir().unwrap();
        let folder = sys::open_folder(temp.path()).unwrap();
        let volume = SystemVolumes.of(folder.as_fd(), temp.path());
        assert!(!volume.file_system.is_empty());
        assert!(!volume.disks.is_empty());
        assert!(volume.free > 0);
        let attached = volume.attached();
        assert!(SystemVolumes.is_there(&attached), "{attached:?}");
        // The same place without it, and something else at the same place.
        let gone = Attached {
            root: temp.path().join("gone"),
            ..attached.clone()
        };
        assert!(!SystemVolumes.is_there(&gone));
        let other = Attached {
            file_system: "another kind".to_owned(),
            ..attached.clone()
        };
        assert!(!SystemVolumes.is_there(&other));
        if !attached.identity.is_empty() {
            let twin = Attached {
                identity: "another one".to_owned(),
                ..attached
            };
            assert!(!SystemVolumes.is_there(&twin));
        }
        // The folder of this test is not attached itself, so the place is above it.
        assert!(
            temp.path()
                .canonicalize()
                .unwrap()
                .starts_with(&volume.root)
        );
    }

    #[test]
    fn a_server_has_a_name_for_people() {
        for (folder, name) in [
            ("sftp:host=attic", "attic"),
            ("sftp:host=attic,port=2222,user=me", "attic"),
            (
                "smb-share:server=attic,share=my%20films",
                "my films on attic",
            ),
            (
                "dav:host=cloud.example,ssl=true,prefix=%2Fdav",
                "cloud.example",
            ),
            ("something new", "something new"),
            ("mtp:odd%", "mtp:odd%"),
        ] {
            assert_eq!(server_name(folder), name);
        }
        let share = Traits::of_server(Path::new("/run/user/1/gvfs/smb-share:server=a,share=b"));
        assert_eq!(share.names, NameRules::Windows);
        let sftp = Traits::of_server(Path::new("/run/user/1/gvfs/sftp:host=a"));
        assert_eq!(sftp.names, NameRules::Any);
        assert!(!sftp.stable_ids && matches!(sftp.case, Case::Unknown));
    }

    #[test]
    fn fat_is_special_in_every_way() {
        let fat = Traits::of("vfat");
        assert_eq!(fat.names, NameRules::Windows);
        assert_eq!(fat.largest_file, Some(4_294_967_295));
        assert_eq!(fat.time_step, Some(Duration::from_secs(2)));
        assert!(!fat.stable_ids && !fat.journaled);
        assert!(matches!(fat.case, Case::Ignored));
        assert_eq!(Traits::of("fuse.sshfs").time_step, None);
    }
}
