//! zstd without the library for archives.
//!
//! The libarchive of macOS does not know zstd. It would start a program of that name instead, which almost no Mac
//! has, and two of these programs can wait for each other for ever. So on macOS the bytes are packed and
//! unpacked here, and libarchive sees only what is inside. On Linux it knows zstd itself.

use std::cell::Cell;
use std::fs::File;
use std::io::{self, Read, Write};
use std::rc::Rc;

use zstd::stream::{read::Decoder, write::Encoder};

use super::library::Source;

/// How much is taken from the disk at once.
const STEP: usize = 128 << 10;

/// Reads the bytes that are in a file with zstd.
pub struct Unpacked {
    decoder: Decoder<'static, io::BufReader<InOrder>>,
    taken: Rc<Cell<u64>>,
}

impl Unpacked {
    /// The next bytes, and how many were taken from the disk for them.
    pub fn next(&mut self, buffer: &mut [u8]) -> io::Result<(usize, u64)> {
        let before = self.taken.get();
        let length = self.decoder.read(buffer)?;
        Ok((length, self.taken.get() - before))
    }
}

/// The parts of an archive, one after the other.
struct InOrder {
    parts: std::vec::IntoIter<(u64, Source)>,
    now: Option<Source>,
    position: u64,
    taken: Rc<Cell<u64>>,
}

impl Read for InOrder {
    fn read(&mut self, buffer: &mut [u8]) -> io::Result<usize> {
        while let Some(part) = &mut self.now {
            let (length, taken) = part.read_at(buffer, self.position)?;
            if length > 0 || buffer.is_empty() {
                self.position += length as u64;
                self.taken.set(self.taken.get() + taken);
                return Ok(length);
            }
            self.now = self.parts.next().map(|(_, part)| part);
            self.position = 0;
        }
        Ok(0)
    }
}

/// Gives the archive as libarchive can read it.
pub fn opened(mut parts: Vec<(u64, Source)>) -> io::Result<Vec<(u64, Source)>> {
    let Some((_, first)) = parts.first_mut() else {
        return Ok(parts);
    };
    let inside = if beginning(first, 0)? == Some([0xed, 0xab, 0xee, 0xdb]) {
        behind_rpm(first)?
    } else {
        Some(0)
    };
    let Some(start) = inside else {
        return Ok(parts);
    };
    let is_zstd = match beginning(first, start)? {
        Some([0x28, 0xb5, 0x2f, 0xfd]) => true,
        // A piece that only says something to programs, which some of them put before the others.
        Some([number, 0x2a, 0x4d, 0x18]) => number >> 4 == 5,
        _ => false,
    };
    if !is_zstd {
        return Ok(parts);
    }
    let taken = Rc::new(Cell::new(0));
    let mut parts = parts.into_iter();
    let in_order = InOrder {
        now: parts.next().map(|(_, part)| part),
        parts,
        position: start,
        taken: taken.clone(),
    };
    let decoder = Decoder::with_buffer(io::BufReader::with_capacity(STEP, in_order))?;
    let unpacked = Unpacked { decoder, taken };
    // Nobody knows how long it is.
    Ok(vec![(0, Source::Unpacked(Box::new(unpacked)))])
}

fn beginning(part: &mut Source, at: u64) -> io::Result<Option<[u8; 4]>> {
    let mut head = [0; 4];
    Ok(fill(part, at, &mut head)?.then_some(head))
}

/// Whether there were enough bytes.
fn fill(part: &mut Source, at: u64, buffer: &mut [u8]) -> io::Result<bool> {
    let mut done = 0;
    while done < buffer.len() {
        match part.read_at(&mut buffer[done..], at + done as u64) {
            Ok((0, _)) => return Ok(false),
            Ok((length, _)) => done += length,
            Err(error) if error.kind() == io::ErrorKind::Interrupted => {}
            Err(error) => return Err(error),
        }
    }
    Ok(true)
}

/// Where the files begin in an rpm package: behind two lists of what it says about itself.
fn behind_rpm(part: &mut Source) -> io::Result<Option<u64>> {
    let mut at = 96_u64;
    for _ in 0..2 {
        let mut head = [0; 16];
        at = at.next_multiple_of(8);
        if !fill(part, at, &mut head)? || !head.starts_with(&[0x8e, 0xad, 0xe8]) {
            return Ok(None);
        }
        let number = |at: usize| {
            u64::from(u32::from_be_bytes([
                head[at],
                head[at + 1],
                head[at + 2],
                head[at + 3],
            ]))
        };
        at += 16 + number(8) * 16 + number(12);
    }
    Ok(Some(at))
}

/// Writes bytes into a file with zstd.
pub struct Squeezing(Encoder<'static, File>);

impl Squeezing {
    /// `level` is how hard it tries, from 1 to 19.
    pub fn new(file: File, level: u32, threads: usize) -> io::Result<Self> {
        let mut encoder = Encoder::new(file, i32::try_from(level).unwrap_or(0))?;
        // So that damage is noticed.
        encoder.include_checksum(true)?;
        encoder.multithread(u32::try_from(threads).unwrap_or(1))?;
        Ok(Self(encoder))
    }

    pub fn write(&mut self, bytes: &[u8]) -> io::Result<()> {
        self.0.write_all(bytes)
    }

    /// Writes the end.
    pub fn finish(self) -> io::Result<()> {
        self.0.finish().map(drop)
    }
}
