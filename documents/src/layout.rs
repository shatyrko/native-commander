//! Printed pages, from a PDF or a scan, back to a text with headings, lists and tables. All that is known of such a
//! page is which letters stand where.

use std::borrow::Cow;

use crate::page::{Item, Page, Style, Text};

/// Some letters that stand beside each other and look the same. Lengths can be of any kind, such as points or
/// pixels, and start at the top left corner of the page.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Piece {
    /// The letters.
    pub text: String,
    /// The left edge.
    pub left: f32,
    /// The upper edge.
    pub top: f32,
    /// How wide it is.
    pub width: f32,
    /// How high it is.
    pub height: f32,
    /// The size of the font. If it is 0, the height is taken.
    pub size: f32,
    /// Whether the letters are bold.
    pub bold: bool,
    /// Whether the letters are slanted.
    pub italic: bool,
    /// Whether all letters are equally wide, as in code.
    pub code: bool,
    /// Whether it was recognized in a picture. Then its height depends on its letters: "one" is lower than "day".
    pub seen: bool,
    /// Where a click on it leads. Empty for most.
    pub link: String,
}

/// A printed page.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Sheet {
    /// Its height, which tells what stands at the top and at the bottom.
    pub height: f32,
    /// What is on it, in any order.
    pub pieces: Vec<Piece>,
}

impl Piece {
    fn right(&self) -> f32 {
        self.left + self.width
    }

    fn middle(&self) -> f32 {
        self.top + self.height / 2.0
    }

    fn size(&self) -> f32 {
        if self.size > 0.0 {
            self.size
        } else {
            self.height
        }
    }
}

/// Pieces at the same height, from left to right.
#[derive(Clone, Debug, Default)]
struct Line<'a> {
    pieces: Vec<&'a Piece>,
}

impl Line<'_> {
    fn left(&self) -> f32 {
        self.pieces.first().map_or(0.0, |piece| piece.left)
    }

    fn right(&self) -> f32 {
        self.pieces
            .iter()
            .map(|piece| piece.right())
            .fold(0.0, f32::max)
    }

    fn top(&self) -> f32 {
        self.pieces
            .iter()
            .map(|piece| piece.top)
            .fold(f32::MAX, f32::min)
    }

    fn bottom(&self) -> f32 {
        self.pieces
            .iter()
            .map(|piece| piece.top + piece.height)
            .fold(0.0, f32::max)
    }

    /// The size of most of its letters.
    fn size(&self) -> f32 {
        self.pieces
            .iter()
            .max_by_key(|piece| piece.text.trim().chars().count())
            .map_or(0.0, |piece| piece.size())
    }

    fn all(&self, is_so: impl Fn(&Piece) -> bool) -> bool {
        self.pieces
            .iter()
            .all(|piece| piece.text.trim().is_empty() || is_so(piece))
    }

    fn text(&self) -> Text {
        text_of(&self.pieces)
    }

    fn letters(&self) -> String {
        self.text().letters().trim().to_owned()
    }

    /// The empty stretches, with the ones up to the edges of the world.
    fn gaps(&self, least: f32) -> Vec<(f32, f32)> {
        let mut gaps = Vec::new();
        let mut from = f32::MIN;
        for piece in &self.pieces {
            if from == f32::MIN || piece.left - from >= least {
                gaps.push((from, piece.left));
            }
            from = from.max(piece.right());
        }
        gaps.push((from, f32::MAX));
        gaps
    }
}

fn text_of(pieces: &[&Piece]) -> Text {
    let mut text = Text::default();
    let mut end = f32::MAX;
    for piece in pieces {
        let style = Style {
            bold: piece.bold,
            italic: piece.italic,
            code: piece.code,
            link: piece.link.clone(),
            ..Style::default()
        };
        if piece.left - end > piece.size() * 0.12 && !text.ends_with_space() {
            text.push(&Style::default(), " ");
        }
        text.push(&style, &piece.text.replace(['\r', '\n', '\t'], " "));
        end = piece.right();
    }
    text
}

