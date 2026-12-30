//! Documents of other programs as Markdown, for C. `include/native_commander_documents.h` is the contract.

use std::ffi::{OsStr, c_void};
use std::os::unix::ffi::{OsStrExt, OsStringExt};
use std::path::Path;
use std::ptr;

use nc_documents::{Document, Limits, Piece, PrintedPage, Problem, Reading, Wish};

use crate::error::{NcError, NcErrorCode};
use crate::guard::guarded;
use crate::{NcBytes, bytes};

/// A document that was read. C code sees only a pointer to it.
#[derive(Debug)]
pub struct NcDocument(Document);

/// Printed pages that are being collected. C code sees only a pointer to it.
#[derive(Debug, Default)]
pub struct NcPages(Vec<PrintedPage>);

/// Letters that stand beside each other on a printed page.
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct NcPiece {
    /// UTF-8.
    pub text: *const u8,
    /// How many bytes.
    pub text_length: usize,
    /// Where a click on it leads, or null.
    pub link: *const u8,
    /// How many bytes.
    pub link_length: usize,
    /// The left edge, from the left of the page.
    pub left: f32,
    /// The upper edge, from the top of the page.
    pub top: f32,
    /// How wide it is.
    pub width: f32,
    /// How high it is.
    pub height: f32,
    /// The size of the font, or 0.
    pub size: f32,
    /// `NC_PIECE_BOLD` and the others.
    pub look: u32,
}

const _: () = assert!(size_of::<NcPiece>() == 56 && std::mem::offset_of!(NcPiece, look) == 52);

const BOLD: u32 = 1;
const ITALIC: u32 = 2;
const CODE: u32 = 4;
const SEEN: u32 = 8;

impl From<&Problem> for NcError {
    fn from(problem: &Problem) -> Self {
        let code = match problem {
            Problem::System(error) => return Self::from(error),
            Problem::Unknown => NcErrorCode::NotText,
            Problem::Broken => NcErrorCode::Damaged,
            Problem::Locked => NcErrorCode::Locked,
            Problem::WrongPassword => NcErrorCode::WrongPassword,
            Problem::TooLarge => NcErrorCode::TooLarge,
            Problem::Missing(name) => return Self::new(NcErrorCode::Missing, 0, name),
            Problem::NoText => NcErrorCode::NoText,
            Problem::Stopped => NcErrorCode::Stopped,
        };
        Self::new(code, 0, &problem.to_string())
    }
}

/// # Safety
/// `error` is null or writable.
pub(crate) unsafe fn tell(error: *mut NcError, what: NcError) {
    if !error.is_null() {
        // SAFETY: promised by the caller; the old value is not read.
        unsafe { error.write(what) };
    }
}

/// # Safety
/// `path` is null or points to `length` bytes that stay readable as long as the result is used.
pub(crate) unsafe fn path_of<'a>(path: *const u8, length: usize) -> &'a Path {
    // SAFETY: the same promise.
    Path::new(OsStr::from_bytes(unsafe { bytes(path, length) }))
}

/// How a document shall be read.
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct NcReadWish {
    /// Everything, and not only what somebody looks at.
    pub whole: bool,
    /// Letters in pictures may be recognized.
    pub recognize: bool,
    /// The languages for that, such as `eng+ukr`, or nothing.
    pub languages: *const u8,
    /// How many bytes.
    pub languages_length: usize,
    /// Is asked many times a second, or null.
    pub go_on: Option<unsafe extern "C" fn(context: *mut c_void, done: usize, of: usize) -> bool>,
    /// Is given to `go_on`.
    pub context: *mut c_void,
}

const _: () = assert!(size_of::<NcReadWish>() == 40);

/// How a file with this name would be read: `NC_READING_UNKNOWN` and the others.
///
/// # Safety
/// `path` is null or points to `path_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_document_reading(path: *const u8, path_length: usize) -> u32 {
    // SAFETY: the same promise.
    let path = unsafe { path_of(path, path_length) };
    guarded(0, || match nc_documents::reading_of(path) {
        Reading::Unknown => 0,
        Reading::Document => 1,
        Reading::Printed => 2,
        Reading::Picture => 3,
    })
}

