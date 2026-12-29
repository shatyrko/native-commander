//! What is in a folder, through the C interface.

use std::fs;
use std::mem::MaybeUninit;
use std::path::Path;
use std::ptr::{null, null_mut};
use std::slice;
use std::time::{Duration, Instant};

use native_commander::*;
use tempfile::tempdir;

fn start(folder: &Path) -> (*mut NcDigest, u32) {
    let folder = folder.as_os_str().as_encoded_bytes();
    let mut error = MaybeUninit::uninit();
    // SAFETY: the folder is readable, and `error` is always written.
    unsafe {
        let digest = nc_digest_start(folder.as_ptr(), folder.len(), error.as_mut_ptr());
        (digest, error.assume_init().code)
    }
}

fn entries<'a>(first: *const NcDigestEntry, count: usize) -> Vec<(&'a str, u64, bool)> {
    // SAFETY: the arrays and texts live as long as the view, which the test frees last.
    let entries = unsafe { slice::from_raw_parts(first, count) };
    let text = |entry: &NcDigestEntry| {
        // SAFETY: the same.
        let bytes = unsafe { slice::from_raw_parts(entry.below, entry.below_length) };
        std::str::from_utf8(bytes).unwrap()
    };
    let facts = entries.iter();
    facts
        .map(|entry| (text(entry), entry.sum.bytes, entry.is_folder))
        .collect()
}

#[test]
fn counts_and_describes() {
    let temp = tempdir().unwrap();
    fs::create_dir_all(temp.path().join("a/b")).unwrap();
    fs::write(temp.path().join("a/b/one.jpg"), [0; 900]).unwrap();
    fs::write(temp.path().join("a/two.rs"), [0; 80]).unwrap();
    fs::write(temp.path().join("three"), [0; 7]).unwrap();
    let (digest, code) = start(temp.path());
    assert_eq!(code, NcErrorCode::Ok as u32);
    let begin = Instant::now();
    // SAFETY: the digest and each view are living until they are freed.
    unsafe {
        let view = loop {
            let view = nc_digest_view(digest, 10);
            if !(*view).running {
                break view;
            }
            nc_digest_view_free(view);
            assert!(begin.elapsed() < Duration::from_secs(20));
        };
        let mut sum = NcSum::default();
        assert!(nc_digest_sum_of(digest, b"a".as_ptr(), 1, &raw mut sum));
        assert_eq!((sum.files, sum.bytes), (2, 980));
        assert!(!nc_digest_sum_of(
            digest,
            b"three".as_ptr(),
            5,
            &raw mut sum
        ));
        assert_eq!((sum.files, sum.bytes), (0, 0));
        // The view needs nobody any more.
        nc_digest_free(digest);
        let seen = &*view;
        assert_eq!(
            (seen.total.files, seen.total.bytes, seen.folders),
            (3, 987, 2)
        );
        assert_eq!((seen.classes[0].bytes, seen.classes[4].bytes), (900, 80));
        assert_eq!(
            entries(seen.parts, seen.part_count),
            [("a", 980, true), ("three", 7, false)]
        );
        let largest = [
            ("a/b/one.jpg", 900, false),
            ("a/two.rs", 80, false),
            ("three", 7, false),
        ];
        assert_eq!(entries(seen.largest, seen.largest_count), largest);
        assert_eq!(seen.latest_count, 3);
        assert!((*seen.latest).modified > 1_700_000_000);
        nc_digest_view_free(view);
    }
}

#[test]
fn fills_the_sizes_of_a_listing() {
    let temp = tempdir().unwrap();
    fs::create_dir_all(temp.path().join("a/b")).unwrap();
    fs::write(temp.path().join("a/b/one"), [0; 900]).unwrap();
    fs::create_dir(temp.path().join("c")).unwrap();
    let folder = temp.path().as_os_str().as_encoded_bytes();
    let inside = [NcText {
        bytes: b"a".as_ptr(),
        length: 1,
    }];
    let begin = Instant::now();
    // SAFETY: everything is living until it is freed at the end, and the texts are readable.
    unsafe {
        let digest = nc_digest_start_of(
            folder.as_ptr(),
            folder.len(),
            inside.as_ptr(),
            1,
            false,
            null_mut(),
        );
        let listing = nc_listing_open(folder.as_ptr(), folder.len(), 0, null_mut());
        assert_eq!(nc_listing_count(listing), 2);
        let is_running = || {
            let view = nc_digest_view(digest, 0);
            let running = (*view).running;
            nc_digest_view_free(view);
            running
        };
        while is_running() {
            assert!(begin.elapsed() < Duration::from_secs(20));
        }
        assert!(nc_listing_take_sizes(listing, digest));
        assert!(!nc_listing_take_sizes(listing, digest));
        let mut row = MaybeUninit::uninit();
        assert!(nc_listing_row(listing, 0, row.as_mut_ptr()));
        let first = row.assume_init();
        assert_eq!((first.has_size, first.size), (true, 900));
        assert!(nc_listing_row(listing, 1, row.as_mut_ptr()));
        assert!(!row.assume_init().has_size);
        nc_listing_free(listing);
        nc_digest_free(digest);
    }
}

#[test]
fn bears_everything() {
    let (digest, code) = start(Path::new("/nowhere/at/all"));
    assert!(digest.is_null());
    assert_eq!(code, NcErrorCode::NotFound as u32);
    // SAFETY: null pointers are allowed everywhere.
    unsafe {
        assert!(nc_digest_start(null(), 3, null_mut()).is_null());
        assert!(nc_digest_view(null(), 3).is_null());
        assert!(!nc_digest_sum_of(null(), null(), 3, null_mut()));
        assert!(nc_digest_start_of(null(), 0, null(), 5, true, null_mut()).is_null());
        assert!(!nc_listing_take_sizes(null_mut(), null()));
        nc_digest_free(null_mut());
        nc_digest_view_free(null_mut());
    }
}
