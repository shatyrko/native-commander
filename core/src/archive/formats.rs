//! Which files are archives, judged by their names, and what belongs together.

use std::ffi::{OsStr, OsString};
use std::os::unix::ffi::{OsStrExt, OsStringExt};
use std::path::{Path, PathBuf};

/// Archives that a person opens to look inside.
const ARCHIVES: [&str; 22] = [
    "zip", "7z", "rar", "tar", "tgz", "tbz", "tbz2", "txz", "tzst", "tlz", "taz", "iso", "cab",
    "deb", "rpm", "cpio", "lha", "lzh", "ar", "xar", "cbz", "cbr",
];

/// Endings of one compressed file, or of a compressed tar archive.
const COMPRESSED: [&str; 8] = ["gz", "bz2", "xz", "zst", "lzma", "lz", "z", LZ4];
/// The library of macOS cannot read it, so there it is a file like any other.
const LZ4: &str = if cfg!(target_os = "macos") {
    "gz"
} else {
    "lz4"
};

/// What a file name says about the file.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Named {
    /// An archive with several files.
    Archive,
    /// One compressed file.
    OneFile,
    /// Something else. It may still be an archive with an unusual name.
    Other,
}

fn small(bytes: &[u8]) -> Vec<u8> {
    bytes.to_ascii_lowercase()
}

/// Splits off what follows the last dot, if something precedes it.
fn split_ending(name: &[u8]) -> Option<(&[u8], &[u8])> {
    let dot = name.iter().rposition(|&byte| byte == b'.')?;
    (dot > 0).then(|| (&name[..dot], &name[dot + 1..]))
}

fn is_one_of(ending: &[u8], list: &[&str]) -> bool {
    list.iter().any(|known| known.as_bytes() == ending)
}

/// `7z` for `backup.7z.001`: the archive was only cut into pieces.
fn without_piece(name: &[u8]) -> Option<&[u8]> {
    let (stem, ending) = split_ending(name)?;
    (ending == b"001").then_some(stem)
}

/// Judges a name.
pub fn named(name: &OsStr) -> Named {
    let name = small(name.as_bytes());
    let name = without_piece(&name).unwrap_or(&name);
    let Some((stem, ending)) = split_ending(name) else {
        return Named::Other;
    };
    if is_one_of(ending, &ARCHIVES) {
        return Named::Archive;
    }
    if is_one_of(ending, &COMPRESSED) {
        return match split_ending(stem) {
            Some((_, b"tar" | b"cpio")) => Named::Archive,
            _ => Named::OneFile,
        };
    }
    Named::Other
}

/// The name without everything that says "archive": the name of the folder for its contents, or of the one
/// file in it.
pub fn stem(name: &OsStr) -> OsString {
    let bytes = name.as_bytes();
    let lower = small(bytes);
    let mut length = without_piece(&lower).map_or(bytes.len(), <[u8]>::len);
    if named(name) == Named::Other {
        // Unknown endings go too: `book.epub` becomes `book`. A folder needs another name than the file.
        length = split_ending(bytes).map_or(length, |(stem, _)| stem.len());
    } else if let Some((stem, ending)) = split_ending(&lower[..length]) {
        length = stem.len();
        if is_one_of(ending, &COMPRESSED) {
            if let Some((inner, b"tar" | b"cpio")) = split_ending(stem) {
                length = inner.len();
            }
        }
        if ending == b"rar" {
            length = split_ending(&lower[..length])
                .filter(|(_, part)| part_number(part).is_some())
                .map_or(length, |(stem, _)| stem.len());
        }
    }
    if length == bytes.len() || length == 0 {
        // The contents cannot have the name of the archive in the same folder.
        return OsString::from_vec([bytes, b" contents"].concat());
    }
    OsString::from_vec(bytes[..length].to_vec())
}

/// `1` for `part01`.
fn part_number(ending: &[u8]) -> Option<u32> {
    let digits = ending.strip_prefix(b"part")?;
    std::str::from_utf8(digits).ok()?.parse().ok()
}

/// Whether this is `backup.part2.rar`, which means nothing without the files before it.
pub fn is_later_part(name: &OsStr) -> bool {
    let name = small(name.as_bytes());
    let part = split_ending(&name)
        .filter(|(_, ending)| ending == b"rar")
        .and_then(|(stem, _)| split_ending(stem))
        .and_then(|(_, part)| part_number(part));
    part.is_some_and(|number| number > 1)
}

