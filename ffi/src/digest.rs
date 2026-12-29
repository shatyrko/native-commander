//! The part of the C interface that says what is in a folder.

use std::ffi::OsStr;
use std::io::{self, ErrorKind};
use std::mem::{offset_of, size_of};
use std::os::unix::ffi::OsStrExt;
use std::path::{Path, PathBuf};
use std::ptr;
use std::slice;

use nc_core::{Digest, FileClass, FileFact, Part, Sum, Summary};

use crate::guard::guarded;
use crate::{NcError, NcListing, NcText, bytes};

/// Counts what is in a folder. C code sees only a pointer to it.
#[derive(Debug)]
pub struct NcDigest(Digest);

/// How much of something there is.
#[derive(Clone, Copy, Debug, Default)]
#[repr(C)]
pub struct NcSum {
    /// Everything except folders.
    pub files: u64,
    /// The sizes of the files.
    pub bytes: u64,
}

/// Something in the folder, or one of the largest or latest files at any depth.
#[derive(Clone, Copy, Debug)]
#[repr(C)]
pub struct NcDigestEntry {
    /// The path from the folder, in the exact bytes.
    pub below: *const u8,
    /// Its bytes.
    pub below_length: usize,
    /// How much it is.
    pub sum: NcSum,
    /// Seconds since 1970; 0 for a part.
    pub modified: i64,
    /// Only a part can be a folder.
    pub is_folder: bool,
}

/// What was known at one moment. The arrays belong to it.
#[derive(Debug)]
#[repr(C)]
pub struct NcDigestView {
    /// All files.
    pub total: NcSum,
    /// What they take on the disk.
    pub on_disk: u64,
    /// All folders below.
    pub folders: u64,
    /// What could not be read.
    pub unreadable: u64,
    /// Folders inside that belong to another disk and are not counted.
    pub other_disks: u64,
    /// By `NcFileClass`.
    pub classes: [NcSum; FileClass::COUNT],
    /// The largest things in the folder.
    pub parts: *const NcDigestEntry,
    /// How many.
    pub part_count: usize,
    /// The largest files.
    pub largest: *const NcDigestEntry,
    /// How many.
    pub largest_count: usize,
    /// The files that were changed last.
    pub latest: *const NcDigestEntry,
    /// How many.
    pub latest_count: usize,
    /// Whether it is still counting.
    pub running: bool,
}

/// The view with what its pointers lead to. `view` has to be the first field.
#[repr(C)]
struct Kept {
    view: NcDigestView,
    entries: [Box<[NcDigestEntry]>; 3],
    summary: Summary,
}

const _: () = {
    assert!(size_of::<NcSum>() == 16 && size_of::<NcDigestEntry>() == 48);
    assert!(size_of::<NcDigestView>() == 232);
    assert!(offset_of!(NcDigestView, parts) == 176);
    assert!(offset_of!(Kept, view) == 0);
    assert!(FileClass::COUNT == 8 && FileClass::Other as u8 == 7);
    assert!(FileClass::Pictures as u8 == 0 && FileClass::Video as u8 == 1);
    assert!(FileClass::Audio as u8 == 2 && FileClass::Documents as u8 == 3);
    assert!(FileClass::Code as u8 == 4 && FileClass::Archives as u8 == 5);
    assert!(FileClass::Programs as u8 == 6);
};

impl From<Sum> for NcSum {
    fn from(sum: Sum) -> Self {
        Self {
            files: sum.files,
            bytes: sum.bytes,
        }
    }
}

fn of_part(part: &Part) -> NcDigestEntry {
    NcDigestEntry {
        below: part.name.as_bytes().as_ptr(),
        below_length: part.name.len(),
        sum: part.sum.into(),
        modified: 0,
        is_folder: part.is_folder,
    }
}

fn of_file(file: &FileFact) -> NcDigestEntry {
    let below = file.below.as_os_str();
    NcDigestEntry {
        below: below.as_bytes().as_ptr(),
        below_length: below.len(),
        sum: NcSum {
            files: 1,
            bytes: file.bytes,
        },
        modified: file.modified.seconds,
        is_folder: false,
    }
}

/// Starts to count what is in a folder.
///
/// # Safety
/// `folder` is null or points to `folder_length` readable bytes. `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_digest_start(
    folder: *const u8,
    folder_length: usize,
    error: *mut NcError,
) -> *mut NcDigest {
    // SAFETY: the same promises.
    unsafe { start(folder, folder_length, error, Digest::start) }
}

/// Starts to count how large some folders inside of a folder are.
///
/// # Safety
/// `folder` is null or points to `folder_length` readable bytes. `inside` is null or points to
/// `inside_count` texts whose bytes are readable. `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_digest_start_of(
    folder: *const u8,
    folder_length: usize,
    inside: *const NcText,
    inside_count: usize,
    other_disks: bool,
    error: *mut NcError,
) -> *mut NcDigest {
    let begin = |folder: &Path| {
        let mut paths = Vec::with_capacity(inside_count);
        if !inside.is_null() {
            // SAFETY: the caller promises that there are so many texts.
            for text in unsafe { slice::from_raw_parts(inside, inside_count) } {
                // SAFETY: the caller promises that their bytes are readable.
                let path = unsafe { bytes(text.bytes, text.length) };
                paths.push(PathBuf::from(OsStr::from_bytes(path)));
            }
        }
        Digest::start_of(folder, &paths, other_disks)
    };
    // SAFETY: the same promises.
    unsafe { start(folder, folder_length, error, begin) }
}

