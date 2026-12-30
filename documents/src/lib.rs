//! Reads documents that other programs have written and turns them into Markdown: texts of Word and OpenDocument,
//! tables, slides, books, pages of the web, RTF and notebooks. Nothing of a document is ever run or fetched.

mod base64;
mod book;
mod database;
mod entities;
mod layout;
mod model;
mod notebook;
mod office;
mod open;
mod package;
mod page;
mod pages;
mod pdf;
mod rich;
mod run;
mod save;
mod scan;
mod sheet;
mod slides;
mod table;
mod tidy;
mod tree;
mod web;
mod word;

use std::fmt;
use std::io::{self, Read};
use std::path::Path;

pub use layout::{Piece, Sheet as PrintedPage, markdown_of_pages};
pub use model::{Model, View, is_model};
use package::Package;
pub use pages::{Fineness, Pdf, Shrunk, Spot, Take, assemble, shrink};
pub use save::{Saved, Vault, save, vaults};
pub use scan::languages;
pub use tidy::tidy;

/// A picture that belongs to a document. The Markdown names it like a file beside it.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Picture {
    /// A name that no other picture of the document has, such as `image1.png`.
    pub name: String,
    /// What the file contains.
    pub bytes: Vec<u8>,
}

/// A document that was read.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Document {
    /// The whole text. Ends with a line break if there is any.
    pub markdown: String,
    /// The pictures in the order in which the text shows them.
    pub pictures: Vec<Picture>,
}

/// Why a document could not be read.
#[derive(Debug)]
pub enum Problem {
    /// The file could not be read at all.
    System(io::Error),
    /// It is not a kind of document that can be read here.
    Unknown,
    /// It is damaged, or something else than its name says.
    Broken,
    /// It needs a password.
    Locked,
    /// The password is not the right one.
    WrongPassword,
    /// Nobody could look at so much text.
    TooLarge,
    /// A program that is needed for this kind is not installed.
    Missing(String),
    /// There is no text in it, only pictures of texts.
    NoText,
    /// Somebody did not want to wait for it any more.
    Stopped,
}

impl fmt::Display for Problem {
    fn fmt(&self, out: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::System(error) => error.fmt(out),
            Self::Unknown => out.write_str("this kind of document cannot be read"),
            Self::Broken => out.write_str("the document is damaged"),
            Self::Locked => out.write_str("the document needs a password"),
            Self::WrongPassword => out.write_str("the password is wrong"),
            Self::TooLarge => out.write_str("the document is too large"),
            Self::Missing(name) => write!(out, "the program {name} is not installed"),
            Self::NoText => out.write_str("there is no text in it, only pictures"),
            Self::Stopped => out.write_str("stopped"),
        }
    }
}

impl std::error::Error for Problem {}

/// The kinds of documents, by what is in the file.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Kind {
    Word,
    Excel,
    PowerPoint,
    OpenText,
    OpenSheet,
    OpenSlides,
    Book,
    Web,
    Rich,
    Notebook,
    Table,
    Database,
    Pdf,
    Picture,
}

fn kind_by_name(path: &Path) -> Option<Kind> {
    let ending = path.extension()?.to_str()?.to_ascii_lowercase();
    Some(match ending.as_str() {
        "docx" | "docm" | "dotx" | "dotm" => Kind::Word,
        "xlsx" | "xlsm" | "xltx" | "xltm" => Kind::Excel,
        "pptx" | "pptm" | "ppsx" | "ppsm" | "potx" | "potm" => Kind::PowerPoint,
        "odt" | "ott" | "fodt" => Kind::OpenText,
        "ods" | "ots" | "fods" => Kind::OpenSheet,
        "odp" | "otp" | "fodp" => Kind::OpenSlides,
        "epub" => Kind::Book,
        "html" | "htm" | "xhtml" => Kind::Web,
        "rtf" => Kind::Rich,
        "ipynb" => Kind::Notebook,
        "csv" | "tsv" => Kind::Table,
        "sqlite" | "sqlite3" | "db" | "db3" | "s3db" | "sl3" => Kind::Database,
        "pdf" => Kind::Pdf,
        "png" | "jpg" | "jpeg" | "tif" | "tiff" | "bmp" | "webp" | "gif" | "pgm" | "ppm"
        | "pbm" => Kind::Picture,
        _ => return None,
    })
}

/// Many programs give their databases a name of their own.
fn kind_by_start(path: &Path) -> Option<Kind> {
    let mut start = [0; 16];
    std::fs::File::open(path)
        .ok()?
        .read_exact(&mut start)
        .ok()?;
    (start == database::MAGIC).then_some(Kind::Database)
}

