//! What a word on the screen points to: an address, or a file that is there.
//!
//! Looking has two halves. The first one only reads the text and makes guesses; it is quick. The second one asks
//! the disk which guess is right. That can take long in a network folder, so [`Guesses`] can go to another
//! thread for it.

use std::ffi::OsString;
use std::fs;
use std::ops::Range;
use std::os::unix::ffi::OsStringExt;
use std::path::{Path, PathBuf};

/// How many words to the left and to the right may belong to the same name. Names with blanks have no other
/// sign of where they begin.
const MOST_WORDS: usize = 7;

/// What a program may have opened by a click. Others, such as `javascript:`, are never offered.
const SCHEMES: [&str; 5] = ["https://", "http://", "ftp://", "mailto:", "file://"];

/// Where a link leads.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Target {
    /// For the browser or the mail program.
    Address(String),
    /// A file or folder that exists, and the line that was named after it, as compilers do.
    File {
        /// Absolute.
        path: PathBuf,
        /// Counted from 1.
        line: Option<u32>,
    },
}

/// A link, and which letters of the text it covers.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Found {
    /// Where it leads.
    pub target: Target,
    /// Counted in letters.
    pub letters: Range<usize>,
}

/// What a piece of text could mean, the best guess first.
#[derive(Clone, Debug, Default)]
pub struct Guesses {
    guesses: Vec<Found>,
}

impl Guesses {
    pub fn is_empty(&self) -> bool {
        self.guesses.is_empty()
    }

    /// The first guess that is right. This asks the disk.
    pub fn check(self) -> Option<Found> {
        self.guesses.into_iter().find(|guess| match &guess.target {
            Target::Address(_) => true,
            // A link that leads nowhere is still something to see.
            Target::File { path, .. } => fs::symlink_metadata(path).is_ok(),
        })
    }

    /// For a link that a program has marked itself, whatever its text says.
    pub fn marked(address: &str, letters: Range<usize>) -> Self {
        let target = match address.strip_prefix("file://") {
            Some(rest) => local_file(rest).map(|path| Target::File { path, line: None }),
            None => is_offered(address).then(|| Target::Address(address.to_owned())),
        };
        Self {
            guesses: target
                .map(|target| Found { target, letters })
                .into_iter()
                .collect(),
        }
    }

    /// For the letter `at` of a text. `folder` is where names without a folder are looked for; without it only
    /// addresses are found.
    pub fn at(text: &[char], at: usize, folder: Option<&Path>, home: &Path) -> Self {
        let Some(at) = letter_near(text, at) else {
            return Self::default();
        };
        let start = text[..at]
            .iter()
            .rposition(|letter| letter.is_whitespace())
            .map_or(0, |blank| blank + 1);
        let word = start..end_of_word(text, at);
        if let Some(found) = address_in(text, &word, at) {
            return Self {
                guesses: vec![found],
            };
        }
        let mut guesses = Vec::new();
        if let Some(folder) = folder {
            for range in with_neighbours(text, word) {
                files_in(text, range, folder, home, &mut guesses);
            }
            // The mouse is on none of the letters that a guess has dropped.
            guesses.retain(|guess| guess.letters.contains(&at));
        }
        Self { guesses }
    }
}

/// A single blank inside of a name belongs to it.
fn letter_near(text: &[char], at: usize) -> Option<usize> {
    let is_letter = |place: usize| text.get(place).is_some_and(|it| !it.is_whitespace());
    if is_letter(at) {
        Some(at)
    } else {
        (at > 0 && is_letter(at - 1) && is_letter(at + 1)).then(|| at - 1)
    }
}

fn end_of_word(text: &[char], at: usize) -> usize {
    text[at..]
        .iter()
        .position(|letter| letter.is_whitespace())
        .map_or(text.len(), |blank| at + blank)
}

fn is_offered(address: &str) -> bool {
    SCHEMES.iter().any(|scheme| {
        address
            .get(..scheme.len())
            .is_some_and(|start| start.eq_ignore_ascii_case(scheme))
    }) && !address.chars().any(char::is_control)
}

