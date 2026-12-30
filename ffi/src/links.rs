//! The part of the C interface through which the front end tells which things on a server are links.

use std::collections::HashMap;
use std::ffi::OsStr;
use std::os::unix::ffi::OsStrExt;
use std::path::Path;

use nc_core::{LinkTeller, Links, tell_links_with};

use crate::bytes;
use crate::guard::guarded;

/// The links of one folder, while they are being told. C code sees only a pointer to it.
#[derive(Debug)]
pub struct NcLinks(Links);

/// Adds every link of a folder with [`nc_links_add`]. `false` if they cannot be known.
pub type NcTellLinks =
    unsafe extern "C" fn(folder: *const u8, folder_length: usize, links: *mut NcLinks) -> bool;

struct Teller(NcTellLinks);

impl LinkTeller for Teller {
    fn links_in(&self, folder: &Path) -> Option<Links> {
        let mut links = NcLinks(HashMap::new());
        let folder = folder.as_os_str().as_bytes();
        // SAFETY: the bytes and the list live until the call returns, and the caller of
        // `nc_links_tell_with` promised that it can be called from any thread.
        let is_known = unsafe { (self.0)(folder.as_ptr(), folder.len(), &raw mut links) };
        is_known.then_some(links.0)
    }
}

/// Says who knows which things on a server are links. Only the first call counts.
///
/// # Safety
/// `tell` can be called from any thread for as long as the program runs, also by several at once. It uses
/// `links` only until it returns.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_links_tell_with(tell: Option<NcTellLinks>) -> bool {
    guarded(false, || {
        tell.is_some_and(|tell| tell_links_with(Box::new(Teller(tell))))
    })
}

/// Adds a link and the text in it.
///
/// # Safety
/// `links` is what the function got that was given to [`nc_links_tell_with`]. `name` and `text` are null or
/// point to so many readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_links_add(
    links: *mut NcLinks,
    name: *const u8,
    name_length: usize,
    text: *const u8,
    text_length: usize,
) {
    guarded((), || {
        // SAFETY: the caller promises that these can be used.
        let (links, name, text) = unsafe {
            (
                links.as_mut(),
                bytes(name, name_length),
                bytes(text, text_length),
            )
        };
        if let Some(links) = links {
            let owned = |bytes| OsStr::from_bytes(bytes).to_owned();
            links.0.insert(owned(name), owned(text));
        }
    });
}