fn lines_of<'a>(pieces: impl Iterator<Item = &'a Piece>) -> Vec<Line<'a>> {
    let mut all: Vec<&Piece> = pieces
        .filter(|piece| !piece.text.trim().is_empty())
        .collect();
    all.sort_by(|one, other| one.middle().total_cmp(&other.middle()));
    let mut lines: Vec<(f32, f32, Line)> = Vec::new();
    for piece in all {
        let height = piece.height.max(0.1);
        match lines.last_mut() {
            Some((middle, before, line)) if piece.middle() - *middle < before.min(height) * 0.5 => {
                line.pieces.push(piece);
                // Small letters at the side must not pull the line away.
                if height > *before {
                    *before = height;
                    *middle = piece.middle();
                }
            }
            _ => lines.push((
                piece.middle(),
                height,
                Line {
                    pieces: vec![piece],
                },
            )),
        }
    }
    lines
        .into_iter()
        .map(|(_, _, mut line)| {
            line.pieces
                .sort_by(|one, other| one.left.total_cmp(&other.left));
            line
        })
        .collect()
}

/// A part of a page that is read from its top to its bottom.
enum Block<'a> {
    Lines(Vec<Line<'a>>),
    Table(Vec<Vec<Text>>),
}

/// The parts of the page in the order in which somebody reads them.
fn blocks_of<'a>(pieces: &[&'a Piece], depth: usize) -> Vec<Block<'a>> {
    let lines = lines_of(pieces.iter().copied());
    let mut blocks = Vec::new();
    let mut plain: Vec<Line> = Vec::new();
    let mut at = 0;
    while at < lines.len() {
        let (end, gutters) = common_gutters(&lines[at..]);
        let group = &lines[at..at + end];
        let columns = if gutters.is_empty() || depth > 3 {
            None
        } else {
            split(group, &gutters)
        };
        match columns {
            None => {
                plain.push(lines[at].clone());
                at += 1;
            }
            Some(columns) => {
                if !plain.is_empty() {
                    blocks.push(Block::Lines(std::mem::take(&mut plain)));
                }
                match columns {
                    Columns::Table(rows) => blocks.push(Block::Table(rows)),
                    Columns::Beside(columns) => {
                        for column in columns {
                            blocks.extend(blocks_of(&column, depth + 1));
                        }
                    }
                }
                at += end;
            }
        }
    }
    if !plain.is_empty() {
        blocks.push(Block::Lines(plain));
    }
    blocks
}

/// How many of the lines, from the first one, have the same empty stretches, and which ones these are.
fn common_gutters(lines: &[Line]) -> (usize, Vec<(f32, f32)>) {
    let is_inner = |gap: &&(f32, f32)| gap.0 > f32::MIN && gap.1 < f32::MAX;
    let least = lines[0].size() * 1.2;
    let mut common = lines[0].gaps(least);
    let mut end = 1;
    if !common.iter().any(|gap| is_inner(&gap)) {
        return (1, Vec::new());
    }
    for pair in lines.windows(2) {
        // A wide space ends whatever stands above it.
        if pair[1].top() - pair[0].bottom() > pair[0].size().max(pair[1].size()) * 2.5 {
            break;
        }
        let own = pair[1].gaps(least);
        let mut next = Vec::new();
        for one in &common {
            for other in &own {
                let gap = (one.0.max(other.0), one.1.min(other.1));
                if gap.1 - gap.0 >= least * 0.6 {
                    next.push(gap);
                }
            }
        }
        if !next.iter().any(|gap| is_inner(&gap)) {
            break;
        }
        common = next;
        end += 1;
    }
    let common = common.iter().filter(is_inner).copied().collect();
    (end, common)
}

enum Columns<'a> {
    Table(Vec<Vec<Text>>),
    Beside(Vec<Vec<&'a Piece>>),
}

