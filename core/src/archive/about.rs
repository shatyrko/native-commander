//! What a person wants to know about an archive or a package before opening it: who has made it, what it is for, what
//! it needs, and what lies in it. All of that is read in one pass.

use std::collections::HashMap;
use std::ffi::{OsStr, OsString};
use std::fs::File;
use std::io;
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::FileExt;
use std::path::Path;

use super::formats::{Named, is_later_part, named, parts, stem};
use super::letters::readable;
use super::library::Reader;
use super::{Trouble, password};
use crate::entry::Kind;

/// So many files are listed with their paths.
const MOST_PATHS: usize = 500;
/// So many entries are kept of the first level.
const MOST_TOP: usize = 2000;
/// Files with facts are small.
const LONGEST: usize = 8 << 20;

/// The endings of packages that are archives, but that nobody opens like one.
const PACKAGES: [&str; 7] = ["jar", "war", "ear", "apk", "whl", "xpi", "vsix"];

/// What sort of archive it is.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
#[repr(u8)]
pub enum Sort {
    /// Files that somebody has packed.
    #[default]
    Archive = 0,
    /// One compressed file.
    OneFile = 1,
    /// `.deb`
    Debian = 2,
    /// `.rpm`
    Rpm = 3,
    /// `.pkg.tar.zst`
    Arch = 4,
    /// `.jar`
    Java = 5,
    /// `.apk`
    Android = 6,
    /// `.whl`
    Python = 7,
    /// `.iso`
    Disc = 8,
}

/// Something that lies directly in the archive.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Top {
    /// Its name.
    pub name: OsString,
    /// Whether other things are in it.
    pub is_folder: bool,
    /// How many files, itself included if it is one.
    pub files: u64,
    /// Bytes of all of them.
    pub size: u64,
}

/// What an archive says about itself. Texts that it does not have are empty.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct About {
    /// What it is.
    pub sort: Sort,
    /// Of the program in it.
    pub name: String,
    /// Of the program in it.
    pub version: String,
    /// One line.
    pub summary: String,
    /// Several lines.
    pub description: String,
    /// The person or company that has made the package.
    pub maker: String,
    /// The rules for using it.
    pub license: String,
    /// Its page on the web.
    pub homepage: String,
    /// The computers that it is for.
    pub architecture: String,
    /// Other packages, or what an app may do on a phone.
    pub needs: Vec<String>,
    /// Bytes that it says it will take; 0 if it does not.
    pub installed: u64,
    /// Files in it.
    pub files: u64,
    /// Folders in it.
    pub folders: u64,
    /// Bytes of all files.
    pub size: u64,
    /// Whether something in it needs a password.
    pub is_locked: bool,
    /// Whether there is more that was not read.
    pub is_cut: bool,
    /// The first level, the largest first.
    pub top: Vec<Top>,
    /// The first files of a package.
    pub paths: Vec<OsString>,
}

/// Whether [`about`] can say something about a file with this name.
pub fn is_told_name(name: &OsStr) -> bool {
    named(name) != Named::Other
        || Path::new(name)
            .extension()
            .and_then(OsStr::to_str)
            .is_some_and(|ending| PACKAGES.contains(&ending.to_ascii_lowercase().as_str()))
}

