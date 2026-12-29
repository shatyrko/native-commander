//! What every job did, written down while it does it.
//!
//! Each job has a file of its own in the state folder. The names of the files are growing numbers, so
//! their order is the history. A job holds a lock on its file while it works: a file without an end and
//! without a lock belongs to a job that a crash cut off.
//!
//! A file is a list of lines, only ever added to. A line starts with a checksum of the rest, so a line
//! that a crash cut in the middle is recognised and ignored. Every line stands for itself, with full
//! paths: losing one loses nothing else.
//!
//! A fact is written **before** it is made true, together with the number (inode) of the file. After a
//! crash one look at the disk says whether the last facts really happened.

use std::collections::HashMap;
use std::ffi::{OsStr, OsString};
use std::fs::{self, DirBuilder, File, OpenOptions};
use std::io::{self, Read, Seek, SeekFrom, Write};
use std::ops::Range;
use std::os::unix::ffi::{OsStrExt, OsStringExt};
use std::os::unix::fs::{DirBuilderExt, OpenOptionsExt};
use std::path::{Path, PathBuf};
use std::str::FromStr;

use rustix::fs::{FlockOperation, flock};

use super::sys::Item;
use super::trash::Place;
use super::types::{Answer, Check, JobKind, Manner, ModeChange};
use super::volume::Attached;
use crate::entry::Timestamp;

/// A job that writes more than this keeps working but can no longer be undone.
const LARGEST_FILE: u64 = 128 << 20;
/// Old jobs are forgotten when all files together are larger than this ...
const LARGEST_SUM: u64 = 64 << 20;
/// ... or more than this.
const MOST_FILES: usize = 500;

/// Something that changed on the disk. Each has an opposite, and a job that undoes writes facts again,
/// so undoing it is the redo.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Fact {
    /// A finished file or link got its name. Undone by moving it to the trash.
    Placed { path: PathBuf, item: Item },
    /// The source of a placed file was removed, which makes it a move to another disk.
    SourceGone { from: PathBuf, to: PathBuf },
    /// A folder was made. Undone by removing it if it is empty.
    MadeFolder { path: PathBuf, inode: u64 },
    /// An empty file was made. Undone by removing it if it is still empty.
    MadeFile { path: PathBuf, item: Item },
    /// Something was renamed or moved within one file system.
    Moved {
        from: PathBuf,
        to: PathBuf,
        item: Item,
    },
    /// Two names changed places. The numbers say which file has which name afterwards.
    Swapped {
        a: PathBuf,
        b: PathBuf,
        inode_a: u64,
        inode_b: u64,
    },
    /// Something went to the trash. Undone by bringing it back.
    Trashed {
        from: PathBuf,
        file: PathBuf,
        info: PathBuf,
        item: Item,
    },
    /// An empty folder was removed.
    RemovedFolder {
        path: PathBuf,
        mode: u32,
        modified: Timestamp,
    },
    /// An empty file was removed.
    RemovedFile { path: PathBuf, mode: u32 },
    /// Permissions were changed.
    Mode {
        path: PathBuf,
        inode: u64,
        before: u32,
        after: u32,
    },
}

/// What a job is about.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Header {
    pub kind: JobKind,
    /// Marks the unfinished files of this job.
    pub token: String,
    /// When it started, in seconds since 1970.
    pub started: u64,
    pub items: u64,
    pub first_name: OsString,
    /// The number of the job whose facts this one turns back.
    pub undoes: Option<u64>,
    /// Which run of the system it was. After a restart, files that the disk had not confirmed may be
    /// damaged. Empty if not known.
    pub boot: String,
}

/// One item that a person selected.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Selected {
    pub path: PathBuf,
    /// Where it goes: the folder and the name there. Not for jobs that go nowhere.
    pub goal: Option<(PathBuf, OsString)>,
    /// What it was when the job started.
    pub item: Option<Item>,
}

/// How a job ended.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum End {
    Done,
    Failed,
    Cancelled,
}

/// One decision about a taken name: the target, the answer, and what the target was then.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Decided {
    pub target: PathBuf,
    pub answer: Answer,
    pub item: Item,
}

/// The beginning of a large file that is safe at the destination, under an unfinished name.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Part {
    pub path: PathBuf,
    /// The source as it was then.
    pub source: Item,
    /// How many bytes are safe.
    pub bytes: u64,
}

/// A journal, read completely.
#[derive(Clone, Debug)]
pub struct Record {
    pub header: Header,
    pub selected: Vec<Selected>,
    pub decided: Vec<Decided>,
    /// Sources that got another name than expected: the source and its full new path.
    pub aliases: Vec<(PathBuf, PathBuf)>,
    /// Folders in which something unfinished may be.
    pub folders: Vec<PathBuf>,
    /// What came back from the trash last, and from where. Its description may still be there.
    pub restoring: Option<(PathBuf, Place)>,
    /// Something new that was announced and has no fact yet.
    pub making: Option<PathBuf>,
    /// `None` for facts that did not become true.
    pub facts: Vec<Option<Fact>>,
    /// All facts before this one were safe on the disk.
    pub durable: usize,
    /// The first fact inside a folder that was to replace another one and was not finished.
    pub unfinished_whole: Option<(usize, PathBuf)>,
    /// Whether a person agreed to lose what is replaced where there is no trash.
    pub replace_for_good: bool,
    /// How a copy or a move was wanted.
    pub manner: Manner,
    /// Which permissions were wanted.
    pub mode: ModeChange,
    /// The volumes that the job needs.
    pub volumes: Vec<Attached>,
    /// Whether one of them went away in the middle. Then it may have lost what it had not confirmed.
    pub was_away: bool,
    /// Large files that can be continued, by their source.
    pub parts: HashMap<PathBuf, Part>,
    /// Whether facts are missing because there were too many.
    pub incomplete: bool,
    pub end: Option<End>,
}

