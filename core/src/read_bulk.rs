//! Reading a folder on macOS with one question for many files, instead of one question for each.

use std::ffi::{OsStr, OsString};
use std::fs::OpenOptions;
use std::io;
use std::os::fd::AsRawFd;
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::OpenOptionsExt;
use std::path::Path;

use libc::{
    ATTR_BIT_MAP_COUNT, ATTR_CMN_FLAGS, ATTR_CMN_MODTIME, ATTR_CMN_NAME, ATTR_CMN_OBJTYPE,
    ATTR_CMN_RETURNED_ATTRS, ATTR_FILE_DATALENGTH, attrgroup_t, attrlist,
};

use crate::entry::{Entry, Kind, Timestamp};
use crate::read::{Folder, describe, target_of};

// What the libc crate does not know, from sys/attr.h, sys/vnode.h and sys/stat.h.
const ATTR_CMN_ERROR: attrgroup_t = 0x2000_0000;
const ATTR_DIR_MOUNTSTATUS: attrgroup_t = 0x0000_0004;
const VREG: u32 = 1;
const VDIR: u32 = 2;
const VLNK: u32 = 5;
const UF_COMPRESSED: u32 = 0x0000_0020;
const SF_FIRMLINK: u32 = 0x0080_0000;

/// Room for some thousand entries at once.
const BUFFER: usize = 512 * 1024;

/// An error means that nothing was read, and that the folder has to be read in another way: some file
/// systems do not answer this question, and a folder without the right to enter it gives only names.
pub fn read_folder(path: &Path) -> io::Result<Folder> {
    let folder = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_DIRECTORY | libc::O_CLOEXEC)
        .open(path)?;
    let mut wanted = attrlist {
        bitmapcount: ATTR_BIT_MAP_COUNT,
        reserved: 0,
        commonattr: ATTR_CMN_RETURNED_ATTRS
            | ATTR_CMN_ERROR
            | ATTR_CMN_NAME
            | ATTR_CMN_OBJTYPE
            | ATTR_CMN_MODTIME
            | ATTR_CMN_FLAGS,
        volattr: 0,
        dirattr: ATTR_DIR_MOUNTSTATUS,
        fileattr: ATTR_FILE_DATALENGTH,
        forkattr: 0,
    };
    let mut buffer = vec![0_u8; BUFFER];
    let mut entries = Vec::new();
    let mut complete = true;
    loop {
        // SAFETY: the descriptor is open, the list is a valid attrlist, and the system writes at most
        // the length of the buffer into it.
        let count = unsafe {
            libc::getattrlistbulk(
                folder.as_raw_fd(),
                (&raw mut wanted).cast(),
                buffer.as_mut_ptr().cast(),
                buffer.len(),
                0,
            )
        };
        match count {
            0 => break,
            1.. => {
                let mut rest = buffer.as_slice();
                for _ in 0..count {
                    let (record, after) = next_record(rest).ok_or_else(damaged)?;
                    let item = Item::parse(record).ok_or_else(damaged)?;
                    entries.extend(item.into_entry(path));
                    rest = after;
                }
            }
            _ => {
                let error = io::Error::last_os_error();
                if error.kind() == io::ErrorKind::Interrupted {
                    continue;
                }
                if entries.is_empty() {
                    return Err(error);
                }
                complete = false;
                break;
            }
        }
    }
    Ok(Folder { entries, complete })
}

fn damaged() -> io::Error {
    io::Error::new(
        io::ErrorKind::InvalidData,
        "unexpected answer about a folder",
    )
}

/// Every record begins with its length.
fn next_record(buffer: &[u8]) -> Option<(&[u8], &[u8])> {
    let length = u32::from_ne_bytes(*buffer.first_chunk()?) as usize;
    (length >= 4).then_some(())?;
    buffer.split_at_checked(length)
}

/// The fields of a record, one after the other. Only the ones that exist for this file are there.
struct Fields<'a> {
    record: &'a [u8],
    at: usize,
}

impl<'a> Fields<'a> {
    fn bytes<const N: usize>(&mut self) -> Option<[u8; N]> {
        let field = *self.record.get(self.at..)?.first_chunk()?;
        self.at += N;
        Some(field)
    }

    fn u32(&mut self) -> Option<u32> {
        self.bytes().map(u32::from_ne_bytes)
    }

