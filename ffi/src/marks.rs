//! The part of the C interface about hidden files, opened folders, marks and finding entries.

use std::ffi::OsStr;
use std::os::unix::ffi::{OsStrExt, OsStringExt};
use std::path::Path;
use std::ptr;

use nc_core::Tree;

use crate::guard::guarded;
use crate::types::{NcMarks, NcRow};
use crate::{NcListing, bytes, read};

/// Bytes that the caller frees, for example a path.
#[derive(Debug)]
#[repr(C)]
#[allow(missing_docs)] // The header describes every field.
pub struct NcBytes {
    pub data: *mut u8,
    pub length: usize,
}

impl NcBytes {
    pub(crate) fn new(bytes: Vec<u8>) -> Self {
        if bytes.is_empty() {
            return Self::empty();
        }
        let bytes = Box::leak(bytes.into_boxed_slice());
        Self {
            data: bytes.as_mut_ptr(),
            length: bytes.len(),
        }
    }

    pub(crate) fn empty() -> Self {
        Self {
            data: ptr::null_mut(),
            length: 0,
        }
    }
}

/// Frees bytes that a function of this library returned.
///
/// # Safety
/// `bytes` came from this library, is unchanged and was not freed before.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_bytes_free(bytes: NcBytes) {
    if !bytes.data.is_null() {
        let slice = ptr::slice_from_raw_parts_mut(bytes.data, bytes.length);
        // SAFETY: `NcBytes::new` leaked exactly this box, and the caller frees it only once.
        drop(unsafe { Box::from_raw(slice) });
    }
}

/// Runs `change` on a listing, or returns `otherwise` for a null pointer or after a panic.
///
/// # Safety
/// `listing` is null or a living listing that no other thread uses during the call.
unsafe fn change<T: Default>(listing: *mut NcListing, change: impl FnOnce(&mut Tree) -> T) -> T {
    // SAFETY: promised by the caller.
    match unsafe { listing.as_mut() } {
        Some(listing) => guarded(T::default(), || change(&mut listing.0)),
        None => T::default(),
    }
}

/// Takes a listing back from the caller, who must not use it any more.
///
/// # Safety
/// `listing` is null or a living listing that nobody uses.
unsafe fn take(listing: *mut NcListing) -> Option<Tree> {
    if listing.is_null() {
        return None;
    }
    // SAFETY: the pointer came from `Box::into_raw`, and the caller gives it away.
    Some(unsafe { Box::from_raw(listing) }.0)
}

/// Shows or leaves out hidden entries.
///
/// # Safety
/// `listing` is null or a living listing that no other thread uses during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_show_hidden(listing: *mut NcListing, shown: bool) {
    // SAFETY: the same promise.
    unsafe { change(listing, |tree| tree.show_hidden(shown)) }
}

/// Shows the contents of a folder below its row.
///
/// # Safety
/// `listing` is null or a living listing that no other thread uses during the call. `contents` is
/// null or a living listing that nobody uses; it belongs to the library after the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_open_folder(
    listing: *mut NcListing,
    id: u32,
    contents: *mut NcListing,
) -> bool {
    // SAFETY: the same promises.
    let contents = guarded(None, || unsafe { take(contents) });
    let Some(contents) = contents else {
        return false;
    };
    // SAFETY: the same promise.
    unsafe {
        change(listing, |tree| {
            tree.open_folder(id, contents.into_listing())
        })
    }
}

/// Replaces the contents of an opened folder by what was read now.
///
/// # Safety
/// As for [`nc_listing_open_folder`].
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_refresh_folder(
    listing: *mut NcListing,
    id: u32,
    contents: *mut NcListing,
) -> bool {
    // SAFETY: the same promises.
    let contents = guarded(None, || unsafe { take(contents) });
    let Some(contents) = contents else {
        return false;
    };
    // SAFETY: the same promise.
    unsafe {
        change(listing, |tree| {
            tree.refresh_folder(id, contents.into_listing())
        })
    }
}

/// Hides the contents of a folder.
///
/// # Safety
/// `listing` is null or a living listing that no other thread uses during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_close_folder(listing: *mut NcListing, id: u32) -> bool {
    // SAFETY: the same promise.
    unsafe { change(listing, |tree| tree.close_folder(id)) }
}