fn split<'a>(lines: &[Line<'a>], gutters: &[(f32, f32)]) -> Option<Columns<'a>> {
    let column_of = |piece: &Piece| {
        gutters
            .iter()
            .filter(|gutter| piece.left + piece.width / 2.0 > gutter.1)
            .count()
    };
    let mut rows: Vec<Vec<Vec<&Piece>>> = Vec::new();
    for line in lines {
        let mut row = vec![Vec::new(); gutters.len() + 1];
        for piece in &line.pieces {
            row[column_of(piece)].push(*piece);
        }
        rows.push(row);
    }
    let filled = |row: &Vec<Vec<&Piece>>| row.iter().filter(|cell| !cell.is_empty()).count();
    let full = rows.iter().filter(|row| filled(row) > 1).count();
    if full < 2 {
        return None;
    }
    // Signs of a list stand apart from their items.
    let is_list = rows.iter().all(|row| {
        let first = text_of(&row[0]).letters();
        first.trim().is_empty() || sign_of(&(first.trim().to_owned() + " x")).is_some()
    });
    if is_list && gutters.len() == 1 {
        return None;
    }
    let (mut letters, mut cells) = (0, 0);
    for cell in rows.iter().flatten().filter(|cell| !cell.is_empty()) {
        letters += text_of(cell).letters().trim().chars().count();
        cells += 1;
    }
    // The lines of columns are long, the cells of tables are short.
    if letters / cells.max(1) >= 28 && gutters.len() < 3 {
        let mut columns: Vec<Vec<&Piece>> = vec![Vec::new(); gutters.len() + 1];
        for row in rows {
            for (column, cell) in columns.iter_mut().zip(row) {
                column.extend(cell);
            }
        }
        return Some(Columns::Beside(columns));
    }
    let mut distances: Vec<f32> = lines
        .windows(2)
        .map(|pair| pair[1].top() - pair[0].top())
        .collect();
    distances.sort_by(f32::total_cmp);
    let usual = distances[distances.len() / 2];
    let mut table: Vec<Vec<Text>> = Vec::new();
    for (number, row) in rows.iter().enumerate() {
        let is_near = number > 0 && lines[number].top() - lines[number - 1].top() < usual * 0.8;
        let texts: Vec<Text> = row.iter().map(|cell| text_of(cell)).collect();
        match table.last_mut() {
            // The second line of a cell.
            Some(before) if is_near && row[0].is_empty() => {
                for (cell, more) in before.iter_mut().zip(&texts) {
                    if !more.is_empty() {
                        cell.push(&Style::default(), " ");
                        cell.append(more);
                    }
                }
            }
            _ => table.push(texts),
        }
    }
    Some(Columns::Table(table))
}

/// The sign or the number in front of an item: its length in bytes with the space, and the number.
fn sign_of(line: &str) -> Option<(usize, Option<u64>)> {
    let first = line.chars().next()?;
    let behind = |length: usize| {
        let rest = &line[length..];
        let space = rest.len() - rest.trim_start().len();
        (space > 0 && space < rest.len()).then_some(length + space)
    };
    if "\u{2022}\u{2023}\u{25aa}\u{25ab}\u{25cf}\u{25cb}\u{25e6}\u{2043}\u{2219}\u{b7}\u{25a0}\u{25a1}\u{2013}\u{2014}-*\u{f0b7}\u{f0a7}"
        .contains(first)
    {
        return behind(first.len_utf8()).map(|end| (end, None));
    }
    let digits = line.bytes().take_while(u8::is_ascii_digit).count();
    if (1..=3).contains(&digits) && line[digits..].starts_with(['.', ')']) {
        return behind(digits + 1).map(|end| (end, line[..digits].parse().ok()));
    }
    None
}

/// Letters that end a sentence.
fn is_ended(text: &str) -> bool {
    text.trim_end_matches(['"', '\'', '\u{201d}', '\u{2019}', '\u{bb}', ')'])
        .ends_with(['.', '!', '?', ':', ';', '\u{2026}', '\u{3002}'])
}

fn starts_small(text: &str) -> bool {
    text.chars().next().is_some_and(char::is_lowercase)
}

/// Chinese and Japanese have no spaces between words.
fn is_without_spaces(letter: char) -> bool {
    matches!(letter, '\u{3000}'..='\u{30ff}' | '\u{3400}'..='\u{9fff}' | '\u{f900}'..='\u{faff}' | '\u{ff00}'..='\u{ffef}')
}

