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

/// One row of a folder.
#[derive(Clone, Debug)]
pub struct Entry {
    name: OsString,
    /// Set only when the name is not valid UTF-8, which is rare, so that other names are stored once.
    readable_name: Option<Box<str>>,
    /// What the entry is.
    pub kind: Kind,
    /// Where it leads if it is a link.
    pub target: Target,
    /// Whether the name starts with a dot.
    pub hidden: bool,
    /// Size in bytes; `None` for everything that is not a file, and when it could not be read.
    pub size: Option<u64>,
    /// Last change of the contents; `None` when it could not be read.
    pub modified: Option<Timestamp>,
}

impl Entry {
    /// An entry about which only the name and the kind are known.
    pub fn new(name: OsString, kind: Kind) -> Self {
        let readable_name = match name.to_string_lossy() {
            Cow::Borrowed(_) => None,
            Cow::Owned(lossy) => Some(lossy.into_boxed_str()),
        };
        let hidden = name.as_encoded_bytes().first() == Some(&b'.');
        Self {
            name,
            readable_name,
            kind,
            target: Target::NotALink,
            hidden,
            size: None,
            modified: None,
        }
    }

    /// The exact name, to be used for every operation on the file.
    pub fn name(&self) -> &OsStr {
        &self.name
    }

    /// The name for people: bytes that are not UTF-8 are replaced by `U+FFFD`.
    pub fn display_name(&self) -> &str {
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