/// Reads what an archive says about itself. If `go_on` says no, the rest is left out.
pub fn about(path: &Path, go_on: &mut dyn FnMut() -> bool) -> Result<About, Trouble> {
    let name = path.file_name().unwrap_or_default();
    let is_one_file = named(name) == Named::OneFile;
    if is_later_part(name) {
        return Err(Trouble::NotAnArchive);
    }
    let mut about = About {
        sort: if is_one_file {
            Sort::OneFile
        } else {
            Sort::Archive
        },
        ..About::default()
    };
    let start = first_bytes(path)?;
    if let Some(header) = rpm_header(path, &start) {
        about.sort = Sort::Rpm;
        about.take_rpm(&header);
    } else if let Some(disc) = first_disc_page(path) {
        about.sort = Sort::Disc;
        about.take_disc(&disc);
    }
    let mut counted = Counted::default();
    let mut control = Vec::new();
    let is_known = about.sort == Sort::Rpm || about.sort == Sort::Disc;
    let mut step = |_| go_on();
    let password = password(path);
    let mut reader = match Reader::open(&parts(path), is_one_file, password.as_deref(), &mut step) {
        Ok(reader) => reader,
        Err(_) if is_known => {
            about.is_cut = true;
            return Ok(about);
        }
        Err(trouble) => return Err(trouble),
    };
    loop {
        let header = match reader.next() {
            Ok(Some(header)) => header,
            Ok(None) => break,
            // What is known by now is better than nothing.
            Err(Trouble::Stopped) => {
                about.is_cut = true;
                break;
            }
            Err(_) if is_known || counted.files + counted.folders > 0 => {
                about.is_cut = true;
                break;
            }
            Err(trouble) => return Err(trouble),
        };
        about.is_locked |= header.is_locked;
        let inside = clean(&header.name);
        if is_one_file {
            counted.add(stem(name).as_bytes(), Kind::File, header.size.unwrap_or(0));
            break;
        }
        let wanted = !header.is_locked && header.kind == Kind::File && is_about(&inside);
        if wanted {
            let bytes = match contents(&mut reader) {
                Ok(bytes) => bytes,
                Err(Trouble::Stopped) => {
                    about.is_cut = true;
                    break;
                }
                Err(_) => Vec::new(),
            };
            if inside.starts_with(b"control.tar") {
                control = bytes;
            } else {
                about.take(&inside, &bytes);
            }
        }
        counted.add(&inside, header.kind, header.size.unwrap_or(0));
    }
    drop(reader);
    if !control.is_empty() {
        about.sort = Sort::Debian;
        // The files are in a second archive. If that cannot be read, there may be a list of them.
        let listed = about.take_debian(control);
        let mut inside = Counted::default();
        let mut step = |_| go_on();
        if let Some((file, start, length)) = debian_files(path) {
            if let Ok(mut reader) = Reader::of_section(file, start, length, &mut step) {
                about.is_cut |= inside.add_all(&mut reader);
            }
        }
        counted = if inside.files + inside.folders > 0 {
            inside
        } else {
            listed
        };
    }
    if about.sort == Sort::Arch {
        // Notes for the installer.
        let is_note = |path: &OsStr| path.as_bytes().starts_with(b".");
        counted.files -= counted
            .top
            .values()
            .filter(|top| !top.is_folder && is_note(&top.name))
            .count() as u64;
        counted
            .top
            .retain(|_, top| top.is_folder || !is_note(&top.name));
        counted.paths.retain(|path| !is_note(path));
    }
    about.files = counted.files;
    about.folders = counted.folders;
    about.size = counted.size;
    about.top = counted.top.into_values().collect();
    about
        .top
        .sort_by(|one, two| (two.size, &one.name).cmp(&(one.size, &two.name)));
    about.paths = counted.paths;
    Ok(about)
}

/// What was seen in an archive so far.
#[derive(Default)]
struct Counted {
    files: u64,
    folders: u64,
    size: u64,
    top: HashMap<Vec<u8>, Top>,
    paths: Vec<OsString>,
}

impl Counted {
    /// Everything that the reader finds. Says whether there is more that it could not read.
    fn add_all(&mut self, reader: &mut Reader<'_>) -> bool {
        loop {
            match reader.next() {
                Ok(Some(header)) => {
                    self.add(&clean(&header.name), header.kind, header.size.unwrap_or(0));
                }
                Ok(None) => return false,
                Err(_) => return true,
            }
        }
    }

    fn add(&mut self, inside: &[u8], kind: Kind, size: u64) {
        if inside.is_empty() {
            return;
        }
        let is_folder = kind == Kind::Folder;
        self.files += u64::from(!is_folder);
        self.folders += u64::from(is_folder);
        self.size = self.size.saturating_add(size);
        let mut steps = inside.splitn(2, |byte| *byte == b'/');
        let first = steps.next().unwrap_or_default();
        if self.top.len() < MOST_TOP || self.top.contains_key(first) {
            let top = self.top.entry(first.to_vec()).or_insert_with(|| Top {
                name: readable(first.to_vec()),
                is_folder: false,
                files: 0,
                size: 0,
            });
            top.is_folder |= is_folder || steps.next().is_some();
            top.files += u64::from(!is_folder);
            top.size = top.size.saturating_add(size);
        }
        if !is_folder && self.paths.len() < MOST_PATHS {
            self.paths.push(readable(inside.to_vec()));
        }
    }
}

/// The path without `./` in front and without steps that lead nowhere.
fn clean(name: &[u8]) -> Vec<u8> {
    let steps = name.split(|byte| *byte == b'/');
    let steps: Vec<&[u8]> = steps
        .filter(|step| !step.is_empty() && *step != b"." && *step != b"..")
        .collect();
    steps.join(&b'/')
}

/// Whether this file says something about the archive.
fn is_about(inside: &[u8]) -> bool {
    matches!(
        inside,
        b".PKGINFO" | b"META-INF/MANIFEST.MF" | b"AndroidManifest.xml"
    ) || inside.starts_with(b"control.tar")
        || (inside.ends_with(b".dist-info/METADATA")
            && inside.iter().filter(|byte| **byte == b'/').count() == 1)
}

fn contents(reader: &mut Reader<'_>) -> Result<Vec<u8>, Trouble> {
    let mut bytes = Vec::new();
    while let Some((offset, block)) = reader.block()? {
        let offset = usize::try_from(offset).unwrap_or(usize::MAX);
        if offset.saturating_add(block.len()) > LONGEST {
            return Err(Trouble::TooLarge);
        }
        bytes.resize(offset.max(bytes.len()), 0);
        bytes.extend_from_slice(block);
    }
    Ok(bytes)
}