/// What is known of the whole document before it is written.
struct Measures {
    /// The size of most letters.
    body: f32,
    /// Sizes of headings, the largest first.
    headings: Vec<f32>,
    /// The usual distance from line to line, for a font of the size 1.
    distance: f32,
}

/// Two sizes that nobody would tell apart.
fn is_same(one: f32, other: f32) -> bool {
    (one - other).abs() < one.max(other) * 0.06
}

fn measure(pages: &[Vec<Block>]) -> Measures {
    let lines = || {
        pages.iter().flatten().filter_map(|block| match block {
            Block::Lines(lines) => Some(lines),
            Block::Table(_) => None,
        })
    };
    let mut sizes: Vec<(f32, usize)> = Vec::new();
    let mut distances = Vec::new();
    for group in lines() {
        for line in group {
            let (size, letters) = (line.size(), line.letters().chars().count());
            match sizes.iter_mut().find(|(own, _)| is_same(*own, size)) {
                Some((_, count)) => *count += letters,
                None => sizes.push((size, letters)),
            }
        }
        for pair in group.windows(2) {
            if is_same(pair[0].size(), pair[1].size()) {
                distances.push((pair[1].bottom() - pair[0].bottom()) / pair[1].size().max(0.1));
            }
        }
    }
    let body = sizes
        .iter()
        .max_by_key(|(_, count)| *count)
        .map_or(10.0, |(size, _)| *size);
    let mut headings: Vec<f32> = sizes
        .iter()
        .map(|(size, _)| *size)
        .filter(|size| *size > body * 1.13)
        .collect();
    headings.sort_by(|one, other| other.total_cmp(one));
    distances.sort_by(f32::total_cmp);
    // Most lines are inside of paragraphs, so a small one of the distances is the right one.
    let distance = distances
        .get(distances.len() / 3)
        .copied()
        .unwrap_or(1.3)
        .clamp(0.8, 2.5);
    Measures {
        body,
        headings,
        distance,
    }
}

/// What is being written just now.
enum Now {
    Nothing,
    Paragraph(Text),
    Item(Item, f32, Text),
    Heading(usize, f32, Text),
}

struct Writer {
    page: Page,
    now: Now,
    measures: Measures,
    /// Where the signs of the lists we are in stand.
    lists: Vec<f32>,
}

impl Writer {
    fn end(&mut self) {
        match std::mem::replace(&mut self.now, Now::Nothing) {
            Now::Nothing => {}
            Now::Paragraph(text) => self.page.paragraph(&text),
            Now::Item(item, _, text) => self.page.item(item, &text),
            Now::Heading(level, _, text) => self.page.heading(level, &text),
        }
    }

    fn lines(&mut self, lines: &[Line]) {
        let left = lines.iter().map(Line::left).fold(f32::MAX, f32::min);
        let right = lines.iter().map(Line::right).fold(0.0, f32::max);
        for (number, line) in lines.iter().enumerate() {
            let before = number.checked_sub(1).map(|before| &lines[before]);
            let after = lines.get(number + 1);
            self.line(line, before, after, (left, right));
        }
    }

