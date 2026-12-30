//! The C interface of the core. `include/native_commander.h` describes it for the callers and is
//! the contract; this file only keeps it. The file operations and the terminal have a header and
//! a module of their own.

mod about;
mod archive;
mod checksums;
mod digest;
mod document;
mod error;
mod guard;
mod holders;
mod links;
mod marks;
mod model;
mod ops;
mod pages;
mod search;
mod terminal;
mod text;
mod types;
mod visits;

use std::ffi::OsStr;
use std::io::{self, ErrorKind};
use std::os::unix::ffi::OsStrExt;
use std::path::Path;
use std::ptr;
use std::slice;

use nc_core::{Direction, ReadOptions, SortKey, Tree};

pub use about::*;
pub use archive::*;
pub use checksums::*;
pub use digest::*;
pub use document::*;
pub use error::{NcError, NcErrorCode};
use guard::guarded;
pub use holders::*;
pub use links::*;
pub use marks::*;
pub use model::*;
pub use ops::*;
pub use pages::*;
pub use search::*;
pub use terminal::*;
pub use text::*;
pub use types::{NcMarks, NcRow};
pub use visits::*;

/// What a pane shows: a folder and the folders opened in it. C code sees only a pointer to it.
#[derive(Debug)]
pub struct NcListing(Tree);

/// Reads a folder and puts it in name order.
///
/// # Safety
/// `path` is null or points to `path_length` readable bytes. `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_open(
    path: *const u8,
    path_length: usize,
    threads: u32,
    error: *mut NcError,
) -> *mut NcListing {
    let result = guarded(None, || {
        // SAFETY: the caller promises that the bytes are readable.
        let path = unsafe { bytes(path, path_length) };
        let options = ReadOptions {
            threads: threads as usize,
        };
        Some(if path.is_empty() {
            Err(io::Error::new(ErrorKind::InvalidInput, "no path given"))
        } else {
            Tree::open(Path::new(OsStr::from_bytes(path)), options)
        })
    });
    let (listing, report) = match result {
        Some(Ok(listing)) => (Box::into_raw(Box::new(NcListing(listing))), NcError::none()),
        Some(Err(error)) => (ptr::null_mut(), NcError::from(&error)),
        None => (ptr::null_mut(), NcError::internal()),
    };
    if !error.is_null() {
        // SAFETY: the caller promises that a pointer that is not null can be written to. `write`
        // does not read the old value, which may be uninitialised memory.
        unsafe { error.write(report) };
    }
    listing
}

/// Ends the life of a listing.
///
/// # Safety
/// `listing` is null or came from [`nc_listing_open`] and was not freed before.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_free(listing: *mut NcListing) {
    guarded((), || {
        if !listing.is_null() {
            // SAFETY: the pointer came from `Box::into_raw`, and the caller frees it only once.
            drop(unsafe { Box::from_raw(listing) });
        }
    });
}

/// Changes the order of the rows.
///
/// # Safety
/// `listing` is null or a living listing that no other thread uses during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_sort(
    listing: *mut NcListing,
    key: u32,
    direction: u32,
) -> bool {
    guarded(false, || {
        let key = match key {
            0 => SortKey::Name,
            1 => SortKey::Size,
            2 => SortKey::Modified,
            3 => SortKey::Kind,
            _ => return false,
        };
        let direction = match direction {
            0 => Direction::Ascending,
            1 => Direction::Descending,
            _ => return false,
        };
        // SAFETY: the caller promises a living listing for this thread alone.
        let Some(listing) = (unsafe { listing.as_mut() }) else {
            return false;
        };
        listing.0.sort(key, direction);
        true
    })
}

/// Shows only the entries whose name contains the text.
///
/// # Safety
/// `listing` is null or a living listing that no other thread uses during the call. `text` is null
/// or points to `text_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_filter(
    listing: *mut NcListing,
    text: *const u8,
    text_length: usize,
) -> bool {
    guarded(false, || {
        // SAFETY: the caller promises that the bytes are readable.
        let text = String::from_utf8_lossy(unsafe { bytes(text, text_length) });
        // SAFETY: the caller promises a living listing for this thread alone.
        let Some(listing) = (unsafe { listing.as_mut() }) else {
            return false;
        };
        listing.0.filter(&text);
        true
    })
}

/// The number of rows that are shown.
///
/// # Safety
/// `listing` is null or a living listing that no other thread changes during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_count(listing: *const NcListing) -> usize {
    // SAFETY: the same promise.
    unsafe { read(listing, 0, Tree::len) }
}

/// The number of entries in the folder.
///
/// # Safety
/// `listing` is null or a living listing that no other thread changes during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_total(listing: *const NcListing) -> usize {
    // SAFETY: the same promise.
    unsafe { read(listing, 0, |tree| tree.listing().total()) }
}

/// The number of folders among all entries.
///
/// # Safety
/// `listing` is null or a living listing that no other thread changes during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_total_folders(listing: *const NcListing) -> usize {
    // SAFETY: the same promise.
    unsafe { read(listing, 0, |tree| tree.listing().total_folders()) }
}

/// Whether the folder was read to its end.
///
/// # Safety
/// `listing` is null or a living listing that no other thread changes during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_is_complete(listing: *const NcListing) -> bool {
    // SAFETY: the same promise.
    unsafe { read(listing, false, |tree| tree.listing().is_complete()) }
}

/// Describes one row.
///
/// # Safety
/// `listing` is null or a living listing that no other thread changes during the call. `out` is null
/// or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_row(
    listing: *const NcListing,
    row: usize,
    out: *mut NcRow,
) -> bool {
    if out.is_null() {
        return false;
    }
    let find = |tree: &Tree| tree.row(row).map(|row| NcRow::new(&row));
    // SAFETY: the same promise.
    let found = unsafe { read(listing, None, find) };
    // SAFETY: `out` is not null, and the caller promises that it can be written to.
    unsafe { out.write(found.unwrap_or_else(NcRow::empty)) };
    found.is_some()
}

/// Finds the row of an entry.
///
/// # Safety
/// `listing` is null or a living listing that no other thread changes during the call. `out_row` is
/// null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_row_of_id(
    listing: *const NcListing,
    id: u32,
    out_row: *mut usize,
) -> bool {
    if out_row.is_null() {
        return false;
    }
    // SAFETY: the same promise.
    let found = unsafe { read(listing, None, |tree| tree.row_of(id)) };
    // SAFETY: `out_row` is not null, and the caller promises that it can be written to.
    unsafe { out_row.write(found.unwrap_or(0)) };
    found.is_some()
}

/// Runs `question` on a listing, or returns `otherwise` for a null pointer or after a panic.
///
/// # Safety
/// `listing` is null or a living listing that no other thread changes during the call.
unsafe fn read<T>(listing: *const NcListing, otherwise: T, question: impl FnOnce(&Tree) -> T) -> T {
    // SAFETY: promised by the caller.
    match unsafe { listing.as_ref() } {
        Some(listing) => guarded(otherwise, || question(&listing.0)),
        None => otherwise,
    }
}

/// The bytes that a caller passed, or none for a null pointer or an impossible length.
///
/// # Safety
/// `start` is null or points to `length` bytes that stay readable and unchanged for `'a`.
unsafe fn bytes<'a>(start: *const u8, length: usize) -> &'a [u8] {
    if start.is_null() || isize::try_from(length).is_err() {
        return &[];
    }
    // SAFETY: not null, not too long, and the caller promises the rest.
    unsafe { slice::from_raw_parts(start, length) }
}
