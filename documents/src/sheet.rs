//! Tables of Excel (`.xlsx`).

use crate::package::{Package, Relations};
use crate::page::{Page, Text};
use crate::tree::Node;
use crate::{Document, Limits, Problem};

/// How a number is shown.
#[derive(Clone, Debug, PartialEq, Eq)]
enum Format {
    General,
    /// Digits behind the comma, and whether it is a share of a hundred.
    Fixed {
        digits: usize,
        is_share: bool,
    },
    Date,
    Time,
    DateTime,
}

/// More columns than this are empty ones that have a color.
const WIDEST: usize = 256;

pub(crate) fn read(package: &mut Package, limits: Limits) -> Result<Document, Problem> {
    let main = Relations::of(package, "")?
        .of_kind("officeDocument")
        .unwrap_or("xl/workbook.xml")
        .to_owned();
    let book = package.tree(&main)?.ok_or(Problem::Broken)?;
    let book = book.child("workbook").ok_or(Problem::Broken)?;
    let relations = Relations::of(package, &main)?;
    let words = match relations.of_kind("sharedStrings") {
        Some(name) => shared_words(package.tree(name)?.as_ref()),
        None => Vec::new(),
    };
    let formats = match relations.of_kind("styles") {
        Some(name) => formats(package.tree(name)?.as_ref()),
        None => Vec::new(),
    };
    let starts_in_1904 = book
        .child("workbookPr")
        .and_then(|node| node.attribute("date1904"))
        .is_some_and(|value| matches!(value, "1" | "true"));
    let sheets: Vec<&Node> = book
        .child("sheets")
        .into_iter()
        .flat_map(Node::nodes)
        .filter(|sheet| {
            sheet
                .attribute("state")
                .is_none_or(|state| state == "visible")
        })
        .collect();
    let mut page = Page::default();
    for sheet in &sheets {
        let Some(part) = sheet.attribute("id").and_then(|id| relations.target(id)) else {
            continue;
        };
        // Sheets with only a chart are of another kind.
        let Some(tree) = package.tree(part)? else {
            continue;
        };
        let Some(data) = tree.find(&["worksheet", "sheetData"]) else {
            continue;
        };
        let reader = Cells {
            words: &words,
            formats: &formats,
            starts_in_1904,
        };
        let (rows, is_all) = reader.rows(data, limits.rows);
        let rows = without_edges(rows);
        if sheets.len() > 1 {
            page.heading(2, &Text::plain(sheet.attribute("name").unwrap_or("")));
        }
        page.table(rows);
        if !is_all {
            page.paragraph(&Text::plain("\u{2026}"));
        }
        if page.len() > limits.text {
            break;
        }
    }
    Ok(Document {
        markdown: page.finish(),
        pictures: Vec::new(),
    })
}

/// Rows and columns with nothing in them, at all four sides, are only paper.
pub(crate) fn without_edges(mut rows: Vec<Vec<Text>>) -> Vec<Vec<Text>> {
    while rows
        .last()
        .is_some_and(|row| row.iter().all(Text::is_empty))
    {
        rows.pop();
    }
    let first = rows
        .iter()
        .take_while(|row| row.iter().all(Text::is_empty))
        .count();
    rows.drain(..first);
    let left = rows
        .iter()
        .filter_map(|row| row.iter().position(|text| !text.is_empty()))
        .min()
        .unwrap_or(0);
    for row in &mut rows {
        let end = row
            .iter()
            .rposition(|text| !text.is_empty())
            .map_or(0, |last| last + 1);
        row.truncate(end);
        row.drain(..left.min(end));
    }
    rows
}

fn shared_words(tree: Option<&Node>) -> Vec<String> {
    let Some(all) = tree.and_then(|tree| tree.child("sst")) else {
        return Vec::new();
    };
    all.nodes().map(words_of).collect()
}

