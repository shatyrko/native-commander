//! The few functions of libarchive that this program uses, and a safe way to call them.
//!
//! libarchive is a part of macOS and of every Linux distribution. It works on names in the character set of
//! the system. So that a name does not depend on how the program was started, the thread that reads or writes
//! an archive uses UTF-8 for as long as it does so.

use std::cell::{Cell, RefCell};
use std::ffi::{CStr, CString, OsStr, c_char, c_int, c_long, c_uint, c_void};
use std::fs::File;
use std::io;
use std::marker::PhantomData;
use std::os::fd::{AsRawFd, BorrowedFd};
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::FileExt;
use std::path::PathBuf;
use std::ptr::{self, NonNull};
use std::sync::OnceLock;

use unicode_normalization::UnicodeNormalization;

use super::Trouble;
#[cfg(any(target_os = "macos", test))]
use super::squeezed::{self, Squeezing, Unpacked};
use crate::entry::{Kind, Timestamp};

/// How much is read from the disk at once.
const STEP: usize = 256 << 10;

#[repr(C)]
struct Archive {
    _private: [u8; 0],
}

#[repr(C)]
struct RawEntry {
    _private: [u8; 0],
}

type Data = *mut c_void;
type ReadCallback = unsafe extern "C" fn(*mut Archive, Data, *mut *const c_void) -> isize;
type SkipCallback = unsafe extern "C" fn(*mut Archive, Data, i64) -> i64;
type SeekCallback = unsafe extern "C" fn(*mut Archive, Data, i64, c_int) -> i64;
type OpenCallback = unsafe extern "C" fn(*mut Archive, Data) -> c_int;
#[cfg(any(target_os = "macos", test))]
type WriteCallback = unsafe extern "C" fn(*mut Archive, Data, *const c_void, usize) -> isize;

const EOF: c_int = 1;
const OK: c_int = 0;
const RETRY: c_int = -10;
const WARN: c_int = -20;
const FAILED: c_int = -25;

#[link(name = "archive")]
unsafe extern "C" {
    fn archive_errno(archive: *mut Archive) -> c_int;
    fn archive_error_string(archive: *mut Archive) -> *const c_char;

    fn archive_read_new() -> *mut Archive;
    fn archive_read_free(archive: *mut Archive) -> c_int;
    fn archive_read_support_filter_bzip2(archive: *mut Archive) -> c_int;
    fn archive_read_support_filter_compress(archive: *mut Archive) -> c_int;
    fn archive_read_support_filter_gzip(archive: *mut Archive) -> c_int;
    fn archive_read_support_filter_lz4(archive: *mut Archive) -> c_int;
    fn archive_read_support_filter_lzip(archive: *mut Archive) -> c_int;
    fn archive_read_support_filter_lzma(archive: *mut Archive) -> c_int;
    fn archive_read_support_filter_rpm(archive: *mut Archive) -> c_int;
    fn archive_read_support_filter_xz(archive: *mut Archive) -> c_int;
    fn archive_read_support_filter_zstd(archive: *mut Archive) -> c_int;
    fn archive_read_support_format_7zip(archive: *mut Archive) -> c_int;
    fn archive_read_support_format_ar(archive: *mut Archive) -> c_int;
    fn archive_read_support_format_cab(archive: *mut Archive) -> c_int;
    fn archive_read_support_format_cpio(archive: *mut Archive) -> c_int;
    fn archive_read_support_format_iso9660(archive: *mut Archive) -> c_int;
    fn archive_read_support_format_lha(archive: *mut Archive) -> c_int;
    fn archive_read_support_format_rar(archive: *mut Archive) -> c_int;
    fn archive_read_support_format_rar5(archive: *mut Archive) -> c_int;
    fn archive_read_support_format_raw(archive: *mut Archive) -> c_int;
    fn archive_read_support_format_tar(archive: *mut Archive) -> c_int;
    fn archive_read_support_format_xar(archive: *mut Archive) -> c_int;
    fn archive_read_support_format_zip(archive: *mut Archive) -> c_int;
    fn archive_read_add_passphrase(archive: *mut Archive, passphrase: *const c_char) -> c_int;
    fn archive_read_set_open_callback(archive: *mut Archive, callback: OpenCallback) -> c_int;
    fn archive_read_set_read_callback(archive: *mut Archive, callback: ReadCallback) -> c_int;
    fn archive_read_set_seek_callback(archive: *mut Archive, callback: SeekCallback) -> c_int;
    fn archive_read_set_skip_callback(archive: *mut Archive, callback: SkipCallback) -> c_int;
    fn archive_read_set_callback_data(archive: *mut Archive, data: Data) -> c_int;
    fn archive_read_append_callback_data(archive: *mut Archive, data: Data) -> c_int;
    fn archive_read_open1(archive: *mut Archive) -> c_int;
    fn archive_read_next_header(archive: *mut Archive, entry: *mut *mut RawEntry) -> c_int;
    fn archive_read_data_block(
        archive: *mut Archive,
        data: *mut *const c_void,
        length: *mut usize,
        offset: *mut i64,
    ) -> c_int;

    fn archive_write_new() -> *mut Archive;
    fn archive_write_free(archive: *mut Archive) -> c_int;
    fn archive_write_fail(archive: *mut Archive) -> c_int;
    fn archive_write_set_format_7zip(archive: *mut Archive) -> c_int;
    fn archive_write_set_format_pax_restricted(archive: *mut Archive) -> c_int;
    fn archive_write_set_format_zip(archive: *mut Archive) -> c_int;
    fn archive_write_add_filter_gzip(archive: *mut Archive) -> c_int;
    fn archive_write_add_filter_xz(archive: *mut Archive) -> c_int;
    fn archive_write_add_filter_zstd(archive: *mut Archive) -> c_int;
    fn archive_write_set_format_option(
        archive: *mut Archive,
        module: *const c_char,
        option: *const c_char,
        value: *const c_char,
    ) -> c_int;
    fn archive_write_set_filter_option(
        archive: *mut Archive,
        module: *const c_char,
        option: *const c_char,
        value: *const c_char,
    ) -> c_int;
    fn archive_write_set_passphrase(archive: *mut Archive, passphrase: *const c_char) -> c_int;
    #[cfg(any(target_os = "macos", test))]
    fn archive_write_open(
        archive: *mut Archive,
        data: Data,
        open: Option<OpenCallback>,
        write: Option<WriteCallback>,
        close: Option<OpenCallback>,
    ) -> c_int;
    fn archive_write_open_fd(archive: *mut Archive, file: c_int) -> c_int;
    #[cfg(any(target_os = "macos", test))]
    fn archive_write_set_bytes_in_last_block(archive: *mut Archive, bytes: c_int) -> c_int;
    fn archive_write_header(archive: *mut Archive, entry: *mut RawEntry) -> c_int;
    fn archive_write_data(archive: *mut Archive, data: *const c_void, length: usize) -> isize;
    fn archive_write_finish_entry(archive: *mut Archive) -> c_int;
    fn archive_write_close(archive: *mut Archive) -> c_int;

    fn archive_entry_new() -> *mut RawEntry;
    fn archive_entry_free(entry: *mut RawEntry);
    fn archive_entry_filetype(entry: *mut RawEntry) -> libc::mode_t;
    fn archive_entry_hardlink(entry: *mut RawEntry) -> *const c_char;
    fn archive_entry_is_data_encrypted(entry: *mut RawEntry) -> c_int;
    fn archive_entry_mtime(entry: *mut RawEntry) -> libc::time_t;
    fn archive_entry_mtime_is_set(entry: *mut RawEntry) -> c_int;
    fn archive_entry_mtime_nsec(entry: *mut RawEntry) -> c_long;
    fn archive_entry_pathname(entry: *mut RawEntry) -> *const c_char;
    fn archive_entry_perm(entry: *mut RawEntry) -> libc::mode_t;
    fn archive_entry_size(entry: *mut RawEntry) -> i64;
    fn archive_entry_size_is_set(entry: *mut RawEntry) -> c_int;
    fn archive_entry_symlink(entry: *mut RawEntry) -> *const c_char;
    fn archive_entry_set_filetype(entry: *mut RawEntry, kind: c_uint);
    fn archive_entry_set_mtime(entry: *mut RawEntry, seconds: libc::time_t, nanos: c_long);
    fn archive_entry_set_pathname(entry: *mut RawEntry, path: *const c_char);
    fn archive_entry_set_perm(entry: *mut RawEntry, mode: libc::mode_t);
    fn archive_entry_set_size(entry: *mut RawEntry, size: i64);
    fn archive_entry_set_symlink(entry: *mut RawEntry, target: *const c_char);
}

