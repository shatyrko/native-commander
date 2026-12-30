//! Looking for files in a folder and everything below it, by name, by contents and by what is known about
//! them. What is found becomes a [`Listing`] whose names are paths below the folder, so a pane shows it
//! and works with it like with any folder.

use std::collections::{BTreeSet, HashMap, HashSet};
use std::ffi::{OsStr, OsString};
use std::io;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};
use std::thread::{self, JoinHandle};

use grep_regex::{RegexMatcher, RegexMatcherBuilder};
use grep_searcher::{BinaryDetection, MmapChoice, Searcher, SearcherBuilder, Sink, SinkMatch};
use ignore::{DirEntry, WalkBuilder, WalkState};

use crate::archive::{self, Index, State};
use crate::disguised::Truths;
use crate::entry::{Entry, Kind, LineFound};
use crate::listing::Listing;
use crate::names::fold;
use crate::order::extension;
use crate::pattern::Pattern;
use crate::read::{describe, kind_of};

/// Nobody reads more, and each of them takes memory.
const MOST_FOUND: usize = 500_000;
/// Lines that are counted in one file.
const MOST_LINES: u64 = 1_000;
/// Bytes of one line in an archive. A small archive can hold a file that would fill the memory.
const LONGEST_LINE: usize = 64 << 20;
/// Letters that are kept of the first line, and how many of them stand before the match.
const LINE_LENGTH: usize = 240;
const LINE_BEFORE: usize = 60;

/// What to look for. [`Query::default`] finds everything in the folder and below it, except hidden files.
#[derive(Clone, Debug)]
pub struct Query {
    /// Words that all have to be in the path, and at least one of them in the name; or a pattern such as
    /// `*.jpg; *.png | draft*`. Nothing means every name.
    pub name: String,
    /// Text in the file. With it only files are found.
    pub contents: String,
    /// `name` and `contents` are regular expressions, and the one for the name is for the whole path.
    pub regex: bool,
    /// Large and small letters are different.
    pub case_sensitive: bool,
    /// Which kinds to find.
    pub kinds: Kinds,
    /// Whether to look into the folders below.
    pub deep: bool,
    /// Also files and folders whose name starts with a dot.
    pub hidden: bool,
    /// Also what git is told to ignore.
    pub ignored: bool,
    /// Also what is in archives. In a folder of an archive this makes no difference.
    pub archives: bool,
    /// Smallest and largest size in bytes. A folder has no size and is not found with either of them.
    pub min_size: Option<u64>,
    /// See `min_size`.
    pub max_size: Option<u64>,
    /// Changed at this second since 1970 or later.
    pub changed_after: Option<i64>,
    /// Changed before this second.
    pub changed_before: Option<i64>,
    /// Endings without the dot, such as `pdf` and `tar.gz`. An empty list takes all.
    pub extensions: Vec<String>,
}

/// Which kinds of entries a search finds.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
#[repr(u8)]
pub enum Kinds {
    /// Files, folders and everything else.
    #[default]
    All = 0,
    /// Everything except folders.
    Files = 1,
    /// Only folders.
    Folders = 2,
}

impl Default for Query {
    fn default() -> Self {
        Self {
            name: String::new(),
            contents: String::new(),
            regex: false,
            case_sensitive: false,
            kinds: Kinds::All,
            deep: true,
            hidden: false,
            ignored: true,
            archives: false,
            min_size: None,
            max_size: None,
            changed_after: None,
            changed_before: None,
            extensions: Vec::new(),
        }
    }
}

/// How far a search is.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Progress {
    /// Whether it is still looking.
    pub running: bool,
    /// Entries that were looked at, of any kind.
    pub looked_at: u64,
    /// How many have been found.
    pub found: u64,
    /// Folders, files and archives that could not be read, so something may be missing.
    pub unreadable: u64,
    /// There was more than is kept.
    pub cut_off: bool,
    /// Grows whenever [`Search::listing`] would give another list.
    pub version: u64,
}

