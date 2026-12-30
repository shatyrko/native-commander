//! RTF, the old format that every program for texts can write.

use std::collections::{HashMap, HashSet};

use encoding_rs::Encoding;

use crate::office::is_for_code;
use crate::page::{Item, Page, Style, Text};
use crate::{Document, Limits, Pictures, Problem};

/// What the letters of a group are.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Goal {
    Text,
    /// Things nobody reads, such as the colors.
    Nothing,
    Fonts,
    Styles,
    /// The sign or number in front of an item.
    Sign,
    Field,
    Picture,
}

#[derive(Clone, Debug)]
struct State {
    goal: Goal,
    style: Style,
    font: i32,
    is_hidden: bool,
    /// How many letters for old programs stand behind each `\u`.
    skip: usize,
}

/// What is said about a paragraph.
#[derive(Clone, Debug, Default)]
struct Paragraph {
    is_in_table: bool,
    outline: Option<usize>,
    style: i32,
    depth: usize,
}

#[derive(Debug, Default)]
struct Font {
    is_code: bool,
    letters: Option<&'static Encoding>,
}

struct Reader<'a> {
    rest: &'a [u8],
    state: State,
    outer: Vec<State>,
    encoding: &'static Encoding,
    /// Letters of an old encoding that were not turned into text yet: they can have two bytes.
    waiting: Vec<u8>,
    /// Half of a letter from beyond the first 65536.
    half: Option<u16>,
    to_skip: usize,
    fonts: HashMap<i32, Font>,
    headings: HashMap<i32, usize>,
    quotes: HashSet<i32>,
    /// The font of letters about which nothing is said.
    usual_font: i32,
    /// The words of the group that is just read: a font, a style or a sign.
    words: String,
    number: i32,
    outline: Option<usize>,
    paragraph: Paragraph,
    text: Text,
    sign: String,
    row: Vec<Text>,
    rows: Vec<Vec<Text>>,
    picture: Vec<u8>,
    is_picture_known: bool,
    page: Page,
    pictures: Pictures,
    limits: Limits,
}

/// More groups inside of each other are no document.
const DEEPEST: usize = 1000;

pub(crate) fn read(bytes: &[u8], limits: Limits) -> Result<Document, Problem> {
    if !bytes.trim_ascii_start().starts_with(b"{\\rtf") {
        return Err(Problem::Broken);
    }
    let mut reader = Reader {
        rest: bytes.trim_ascii_start(),
        state: State {
            goal: Goal::Text,
            style: Style::default(),
            font: 0,
            is_hidden: false,
            skip: 1,
        },
        outer: Vec::new(),
        encoding: encoding_rs::WINDOWS_1252,
        waiting: Vec::new(),
        half: None,
        to_skip: 0,
        fonts: HashMap::new(),
        headings: HashMap::new(),
        quotes: HashSet::new(),
        usual_font: 0,
        words: String::new(),
        number: 0,
        outline: None,
        paragraph: Paragraph::default(),
        text: Text::default(),
        sign: String::new(),
        row: Vec::new(),
        rows: Vec::new(),
        picture: Vec::new(),
        is_picture_known: false,
        page: Page::default(),
        pictures: Pictures::new(limits),
        limits,
    };
    reader.run();
    Ok(Document {
        markdown: reader.page.finish(),
        pictures: reader.pictures.done(),
    })
}

