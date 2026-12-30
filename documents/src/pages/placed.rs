//! How large the pictures of a file stand on its pages. A picture knows only its dots; the page says on how much
//! paper they are spread.

use std::collections::HashMap;

use lopdf::{Dictionary, Document, Object, ObjectId};

use super::build::inherited;

/// Forms in forms.
const DEEPEST: usize = 20;
/// All forms that are drawn, also those that are drawn again and again. More of them are a trap.
const MOST_FORMS: usize = 200_000;
/// Longer pages, in points, count as if they were so long: A2. Some programs give every dot of a photograph a point,
/// and then the page is as large as a door.
const LONGEST_PAGE: f32 = 1684.0;

/// `[a b c d e f]`
#[derive(Clone, Copy, Debug)]
pub(super) struct Matrix([f32; 6]);

impl Matrix {
    const SAME: Self = Self([1.0, 0.0, 0.0, 1.0, 0.0, 0.0]);

    fn of(document: &Document, value: Option<&Object>) -> Self {
        numbers(document, value).map_or(Self::SAME, Self)
    }

    /// First this one, then the other.
    fn then(self, other: Self) -> Self {
        let ([a, b, c, d, e, f], [g, h, i, j, k, l]) = (self.0, other.0);
        Self([
            a * g + b * i,
            a * h + b * j,
            c * g + d * i,
            c * h + d * j,
            e * g + f * i + k,
            e * h + f * j + l,
        ])
    }

    fn apply(self, x: f32, y: f32) -> (f32, f32) {
        let [a, b, c, d, e, f] = self.0;
        (a * x + c * y + e, b * x + d * y + f)
    }

    /// The smallest upright rectangle around this one afterwards: left, bottom, right, top.
    fn around(self, [left, bottom, right, top]: [f32; 4]) -> [f32; 4] {
        let corners = [(left, bottom), (right, bottom), (left, top), (right, top)];
        let mut found = [f32::MAX, f32::MAX, f32::MIN, f32::MIN];
        for (x, y) in corners.map(|(x, y)| self.apply(x, y)) {
            found = [
                found[0].min(x),
                found[1].min(y),
                found[2].max(x),
                found[3].max(y),
            ];
        }
        found
    }
}

/// Numbers in an array, each perhaps behind a reference.
fn numbers<const COUNT: usize>(
    document: &Document,
    value: Option<&Object>,
) -> Option<[f32; COUNT]> {
    let all = document.dereference(value?).ok()?.1.as_array().ok()?;
    let mut found = [0.0; COUNT];
    if all.len() < COUNT {
        return None;
    }
    for (place, one) in found.iter_mut().zip(all) {
        *place = document.dereference(one).ok()?.1.as_float().ok()?;
    }
    Some(found)
}

fn rectangle(document: &Document, value: Option<&Object>) -> Option<[f32; 4]> {
    let [a, b, c, d] = numbers(document, value)?;
    Some([a.min(c), b.min(d), a.max(c), b.max(d)])
}

/// A part of a page as a person sees it. The whole page is 1 wide and 1 high, and the top is 0.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Spot {
    /// The first page is 0.
    pub page: usize,
    /// From the left edge.
    pub left: f32,
    /// From the top edge.
    pub top: f32,
    /// How wide it is.
    pub width: f32,
    /// How high it is.
    pub height: f32,
}

/// The largest place that a picture has.
#[derive(Clone, Copy, Debug)]
pub(super) struct Placed {
    /// In points, of which 72 are an inch.
    pub width: f32,
    pub height: f32,
    pub spot: Spot,
}

struct Page {
    number: usize,
    /// What is visible of it.
    paper: [f32; 4],
    turns: i64,
}

pub(super) struct Finder<'a> {
    document: &'a Document,
    found: HashMap<ObjectId, Placed>,
    forms: usize,
}

/// Where all pictures are that stand on a page, in a form, a pattern, a mask or a note. Nothing if this cannot be said
/// for sure.
pub(super) fn find(
    document: &Document,
    pages: &[ObjectId],
    go_on: &mut dyn FnMut() -> bool,
) -> Option<HashMap<ObjectId, Placed>> {
    let mut finder = Finder {
        document,
        found: HashMap::new(),
        forms: 0,
    };
    for (number, &page) in pages.iter().enumerate() {
        if !go_on() {
            return None;
        }
        finder.page(number, page)?;
    }
    Some(finder.found)
}

