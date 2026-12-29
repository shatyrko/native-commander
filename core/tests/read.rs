//! Reading real folders.

use std::fs::{self, File, Permissions};
use std::io;
use std::os::unix::fs::{PermissionsExt, symlink};
use std::os::unix::net::UnixListener;
use std::path::Path;
use std::time::{Duration, UNIX_EPOCH};

use nc_core::{Entry, Kind, Listing, ReadOptions, Target, Timestamp};
use tempfile::tempdir;

fn open(path: &Path) -> Listing {
    Listing::open(path, ReadOptions::default()).unwrap()
}

fn find<'a>(listing: &'a Listing, name: &str) -> &'a Entry {
    (0..listing.len())
        .map(|row| listing.row(row).unwrap().1)
        .find(|entry| entry.display_name() == name)
        .unwrap_or_else(|| panic!("{name} is not listed"))
}

#[test]
fn reads_kinds_sizes_and_dates() {
    let temp = tempdir().unwrap();
    let path = temp.path();
    fs::create_dir(path.join("folder")).unwrap();
    fs::write(path.join("five"), b"12345").unwrap();
    fs::write(path.join(".hidden"), b"").unwrap();
    symlink("folder", path.join("to-folder")).unwrap();
    symlink("five", path.join("to-file")).unwrap();
    symlink("nowhere", path.join("to-nothing")).unwrap();
    let _socket = UnixListener::bind(path.join("socket")).unwrap();
    let date = UNIX_EPOCH + Duration::new(1_700_000_000, 0);
    File::options()
        .write(true)
        .open(path.join("five"))
        .unwrap()
        .set_modified(date)
        .unwrap();

    let listing = open(path);
    assert_eq!(listing.len(), 7);
    assert_eq!(listing.total_folders(), 2);

    let five = find(&listing, "five");
    assert_eq!((five.kind, five.size), (Kind::File, Some(5)));
    assert_eq!(
        five.modified,
        Some(Timestamp {
            seconds: 1_700_000_000,
            nanos: 0
        })
    );
    assert!(!five.hidden);
    assert!(find(&listing, ".hidden").hidden);

    let folder = find(&listing, "folder");
    assert_eq!((folder.kind, folder.size), (Kind::Folder, None));
    assert_eq!(find(&listing, "socket").kind, Kind::Other);

    for (name, target) in [
        ("to-folder", Target::Folder),
        ("to-file", Target::File),
        ("to-nothing", Target::Broken),
    ] {
        let link = find(&listing, name);
        assert_eq!((link.kind, link.target), (Kind::Symlink, target), "{name}");
    }
}

#[test]
fn one_thread_and_many_threads_give_the_same_listing() {
    let temp = tempdir().unwrap();
    for number in 0..9_000 {
        File::create(temp.path().join(format!("file{number}"))).unwrap();
    }
    let rows = |threads| {
        let listing = Listing::open(temp.path(), ReadOptions { threads }).unwrap();
        (0..listing.len())
            .map(|row| listing.row(row).unwrap().1.name().to_owned())
            .collect::<Vec<_>>()
    };
    let one = rows(1);
    assert_eq!(one.len(), 9_000);
    assert_eq!(one[2], "file2");
    assert_eq!(one[10], "file10");
    assert_eq!(rows(4), one);
}

#[test]
fn entries_without_permission_are_listed_without_details() {
    let temp = tempdir().unwrap();
    let locked = temp.path().join("locked");
    fs::create_dir(&locked).unwrap();
    fs::create_dir(locked.join("inner")).unwrap();
    fs::write(locked.join("secret"), b"123").unwrap();
    // The names may be read, but nothing behind them.
    fs::set_permissions(&locked, Permissions::from_mode(0o444)).unwrap();
    let for_root = fs::metadata(locked.join("secret")).is_ok();

    let listing = Listing::open(&locked, ReadOptions::default());
    fs::set_permissions(&locked, Permissions::from_mode(0o755)).unwrap();
    if for_root {
        return; // Permissions do not apply to root, so there is nothing to test.
    }

    let listing = listing.unwrap();
    assert_eq!(listing.len(), 2);
    assert_eq!(find(&listing, "inner").kind, Kind::Folder);
    let secret = find(&listing, "secret");
    assert_eq!((secret.kind, secret.size), (Kind::File, None));
    assert_eq!(secret.modified, None);
}

#[test]
fn a_folder_that_cannot_be_read_is_an_error() {
    let temp = tempdir().unwrap();
    let missing = Listing::open(&temp.path().join("missing"), ReadOptions::default());
    assert_eq!(missing.unwrap_err().kind(), io::ErrorKind::NotFound);

    let file = temp.path().join("file");
    fs::write(&file, b"").unwrap();
    let error = Listing::open(&file, ReadOptions::default()).unwrap_err();
    assert_eq!(error.kind(), io::ErrorKind::NotADirectory);
}

/// Linux names are bytes. The usual macOS file systems refuse such a name.
#[cfg(target_os = "linux")]
#[test]
fn a_name_that_is_not_utf8_leads_back_to_its_file() {
    use std::ffi::OsStr;
    use std::os::unix::ffi::OsStrExt;

    let temp = tempdir().unwrap();
    let name = OsStr::from_bytes(b"caf\xe9.txt");
    fs::write(temp.path().join(name), b"latin-1").unwrap();
    let listing = open(temp.path());
    let entry = find(&listing, "caf\u{fffd}.txt");
    let contents = fs::read(temp.path().join(entry.name())).unwrap();
    assert_eq!(contents, b"latin-1");
}

/// macOS answers one question about many files, and one about each file. Both answers have to be the same,
/// for ordinary folders and for the special ones of the system.
#[cfg(target_os = "macos")]
#[test]
fn both_ways_of_reading_say_the_same() {
    type Row = (String, Kind, Target, Option<u64>, Option<Timestamp>);
    fn rows(path: &Path, threads: usize) -> io::Result<Vec<Row>> {
        let listing = Listing::open(path, ReadOptions { threads })?;
        Ok((0..listing.len())
            .map(|row| listing.row(row).unwrap().1)
            .map(|entry| {
                let name = entry.display_name().to_owned();
                (name, entry.kind, entry.target, entry.size, entry.modified)
            })
            .collect())
    }

    let temp = tempdir().unwrap();
    let many = temp.path().join("many");
    fs::create_dir(&many).unwrap();
    for number in 0..6_000 {
        let name = format!("{number} {}", "я".repeat(number % 100));
        fs::write(many.join(name), "x".repeat(number % 50)).unwrap();
    }
    fs::create_dir(many.join("folder")).unwrap();
    symlink("folder", many.join("link")).unwrap();
    symlink("nowhere", many.join("broken")).unwrap();
    assert_eq!(rows(&many, 0).unwrap().len(), 6_003);

    let system = [
        "/",
        "/usr",
        "/usr/bin",
        "/usr/lib",
        "/usr/share/man/man1",
        "/private/etc",
        "/Volumes",
        "/System",
        "/System/Applications",
        "/System/Library/Frameworks",
        "/System/Volumes",
        "/Applications",
        "/Library",
        "/bin",
    ];
    for path in system.iter().map(Path::new).chain([many.as_path()]) {
        let (Ok(at_once), Ok(each)) = (rows(path, 0), rows(path, 1)) else {
            continue;
        };
        for (at_once, each) in at_once.iter().zip(&each) {
            assert_eq!(at_once, each, "in {}", path.display());
        }
        assert_eq!(at_once.len(), each.len(), "in {}", path.display());
    }
}
