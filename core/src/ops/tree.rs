//! Everything inside the sources, read once and then only looked at.
//!
//! The nodes lie in one list in the order in which a person would open them: a folder, then all it
//! contains. So everything inside a folder is one piece of the list, and skipping a folder is one
//! addition. Reading the list backwards gives the contents before their folder.

use std::collections::{HashMap, HashSet};
use std::ffi::{OsStr, OsString};
use std::os::fd::OwnedFd;
use std::os::unix::ffi::OsStrExt;
use std::path::{Path, PathBuf};
use std::rc::Rc;
use std::sync::Arc;
use std::vec;

use rustix::fs::{Dir, SeekFrom, seek};
use rustix::io::Errno;

use super::sys::{self, Info, Item, Result};
use crate::archive::{self, Index, Trouble};
use crate::disguised::Truth;
use crate::entry::{Kind, Timestamp};
use crate::names::fold;
use crate::pattern::Pattern;

/// The parent of the items that a person selected.
pub const OUTSIDE: u32 = u32::MAX;

/// The number of the disk for everything in an archive. No real disk has it.
const IN_ARCHIVE: u64 = u64::MAX;

/// One file, link or folder.
#[derive(Clone, Debug)]
pub struct Node {
    name_at: usize,
    name_length: u16,
    pub kind: Kind,
    /// Why it or its contents cannot be read, or 0.
    trouble: i32,
    /// The folder it is in, or [`OUTSIDE`].
    pub parent: u32,
    /// Everything from the node itself to here, without `end`, is inside it.
    pub end: u32,
    /// Bytes; of a folder: of everything in it.
    pub size: u64,
    /// The same without the holes of sparse files.
    pub stored: u64,
    /// 1 for everything that is not a folder; of a folder: how many of those are in it.
    pub files: u64,
    /// Folders, including itself.
    pub folders: u64,
    pub modified: Timestamp,
    pub device: u64,
    pub inode: u64,
}

impl Node {
    pub fn is_folder(&self) -> bool {
        self.kind == Kind::Folder
    }

    pub fn trouble(&self) -> Option<Errno> {
        (self.trouble != 0).then(|| Errno::from_raw_os_error(self.trouble))
    }

    pub fn id(&self) -> (u64, u64) {
        (self.device, self.inode)
    }

    pub fn item(&self) -> Item {
        Item {
            inode: self.inode,
            size: self.size,
            modified: self.modified,
        }
    }
}

/// The sources with everything inside them.
#[derive(Debug, Default)]
pub struct Tree {
    nodes: Vec<Node>,
    names: Vec<u8>,
    /// The folders in which the sources are, one for each source.
    outside: Vec<PathBuf>,
    /// The nodes of the sources, in the same order.
    tops: Vec<u32>,
    /// By source: the archive it is in, if it is in one.
    packed: Vec<Option<std::result::Result<Arc<Index>, Trouble>>>,
    /// How many files and folders are not here, because nobody wants them.
    left_out: u64,
    /// The folders in which they are.
    gaps: Vec<u32>,
    /// Links that their file system shows as something else, with the text in them.
    disguised: HashMap<u32, OsString>,
}

/// How much was found so far.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Found {
    pub files: u64,
    pub folders: u64,
    pub bytes: u64,
    /// Without what is in them, because nobody has looked.
    pub left_out: u64,
}

/// What to look at.
#[derive(Clone, Copy, Debug)]
pub struct Look<'a> {
    pub depth: Depth,
    /// A source that is an archive stands for what is in it.
    pub unpack: bool,
    /// Names inside the sources that are left out.
    pub without: Option<&'a Pattern>,
}

/// How deep to look.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Depth {
    /// Everything.
    All,
    /// Everything except what is on another disk that is attached inside a folder.
    OneDisk,
    /// Only the sources themselves. Enough to rename them.
    Sources,
}

impl Look<'_> {
    fn leaves_out(&self, name: &OsStr) -> bool {
        let folded = |name: &OsStr| fold(&name.to_string_lossy());
        self.without
            .is_some_and(|pattern| pattern.matches(&folded(name)))
    }
}

/// A folder that is being read.
struct Level {
    node: u32,
    /// `None` if it was closed to save open files.
    folder: Option<Rc<OwnedFd>>,
    left: vec::IntoIter<OsString>,
    truth: Truth,
}

/// More open folders than this are closed and opened again when they are needed.
const OPEN_FOLDERS: usize = 32;

