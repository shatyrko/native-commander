//! What an archive or a package says about itself, for C.

use std::ffi::{OsStr, OsString, c_void};
use std::mem::offset_of;
use std::os::unix::ffi::OsStrExt;
use std::ptr;

use nc_core::archive::{About, Sort, about, is_told_name};

use crate::archive::NcGoOn;
use crate::bytes;
use crate::document::{path_of, tell};
use crate::error::NcError;
use crate::guard::guarded;
use crate::ops::NcText;

/// Something that lies directly in the archive.
#[derive(Clone, Copy, Debug)]
#[repr(C)]
pub struct NcTop {
    /// Its name.
    pub name: NcText,
    /// How many files, itself included if it is one.
    pub files: u64,
    /// Bytes of all of them.
    pub size: u64,
    /// Whether other things are in it.
    pub is_folder: bool,
}

/// What an archive says about itself. Texts that it does not have are empty.
#[derive(Clone, Copy, Debug)]
#[repr(C)]
pub struct NcAbout {
    /// Of the program in it.
    pub name: NcText,
    /// Of the program in it.
    pub version: NcText,
    /// One line.
    pub summary: NcText,
    /// Several lines.
    pub description: NcText,
    /// The person or company that has made it.
    pub maker: NcText,
    /// The rules for using it.
    pub license: NcText,
    /// Its page on the web.
    pub homepage: NcText,
    /// The computers that it is for.
    pub architecture: NcText,
    /// Other packages, or what an app may do on a phone.
    pub needs: *const NcText,
    /// How many.
    pub need_count: usize,
    /// The first level, the largest first.
    pub top: *const NcTop,
    /// How many.
    pub top_count: usize,
    /// The first files of a package.
    pub paths: *const NcText,
    /// How many.
    pub path_count: usize,
    /// Bytes that it says it will take; 0 if it does not.
    pub installed: u64,
    /// Files in it.
    pub files: u64,
    /// Folders in it.
    pub folders: u64,
    /// Bytes of all files.
    pub size: u64,
    /// See `NcSort`.
    pub sort: u8,
    /// Whether something in it needs a password.
    pub is_locked: bool,
    /// Whether there is more that was not read.
    pub is_cut: bool,
}

/// The view with what its pointers lead to. `view` has to be the first field.
#[repr(C)]
struct Kept {
    view: NcAbout,
    needs: Box<[NcText]>,
    top: Box<[NcTop]>,
    paths: Box<[NcText]>,
    about: Box<About>,
}

const _: () = {
    assert!(size_of::<NcTop>() == 40 && size_of::<NcAbout>() == 216);
    assert!(offset_of!(NcAbout, sort) == 208 && offset_of!(Kept, view) == 0);
    assert!(Sort::Archive as u8 == 0 && Sort::OneFile as u8 == 1 && Sort::Debian as u8 == 2);
    assert!(Sort::Rpm as u8 == 3 && Sort::Arch as u8 == 4 && Sort::Java as u8 == 5);
    assert!(Sort::Android as u8 == 6 && Sort::Python as u8 == 7 && Sort::Disc as u8 == 8);
};

fn text(bytes: &[u8]) -> NcText {
    NcText {
        bytes: bytes.as_ptr(),
        length: bytes.len(),
    }
}

/// Whether [`nc_about_read`] can say something about a file with this name.
///
/// # Safety
/// `name` is null or points to `name_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_about_is_name(name: *const u8, name_length: usize) -> bool {
    // SAFETY: the same promise.
    let name = OsStr::from_bytes(unsafe { bytes(name, name_length) });
    guarded(false, || is_told_name(name))
}

/// Reads what an archive says about itself.
///
/// # Safety
/// `path` is null or points to `path_length` readable bytes. `go_on` is null or may be called with `context` until this
/// returns. `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_about_read(
    path: *const u8,
    path_length: usize,
    go_on: NcGoOn,
    context: *mut c_void,
    error: *mut NcError,
) -> *mut NcAbout {
    // SAFETY: the same promise.
    let path = unsafe { path_of(path, path_length) };
    // SAFETY: the same promise.
    let mut ask = || go_on.is_none_or(|ask| unsafe { ask(context) });
    let read = || match about(path, &mut ask) {
        Ok(found) => (keep(found), NcError::none()),
        Err(trouble) => (ptr::null_mut(), NcError::from(&trouble)),
    };
    let (found, report) = guarded((ptr::null_mut(), NcError::internal()), read);
    // SAFETY: the same promise.
    unsafe { tell(error, report) };
    found
}

fn keep(found: About) -> *mut NcAbout {
    // The texts must not move after the pointers to them are made.
    let about = Box::new(found);
    let needs: Box<[NcText]> = about
        .needs
        .iter()
        .map(|need| text(need.as_bytes()))
        .collect();
    let paths: Box<[NcText]> = about
        .paths
        .iter()
        .map(|path: &OsString| text(path.as_bytes()))
        .collect();
    let top: Box<[NcTop]> = about
        .top
        .iter()
        .map(|top| NcTop {
            name: text(top.name.as_bytes()),
            files: top.files,
            size: top.size,
            is_folder: top.is_folder,
        })
        .collect();
    let view = NcAbout {
        name: text(about.name.as_bytes()),
        version: text(about.version.as_bytes()),
        summary: text(about.summary.as_bytes()),
        description: text(about.description.as_bytes()),
        maker: text(about.maker.as_bytes()),
        license: text(about.license.as_bytes()),
        homepage: text(about.homepage.as_bytes()),
        architecture: text(about.architecture.as_bytes()),
        needs: needs.as_ptr(),
        need_count: needs.len(),
        top: top.as_ptr(),
        top_count: top.len(),
        paths: paths.as_ptr(),
        path_count: paths.len(),
        installed: about.installed,
        files: about.files,
        folders: about.folders,
        size: about.size,
        sort: about.sort as u8,
        is_locked: about.is_locked,
        is_cut: about.is_cut,
    };
    let kept = Kept {
        view,
        needs,
        top,
        paths,
        about,
    };
    Box::into_raw(Box::new(kept)).cast()
}

/// Frees what [`nc_about_read`] has read.
///
/// # Safety
/// `about` is null or came from [`nc_about_read`] and was not freed before.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_about_free(about: *mut NcAbout) {
    guarded((), || {
        if !about.is_null() {
            // SAFETY: the pointer came from a box of `Kept`, whose first field is the view.
            let kept = unsafe { Box::from_raw(about.cast::<Kept>()) };
            let Kept {
                needs,
                top,
                paths,
                about,
                ..
            } = *kept;
            drop((needs, top, paths, about));
        }
    });
}