// ---- The character set -------------------------------------------------------------------------

/// Names are UTF-8 in this thread until this is dropped.
struct Utf8 {
    before: libc::locale_t,
    /// The setting belongs to one thread.
    _here: PhantomData<*const ()>,
}

impl Utf8 {
    fn new() -> Option<Self> {
        /// The setting is made once and never freed. Its address is kept as a number.
        static UTF8: OnceLock<usize> = OnceLock::new();
        let utf8 = *UTF8.get_or_init(|| {
            let names = [c"C.UTF-8", c"C.utf8", c"UTF-8", c"en_US.UTF-8"];
            let make = |name: &CStr| {
                // SAFETY: the name ends with a zero, and null means that nothing is taken over.
                unsafe { libc::newlocale(libc::LC_CTYPE_MASK, name.as_ptr(), ptr::null_mut()) }
            };
            let found = names.into_iter().map(make).find(|made| !made.is_null());
            found.map_or(0, |found| found as usize)
        });
        if utf8 == 0 {
            return None;
        }
        // SAFETY: the setting was made above and lives as long as the program.
        let before = unsafe { libc::uselocale(utf8 as libc::locale_t) };
        Some(Self {
            before,
            _here: PhantomData,
        })
    }
}

impl Drop for Utf8 {
    fn drop(&mut self) {
        // SAFETY: this is what the same thread has used before.
        unsafe { libc::uselocale(self.before) };
    }
}

// ---- Errors ------------------------------------------------------------------------------------

/// What went wrong last.
fn trouble(archive: *mut Archive) -> Trouble {
    // SAFETY: the archive is alive, and the text is copied before anything else is called.
    let (text, number) = unsafe {
        let text = archive_error_string(archive);
        let text = (!text.is_null()).then(|| CStr::from_ptr(text).to_string_lossy().into_owned());
        (text.unwrap_or_default(), archive_errno(archive))
    };
    let has = |part: &str| text.to_lowercase().contains(part);
    if has("incorrect passphrase") {
        Trouble::WrongPassword
    } else if has("passphrase required") {
        Trouble::Locked
    } else if has("encrypt") || has("crypto codec") {
        Trouble::NotSupported("its kind of encryption cannot be read".to_owned())
    } else if has("unrecognized archive format") {
        Trouble::NotAnArchive
    } else if number > 0 && (has("write error") || has("no space left")) {
        // The system knows better what was wrong with the disk.
        io::Error::from_raw_os_error(number).into()
    } else if text.is_empty() {
        Trouble::Damaged("it is damaged".to_owned())
    } else {
        Trouble::Damaged(text)
    }
}

// ---- Reading -----------------------------------------------------------------------------------

/// Whether to go on. Gets the number of bytes that were read from the disk so far.
pub type GoOn<'a> = dyn FnMut(u64) -> bool + 'a;

/// What all parts of an archive share.
struct Shared<'a> {
    go_on: RefCell<&'a mut GoOn<'a>>,
    read: Cell<u64>,
    stopped: Cell<bool>,
    failed: RefCell<Option<io::Error>>,
}