/// How many entries pass between two questions whether to go on.
const PATIENCE: usize = 256;

impl Tree {
    /// Reads the sources. `go_on` hears how much was found and ends the reading by returning `false`;
    /// then there is no tree.
    ///
    /// Something that cannot be read is no error here: the node says what is wrong with it.
    pub fn read(
        sources: &[PathBuf],
        depth: Depth,
        go_on: &mut dyn FnMut(Found) -> bool,
    ) -> Option<Self> {
        let look = Look {
            depth,
            unpack: false,
            without: None,
        };
        Self::read_with(sources, look, go_on)
    }

    /// The same with more to choose.
    pub fn read_with(
        sources: &[PathBuf],
        look: Look<'_>,
        go_on: &mut dyn FnMut(Found) -> bool,
    ) -> Option<Self> {
        let Look { depth, unpack, .. } = look;
        let mut tree = Self::default();
        let mut found = Found::default();
        // Usually all sources are in one folder.
        let mut last: Option<(&Path, Result<OwnedFd>, Truth)> = None;
        for source in sources {
            let (outside, name) = split(source)?;
            let node = tree.next();
            tree.outside.push(outside.to_owned());
            tree.tops.push(node);
            let (folder, truth) = match &mut last {
                Some((path, folder, truth)) if *path == outside => (&*folder, &*truth),
                last => {
                    let folder = sys::open_folder(outside);
                    let truth = match &folder {
                        // Whoever only renames does not have to know.
                        Ok(folder) if depth != Depth::Sources => Truth::of(folder),
                        _ => Truth::Plain,
                    };
                    let (_, folder, truth) = last.insert((outside, folder, truth));
                    (&*folder, &*truth)
                }
            };
            if unpack || matches!(folder, Err(Errno::NOTDIR)) {
                if let Some((archive, inside)) = archive::split(source) {
                    let index = archive::index(&archive, &mut |_| go_on(found));
                    if matches!(index, Err(Trouble::Stopped)) {
                        return None;
                    }
                    if !tree.add_packed(name, index, &inside, look, &mut found, go_on) {
                        return None;
                    }
                    continue;
                }
            }
            tree.packed.push(None);
            let folder = match folder {
                Ok(folder) => folder,
                Err(error) => {
                    tree.add(OUTSIDE, name, Err(*error), None);
                    continue;
                }
            };
            let info = sys::info_at(folder, name);
            tree.add_true(OUTSIDE, name, info, folder, truth);
            if depth == Depth::Sources {
                // Without a look inside, a folder counts as one thing.
                tree.nodes[node as usize].files = 1;
            }
            if depth != Depth::Sources && !tree.read_inside(node, folder, look, &mut found, go_on) {
                return None;
            }
        }
        go_on(tree.total()).then_some(tree)
    }

    /// Reads one thing in an open folder with everything in it.
    pub fn read_here(folder: &OwnedFd, name: &OsStr) -> Self {
        let mut tree = Self::default();
        tree.outside.push(PathBuf::new());
        tree.tops.push(0);
        tree.packed.push(None);
        tree.add_true(
            OUTSIDE,
            name,
            sys::info_at(folder, name),
            folder,
            &Truth::of(folder),
        );
        let look = Look {
            depth: Depth::OneDisk,
            unpack: false,
            without: None,
        };
        tree.read_inside(0, folder, look, &mut Found::default(), &mut |_| true);
        tree
    }

    /// Adds a source that is in an archive, with everything in it. `false` if `go_on` said no.
    fn add_packed(
        &mut self,
        name: &OsStr,
        index: std::result::Result<Arc<Index>, Trouble>,
        inside: &Path,
        look: Look<'_>,
        found: &mut Found,
        go_on: &mut dyn FnMut(Found) -> bool,
    ) -> bool {
        let id = index.as_ref().ok().map(|index| index.find(inside));
        let (index, id) = match (index, id) {
            (Ok(index), Some(Some(id))) => (index, id),
            (other, _) => {
                let error = if other.is_ok() {
                    Errno::NOENT
                } else {
                    Errno::IO
                };
                self.add(OUTSIDE, name, Err(error), None);
                self.packed.push(Some(other));
                return true;
            }
        };
        self.packed.push(Some(Ok(index.clone())));
        let top = self.add_from(&index, OUTSIDE, name, id);
        if look.depth == Depth::Sources {
            self.nodes[top as usize].files = 1;
            return true;
        }
        self.count(top, found);
        let mut levels = vec![(top, index.children(id).iter())];
        let mut seen = 0_usize;
        while let Some((parent, left)) = levels.last_mut() {
            let parent = *parent;
            let Some(&id) = left.next() else {
                levels.pop();
                if self.node(parent).is_folder() {
                    self.close(parent);
                }
                continue;
            };
            seen += 1;
            if seen % PATIENCE == 0 && !go_on(*found) {
                return false;
            }
            if look.leaves_out(&index.node(id).name) {
                self.left_out += 1;
                found.left_out += 1;
                continue;
            }
            let node = self.add_from(&index, parent, &index.node(id).name, id);
            self.count(node, found);
            if self.node(node).is_folder() {
                levels.push((node, index.children(id).iter()));
            }
        }
        true
    }