/// A text that a program has written without line breaks, with a line for every part of it, or nothing.
///
/// # Safety
/// `name` and `text` are null or point to as many readable bytes as their lengths say.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_text_tidy(
    name: *const u8,
    name_length: usize,
    text: *const u8,
    text_length: usize,
) -> NcBytes {
    // SAFETY: the same promise.
    let (name, text) = unsafe { (bytes(name, name_length), bytes(text, text_length)) };
    guarded(NcBytes::empty(), || {
        let tidied = std::str::from_utf8(text)
            .ok()
            .and_then(|text| nc_documents::tidy(&String::from_utf8_lossy(name), text));
        NcBytes::new(tidied.unwrap_or_default().into_bytes())
    })
}

/// The languages in which letters can be recognized, each ended by a zero.
#[unsafe(no_mangle)]
pub extern "C" fn nc_recognized_languages() -> NcBytes {
    guarded(NcBytes::empty(), || {
        let mut all = Vec::new();
        for language in nc_documents::languages() {
            all.extend(language.into_bytes());
            all.push(0);
        }
        NcBytes::new(all)
    })
}

/// Reads a document.
///
/// # Safety
/// `path` is null or points to `path_length` readable bytes. `wish` is null or readable, and so are its languages.
/// Its function may be called with its context until this returns. `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_document_read(
    path: *const u8,
    path_length: usize,
    wish: *const NcReadWish,
    error: *mut NcError,
) -> *mut NcDocument {
    // SAFETY: the same promises.
    let (path, wish) = unsafe { (path_of(path, path_length), wish.as_ref()) };
    let limits = if wish.is_some_and(|wish| wish.whole) {
        Limits::ALL
    } else {
        Limits::LOOK
    };
    let languages = wish.filter(|wish| wish.recognize).map(|wish| {
        // SAFETY: the same promise.
        let languages = unsafe { bytes(wish.languages, wish.languages_length) };
        String::from_utf8_lossy(languages).into_owned()
    });
    let mut go_on = |done, of| match wish {
        Some(NcReadWish {
            go_on: Some(ask),
            context,
            ..
        }) => {
            // SAFETY: the same promise.
            unsafe { ask(*context, done, of) }
        }
        _ => true,
    };
    let read = || {
        let mut wish = Wish {
            languages,
            go_on: &mut go_on,
        };
        Some(nc_documents::read_with(path, limits, &mut wish))
    };
    let (document, report) = match guarded(None, read) {
        Some(Ok(document)) => (
            Box::into_raw(Box::new(NcDocument(document))),
            NcError::none(),
        ),
        Some(Err(problem)) => (ptr::null_mut(), NcError::from(&problem)),
        None => (ptr::null_mut(), NcError::internal()),
    };
    // SAFETY: the same promise.
    unsafe { tell(error, report) };
    document
}

/// The text of a document.
///
/// # Safety
/// `document` is null or living. `length` is writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_document_markdown(
    document: *const NcDocument,
    length: *mut usize,
) -> *const u8 {
    // SAFETY: the same promise.
    let text = unsafe { document.as_ref() }.map_or("", |document| document.0.markdown.as_str());
    // SAFETY: the same promise.
    unsafe { length.write(text.len()) };
    text.as_ptr()
}

/// How many pictures a document has.
///
/// # Safety
/// `document` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_document_picture_count(document: *const NcDocument) -> usize {
    // SAFETY: the same promise.
    unsafe { document.as_ref() }.map_or(0, |document| document.0.pictures.len())
}

/// A picture of a document.
///
/// # Safety
/// `document` is null or living. The three others are writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_document_picture(
    document: *const NcDocument,
    index: usize,
    name: *mut *const u8,
    name_length: *mut usize,
    length: *mut usize,
) -> *const u8 {
    // SAFETY: the same promise.
    let picture = unsafe { document.as_ref() }.and_then(|document| document.0.pictures.get(index));
    let (own, bytes) = picture.map_or(("", &[][..]), |picture| {
        (picture.name.as_str(), &picture.bytes)
    });
    // SAFETY: the same promise.
    unsafe {
        name.write(own.as_ptr());
        name_length.write(own.len());
        length.write(bytes.len());
    }
    bytes.as_ptr()
}

/// A document out of a text that is Markdown already.
///
/// # Safety
/// `text` is null or points to `length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_document_from_text(text: *const u8, length: usize) -> *mut NcDocument {
    // SAFETY: the same promise.
    let text = unsafe { bytes(text, length) };
    guarded(ptr::null_mut(), || {
        Box::into_raw(Box::new(NcDocument(Document {
            markdown: String::from_utf8_lossy(text).into_owned(),
            pictures: Vec::new(),
        })))
    })
}

