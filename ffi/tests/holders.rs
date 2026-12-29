//! Who uses a disk, as C sees it.

use std::ptr::null;

use native_commander::{nc_holders_free, nc_who_holds};

#[test]
fn this_program_uses_the_disk_of_the_system() {
    // SAFETY: the path is readable, and the answer is freed after its last use.
    unsafe {
        let found = nc_who_holds(b"/".as_ptr(), 1);
        let holders = std::slice::from_raw_parts((*found).holders, (*found).count);
        let own = holders.iter().find(|holder| holder.whose == 1).unwrap();
        let name = std::slice::from_raw_parts(own.name.bytes, own.name.length);
        assert!(name.starts_with(b"holders"), "{name:?}");
        assert_eq!(own.process_count, 1);
        nc_holders_free(found);
    }
}

#[test]
fn nothing_is_nobody() {
    // SAFETY: null is allowed everywhere here.
    unsafe {
        let found = nc_who_holds(null(), 0);
        assert_eq!((*found).count, 0);
        nc_holders_free(found);
        nc_holders_free(std::ptr::null_mut());
    }
}