    fn add_from(&mut self, index: &Index, parent: u32, name: &OsStr, id: u32) -> u32 {
        let packed = index.node(id);
        let info = info_of_packed(index, id);
        // Permissions are not asked for, because the archive itself could be read.
        let node = self.add(parent, name, Ok(info), None);
        if packed.kind == Kind::File && packed.entry.is_none() {
            self.nodes[node as usize].trouble = Errno::NOENT.raw_os_error();
        }
        node
    }

    fn read_inside(
        &mut self,
        top: u32,
        outside: &OwnedFd,
        look: Look<'_>,
        found: &mut Found,
        go_on: &mut dyn FnMut(Found) -> bool,
    ) -> bool {
        self.count(top, found);
        let mut levels = Vec::new();
        if self.node(top).is_folder() && self.node(top).trouble().is_none() {
            levels.extend(self.enter(top, outside, look, found));
        }
        let mut seen = 0_usize;
        while let Some(level) = levels.last_mut() {
            seen += 1;
            if seen % PATIENCE == 0 && !go_on(*found) {
                return false;
            }
            let parent = level.node;
            let Some(name) = level.left.next() else {
                levels.pop();
                self.close(parent);
                continue;
            };
            let folder = match &level.folder {
                Some(folder) => folder.clone(),
                None => match self.open_again(parent, outside) {
                    Ok(folder) => {
                        let folder = Rc::new(folder);
                        level.folder = Some(folder.clone());
                        folder
                    }
                    Err(error) => {
                        self.nodes[parent as usize].trouble = error.raw_os_error();
                        levels.pop();
                        self.close(parent);
                        continue;
                    }
                },
            };
            let info = match sys::info_at(&*folder, &name) {
                // Somebody deleted it after its name had been read.
                Err(Errno::NOENT) => continue,
                info => info,
            };
            let truth = std::mem::replace(&mut level.truth, Truth::Plain);
            let node = self.add_true(parent, &name, info, &folder, &truth);
            level.truth = truth;
            self.count(node, found);
            if self.node(node).is_folder() && self.node(node).trouble().is_none() {
                levels.extend(self.enter(node, &folder, look, found));
                if let Some(far) = levels.len().checked_sub(OPEN_FOLDERS + 1) {
                    levels[far].folder = None;
                }
            }
        }
        true
    }

    fn count(&self, node: u32, found: &mut Found) {
        let node = self.node(node);
        if node.is_folder() {
            found.folders += 1;
        } else {
            found.files += 1;
            found.bytes += node.size;
        }
    }

    /// Reads the names in a folder. The nodes come later, one by one, each followed by its contents.
    fn enter(
        &mut self,
        node: u32,
        outside: &OwnedFd,
        look: Look<'_>,
        found: &mut Found,
    ) -> Option<Level> {
        let opened = sys::open_folder_at(outside, self.name(node));
        let names = opened.and_then(|folder| {
            // The folder may be another one than a moment ago.
            if sys::info_of(&folder)?.id() != self.node(node).id() {
                return Err(Errno::NOENT);
            }
            if look.depth == Depth::OneDisk && sys::is_attached(&folder) {
                return Err(Errno::BUSY);
            }
            Ok((names_in(&folder)?, folder))
        });
        match names {
            Ok((mut names, folder)) => {
                let all = names.len();
                names.retain(|name| !look.leaves_out(name));
                let gone = (all - names.len()) as u64;
                self.left_out += gone;
                found.left_out += gone;
                if gone > 0 {
                    self.gaps.push(node);
                }
                Some(Level {
                    node,
                    truth: Truth::of(&folder),
                    folder: Some(Rc::new(folder)),
                    left: names.into_iter(),
                })
            }
            Err(error) => {
                self.nodes[node as usize].trouble = error.raw_os_error();
                None
            }
        }
    }