/// Where the bytes of an archive are.
pub enum Source {
    /// On the disk.
    File(File),
    /// An archive that was in another one.
    Bytes(Vec<u8>),
    /// An archive that lies in the middle of a file.
    Section {
        /// The file around it.
        file: File,
        /// Where it begins.
        start: u64,
        /// How many bytes it has.
        length: u64,
    },
    /// What was inside of zstd. It can only be read from its start to its end.
    #[cfg(any(target_os = "macos", test))]
    Unpacked(Box<Unpacked>),
}

impl Source {
    /// Whether every place in it can be read at any time.
    fn has_places(&self) -> bool {
        match self {
            #[cfg(any(target_os = "macos", test))]
            Self::Unpacked(_) => false,
            _ => true,
        }
    }

    /// Reads some bytes, and says also how many were taken from the disk for them.
    pub fn read_at(&mut self, buffer: &mut [u8], position: u64) -> io::Result<(usize, u64)> {
        let read = match self {
            #[cfg(any(target_os = "macos", test))]
            Self::Unpacked(unpacked) => return unpacked.next(buffer),
            Self::File(file) => file.read_at(buffer, position),
            Self::Bytes(bytes) => {
                let start = usize::try_from(position)
                    .unwrap_or(usize::MAX)
                    .min(bytes.len());
                let length = buffer.len().min(bytes.len() - start);
                buffer[..length].copy_from_slice(&bytes[start..start + length]);
                Ok(length)
            }
            Self::Section {
                file,
                start,
                length,
            } => {
                let left = usize::try_from(length.saturating_sub(position)).unwrap_or(usize::MAX);
                let wanted = buffer.len().min(left);
                file.read_at(&mut buffer[..wanted], start.saturating_add(position))
            }
        };
        read.map(|length| (length, length as u64))
    }
}

/// One file of an archive.
struct Part<'a> {
    source: Source,
    size: u64,
    position: u64,
    buffer: Vec<u8>,
    shared: NonNull<Shared<'a>>,
}

/// What an archive says about one of its entries.
#[derive(Clone, Debug)]
pub struct Header {
    pub name: Vec<u8>,
    pub kind: Kind,
    /// Not every format knows it before the end.
    pub size: Option<u64>,
    pub modified: Option<Timestamp>,
    /// The permission bits.
    pub mode: u32,
    pub symlink: Option<Vec<u8>>,
    /// The name of an earlier entry with the same contents.
    pub hardlink: Option<Vec<u8>>,
    /// Whether the contents need a password.
    pub is_locked: bool,
}

/// An archive that is being read from its start to its end.
pub struct Reader<'a> {
    archive: NonNull<Archive>,
    // The archive knows the addresses of both. They are boxes, taken apart so that nobody else can use what
    // the archive changes.
    parts: Vec<NonNull<Part<'a>>>,
    shared: NonNull<Shared<'a>>,
    _utf8: Option<Utf8>,
}

