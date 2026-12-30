//! Texts that are changed in the window, for C. `include/native_commander.h` is the contract.

use std::ffi::OsStr;
use std::io;
use std::os::unix::ffi::OsStrExt;
use std::path::Path;
use std::ptr;

use nc_core::ops::{NotSaved, TextFile, Unfit};

use crate::error::{NcError, NcErrorCode};
use crate::guard::guarded;
use crate::{NcBytes, bytes};

/// A file that is being changed. C code sees only a pointer to it.
#[derive(Debug)]
pub struct NcTextFile(TextFile);

fn told(code: NcErrorCode, message: &dyn std::fmt::Display, system: Option<&io::Error>) -> NcError {
    match system {
        Some(error) => NcError::from(error),
        None => NcError::new(code, 0, &message.to_string()),
    }
}

impl From<&Unfit> for NcError {
    fn from(unfit: &Unfit) -> Self {
        match unfit {
            Unfit::TooLarge => told(NcErrorCode::TooLarge, unfit, None),
            Unfit::NotText => told(NcErrorCode::NotText, unfit, None),
            Unfit::NotAFile => told(NcErrorCode::Other, unfit, None),
            Unfit::System(error) => told(NcErrorCode::Other, unfit, Some(error)),
        }
    }
}

impl From<&NotSaved> for NcError {
    fn from(why: &NotSaved) -> Self {
        match why {
            NotSaved::Changed => told(NcErrorCode::Changed, why, None),
            NotSaved::Gone => told(NcErrorCode::NotFound, why, None),
            NotSaved::System(error) => told(NcErrorCode::Other, why, Some(error)),
        }
    }
}

/// # Safety
/// `error` is null or writable.
unsafe fn tell(error: *mut NcError, what: NcError) {
    if !error.is_null() {
        // SAFETY: promised by the caller; the old value is not read.
        unsafe { error.write(what) };
    }
}

/// Opens a file to change it.
///
/// # Safety
/// `path` is null or points to `path_length` readable bytes. `text` and `error` are null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_text_open(
    path: *const u8,
    path_length: usize,
    largest: u64,
    text: *mut NcBytes,
    error: *mut NcError,
) -> *mut NcTextFile {
    // SAFETY: the caller promises that the bytes are readable.
    let path = Path::new(OsStr::from_bytes(unsafe { bytes(path, path_length) }));
    let opened = guarded(None, || Some(TextFile::open(path, largest)));
    let (file, read, report) = match opened {
        Some(Ok((file, read))) => (
            Box::into_raw(Box::new(NcTextFile(file))),
            NcBytes::new(read.into_bytes()),
            NcError::none(),
        ),
        Some(Err(unfit)) => (ptr::null_mut(), NcBytes::empty(), NcError::from(&unfit)),
        None => (ptr::null_mut(), NcBytes::empty(), NcError::internal()),
    };
    if !text.is_null() {
        // SAFETY: the caller promises that it can be written to; the old value is not read.
        unsafe { text.write(read) };
    }
    // SAFETY: the same promise.
    unsafe { tell(error, report) };
    file
}

/// Saves a text into its file.
///
/// # Safety
/// `file` is null or came from [`nc_text_open`], and no other thread uses it during the call. `text` is
/// null or points to `text_length` readable bytes. `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_text_save(
    file: *mut NcTextFile,
    text: *const u8,
    text_length: usize,
    anyway: bool,
    error: *mut NcError,
) -> bool {
    // SAFETY: the same promises.
    let (file, text) = unsafe { (file.as_mut(), bytes(text, text_length)) };
    let save = || match (file, std::str::from_utf8(text)) {
        (Some(file), Ok(text)) => match file.0.save(text, anyway) {
            Ok(()) => NcError::none(),
            Err(why) => NcError::from(&why),
        },
        _ => NcError::refused("this is no text, or there is no file for it"),
    };
    let report = guarded(NcError::internal(), save);
    let is_saved = report.code == NcErrorCode::Ok as u32;
    // SAFETY: the same promise.
    unsafe { tell(error, report) };
    is_saved
}

/// Whether the file may have changed since it was read or saved.
///
/// # Safety
/// `file` is null or living, and no other thread saves it during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_text_is_outdated(file: *const NcTextFile) -> bool {
    // SAFETY: the same promise.
    match unsafe { file.as_ref() } {
        Some(file) => guarded(false, || file.0.is_outdated()),
        None => false,
    }
}

/// Forgets a file. What was not saved is lost.
///
/// # Safety
/// `file` is null or came from [`nc_text_open`], was not freed before, and no other thread uses it.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_text_free(file: *mut NcTextFile) {
    guarded((), || {
        if !file.is_null() {
            // SAFETY: the pointer came from `Box::into_raw`, and the caller frees it only once.
            drop(unsafe { Box::from_raw(file) });
        }
    });
}
