//! Links that their file system shows as the folder they lead to, as GVfs does with servers.
//!
//! No such file system is needed here: some real folders are declared to be links in truth. Whatever happens,
//! nobody may touch or count what is in them. macOS has no such file systems.

#![cfg(target_os = "linux")]
#![allow(clippy::unwrap_used)]

mod ops_common;

use std::ffi::{OsStr, OsString};
use std::fs;
use std::os::fd::BorrowedFd;
use std::os::unix::fs::PermissionsExt;
use std::path::{Path, PathBuf};
use std::sync::Once;
use std::thread;
use std::time::Duration;

use nc_core::ops::{FailureKind, JobState};
use nc_core::{
    Digest, Kind, LinkTeller, Links, Listing, Query, ReadOptions, Search, Target, tell_links_with,
};
use ops_common::*;

/// Everything below a folder with this name is on the server.
const SERVER: &str = "server";
/// Below this one nobody knows the truth.
const SILENT: &str = "silent";
/// The permissions of all folders on the server. No other folder here has them.
const MARK: u32 = 0o705;

struct Teller;

impl LinkTeller for Teller {
    fn is_needed(&self, folder: BorrowedFd<'_>) -> bool {
        let folder = fs::File::from(folder.try_clone_to_owned().unwrap());
        folder.metadata().unwrap().permissions().mode() & 0o777 == MARK
    }

    fn links_in(&self, folder: &Path) -> Option<Links> {
        if folder.iter().any(|part| part == SILENT) {
            return None;
        }
        let names = fs::read_dir(folder).ok()?.flatten();
        let links = names
            .map(|item| item.file_name())
            .filter(|name| name.to_string_lossy().starts_with("link-"))
            .map(|name| (name, OsString::from("../far away")))
            .collect();
        Some(links)
    }
}

/// `stuff` on the server: a file, a folder with a file, and two "links", one to a folder and one to a file.
fn world(server: &str) -> (World, PathBuf) {
    static ONCE: Once = Once::new();
    ONCE.call_once(|| assert!(tell_links_with(Box::new(Teller))));
    let world = World::new();
    let stuff = format!("{server}/stuff");
    for (path, text) in [
        ("a.txt", "a"),
        ("inner/b.txt", "bb"),
        ("inner/link-deep/precious.txt", "do not touch"),
        ("link-folder/precious.txt", "do not touch"),
        ("link-folder/more/precious.txt", "do not touch"),
        ("link-file", "a file"),
    ] {
        world.write(format!("{stuff}/{path}"), text);
    }
    for folder in [
        "",
        "inner",
        "inner/link-deep",
        "link-folder",
        "link-folder/more",
    ] {
        set_mode(&world.path(&stuff).join(folder), MARK);
    }
    set_mode(&world.path(server), MARK);
    let stuff = world.path(stuff);
    (world, stuff)
}

fn precious(stuff: &Path) -> usize {
    let texts = ["inner/link-deep", "link-folder", "link-folder/more"];
    let files = texts
        .iter()
        .map(|text| stuff.join(text).join("precious.txt"));
    files.filter(|file| file.exists()).count()
}

#[test]
fn deleting_leaves_alone_what_a_link_leads_to() {
    let (world, stuff) = world(SERVER);
    let job = world.engine().delete_for_good(vec![stuff.clone()]).unwrap();
    let job = world.wait(job);
    // A real server would have removed the two links. These here are folders, so the system refuses.
    assert_eq!(job.state, JobState::DoneWithFailures);
    assert_eq!(precious(&stuff), 3);
    assert_eq!(names_in(&stuff), ["inner", "link-folder"]);
    assert_eq!(names_in(&stuff.join("inner")), ["link-deep"]);
}

#[test]
fn deleting_a_link_itself_does_not_look_inside() {
    let (world, stuff) = world(SERVER);
    let link = stuff.join("link-folder");
    world.wait(world.engine().delete_for_good(vec![link]).unwrap());
    assert_eq!(precious(&stuff), 3);
}

#[test]
fn an_empty_one_goes_like_a_link() {
    let (world, stuff) = world(SERVER);
    let link = stuff.join("link-folder");
    fs::remove_dir_all(&link).unwrap();
    fs::create_dir(&link).unwrap();
    world.done(world.engine().delete_for_good(vec![link.clone()]).unwrap());
    assert!(!exists(link));
}

#[test]
fn where_nobody_knows_nothing_in_folders_is_deleted() {
    let (world, stuff) = world(SILENT);
    let job = world.engine().delete_for_good(vec![stuff.clone()]).unwrap();
    let job = world.wait(job);
    assert_eq!(precious(&stuff), 3);
    assert_eq!(read(stuff.join("inner/b.txt")), "bb");
    assert_eq!(read(stuff.join("a.txt")), "a");
    assert_eq!(job.failures[0].kind, FailureKind::NotPossible);
}

#[test]
fn a_copy_gets_the_link_and_not_what_it_leads_to() {
    let (world, stuff) = world(SERVER);
    fs::create_dir(world.path("to")).unwrap();
    world.copy(&[stuff], &world.path("to"));
    let copy = world.path("to/stuff");
    for link in ["link-folder", "link-file", "inner/link-deep"] {
        let text = fs::read_link(copy.join(link)).unwrap();
        assert_eq!(text, Path::new("../far away"), "{link}");
    }
    assert_eq!(read(copy.join("inner/b.txt")), "bb");
}

#[test]
fn the_list_shows_them_as_links() {
    let (_world, stuff) = world(SERVER);
    let listing = Listing::open(&stuff, ReadOptions::default()).unwrap();
    let kind = |name: &str| {
        let entry = listing
            .entry(listing.find(OsStr::new(name)).unwrap())
            .unwrap();
        (entry.kind, entry.target)
    };
    assert_eq!(kind("inner"), (Kind::Folder, Target::NotALink));
    assert_eq!(kind("link-folder"), (Kind::Symlink, Target::Folder));
    assert_eq!(kind("link-file"), (Kind::Symlink, Target::File));
}

#[test]
fn nobody_counts_or_searches_in_them() {
    let (_world, stuff) = world(SERVER);
    let digest = Digest::start(&stuff).unwrap();
    let search = Search::start(&stuff, &Query::default()).unwrap();
    let chosen = [PathBuf::from("inner"), PathBuf::from("link-folder")];
    let some = Digest::start_of(&stuff, &chosen, false).unwrap();
    while digest.summary(1).running || search.progress().running || some.summary(1).running {
        thread::sleep(Duration::from_millis(1));
    }
    let summary = digest.summary(1);
    // a.txt, b.txt, the link to a file as the file it seems to be, and the other two links.
    assert_eq!((summary.total.files, summary.total.bytes), (5, 9));
    assert_eq!(some.sum_of(OsStr::new("inner")).unwrap().files, 2);
    assert_eq!(some.sum_of(OsStr::new("link-folder")), None);
    let found = search.listing();
    let has = |path: &str| found.find(OsStr::new(path)).is_some();
    assert!(has("link-folder") && has("inner/link-deep") && has("inner/b.txt"));
    assert!(!has("link-folder/precious.txt") && !has("inner/link-deep/precious.txt"));
}