fn text(bytes: &[u8]) -> String {
    String::from_utf8_lossy(bytes).into_owned()
}

fn first_bytes(path: &Path) -> io::Result<[u8; 16]> {
    let mut start = [0; 16];
    File::open(path)?.read_at(&mut start, 0)?;
    Ok(start)
}

/// Where in a Debian package the archive with its files lies: the start and the length.
fn debian_files(path: &Path) -> Option<(File, u64, u64)> {
    const HEAD: u64 = 60;
    let file = File::open(path).ok()?;
    let mut at = 8;
    // There are three parts, and sometimes one with a signature.
    for _ in 0..8 {
        let mut head = [0; HEAD as usize];
        file.read_exact_at(&mut head, at).ok()?;
        let length = std::str::from_utf8(&head[48..58]).ok()?;
        let length: u64 = length.trim().parse().ok()?;
        if head.starts_with(b"data.tar") {
            return Some((file, at + HEAD, length));
        }
        at = at.checked_add(HEAD + length + length % 2)?;
    }
    None
}

/// `Name: value` in lines. A line that begins with a space belongs to the one before.
fn fields(text: &str) -> (HashMap<String, String>, &str) {
    let mut fields: HashMap<String, String> = HashMap::new();
    let mut last = String::new();
    let mut at = 0;
    for line in text.split_inclusive('\n') {
        at += line.len();
        let line = line.trim_end_matches(['\r', '\n']);
        if line.is_empty() {
            break;
        }
        if let Some(more) = line.strip_prefix([' ', '\t']) {
            if let Some(value) = fields.get_mut(&last) {
                value.push('\n');
                value.push_str(more);
            }
        } else if let Some((name, value)) = line.split_once(':') {
            last = name.trim().to_ascii_lowercase();
            // The same name again: `Requires-Dist`.
            let all = fields.entry(last.clone()).or_default();
            if !all.is_empty() {
                all.push('\n');
            }
            all.push_str(value.trim());
        }
    }
    (fields, &text[at..])
}

impl About {
    fn take(&mut self, inside: &[u8], bytes: &[u8]) {
        match inside {
            b".PKGINFO" => self.take_arch(&text(bytes)),
            b"META-INF/MANIFEST.MF" if self.sort == Sort::Archive => self.take_java(&text(bytes)),
            b"AndroidManifest.xml" => self.take_android(bytes),
            _ if inside.ends_with(b"METADATA") => self.take_python(&text(bytes)),
            _ => {}
        }
    }

    fn take_arch(&mut self, text: &str) {
        self.sort = Sort::Arch;
        for line in text.lines() {
            let Some((name, value)) = line.split_once('=') else {
                continue;
            };
            let value = value.trim().to_owned();
            match name.trim() {
                "pkgname" => self.name = value,
                "pkgver" => self.version = value,
                "pkgdesc" => self.summary = value,
                "url" => self.homepage = value,
                "packager" => self.maker = value,
                "license" => add(&mut self.license, &value),
                "arch" => self.architecture = value,
                "size" => self.installed = value.parse().unwrap_or(0),
                "depend" => self.needs.push(value),
                _ => {}
            }
        }
    }

    fn take_java(&mut self, text: &str) {
        self.sort = Sort::Java;
        // Long lines are cut after 72 bytes and go on in the next one, behind a space.
        let whole = text.replace("\r\n", "\n").replace("\n ", "");
        let (mut fields, _) = fields(&whole);
        let mut first = |names: &[&str]| {
            let found = names
                .iter()
                .find_map(|name| fields.remove(*name).filter(|value| !value.is_empty()));
            found.unwrap_or_default()
        };
        self.name = first(&[
            "implementation-title",
            "bundle-name",
            "specification-title",
            "automatic-module-name",
        ]);
        self.version = first(&[
            "implementation-version",
            "bundle-version",
            "specification-version",
        ]);
        self.maker = first(&[
            "implementation-vendor",
            "bundle-vendor",
            "specification-vendor",
            "created-by",
        ]);
        self.license = first(&["bundle-license"]);
        self.homepage = first(&["bundle-docurl", "implementation-url"]);
        self.summary = first(&["bundle-description"]);
    }

    fn take_python(&mut self, text: &str) {
        self.sort = Sort::Python;
        let (mut fields, rest) = fields(text);
        let mut take = |name: &str| fields.remove(name).unwrap_or_default();
        self.name = take("name");
        self.version = take("version");
        self.summary = take("summary");
        self.maker = [take("author"), take("author-email")]
            .into_iter()
            .find(|name| !name.is_empty())
            .unwrap_or_default();
        self.license = [take("license-expression"), take("license")]
            .into_iter()
            .find(|name| !name.is_empty())
            .and_then(|license| license.lines().next().map(str::to_owned))
            .unwrap_or_default();
        self.homepage = take("home-page");
        if self.homepage.is_empty() {
            // `Homepage, https://…`
            let links = take("project-url");
            let link = links.lines().next().and_then(|line| line.split_once(", "));
            self.homepage = link.map_or(String::new(), |(_, link)| link.to_owned());
        }
        self.needs = take("requires-dist").lines().map(str::to_owned).collect();
        if rest.len() < 4000 {
            rest.trim().clone_into(&mut self.description);
        }
    }

