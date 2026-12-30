//! OpenDocument: texts, tables and slides of LibreOffice (`.odt`, `.ods`, `.odp`).

use std::collections::HashMap;
use std::path::Path;

use crate::office::is_for_code;
use crate::package::Package;
use crate::page::{Item, Page, Style, Text};
use crate::sheet::without_edges;
use crate::tree::{Child, Node};
use crate::{Document, Limits, Pictures, Problem, base64};

/// What a named style changes about the letters. What it does not say stays.
#[derive(Clone, Debug, Default)]
struct Look {
    parent: Option<String>,
    bold: Option<bool>,
    italic: Option<bool>,
    struck: Option<bool>,
    code: Option<bool>,
    name: String,
}

struct Reader {
    package: Option<Package>,
    looks: HashMap<String, Look>,
    /// Which depths of a list have numbers.
    lists: HashMap<String, Vec<bool>>,
    pictures: Pictures,
    notes: Vec<Text>,
    page: Page,
    limits: Limits,
}

pub(crate) fn read(path: &Path, limits: Limits) -> Result<Document, Problem> {
    let is_flat = path.extension().is_some_and(|ending| {
        ending
            .to_ascii_lowercase()
            .to_string_lossy()
            .starts_with('f')
    });
    let mut reader = Reader {
        package: None,
        looks: HashMap::new(),
        lists: HashMap::new(),
        pictures: Pictures::new(limits),
        notes: Vec::new(),
        page: Page::default(),
        limits,
    };
    let tree = if is_flat {
        Node::parse(&crate::bytes_of(path)?)?
    } else {
        let mut package = Package::open(path)?;
        let is_locked = package
            .tree("META-INF/manifest.xml")?
            .is_some_and(|list| list.below("encryption-data").is_some());
        if is_locked {
            return Err(Problem::Locked);
        }
        if let Some(styles) = package.tree("styles.xml")? {
            reader.read_looks(&styles);
        }
        let tree = package.tree("content.xml")?.ok_or(Problem::Broken)?;
        reader.package = Some(package);
        tree
    };
    reader.read_looks(&tree);
    let body = tree.below("body").ok_or(Problem::Broken)?;
    for part in body.nodes() {
        match part.name.as_str() {
            "text" => reader.blocks(part, 0, None),
            "spreadsheet" => reader.sheets(part),
            "presentation" | "drawing" => reader.slides(part),
            _ => {}
        }
    }
    let notes = std::mem::take(&mut reader.notes);
    if !notes.is_empty() {
        reader.page.rule();
        for (number, note) in notes.iter().enumerate() {
            let number = Some(number as u64 + 1);
            reader.page.item(Item { depth: 0, number }, note);
        }
    }
    Ok(Document {
        markdown: reader.page.finish(),
        pictures: reader.pictures.done(),
    })
}

/// How many times something is there. Empty rows and columns are repeated to the end of the paper.
fn repeated(node: &Node, name: &str) -> usize {
    node.attribute(name)
        .and_then(|count| count.parse().ok())
        .unwrap_or(1)
}

impl Reader {
    fn read_looks(&mut self, tree: &Node) {
        let mut looks = Vec::new();
        let mut lists = Vec::new();
        tree.each(&mut |node| match node.name.as_str() {
            "style" => looks.push(node),
            "list-style" => lists.push(node),
            _ => {}
        });
        for node in looks {
            let Some(name) = node.attribute("name") else {
                continue;
            };
            let letters = node.child("text-properties");
            let says = |property: &str| letters.and_then(|letters| letters.attribute(property));
            self.looks.insert(
                name.to_owned(),
                Look {
                    parent: node.attribute("parent-style-name").map(str::to_owned),
                    bold: says("font-weight").map(|weight| {
                        weight == "bold" || weight.parse::<u32>().is_ok_and(|weight| weight >= 600)
                    }),
                    italic: says("font-style").map(|style| style != "normal"),
                    struck: says("text-line-through-style").map(|style| style != "none"),
                    code: says("font-name")
                        .or_else(|| says("font-family"))
                        .map(is_for_code),
                    name: node
                        .attribute("display-name")
                        .unwrap_or(name)
                        .to_ascii_lowercase(),
                },
            );
        }
        for node in lists {
            let Some(name) = node.attribute("name") else {
                continue;
            };
            let depths = node
                .nodes()
                .map(|level| {
                    level.name == "list-level-style-number"
                        && level
                            .attribute("num-format")
                            .is_some_and(|format| !format.is_empty())
                })
                .collect();
            self.lists.insert(name.to_owned(), depths);
        }
    }

    /// The style and all it is based on, the nearest first.
    fn looks_of(&self, name: &str) -> Vec<&Look> {
        let mut all = Vec::new();
        let mut next = self.looks.get(name);
        while let Some(look) = next {
            all.push(look);
            if all.len() > 20 {
                break;
            }
            next = look.parent.as_ref().and_then(|name| self.looks.get(name));
        }
        all
    }