/// The first and the last line of a journal, enough for the history.
#[derive(Clone, Debug)]
pub struct Peek {
    pub number: u64,
    pub header: Header,
    /// The first item that a person had selected.
    pub first: Option<Selected>,
    pub end: Option<End>,
    /// Whether there is something to undo.
    pub can_undo: bool,
}

/// Everything that is known when a job begins.
#[derive(Debug)]
pub struct Start<'a> {
    pub header: &'a Header,
    pub selected: &'a [Selected],
    pub decided: &'a [Decided],
    /// A person agreed to lose what is replaced where there is no trash.
    pub replace_for_good: bool,
    /// Only for a copy or a move.
    pub manner: Option<&'a Manner>,
    /// Only for a change of permissions.
    pub mode: Option<ModeChange>,
}

/// The folder with all journals.
#[derive(Clone, Debug)]
pub struct Library {
    folder: PathBuf,
}

impl Library {
    pub fn open(state_folder: &Path) -> io::Result<Self> {
        let folder = state_folder.join("jobs");
        DirBuilder::new()
            .recursive(true)
            .mode(0o700)
            .create(&folder)?;
        Ok(Self { folder })
    }

    pub fn path(&self, number: u64) -> PathBuf {
        self.folder.join(format!("{number:016x}.job"))
    }

    /// All journals from the oldest to the newest.
    fn numbers(&self) -> io::Result<Vec<u64>> {
        let mut numbers: Vec<u64> = fs::read_dir(&self.folder)?
            .filter_map(|entry| {
                let name = entry.ok()?.file_name();
                let digits = name.to_str()?.strip_suffix(".job")?;
                u64::from_str_radix(digits, 16).ok()
            })
            .collect();
        numbers.sort_unstable();
        Ok(numbers)
    }

    /// Looks at every journal. One that was cut before its beginning was complete belongs to a job that
    /// has done nothing, so it is removed.
    pub fn peek_all(&self) -> io::Result<Vec<Peek>> {
        let mut found = Vec::new();
        for number in self.numbers()? {
            match peek(&self.path(number), number) {
                Ok(Some(peek)) => found.push(peek),
                Ok(None) => {
                    if self.lock(number).is_ok_and(|lock| lock.is_some()) {
                        let _ = fs::remove_file(self.path(number));
                    }
                }
                Err(_) => {}
            }
        }
        Ok(found)
    }

    /// The first item of a job.
    pub fn first_of(&self, number: u64) -> Option<Selected> {
        peek(&self.path(number), number).ok()??.first
    }

    pub fn read(&self, number: u64) -> io::Result<Record> {
        read(&fs::read(self.path(number))?)
            .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidData, "the journal is damaged"))
    }

    /// The journal of a job that no living program works on. `None` if one does.
    pub fn lock(&self, number: u64) -> io::Result<Option<Held>> {
        let file = OpenOptions::new()
            .append(true)
            .read(true)
            .open(self.path(number))?;
        Held::hold(file)
    }

    /// Starts the journal of a new job.
    pub fn create(&self, start: &Start<'_>) -> io::Result<Journal> {
        let mut number = self.numbers()?.last().map_or(1, |last| last + 1);
        let file = loop {
            let made = OpenOptions::new()
                .append(true)
                .read(true)
                .create_new(true)
                .mode(0o600)
                .open(self.path(number));
            match made {
                Ok(file) => break file,
                // Another window of this program was faster.
                Err(error) if error.kind() == io::ErrorKind::AlreadyExists => number += 1,
                Err(error) => return Err(error),
            }
        };
        // Nobody else knows this new number yet.
        let file = Held::hold(file)?.ok_or(io::ErrorKind::WouldBlock)?;
        let mut journal = Journal {
            number,
            file,
            facts: 0,
            live: 0,
            size: 0,
            largest: LARGEST_FILE,
            full: false,
            broken: false,
        };
        let mut rest = Vec::new();
        for item in start.selected {
            item.write(&mut Line::new(&mut rest, "item"));
        }
        for decided in start.decided {
            decided.write(&mut Line::new(&mut rest, "decided"));
        }
        if start.replace_for_good {
            Line::new(&mut rest, "for-good");
        }
        if let Some(manner) = start.manner {
            manner.write(&mut Line::new(&mut rest, "manner"));
        }
        if let Some(mode) = start.mode {
            mode.write(&mut Line::new(&mut rest, "mode"));
        }
        // The first line says how long the beginning is. If a crash cuts it, nobody can take the part
        // that is left for all that a person had decided.
        let mut text = Vec::new();
        start
            .header
            .write(&mut Line::new(&mut text, "job"), rest.len() as u64);
        text.append(&mut rest);
        journal.file.0.write_all(&text)?;
        journal.size = text.len() as u64;
        Ok(journal)
    }

    /// Goes on with the journal of an interrupted job.
    pub fn go_on(&self, number: u64, mut file: Held, record: &Record) -> io::Result<Journal> {
        // The last line may be cut in the middle. An empty line ends it.
        file.0.write_all(b"\n")?;
        let size = file.0.seek(SeekFrom::End(0))?;
        Ok(Journal {
            number,
            file,
            facts: record.facts.len(),
            live: record.facts.iter().flatten().count(),
            size,
            largest: LARGEST_FILE.max(size.saturating_mul(2)),
            full: record.incomplete,
            broken: false,
        })
    }

    /// Forgets the oldest jobs if there are too many. `keep` are never forgotten. Returns the numbers
    /// of those that are gone.
    pub fn tidy(&self, keep: &[u64]) -> Vec<u64> {
        self.tidy_to(keep, MOST_FILES, LARGEST_SUM)
    }

    fn tidy_to(&self, keep: &[u64], most_files: usize, largest_sum: u64) -> Vec<u64> {
        let numbers = self.numbers().unwrap_or_default();
        let mut gone = Vec::new();
        let (mut files, mut sum) = (0, 0);
        for (age, &number) in numbers.iter().rev().enumerate() {
            let path = self.path(number);
            let size = fs::metadata(&path).map_or(0, |found| found.len());
            files += 1;
            sum += size;
            // The newest job can always be undone, however large it is.
            if age == 0 || (files <= most_files && sum <= largest_sum) || keep.contains(&number) {
                continue;
            }
            // Only finished jobs are forgotten. An interrupted one still needs its journal.
            let finished = peek(&path, number).is_ok_and(|p| p.is_some_and(|p| p.end.is_some()));
            let unused = finished && self.lock(number).is_ok_and(|lock| lock.is_some());
            if unused && fs::remove_file(&path).is_ok() {
                gone.push(number);
                files -= 1;
                sum -= size;
            }
        }
        gone
    }
}

