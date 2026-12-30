//! Databases of SQLite: every table becomes a sheet.
//!
//! The file is only read, page by page, and never locked, so a program that uses it is not disturbed. What such a
//! program has written lately stands in a second file beside it (`-wal`) and is read too.

use std::collections::{HashMap, HashSet};
use std::ffi::OsString;
use std::fs::File;
use std::os::unix::fs::FileExt;
use std::path::Path;

use crate::page::{Page as Paper, Text};
use crate::{Document, Limits, Problem};

/// What every such file begins with.
pub(crate) const MAGIC: &[u8] = b"SQLite format 3\0";
/// Longer texts in a cell are cut.
const LONGEST_CELL: usize = 2000;
/// Tables of more columns are cut at the side.
const WIDEST: usize = 256;
/// A tree of pages is never deeper than this.
const DEEPEST: usize = 40;
/// So many pages are counted to know how many rows a table has.
const MOST_COUNTED: usize = 20_000;

pub(crate) fn read(path: &Path, limits: Limits) -> Result<Document, Problem> {
    let base = Base::open(path)?;
    let mut page = Paper::default();
    let mut tables = base.tables()?;
    tables.sort_by_key(|table| table.name.to_lowercase());
    for table in &tables {
        page.heading(2, &Text::plain(&table.name));
        let mut walk = Walk::new(&base, limits.rows);
        walk.go(table.root, 0);
        let shown = walk.rows.len();
        let head = table.columns.iter().map(|column| Text::plain(column));
        page.grid(head.collect(), walk.rows.iter().map(|row| table.cells(row)));
        if shown == 0 {
            page.paragraph(&Text::plain("(no rows)"));
        } else if shown >= limits.rows {
            let note = match base.count(table.root) {
                Some(all) if all > shown => format!("\u{2026} {shown} of {all} rows"),
                Some(_) => String::new(),
                None => format!("\u{2026} the first {shown} rows"),
            };
            if !note.is_empty() {
                page.paragraph(&Text::plain(&note));
            }
        }
        if page.len() > limits.text {
            break;
        }
    }
    if tables.is_empty() {
        page.paragraph(&Text::plain("(no tables)"));
    }
    Ok(Document {
        markdown: page.finish(),
        pictures: Vec::new(),
    })
}

// ---- Pages ----

struct Base {
    file: File,
    page_size: usize,
    /// So many bytes of a page are used.
    usable: usize,
    encoding: u32,
    /// Pages that a program has written lately, and where they are in the second file.
    lately: Option<(File, HashMap<u32, u64>)>,
    page_count: u32,
}

fn number(bytes: &[u8], at: usize, length: usize) -> Option<u32> {
    let part = bytes.get(at..at + length)?;
    Some(part.iter().fold(0, |all, byte| all << 8 | u32::from(*byte)))
}

impl Base {
    fn open(path: &Path) -> Result<Self, Problem> {
        let file = File::open(path).map_err(Problem::System)?;
        let mut head = [0; 100];
        file.read_exact_at(&mut head, 0)
            .map_err(|_| Problem::Broken)?;
        if !head.starts_with(MAGIC) {
            return Err(Problem::Broken);
        }
        let page_size = match number(&head, 16, 2) {
            Some(1) => 65_536,
            Some(size) if size >= 512 && size.is_power_of_two() => size as usize,
            _ => return Err(Problem::Broken),
        };
        let usable = page_size - usize::from(head[20]);
        if usable < 480 {
            return Err(Problem::Broken);
        }
        let length = file.metadata().map_err(Problem::System)?.len();
        let mut base = Self {
            file,
            page_size,
            usable,
            encoding: 1,
            lately: None,
            page_count: u32::try_from(length / page_size as u64).unwrap_or(u32::MAX),
        };
        let mut beside = OsString::from(path);
        beside.push("-wal");
        base.lately = File::open(beside)
            .ok()
            .and_then(|file| base.read_lately(file));
        let first = base.page(1).ok_or(Problem::Broken)?;
        base.encoding = number(&first, 56, 4).unwrap_or(1);
        Ok(base)
    }

