//! A smaller file with the same pages. Letters, lines, links and forms stay as they are; pictures get only as many dots
//! as their place on the paper needs, and what is there twice is kept once.

use std::collections::hash_map::DefaultHasher;
use std::collections::{HashMap, HashSet};
use std::hash::{Hash, Hasher};
use std::io::Write;
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::{Mutex, PoisonError, mpsc};
use std::thread;
use std::time::Duration;

use flate2::Compression;
use flate2::write::ZlibEncoder;
use lopdf::{Document, Object, ObjectId, Stream};

use super::build::everything;
use super::dots;
use super::open::Pdf;
use super::placed::{self, Placed, Spot};
use super::write::write;
use crate::Problem;

/// How often somebody is asked whether to go on.
const PAUSE: Duration = Duration::from_millis(25);
/// So many pictures are worked on at the same time.
const AT_ONCE: usize = 6;
/// Pictures with more dots than this come one after the other, because of the memory.
const HUGE: usize = 30_000_000;
/// Things that are equal can contain things that were equal, and so on.
const ROUNDS: usize = 6;
/// What only the program needs that made the file, and small pictures of pages.
const PRIVATE: [&[u8]; 2] = [b"PieceInfo", b"Thumb"];

/// How fine the pictures are afterwards.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Fineness {
    /// Dots for each inch of paper.
    pub dots: u16,
    /// From 1 to 100, for photographs.
    pub quality: u8,
}

/// A file that was made smaller.
#[derive(Clone, Debug)]
pub struct Shrunk {
    /// The contents of the new file. They can also be longer than the old ones, if there was nothing to gain.
    pub bytes: Vec<u8>,
    /// So many pictures have changed.
    pub pictures: usize,
    /// Where the largest of them is, for somebody who wants to compare.
    pub example: Option<Spot>,
}

/// Makes a file smaller. The new one has no password. `go_on` is asked often; if it says no, this ends with
/// [`Problem::Stopped`].
pub fn shrink(
    pdf: &Pdf,
    fineness: Fineness,
    go_on: &mut dyn FnMut() -> bool,
) -> Result<Shrunk, Problem> {
    let mut document = everything(pdf, go_on)?;
    for object in document.objects.values_mut() {
        let dict = match object {
            Object::Dictionary(dict) => dict,
            Object::Stream(stream) => &mut stream.dict,
            _ => continue,
        };
        for key in PRIVATE {
            dict.remove(key);
        }
    }
    let pages: Vec<ObjectId> = document.page_iter().collect();
    let places = placed::find(&document, &pages, go_on);
    if !go_on() {
        return Err(Problem::Stopped);
    }
    let places = with_masks(&document, places.unwrap_or_default());
    let changed = smaller_pictures(&document, &places, fineness, go_on)?;
    let area = |id: &ObjectId| {
        let spot = places[id].spot;
        spot.width * spot.height
    };
    let example = changed
        .iter()
        .map(|(id, _)| id)
        .max_by(|one, two| area(one).total_cmp(&area(two)))
        .map(|id| places[id].spot);
    let pictures = changed.len();
    for (id, stream) in changed {
        document.objects.insert(id, stream.into());
    }
    pack_loose(&mut document);
    for _ in 0..ROUNDS {
        if !go_on() {
            return Err(Problem::Stopped);
        }
        if !keep_once(&mut document) {
            break;
        }
    }
    drop_unused(&mut document);
    let bytes = write(&document);
    // Better no file than one that cannot be read.
    let check = Document::load_mem(&bytes).map_err(|_| Problem::Broken)?;
    if check.page_iter().count() != pages.len() {
        return Err(Problem::Broken);
    }
    Ok(Shrunk {
        bytes,
        pictures,
        example,
    })
}