    /// The files of a Debian package are in a second archive. The first one has a list of them.
    fn take_debian(&mut self, control: Vec<u8>) -> Counted {
        let mut counted = Counted::default();
        let mut step = |_| true;
        let Ok(mut reader) = Reader::of_bytes(control, &mut step) else {
            return counted;
        };
        while let Ok(Some(header)) = reader.next() {
            let inside = clean(&header.name);
            if inside == b"control" {
                let bytes = contents(&mut reader).unwrap_or_default();
                self.take_control(&text(&bytes));
            } else if inside == b"md5sums" {
                let bytes = contents(&mut reader).unwrap_or_default();
                for line in bytes.split(|byte| *byte == b'\n') {
                    if let Some(place) = line.iter().position(|byte| *byte == b' ') {
                        counted.add(&clean(line[place..].trim_ascii()), Kind::File, 0);
                    }
                }
            }
        }
        // It does not say how large each of them is.
        counted.size = 0;
        counted
    }

    fn take_control(&mut self, text: &str) {
        let (mut fields, _) = fields(text);
        let mut take = |name: &str| fields.remove(name).unwrap_or_default();
        self.name = take("package");
        self.version = take("version");
        self.architecture = take("architecture");
        self.maker = take("maintainer");
        self.homepage = take("homepage");
        self.installed = take("installed-size").parse::<u64>().unwrap_or(0) * 1024;
        let needs = [take("pre-depends"), take("depends")];
        self.needs = needs
            .iter()
            .flat_map(|list| list.split(','))
            .map(|one| one.trim().to_owned())
            .filter(|one| !one.is_empty())
            .collect();
        let description = take("description");
        let (summary, rest) = description.split_once('\n').unwrap_or((&description, ""));
        summary.clone_into(&mut self.summary);
        // A line with a dot is an empty one.
        let lines = rest
            .lines()
            .map(|line| if line.trim() == "." { "" } else { line });
        self.description = lines.collect::<Vec<_>>().join("\n");
    }

    fn take_rpm(&mut self, header: &Rpm) {
        let one = |tag| header.texts(tag).into_iter().next().unwrap_or_default();
        self.name = one(1000);
        self.version = one(1001);
        let release = one(1002);
        if !release.is_empty() {
            self.version = format!("{}-{release}", self.version);
        }
        self.summary = one(1004);
        self.description = one(1005);
        self.maker = [one(1011), one(1015)]
            .into_iter()
            .find(|name| !name.is_empty())
            .unwrap_or_default();
        self.license = one(1014);
        self.homepage = one(1020);
        self.architecture = one(1022);
        self.installed = header
            .number(5009)
            .or_else(|| header.number(1009))
            .unwrap_or(0);
        let mut needs = header.texts(1049);
        // `rpmlib(…)` are abilities of the installer.
        needs.retain(|need| !need.starts_with("rpmlib("));
        needs.sort();
        needs.dedup();
        self.needs = needs;
    }

    fn take_disc(&mut self, page: &[u8]) {
        let field = |start: usize, length: usize| {
            let text = text(&page[start..start + length]);
            text.trim_matches([' ', '\0']).to_owned()
        };
        self.name = field(40, 32);
        let maker = [field(318, 128), field(446, 128)]
            .into_iter()
            .find(|name| !name.is_empty());
        // It may be the name of a file with the text.
        self.maker = maker
            .filter(|name| !name.starts_with('_'))
            .unwrap_or_default();
    }

    fn take_android(&mut self, bytes: &[u8]) {
        self.sort = Sort::Android;
        for (tag, attributes) in android_tags(bytes).unwrap_or_default() {
            let value = |name: &str| {
                let found = attributes.iter().find(|(own, _)| own == name);
                found.map_or(String::new(), |(_, value)| value.clone())
            };
            match tag.as_str() {
                "manifest" => {
                    self.name = value("package");
                    self.version = value("versionName");
                }
                "uses-sdk" => {
                    let least = value("minSdkVersion");
                    if !least.is_empty() {
                        self.architecture = format!("Android API {least}");
                    }
                }
                "uses-permission" => self.needs.push(value("name")),
                "application" => self.summary = value("label"),
                _ => {}
            }
        }
        self.needs.retain(|need| !need.is_empty());
    }
}

fn add(all: &mut String, more: &str) {
    if !all.is_empty() {
        all.push_str(", ");
    }
    all.push_str(more);
}

// ---- Packages of Red Hat, Fedora and SUSE ----

