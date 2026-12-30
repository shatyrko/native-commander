//! Checksums of files, to see whether two files are the same or whether a download is complete.
//!
//! [`Claims`] are what a file such as `SHA256SUMS` says about others.

use std::ffi::{OsStr, OsString};
use std::fs::File;
use std::io::{self, Read};
use std::os::unix::ffi::{OsStrExt, OsStringExt};
use std::path::Path;
use std::sync::Arc;
use std::sync::mpsc::{SyncSender, sync_channel};
use std::thread;

use md5::Md5;
use sha1::Sha1;
use sha2::digest::Digest;
use sha2::{Sha256, Sha512};

/// So much is read at once.
const BLOCK: usize = 1 << 20;
/// So many blocks wait for a slow way of counting.
const WAITING: usize = 4;
/// A list of checksums is not longer than this.
const LONGEST: usize = 64 << 20;

/// A way of counting.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Hash)]
#[repr(u8)]
pub enum Way {
    /// Old and broken: somebody can make two files with the same sum. Good enough against accidents.
    Md5 = 0,
    /// The same is true for this one.
    Sha1 = 1,
    /// The usual one.
    Sha256 = 2,
    /// Longer.
    Sha512 = 3,
}

impl Way {
    /// All of them.
    pub const ALL: [Self; 4] = [Self::Md5, Self::Sha1, Self::Sha256, Self::Sha512];

    /// How many bytes such a sum has.
    pub fn length(self) -> usize {
        match self {
            Self::Md5 => 16,
            Self::Sha1 => 20,
            Self::Sha256 => 32,
            Self::Sha512 => 64,
        }
    }

    fn of_length(length: usize) -> Option<Self> {
        Self::ALL.into_iter().find(|way| way.length() == length)
    }

    /// `sha256`, as programs write it, also `SHA-256` or `SHA2-256`.
    fn of_name(name: &str) -> Option<Self> {
        let plain: String = name.chars().filter(char::is_ascii_alphanumeric).collect();
        match plain.to_ascii_lowercase().as_str() {
            "md5" => Some(Self::Md5),
            "sha1" => Some(Self::Sha1),
            "sha256" | "sha2256" => Some(Self::Sha256),
            "sha512" | "sha2512" => Some(Self::Sha512),
            _ => None,
        }
    }
}

/// The checksum of a file in one way.
#[derive(Clone, Debug, PartialEq, Eq, Hash)]
pub struct Checksum {
    way: Way,
    bytes: Vec<u8>,
}

impl Checksum {
    /// Nothing if there are not as many bytes as this way makes.
    pub fn new(way: Way, bytes: &[u8]) -> Option<Self> {
        (bytes.len() == way.length()).then(|| Self {
            way,
            bytes: bytes.to_vec(),
        })
    }

    /// How it was counted.
    pub fn way(&self) -> Way {
        self.way
    }

    /// The sum itself.
    pub fn bytes(&self) -> &[u8] {
        &self.bytes
    }

    /// Letters and digits, two for each byte.
    pub fn digits(&self) -> String {
        self.bytes
            .iter()
            .map(|byte| format!("{byte:02x}"))
            .collect()
    }

    /// Of digits alone; the length says which way it is.
    fn of_digits(digits: &[u8]) -> Option<Self> {
        let way = Way::of_length(digits.len() / 2).filter(|_| digits.len() % 2 == 0)?;
        let digit = |byte: u8| (byte as char).to_digit(16);
        let bytes: Option<Vec<u8>> = digits
            .chunks_exact(2)
            .map(|two| Some((digit(two[0])? * 16 + digit(two[1])?) as u8))
            .collect();
        bytes.map(|bytes| Self { way, bytes })
    }

    /// The one that somebody has copied from a page or a mail: `SHA256: 2C F2 …`, a line of a list, `sha256-LPJN…=` or the
    /// digits alone. Nothing if there is none, or more than one.
    pub fn find(text: &str) -> Option<Self> {
        let mut found: Vec<Self> = Vec::new();
        let mut add = |one: Option<Self>| {
            if let Some(one) = one.filter(|one| !found.contains(one)) {
                found.push(one);
            }
        };
        for word in
            text.split(|letter: char| !letter.is_ascii_alphanumeric() && !"+/=-".contains(letter))
        {
            if let Some((name, code)) = word.split_once('-') {
                if let (Some(way), Some(bytes)) = (Way::of_name(name), of_base64(code)) {
                    add((bytes.len() == way.length()).then_some(Self { way, bytes }));
                }
            }
            add(Self::of_digits(word.as_bytes()));
        }
        if found.is_empty() {
            // In pairs or groups, with spaces or colons between them.
            let words =
                text.split(|letter: char| letter.is_whitespace() || ":-=()".contains(letter));
            let digits: String = words
                .filter(|word| {
                    word.len() % 2 == 0
                        && Way::of_name(word).is_none()
                        && word.bytes().all(|byte| byte.is_ascii_hexdigit())
                })
                .collect();
            return Self::of_digits(digits.as_bytes());
        }
        (found.len() == 1).then(|| found.remove(0))
    }
}