/// The letters of a cell with styles in it, without the help for reading Japanese signs.
fn words_of(node: &Node) -> String {
    let mut all = String::new();
    for part in node.nodes() {
        match part.name.as_str() {
            "t" => all.push_str(&part.text()),
            "r" => all.push_str(&words_of(part)),
            _ => {}
        }
    }
    all
}

fn formats(tree: Option<&Node>) -> Vec<Format> {
    let Some(all) = tree.and_then(|tree| tree.child("styleSheet")) else {
        return Vec::new();
    };
    let own = |id: u32| {
        all.child("numFmts")?
            .nodes()
            .find(|node| node.attribute("numFmtId").and_then(|own| own.parse().ok()) == Some(id))?
            .attribute("formatCode")
    };
    let Some(looks) = all.child("cellXfs") else {
        return Vec::new();
    };
    looks
        .nodes()
        .map(|look| {
            let id = look
                .attribute("numFmtId")
                .and_then(|id| id.parse::<u32>().ok())
                .unwrap_or(0);
            match (own(id), id) {
                (Some(code), _) => format_of(code),
                (None, 1 | 3) => Format::Fixed {
                    digits: 0,
                    is_share: false,
                },
                (None, 2 | 4) => Format::Fixed {
                    digits: 2,
                    is_share: false,
                },
                (None, 9) => Format::Fixed {
                    digits: 0,
                    is_share: true,
                },
                (None, 10) => Format::Fixed {
                    digits: 2,
                    is_share: true,
                },
                (None, 14..=17 | 27..=31 | 50..=58) => Format::Date,
                (None, 18..=21 | 45..=47) => Format::Time,
                (None, 22) => Format::DateTime,
                (None, 37 | 38) => Format::Fixed {
                    digits: 0,
                    is_share: false,
                },
                (None, 39 | 40 | 43 | 44) => Format::Fixed {
                    digits: 2,
                    is_share: false,
                },
                _ => Format::General,
            }
        })
        .collect()
}

/// What a code such as `dd.mm.yyyy` or `# ##0.00 "€"` says about the number.
fn format_of(code: &str) -> Format {
    // Only the part for numbers above zero, without words, colors and spaces of a certain width.
    let mut signs = String::new();
    let mut letters = code.chars();
    while let Some(letter) = letters.next() {
        match letter {
            ';' => break,
            '"' => {
                let _ = letters.by_ref().find(|letter| *letter == '"');
            }
            '[' => {
                let inner: String = letters
                    .by_ref()
                    .take_while(|letter| *letter != ']')
                    .collect();
                // Hours that may be more than a day.
                if matches!(
                    inner.to_ascii_lowercase().as_str(),
                    "h" | "hh" | "m" | "mm" | "s" | "ss"
                ) {
                    signs.push_str(&inner);
                }
            }
            '\\' | '_' | '*' => {
                letters.next();
            }
            _ => signs.push(letter.to_ascii_lowercase()),
        }
    }
    if signs.contains("general") || signs.contains('@') {
        return Format::General;
    }
    let has_date = signs.contains(['y', 'd']);
    let has_time = signs.contains(['h', 's']);
    match (has_date, has_time) {
        (true, true) => return Format::DateTime,
        (true, false) => return Format::Date,
        (false, true) => return Format::Time,
        // Only months.
        (false, false) if signs.contains('m') => return Format::Date,
        _ => {}
    }
    if signs.contains('e') || !signs.contains(['0', '#']) {
        return Format::General;
    }
    let digits = signs.split_once('.').map_or(0, |(_, rest)| {
        rest.chars()
            .take_while(|letter| matches!(letter, '0' | '#' | '?'))
            .count()
    });
    Format::Fixed {
        digits,
        is_share: signs.contains('%'),
    }
}

struct Cells<'a> {
    words: &'a [String],
    formats: &'a [Format],
    starts_in_1904: bool,
}

