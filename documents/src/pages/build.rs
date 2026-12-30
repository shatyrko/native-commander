//! A new PDF file out of pages of others. Only what these pages need comes along, so nothing of a page that was
//! left out is in the new file.

use std::collections::{HashMap, HashSet};

use lopdf::{Dictionary, Document, Object, ObjectId, Stream, dictionary, text_string};

use super::links::{self, Chapter, Leads, Names, Target};
use super::open::Pdf;
use super::write::write;
use crate::Problem;

/// Objects in objects. More of them are a trap.
const DEEPEST: usize = 200;
/// What a page takes from the groups that it is in.
const INHERITED: [&[u8]; 4] = [b"Resources", b"MediaBox", b"CropBox", b"Rotate"];

/// One page of the new file.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Take {
    /// Which of the files.
    pub source: usize,
    /// Which of its pages. The first one is 0.
    pub page: usize,
    /// How often it is turned to the right by 90 degrees.
    pub turns: u8,
}

/// The contents of a new PDF file with these pages. Links between them, chapters, forms and layers come along. If
/// all pages of a single file are taken in their order, everything else comes, too: attached files, the names of
/// pages, the structure for people who cannot see them.
///
/// The new file has no password. `go_on` is asked often; if it says no, this ends with [`Problem::Stopped`].
pub fn assemble(
    sources: &[&Pdf],
    takes: &[Take],
    go_on: &mut dyn FnMut() -> bool,
) -> Result<Vec<u8>, Problem> {
    let is_known = |take: &Take| {
        sources
            .get(take.source)
            .is_some_and(|pdf| take.page < pdf.pages.len())
    };
    if takes.is_empty() || !takes.iter().all(is_known) {
        return Err(Problem::Unknown);
    }
    let mut builder = Builder::new(sources, takes, go_on);
    if builder.is_whole(0) && takes.iter().map(|take| take.page).is_sorted() && sources.len() == 1 {
        builder.everything(takes)?;
    } else {
        builder.pages(takes)?;
    }
    if !(builder.go_on)() {
        return Err(Problem::Stopped);
    }
    let bytes = write(&builder.made);
    // Better no file than one that cannot be read.
    let check = Document::load_mem(&bytes).map_err(|_| Problem::Broken)?;
    if check.page_iter().count() == takes.len() {
        Ok(bytes)
    } else {
        Err(Problem::Broken)
    }
}

/// Everything of one file, with new numbers and without a password.
pub(super) fn everything(pdf: &Pdf, go_on: &mut dyn FnMut() -> bool) -> Result<Document, Problem> {
    let takes: Vec<Take> = (0..pdf.pages.len())
        .map(|page| Take {
            source: 0,
            page,
            turns: 0,
        })
        .collect();
    let mut builder = Builder::new(&[pdf], &takes, go_on);
    builder.everything(&takes)?;
    Ok(builder.made)
}

/// What is known about one of the old files.
struct Source<'a> {
    pdf: &'a Pdf,
    /// The new numbers of the objects that come along.
    known: HashMap<ObjectId, ObjectId>,
    /// Pages that do not come along. What points to them points to nothing.
    left_out: HashSet<ObjectId>,
    /// Fields of forms on such pages. They disappear from every list.
    fields: HashSet<ObjectId>,
    names: Names,
    is_whole: bool,
}

struct Builder<'a> {
    sources: Vec<Source<'a>>,
    made: Document,
    /// Objects that have a new number already but no contents yet.
    todo: Vec<(usize, ObjectId, ObjectId)>,
    go_on: &'a mut dyn FnMut() -> bool,
}

