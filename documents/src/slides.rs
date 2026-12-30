//! Slides of PowerPoint (`.pptx`).

use crate::office::is_for_old_programs;
use crate::package::{Package, Relations};
use crate::page::{Item, Page, Style, Text};
use crate::tree::Node;
use crate::{Document, Limits, Pictures, Problem};

pub(crate) fn read(package: &mut Package, limits: Limits) -> Result<Document, Problem> {
    let main = Relations::of(package, "")?
        .of_kind("officeDocument")
        .unwrap_or("ppt/presentation.xml")
        .to_owned();
    let tree = package.tree(&main)?.ok_or(Problem::Broken)?;
    let all = tree
        .find(&["presentation", "sldIdLst"])
        .into_iter()
        .flat_map(Node::nodes);
    let relations = Relations::of(package, &main)?;
    let mut page = Page::default();
    let mut pictures = Pictures::new(limits);
    let slides: Vec<String> = all
        // The first `id` is the number of the slide, the second one names the part.
        .filter_map(|slide| relations.target(slide.last_attribute("id")?))
        .map(str::to_owned)
        .collect();
    for (number, part) in slides.iter().enumerate() {
        if page.len() > limits.text {
            break;
        }
        let Some(slide) = package.tree(part)? else {
            continue;
        };
        let relations = Relations::of(package, part)?;
        let Some(shapes) = slide.find(&["sld", "cSld", "spTree"]) else {
            continue;
        };
        if number > 0 {
            page.rule();
        }
        let mut reader = Slide {
            package,
            relations: &relations,
            pictures: &mut pictures,
            page: &mut page,
        };
        let mut title = Text::default();
        find_title(shapes, &relations, &mut title);
        if title.is_empty() {
            title = Text::plain(&format!("Slide {}", number + 1));
        }
        reader.page.heading(2, &title.on_one_line());
        reader.shapes(shapes);
        if let Some(notes) = relations.of_kind("notesSlide").map(str::to_owned) {
            notes_of(package, &notes, &mut page)?;
        }
    }
    Ok(Document {
        markdown: page.finish(),
        pictures: pictures.done(),
    })
}

/// What a shape is for, such as `title`, `body` or `sldNum`.
fn role(shape: &Node) -> Option<&str> {
    let place = shape.find(&["nvSpPr", "nvPr", "ph"])?;
    Some(place.attribute("type").unwrap_or("body"))
}

fn find_title(shapes: &Node, relations: &Relations, title: &mut Text) {
    for shape in shapes.nodes() {
        if shape.name == "grpSp" {
            find_title(shape, relations, title);
        } else if matches!(role(shape), Some("title" | "ctrTitle")) && title.is_empty() {
            for paragraph in paragraphs(shape) {
                if !title.is_empty() {
                    title.push(&Style::default(), " ");
                }
                letters(paragraph, relations, title);
            }
        }
    }
}

fn paragraphs(shape: &Node) -> impl Iterator<Item = &Node> {
    shape
        .child("txBody")
        .into_iter()
        .flat_map(Node::nodes)
        .filter(|node| node.name == "p")
}

/// What the person who shows the slides has written for themselves.
fn notes_of(package: &mut Package, part: &str, page: &mut Page) -> Result<(), Problem> {
    let Some(notes) = package.tree(part)? else {
        return Ok(());
    };
    let relations = Relations::of(package, part)?;
    let shapes = notes.find(&["notes", "cSld", "spTree"]);
    page.quotes = 1;
    for shape in shapes.into_iter().flat_map(Node::nodes) {
        if role(shape) == Some("body") {
            for paragraph in paragraphs(shape) {
                let mut text = Text::default();
                letters(paragraph, &relations, &mut text);
                page.paragraph(&text);
            }
        }
    }
    page.quotes = 0;
    Ok(())
}