/// A list of values with numbers for names.
struct Rpm {
    index: Vec<[u32; 4]>,
    store: Vec<u8>,
}

fn number_at(bytes: &[u8], at: usize) -> Option<u32> {
    Some(u32::from_be_bytes(bytes.get(at..at + 4)?.try_into().ok()?))
}

fn rpm_header(path: &Path, start: &[u8; 16]) -> Option<Rpm> {
    if !start.starts_with(&[0xed, 0xab, 0xee, 0xdb]) {
        return None;
    }
    let file = File::open(path).ok()?;
    // Behind the signature, which looks the same, comes the real one.
    let (_, end) = rpm_values(&file, 96)?;
    let (header, _) = rpm_values(&file, end.next_multiple_of(8))?;
    Some(header)
}

fn rpm_values(file: &File, at: u64) -> Option<(Rpm, u64)> {
    let mut head = [0; 16];
    file.read_exact_at(&mut head, at).ok()?;
    if !head.starts_with(&[0x8e, 0xad, 0xe8]) {
        return None;
    }
    let count = number_at(&head, 8)? as usize;
    let size = number_at(&head, 12)? as usize;
    if count > 100_000 || size > 256 << 20 {
        return None;
    }
    let mut bytes = vec![0; count * 16 + size];
    file.read_exact_at(&mut bytes, at + 16).ok()?;
    let store = bytes.split_off(count * 16);
    let index = bytes.chunks_exact(16).filter_map(|entry| {
        Some([
            number_at(entry, 0)?,
            number_at(entry, 4)?,
            number_at(entry, 8)?,
            number_at(entry, 12)?,
        ])
    });
    let index = index.collect();
    Some((Rpm { index, store }, at + 16 + (count * 16 + size) as u64))
}

impl Rpm {
    fn find(&self, tag: u32) -> Option<(u32, usize, usize)> {
        let entry = self.index.iter().find(|entry| entry[0] == tag)?;
        Some((entry[1], entry[2] as usize, entry[3] as usize))
    }

    fn texts(&self, tag: u32) -> Vec<String> {
        let Some((6 | 8 | 9, at, count)) = self.find(tag) else {
            return Vec::new();
        };
        let store = self.store.get(at..).unwrap_or_default();
        store
            .split(|byte| *byte == 0)
            .take(count.min(5000))
            .map(text)
            .collect()
    }

    fn number(&self, tag: u32) -> Option<u64> {
        let (kind, at, _) = self.find(tag)?;
        let high = u64::from(number_at(&self.store, at)?);
        match kind {
            4 => Some(high),
            5 => Some(high << 32 | u64::from(number_at(&self.store, at + 4)?)),
            _ => None,
        }
    }
}

// ---- Discs ----

/// The page of a disc that has its name.
fn first_disc_page(path: &Path) -> Option<Vec<u8>> {
    let mut page = vec![0; 2048];
    File::open(path)
        .ok()?
        .read_exact_at(&mut page, 16 * 2048)
        .ok()?;
    (page[0] == 1 && &page[1..6] == b"CD001").then_some(page)
}

// ---- Apps for Android ----

type Tag = (String, Vec<(String, String)>);

/// The tags of an `AndroidManifest.xml`, which is not written with letters but with numbers.
fn android_tags(bytes: &[u8]) -> Option<Vec<Tag>> {
    let short = |at: usize| Some(u16::from_le_bytes(bytes.get(at..at + 2)?.try_into().ok()?));
    let long = |at: usize| Some(u32::from_le_bytes(bytes.get(at..at + 4)?.try_into().ok()?));
    let (mut words, mut numbers, mut tags) = (Vec::new(), Vec::new(), Vec::new());
    let mut at = usize::from(short(2)?);
    while at + 8 <= bytes.len() {
        let size = long(at + 4)? as usize;
        if size < 8 {
            break;
        }
        match short(at)? {
            // The words
            1 => {
                let count = long(at + 8)? as usize;
                let is_utf8 = long(at + 16)? & 0x100 != 0;
                let start = at + long(at + 20)? as usize;
                for index in 0..count.min(100_000) {
                    let place = start + long(at + 28 + index * 4)? as usize;
                    words.push(android_word(bytes, place, is_utf8).unwrap_or_default());
                }
            }
            // What the first words mean, for programs that have removed them
            0x180 => {
                numbers = (at + 8..at + size).step_by(4).map_while(long).collect();
            }
            // The beginning of a tag
            0x102 if tags.len() < 5000 => {
                let word = |index: u32| words.get(index as usize).cloned().unwrap_or_default();
                let first = at + 16 + usize::from(short(at + 24)?);
                let step = usize::from(short(at + 26)?).max(20);
                let mut attributes = Vec::new();
                for index in 0..usize::from(short(at + 28)?) {
                    let place = first + index * step;
                    let name = long(place + 4)?;
                    let name = match numbers.get(name as usize) {
                        Some(0x0101_021c) => "versionName".to_owned(),
                        Some(0x0101_020c) => "minSdkVersion".to_owned(),
                        Some(0x0101_0003) => "name".to_owned(),
                        Some(0x0101_0001) => "label".to_owned(),
                        _ => word(name),
                    };
                    let value = long(place + 16)?;
                    let value = match bytes.get(place + 15)? {
                        3 => word(value),
                        0x10 => value.to_string(),
                        // It stands in a file with texts for all languages.
                        _ => String::new(),
                    };
                    attributes.push((name, value));
                }
                tags.push((word(long(at + 20)?), attributes));
            }
            _ => {}
        }
        at += size;
    }
    Some(tags)
}