/// The open file of a journal, locked so that no other window of the program works on the same job.
#[derive(Debug)]
pub struct Held(File);

impl Held {
    /// `None` if somebody else holds it.
    fn hold(file: File) -> io::Result<Option<Self>> {
        match flock(&file, FlockOperation::NonBlockingLockExclusive) {
            Ok(()) => Ok(Some(Self(file))),
            Err(rustix::io::Errno::WOULDBLOCK) => Ok(None),
            Err(error) => Err(error.into()),
        }
    }
}

impl Drop for Held {
    fn drop(&mut self) {
        // Closing would do the same, but not while a program that has just been started from here still
        // has all our files for a moment.
        let _ = flock(&self.0, FlockOperation::Unlock);
    }
}

/// The journal of a job that is working.
#[derive(Debug)]
pub struct Journal {
    pub number: u64,
    file: Held,
    /// All facts that were written, also those that did not become true.
    facts: usize,
    live: usize,
    size: u64,
    largest: u64,
    full: bool,
    broken: bool,
}

impl Journal {
    fn add(&mut self, word: &str, write: impl FnOnce(&mut Line<'_>)) {
        if self.broken {
            return;
        }
        let mut line = Vec::with_capacity(160);
        write(&mut Line::new(&mut line, word));
        self.size += line.len() as u64;
        // A full disk under the state folder must not keep anybody from moving files away. The job goes
        // on without a journal and says so.
        self.broken = self.file.0.write_all(&line).is_err();
    }

    /// Whether a line could not be written.
    pub fn is_broken(&self) -> bool {
        self.broken
    }

    /// Writes down something that is about to happen. The number is for [`Journal::void`].
    pub fn fact(&mut self, fact: &Fact) -> usize {
        if !self.full && self.size > self.largest {
            self.full = true;
            self.add("full", |_| {});
        }
        if self.full {
            return usize::MAX;
        }
        self.add("fact", |line| fact.write(line));
        self.facts += 1;
        self.live += 1;
        self.facts - 1
    }

    /// How many facts there are, which is the number of the next one.
    pub fn next_fact(&self) -> usize {
        self.facts
    }

    /// Takes a fact back that did not happen.
    pub fn void(&mut self, fact: usize) {
        if fact != usize::MAX {
            self.void_all(fact..fact + 1);
        }
    }

    pub fn void_all(&mut self, facts: Range<usize>) {
        if !facts.is_empty() {
            self.live = self.live.saturating_sub(facts.len());
            self.add("void", |line| {
                line.number(facts.start as u64);
                line.number(facts.end as u64);
            });
        }
    }

    /// Everything before this is safe on the disk.
    pub fn durable(&mut self) {
        self.add("durable", |_| {});
        let _ = self.file.0.sync_data();
    }

    pub fn decided(&mut self, decided: &Decided) {
        self.add("decided", |line| decided.write(line));
    }

    /// A source gets another name than expected.
    pub fn alias(&mut self, source: &Path, target: &Path) {
        self.add("alias", |line| {
            line.path(source);
            line.path(target);
        });
    }

    /// Something is about to come back from the trash, and then its description has to go.
    pub fn restores(&mut self, path: &Path, place: &Place) {
        self.add("restoring", |line| {
            line.path(path);
            line.path(&place.file);
            line.path(&place.info);
        });
    }

    /// A folder or an empty file is about to be made. Its number is only known afterwards, so the fact
    /// comes later, and a crash may come in between. An empty path means that nothing was made.
    pub fn makes(&mut self, path: &Path) {
        self.add("making", |line| line.path(path));
    }

    /// Something unfinished is about to be made in this folder.
    pub fn works_in(&mut self, folder: &Path) {
        self.add("in", |line| line.path(folder));
    }

    /// The job needs this volume.
    pub fn needs(&mut self, volume: &Attached) {
        self.add("volume", |line| {
            line.path(&volume.root);
            line.bytes(volume.name.as_bytes());
            line.bytes(volume.identity.as_bytes());
            line.bytes(volume.file_system.as_bytes());
            line.number(u64::from(volume.on_disk));
        });
    }

    /// A volume is not there any more. The job stops here and goes on later.
    pub fn went_away(&mut self) {
        self.add("away", |_| {});
        self.save();
    }

    /// The beginning of a large file is safe on the disk.
    pub fn part(&mut self, source: &Path, part: &Part) {
        self.add("part", |line| {
            line.path(source);
            line.path(&part.path);
            line.item(&part.source);
            line.number(part.bytes);
        });
        self.save();
    }

    /// From here on, all facts are about a folder that has no name of its own yet.
    pub fn whole_starts(&mut self, unfinished: &Path) {
        self.add("whole", |line| line.path(unfinished));
    }

    /// The folder got its name.
    pub fn whole_ends(&mut self) {
        self.add("whole-done", |_| {});
    }

    /// Makes sure that the journal survives a power cut.
    pub fn save(&mut self) {
        let _ = self.file.0.sync_data();
    }

    /// Writes the last line. Returns whether the job can be undone.
    pub fn end(mut self, end: End) -> bool {
        let can_undo = self.live > 0 && !self.full;
        self.add("end", |line| {
            line.number(match end {
                End::Done => 0,
                End::Failed => 1,
                End::Cancelled => 2,
            });
            line.number(u64::from(can_undo));
        });
        can_undo && !self.broken
    }
}

/// Writes one line: a checksum, a word, and fields without spaces.
struct Line<'a> {
    out: &'a mut Vec<u8>,
    start: usize,
}