fn letters(paragraph: &Node, relations: &Relations, text: &mut Text) {
    for node in paragraph.nodes() {
        match node.name.as_str() {
            "r" | "fld" => {
                let mut style = Style::default();
                if let Some(look) = node.child("rPr") {
                    let is_on = |name| matches!(look.attribute(name), Some("1" | "true"));
                    style.bold = is_on("b");
                    style.italic = is_on("i");
                    style.struck = look
                        .attribute("strike")
                        .is_some_and(|kind| kind != "noStrike");
                    style.code = look
                        .child("latin")
                        .and_then(|font| font.attribute("typeface"))
                        .is_some_and(crate::office::is_for_code);
                    let link = look
                        .child("hlinkClick")
                        .and_then(|link| relations.target(link.attribute("id")?));
                    // Links to other slides lead nowhere here.
                    if let Some(link) = link.filter(|link| link.contains(':')) {
                        link.clone_into(&mut style.link);
                    }
                }
                if let Some(words) = node.child("t") {
                    text.push(&style, &words.text());
                }
            }
            "br" => text.push(&Style::default(), "\n"),
            "m" | "oMath" | "oMathPara" => text.push(&Style::default(), &node.text()),
            _ => {}
        }
    }
}

struct Slide<'a> {
    package: &'a mut Package,
    relations: &'a Relations,
    pictures: &'a mut Pictures,
    page: &'a mut Page,
}

impl Slide<'_> {
    fn shapes(&mut self, parent: &Node) {
        for shape in parent.nodes() {
            match shape.name.as_str() {
                "sp" => self.shape(shape),
                "grpSp" => self.shapes(shape),
                "pic" => self.picture(shape),
                "graphicFrame" => self.table(shape),
                "AlternateContent" => {
                    for choice in shape.nodes().filter(|node| !is_for_old_programs(node)) {
                        self.shapes(choice);
                    }
                }
                _ => {}
            }
        }
    }

    fn shape(&mut self, shape: &Node) {
        let role = role(shape);
        if matches!(
            role,
            Some("title" | "ctrTitle" | "sldNum" | "dt" | "ftr" | "hdr")
        ) {
            return;
        }
        // The body of a slide is a list if nothing else is said, a free text is none.
        let is_list = matches!(role, Some("body" | "obj"));
        let mut numbers = [0u64; 16];
        let all: Vec<&Node> = paragraphs(shape).collect();
        for paragraph in &all {
            let mut text = Text::default();
            letters(paragraph, self.relations, &mut text);
            if text.is_empty() {
                continue;
            }
            let look = paragraph.child("pPr");
            let depth = look
                .and_then(|look| look.attribute("lvl")?.parse::<usize>().ok())
                .unwrap_or(0)
                .min(numbers.len() - 1);
            let has = |name| look.is_some_and(|look| look.child(name).is_some());
            numbers[depth + 1..].fill(0);
            if has("buAutoNum") {
                numbers[depth] += 1;
                let number = Some(numbers[depth]);
                self.page.item(Item { depth, number }, &text);
            } else if has("buChar") || has("buBlip") || is_list && !has("buNone") && all.len() > 1 {
                numbers[depth] = 0;
                self.page.item(
                    Item {
                        depth,
                        number: None,
                    },
                    &text,
                );
            } else {
                numbers[depth] = 0;
                self.page.paragraph(&text);
            }
        }
    }

    fn picture(&mut self, shape: &Node) {
        let Some(part) = shape
            .find(&["blipFill", "blip"])
            .and_then(|blip| self.relations.target(blip.attribute("embed")?))
        else {
            return;
        };
        if let Some(name) = self.pictures.from(self.package, part) {
            let words = shape
                .find(&["nvPicPr", "cNvPr"])
                .and_then(|node| node.attribute("descr"));
            self.page.picture(&name, words.unwrap_or_default());
        }
    }

    fn table(&mut self, shape: &Node) {
        let Some(table) = shape.below("tbl") else {
            return;
        };
        let rows = table
            .nodes()
            .filter(|node| node.name == "tr")
            .map(|row| {
                row.nodes()
                    .filter(|node| node.name == "tc")
                    .map(|cell| {
                        let mut all = Text::default();
                        for paragraph in paragraphs(cell) {
                            if !all.is_empty() {
                                all.push(&Style::default(), "\n");
                            }
                            letters(paragraph, self.relations, &mut all);
                        }
                        all
                    })
                    .collect()
            })
            .collect();
        self.page.table(rows);
    }
}
