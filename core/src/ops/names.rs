//! Names: which ones are possible, how a second `photo.jpg` is called, and the names of unfinished files.
//!
//! A name is a row of bytes. Only where a rule is about letters is it read as text.

use std::ffi::{OsStr, OsString};
use std::os::unix::ffi::{OsStrExt, OsStringExt};

/// Longer names are refused by every file system in use.
const LONGEST: usize = 255;

/// Every unfinished file and folder of this program starts with this. The rest is the token of the job
/// and a number, so that a job recognises its own. Whatever has such a name can be removed.
const UNFINISHED: &str = ".native-commander-part-";

/// Something that a person owns starts with this for the moment in which it makes room for another
/// name. It is never removed: after a crash it gets a proper name again.
const ASIDE: &str = ".native-commander-aside-";

/// What a file system accepts as a name.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum NameRules {
    /// Everything but `/` and the zero byte.
    Any,
    /// The rules of Windows, for FAT, exFAT and NTFS.
    Windows,
}

impl NameRules {
    /// Whether a file can have this name.
    pub fn allow(self, name: &OsStr) -> bool {
        match self {
            Self::Any => true,
            Self::Windows => {
                let Some(text) = name.to_str() else {
                    return false;
                };
                let forbidden = |c: char| c < ' ' || "\"*/:<>?\\|".contains(c);
                // A dot or a space at the end is silently dropped, so the file gets another name.
                !text.contains(forbidden)
                    && !text.ends_with([' ', '.'])
                    && text.encode_utf16().count() <= LONGEST
            }
        }
    }
}

/// Whether this is the name of one thing in a folder, and not a path or a way out of the folder.
pub fn is_plain(name: &OsStr) -> bool {
    let bytes = name.as_bytes();
    !bytes.is_empty()
        && bytes.len() <= LONGEST
        && bytes != b"."
        && bytes != b".."
        && !bytes.contains(&b'/')
        && !bytes.contains(&0)
}

/// The names to try for a second thing of the same name: `photo (2).jpg`, `photo (3).jpg`, ...
///
/// The number goes before the ending of a file. A folder has no ending: `my.folder (2)`.
pub fn free_names(name: &OsStr, is_folder: bool) -> impl Iterator<Item = OsString> + use<> {
    let bytes = name.as_bytes();
    let (stem, ending) = bytes.split_at(if is_folder {
        bytes.len()
    } else {
        ending_starts_at(bytes)
    });
    let (stem, first) = match number_at_end(stem) {
        Some((stem, number)) => (stem, number.saturating_add(1)),
        None => (stem, 2),
    };
    let (stem, ending) = (stem.to_vec(), ending.to_vec());
    (first..=u32::MAX).map(move |number| {
        let addition = format!(" ({number})");
        let room = LONGEST.saturating_sub(addition.len() + ending.len());
        let mut name = shortened(&stem, room).to_vec();
        name.extend_from_slice(addition.as_bytes());
        name.extend_from_slice(&ending);
        OsString::from_vec(name)
    })
}

/// Where `.jpg` or `.tar.gz` starts; the length if there is no ending. `.profile` is all name.
fn ending_starts_at(name: &[u8]) -> usize {
    let last_dot = |part: &[u8]| part.iter().rposition(|&b| b == b'.').filter(|&at| at > 0);
    let Some(dot) = last_dot(name) else {
        return name.len();
    };
    // An ending of the usual kind: short and without spaces. "Mr. Smith" has none.
    let ending = &name[dot + 1..];
    if ending.is_empty() || ending.len() > 16 || ending.contains(&b' ') {
        return name.len();
    }
    match last_dot(&name[..dot]) {
        Some(before) if name[before..dot].eq_ignore_ascii_case(b".tar") => before,
        _ => dot,
    }
}

/// Splits `photo (2)` into `photo` and 2.
fn number_at_end(stem: &[u8]) -> Option<(&[u8], u32)> {
    let inside = stem.strip_suffix(b")")?;
    let open = inside.iter().rposition(|&b| b == b'(')?;
    let digits = &inside[open + 1..];
    let before = inside[..open].strip_suffix(b" ")?;
    let plain = !digits.is_empty() && digits.len() < 7 && digits.iter().all(u8::is_ascii_digit);
    if before.is_empty() || !plain || digits[0] == b'0' {
        return None;
    }
    let number = std::str::from_utf8(digits).ok()?.parse().ok()?;
    Some((before, number))
}