    fn styled(&self, style: &mut Style, name: Option<&str>) {
        for look in self.looks_of(name.unwrap_or_default()).iter().rev() {
            style.bold = look.bold.unwrap_or(style.bold);
            style.italic = look.italic.unwrap_or(style.italic);
            style.struck = look.struck.unwrap_or(style.struck);
            style.code = look.code.unwrap_or(style.code);
        }
    }

    fn blocks(&mut self, parent: &Node, depth: usize, list: Option<&str>) {
        for node in parent.nodes() {
            if self.page.len() > self.limits.text {
                return;
            }
            match node.name.as_str() {
                "h" => {
                    let level = repeated(node, "outline-level");
                    let mut text = Text::default();
                    // Headings are bold in their style, which the sign says already.
                    self.letters(node, &Style::default(), &mut text);
                    self.page.heading(level, &text);
                    self.frames(node);
                }
                "p" => {
                    let text = self.paragraph_text(node);
                    self.paragraph(node, &text);
                    self.frames(node);
                }
                "list" => {
                    let own = node.attribute("style-name").or(list).map(str::to_owned);
                    self.list(node, depth, own.as_deref());
                }
                "table" => self.table(node),
                "section" | "index-body" | "table-of-content" | "text-box" | "frame" | "g"
                | "custom-shape" => {
                    self.blocks(node, depth, list);
                    self.picture(node);
                }
                _ => {}
            }
        }
    }

    fn paragraph_text(&mut self, node: &Node) -> Text {
        let mut style = Style::default();
        self.styled(&mut style, node.attribute("style-name"));
        let mut text = Text::default();
        self.letters(node, &style, &mut text);
        text
    }

    fn paragraph(&mut self, node: &Node, text: &Text) {
        let looks = self.looks_of(node.attribute("style-name").unwrap_or_default());
        let has = |word: &str| looks.iter().any(|look| look.name.contains(word));
        let is_title = looks.iter().any(|look| look.name == "title");
        let (is_code, is_quote) = (has("preformatted"), has("quotation"));
        if is_title {
            self.page.heading(1, &text.clone().without_bold());
        } else if is_code {
            if !text.is_empty() {
                self.page.code_line(&text.letters());
            }
        } else {
            let quotes = self.page.quotes;
            self.page.quotes += usize::from(is_quote);
            self.page.paragraph(text);
            self.page.quotes = quotes;
        }
    }

    fn list(&mut self, list: &Node, depth: usize, style: Option<&str>) {
        let has_numbers = style
            .and_then(|name| self.lists.get(name)?.get(depth).copied())
            .unwrap_or(false);
        let mut number = 0;
        for item in list.nodes() {
            if item.name != "list-item" && item.name != "list-header" {
                continue;
            }
            let mut is_first = item.name == "list-item";
            for node in item.nodes() {
                match node.name.as_str() {
                    "p" | "h" => {
                        let text = self.paragraph_text(node);
                        // Some programs put headings into lists to give them numbers.
                        if node.name == "h" {
                            self.page
                                .heading(repeated(node, "outline-level"), &text.without_bold());
                        } else if is_first && !text.is_empty() {
                            number = item
                                .attribute("start-value")
                                .and_then(|start| start.parse().ok())
                                .unwrap_or(number + 1);
                            let number = has_numbers.then_some(number);
                            self.page.item(Item { depth, number }, &text);
                            is_first = false;
                        } else {
                            self.page.paragraph(&text);
                        }
                        self.frames(node);
                    }
                    "list" => {
                        let own = node.attribute("style-name").or(style).map(str::to_owned);
                        self.list(node, depth + 1, own.as_deref());
                    }
                    _ => {}
                }
            }
        }
    }

    fn letters(&mut self, parent: &Node, style: &Style, text: &mut Text) {
        for child in &parent.children {
            let node = match child {
                Child::Text(letters) => {
                    text.push_flowing(style, letters);
                    continue;
                }
                Child::Node(node) => node,
            };
            match node.name.as_str() {
                "span" => {
                    let mut own = style.clone();
                    self.styled(&mut own, node.attribute("style-name"));
                    self.letters(node, &own, text);
                }
                "a" => {
                    let mut own = style.clone();
                    if let Some(link) = node.attribute("href").filter(|link| !link.starts_with('#'))
                    {
                        link.clone_into(&mut own.link);
                    }
                    self.letters(node, &own, text);
                }
                "s" => text.push(style, &" ".repeat(repeated(node, "c").min(200))),
                "tab" => text.push(style, " "),
                "line-break" => text.push(style, "\n"),
                "note" => {
                    if let Some(body) = node.child("note-body") {
                        let mut note = Text::default();
                        for paragraph in body.nodes() {
                            if !note.is_empty() {
                                note.push(&Style::default(), "\n");
                            }
                            self.letters(paragraph, &Style::default(), &mut note);
                        }
                        self.notes.push(note);
                        text.push(&Style::default(), &format!(" ({})", self.notes.len()));
                    }
                }
                // Remarks at the side, things that were deleted, and frames, which come behind the paragraph.
                "annotation" | "annotation-end" | "tracked-changes" | "frame" | "custom-shape"
                | "g" | "bookmark" | "soft-page-break" => {}
                _ => self.letters(node, style, text),
            }
        }
    }

