//! Checksums, as a C program uses them.

#![allow(clippy::unwrap_used)]

use std::ffi::c_void;
use std::fs;
use std::os::unix::ffi::OsStrExt;
use std::ptr::{null, null_mut};
use std::slice;

use native_commander::*;

#[test]
fn a_file_and_a_list() {
    unsafe extern "C" fn count(context: *mut c_void, done: u64) -> bool {
        // SAFETY: the test gives a number and waits.
        unsafe { *context.cast::<u64>() = done };
        true
    }
    unsafe extern "C" fn no(_: *mut c_void, _: u64) -> bool {
        false
    }
    let folder = tempfile::tempdir().unwrap();
    let path = folder.path().join("a");
    fs::write(&path, "hello").unwrap();
    let path = path.as_os_str().as_bytes();
    // SAFETY: all texts are readable, all places are writable, and everything is freed once.
    unsafe {
        let mut sums = [std::mem::zeroed::<NcChecksum>(); 4];
        let mut error = std::mem::zeroed::<NcError>();
        let mut done = 0_u64;
        let context = (&raw mut done).cast();
        let out = sums.as_mut_ptr();
        assert!(nc_checksums(
            path.as_ptr(),
            path.len(),
            0b0101,
            out,
            Some(count),
            context,
            &mut error
        ));
        assert_eq!((error.code, done), (0, 5));
        assert_eq!(sums.map(|sum| sum.length), [16, 0, 32, 0]);
        assert_eq!(
            (sums[0].bytes[0], sums[2].bytes[0], sums[2].way),
            (0x5d, 0x2c, 2)
        );
        assert!(!nc_checksums(
            path.as_ptr(),
            path.len(),
            15,
            out,
            Some(no),
            null_mut(),
            &mut error
        ));
        assert_eq!(error.code, 10);
        assert!(!nc_checksums(
            b"/nowhere".as_ptr(),
            8,
            15,
            null_mut(),
            None,
            null_mut(),
            &mut error
        ));
        assert_ne!(error.code, 0);

        let text = b"5d41402abc4b2a76b9719d911017c592  a\nSHA1 (b) = aaf4c61ddcc5e8a2dabede0f3b482cd9aea9434d\n";
        let mut sum = sums[0];
        assert!(nc_checksum_find(text.as_ptr(), 35, &mut sum));
        assert_eq!((sum.way, sum.bytes[15]), (0, 0x92));
        assert!(!nc_checksum_find(b"what".as_ptr(), 4, &mut sum));
        assert_eq!(sum.length, 0);

        assert!(
            nc_claims_is_name(b"MD5SUMS".as_ptr(), 7) && !nc_claims_is_name(b"a.txt".as_ptr(), 5)
        );
        let claims = nc_claims_read(text.as_ptr(), text.len());
        let all = slice::from_raw_parts((*claims).claims, (*claims).count);
        assert_eq!(all.len(), 2);
        assert_eq!(
            slice::from_raw_parts(all[1].path.bytes, all[1].path.length),
            b"b"
        );
        let written = nc_claims_write(all.as_ptr(), 1);
        assert_eq!(
            slice::from_raw_parts(written.data, written.length),
            &text[..36]
        );
        nc_bytes_free(written);
        nc_claims_free(claims);
        nc_claims_free(null_mut());
        assert_eq!(nc_claims_write(null(), 0).length, 0);
    }
}
