//! What is in a folder and everything below it: how much there is, what fills it, and what was changed last.
//! The same code counts how large each of many folders is.

use std::cmp::Reverse;
use std::collections::{HashMap, HashSet};
use std::ffi::{OsStr, OsString};
use std::fs::Metadata;
use std::io;
use std::os::unix::fs::MetadataExt;
use std::path::{Component, Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};
use std::thread::{self, JoinHandle};

use ignore::{DirEntry, WalkBuilder, WalkState};

use crate::disguised::Truths;
use crate::entry::Timestamp;
use crate::order::extension;
use crate::read::modified;

/// How many of the largest and of the latest files are kept.
const MOST_FILES: usize = 20;
/// After so many entries a thread hands over what it has counted.
const AT_ONCE: u64 = 512;

/// What a file is for, as far as its name tells.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
#[repr(u8)]
pub enum FileClass {
    /// Photos and drawings.
    Pictures = 0,
    /// Films.
    Video = 1,
    /// Music and speech.
    Audio = 2,
    /// Letters, tables, books.
    Documents = 3,
    /// Program text, and what belongs to it.
    Code = 4,
    /// Packed files and pictures of disks.
    Archives = 5,
    /// Finished programs and their libraries.
    Programs = 6,
    /// Everything else.
    Other = 7,
}

impl FileClass {
    /// How many there are.
    pub const COUNT: usize = 8;

    /// Goes by the ending of the name.
    pub fn of(name: &OsStr) -> Self {
        let name = name.to_string_lossy();
        let ending = extension(&name).to_ascii_lowercase();
        match ending.as_str() {
            "jpg" | "jpeg" | "png" | "gif" | "webp" | "avif" | "heic" | "heif" | "tif" | "tiff"
            | "bmp" | "svg" | "ico" | "icns" | "psd" | "xcf" | "kra" | "ai" | "eps" | "jxl"
            | "dng" | "cr2" | "cr3" | "nef" | "arw" | "raf" | "orf" | "rw2" | "exr" | "hdr" => {
                Self::Pictures
            }
            "mp4" | "mkv" | "mov" | "avi" | "webm" | "m4v" | "mpg" | "mpeg" | "wmv" | "flv"
            | "mts" | "m2ts" | "vob" | "ogv" | "3gp" => Self::Video,
            "mp3" | "flac" | "wav" | "ogg" | "opus" | "m4a" | "aac" | "wma" | "aiff" | "aif"
            | "alac" | "ape" | "mid" | "midi" | "m4b" => Self::Audio,
            "pdf" | "doc" | "docx" | "odt" | "rtf" | "txt" | "md" | "markdown" | "xls" | "xlsx"
            | "ods" | "csv" | "tsv" | "ppt" | "pptx" | "odp" | "epub" | "mobi" | "azw3" | "fb2"
            | "djvu" | "tex" | "pages" | "numbers" | "key" | "log" => Self::Documents,
            "rs" | "c" | "h" | "cc" | "cpp" | "cxx" | "hpp" | "hh" | "m" | "mm" | "swift"
            | "go" | "py" | "js" | "mjs" | "cjs" | "ts" | "tsx" | "jsx" | "vue" | "svelte"
            | "java" | "kt" | "scala" | "cs" | "fs" | "rb" | "php" | "pl" | "lua" | "sh"
            | "bash" | "zsh" | "fish" | "html" | "htm" | "css" | "scss" | "less" | "json"
            | "yaml" | "yml" | "toml" | "xml" | "sql" | "ipynb" | "zig" | "hs" | "ml" | "ex"
            | "exs" | "erl" | "clj" | "dart" | "r" | "jl" | "qml" | "cmake" | "map" => Self::Code,
            "zip" | "7z" | "rar" | "tar" | "gz" | "tgz" | "xz" | "txz" | "bz2" | "tbz" | "zst"
            | "tzst" | "lz4" | "lzma" | "br" | "cab" | "iso" | "img" | "dmg" | "qcow2" | "vdi"
            | "vmdk" => Self::Archives,
            "exe" | "dll" | "msi" | "so" | "dylib" | "a" | "o" | "lib" | "rlib" | "rmeta"
            | "wasm" | "class" | "jar" | "pyc" | "node" | "deb" | "rpm" | "apk" | "ipa"
            | "appimage" | "flatpak" | "snap" | "pkg" => Self::Programs,
            _ => Self::Other,
        }
    }
}

