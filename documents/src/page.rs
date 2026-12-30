//! Writes Markdown: every reader of a kind of document says what is on its page, and this knows the signs.

use std::fmt::Write;

/// How a part of a line looks.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub(crate) struct Style {
    pub bold: bool,
    pub italic: bool,
    pub struck: bool,
    pub code: bool,
    pub link: String,
}

/// The text of a paragraph, a cell or a heading.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub(crate) struct Text {
    runs: Vec<(Style, String)>,
}

/// Where a text is going to stand, which decides what would be taken for a sign there.
#[derive(Clone, Copy, PartialEq, Eq)]
enum Place {
    Paragraph,
    Heading,
    Cell,
}

/// Ends a line inside of a paragraph.
const BREAK: char = '\n';

impl Text {
    pub fn plain(text: &str) -> Self {
        let mut all = Self::default();
        all.push(&Style::default(), text);
        all
    }

    pub fn push(&mut self, style: &Style, text: &str) {
        if text.is_empty() {
            return;
        }
        match self.runs.last_mut() {
            Some((last, before)) if last == style => before.push_str(text),
            _ => self.runs.push((style.clone(), text.to_owned())),
        }
    }

    /// A text where every stretch of white space is one space, as in a page of the web.
    pub fn push_flowing(&mut self, style: &Style, text: &str) {
        let mut flowing = String::with_capacity(text.len());
        let mut after_space = self.ends_with_space();
        for letter in text.chars() {
            let is_space = letter.is_ascii_whitespace();
            if !is_space {
                flowing.push(letter);
            } else if !after_space {
                flowing.push(' ');
            }
            after_space = is_space;
        }
        self.push(style, &flowing);
    }

    pub fn ends_with_space(&self) -> bool {
        self.runs
            .last()
            .is_none_or(|(_, text)| text.ends_with([' ', BREAK]))
    }

    pub fn append(&mut self, other: &Self) {
        for (style, text) in &other.runs {
            self.push(style, text);
        }
    }

    pub fn is_empty(&self) -> bool {
        self.runs.iter().all(|(_, text)| text.trim().is_empty())
    }

    /// The same text without breaks.
    pub fn on_one_line(mut self) -> Self {
        for (_, text) in &mut self.runs {
            *text = text.replace([BREAK, '\u{b}'], " ");
        }
        self
    }

    /// Without the first bytes of its letters, and the spaces behind them.
    pub fn without_start(mut self, mut length: usize) -> Self {
        for (_, text) in &mut self.runs {
            let here = length.min(text.len());
            text.drain(..here);
            length -= here;
            if length == 0 {
                break;
            }
        }
        self
    }

    pub fn trim_end(&mut self) {
        while let Some((_, text)) = self.runs.last_mut() {
            text.truncate(text.trim_end().len());
            if !text.is_empty() {
                break;
            }
            self.runs.pop();
        }
    }

    /// Takes away the last letter.
    pub fn pop(&mut self) {
        if let Some((_, text)) = self.runs.last_mut() {
            text.pop();
        }
    }

    /// Only the letters.
    pub fn letters(&self) -> String {
        self.runs.iter().map(|(_, text)| text.as_str()).collect()
    }

    /// Whether every letter is written like code.
    pub fn is_code(&self) -> bool {
        !self.is_empty()
            && self
                .runs
                .iter()
                .all(|(style, text)| text.trim().is_empty() || style.code)
    }

    /// The first row of a table is bold already.
    pub fn without_bold(mut self) -> Self {
        for (style, _) in &mut self.runs {
            style.bold = false;
        }
        self
    }

    fn markdown(&self, place: Place) -> String {
        let mut out = String::new();
        let runs: Vec<_> = self
            .runs
            .iter()
            .filter(|(_, text)| !text.is_empty())
            .collect();
        let mut at = 0;
        while at < runs.len() {
            // A link can have words of several styles.
            let link = &runs[at].0.link;
            let end = at
                + runs[at..]
                    .iter()
                    .take_while(|run| run.0.link == *link)
                    .count();
            let mut inner = String::new();
            write_runs(&mut inner, &runs[at..end], place);
            if link.is_empty() || inner.trim().is_empty() {
                out.push_str(&inner);
            } else {
                let words = inner.trim();
                let start = &inner[..inner.len() - inner.trim_start().len()];
                let rest = &inner[inner.trim_end().len()..];
                let _ = write!(out, "{start}[{words}]({}){rest}", address(link));
            }
            at = end;
        }
        let out = out.trim_matches([' ', BREAK, '\t']);
        match place {
            Place::Cell => out.replace(BREAK, "<br>"),
            Place::Heading => out.replace(BREAK, " "),
            // Two spaces at the end of a line would not be seen by anybody.
            Place::Paragraph => guarded(&out.replace(BREAK, "\\\n")),
        }
    }
}