/// A search that runs in the background until it is through or this value is dropped.
#[derive(Debug)]
pub struct Search {
    shared: Arc<Shared>,
    worker: Option<JoinHandle<()>>,
}

#[derive(Debug)]
struct Shared {
    folder: PathBuf,
    stop: AtomicBool,
    running: AtomicBool,
    looked_at: AtomicU64,
    unreadable: AtomicU64,
    cut_off: AtomicBool,
    version: AtomicU64,
    found: Mutex<Vec<Found>>,
    truths: Truths,
}

#[derive(Debug)]
struct Found {
    entry: Entry,
    /// `false` after it was moved or deleted. It is kept, because an undo may bring it back.
    there: bool,
    /// The archive in which it lies.
    packed: Option<Arc<Packed>>,
}

/// An archive in which something was found.
#[derive(Debug)]
struct Packed {
    path: PathBuf,
    /// How it was then. As long as it is the same, so is everything in it.
    state: State,
}

impl Shared {
    fn found(&self) -> MutexGuard<'_, Vec<Found>> {
        // A panic in another thread leaves the list as it was after some entry, which is still a list.
        self.found.lock().unwrap_or_else(PoisonError::into_inner)
    }

    fn is_stopped(&self) -> bool {
        self.stop.load(Ordering::Relaxed)
    }

    fn miss(&self, count: u64) {
        self.unreadable.fetch_add(count, Ordering::Relaxed);
    }

    fn add(&self, entry: Entry, packed: Option<Arc<Packed>>) {
        let mut found = self.found();
        if found.len() < MOST_FOUND {
            found.push(Found {
                entry,
                there: true,
                packed,
            });
            self.version.fetch_add(1, Ordering::Release);
        } else {
            self.cut_off.store(true, Ordering::Relaxed);
            self.stop.store(true, Ordering::Relaxed);
        }
    }
}

impl Search {
    /// Starts to look. It fails only for a wrong regular expression, with a sentence for the person.
    pub fn start(folder: &Path, query: &Query) -> io::Result<Self> {
        let tests = Arc::new(Tests::new(query)?);
        let shared = Arc::new(Shared {
            folder: folder.to_owned(),
            stop: AtomicBool::new(false),
            running: AtomicBool::new(true),
            looked_at: AtomicU64::new(0),
            unreadable: AtomicU64::new(0),
            cut_off: AtomicBool::new(false),
            version: AtomicU64::new(0),
            found: Mutex::new(Vec::new()),
            truths: Truths::default(),
        });
        let walk = walk_for(folder, query);
        let of_worker = Arc::clone(&shared);
        let worker = thread::Builder::new()
            .name("search".into())
            .spawn(move || {
                // Also after a panic nobody may wait for the end forever.
                struct AtEnd(Arc<Shared>);
                impl Drop for AtEnd {
                    fn drop(&mut self) {
                        self.0.running.store(false, Ordering::Release);
                    }
                }
                let at_end = AtEnd(of_worker);
                let shared = &at_end.0;
                match archive::split(&shared.folder) {
                    // The folder itself is in an archive.
                    Some((archive, inside)) => {
                        let below = Path::new("");
                        let place = Place {
                            archive,
                            inside,
                            below,
                        };
                        look_into(&place, &tests, tests.contents.as_ref(), shared);
                    }
                    None => look(&walk, &tests, shared),
                }
            })?;
        Ok(Self {
            shared,
            worker: Some(worker),
        })
    }

    /// The folder in which it looks.
    pub fn folder(&self) -> &Path {
        &self.shared.folder
    }

    /// How far it is.
    pub fn progress(&self) -> Progress {
        let shared = &self.shared;
        // First of all, or the last ones that are found would be missed.
        let running = shared.running.load(Ordering::Acquire);
        Progress {
            running,
            version: shared.version.load(Ordering::Acquire),
            looked_at: shared.looked_at.load(Ordering::Relaxed),
            found: shared.found().iter().filter(|found| found.there).count() as u64,
            unreadable: shared.unreadable.load(Ordering::Relaxed),
            cut_off: shared.cut_off.load(Ordering::Relaxed),
        }
    }