    /// Which pages the second file has. Only what was written completely counts.
    fn read_lately(&mut self, file: File) -> Option<(File, HashMap<u32, u64>)> {
        let mut head = [0; 32];
        file.read_exact_at(&mut head, 0).ok()?;
        let is_big = match number(&head, 0, 4)? {
            0x377f_0682 => false,
            0x377f_0683 => true,
            _ => return None,
        };
        if number(&head, 8, 4)? as usize != self.page_size {
            return None;
        }
        let mut sum = summed((0, 0), &head[..24], is_big);
        if (number(&head, 24, 4)?, number(&head, 28, 4)?) != sum {
            return None;
        }
        let (mut sure, mut waiting) = (HashMap::new(), Vec::new());
        let mut frame = vec![0; 24 + self.page_size];
        let mut at = 32;
        while file.read_exact_at(&mut frame, at).is_ok() {
            if frame[8..16] != head[16..24] {
                break;
            }
            sum = summed(sum, &frame[..8], is_big);
            sum = summed(sum, &frame[24..], is_big);
            if (number(&frame, 16, 4)?, number(&frame, 20, 4)?) != sum {
                break;
            }
            waiting.push((number(&frame, 0, 4)?, at + 24));
            let count = number(&frame, 4, 4)?;
            if count != 0 {
                sure.extend(waiting.drain(..));
                self.page_count = count;
            }
            at += frame.len() as u64;
        }
        Some((file, sure))
    }

    fn page(&self, id: u32) -> Option<Vec<u8>> {
        if id == 0 || id > self.page_count {
            return None;
        }
        let mut page = vec![0; self.page_size];
        let place = self
            .lately
            .as_ref()
            .and_then(|(file, places)| Some((file, *places.get(&id)?)));
        let (file, at) = place.unwrap_or((&self.file, u64::from(id - 1) * self.page_size as u64));
        file.read_exact_at(&mut page, at).ok()?;
        Some(page)
    }

    /// The bytes of a cell that begin at `at`. What does not fit into the page stands in others.
    fn payload(&self, page: &[u8], at: usize, length: usize, is_table: bool) -> Option<Vec<u8>> {
        let usable = self.usable;
        let most = if is_table {
            usable - 35
        } else {
            (usable - 12) * 64 / 255 - 23
        };
        if length <= most {
            return Some(page.get(at..at + length)?.to_vec());
        }
        let least = (usable - 12) * 32 / 255 - 23;
        let fitting = least + (length - least) % (usable - 4);
        let here = if fitting <= most { fitting } else { least };
        let mut bytes = page.get(at..at + here)?.to_vec();
        let mut next = number(page, at + here, 4)?;
        // The rest of a very long value is of no use for a look, but the length has to stay right.
        while bytes.len() < length && bytes.len() < 1 << 20 {
            let page = self.page(next)?;
            let part = (length - bytes.len()).min(usable - 4);
            bytes.extend_from_slice(page.get(4..4 + part)?);
            next = number(&page, 0, 4)?;
        }
        Some(bytes)
    }

    fn text(&self, bytes: &[u8]) -> String {
        match self.encoding {
            2 => encoding_rs::UTF_16LE.decode(bytes).0.into_owned(),
            3 => encoding_rs::UTF_16BE.decode(bytes).0.into_owned(),
            _ => String::from_utf8_lossy(bytes).into_owned(),
        }
    }

    /// The tables that a person has made.
    fn tables(&self) -> Result<Vec<Table>, Problem> {
        let mut walk = Walk::new(self, 100_000);
        walk.go(1, 0);
        if walk.rows.is_empty() && !walk.is_fine {
            return Err(Problem::Broken);
        }
        let mut tables = Vec::new();
        for (_, row) in &walk.rows {
            let [
                Value::Text(kind),
                Value::Text(name),
                _,
                Value::Whole(root),
                Value::Text(sql),
            ] = row.as_slice()
            else {
                continue;
            };
            if kind != "table" || name.starts_with("sqlite_") || *root <= 0 {
                continue;
            }
            let Ok(root) = u32::try_from(*root) else {
                continue;
            };
            tables.push(Table::new(name, root, sql));
        }
        Ok(tables)
    }