unsafe extern "C" fn open_part(_: *mut Archive, data: Data) -> c_int {
    // SAFETY: `data` is a part of the reader that is being used, and nothing else refers to it now.
    let part = unsafe { &mut *data.cast::<Part<'_>>() };
    part.position = 0;
    OK
}

unsafe extern "C" fn read_part(_: *mut Archive, data: Data, buffer: *mut *const c_void) -> isize {
    // SAFETY: as above. What all parts share is only read, or changed inside of cells.
    let (part, shared) = unsafe {
        let part = &mut *data.cast::<Part<'_>>();
        let shared = part.shared.as_ref();
        (part, shared)
    };
    if !(shared.go_on.borrow_mut())(shared.read.get()) {
        shared.stopped.set(true);
        return -1;
    }
    let (length, taken) = loop {
        match part.source.read_at(&mut part.buffer, part.position) {
            Err(error) if error.kind() == io::ErrorKind::Interrupted => {}
            Err(error) => {
                *shared.failed.borrow_mut() = Some(error);
                return -1;
            }
            Ok(done) => break done,
        }
    };
    part.position += length as u64;
    shared.read.set(shared.read.get() + taken);
    // SAFETY: the archive gives a place for one pointer. The buffer stays until the next call.
    unsafe { *buffer = part.buffer.as_ptr().cast() };
    isize::try_from(length).unwrap_or(-1)
}

unsafe extern "C" fn skip_part(_: *mut Archive, data: Data, wanted: i64) -> i64 {
    // SAFETY: as above.
    let part = unsafe { &mut *data.cast::<Part<'_>>() };
    let left = part.size.saturating_sub(part.position);
    let step = u64::try_from(wanted).unwrap_or(0).min(left);
    part.position += step;
    i64::try_from(step).unwrap_or(0)
}

unsafe extern "C" fn seek_part(_: *mut Archive, data: Data, offset: i64, from: c_int) -> i64 {
    // SAFETY: as above.
    let part = unsafe { &mut *data.cast::<Part<'_>>() };
    let start = match from {
        libc::SEEK_SET => 0,
        libc::SEEK_CUR => part.position,
        libc::SEEK_END => part.size,
        _ => return -1,
    };
    match start.checked_add_signed(offset) {
        Some(position) => {
            part.position = position;
            i64::try_from(position).unwrap_or(-1)
        }
        None => -1,
    }
}

impl<'a> Reader<'a> {
    /// Starts to read. An archive can lie in several files, which are given in their order.
    ///
    /// `is_one_file` says that this is no archive but one compressed file.
    pub fn open(
        parts: &[PathBuf],
        is_one_file: bool,
        password: Option<&str>,
        go_on: &'a mut GoOn<'a>,
    ) -> Result<Self, Trouble> {
        let mut sources = Vec::with_capacity(parts.len());
        for path in parts {
            let file = File::open(path)?;
            sources.push((file.metadata()?.len(), Source::File(file)));
        }
        Self::start(sources, is_one_file, password, go_on)
    }

    /// The same for an archive that is in the memory already.
    pub fn of_bytes(bytes: Vec<u8>, go_on: &'a mut GoOn<'a>) -> Result<Self, Trouble> {
        let sources = vec![(bytes.len() as u64, Source::Bytes(bytes))];
        Self::start(sources, false, None, go_on)
    }

    /// The same for an archive that lies in the middle of a file.
    pub fn of_section(
        file: File,
        start: u64,
        length: u64,
        go_on: &'a mut GoOn<'a>,
    ) -> Result<Self, Trouble> {
        let source = Source::Section {
            file,
            start,
            length,
        };
        Self::start(vec![(length, source)], false, None, go_on)
    }

    fn start(
        sources: Vec<(u64, Source)>,
        is_one_file: bool,
        password: Option<&str>,
        go_on: &'a mut GoOn<'a>,
    ) -> Result<Self, Trouble> {
        #[cfg(any(target_os = "macos", test))]
        let sources = if knows_zstd() {
            sources
        } else {
            squeezed::opened(sources)?
        };
        let has_places = sources.iter().all(|(_, source)| source.has_places());
        let utf8 = Utf8::new();
        // SAFETY: it takes nothing and gives a new archive, or null.
        let archive = NonNull::new(unsafe { archive_read_new() })
            .ok_or_else(|| Trouble::Damaged("there is not enough memory".to_owned()))?;
        // From here on, the reader frees everything when it is dropped.
        let shared = NonNull::from(Box::leak(Box::new(Shared {
            go_on: RefCell::new(go_on),
            read: Cell::new(0),
            stopped: Cell::new(false),
            failed: RefCell::new(None),
        })));
        let parts = sources.into_iter().map(|(size, source)| {
            NonNull::from(Box::leak(Box::new(Part {
                size,
                source,
                position: 0,
                buffer: vec![0; STEP],
                shared,
            })))
        });
        let reader = Self {
            archive,
            parts: parts.collect(),
            shared,
            _utf8: utf8,
        };
        let archive = archive.as_ptr();
        // SAFETY: the archive is new. A format or a filter that this system does not have only gives an
        // error value. Those that would start another program are left out.
        unsafe {
            archive_read_support_filter_gzip(archive);
            archive_read_support_filter_bzip2(archive);
            archive_read_support_filter_xz(archive);
            if knows_zstd() {
                archive_read_support_filter_zstd(archive);
                archive_read_support_filter_lz4(archive);
            }
            archive_read_support_filter_lzma(archive);
            archive_read_support_filter_lzip(archive);
            archive_read_support_filter_compress(archive);
            if is_one_file {
                archive_read_support_format_raw(archive);
            } else {
                archive_read_support_filter_rpm(archive);
                archive_read_support_format_zip(archive);
                archive_read_support_format_7zip(archive);
                archive_read_support_format_rar(archive);
                archive_read_support_format_rar5(archive);
                archive_read_support_format_tar(archive);
                archive_read_support_format_cpio(archive);
                archive_read_support_format_iso9660(archive);
                archive_read_support_format_cab(archive);
                archive_read_support_format_lha(archive);
                archive_read_support_format_ar(archive);
                archive_read_support_format_xar(archive);
            }
        }
        if let Some(password) = password.and_then(|password| CString::new(password).ok()) {
            // SAFETY: the text ends with a zero and is copied.
            unsafe { archive_read_add_passphrase(archive, password.as_ptr()) };
        }
        // SAFETY: the reader keeps the parts longer than the archive.
        let opened = unsafe {
            archive_read_set_open_callback(archive, open_part);
            archive_read_set_read_callback(archive, read_part);
            if has_places {
                archive_read_set_skip_callback(archive, skip_part);
                archive_read_set_seek_callback(archive, seek_part);
            }
            for (index, part) in reader.parts.iter().enumerate() {
                let data = part.as_ptr().cast::<c_void>();
                if index == 0 {
                    archive_read_set_callback_data(archive, data);
                } else {
                    archive_read_append_callback_data(archive, data);
                }
            }
            archive_read_open1(archive)
        };
        if opened < WARN {
            return Err(reader.trouble());
        }
        Ok(reader)
    }

    fn trouble(&self) -> Trouble {
        // SAFETY: it lives as long as the reader, and everybody only changes what is in its cells.
        let shared = unsafe { self.shared.as_ref() };
        if shared.stopped.get() {
            return Trouble::Stopped;
        }
        match shared.failed.borrow_mut().take() {
            // It was not the disk.
            Some(error) if error.raw_os_error().is_none() => {
                Trouble::Damaged("it is damaged".to_owned())
            }
            Some(error) => error.into(),
            None => trouble(self.archive.as_ptr()),
        }
    }

    /// The next entry. Its contents can be read until the one after it is asked for.
    pub fn next(&mut self) -> Result<Option<Header>, Trouble> {
        let mut entry = ptr::null_mut();
        loop {
            // SAFETY: the archive is open. The entry belongs to it until the next call.
            let result = unsafe { archive_read_next_header(self.archive.as_ptr(), &raw mut entry) };
            match result {
                EOF => return Ok(None),
                OK | WARN => break,
                RETRY => {}
                _ => return Err(self.trouble()),
            }
        }
        // SAFETY: the entry is alive, and everything is copied out of it.
        Ok(Some(unsafe { header_of(entry) }))
    }

    /// The next piece of the contents, with its place in the file. What lies between two pieces is zero.
    pub fn block(&mut self) -> Result<Option<(u64, &[u8])>, Trouble> {
        let (mut data, mut length, mut offset) = (ptr::null(), 0, 0);
        loop {
            // SAFETY: the archive is open, and the three places are written before they are read.
            let result = unsafe {
                archive_read_data_block(
                    self.archive.as_ptr(),
                    &raw mut data,
                    &raw mut length,
                    &raw mut offset,
                )
            };
            match result {
                EOF => return Ok(None),
                OK | WARN => break,
                RETRY => {}
                _ => return Err(self.trouble()),
            }
        }
        let block = if data.is_null() || length == 0 {
            &[][..]
        } else {
            // SAFETY: the archive promises so many bytes until the next call, which needs `self` again.
            unsafe { std::slice::from_raw_parts(data.cast::<u8>(), length) }
        };
        Ok(Some((u64::try_from(offset).unwrap_or(0), block)))
    }
}

impl Drop for Reader<'_> {
    fn drop(&mut self) {
        // SAFETY: everything is freed once, and the archive before the parts that it refers to.
        unsafe {
            archive_read_free(self.archive.as_ptr());
            for part in self.parts.drain(..) {
                drop(Box::from_raw(part.as_ptr()));
            }
            drop(Box::from_raw(self.shared.as_ptr()));
        }
    }
}

/// A copy of a text of the library.
unsafe fn text(text: *const c_char) -> Option<Vec<u8>> {
    // SAFETY: the caller promises null or a text that ends with a zero.
    let text = (!text.is_null()).then(|| unsafe { CStr::from_ptr(text) }.to_bytes().to_vec());
    if cfg!(target_os = "macos") {
        text.map(joined_accents)
    } else {
        text
    }
}

/// The library of macOS splits letters and their accents, as the file system of old Macs did. Every other
/// program, and most archives, have them in one piece.
fn joined_accents(text: Vec<u8>) -> Vec<u8> {
    match std::str::from_utf8(&text) {
        Ok(valid) if !valid.is_ascii() => valid.nfc().collect::<String>().into_bytes(),
        _ => text,
    }
}

#[allow(clippy::useless_conversion)] // The types differ between systems.
unsafe fn header_of(entry: *mut RawEntry) -> Header {
    // SAFETY: the caller promises that the entry is alive. These calls only read it.
    unsafe {
        let kind = match u32::from(archive_entry_filetype(entry)) & u32::from(libc::S_IFMT) {
            kind if kind == u32::from(libc::S_IFDIR) => Kind::Folder,
            kind if kind == u32::from(libc::S_IFLNK) => Kind::Symlink,
            // Some old formats say nothing about ordinary files.
            kind if kind == u32::from(libc::S_IFREG) || kind == 0 => Kind::File,
            _ => Kind::Other,
        };
        let has_size = archive_entry_size_is_set(entry) != 0;
        let has_time = archive_entry_mtime_is_set(entry) != 0;
        Header {
            name: text(archive_entry_pathname(entry)).unwrap_or_default(),
            kind,
            size: has_size
                .then(|| u64::try_from(archive_entry_size(entry)).ok())
                .flatten(),
            modified: has_time.then(|| Timestamp {
                seconds: i64::from(archive_entry_mtime(entry)),
                nanos: u32::try_from(archive_entry_mtime_nsec(entry)).unwrap_or(0),
            }),
            mode: u32::from(archive_entry_perm(entry)) & 0o7777,
            symlink: text(archive_entry_symlink(entry)),
            hardlink: text(archive_entry_hardlink(entry)),
            is_locked: archive_entry_is_data_encrypted(entry) > 0,
        }
    }
}

// ---- Writing -----------------------------------------------------------------------------------

/// The formats that can be written.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Written {
    Zip,
    SevenZip,
    Tar,
    TarGz,
    TarXz,
    TarZst,
}

/// Where the bytes of an archive go that this program packs itself.
#[cfg(any(target_os = "macos", test))]
struct Sink {
    squeezing: Option<Squeezing>,
    failed: Option<io::Error>,
}

#[cfg(any(target_os = "macos", test))]
unsafe extern "C" fn write_squeezed(
    _: *mut Archive,
    data: Data,
    bytes: *const c_void,
    length: usize,
) -> isize {
    // SAFETY: `data` is the sink of the writer that is being used, and nothing else refers to it now. The
    // archive gives so many bytes.
    let (sink, bytes) = unsafe {
        let sink = &mut *data.cast::<Sink>();
        (sink, std::slice::from_raw_parts(bytes.cast::<u8>(), length))
    };
    let Some(squeezing) = &mut sink.squeezing else {
        return -1;
    };
    match squeezing.write(bytes) {
        Ok(()) => isize::try_from(length).unwrap_or(-1),
        Err(error) => {
            sink.failed = Some(error);
            -1
        }
    }
}

/// Whether the library can work with zstd. The one of macOS would start another program for it.
fn knows_zstd() -> bool {
    #[cfg(test)]
    if tests::IS_WITHOUT_ZSTD.get() {
        return false;
    }
    !cfg!(target_os = "macos")
}

/// An archive that is being written into an open file.
pub struct Writer<'f> {
    archive: NonNull<Archive>,
    entry: NonNull<RawEntry>,
    is_closed: bool,
    // A box that was taken apart, because the archive knows its address.
    #[cfg(any(target_os = "macos", test))]
    sink: Option<NonNull<Sink>>,
    _utf8: Option<Utf8>,
    _file: PhantomData<BorrowedFd<'f>>,
}