const CHECKSUM: usize = 8;

impl<'a> Line<'a> {
    fn new(out: &'a mut Vec<u8>, word: &str) -> Self {
        let start = out.len();
        out.extend_from_slice(&[b'0'; CHECKSUM]);
        out.push(b' ');
        out.extend_from_slice(word.as_bytes());
        Self { out, start }
    }

    fn bytes(&mut self, bytes: &[u8]) {
        self.out.push(b' ');
        if bytes.is_empty() {
            self.out.push(b'%');
        }
        for &byte in bytes {
            if byte <= b' ' || byte == b'%' || byte == 0x7F {
                self.out.push(b'%');
                self.out.extend_from_slice(format!("{byte:02X}").as_bytes());
            } else {
                self.out.push(byte);
            }
        }
    }

    fn path(&mut self, path: &Path) {
        self.bytes(path.as_os_str().as_bytes());
    }

    fn number(&mut self, number: u64) {
        self.out.push(b' ');
        self.out.extend_from_slice(number.to_string().as_bytes());
    }

    fn time(&mut self, time: Timestamp) {
        self.bytes(format!("{}.{}", time.seconds, time.nanos).as_bytes());
    }

    fn item(&mut self, item: &Item) {
        self.number(item.inode);
        self.number(item.size);
        self.time(item.modified);
    }
}

impl Drop for Line<'_> {
    fn drop(&mut self) {
        let sum = checksum(&self.out[self.start + CHECKSUM + 1..]);
        let sum = format!("{sum:08x}");
        self.out[self.start..self.start + CHECKSUM].copy_from_slice(sum.as_bytes());
        self.out.push(b'\n');
    }
}

/// FNV-1a. It only has to notice an accident, not an attacker.
fn checksum(bytes: &[u8]) -> u32 {
    bytes.iter().fold(0x811c_9dc5, |sum, &byte| {
        (sum ^ u32::from(byte)).wrapping_mul(0x0100_0193)
    })
}

/// The fields of a line, one after the other.
struct Fields<'a>(std::slice::Split<'a, u8, fn(&u8) -> bool>);

impl<'a> Fields<'a> {
    /// `None` if the line is damaged.
    fn of(line: &'a [u8]) -> Option<(&'a [u8], Self)> {
        let sum = std::str::from_utf8(line.get(..CHECKSUM)?).ok()?;
        let rest = line.get(CHECKSUM + 1..)?;
        if u32::from_str_radix(sum, 16).ok()? != checksum(rest) {
            return None;
        }
        let is_space: fn(&u8) -> bool = |&byte| byte == b' ';
        let mut fields = rest.split(is_space);
        Some((fields.next()?, Self(fields)))
    }

    fn bytes(&mut self) -> Option<Vec<u8>> {
        let field = self.0.next()?;
        let mut out = Vec::with_capacity(field.len());
        if field == b"%" {
            return Some(out);
        }
        let mut rest = field;
        while let Some((&byte, after)) = rest.split_first() {
            rest = after;
            if byte == b'%' {
                let digits = std::str::from_utf8(after.get(..2)?).ok()?;
                out.push(u8::from_str_radix(digits, 16).ok()?);
                rest = &after[2..];
            } else {
                out.push(byte);
            }
        }
        Some(out)
    }

    fn name(&mut self) -> Option<OsString> {
        self.bytes().map(OsString::from_vec)
    }

    fn path(&mut self) -> Option<PathBuf> {
        self.name().map(PathBuf::from)
    }

    fn number<T: FromStr>(&mut self) -> Option<T> {
        std::str::from_utf8(self.0.next()?).ok()?.parse().ok()
    }

    fn time(&mut self) -> Option<Timestamp> {
        let (seconds, nanos) = std::str::from_utf8(self.0.next()?).ok()?.split_once('.')?;
        Some(Timestamp {
            seconds: seconds.parse().ok()?,
            nanos: nanos.parse().ok()?,
        })
    }

    fn item(&mut self) -> Option<Item> {
        Some(Item {
            inode: self.number()?,
            size: self.number()?,
            modified: self.time()?,
        })
    }
}

const FORMAT: u32 = 1;

impl Decided {
    fn write(&self, line: &mut Line<'_>) {
        line.path(&self.target);
        line.number(self.answer as u64);
        line.item(&self.item);
    }
}

impl Manner {
    fn write(&self, line: &mut Line<'_>) {
        line.number(self.check as u64);
        line.number(u64::from(self.make_destination));
        line.bytes(self.without.as_bytes());
    }

    fn read(fields: &mut Fields<'_>) -> Option<Self> {
        Some(Self {
            check: match fields.number::<u8>()? {
                0 => Check::Never,
                2 => Check::Always,
                _ => Check::Moves,
            },
            make_destination: fields.number::<u8>()? != 0,
            without: String::from_utf8(fields.bytes()?).ok()?,
        })
    }
}