/// All files of an archive that was cut into several, in their order. Only the first one can be opened.
pub fn parts(path: &Path) -> Vec<PathBuf> {
    let mut parts = vec![path.to_owned()];
    let Some(name) = path.file_name() else {
        return parts;
    };
    let bytes = name.as_bytes();
    let lower = small(bytes);
    let Some((stem, ending)) = split_ending(&lower) else {
        return parts;
    };
    let mut add_while_there = |name_of: &dyn Fn(usize) -> Vec<u8>| {
        for number in 0..10_000 {
            let next = path.with_file_name(OsStr::from_bytes(&name_of(number)));
            if !next.is_file() {
                break;
            }
            parts.push(next);
        }
    };
    if ending == b"001" {
        // backup.zip.001, .002, ...
        let start = &bytes[..=stem.len()];
        add_while_there(&|number| [start, format!("{:03}", number + 2).as_bytes()].concat());
    } else if ending == b"rar" {
        if let Some((outer, part)) = split_ending(stem) {
            if part_number(part) == Some(1) {
                // backup.part1.rar, backup.part2.rar, ... The number can have zeros in front.
                let digits = part.len() - b"part".len();
                let start = &bytes[..outer.len() + 1 + b"part".len()];
                let end = &bytes[stem.len()..];
                add_while_there(&|number| {
                    let number = format!("{:0digits$}", number + 2);
                    [start, number.as_bytes(), end].concat()
                });
                return parts;
            }
        }
        // backup.rar, backup.r00, backup.r01, ... and after r99 comes s00.
        let start = &bytes[..=stem.len()];
        let is_large = bytes.ends_with(b"RAR");
        add_while_there(&|number| {
            let letter = char::from(b'r' + u8::try_from(number / 100).unwrap_or(0).min(8));
            let ending = format!("{letter}{:02}", number % 100);
            let ending = if is_large {
                ending.to_uppercase()
            } else {
                ending
            };
            [start, ending.as_bytes()].concat()
        });
    }
    parts
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_the_first_part_can_be_read() {
        let is_later = |name: &str| is_later_part(OsStr::new(name));
        assert!(is_later("backup.part2.rar"));
        assert!(is_later("Backup.Part03.RAR"));
        assert!(!is_later("backup.part01.rar"));
        assert!(!is_later("part2.rar"));
        assert!(!is_later("backup.rar"));
    }

    #[test]
    fn archives_are_known_by_their_endings() {
        for name in [
            "a.zip",
            "A.ZIP",
            "b.tar.gz",
            "b.tgz",
            "c.7z",
            "d.part1.rar",
            "e.7z.001",
            "f.tar.zst",
            "g.deb",
        ] {
            assert_eq!(named(OsStr::new(name)), Named::Archive, "{name}");
        }
        for name in ["notes.txt.gz", "dump.sql.xz", "x.zst"] {
            assert_eq!(named(OsStr::new(name)), Named::OneFile, "{name}");
        }
        for name in ["a.txt", ".zip", "zip", "report.docx", "movie.001", ""] {
            assert_eq!(named(OsStr::new(name)), Named::Other, "{name}");
        }
    }

    #[test]
    fn contents_get_the_name_of_the_archive() {
        for (name, expected) in [
            ("photos.zip", "photos"),
            ("linux-7.1.tar.xz", "linux-7.1"),
            ("Backup.TGZ", "Backup"),
            ("film.part01.rar", "film"),
            ("disk.7z.001", "disk"),
            ("notes.txt.gz", "notes.txt"),
            ("book.epub", "book"),
            ("archive", "archive contents"),
        ] {
            assert_eq!(stem(OsStr::new(name)), *expected, "{name}");
        }
    }

    #[test]
    fn the_parts_of_an_archive_belong_together() {
        let folder = tempfile::tempdir().unwrap();
        for name in [
            "a.zip.001",
            "a.zip.002",
            "a.zip.003",
            "b.part01.rar",
            "b.part02.rar",
            "c.rar",
            "c.r00",
            "c.r01",
            "d.zip",
        ] {
            std::fs::write(folder.path().join(name), "").unwrap();
        }
        let names = |first: &str| -> Vec<String> {
            let parts = parts(&folder.path().join(first));
            let name = |path: &PathBuf| path.file_name().unwrap().to_str().unwrap().to_owned();
            parts.iter().map(name).collect()
        };
        assert_eq!(names("a.zip.001"), ["a.zip.001", "a.zip.002", "a.zip.003"]);
        assert_eq!(names("b.part01.rar"), ["b.part01.rar", "b.part02.rar"]);
        assert_eq!(names("c.rar"), ["c.rar", "c.r00", "c.r01"]);
        assert_eq!(names("d.zip"), ["d.zip"]);
    }
}