// ---- Addresses ---------------------------------------------------------------------------------

fn address_in(text: &[char], word: &Range<usize>, at: usize) -> Option<Found> {
    let starts_here = |place: &usize| {
        SCHEMES.iter().any(|scheme| {
            let mut letters = text[*place..word.end].iter();
            scheme.chars().all(|wanted| {
                letters
                    .next()
                    .is_some_and(|letter| letter.eq_ignore_ascii_case(&wanted))
            })
        })
    };
    let mut starts = (word.start..=at).rev().filter(starts_here);
    let mut start = starts.next()?;
    // An address can have another one in it: https://archive.example/https://example.org
    for before in starts {
        if !matches!(text[start - 1], '/' | '=') {
            break;
        }
        start = before;
    }
    let mut end = start;
    let (mut round, mut square) = (0, 0);
    for letter in &text[start..word.end] {
        match letter {
            '(' => round += 1,
            '[' => square += 1,
            ')' => round -= 1,
            ']' => square -= 1,
            _ => {}
        }
        // What belongs to the text around it, and not to the address.
        let is_end = matches!(letter, '<' | '>' | '"' | '\'' | '`' | '{' | '}' | '|');
        if is_end || round < 0 || square < 0 {
            break;
        }
        end += 1;
    }
    let is_sign = |letter: char| matches!(letter, '.' | ',' | ';' | ':' | '!' | '?' | '*');
    while end > start && is_sign(text[end - 1]) {
        end -= 1;
    }
    let address: String = text[start..end].iter().collect();
    let has_more = SCHEMES
        .iter()
        .all(|scheme| address.len() > scheme.len() || !address.eq_ignore_ascii_case(scheme));
    if at >= end || !has_more {
        return None;
    }
    let target = match address.strip_prefix("file://") {
        Some(rest) => Target::File {
            path: local_file(rest)?,
            line: None,
        },
        None => Target::Address(address),
    };
    Some(Found {
        target,
        letters: start..end,
    })
}

/// The path of an address after `file://`, if it means this computer.
fn local_file(rest: &str) -> Option<PathBuf> {
    let (host, path) = rest.split_at(rest.find('/')?);
    let own = rustix::system::uname();
    let is_here = host.is_empty()
        || host.eq_ignore_ascii_case("localhost")
        || own.nodename().to_bytes() == host.as_bytes();
    let path = PathBuf::from(OsString::from_vec(decoded(path.as_bytes())));
    is_here.then_some(path)
}

/// `%20` is a blank.
fn decoded(text: &[u8]) -> Vec<u8> {
    let digit = |place: usize| {
        let letter = char::from(*text.get(place)?);
        letter
            .to_digit(16)
            .and_then(|digit| u8::try_from(digit).ok())
    };
    let mut bytes = Vec::with_capacity(text.len());
    let mut at = 0;
    while at < text.len() {
        match (text[at], digit(at + 1), digit(at + 2)) {
            (b'%', Some(high), Some(low)) => {
                bytes.push(high * 16 + low);
                at += 3;
            }
            (byte, _, _) => {
                bytes.push(byte);
                at += 1;
            }
        }
    }
    bytes
}

// ---- Files -------------------------------------------------------------------------------------

/// The word together with its neighbours, the longest text first. Two blanks separate columns, so nothing
/// goes across them.
fn with_neighbours(text: &[char], word: Range<usize>) -> Vec<Range<usize>> {
    let mut starts = vec![word.start];
    while starts.len() <= MOST_WORDS {
        let start = starts[starts.len() - 1];
        if start < 2 || text[start - 1] != ' ' || text[start - 2].is_whitespace() {
            break;
        }
        let before = text[..start - 1]
            .iter()
            .rposition(|letter| letter.is_whitespace());
        starts.push(before.map_or(0, |blank| blank + 1));
    }
    let mut ends = vec![word.end];
    while ends.len() <= MOST_WORDS {
        let end = ends[ends.len() - 1];
        if text.get(end) != Some(&' ') || text.get(end + 1).is_none_or(|it| it.is_whitespace()) {
            break;
        }
        ends.push(end_of_word(text, end + 1));
    }
    let mut ranges: Vec<_> = starts
        .iter()
        .flat_map(|&start| ends.iter().map(move |&end| start..end))
        .collect();
    ranges.sort_by_key(|range| std::cmp::Reverse(range.len()));
    ranges
}