fn android_word(bytes: &[u8], at: usize, is_utf8: bool) -> Option<String> {
    if is_utf8 {
        // Two lengths: in letters and in bytes, each with one or two bytes.
        let skip = |at: usize| Some(at + 1 + usize::from(bytes.get(at)? >> 7));
        let place = skip(at)?;
        let start = skip(place)?;
        let first = usize::from(*bytes.get(place)?);
        let length = if first & 0x80 == 0 {
            first
        } else {
            (first & 0x7f) << 8 | usize::from(*bytes.get(place + 1)?)
        };
        return Some(text(bytes.get(start..start + length)?));
    }
    let unit = |at: usize| Some(u16::from_le_bytes(bytes.get(at..at + 2)?.try_into().ok()?));
    let first = usize::from(unit(at)?);
    let (length, start) = if first & 0x8000 == 0 {
        (first, at + 2)
    } else {
        ((first & 0x7fff) << 16 | usize::from(unit(at + 2)?), at + 4)
    };
    let units: Option<Vec<u16>> = (0..length.min(1 << 20))
        .map(|index| unit(start + index * 2))
        .collect();
    Some(String::from_utf16_lossy(&units?))
}

#[cfg(test)]
#[allow(clippy::unwrap_used)]
mod tests {
    use std::fs;
    use std::os::fd::AsFd;
    use std::path::PathBuf;

    use super::super::library::{Writer, Written};
    use super::*;
    use crate::entry::Timestamp;

    struct Place(tempfile::TempDir);

    impl Place {
        fn new() -> Self {
            Self(tempfile::tempdir().unwrap())
        }

        fn packed(&self, name: &str, format: Written, files: &[(&str, &[u8])]) -> PathBuf {
            let path = self.0.path().join(name);
            let file = File::create(&path).unwrap();
            let mut writer = Writer::new(file.as_fd(), format, None, 1, None).unwrap();
            let time = Timestamp {
                seconds: 1,
                nanos: 0,
            };
            for (name, contents) in files {
                let size = contents.len() as u64;
                let name = OsStr::new(name);
                writer
                    .begin(name, Kind::File, size, (0o644, time), None)
                    .unwrap();
                writer.write(contents).unwrap();
                writer.finish().unwrap();
            }
            writer.close().unwrap();
            path
        }

        fn written(&self, name: &str, bytes: &[u8]) -> PathBuf {
            let path = self.0.path().join(name);
            fs::write(&path, bytes).unwrap();
            path
        }
    }

    fn told(path: &Path) -> About {
        about(path, &mut || true).unwrap()
    }

    #[test]
    fn an_archive_tells_what_fills_it() {
        let place = Place::new();
        let files: [(&str, &[u8]); 4] = [
            ("./a/one", b"1234"),
            ("b.txt", b"12"),
            ("a/two/three", b"12345"),
            ("c/x", b""),
        ];
        for (name, format) in [
            ("a.zip", Written::Zip),
            ("a.tar.zst", Written::TarZst),
            ("a.7z", Written::SevenZip),
        ] {
            let told = told(&place.packed(name, format, &files));
            assert_eq!(
                (told.sort, told.files, told.size),
                (Sort::Archive, 4, 11),
                "{name}"
            );
            let top: Vec<_> = told
                .top
                .iter()
                .map(|top| {
                    (
                        top.name.to_str().unwrap(),
                        top.is_folder,
                        top.files,
                        top.size,
                    )
                })
                .collect();
            assert_eq!(
                top,
                [("a", true, 2, 9), ("b.txt", false, 1, 2), ("c", true, 1, 0)]
            );
            assert_eq!(told.paths[0], "a/one");
            assert!(!told.is_cut && !told.is_locked);
        }
        let path = place.packed("b.tar", Written::Tar, &files);
        let mut asked = 0;
        let stopped = about(&path, &mut || {
            asked += 1;
            asked < 1
        });
        assert!(stopped.is_err() || stopped.unwrap().is_cut);
        assert!(
            about(
                &place.written("c.zip", b"nothing of that kind"),
                &mut || true
            )
            .is_err()
        );
    }

