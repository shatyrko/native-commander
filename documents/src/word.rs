//! Texts of Word (`.docx`).

use std::collections::HashMap;

use crate::office::{is_for_old_programs, is_on, styled};
use crate::package::{Package, Relations};
use crate::page::{Item, Page, Style, Text};
use crate::tree::Node;
use crate::{Document, Limits, Pictures, Problem};

/// A named style of a paragraph or of letters, with everything it inherits.
#[derive(Clone, Debug, Default)]
struct Named {
    parent: Option<String>,
    /// 1 is the largest heading.
    heading: Option<usize>,
    list: Option<(String, usize)>,
    is_quote: bool,
    letters: Option<usize>,
    name: String,
}

struct Reader<'a> {
    package: &'a mut Package,
    relations: Relations,
    styles: HashMap<String, Named>,
    /// The `rPr` of the styles, which [`Named::letters`] points into.
    looks: Vec<Node>,
    /// The kind of numbers of each list and depth: whether there are any.
    lists: HashMap<(String, usize), bool>,
    /// The last number of each list and depth.
    counted: HashMap<(String, usize), u64>,
    pictures: Pictures,
    /// Footnotes by their numbers in the file.
    notes: HashMap<String, Text>,
    /// The notes in the order in which the text names them.
    named_notes: Vec<Text>,
    page: Page,
    limits: Limits,
}

pub(crate) fn read(package: &mut Package, limits: Limits) -> Result<Document, Problem> {
    let main = Relations::of(package, "")?
        .of_kind("officeDocument")
        .unwrap_or("word/document.xml")
        .to_owned();
    let tree = package.tree(&main)?.ok_or(Problem::Broken)?;
    let relations = Relations::of(package, &main)?;
    let mut reader = Reader {
        styles: HashMap::new(),
        looks: Vec::new(),
        lists: HashMap::new(),
        counted: HashMap::new(),
        pictures: Pictures::new(limits),
        notes: HashMap::new(),
        named_notes: Vec::new(),
        page: Page::default(),
        limits,
        relations,
        package,
    };
    reader.read_styles()?;
    reader.read_lists()?;
    for kind in ["footnotes", "endnotes"] {
        reader.read_notes(kind)?;
    }
    let body = tree.find(&["document", "body"]).ok_or(Problem::Broken)?;
    reader.blocks(body);
    let notes = std::mem::take(&mut reader.named_notes);
    if !notes.is_empty() {
        reader.page.rule();
        for (number, note) in notes.iter().enumerate() {
            let item = Item {
                depth: 0,
                number: Some(number as u64 + 1),
            };
            reader.page.item(item, note);
        }
    }
    Ok(Document {
        markdown: reader.page.finish(),
        pictures: reader.pictures.done(),
    })
}

/// The number of a heading by the name of its style, which is the same in all languages in the file.
fn heading_by_name(name: &str) -> Option<usize> {
    let name = name.to_ascii_lowercase();
    if name == "title" {
        return Some(1);
    }
    if name == "subtitle" {
        return Some(2);
    }
    name.strip_prefix("heading ")?.trim().parse().ok()
}