/// Writes the ids of the opened folders to `out` and returns how many there are.
///
/// # Safety
/// `listing` is null or a living listing that no other thread changes during the call. `out` is null
/// or has room for `capacity` numbers.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_opened_folders(
    listing: *const NcListing,
    out: *mut u32,
    capacity: usize,
) -> usize {
    // SAFETY: the same promise.
    let ids = unsafe { read(listing, Vec::new(), Tree::opened_folders) };
    // SAFETY: the same promise.
    unsafe { write_ids(&ids, out, capacity) }
}

/// Takes over order, filter, marks and opened folders of an older listing, and frees that.
///
/// # Safety
/// `listing` is null or a living listing that no other thread uses during the call. `old` is null or
/// another living listing that nobody uses; it belongs to the library after the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_take_over(listing: *mut NcListing, old: *mut NcListing) {
    // SAFETY: the same promises.
    let old = guarded(None, || unsafe { take(old) });
    if let Some(old) = old {
        // SAFETY: the same promise.
        unsafe { change(listing, |tree| tree.take_over(old)) }
    }
}

/// Describes an entry, shown or not.
///
/// # Safety
/// `listing` is null or a living listing that no other thread changes during the call. `out` is null
/// or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_entry(
    listing: *const NcListing,
    id: u32,
    out: *mut NcRow,
) -> bool {
    if out.is_null() {
        return false;
    }
    let find = |tree: &Tree| tree.describe(id).map(|row| NcRow::new(&row));
    // SAFETY: the same promise.
    let found = unsafe { read(listing, None, find) };
    // SAFETY: `out` is not null, and the caller promises that it can be written to.
    unsafe { out.write(found.unwrap_or_else(NcRow::empty)) };
    found.is_some()
}

/// Whether an entry lies in an archive.
///
/// # Safety
/// `listing` is null or a living listing that no other thread changes during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_is_packed(listing: *const NcListing, id: u32) -> bool {
    let find = |tree: &Tree| tree.describe(id).is_some_and(|row| row.entry.packed);
    // SAFETY: the same promise.
    unsafe { read(listing, false, find) }
}

/// The opened folder in which an entry lies.
///
/// # Safety
/// `listing` is null or a living listing that no other thread changes during the call. `out` is null
/// or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_parent(
    listing: *const NcListing,
    id: u32,
    out: *mut u32,
) -> bool {
    // SAFETY: the same promise.
    let found = unsafe { read(listing, None, |tree| tree.parent(id)) };
    if let (Some(found), false) = (found, out.is_null()) {
        // SAFETY: `out` is not null, and the caller promises that it can be written to.
        unsafe { out.write(found) };
    }
    found.is_some()
}

/// The path of an entry inside of the folder of the listing.
///
/// # Safety
/// `listing` is null or a living listing that no other thread changes during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_path(listing: *const NcListing, id: u32) -> NcBytes {
    // SAFETY: the same promise.
    let path = unsafe {
        read(listing, Vec::new(), |tree| {
            tree.path(id).into_os_string().into_vec()
        })
    };
    NcBytes::new(path)
}

/// Finds an entry by its path inside of the folder of the listing.
///
/// # Safety
/// `listing` is null or a living listing that no other thread changes during the call. `path` is null
/// or points to `path_length` readable bytes. `out` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_find(
    listing: *const NcListing,
    path: *const u8,
    path_length: usize,
    out: *mut u32,
) -> bool {
    // SAFETY: the caller promises that the bytes are readable.
    let path = Path::new(OsStr::from_bytes(unsafe { bytes(path, path_length) }));
    // SAFETY: the same promise.
    let found = unsafe { read(listing, None, |tree| tree.find(path)) };
    if let (Some(found), false) = (found, out.is_null()) {
        // SAFETY: `out` is not null, and the caller promises that it can be written to.
        unsafe { out.write(found) };
    }
    found.is_some()
}

/// Finds the next row whose name starts with a text.
///
/// # Safety
/// `listing` is null or a living listing that no other thread changes during the call. `text` is null
/// or points to `text_length` readable bytes. `out_row` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_find_start(
    listing: *const NcListing,
    text: *const u8,
    text_length: usize,
    from_row: usize,
    out_row: *mut usize,
) -> bool {
    // SAFETY: the caller promises that the bytes are readable.
    let text = unsafe { bytes(text, text_length) };
    let find = |tree: &Tree| tree.find_start(&String::from_utf8_lossy(text), from_row);
    // SAFETY: the same promise.
    let found = unsafe { read(listing, None, find) };
    if let (Some(found), false) = (found, out_row.is_null()) {
        // SAFETY: `out_row` is not null, and the caller promises that it can be written to.
        unsafe { out_row.write(found) };
    }
    found.is_some()
}

