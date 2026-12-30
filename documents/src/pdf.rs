//! PDF files, with the programs of Poppler: they know what stands where, and [`crate::layout`] does the rest.

use std::collections::HashMap;
use std::path::Path;
use std::process::Command;

use crate::layout::{Piece, Sheet};
use crate::office::is_for_code;
use crate::run::run;
use crate::tree::{Child, Node};
use crate::{Problem, Wish};

/// What a font looks like.
#[derive(Clone, Copy, Default)]
struct Font {
    size: f32,
    bold: bool,
    italic: bool,
    code: bool,
}

/// The pages of a PDF. Pages that are only pictures have no pieces.
pub(crate) fn pages(path: &Path, wish: &mut Wish<'_>) -> Result<Vec<Sheet>, Problem> {
    let mut command = Command::new("pdftohtml");
    command
        .args([
            "-xml",
            "-i",
            "-stdout",
            "-hidden",
            "-fontfullname",
            "-nodrm",
        ])
        .arg(path_as_word(path))
        // The name for files that it would write. With `-stdout` there are none.
        .arg("/dev/null");
    let said = run(&mut command, &mut || (wish.go_on)(0, 0))?;
    if said.out.is_empty() || !said.is_fine {
        return Err(if said.errors.contains("assword") {
            Problem::Locked
        } else {
            Problem::Broken
        });
    }
    let (text, _) = encoding_rs::UTF_8.decode_without_bom_handling(&said.out);
    Ok(sheets(&crate::web::parse(&text)))
}

/// A name that begins with a dash would be taken for an option.
pub(crate) fn path_as_word(path: &Path) -> std::path::PathBuf {
    if path.is_absolute() {
        path.to_owned()
    } else {
        Path::new(".").join(path)
    }
}

fn sheets(tree: &Node) -> Vec<Sheet> {
    let mut fonts: HashMap<String, Font> = HashMap::new();
    let mut sheets = Vec::new();
    tree.each(&mut |page| {
        if page.name != "page" {
            return;
        }
        let mut sheet = Sheet {
            height: number(page, "height"),
            pieces: Vec::new(),
        };
        for node in page.nodes() {
            match node.name.as_str() {
                "fontspec" => {
                    let family = node
                        .attribute("family")
                        .unwrap_or_default()
                        .to_ascii_lowercase();
                    // `ABCDEF+Name-Bold`
                    let name = family
                        .split_once('+')
                        .map_or(family.as_str(), |(_, name)| name);
                    let font = Font {
                        size: number(node, "size"),
                        bold: ["bold", "black", "heavy", "semibold", "demi"]
                            .iter()
                            .any(|word| name.contains(word)),
                        italic: ["italic", "oblique", "slanted"]
                            .iter()
                            .any(|word| name.contains(word)),
                        code: is_for_code(name),
                    };
                    fonts.insert(node.attribute("id").unwrap_or_default().to_owned(), font);
                }
                "text" => {
                    let font = node
                        .attribute("font")
                        .and_then(|id| fonts.get(id))
                        .copied()
                        .unwrap_or_default();
                    add(&mut sheet, node, font);
                }
                _ => {}
            }
        }
        sheets.push(sheet);
    });
    sheets
}

fn number(node: &Node, name: &str) -> f32 {
    node.attribute(name)
        .and_then(|value| value.trim().parse().ok())
        .unwrap_or(0.0)
}

/// The parts of a text that look different become pieces of their own. Where they stand is known only for all of them
/// together, so it is shared out by the number of letters.
fn add(sheet: &mut Sheet, node: &Node, font: Font) {
    let mut parts: Vec<(Piece, usize)> = Vec::new();
    let whole = Piece {
        top: number(node, "top"),
        height: number(node, "height"),
        size: font.size,
        bold: font.bold,
        italic: font.italic,
        code: font.code,
        ..Piece::default()
    };
    walk(node, &whole, &mut parts);
    let count: usize = parts.iter().map(|(_, letters)| letters).sum();
    let width = number(node, "width") / count.max(1) as f32;
    let mut left = number(node, "left");
    for (mut piece, letters) in parts {
        piece.left = left;
        piece.width = width * letters as f32;
        left += piece.width;
        sheet.pieces.push(piece);
    }
}

fn walk(node: &Node, look: &Piece, parts: &mut Vec<(Piece, usize)>) {
    for child in &node.children {
        match child {
            Child::Text(text) => {
                let letters = text.chars().count();
                let text = text.replace('\u{ad}', "-");
                parts.push((
                    Piece {
                        text,
                        ..look.clone()
                    },
                    letters,
                ));
            }
            Child::Node(inner) => {
                let mut own = look.clone();
                match inner.name.as_str() {
                    "b" => own.bold = true,
                    "i" => own.italic = true,
                    "a" => {
                        // Links to other pages of the same file lead nowhere.
                        let link = inner.attribute("href").filter(|link| link.contains(':'));
                        own.link = link.unwrap_or_default().to_owned();
                    }
                    _ => {}
                }
                walk(inner, &own, parts);
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn pages_of_poppler_become_pieces() {
        let xml = r##"<?xml version="1.0" encoding="UTF-8"?><!DOCTYPE pdf2xml SYSTEM "pdf2xml.dtd"><pdf2xml>
            <page number="1" height="1188" width="918"><fontspec id="0" size="18" family="ABCDEF+DejaVuSansMono-Bold"/>
            <text top="10" left="100" width="100" height="20" font="0">1 &lt; <a href="https://example.org">2345</a>  </text></page>
            <page number="2" height="1188" width="918"><text top="1" left="2" width="3" height="4" font="0"><i>x</i></text></page></pdf2xml>"##;
        let pages = sheets(&crate::web::parse(xml));
        assert_eq!(pages.len(), 2);
        let first = &pages[0].pieces;
        assert_eq!(first[0].text, "1 < ");
        assert!(first[0].bold && first[0].code && first[0].size == 18.0);
        assert_eq!(
            (first[1].text.as_str(), first[1].link.as_str()),
            ("2345", "https://example.org")
        );
        assert_eq!((first[1].left, first[1].width), (140.0, 40.0));
        assert!(pages[1].pieces[0].italic);
    }
}
