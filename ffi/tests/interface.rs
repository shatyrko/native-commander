//! The C interface, called the way a foreign caller would call it.

use std::ffi::CStr;
use std::fs;
use std::mem::MaybeUninit;
use std::path::Path;
use std::ptr::{null, null_mut};
use std::slice;
use std::thread;

use native_commander::*;
use tempfile::{TempDir, tempdir};

fn folder_with(names: &[&str]) -> TempDir {
    let temp = tempdir().unwrap();
    for (size, name) in names.iter().enumerate() {
        fs::write(temp.path().join(name), vec![b'x'; size]).unwrap();
    }
    temp
}

fn open(path: &Path) -> (*mut NcListing, NcError) {
    let path = path.as_os_str().as_encoded_bytes();
    let mut error = MaybeUninit::uninit();
    // SAFETY: the path is readable, and `error` is always written.
    unsafe {
        let listing = nc_listing_open(path.as_ptr(), path.len(), 0, error.as_mut_ptr());
        (listing, error.assume_init())
    }
}

fn row(listing: *const NcListing, row: usize) -> Option<NcRow> {
    let mut out = MaybeUninit::uninit();
    // SAFETY: the tests pass living listings or null, and `out` is always written.
    unsafe { nc_listing_row(listing, row, out.as_mut_ptr()).then(|| out.assume_init()) }
}

fn display_name(row: &NcRow) -> &str {
    // SAFETY: the texts live as long as the listing, which the tests free last.
    let bytes = unsafe { slice::from_raw_parts(row.display_name, row.display_name_length) };
    std::str::from_utf8(bytes).unwrap()
}

fn names(listing: *const NcListing) -> Vec<String> {
    // SAFETY: the tests pass living listings.
    let count = unsafe { nc_listing_count(listing) };
    (0..count)
        .map(|index| display_name(&row(listing, index).unwrap()).to_owned())
        .collect()
}

#[test]
fn opens_sorts_filters_and_frees() {
    let temp = folder_with(&["b10", "b9", "a"]);
    fs::create_dir(temp.path().join("z")).unwrap();
    let (listing, error) = open(temp.path());
    assert!(!listing.is_null());
    assert_eq!(error.code, NcErrorCode::Ok as u32);
    assert_eq!(names(listing), ["z", "a", "b9", "b10"]);

    // SAFETY: the listing is alive until the last line.
    unsafe {
        assert!(nc_listing_sort(listing, 1, 1));
        assert_eq!(names(listing), ["z", "a", "b9", "b10"]);
        assert!(nc_listing_sort(listing, 1, 0));
        assert_eq!(names(listing), ["z", "b10", "b9", "a"]);

        assert!(nc_listing_filter(listing, b"B".as_ptr(), 1));
        assert_eq!(names(listing), ["b10", "b9"]);
        assert_eq!(nc_listing_total(listing), 4);
        assert_eq!(nc_listing_total_folders(listing), 1);
        assert!(nc_listing_is_complete(listing));

        assert!(nc_listing_filter(listing, null(), 0));
        assert_eq!(nc_listing_count(listing), 4);
        nc_listing_free(listing);
    }
}

#[test]
fn texts_and_ids_outlive_a_sort_and_a_filter() {
    let temp = folder_with(&["one", "two", "three"]);
    let (listing, _) = open(temp.path());
    let before = row(listing, 0).unwrap();
    assert_eq!(display_name(&before), "one");
    let mut index = usize::MAX;
    // SAFETY: the listing is alive until the last line.
    unsafe {
        nc_listing_sort(listing, 0, 1);
        assert_eq!(display_name(&before), "one");
        assert!(nc_listing_row_of_id(listing, before.id, &mut index));
        assert_eq!(index, 2);
        nc_listing_filter(listing, b"t".as_ptr(), 1);
        assert_eq!(display_name(&before), "one");
        assert!(!nc_listing_row_of_id(listing, before.id, &mut index));
        assert_eq!(index, 0);
        nc_listing_free(listing);
    }
}

