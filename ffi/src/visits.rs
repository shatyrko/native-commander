//! The part of the C interface that finds folders by a few letters.

use std::ffi::OsStr;
use std::os::unix::ffi::OsStrExt;
use std::path::Path;
use std::ptr;

use nc_core::Visits;

use crate::bytes;
use crate::guard::guarded;
use crate::marks::NcBytes;

/// The folders that were visited. C code sees only a pointer to it.
#[derive(Debug)]
pub struct NcVisits(Visits);

/// # Safety
/// `path` is null or points to `length` bytes that stay readable for `'a`.
unsafe fn path<'a>(path: *const u8, length: usize) -> &'a Path {
    // SAFETY: promised by the caller.
    Path::new(OsStr::from_bytes(unsafe { bytes(path, length) }))
}

/// Reads the visits from a file.
///
/// # Safety
/// `file` is null or points to `file_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_visits_open(file: *const u8, file_length: usize) -> *mut NcVisits {
    // SAFETY: the same promise.
    let file = unsafe { path(file, file_length) };
    guarded(ptr::null_mut(), || {
        Box::into_raw(Box::new(NcVisits(Visits::open(file))))
    })
}

/// Frees the visits.
///
/// # Safety
/// `visits` is null or came from [`nc_visits_open`] and was not freed before.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_visits_free(visits: *mut NcVisits) {
    if !visits.is_null() {
        // SAFETY: the pointer came from `Box::into_raw`, and the caller frees it only once.
        drop(unsafe { Box::from_raw(visits) });
    }
}

/// Counts a visit.
///
/// # Safety
/// `visits` is null or living and not used by another thread. `folder` is null or points to
/// `folder_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_visits_add(
    visits: *mut NcVisits,
    folder: *const u8,
    folder_length: usize,
    now: u64,
) {
    // SAFETY: the same promises.
    let (visits, folder) = unsafe { (visits.as_mut(), path(folder, folder_length)) };
    if let Some(visits) = visits {
        guarded((), || visits.0.add(folder, now));
    }
}

/// Forgets a folder.
///
/// # Safety
/// As for [`nc_visits_add`].
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_visits_forget(
    visits: *mut NcVisits,
    folder: *const u8,
    folder_length: usize,
) {
    // SAFETY: the same promises.
    let (visits, folder) = unsafe { (visits.as_mut(), path(folder, folder_length)) };
    if let Some(visits) = visits {
        guarded((), || visits.0.forget(folder));
    }
}

/// The best folders for a text, with a zero byte after each path.
///
/// # Safety
/// `visits` is null or living and not changed by another thread. `text` is null or points to
/// `text_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_visits_search(
    visits: *const NcVisits,
    text: *const u8,
    text_length: usize,
    now: u64,
    most: usize,
) -> NcBytes {
    // SAFETY: the same promises.
    let (visits, text) = unsafe { (visits.as_ref(), bytes(text, text_length)) };
    let Some(visits) = visits else {
        return NcBytes::empty();
    };
    guarded(NcBytes::empty(), || {
        let mut all = Vec::new();
        for path in visits.0.search(&String::from_utf8_lossy(text), now, most) {
            all.extend_from_slice(path.as_os_str().as_bytes());
            all.push(0);
        }
        NcBytes::new(all)
    })
}

/// Writes the visits to their file.
///
/// # Safety
/// `visits` is null or living and not changed by another thread.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_visits_save(visits: *const NcVisits) -> bool {
    // SAFETY: the same promise.
    let visits = unsafe { visits.as_ref() };
    visits.is_some_and(|visits| guarded(false, || visits.0.save().is_ok()))
}