/// How much of something there is.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Sum {
    /// Files, links and the like, but not folders.
    pub files: u64,
    /// The sizes of the files.
    pub bytes: u64,
}

impl Sum {
    fn add(&mut self, other: Self) {
        self.files += other.files;
        self.bytes += other.bytes;
    }
}

/// Something that lies directly in the folder.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Part {
    /// Its name.
    pub name: OsString,
    /// Whether it is a folder. Then the sum is that of everything below it.
    pub is_folder: bool,
    /// How much it is.
    pub sum: Sum,
}

/// One of the largest or latest files.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct FileFact {
    /// The path from the folder.
    pub below: PathBuf,
    /// Its size.
    pub bytes: u64,
    /// When it was changed.
    pub modified: Timestamp,
}

/// What is known so far.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Summary {
    /// Whether it is still counting. Until then all numbers only grow.
    pub running: bool,
    /// All files.
    pub total: Sum,
    /// What the files take on the disk. Less than their size if they have holes, more if they are small.
    pub on_disk: u64,
    /// All folders below.
    pub folders: u64,
    /// Folders and files that could not be read, so there may be more.
    pub unreadable: u64,
    /// Folders inside that belong to another disk. What is in them is not counted.
    pub other_disks: u64,
    /// By [`FileClass`].
    pub classes: [Sum; FileClass::COUNT],
    /// Everything in the folder that is among the largest, beginning with the largest.
    pub parts: Vec<Part>,
    /// The largest files at any depth.
    pub largest: Vec<FileFact>,
    /// The files that were changed last, without hidden ones and those in hidden folders.
    pub latest: Vec<FileFact>,
}

/// Counts in the background until it is through or this value is dropped.
#[derive(Debug)]
pub struct Digest {
    shared: Arc<Shared>,
    worker: Option<JoinHandle<()>>,
}

#[derive(Debug)]
struct Shared {
    folder: PathBuf,
    /// If only some folders inside are counted: their paths from the folder, and their disks.
    chosen: Option<HashMap<PathBuf, u64>>,
    stop: AtomicBool,
    running: AtomicBool,
    unreadable: AtomicU64,
    other_disks: AtomicU64,
    counted: Mutex<Counted>,
    /// Files with several names that were counted already.
    several: Mutex<HashSet<(u64, u64)>>,
    truths: Truths,
}

#[derive(Debug, Default)]
struct Counted {
    total: Sum,
    on_disk: u64,
    folders: u64,
    classes: [Sum; FileClass::COUNT],
    /// Everything in a folder of the first level, or in one of those that were chosen, by its path.
    inside: HashMap<OsString, Sum>,
    /// Chosen folders that cannot be read, so nothing is known about them.
    closed: HashSet<OsString>,
    /// The largest files of the first level.
    beside: Vec<FileFact>,
    largest: Vec<FileFact>,
    latest: Vec<FileFact>,
}

fn by_size(file: &FileFact) -> Reverse<u64> {
    Reverse(file.bytes)
}

fn by_date(file: &FileFact) -> Reverse<Timestamp> {
    Reverse(file.modified)
}

/// Keeps the first ones of a list in this order. The new file is only described if it belongs to them.
fn keep<K: Ord>(
    list: &mut Vec<FileFact>,
    key: impl Fn(&FileFact) -> K,
    new_key: K,
    new: impl FnOnce() -> FileFact,
) {
    if list.len() >= MOST_FILES && list.last().is_some_and(|last| key(last) <= new_key) {
        return;
    }
    let place = list.partition_point(|file| key(file) <= new_key);
    list.insert(place, new());
    list.truncate(MOST_FILES);
}

impl Counted {
    fn add_to(&mut self, folder: &OsStr, sum: Sum) {
        match self.inside.get_mut(folder) {
            Some(inside) => inside.add(sum),
            None => {
                self.inside.insert(folder.to_owned(), sum);
            }
        }
    }