/// Everything that this text could name.
fn files_in(
    text: &[char],
    range: Range<usize>,
    folder: &Path,
    home: &Path,
    guesses: &mut Vec<Found>,
) {
    let mut add = |range: Range<usize>, name: &[char], line: Option<u32>| {
        // "..", "/" and "~" are in too many texts that mean something else.
        if !name.iter().any(|it| !matches!(it, '.' | '/' | '~' | '-')) || name.contains(&'\0') {
            return;
        }
        let name: String = name.iter().collect();
        let mut push = |path: PathBuf| {
            guesses.push(Found {
                target: Target::File { path, line },
                letters: range.clone(),
            });
        };
        match name.strip_prefix("~/") {
            Some(rest) => push(home.join(rest)),
            None => push(folder.join(&name)),
        }
        // As git writes them: a/src/main.rs and b/src/main.rs.
        if let Some(rest) = name.strip_prefix("a/").or_else(|| name.strip_prefix("b/")) {
            push(folder.join(rest));
        }
    };
    let trimmed = without_signs(text, range.clone());
    for range in [range.clone(), trimmed.clone()] {
        let name = &text[range.clone()];
        add(range.clone(), name, None);
        if name.contains(&'\\') {
            add(range, &unescaped(name), None);
        }
    }
    if let Some((end, line)) = line_after(text, trimmed.clone()) {
        let name = trimmed.start..end;
        let name = &text[without_signs(text, name)];
        add(trimmed, name, Some(line));
    }
}

/// Without quotes, brackets and the signs of a sentence around it.
fn without_signs(text: &[char], mut range: Range<usize>) -> Range<usize> {
    let is_before = |it: char| {
        matches!(
            it,
            '"' | '\'' | '`' | '(' | '[' | '{' | '<' | '“' | '‘' | '='
        )
    };
    let is_after = |it: char| {
        matches!(
            it,
            '"' | '\''
                | '`'
                | ')'
                | ']'
                | '}'
                | '>'
                | '”'
                | '’'
                | ','
                | ';'
                | ':'
                | '.'
                | '!'
                | '?'
        )
    };
    while range.start < range.end && is_before(text[range.start]) {
        range.start += 1;
    }
    while range.start < range.end && is_after(text[range.end - 1]) {
        range.end -= 1;
    }
    range
}

/// Finds `:12` or `:12:5` at the end. Returns where it begins, and the line.
fn line_after(text: &[char], range: Range<usize>) -> Option<(usize, u32)> {
    let number_before = |end: usize| {
        let start = text[range.start..end]
            .iter()
            .rposition(|letter| !letter.is_ascii_digit())?
            + range.start;
        let number: String = text[start + 1..end].iter().collect();
        (text[start] == ':' && start > range.start)
            .then(|| number.parse::<u32>().ok())
            .flatten()
            .map(|number| (start, number))
    };
    let last = number_before(range.end)?;
    Some(number_before(last.0).unwrap_or(last))
}

/// `My\ File` is "My File" for a shell.
fn unescaped(name: &[char]) -> Vec<char> {
    let mut letters = name.iter();
    let mut plain = Vec::with_capacity(name.len());
    while let Some(&letter) = letters.next() {
        plain.push(match letter {
            '\\' => letters.next().copied().unwrap_or('\\'),
            _ => letter,
        });
    }
    plain
}

#[cfg(test)]
mod tests {
    use super::*;