impl<'f> Writer<'f> {
    /// `level` is what the format understands, and `threads` how many it may use if it can. A password is possible only for a zip archive.
    pub fn new(
        file: BorrowedFd<'f>,
        format: Written,
        level: Option<u32>,
        threads: usize,
        password: Option<&str>,
    ) -> Result<Self, Trouble> {
        let no_memory = || Trouble::Damaged("there is not enough memory".to_owned());
        let utf8 = Utf8::new();
        // SAFETY: both take nothing and give something new, or null.
        let (archive, entry) = unsafe { (archive_write_new(), archive_entry_new()) };
        let (Some(archive), Some(entry)) = (NonNull::new(archive), NonNull::new(entry)) else {
            // SAFETY: both functions do nothing with null.
            unsafe {
                archive_write_free(archive);
                if !entry.is_null() {
                    archive_entry_free(entry);
                }
            }
            return Err(no_memory());
        };
        #[allow(unused_mut)] // Only one system changes it.
        let mut writer = Self {
            archive,
            entry,
            is_closed: false,
            #[cfg(any(target_os = "macos", test))]
            sink: None,
            _utf8: utf8,
            _file: PhantomData,
        };
        let archive = archive.as_ptr();
        // SAFETY: the archive is new and has no format yet.
        let result = unsafe {
            match format {
                Written::Zip => archive_write_set_format_zip(archive),
                Written::SevenZip => archive_write_set_format_7zip(archive),
                _ => archive_write_set_format_pax_restricted(archive),
            }
        };
        writer.check(result)?;
        #[cfg(any(target_os = "macos", test))]
        if format == Written::TarZst && !knows_zstd() {
            let file = File::from(file.try_clone_to_owned()?);
            writer.squeeze(Squeezing::new(file, level.unwrap_or(3), some(threads))?)?;
            return Ok(writer);
        }
        // SAFETY: as above, with a filter that belongs to the format.
        let result = unsafe {
            match format {
                Written::TarGz => archive_write_add_filter_gzip(archive),
                Written::TarXz => archive_write_add_filter_xz(archive),
                Written::TarZst => archive_write_add_filter_zstd(archive),
                Written::Zip | Written::SevenZip | Written::Tar => OK,
            }
        };
        writer.check(result)?;
        let is_filter = !matches!(format, Written::Zip | Written::SevenZip);
        if let Some(level) = level.filter(|_| format != Written::Tar) {
            writer.option(is_filter, c"compression-level", &level.to_string())?;
        }
        if matches!(format, Written::TarXz | Written::TarZst) {
            // An older library may not know this. Then it is only slower.
            let _ = writer.option(true, c"threads", &some(threads).to_string());
        }
        if let Some(password) = password {
            let password = CString::new(password)
                .map_err(|_| Trouble::NotSupported("this password is not possible".to_owned()))?;
            writer.option(false, c"encryption", "aes256")?;
            // SAFETY: the text ends with a zero and is copied.
            let result = unsafe { archive_write_set_passphrase(archive, password.as_ptr()) };
            writer.check(result)?;
        }
        // SAFETY: the file stays open as long as the writer lives, by its lifetime.
        let result = unsafe { archive_write_open_fd(archive, file.as_raw_fd()) };
        writer.check(result)?;
        Ok(writer)
    }