/// Marks or unmarks an entry.
///
/// # Safety
/// `listing` is null or a living listing that no other thread uses during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_mark(listing: *mut NcListing, id: u32, marked: bool) -> bool {
    // SAFETY: the same promise.
    unsafe { change(listing, |tree| tree.mark(id, marked)) }
}

/// Marks or unmarks rows.
///
/// # Safety
/// `listing` is null or a living listing that no other thread uses during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_mark_rows(
    listing: *mut NcListing,
    first: usize,
    last: usize,
    marked: bool,
) {
    // SAFETY: the same promise.
    unsafe { change(listing, |tree| tree.mark_rows(first, last, marked)) }
}

/// Changes the marks of the whole folder. `how` is an `NcMarkAll`.
///
/// # Safety
/// `listing` is null or a living listing that no other thread uses during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_mark_all(listing: *mut NcListing, how: u32) -> bool {
    let work = |tree: &mut Tree| {
        match how {
            0 => tree.unmark_all(),
            1 => tree.mark_all(),
            2 => tree.mark_opposite(),
            3 => return tree.mark_again(),
            _ => return false,
        }
        true
    };
    // SAFETY: the same promise.
    unsafe { change(listing, work) }
}

/// Marks or unmarks the entries whose names fit a pattern.
///
/// # Safety
/// `listing` is null or a living listing that no other thread uses during the call. `pattern` is null
/// or points to `pattern_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_mark_pattern(
    listing: *mut NcListing,
    pattern: *const u8,
    pattern_length: usize,
    with_folders: bool,
    marked: bool,
) -> usize {
    // SAFETY: the caller promises that the bytes are readable.
    let pattern = String::from_utf8_lossy(unsafe { bytes(pattern, pattern_length) });
    // SAFETY: the same promise.
    unsafe {
        change(listing, |tree| {
            tree.mark_pattern(&pattern, with_folders, marked)
        })
    }
}

/// Marks or unmarks the files with the same extension.
///
/// # Safety
/// `listing` is null or a living listing that no other thread uses during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_mark_same_extension(
    listing: *mut NcListing,
    id: u32,
    marked: bool,
) -> usize {
    // SAFETY: the same promise.
    unsafe { change(listing, |tree| tree.mark_same_extension(id, marked)) }
}

/// Marks in both listings what the other one does not have like this.
///
/// # Safety
/// Both are null or living listings that no other thread uses during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_mark_differences(
    one: *mut NcListing,
    other: *mut NcListing,
) -> usize {
    if ptr::eq(one, other) {
        return 0;
    }
    // SAFETY: the same promise, and they are not the same listing.
    let (Some(one), Some(other)) = (unsafe { one.as_mut() }, unsafe { other.as_mut() }) else {
        return 0;
    };
    guarded(0, || {
        one.0.mark_differences(&other.0) + other.0.mark_differences(&one.0)
    })
}

/// How much is marked.
///
/// # Safety
/// `listing` is null or a living listing that no other thread changes during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_marks(listing: *const NcListing) -> NcMarks {
    let count = |tree: &Tree| {
        let marks = tree.marks();
        NcMarks {
            count: marks.count,
            folders: marks.folders,
            bytes: marks.bytes,
            packed: marks.packed,
        }
    };
    // SAFETY: the same promise.
    unsafe { read(listing, NcMarks::default(), count) }
}

/// Writes the ids of the marked entries to `out` and returns how many there are.
///
/// # Safety
/// `listing` is null or a living listing that no other thread changes during the call. `out` is null
/// or has room for `capacity` numbers.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_chosen(
    listing: *const NcListing,
    out: *mut u32,
    capacity: usize,
) -> usize {
    // SAFETY: the same promise.
    let ids = unsafe { read(listing, Vec::new(), Tree::chosen) };
    // SAFETY: the same promise.
    unsafe { write_ids(&ids, out, capacity) }
}

/// # Safety
/// `out` is null or has room for `capacity` numbers.
unsafe fn write_ids(ids: &[u32], out: *mut u32, capacity: usize) -> usize {
    if !out.is_null() {
        let count = ids.len().min(capacity);
        // SAFETY: there is room for `count` numbers, and a new vector does not overlap it.
        unsafe { ptr::copy_nonoverlapping(ids.as_ptr(), out, count) };
    }
    ids.len()
}
