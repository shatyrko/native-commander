//! Pictures of texts, with the program Tesseract.

use std::path::Path;
use std::process::Command;

use crate::layout::{Piece, Sheet};
use crate::pdf::path_as_word;
use crate::run::run;
use crate::{Problem, Wish};

/// Dots in an inch: enough for small letters.
const SHARPNESS: &str = "300";

/// Languages that Tesseract has here, such as `eng`. Empty if it is not there.
#[must_use]
pub fn languages() -> Vec<String> {
    let mut command = Command::new("tesseract");
    command.arg("--list-langs");
    let Ok(said) = run(&mut command, &mut || true) else {
        return Vec::new();
    };
    // Old versions say it as if it was an error.
    let all = String::from_utf8_lossy(&said.out).into_owned() + &said.errors;
    all.lines()
        .map(str::trim)
        .filter(|name| {
            !name.is_empty()
                && name
                    .bytes()
                    .all(|byte| byte.is_ascii_alphanumeric() || matches!(byte, b'_' | b'/'))
                && !matches!(*name, "osd" | "equ")
        })
        .map(str::to_owned)
        .collect()
}

/// Reads the letters in a picture.
pub(crate) fn picture(path: &Path, wish: &mut Wish<'_>) -> Result<Sheet, Problem> {
    let languages = wish.languages.clone().unwrap_or_default();
    let mut command = Command::new("tesseract");
    command
        .arg(path_as_word(path))
        .arg("stdout")
        .args(["--dpi", SHARPNESS]);
    if !languages.is_empty() {
        command.args(["-l", &languages]);
    }
    command.arg("tsv");
    let said = run(&mut command, &mut || (wish.go_on)(0, 0))?;
    if !said.is_fine {
        return Err(Problem::Broken);
    }
    Ok(sheet(&String::from_utf8_lossy(&said.out)))
}

/// Draws the pages of a PDF one by one, and reads the letters in each.
pub(crate) fn pdf(path: &Path, count: usize, wish: &mut Wish<'_>) -> Result<Vec<Sheet>, Problem> {
    let place = tempfile::tempdir().map_err(Problem::System)?;
    let mut sheets = Vec::new();
    for page in 1..=count {
        if !(wish.go_on)(page - 1, count) {
            return Err(Problem::Stopped);
        }
        let mut command = Command::new("pdftoppm");
        let number = page.to_string();
        command
            .args([
                "-r",
                SHARPNESS,
                "-gray",
                "-singlefile",
                "-f",
                &number,
                "-l",
                &number,
            ])
            .arg(path_as_word(path))
            .arg(place.path().join("page"));
        let said = run(&mut command, &mut || (wish.go_on)(page - 1, count))?;
        if !said.is_fine {
            return Err(Problem::Broken);
        }
        let drawn = place.path().join("page.pgm");
        let mut own = Wish {
            languages: wish.languages.clone(),
            go_on: &mut |_, _| (wish.go_on)(page - 1, count),
        };
        sheets.push(picture(&drawn, &mut own)?);
    }
    Ok(sheets)
}

/// The table of Tesseract: a page, a block, a paragraph, a line or a word in each row, with its place.
fn sheet(table: &str) -> Sheet {
    let mut sheet = Sheet::default();
    let mut line = (0.0, 0.0);
    for row in table.lines().skip(1) {
        let cells: Vec<&str> = row.split('\t').collect();
        let [level, _, _, _, _, _, left, top, width, height, sure, text] = cells[..] else {
            continue;
        };
        let number = |text: &str| text.parse::<f32>().unwrap_or(0.0);
        match level {
            "1" => sheet.height = number(height),
            // The words of a line are of different heights, the line is not.
            "4" => line = (number(top), number(height)),
            // It is quite unsure about dirt on the paper.
            "5" if !text.trim().is_empty() && number(sure) > 20.0 => sheet.pieces.push(Piece {
                text: text.trim().to_owned(),
                left: number(left),
                top: line.0,
                width: number(width),
                height: line.1,
                seen: true,
                ..Piece::default()
            }),
            _ => {}
        }
    }
    sheet
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_table_of_tesseract_becomes_pieces() {
        let table = "level\tpage_num\tblock_num\tpar_num\tline_num\tword_num\tleft\ttop\twidth\theight\tconf\ttext\n\
            1\t1\t0\t0\t0\t0\t0\t0\t2000\t3000\t-1\t\n\
            4\t1\t1\t1\t1\t0\t100\t200\t500\t60\t-1\t\n\
            5\t1\t1\t1\t1\t1\t100\t215\t200\t40\t96.1\tThe\n\
            5\t1\t1\t1\t1\t2\t320\t200\t280\t60\t95\tharbour\n\
            5\t1\t1\t1\t1\t3\t900\t200\t5\t5\t3\t~\n";
        let sheet = sheet(table);
        assert_eq!(sheet.height, 3000.0);
        assert_eq!(sheet.pieces.len(), 2);
        assert_eq!((sheet.pieces[0].top, sheet.pieces[0].height), (200.0, 60.0));
        assert_eq!(crate::markdown_of_pages(&[sheet]), "The harbour\n");
    }
}