impl Reader<'_> {
    fn run(&mut self) {
        while let Some((&byte, rest)) = self.rest.split_first() {
            self.rest = rest;
            match byte {
                b'{' => {
                    self.settle();
                    self.to_skip = 0;
                    if self.outer.len() >= DEEPEST {
                        break;
                    }
                    self.outer.push(self.state.clone());
                }
                b'}' => {
                    self.settle();
                    self.to_skip = 0;
                    if !self.close() {
                        break;
                    }
                }
                b'\\' => self.command(),
                b'\r' | b'\n' => {}
                _ => self.letter(byte),
            }
            if self.page.len() > self.limits.text {
                break;
            }
        }
        self.settle();
        self.end_paragraph();
        self.end_table();
    }

    fn close(&mut self) -> bool {
        let Some(outer) = self.outer.pop() else {
            return false;
        };
        let goal = self.state.goal;
        match goal {
            Goal::Fonts => self.end_font(),
            Goal::Styles => self.end_style(),
            Goal::Sign if outer.goal != Goal::Sign => {
                self.sign = std::mem::take(&mut self.words).trim().to_owned();
            }
            Goal::Field if outer.goal != Goal::Field => {
                let words = std::mem::take(&mut self.words);
                let link = words.trim().strip_prefix("HYPERLINK").and_then(|rest| {
                    rest.split('"')
                        .nth(1)
                        .or_else(|| rest.split_whitespace().next())
                });
                // The words of the link are in the next group, inside of the same one.
                if let Some(link) = link {
                    self.state = outer;
                    self.state.style.link = link.to_owned();
                    return true;
                }
            }
            Goal::Picture if outer.goal != Goal::Picture => {
                let bytes = std::mem::take(&mut self.picture);
                if self.is_picture_known {
                    let part = self.pictures.count().to_string();
                    if let Some(name) = self.pictures.add(&part, bytes) {
                        self.end_paragraph();
                        self.page.picture(&name, "");
                    }
                }
            }
            _ => {}
        }
        self.state = outer;
        true
    }

    fn end_font(&mut self) {
        let name = std::mem::take(&mut self.words);
        if !name.trim().is_empty() {
            self.fonts.entry(self.number).or_default().is_code = is_for_code(&name);
        }
    }

    fn end_style(&mut self) {
        let name = std::mem::take(&mut self.words);
        let name = name.trim().trim_end_matches(';').to_ascii_lowercase();
        let by_name = if name == "title" {
            Some(1)
        } else {
            name.strip_prefix("heading ")
                .and_then(|level| level.trim().parse().ok())
        };
        if let Some(level) = by_name.or(self.outline.take()) {
            self.headings.insert(self.number, level);
        }
        if name.contains("quot") {
            self.quotes.insert(self.number);
        }
        self.number = 0;
        self.outline = None;
    }

    /// Turns the old letters that are waiting into text.
    fn settle(&mut self) {
        if !self.waiting.is_empty() {
            let bytes = std::mem::take(&mut self.waiting);
            let encoding = self
                .fonts
                .get(&self.state.font)
                .and_then(|font| font.letters)
                .unwrap_or(self.encoding);
            let text = encoding.decode_without_bom_handling(&bytes).0.into_owned();
            self.add(&text);
        }
    }

    fn letter(&mut self, byte: u8) {
        if self.state.goal == Goal::Picture {
            // Two letters are a byte. The first one waits.
            let Some(value) = char::from(byte).to_digit(16) else {
                return;
            };
            let value = value.to_le_bytes()[0];
            if let Some(first) = self.waiting.pop() {
                self.picture.push(first << 4 | value);
            } else {
                self.waiting.push(value);
            }
            return;
        }
        if self.to_skip > 0 {
            self.to_skip -= 1;
            return;
        }
        self.waiting.push(byte);
    }

    fn add(&mut self, text: &str) {
        match self.state.goal {
            Goal::Text if !self.state.is_hidden => {
                let mut style = self.state.style.clone();
                style.code = self
                    .fonts
                    .get(&self.state.font)
                    .is_some_and(|font| font.is_code);
                self.text.push(&style, text);
            }
            Goal::Fonts | Goal::Styles | Goal::Sign | Goal::Field => self.words.push_str(text),
            Goal::Text | Goal::Nothing | Goal::Picture => {}
        }
    }

    fn command(&mut self) {
        let Some((&first, rest)) = self.rest.split_first() else {
            return;
        };
        if !first.is_ascii_alphabetic() {
            self.rest = rest;
            match first {
                b'\'' => {
                    let code = rest
                        .get(..2)
                        .and_then(|code| std::str::from_utf8(code).ok())
                        .and_then(|code| u8::from_str_radix(code, 16).ok());
                    if let Some(byte) = code {
                        self.rest = &rest[2..];
                        self.letter(byte);
                    }
                }
                b'\\' | b'{' | b'}' => self.letter(first),
                b'*' => {
                    // Whoever does not know the next word shall leave the group out.
                    let known = [&b"\\shppict"[..], b"\\fldinst", b"\\pntext", b"\\listtext"];
                    if !known
                        .iter()
                        .any(|word| rest.trim_ascii_start().starts_with(word))
                    {
                        self.state.goal = Goal::Nothing;
                    }
                }
                _ => {
                    self.settle();
                    match first {
                        b'~' => self.add("\u{a0}"),
                        b'_' => self.add("\u{2011}"),
                        b'\r' | b'\n' => self.end_paragraph(),
                        _ => {}
                    }
                }
            }
            return;
        }
        let end = self
            .rest
            .iter()
            .position(|byte| !byte.is_ascii_alphabetic())
            .unwrap_or(self.rest.len());
        let (word, rest) = self.rest.split_at(end);
        let is_less = rest.first() == Some(&b'-');
        let from = usize::from(is_less);
        let digits = rest[from..]
            .iter()
            .take_while(|byte| byte.is_ascii_digit())
            .count();
        let mut value = None;
        let mut rest = rest;
        if digits > 0 {
            value = std::str::from_utf8(&rest[..from + digits])
                .ok()
                .and_then(|number| number.parse::<i32>().ok());
            rest = &rest[from + digits..];
        }
        // One space belongs to the word.
        self.rest = rest.strip_prefix(b" ").unwrap_or(rest);
        self.settle_unless_picture();
        let word = std::str::from_utf8(word).unwrap_or_default();
        if word == "bin" {
            let length = usize::try_from(value.unwrap_or(0))
                .unwrap_or(0)
                .min(self.rest.len());
            let (bytes, rest) = self.rest.split_at(length);
            if self.state.goal == Goal::Picture {
                self.picture.extend_from_slice(bytes);
            }
            self.rest = rest;
            return;
        }
        if self.goal_of(word) {
            return;
        }
        match self.state.goal {
            Goal::Picture => {
                if matches!(word, "pngblip" | "jpegblip") {
                    self.is_picture_known = true;
                }
            }
            Goal::Fonts => match word {
                "f" => self.number = value.unwrap_or(0),
                "fcharset" => {
                    let letters = value.and_then(encoding_of_set);
                    self.fonts.entry(self.number).or_default().letters = letters;
                }
                "u" => self.unicode(value),
                _ => {}
            },
            Goal::Styles => match word {
                "s" => self.number = value.unwrap_or(0),
                "outlinelevel" => self.outline = level_of(value),
                "u" => self.unicode(value),
                _ => {}
            },
            Goal::Sign | Goal::Field => match word {
                "u" => self.unicode(value),
                "tab" => self.add("\t"),
                "bullet" => self.add("\u{2022}"),
                _ => {}
            },
            Goal::Text => self.text_command(word, value),
            Goal::Nothing => {}
        }
    }

    fn settle_unless_picture(&mut self) {
        if self.state.goal == Goal::Picture {
            self.waiting.clear();
        } else {
            self.settle();
        }
    }

    /// Words that say what the group is for.
    fn goal_of(&mut self, word: &str) -> bool {
        let goal = match word {
            "fonttbl" => Goal::Fonts,
            "stylesheet" => Goal::Styles,
            "listtext" | "pntext" => Goal::Sign,
            "fldinst" => Goal::Field,
            "pict" => Goal::Picture,
            "colortbl" | "info" | "header" | "headerl" | "headerr" | "headerf" | "footer"
            | "footerl" | "footerr" | "footerf" | "listtable" | "listoverridetable" | "revtbl"
            | "rsidtbl" | "generator" | "themedata" | "colorschememapping" | "latentstyles"
            | "datastore" | "xmlnstbl" | "nonshppict" | "footnote" | "annotation" | "object"
            | "filetbl" | "bkmkstart" | "bkmkend" | "pgdsctbl" | "NeXTGraphic" => Goal::Nothing,
            _ => return false,
        };
        if self.state.goal != Goal::Nothing {
            self.state.goal = goal;
            self.words.clear();
            self.picture.clear();
            self.is_picture_known = false;
        }
        true
    }

    fn unicode(&mut self, value: Option<i32>) {
        // Large numbers are written as negative ones.
        let Some(code) = value.map(|value| value.rem_euclid(65_536)) else {
            return;
        };
        let code = u16::try_from(code).unwrap_or(0xfffd);
        self.to_skip = self.state.skip;
        let units = [self.half.take().unwrap_or(0), code];
        let letter = if (0xd800..0xdc00).contains(&code) {
            self.half = Some(code);
            return;
        } else if (0xdc00..0xe000).contains(&code) {
            char::decode_utf16(units).next().and_then(Result::ok)
        } else {
            char::from_u32(u32::from(code))
        };
        // Signs of the fonts for signs are bullets nearly always.
        let letter = letter.map(|letter| {
            if ('\u{f000}'..='\u{f0ff}').contains(&letter) {
                '\u{2022}'
            } else {
                letter
            }
        });
        if let Some(letter) = letter {
            self.add(letter.encode_utf8(&mut [0; 4]));
        }
    }

    fn text_command(&mut self, word: &str, value: Option<i32>) {
        let is_on = value != Some(0);
        let style = &mut self.state.style;
        match word {
            "ansicpg" => {
                if let Some(encoding) = value.and_then(encoding_of_page) {
                    self.encoding = encoding;
                }
            }
            "mac" => self.encoding = encoding_rs::MACINTOSH,
            "uc" => self.state.skip = usize::try_from(value.unwrap_or(1)).unwrap_or(0).min(16),
            "u" => self.unicode(value),
            "b" => style.bold = is_on,
            "i" => style.italic = is_on,
            "strike" | "striked" => style.struck = is_on,
            "v" => self.state.is_hidden = is_on,
            "deff" => {
                self.usual_font = value.unwrap_or(0);
                self.state.font = self.usual_font;
            }
            "f" => self.state.font = value.unwrap_or(0),
            "plain" => {
                let link = std::mem::take(&mut style.link);
                *style = Style {
                    link,
                    ..Style::default()
                };
                self.state.is_hidden = false;
                self.state.font = self.usual_font;
            }
            "par" | "sect" | "page" => self.end_paragraph(),
            "line" => self.add("\n"),
            "tab" => self.add(" "),
            "emdash" => self.add("\u{2014}"),
            "endash" => self.add("\u{2013}"),
            "lquote" => self.add("\u{2018}"),
            "rquote" => self.add("\u{2019}"),
            "ldblquote" => self.add("\u{201c}"),
            "rdblquote" => self.add("\u{201d}"),
            "bullet" => self.add("\u{2022}"),
            "emspace" | "enspace" | "qmspace" => self.add(" "),
            "pard" => self.paragraph = Paragraph::default(),
            "s" => self.paragraph.style = value.unwrap_or(0),
            "outlinelevel" => self.paragraph.outline = level_of(value),
            "ilvl" => self.paragraph.depth = usize::try_from(value.unwrap_or(0)).unwrap_or(0),
            "intbl" => self.paragraph.is_in_table = true,
            "cell" | "nestcell" => {
                let text = std::mem::take(&mut self.text);
                self.sign.clear();
                self.row.push(text);
            }
            "row" => {
                let row = std::mem::take(&mut self.row);
                self.rows.push(row);
            }
            _ => {}
        }
    }

    fn end_table(&mut self) {
        let rows = std::mem::take(&mut self.rows);
        if !rows.is_empty() {
            self.page.table(rows);
        }
    }

    fn end_paragraph(&mut self) {
        if self.paragraph.is_in_table && !self.outer.is_empty() {
            // The cell is not over yet.
            if !self.text.is_empty() {
                self.text.push(&Style::default(), "\n");
            }
            return;
        }
        self.end_table();
        let text = std::mem::take(&mut self.text);
        let sign = std::mem::take(&mut self.sign);
        let heading = self
            .paragraph
            .outline
            .or_else(|| self.headings.get(&self.paragraph.style).copied());
        if let Some(level) = heading {
            self.page.heading(level, &text);
        } else if sign.is_empty() && text.is_code() {
            self.page.code_line(&text.letters());
        } else if sign.is_empty() {
            self.page.quotes = usize::from(self.quotes.contains(&self.paragraph.style));
            self.page.paragraph(&text);
            self.page.quotes = 0;
        } else {
            let number = sign.trim_end_matches(['.', ')']).parse().ok();
            let depth = self.paragraph.depth;
            self.page.item(Item { depth, number }, &text);
        }
    }
}