    #[cfg(any(target_os = "macos", test))]
    fn squeeze(&mut self, squeezing: Squeezing) -> Result<(), Trouble> {
        let sink = NonNull::from(Box::leak(Box::new(Sink {
            squeezing: Some(squeezing),
            failed: None,
        })));
        self.sink = Some(sink);
        let (archive, data) = (self.archive.as_ptr(), sink.as_ptr().cast());
        // SAFETY: the writer keeps the sink longer than the archive.
        let result = unsafe {
            // A file does not need whole blocks, as a tape does.
            archive_write_set_bytes_in_last_block(archive, 1);
            archive_write_open(archive, data, None, Some(write_squeezed), None)
        };
        self.check(result)
    }

    fn option(&self, is_filter: bool, name: &CStr, value: &str) -> Result<(), Trouble> {
        let value = CString::new(value).unwrap_or_default();
        let set = if is_filter {
            archive_write_set_filter_option
        } else {
            archive_write_set_format_option
        };
        // SAFETY: the texts end with a zero, and null means every module.
        let result = unsafe {
            set(
                self.archive.as_ptr(),
                ptr::null(),
                name.as_ptr(),
                value.as_ptr(),
            )
        };
        self.check(result)
    }

    fn check(&self, result: c_int) -> Result<(), Trouble> {
        if result < WARN {
            Err(self.trouble())
        } else {
            Ok(())
        }
    }

    fn trouble(&self) -> Trouble {
        #[cfg(any(target_os = "macos", test))]
        if let Some(mut sink) = self.sink {
            // SAFETY: the archive uses it only during a call.
            if let Some(error) = unsafe { sink.as_mut() }.failed.take() {
                return error.into();
            }
        }
        trouble(self.archive.as_ptr())
    }

    /// Starts an entry. For a file, exactly `size` bytes have to follow.
    pub fn begin(
        &mut self,
        name: &OsStr,
        kind: Kind,
        size: u64,
        (mode, modified): (u32, Timestamp),
        link: Option<&OsStr>,
    ) -> Result<(), Trouble> {
        let bad = |_| Trouble::NotSupported("this name is not possible".to_owned());
        let name = CString::new(name.as_bytes()).map_err(bad)?;
        let link = link.map(|link| CString::new(link.as_bytes())).transpose();
        let link = link.map_err(bad)?;
        let file_type = match kind {
            Kind::Folder => libc::S_IFDIR,
            Kind::Symlink => libc::S_IFLNK,
            Kind::File | Kind::Other => libc::S_IFREG,
        };
        let entry = NonNull::new(
            // SAFETY: it takes nothing and gives a new entry, or null.
            unsafe { archive_entry_new() },
        )
        .ok_or_else(|| Trouble::Damaged("there is not enough memory".to_owned()))?;
        // SAFETY: the old entry is freed once, because the new one takes its place at once.
        unsafe { archive_entry_free(self.entry.as_ptr()) };
        self.entry = entry;
        let entry = entry.as_ptr();
        // SAFETY: the entry is new, and all texts end with a zero and are copied.
        let result = unsafe {
            archive_entry_set_pathname(entry, name.as_ptr());
            #[allow(clippy::useless_conversion)] // The types differ between systems.
            archive_entry_set_filetype(entry, c_uint::from(file_type));
            archive_entry_set_perm(entry, (mode & 0o777) as libc::mode_t);
            archive_entry_set_size(entry, i64::try_from(size).unwrap_or(i64::MAX));
            #[allow(clippy::unnecessary_cast)] // The types differ between systems.
            archive_entry_set_mtime(
                entry,
                modified.seconds as libc::time_t,
                modified.nanos as c_long,
            );
            if let Some(link) = &link {
                archive_entry_set_symlink(entry, link.as_ptr());
            }
            archive_write_header(self.archive.as_ptr(), entry)
        };
        // After a warning the entry may be without its contents.
        if result == FAILED {
            return Err(self.trouble());
        }
        self.check(result)
    }