    fn i64(&mut self) -> Option<i64> {
        self.bytes().map(i64::from_ne_bytes)
    }

    /// A text elsewhere in the record: its distance from this field, and its length with a zero.
    fn text(&mut self) -> Option<&'a [u8]> {
        let here = self.at;
        let distance = self.bytes().map(i32::from_ne_bytes)?;
        let length = self.u32()? as usize;
        let start = here.checked_add_signed(distance as isize)?;
        let text = self.record.get(start..start.checked_add(length)?)?;
        Some(text.strip_suffix(&[0]).unwrap_or(text))
    }
}

/// What the system has said about one file.
#[derive(Default)]
struct Item {
    name: OsString,
    error: u32,
    kind: Option<Kind>,
    modified: Option<Timestamp>,
    flags: u32,
    /// Something else is mounted here, or will be.
    mounted: bool,
    size: Option<u64>,
}

impl Item {
    fn parse(record: &[u8]) -> Option<Self> {
        let mut fields = Fields { record, at: 4 };
        let common = fields.u32()?;
        let _volume = fields.u32()?;
        let folder = fields.u32()?;
        let file = fields.u32()?;
        let _fork = fields.u32()?;

        // They come in this order.
        let mut item = Self::default();
        if common & ATTR_CMN_ERROR != 0 {
            item.error = fields.u32()?;
        }
        if common & ATTR_CMN_NAME != 0 {
            item.name = OsStr::from_bytes(fields.text()?).to_owned();
        }
        if common & ATTR_CMN_OBJTYPE != 0 {
            item.kind = Some(match fields.u32()? {
                VREG => Kind::File,
                VDIR => Kind::Folder,
                VLNK => Kind::Symlink,
                _ => Kind::Other,
            });
        }
        if common & ATTR_CMN_MODTIME != 0 {
            let (seconds, nanos) = (fields.i64()?, fields.i64()?);
            item.modified = Some(Timestamp {
                seconds,
                nanos: u32::try_from(nanos).unwrap_or(0),
            });
        }
        if common & ATTR_CMN_FLAGS != 0 {
            item.flags = fields.u32()?;
        }
        if folder & ATTR_DIR_MOUNTSTATUS != 0 {
            item.mounted = fields.u32()? != 0;
        }
        if file & ATTR_FILE_DATALENGTH != 0 {
            item.size = u64::try_from(fields.i64()?).ok();
        }
        (!item.name.is_empty()).then_some(item)
    }

    /// `None` if the file has been deleted meanwhile.
    fn into_entry(self, folder: &Path) -> Option<Entry> {
        let kind = match self.kind {
            // A compressed file may tell its size on the disk, and for a folder on which a disk is
            // mounted, or which is really on another one, this would be about the wrong folder.
            Some(kind)
                if self.error == 0
                    && self.modified.is_some()
                    && self.flags & (UF_COMPRESSED | SF_FIRMLINK) == 0
                    && !self.mounted
                    && (kind != Kind::File || self.size.is_some()) =>
            {
                kind
            }
            _ => return describe(folder, self.name, || self.kind.unwrap_or(Kind::Other)),
        };
        let mut entry = Entry::new(self.name, kind);
        if kind == Kind::Symlink {
            entry.target = target_of(&folder.join(entry.name()));
        }
        entry.size = self.size.filter(|_| kind == Kind::File);
        entry.modified = self.modified;
        Some(entry)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_damaged_answer_is_refused() {
        assert!(next_record(&[]).is_none());
        assert!(next_record(&[3, 0, 0, 0, 0]).is_none());
        assert!(next_record(&[9, 0, 0, 0, 0]).is_none());
        let (record, rest) = next_record(&[5, 0, 0, 0, 7, 8]).unwrap();
        assert_eq!((record, rest), (&[5, 0, 0, 0, 7][..], &[8][..]));
        assert!(Item::parse(record).is_none());

        // A name that would be outside of the record.
        let mut long = vec![0_u8; 40];
        long[4..8].copy_from_slice(&ATTR_CMN_NAME.to_ne_bytes());
        long[24..28].copy_from_slice(&1000_i32.to_ne_bytes());
        long[28..32].copy_from_slice(&5_u32.to_ne_bytes());
        assert!(Item::parse(&long).is_none());
    }
}