impl<'a> Builder<'a> {
    fn new(pdfs: &[&'a Pdf], takes: &[Take], go_on: &'a mut dyn FnMut() -> bool) -> Self {
        let sources = pdfs
            .iter()
            .enumerate()
            .map(|(number, &pdf)| {
                let taken: HashSet<usize> = takes
                    .iter()
                    .filter(|take| take.source == number)
                    .map(|take| take.page)
                    .collect();
                let left_out = pdf.pages.iter().enumerate();
                Source {
                    pdf,
                    known: HashMap::new(),
                    left_out: left_out
                        .filter(|(page, _)| !taken.contains(page))
                        .map(|(_, id)| *id)
                        .collect(),
                    fields: HashSet::new(),
                    names: links::names(pdf),
                    is_whole: taken.len() == pdf.pages.len()
                        && takes.iter().filter(|take| take.source == number).count() == taken.len(),
                }
            })
            .collect();
        Self {
            sources,
            made: Document::with_version("1.7"),
            todo: Vec::new(),
            go_on,
        }
    }

    fn is_whole(&self, source: usize) -> bool {
        self.sources[source].is_whole
    }

    fn put(&mut self, id: ObjectId, object: impl Into<Object>) {
        self.made.objects.insert(id, object.into());
    }

    // ---- Objects ----

    /// The number that an object has in the new file. Its contents come later.
    fn number(&mut self, source: usize, old: ObjectId) -> Option<ObjectId> {
        let from = &mut self.sources[source];
        if let Some(new) = from.known.get(&old) {
            return Some(*new);
        }
        if from.left_out.contains(&old) || !from.pdf.document.has_object(old) {
            return None;
        }
        let new = self.made.new_object_id();
        from.known.insert(old, new);
        self.todo.push((source, old, new));
        Some(new)
    }

    /// The same object for the new file.
    fn bring(&mut self, source: usize, object: &Object, depth: usize) -> Object {
        if depth > DEEPEST {
            return Object::Null;
        }
        match object {
            Object::Reference(old) => self
                .number(source, *old)
                .map_or(Object::Null, Object::Reference),
            Object::Array(all) => {
                let fields = &self.sources[source].fields;
                let kept: Vec<&Object> = all
                    .iter()
                    .filter(|one| !matches!(one, Object::Reference(id) if fields.contains(id)))
                    .collect();
                let new: Vec<Object> = kept
                    .into_iter()
                    .map(|one| self.bring(source, one, depth + 1))
                    .collect();
                new.into()
            }
            Object::Dictionary(dict) => Object::Dictionary(self.bring_all(source, dict, depth)),
            Object::Stream(stream) => {
                let mut dict = self.bring_all(source, &stream.dict, depth);
                dict.set("Length", stream.content.len() as i64);
                let mut new = Stream::new(dict, stream.content.clone());
                new.allows_compression = stream.allows_compression;
                Object::Stream(new)
            }
            other => other.clone(),
        }
    }

    fn bring_all(&mut self, source: usize, dict: &Dictionary, depth: usize) -> Dictionary {
        let mut new = Dictionary::new();
        for (key, value) in dict.iter() {
            new.set(key.clone(), self.bring(source, value, depth + 1));
        }
        new
    }

    /// Brings the contents of everything that has only a number so far.
    fn finish(&mut self) -> Result<(), Problem> {
        while let Some((source, old, new)) = self.todo.pop() {
            if self.todo.len() % 64 == 0 && !(self.go_on)() {
                return Err(Problem::Stopped);
            }
            // Notes are there already.
            if self.made.has_object(new) {
                continue;
            }
            let pdf = self.sources[source].pdf;
            if let Ok(object) = pdf.document.get_object(old) {
                let object = self.bring(source, object, 0);
                self.put(new, object);
            }
        }
        Ok(())
    }

    // ---- A whole file ----

    fn everything(&mut self, takes: &[Take]) -> Result<(), Problem> {
        let pdf = self.sources[0].pdf;
        for key in [b"Root".as_slice(), b"Info"] {
            if let Ok(value) = pdf.document.trailer.get(key) {
                let value = self.bring(0, value, 0);
                self.made.trailer.set(key, value);
            }
        }
        self.finish()?;
        for take in takes.iter().filter(|take| take.turns % 4 != 0) {
            let old = pdf.pages[take.page];
            let turned = turned(pdf, old, take.turns);
            if let Some(new) = self.sources[0].known.get(&old) {
                if let Ok(page) = self.made.get_dictionary_mut(*new) {
                    page.set("Rotate", turned);
                }
            }
        }
        Ok(())
    }

    // ---- Some pages ----

    fn pages(&mut self, takes: &[Take]) -> Result<(), Problem> {
        let root = self.made.new_object_id();
        // The numbers come first, so that links find pages that come later.
        let mut kids = Vec::with_capacity(takes.len());
        for take in takes {
            let new = self.made.new_object_id();
            let from = &mut self.sources[take.source];
            from.known.entry(from.pdf.pages[take.page]).or_insert(new);
            kids.push(new);
        }
        let mut fields = Vec::new();
        for source in 0..self.sources.len() {
            fields.extend(self.fields_of(source, takes));
        }
        for (take, &new) in takes.iter().zip(&kids) {
            if !(self.go_on)() {
                return Err(Problem::Stopped);
            }
            let page = self.page(*take, root);
            self.put(new, page);
        }
        let count = kids.len() as i64;
        let kids: Vec<Object> = kids.into_iter().map(Object::Reference).collect();
        self.put(
            root,
            dictionary! { "Type" => "Pages", "Kids" => kids, "Count" => count },
        );
        let mut catalog = dictionary! { "Type" => "Catalog", "Pages" => root };
        self.describe(takes, &mut catalog);
        self.add_form(fields, &mut catalog);
        self.add_layers(&mut catalog);
        self.add_files(&mut catalog);
        self.add_chapters(takes, &mut catalog);
        let catalog = self.made.add_object(catalog);
        self.made.trailer.set("Root", catalog);
        self.finish()
    }

    fn page(&mut self, take: Take, parent: ObjectId) -> Dictionary {
        let pdf = self.sources[take.source].pdf;
        let old = pdf.pages[take.page];
        let Ok(dict) = pdf.document.get_dictionary(old) else {
            return Dictionary::new();
        };
        let mut page = Dictionary::new();
        for (key, value) in dict.iter() {
            // The threads of articles and the structure lead to other pages.
            if ![
                b"Parent".as_slice(),
                b"B",
                b"StructParents",
                b"Annots",
                b"Resources",
            ]
            .contains(&key.as_slice())
            {
                page.set(key.clone(), self.bring(take.source, value, 0));
            }
        }
        for key in INHERITED {
            if !page.has(key) {
                if let Some(value) = inherited(&pdf.document, old, key) {
                    let value = if key == b"Resources" {
                        self.resources(take.source, old, value)
                    } else {
                        self.bring(take.source, value, 0)
                    };
                    page.set(key, value);
                }
            }
        }
        page.set("Type", "Page");
        page.set("Parent", parent);
        if take.turns % 4 != 0 {
            page.set("Rotate", turned(pdf, old, take.turns));
        }
        if let Some(Object::Array(notes)) = pdf.entry(dict, b"Annots") {
            let notes: Vec<Object> = notes
                .iter()
                .filter_map(|note| self.note(take.source, note))
                .collect();
            if !notes.is_empty() {
                page.set("Annots", notes);
            }
        }
        page
    }

    /// The pictures, fonts and so on of a page. Some programs give all pages the same list with the pictures of all
    /// of them, so if pages were left out, only the used ones come.
    fn resources(&mut self, source: usize, page: ObjectId, value: &Object) -> Object {
        let Source { pdf, is_whole, .. } = self.sources[source];
        if !is_whole {
            if let Some(Object::Dictionary(all)) = pdf.get(value) {
                if let (Some(used), Some(Object::Dictionary(drawn))) =
                    (used_objects(pdf, page, all), pdf.entry(all, b"XObject"))
                {
                    let mut few = Dictionary::new();
                    for (name, one) in drawn.iter().filter(|(name, _)| used.contains(*name)) {
                        few.set(name.clone(), self.bring(source, one, 0));
                    }
                    let mut new = Dictionary::new();
                    for (key, value) in all.iter().filter(|(key, _)| key.as_slice() != b"XObject") {
                        new.set(key.clone(), self.bring(source, value, 0));
                    }
                    new.set("XObject", few);
                    return new.into();
                }
            }
        }
        self.bring(source, value, 0)
    }

    /// A link, a note or a field on a page. A link to a page that is not there any more disappears.
    fn note(&mut self, source: usize, note: &Object) -> Option<Object> {
        let from = &self.sources[source];
        if let Object::Reference(id) = note {
            // The same page twice, or something that another note belongs to.
            if let Some(new) = from.known.get(id) {
                if self.made.has_object(*new) {
                    return Some(Object::Reference(*new));
                }
            }
        }
        let Some(Object::Dictionary(dict)) = from.pdf.get(note) else {
            return None;
        };
        let target = match links::leads(from.pdf, &from.names, dict) {
            Leads::Here(target) if from.known.contains_key(&target.page) => Some(target),
            Leads::Elsewhere => None,
            _ => return None,
        };
        let mut plain = dict.clone();
        if target.is_some() {
            plain.remove(b"A");
            plain.remove(b"Dest");
        }
        plain.remove(b"StructParent");
        let mut new = self.bring_all(source, &plain, 0);
        if let Some(target) = target {
            let place = self.place(source, &target);
            new.set("Dest", place);
        }
        let Object::Reference(old) = note else {
            return Some(new.into());
        };
        let id = self.number(source, *old)?;
        self.put(id, new);
        Some(Object::Reference(id))
    }

    /// `[page /XYZ 72 700 0]`
    fn place(&mut self, source: usize, target: &Target) -> Object {
        let mut parts = vec![self.bring(source, &Object::Reference(target.page), 0)];
        for part in &target.place {
            parts.push(self.bring(source, part, 0));
        }
        parts.into()
    }

    // ---- What belongs to all pages ----

    /// The language, the way to show the pages, and what the file says about itself.
    fn describe(&mut self, takes: &[Take], catalog: &mut Dictionary) {
        let source = takes[0].source;
        let pdf = self.sources[source].pdf;
        let is_single = takes.iter().all(|take| take.source == source);
        let mut keys: Vec<&[u8]> = vec![
            b"Lang",
            b"PageLayout",
            b"ViewerPreferences",
            b"OutputIntents",
        ];
        if is_single {
            keys.push(b"Metadata");
            if let Ok(info) = pdf.document.trailer.get(b"Info") {
                let info = self.bring(source, info, 0);
                self.made.trailer.set("Info", info);
            }
        }
        if let Ok(old) = pdf.document.catalog() {
            for key in keys {
                if let Ok(value) = old.get(key) {
                    let value = self.bring(source, value, 0);
                    catalog.set(key, value);
                }
            }
        }
    }

    fn part_of_catalog(&self, source: usize, key: &[u8]) -> Option<&'a Dictionary> {
        let pdf = self.sources[source].pdf;
        pdf.entry(pdf.document.catalog().ok()?, key)?.as_dict().ok()
    }