impl<'a> Finder<'a> {
    fn dictionary(&self, value: Option<&'a Object>) -> Option<&'a Dictionary> {
        match self.document.dereference(value?).ok()?.1 {
            Object::Dictionary(dict) => Some(dict),
            Object::Stream(stream) => Some(&stream.dict),
            _ => None,
        }
    }

    fn page(&mut self, number: usize, id: ObjectId) -> Option<()> {
        let document = self.document;
        let get = |key: &[u8]| inherited(document, id, key);
        let paper = rectangle(document, get(b"CropBox"))
            .or_else(|| rectangle(document, get(b"MediaBox")))
            .unwrap_or([0.0, 0.0, 612.0, 792.0]);
        let page = Page {
            number,
            paper,
            turns: get(b"Rotate")
                .and_then(|value| document.dereference(value).ok()?.1.as_i64().ok())
                .unwrap_or(0)
                .div_euclid(90)
                .rem_euclid(4),
        };
        let dict = document.get_dictionary(id).ok()?;
        let resources = self.dictionary(get(b"Resources"));
        if dict.has(b"Contents") {
            let text = document.get_page_content(id).ok()?;
            self.walk(&page, &text, resources, Matrix::SAME, 0)?;
        }
        if let Some(Object::Array(notes)) = get_in(document, dict, b"Annots") {
            for note in notes {
                self.note(&page, note)?;
            }
        }
        Some(())
    }

    /// What a note looks like is a form that is fitted into its rectangle.
    fn note(&mut self, page: &Page, note: &'a Object) -> Option<()> {
        let document = self.document;
        let Some(note) = self.dictionary(Some(note)) else {
            return Some(());
        };
        let (Some(place), Some(looks)) = (
            rectangle(document, note.get(b"Rect").ok()),
            self.dictionary(note.get(b"AP").ok()),
        ) else {
            return Some(());
        };
        for (_, look) in looks.iter() {
            // One look, or one for each state.
            let forms: Vec<&Object> = match document.dereference(look) {
                Ok((_, Object::Dictionary(states))) => states.iter().map(|(_, one)| one).collect(),
                _ => vec![look],
            };
            for form in forms {
                let Some(dict) = self.dictionary(Some(form)) else {
                    continue;
                };
                let matrix = Matrix::of(document, dict.get(b"Matrix").ok());
                let area = rectangle(document, dict.get(b"BBox").ok()).unwrap_or(place);
                let [left, bottom, right, top] = matrix.around(area);
                let wide = (place[2] - place[0]) / (right - left).max(0.001);
                let high = (place[3] - place[1]) / (top - bottom).max(0.001);
                let fit = Matrix([
                    wide,
                    0.0,
                    0.0,
                    high,
                    place[0] - left * wide,
                    place[1] - bottom * high,
                ]);
                self.form(page, form, None, fit, 0)?;
            }
        }
        Some(())
    }

    /// Something with contents of its own. Old ones draw with the pictures of whoever uses them.
    fn form(
        &mut self,
        page: &Page,
        form: &'a Object,
        of_parent: Option<&'a Dictionary>,
        matrix: Matrix,
        depth: usize,
    ) -> Option<()> {
        self.forms += 1;
        if depth > DEEPEST || self.forms > MOST_FORMS {
            return None;
        }
        let Ok((_, Object::Stream(stream))) = self.document.dereference(form) else {
            return Some(());
        };
        let text = contents(stream)?;
        let resources = self
            .dictionary(stream.dict.get(b"Resources").ok())
            .or(of_parent);
        let own = Matrix::of(self.document, stream.dict.get(b"Matrix").ok());
        self.walk(page, &text, resources, own.then(matrix), depth + 1)
    }

    /// Goes through the commands that draw something.
    fn walk(
        &mut self,
        page: &Page,
        text: &[u8],
        resources: Option<&'a Dictionary>,
        base: Matrix,
        depth: usize,
    ) -> Option<()> {
        let Some(resources) = resources else {
            return Some(());
        };
        let document = self.document;
        let list = |key: &[u8]| -> Option<&'a Dictionary> {
            get_in(document, resources, key)?.as_dict().ok()
        };
        let (objects, states) = (list(b"XObject"), list(b"ExtGState"));
        if let Some(patterns) = list(b"Pattern") {
            for (_, pattern) in patterns.iter() {
                if matches!(document.dereference(pattern), Ok((_, Object::Stream(_)))) {
                    self.form(page, pattern, Some(resources), base, depth)?;
                }
            }
        }
        if objects.is_none() && states.is_none() {
            return Some(());
        }
        let mut now = base;
        let mut kept = Vec::new();
        let mut before: Vec<f32> = Vec::new();
        let mut name = Vec::new();
        for word in Words::of(text) {
            match word {
                Word::Number(number) => {
                    before.push(number);
                    continue;
                }
                Word::Name(new) => {
                    name = new;
                    continue;
                }
                Word::Command(b"q") => kept.push(now),
                // One too many has no effect.
                Word::Command(b"Q") => now = kept.pop().unwrap_or(now),
                Word::Command(b"cm") => {
                    if let Some(&[a, b, c, d, e, f]) = before.last_chunk() {
                        now = Matrix([a, b, c, d, e, f]).then(now);
                    }
                }
                Word::Command(b"Do") => {
                    if let Some(one) = objects.and_then(|all| all.get(&name).ok()) {
                        self.draw(page, one, resources, now, depth)?;
                    }
                }
                Word::Command(b"gs") => {
                    let state = states.and_then(|all| self.dictionary(all.get(&name).ok()));
                    let mask = state.and_then(|state| self.dictionary(state.get(b"SMask").ok()));
                    if let Some(form) = mask.and_then(|mask| mask.get(b"G").ok()) {
                        self.form(page, form, Some(resources), now, depth)?;
                    }
                }
                Word::Command(_) => {}
            }
            before.clear();
        }
        Some(())
    }

