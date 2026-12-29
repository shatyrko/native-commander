//! Opened folders, marks and finding, without a disk.

use std::ffi::OsString;
use std::path::{Path, PathBuf};

use nc_core::{Direction, Entry, Kind, Listing, SortKey, Timestamp, Tree};

fn file(name: &str) -> Entry {
    let mut entry = Entry::new(OsString::from(name), Kind::File);
    entry.size = Some(name.len() as u64);
    entry
}

fn dated(name: &str, size: u64, seconds: i64) -> Entry {
    let mut entry = file(name);
    entry.size = Some(size);
    entry.modified = Some(Timestamp { seconds, nanos: 0 });
    entry
}

fn folder(name: &str) -> Entry {
    Entry::new(OsString::from(name), Kind::Folder)
}

fn listing(entries: Vec<Entry>) -> Listing {
    Listing::from_entries(entries)
}

/// The rows as text, two spaces for each level, `*` for a mark.
fn rows(tree: &Tree) -> Vec<String> {
    let rows = (0..tree.len()).map(|row| {
        let row = tree.row(row).unwrap();
        let mark = if row.marked { "*" } else { "" };
        let space = "  ".repeat(row.depth.into());
        format!("{space}{}{mark}", row.entry.display_name())
    });
    rows.collect()
}

fn id(tree: &Tree, path: &str) -> u32 {
    tree.find(Path::new(path)).unwrap()
}

/// `music/`, `photos/2026/sea.jpg`, `photos/old.jpg`, `notes.txt`, all opened.
fn example() -> Tree {
    let mut tree = Tree::new(listing(vec![
        folder("photos"),
        folder("music"),
        file("notes.txt"),
    ]));
    let photos = id(&tree, "photos");
    assert!(tree.open_folder(photos, listing(vec![file("old.jpg"), folder("2026")])));
    let year = id(&tree, "photos/2026");
    assert!(tree.open_folder(year, listing(vec![file("sea.jpg")])));
    tree
}

#[test]
fn opened_folders_show_their_contents_below_them() {
    let mut tree = example();
    let all = [
        "music",
        "photos",
        "  2026",
        "    sea.jpg",
        "  old.jpg",
        "notes.txt",
    ];
    assert_eq!(rows(&tree), all);
    for row in 0..tree.len() {
        let id = tree.row(row).unwrap().id;
        assert_eq!(tree.row_of(id), Some(row));
        assert_eq!(tree.find(&tree.path(id)), Some(id));
    }
    let sea = id(&tree, "photos/2026/sea.jpg");
    assert_eq!(tree.parent(sea), Some(id(&tree, "photos/2026")));

    assert!(tree.close_folder(id(&tree, "photos")));
    assert_eq!(rows(&tree), ["music", "photos", "notes.txt"]);
    assert!(tree.describe(sea).is_none());
    assert!(!tree.mark(sea, true));
    assert_eq!(tree.path(sea), PathBuf::new());
}

#[test]
fn only_a_closed_folder_can_be_opened() {
    let mut tree = example();
    let photos = id(&tree, "photos");
    let notes = id(&tree, "notes.txt");
    assert!(!tree.open_folder(photos, listing(vec![])));
    assert!(!tree.open_folder(notes, listing(vec![])));
    assert!(!tree.open_folder(12_345, listing(vec![])));
    assert!(!tree.close_folder(notes));
}

#[test]
fn an_empty_folder_opened_before_others_does_no_harm() {
    let mut tree = Tree::new(listing(vec![folder("a"), folder("b"), folder("c")]));
    for name in ["a", "b"] {
        let id = id(&tree, name);
        assert!(tree.open_folder(id, listing(vec![])));
    }
    let c = id(&tree, "c");
    assert!(tree.open_folder(c, listing(vec![file("x")])));
    assert_eq!(rows(&tree), ["a", "b", "c", "  x"]);
    assert_eq!(tree.path(id(&tree, "c/x")), Path::new("c/x"));
    let a = id(&tree, "a");
    assert!(tree.close_folder(a) && tree.close_folder(c));
    assert!(tree.open_folder(a, listing(vec![file("y")])));
    assert_eq!(rows(&tree), ["a", "  y", "b", "c"]);
}

#[test]
fn sorting_works_in_every_folder() {
    let mut tree = example();
    tree.sort(SortKey::Name, Direction::Descending);
    let all = [
        "photos",
        "  2026",
        "    sea.jpg",
        "  old.jpg",
        "music",
        "notes.txt",
    ];
    assert_eq!(rows(&tree), all);
}

#[test]
fn the_filter_keeps_the_way_to_what_it_finds() {
    let mut tree = example();
    tree.filter("sea");
    assert_eq!(rows(&tree), ["photos", "  2026", "    sea.jpg"]);
    tree.filter("notes");
    assert_eq!(rows(&tree), ["notes.txt"]);
    tree.filter("");
    assert_eq!(tree.len(), 6);
}

#[test]
fn hidden_entries_can_be_left_out() {
    let mut tree = Tree::new(listing(vec![folder(".git"), file("a"), file(".env")]));
    let git = id(&tree, ".git");
    assert!(tree.open_folder(git, listing(vec![file("config")])));
    assert_eq!(tree.len(), 4);
    tree.show_hidden(false);
    assert_eq!(rows(&tree), ["a"]);
    tree.filter("config");
    assert!(tree.is_empty());
    tree.show_hidden(true);
    assert_eq!(rows(&tree), [".git", "  config"]);
}

