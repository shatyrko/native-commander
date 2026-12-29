//! What is special about the file system a folder is on, and on which physical disks it lies.

use std::os::fd::BorrowedFd;
use std::path::{Path, PathBuf};
use std::time::Duration;

use rustix::fs;

pub use super::names::NameRules;
use super::sys;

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

/// Answers which volume a folder is on. Tests put their own in place of [`SystemVolumes`].
pub trait Volumes: Send + Sync {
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
        let traits = Traits::of(&mount.file_system);
        let ignores_case = match traits.case {
            Case::Matters => system::ignores_case(folder),
            Case::Ignored => true,
            Case::Unknown => system::ignores_case(folder) || seems_to_ignore_case(folder),
        };
        let name = match mount.root.file_name() {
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
    use std::os::fd::{AsRawFd, BorrowedFd};
    use std::os::unix::ffi::{OsStrExt, OsStringExt};
    use std::os::unix::fs::MetadataExt;
    use std::path::{Path, PathBuf};

    use rustix::fs::{ioctl_getflags, major, minor};

    use super::{Disk, Mount};

    /// `FS_CASEFOLD_FL`: this folder of an ext4 or f2fs ignores case.
    const CASE_FOLD: u32 = 0x4000_0000;

    pub fn ignores_case(folder: BorrowedFd<'_>) -> bool {
        ioctl_getflags(folder).is_ok_and(|flags| flags.bits() & CASE_FOLD != 0)
    }

    pub fn mount_of(folder: BorrowedFd<'_>, path: &Path, device: u64) -> Mount {
        let id = mount_id(folder);
        let table = fs::read("/proc/self/mountinfo").unwrap_or_default();
        let line = id.and_then(|id| {
            table
                .split(|&b| b == b'\n')
                .find_map(|line| parse(line, id))
        });
        let Some(line) = line else {
            return Mount {
                id: id.unwrap_or(device),
                file_system: String::new(),
                root: path.to_owned(),
                pool: device.to_string(),
                disks: vec![unknown_disk(device, "")],
            };
        };
        let (disks, pool) = disks_of(&line, device);
        Mount {
            id: line.id,
            file_system: line.file_system,
            root: line.root,
            pool,
            disks,
        }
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

    /// One line of `/proc/self/mountinfo`, if it is about the mount with this number:
    /// `36 35 98:0 /inside /attached/here rw,noatime master:1 - ext4 /dev/sda1 rw`.
    fn parse(line: &[u8], wanted: u64) -> Option<Line> {
        let mut fields = line.split(|&b| b == b' ');
        let id = std::str::from_utf8(fields.next()?).ok()?.parse().ok()?;
        if id != wanted {
            return None;
        }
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
            let found = parse(line, 36).unwrap();
            assert_eq!(found.root, Path::new("/media/my stick"));
            assert_eq!(found.file_system, "vfat");
            assert_eq!(found.source, "/dev/sdb1");
            assert!(parse(line, 35).is_none());
            assert!(parse(b"", 36).is_none());
        }

        #[test]
        fn a_backslash_that_starts_no_code_stays() {
            assert_eq!(unescape(b"a\\zz\\"), "a\\zz\\");
        }
    }
}

#[cfg(not(target_os = "linux"))]
mod system {
    use std::ffi::{OsStr, c_char};
    use std::os::fd::{AsRawFd, BorrowedFd};
    use std::os::unix::ffi::OsStrExt;
    use std::path::{Path, PathBuf};

    use super::{Disk, Mount};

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
        // The folder of this test is not attached itself, so the place is above it.
        assert!(
            temp.path()
                .canonicalize()
                .unwrap()
                .starts_with(&volume.root)
        );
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