    /// One of the chosen folders may lie in another one.
    fn file_in(&mut self, chosen: &HashMap<PathBuf, u64>, below: &Path, sum: Sum) {
        self.total.add(sum);
        for folder in below.ancestors().skip(1) {
            if chosen.contains_key(folder) {
                self.add_to(folder.as_os_str(), sum);
            }
        }
    }

    fn file(&mut self, below: &Path, metadata: &Metadata, sum: Sum) {
        self.total.add(sum);
        self.on_disk += if sum.bytes == 0 && metadata.len() > 0 {
            0
        } else {
            metadata.blocks().saturating_mul(512)
        };
        let name = below.file_name().unwrap_or_default();
        self.classes[FileClass::of(name) as usize].add(sum);
        let fact = || FileFact {
            below: below.to_owned(),
            bytes: sum.bytes,
            modified: modified(metadata),
        };
        let mut way = below.components();
        match (way.next(), way.next()) {
            (Some(Component::Normal(first)), Some(_)) => self.add_to(first, sum),
            _ => keep(&mut self.beside, by_size, Reverse(sum.bytes), fact),
        }
        if !metadata.is_file() {
            return;
        }
        keep(&mut self.largest, by_size, Reverse(sum.bytes), fact);
        let is_hidden = |part: Component<'_>| part.as_os_str().as_encoded_bytes().starts_with(b".");
        if !below.components().any(is_hidden) {
            keep(&mut self.latest, by_date, Reverse(modified(metadata)), fact);
        }
    }

    fn folder(&mut self, below: &Path) {
        self.folders += 1;
        let mut way = below.components();
        if let (Some(first), None) = (way.next(), way.next()) {
            // An empty one is a part as well.
            self.add_to(first.as_os_str(), Sum::default());
        }
    }

    fn take_over(&mut self, other: &mut Self) {
        let other = std::mem::take(other);
        self.total.add(other.total);
        self.on_disk += other.on_disk;
        self.folders += other.folders;
        for (class, sum) in self.classes.iter_mut().zip(other.classes) {
            class.add(sum);
        }
        for (name, sum) in other.inside {
            self.inside.entry(name).or_default().add(sum);
        }
        self.closed.extend(other.closed);
        for file in other.beside {
            keep(&mut self.beside, by_size, by_size(&file), || file.clone());
        }
        for file in other.largest {
            keep(&mut self.largest, by_size, by_size(&file), || file.clone());
        }
        for file in other.latest {
            keep(&mut self.latest, by_date, by_date(&file), || file.clone());
        }
    }
}

/// What one thread has counted. It hands that over from time to time, and at its end.
struct Portion {
    shared: Arc<Shared>,
    counted: Counted,
    entries: u64,
}

impl Portion {
    fn hand_over(&mut self) {
        self.entries = 0;
        self.shared.counted().take_over(&mut self.counted);
    }
}

impl Drop for Portion {
    fn drop(&mut self) {
        self.hand_over();
    }
}

impl Shared {
    fn counted(&self) -> MutexGuard<'_, Counted> {
        self.counted.lock().unwrap_or_else(PoisonError::into_inner)
    }

    /// Whether a file was counted already under another of its names.
    fn is_known(&self, metadata: &Metadata) -> bool {
        if metadata.nlink() < 2 || metadata.is_dir() {
            return false;
        }
        let mut several = self.several.lock().unwrap_or_else(PoisonError::into_inner);
        !several.insert((metadata.dev(), metadata.ino()))
    }
}

impl Digest {
    /// Begins to count. Fails if the folder cannot be read.
    pub fn start(folder: &Path) -> io::Result<Self> {
        // A link to a folder is counted as that folder.
        let folder = std::fs::canonicalize(folder)?;
        std::fs::read_dir(&folder)?;
        let disk = std::fs::metadata(&folder)?.dev();
        Self::begin(folder, None, disk)
    }

