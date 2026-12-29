//! The part of the C interface that looks for files.

use std::ffi::OsStr;
use std::io::{self, ErrorKind};
use std::mem::{offset_of, size_of};
use std::os::unix::ffi::OsStrExt;
use std::path::Path;
use std::ptr;

use nc_core::{Kinds, Query, Search, Tree};

use crate::guard::guarded;
use crate::{NcError, NcListing, bytes};

/// A search that runs or has run. C code sees only a pointer to it.
#[derive(Debug)]
pub struct NcSearch(Search);

/// What to look for. Full of zeros it finds everything except hidden files.
#[derive(Clone, Copy, Debug)]
#[repr(C)]
pub struct NcQuery {
    /// Words, a pattern or a regular expression.
    pub name: *const u8,
    /// Its bytes.
    pub name_length: usize,
    /// Text in the file.
    pub contents: *const u8,
    /// Its bytes.
    pub contents_length: usize,
    /// Endings with a comma, a semicolon or a space between them.
    pub extensions: *const u8,
    /// Its bytes.
    pub extensions_length: usize,
    /// 0 for no limit, like the next three.
    pub min_size: u64,
    /// The largest size.
    pub max_size: u64,
    /// Seconds since 1970.
    pub changed_after: i64,
    /// Seconds since 1970.
    pub changed_before: i64,
    /// An `NcKinds`.
    pub kinds: u8,
    /// `name` and `contents` are regular expressions.
    pub regex: bool,
    /// Large and small letters are different.
    pub case_sensitive: bool,
    /// Do not look into the folders below.
    pub only_here: bool,
    /// Also hidden files.
    pub hidden: bool,
    /// Leave out what git is told to ignore.
    pub skip_ignored: bool,
    /// Look into archives too.
    pub archives: bool,
}

/// How far a search is.
#[derive(Clone, Copy, Debug, Default)]
#[repr(C)]
pub struct NcSearchProgress {
    /// Entries of any kind.
    pub looked_at: u64,
    /// Entries that fit.
    pub found: u64,
    /// Folders and files that could not be read.
    pub unreadable: u64,
    /// Grows whenever the list would be another one.
    pub version: u64,
    /// Whether it is still looking.
    pub running: bool,
    /// There was more than is kept.
    pub cut_off: bool,
}

/// Where something was found.
#[derive(Clone, Copy, Debug)]
#[repr(C)]
pub struct NcFound {
    /// The folder, seen from the one that was searched. UTF-8, for people.
    pub place: *const u8,
    /// Its bytes.
    pub place_length: usize,
    /// The first line that fits; null if nobody looked for contents.
    pub line: *const u8,
    /// Its bytes.
    pub line_length: usize,
    /// The first line of a file has the number 1.
    pub line_number: u64,
    /// How many lines fit.
    pub line_count: u64,
}

const _: () = {
    assert!(size_of::<NcQuery>() == 88);
    assert!(offset_of!(NcQuery, min_size) == 48);
    assert!(offset_of!(NcQuery, kinds) == 80);
    assert!(size_of::<NcSearchProgress>() == 40);
    assert!(size_of::<NcFound>() == 48);
    assert!(Kinds::All as u8 == 0 && Kinds::Files as u8 == 1 && Kinds::Folders as u8 == 2);
};

impl NcFound {
    fn empty() -> Self {
        Self {
            place: ptr::null(),
            place_length: 0,
            line: ptr::null(),
            line_length: 0,
            line_number: 0,
            line_count: 0,
        }
    }
}

/// # Safety
/// Every text of `query` is null or points to as many readable bytes as its length says.
unsafe fn query_from(query: &NcQuery) -> Option<Query> {
    let text = |data, length| {
        // SAFETY: promised by the caller.
        String::from_utf8_lossy(unsafe { bytes(data, length) }).into_owned()
    };
    let some = |number: u64| (number != 0).then_some(number);
    let time = |seconds: i64| (seconds != 0).then_some(seconds);
    Some(Query {
        name: text(query.name, query.name_length),
        contents: text(query.contents, query.contents_length),
        regex: query.regex,
        case_sensitive: query.case_sensitive,
        kinds: match query.kinds {
            0 => Kinds::All,
            1 => Kinds::Files,
            2 => Kinds::Folders,
            _ => return None,
        },
        deep: !query.only_here,
        hidden: query.hidden,
        ignored: !query.skip_ignored,
        archives: query.archives,
        min_size: some(query.min_size),
        max_size: some(query.max_size),
        changed_after: time(query.changed_after),
        changed_before: time(query.changed_before),
        extensions: text(query.extensions, query.extensions_length)
            .split([',', ';', ' '])
            .filter(|ending| !ending.is_empty())
            .map(str::to_owned)
            .collect(),
    })
}