    fn draw(
        &mut self,
        page: &Page,
        one: &'a Object,
        resources: &'a Dictionary,
        now: Matrix,
        depth: usize,
    ) -> Option<()> {
        let Ok((Some(id), Object::Stream(stream))) = self.document.dereference(one) else {
            return Some(());
        };
        if stream.dict.get(b"Subtype").and_then(Object::as_name).ok() != Some(b"Image") {
            return self.form(page, one, Some(resources), now, depth);
        }
        let [a, b, c, d, _, _] = now.0;
        let [left, bottom, right, top] = page.paper;
        let (wide, high) = ((right - left).max(1.0), (top - bottom).max(1.0));
        let scale = (LONGEST_PAGE / wide.max(high)).min(1.0);
        let (width, height) = (a.hypot(b) * scale, c.hypot(d) * scale);
        if !width.is_finite() || !height.is_finite() {
            return None;
        }
        let around = now.around([0.0, 0.0, 1.0, 1.0]);
        let part = |value: f32, from: f32, whole: f32| ((value - from) / whole).clamp(0.0, 1.0);
        let (x1, x2) = (part(around[0], left, wide), part(around[2], left, wide));
        // From the top.
        let (y1, y2) = (
            1.0 - part(around[3], bottom, high),
            1.0 - part(around[1], bottom, high),
        );
        let (x1, y1, x2, y2) = match page.turns {
            1 => (1.0 - y2, x1, 1.0 - y1, x2),
            2 => (1.0 - x2, 1.0 - y2, 1.0 - x1, 1.0 - y1),
            3 => (y1, 1.0 - x2, y2, 1.0 - x1),
            _ => (x1, y1, x2, y2),
        };
        let spot = Spot {
            page: page.number,
            left: x1,
            top: y1,
            width: x2 - x1,
            height: y2 - y1,
        };
        let placed = self.found.entry(id).or_insert(Placed {
            width: 0.0,
            height: 0.0,
            spot,
        });
        if width * height > placed.width * placed.height {
            placed.spot = spot;
        }
        placed.width = placed.width.max(width);
        placed.height = placed.height.max(height);
        Some(())
    }
}

fn get_in<'a>(document: &'a Document, of: &'a Dictionary, key: &[u8]) -> Option<&'a Object> {
    Some(document.dereference(of.get(key).ok()?).ok()?.1)
}

/// The commands of a stream, unpacked.
fn contents(stream: &lopdf::Stream) -> Option<Vec<u8>> {
    if stream.dict.has(b"Filter") {
        stream.decompressed_content().ok()
    } else {
        Some(stream.content.clone())
    }
}

// ---- Words ----

#[derive(Debug, PartialEq)]
enum Word<'a> {
    Number(f32),
    Name(Vec<u8>),
    Command(&'a [u8]),
}

/// The words of commands. Texts, lists and pictures in the middle of the commands are left out.
struct Words<'a> {
    text: &'a [u8],
    at: usize,
}

fn is_space(byte: u8) -> bool {
    matches!(byte, 0 | b'\t' | b'\n' | 0x0C | b'\r' | b' ')
}

fn is_sign(byte: u8) -> bool {
    b"()<>[]{}/%".contains(&byte)
}

impl<'a> Words<'a> {
    fn of(text: &'a [u8]) -> Self {
        Self { text, at: 0 }
    }