    /// Begins to count how much is in some of the folders inside, which [`Digest::sum_of`] then tells. They
    /// are paths from the folder. Links are left out. Folders that belong to another disk are only counted
    /// if `other_disks` says so.
    pub fn start_of(folder: &Path, inside: &[PathBuf], other_disks: bool) -> io::Result<Self> {
        let folder = std::fs::canonicalize(folder)?;
        let disk = std::fs::metadata(&folder)?.dev();
        let mut chosen = HashMap::new();
        let truths = Truths::default();
        for path in inside {
            let Ok(metadata) = std::fs::symlink_metadata(folder.join(path)) else {
                continue;
            };
            let is_wanted = metadata.is_dir() && (other_disks || metadata.dev() == disk);
            if is_wanted && truths.is_folder(&folder.join(path)) {
                chosen.insert(path.clone(), metadata.dev());
            }
        }
        Self::begin(folder, Some(chosen), disk)
    }

    fn begin(
        folder: PathBuf,
        chosen: Option<HashMap<PathBuf, u64>>,
        disk: u64,
    ) -> io::Result<Self> {
        let shared = Arc::new(Shared {
            folder,
            chosen,
            stop: AtomicBool::new(false),
            running: AtomicBool::new(true),
            unreadable: AtomicU64::new(0),
            other_disks: AtomicU64::new(0),
            counted: Mutex::default(),
            several: Mutex::default(),
            truths: Truths::default(),
        });
        let worker = thread::Builder::new().name("digest".to_owned()).spawn({
            let shared = shared.clone();
            move || {
                count(&shared, disk);
                shared.running.store(false, Ordering::Release);
            }
        })?;
        Ok(Self {
            shared,
            worker: Some(worker),
        })
    }

    /// The folder, without links on the way to it.
    pub fn folder(&self) -> &Path {
        &self.shared.folder
    }

    /// Ends the counting. What is known so far stays.
    pub fn stop(&self) {
        self.shared.stop.store(true, Ordering::Relaxed);
    }

    /// What is known so far, with at most `parts` parts.
    pub fn summary(&self, parts: usize) -> Summary {
        // Asked first: what is counted afterwards is then only shown a little earlier.
        let running = self.shared.running.load(Ordering::Acquire);
        let counted = self.shared.counted();
        let folders = counted.inside.iter().map(|(name, &sum)| Part {
            name: name.clone(),
            is_folder: true,
            sum,
        });
        let files = counted.beside.iter().map(|file| Part {
            name: file.below.clone().into_os_string(),
            is_folder: false,
            sum: Sum {
                files: 1,
                bytes: file.bytes,
            },
        });
        let mut all: Vec<Part> = folders.chain(files).collect();
        all.sort_by(|a, b| {
            let size = b.sum.bytes.cmp(&a.sum.bytes);
            size.then_with(|| a.name.cmp(&b.name))
        });
        all.truncate(parts);
        Summary {
            running,
            total: counted.total,
            on_disk: counted.on_disk,
            folders: counted.folders,
            unreadable: self.shared.unreadable.load(Ordering::Relaxed),
            other_disks: self.shared.other_disks.load(Ordering::Relaxed),
            classes: counted.classes,
            parts: all,
            largest: counted.largest.clone(),
            latest: counted.latest.clone(),
        }
    }

    /// How much is in one of the folders that lie directly in this one, or in one of those that were chosen.
    pub fn sum_of(&self, folder: &OsStr) -> Option<Sum> {
        let counted = self.shared.counted();
        if counted.closed.contains(folder) {
            return None;
        }
        counted.inside.get(folder).copied()
    }
}

impl Drop for Digest {
    fn drop(&mut self) {
        self.stop();
        // A disk that does not answer must not hold up the window, so nobody waits for the thread.
        drop(self.worker.take());
    }
}