    /// How many rows are in a tree, unless it is too large to count.
    fn count(&self, root: u32) -> Option<usize> {
        let (mut rows, mut waiting) = (0, vec![root]);
        let mut seen = HashSet::new();
        while let Some(id) = waiting.pop() {
            if !seen.insert(id) || seen.len() > MOST_COUNTED {
                return None;
            }
            let page = self.page(id)?;
            let node = Node::of(&page, id)?;
            // In the trees of a table without row numbers every page has rows.
            if node.is_leaf || !node.is_table {
                rows += node.cells.len();
            }
            waiting.extend(node.children(&page));
        }
        Some(rows)
    }
}

/// The checksum that SQLite uses there.
fn summed(before: (u32, u32), bytes: &[u8], is_big: bool) -> (u32, u32) {
    let (mut one, mut two) = before;
    for pair in bytes.chunks_exact(8) {
        let word = |at: usize| {
            let part = [pair[at], pair[at + 1], pair[at + 2], pair[at + 3]];
            if is_big {
                u32::from_be_bytes(part)
            } else {
                u32::from_le_bytes(part)
            }
        };
        one = one.wrapping_add(word(0)).wrapping_add(two);
        two = two.wrapping_add(word(4)).wrapping_add(one);
    }
    (one, two)
}

/// A number of one to nine bytes, and where the next thing begins.
fn varint(bytes: &[u8], mut at: usize) -> Option<(u64, usize)> {
    let mut value = 0;
    for count in 0..9 {
        let byte = *bytes.get(at)?;
        at += 1;
        if count == 8 {
            return Some((value << 8 | u64::from(byte), at));
        }
        value = value << 7 | u64::from(byte & 0x7f);
        if byte & 0x80 == 0 {
            break;
        }
    }
    Some((value, at))
}

/// A page of a tree.
struct Node {
    is_leaf: bool,
    /// The other kind is that of an index, which a table without row numbers has too.
    is_table: bool,
    cells: Vec<usize>,
    last: Option<u32>,
}

impl Node {
    fn of(page: &[u8], id: u32) -> Option<Self> {
        let start = if id == 1 { 100 } else { 0 };
        let (is_leaf, is_table) = match page.get(start)? {
            2 => (false, false),
            5 => (false, true),
            10 => (true, false),
            13 => (true, true),
            _ => return None,
        };
        let count = number(page, start + 3, 2)? as usize;
        let first = start + if is_leaf { 8 } else { 12 };
        let cells = (0..count).map(|cell| Some(number(page, first + cell * 2, 2)? as usize));
        Some(Self {
            is_leaf,
            is_table,
            cells: cells.collect::<Option<_>>()?,
            last: if is_leaf {
                None
            } else {
                number(page, start + 8, 4)
            },
        })
    }

    fn children(&self, page: &[u8]) -> Vec<u32> {
        if self.is_leaf {
            return Vec::new();
        }
        let all = self.cells.iter().filter_map(|cell| number(page, *cell, 4));
        all.chain(self.last).collect()
    }
}

/// Reads the rows of a tree in their order.
struct Walk<'a> {
    base: &'a Base,
    most: usize,
    rows: Vec<(i64, Vec<Value>)>,
    seen: HashSet<u32>,
    /// Whether all pages could be read.
    is_fine: bool,
}

impl<'a> Walk<'a> {
    fn new(base: &'a Base, most: usize) -> Self {
        Self {
            base,
            most,
            rows: Vec::new(),
            seen: HashSet::new(),
            is_fine: true,
        }
    }

    fn go(&mut self, id: u32, depth: usize) {
        if self.rows.len() >= self.most {
            return;
        }
        // A damaged file may lead in a circle.
        let page = (depth < DEEPEST && self.seen.insert(id))
            .then(|| self.base.page(id))
            .flatten();
        let node = page.as_ref().and_then(|page| Node::of(page, id));
        let (Some(page), Some(node)) = (page, node) else {
            self.is_fine = false;
            return;
        };
        for &cell in &node.cells {
            if !node.is_leaf {
                if let Some(child) = number(&page, cell, 4) {
                    self.go(child, depth + 1);
                }
            }
            if self.rows.len() >= self.most {
                return;
            }
            if node.is_leaf || !node.is_table {
                match self.row(&page, &node, cell) {
                    Some(row) => self.rows.push(row),
                    None => self.is_fine = false,
                }
            }
        }
        if let Some(last) = node.last {
            self.go(last, depth + 1);
        }
    }