/// An address in which nothing ends the link too early.
fn address(link: &str) -> String {
    let link = link.trim().replace(['\n', '\r'], "");
    if link.contains([' ', '(', ')', '<', '>']) {
        format!("<{}>", link.replace('<', "%3C").replace('>', "%3E"))
    } else {
        link
    }
}

fn write_runs(out: &mut String, runs: &[&(Style, String)], place: Place) {
    /// The signs that are open just now, the last one innermost.
    fn close(out: &mut String, open: &mut Vec<&'static str>, wanted: &[&'static str]) {
        // Whatever is not wanted any more has to be closed, and all that was opened after it.
        let keep = open.iter().take_while(|sign| wanted.contains(sign)).count();
        if keep == open.len() {
            return;
        }
        // A sign must stand directly behind a letter, so the spaces go behind it.
        let end = out.trim_end_matches([' ', BREAK]).len();
        let space = out.split_off(end);
        while open.len() > keep {
            out.push_str(open.pop().expect("there are more than are kept"));
        }
        out.push_str(&space);
    }

    let mut open: Vec<&'static str> = Vec::new();
    for (style, text) in runs.iter().copied() {
        let mut wanted: Vec<&'static str> = Vec::new();
        // Headings are bold already.
        if style.bold && place != Place::Heading {
            wanted.push("**");
        }
        if style.italic {
            wanted.push("*");
        }
        if style.struck {
            wanted.push("~~");
        }
        if text.trim().is_empty() {
            // Nobody sees how a space looks.
            wanted.retain(|sign| open.contains(sign));
        }
        close(out, &mut open, &wanted);
        let letters = text.trim_start_matches([' ', BREAK]);
        out.push_str(&text[..text.len() - letters.len()]);
        if letters.is_empty() {
            continue;
        }
        for sign in wanted {
            if !open.contains(&sign) {
                out.push_str(sign);
                open.push(sign);
            }
        }
        if style.code {
            write_code(out, letters);
        } else {
            write_escaped(out, letters, place);
        }
    }
    close(out, &mut open, &[]);
}

fn write_code(out: &mut String, text: &str) {
    let letters = text.trim_end();
    let longest = letters
        .split(|letter| letter != '`')
        .map(str::len)
        .max()
        .unwrap_or(0);
    let sign = "`".repeat(longest + 1);
    let space = if letters.starts_with('`') || letters.ends_with('`') {
        " "
    } else {
        ""
    };
    let _ = write!(
        out,
        "{sign}{space}{}{space}{sign}{}",
        letters.replace(BREAK, " "),
        &text[letters.len()..]
    );
}

/// Signs that are meant as letters get a backslash, but only where they would be taken for signs.
fn write_escaped(out: &mut String, text: &str, place: Place) {
    let mut before = out.chars().last().unwrap_or(' ');
    for (at, letter) in text.char_indices() {
        let rest = &text[at + letter.len_utf8()..];
        let after = rest.chars().next().unwrap_or(' ');
        let is_sign = match letter {
            '\\' => after.is_ascii_punctuation(),
            '`' | '[' | ']' => true,
            '*' => !(before.is_whitespace() && after.is_whitespace()),
            '_' => !(before.is_alphanumeric() && after.is_alphanumeric()),
            '~' => after == '~' || before == '~',
            '<' => after.is_ascii_alphabetic() || after == '/' || after == '!',
            '&' => is_entity(rest),
            '|' => place == Place::Cell,
            _ => false,
        };
        if is_sign {
            out.push('\\');
        }
        out.push(letter);
        before = letter;
    }
}

/// Whether `amp;` and the like stand behind an `&`.
fn is_entity(rest: &str) -> bool {
    rest.split_once(';').is_some_and(|(name, _)| {
        !name.is_empty()
            && name.len() < 32
            && name
                .trim_start_matches('#')
                .bytes()
                .all(|byte| byte.is_ascii_alphanumeric())
    })
}

/// The beginning of each line: `1.`, `-`, `#`, `>` and the like would make something else of the paragraph.
fn guarded(text: &str) -> String {
    let mut out = String::with_capacity(text.len());
    for (number, line) in text.split(BREAK).enumerate() {
        if number > 0 {
            out.push(BREAK);
        }
        let line = line.trim_start();
        let digits = line.bytes().take_while(u8::is_ascii_digit).count();
        let rest = &line[digits..];
        let ends = |rest: &str| rest.is_empty() || rest.starts_with([' ', '\t']);
        if digits > 0 && digits < 10 && rest.starts_with(['.', ')']) && ends(&rest[1..]) {
            let _ = write!(out, "{}\\{rest}", &line[..digits]);
            continue;
        }
        let hashes = line.bytes().take_while(|byte| *byte == b'#').count();
        let is_sign = (1..=6).contains(&hashes) && ends(&line[hashes..])
            || line.starts_with(['-', '+']) && ends(&line[1..])
            || line.starts_with('>')
            || line.starts_with("---")
            || line.starts_with("===")
            || line.starts_with("~~~");
        if is_sign {
            out.push('\\');
        }
        out.push_str(line);
    }
    out
}

