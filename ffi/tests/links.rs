//! Telling the core which things on a server are links, as C code does it.

#![allow(clippy::unwrap_used)]

use std::ptr;

use native_commander::{NcLinks, nc_links_add, nc_links_tell_with};

unsafe extern "C" fn tell(_: *const u8, _: usize, links: *mut NcLinks) -> bool {
    // SAFETY: the pointers lead to constants, and the list is the one of this call.
    unsafe {
        nc_links_add(links, b"name".as_ptr(), 4, b"../there".as_ptr(), 8);
        nc_links_add(links, ptr::null(), 0, ptr::null(), 0);
    }
    true
}

#[test]
fn only_the_first_one_counts() {
    // SAFETY: `tell` can be called at any time, and null is allowed.
    unsafe {
        assert!(!nc_links_tell_with(None));
        assert!(nc_links_tell_with(Some(tell)));
        assert!(!nc_links_tell_with(Some(tell)));
        nc_links_add(ptr::null_mut(), b"name".as_ptr(), 4, ptr::null(), 0);
    }
}
