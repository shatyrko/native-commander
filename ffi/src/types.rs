use std::mem::{offset_of, size_of};
use std::ptr;

use nc_core::{Kind, Target, TreeRow};

/// One row as C sees it. The texts belong to the listing.
#[derive(Clone, Copy, Debug)]
#[repr(C)]
#[allow(missing_docs)] // The header describes every field.
pub struct NcRow {
    pub name: *const u8,
    pub name_length: usize,
    pub display_name: *const u8,
    pub display_name_length: usize,
    pub size: u64,
    pub modified_seconds: i64,
    pub modified_nanos: u32,
    pub id: u32,
    pub kind: u8,
    pub target: u8,
    pub hidden: bool,
    pub has_size: bool,
    pub has_modified: bool,
    pub marked: bool,
    pub opened: bool,
    pub depth: u8,
}

/// How much is marked, as C sees it.
#[derive(Clone, Copy, Debug, Default)]
#[repr(C)]
#[allow(missing_docs)] // The header describes every field.
pub struct NcMarks {
    pub count: usize,
    pub folders: usize,
    pub bytes: u64,
    pub packed: usize,
}

#[cfg(target_pointer_width = "64")]
const _: () = {
    assert!(size_of::<NcRow>() == 64);
    assert!(offset_of!(NcRow, size) == 32);
    assert!(offset_of!(NcRow, id) == 52);
    assert!(offset_of!(NcRow, kind) == 56);
    assert!(offset_of!(NcRow, has_modified) == 60);
    assert!(offset_of!(NcRow, depth) == 63);
    assert!(size_of::<NcMarks>() == 32);
};

// The numbers of `NcKind` and `NcTarget` in the header.
const _: () = {
    assert!(Kind::Folder as u8 == 0 && Kind::File as u8 == 1);
    assert!(Kind::Symlink as u8 == 2 && Kind::Other as u8 == 3);
    assert!(Target::NotALink as u8 == 0 && Target::Folder as u8 == 1);
    assert!(Target::File as u8 == 2 && Target::Broken as u8 == 3);
};

impl NcRow {
    pub(crate) fn new(row: &TreeRow) -> Self {
        let entry = row.entry;
        let name = entry.name().as_encoded_bytes();
        let display_name = entry.display_name();
        let modified = entry.modified;
        Self {
            name: name.as_ptr(),
            name_length: name.len(),
            display_name: display_name.as_ptr(),
            display_name_length: display_name.len(),
            size: entry.size.unwrap_or(0),
            modified_seconds: modified.map_or(0, |time| time.seconds),
            modified_nanos: modified.map_or(0, |time| time.nanos),
            id: row.id,
            kind: entry.kind as u8,
            target: entry.target as u8,
            hidden: entry.hidden,
            has_size: entry.size.is_some(),
            has_modified: modified.is_some(),
            marked: row.marked,
            opened: row.opened,
            depth: row.depth,
        }
    }

    pub(crate) fn empty() -> Self {
        Self {
            name: ptr::null(),
            name_length: 0,
            display_name: ptr::null(),
            display_name_length: 0,
            size: 0,
            modified_seconds: 0,
            modified_nanos: 0,
            id: 0,
            kind: Kind::Other as u8,
            target: Target::NotALink as u8,
            hidden: false,
            has_size: false,
            has_modified: false,
            marked: false,
            opened: false,
            depth: 0,
        }
    }
}