/// How much work it is to read a file as a document.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Reading {
    /// [`read`] cannot do it.
    Unknown,
    /// It is a document, and read in a moment.
    Document,
    /// It has printed pages. If these are only pictures, the letters have to be recognized.
    Printed,
    /// It is a picture, in which letters may be recognized.
    Picture,
}

/// How [`read`] would read this file. Only looks at the name, so a database with a strange name is unknown here.
#[must_use]
pub fn reading_of(path: &Path) -> Reading {
    match kind_by_name(path) {
        None => Reading::Unknown,
        Some(Kind::Pdf) => Reading::Printed,
        Some(Kind::Picture) => Reading::Picture,
        Some(_) => Reading::Document,
    }
}

/// What else somebody wants while a document is read.
pub struct Wish<'a> {
    /// If letters may be recognized in pictures, the languages, such as `eng+ukr`. An empty text leaves the choice
    /// to the program that does it. That can take minutes.
    pub languages: Option<String>,
    /// Is asked many times a second whether to go on, with the number of pages that are done and that there are, if
    /// that is known.
    pub go_on: &'a mut dyn FnMut(usize, usize) -> bool,
}

impl fmt::Debug for Wish<'_> {
    fn fmt(&self, out: &mut fmt::Formatter<'_>) -> fmt::Result {
        out.debug_struct("Wish")
            .field("languages", &self.languages)
            .finish_non_exhaustive()
    }
}

/// Longer texts than this are no documents. Archives have a limit of their own.
const LONGEST: u64 = 64 * 1024 * 1024;

/// How much of a document is wanted.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Limits {
    /// The most rows of one table.
    pub rows: usize,
    /// About how many bytes of Markdown are enough. The rest is left out, with a line that says so.
    pub text: usize,
    /// Whether the pictures are wanted.
    pub pictures: bool,
}

impl Limits {
    /// Everything there is.
    pub const ALL: Self = Self {
        rows: usize::MAX,
        text: usize::MAX,
        pictures: true,
    };
    /// As much as somebody looks at before opening the document itself.
    pub const LOOK: Self = Self {
        rows: 500,
        text: 400_000,
        pictures: true,
    };
}

/// Reads a document. This can take seconds, so it should not run in the thread of a window.
///
/// # Errors
/// If the file cannot be read or is no document of a known kind.
pub fn read(path: &Path, limits: Limits) -> Result<Document, Problem> {
    let mut wish = Wish {
        languages: None,
        go_on: &mut |_, _| true,
    };
    read_with(path, limits, &mut wish)
}

fn read_printed(path: &Path, wish: &mut Wish<'_>) -> Result<Document, Problem> {
    let mut pages = pdf::pages(path, wish)?;
    let letters: usize = pages
        .iter()
        .flat_map(|page| &page.pieces)
        .map(|piece| piece.text.trim().len())
        .sum();
    // A scan often has a stamp or a number on each page that is real text.
    if letters < pages.len() * 20 {
        if wish.languages.is_some() {
            pages = scan::pdf(path, pages.len(), wish)?;
        } else if letters == 0 {
            return Err(Problem::NoText);
        }
    }
    document_of(&pages)
}

fn document_of(pages: &[PrintedPage]) -> Result<Document, Problem> {
    let markdown = markdown_of_pages(pages);
    if markdown.is_empty() {
        return Err(Problem::NoText);
    }
    Ok(Document {
        markdown,
        pictures: Vec::new(),
    })
}

/// Like [`read`], but with more wishes: stopping it, and recognizing letters in pictures.
///
/// # Errors
/// If the file cannot be read or is no document of a known kind.
pub fn read_with(path: &Path, limits: Limits, wish: &mut Wish<'_>) -> Result<Document, Problem> {
    let kind = kind_by_name(path)
        .or_else(|| kind_by_start(path))
        .ok_or(Problem::Unknown)?;
    // Nothing was written into it yet.
    if std::fs::metadata(path).map_err(Problem::System)?.len() == 0 {
        return Ok(Document::default());
    }
    // Nobody reads a table line by line, so more of it is wanted.
    let is_sheet = matches!(
        kind,
        Kind::Excel | Kind::OpenSheet | Kind::Table | Kind::Database
    );
    let limits = if is_sheet && limits == Limits::LOOK {
        Limits {
            rows: 5000,
            text: 3_000_000,
            ..limits
        }
    } else {
        limits
    };
    let mut document = match kind {
        Kind::Word => word::read(&mut Package::open(path)?, limits),
        Kind::Excel => sheet::read(&mut Package::open(path)?, limits),
        Kind::PowerPoint => slides::read(&mut Package::open(path)?, limits),
        Kind::OpenText | Kind::OpenSheet | Kind::OpenSlides => open::read(path, limits),
        Kind::Book => book::read(&mut Package::open(path)?, limits),
        Kind::Web => web::read(&bytes_of(path)?, limits),
        Kind::Rich => rich::read(&bytes_of(path)?, limits),
        Kind::Notebook => notebook::read(&bytes_of(path)?, limits),
        Kind::Table => table::read(&bytes_of(path)?, limits),
        Kind::Database => database::read(path, limits),
        Kind::Pdf => read_printed(path, wish),
        Kind::Picture if wish.languages.is_some() => document_of(&[scan::picture(path, wish)?]),
        Kind::Picture => Err(Problem::NoText),
    }?;
    if document.markdown.len() > limits.text {
        cut(&mut document.markdown, limits.text);
    }
    Ok(document)
}