fn of_base64(text: &str) -> Option<Vec<u8>> {
    let plain = text.trim_end_matches('=');
    let mut bytes = Vec::with_capacity(plain.len() * 3 / 4);
    let (mut held, mut bits) = (0_u32, 0);
    for letter in plain.bytes() {
        let value = match letter {
            b'A'..=b'Z' => letter - b'A',
            b'a'..=b'z' => letter - b'a' + 26,
            b'0'..=b'9' => letter - b'0' + 52,
            b'+' => 62,
            b'/' => 63,
            _ => return None,
        };
        held = (held << 6 | u32::from(value)) & 0xFFFF;
        bits += 6;
        if bits >= 8 {
            bits -= 8;
            bytes.push((held >> bits) as u8);
        }
    }
    Some(bytes)
}

/// Counts a file in several ways at once. `go_on` hears often how many bytes are done; if it says no, there is no result.
pub fn checksums(
    path: &Path,
    ways: &[Way],
    go_on: &mut dyn FnMut(u64) -> bool,
) -> io::Result<Option<Vec<Checksum>>> {
    let mut file = File::open(path)?;
    if file.metadata()?.is_dir() {
        return Err(io::ErrorKind::IsADirectory.into());
    }
    thread::scope(|scope| {
        let (senders, threads): (Vec<_>, Vec<_>) = ways
            .iter()
            .map(|&way| {
                let (sender, blocks) = sync_channel::<Arc<Vec<u8>>>(WAITING);
                let count = move || match way {
                    Way::Md5 => count::<Md5>(blocks),
                    Way::Sha1 => count::<Sha1>(blocks),
                    Way::Sha256 => count::<Sha256>(blocks),
                    Way::Sha512 => count::<Sha512>(blocks),
                };
                (sender, scope.spawn(count))
            })
            .unzip();
        // On every way out the senders go, and with them the threads.
        let done = feed(&mut file, senders, go_on)?;
        let sums = ways.iter().zip(threads).map(|(&way, thread)| {
            let bytes = thread
                .join()
                .map_err(|_| io::Error::other("a thread has failed"))?;
            Ok(Checksum { way, bytes })
        });
        let sums: io::Result<Vec<Checksum>> = sums.collect();
        Ok(if done { Some(sums?) } else { None })
    })
}

fn count<D: Digest>(blocks: std::sync::mpsc::Receiver<Arc<Vec<u8>>>) -> Vec<u8> {
    let mut sum = D::new();
    for block in blocks {
        sum.update(&*block);
    }
    sum.finalize().to_vec()
}

/// `false` if somebody has stopped it.
fn feed(
    file: &mut File,
    senders: Vec<SyncSender<Arc<Vec<u8>>>>,
    go_on: &mut dyn FnMut(u64) -> bool,
) -> io::Result<bool> {
    let mut done = 0;
    loop {
        if !go_on(done) {
            return Ok(false);
        }
        let mut block = Vec::with_capacity(BLOCK);
        let length = file.by_ref().take(BLOCK as u64).read_to_end(&mut block)?;
        if length == 0 {
            return Ok(true);
        }
        done += length as u64;
        let block = Arc::new(block);
        for sender in &senders {
            // A thread only goes away if it has failed, and that is told when it is joined.
            let _ = sender.send(block.clone());
        }
    }
}

// ---- Lists of checksums ----

/// What somebody says about a file.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Claim {
    /// The path of the file, seen from the folder of the list. Empty if the list tells only a sum.
    pub path: OsString,
    /// What it should have.
    pub sum: Checksum,
}

