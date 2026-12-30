//! Opening a PDF file, also one with a password.

use std::collections::{BTreeMap, HashSet};
use std::fs::File;
use std::io::Read;
use std::path::Path;
use std::sync::Arc;

use aes::cipher::generic_array::GenericArray;
use aes::cipher::{BlockDecrypt, KeyInit};
use aes::{Aes128, Aes256};
use lopdf::encryption::PasswordAlgorithm;
use lopdf::encryption::crypt_filters::{CryptFilter, Rc4CryptFilter};
use lopdf::xref::XrefEntry;
use lopdf::{Dictionary, Document, EncryptionState, Object, ObjectId, ObjectStream};
use md5::{Digest, Md5};

use crate::Problem;

/// A larger file would need several times as much memory, and the places in a new one would not fit
/// into the numbers that the library uses.
const LARGEST: u64 = 1 << 30;

/// The name of streams that contain other objects, and another one of the same length.
const PACKED: &[u8] = b"/ObjStm";
const HIDDEN: &[u8] = b"/ObjStX";
const LOCK: &[u8] = b"/Encrypt";
const HIDDEN_LOCK: &[u8] = b"/EncrypX";
const LENGTH: &[u8] = b"/Length";
const HIDDEN_LENGTH: &[u8] = b"/LengtX";

/// A PDF file whose pages can be taken.
#[derive(Debug)]
pub struct Pdf {
    pub(super) document: Document,
    pub(super) pages: Vec<ObjectId>,
    pub(super) name: String,
    is_locked: bool,
}

impl Pdf {
    /// Reads the whole file. Without a password, or with a wrong one, a file that needs it is
    /// [`Problem::Locked`] or [`Problem::WrongPassword`].
    pub fn open(path: &Path, password: &str) -> Result<Self, Problem> {
        let file = File::open(path).map_err(Problem::System)?;
        let length = file.metadata().map_err(Problem::System)?.len();
        if length > LARGEST {
            return Err(Problem::TooLarge);
        }
        let mut bytes = Vec::new();
        file.take(LARGEST)
            .read_to_end(&mut bytes)
            .map_err(Problem::System)?;
        // Some files have something else before their beginning, and all places are counted from there.
        let start = places_of(&bytes[..bytes.len().min(4096)], b"%PDF-").next();
        bytes.drain(..start.unwrap_or(0));
        let mut is_locked = hide_locks(&mut bytes);
        let (mut document, mut is_repaired) = load(&mut bytes)?;
        if is_locked && !document.trailer.has(&HIDDEN_LOCK[1..]) {
            // Only a text that speaks about locked files.
            show_locks(&mut bytes);
            is_locked = false;
            (document, is_repaired) = load(&mut bytes)?;
        }
        unlock(&mut document, &bytes, is_locked, password)?;
        let pages: Vec<ObjectId> = document.page_iter().collect();
        if pages.is_empty()
            || !is_complete(&document, &pages)
            || is_repaired && !has_everything(&document, &pages)
        {
            return Err(Problem::Broken);
        }
        Ok(Self {
            document,
            pages,
            name: path
                .file_stem()
                .map(|stem| stem.to_string_lossy().into_owned())
                .unwrap_or_default(),
            is_locked,
        })
    }

    /// How many pages there are. Never 0.
    pub fn page_count(&self) -> usize {
        self.pages.len()
    }

    /// Whether the file has a password, or does not want to be printed or changed. A new file has neither.
    pub fn is_locked(&self) -> bool {
        self.is_locked
    }

    /// An object, also behind a reference.
    pub(super) fn get<'a>(&'a self, object: &'a Object) -> Option<&'a Object> {
        self.document
            .dereference(object)
            .ok()
            .map(|(_, object)| object)
    }

    /// What a dictionary has under this name, also behind a reference.
    pub(super) fn entry<'a>(
        &'a self,
        of: &'a lopdf::Dictionary,
        name: &[u8],
    ) -> Option<&'a Object> {
        self.get(of.get(name).ok()?)
    }
}

/// Whether all pages are there. A file that was cut off would lose them without a word.
fn is_complete(document: &Document, pages: &[ObjectId]) -> bool {
    let count = document
        .catalog()
        .and_then(|catalog| document.get_dict_in_dict(catalog, b"Pages"))
        .and_then(|root| root.get(b"Count"))
        .and_then(|count| document.dereference(count)?.1.as_i64());
    let contents = pages.iter().all(|&page| {
        document
            .get_dictionary(page)
            .and_then(|page| page.get(b"Contents"))
            .map_or(true, |contents| is_there(document, contents))
    });
    contents && count.map_or(true, |count| count <= pages.len() as i64)
}