/// Cuts between two blocks, so that no table and no sign is left half.
fn cut(markdown: &mut String, most: usize) {
    let mut end = most;
    while !markdown.is_char_boundary(end) {
        end -= 1;
    }
    // A long table is cut between two rows. It would be a pity to lose all of it.
    let end = markdown[..end]
        .rfind("\n\n")
        .filter(|&at| at > end / 10 * 8)
        .or_else(|| markdown[..end].rfind('\n'))
        .unwrap_or(end);
    markdown.truncate(end);
    markdown.push_str("\n\n\u{2026}\n");
}

fn bytes_of(path: &Path) -> Result<Vec<u8>, Problem> {
    let file = std::fs::File::open(path).map_err(Problem::System)?;
    let mut bytes = Vec::new();
    file.take(LONGEST + 1)
        .read_to_end(&mut bytes)
        .map_err(Problem::System)?;
    if bytes.len() as u64 > LONGEST {
        return Err(Problem::TooLarge);
    }
    Ok(bytes)
}

/// The text of a file that does not say how its letters are written: UTF-8 if that fits, or else the old letters
/// of Windows.
fn letters_of(bytes: &[u8]) -> String {
    if let Some((encoding, _)) = encoding_rs::Encoding::for_bom(bytes) {
        return encoding.decode(bytes).0.into_owned();
    }
    match std::str::from_utf8(bytes) {
        Ok(text) => text.to_owned(),
        Err(_) => encoding_rs::WINDOWS_1252.decode(bytes).0.into_owned(),
    }
}

/// Pictures while a document is read: each gets a name, and the same picture is kept only once.
#[derive(Debug, Default)]
pub(crate) struct Pictures {
    all: Vec<(String, Picture)>,
    are_wanted: bool,
}

impl Pictures {
    pub fn new(limits: Limits) -> Self {
        Self {
            all: Vec::new(),
            are_wanted: limits.pictures,
        }
    }

    /// The name for the picture under `part` of the package, or nothing if it cannot be shown.
    pub fn from(&mut self, package: &mut Package, part: &str) -> Option<String> {
        if !self.are_wanted {
            return None;
        }
        if let Some((_, picture)) = self.all.iter().find(|(own, _)| own == part) {
            return Some(picture.name.clone());
        }
        let bytes = package.bytes(part).ok().flatten()?;
        self.add(part, bytes)
    }

    /// Takes a picture that `part` stands for from now on.
    pub fn add(&mut self, part: &str, bytes: Vec<u8>) -> Option<String> {
        if !self.are_wanted || bytes.is_empty() {
            return None;
        }
        let ending = ending_of(&bytes)?;
        let name = format!("image{}.{ending}", self.all.len() + 1);
        self.all.push((
            part.to_owned(),
            Picture {
                name: name.clone(),
                bytes,
            },
        ));
        Some(name)
    }

    pub fn count(&self) -> usize {
        self.all.len()
    }

    pub fn done(self) -> Vec<Picture> {
        self.all.into_iter().map(|(_, picture)| picture).collect()
    }
}

/// The ending for a picture, by its first bytes. Drawings of old Windows programs are left out, because nothing
/// shows them.
fn ending_of(bytes: &[u8]) -> Option<&'static str> {
    let start = &bytes[..bytes.len().min(512)];
    Some(match start {
        [0x89, b'P', b'N', b'G', ..] => "png",
        [0xff, 0xd8, 0xff, ..] => "jpg",
        [b'G', b'I', b'F', b'8', ..] => "gif",
        [b'B', b'M', ..] => "bmp",
        [b'I', b'I', 42, 0, ..] | [b'M', b'M', 0, 42, ..] => "tiff",
        [
            b'R',
            b'I',
            b'F',
            b'F',
            _,
            _,
            _,
            _,
            b'W',
            b'E',
            b'B',
            b'P',
            ..,
        ] => "webp",
        _ if String::from_utf8_lossy(start).contains("<svg") => "svg",
        _ => return None,
    })
}
