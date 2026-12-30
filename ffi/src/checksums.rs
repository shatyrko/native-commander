//! Checksums of files, for C.

use std::ffi::{OsStr, c_void};
use std::mem::offset_of;
use std::os::unix::ffi::OsStrExt;
use std::path::Path;
use std::ptr;
use std::slice;

use nc_core::checksums::{
    Checksum, Claim, Way, checksums, is_claims_name, read_claims, write_claims,
};

use crate::document::tell;
use crate::error::{NcError, NcErrorCode};
use crate::guard::guarded;
use crate::ops::NcText;
use crate::{NcBytes, bytes};

/// The longest sum has so many bytes.
const MOST: usize = 64;

/// A checksum in one way.
#[derive(Clone, Copy, Debug)]
#[repr(C)]
pub struct NcChecksum {
    /// The bytes; the rest is 0.
    pub bytes: [u8; MOST],
    /// So many of them count. 0 if there is no sum.
    pub length: u8,
    /// See `NcChecksumWay`.
    pub way: u8,
}

impl NcChecksum {
    const NONE: Self = Self {
        bytes: [0; MOST],
        length: 0,
        way: 0,
    };

    fn of(sum: &Checksum) -> Self {
        let mut bytes = [0; MOST];
        let length = sum.bytes().len().min(MOST);
        bytes[..length].copy_from_slice(&sum.bytes()[..length]);
        Self {
            bytes,
            length: length as u8,
            way: sum.way() as u8,
        }
    }

    fn get(&self) -> Option<Checksum> {
        let way = *Way::ALL.get(usize::from(self.way))?;
        Checksum::new(way, self.bytes.get(..usize::from(self.length))?)
    }
}

/// What a list says about a file.
#[derive(Clone, Copy, Debug)]
#[repr(C)]
pub struct NcClaim {
    /// The path, seen from the folder of the list. Empty if there is only a sum.
    pub path: NcText,
    /// What it should have.
    pub sum: NcChecksum,
}

/// Everything that a list says.
#[derive(Debug)]
#[repr(C)]
pub struct NcClaims {
    /// So many as `count` says.
    pub claims: *const NcClaim,
    /// How many.
    pub count: usize,
}

/// The view with what its pointers lead to. `view` has to be the first field.
#[repr(C)]
struct Kept {
    view: NcClaims,
    claims: Box<[NcClaim]>,
    found: Vec<Claim>,
}

const _: () = {
    assert!(size_of::<NcChecksum>() == 66 && size_of::<NcClaim>() == 88);
    assert!(offset_of!(Kept, view) == 0);
    assert!(Way::Md5 as u8 == 0 && Way::Sha1 as u8 == 1);
    assert!(Way::Sha256 as u8 == 2 && Way::Sha512 as u8 == 3);
};

/// Counts a file in several ways at once.
///
/// # Safety
/// `path` is null or points to `path_length` readable bytes. `out` is null or has room for four sums. `go_on` is null or
/// may be called with `context` until this returns. `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_checksums(
    path: *const u8,
    path_length: usize,
    ways: u32,
    out: *mut NcChecksum,
    go_on: Option<unsafe extern "C" fn(context: *mut c_void, done: u64) -> bool>,
    context: *mut c_void,
    error: *mut NcError,
) -> bool {
    // SAFETY: the same promise.
    let path = Path::new(OsStr::from_bytes(unsafe { bytes(path, path_length) }));
    let wanted: Vec<Way> = Way::ALL
        .into_iter()
        .filter(|way| ways & (1 << *way as u32) != 0)
        .collect();
    // SAFETY: the same promise.
    let mut go_on = |done| go_on.is_none_or(|ask| unsafe { ask(context, done) });
    let count = || match checksums(path, &wanted, &mut go_on) {
        Ok(Some(sums)) => (sums, NcError::none()),
        Ok(None) => (Vec::new(), NcError::new(NcErrorCode::Stopped, 0, "stopped")),
        Err(problem) => (Vec::new(), NcError::from(&problem)),
    };
    let (sums, report) = guarded((Vec::new(), NcError::internal()), count);
    let is_fine = report.code == NcError::none().code;
    let mut all = [NcChecksum::NONE; 4];
    for sum in &sums {
        all[sum.way() as usize] = NcChecksum::of(sum);
    }
    // SAFETY: the same promises.
    unsafe {
        if !out.is_null() {
            ptr::copy_nonoverlapping(all.as_ptr(), out, all.len());
        }
        tell(error, report);
    }
    is_fine
}