/// Whether a file with this name is a list of checksums: `SHA256SUMS`, `sha1sum.txt`, `film.mkv.md5`.
pub fn is_claims_name(name: &OsStr) -> bool {
    let name = name.to_string_lossy().to_ascii_lowercase();
    let plain = name.strip_suffix(".txt").unwrap_or(&name);
    let ending = plain.rsplit_once('.').map_or("", |(_, ending)| ending);
    let is_way = |word: &str| Way::of_name(word).is_some();
    is_way(ending)
        || ["sums", "sum"].iter().any(|end| {
            plain
                .strip_suffix(end)
                .is_some_and(|start| is_way(start.rsplit(['.', '-', '_']).next().unwrap_or(start)))
        })
        || plain == "checksums"
}

/// Reads a list as `sha256sum` writes it, or as BSD and macOS do. Lines that say something else are left out.
pub fn read_claims(text: &[u8]) -> Vec<Claim> {
    if text.len() > LONGEST {
        return Vec::new();
    }
    text.split(|&byte| byte == b'\n')
        .filter_map(claim_of)
        .collect()
}

fn claim_of(line: &[u8]) -> Option<Claim> {
    let line = line.strip_suffix(b"\r").unwrap_or(line);
    let line = line.strip_prefix("\u{FEFF}".as_bytes()).unwrap_or(line);
    // `SHA256 (name) = 2cf2…`
    if let Some(open) = line.windows(2).position(|two| two == b" (") {
        let end = line.windows(4).rposition(|four| four == b") = ");
        let way = std::str::from_utf8(&line[..open])
            .ok()
            .and_then(Way::of_name);
        if let (Some(way), Some(end)) = (way, end.filter(|end| *end >= open + 2)) {
            let sum = Checksum::of_digits(line[end + 4..].trim_ascii())?;
            let path = OsStr::from_bytes(&line[open + 2..end]).to_owned();
            return (sum.way == way).then_some(Claim { path, sum });
        }
    }
    // `2cf2…  name`, with a star before the name for files that are no texts. A line that begins with a backslash has a
    // name with an end of a line in it.
    let (line, is_escaped) = match line.strip_prefix(b"\\") {
        Some(rest) => (rest, true),
        None => (line, false),
    };
    let length = line
        .iter()
        .position(|byte| !byte.is_ascii_hexdigit())
        .unwrap_or(line.len());
    let sum = Checksum::of_digits(&line[..length])?;
    let name = match &line[length..] {
        [] => &[],
        [b' ', b' ' | b'*', name @ ..] => name,
        [b' ' | b'\t', name @ ..] => name.trim_ascii_start(),
        _ => return None,
    };
    let name = if is_escaped {
        unescaped(name)
    } else {
        name.to_vec()
    };
    Some(Claim {
        path: OsString::from_vec(name),
        sum,
    })
}

fn unescaped(name: &[u8]) -> Vec<u8> {
    let mut plain = Vec::with_capacity(name.len());
    let mut letters = name.iter().copied();
    while let Some(letter) = letters.next() {
        plain.push(match letter {
            b'\\' => match letters.next() {
                Some(b'n') => b'\n',
                Some(b'r') => b'\r',
                Some(other) => other,
                None => b'\\',
            },
            other => other,
        });
    }
    plain
}

/// The list that `sha256sum` and its brothers would write.
pub fn write_claims(claims: &[Claim]) -> Vec<u8> {
    let mut text = Vec::new();
    for Claim { path, sum } in claims {
        let name = path.as_bytes();
        let is_strange = name.iter().any(|byte| b"\\\n\r".contains(byte));
        if is_strange {
            text.push(b'\\');
        }
        text.extend_from_slice(sum.digits().as_bytes());
        text.extend_from_slice(b"  ");
        for &byte in name {
            match byte {
                b'\\' if is_strange => text.extend_from_slice(b"\\\\"),
                b'\n' => text.extend_from_slice(b"\\n"),
                b'\r' => text.extend_from_slice(b"\\r"),
                _ => text.push(byte),
            }
        }
        text.push(b'\n');
    }
    text
}

#[cfg(test)]
#[allow(clippy::unwrap_used)]
mod tests {
    use super::*;

    const HELLO: [&str; 4] = [
        "5d41402abc4b2a76b9719d911017c592",
        "aaf4c61ddcc5e8a2dabede0f3b482cd9aea9434d",
        "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824",
        "9b71d224bd62f3785d96d46ad3ea3d73319bfbc2890caadae2dff72519673ca72323c3d99ba5c11d7c7acc6e14b8c5da0c4663475c2e5c3a\
         def46f73bcdec043",
    ];

    fn sum(digits: &str) -> Checksum {
        Checksum::of_digits(digits.as_bytes()).unwrap()
    }

