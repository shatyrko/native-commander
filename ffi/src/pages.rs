//! Pages of PDF files, for C. `include/native_commander_documents.h` is the contract.

use std::ffi::c_void;
use std::ptr;

use nc_documents::{Fineness, Pdf, Take, assemble, shrink};

use crate::document::{path_of, tell};
use crate::error::NcError;
use crate::guard::guarded;
use crate::{NcBytes, bytes};

/// A PDF file whose pages can be taken. C code sees only a pointer to it.
#[derive(Debug)]
pub struct NcPdf(Pdf);

/// One page of a new file.
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct NcTake {
    /// Which of the files. The first one is 0.
    pub source: u32,
    /// Which of its pages. The first one is 0.
    pub page: u32,
    /// How often it is turned to the right by 90 degrees.
    pub turns: u32,
}

const _: () = assert!(size_of::<NcTake>() == 12);

/// Reads a whole PDF file.
///
/// # Safety
/// `path` and `password` are null or point to as many readable bytes as said. `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_pdf_open(
    path: *const u8,
    path_length: usize,
    password: *const u8,
    password_length: usize,
    error: *mut NcError,
) -> *mut NcPdf {
    // SAFETY: the same promises.
    let (path, password) =
        unsafe { (path_of(path, path_length), bytes(password, password_length)) };
    let open = || Some(Pdf::open(path, &String::from_utf8_lossy(password)));
    let (pdf, report) = match guarded(None, open) {
        Some(Ok(pdf)) => (Box::into_raw(Box::new(NcPdf(pdf))), NcError::none()),
        Some(Err(problem)) => (ptr::null_mut(), NcError::from(&problem)),
        // Something in it was too strange for the library that reads it.
        None => (
            ptr::null_mut(),
            NcError::from(&nc_documents::Problem::Broken),
        ),
    };
    // SAFETY: the same promise.
    unsafe { tell(error, report) };
    pdf
}

/// How many pages a file has.
///
/// # Safety
/// `pdf` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_pdf_page_count(pdf: *const NcPdf) -> usize {
    // SAFETY: the same promise.
    unsafe { pdf.as_ref() }.map_or(0, |pdf| pdf.0.page_count())
}

/// Whether a file has a password, or does not want to be printed or changed.
///
/// # Safety
/// `pdf` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_pdf_is_locked(pdf: *const NcPdf) -> bool {
    // SAFETY: the same promise.
    unsafe { pdf.as_ref() }.is_some_and(|pdf| pdf.0.is_locked())
}

/// Forgets a file.
///
/// # Safety
/// `pdf` is null or came from [`nc_pdf_open`], was not freed before, and nobody uses it any more.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_pdf_free(pdf: *mut NcPdf) {
    guarded((), || {
        if !pdf.is_null() {
            // SAFETY: the pointer came from `Box::into_raw`, and the caller frees it only once.
            drop(unsafe { Box::from_raw(pdf) });
        }
    });
}

/// The contents of a new file out of pages of others.
///
/// # Safety
/// `sources` is null or points to `source_count` pointers, each null or living. `takes` is null or points to
/// `take_count` pages. `go_on` is null or may be called with `context` until this returns. `error` is null or
/// writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_pdf_assemble(
    sources: *const *const NcPdf,
    source_count: usize,
    takes: *const NcTake,
    take_count: usize,
    go_on: Option<unsafe extern "C" fn(context: *mut c_void) -> bool>,
    context: *mut c_void,
    error: *mut NcError,
) -> NcBytes {
    // SAFETY: the same promises.
    let (sources, takes) = unsafe {
        let sources = if sources.is_null() {
            &[]
        } else {
            std::slice::from_raw_parts(sources, source_count)
        };
        let takes = if takes.is_null() {
            &[]
        } else {
            std::slice::from_raw_parts(takes, take_count)
        };
        (sources, takes)
    };
    // SAFETY: the same promise.
    let sources: Option<Vec<&Pdf>> = sources
        .iter()
        .map(|&pdf| unsafe { pdf.as_ref() }.map(|pdf| &pdf.0))
        .collect();
    let takes: Vec<Take> = takes
        .iter()
        .map(|take| Take {
            source: take.source as usize,
            page: take.page as usize,
            turns: (take.turns % 4) as u8,
        })
        .collect();
    // SAFETY: the same promise.
    let mut go_on = || go_on.is_none_or(|ask| unsafe { ask(context) });
    let make = || match &sources {
        Some(sources) => match assemble(sources, &takes, &mut go_on) {
            Ok(made) => (NcBytes::new(made), NcError::none()),
            Err(nc_documents::Problem::Unknown) => {
                (NcBytes::empty(), NcError::refused("there is no such page"))
            }
            Err(problem) => (NcBytes::empty(), NcError::from(&problem)),
        },
        None => (NcBytes::empty(), NcError::refused("a file is missing")),
    };
    let (made, report) = guarded((NcBytes::empty(), NcError::internal()), make);
    // SAFETY: the same promise.
    unsafe { tell(error, report) };
    made
}

/// What became of a file that was made smaller.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct NcShrunk {
    /// So many pictures have changed.
    pub pictures: u64,
    /// The page with the largest of them. The first one is 0.
    pub page: u32,
    /// Where it is there, as parts of the visible page from its left and its top edge.
    pub left: f32,
    /// See `left`.
    pub top: f32,
    /// See `left`.
    pub width: f32,
    /// See `left`.
    pub height: f32,
    reserved: u32,
}

const _: () = assert!(size_of::<NcShrunk>() == 32);

/// The contents of a smaller file with the same pages.
///
/// # Safety
/// `pdf` is null or living. `facts` is null or writable. `go_on` is null or may be called with `context` until this
/// returns. `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_pdf_shrink(
    pdf: *const NcPdf,
    dots: u32,
    quality: u32,
    facts: *mut NcShrunk,
    go_on: Option<unsafe extern "C" fn(context: *mut c_void) -> bool>,
    context: *mut c_void,
    error: *mut NcError,
) -> NcBytes {
    // SAFETY: the same promise.
    let pdf = unsafe { pdf.as_ref() };
    // SAFETY: the same promise.
    let mut go_on = || go_on.is_none_or(|ask| unsafe { ask(context) });
    let nothing = NcShrunk::default();
    let make = || {
        let Some(NcPdf(pdf)) = pdf else {
            let report = NcError::refused("the file is missing");
            return (NcBytes::empty(), nothing, report);
        };
        let fineness = Fineness {
            dots: dots.clamp(1, 2400) as u16,
            quality: quality.clamp(1, 100) as u8,
        };
        match shrink(pdf, fineness, &mut go_on) {
            Ok(made) => {
                let mut facts = NcShrunk {
                    pictures: made.pictures as u64,
                    ..nothing
                };
                if let Some(spot) = made.example {
                    facts.page = spot.page as u32;
                    facts.left = spot.left;
                    facts.top = spot.top;
                    facts.width = spot.width;
                    facts.height = spot.height;
                }
                (NcBytes::new(made.bytes), facts, NcError::none())
            }
            Err(problem) => (NcBytes::empty(), nothing, NcError::from(&problem)),
        }
    };
    let (made, found, report) = guarded((NcBytes::empty(), nothing, NcError::internal()), make);
    // SAFETY: the same promises.
    unsafe {
        if !facts.is_null() {
            facts.write(found);
        }
        tell(error, report);
    }
    made
}