    /// The fields of the form that are on the taken pages.
    fn fields_of(&mut self, source: usize, takes: &[Take]) -> Vec<(usize, ObjectId)> {
        let Some(Object::Array(all)) = self
            .part_of_catalog(source, b"AcroForm")
            .and_then(|form| self.sources[source].pdf.entry(form, b"Fields"))
        else {
            return Vec::new();
        };
        let pdf = self.sources[source].pdf;
        let mut visible = HashSet::new();
        for take in takes.iter().filter(|take| take.source == source) {
            if let Ok(page) = pdf.document.get_dictionary(pdf.pages[take.page]) {
                if let Some(Object::Array(notes)) = pdf.entry(page, b"Annots") {
                    visible.extend(notes.iter().filter_map(|note| note.as_reference().ok()));
                }
            }
        }
        let mut gone = HashSet::new();
        let kept = all
            .iter()
            .filter_map(|field| field.as_reference().ok())
            .filter(|id| is_visible(pdf, *id, &visible, &mut gone, 0))
            .map(|id| (source, id))
            .collect();
        self.sources[source].fields = gone;
        kept
    }

    fn add_form(&mut self, fields: Vec<(usize, ObjectId)>, catalog: &mut Dictionary) {
        if fields.is_empty() {
            return;
        }
        let mut form = Dictionary::new();
        for source in 0..self.sources.len() {
            if let Some(old) = self.part_of_catalog(source, b"AcroForm") {
                for key in [b"DR".as_slice(), b"DA", b"Q", b"NeedAppearances"] {
                    if let (false, Ok(value)) = (form.has(key), old.get(key)) {
                        let value = self.bring(source, value, 0);
                        form.set(key, value);
                    }
                }
            }
        }
        let fields: Vec<Object> = fields
            .into_iter()
            .filter_map(|(source, id)| self.number(source, id).map(Object::Reference))
            .collect();
        form.set("Fields", fields);
        catalog.set("AcroForm", form);
    }