    /// Ends the search. What was found stays.
    pub fn stop(&self) {
        self.shared.stop.store(true, Ordering::Relaxed);
    }

    /// Everything that was found until now, in name order. With many files this takes a moment, so it
    /// belongs on a background thread.
    pub fn listing(&self) -> Listing {
        let entries = (self.shared.found().iter())
            .filter(|found| found.there)
            .map(|found| found.entry.clone())
            .collect();
        Listing::from_entries(entries)
    }

    /// Looks at everything that was found once more, after something was done with files: what is gone
    /// leaves the list, and what an undo has brought back returns. It reads the disk.
    pub fn look_again(&self) {
        let known: Vec<_> = (self.shared.found().iter())
            .map(|found| (found.entry.name().to_owned(), found.packed.clone()))
            .collect();
        let folder = &self.shared.folder;
        let mut archives = HashMap::new();
        let now: Vec<Now> = (known.into_iter())
            .map(|(name, packed)| match packed {
                None => describe(folder, name, || Kind::Other)
                    .map_or(Now::Gone, |entry| Now::There(entry, None)),
                Some(packed) => (archives.entry(Arc::as_ptr(&packed)))
                    .or_insert_with(|| Again::look(&packed))
                    .describe(folder, name),
            })
            .collect();
        let mut changed = false;
        for (found, now) in self.shared.found().iter_mut().zip(now) {
            let line = found.entry.line.take();
            let before = (found.there, found.entry.size, found.entry.modified);
            found.there = !matches!(now, Now::Gone);
            if let Now::There(entry, packed) = now {
                found.entry = entry;
                found.packed = packed;
            }
            found.entry.line = line;
            changed |= before != (found.there, found.entry.size, found.entry.modified);
        }
        if changed {
            self.shared.version.fetch_add(1, Ordering::Release);
        }
    }

    /// Something that was found has another name now. Both are paths below the folder. The old one is
    /// kept like something that is gone, so an undo brings it back.
    pub fn renamed(&self, old: &Path, new: &Path) {
        let folder = &self.shared.folder;
        let (old_path, new_path) = (folder.join(old), folder.join(new));
        let mut archives: HashMap<*const Packed, Arc<Packed>> = HashMap::new();
        let mut found = self.shared.found();
        let mut added = Vec::new();
        for one in found.iter_mut().filter(|one| one.there) {
            // Also what lies in a folder that was renamed.
            let Some(path) = with_other_start(Path::new(one.entry.name()), old, new) else {
                continue;
            };
            let packed = one.packed.as_ref().map(|packed| {
                let path = with_other_start(&packed.path, &old_path, &new_path);
                let moved = || {
                    Arc::new(Packed {
                        path: path.unwrap_or_else(|| packed.path.clone()),
                        state: packed.state.clone(),
                    })
                };
                Arc::clone(archives.entry(Arc::as_ptr(packed)).or_insert_with(moved))
            });
            one.there = false;
            added.push(Found {
                entry: one.entry.renamed(path.into_os_string()),
                there: true,
                packed,
            });
        }
        if added.is_empty() {
            return;
        }
        let names: HashSet<&OsStr> = added.iter().map(|one| one.entry.name()).collect();
        found.retain(|one| !names.contains(one.entry.name()));
        drop(names);
        found.append(&mut added);
        drop(found);
        self.shared.version.fetch_add(1, Ordering::Release);
    }
}

impl Drop for Search {
    fn drop(&mut self) {
        self.stop();
        // Not waited for: a dead network folder could hold it for minutes. It ends by itself.
        drop(self.worker.take());
    }
}

/// The path after `old`, which it begins with, has become `new`.
fn with_other_start(path: &Path, old: &Path, new: &Path) -> Option<PathBuf> {
    let rest = path.strip_prefix(old).ok()?;
    Some(match rest.as_os_str().is_empty() {
        true => new.to_owned(),
        false => new.join(rest),
    })
}

/// What has become of something that was found.
enum Now {
    Gone,
    /// It lies in an archive that nobody has changed.
    Same,
    There(Entry, Option<Arc<Packed>>),
}