impl Cells<'_> {
    /// All rows up to a limit, and whether these are all.
    fn rows(&self, data: &Node, most: usize) -> (Vec<Vec<Text>>, bool) {
        let mut rows: Vec<Vec<Text>> = Vec::new();
        for row in data.nodes().filter(|node| node.name == "row") {
            if rows.len() >= most {
                return (rows, false);
            }
            let number = row
                .attribute("r")
                .and_then(|number| number.parse::<usize>().ok());
            // An empty row between two tables stays. A million of them does not.
            if number.is_some_and(|number| number > rows.len() + 1) && !rows.is_empty() {
                rows.push(Vec::new());
            }
            let mut cells: Vec<Text> = Vec::new();
            for cell in row.nodes().filter(|node| node.name == "c") {
                let column = cell
                    .attribute("r")
                    .and_then(column_of)
                    .unwrap_or(cells.len());
                if column >= WIDEST {
                    break;
                }
                let words = self.value(cell);
                if words.is_empty() {
                    continue;
                }
                if cells.len() <= column {
                    cells.resize(column + 1, Text::default());
                }
                cells[column] = Text::plain(&words);
            }
            rows.push(cells);
        }
        (rows, true)
    }

    fn value(&self, cell: &Node) -> String {
        let value = cell.child("v").map(Node::text).unwrap_or_default();
        match cell.attribute("t").unwrap_or("n") {
            "s" => value
                .trim()
                .parse::<usize>()
                .ok()
                .and_then(|number| self.words.get(number))
                .cloned()
                .unwrap_or_default(),
            "inlineStr" => cell.child("is").map(words_of).unwrap_or_default(),
            "b" => if value.trim() == "1" { "TRUE" } else { "FALSE" }.to_owned(),
            "str" | "e" => value,
            "d" => value.trim_end_matches("T00:00:00").replace('T', " "),
            _ => {
                let Ok(number) = value.trim().parse::<f64>() else {
                    return value;
                };
                let format = cell
                    .attribute("s")
                    .and_then(|look| self.formats.get(look.parse::<usize>().ok()?))
                    .unwrap_or(&Format::General);
                self.number(number, format)
            }
        }
    }

    fn number(&self, number: f64, format: &Format) -> String {
        match format {
            Format::General => general(number),
            Format::Fixed {
                digits,
                is_share: false,
            } => format!("{number:.digits$}"),
            Format::Fixed {
                digits,
                is_share: true,
            } => format!("{:.digits$}%", number * 100.0),
            Format::Time => time_of(number),
            Format::Date | Format::DateTime => {
                let Some(date) = self.date_of(number) else {
                    return general(number);
                };
                if *format == Format::Date {
                    date
                } else {
                    format!("{date} {}", time_of(number.fract()))
                }
            }
        }
    }

    /// Excel counts the days, beginning with 1900 or 1904.
    fn date_of(&self, number: f64) -> Option<String> {
        if !(0.0..3_000_000.0).contains(&number) {
            return None;
        }
        let mut day = number.floor() as i64;
        if self.starts_in_1904 {
            day += 1462;
        }
        // Excel thinks that there was a 29 February 1900.
        if day < 60 {
            day += 1;
        }
        // From 30 December 1899 to 1 March of the year 0.
        Some(date(day + 693_899))
    }
}

/// A date from the days since 1 March of the year 0, by the well-known way of Howard Hinnant.
fn date(days: i64) -> String {
    let era = days.div_euclid(146_097);
    let day_of_era = days.rem_euclid(146_097);
    let year_of_era =
        (day_of_era - day_of_era / 1_460 + day_of_era / 36_524 - day_of_era / 146_096) / 365;
    let day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    let shifted = (5 * day_of_year + 2) / 153;
    let day = day_of_year - (153 * shifted + 2) / 5 + 1;
    let month = if shifted < 10 {
        shifted + 3
    } else {
        shifted - 9
    };
    let year = year_of_era + era * 400 + i64::from(month <= 2);
    format!("{year:04}-{month:02}-{day:02}")
}