    /// Layers that can be switched on and off. Without this list all of them would be visible.
    fn add_layers(&mut self, catalog: &mut Dictionary) {
        let with_layers: Vec<usize> = (0..self.sources.len())
            .filter(|&source| {
                !self.sources[source].known.is_empty()
                    && self.part_of_catalog(source, b"OCProperties").is_some()
            })
            .collect();
        if let [source] = with_layers[..] {
            if let Some(layers) = self.part_of_catalog(source, b"OCProperties") {
                let layers = self.bring_all(source, layers, 0);
                catalog.set("OCProperties", layers);
            }
            return;
        }
        let mut all = Vec::new();
        let mut lists: [(&[u8], Vec<Object>); 3] = [
            (b"ON", Vec::new()),
            (b"OFF", Vec::new()),
            (b"Order", Vec::new()),
        ];
        for source in with_layers {
            let pdf = self.sources[source].pdf;
            let Some(layers) = self.part_of_catalog(source, b"OCProperties") else {
                continue;
            };
            if let Some(Object::Array(old)) = pdf.entry(layers, b"OCGs") {
                all.extend(old.iter().map(|one| self.bring(source, one, 0)));
            }
            if let Some(Object::Dictionary(usual)) = pdf.entry(layers, b"D") {
                for (key, list) in &mut lists {
                    if let Some(Object::Array(old)) = pdf.entry(usual, key) {
                        list.extend(old.iter().map(|one| self.bring(source, one, 0)));
                    }
                }
            }
        }
        if !all.is_empty() {
            let mut usual = Dictionary::new();
            for (key, list) in lists {
                usual.set(key, list);
            }
            catalog.set("OCProperties", dictionary! { "OCGs" => all, "D" => usual });
        }
    }