/// What has become of an archive.
enum Again {
    Gone,
    Same,
    Changed(Arc<Index>, Arc<Packed>),
}

impl Again {
    fn look(packed: &Packed) -> Self {
        match archive::state(&packed.path) {
            None => Self::Gone,
            Some(state) if state == packed.state => Self::Same,
            Some(_) => match archive::index_once(&packed.path, &mut |_| true) {
                Err(_) => Self::Gone,
                Ok(index) => {
                    let packed = Packed {
                        path: packed.path.clone(),
                        state: index.state(),
                    };
                    Self::Changed(index, Arc::new(packed))
                }
            },
        }
    }

    fn describe(&self, folder: &Path, name: OsString) -> Now {
        match self {
            Self::Gone => Now::Gone,
            Self::Same => Now::Same,
            Self::Changed(index, packed) => {
                let path = folder.join(&name);
                let inside = path.strip_prefix(&packed.path).ok();
                match inside.and_then(|inside| index.find(inside)) {
                    Some(id) => Now::There(index.describe(id, name), Some(Arc::clone(packed))),
                    None => Now::Gone,
                }
            }
        }
    }
}

/// Folders of the system that are no files on a disk, or the same disk once more.
#[cfg(target_os = "macos")]
const NOT_REAL: [&str; 3] = ["/dev", "/System/Volumes", "/private/var/vm"];
#[cfg(not(target_os = "macos"))]
const NOT_REAL: [&str; 4] = ["/proc", "/sys", "/dev", "/run"];

fn walk_for(folder: &Path, query: &Query) -> WalkBuilder {
    let mut walk = WalkBuilder::new(folder);
    walk.standard_filters(false)
        .hidden(!query.hidden)
        .follow_links(false)
        .max_depth((!query.deep).then_some(1))
        .threads(
            thread::available_parallelism()
                .map_or(1, usize::from)
                .min(8),
        );
    if !query.ignored {
        walk.parents(true)
            .git_ignore(true)
            .git_global(true)
            .git_exclude(true);
    }
    // Whoever looks in such a folder itself wants to see it.
    let left_out: Vec<PathBuf> = (NOT_REAL.iter())
        .map(PathBuf::from)
        .filter(|path| !folder.starts_with(path))
        .collect();
    walk.filter_entry(move |entry| !left_out.iter().any(|path| path == entry.path()));
    walk
}

fn look(walk: &WalkBuilder, tests: &Arc<Tests>, shared: &Arc<Shared>) {
    walk.build_parallel().run(|| {
        let mut searcher = searcher(None);
        let matcher = tests.contents.clone();
        Box::new(move |item| {
            if shared.is_stopped() {
                return WalkState::Quit;
            }
            match item {
                Ok(item) if item.depth() == 0 => {}
                Ok(item) => {
                    let is_folder = item.file_type().is_some_and(|kind| kind.is_dir());
                    let is_closed = is_folder && !shared.truths.is_folder(item.path());
                    shared.looked_at.fetch_add(1, Ordering::Relaxed);
                    if let Some(entry) = test(&item, tests, matcher.as_ref(), &mut searcher, shared)
                    {
                        shared.add(entry, None);
                    }
                    if tests.archives && is_archive(&item) {
                        if let Ok(below) = item.path().strip_prefix(&shared.folder) {
                            let archive = item.path().to_owned();
                            let inside = PathBuf::new();
                            let place = Place {
                                archive,
                                inside,
                                below,
                            };
                            look_into(&place, tests, matcher.as_ref(), shared);
                        }
                    }
                    if is_closed {
                        return WalkState::Skip;
                    }
                }
                Err(_) => shared.miss(1),
            }
            WalkState::Continue
        })
    });
}

/// Whether to look into it too.
fn is_archive(item: &DirEntry) -> bool {
    let name = item.file_name();
    item.file_type().is_some_and(|kind| kind.is_file())
        && archive::is_archive_name(name)
        && !archive::is_later_part(name)
        && !is_in_the_cloud(item)
}