    fn row(&self, page: &[u8], node: &Node, cell: usize) -> Option<(i64, Vec<Value>)> {
        let start = if node.is_leaf { cell } else { cell + 4 };
        let (length, mut at) = varint(page, start)?;
        let mut id = 0;
        if node.is_table {
            (id, at) = varint(page, at)?;
        }
        let length = usize::try_from(length).ok()?;
        let bytes = self.base.payload(page, at, length, node.is_table)?;
        Some((id as i64, self.values(&bytes, bytes.len() < length)?))
    }

    /// `is_cut`: the end of a very long row was not read.
    fn values(&self, bytes: &[u8], is_cut: bool) -> Option<Vec<Value>> {
        let (head, mut at) = varint(bytes, 0)?;
        let head = usize::try_from(head).ok()?;
        let mut place = head;
        let mut values = Vec::new();
        while at < head && values.len() < WIDEST {
            let (kind, next) = varint(bytes, at)?;
            at = next;
            let whole = |length: usize| {
                let part = bytes.get(place..place + length)?;
                let start = if part[0] & 0x80 == 0 { 0 } else { -1 };
                Some(
                    part.iter()
                        .fold(start, |all: i64, byte| all << 8 | i64::from(*byte)),
                )
            };
            if is_cut && place >= bytes.len() {
                values.push(Value::Text("\u{2026}".to_owned()));
                continue;
            }
            let (value, length) = match kind {
                0 => (Value::Nothing, 0),
                1..=4 => (Value::Whole(whole(kind as usize)?), kind as usize),
                5 => (Value::Whole(whole(6)?), 6),
                6 => (Value::Whole(whole(8)?), 8),
                7 => (Value::Real(f64::from_bits(whole(8)? as u64)), 8),
                8 => (Value::Whole(0), 0),
                9 => (Value::Whole(1), 0),
                10 | 11 => return None,
                _ => {
                    let length = usize::try_from((kind - 12) / 2).ok()?;
                    let end = place.saturating_add(length).min(bytes.len());
                    let part = bytes.get(place.min(end)..end)?;
                    if kind % 2 == 0 {
                        (Value::Bytes(length), length)
                    } else {
                        let part = &part[..part.len().min(LONGEST_CELL * 4)];
                        (Value::Text(self.base.text(part)), length)
                    }
                }
            };
            values.push(value);
            place = place.saturating_add(length);
        }
        Some(values)
    }
}

#[derive(Debug, PartialEq)]
enum Value {
    Nothing,
    Whole(i64),
    Real(f64),
    Text(String),
    /// Only how many there are.
    Bytes(usize),
}

impl Value {
    fn written(&self) -> Text {
        match self {
            Self::Nothing => Text::default(),
            Self::Whole(number) => Text::plain(&number.to_string()),
            Self::Real(number) => Text::plain(&number.to_string()),
            Self::Text(text) if text.chars().nth(LONGEST_CELL).is_some() => {
                let start: String = text.chars().take(LONGEST_CELL).collect();
                Text::plain(&(start + "\u{2026}"))
            }
            Self::Text(text) => Text::plain(text),
            Self::Bytes(1) => Text::plain("(1 byte)"),
            Self::Bytes(count) => Text::plain(&format!("({count} bytes)")),
        }
    }
}

// ---- What a table looks like ----

struct Table {
    name: String,
    root: u32,
    columns: Vec<String>,
    /// For each column its place in a row of the file. `None`: it is not written there.
    places: Vec<Option<usize>>,
    /// The column that is the number of the row itself.
    row_number: Option<usize>,
}