impl Reader<'_> {
    fn part(&mut self, kind: &str) -> Result<Option<Node>, Problem> {
        let Some(name) = self.relations.of_kind(kind).map(str::to_owned) else {
            return Ok(None);
        };
        self.package.tree(&name)
    }

    fn read_styles(&mut self) -> Result<(), Problem> {
        let Some(tree) = self.part("styles")? else {
            return Ok(());
        };
        let Some(all) = tree.child("styles") else {
            return Ok(());
        };
        for style in all.nodes().filter(|node| node.name == "style") {
            let Some(id) = style.attribute("styleId") else {
                continue;
            };
            let value = |name| style.child(name).and_then(|node| node.attribute("val"));
            let name = value("name").unwrap_or(id).to_owned();
            let properties = style.child("pPr");
            let outline = properties
                .and_then(|properties| properties.child("outlineLvl"))
                .and_then(|level| level.attribute("val")?.parse::<usize>().ok())
                .filter(|level| *level < 9)
                .map(|level| level + 1);
            let letters = style.child("rPr").map(|look| {
                self.looks.push(look.clone());
                self.looks.len() - 1
            });
            self.styles.insert(
                id.to_owned(),
                Named {
                    parent: value("basedOn").map(str::to_owned),
                    heading: heading_by_name(&name).or(outline),
                    list: properties.and_then(list_of),
                    is_quote: name.to_ascii_lowercase().contains("quot"),
                    letters,
                    name,
                },
            );
        }
        Ok(())
    }

    fn read_lists(&mut self) -> Result<(), Problem> {
        let Some(tree) = self.part("numbering")? else {
            return Ok(());
        };
        let Some(all) = tree.child("numbering") else {
            return Ok(());
        };
        let mut kinds: HashMap<&str, Vec<(usize, bool)>> = HashMap::new();
        for list in all.nodes().filter(|node| node.name == "abstractNum") {
            let Some(id) = list.attribute("abstractNumId") else {
                continue;
            };
            let levels = list
                .nodes()
                .filter(|node| node.name == "lvl")
                .filter_map(|level| {
                    let depth = level.attribute("ilvl")?.parse().ok()?;
                    let format = level.child("numFmt").and_then(|node| node.attribute("val"));
                    Some((depth, !matches!(format, Some("bullet" | "none") | None)))
                })
                .collect();
            kinds.insert(id, levels);
        }
        for list in all.nodes().filter(|node| node.name == "num") {
            let (Some(id), Some(kind)) = (
                list.attribute("numId"),
                list.child("abstractNumId")
                    .and_then(|node| node.attribute("val")),
            ) else {
                continue;
            };
            for (depth, has_numbers) in kinds.get(kind).into_iter().flatten() {
                self.lists.insert((id.to_owned(), *depth), *has_numbers);
            }
        }
        Ok(())
    }

    fn read_notes(&mut self, kind: &str) -> Result<(), Problem> {
        let Some(tree) = self.part(kind)? else {
            return Ok(());
        };
        let Some(all) = tree.child(kind) else {
            return Ok(());
        };
        for note in all.nodes() {
            // The line above the notes is one of them for Word.
            if note.attribute("type").is_some_and(|own| own != "normal") {
                continue;
            }
            let Some(id) = note.attribute("id") else {
                continue;
            };
            let mut text = Text::default();
            for (number, paragraph) in note.nodes().filter(|node| node.name == "p").enumerate() {
                if number > 0 {
                    text.push(&Style::default(), "\n");
                }
                self.letters(paragraph, &Style::default(), &mut text);
            }
            self.notes.insert(format!("{kind}/{id}"), text);
        }
        Ok(())
    }

    /// The style and all it is based on, the nearest first.
    fn styles_of(&self, id: &str) -> Vec<&Named> {
        let mut all = Vec::new();
        let mut next = self.styles.get(id);
        while let Some(style) = next {
            all.push(style);
            // A style that is based on itself would never end.
            if all.len() > 20 {
                break;
            }
            next = style.parent.as_ref().and_then(|id| self.styles.get(id));
        }
        all
    }

    fn blocks(&mut self, parent: &Node) {
        for node in parent.nodes() {
            if self.page.len() > self.limits.text {
                return;
            }
            match node.name.as_str() {
                "p" => self.paragraph(node),
                "tbl" => self.table(node),
                // Frames around a part of the text.
                "sdt" | "sdtContent" | "customXml" | "ins" | "moveTo" | "smartTag" => {
                    self.blocks(node)
                }
                _ => {}
            }
        }
    }

    fn paragraph(&mut self, node: &Node) {
        let properties = node.child("pPr");
        let style = properties
            .and_then(|properties| properties.child("pStyle"))
            .and_then(|style| style.attribute("val"))
            .unwrap_or("");
        let named = self.styles_of(style);
        let outline = properties
            .and_then(|properties| properties.child("outlineLvl"))
            .and_then(|level| level.attribute("val")?.parse::<usize>().ok())
            .filter(|level| *level < 9)
            .map(|level| level + 1);
        let heading = outline.or_else(|| named.iter().find_map(|style| style.heading));
        let is_quote = named.first().is_some_and(|style| style.is_quote);
        let is_named_code = named.first().is_some_and(|style| {
            let name = style.name.to_ascii_lowercase();
            name.contains("code") || name.contains("preformatted")
        });
        let list = properties
            .and_then(list_of)
            .or_else(|| named.iter().find_map(|style| style.list.clone()))
            .filter(|(id, _)| id != "0");

        let mut pictures = Vec::new();
        self.find_pictures(node, "", &mut pictures);
        let mut text = Text::default();
        self.letters(node, &Style::default(), &mut text);
        if is_named_code || text.is_code() {
            self.page.code_line(&text.letters());
            return;
        }
        if let Some(level) = heading {
            self.page.heading(level, &text);
        } else if let Some((id, depth)) = list {
            if !text.is_empty() {
                let number = self.next_number(&id, depth);
                self.page.item(Item { depth, number }, &text);
            }
        } else {
            self.page.quotes = usize::from(is_quote);
            self.page.paragraph(&text);
            self.page.quotes = 0;
        }
        for (name, words) in pictures {
            self.page.picture(&name, &words);
        }
        // They stand behind the paragraph that holds them.
        self.frames(node);
    }

    /// A text in a frame. Word writes it twice, the second time for its old versions.
    fn frames(&mut self, node: &Node) {
        for inner in node.nodes() {
            if inner.name == "txbxContent" {
                self.blocks(inner);
            } else if !is_for_old_programs(inner) {
                self.frames(inner);
            }
        }
    }

    fn next_number(&mut self, id: &str, depth: usize) -> Option<u64> {
        let has_numbers = self
            .lists
            .get(&(id.to_owned(), depth))
            .copied()
            .unwrap_or(false);
        // The lists inside begin anew after each item.
        self.counted
            .retain(|(own, deep), _| own != id || *deep <= depth);
        if !has_numbers {
            return None;
        }
        let number = self.counted.entry((id.to_owned(), depth)).or_insert(0);
        *number += 1;
        Some(*number)
    }

    fn look(&self, style: &mut Style, properties: &Node) {
        if let Some(id) = properties
            .child("rStyle")
            .and_then(|node| node.attribute("val"))
        {
            for named in self.styles_of(id).into_iter().rev() {
                if let Some(look) = named.letters {
                    styled(style, &self.looks[look]);
                }
                style.code |= named.name.to_ascii_lowercase().contains("code");
            }
        }
        styled(style, properties);
    }

    fn letters(&mut self, parent: &Node, style: &Style, text: &mut Text) {
        for node in parent.nodes() {
            match node.name.as_str() {
                "r" => {
                    let mut own = style.clone();
                    if let Some(properties) = node.child("rPr") {
                        if properties.child("vanish").is_some_and(is_on) {
                            continue;
                        }
                        self.look(&mut own, properties);
                    }
                    self.run(node, &own, text);
                }
                "hyperlink" => {
                    let mut own = style.clone();
                    if let Some(link) = node
                        .attribute("id")
                        .and_then(|id| self.relations.target(id))
                    {
                        link.clone_into(&mut own.link);
                    }
                    self.letters(node, &own, text);
                }
                "fldSimple" => {
                    let mut own = style.clone();
                    if let Some(link) = node.attribute("instr").and_then(link_of_field) {
                        own.link = link;
                    }
                    self.letters(node, &own, text);
                }
                "ins" | "moveTo" | "smartTag" | "sdt" | "sdtContent" | "customXml" | "dir"
                | "bdo" => {
                    self.letters(node, style, text);
                }
                "oMath" | "oMathPara" => text.push(style, &node.text()),
                _ => {}
            }
        }
    }

    fn run(&mut self, node: &Node, style: &Style, text: &mut Text) {
        for part in node.nodes() {
            match part.name.as_str() {
                "t" => text.push(style, &part.text()),
                "tab" => text.push(style, " "),
                "noBreakHyphen" => text.push(style, "\u{2011}"),
                "br" | "cr" => {
                    if part
                        .attribute("type")
                        .is_none_or(|kind| kind == "textWrapping")
                    {
                        text.push(style, "\n");
                    }
                }
                "sym" => {
                    if let Some(letter) = part.attribute("char").and_then(symbol) {
                        text.push(style, letter);
                    }
                }
                "footnoteReference" | "endnoteReference" => {
                    let kind = part.name.trim_end_matches("Reference");
                    let id = part.attribute("id").unwrap_or_default();
                    if let Some(note) = self.notes.get(&format!("{kind}s/{id}")) {
                        self.named_notes.push(note.clone());
                        let number = self.named_notes.len();
                        text.push(&Style::default(), &format!(" ({number})"));
                    }
                }
                _ => {}
            }
        }
    }

    fn find_pictures(&mut self, node: &Node, words: &str, found: &mut Vec<(String, String)>) {
        for inner in node.nodes() {
            if is_for_old_programs(inner) || inner.name == "txbxContent" {
                continue;
            }
            let part = match inner.name.as_str() {
                "blip" => inner.attribute("embed"),
                "imagedata" => inner.attribute("id"),
                _ => None,
            };
            let name = part
                .and_then(|id| self.relations.target(id))
                .and_then(|part| self.pictures.from(self.package, part));
            if let Some(name) = name {
                found.push((name, words.to_owned()));
            }
            let words = inner
                .child("docPr")
                .and_then(|node| node.attribute("descr"))
                .unwrap_or(words);
            self.find_pictures(inner, words, found);
        }
    }

    fn table(&mut self, table: &Node) {
        let mut rows: Vec<Vec<Text>> = Vec::new();
        for row in table.nodes().filter(|node| node.name == "tr") {
            if rows.len() >= self.limits.rows {
                break;
            }
            let mut cells = Vec::new();
            for cell in row
                .nodes()
                .filter(|node| matches!(node.name.as_str(), "tc" | "sdt"))
            {
                let cell = cell.find(&["sdtContent", "tc"]).unwrap_or(cell);
                let properties = cell.child("tcPr");
                let is_continued = properties
                    .and_then(|properties| properties.child("vMerge"))
                    .is_some_and(|merge| merge.attribute("val") != Some("restart"));
                let mut text = Text::default();
                if !is_continued {
                    self.cell(cell, &mut text);
                }
                cells.push(text);
                let width = properties
                    .and_then(|properties| properties.child("gridSpan"))
                    .and_then(|span| span.attribute("val")?.parse::<usize>().ok())
                    .unwrap_or(1);
                // A width of a million cells is no table.
                cells.resize(cells.len() + width.clamp(1, 64) - 1, Text::default());
            }
            rows.push(cells);
        }
        self.page.table(rows);
    }

    /// Everything in a cell becomes one text, because Markdown has no more in a cell.
    fn cell(&mut self, cell: &Node, text: &mut Text) {
        for node in cell.nodes() {
            let mut own = Text::default();
            match node.name.as_str() {
                "p" => self.letters(node, &Style::default(), &mut own),
                "tbl" | "tr" | "tc" | "sdt" | "sdtContent" => self.cell(node, &mut own),
                _ => {}
            }
            if !own.is_empty() {
                if !text.is_empty() {
                    text.push(&Style::default(), "\n");
                }
                text.append(&own);
            }
        }
    }
}

/// The list and the depth of a paragraph by its `pPr`.
fn list_of(properties: &Node) -> Option<(String, usize)> {
    let list = properties.child("numPr")?;
    let id = list.child("numId")?.attribute("val")?;
    let depth = list
        .child("ilvl")
        .and_then(|level| level.attribute("val")?.parse().ok())
        .unwrap_or(0);
    Some((id.to_owned(), depth))
}

/// ` HYPERLINK "https://…" ` as Word writes it into fields.
fn link_of_field(field: &str) -> Option<String> {
    let rest = field.trim().strip_prefix("HYPERLINK")?;
    rest.split('"').nth(1).map(str::to_owned)
}

/// The signs of the font Wingdings that people use in lists and forms.
fn symbol(code: &str) -> Option<&'static str> {
    Some(match code.to_ascii_uppercase().as_str() {
        "F0E0" => "\u{2192}",
        "F0DF" => "\u{2190}",
        "F0FC" => "\u{2713}",
        "F0FB" => "\u{2717}",
        "F0FE" => "\u{2612}",
        "F0A8" | "F06F" => "\u{2610}",
        "F0B7" | "F0A7" => "\u{2022}",
        "F04A" => "\u{263a}",
        _ => return None,
    })
}
