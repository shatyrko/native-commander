//! Looking for files through the C interface.

use std::ffi::CStr;
use std::fs;
use std::mem::{MaybeUninit, zeroed};
use std::path::Path;
use std::process::Command;
use std::ptr::{null, null_mut};
use std::slice;
use std::time::{Duration, Instant};

use native_commander::*;
use tempfile::tempdir;

fn query() -> NcQuery {
    // SAFETY: null, 0 and false are all allowed; the header promises that this is a valid query.
    unsafe { zeroed() }
}

fn start(folder: &Path, query: &NcQuery) -> (*mut NcSearch, NcError) {
    let folder = folder.as_os_str().as_encoded_bytes();
    let mut error = MaybeUninit::uninit();
    // SAFETY: folder and query are readable, and `error` is always written.
    unsafe {
        let search = nc_search_start(folder.as_ptr(), folder.len(), query, error.as_mut_ptr());
        (search, error.assume_init())
    }
}

fn text<'a>(data: *const u8, length: usize) -> &'a str {
    assert!(!data.is_null());
    // SAFETY: the texts live as long as the listing, which the test frees last.
    std::str::from_utf8(unsafe { slice::from_raw_parts(data, length) }).unwrap()
}

#[test]
fn finds_a_line_and_follows_a_new_name() {
    let temp = tempdir().unwrap();
    fs::create_dir_all(temp.path().join("a/b")).unwrap();
    fs::write(temp.path().join("a/b/one.txt"), "first\nthe Sea\nsea\n").unwrap();
    fs::write(temp.path().join("a/two.log"), "sea").unwrap();
    let (contents, extensions) = ("SEA", "md, txt");
    let query = NcQuery {
        contents: contents.as_ptr(),
        contents_length: contents.len(),
        extensions: extensions.as_ptr(),
        extensions_length: extensions.len(),
        ..query()
    };
    let (search, error) = start(temp.path(), &query);
    assert_eq!(error.code, NcErrorCode::Ok as u32);
    let begin = Instant::now();
    // SAFETY: search and listing are living until they are freed at the end.
    unsafe {
        while nc_search_progress(search).running {
            assert!(begin.elapsed() < Duration::from_secs(20));
        }
        let progress = nc_search_progress(search);
        assert_eq!((progress.looked_at, progress.found), (4, 1));
        let listing = nc_search_listing(search);
        assert_eq!(nc_listing_count(listing), 1);
        let mut found = MaybeUninit::uninit();
        assert!(nc_listing_found(listing, 0, found.as_mut_ptr()));
        let found = found.assume_init();
        assert_eq!(text(found.place, found.place_length), "a/b");
        assert_eq!(text(found.line, found.line_length), "the Sea");
        assert_eq!((found.line_number, found.line_count), (2, 2));

        let (old, new) = ("a/b/one.txt", "a/b/1.txt");
        nc_search_renamed(search, old.as_ptr(), old.len(), new.as_ptr(), new.len());
        assert!(nc_search_progress(search).version > progress.version);
        // Nobody has renamed it on the disk, so the old name comes back and the new one goes.
        nc_search_look_again(search);
        assert_eq!(nc_search_progress(search).found, 1);
        fs::remove_file(temp.path().join(old)).unwrap();
        nc_search_look_again(search);
        assert_eq!(nc_search_progress(search).found, 0);
        nc_search_free(search);
        nc_listing_free(listing);
    }
}

#[test]
fn what_is_in_an_archive_says_so() {
    let temp = tempdir().unwrap();
    fs::write(temp.path().join("sea.txt"), "sea").unwrap();
    let packed = Command::new("tar")
        .current_dir(temp.path())
        .args(["-cf", "all.tar", "sea.txt"])
        .status();
    assert!(packed.unwrap().success());
    let name = "sea";
    let query = NcQuery {
        name: name.as_ptr(),
        name_length: name.len(),
        archives: true,
        ..query()
    };
    let (search, _) = start(temp.path(), &query);
    let begin = Instant::now();
    // SAFETY: search and listing are living until they are freed at the end.
    unsafe {
        while nc_search_progress(search).running {
            assert!(begin.elapsed() < Duration::from_secs(20));
        }
        let listing = nc_search_listing(search);
        assert_eq!(nc_listing_count(listing), 2);
        let mut ids = Vec::new();
        for path in ["sea.txt", "all.tar/sea.txt"] {
            let mut id = 0;
            assert!(nc_listing_find(
                listing,
                path.as_ptr(),
                path.len(),
                &raw mut id
            ));
            assert!(nc_listing_mark(listing, id, true));
            ids.push(id);
        }
        assert!(!nc_listing_is_packed(listing, ids[0]));
        assert!(nc_listing_is_packed(listing, ids[1]));
        assert!(!nc_listing_is_packed(listing, 99));
        assert!(!nc_listing_is_packed(null(), 0));
        let marks = nc_listing_marks(listing);
        assert_eq!((marks.count, marks.packed), (2, 1));
        nc_search_free(search);
        nc_listing_free(listing);
    }
}

#[test]
fn a_wrong_query_is_explained_and_null_is_harmless() {
    let wrong = "[";
    let regex = NcQuery {
        name: wrong.as_ptr(),
        name_length: wrong.len(),
        regex: true,
        ..query()
    };
    let (search, error) = start(Path::new("/"), &regex);
    assert!(search.is_null());
    assert_eq!(error.code, NcErrorCode::InvalidArgument as u32);
    // SAFETY: the message ends with a zero byte.
    let message = unsafe { CStr::from_ptr(error.message.as_ptr()) };
    assert!(message.to_str().unwrap().contains("regular expression"));

    assert!(
        start(
            Path::new("/"),
            &NcQuery {
                kinds: 9,
                ..query()
            }
        )
        .0
        .is_null()
    );
    assert!(start(Path::new(""), &query()).0.is_null());
    // SAFETY: null is allowed everywhere.
    unsafe {
        assert!(nc_search_start(null(), 0, null(), null_mut()).is_null());
        assert!(!nc_search_progress(null()).running);
        assert!(nc_search_listing(null()).is_null());
        nc_search_stop(null());
        nc_search_look_again(null());
        nc_search_renamed(null(), null(), 0, null(), 0);
        nc_search_free(null_mut());
        assert!(!nc_listing_found(null(), 0, null_mut()));
        let mut found = MaybeUninit::uninit();
        assert!(!nc_listing_found(null(), 0, found.as_mut_ptr()));
        assert!(found.assume_init().place.is_null());
    }
}