#[test]
fn marks() {
    let mut tree = example();
    tree.mark_all();
    assert_eq!(tree.marks().count, 3);
    assert_eq!(tree.marks().folders, 2);
    tree.mark(id(&tree, "photos/old.jpg"), true);
    assert_eq!(
        tree.chosen().len(),
        3,
        "a marked folder stands for its contents"
    );
    tree.mark(id(&tree, "photos"), false);
    let chosen: Vec<PathBuf> = tree.chosen().iter().map(|&id| tree.path(id)).collect();
    let paths = ["music", "notes.txt", "photos/old.jpg"].map(PathBuf::from);
    assert_eq!(chosen, paths);

    tree.mark_opposite();
    assert_eq!(rows(&tree)[1], "photos*");
    assert_eq!(tree.marks().count, 1);
    tree.unmark_all();
    assert_eq!(tree.marks().count, 0);
    assert!(tree.mark_again());
    assert_eq!(rows(&tree)[1], "photos*");
}

#[test]
fn unmarking_nothing_keeps_the_last_marks() {
    let mut tree = example();
    assert!(!tree.mark_again());
    tree.mark_rows(0, 1, true);
    tree.unmark_all();
    tree.unmark_all();
    assert!(tree.mark_again());
    assert_eq!(tree.marks().count, 2);
}

#[test]
fn marking_rows_past_the_end_is_harmless() {
    let mut tree = Tree::new(listing(vec![file("a"), file("b")]));
    tree.mark_rows(1, 100, true);
    assert_eq!(tree.marks().count, 1);
    let mut empty = Tree::new(listing(vec![]));
    empty.mark_rows(0, 5, true);
    assert_eq!(empty.marks().count, 0);
}

#[test]
fn marking_by_pattern_and_extension() {
    let names = ["a.JPG", "b.jpg", "c.png", "draft.jpg"];
    let mut entries: Vec<Entry> = names.map(file).into();
    entries.push(folder("folder.jpg"));
    let mut tree = Tree::new(listing(entries));
    assert_eq!(tree.mark_pattern("*.jpg | draft*", false, true), 2);
    assert_eq!(tree.mark_pattern("*.jpg", true, true), 4);
    assert_eq!(tree.mark_pattern("*", true, false), 5);
    assert_eq!(tree.mark_same_extension(id(&tree, "b.jpg"), true), 3);
    assert_eq!(tree.mark_same_extension(id(&tree, "folder.jpg"), true), 0);
}

#[test]
fn differences_between_two_folders() {
    let mut left = Tree::new(listing(vec![
        folder("same"),
        folder("only left"),
        dated("equal", 5, 100),
        dated("fat time", 5, 101),
        dated("newer left", 5, 200),
        dated("other size", 6, 100),
    ]));
    let mut right = Tree::new(listing(vec![
        folder("same"),
        dated("equal", 5, 100),
        dated("fat time", 5, 100),
        dated("newer left", 9, 100),
        dated("other size", 5, 100),
        dated("only right", 1, 1),
    ]));
    left.mark_differences(&right);
    right.mark_differences(&left);
    let marked = |tree: &Tree| -> Vec<String> {
        let rows = rows(tree).into_iter();
        rows.filter(|row| row.ends_with('*')).collect()
    };
    assert_eq!(marked(&left), ["only left*", "newer left*", "other size*"]);
    assert_eq!(marked(&right), ["only right*", "other size*"]);
}

#[test]
fn a_folder_read_again_keeps_what_the_person_did() {
    let mut old = example();
    old.sort(SortKey::Name, Direction::Descending);
    old.show_hidden(false);
    old.mark(id(&old, "photos/2026/sea.jpg"), true);
    old.mark(id(&old, "notes.txt"), true);

    let entries = vec![
        folder("photos"),
        file("notes.txt"),
        file("new"),
        file(".hidden"),
    ];
    let mut tree = Tree::new(listing(entries));
    tree.take_over(old);
    let all = [
        "photos",
        "  2026",
        "    sea.jpg*",
        "  old.jpg",
        "notes.txt*",
        "new",
    ];
    assert_eq!(rows(&tree), all);

    let photos = id(&tree, "photos");
    assert!(tree.refresh_folder(photos, listing(vec![folder("2026"), file("later.jpg")])));
    let all = [
        "photos",
        "  2026",
        "    sea.jpg*",
        "  later.jpg",
        "notes.txt*",
        "new",
    ];
    assert_eq!(rows(&tree), all);
    assert_eq!(tree.opened_folders().len(), 2);

    assert!(tree.refresh_folder(photos, listing(vec![])));
    assert_eq!(rows(&tree), ["photos", "notes.txt*", "new"]);
}

#[test]
fn an_opened_folder_that_vanished_is_forgotten() {
    let mut tree = Tree::new(listing(vec![file("photos")]));
    tree.take_over(example());
    assert_eq!(rows(&tree), ["photos"]);
}

#[test]
fn typing_the_start_of_a_name() {
    let tree = example();
    assert_eq!(tree.find_start("SE", 0), Some(3));
    assert_eq!(tree.find_start("n", 5), Some(5));
    assert_eq!(tree.find_start("m", 3), Some(0), "goes round");
    assert_eq!(tree.find_start("x", 0), None);
    assert_eq!(tree.find_start("n", 99), Some(5));
}

#[test]
fn the_size_of_a_folder_can_be_told() {
    let mut tree = example();
    tree.sort(SortKey::Size, Direction::Descending);
    let music = id(&tree, "music");
    tree.set_size(music, 1_000);
    assert_eq!(tree.row(0).unwrap().entry.size, Some(1_000));
    assert_eq!(tree.row_of(music), Some(0));
}