    /// Pictures and texts in frames that a paragraph holds.
    fn frames(&mut self, paragraph: &Node) {
        for node in paragraph.nodes() {
            match node.name.as_str() {
                "frame" | "custom-shape" | "g" => {
                    self.picture(node);
                    for inner in node.nodes() {
                        if inner.name == "text-box" {
                            self.blocks(inner, 0, None);
                        }
                    }
                }
                "span" | "a" => self.frames(node),
                _ => {}
            }
        }
    }

    fn picture(&mut self, frame: &Node) {
        // The others are the same picture for programs that cannot show the first one.
        let Some(image) = frame.child("image") else {
            return;
        };
        let name = if let Some(data) = image.child("binary-data") {
            let part = format!("data {}", self.pictures.count());
            self.pictures
                .add(&part, base64::decode(data.text().as_bytes()))
        } else {
            image
                .attribute("href")
                .zip(self.package.as_mut())
                .and_then(|(name, package)| {
                    self.pictures.from(package, name.trim_start_matches("./"))
                })
        };
        if let Some(name) = name {
            let words = ["desc", "title"]
                .iter()
                .find_map(|name| frame.child(name))
                .map(Node::text);
            self.page.picture(&name, &words.unwrap_or_default());
        }
    }

    fn sheets(&mut self, parent: &Node) {
        let sheets: Vec<&Node> = parent.nodes().filter(|node| node.name == "table").collect();
        for sheet in &sheets {
            if self.page.len() > self.limits.text {
                return;
            }
            if sheets.len() > 1 {
                let name = sheet.attribute("name").unwrap_or_default();
                self.page.heading(2, &Text::plain(name));
            }
            self.table(sheet);
        }
    }

    fn table(&mut self, table: &Node) {
        let mut rows = Vec::new();
        self.rows(table, &mut rows);
        let is_cut = rows.len() > self.limits.rows;
        rows.truncate(self.limits.rows);
        self.page.table(without_edges(rows));
        if is_cut {
            self.page.paragraph(&Text::plain("\u{2026}"));
        }
    }

    fn rows(&mut self, parent: &Node, rows: &mut Vec<Vec<Text>>) {
        for node in parent.nodes() {
            if rows.len() > self.limits.rows {
                return;
            }
            match node.name.as_str() {
                "table-row" => {
                    let mut row: Vec<Text> = Vec::new();
                    for cell in node.nodes() {
                        let text = match cell.name.as_str() {
                            "table-cell" => self.cell(cell),
                            "covered-table-cell" => Text::default(),
                            _ => continue,
                        };
                        let count = repeated(cell, "number-columns-repeated");
                        // Empty cells up to the edge of the paper.
                        if text.is_empty() && row.len() + count > 256 {
                            break;
                        }
                        row.extend(std::iter::repeat_n(text, count.min(256)));
                    }
                    let count = repeated(node, "number-rows-repeated");
                    let is_empty = row.iter().all(Text::is_empty);
                    let count = if is_empty { 1 } else { count.min(1000) };
                    rows.extend(std::iter::repeat_n(row, count));
                }
                "table-header-rows" | "table-rows" | "table-row-group" => self.rows(node, rows),
                _ => {}
            }
        }
    }

    fn cell(&mut self, cell: &Node) -> Text {
        let mut all = Text::default();
        for node in cell.nodes() {
            let mut own = Text::default();
            match node.name.as_str() {
                "p" | "h" => own = self.paragraph_text(node),
                "list" | "list-item" => own = self.cell(node),
                _ => {}
            }
            if !own.is_empty() {
                if !all.is_empty() {
                    all.push(&Style::default(), "\n");
                }
                all.append(&own);
            }
        }
        all
    }

    fn slides(&mut self, parent: &Node) {
        let slides = parent.nodes().filter(|node| node.name == "page");
        for (number, slide) in slides.enumerate() {
            if self.page.len() > self.limits.text {
                return;
            }
            if number > 0 {
                self.page.rule();
            }
            let class = |frame: &Node| frame.attribute("class").unwrap_or_default().to_owned();
            let mut title = Text::default();
            for frame in slide.nodes().filter(|frame| class(frame) == "title") {
                for paragraph in frame.child("text-box").into_iter().flat_map(Node::nodes) {
                    if !title.is_empty() {
                        title.push(&Style::default(), " ");
                    }
                    self.letters(paragraph, &Style::default(), &mut title);
                }
            }
            if title.is_empty() {
                title = Text::plain(&format!("Slide {}", number + 1));
            }
            self.page.heading(2, &title.on_one_line());
            for frame in slide.nodes() {
                if frame.name == "notes" {
                    self.page.quotes = 1;
                    self.blocks(frame, 0, None);
                    self.page.quotes = 0;
                } else if frame.name == "frame" && class(frame) != "title" {
                    self.blocks(frame, 0, None);
                    self.picture(frame);
                } else if matches!(frame.name.as_str(), "custom-shape" | "g") {
                    self.blocks(frame, 0, None);
                }
            }
        }
    }
}