    fn open_again(&self, node: u32, outside: &OwnedFd) -> Result<OwnedFd> {
        let mut way = vec![node];
        let mut above = self.node(node).parent;
        while above != OUTSIDE {
            way.push(above);
            above = self.node(above).parent;
        }
        let mut open: Option<OwnedFd> = None;
        for node in way.into_iter().rev() {
            let folder = sys::open_folder_at(open.as_ref().unwrap_or(outside), self.name(node))?;
            open = Some(folder);
        }
        open.ok_or(Errno::NOENT)
    }

    fn next(&self) -> u32 {
        // A tree of four billion files would need more memory than any computer that runs this has.
        u32::try_from(self.nodes.len())
            .ok()
            .filter(|&next| next < OUTSIDE)
            .expect("fewer than four billion files")
    }

    /// Adds something of which the file system may hide that it is a link.
    fn add_true(
        &mut self,
        parent: u32,
        name: &OsStr,
        mut info: Result<Info>,
        folder: &OwnedFd,
        truth: &Truth,
    ) -> u32 {
        let link = truth.link(name);
        if let (Ok(info), Some(_)) = (&mut info, link) {
            info.kind = Kind::Symlink;
        }
        let node = self.add(parent, name, info, Some(folder));
        if let Some(link) = link {
            self.disguised.insert(node, link.to_owned());
        } else if matches!(truth, Truth::Unknown) && self.node(node).is_folder() {
            self.nodes[node as usize].trouble = Errno::OPNOTSUPP.raw_os_error();
        }
        node
    }

    fn add(
        &mut self,
        parent: u32,
        name: &OsStr,
        info: Result<Info>,
        folder: Option<&OwnedFd>,
    ) -> u32 {
        let index = self.next();
        let mut node = Node {
            name_at: self.names.len(),
            name_length: u16::try_from(name.len()).unwrap_or(0),
            kind: Kind::Other,
            trouble: 0,
            parent,
            end: index + 1,
            size: 0,
            stored: 0,
            files: 1,
            folders: 0,
            modified: Timestamp {
                seconds: 0,
                nanos: 0,
            },
            device: 0,
            inode: 0,
        };
        match info {
            Err(error) => node.trouble = error.raw_os_error(),
            Ok(info) => {
                node.kind = info.kind;
                node.modified = info.item.modified;
                (node.device, node.inode) = info.id();
                match info.kind {
                    Kind::Folder => (node.files, node.folders) = (0, 1),
                    Kind::File => {
                        node.size = info.item.size;
                        node.stored = info.item.size;
                        if let Some(folder) = folder {
                            if !everybody_reads(&info) && !sys::may_read(folder, name) {
                                node.trouble = Errno::ACCESS.raw_os_error();
                            } else if info.on_disk < info.item.size {
                                node.stored = without_holes(folder, name, info.item.size);
                            }
                        }
                    }
                    Kind::Symlink | Kind::Other => {}
                }
            }
        }
        self.names.extend_from_slice(name.as_bytes());
        self.nodes.push(node);
        index
    }

    /// The text in a link that its file system shows as something else.
    pub fn disguised(&self, node: u32) -> Option<&OsStr> {
        self.disguised.get(&node).map(OsString::as_os_str)
    }

    /// Everything inside the folder is known: adds it up.
    fn close(&mut self, folder: u32) {
        let end = self.next();
        let mut sum = self.nodes[folder as usize].clone();
        sum.end = end;
        let mut child = folder + 1;
        while child < end {
            let node = &self.nodes[child as usize];
            sum.size += node.size;
            sum.stored += node.stored;
            sum.files += node.files;
            sum.folders += node.folders;
            child = node.end;
        }
        self.nodes[folder as usize] = sum;
    }

    /// Every folder that has something in it, at any depth, that was left out here.
    pub fn with_gaps(&self) -> HashSet<u32> {
        let mut all = HashSet::new();
        for &gap in &self.gaps {
            let mut at = gap;
            while at != OUTSIDE && all.insert(at) {
                at = self.node(at).parent;
            }
        }
        all
    }