/// Hours and minutes of a part of a day. Seconds only if there are any.
fn time_of(number: f64) -> String {
    let seconds = (number * 86_400.0).round() as i64;
    let (hours, minutes, seconds) = (seconds / 3600, seconds / 60 % 60, seconds % 60);
    if seconds == 0 {
        format!("{hours:02}:{minutes:02}")
    } else {
        format!("{hours:02}:{minutes:02}:{seconds:02}")
    }
}

/// A number as Excel shows it without a format: not more than eleven digits, and no zeros at the end.
fn general(number: f64) -> String {
    if number == 0.0 {
        return "0".to_owned();
    }
    let size = number.abs();
    if !(1e-9..1e15).contains(&size) {
        return format!("{number:E}");
    }
    let digits = (14.0 - size.log10().floor()).clamp(0.0, 14.0) as usize;
    let all = format!("{number:.digits$}");
    if all.contains('.') {
        all.trim_end_matches('0').trim_end_matches('.').to_owned()
    } else {
        all
    }
}

/// `C7` is in the column 2.
fn column_of(name: &str) -> Option<usize> {
    let letters = name.bytes().take_while(u8::is_ascii_alphabetic);
    let number = letters.fold(0usize, |number, letter| {
        number
            .saturating_mul(26)
            .saturating_add(usize::from(letter.to_ascii_uppercase() - b'A') + 1)
    });
    number.checked_sub(1)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn cells() -> Cells<'static> {
        Cells {
            words: &[],
            formats: &[],
            starts_in_1904: false,
        }
    }

    #[test]
    fn columns_have_letters() {
        assert_eq!(column_of("A1"), Some(0));
        assert_eq!(column_of("Z9"), Some(25));
        assert_eq!(column_of("AA10"), Some(26));
        assert_eq!(column_of("12"), None);
    }

    #[test]
    fn codes_say_what_a_number_is() {
        assert_eq!(format_of("dd.mm.yyyy"), Format::Date);
        assert_eq!(format_of("yyyy-mm-dd hh:mm"), Format::DateTime);
        assert_eq!(format_of("[h]:mm:ss"), Format::Time);
        assert_eq!(format_of("[$-409]mmm yy"), Format::Date);
        assert_eq!(
            format_of("0.0%"),
            Format::Fixed {
                digits: 1,
                is_share: true
            }
        );
        assert_eq!(
            format_of("#,##0.00 \"days\";[Red]-#,##0.00"),
            Format::Fixed {
                digits: 2,
                is_share: false
            }
        );
        assert_eq!(format_of("General"), Format::General);
        assert_eq!(format_of("0.00E+00"), Format::General);
    }

    #[test]
    fn numbers_look_as_in_excel() {
        let show = |number, format| cells().number(number, &format);
        assert_eq!(show(0.1 + 0.2, Format::General), "0.3");
        assert_eq!(show(1_234_567.0, Format::General), "1234567");
        assert_eq!(show(-2.5, Format::General), "-2.5");
        assert_eq!(
            show(
                0.256,
                Format::Fixed {
                    digits: 1,
                    is_share: true
                }
            ),
            "25.6%"
        );
        assert_eq!(show(1.0, Format::Date), "1900-01-01");
        assert_eq!(show(61.0, Format::Date), "1900-03-01");
        assert_eq!(show(46_386.0, Format::Date), "2026-12-30");
        assert_eq!(show(46_386.75, Format::DateTime), "2026-12-30 18:00");
        assert_eq!(show(1.5, Format::Time), "36:00");
    }

    #[test]
    fn empty_edges_go_away() {
        let row = |words: &[&str]| {
            words
                .iter()
                .map(|text| Text::plain(text))
                .collect::<Vec<_>>()
        };
        let rows = vec![
            row(&[]),
            row(&["", "a", "b", ""]),
            row(&[]),
            row(&["", "", "c"]),
            row(&["", ""]),
        ];
        assert_eq!(
            without_edges(rows),
            vec![row(&["a", "b"]), row(&[]), row(&["", "c"])]
        );
    }
}