/// A mask is as large as its picture.
fn with_masks(
    document: &Document,
    mut places: HashMap<ObjectId, Placed>,
) -> HashMap<ObjectId, Placed> {
    let masks: Vec<(ObjectId, Placed)> = places
        .iter()
        .filter_map(|(id, placed)| {
            let dict = &document.get_object(*id).ok()?.as_stream().ok()?.dict;
            Some((dict.get(b"SMask").ok()?.as_reference().ok()?, *placed))
        })
        .collect();
    for (id, placed) in masks {
        let known = places.entry(id).or_insert(placed);
        known.width = known.width.max(placed.width);
        known.height = known.height.max(placed.height);
    }
    places
}

/// The new pictures that are worth it. The work is done on several threads.
fn smaller_pictures(
    document: &Document,
    places: &HashMap<ObjectId, Placed>,
    fineness: Fineness,
    go_on: &mut dyn FnMut() -> bool,
) -> Result<Vec<(ObjectId, Stream)>, Problem> {
    let ids: Vec<ObjectId> = places.keys().copied().collect();
    let (next, stops, huge) = (AtomicUsize::new(0), AtomicBool::new(false), Mutex::new(()));
    let work = |done: mpsc::Sender<(ObjectId, Stream)>| {
        while let Some(id) = ids.get(next.fetch_add(1, Ordering::Relaxed)) {
            if stops.load(Ordering::Relaxed) {
                return;
            }
            let Ok(Object::Stream(stream)) = document.get_object(*id) else {
                continue;
            };
            let _alone = (dots::count(&stream.dict) > HUGE)
                .then(|| huge.lock().unwrap_or_else(PoisonError::into_inner));
            let placed = places[id];
            let make = || {
                dots::smaller(
                    document,
                    stream,
                    placed.width / 72.0,
                    placed.height / 72.0,
                    f32::from(fineness.dots),
                    fineness.quality.clamp(1, 100),
                )
            };
            // A picture that is too strange for the libraries stays as it is.
            if let Ok(Some(new)) = catch_unwind(AssertUnwindSafe(make)) {
                let _ = done.send((*id, new));
            }
        }
    };
    let threads = thread::available_parallelism()
        .map_or(2, usize::from)
        .min(AT_ONCE)
        .min(ids.len());
    let mut found = Vec::new();
    thread::scope(|scope| {
        let (done, results) = mpsc::channel();
        for _ in 0..threads {
            let done = done.clone();
            scope.spawn(|| work(done));
        }
        drop(done);
        loop {
            match results.recv_timeout(PAUSE) {
                Ok(one) => found.push(one),
                Err(mpsc::RecvTimeoutError::Timeout) => {}
                Err(mpsc::RecvTimeoutError::Disconnected) => break,
            }
            if !go_on() {
                stops.store(true, Ordering::Relaxed);
            }
        }
    });
    if stops.into_inner() {
        return Err(Problem::Stopped);
    }
    Ok(found)
}

/// Packs what is not packed, or packed in an old way.
fn pack_loose(document: &mut Document) {
    let ids: Vec<ObjectId> = document.objects.keys().copied().collect();
    for id in ids {
        let Ok(Object::Stream(stream)) = document.get_object(id) else {
            continue;
        };
        // Other programs look for this text without reading the file.
        if stream.dict.get(b"Type").and_then(Object::as_name).ok() == Some(b"Metadata") {
            continue;
        }
        let by = dots::filters(document, &stream.dict);
        if !by.is_empty()
            && !by
                .iter()
                .any(|one| one == b"LZWDecode" || one == b"ASCII85Decode")
        {
            continue;
        }
        let Some(plain) = dots::unpacked(document, stream, &by) else {
            continue;
        };
        let is_jpeg = by.last().is_some_and(|last| last == b"DCTDecode");
        let bytes = if is_jpeg {
            plain
        } else {
            let mut packer = ZlibEncoder::new(Vec::new(), Compression::best());
            // Writing into the memory does not fail.
            let _ = packer.write_all(&plain);
            packer.finish().unwrap_or_default()
        };
        if bytes.is_empty() || bytes.len() >= stream.content.len() {
            continue;
        }
        let mut dict = stream.dict.clone();
        dict.remove(b"DecodeParms");
        dict.set("Filter", if is_jpeg { "DCTDecode" } else { "FlateDecode" });
        dict.set("Length", bytes.len() as i64);
        document.objects.insert(id, Stream::new(dict, bytes).into());
    }
}

