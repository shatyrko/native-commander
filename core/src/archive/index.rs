//! Everything that is in an archive, read once.

use std::collections::HashMap;
use std::ffi::{OsStr, OsString};
use std::os::unix::ffi::OsStrExt;
use std::path::{Component, Path, PathBuf};

use super::formats::{Named, named, stem};
use super::letters::{exact, readable};
use super::library::{GoOn, Header, Reader};
use super::{Stamp, State, Trouble, stamps};
use crate::entry::{Entry, Kind, Target, Timestamp};

/// The archive itself, seen as a folder.
pub const ROOT: u32 = 0;

/// More entries than this would need more memory than a list of files is worth.
const MOST_ENTRIES: usize = 5_000_000;
/// No system can store a longer path.
const LONGEST_PATH: usize = 16 << 10;
/// How many links a path can follow.
const MOST_LINKS: usize = 40;

/// One file, link or folder of an archive.
#[derive(Clone, Debug)]
pub struct Node {
    pub name: OsString,
    pub parent: u32,
    pub kind: Kind,
    /// Not every format knows it.
    pub size: Option<u64>,
    pub modified: Option<Timestamp>,
    pub mode: u32,
    pub link: Option<OsString>,
    /// The entry of the archive that has the contents, counted from its start.
    pub entry: Option<u32>,
    pub is_locked: bool,
    /// In the order of their names, so that they can be found quickly.
    children: Vec<u32>,
}

/// The table of contents of an archive.
#[derive(Debug)]
pub struct Index {
    pub path: PathBuf,
    pub parts: Vec<PathBuf>,
    /// The state of the parts before they were read.
    stamps: Vec<Stamp>,
    pub is_one_file: bool,
    nodes: Vec<Node>,
    /// Entries whose names lead out of the archive. They are never extracted.
    pub refused: Vec<OsString>,
}

/// The folders and names of a path, or `None` if it would lead out of the archive.
fn way(path: &OsStr) -> Option<Vec<&OsStr>> {
    if path.len() > LONGEST_PATH {
        return None;
    }
    let names = path.as_bytes().split(|&byte| byte == b'/');
    let names = names.filter(|name| !name.is_empty() && *name != b".");
    names
        .map(|name| (name != b"..").then(|| OsStr::from_bytes(name)))
        .collect()
}

/// Puts the entries into their folders.
struct Builder {
    index: Index,
    known: HashMap<(u32, OsString), u32>,
}

impl Builder {
    fn node(&mut self, parent: u32, name: &OsStr, kind: Kind) -> u32 {
        // The number of entries is limited, and every entry can only add as many folders as its path has.
        let id = u32::try_from(self.index.nodes.len()).unwrap_or(u32::MAX);
        self.index.nodes.push(Node {
            name: name.to_owned(),
            parent,
            kind,
            size: None,
            modified: None,
            mode: if kind == Kind::Folder { 0o755 } else { 0o644 },
            link: None,
            entry: None,
            is_locked: false,
            children: Vec::new(),
        });
        self.index.nodes[parent as usize].children.push(id);
        self.known.insert((parent, name.to_owned()), id);
        id
    }

    /// The folder for these names. Archives need not mention every folder. `None` if a file is in the way.
    fn folder(&mut self, names: &[&OsStr]) -> Option<u32> {
        let mut at = ROOT;
        for name in names {
            at = match self.known.get(&(at, (*name).to_owned())) {
                Some(&next) => next,
                None => self.node(at, name, Kind::Folder),
            };
            if self.index.nodes[at as usize].kind != Kind::Folder {
                return None;
            }
        }
        Some(at)
    }