/// Finds the checksum in a text that somebody has copied.
///
/// # Safety
/// `text` is null or points to `text_length` readable bytes. `out` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_checksum_find(
    text: *const u8,
    text_length: usize,
    out: *mut NcChecksum,
) -> bool {
    // SAFETY: the same promise.
    let text = unsafe { bytes(text, text_length) };
    let sum = guarded(None, || Checksum::find(&String::from_utf8_lossy(text)));
    if !out.is_null() {
        // SAFETY: the same promise.
        unsafe { out.write(sum.as_ref().map_or(NcChecksum::NONE, NcChecksum::of)) };
    }
    sum.is_some()
}

/// Whether a file with this name is a list of checksums.
///
/// # Safety
/// `name` is null or points to `name_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_claims_is_name(name: *const u8, name_length: usize) -> bool {
    // SAFETY: the same promise.
    let name = unsafe { bytes(name, name_length) };
    guarded(false, || is_claims_name(OsStr::from_bytes(name)))
}

/// Reads a list of checksums.
///
/// # Safety
/// `text` is null or points to `text_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_claims_read(text: *const u8, text_length: usize) -> *mut NcClaims {
    // SAFETY: the same promise.
    let text = unsafe { bytes(text, text_length) };
    guarded(ptr::null_mut(), || {
        let found = read_claims(text);
        let claims: Box<[NcClaim]> = found
            .iter()
            .map(|claim| NcClaim {
                path: NcText {
                    bytes: claim.path.as_bytes().as_ptr(),
                    length: claim.path.len(),
                },
                sum: NcChecksum::of(&claim.sum),
            })
            .collect();
        // What the pointers lead to is on the heap and does not move with the box.
        let view = NcClaims {
            claims: claims.as_ptr(),
            count: claims.len(),
        };
        let kept = Kept {
            view,
            claims,
            found,
        };
        Box::into_raw(Box::new(kept)).cast()
    })
}

/// Frees what [`nc_claims_read`] has made.
///
/// # Safety
/// `claims` is null or came from [`nc_claims_read`] and was not freed before.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_claims_free(claims: *mut NcClaims) {
    guarded((), || {
        if !claims.is_null() {
            // SAFETY: the pointer came from a box of `Kept`, whose first field is the view.
            let kept = unsafe { Box::from_raw(claims.cast::<Kept>()) };
            let Kept { claims, found, .. } = *kept;
            drop((claims, found));
        }
    });
}

/// The text of a list, as `sha256sum` writes it.
///
/// # Safety
/// `claims` is null or points to `count` claims, whose paths can be read.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_claims_write(claims: *const NcClaim, count: usize) -> NcBytes {
    let claims = if claims.is_null() {
        &[]
    } else {
        // SAFETY: the same promise.
        unsafe { slice::from_raw_parts(claims, count) }
    };
    guarded(NcBytes::empty(), || {
        let claims: Vec<Claim> = claims
            .iter()
            .filter_map(|claim| {
                // SAFETY: the same promise.
                let path = unsafe { bytes(claim.path.bytes, claim.path.length) };
                Some(Claim {
                    path: OsStr::from_bytes(path).to_owned(),
                    sum: claim.sum.get()?,
                })
            })
            .collect();
        NcBytes::new(write_claims(&claims))
    })
}