fn level_of(value: Option<i32>) -> Option<usize> {
    let level = usize::try_from(value?).ok()?;
    (level < 9).then_some(level + 1)
}

fn encoding_of_page(page: i32) -> Option<&'static Encoding> {
    Some(match page {
        874 => encoding_rs::WINDOWS_874,
        932 => encoding_rs::SHIFT_JIS,
        936 => encoding_rs::GBK,
        949 => encoding_rs::EUC_KR,
        950 => encoding_rs::BIG5,
        1250 => encoding_rs::WINDOWS_1250,
        1251 => encoding_rs::WINDOWS_1251,
        1253 => encoding_rs::WINDOWS_1253,
        1254 => encoding_rs::WINDOWS_1254,
        1255 => encoding_rs::WINDOWS_1255,
        1256 => encoding_rs::WINDOWS_1256,
        1257 => encoding_rs::WINDOWS_1257,
        1258 => encoding_rs::WINDOWS_1258,
        10000 => encoding_rs::MACINTOSH,
        10007 => encoding_rs::X_MAC_CYRILLIC,
        65001 => encoding_rs::UTF_8,
        1252 => encoding_rs::WINDOWS_1252,
        _ => return None,
    })
}

/// The letters of a font by its `\fcharset`.
fn encoding_of_set(set: i32) -> Option<&'static Encoding> {
    encoding_of_page(match set {
        0 => 1252,
        77 => 10000,
        128 => 932,
        129 => 949,
        134 => 936,
        136 => 950,
        161 => 1253,
        162 => 1254,
        163 => 1258,
        177 => 1255,
        178 => 1256,
        186 => 1257,
        204 => 1251,
        222 => 874,
        238 => 1250,
        _ => return None,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn written(text: &str) -> String {
        read(text.as_bytes(), Limits::ALL).unwrap().markdown
    }

    #[test]
    fn a_text_with_everything() {
        let text = r#"{\rtf1\ansi\ansicpg1252\deff0{\fonttbl{\f0\fswiss Arial;}{\f1\fmodern Courier New;}{\f2\fcharset204 Arial Cyr;}}
{\colortbl;\red255\green0\blue0;}{\stylesheet{\s0 Normal;}{\s1\outlinelevel0 heading 1;}}{\info{\title no}}
\pard\s1\b Title\b0\par
\pard One {\b bold {\i both}} caf\'e9 \u8364? {\f1 code}{\v hidden}\par
\pard{\listtext\'b7\tab}first\par{\listtext 2.\tab}second\par
\pard{\field{\*\fldinst{HYPERLINK "https://example.org"}}{\fldrslt{\ul link}}} after\line line\par
\f2 \'cf\'f0\'e8\par
\trowd\cellx100\cellx200\pard\intbl a\cell b\cell\row\trowd\pard\intbl c\par d\cell e\cell\row\pard end\{\}\par}"#;
        assert_eq!(
            written(text),
            "# Title\n\nOne **bold *both*** caf\u{e9} \u{20ac} `code`\n\n- first\n\n2. second\n\n\
             [link](https://example.org) after\\\nline\n\n\u{41f}\u{440}\u{438}\n\n\
             | a | b |\n| --- | --- |\n| c<br>d | e |\n\nend{}\n"
        );
    }

    #[test]
    fn letters_beyond_the_first_ones_and_pictures() {
        assert_eq!(written(r"{\rtf1\uc1 \u-10179?\u-8704? x}"), "\u{1f600} x\n");
        let read = read(
            br"{\rtf1 a{\*\shppict{\pict\pngblip\picw1 89504e47
0d0a}}{\nonshppict{\pict\wmetafile8 00}}b}",
            Limits::ALL,
        )
        .unwrap();
        assert_eq!(read.markdown, "a\n\n![](image1.png)\n\nb\n");
        assert_eq!(read.pictures[0].bytes, [0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a]);
    }

    #[test]
    fn broken_texts_do_no_harm() {
        assert!(super::read(b"text", Limits::ALL).is_err());
        for text in [
            "{\\rtf1",
            "{\\rtf1}}}}",
            "{\\rtf1 \\",
            "{\\rtf1 \\'",
            "{\\rtf1 \\bin99999999 x",
            "{\\rtf1\\u",
        ] {
            written(text);
        }
        written(&format!("{{\\rtf1{}", "{".repeat(100_000)));
    }
}
