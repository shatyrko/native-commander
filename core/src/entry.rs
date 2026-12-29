//! What is known about one file, folder or link.

use std::borrow::Cow;
use std::ffi::{OsStr, OsString};

/// What an entry is by itself, without following a link.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
#[repr(u8)]
pub enum Kind {
    /// A folder.
    Folder = 0,
    /// An ordinary file.
    File = 1,
    /// A symbolic link; [`Entry::target`] says where it leads.
    Symlink = 2,
    /// A device, socket or named pipe.
    Other = 3,
}

/// Where a symbolic link leads.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
#[repr(u8)]
pub enum Target {
    /// The entry is not a link.
    NotALink = 0,
    /// The link leads to a folder, so it can be entered like one.
    Folder = 1,
    /// The link leads to something that is not a folder.
    File = 2,
    /// The link leads nowhere, or to a place that may not be looked at.
    Broken = 3,
}

/// A moment as the file system stores it. Seconds before 1970 are negative; `nanos` always counts forward.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub struct Timestamp {
    /// Whole seconds since 1970-01-01 00:00 UTC.
    pub seconds: i64,
    /// The rest, below one second.
    pub nanos: u32,
}

/// The first line of a file in which a search has found something.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct LineFound {
    /// The first line has the number 1.
    pub number: u64,
    /// The line, or the part of it around the match.
    pub text: Box<str>,
    /// How many lines fit. Counting ends at some number.
    pub count: u64,
}

/// One row of a folder, or something that a search has found below it.
#[derive(Clone, Debug)]
pub struct Entry {
    /// For something that was found below the folder, the path from there.
    name: OsString,
    /// Set only when the name is not valid UTF-8, which is rare, so that other names are stored once.
    readable_name: Option<Box<str>>,
    /// What the entry is.
    pub kind: Kind,
    /// Where it leads if it is a link.
    pub target: Target,
    /// Whether the name starts with a dot.
    pub hidden: bool,
    /// Whether it lies in an archive, where it can be read and copied but not changed.
    pub packed: bool,
    /// Size in bytes; `None` for everything that is not a file, and when it could not be read.
    pub size: Option<u64>,
    /// Last change of the contents; `None` when it could not be read.
    pub modified: Option<Timestamp>,
    /// Where a search has found a text in it.
    pub line: Option<Box<LineFound>>,
}

impl Entry {
    /// An entry about which only the name and the kind are known.
    pub fn new(name: OsString, kind: Kind) -> Self {
        let readable_name = match name.to_string_lossy() {
            Cow::Borrowed(_) => None,
            Cow::Owned(lossy) => Some(lossy.into_boxed_str()),
        };
        let bytes = name.as_encoded_bytes();
        let start = bytes
            .iter()
            .rposition(|&byte| byte == b'/')
            .map_or(0, |slash| slash + 1);
        let hidden = bytes.get(start) == Some(&b'.');
        Self {
            name,
            readable_name,
            kind,
            target: Target::NotALink,
            hidden,
            packed: false,
            size: None,
            modified: None,
            line: None,
        }
    }

    /// The same file under another name.
    pub fn renamed(&self, name: OsString) -> Self {
        Self {
            target: self.target,
            packed: self.packed,
            size: self.size,
            modified: self.modified,
            line: self.line.clone(),
            ..Self::new(name, self.kind)
        }
    }

    /// The exact name, to be used for every operation on the file.
    pub fn name(&self) -> &OsStr {
        &self.name
    }

    /// The name for people: bytes that are not UTF-8 are replaced by `U+FFFD`.
    pub fn display_name(&self) -> &str {
        let path = self.display_path();
        &path[path.rfind('/').map_or(0, |slash| slash + 1)..]
    }

    /// The folder in which it was found, seen from the folder that was searched. Empty for everything
    /// that lies in the folder itself.
    pub fn display_place(&self) -> &str {
        let path = self.display_path();
        &path[..path.rfind('/').unwrap_or(0)]
    }

    fn display_path(&self) -> &str {
        match &self.readable_name {
            Some(lossy) => lossy,
            None => self.name.to_str().unwrap_or_default(),
        }
    }

    /// Whether a person can go into it: a folder, or a link to one.
    pub fn is_folder_like(&self) -> bool {
        self.kind == Kind::Folder || self.target == Target::Folder
    }
}
