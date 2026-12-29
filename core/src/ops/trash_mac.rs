//! The trash of macOS, filled by the system itself, so that "Put Back" works in the Finder.

use std::ffi::{CStr, CString, OsStr};
use std::io::{Error, ErrorKind, Result};
use std::os::unix::ffi::OsStrExt;
use std::path::{Path, PathBuf};
use std::ptr::NonNull;

use objc2::rc::{Retained, autoreleasepool};
use objc2_foundation::{
    NSCocoaErrorDomain, NSError, NSFileManager, NSPOSIXErrorDomain, NSSearchPathDirectory,
    NSSearchPathDomainMask, NSURL, NSUnderlyingErrorKey,
};

use super::trash::SystemTrash;

/// The trash that the Finder shows.
pub struct FinderTrash;

impl SystemTrash for FinderTrash {
    fn folder_for(&self, folder: &Path) -> Option<PathBuf> {
        autoreleasepool(|_| {
            // Each thread has a manager of its own, as the documentation recommends.
            let url = NSFileManager::new()
                .URLForDirectory_inDomain_appropriateForURL_create_error(
                    NSSearchPathDirectory::TrashDirectory,
                    NSSearchPathDomainMask::UserDomainMask,
                    Some(&*url_of(folder, true)?),
                    false,
                )
                .ok()?;
            Some(path_of(&url))
        })
    }

    fn put(&self, path: &Path) -> Result<PathBuf> {
        autoreleasepool(|_| {
            let is_folder = std::fs::symlink_metadata(path)?.is_dir();
            let url = url_of(path, is_folder).ok_or(ErrorKind::InvalidInput)?;
            let mut there = None;
            NSFileManager::new()
                .trashItemAtURL_resultingItemURL_error(&url, Some(&mut there))
                .map_err(|error| meaning_of(&error))?;
            // It is in the trash, but where? Without an answer the likely name is all there is.
            Ok(there.map_or_else(PathBuf::new, |url| path_of(&url)))
        })
    }
}

fn url_of(path: &Path, is_folder: bool) -> Option<Retained<NSURL>> {
    let path = CString::new(path.as_os_str().as_bytes()).ok()?;
    let start = NonNull::new(path.as_ptr().cast_mut())?;
    // SAFETY: `start` is a text with a zero byte at its end, and it is copied during the call.
    Some(unsafe {
        NSURL::fileURLWithFileSystemRepresentation_isDirectory_relativeToURL(start, is_folder, None)
    })
}

fn path_of(url: &NSURL) -> PathBuf {
    // SAFETY: the text ends with a zero byte and lives at least as long as the pool around this call.
    let path = unsafe { CStr::from_ptr(url.fileSystemRepresentation().as_ptr()) };
    PathBuf::from(OsStr::from_bytes(path.to_bytes()))
}

/// The error of the system in the words that the rest of the engine knows.
fn meaning_of(error: &NSError) -> Error {
    let (domain, code) = (error.domain(), error.code());
    // SAFETY: these are constants of the system.
    let (posix, cocoa, underlying) =
        unsafe { (NSPOSIXErrorDomain, NSCocoaErrorDomain, NSUnderlyingErrorKey) };
    if *domain == *posix {
        return Error::from_raw_os_error(i32::try_from(code).unwrap_or(libc::EIO));
    }
    if *domain == *cocoa {
        let known = match code {
            // NSFeatureUnsupportedError: this disk has no trash.
            3328 => Some(libc::EXDEV),
            // NSFileNoSuchFileError and NSFileReadNoSuchFileError
            4 | 260 => Some(libc::ENOENT),
            // NSFileReadNoPermissionError and NSFileWriteNoPermissionError
            257 | 513 => Some(libc::EPERM),
            // NSFileWriteOutOfSpaceError
            640 => Some(libc::ENOSPC),
            // NSFileWriteVolumeReadOnlyError
            642 => Some(libc::EROFS),
            _ => None,
        };
        if let Some(known) = known {
            return Error::from_raw_os_error(known);
        }
    }
    let cause = error.userInfo().objectForKey(underlying);
    match cause.and_then(|cause| cause.downcast::<NSError>().ok()) {
        Some(cause) => meaning_of(&cause),
        None => Error::from_raw_os_error(libc::EIO),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    /// Uses the real trash of whoever runs it, so it has to be asked for:
    /// `cargo test -p nc-core --lib -- --ignored`
    #[test]
    #[ignore = "puts something into the real trash"]
    fn the_real_trash_takes_things_and_says_where_they_are() {
        // Next to the home folder's other things: the folder for temporary files may be special.
        let home = PathBuf::from(std::env::var_os("HOME").unwrap());
        let folder = tempfile::tempdir_in(&home).unwrap();
        let trash = FinderTrash.folder_for(folder.path()).unwrap();
        assert_eq!(trash, home.join(".Trash"));

        let file = folder.path().join("größer 100%.txt");
        let link = folder.path().join("link");
        for text in ["one", "two"] {
            fs::write(&file, text).unwrap();
            let there = FinderTrash.put(&file).unwrap();
            assert!(!file.exists());
            assert!(there.starts_with(&trash), "{}", there.display());
            assert_eq!(fs::read_to_string(&there).unwrap(), text);
            fs::remove_file(there).unwrap();
        }
        fs::write(&file, "stays").unwrap();
        std::os::unix::fs::symlink(&file, &link).unwrap();
        let there = FinderTrash.put(&link).unwrap();
        assert!(there.is_symlink());
        assert_eq!(fs::read_to_string(&file).unwrap(), "stays");
        fs::remove_file(there).unwrap();

        let missing = FinderTrash.put(&folder.path().join("missing")).unwrap_err();
        assert_eq!(missing.kind(), ErrorKind::NotFound);
    }
}