    #[test]
    fn a_file_is_counted_in_every_way() {
        let folder = tempfile::tempdir().unwrap();
        let path = folder.path().join("a");
        std::fs::write(&path, "hello").unwrap();
        let sums = checksums(&path, &Way::ALL, &mut |_| true).unwrap().unwrap();
        let digits: Vec<String> = sums.iter().map(Checksum::digits).collect();
        assert_eq!(digits, HELLO);

        // More than one block, and not a whole number of them.
        std::fs::write(&path, vec![7; BLOCK * 2 + 5]).unwrap();
        let mut heard = Vec::new();
        let sums = checksums(&path, &[Way::Sha256], &mut |done| {
            heard.push(done);
            true
        });
        let digits = Sha256::digest(vec![7; BLOCK * 2 + 5]).to_vec();
        assert_eq!(sums.unwrap().unwrap()[0].bytes(), digits);
        assert_eq!(heard.last(), Some(&(BLOCK as u64 * 2 + 5)));
        let stopped = checksums(&path, &Way::ALL, &mut |done| done == 0).unwrap();
        assert!(stopped.is_none());
        assert!(checksums(folder.path(), &Way::ALL, &mut |_| true).is_err());
        assert!(checksums(&folder.path().join("b"), &Way::ALL, &mut |_| true).is_err());
    }

    #[test]
    fn a_sum_is_found_in_what_people_copy() {
        let wanted = Some(sum(HELLO[2]));
        let spaced: Vec<&str> = HELLO[2]
            .as_bytes()
            .chunks(2)
            .map(|two| std::str::from_utf8(two).unwrap())
            .collect();
        for text in [
            HELLO[2].to_string(),
            format!("  {}\n", HELLO[2].to_uppercase()),
            format!("SHA256: {}", HELLO[2]),
            format!("{}  a file.iso", HELLO[2]),
            format!("SHA256 (a.iso) = {}", HELLO[2]),
            format!("sha256:{}", HELLO[2]),
            spaced.join(" "),
            spaced.join(":"),
            "sha256-LPJNul+wow4m6DsqxbninhsWHlwfp0JecwQzYpOLmCQ=".to_string(),
        ] {
            assert_eq!(Checksum::find(&text), wanted, "{text}");
        }
        for text in [
            "",
            "hello",
            "deadbeef",
            &HELLO[2][1..],
            &format!("{} {}", HELLO[0], HELLO[1]),
        ] {
            assert_eq!(Checksum::find(text), None, "{text}");
        }
        for digits in HELLO {
            assert_eq!(Checksum::find(digits).unwrap().digits(), digits);
        }
    }

    #[test]
    fn lists_are_read_and_written() {
        let text = format!(
            "\u{FEFF}# a remark\n{sha}  a b.iso\r\n{md5} *film.mkv\nSHA1 (x (1).txt) = {sha1}\n\\{sha}  a\\\\b\\nc\n{sha}\nSHA1 \
             (wrong) = {md5}\n\n",
            md5 = HELLO[0],
            sha1 = HELLO[1],
            sha = HELLO[2]
        );
        let claims = read_claims(text.as_bytes());
        let seen: Vec<(&str, Way)> = claims
            .iter()
            .map(|claim| (claim.path.to_str().unwrap(), claim.sum.way()))
            .collect();
        assert_eq!(
            seen,
            [
                ("a b.iso", Way::Sha256),
                ("film.mkv", Way::Md5),
                ("x (1).txt", Way::Sha1),
                ("a\\b\nc", Way::Sha256),
                ("", Way::Sha256),
            ]
        );
        assert_eq!(read_claims(&write_claims(&claims)), claims);
        let line = write_claims(&claims[..1]);
        assert_eq!(line, format!("{}  a b.iso\n", HELLO[2]).as_bytes());
    }

    #[test]
    fn lists_are_known_by_their_names() {
        for name in [
            "SHA256SUMS",
            "sha1sum.txt",
            "film.mkv.md5",
            "a.sha512",
            "MD5SUMS",
            "checksums.txt",
            "x-1.2.sha256sum",
            "ubuntu_SHA256SUMS.txt",
        ] {
            assert!(is_claims_name(name.as_ref()), "{name}");
        }
        for name in [
            "a.iso",
            "sums",
            "md5",
            "notes.txt",
            "sha256.c",
            "checksum.rs",
        ] {
            assert!(!is_claims_name(name.as_ref()), "{name}");
        }
    }
}