    fn line(
        &mut self,
        line: &Line,
        before: Option<&Line>,
        after: Option<&Line>,
        (left, right): (f32, f32),
    ) {
        let letters = line.letters();
        let size = line.size();
        let measures = &self.measures;
        if line.all(|piece| piece.code) {
            let letters = line.text().letters();
            let letters = letters.trim_end();
            self.end();
            // Some files have spaces at the beginning, in others the line begins farther to the right.
            let depth = ((line.left() - left) / (size * 0.6))
                .round()
                .clamp(0.0, 80.0);
            self.page
                .code_line(&format!("{:1$}{letters}", "", depth as usize));
            return;
        }
        let is_far = before.is_none_or(|before| {
            line.bottom() - before.bottom() > measures.distance * size.max(before.size()) * 1.3
        });
        // A heading: larger than the rest, or bold and alone.
        let by_size = measures
            .headings
            .iter()
            .position(|own| is_same(*own, size))
            .filter(|_| letters.chars().any(char::is_alphanumeric));
        let is_bold = |line: &Line| line.all(|piece| piece.bold);
        let stands_alone = is_bold(line)
            && size > measures.body * 0.95
            && letters.chars().count() < 90
            && !letters.ends_with(['.', ',', ';'])
            && letters.chars().any(char::is_alphabetic)
            && before.is_none_or(|before| is_far || !is_bold(before))
            && after.is_none_or(|after| !is_bold(after) || !is_same(after.size(), size));
        let level = by_size.or(stands_alone.then_some(measures.headings.len()));
        if let Some(level) = level {
            let level = (level + 1).min(6);
            let text = line.text().without_bold();
            match &mut self.now {
                Now::Heading(own, own_size, all)
                    if *own == level && !is_far && is_same(*own_size, size) =>
                {
                    join(all, &text);
                }
                _ => {
                    self.end();
                    self.lists.clear();
                    self.now = Now::Heading(level, size, text);
                }
            }
            return;
        }
        if let Some((sign, number)) = sign_of(&letters) {
            // "2026. It was" in the middle of a paragraph is no item.
            let is_inside = matches!(&self.now, Now::Paragraph(text) if !is_far && number.is_some() && !is_ended(&text.letters()));
            if !is_inside {
                self.end();
                let place = line.left();
                while self
                    .lists
                    .last()
                    .is_some_and(|last| place < last - size * 0.5)
                {
                    self.lists.pop();
                }
                if self
                    .lists
                    .last()
                    .is_none_or(|last| place > last + size * 0.5)
                {
                    self.lists.push(place);
                }
                let depth = self.lists.len() - 1;
                let text = line.text().without_start(sign);
                self.now = Now::Item(Item { depth, number }, place, text);
                return;
            }
        }
        let text = line.text();
        let is_same_size = before.is_none_or(|before| is_same(before.size(), size));
        let is_indented = line.left() > left + size * 0.8;
        match &mut self.now {
            Now::Paragraph(all) => {
                let own = all.letters();
                let goes_on = match before {
                    // The page or the column before has ended in the middle of a sentence.
                    None => !is_ended(&own) && starts_small(&letters),
                    Some(before) => {
                        let is_short = before.right() < right - (right - left) * 0.2;
                        let starts_new = is_indented && before.left() < left + size * 0.4
                            || is_short && is_ended(&own) && !starts_small(&letters);
                        !is_far && is_same_size && !starts_new
                    }
                };
                if goes_on {
                    join(all, &text);
                    return;
                }
            }
            Now::Item(_, place, all) => {
                let goes_on = match before {
                    None => !is_ended(&all.letters()) && starts_small(&letters),
                    Some(_) => !is_far && line.left() > *place + size * 0.4,
                };
                if goes_on {
                    join(all, &text);
                    return;
                }
            }
            Now::Nothing | Now::Heading(..) => {}
        }
        self.end();
        self.lists.clear();
        self.now = Now::Paragraph(text);
    }
}

/// Adds the next line, and makes one word of two halves.
fn join(all: &mut Text, next: &Text) {
    let (before, after) = (all.letters(), next.letters());
    let before = before.trim_end();
    let after = after.trim_start();
    let last = before.chars().last().unwrap_or(' ');
    let first = after.chars().next().unwrap_or(' ');
    let is_half = matches!(last, '-' | '\u{ad}' | '\u{2010}')
        && before.chars().rev().nth(1).is_some_and(char::is_alphabetic)
        && first.is_lowercase();
    all.trim_end();
    if is_half {
        all.pop();
    } else if !(is_without_spaces(last) && is_without_spaces(first)) {
        all.push(&Style::default(), " ");
    }
    all.append(next);
}

