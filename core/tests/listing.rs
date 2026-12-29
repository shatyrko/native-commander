//! Order and filter, on entries made in memory.

use std::ffi::OsString;
use std::os::unix::ffi::OsStringExt;

use nc_core::{Direction, Entry, Kind, Listing, SortKey, Target, Timestamp};

const UP: Direction = Direction::Ascending;
const DOWN: Direction = Direction::Descending;

fn folder(name: &str) -> Entry {
    Entry::new(name.into(), Kind::Folder)
}

fn file(name: &str, size: u64, seconds: i64) -> Entry {
    let mut entry = Entry::new(name.into(), Kind::File);
    entry.size = Some(size);
    entry.modified = Some(Timestamp { seconds, nanos: 0 });
    entry
}

fn named(names: &[&str]) -> Listing {
    Listing::from_entries(names.iter().map(|name| file(name, 0, 0)).collect())
}

fn names(listing: &Listing) -> Vec<&str> {
    (0..listing.len())
        .map(|row| listing.row(row).unwrap().1.display_name())
        .collect()
}

#[test]
fn opens_in_name_order_with_folders_first() {
    let listing = Listing::from_entries(vec![
        file("file10", 1, 0),
        folder("zoo"),
        file("File2", 1, 0),
        folder("Alps"),
        file("apple", 1, 0),
    ]);
    assert_eq!(names(&listing), ["Alps", "zoo", "apple", "File2", "file10"]);
    assert_eq!(listing.total_folders(), 2);
    assert!(listing.is_complete());
}

#[test]
fn folders_stay_first_in_descending_order() {
    let mut listing = Listing::from_entries(vec![
        file("a", 1, 0),
        folder("b"),
        file("c", 1, 0),
        folder("d"),
    ]);
    listing.sort(SortKey::Name, DOWN);
    assert_eq!(names(&listing), ["d", "b", "c", "a"]);
}

#[test]
fn a_link_to_a_folder_is_listed_with_the_folders() {
    let mut link = Entry::new("m-link".into(), Kind::Symlink);
    link.target = Target::Folder;
    let mut broken = Entry::new("a-broken".into(), Kind::Symlink);
    broken.target = Target::Broken;
    let listing = Listing::from_entries(vec![file("b", 0, 0), broken, link, folder("z")]);
    assert_eq!(names(&listing), ["m-link", "z", "a-broken", "b"]);
}

#[test]
fn equal_sizes_come_in_name_order_in_both_directions() {
    let mut listing = Listing::from_entries(vec![
        file("c", 5, 0),
        file("a", 5, 0),
        file("big", 9, 0),
        file("b", 5, 0),
        folder("y"),
        folder("x"),
    ]);
    listing.sort(SortKey::Size, UP);
    assert_eq!(names(&listing), ["x", "y", "a", "b", "c", "big"]);
    listing.sort(SortKey::Size, DOWN);
    assert_eq!(names(&listing), ["x", "y", "big", "a", "b", "c"]);
}

#[test]
fn an_unknown_size_is_smaller_than_an_empty_file() {
    let unknown = Entry::new("unknown".into(), Kind::File);
    let mut listing = Listing::from_entries(vec![file("empty", 0, 0), unknown]);
    listing.sort(SortKey::Size, UP);
    assert_eq!(names(&listing), ["unknown", "empty"]);
}

#[test]
fn dates_sort_below_a_second_and_before_1970() {
    let mut late = file("late", 0, 10);
    late.modified = Some(Timestamp {
        seconds: 10,
        nanos: 7,
    });
    let mut listing =
        Listing::from_entries(vec![late, file("early", 0, 10), file("ancient", 0, -5)]);
    listing.sort(SortKey::Modified, UP);
    assert_eq!(names(&listing), ["ancient", "early", "late"]);
    listing.sort(SortKey::Modified, DOWN);
    assert_eq!(names(&listing), ["late", "early", "ancient"]);
}

#[test]
fn kinds_sort_by_extension_and_links_come_last() {
    let mut link = Entry::new("a.aaa".into(), Kind::Symlink);
    link.target = Target::File;
    let mut listing = Listing::from_entries(vec![
        link,
        file("b.TXT", 0, 0),
        file("a.txt", 0, 0),
        file("z.jpg", 0, 0),
        file("no extension", 0, 0),
        file(".hidden", 0, 0),
        folder("folder.zip"),
        folder("another"),
    ]);
    listing.sort(SortKey::Kind, UP);
    assert_eq!(
        names(&listing),
        [
            "another",
            "folder.zip",
            ".hidden",
            "no extension",
            "z.jpg",
            "a.txt",
            "b.TXT",
            "a.aaa"
        ]
    );
}

