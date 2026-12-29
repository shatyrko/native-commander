//! What a folder says about itself.

#![allow(clippy::unwrap_used)]

use std::fs;
use std::os::unix::fs::{PermissionsExt, symlink};
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant, SystemTime};

use nc_core::{Digest, Direction, FileClass, Listing, ReadOptions, SortKey, Sum, Summary, Tree};
use tempfile::{TempDir, tempdir};

fn put(folder: &Path, name: &str, size: usize, age: u64) {
    let path = folder.join(name);
    fs::create_dir_all(path.parent().unwrap()).unwrap();
    fs::write(&path, vec![b'x'; size]).unwrap();
    let file = fs::File::options().write(true).open(path).unwrap();
    let time = SystemTime::now() - Duration::from_secs(age);
    file.set_modified(time).unwrap();
}

fn at_the_end(digest: &Digest, parts: usize) -> Summary {
    let start = Instant::now();
    loop {
        let summary = digest.summary(parts);
        if !summary.running {
            return summary;
        }
        assert!(start.elapsed() < Duration::from_secs(30), "{summary:#?}");
        std::thread::sleep(Duration::from_millis(1));
    }
}

fn count(folder: &Path) -> Summary {
    at_the_end(&Digest::start(folder).unwrap(), 100)
}

fn small() -> TempDir {
    let temp = tempdir().unwrap();
    let at = temp.path();
    put(at, "README.md", 50, 500);
    put(at, "photos/summer/boat.jpg", 9_000, 400);
    put(at, "photos/cat.PNG", 4_000, 300);
    put(at, "work/letter.pdf", 700, 200);
    put(at, "work/.git/objects/ab", 6_000, 10);
    put(at, "work/main.rs", 300, 100);
    fs::create_dir(at.join("empty")).unwrap();
    temp
}

#[test]
fn says_how_much_there_is() {
    let temp = small();
    let summary = count(temp.path());
    assert_eq!(
        summary.total,
        Sum {
            files: 6,
            bytes: 20_050
        }
    );
    assert_eq!(summary.folders, 6);
    assert!(summary.on_disk > 0);
    assert_eq!((summary.unreadable, summary.other_disks), (0, 0));
}

#[test]
fn says_what_fills_it() {
    let temp = small();
    let summary = count(temp.path());
    let parts: Vec<_> = summary
        .parts
        .iter()
        .map(|part| {
            (
                part.name.to_str().unwrap(),
                part.is_folder,
                part.sum.files,
                part.sum.bytes,
            )
        })
        .collect();
    assert_eq!(
        parts,
        [
            ("photos", true, 2, 13_000),
            ("work", true, 3, 7_000),
            ("README.md", false, 1, 50),
            ("empty", true, 0, 0),
        ]
    );
    let of = |class: FileClass| summary.classes[class as usize];
    assert_eq!(
        of(FileClass::Pictures),
        Sum {
            files: 2,
            bytes: 13_000
        }
    );
    assert_eq!(
        of(FileClass::Documents),
        Sum {
            files: 2,
            bytes: 750
        }
    );
    assert_eq!(
        of(FileClass::Code),
        Sum {
            files: 1,
            bytes: 300
        }
    );
    assert_eq!(
        of(FileClass::Other),
        Sum {
            files: 1,
            bytes: 6_000
        }
    );
}

#[test]
fn knows_the_largest_and_the_latest_files() {
    let temp = small();
    let summary = count(temp.path());
    let names = |files: &[nc_core::FileFact]| -> Vec<PathBuf> {
        files.iter().map(|file| file.below.clone()).collect()
    };
    let largest = names(&summary.largest);
    let first = [
        "photos/summer/boat.jpg",
        "work/.git/objects/ab",
        "photos/cat.PNG",
    ];
    assert_eq!(largest[..3], first.map(PathBuf::from));
    // What programs keep for themselves is always new, and nobody means it.
    let latest = names(&summary.latest);
    let first = ["work/main.rs", "work/letter.pdf", "photos/cat.PNG"];
    assert_eq!(latest[..3], first.map(PathBuf::from));
    assert_eq!(latest.len(), 5);
}

#[test]
fn keeps_only_the_first_of_many() {
    let temp = tempdir().unwrap();
    for number in 0..3_000 {
        put(
            temp.path(),
            &format!("{}/{number}", number % 40),
            number,
            number as u64,
        );
    }
    let digest = Digest::start(temp.path()).unwrap();
    let summary = at_the_end(&digest, 5);
    assert_eq!(summary.total.files, 3_000);
    let sizes: Vec<_> = summary.largest.iter().map(|file| file.bytes).collect();
    assert_eq!(sizes, (2_980..3_000).rev().collect::<Vec<u64>>());
    let ages: Vec<_> = summary.latest.iter().map(|file| file.bytes).collect();
    assert_eq!(ages, (0..20).collect::<Vec<u64>>());
    assert_eq!(summary.parts.len(), 5);
    // Every folder has its sum, also those that are not among the first.
    let sum: u64 = (0..40)
        .map(|name| digest.sum_of(name.to_string().as_ref()).unwrap().bytes)
        .sum();
    assert_eq!(sum, summary.total.bytes);
    assert_eq!(digest.sum_of("nobody".as_ref()), None);
}

#[test]
fn a_file_with_two_names_fills_the_disk_once() {
    let temp = tempdir().unwrap();
    put(temp.path(), "a/one", 5_000, 1);
    fs::create_dir(temp.path().join("b")).unwrap();
    fs::hard_link(temp.path().join("a/one"), temp.path().join("b/two")).unwrap();
    let summary = count(temp.path());
    assert_eq!(
        summary.total,
        Sum {
            files: 2,
            bytes: 5_000
        }
    );
}