    #[test]
    fn packages_with_a_file_about_themselves() {
        let place = Place::new();
        let arch = b"# Generated\npkgname = tree\npkgver = 2.1-1\npkgdesc = Lists = everything\nurl = https://a.b\nsize = \
                     1000\narch = x86_64\nlicense = GPL\nlicense = MIT\ndepend = glibc\ndepend = sh\n";
        let arch = told(&place.packed(
            "tree-2.1-1-x86_64.pkg.tar.zst",
            Written::TarZst,
            &[(".PKGINFO", arch), ("usr/bin/tree", b"xx")],
        ));
        assert_eq!(
            (arch.sort, arch.name.as_str(), arch.version.as_str()),
            (Sort::Arch, "tree", "2.1-1")
        );
        assert_eq!(
            (arch.summary.as_str(), arch.license.as_str(), arch.installed),
            ("Lists = everything", "GPL, MIT", 1000)
        );
        assert_eq!(
            (arch.needs, arch.files),
            (vec!["glibc".to_owned(), "sh".to_owned()], 1)
        );

        let java = b"Manifest-Version: 1.0\r\nBundle-Name: A very long na\r\n me\r\nBundle-Version: 3\r\n\r\nName: x\r\n";
        let java = told(&place.packed("a.jar", Written::Zip, &[("META-INF/MANIFEST.MF", java)]));
        assert_eq!(
            (java.sort, java.name.as_str(), java.version.as_str()),
            (Sort::Java, "A very long name", "3")
        );

        let python = b"Metadata-Version: 2.1\nName: six\nVersion: 1.16\nAuthor: B\nProject-URL: Home, https://six\nRequires-Dist: \
                       a (>1)\nRequires-Dist: b\n\n# Six\n\nHelps.\n";
        let python = told(&place.packed(
            "six-1.16-py3.whl",
            Written::Zip,
            &[("six-1.16.dist-info/METADATA", python), ("six.py", b"")],
        ));
        assert_eq!(
            (python.sort, python.name.as_str(), python.homepage.as_str()),
            (Sort::Python, "six", "https://six")
        );
        assert_eq!(
            (python.needs.len(), python.description.as_str()),
            (2, "# Six\n\nHelps.")
        );
    }

    #[test]
    fn a_debian_package_has_an_archive_in_it() {
        let place = Place::new();
        let control = b"Package: tree\nVersion: 2.1\nArchitecture: amd64\nMaintainer: A <a@b>\nInstalled-Size: 12\nDepends: \
                        libc6 (>= 2.34), sh\nDescription: lists files\n Shows them\n .\n as a tree.\n";
        let sums = b"0123  usr/bin/tree\n4567  usr/share/doc/tree/copyright\n";
        let inner = fs::read(place.packed(
            "control.tar",
            Written::TarXz,
            &[("./control", control), ("./md5sums", sums)],
        ))
        .unwrap();
        let files = place.packed(
            "data.tar",
            Written::TarXz,
            &[("./usr/bin/tree", b"program"), ("./usr/readme", b"text")],
        );
        let files = fs::read(files).unwrap();
        let mut ar = b"!<arch>\n".to_vec();
        for (name, bytes) in [
            ("debian-binary", b"2.0\n".as_slice()),
            ("control.tar.xz", &inner),
            ("data.tar.xz", &files),
        ] {
            ar.extend(
                format!(
                    "{name:<16}{:<12}{:<6}{:<6}{:<8}{:<10}`\n",
                    0,
                    0,
                    0,
                    100_644,
                    bytes.len()
                )
                .bytes(),
            );
            ar.extend(bytes);
            if bytes.len() % 2 == 1 {
                ar.push(b'\n');
            }
        }
        let told = told(&place.written("tree.deb", &ar));
        assert_eq!(
            (told.sort, told.name.as_str(), told.installed),
            (Sort::Debian, "tree", 12 * 1024)
        );
        assert_eq!(
            (told.summary.as_str(), told.description.as_str()),
            ("lists files", "Shows them\n\nas a tree.")
        );
        assert_eq!(told.needs, ["libc6 (>= 2.34)", "sh"]);
        assert_eq!((told.files, told.size, told.is_cut), (2, 11, false));
        assert_eq!(told.paths, ["usr/bin/tree", "usr/readme"]);
    }

    #[test]
    fn a_debian_package_may_only_have_a_list_of_its_files() {
        let place = Place::new();
        let inner = place.packed(
            "control.tar",
            Written::TarXz,
            &[
                ("./control", b"Package: a\n"),
                ("./md5sums", b"0123  usr/bin/a\n"),
            ],
        );
        let inner = fs::read(inner).unwrap();
        let length = inner.len();
        let mut ar = format!("!<arch>\n{:<48}{length:<10}`\n", "control.tar.xz").into_bytes();
        ar.extend(&inner);
        let told = told(&place.written("a.deb", &ar));
        assert_eq!((told.sort, told.files), (Sort::Debian, 1));
        assert_eq!(told.paths, ["usr/bin/a"]);
    }