impl ModeChange {
    fn write(self, line: &mut Line<'_>) {
        line.number(u64::from(self.give));
        line.number(u64::from(self.take));
        line.number(u64::from(self.inside));
    }

    fn read(fields: &mut Fields<'_>) -> Option<Self> {
        Some(Self {
            give: fields.number()?,
            take: fields.number()?,
            inside: fields.number::<u8>()? != 0,
        })
    }
}

impl Header {
    /// `rest` is the length of everything else that belongs to the beginning.
    fn write(&self, line: &mut Line<'_>, rest: u64) {
        line.number(u64::from(FORMAT));
        line.number(rest);
        line.number(self.kind as u64);
        line.bytes(self.token.as_bytes());
        line.number(self.started);
        line.number(self.items);
        line.bytes(self.first_name.as_bytes());
        line.number(self.undoes.unwrap_or(0));
        line.bytes(self.boot.as_bytes());
    }

    fn read(fields: &mut Fields<'_>) -> Option<(Self, u64)> {
        if fields.number::<u32>()? != FORMAT {
            return None;
        }
        let rest = fields.number()?;
        let header = Self {
            kind: match fields.number::<u8>()? {
                0 => JobKind::Copy,
                1 => JobKind::Move,
                2 => JobKind::Trash,
                3 => JobKind::Delete,
                4 => JobKind::Rename,
                5 => JobKind::MakeFolder,
                6 => JobKind::MakeFile,
                7 => JobKind::Undo,
                8 => JobKind::Redo,
                9 => JobKind::Unpack,
                10 => JobKind::Pack,
                11 => JobKind::WriteFile,
                12 => JobKind::Mode,
                _ => return None,
            },
            token: String::from_utf8(fields.bytes()?).ok()?,
            started: fields.number()?,
            items: fields.number()?,
            first_name: fields.name()?,
            undoes: Some(fields.number()?).filter(|&number| number != 0),
            boot: String::from_utf8(fields.bytes()?).ok()?,
        };
        Some((header, rest))
    }
}

impl Selected {
    fn write(&self, line: &mut Line<'_>) {
        line.path(&self.path);
        match &self.goal {
            Some((folder, name)) => {
                line.path(folder);
                line.bytes(name.as_bytes());
            }
            None => {
                line.bytes(b"");
                line.bytes(b"");
            }
        }
        if let Some(item) = &self.item {
            line.item(item);
        }
    }

    fn read(fields: &mut Fields<'_>) -> Option<Self> {
        let path = fields.path()?;
        let (folder, name) = (fields.path()?, fields.name()?);
        Some(Self {
            path,
            goal: (!name.is_empty()).then_some((folder, name)),
            item: fields.item(),
        })
    }
}

impl Fact {
    /// What it is about. Of two places the one where something is afterwards.
    pub fn path(&self) -> &Path {
        match self {
            Self::Placed { path, .. }
            | Self::MadeFolder { path, .. }
            | Self::MadeFile { path, .. }
            | Self::RemovedFolder { path, .. }
            | Self::RemovedFile { path, .. }
            | Self::Mode { path, .. } => path,
            Self::SourceGone { from, .. } | Self::Trashed { from, .. } => from,
            Self::Moved { to, .. } => to,
            Self::Swapped { b, .. } => b,
        }
    }

    fn write(&self, line: &mut Line<'_>) {
        match self {
            Self::Placed { path, item } => {
                line.bytes(b"placed");
                line.path(path);
                line.item(item);
            }
            Self::SourceGone { from, to } => {
                line.bytes(b"source-gone");
                line.path(from);
                line.path(to);
            }
            Self::MadeFolder { path, inode } => {
                line.bytes(b"made-folder");
                line.path(path);
                line.number(*inode);
            }
            Self::MadeFile { path, item } => {
                line.bytes(b"made-file");
                line.path(path);
                line.item(item);
            }
            Self::Moved { from, to, item } => {
                line.bytes(b"moved");
                line.path(from);
                line.path(to);
                line.item(item);
            }
            Self::Swapped {
                a,
                b,
                inode_a,
                inode_b,
            } => {
                line.bytes(b"swapped");
                line.path(a);
                line.path(b);
                line.number(*inode_a);
                line.number(*inode_b);
            }
            Self::Trashed {
                from,
                file,
                info,
                item,
            } => {
                line.bytes(b"trashed");
                line.path(from);
                line.path(file);
                line.path(info);
                line.item(item);
            }
            Self::RemovedFolder {
                path,
                mode,
                modified,
            } => {
                line.bytes(b"removed-folder");
                line.path(path);
                line.number(u64::from(*mode));
                line.time(*modified);
            }
            Self::RemovedFile { path, mode } => {
                line.bytes(b"removed-file");
                line.path(path);
                line.number(u64::from(*mode));
            }
            Self::Mode {
                path,
                inode,
                before,
                after,
            } => {
                line.bytes(b"mode");
                line.path(path);
                line.number(*inode);
                line.number(u64::from(*before));
                line.number(u64::from(*after));
            }
        }
    }