/// At most `room` bytes of a name, cut between two characters.
pub fn shortened(name: &[u8], room: usize) -> &[u8] {
    if name.len() <= room {
        return name;
    }
    let mut end = room;
    // In UTF-8 a byte like 10xxxxxx continues a character. More than three in a row is no UTF-8.
    while end > room.saturating_sub(4) && end > 0 && name[end] & 0xC0 == 0x80 {
        end -= 1;
    }
    &name[..end]
}

/// A name for something unfinished.
pub fn unfinished(token: &str, number: u64) -> OsString {
    OsString::from(format!("{UNFINISHED}{token}-{number:x}"))
}

/// A name for something that has to make room for a moment.
pub fn aside(token: &str, number: u64) -> OsString {
    OsString::from(format!("{ASIDE}{token}-{number:x}"))
}

/// Whether something is waiting under this name for a proper one.
pub fn is_aside(name: &OsStr) -> bool {
    name.as_bytes().starts_with(ASIDE.as_bytes())
}

/// Whether this is something unfinished of the job with this token.
pub fn is_unfinished_of(name: &OsStr, token: &str) -> bool {
    name.as_bytes()
        .strip_prefix(UNFINISHED.as_bytes())
        .and_then(|rest| rest.strip_prefix(token.as_bytes()))
        .is_some_and(|rest| rest.first() == Some(&b'-'))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn next(name: &str, is_folder: bool) -> String {
        free_names(OsStr::new(name), is_folder)
            .next()
            .unwrap()
            .into_string()
            .unwrap()
    }

    #[test]
    fn a_second_file_gets_a_number_before_its_ending() {
        assert_eq!(next("photo.jpg", false), "photo (2).jpg");
        assert_eq!(next("photo (2).jpg", false), "photo (3).jpg");
        assert_eq!(next("backup.tar.gz", false), "backup (2).tar.gz");
        assert_eq!(next("README", false), "README (2)");
        assert_eq!(next(".profile", false), ".profile (2)");
        assert_eq!(
            next("Letter to Mr. Smith", false),
            "Letter to Mr. Smith (2)"
        );
        assert_eq!(next("my.folder", true), "my.folder (2)");
        assert_eq!(next("(2)", true), "(2) (2)");
        assert_eq!(next("report (final)", true), "report (final) (2)");
    }

    #[test]
    fn a_name_never_gets_too_long() {
        let long = format!("{}.jpg", "ї".repeat(125));
        let next = next(&long, false);
        assert!(next.len() <= LONGEST);
        assert!(next.ends_with("ї (2).jpg"));
    }

    #[test]
    fn a_name_that_is_not_text_keeps_its_bytes() {
        let name = OsStr::from_bytes(b"\xfe\xff.jpg");
        assert_eq!(
            free_names(name, false).next().unwrap().as_bytes(),
            b"\xfe\xff (2).jpg"
        );
    }

    #[test]
    fn windows_refuses_what_it_cannot_store() {
        let allowed = |name: &str| NameRules::Windows.allow(OsStr::new(name));
        assert!(allowed("photo.jpg") && allowed("фото 1") && allowed(".hidden"));
        for name in ["a:b", "what?", "a|b", "dot.", "space ", "line\nbreak"] {
            assert!(!allowed(name), "{name:?}");
            assert!(NameRules::Any.allow(OsStr::new(name)));
        }
        assert!(!NameRules::Windows.allow(OsStr::from_bytes(b"\xff")));
    }

    #[test]
    fn only_one_plain_name_is_plain() {
        let plain = |name: &str| is_plain(OsStr::new(name));
        assert!(plain("a") && plain("...") && plain(" "));
        for name in ["", ".", "..", "a/b", "/", "zero\0"] {
            assert!(!plain(name), "{name:?}");
        }
        assert!(!plain(&"x".repeat(256)));
    }

    #[test]
    fn a_job_recognises_only_its_own_unfinished_files() {
        let name = unfinished("abc", 255);
        assert!(is_unfinished_of(&name, "abc"));
        assert!(!is_unfinished_of(&name, "ab"));
        assert!(!is_unfinished_of(
            OsStr::new(".native-commander-part-abc"),
            "abc"
        ));
        let aside = aside("abc", 1);
        assert!(is_aside(&aside) && !is_unfinished_of(&aside, "abc") && !is_aside(&name));
    }
}
