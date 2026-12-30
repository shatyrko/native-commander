//! Tables as plain text, with commas, semicolons or tabs between the cells.

use crate::page::{Page, Text};
use crate::sheet::without_edges;
use crate::{Document, Limits, Problem};

pub(crate) fn read(bytes: &[u8], limits: Limits) -> Result<Document, Problem> {
    let text = crate::letters_of(bytes);
    // The first line can say it, for Excel.
    let (separator, text) = match text.strip_prefix("sep=") {
        Some(rest) => {
            let (sign, rest) = rest.split_once('\n').unwrap_or((rest, ""));
            (sign.chars().next().unwrap_or(','), rest)
        }
        None => (separator_of(&text), text.as_str()),
    };
    let mut rows = Vec::new();
    let mut rest = text;
    while !rest.is_empty() && rows.len() < limits.rows {
        let (row, after) = next_row(rest, separator);
        rows.push(row.iter().map(|cell| Text::plain(cell.trim())).collect());
        rest = after;
    }
    let mut page = Page::default();
    page.table(without_edges(rows));
    if !rest.is_empty() {
        page.paragraph(&Text::plain("\u{2026}"));
    }
    Ok(Document {
        markdown: page.finish(),
        pictures: Vec::new(),
    })
}

/// The sign that stands equally often in the first lines.
fn separator_of(text: &str) -> char {
    let mut best = (',', 0);
    for sign in [',', ';', '\t', '|'] {
        let mut rest = text;
        let mut widths = Vec::new();
        while !rest.is_empty() && widths.len() < 10 {
            let (row, after) = next_row(rest, sign);
            if row.len() > 1 || !row[0].trim().is_empty() {
                widths.push(row.len());
            }
            rest = after;
        }
        let Some(first) = widths.first().copied().filter(|width| *width > 1) else {
            continue;
        };
        let same = widths.iter().filter(|width| **width == first).count();
        let score = same * 1000 / widths.len() * 100 + first.min(99);
        if score > best.1 {
            best = (sign, score);
        }
    }
    best.0
}

/// The cells of the first row, and what comes behind it. A cell in quotes can have line breaks.
fn next_row(text: &str, separator: char) -> (Vec<String>, &str) {
    let mut row = Vec::new();
    let mut cell = String::new();
    let mut is_quoted = false;
    let mut letters = text.char_indices().peekable();
    while let Some((at, letter)) = letters.next() {
        if is_quoted {
            if letter != '"' {
                cell.push(letter);
            } else if letters.next_if(|(_, next)| *next == '"').is_some() {
                cell.push('"');
            } else {
                is_quoted = false;
            }
        } else if letter == '"' && cell.trim().is_empty() {
            cell.clear();
            is_quoted = true;
        } else if letter == separator {
            row.push(std::mem::take(&mut cell));
        } else if letter == '\n' {
            row.push(cell);
            return (row, &text[at + 1..]);
        } else if letter != '\r' {
            cell.push(letter);
        }
    }
    row.push(cell);
    (row, "")
}

#[cfg(test)]
mod tests {
    use super::*;

    fn written(text: &str) -> String {
        read(text.as_bytes(), Limits::ALL).unwrap().markdown
    }

    #[test]
    fn the_sign_between_cells_is_found() {
        let table = "| a | b |\n| --- | --- |\n| 1,5 | x<br>y \"z\" |\n";
        assert_eq!(written("a;b\r\n1,5;\"x\ny \"\"z\"\"\"\r\n"), table);
        assert_eq!(written("a\tb\n1,5\t\"x\ny \"\"z\"\"\"\n\n"), table);
        assert_eq!(written("sep=|\na|b\n1,5|\"x\ny \"\"z\"\"\""), table);
        assert_eq!(written("a,b\n\"1,5\",\"x\ny \"\"z\"\"\""), table);
    }

    #[test]
    fn only_so_many_rows() {
        let limits = Limits {
            rows: 2,
            ..Limits::ALL
        };
        let read = read(b"a,b\n1,2\n3,4\n", limits).unwrap();
        assert_eq!(
            read.markdown,
            "| a | b |\n| --- | --- |\n| 1 | 2 |\n\n\u{2026}\n"
        );
    }
}