    fn read(fields: &mut Fields<'_>) -> Option<Self> {
        Some(match fields.0.next()? {
            b"placed" => Self::Placed {
                path: fields.path()?,
                item: fields.item()?,
            },
            b"source-gone" => Self::SourceGone {
                from: fields.path()?,
                to: fields.path()?,
            },
            b"made-folder" => Self::MadeFolder {
                path: fields.path()?,
                inode: fields.number()?,
            },
            b"made-file" => Self::MadeFile {
                path: fields.path()?,
                item: fields.item()?,
            },
            b"moved" => Self::Moved {
                from: fields.path()?,
                to: fields.path()?,
                item: fields.item()?,
            },
            b"swapped" => Self::Swapped {
                a: fields.path()?,
                b: fields.path()?,
                inode_a: fields.number()?,
                inode_b: fields.number()?,
            },
            b"trashed" => Self::Trashed {
                from: fields.path()?,
                file: fields.path()?,
                info: fields.path()?,
                item: fields.item()?,
            },
            b"removed-folder" => Self::RemovedFolder {
                path: fields.path()?,
                mode: fields.number()?,
                modified: fields.time()?,
            },
            b"removed-file" => Self::RemovedFile {
                path: fields.path()?,
                mode: fields.number()?,
            },
            b"mode" => Self::Mode {
                path: fields.path()?,
                inode: fields.number()?,
                before: fields.number()?,
                after: fields.number()?,
            },
            _ => return None,
        })
    }
}

/// Reads all lines that are whole. `None` if there is no complete beginning.
fn read(text: &[u8]) -> Option<Record> {
    let mut lines = text.split(|&b| b == b'\n');
    let first = lines.next()?;
    let (word, mut fields) = Fields::of(first)?;
    if word != b"job" {
        return None;
    }
    let (header, rest) = Header::read(&mut fields)?;
    if (text.len() as u64) < first.len() as u64 + 1 + rest {
        return None;
    }
    let mut record = Record {
        header,
        selected: Vec::new(),
        decided: Vec::new(),
        aliases: Vec::new(),
        folders: Vec::new(),
        restoring: None,
        making: None,
        facts: Vec::new(),
        durable: 0,
        unfinished_whole: None,
        replace_for_good: false,
        // Before there was a choice, nothing was read back.
        manner: Manner {
            check: Check::Never,
            ..Manner::default()
        },
        mode: ModeChange::default(),
        volumes: Vec::new(),
        was_away: false,
        parts: HashMap::new(),
        incomplete: false,
        end: None,
    };
    for (word, mut fields) in lines.filter_map(Fields::of) {
        let _ = record.line(word, &mut fields);
    }
    Some(record)
}

impl Record {
    fn line(&mut self, word: &[u8], fields: &mut Fields<'_>) -> Option<()> {
        match word {
            b"item" => self.selected.push(Selected::read(fields)?),
            // A damaged fact keeps its place, because others are counted by their place.
            b"fact" => {
                self.facts.push(Fact::read(fields));
                self.making = None;
            }
            b"restoring" => {
                let path = fields.path()?;
                let place = Place {
                    file: fields.path()?,
                    info: fields.path()?,
                };
                self.restoring = Some((path, place));
            }
            b"making" => {
                self.making = Some(fields.path()?).filter(|path| !path.as_os_str().is_empty());
            }
            b"void" => {
                let (from, to): (usize, usize) = (fields.number()?, fields.number()?);
                let to = to.min(self.facts.len());
                self.facts.get_mut(from..to)?.fill(None);
            }
            b"durable" => self.durable = self.facts.len(),
            b"decided" => self.decided.push(Decided {
                target: fields.path()?,
                answer: match fields.number::<u8>()? {
                    1 => Answer::Skip,
                    2 => Answer::Replace,
                    3 => Answer::KeepBoth,
                    4 => Answer::Merge,
                    5 => Answer::ReplaceWhole,
                    _ => return None,
                },
                item: fields.item()?,
            }),
            b"alias" => self.aliases.push((fields.path()?, fields.path()?)),
            b"in" => self.folders.push(fields.path()?),
            b"whole" => self.unfinished_whole = Some((self.facts.len(), fields.path()?)),
            b"whole-done" => self.unfinished_whole = None,
            b"for-good" => self.replace_for_good = true,
            b"manner" => self.manner = Manner::read(fields)?,
            b"mode" => self.mode = ModeChange::read(fields)?,
            b"volume" => self.volumes.push(Attached {
                root: fields.path()?,
                name: String::from_utf8(fields.bytes()?).ok()?,
                identity: String::from_utf8(fields.bytes()?).ok()?,
                file_system: String::from_utf8(fields.bytes()?).ok()?,
                on_disk: fields.number::<u8>()? != 0,
            }),
            b"away" => self.was_away = true,
            b"part" => {
                let source = fields.path()?;
                let part = Part {
                    path: fields.path()?,
                    source: fields.item()?,
                    bytes: fields.number()?,
                };
                self.parts.insert(source, part);
            }
            b"full" => self.incomplete = true,
            b"end" => {
                self.end = Some(match fields.number::<u8>()? {
                    0 => End::Done,
                    1 => End::Failed,
                    _ => End::Cancelled,
                });
            }
            _ => {}
        }
        Some(())
    }
}

/// Reads the first and the last line. `Ok(None)` if the beginning is not complete.
fn peek(path: &Path, number: u64) -> io::Result<Option<Peek>> {
    let mut file = File::open(path)?;
    let size = file.metadata()?.len();
    let mut start = Vec::new();
    Read::by_ref(&mut file)
        .take(16 << 10)
        .read_to_end(&mut start)?;
    let mut lines = start.split(|&b| b == b'\n');
    let first = lines.next().unwrap_or_default();
    let Some(line) = Fields::of(first) else {
        return Ok(None);
    };
    let header = match line {
        (b"job", mut fields) => Header::read(&mut fields),
        _ => None,
    };
    let Some((header, rest)) = header else {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "written by another version",
        ));
    };
    if size < first.len() as u64 + 1 + rest {
        return Ok(None);
    }
    let item = lines.next().and_then(Fields::of);
    let item = match item {
        // Without another line behind it, this one may be cut.
        Some((b"item", mut fields)) if lines.next().is_some() => Selected::read(&mut fields),
        _ => None,
    };
    file.seek(SeekFrom::Start(size.saturating_sub(256)))?;
    let mut last = Vec::new();
    file.read_to_end(&mut last)?;
    let line = last.strip_suffix(b"\n").unwrap_or(&last);
    let line = line.rsplit(|&b| b == b'\n').next().and_then(Fields::of);
    let mut can_undo = false;
    let end = match line {
        Some((b"end", mut fields)) => {
            let end = match fields.number::<u8>() {
                Some(0) => End::Done,
                Some(1) => End::Failed,
                _ => End::Cancelled,
            };
            can_undo = fields.number::<u8>() == Some(1);
            Some(end)
        }
        _ => None,
    };
    Ok(Some(Peek {
        number,
        header,
        first: item,
        end,
        can_undo,
    }))
}