    /// Up to the next space or sign.
    fn plain(&mut self) -> &'a [u8] {
        let rest = &self.text[self.at..];
        let length = rest
            .iter()
            .position(|&byte| is_space(byte) || is_sign(byte))
            .unwrap_or(rest.len());
        self.at += length;
        &rest[..length]
    }

    fn skip_text(&mut self) {
        let mut open = 0;
        while let Some(&byte) = self.text.get(self.at) {
            self.at += 1;
            match byte {
                b'\\' => self.at += 1,
                b'(' => open += 1,
                b')' => open -= 1,
                _ => {}
            }
            if open == 0 {
                return;
            }
        }
    }

    /// Goes behind the end of a picture that stands between the commands. Its bytes can look like the end, so what
    /// follows has to look like commands.
    fn skip_picture(&mut self) {
        let mut at = self.at;
        while let Some(found) = self.text.get(at..).and_then(|rest| {
            rest.windows(3)
                .position(|three| is_space(three[0]) && &three[1..] == b"EI")
        }) {
            at += found + 3;
            let next = &self.text[at..self.text.len().min(at + 12)];
            let is_calm = |&byte: &u8| is_space(byte) && byte != 0 || byte.is_ascii_graphic();
            if next.first().is_none_or(|&byte| is_space(byte)) && next.iter().all(is_calm) {
                self.at = at;
                return;
            }
        }
        self.at = self.text.len();
    }
}

impl<'a> Iterator for Words<'a> {
    type Item = Word<'a>;

    fn next(&mut self) -> Option<Word<'a>> {
        loop {
            match *self.text.get(self.at)? {
                byte if is_space(byte) => self.at += 1,
                b'%' => {
                    let rest = &self.text[self.at..];
                    self.at += rest
                        .iter()
                        .position(|&byte| byte == b'\n' || byte == b'\r')
                        .unwrap_or(rest.len());
                }
                b'(' => self.skip_text(),
                b'/' => {
                    self.at += 1;
                    return Some(Word::Name(name_of(self.plain())));
                }
                byte if is_sign(byte) => self.at += 1,
                _ => {
                    let word = self.plain();
                    if word == b"ID" {
                        self.skip_picture();
                        continue;
                    }
                    let is_number =
                        |byte: &u8| byte.is_ascii_digit() || matches!(byte, b'+' | b'-' | b'.');
                    if word.iter().all(is_number) {
                        // Strange ones, such as `--5`, are 0 in most programs.
                        let number = std::str::from_utf8(word)
                            .ok()
                            .and_then(|one| one.parse().ok());
                        return Some(Word::Number(number.unwrap_or(0.0)));
                    }
                    return Some(Word::Command(word));
                }
            }
        }
    }
}

/// `#20` in a name is a space.
fn name_of(word: &[u8]) -> Vec<u8> {
    let mut name = Vec::with_capacity(word.len());
    let mut at = 0;
    while at < word.len() {
        let code = word
            .get(at + 1..at + 3)
            .filter(|_| word[at] == b'#')
            .and_then(|digits| u8::from_str_radix(std::str::from_utf8(digits).ok()?, 16).ok());
        name.push(code.unwrap_or(word[at]));
        at += if code.is_some() { 3 } else { 1 };
    }
    name
}

#[cfg(test)]
#[allow(clippy::unwrap_used)]
mod tests {
    use super::*;

    #[test]
    fn words_leave_out_texts_and_pictures() {
        let text = b"q 1 0 0 -.5 3 4 cm % 9 9\n(a \\) (b) 7 Do) Tj [(x) -3] TJ BI /W 2 ID \x01 EI\x00\xff 5 cm\nEI Q\n\
            /Im#201 Do<</A 1>>BDC";
        let words: Vec<Word<'_>> = Words::of(text).collect();
        let commands: Vec<&[u8]> = words
            .iter()
            .filter_map(|word| match word {
                Word::Command(command) => Some(*command),
                _ => None,
            })
            .collect();
        assert_eq!(
            commands,
            [
                b"q".as_slice(),
                b"cm",
                b"Tj",
                b"TJ",
                b"BI",
                b"Q",
                b"Do",
                b"BDC"
            ]
        );
        assert!(words.contains(&Word::Name(b"Im 1".to_vec())));
        assert!(words.contains(&Word::Number(-0.5)));
    }

    #[test]
    fn matrices_follow_each_other() {
        let small = Matrix([0.5, 0.0, 0.0, 0.5, 0.0, 0.0]);
        let moved = Matrix([1.0, 0.0, 0.0, 1.0, 10.0, 20.0]);
        assert_eq!(small.then(moved).apply(2.0, 2.0), (11.0, 21.0));
        assert_eq!(moved.then(small).apply(2.0, 2.0), (6.0, 11.0));
        let turned = Matrix([0.0, 100.0, -200.0, 0.0, 200.0, 0.0]);
        assert_eq!(
            turned.around([0.0, 0.0, 1.0, 1.0]),
            [0.0, 0.0, 200.0, 100.0]
        );
    }
}