#[test]
fn null_and_numbers_out_of_range_are_harmless() {
    let temp = folder_with(&["file"]);
    let (listing, _) = open(temp.path());
    // SAFETY: null is allowed everywhere, and the listing is alive until the last line.
    unsafe {
        assert!(nc_listing_open(null(), 0, 0, null_mut()).is_null());
        assert!(nc_listing_open(null(), 99, 0, null_mut()).is_null());
        assert!(!nc_listing_sort(null_mut(), 0, 0));
        assert!(!nc_listing_filter(null_mut(), null(), 5));
        assert_eq!(nc_listing_count(null()), 0);
        assert_eq!(nc_listing_total(null()), 0);
        assert_eq!(nc_listing_total_folders(null()), 0);
        assert!(!nc_listing_is_complete(null()));
        assert!(!nc_listing_row(null(), 0, null_mut()));
        assert!(!nc_listing_row(listing, 0, null_mut()));
        assert!(!nc_listing_row_of_id(null(), 0, null_mut()));
        assert!(!nc_listing_row_of_id(listing, 0, null_mut()));
        nc_listing_free(null_mut());

        assert!(row(null(), 0).is_none());
        assert!(row(listing, 1).is_none());
        assert!(row(listing, usize::MAX).is_none());
        let mut index = 7;
        assert!(!nc_listing_row_of_id(listing, u32::MAX, &mut index));
        assert!(!nc_listing_sort(listing, 4, 0));
        assert!(!nc_listing_sort(listing, 0, 2));
        assert!(nc_listing_filter(listing, null(), 5));
        assert_eq!(nc_listing_count(listing), 1);
        nc_listing_free(listing);
    }
}

#[test]
fn errors_say_what_happened() {
    let temp = folder_with(&["file"]);
    let (listing, error) = open(&temp.path().join("missing"));
    assert!(listing.is_null());
    assert_eq!(error.code, NcErrorCode::NotFound as u32);
    assert_ne!(error.os_code, 0);
    // SAFETY: the message always ends with a zero byte.
    let message = unsafe { CStr::from_ptr(error.message.as_ptr()) };
    assert!(!message.to_str().unwrap().is_empty());

    let (_, error) = open(&temp.path().join("file"));
    assert_eq!(error.code, NcErrorCode::NotAFolder as u32);
    let (_, error) = open(Path::new("/with\0zero"));
    assert_eq!(error.code, NcErrorCode::InvalidArgument as u32);
    let (_, error) = open(Path::new(""));
    assert_eq!(error.code, NcErrorCode::InvalidArgument as u32);
}

#[test]
fn a_listing_can_be_opened_on_one_thread_and_used_on_another() {
    let temp = folder_with(&["a", "b"]);
    let path = temp.path().to_owned();
    let address = thread::spawn(move || open(&path).0 as usize)
        .join()
        .unwrap();
    let listing = address as *mut NcListing;
    assert_eq!(names(listing), ["a", "b"]);
    // SAFETY: the other thread has ended, and this is the only use left.
    unsafe { nc_listing_free(listing) };
}

#[cfg(target_os = "linux")]
#[test]
fn a_name_that_is_not_utf8_has_exact_bytes_and_a_readable_form() {
    use std::ffi::OsStr;
    use std::os::unix::ffi::OsStrExt;

    let temp = tempdir().unwrap();
    fs::write(temp.path().join(OsStr::from_bytes(b"\xfe\xff")), b"").unwrap();
    let (listing, _) = open(temp.path());
    let found = row(listing, 0).unwrap();
    assert_eq!(display_name(&found), "\u{fffd}\u{fffd}");
    // SAFETY: the listing is freed after the last use of its texts.
    unsafe {
        let name = slice::from_raw_parts(found.name, found.name_length);
        assert_eq!(name, b"\xfe\xff");
        nc_listing_free(listing);
    }
}