/// Whether nobody can tell this object from another one with the same contents. This is not so with pages, notes and
/// layers.
fn is_only_contents(object: &Object) -> bool {
    match object {
        Object::Stream(stream) => {
            !stream.dict.has(b"StructParent") && !stream.dict.has(b"StructParents")
        }
        Object::Dictionary(dict) => matches!(
            dict.get(b"Type").and_then(Object::as_name),
            Ok(b"Font" | b"FontDescriptor" | b"ExtGState")
        ),
        Object::Array(all) => {
            all.len() > 8
                && all
                    .iter()
                    .all(|one| matches!(one, Object::Integer(_) | Object::Real(_)))
        }
        _ => false,
    }
}

fn hash_of(object: &Object) -> u64 {
    let mut hasher = DefaultHasher::new();
    match object {
        Object::Stream(stream) => {
            stream.dict.len().hash(&mut hasher);
            stream.content.hash(&mut hasher);
        }
        other => format!("{other:?}").hash(&mut hasher),
    }
    hasher.finish()
}

fn is_same(one: &Object, two: &Object) -> bool {
    match (one, two) {
        (Object::Stream(one), Object::Stream(two)) => {
            one.content == two.content && one.dict == two.dict
        }
        _ => one == two,
    }
}

/// Keeps one of several equal things. `false` if there were none.
fn keep_once(document: &mut Document) -> bool {
    let mut known: HashMap<u64, Vec<ObjectId>> = HashMap::new();
    let mut other: HashMap<ObjectId, ObjectId> = HashMap::new();
    for (&id, object) in document
        .objects
        .iter()
        .filter(|(_, object)| is_only_contents(object))
    {
        let same = known.entry(hash_of(object)).or_default();
        match same
            .iter()
            .find(|first| is_same(&document.objects[*first], object))
        {
            Some(first) => {
                other.insert(id, *first);
            }
            None => same.push(id),
        }
    }
    if other.is_empty() {
        return false;
    }
    for id in other.keys() {
        document.objects.remove(id);
    }
    for object in document.objects.values_mut() {
        point_elsewhere(object, &other);
    }
    true
}

fn point_elsewhere(object: &mut Object, other: &HashMap<ObjectId, ObjectId>) {
    match object {
        Object::Reference(id) => {
            if let Some(new) = other.get(id) {
                *id = *new;
            }
        }
        Object::Array(all) => all.iter_mut().for_each(|one| point_elsewhere(one, other)),
        Object::Dictionary(dict) => dict
            .iter_mut()
            .for_each(|(_, one)| point_elsewhere(one, other)),
        Object::Stream(stream) => stream
            .dict
            .iter_mut()
            .for_each(|(_, one)| point_elsewhere(one, other)),
        _ => {}
    }
}

/// Removes what nothing leads to any more.
fn drop_unused(document: &mut Document) {
    fn collect(object: &Object, into: &mut Vec<ObjectId>) {
        match object {
            Object::Reference(id) => into.push(*id),
            Object::Array(all) => all.iter().for_each(|one| collect(one, into)),
            Object::Dictionary(dict) => dict.iter().for_each(|(_, one)| collect(one, into)),
            Object::Stream(stream) => stream.dict.iter().for_each(|(_, one)| collect(one, into)),
            _ => {}
        }
    }
    let mut todo = Vec::new();
    for (_, value) in document.trailer.iter() {
        collect(value, &mut todo);
    }
    let mut used: HashSet<ObjectId> = HashSet::new();
    while let Some(id) = todo.pop() {
        if used.insert(id) {
            if let Some(object) = document.objects.get(&id) {
                collect(object, &mut todo);
            }
        }
    }
    document.objects.retain(|id, _| used.contains(id));
}