/// Writes a document into a folder.
///
/// # Safety
/// `document` is null or living. `folder` and `name` are null or point to as many readable bytes as said. `error` is
/// null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_document_save(
    document: *const NcDocument,
    folder: *const u8,
    folder_length: usize,
    name: *const u8,
    name_length: usize,
    error: *mut NcError,
) -> NcBytes {
    // SAFETY: the same promises.
    let (document, folder, name) = unsafe {
        (
            document.as_ref(),
            path_of(folder, folder_length),
            bytes(name, name_length),
        )
    };
    let save = || match (document, std::str::from_utf8(name)) {
        (Some(document), Ok(name)) if !name.is_empty() && !name.contains('/') => {
            match nc_documents::save(&document.0, folder, name) {
                Ok(saved) => {
                    let mut paths = saved.file.into_os_string().into_vec();
                    paths.push(0);
                    if let Some(pictures) = saved.pictures {
                        paths.extend(pictures.into_os_string().into_vec());
                        paths.push(0);
                    }
                    (NcBytes::new(paths), NcError::none())
                }
                Err(problem) => (NcBytes::empty(), NcError::from(&problem)),
            }
        }
        _ => (
            NcBytes::empty(),
            NcError::refused("this is no name for a file"),
        ),
    };
    let (path, report) = guarded((NcBytes::empty(), NcError::internal()), save);
    // SAFETY: the same promise.
    unsafe { tell(error, report) };
    path
}

/// Forgets a document.
///
/// # Safety
/// `document` is null or came from this library, was not freed before, and nobody uses it any more.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_document_free(document: *mut NcDocument) {
    guarded((), || {
        if !document.is_null() {
            // SAFETY: the pointer came from `Box::into_raw`, and the caller frees it only once.
            drop(unsafe { Box::from_raw(document) });
        }
    });
}

/// Begins to collect printed pages.
#[unsafe(no_mangle)]
pub extern "C" fn nc_pages_new() -> *mut NcPages {
    Box::into_raw(Box::default())
}

/// Adds a page.
///
/// # Safety
/// `pages` is null or living. `pieces` is null or points to `count` pieces, and their texts are readable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_pages_add(
    pages: *mut NcPages,
    height: f32,
    pieces: *const NcPiece,
    count: usize,
) {
    // SAFETY: the same promises.
    let (pages, pieces) = unsafe {
        let pieces = if pieces.is_null() {
            &[]
        } else {
            std::slice::from_raw_parts(pieces, count)
        };
        (pages.as_mut(), pieces)
    };
    let Some(pages) = pages else { return };
    let pieces: Vec<Piece> = pieces
        .iter()
        .map(|piece| Piece {
            // SAFETY: the same promises.
            text: String::from_utf8_lossy(unsafe { bytes(piece.text, piece.text_length) })
                .into_owned(),
            left: piece.left,
            top: piece.top,
            width: piece.width,
            height: piece.height,
            size: piece.size,
            bold: piece.look & BOLD != 0,
            italic: piece.look & ITALIC != 0,
            code: piece.look & CODE != 0,
            seen: piece.look & SEEN != 0,
            // SAFETY: the same promises.
            link: String::from_utf8_lossy(unsafe { bytes(piece.link, piece.link_length) })
                .into_owned(),
        })
        .collect();
    pages.0.push(PrintedPage { height, pieces });
}

/// Makes a document of the pages, and frees them.
///
/// # Safety
/// `pages` is null or came from [`nc_pages_new`], was not freed before, and nobody uses it any more.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_pages_end(pages: *mut NcPages) -> *mut NcDocument {
    if pages.is_null() {
        return ptr::null_mut();
    }
    // SAFETY: the pointer came from `Box::into_raw`, and the caller frees it only once.
    let pages = unsafe { Box::from_raw(pages) };
    guarded(ptr::null_mut(), || {
        let markdown = nc_documents::markdown_of_pages(&pages.0);
        Box::into_raw(Box::new(NcDocument(Document {
            markdown,
            pictures: Vec::new(),
        })))
    })
}

/// The folders of notes that Obsidian knows, each ended by a zero.
///
/// # Safety
/// `list` is null or points to `list_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_obsidian_vaults(list: *const u8, list_length: usize) -> NcBytes {
    // SAFETY: the same promise.
    let list = unsafe { path_of(list, list_length) };
    guarded(NcBytes::empty(), || {
        let mut all = Vec::new();
        for vault in nc_documents::vaults(list) {
            all.extend(vault.path.into_os_string().into_vec());
            all.push(0);
        }
        NcBytes::new(all)
    })
}