/// A folder in an archive, or the archive itself.
struct Place<'a> {
    archive: PathBuf,
    /// Its path in the archive.
    inside: PathBuf,
    /// Its path as the names in the list begin.
    below: &'a Path,
}

/// Does with an archive what [`look`] does with a folder.
fn look_into(place: &Place<'_>, tests: &Tests, contents: Option<&RegexMatcher>, shared: &Shared) {
    let go_on: &mut archive::GoOn<'_> = &mut |_| !shared.is_stopped();
    let index = archive::index_once(&place.archive, go_on);
    let Some((index, start)) = index.ok().and_then(|index| {
        let start = index.folder(&place.inside)?;
        Some((index, start))
    }) else {
        shared.miss(u64::from(!shared.is_stopped()));
        return;
    };
    let packed = Arc::new(Packed {
        path: place.archive.clone(),
        state: index.state(),
    });
    // By the number of the entry that has the contents. Several names can stand for the same.
    let mut to_read: HashMap<u32, Vec<Entry>> = HashMap::new();
    let mut open = vec![(start, place.below.to_owned())];
    while let Some((folder, way)) = open.pop() {
        for &id in index.children(folder) {
            if shared.is_stopped() {
                return;
            }
            let node = index.node(id);
            if !tests.hidden && node.name.as_encoded_bytes().starts_with(b".") {
                continue;
            }
            shared.looked_at.fetch_add(1, Ordering::Relaxed);
            let path = way.join(&node.name);
            if tests.fits_kind(node.kind) && tests.fits_name(&path) {
                let entry = index.describe(id, path.clone().into_os_string());
                if tests.fits_details(&entry) {
                    match (contents, node.entry) {
                        (None, _) => shared.add(entry, Some(Arc::clone(&packed))),
                        (Some(_), Some(number)) => to_read.entry(number).or_default().push(entry),
                        (Some(_), None) => {}
                    }
                }
            }
            if node.kind == Kind::Folder && tests.deep {
                open.push((id, path));
            }
        }
    }
    let (Some(matcher), false) = (contents, to_read.is_empty()) else {
        return;
    };
    let mut searcher = searcher(Some(LONGEST_LINE));
    let wanted: BTreeSet<u32> = to_read.keys().copied().collect();
    let read = archive::read_files(&index, &wanted, go_on, &mut |number, from| {
        let mut lines = Lines::new(matcher);
        let result = searcher.search_reader(matcher, from, &mut lines);
        if let Some(line) = lines.found() {
            for mut entry in to_read.remove(&number).unwrap_or_default() {
                entry.line = Some(Box::new(line.clone()));
                shared.add(entry, Some(Arc::clone(&packed)));
            }
        }
        result
    });
    if !shared.is_stopped() {
        shared.miss(read.unwrap_or(1));
    }
}

/// `longest`: more memory than this is not taken for one line.
fn searcher(longest: Option<usize>) -> Searcher {
    SearcherBuilder::new()
        .heap_limit(longest)
        .line_number(true)
        // A program or a picture is not searched, but text in UTF-16 is.
        .binary_detection(BinaryDetection::quit(0))
        // A mapped file that somebody makes shorter meanwhile would end the program.
        .memory_map(MmapChoice::never())
        .build()
}

fn test(
    item: &DirEntry,
    tests: &Tests,
    contents: Option<&RegexMatcher>,
    searcher: &mut Searcher,
    shared: &Shared,
) -> Option<Entry> {
    // The cheap questions first: the name is known, the size has to be asked for, the text to be read.
    let below = item.path().strip_prefix(&shared.folder).ok()?;
    let kind = item.file_type().map_or(Kind::Other, kind_of);
    if !tests.fits_kind(kind) || !tests.fits_name(below) {
        return None;
    }
    let mut entry = describe(&shared.folder, below.as_os_str().to_owned(), || kind)?;
    if !tests.fits_details(&entry) {
        return None;
    }
    if let Some(matcher) = contents {
        if is_in_the_cloud(item) {
            return None;
        }
        let mut lines = Lines::new(matcher);
        let read = searcher.search_path(matcher, item.path(), &mut lines);
        shared.miss(u64::from(read.is_err()));
        entry.line = Some(Box::new(lines.found()?));
    }
    Some(entry)
}