/// Lines at the top and at the bottom that come again on other pages, and the numbers of the pages.
fn without_edges(pages: &[Sheet]) -> Vec<Vec<&Piece>> {
    let is_at_edge = |page: &Sheet, line: &Line| {
        let height = if page.height > 0.0 {
            page.height
        } else {
            page.pieces
                .iter()
                .map(|piece| piece.top + piece.height)
                .fold(0.0, f32::max)
        };
        line.bottom() < height * 0.15 || line.top() > height * 0.87
    };
    let key = |line: &Line| {
        line.letters()
            .chars()
            .map(|letter| if letter.is_ascii_digit() { '#' } else { letter })
            .collect::<String>()
            .replace("##", "#")
            .replace("##", "#")
    };
    let mut counts: std::collections::HashMap<String, usize> = std::collections::HashMap::new();
    for page in pages {
        for line in lines_of(page.pieces.iter())
            .iter()
            .filter(|line| is_at_edge(page, line))
        {
            *counts.entry(key(line)).or_default() += 1;
        }
    }
    pages
        .iter()
        .map(|page| {
            lines_of(page.pieces.iter())
                .into_iter()
                .filter(|line| {
                    if !is_at_edge(page, line) {
                        return true;
                    }
                    let key = key(line);
                    let is_number =
                        key.trim_matches([' ', '-', '\u{2013}', '\u{2014}', '|']) == "#";
                    let comes_again = counts.get(&key).is_some_and(|count| *count >= 3);
                    !(comes_again || is_number && pages.len() > 1)
                })
                .flat_map(|line| line.pieces)
                .collect()
        })
        .collect()
}

/// Two lines in the same print can differ so much in their heights, by the letters that are in them.
const SEEN_ALIKE: f32 = 1.35;
/// A line such as "as ever" is only half as high as one with all kinds of letters.
const SEEN_LOW: f32 = 0.5;

/// Gives a size to what was recognized in pictures. What is about as high as most of the text has the same size as
/// that, and the lines of a heading have the same size as each other. The middle of a line depends the least on its
/// letters, so it stays where it is.
fn with_sizes(pages: &[Sheet]) -> Cow<'_, [Sheet]> {
    let needs_size = |piece: &&Piece| piece.seen && piece.size <= 0.0 && piece.height > 0.0;
    let mut heights: Vec<(f32, usize)> = pages
        .iter()
        .flat_map(|page| &page.pieces)
        .filter(needs_size)
        .map(|piece| (piece.height, piece.text.chars().count()))
        .collect();
    if heights.is_empty() {
        return Cow::Borrowed(pages);
    }
    heights.sort_by(|one, other| other.0.total_cmp(&one.0));
    let half = heights.iter().map(|(_, letters)| letters).sum::<usize>() / 2;
    let mut letters = 0;
    let usual = heights.iter().find(|(_, own)| {
        letters += own;
        letters > half
    });
    let usual = usual.map_or(heights[0].0, |(height, _)| *height);
    // From the largest to the smallest: the height, and the size that it stands for.
    let mut sizes: Vec<(f32, f32)> = Vec::new();
    for (height, _) in heights {
        let size = match sizes.last() {
            _ if height < usual * SEEN_ALIKE && height > usual * SEEN_LOW => usual,
            Some((_, size)) if *size != usual && height > size / SEEN_ALIKE => *size,
            _ => height,
        };
        sizes.push((height, size));
    }
    let mut pages = pages.to_vec();
    for piece in pages.iter_mut().flat_map(|page| &mut page.pieces) {
        if needs_size(&&*piece) {
            let place = sizes.partition_point(|(height, _)| *height > piece.height);
            let size = sizes.get(place).map_or(piece.height, |(_, size)| *size);
            piece.top = piece.middle() - size / 2.0;
            (piece.size, piece.height) = (size, size);
        }
    }
    Cow::Owned(pages)
}

