//! Archives for C. `include/native_commander.h` is the contract; this only keeps it.

use std::ffi::{OsStr, c_void};
use std::os::unix::ffi::OsStrExt;
use std::path::{Path, PathBuf};
use std::slice;

use nc_core::archive::{self, Trouble};

use crate::bytes;
use crate::error::NcError;
use crate::guard::guarded;
use crate::marks::NcBytes;
use crate::ops::NcText;

/// Asked from time to time during a long call; `false` ends it.
pub type NcGoOn = Option<unsafe extern "C" fn(context: *mut c_void) -> bool>;

/// # Safety
/// `path` is null or points to `length` bytes that stay readable for `'a`.
unsafe fn path<'a>(path: *const u8, length: usize) -> &'a Path {
    // SAFETY: promised by the caller.
    Path::new(OsStr::from_bytes(unsafe { bytes(path, length) }))
}

/// Runs `act` and tells the caller how it went.
///
/// # Safety
/// `error` is null or writable.
unsafe fn report<T>(
    otherwise: T,
    error: *mut NcError,
    act: impl FnOnce() -> Result<T, Trouble>,
) -> T {
    let (result, told) = match guarded(None, || Some(act())) {
        Some(Ok(result)) => (result, NcError::none()),
        Some(Err(trouble)) => (otherwise, NcError::from(&trouble)),
        None => (otherwise, NcError::internal()),
    };
    if !error.is_null() {
        // SAFETY: not null, and the caller promises that it can be written to.
        unsafe { error.write(told) };
    }
    result
}

/// Whether a file with this name is opened like a folder.
///
/// # Safety
/// `name` is null or points to `name_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_archive_is_name(name: *const u8, name_length: usize) -> bool {
    // SAFETY: the same promise.
    let name = OsStr::from_bytes(unsafe { bytes(name, name_length) });
    guarded(false, || archive::is_archive_name(name))
}

/// The archive that a path leads to or into.
///
/// # Safety
/// `path` is null or points to `path_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_archive_of(path: *const u8, path_length: usize) -> NcBytes {
    // SAFETY: the same promise.
    let path = unsafe { self::path(path, path_length) };
    let find = || match archive::split(path) {
        Some((archive, _)) => NcBytes::new(archive.into_os_string().into_encoded_bytes()),
        None => NcBytes::empty(),
    };
    guarded(NcBytes::empty(), find)
}

/// How far the reading of an archive has come.
///
/// # Safety
/// `path` is null or points to `path_length` readable bytes. `done` and `all` are null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_archive_progress(
    path: *const u8,
    path_length: usize,
    done: *mut u64,
    all: *mut u64,
) -> bool {
    // SAFETY: the same promise.
    let path = unsafe { self::path(path, path_length) };
    let found = guarded(None, || archive::progress(path));
    let numbers = found.unwrap_or_default();
    for (to, number) in [(done, numbers.0), (all, numbers.1)] {
        if !to.is_null() {
            // SAFETY: not null, and the caller promises that it can be written to.
            unsafe { to.write(number) };
        }
    }
    found.is_some()
}

/// Ends a listing that waits for an archive.
///
/// # Safety
/// `path` is null or points to `path_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_archive_stop_listing(path: *const u8, path_length: usize) {
    // SAFETY: the same promise.
    let path = unsafe { self::path(path, path_length) };
    guarded((), || archive::stop_listing(path));
}

/// Whether something needs a password that nobody has given yet.
///
/// # Safety
/// `path` is null or points to `path_length` readable bytes. `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_archive_needs_password(
    path: *const u8,
    path_length: usize,
    error: *mut NcError,
) -> bool {
    // SAFETY: the same promises.
    unsafe {
        let path = self::path(path, path_length);
        report(false, error, || archive::needs_password(path))
    }
}

/// Tries a password.
///
/// # Safety
/// `path` and `password` are null or point to that many readable bytes. `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_archive_unlock(
    path: *const u8,
    path_length: usize,
    password: *const u8,
    password_length: usize,
    error: *mut NcError,
) -> bool {
    // SAFETY: the same promises.
    unsafe {
        let path = self::path(path, path_length);
        let password = String::from_utf8_lossy(bytes(password, password_length));
        report(false, error, || {
            archive::unlock(path, &password).map(|()| true)
        })
    }
}

/// # Safety
/// `paths` is null or points to `count` texts, and the bytes of each are readable.
unsafe fn paths_of(paths: *const NcText, count: usize) -> Vec<PathBuf> {
    if paths.is_null() {
        return Vec::new();
    }
    // SAFETY: promised by the caller.
    let paths = unsafe { slice::from_raw_parts(paths, count) };
    // SAFETY: promised by the caller, too.
    let path = |text: &NcText| unsafe { self::path(text.bytes, text.length) }.to_owned();
    paths.iter().map(path).collect()
}

/// Tells where `nc_archive_give_out` will put copies.
///
/// # Safety
/// `paths` is null or points to `count` texts, and the bytes of each are readable. `folder` is null or
/// points to `folder_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_archive_places_outside(
    paths: *const NcText,
    count: usize,
    folder: *const u8,
    folder_length: usize,
) -> NcBytes {
    // SAFETY: the same promises.
    let (paths, folder) = unsafe { (paths_of(paths, count), path(folder, folder_length)) };
    guarded(NcBytes::empty(), || {
        let places = archive::places_outside(&paths, folder);
        let places: Vec<&[u8]> = (places.iter())
            .map(|place| place.as_os_str().as_bytes())
            .collect();
        NcBytes::new(places.join(&0))
    })
}

/// Copies files and folders out of their archives.
///
/// # Safety
/// As for `nc_archive_places_outside`. `error` is null or writable, and `go_on` may be called with
/// `context` during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_archive_give_out(
    paths: *const NcText,
    count: usize,
    folder: *const u8,
    folder_length: usize,
    largest: u64,
    go_on: NcGoOn,
    context: *mut c_void,
    error: *mut NcError,
) -> bool {
    // SAFETY: the same promises.
    unsafe {
        let (paths, folder) = (paths_of(paths, count), path(folder, folder_length));
        report(false, error, || {
            if !folder.is_absolute() {
                return Err(Trouble::Missing);
            }
            let go_on = &mut || go_on.is_none_or(|go_on| go_on(context));
            archive::give_out(&paths, folder, largest, go_on).map(|()| true)
        })
    }
}

/// Puts one file of an archive into a folder for temporary files.
///
/// # Safety
/// `path` and `folder` are null or point to that many readable bytes. `go_on` may be called with `context`
/// during the call. `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_archive_take_out(
    path: *const u8,
    path_length: usize,
    folder: *const u8,
    folder_length: usize,
    largest: u64,
    go_on: NcGoOn,
    context: *mut c_void,
    error: *mut NcError,
) -> NcBytes {
    // SAFETY: the same promises.
    unsafe {
        let path = self::path(path, path_length);
        let folder = self::path(folder, folder_length);
        report(NcBytes::empty(), error, || {
            if !folder.is_absolute() {
                return Err(Trouble::Missing);
            }
            let go_on = &mut || go_on.is_none_or(|go_on| go_on(context));
            let copy = archive::take_out(path, folder, largest, go_on)?;
            Ok(NcBytes::new(copy.into_os_string().into_encoded_bytes()))
        })
    }
}