    /// Files that are attached to a document come along if all of it does.
    fn add_files(&mut self, catalog: &mut Dictionary) {
        let mut files: Vec<(Vec<u8>, Object)> = Vec::new();
        for source in 0..self.sources.len() {
            if !self.is_whole(source) {
                continue;
            }
            let Some(root) = self
                .part_of_catalog(source, b"Names")
                .and_then(|names| names.get(b"EmbeddedFiles").ok())
            else {
                continue;
            };
            for (name, file) in links::tree(self.sources[source].pdf, root) {
                let mut free = name.clone();
                let mut number = 2;
                while files.iter().any(|(taken, _)| *taken == free) {
                    free = [name.as_slice(), format!(" ({number})").as_bytes()].concat();
                    number += 1;
                }
                let file = self.bring(source, &file, 0);
                files.push((free, file));
            }
        }
        if files.is_empty() {
            return;
        }
        files.sort_by(|one, two| one.0.cmp(&two.0));
        let names: Vec<Object> = files
            .into_iter()
            .flat_map(|(name, file)| [Object::string_literal(name), file])
            .collect();
        let tree = dictionary! { "Names" => names };
        catalog.set("Names", dictionary! { "EmbeddedFiles" => tree });
    }

    // ---- Chapters ----

    fn add_chapters(&mut self, takes: &[Take], catalog: &mut Dictionary) {
        let mut order: Vec<usize> = Vec::new();
        for take in takes {
            if !order.contains(&take.source) {
                order.push(take.source);
            }
        }
        let mut all = Vec::new();
        for &source in &order {
            let Source {
                pdf, names, known, ..
            } = &self.sources[source];
            let chapters = kept_chapters(links::chapters(pdf, names), known);
            if order.len() == 1 {
                all.extend(chapters.into_iter().map(|one| (source, one)));
                continue;
            }
            // Each file becomes a chapter.
            let first = takes.iter().find(|take| take.source == source);
            all.push((
                source,
                Chapter {
                    title: text_string(&pdf.name),
                    target: first.map(|take| Target {
                        page: pdf.pages[take.page],
                        place: vec!["Fit".into()],
                    }),
                    is_open: false,
                    looks: Vec::new(),
                    inside: chapters,
                },
            ));
        }
        if all.is_empty() {
            return;
        }
        let root = self.made.new_object_id();
        let mut dict = self.write_chapters(root, all);
        dict.set("Type", "Outlines");
        self.put(root, dict);
        catalog.set("Outlines", root);
        catalog.set("PageMode", "UseOutlines");
    }

    /// Writes chapters beside each other. The result says where they are, for the one that they belong to.
    fn write_chapters(&mut self, parent: ObjectId, all: Vec<(usize, Chapter)>) -> Dictionary {
        let ids: Vec<ObjectId> = all.iter().map(|_| self.made.new_object_id()).collect();
        let mut visible = ids.len() as i64;
        for (at, (source, chapter)) in all.into_iter().enumerate() {
            let inside = chapter
                .inside
                .into_iter()
                .map(|one| (source, one))
                .collect::<Vec<_>>();
            let mut dict = if inside.is_empty() {
                Dictionary::new()
            } else {
                self.write_chapters(ids[at], inside)
            };
            if let Ok(count) = dict.get(b"Count").and_then(Object::as_i64) {
                if chapter.is_open {
                    visible += count;
                } else {
                    dict.set("Count", -count);
                }
            }
            dict.set("Title", chapter.title);
            dict.set("Parent", parent);
            for (key, value) in chapter.looks {
                let value = self.bring(source, &value, 0);
                dict.set(key, value);
            }
            if let Some(target) = &chapter.target {
                let place = self.place(source, target);
                dict.set("Dest", place);
            }
            if at > 0 {
                dict.set("Prev", ids[at - 1]);
            }
            if let Some(next) = ids.get(at + 1) {
                dict.set("Next", *next);
            }
            self.put(ids[at], dict);
        }
        dictionary! { "First" => ids[0], "Last" => ids[ids.len() - 1], "Count" => visible }
    }
}