    pub fn node(&self, node: u32) -> &Node {
        &self.nodes[node as usize]
    }

    pub fn nodes(&self) -> &[Node] {
        &self.nodes
    }

    pub fn len(&self) -> u32 {
        self.next()
    }

    pub fn name(&self, node: u32) -> &OsStr {
        let node = self.node(node);
        OsStr::from_bytes(&self.names[node.name_at..node.name_at + usize::from(node.name_length)])
    }

    /// The nodes of the sources, in the order in which they were given.
    pub fn tops(&self) -> &[u32] {
        &self.tops
    }

    /// Which source a node belongs to.
    pub fn top_of(&self, node: u32) -> usize {
        self.tops.partition_point(|&top| top <= node) - 1
    }

    /// The archive in which a source is, or why it cannot be read.
    pub fn packed(&self, top: usize) -> Option<&std::result::Result<Arc<Index>, Trouble>> {
        self.packed[top].as_ref()
    }

    /// The same for a node, with its number in the archive.
    pub fn packed_node(&self, node: u32) -> Option<(&Arc<Index>, u32)> {
        let found = self.node(node);
        if found.device != IN_ARCHIVE {
            return None;
        }
        let index = self.packed(self.top_of(node))?.as_ref().ok()?;
        Some((index, u32::try_from(found.inode - 1).ok()?))
    }

    /// How many folders of the tree a node is in.
    pub fn depth(&self, node: u32) -> usize {
        let mut depth = 0;
        let mut above = self.node(node).parent;
        while above != OUTSIDE {
            depth += 1;
            above = self.node(above).parent;
        }
        depth
    }

    /// The folder in which a source is.
    pub fn outside(&self, top: usize) -> &Path {
        &self.outside[top]
    }

    /// What is directly inside a folder.
    pub fn children(&self, folder: u32) -> impl Iterator<Item = u32> + '_ {
        let end = self.node(folder).end;
        let mut next = folder + 1;
        std::iter::from_fn(move || {
            let child = next;
            (child < end).then(|| {
                next = self.node(child).end;
                child
            })
        })
    }

    pub fn path(&self, node: u32) -> PathBuf {
        let mut names = Vec::new();
        let mut at = node;
        while at != OUTSIDE {
            names.push(self.name(at));
            at = self.node(at).parent;
        }
        let mut path = self.outside[self.top_of(node)].clone();
        path.extend(names.iter().rev());
        path
    }

    pub fn total(&self) -> Found {
        let nothing = Found {
            left_out: self.left_out,
            ..Found::default()
        };
        self.tops.iter().fold(nothing, |sum, &top| {
            let node = self.node(top);
            Found {
                files: sum.files + node.files,
                folders: sum.folders + node.folders,
                bytes: sum.bytes + node.size,
                ..sum
            }
        })
    }
}

/// What the system would say about something in an archive if it were a file.
pub fn info_of_packed(index: &Index, id: u32) -> Info {
    let packed = index.node(id);
    let size = packed.size.unwrap_or(0);
    let modified = packed.modified.unwrap_or(Timestamp {
        seconds: 0,
        nanos: 0,
    });
    Info {
        kind: packed.kind,
        mode: packed.mode,
        owner: 0,
        group: 0,
        on_disk: size,
        accessed: modified,
        device: IN_ARCHIVE,
        item: Item {
            // Zero is for what has no number at all.
            inode: u64::from(id) + 1,
            size,
            modified,
        },
    }
}

/// The folder and the name of a full path, or `None` if it has no name at its end.
pub fn split(path: &Path) -> Option<(&Path, &OsStr)> {
    if !path.is_absolute() {
        return None;
    }
    Some((path.parent()?, path.file_name()?))
}

/// All names in a folder, without `.` and `..`.
pub fn names_in(folder: &OwnedFd) -> Result<Vec<OsString>> {
    let mut names = Vec::new();
    for entry in Dir::read_from(folder)? {
        let entry = entry?;
        let name = entry.file_name().to_bytes();
        if name != b"." && name != b".." {
            names.push(OsStr::from_bytes(name).to_owned());
        }
    }
    Ok(names)
}

/// Saves a question for each file in the usual case.
fn everybody_reads(info: &Info) -> bool {
    info.mode & 0o444 == 0o444
}