    /// Adds to the contents of the entry.
    pub fn write(&mut self, mut bytes: &[u8]) -> Result<(), Trouble> {
        while !bytes.is_empty() {
            let (archive, data) = (self.archive.as_ptr(), bytes.as_ptr().cast());
            // SAFETY: the library reads so many bytes and keeps nothing of them.
            let written = unsafe { archive_write_data(archive, data, bytes.len()) };
            match usize::try_from(written) {
                Ok(written) if written > 0 => bytes = &bytes[written.min(bytes.len())..],
                // The entry has all the bytes that were promised.
                Ok(_) => return Ok(()),
                Err(_) => return Err(self.trouble()),
            }
        }
        Ok(())
    }

    /// Ends the entry.
    pub fn finish(&mut self) -> Result<(), Trouble> {
        // SAFETY: the archive is open.
        let result = unsafe { archive_write_finish_entry(self.archive.as_ptr()) };
        self.check(result)
    }

    /// Writes the end of the archive.
    pub fn close(mut self) -> Result<(), Trouble> {
        self.is_closed = true;
        // SAFETY: the archive is open and is not used after this, except to free it.
        let result = unsafe { archive_write_close(self.archive.as_ptr()) };
        self.check(result)?;
        #[cfg(any(target_os = "macos", test))]
        if let Some(mut sink) = self.sink {
            // SAFETY: the archive uses it only during a call.
            if let Some(squeezing) = unsafe { sink.as_mut() }.squeezing.take() {
                squeezing.finish()?;
            }
        }
        Ok(())
    }
}

impl Drop for Writer<'_> {
    fn drop(&mut self) {
        // SAFETY: both are freed once. An archive that nobody wants any more must not be completed first,
        // which could take long.
        unsafe {
            if !self.is_closed {
                archive_write_fail(self.archive.as_ptr());
            }
            archive_write_free(self.archive.as_ptr());
            archive_entry_free(self.entry.as_ptr());
        }
        #[cfg(any(target_os = "macos", test))]
        if let Some(sink) = self.sink.take() {
            // SAFETY: it is freed once, and after the archive that knew its address.
            drop(unsafe { Box::from_raw(sink.as_ptr()) });
        }
    }
}

/// As many threads as wanted, but not more than the computer can run at once.
fn some(threads: usize) -> usize {
    threads.min(std::thread::available_parallelism().map_or(1, usize::from))
}

#[cfg(test)]
mod tests {
    //! zstd as on macOS, where the library cannot do it, on every system.

    use std::fs;
    use std::os::fd::AsFd;
    use std::path::Path;

    use tempfile::TempDir;

    use super::*;

    thread_local! {
        pub static IS_WITHOUT_ZSTD: Cell<bool> = const { Cell::new(false) };
    }

    const TIME: Timestamp = Timestamp {
        seconds: 1_000_000_000,
        nanos: 0,
    };

    fn with_our_zstd<T>(work: impl FnOnce() -> T) -> T {
        IS_WITHOUT_ZSTD.set(true);
        let result = work();
        IS_WITHOUT_ZSTD.set(false);
        result
    }

    /// Contents that do not get small.
    fn noise(length: usize) -> Vec<u8> {
        let mut state = 7_u32;
        let bytes = std::iter::repeat_with(|| {
            state = state.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
            (state >> 24) as u8
        });
        bytes.take(length).collect()
    }

    fn pack(path: &Path, files: &[(&str, &[u8])]) -> Result<(), Trouble> {
        let file = File::create(path).unwrap();
        let mut writer = Writer::new(file.as_fd(), Written::TarZst, Some(5), 4, None)?;
        for (name, contents) in files {
            let size = contents.len() as u64;
            writer.begin(OsStr::new(name), Kind::File, size, (0o644, TIME), None)?;
            writer.write(contents)?;
            writer.finish()?;
        }
        writer.close()
    }

    type Files = Vec<(String, Vec<u8>)>;

    /// The files, and the most bytes that were taken from the disk.
    fn unpack(parts: &[PathBuf], is_one_file: bool) -> Result<(Files, u64), Trouble> {
        let mut most = 0;
        let mut go_on = |read| {
            most = read;
            true
        };
        let mut files = Files::new();
        let mut reader = Reader::open(parts, is_one_file, None, &mut go_on)?;
        while let Some(header) = reader.next()? {
            let mut contents = Vec::new();
            while let Some((at, bytes)) = reader.block()? {
                contents.resize(usize::try_from(at).unwrap(), 0);
                contents.extend(bytes);
            }
            files.push((String::from_utf8(header.name).unwrap(), contents));
        }
        drop(reader);
        Ok((files, most))
    }

    fn is_damaged<T>(result: Result<T, Trouble>) -> bool {
        matches!(result, Err(Trouble::Damaged(_)))
    }

    #[test]
    fn both_ways_of_zstd_understand_each_other() {
        let place = TempDir::new().unwrap();
        let noise = noise(3_000_000);
        let files: [(&str, &[u8]); 3] = [("a", b"one"), ("f/noise", &noise), ("empty", b"")];
        let expected = files.map(|(name, contents)| (name.to_owned(), contents.to_vec()));
        let (ours, theirs) = (place.path().join("ours"), place.path().join("theirs"));
        with_our_zstd(|| pack(&ours, &files)).unwrap();
        pack(&theirs, &files).unwrap();
        for path in [ours, theirs] {
            let size = fs::metadata(&path).unwrap().len();
            let parts = [path];
            assert!(unpack(&parts, false).unwrap().0 == expected);
            let (files, read) = with_our_zstd(|| unpack(&parts, false)).unwrap();
            assert!(files == expected);
            // What a person sees of the progress is measured by the file.
            assert!(read > size / 2 && read <= size, "{read} of {size}");
        }
    }