/// Whether the contents would have to be downloaded first. Nobody asked for that.
#[cfg(target_os = "macos")]
fn is_in_the_cloud(item: &DirEntry) -> bool {
    use std::os::macos::fs::MetadataExt;
    const SF_DATALESS: u32 = 0x4000_0000;
    (item.metadata()).is_ok_and(|metadata| metadata.st_flags() & SF_DATALESS != 0)
}

#[cfg(not(target_os = "macos"))]
fn is_in_the_cloud(_: &DirEntry) -> bool {
    false
}

/// The query, ready to be asked many times.
#[derive(Debug)]
struct Tests {
    name: NameTest,
    contents: Option<RegexMatcher>,
    kinds: Kinds,
    deep: bool,
    hidden: bool,
    archives: bool,
    case_sensitive: bool,
    min_size: Option<u64>,
    max_size: Option<u64>,
    changed_after: Option<i64>,
    changed_before: Option<i64>,
    /// Each with its dot.
    extensions: Vec<String>,
}

#[derive(Debug)]
enum NameTest {
    Any,
    Words(Vec<String>),
    Pattern(Pattern),
    Regex(RegexMatcher),
}

impl Tests {
    fn new(query: &Query) -> io::Result<Self> {
        let name = query.name.trim();
        let name = if name.is_empty() {
            NameTest::Any
        } else if query.regex {
            NameTest::Regex(matcher(name, query, false)?)
        } else if name.contains(['*', '?', ';', '|']) {
            NameTest::Pattern(Pattern::new(name))
        } else {
            let words = name.split_whitespace();
            NameTest::Words(match query.case_sensitive {
                true => words.map(str::to_owned).collect(),
                false => words.map(fold).collect(),
            })
        };
        let contents = match query.contents.is_empty() {
            true => None,
            false => Some(matcher(&query.contents, query, true)?),
        };
        let extensions = (query.extensions.iter())
            .map(|text| fold(text.trim().trim_start_matches(['*', '.'])))
            .filter(|text| !text.is_empty())
            .map(|text| format!(".{text}"))
            .collect();
        Ok(Self {
            name,
            contents,
            kinds: query.kinds,
            deep: query.deep,
            hidden: query.hidden,
            // What is in an archive lies below this folder.
            archives: query.archives && query.deep,
            case_sensitive: query.case_sensitive,
            min_size: query.min_size,
            max_size: query.max_size,
            changed_after: query.changed_after,
            changed_before: query.changed_before,
            extensions,
        })
    }

    fn fits_kind(&self, kind: Kind) -> bool {
        match self.kinds {
            _ if self.contents.is_some() => kind == Kind::File,
            Kinds::All => true,
            Kinds::Files => kind != Kind::Folder,
            Kinds::Folders => kind == Kind::Folder,
        }
    }

    fn fits_name(&self, below: &Path) -> bool {
        if matches!(self.name, NameTest::Any) && self.extensions.is_empty() {
            return true;
        }
        let path = below.to_string_lossy();
        let folded = fold(&path);
        let name_of = |path: &str| path.rfind('/').map_or(0, |slash| slash + 1);
        let folded_name = &folded[name_of(&folded)..];
        if !self.extensions.is_empty() {
            let has = |ending: &String| {
                folded_name.len() > ending.len() && folded_name.ends_with(ending.as_str())
            };
            // A dot at the beginning starts no ending.
            if extension(folded_name).is_empty() || !self.extensions.iter().any(has) {
                return false;
            }
        }
        match &self.name {
            NameTest::Any => true,
            NameTest::Pattern(pattern) => pattern.matches(folded_name),
            NameTest::Regex(regex) => finds(regex, path.as_bytes()),
            NameTest::Words(words) => {
                let (path, name) = match self.case_sensitive {
                    true => (&*path, &path[name_of(&path)..]),
                    false => (&*folded, folded_name),
                };
                words.iter().all(|word| path.contains(word.as_str()))
                    && words.iter().any(|word| {
                        // "docs/read" names a part of the way too.
                        let last = &word[name_of(word)..];
                        !last.is_empty() && name.contains(last)
                    })
            }
        }
    }