fn is_there(document: &Document, object: &Object) -> bool {
    match document.dereference(object) {
        Ok((_, Object::Array(parts))) => {
            parts.iter().all(|part| document.dereference(part).is_ok())
        }
        Ok(_) => true,
        Err(_) => false,
    }
}

/// Whether everything is there that the pages speak about, such as fonts and pictures. Some fine files speak about
/// things that never were there, so this is only asked if a file had to be repaired.
fn has_everything(document: &Document, pages: &[ObjectId]) -> bool {
    let mut open: Vec<&Object> = Vec::new();
    let mut known: HashSet<ObjectId> = pages.iter().copied().collect();
    for &page in pages {
        if let Ok(dict) = document.get_dictionary(page) {
            open.extend(entries(dict));
        }
    }
    while let Some(object) = open.pop() {
        match object {
            Object::Reference(id) if known.insert(*id) => match document.objects.get(id) {
                Some(object) => open.push(object),
                None => return false,
            },
            Object::Array(all) => open.extend(all),
            Object::Dictionary(dict) => open.extend(entries(dict)),
            Object::Stream(stream) => open.extend(entries(&stream.dict)),
            _ => {}
        }
    }
    true
}

/// What stands in a dictionary, but not the way back up to all other pages.
fn entries(dict: &Dictionary) -> Vec<&Object> {
    dict.iter()
        .filter(|(key, _)| key.as_slice() != b"Parent")
        .map(|(_, value)| value)
        .collect()
}

/// Every place where a word is.
fn places_of<'a>(bytes: &'a [u8], word: &'a [u8]) -> impl Iterator<Item = usize> + 'a {
    let mut from = 0;
    std::iter::from_fn(move || {
        let found = loop {
            let start = from + bytes[from..].iter().position(|&byte| byte == word[0])?;
            if bytes[start..].starts_with(word) {
                break start;
            }
            from = start + 1;
        };
        from = found + word.len();
        Some(found)
    })
}

/// Puts another word of the same length in place of one that ends there, so all places stay the same.
fn rename(bytes: &mut [u8], from: usize, to: usize, word: &[u8], new: &[u8]) -> bool {
    let places: Vec<usize> = places_of(&bytes[from..to], word)
        .map(|at| from + at)
        .filter(|at| {
            bytes
                .get(at + word.len())
                .is_some_and(|byte| byte.is_ascii_whitespace() || *byte == b'<')
        })
        .collect();
    for &at in &places {
        bytes[at..at + word.len()].copy_from_slice(new);
    }
    !places.is_empty()
}

/// The library reads a locked file only if its password is empty. So it gets one that does not look locked, and
/// whose packed objects, which cannot be unpacked yet, look like something else.
fn hide_locks(bytes: &mut [u8]) -> bool {
    let end = bytes.len();
    let is_locked = rename(bytes, 0, end, LOCK, HIDDEN_LOCK);
    if is_locked {
        let packed: Vec<usize> = places_of(bytes, PACKED).collect();
        for at in packed {
            bytes[at..at + PACKED.len()].copy_from_slice(HIDDEN);
        }
    }
    is_locked
}

fn show_locks(bytes: &mut [u8]) {
    let end = bytes.len();
    rename(bytes, 0, end, HIDDEN_LOCK, LOCK);
    let packed: Vec<usize> = places_of(bytes, HIDDEN).collect();
    for at in packed {
        bytes[at..at + PACKED.len()].copy_from_slice(PACKED);
    }
}

/// Reads all objects. Repairs what is often wrong: the list of the objects, and the lengths of streams.
/// Says, too, whether the list was a new one.
fn load(bytes: &mut Vec<u8>) -> Result<(Document, bool), Problem> {
    let mut is_repaired = false;
    let first = Document::load_mem(bytes).ok();
    let mut document = match first.filter(|document| document.page_iter().next().is_some()) {
        Some(document) => document,
        // The pages of a locked file may be in a pack.
        None if places_of(bytes, HIDDEN).next().is_some() && Document::load_mem(bytes).is_ok() => {
            Document::load_mem(bytes).map_err(|_| Problem::Broken)?
        }
        None => {
            is_repaired = true;
            add_list(bytes)?;
            Document::load_mem(bytes).map_err(|_| Problem::Broken)?
        }
    };
    // If the length of a stream is not true, the library takes it for a dictionary or leaves it out. Without a
    // length it only remembers where the stream is.
    let doubtful: Vec<usize> = document
        .reference_table
        .entries
        .iter()
        .filter_map(|(&number, entry)| match entry {
            XrefEntry::Normal { offset, generation } => {
                let is_fine = match document.objects.get(&(number, *generation)) {
                    Some(Object::Dictionary(dict)) => !dict.has(&LENGTH[1..]),
                    Some(_) => true,
                    None => false,
                };
                (!is_fine).then_some(*offset as usize)
            }
            _ => None,
        })
        .collect();
    let mut is_changed = false;
    for start in doubtful {
        let object = bytes.get(start..).unwrap_or_default();
        let end = places_of(object, b"stream").next().unwrap_or(object.len());
        if end < object.len() && places_of(&object[..end], b"endobj").next().is_none() {
            is_changed |= rename(bytes, start, start + end, LENGTH, HIDDEN_LENGTH);
        }
    }
    if is_changed {
        document = Document::load_mem(bytes).map_err(|_| Problem::Broken)?;
    }
    Ok((document, is_repaired))
}