    fn add(&mut self, number: u32, name: &OsStr, header: Header, link: Option<OsString>) -> bool {
        let Some(names) = way(name) else {
            return false;
        };
        let Some((last, before)) = names.split_last() else {
            // The top folder itself.
            return true;
        };
        // Folders that macOS adds for its own details. They mean nothing to a person.
        if names[0] == "__MACOSX" {
            return true;
        }
        let Some(folder) = self.folder(before) else {
            return false;
        };
        let known = self.known.get(&(folder, (*last).to_owned())).copied();
        let mut contents = (header.size, header.is_locked, Some(number));
        let mut kind = header.kind;
        if let Some(target) = header.hardlink {
            // Another name for something that came before.
            let target = exact(target);
            let found = way(&target).and_then(|names| self.find_exactly(&names));
            let Some(found) = found.map(|found| &self.index.nodes[found as usize]) else {
                return false;
            };
            if found.kind != Kind::File {
                return false;
            }
            kind = Kind::File;
            if header.size.unwrap_or(0) == 0 {
                contents = (found.size, found.is_locked, found.entry);
            }
        }
        let id = match known {
            None => self.node(folder, last, kind),
            Some(known) => {
                let node = &self.index.nodes[known as usize];
                if (node.kind == Kind::Folder) != (kind == Kind::Folder) {
                    return false;
                }
                // The same name again: an archive that was added to has the newest one last.
                known
            }
        };
        let node = &mut self.index.nodes[id as usize];
        node.kind = kind;
        node.modified = header.modified;
        node.mode = header.mode;
        if kind == Kind::File {
            (node.size, node.is_locked, node.entry) = contents;
        }
        node.link = link.filter(|_| kind == Kind::Symlink);
        true
    }

    fn find_exactly(&self, names: &[&OsStr]) -> Option<u32> {
        names.iter().try_fold(ROOT, |at, name| {
            self.known.get(&(at, (*name).to_owned())).copied()
        })
    }

    fn finish(mut self) -> Index {
        drop(self.known);
        for id in 0..self.index.nodes.len() {
            let mut children = std::mem::take(&mut self.index.nodes[id].children);
            children.sort_unstable_by(|&a, &b| {
                self.index.nodes[a as usize]
                    .name
                    .cmp(&self.index.nodes[b as usize].name)
            });
            children.shrink_to_fit();
            self.index.nodes[id].children = children;
        }
        self.index
    }
}

impl Index {
    /// Reads the whole archive from its start to its end, without the contents where the format allows that.
    pub fn read(path: &Path, go_on: &mut GoOn<'_>) -> Result<Self, Trouble> {
        let name = path.file_name().unwrap_or_default();
        let is_one_file = named(name) == Named::OneFile;
        let (parts, stamps) = stamps(path)?;
        let index = Self {
            path: path.to_owned(),
            parts: parts.clone(),
            stamps,
            is_one_file,
            nodes: vec![Node {
                name: OsString::new(),
                parent: ROOT,
                kind: Kind::Folder,
                size: None,
                modified: None,
                mode: 0o755,
                link: None,
                entry: None,
                is_locked: false,
                children: Vec::new(),
            }],
            refused: Vec::new(),
        };
        let mut builder = Builder {
            index,
            known: HashMap::new(),
        };
        let mut reader = Reader::open(&parts, is_one_file, None, go_on)?;
        let mut number = 0_u32;
        while let Some(mut header) = reader.next()? {
            if number as usize >= MOST_ENTRIES || builder.index.nodes.len() >= 2 * MOST_ENTRIES {
                return Err(Trouble::NotSupported("it has too many entries".to_owned()));
            }
            let link = header.symlink.take().map(exact);
            let name = if is_one_file {
                stem(name)
            } else {
                readable(std::mem::take(&mut header.name))
            };
            if !builder.add(number, &name, header, link) {
                builder.index.refused.push(name);
            }
            number += 1;
        }
        Ok(builder.finish())
    }

    /// Whether the files are still the same as when this was read.
    pub fn is_current(&self) -> bool {
        stamps(&self.path).is_ok_and(|(_, stamps)| stamps == self.stamps)
    }

    /// The state of the files when this was read.
    pub fn state(&self) -> State {
        State(self.stamps.clone())
    }

    pub fn node(&self, id: u32) -> &Node {
        &self.nodes[id as usize]
    }

    pub fn children(&self, id: u32) -> &[u32] {
        &self.node(id).children
    }

    fn child(&self, folder: u32, name: &OsStr) -> Option<u32> {
        let children = self.children(folder);
        let place = children
            .binary_search_by(|&id| self.node(id).name.as_os_str().cmp(name))
            .ok()?;
        Some(children[place])
    }