/// Writes printed pages as Markdown: paragraphs that go over several lines, columns and pages come together again.
#[must_use]
pub fn markdown_of_pages(pages: &[Sheet]) -> String {
    let pages = with_sizes(pages);
    let pages: Vec<Vec<Block>> = without_edges(&pages)
        .iter()
        .map(|pieces| blocks_of(pieces, 0))
        .collect();
    let mut writer = Writer {
        measures: measure(&pages),
        page: Page::default(),
        now: Now::Nothing,
        lists: Vec::new(),
    };
    for block in pages.into_iter().flatten() {
        match block {
            Block::Lines(lines) => writer.lines(&lines),
            Block::Table(rows) => {
                writer.end();
                writer.page.table(rows);
            }
        }
    }
    writer.end();
    writer.page.finish()
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A line of letters of the given size. Each letter is half as wide as it is high.
    fn piece(left: f32, top: f32, size: f32, text: &str) -> Piece {
        Piece {
            text: text.to_owned(),
            left,
            top,
            width: size * 0.5 * text.chars().count() as f32,
            height: size,
            ..Piece::default()
        }
    }

    fn page(pieces: Vec<Piece>) -> Sheet {
        Sheet {
            height: 800.0,
            pieces,
        }
    }

    #[test]
    fn recognized_lines_are_as_high_as_their_letters() {
        // Where a line stands, the size of its font, and its letters. Its box goes only around these.
        let seen = |(bottom, size, text): (f32, f32, &str)| {
            let is_high = text.contains(|letter| "bdfhkltAEHNOT".contains(letter));
            let above = if is_high { 0.73 } else { 0.52 };
            let is_low = text.contains(['g', 'p', 'y', 'j', ',']);
            let below = if is_low { 0.21 } else { 0.0 };
            Piece {
                seen: true,
                top: bottom - above * size,
                height: (above + below) * size,
                ..piece(60.0, 0.0, size, text)
            }
        };
        let lines = [
            (60.0, 26.0, "The Harbour"),
            (90.0, 26.0, "of our town by the sea"),
            (130.0, 13.0, "Every ship that comes by here"),
            (148.0, 13.0, "has to tell its name and the"),
            (166.0, 13.0, "name of its harbour. No one"),
            (184.0, 13.0, "may stay longer than a day."),
            (222.0, 13.0, "Only gulls do as they like,"),
            (240.0, 13.0, "as ever."),
        ];
        let expected = "# The Harbour of our town by the sea\n\nEvery ship that comes by here has to tell its name and the \
            name of its harbour. No one may stay longer than a day.\n\nOnly gulls do as they like, as ever.\n";
        let pages = [page(lines.map(seen).to_vec())];
        assert_eq!(markdown_of_pages(&pages), expected);
        // Two lines are not much to learn from.
        let two = [
            (200.0, 60.0, "The harbour is open today"),
            (300.0, 60.0, "and closed tomorrow"),
        ];
        let pages = [page(two.map(seen).to_vec())];
        let expected = "The harbour is open today and closed tomorrow\n";
        assert_eq!(markdown_of_pages(&pages), expected);
        // Sizes that are no numbers, and nothing at all.
        let odd = [
            (0.0, f32::NAN, "a"),
            (0.0, 0.0, "b"),
            (9.0, f32::INFINITY, "c"),
        ];
        let _ = markdown_of_pages(&[page(odd.map(seen).to_vec())]);
    }

    #[test]
    fn headings_paragraphs_and_words_in_two_halves() {
        let pages = [
            page(vec![
                piece(50.0, 100.0, 24.0, "The harbour"),
                piece(
                    50.0,
                    140.0,
                    10.0,
                    "The first line of the text is long enough to be exam-",
                ),
                piece(
                    50.0,
                    152.0,
                    10.0,
                    "ined and it goes on in the second line. And here is",
                ),
                piece(50.0, 164.0, 10.0, "the end."),
                piece(
                    50.0,
                    190.0,
                    10.0,
                    "Another paragraph that goes on at the next page with",
                ),
            ]),
            page(vec![
                piece(50.0, 100.0, 10.0, "a small letter."),
                piece(50.0, 130.0, 16.0, "Boats"),
                piece(50.0, 152.0, 10.0, "Text."),
            ]),
        ];
        assert_eq!(
            markdown_of_pages(&pages),
            "# The harbour\n\nThe first line of the text is long enough to be examined and it goes on in the \
             second line. And here is the end.\n\nAnother paragraph that goes on at the next page with a small \
             letter.\n\n## Boats\n\nText.\n"
        );
    }

    #[test]
    fn two_columns_are_read_one_after_the_other() {
        let mut pieces = vec![piece(
            50.0,
            90.0,
            20.0,
            "A title over both of the columns of the page",
        )];
        for line in 0..4 {
            let top = 130.0 + 12.0 * line as f32;
            pieces.push(piece(
                50.0,
                top,
                10.0,
                &format!("left {line} with many words in one long line"),
            ));
            pieces.push(piece(
                320.0,
                top + 1.0,
                10.0,
                &format!("right {line} with many words in one long line"),
            ));
        }
        let text = markdown_of_pages(&[page(pieces)]);
        let words = |side: &'static str| {
            (0..4).map(move |line| format!("{side} {line} with many words in one long line"))
        };
        let expected: Vec<String> = words("left").chain(words("right")).collect();
        assert_eq!(
            text,
            format!(
                "# A title over both of the columns of the page\n\n{}\n",
                expected.join(" ")
            )
        );
    }

    #[test]
    fn short_cells_beside_each_other_are_a_table() {
        let mut pieces = vec![piece(
            50.0,
            90.0,
            10.0,
            "Before the table there is a sentence.",
        )];
        for (row, cells) in [
            ["Name", "Size", "Date"],
            ["film", "2 GB", "Monday"],
            ["poster", "", "Friday"],
        ]
        .iter()
        .enumerate()
        {
            for (column, text) in cells
                .iter()
                .enumerate()
                .filter(|(_, text)| !text.is_empty())
            {
                pieces.push(piece(
                    50.0 + 100.0 * column as f32,
                    130.0 + 16.0 * row as f32,
                    10.0,
                    text,
                ));
            }
        }
        pieces.push(piece(50.0, 220.0, 10.0, "After it, too."));
        assert_eq!(
            markdown_of_pages(&[page(pieces)]),
            "Before the table there is a sentence.\n\n| Name | Size | Date |\n| --- | --- | --- |\n\
             | film | 2 GB | Monday |\n| poster |  | Friday |\n\nAfter it, too.\n"
        );
    }

    #[test]
    fn lists_with_signs_and_numbers() {
        let pieces = vec![
            piece(50.0, 100.0, 10.0, "\u{2022} one that is"),
            piece(60.0, 112.0, 10.0, "longer"),
            piece(70.0, 124.0, 10.0, "\u{2013} inside"),
            piece(50.0, 136.0, 10.0, "\u{2022} two"),
            piece(50.0, 160.0, 10.0, "1. first"),
            piece(50.0, 172.0, 10.0, "2. second"),
            piece(50.0, 200.0, 10.0, "It was in"),
            piece(50.0, 212.0, 10.0, "26. December."),
        ];
        assert_eq!(
            markdown_of_pages(&[page(pieces)]),
            "- one that is longer\n    - inside\n- two\n\n1. first\n2. second\n\nIt was in 26. December.\n"
        );
    }

    #[test]
    fn what_is_on_every_page_is_left_out() {
        let pages: Vec<Sheet> = (1..=4)
            .map(|number| {
                page(vec![
                    piece(50.0, 20.0, 8.0, "The Harbour News"),
                    piece(50.0, 200.0, 10.0, &format!("Text of page {number}.")),
                    piece(300.0, 780.0, 8.0, &format!("{number}")),
                ])
            })
            .collect();
        assert_eq!(
            markdown_of_pages(&pages),
            "Text of page 1.\n\nText of page 2.\n\nText of page 3.\n\nText of page 4.\n"
        );
    }

    #[test]
    fn code_and_bold_lines() {
        let code = |left, top, text| Piece {
            code: true,
            ..piece(left, top, 10.0, text)
        };
        let bold = |left, top, text| Piece {
            bold: true,
            ..piece(left, top, 10.0, text)
        };
        let pieces = vec![
            bold(50.0, 100.0, "Usage"),
            piece(50.0, 112.0, 10.0, "Run this:"),
            code(50.0, 130.0, "if a {"),
            code(62.0, 142.0, "b"),
            code(50.0, 154.0, "}"),
            bold(50.0, 180.0, "Note"),
            piece(75.0, 180.0, 10.0, "that it ends."),
        ];
        assert_eq!(
            markdown_of_pages(&[page(pieces)]),
            "# Usage\n\nRun this:\n\n```\nif a {\n  b\n}\n```\n\n**Note** that it ends.\n"
        );
    }
}