/// Looks for all objects and writes a new list of them behind the file.
fn add_list(bytes: &mut Vec<u8>) -> Result<(), Problem> {
    let mut found: BTreeMap<u32, usize> = BTreeMap::new();
    for at in places_of(bytes, b" obj") {
        // "12 0 obj"
        let line = &bytes[at.saturating_sub(20)..at];
        let digits = |part: &[u8]| {
            part.iter()
                .rev()
                .take_while(|byte| byte.is_ascii_digit())
                .count()
        };
        let second = digits(line);
        let Some(rest) = line.len().checked_sub(second + 1).filter(|_| second > 0) else {
            continue;
        };
        let first = digits(&line[..rest]);
        let number = std::str::from_utf8(&line[rest - first..rest]).unwrap_or_default();
        if let (b' ', Ok(number)) = (line[rest], number.parse()) {
            // The last one is the newest.
            found.insert(number, at - line.len() + rest - first);
        }
    }
    let mut about = None;
    for at in places_of(bytes, b"/Root") {
        // The dictionary around it.
        let start = bytes[..at].windows(2).rposition(|two| two == b"<<");
        let end = bytes[at..].windows(2).position(|two| two == b">>");
        if let (Some(start), Some(end)) = (start, end) {
            about = Some(bytes[start..at + end + 2].to_vec());
        }
    }
    let mut about = match about {
        Some(about) => about,
        None => {
            let is_catalog = |start: usize| {
                let end = places_of(&bytes[start..], b"endobj").next().unwrap_or(0);
                let text = &bytes[start..start + end];
                places_of(text, b"/Catalog").next().is_some()
            };
            let (number, _) = found
                .iter()
                .find(|&(_, &start)| is_catalog(start))
                .ok_or(Problem::Broken)?;
            format!("<< /Root {number} 0 R >>").into_bytes()
        }
    };
    let end = about.len();
    rename(&mut about, 0, end, b"/Prev", b"/Prex");
    rename(&mut about, 0, end, b"/XRefStm", b"/XRefStx");
    rename(&mut about, 0, end, b"/Size", b"/Sizx");
    let size = found.keys().next_back().map_or(1, |last| last + 1);
    about.splice(..2, format!("<</Size {size}").into_bytes());
    let start = bytes.len() + 1;
    let mut list = format!("\nxref\n0 1\n{:010} 65535 f \n", 0).into_bytes();
    for (number, at) in found {
        list.extend_from_slice(format!("{number} 1\n{at:010} 00000 n \n").as_bytes());
    }
    list.extend_from_slice(b"trailer\n");
    list.extend_from_slice(&about);
    list.extend_from_slice(format!("\nstartxref\n{start}\n%%EOF\n").as_bytes());
    bytes.extend_from_slice(&list);
    Ok(())
}