/// How much of a file with fewer blocks than bytes really has to be stored somewhere else.
fn without_holes(folder: &OwnedFd, name: &OsStr, size: u64) -> u64 {
    let Ok(file) = sys::open_to_read(folder, name) else {
        return size;
    };
    let mut sum = 0;
    let mut at = 0;
    // A file in very many pieces is not worth the time.
    for _ in 0..10_000 {
        match next_data(&file, at, size) {
            Ok(Some((start, end))) => {
                sum += end - start;
                at = end;
            }
            Ok(None) => return sum,
            Err(_) => return size,
        }
    }
    size
}

/// The next part of a file that is not a hole, from `at` on.
pub fn next_data(file: &OwnedFd, at: u64, size: u64) -> Result<Option<(u64, u64)>> {
    if at >= size {
        return Ok(None);
    }
    let start = match seek(file, SeekFrom::Data(at)) {
        Ok(start) => start,
        Err(Errno::NXIO) => return Ok(None),
        Err(error) => return Err(error),
    };
    if start >= size {
        return Ok(None);
    }
    let end = seek(file, SeekFrom::Hole(start))?;
    // A hole that starts where the data starts would never end this.
    Ok(Some((start, end.clamp(start + 1, size))))
}

/// The folders that are open now, by node. Opening a folder again for each of its files would be slow,
/// and keeping all of them open is not possible.
#[derive(Debug, Default)]
pub struct OpenFolders {
    /// The most recently used one is last.
    open: Vec<(Key, Rc<OwnedFd>)>,
}

/// A folder of the tree, or the folder in which a source is.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Key {
    Outside(usize),
    Node(u32),
}

/// How to come from one folder to the next.
pub trait Way {
    /// Opens the folder in which a source is, or to which it goes.
    fn outside(&self, top: usize) -> Result<OwnedFd>;
    /// The name of a folder of the tree in the folder above it.
    fn name(&self, node: u32) -> OsString;
    /// Checks that this is still the folder that is meant.
    fn is_right(&self, node: u32, info: &Info) -> bool;
}

impl OpenFolders {
    /// The folder of a node, opened if necessary from the closest folder above that is open.
    pub fn get(&mut self, tree: &Tree, key: Key, way: &impl Way) -> Result<Rc<OwnedFd>> {
        let mut missing = Vec::new();
        let mut at = key;
        let mut folder = loop {
            if let Some(place) = self.open.iter().rposition(|(open, _)| *open == at) {
                let found = self.open.remove(place);
                let folder = found.1.clone();
                self.open.push(found);
                break folder;
            }
            match at {
                Key::Outside(top) => {
                    let folder = Rc::new(way.outside(top)?);
                    self.remember(at, &folder);
                    break folder;
                }
                Key::Node(node) => {
                    missing.push(node);
                    at = parent_of(tree, node);
                }
            }
        };
        for node in missing.into_iter().rev() {
            let next = sys::open_folder_at(&*folder, &way.name(node))?;
            if !way.is_right(node, &sys::info_of(&next)?) {
                return Err(Errno::NOENT);
            }
            folder = Rc::new(next);
            self.remember(Key::Node(node), &folder);
        }
        Ok(folder)
    }

    pub fn remember(&mut self, key: Key, folder: &Rc<OwnedFd>) {
        if self.open.len() >= OPEN_FOLDERS {
            self.open.remove(0);
        }
        self.open.push((key, folder.clone()));
    }

    pub fn forget(&mut self, key: Key) {
        self.open.retain(|(open, _)| *open != key);
    }
}

/// The folder in which a node is.
pub fn parent_of(tree: &Tree, node: u32) -> Key {
    match tree.node(node).parent {
        OUTSIDE => Key::Outside(tree.top_of(node)),
        parent => Key::Node(parent),
    }
}

/// The way through the sources: every folder must still be the one that was read.
pub struct SourceWay<'a> {
    pub tree: &'a Tree,
    /// By source: whether a folder keeps its number. Where it does not, any folder with the right name
    /// is accepted, but still never a link.
    pub stable_ids: &'a [bool],
}

impl Way for SourceWay<'_> {
    fn outside(&self, top: usize) -> Result<OwnedFd> {
        sys::open_folder(self.tree.outside(top))
    }

    fn name(&self, node: u32) -> OsString {
        self.tree.name(node).to_owned()
    }

    fn is_right(&self, node: u32, info: &Info) -> bool {
        let stable = self.stable_ids.get(self.tree.top_of(node)) != Some(&false);
        !stable || info.id() == self.tree.node(node).id()
    }
}