    fn fits_details(&self, entry: &Entry) -> bool {
        if self.min_size.is_some() || self.max_size.is_some() {
            let Some(size) = entry.size else {
                return false;
            };
            if self.min_size.is_some_and(|min| size < min)
                || self.max_size.is_some_and(|max| size > max)
            {
                return false;
            }
        }
        if self.changed_after.is_some() || self.changed_before.is_some() {
            let Some(changed) = entry.modified else {
                return false;
            };
            if self
                .changed_after
                .is_some_and(|after| changed.seconds < after)
                || (self.changed_before).is_some_and(|before| changed.seconds >= before)
            {
                return false;
            }
        }
        true
    }
}

fn finds(regex: &RegexMatcher, text: &[u8]) -> bool {
    use grep_matcher::Matcher;
    regex.is_match(text).unwrap_or(false)
}

fn matcher(text: &str, query: &Query, lines: bool) -> io::Result<RegexMatcher> {
    let mut builder = RegexMatcherBuilder::new();
    builder
        .case_insensitive(!query.case_sensitive)
        .fixed_strings(!query.regex);
    if lines {
        // Then a file is searched as a whole, and only the lines around a match are taken apart.
        builder.line_terminator(Some(b'\n'));
    }
    builder.build(text).map_err(|error| {
        // The last line says what is wrong; the ones before draw arrows for a terminal.
        let text = error.to_string();
        let reason = text.lines().last().unwrap_or_default().trim();
        let reason = reason.strip_prefix("error: ").unwrap_or(reason);
        io::Error::new(
            io::ErrorKind::InvalidInput,
            format!("This is not a regular expression: {reason}"),
        )
    })
}

/// Counts the lines of a file that fit, and keeps the first one.
struct Lines<'a> {
    matcher: &'a RegexMatcher,
    first: Option<LineFound>,
    count: u64,
}

impl<'a> Lines<'a> {
    fn new(matcher: &'a RegexMatcher) -> Self {
        Self {
            matcher,
            first: None,
            count: 0,
        }
    }

    fn found(self) -> Option<LineFound> {
        let count = self.count;
        self.first.map(|first| LineFound { count, ..first })
    }
}

impl Sink for Lines<'_> {
    type Error = io::Error;

    fn matched(&mut self, _: &Searcher, found: &SinkMatch<'_>) -> io::Result<bool> {
        self.count += 1;
        if self.first.is_none() {
            self.first = Some(LineFound {
                number: found.line_number().unwrap_or(0),
                text: around(self.matcher, found.bytes()),
                count: 0,
            });
        }
        Ok(self.count < MOST_LINES)
    }
}

/// The part of a line around the match. A line of a program that was packed can have a million letters.
fn around(matcher: &RegexMatcher, line: &[u8]) -> Box<str> {
    use grep_matcher::Matcher;
    let start = match matcher.find(line) {
        Ok(Some(place)) => place.start(),
        _ => 0,
    };
    // Cut in bytes with room to spare, then in letters.
    let from = start.saturating_sub(LINE_BEFORE * 4);
    let to = line.len().min(start + LINE_LENGTH * 4);
    let before = String::from_utf8_lossy(&line[from..start]);
    let after = String::from_utf8_lossy(&line[start..to]);
    let skipped = before.chars().count().saturating_sub(LINE_BEFORE);
    let mut text: String = match from > 0 || skipped > 0 {
        true => "…".to_owned(),
        false => String::new(),
    };
    text.extend(before.chars().skip(skipped));
    text.extend(after.chars().take(LINE_LENGTH));
    let text: String = (text.trim().chars())
        .map(|letter| if letter.is_control() { ' ' } else { letter })
        .collect();
    text.into_boxed_str()
}