/// What makes the contents of a locked file readable.
fn key(document: &mut Document, password: &str) -> Result<EncryptionState, Problem> {
    let lock = document
        .trailer
        .remove(&HIDDEN_LOCK[1..])
        .ok_or(Problem::Broken)?;
    let (_, how) = document.dereference(&lock).map_err(|_| Problem::Broken)?;
    let mut how = how.as_dict().map_err(|_| Problem::Broken)?.clone();
    // It is the only one that is not locked itself, and nobody needs it any more.
    if let Ok(id) = lock.as_reference() {
        document.objects.remove(&id);
    }
    // The library refuses a length of the key that says nothing new, and some programs write a wrong one.
    match how.get(b"V").and_then(Object::as_i64) {
        Ok(1) => drop(how.remove(b"Length")),
        Ok(4) => how.set("Length", 128),
        Ok(5) => how.set("Length", 256),
        _ => {}
    }
    // Only the library can turn a password into a key, and it does that together with a document.
    let mut small = Document::new();
    let id = small.add_object(how.clone());
    small.trailer.set(&LOCK[1..], id);
    if let Ok(own) = document.trailer.get(b"ID") {
        if let Ok((_, own)) = document.dereference(own) {
            small.trailer.set("ID", own.clone());
        }
    }
    let algorithm = PasswordAlgorithm::try_from(&small).map_err(|_| Problem::Broken)?;
    let plain = algorithm.sanitize_password(password).unwrap_or_default();
    // In the older ways the password of the owner only opens the other one, which opens the rest. The library
    // does not know that and would make nonsense of everything.
    let other = reading_password(&how, &plain);
    let is_right = if algorithm.authenticate_user_password(&small, &plain).is_ok() {
        Some(&plain)
    } else if let Some(other) = &other {
        let is_right = algorithm.authenticate_user_password(&small, other).is_ok();
        is_right.then_some(other)
    } else {
        let is_right = algorithm
            .authenticate_owner_password(&small, &plain)
            .is_ok();
        is_right.then_some(&plain)
    };
    match is_right {
        Some(password) => EncryptionState::decode(&small, password).map_err(|_| Problem::Broken),
        None if password.is_empty() => Err(Problem::Locked),
        None => Err(Problem::WrongPassword),
    }
}

/// The password for reading, if the given one is that of the owner. Only for the ways before AES with 256 bits.
fn reading_password(how: &Dictionary, password: &[u8]) -> Option<Vec<u8>> {
    const FILLING: [u8; 32] = [
        0x28, 0xBF, 0x4E, 0x5E, 0x4E, 0x75, 0x8A, 0x41, 0x64, 0x00, 0x4E, 0x56, 0xFF, 0xFA, 0x01,
        0x08, 0x2E, 0x2E, 0x00, 0xB6, 0xD0, 0x68, 0x3E, 0x80, 0x2F, 0x0C, 0xA9, 0xFE, 0x64, 0x53,
        0x69, 0x7A,
    ];
    let revision = how.get(b"R").and_then(Object::as_i64).ok()?;
    if !(2..=4).contains(&revision) {
        return None;
    }
    let filled = [password, &FILLING].concat();
    let mut key = Md5::digest(&filled[..32]);
    let mut length = 5;
    let mut rounds = 0;
    if revision > 2 {
        for _ in 0..50 {
            key = Md5::digest(key);
        }
        let bits = how.get(b"Length").and_then(Object::as_i64).unwrap_or(40);
        length = usize::try_from(bits / 8).ok()?.clamp(5, 16);
        rounds = 19;
    }
    let mut other = how.get(b"O").and_then(Object::as_str).ok()?.to_vec();
    for round in (0..=rounds).rev() {
        let key: Vec<u8> = key[..length].iter().map(|byte| byte ^ round).collect();
        other = Rc4CryptFilter.decrypt(&key, &other).ok()?;
    }
    Some(other)
}

/// Makes everything readable, and reads the streams whose length was not known before.
fn unlock(
    document: &mut Document,
    bytes: &[u8],
    is_locked: bool,
    password: &str,
) -> Result<(), Problem> {
    let late: Vec<(ObjectId, usize, Option<Object>)> = document
        .objects
        .iter()
        .filter_map(|(id, object)| {
            let stream = object.as_stream().ok()?;
            let start = stream
                .start_position
                .filter(|_| stream.content.is_empty())?;
            Some((*id, start, stream.dict.get(b"Length").ok().cloned()))
        })
        .collect();
    let state = if is_locked {
        let state = key(document, password)?;
        let ids: Vec<ObjectId> = document.objects.keys().copied().collect();
        let mut packs = Vec::new();
        for id in ids {
            let Some(object) = document.objects.get_mut(&id) else {
                continue;
            };
            open_object(&state, id, object);
            if let Object::Stream(stream) = object {
                if stream.dict.has_type(&HIDDEN[1..]) {
                    if let Ok(pack) = ObjectStream::new(stream) {
                        packs.extend(pack.objects);
                    }
                }
            }
        }
        for (id, object) in packs {
            document.objects.entry(id).or_insert(object);
        }
        Some(state)
    } else {
        None
    };
    for (id, start, length) in late {
        let length = length
            .and_then(|length| document.dereference(&length).ok()?.1.as_i64().ok())
            .and_then(|length| usize::try_from(length).ok());
        let contents = contents_at(bytes, start, length).to_vec();
        if let Some(object) = document.objects.get_mut(&id) {
            if let Object::Stream(stream) = object {
                stream.dict.remove(&HIDDEN_LENGTH[1..]);
                stream.set_content(contents);
            }
            if let Some(state) = &state {
                open_object(state, id, object);
            }
        }
    }
    Ok(())
}