    #[test]
    fn our_zstd_reads_what_other_programs_make() {
        let place = TempDir::new().unwrap();
        let path = |name: &str| place.path().join(name);
        pack(&path("whole"), &[("a", &noise(500_000)), ("b", b"two")]).unwrap();
        let whole = fs::read(path("whole")).unwrap();
        let expected = unpack(&[path("whole")], false).unwrap().0;

        // One that was cut into two files, and one with a piece in front that is only for programs.
        fs::write(path("1"), &whole[..999]).unwrap();
        fs::write(path("2"), &whole[999..]).unwrap();
        let marked = [&[0x50, 0x2a, 0x4d, 0x18, 2, 0, 0, 0, 9, 9], &whole[..]].concat();
        fs::write(path("marked"), marked).unwrap();
        for parts in [vec![path("1"), path("2")], vec![path("marked")]] {
            assert!(with_our_zstd(|| unpack(&parts, false)).unwrap().0 == expected);
        }

        // One file without an archive around it, in two pieces that belong together.
        let piece = |text: &[u8]| zstd::encode_all(text, 3).unwrap();
        fs::write(path("one"), [piece(b"first, "), piece(b"second")].concat()).unwrap();
        let (files, _) = with_our_zstd(|| unpack(&[path("one")], true)).unwrap();
        assert_eq!(files.len(), 1);
        assert_eq!(files[0].1, b"first, second");

        // Something else stays as it is.
        fs::write(path("other"), b"no archive at all, but long enough").unwrap();
        assert!(with_our_zstd(|| unpack(&[path("other")], false)).is_err());
        for short in ["", "\u{28}"] {
            fs::write(path("short"), short).unwrap();
            let _ = with_our_zstd(|| unpack(&[path("short")], false));
        }
    }

    #[test]
    fn our_zstd_reads_packages_of_fedora() {
        let place = TempDir::new().unwrap();
        let cpio = |name: &str, contents: &str| {
            let sizes = (contents.len(), name.len() + 1);
            let numbers = [1, 0o100_644, 0, 0, 1, 0, sizes.0, 0, 0, 0, 0, sizes.1, 0];
            let mut bytes = b"070701".to_vec();
            bytes.extend(
                numbers
                    .map(|number| format!("{number:08x}"))
                    .concat()
                    .bytes(),
            );
            for text in [&format!("{name}\0"), contents] {
                bytes.extend(text.bytes());
                bytes.resize(bytes.len().next_multiple_of(4), 0);
            }
            bytes
        };
        let inside = [cpio("usr/bin/tree", "program"), cpio("TRAILER!!!", "")].concat();
        let mut package = vec![0xed, 0xab, 0xee, 0xdb, 3, 0];
        package.resize(96, 0);
        // Two lists. The first one does not end at a round place.
        for store in [&b"abc"[..], b"12345"] {
            package.resize(package.len().next_multiple_of(8), 0);
            package.extend([0x8e, 0xad, 0xe8, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0]);
            package.push(u8::try_from(store.len()).unwrap());
            package.extend([0, 0, 3, 232, 0, 0, 0, 7, 0, 0, 0, 0, 0, 0, 0, 3]);
            package.extend(store);
        }
        for level in [None, Some(3)] {
            let inside = match level {
                Some(level) => zstd::encode_all(&inside[..], level).unwrap(),
                None => inside.clone(),
            };
            let path = place.path().join("tree.rpm");
            fs::write(&path, [&package[..], &inside].concat()).unwrap();
            let (files, _) = with_our_zstd(|| unpack(&[path], false)).unwrap();
            assert_eq!(files, [("usr/bin/tree".to_owned(), b"program".to_vec())]);
        }
        // One that was cut off says nothing.
        for length in (0..package.len()).step_by(5) {
            let path = place.path().join("cut.rpm");
            fs::write(&path, &package[..length]).unwrap();
            let _ = with_our_zstd(|| unpack(&[path], false));
        }
    }

    #[test]
    fn our_zstd_notices_damage() {
        let place = TempDir::new().unwrap();
        let path = place.path().join("a");
        with_our_zstd(|| pack(&path, &[("noise", &noise(600_000))])).unwrap();
        let whole = fs::read(&path).unwrap();
        fs::write(&path, &whole[..whole.len() / 2]).unwrap();
        assert!(is_damaged(with_our_zstd(|| {
            unpack(std::slice::from_ref(&path), false)
        })));
        let mut changed = whole.clone();
        changed[whole.len() / 2] ^= 0xff;
        fs::write(&path, changed).unwrap();
        assert!(is_damaged(with_our_zstd(|| unpack(&[path], false))));
    }

    #[test]
    fn our_zstd_can_be_stopped_and_says_why_it_cannot_write() {
        let place = TempDir::new().unwrap();
        let path = place.path().join("a");
        with_our_zstd(|| {
            pack(&path, &[("noise", &noise(3_000_000))]).unwrap();
            let mut left = 3;
            let mut go_on = |_| {
                left -= 1;
                left > 0
            };
            let mut reader =
                Reader::open(std::slice::from_ref(&path), false, None, &mut go_on).unwrap();
            let mut read = || {
                while reader.next()?.is_some() {
                    while reader.block()?.is_some() {}
                }
                Ok(())
            };
            assert!(matches!(read(), Err(Trouble::Stopped)));

            // A file that can only be read stands for a full disk.
            let file = File::open(&path).unwrap();
            let writer = Writer::new(file.as_fd(), Written::TarZst, None, 1, None).unwrap();
            assert!(matches!(writer.close(), Err(Trouble::System(..))));
            // One that nobody wants any more leaves nothing behind.
            let file = File::create(&path).unwrap();
            let mut writer = Writer::new(file.as_fd(), Written::TarZst, None, 4, None).unwrap();
            let size = 1 << 30;
            writer
                .begin(OsStr::new("a"), Kind::File, size, (0o644, TIME), None)
                .unwrap();
            writer.write(&noise(400_000)).unwrap();
            drop(writer);
        });
    }
}