/// A few letters that no other job has.
pub fn token() -> String {
    use std::collections::hash_map::RandomState;
    use std::hash::{BuildHasher, Hasher};

    // The keys of a hash map come from the random numbers of the system.
    let mut hasher = RandomState::new().build_hasher();
    hasher.write_u32(std::process::id());
    format!("{:012x}", hasher.finish() & 0xFFFF_FFFF_FFFF)
}

/// A text that is different after each start of the system, or empty if there is none.
#[cfg(not(target_os = "macos"))]
pub fn boot() -> String {
    fs::read_to_string("/proc/sys/kernel/random/boot_id")
        .map_or_else(|_| String::new(), |text| text.trim().to_owned())
}

/// A text that is different after each start of the system, or empty if there is none.
#[cfg(target_os = "macos")]
pub fn boot() -> String {
    let mut text = [0_u8; 64];
    let mut length = text.len();
    // SAFETY: the name ends with a zero, and the system writes at most `length` bytes into the text.
    let result = unsafe {
        libc::sysctlbyname(
            c"kern.bootsessionuuid".as_ptr(),
            text.as_mut_ptr().cast(),
            &raw mut length,
            std::ptr::null_mut(),
            0,
        )
    };
    let end = text.iter().position(|&byte| byte == 0).unwrap_or(0);
    match std::str::from_utf8(&text[..end]) {
        Ok(text) if result == 0 => text.to_owned(),
        _ => String::new(),
    }
}

/// The first name of a list of paths, for messages.
pub fn first_name(paths: &[PathBuf]) -> OsString {
    paths
        .first()
        .and_then(|path| path.file_name())
        .map_or_else(OsString::new, OsStr::to_owned)
}

#[cfg(test)]
mod tests {
    use std::slice;

    use super::*;
    use tempfile::tempdir;

    fn item(inode: u64) -> Item {
        Item {
            inode,
            size: 5,
            modified: Timestamp {
                seconds: -7,
                nanos: 9,
            },
        }
    }

    fn header() -> Header {
        Header {
            kind: JobKind::Copy,
            token: token(),
            started: 1,
            items: 2,
            first_name: OsString::from("a b%"),
            undoes: None,
            boot: boot(),
        }
    }

    fn all_facts() -> Vec<Fact> {
        let path = |name: &[u8]| PathBuf::from(OsStr::from_bytes(name));
        vec![
            Fact::Placed {
                path: path(b"/with space/and\nline\xff"),
                item: item(1),
            },
            Fact::SourceGone {
                from: path(b"/a"),
                to: path(b"/b%20"),
            },
            Fact::MadeFolder {
                path: path(b"/f"),
                inode: 3,
            },
            Fact::MadeFile {
                path: path(b"/e"),
                item: item(4),
            },
            Fact::Moved {
                from: path(b"/1"),
                to: path(b"/2"),
                item: item(5),
            },
            Fact::Swapped {
                a: path(b"/x"),
                b: path(b"/y"),
                inode_a: 6,
                inode_b: 7,
            },
            Fact::Trashed {
                from: path(b"/t"),
                file: path(b"/T/files/t"),
                info: path(b"/T/info/t.trashinfo"),
                item: item(8),
            },
            Fact::RemovedFolder {
                path: path(b"/r"),
                mode: 0o755,
                modified: item(0).modified,
            },
            Fact::RemovedFile {
                path: path(b"/d"),
                mode: 0o644,
            },
            Fact::Mode {
                path: path(b"/m"),
                inode: 9,
                before: 0o4755,
                after: 0o600,
            },
        ]
    }

    fn start(library: &Library, selected: &[Selected]) -> io::Result<Journal> {
        library.create(&Start {
            header: &header(),
            selected,
            decided: &[],
            replace_for_good: false,
            manner: None,
            mode: None,
        })
    }

    #[test]
    fn a_beginning_that_is_not_complete_is_no_beginning() {
        let temp = tempdir().unwrap();
        let library = Library::open(temp.path()).unwrap();
        let selected = ["/a", "/b"].map(|path| Selected {
            path: PathBuf::from(path),
            goal: None,
            item: None,
        });
        drop(start(&library, &selected).unwrap());
        let text = fs::read(library.path(1)).unwrap();
        assert_eq!(library.read(1).unwrap().selected.len(), 2);
        for length in 0..text.len() {
            fs::write(library.path(1), &text[..length]).unwrap();
            assert!(library.read(1).is_err(), "cut at {length}");
            assert!(library.peek_all().unwrap().is_empty());
            assert!(!library.path(1).exists());
        }
    }