impl Table {
    /// `sql` is the command that has made the table.
    fn new(name: &str, root: u32, sql: &str) -> Self {
        let words = words_of(sql);
        let open = words.iter().position(|word| *word == Word::Sign('('));
        let (mut parts, mut depth) = (vec![Vec::new()], 0);
        let mut rest: &[Word] = &[];
        for (at, word) in words
            .iter()
            .enumerate()
            .skip(open.map_or(words.len(), |at| at + 1))
        {
            match word {
                Word::Sign('(') => depth += 1,
                Word::Sign(')') if depth == 0 => {
                    rest = &words[at + 1..];
                    break;
                }
                Word::Sign(')') => depth -= 1,
                Word::Sign(',') if depth == 0 => {
                    parts.push(Vec::new());
                    continue;
                }
                _ => {}
            }
            if let Some(part) = parts.last_mut() {
                part.push(word.clone());
            }
        }
        let is_without_numbers = has(rest, &["without", "rowid"]);
        let (mut columns, mut stored) = (Vec::new(), Vec::new());
        let mut keys: Vec<String> = Vec::new();
        let mut row_number = None;
        let is_whole = |part: &[Word]| part.get(1).is_some_and(|kind| kind.is("integer"));
        for part in &parts {
            let starts = ["constraint", "primary", "unique", "check", "foreign"];
            if part
                .first()
                .is_some_and(|first| starts.iter().any(|word| first.is(word)))
            {
                if let Some(at) = place(part, &["primary", "key"]) {
                    keys = names_in(&part[at + 2..]);
                    let is_key = |part: &&Vec<Word>| {
                        keys.len() == 1 && part.first().is_some_and(|word| word.is(&keys[0]))
                    };
                    let is_number = parts.iter().find(is_key).is_some_and(|part| is_whole(part));
                    row_number = is_number
                        .then(|| {
                            columns
                                .iter()
                                .position(|own: &String| own.eq_ignore_ascii_case(&keys[0]))
                        })
                        .flatten();
                }
                continue;
            }
            let Some(Word::Name(column) | Word::Plain(column)) = part.first() else {
                continue;
            };
            if has(part, &["primary", "key"]) {
                keys = vec![column.clone()];
                // With DESC it is not the number of the row, which is a mistake of an old version.
                if is_whole(part) && !has(part, &["key", "desc"]) {
                    row_number = Some(columns.len());
                }
            }
            // Its value is worked out whenever somebody asks.
            let is_worked_out = part
                .windows(2)
                .any(|two| two[0].is("as") && two[1] == Word::Sign('('));
            stored.push(!is_worked_out || has(part, &["stored"]));
            columns.push(column.clone());
        }
        // Without row numbers the columns of the key come first.
        let mut order: Vec<usize> = (0..columns.len()).filter(|at| stored[*at]).collect();
        if is_without_numbers {
            row_number = None;
            let rank = |at: &usize| {
                keys.iter()
                    .position(|key| key.eq_ignore_ascii_case(&columns[*at]))
                    .unwrap_or(keys.len())
            };
            order.sort_by_key(rank);
        }
        let places = (0..columns.len())
            .map(|column| order.iter().position(|at| *at == column))
            .collect();
        Self {
            name: name.to_owned(),
            root,
            columns,
            places,
            row_number,
        }
    }

    fn cells(&self, (id, values): &(i64, Vec<Value>)) -> Vec<Text> {
        if self.columns.is_empty() {
            return values.iter().map(Value::written).collect();
        }
        let cell = |(column, place): (usize, &Option<usize>)| {
            if self.row_number == Some(column) {
                return Text::plain(&id.to_string());
            }
            match place.and_then(|place| values.get(place)) {
                Some(value) => value.written(),
                None => Text::default(),
            }
        };
        self.places.iter().enumerate().map(cell).collect()
    }
}

#[derive(Clone, Debug, PartialEq)]
enum Word {
    /// As it stands there.
    Plain(String),
    /// In some kind of quotes.
    Name(String),
    Sign(char),
}

impl Word {
    fn is(&self, word: &str) -> bool {
        matches!(self, Self::Plain(own) | Self::Name(own) if own.eq_ignore_ascii_case(word))
    }
}