/// Starts to look in a folder.
///
/// # Safety
/// `folder` is null or points to `folder_length` readable bytes. `query` is null or readable, and so
/// are its texts. `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_search_start(
    folder: *const u8,
    folder_length: usize,
    query: *const NcQuery,
    error: *mut NcError,
) -> *mut NcSearch {
    let result = guarded(None, || {
        // SAFETY: the caller promises all of this.
        let (folder, query) = unsafe { (bytes(folder, folder_length), query.as_ref()) };
        // SAFETY: the texts of the query are promised to be readable too.
        let query = query.and_then(|query| unsafe { query_from(query) });
        Some(match query {
            Some(query) if !folder.is_empty() => {
                Search::start(Path::new(OsStr::from_bytes(folder)), &query)
            }
            _ => Err(io::Error::new(
                ErrorKind::InvalidInput,
                "no folder or no query given",
            )),
        })
    });
    let (search, report) = match result {
        Some(Ok(search)) => (Box::into_raw(Box::new(NcSearch(search))), NcError::none()),
        Some(Err(error)) => (ptr::null_mut(), NcError::from(&error)),
        None => (ptr::null_mut(), NcError::internal()),
    };
    if !error.is_null() {
        // SAFETY: the caller promises that it can be written to; the old value is not read.
        unsafe { error.write(report) };
    }
    search
}

/// Ends a search and frees it. Listings that came from it live on.
///
/// # Safety
/// `search` is null or came from [`nc_search_start`], was not freed before, and no other thread uses it.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_search_free(search: *mut NcSearch) {
    guarded((), || {
        if !search.is_null() {
            // SAFETY: the pointer came from `Box::into_raw`, and the caller frees it only once.
            drop(unsafe { Box::from_raw(search) });
        }
    });
}

/// Ends the search; what was found stays.
///
/// # Safety
/// `search` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_search_stop(search: *const NcSearch) {
    // SAFETY: the same promise.
    if let Some(search) = unsafe { search.as_ref() } {
        guarded((), || search.0.stop());
    }
}

/// How far the search is.
///
/// # Safety
/// `search` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_search_progress(search: *const NcSearch) -> NcSearchProgress {
    // SAFETY: the same promise.
    let Some(search) = (unsafe { search.as_ref() }) else {
        return NcSearchProgress::default();
    };
    guarded(NcSearchProgress::default(), || {
        let progress = search.0.progress();
        NcSearchProgress {
            looked_at: progress.looked_at,
            found: progress.found,
            unreadable: progress.unreadable,
            version: progress.version,
            running: progress.running,
            cut_off: progress.cut_off,
        }
    })
}

/// Everything that was found until now, as a listing of its own.
///
/// # Safety
/// `search` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_search_listing(search: *const NcSearch) -> *mut NcListing {
    // SAFETY: the same promise.
    let Some(search) = (unsafe { search.as_ref() }) else {
        return ptr::null_mut();
    };
    guarded(ptr::null_mut(), || {
        Box::into_raw(Box::new(NcListing(Tree::new(search.0.listing()))))
    })
}

/// Looks whether everything that was found is still there.
///
/// # Safety
/// `search` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_search_look_again(search: *const NcSearch) {
    // SAFETY: the same promise.
    if let Some(search) = unsafe { search.as_ref() } {
        guarded((), || search.0.look_again());
    }
}

/// Something that was found has another name now.
///
/// # Safety
/// `search` is null or living. Both paths are null or point to as many readable bytes as their
/// lengths say.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_search_renamed(
    search: *const NcSearch,
    old: *const u8,
    old_length: usize,
    new: *const u8,
    new_length: usize,
) {
    // SAFETY: the same promises.
    let (search, old, new) = unsafe {
        (
            search.as_ref(),
            bytes(old, old_length),
            bytes(new, new_length),
        )
    };
    if let Some(search) = search {
        if !old.is_empty() && !new.is_empty() {
            let path = |bytes| Path::new(OsStr::from_bytes(bytes));
            guarded((), || search.0.renamed(path(old), path(new)));
        }
    }
}

/// Where the entry of a listing was found.
///
/// # Safety
/// `listing` is null or living. `out` is null or writable. The texts live as long as the listing and
/// until it changes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_listing_found(
    listing: *const NcListing,
    id: u32,
    out: *mut NcFound,
) -> bool {
    if out.is_null() {
        return false;
    }
    // SAFETY: the same promise.
    let listing = unsafe { listing.as_ref() };
    let found = guarded(None, || {
        let row = listing?.0.describe(id)?;
        let place = row.entry.display_place();
        let mut found = NcFound {
            place: place.as_ptr(),
            place_length: place.len(),
            ..NcFound::empty()
        };
        if let Some(line) = &row.entry.line {
            found.line = line.text.as_ptr();
            found.line_length = line.text.len();
            found.line_number = line.number;
            found.line_count = line.count;
        }
        Some(found)
    });
    // SAFETY: `out` is not null, so the caller promises that it can be written to.
    unsafe { out.write(found.unwrap_or_else(NcFound::empty)) };
    found.is_some()
}