fn count(shared: &Arc<Shared>, disk: u64) {
    let mut starts = vec![shared.folder.clone()];
    if let Some(chosen) = &shared.chosen {
        // What lies in another chosen folder is counted on the way through that one.
        let is_inside = |path: &Path| path.ancestors().skip(1).any(|it| chosen.contains_key(it));
        starts = (chosen.keys())
            .filter(|path| !is_inside(path))
            .map(|path| shared.folder.join(path))
            .collect();
    }
    let Some((first, others)) = starts.split_first() else {
        return;
    };
    let mut walk = WalkBuilder::new(first);
    for other in others {
        walk.add(other);
    }
    walk.standard_filters(false).follow_links(false).threads(
        thread::available_parallelism()
            .map_or(1, usize::from)
            .min(8),
    );
    walk.build_parallel().run(|| {
        let mut portion = Portion {
            shared: shared.clone(),
            counted: Counted::default(),
            entries: 0,
        };
        Box::new(move |item| {
            let shared = portion.shared.clone();
            if shared.stop.load(Ordering::Relaxed) {
                return WalkState::Quit;
            }
            let (item, metadata) = match item.and_then(|item| Ok((item.metadata()?, item))) {
                Ok((metadata, item)) => (item, metadata),
                Err(error) => {
                    // Something that was deleted in the meantime is no trouble.
                    let is_gone =
                        error.io_error().map(io::Error::kind) == Some(io::ErrorKind::NotFound);
                    if !is_gone {
                        shared.unreadable.fetch_add(1, Ordering::Relaxed);
                        let path =
                            path_of(&error).and_then(|it| it.strip_prefix(&shared.folder).ok());
                        let chosen = shared.chosen.as_ref();
                        if let Some(path) = path
                            .filter(|&path| chosen.is_some_and(|chosen| chosen.contains_key(path)))
                        {
                            portion.counted.closed.insert(path.as_os_str().to_owned());
                        }
                    }
                    return WalkState::Continue;
                }
            };
            let state = visit(&shared, &mut portion.counted, &item, &metadata, disk);
            portion.entries += 1;
            // The first level at once, so that there is something to see.
            if portion.entries >= AT_ONCE || item.depth() < 2 {
                portion.hand_over();
            }
            state
        })
    });
}

fn visit(
    shared: &Shared,
    counted: &mut Counted,
    item: &DirEntry,
    metadata: &Metadata,
    disk: u64,
) -> WalkState {
    let Ok(below) = item.path().strip_prefix(&shared.folder) else {
        return WalkState::Continue;
    };
    if let Some(chosen) = &shared.chosen {
        if metadata.is_dir() && chosen.contains_key(below) {
            // An empty one has a size as well.
            counted.add_to(below.as_os_str(), Sum::default());
        }
    }
    if item.depth() == 0 {
        return WalkState::Continue;
    }
    if metadata.is_dir() && !shared.truths.is_folder(item.path()) {
        // In truth this is a link, or nobody knows.
        let link = Sum { files: 1, bytes: 0 };
        match &shared.chosen {
            Some(chosen) => counted.file_in(chosen, below, link),
            None => counted.total.add(link),
        }
        return WalkState::Skip;
    }
    if metadata.is_dir() {
        let start = below.ancestors().nth(item.depth());
        let chosen = shared.chosen.as_ref().zip(start);
        let disk = chosen.map_or(disk, |(chosen, start)| {
            chosen.get(start).copied().unwrap_or(disk)
        });
        counted.folder(below);
        if metadata.dev() != disk && !is_same_for_people(&shared.folder, metadata.dev()) {
            shared.other_disks.fetch_add(1, Ordering::Relaxed);
            return WalkState::Skip;
        }
        return WalkState::Continue;
    }
    // Every name is a file, but its contents are there only once.
    let bytes = match metadata.is_file() && !shared.is_known(metadata) {
        true => metadata.len(),
        false => 0,
    };
    let sum = Sum { files: 1, bytes };
    match &shared.chosen {
        Some(chosen) => counted.file_in(chosen, below, sum),
        None => counted.file(below, metadata, sum),
    }
    WalkState::Continue
}

fn path_of(error: &ignore::Error) -> Option<&Path> {
    match error {
        ignore::Error::WithPath { path, .. } => Some(path),
        ignore::Error::WithDepth { err, .. } | ignore::Error::WithLineNumber { err, .. } => {
            path_of(err)
        }
        _ => None,
    }
}

/// The files of people are on a volume of their own, but the system shows it and its own one as one disk.
fn is_same_for_people(folder: &Path, disk: u64) -> bool {
    cfg!(target_os = "macos")
        && folder == Path::new("/")
        && std::fs::metadata("/System/Volumes/Data").is_ok_and(|data| data.dev() == disk)
}