fn place(words: &[Word], wanted: &[&str]) -> Option<usize> {
    words.windows(wanted.len()).position(|some| {
        some.iter()
            .zip(wanted)
            .all(|(word, wanted)| matches!(word, Word::Plain(_)) && word.is(wanted))
    })
}

fn has(words: &[Word], wanted: &[&str]) -> bool {
    place(words, wanted).is_some()
}

/// The first word of each part in brackets.
fn names_in(words: &[Word]) -> Vec<String> {
    let mut names = Vec::new();
    let mut is_first = false;
    for word in words {
        match word {
            Word::Sign('(' | ',') => is_first = true,
            Word::Sign(')') => break,
            Word::Plain(name) | Word::Name(name) if is_first => {
                names.push(name.clone());
                is_first = false;
            }
            _ => {}
        }
    }
    names
}

fn words_of(sql: &str) -> Vec<Word> {
    let mut words = Vec::new();
    let mut letters = sql.chars().peekable();
    while let Some(letter) = letters.next() {
        match letter {
            _ if letter.is_whitespace() => {}
            '-' if letters.peek() == Some(&'-') => {
                letters.by_ref().find(|letter| *letter == '\n');
            }
            '/' if letters.peek() == Some(&'*') => {
                letters.next();
                let mut before = ' ';
                letters.by_ref().find(|letter| {
                    let is_end = before == '*' && *letter == '/';
                    before = *letter;
                    is_end
                });
            }
            '"' | '`' | '\'' | '[' => {
                let end = if letter == '[' { ']' } else { letter };
                let mut name = String::new();
                while let Some(letter) = letters.next() {
                    if letter == end && (end == ']' || letters.next_if_eq(&end).is_none()) {
                        break;
                    }
                    name.push(letter);
                }
                words.push(Word::Name(name));
            }
            _ if letter.is_alphanumeric() || letter == '_' || !letter.is_ascii() => {
                let mut word = letter.to_string();
                let goes_on = |letter: &char| {
                    letter.is_alphanumeric() || "_$".contains(*letter) || !letter.is_ascii()
                };
                while let Some(letter) = letters.next_if(goes_on) {
                    word.push(letter);
                }
                words.push(Word::Plain(word));
            }
            sign => words.push(Word::Sign(sign)),
        }
    }
    words
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_command_tells_the_columns() {
        let table = |sql: &str| Table::new("t", 2, sql);
        let one = table(
            "CREATE TABLE \"a (b)\" (id INTEGER PRIMARY KEY, -- with, a remark\n [first name] TEXT DEFAULT 'a,b', \
             `x``y` DECIMAL(10,2) CHECK (x > 0), /* no, */ total INT AS (id * 2), kept AS (id) STORED, \
             FOREIGN KEY (id) REFERENCES b(id))",
        );
        assert_eq!(one.columns, ["id", "first name", "x`y", "total", "kept"]);
        assert_eq!(one.places, [Some(0), Some(1), Some(2), None, Some(3)]);
        assert_eq!(one.row_number, Some(0));
        let two = table("create table t(a, b text, c int, primary key (c, a)) without rowid");
        assert_eq!(two.places, [Some(1), Some(2), Some(0)]);
        assert_eq!(two.row_number, None);
        assert_eq!(table("CREATE TABLE t(a INT PRIMARY KEY)").row_number, None);
        assert_eq!(
            table("CREATE TABLE t(b, a INTEGER, PRIMARY KEY(a))").row_number,
            Some(1)
        );
        assert_eq!(
            table("CREATE TABLE t(a INTEGER, PRIMARY KEY(a DESC))").row_number,
            Some(0)
        );
        assert_eq!(
            table("CREATE TABLE t(a INTEGER PRIMARY KEY DESC)").row_number,
            None
        );
        assert_eq!(table("nonsense").columns.len(), 0);
    }

    #[test]
    fn numbers_of_several_bytes() {
        assert_eq!(varint(&[0x7f], 0), Some((127, 1)));
        assert_eq!(varint(&[0x81, 0], 0), Some((128, 2)));
        assert_eq!(varint(&[0xff; 9], 0), Some((u64::MAX, 9)));
        assert_eq!(varint(&[0x80], 0), None);
    }
}