#[test]
fn links_are_not_followed() {
    let temp = small();
    symlink(temp.path(), temp.path().join("work/around")).unwrap();
    symlink("/", temp.path().join("everything")).unwrap();
    let summary = count(temp.path());
    assert_eq!(
        summary.total,
        Sum {
            files: 8,
            bytes: 20_050
        }
    );
}

#[test]
fn says_that_something_could_not_be_read() {
    let temp = small();
    let closed = temp.path().join("photos/summer");
    fs::set_permissions(&closed, fs::Permissions::from_mode(0o000)).unwrap();
    let may_everything = fs::read_dir(&closed).is_ok();
    let summary = count(temp.path());
    fs::set_permissions(&closed, fs::Permissions::from_mode(0o755)).unwrap();
    if !may_everything {
        assert_eq!(summary.unreadable, 1);
        assert_eq!(summary.total.files, 5);
    }
    assert!(Digest::start(&temp.path().join("nowhere")).is_err());
    assert!(Digest::start(&temp.path().join("README.md")).is_err());
}

#[test]
fn a_link_to_a_folder_is_that_folder() {
    let temp = small();
    let link = temp.path().join("photos-link");
    symlink("photos", &link).unwrap();
    assert_eq!(
        count(&link).total,
        Sum {
            files: 2,
            bytes: 13_000
        }
    );
}

fn sizes(digest: &Digest, names: &[&str]) -> Vec<Option<u64>> {
    at_the_end(digest, 0);
    let size = |name: &&str| Some(digest.sum_of(name.as_ref())?.bytes);
    names.iter().map(size).collect()
}

#[test]
fn tells_how_large_some_folders_are() {
    let temp = small();
    symlink("photos", temp.path().join("link")).unwrap();
    // One of them lies in another one, and one cannot be read.
    let names = [
        "photos",
        "photos/summer",
        "work/.git",
        "empty",
        "link",
        "README.md",
        "gone",
    ];
    let closed = temp.path().join("work/.git");
    let paths = names.map(PathBuf::from);
    let digest = Digest::start_of(temp.path(), &paths, false).unwrap();
    let known = [
        Some(13_000),
        Some(9_000),
        Some(6_000),
        Some(0),
        None,
        None,
        None,
    ];
    assert_eq!(sizes(&digest, &names), known);
    assert_eq!(sizes(&digest, &["work"]), [None]);

    fs::set_permissions(&closed, fs::Permissions::from_mode(0o000)).unwrap();
    let may_everything = fs::read_dir(&closed).is_ok();
    let digest = Digest::start_of(temp.path(), &paths, false).unwrap();
    let now = sizes(&digest, &["photos", "work/.git"]);
    fs::set_permissions(&closed, fs::Permissions::from_mode(0o755)).unwrap();
    if !may_everything {
        assert_eq!(now, [Some(13_000), None]);
    }
    assert_eq!(
        sizes(
            &Digest::start_of(temp.path(), &[], false).unwrap(),
            &["photos"]
        ),
        [None]
    );
}

#[test]
fn puts_sizes_into_a_listing() {
    let temp = small();
    let read =
        |folder: &str| Listing::open(&temp.path().join(folder), ReadOptions::default()).unwrap();
    let mut tree = Tree::new(read(""));
    let work = tree.find("work".as_ref()).unwrap();
    assert!(tree.open_folder(work, read("work")));
    let size = |tree: &Tree, path: &str| {
        let row = tree.describe(tree.find(path.as_ref()).unwrap()).unwrap();
        row.entry.size
    };
    let names = ["photos", "work", "work/.git", "empty"];
    let paths = names.map(PathBuf::from);
    let digest = Digest::start_of(temp.path(), &paths, false).unwrap();
    at_the_end(&digest, 0);
    assert!(tree.take_sizes(&digest));
    assert!(!tree.take_sizes(&digest));
    let known = [Some(13_000), Some(7_000), Some(6_000), Some(0)];
    assert_eq!(names.map(|name| size(&tree, name)), known);
    tree.sort(SortKey::Size, Direction::Descending);
    assert_eq!(tree.row(0).unwrap().entry.name(), "photos");

    // A listing that was read again keeps them, also in the opened folder.
    assert!(tree.refresh_folder(work, read("work")));
    assert_eq!(names.map(|name| size(&tree, name)), known);
    let mut again = Tree::new(read(""));
    again.take_over(tree);
    assert_eq!(names.map(|name| size(&again, name)), known);
    assert_eq!(again.row(0).unwrap().entry.name(), "photos");
    assert_eq!(size(&again, "README.md"), Some(50));

    // Something came into one of them, so its old size is wrong.
    put(temp.path(), "photos/new.jpg", 1, 0);
    let mut new = Tree::new(read(""));
    new.take_over(again);
    assert_eq!(size(&new, "photos"), None);
    assert_eq!(size(&new, "empty"), Some(0));
}

#[test]
fn can_be_left_alone() {
    // Whoever looks at another folder does not wait for this one.
    let start = Instant::now();
    drop(Digest::start(Path::new("/usr")).unwrap());
    assert!(start.elapsed() < Duration::from_secs(1));
    let digest = Digest::start(Path::new("/usr")).unwrap();
    digest.stop();
    at_the_end(&digest, 1);
}