#[test]
fn names_that_differ_only_in_case_or_zeros_have_a_fixed_order() {
    for input in [["A", "a", "01", "1"], ["1", "01", "a", "A"]] {
        assert_eq!(names(&named(&input)), ["01", "1", "A", "a"]);
    }
}

#[test]
fn the_filter_ignores_case_and_works_in_any_alphabet() {
    let mut listing = named(&["Report.pdf", "Звіт.pdf", "Caf\u{e9}.txt", "notes"]);
    listing.filter("REPORT");
    assert_eq!(names(&listing), ["Report.pdf"]);
    listing.filter("звіт");
    assert_eq!(names(&listing), ["Звіт.pdf"]);
    // The same letter typed as two characters.
    listing.filter("CAFE\u{301}");
    assert_eq!(names(&listing), ["Caf\u{e9}.txt"]);
    listing.filter("");
    assert_eq!(listing.len(), 4);
}

#[test]
fn the_filter_is_not_a_pattern() {
    let mut listing = named(&["a.b", "axb", "a*b"]);
    listing.filter("a.b");
    assert_eq!(names(&listing), ["a.b"]);
    listing.filter("*");
    assert_eq!(names(&listing), ["a*b"]);
}

#[test]
fn narrowing_and_widening_the_filter_give_the_same_rows_as_a_fresh_one() {
    let all = ["abc", "ab", "a", "bc", "xabcx", "c"];
    let mut typed = named(&all);
    for text in ["a", "ab", "abc", "ab", "b", "bc", "", "c"] {
        typed.filter(text);
        let mut fresh = named(&all);
        fresh.filter(text);
        assert_eq!(names(&typed), names(&fresh), "after {text:?}");
    }
}

#[test]
fn sort_and_filter_do_not_undo_each_other() {
    let mut listing = Listing::from_entries(vec![
        file("log1", 3, 0),
        file("other", 9, 0),
        file("log2", 1, 0),
        file("log3", 2, 0),
    ]);
    listing.filter("log");
    listing.sort(SortKey::Size, UP);
    assert_eq!(names(&listing), ["log2", "log3", "log1"]);
    listing.filter("log3");
    listing.filter("");
    assert_eq!(names(&listing), ["log2", "log3", "log1", "other"]);
    assert_eq!(listing.total(), 4);
}

#[test]
fn an_id_finds_its_row_after_every_change() {
    let mut listing = Listing::from_entries(vec![
        file("a", 3, 0),
        file("b", 2, 0),
        file("c", 1, 0),
        folder("d"),
    ]);
    let (id, _) = listing.row(1).unwrap();
    listing.sort(SortKey::Size, UP);
    let row = listing.row_of(id).unwrap();
    assert_eq!(row, 3);
    assert_eq!(listing.row(row).unwrap().1.display_name(), "a");
    listing.filter("b");
    assert_eq!(listing.row_of(id), None);
    listing.filter("");
    assert_eq!(listing.row_of(id), Some(3));
    assert_eq!(listing.row_of(4), None);
    assert_eq!(listing.row_of(u32::MAX), None);
}

#[test]
fn an_empty_folder_and_rows_past_the_end() {
    let mut listing = Listing::from_entries(Vec::new());
    listing.sort(SortKey::Kind, DOWN);
    listing.filter("x");
    assert!(listing.is_empty());
    assert!(listing.row(0).is_none());
    assert!(named(&["a"]).row(1).is_none());
    assert!(named(&["a"]).row(usize::MAX).is_none());
}

#[test]
fn a_name_that_is_not_utf8_is_kept_and_can_be_read_and_found() {
    let raw = b"bad-\xff-name.txt".to_vec();
    let entry = Entry::new(OsString::from_vec(raw.clone()), Kind::File);
    let mut listing = Listing::from_entries(vec![entry, file("good.txt", 0, 0)]);
    listing.filter("BAD-");
    let (_, entry) = listing.row(0).unwrap();
    assert_eq!(entry.display_name(), "bad-\u{fffd}-name.txt");
    assert_eq!(entry.name().as_encoded_bytes(), raw);
}