    #[test]
    fn everything_that_is_written_can_be_read() {
        let temp = tempdir().unwrap();
        let library = Library::open(temp.path()).unwrap();
        let selected = vec![
            Selected {
                path: PathBuf::from("/a b"),
                goal: Some((PathBuf::from("/to"), OsString::from("new"))),
                item: Some(item(1)),
            },
            Selected {
                path: PathBuf::from("/c"),
                goal: None,
                item: None,
            },
        ];
        let decided = Decided {
            target: PathBuf::from("/to/new"),
            answer: Answer::KeepBoth,
            item: item(2),
        };
        let header = header();
        let manner = Manner {
            check: Check::Always,
            without: "*.tmp; not this".to_owned(),
            make_destination: true,
        };
        let mode = ModeChange {
            give: 0o440,
            take: 0o7022,
            inside: true,
        };
        let mut journal = library
            .create(&Start {
                header: &header,
                selected: &selected,
                decided: slice::from_ref(&decided),
                replace_for_good: true,
                manner: Some(&manner),
                mode: Some(mode),
            })
            .unwrap();
        for fact in all_facts() {
            journal.fact(&fact);
        }
        journal.void(1);
        journal.durable();
        journal.alias(Path::new("/s"), Path::new("/s (2)"));
        journal.works_in(Path::new("/to here"));
        let later = Decided {
            target: PathBuf::from("/to/other"),
            ..decided.clone()
        };
        journal.decided(&later);
        let number = journal.number;
        assert!(journal.end(End::Failed));

        let record = library.read(number).unwrap();
        assert_eq!(record.header, header);
        assert_eq!(record.selected, selected);
        assert_eq!(record.decided, [decided, later]);
        assert_eq!(record.aliases.len(), 1);
        assert_eq!(record.folders, [Path::new("/to here")]);
        assert!(record.replace_for_good && record.unfinished_whole.is_none());
        assert_eq!((record.manner, record.mode), (manner, mode));
        assert_eq!(record.durable, 10);
        assert_eq!(record.end, Some(End::Failed));
        let mut expected: Vec<Option<Fact>> = all_facts().into_iter().map(Some).collect();
        expected[1] = None;
        assert_eq!(record.facts, expected);
    }

    #[test]
    fn a_line_that_was_cut_anywhere_is_ignored() {
        let temp = tempdir().unwrap();
        let library = Library::open(temp.path()).unwrap();
        let mut journal = start(&library, &[]).unwrap();
        let facts = all_facts();
        journal.fact(&facts[0]);
        let whole = fs::read(library.path(1)).unwrap().len();
        journal.fact(&facts[1]);
        drop(journal);
        let text = fs::read(library.path(1)).unwrap();
        for length in whole..text.len() - 1 {
            fs::write(library.path(1), &text[..length]).unwrap();
            let record = library.read(1).unwrap();
            assert_eq!(record.facts, [Some(facts[0].clone())], "cut at {length}");

            // Going on after the cut line does not damage the next one.
            let file = library.lock(1).unwrap().unwrap();
            let mut journal = library.go_on(1, file, &record).unwrap();
            journal.fact(&facts[2]);
            drop(journal);
            let record = library.read(1).unwrap();
            assert_eq!(record.facts.len(), 2);
            assert_eq!(record.facts[1], Some(facts[2].clone()));
        }
    }

    #[test]
    fn a_journal_cut_in_its_first_line_is_removed() {
        let temp = tempdir().unwrap();
        let library = Library::open(temp.path()).unwrap();
        fs::write(library.path(1), b"0123").unwrap();
        fs::write(library.path(2), [0; 4096]).unwrap();
        assert!(library.peek_all().unwrap().is_empty());
        assert!(!library.path(1).exists() && !library.path(2).exists());
    }

    #[test]
    fn a_working_job_is_not_taken_for_an_interrupted_one() {
        let temp = tempdir().unwrap();
        let library = Library::open(temp.path()).unwrap();
        let journal = start(&library, &[]).unwrap();
        assert!(library.lock(journal.number).unwrap().is_none());
        drop(journal);
        assert!(library.lock(1).unwrap().is_some());
        assert_eq!(start(&library, &[]).unwrap().number, 2);
    }

    #[test]
    fn old_jobs_are_forgotten_but_never_unfinished_ones() {
        let temp = tempdir().unwrap();
        let library = Library::open(temp.path()).unwrap();
        for number in 1..=6 {
            let mut journal = start(&library, &[]).unwrap();
            journal.fact(&all_facts()[0]);
            if number != 2 {
                journal.end(End::Done);
            }
        }
        assert_eq!(library.tidy_to(&[3], 2, u64::MAX), [4, 1]);
        let left: Vec<u64> = library
            .peek_all()
            .unwrap()
            .iter()
            .map(|p| p.number)
            .collect();
        assert_eq!(left, [2, 3, 5, 6]);
        assert_eq!(library.tidy_to(&[], 100, 0), [5, 3]);
    }

    #[test]
    fn a_job_with_too_many_facts_cannot_be_undone() {
        let temp = tempdir().unwrap();
        let library = Library::open(temp.path()).unwrap();
        let mut journal = start(&library, &[]).unwrap();
        journal.largest = 200;
        for _ in 0..10 {
            journal.fact(&all_facts()[0]);
        }
        journal.void(usize::MAX);
        assert!(!journal.end(End::Done));
        let record = library.read(1).unwrap();
        assert!(record.incomplete && record.facts.len() < 10);
        assert!(!library.peek_all().unwrap()[0].can_undo);
    }

    #[test]
    fn peek_finds_the_end() {
        let temp = tempdir().unwrap();
        let library = Library::open(temp.path()).unwrap();
        let mut journal = start(&library, &[]).unwrap();
        journal.fact(&all_facts()[0]);
        assert!(library.peek_all().unwrap()[0].end.is_none());
        journal.end(End::Done);
        let peek = &library.peek_all().unwrap()[0];
        assert_eq!(peek.end, Some(End::Done));
        assert!(peek.can_undo);
        assert_eq!(peek.header.first_name, "a b%");
    }
}