/// An item of a list: how deep it is, and its number if it has one.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub(crate) struct Item {
    pub depth: usize,
    pub number: Option<u64>,
}

/// A whole page of Markdown.
#[derive(Debug, Default)]
pub(crate) struct Page {
    out: String,
    /// If the last thing was an item of a list, another item belongs to the same list.
    item: Option<Item>,
    /// Where the last block of code has ended that another line can be added to.
    code_ends_at: Option<usize>,
    /// How many quotations were around the last thing.
    quotes_before: usize,
    /// How many quotations are around what comes now.
    pub quotes: usize,
}

/// Deeper lists cannot be read any more.
const DEEPEST: usize = 8;

impl Page {
    pub fn finish(mut self) -> String {
        let end = self.out.trim_end().len();
        self.out.truncate(end);
        if !self.out.is_empty() {
            self.out.push('\n');
        }
        self.out
    }

    pub fn len(&self) -> usize {
        self.out.len()
    }

    fn block(&mut self, text: &str, item: Option<Item>) {
        if !self.out.is_empty() {
            self.out.push('\n');
            let is_same_list = matches!((self.item, item), (Some(before), Some(now))
                if before.depth != now.depth || before.number.is_some() == now.number.is_some());
            if !is_same_list {
                let both = self.quotes.min(self.quotes_before);
                self.out.push_str(">".repeat(both).as_str());
                self.out.push('\n');
            }
        }
        self.quotes_before = self.quotes;
        self.item = item;
        let start = "> ".repeat(self.quotes);
        for (number, line) in text.lines().enumerate() {
            if number > 0 {
                self.out.push('\n');
            }
            let _ = write!(self.out, "{start}{line}");
        }
    }

    pub fn heading(&mut self, level: usize, text: &Text) {
        let words = text.markdown(Place::Heading);
        if !words.is_empty() {
            self.block(&format!("{} {words}", "#".repeat(level.clamp(1, 6))), None);
        }
    }

    pub fn paragraph(&mut self, text: &Text) {
        let words = text.markdown(Place::Paragraph);
        if !words.is_empty() {
            self.block(&words, None);
        }
    }

    pub fn item(&mut self, item: Item, text: &Text) {
        let words = text.markdown(Place::Paragraph);
        if words.is_empty() {
            return;
        }
        // Four spaces are enough for what is inside of an item with a number as well.
        let depth = item.depth.min(DEEPEST) * 4;
        let sign = item
            .number
            .map_or_else(|| "-".to_owned(), |number| format!("{number}."));
        let mut all = format!("{:depth$}{sign} ", "");
        let inner = " ".repeat(depth + sign.len() + 1);
        for (number, line) in words.lines().enumerate() {
            if number > 0 {
                let _ = write!(all, "\n{inner}");
            }
            all.push_str(line);
        }
        self.block(&all, Some(item));
    }

    pub fn code(&mut self, language: &str, text: &str) {
        let longest = text
            .lines()
            .map(|line| {
                line.trim_start()
                    .bytes()
                    .take_while(|byte| *byte == b'`')
                    .count()
            })
            .max()
            .unwrap_or(0);
        let fence = "`".repeat(3.max(longest + 1));
        self.block(
            &format!(
                "{fence}{language}\n{}\n{fence}",
                text.trim_end_matches('\n')
            ),
            None,
        );
    }

    /// One more line of code. Lines that come one after another are one block.
    pub fn code_line(&mut self, line: &str) {
        let line = line.trim_end_matches('\n');
        if self.code_ends_at == Some(self.out.len()) && !line.contains("```") {
            self.out.truncate(self.out.len() - "```".len());
            self.out.push_str(line);
            self.out.push_str("\n```");
        } else {
            self.code("", line);
        }
        self.code_ends_at = (!line.contains("```")).then_some(self.out.len());
    }

    /// Something that is Markdown already.
    pub fn markdown(&mut self, text: &str) {
        if !text.trim().is_empty() {
            self.block(text.trim_matches('\n'), None);
        }
    }

    pub fn rule(&mut self) {
        self.block("---", None);
    }

    /// A picture that is one of [`crate::Document::pictures`].
    pub fn picture(&mut self, name: &str, words: &str) {
        let words = words.replace(['[', ']', '\n'], " ");
        self.block(&format!("![{}]({})", words.trim(), address(name)), None);
    }