    /// What has this path in the archive. The last name can be a link, which is not followed.
    pub fn find(&self, inside: &Path) -> Option<u32> {
        let (folder, name) = (inside.parent(), inside.file_name());
        let Some(name) = name else {
            return Some(ROOT);
        };
        let folder = self.enter(ROOT, folder.unwrap_or(Path::new("")), &mut 0)?;
        self.child(folder, name)
    }

    /// The folder with this path in the archive. Links are followed as long as they stay inside.
    pub fn folder(&self, inside: &Path) -> Option<u32> {
        self.enter(ROOT, inside, &mut 0)
            .filter(|&id| self.node(id).kind == Kind::Folder)
    }

    fn enter(&self, from: u32, path: &Path, links: &mut usize) -> Option<u32> {
        let mut at = from;
        for part in path.components() {
            at = match part {
                Component::CurDir => at,
                Component::ParentDir if at == ROOT => return None,
                Component::ParentDir => self.node(at).parent,
                Component::Normal(name) => self.follow(self.child(at, name)?, links)?,
                Component::RootDir | Component::Prefix(_) => return None,
            };
        }
        Some(at)
    }

    /// What a link leads to in the archive, and everything else itself.
    pub fn resolve(&self, id: u32) -> Option<u32> {
        self.follow(id, &mut 0)
    }

    fn follow(&self, id: u32, links: &mut usize) -> Option<u32> {
        let node = self.node(id);
        let Some(link) = &node.link else {
            return Some(id);
        };
        *links += 1;
        if *links > MOST_LINKS {
            return None;
        }
        self.enter(node.parent, Path::new(link), links)
    }

    /// A folder of the archive as a list of files.
    pub fn list(&self, folder: u32) -> Vec<Entry> {
        let entry = |&id: &u32| self.describe(id, self.node(id).name.clone());
        self.children(folder).iter().map(entry).collect()
    }

    /// What a list shows about one entry, under the name that it has there.
    pub fn describe(&self, id: u32, name: OsString) -> Entry {
        let node = self.node(id);
        let mut entry = Entry::new(name, node.kind);
        entry.packed = true;
        entry.size = node.size;
        entry.modified = node.modified;
        if node.kind == Kind::Symlink {
            entry.target = match self.follow(id, &mut 0) {
                Some(target) if self.node(target).kind == Kind::Folder => Target::Folder,
                Some(_) => Target::File,
                None => Target::Broken,
            };
        }
        entry
    }

    /// The smallest file that needs a password. It is the quickest way to try one.
    pub fn smallest_locked(&self) -> Option<&Node> {
        let locked = self.nodes.iter().filter(|node| node.is_locked);
        locked.min_by_key(|node| node.size.unwrap_or(u64::MAX))
    }
}

/// Whether a link stays inside of the folder that is `depth` folders above it.
///
/// Going up is possible only at the start. After a name it could lead anywhere, because the name can be a
/// link itself.
pub fn stays_inside(link: &OsStr, depth: usize) -> bool {
    let mut level = depth;
    let mut went_down = false;
    for part in Path::new(link).components() {
        match part {
            Component::CurDir => {}
            Component::ParentDir if went_down || level == 0 => return false,
            Component::ParentDir => level -= 1,
            Component::Normal(_) => went_down = true,
            Component::RootDir | Component::Prefix(_) => return false,
        }
    }
    !link.is_empty()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_path_that_leads_out_is_refused() {
        let ok = |path: &str| way(OsStr::new(path)).map(|names| names.len());
        assert_eq!(ok("a/b"), Some(2));
        assert_eq!(ok("/a//b/"), Some(2));
        assert_eq!(ok("./a/./b"), Some(2));
        assert_eq!(ok("."), Some(0));
        assert_eq!(ok("../a"), None);
        assert_eq!(ok("a/../../b"), None);
        assert_eq!(ok(&"a/".repeat(10_000)), None);
    }

    #[test]
    fn links_have_to_stay_inside() {
        let ok = |link: &str, depth| stays_inside(OsStr::new(link), depth);
        assert!(ok("other.txt", 0));
        assert!(ok("folder/file", 0));
        assert!(ok("../other", 1));
        assert!(ok("./../../a", 2));
        assert!(!ok("../other", 0));
        assert!(!ok("../../other", 1));
        assert!(!ok("/etc/passwd", 5));
        assert!(!ok("a/../../b", 5));
        assert!(!ok("", 1));
    }
}