/// Makes one object readable. What is damaged stays as it is; the rest of the document may be fine.
fn open_object(state: &EncryptionState, id: ObjectId, object: &mut Object) {
    match object {
        Object::Array(all) => {
            for one in all {
                open_object(state, id, one);
            }
        }
        Object::Dictionary(dict) => {
            for (_, one) in dict.iter_mut() {
                open_object(state, id, one);
            }
        }
        Object::String(text, _) => {
            // Some programs forget to lock a text.
            let way = way(state, state.default_string_filter());
            if let Some(open) = way.and_then(|way| open_bytes(&*way, state, id, text)) {
                *text = open;
            }
        }
        Object::Stream(stream) => {
            for (_, one) in stream.dict.iter_mut() {
                open_object(state, id, one);
            }
            let has_own_way = stream
                .filters()
                .is_ok_and(|filters| filters.contains(&b"Crypt".as_slice()));
            let is_open = stream.dict.has_type(b"XRef")
                || has_own_way
                || stream.dict.has_type(b"Metadata") && !state.encrypt_metadata();
            let way = way(state, state.default_stream_filter());
            if let Some(way) = way.filter(|_| !is_open) {
                if is_aes(&*way) {
                    let whole = stream.content.len() / BLOCK * BLOCK;
                    stream.content.truncate(whole);
                }
                if let Some(open) = open_bytes(&*way, state, id, &stream.content) {
                    stream.set_content(open);
                }
            }
        }
        _ => {}
    }
}

const BLOCK: usize = 16;

/// How texts or streams are locked, if they are.
fn way(state: &EncryptionState, name: &[u8]) -> Option<Arc<dyn CryptFilter>> {
    if state.version() < 4 {
        return Some(state.get_stream_filter());
    }
    state.crypt_filters().get(name).cloned()
}

fn is_aes(way: &dyn CryptFilter) -> bool {
    way.method().starts_with(b"AES")
}

fn open_bytes(
    way: &dyn CryptFilter,
    state: &EncryptionState,
    id: ObjectId,
    bytes: &[u8],
) -> Option<Vec<u8>> {
    let key = way.compute_key(state.file_encryption_key(), id).ok()?;
    if !is_aes(way) {
        return way.decrypt(&key, bytes).ok();
    }
    // The library gives up if the end is not filled up as it should be, which happens.
    if bytes.len() < BLOCK || bytes.len() % BLOCK != 0 {
        return None;
    }
    let mut open = match key.len() {
        16 => open_blocks(&Aes128::new_from_slice(&key).ok()?, bytes),
        32 => open_blocks(&Aes256::new_from_slice(&key).ok()?, bytes),
        _ => return None,
    };
    let filling = open.last().map_or(0, |&last| usize::from(last));
    if (1..=BLOCK).contains(&filling) && open.len() >= filling {
        let end = open.len() - filling;
        if open[end..].iter().all(|&byte| usize::from(byte) == filling) {
            open.truncate(end);
        }
    }
    Some(open)
}

/// Every block is mixed with the one before it; the first one is only there for that.
fn open_blocks(aes: &impl BlockDecrypt, bytes: &[u8]) -> Vec<u8> {
    let mut open = Vec::with_capacity(bytes.len());
    let blocks = bytes.chunks_exact(BLOCK);
    for (before, block) in blocks.clone().zip(blocks.skip(1)) {
        let mut out = GenericArray::clone_from_slice(block);
        aes.decrypt_block(&mut out);
        open.extend(out.iter().zip(before).map(|(one, other)| one ^ other));
    }
    open
}

/// The contents of a stream. If the length is not true, they go to the word that ends them.
fn contents_at(bytes: &[u8], start: usize, length: Option<usize>) -> &[u8] {
    let rest = bytes.get(start..).unwrap_or_default();
    let is_end = |rest: &[u8]| {
        let blank = rest.iter().take_while(|byte| byte.is_ascii_whitespace());
        rest[blank.count()..].starts_with(b"endstream")
    };
    if let Some(length) = length {
        if rest.get(length..).is_some_and(is_end) {
            return &rest[..length];
        }
    }
    let end = places_of(rest, b"endstream").next().unwrap_or(rest.len());
    let contents = &rest[..end];
    contents
        .strip_suffix(b"\r\n")
        .or_else(|| contents.strip_suffix(b"\n"))
        .or_else(|| contents.strip_suffix(b"\r"))
        .unwrap_or(contents)
}