    /// The first row is the head. Rows may have different lengths.
    pub fn table(&mut self, rows: Vec<Vec<Text>>) {
        let width = rows.iter().map(Vec::len).max().unwrap_or(0);
        let mut rows = rows
            .into_iter()
            .filter(|row| !row.iter().all(Text::is_empty));
        let Some(head) = rows.next() else { return };
        // A table with one cell is a frame around a text.
        if width == 1 {
            for text in std::iter::once(head).chain(rows).flatten() {
                self.paragraph(&text);
            }
            return;
        }
        self.grid(head, rows);
    }

    /// The same, but also with one column, and with rows in which nothing is written.
    pub fn grid(&mut self, head: Vec<Text>, rows: impl IntoIterator<Item = Vec<Text>>) {
        let rows: Vec<Vec<Text>> = rows.into_iter().collect();
        let width = rows.iter().map(Vec::len).fold(head.len(), usize::max);
        let write_row = |all: &mut String, cells: Vec<Text>| {
            let mut cells = cells.into_iter();
            for _ in 0..width {
                let text = cells.next().unwrap_or_default().markdown(Place::Cell);
                let _ = write!(all, "| {text} ");
            }
            all.push_str("|\n");
        };
        let mut all = String::new();
        write_row(&mut all, head.into_iter().map(Text::without_bold).collect());
        let _ = writeln!(all, "{}|", "| --- ".repeat(width));
        for row in rows {
            write_row(&mut all, row);
        }
        self.block(all.trim_end(), None);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn bold() -> Style {
        Style {
            bold: true,
            ..Style::default()
        }
    }

    fn written(text: &Text) -> String {
        let mut page = Page::default();
        page.paragraph(text);
        page.finish()
    }

    #[test]
    fn signs_stand_at_the_letters() {
        let mut text = Text::plain("one");
        text.push(&bold(), " two ");
        text.push(
            &Style {
                italic: true,
                ..bold()
            },
            "three ",
        );
        text.push(&Style::default(), "four");
        assert_eq!(written(&text), "one **two *three*** four\n");
    }

    #[test]
    fn a_space_between_two_bold_words_changes_nothing() {
        let mut text = Text::default();
        text.push(&bold(), "one");
        text.push(&Style::default(), " ");
        text.push(&bold(), "two");
        // The space is not bold, but the words are.
        assert_eq!(written(&text), "**one** **two**\n");
    }

    #[test]
    fn letters_that_look_like_signs_stay_letters() {
        let all = |text: &str| written(&Text::plain(text));
        assert_eq!(all("2 * 3 = 6, a*b"), "2 * 3 = 6, a\\*b\n");
        assert_eq!(all("snake_case and _this"), "snake_case and \\_this\n");
        assert_eq!(all("# no heading"), "\\# no heading\n");
        assert_eq!(all("#tag"), "#tag\n");
        assert_eq!(all("1. no list\n- none"), "1\\. no list\\\n\\- none\n");
        assert_eq!(all("a < b, <b>"), "a < b, \\<b>\n");
        assert_eq!(all("R&D &amp;"), "R&D \\&amp;\n");
    }

    #[test]
    fn links_and_code() {
        let mut text = Text::plain("See ");
        let link = Style {
            link: "https://example.org/a b".into(),
            ..Style::default()
        };
        text.push(&link, "the ");
        text.push(&Style { bold: true, ..link }, "page");
        text.push(
            &Style {
                code: true,
                ..Style::default()
            },
            " a`b",
        );
        assert_eq!(
            written(&text),
            "See [the **page**](<https://example.org/a b>) ``a`b``\n"
        );
    }

    #[test]
    fn lists_tables_and_quotations() {
        let mut page = Page::default();
        page.heading(1, &Text::plain("Title"));
        page.item(
            Item {
                depth: 0,
                number: Some(1),
            },
            &Text::plain("one\nmore"),
        );
        page.item(
            Item {
                depth: 1,
                number: None,
            },
            &Text::plain("inside"),
        );
        page.paragraph(&Text::plain("after"));
        page.quotes = 1;
        page.paragraph(&Text::plain("said"));
        page.paragraph(&Text::plain("again"));
        page.quotes = 0;
        page.table(vec![
            vec![Text::plain("a"), Text::plain("b|c")],
            vec![Text::default(), Text::default()],
            vec![Text::plain("x\ny")],
        ]);
        assert_eq!(
            page.finish(),
            "# Title\n\n1. one\\\n   more\n    - inside\n\nafter\n\n> said\n>\n> again\n\n\
             | a | b\\|c |\n| --- | --- |\n| x<br>y |  |\n"
        );
    }
}