    #[test]
    fn a_package_of_fedora() {
        let values = |entries: &[(u32, u32, &[u8], u32)]| {
            let (mut index, mut store) = (Vec::new(), Vec::new());
            for (tag, kind, bytes, count) in entries {
                for number in [*tag, *kind, store.len() as u32, *count] {
                    index.extend(number.to_be_bytes());
                }
                store.extend_from_slice(bytes);
            }
            let mut all = vec![0x8e, 0xad, 0xe8, 1, 0, 0, 0, 0];
            all.extend((entries.len() as u32).to_be_bytes());
            all.extend((store.len() as u32).to_be_bytes());
            all.extend(index);
            all.extend(store);
            all
        };
        let mut rpm = vec![0xed, 0xab, 0xee, 0xdb, 3, 0];
        rpm.resize(96, 0);
        rpm.extend(values(&[(1000, 7, b"abc", 3)]));
        rpm.resize(rpm.len().next_multiple_of(8), 0);
        rpm.extend(values(&[
            (1009, 4, &5000_u32.to_be_bytes(), 1),
            (1000, 6, b"tree\0", 1),
            (1001, 6, b"2.1\0", 1),
            (1002, 6, b"4.fc43\0", 1),
            (1004, 9, b"Lists files\0", 1),
            (1049, 8, b"libc\0rpmlib(X)\0bash\0libc\0", 4),
        ]));
        // What is packed in it is damaged, but the facts are there.
        let told = told(&Place::new().written("tree.rpm", &rpm));
        assert_eq!(
            (told.sort, told.name.as_str(), told.version.as_str()),
            (Sort::Rpm, "tree", "2.1-4.fc43")
        );
        assert_eq!(
            (told.summary.as_str(), told.installed, told.is_cut),
            ("Lists files", 5000, true)
        );
        assert_eq!(told.needs, ["bash", "libc"]);
        for length in 0..rpm.len() {
            let _ = about(
                &Place::new().written("tree.rpm", &rpm[..length]),
                &mut || true,
            );
        }
    }

    #[test]
    fn an_app_for_a_phone() {
        let words = [
            "manifest",
            "package",
            "org.a",
            "",
            "1.2",
            "uses-permission",
            "name",
            "android.INTERNET",
        ];
        let chunk = |kind: u16, head: &[u8], rest: &[u8]| {
            let mut all = kind.to_le_bytes().to_vec();
            all.extend((8 + head.len() as u16).to_le_bytes());
            all.extend((8 + head.len() as u32 + rest.len() as u32).to_le_bytes());
            all.extend(head);
            all.extend(rest);
            all
        };
        let numbers = |all: &[u32]| {
            all.iter()
                .flat_map(|number| number.to_le_bytes())
                .collect::<Vec<u8>>()
        };
        let (mut places, mut letters) = (Vec::new(), Vec::new());
        for word in words {
            places.push(letters.len() as u32);
            letters.extend([word.len() as u8, word.len() as u8]);
            letters.extend(word.bytes());
            letters.push(0);
        }
        let head = numbers(&[8, 0, 0x100, 28 + 32, 0]);
        let mut pool = numbers(&places);
        pool.extend(&letters);
        let tag = |name: u32, attributes: &[(u32, u32)]| {
            let mut rest = numbers(&[u32::MAX, name]);
            for number in [20, 20, attributes.len() as u16, 0, 0, 0] {
                rest.extend(number.to_le_bytes());
            }
            for (name, value) in attributes {
                rest.extend(numbers(&[u32::MAX, *name, *value, 0x0300_0008, *value]));
            }
            chunk(0x102, &numbers(&[1, u32::MAX]), &rest)
        };
        // The word for the version was removed, and only its number is left.
        let meaning = numbers(&[0, 0, 0, 0x0101_021c]);
        let all = [
            chunk(1, &head, &pool),
            chunk(0x180, &[], &meaning),
            tag(0, &[(1, 2), (3, 4)]),
            tag(5, &[(6, 7)]),
        ]
        .concat();
        let manifest = chunk(3, &[], &all);
        let app = told(&Place::new().packed(
            "a.apk",
            Written::Zip,
            &[("AndroidManifest.xml", &manifest)],
        ));
        assert_eq!(
            (app.sort, app.name.as_str(), app.version.as_str()),
            (Sort::Android, "org.a", "1.2")
        );
        assert_eq!(app.needs, ["android.INTERNET"]);
        for length in 0..manifest.len() {
            let _ = android_tags(&manifest[..length]);
        }
    }

    #[test]
    fn names_that_can_be_told() {
        for name in [
            "a.zip", "a.tar.gz", "b.gz", "A.JAR", "x.apk", "y.whl", "d.iso", "p.deb",
        ] {
            assert!(is_told_name(name.as_ref()), "{name}");
        }
        for name in ["a", "a.txt", "jar", "b.docx"] {
            assert!(!is_told_name(name.as_ref()), "{name}");
        }
    }
}
