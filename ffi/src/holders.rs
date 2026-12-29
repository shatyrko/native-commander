//! The part of the C interface that tells which programs use a disk.

use std::ffi::OsStr;
use std::mem::offset_of;
use std::os::unix::ffi::OsStrExt;
use std::path::Path;
use std::ptr;

use nc_core::{Holder, Whose, who_holds};

use crate::bytes;
use crate::guard::guarded;
use crate::ops::NcText;

/// A program that uses something on a disk.
#[derive(Clone, Copy, Debug)]
#[repr(C)]
pub struct NcHolder {
    /// Its short name.
    pub name: NcText,
    /// The path of something that it has open there; may be empty.
    pub file: NcText,
    /// How many processes of it do so.
    pub process_count: usize,
    /// See `NcWhose`.
    pub whose: u8,
}

/// All that were found.
#[derive(Debug)]
#[repr(C)]
pub struct NcHolders {
    /// So many as `count` says.
    pub holders: *const NcHolder,
    /// How many.
    pub count: usize,
}

/// The view with what its pointers lead to. `view` has to be the first field.
#[repr(C)]
struct Kept {
    view: NcHolders,
    holders: Box<[NcHolder]>,
    found: Vec<Holder>,
}

const _: () = {
    assert!(size_of::<NcHolder>() == 48 && size_of::<NcHolders>() == 16);
    assert!(offset_of!(Kept, view) == 0);
    assert!(Whose::Other as u8 == 0 && Whose::Ours as u8 == 1 && Whose::Started as u8 == 2);
};

/// Looks for the programs that use the disk that is mounted at a folder. Asks every program.
///
/// # Safety
/// `mounted` is null or points to `mounted_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_who_holds(mounted: *const u8, mounted_length: usize) -> *mut NcHolders {
    guarded(ptr::null_mut(), || {
        // SAFETY: the caller promises that it can be read.
        let mounted = unsafe { bytes(mounted, mounted_length) };
        let found = if mounted.is_empty() {
            Vec::new()
        } else {
            who_holds(Path::new(OsStr::from_bytes(mounted)))
        };
        let text = |bytes: &[u8]| NcText {
            bytes: bytes.as_ptr(),
            length: bytes.len(),
        };
        let holders: Box<[NcHolder]> = found
            .iter()
            .map(|holder| NcHolder {
                name: text(holder.name.as_bytes()),
                file: text(match holder.files.first() {
                    Some(file) => file.as_os_str().as_bytes(),
                    None => &[],
                }),
                process_count: holder.processes.len(),
                whose: holder.whose as u8,
            })
            .collect();
        // What the pointers lead to is on the heap and does not move with the box.
        let view = NcHolders {
            holders: holders.as_ptr(),
            count: holders.len(),
        };
        let kept = Kept {
            view,
            holders,
            found,
        };
        Box::into_raw(Box::new(kept)).cast()
    })
}

/// Frees what [`nc_who_holds`] has found.
///
/// # Safety
/// `found` is null or came from [`nc_who_holds`] and was not freed before.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_holders_free(found: *mut NcHolders) {
    guarded((), || {
        if !found.is_null() {
            // SAFETY: the pointer came from a box of `Kept`, whose first field is the view.
            let kept = unsafe { Box::from_raw(found.cast::<Kept>()) };
            let Kept { holders, found, .. } = *kept;
            drop((holders, found));
        }
    });
}