    fn world() -> tempfile::TempDir {
        let world = tempfile::tempdir().unwrap();
        for name in [
            "Coast, the lighthouse in the rain.jpg",
            "Coast,",
            "notes.txt",
            "notes",
            "src/main.rs",
            "it's (new).txt",
            "12",
        ] {
            let path = world.path().join(name);
            fs::create_dir_all(path.parent().unwrap()).unwrap();
            fs::write(path, "").unwrap();
        }
        world
    }

    /// Looks at the letter in the text that `mark` begins with, and tells what is covered and where it leads.
    fn look(world: &Path, text: &str, mark: &str) -> Option<(String, Target)> {
        let letters: Vec<char> = text.chars().collect();
        let at = text[..text.find(mark).unwrap()].chars().count();
        let found = Guesses::at(&letters, at, Some(world), world).check()?;
        Some((letters[found.letters].iter().collect(), found.target))
    }

    fn file(world: &Path, text: &str, mark: &str) -> Option<(String, String, Option<u32>)> {
        match look(world, text, mark)? {
            (letters, Target::File { path, line }) => {
                let name = path.strip_prefix(world).unwrap().to_str().unwrap();
                Some((letters, name.to_owned(), line))
            }
            (_, Target::Address(address)) => panic!("{address}"),
        }
    }

    #[test]
    fn names_are_found() {
        let world = world();
        let world = world.path();
        let same = |name: &str| Some((name.to_owned(), name.to_owned(), None));
        assert_eq!(file(world, "notes.txt", "notes"), same("notes.txt"));
        assert_eq!(
            file(world, "12  src  notes  notes.txt", "notes"),
            same("notes")
        );
        assert_eq!(file(world, "12  src  notes  notes.txt", "rc"), same("src"));
        assert_eq!(file(world, "nothing here", "here"), None);
        assert_eq!(file(world, "a .. b", ".."), None);
        assert_eq!(file(world, "one  two", "  two"), None);
        assert_eq!(file(world, "", ""), None);
        // Not in this sentence.
        assert_eq!(file(world, "main.rs", "main"), None);
    }

    #[test]
    fn names_may_have_blanks_and_signs() {
        let world = world();
        let world = world.path();
        let coast = "Coast, the lighthouse in the rain.jpg";
        let same = |name: &str| Some((name.to_owned(), name.to_owned(), None));
        let list = format!("-rw-r--r-- 1 me me 215 Dec 29 20:30 {coast}");
        for mark in ["Coast", "the", "lighthouse", " in", "rain", ".jpg"] {
            assert_eq!(file(world, &list, mark), same(coast), "{mark}");
        }
        assert_eq!(file(world, "it's (new).txt", "new"), same("it's (new).txt"));
        let quoted = Some((coast.to_owned(), coast.to_owned(), None));
        assert_eq!(file(world, &format!("'{coast}'  12"), "house"), quoted);
        let escaped = r"rm Coast,\ the\ lighthouse\ in\ the\ rain.jpg";
        let (letters, name, _) = file(world, escaped, "house").unwrap();
        assert_eq!((letters.as_str(), name.as_str()), (&escaped[3..], coast));
    }

    #[test]
    fn signs_around_a_name_do_not_belong_to_it() {
        let world = world();
        let world = world.path();
        for text in [
            "look at (notes.txt).",
            "\"notes.txt\", and",
            "is it notes.txt?",
            "FILE=notes.txt",
            "“notes.txt”",
        ] {
            let name = Some(("notes.txt".to_owned(), "notes.txt".to_owned(), None));
            // The whole word "FILE=notes.txt" is not taken apart in the middle.
            let wanted = if text.contains('=') { None } else { name };
            assert_eq!(file(world, text, "notes"), wanted, "{text}");
        }
        assert_eq!(file(world, "look at (notes.txt).", "("), None);
    }