/// # Safety
/// `folder` is null or points to `folder_length` readable bytes. `error` is null or writable.
unsafe fn start(
    folder: *const u8,
    folder_length: usize,
    error: *mut NcError,
    begin: impl FnOnce(&Path) -> io::Result<Digest>,
) -> *mut NcDigest {
    let result = guarded(None, || {
        // SAFETY: the caller promises that it can be read.
        let folder = unsafe { bytes(folder, folder_length) };
        Some(if folder.is_empty() {
            Err(io::Error::new(ErrorKind::InvalidInput, "no folder given"))
        } else {
            begin(Path::new(OsStr::from_bytes(folder)))
        })
    });
    let (digest, report) = match result {
        Some(Ok(digest)) => (Box::into_raw(Box::new(NcDigest(digest))), NcError::none()),
        Some(Err(error)) => (ptr::null_mut(), NcError::from(&error)),
        None => (ptr::null_mut(), NcError::internal()),
    };
    if !error.is_null() {
        // SAFETY: the caller promises that it can be written to; the old value is not read.
        unsafe { error.write(report) };
    }
    digest
}

/// Ends the counting and frees it. Views live on.
///
/// # Safety
/// `digest` is null or came from [`nc_digest_start`], was not freed before, and no other thread uses it.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_digest_free(digest: *mut NcDigest) {
    guarded((), || {
        if !digest.is_null() {
            // SAFETY: the pointer came from `Box::into_raw`, and the caller frees it only once.
            drop(unsafe { Box::from_raw(digest) });
        }
    });
}

/// What is known so far, with at most `parts` things that lie directly in the folder.
///
/// # Safety
/// `digest` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_digest_view(
    digest: *const NcDigest,
    parts: usize,
) -> *mut NcDigestView {
    // SAFETY: the same promise.
    let Some(digest) = (unsafe { digest.as_ref() }) else {
        return ptr::null_mut();
    };
    guarded(ptr::null_mut(), || {
        let summary = digest.0.summary(parts);
        // The texts stay where they are when the summary moves into the box.
        let entries: [Box<[NcDigestEntry]>; 3] = [
            summary.parts.iter().map(of_part).collect(),
            summary.largest.iter().map(of_file).collect(),
            summary.latest.iter().map(of_file).collect(),
        ];
        let [parts, largest, latest] = &entries;
        let view = NcDigestView {
            total: summary.total.into(),
            on_disk: summary.on_disk,
            folders: summary.folders,
            unreadable: summary.unreadable,
            other_disks: summary.other_disks,
            classes: summary.classes.map(NcSum::from),
            parts: parts.as_ptr(),
            part_count: parts.len(),
            largest: largest.as_ptr(),
            largest_count: largest.len(),
            latest: latest.as_ptr(),
            latest_count: latest.len(),
            running: summary.running,
        };
        let kept = Box::new(Kept {
            view,
            entries,
            summary,
        });
        Box::into_raw(kept).cast()
    })
}

/// Frees a view.
///
/// # Safety
/// `view` is null or came from [`nc_digest_view`] and was not freed before.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_digest_view_free(view: *mut NcDigestView) {
    guarded((), || {
        if !view.is_null() {
            // SAFETY: the pointer came from a box of `Kept`, whose first field is the view.
            let kept = unsafe { Box::from_raw(view.cast::<Kept>()) };
            let Kept {
                entries, summary, ..
            } = *kept;
            drop((entries, summary));
        }
    });
}

/// How much is in one folder that lies directly in this one, or in one of those that were named at the
/// start. `false` if nothing is known about it.
///
/// # Safety
/// `digest` is null or living. `name` is null or points to `name_length` readable bytes. `out` is null
/// or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_digest_sum_of(
    digest: *const NcDigest,
    name: *const u8,
    name_length: usize,
    out: *mut NcSum,
) -> bool {
    // SAFETY: the same promises.
    let (digest, name) = unsafe { (digest.as_ref(), bytes(name, name_length)) };
    let sum = guarded(None, || digest?.0.sum_of(OsStr::from_bytes(name)));
    if !out.is_null() {
        // SAFETY: the caller promises that it can be written to.
        unsafe { out.write(sum.map_or_else(NcSum::default, NcSum::from)) };
    }
    sum.is_some()
}

/// Puts what is known by now into the sizes of the folders of a listing.
///
/// # Safety
/// `listing` is null or a living listing that no other thread uses during the call. `digest` is null or
/// living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_take_sizes(
    listing: *mut NcListing,
    digest: *const NcDigest,
) -> bool {
    // SAFETY: the same promises.
    let (Some(listing), Some(digest)) = (unsafe { (listing.as_mut(), digest.as_ref()) }) else {
        return false;
    };
    guarded(false, || listing.0.take_sizes(&digest.0))
}