/// Chapters that begin on a page that comes along, or have such ones inside.
fn kept_chapters(all: Vec<Chapter>, known: &HashMap<ObjectId, ObjectId>) -> Vec<Chapter> {
    all.into_iter()
        .filter_map(|mut one| {
            one.inside = kept_chapters(one.inside, known);
            one.target = one.target.filter(|target| known.contains_key(&target.page));
            (one.target.is_some() || !one.inside.is_empty()).then_some(one)
        })
        .collect()
}

/// Whether a field, or one inside it, is on a page that comes along. All others go into `gone`.
fn is_visible(
    pdf: &Pdf,
    id: ObjectId,
    visible: &HashSet<ObjectId>,
    gone: &mut HashSet<ObjectId>,
    depth: usize,
) -> bool {
    let mut is_kept = visible.contains(&id);
    if depth < 40 {
        if let Some(Object::Array(kids)) = pdf
            .document
            .get_dictionary(id)
            .ok()
            .and_then(|field| pdf.entry(field, b"Kids"))
        {
            for kid in kids.iter().filter_map(|kid| kid.as_reference().ok()) {
                is_kept |= is_visible(pdf, kid, visible, gone, depth + 1);
            }
        }
    }
    if !is_kept {
        gone.insert(id);
    }
    is_kept
}

/// What a page has itself or takes from one of the groups above it.
pub(super) fn inherited<'a>(
    document: &'a Document,
    page: ObjectId,
    key: &[u8],
) -> Option<&'a Object> {
    let get = |object: &'a Object| Some(document.dereference(object).ok()?.1);
    let mut at = document.get_dictionary(page).ok()?;
    for _ in 0..DEEPEST {
        if let Ok(value) = at.get(key) {
            if get(value).is_some_and(|value| !value.is_null()) {
                return Some(value);
            }
        }
        at = get(at.get(b"Parent").ok()?)?.as_dict().ok()?;
    }
    None
}

fn turned(pdf: &Pdf, page: ObjectId, turns: u8) -> i64 {
    let before = inherited(&pdf.document, page, b"Rotate")
        .and_then(|value| pdf.get(value))
        .and_then(|value| value.as_i64().ok())
        .unwrap_or(0);
    (before + 90 * i64::from(turns % 4)).rem_euclid(360)
}

/// The names of the pictures and forms that a page draws: `/Im1 Do`. Nothing if this cannot be said for sure.
fn used_objects(pdf: &Pdf, page: ObjectId, resources: &Dictionary) -> Option<HashSet<Vec<u8>>> {
    let drawn = pdf.entry(resources, b"XObject")?.as_dict().ok()?;
    let text = pdf.document.get_page_content(page).ok()?;
    let mut used = HashSet::new();
    let words = text
        .split(|&byte| {
            byte.is_ascii_whitespace() || matches!(byte, b'[' | b']' | b'(' | b')' | b'<' | b'>')
        })
        .filter(|word| !word.is_empty());
    let mut before: &[u8] = b"";
    for word in words {
        if word == b"Do" || word.starts_with(b"Do/") || word.starts_with(b"Do%") {
            let at = before.iter().rposition(|&byte| byte == b'/')?;
            let name = &before[at + 1..];
            // A name in another spelling, or one that is not there: better take everything.
            let one = pdf.get(drawn.get(name).ok()?)?.as_stream().ok()?;
            let is_form = one.dict.get(b"Subtype").and_then(Object::as_name).ok() == Some(b"Form");
            // Old forms draw with the pictures of the page.
            if is_form && !one.dict.has(b"Resources") {
                return None;
            }
            used.insert(name.to_vec());
        }
        before = word;
    }
    Some(used)
}