    #[test]
    fn a_line_can_be_named() {
        let world = world();
        let world = world.path();
        let main =
            |letters: &str, line| Some((letters.to_owned(), "src/main.rs".to_owned(), Some(line)));
        let text = "error --> src/main.rs:12:5: no such thing";
        assert_eq!(file(world, text, "main"), main("src/main.rs:12:5", 12));
        assert_eq!(
            file(world, "src/main.rs:7", "src"),
            main("src/main.rs:7", 7)
        );
        assert_eq!(file(world, "src/main.rs:x", "src"), None);
        assert_eq!(file(world, "src/main.rs:99999999999", "src"), None);
        let (_, name, line) = file(world, "+++ b/src/main.rs", "main").unwrap();
        assert_eq!((name.as_str(), line), ("src/main.rs", None));
    }

    #[test]
    fn folders_are_where_they_are_meant() {
        let world = world();
        let world = world.path();
        let whole = format!("cat {}/src/main.rs", world.display());
        assert_eq!(file(world, &whole, "main").unwrap().1, "src/main.rs");
        assert_eq!(
            file(world, "~/src/main.rs", "main").unwrap().1,
            "src/main.rs"
        );
        assert_eq!(file(world, "~", "~"), None);
        assert_eq!(
            file(world, "./src/main.rs", "main").unwrap().1,
            "src/main.rs"
        );
        // Without a folder there are only addresses.
        let letters: Vec<char> = whole.chars().collect();
        assert_eq!(Guesses::at(&letters, 6, None, world).check(), None);
    }

    #[test]
    fn addresses_are_found() {
        let world = world();
        let world = world.path();
        for (text, wanted) in [
            (
                "see https://example.org/a?b=c#d.",
                "https://example.org/a?b=c#d",
            ),
            ("(https://example.org/a_(b))", "https://example.org/a_(b)"),
            ("<HTTP://example.org>", "HTTP://example.org"),
            ("url=\"http://example.org/x\",", "http://example.org/x"),
            (
                "https://a.example/https://b.example",
                "https://a.example/https://b.example",
            ),
            (
                "[a](https://a.example/a)[b](https://b.example/bbb)",
                "https://b.example/bbb",
            ),
            (
                "[a](https://a.example/aaa)[b](https://b.example/b)",
                "https://a.example/aaa",
            ),
            ("[x](https://example.org/x)", "https://example.org/x"),
            ("mailto:somebody@example.org", "mailto:somebody@example.org"),
        ] {
            let wanted = (wanted.to_owned(), Target::Address(wanted.to_owned()));
            let mark = &wanted.0[wanted.0.len() - 3..];
            assert_eq!(look(world, text, mark), Some(wanted.clone()), "{text}");
        }
        for text in ["https://", "javascript:alert(1)", "xhttps:/example"] {
            assert_eq!(look(world, text, &text[2..]), None, "{text}");
        }
        assert_eq!(look(world, "x(https://example.org)", "x("), None);
    }

    #[test]
    fn programs_can_mark_links() {
        let world = world();
        let world = world.path();
        let coast = world.join("Coast, the lighthouse in the rain.jpg");
        let path = coast.to_str().unwrap().replace(' ', "%20");
        let own = rustix::system::uname();
        let own = own.nodename().to_str().unwrap();
        for host in ["", "localhost", own] {
            let found = Guesses::marked(&format!("file://{host}{path}"), 2..5).check();
            let target = Target::File {
                path: coast.clone(),
                line: None,
            };
            assert_eq!(
                found,
                Some(Found {
                    target,
                    letters: 2..5
                }),
                "{host}"
            );
        }
        let elsewhere = format!("file://elsewhere.example{path}");
        assert_eq!(Guesses::marked(&elsewhere, 0..1).check(), None);
        assert_eq!(Guesses::marked("file:///not/there", 0..1).check(), None);
        assert_eq!(Guesses::marked("javascript:alert(1)", 0..1).check(), None);
        let web = Guesses::marked("https://example.org/%20", 0..1)
            .check()
            .unwrap();
        assert_eq!(
            web.target,
            Target::Address("https://example.org/%20".to_owned())
        );
        assert_eq!(decoded(b"%4a%zz%4"), b"J%zz%4");
    }
}
