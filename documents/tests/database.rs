//! Databases that SQLite itself has written: `files/small.sqlite` has pages of 512 bytes, so that long rows and trees
//! need several of them. A change of the first song stands in the file beside it.

#![allow(clippy::unwrap_used)]

use std::fs;
use std::path::Path;

use nc_documents::{Limits, read};

fn small() -> &'static Path {
    Path::new(concat!(
        env!("CARGO_MANIFEST_DIR"),
        "/tests/files/small.sqlite"
    ))
}

#[test]
fn every_table_is_a_sheet() {
    let markdown = read(small(), Limits::LOOK).unwrap().markdown;
    let (empty, rest) = markdown.split_once("## pairs").unwrap();
    assert_eq!(empty, "## empty\n\n| only_one |\n| --- |\n\n(no rows)\n\n");
    let (pairs, songs) = rest.split_once("## songs").unwrap();
    let pairs: Vec<&str> = pairs.trim().lines().collect();
    assert_eq!(pairs.len(), 42);
    assert_eq!(pairs[0], "| b | a |");
    assert_eq!(
        pairs[2..4],
        ["| key number 0 | 0 |", "| key number 12 | 0 |"]
    );
    let songs: Vec<&str> = songs.trim().lines().collect();
    assert_eq!(songs[0], "| id | name | length | cover | twice |");
    assert_eq!(songs[2], "| 0 | new | 2.5 | (3 bytes) |  |");
    assert!(songs[3].starts_with("| 1000 | long long") && songs[3].len() > 1500);
    assert_eq!(songs[4], "| 2000 | Ой у лузі | -1 | (2000 bytes) |  |");
}

#[test]
fn only_so_many_rows() {
    let limits = Limits {
        rows: 3,
        ..Limits::ALL
    };
    let markdown = read(small(), limits).unwrap().markdown;
    assert!(
        markdown.contains("| 0 |\n\n\u{2026} 3 of 40 rows\n\n## songs"),
        "{markdown}"
    );
    assert!(!markdown.contains("of 3 rows"));
}

#[test]
fn what_was_not_written_completely_does_not_count() {
    let folder = tempfile::tempdir().unwrap();
    let path = folder.path().join("a.db");
    fs::copy(small(), &path).unwrap();
    let mut lately = fs::read(small().with_extension("sqlite-wal")).unwrap();
    let name = |path: &Path| {
        let markdown = read(path, Limits::ALL).unwrap().markdown;
        markdown
            .lines()
            .find(|line| line.starts_with("| 0 | "))
            .unwrap()[6..9]
            .to_owned()
    };
    assert_eq!(name(&path), "Sch");
    let beside = folder.path().join("a.db-wal");
    fs::write(&beside, &lately).unwrap();
    assert_eq!(name(&path), "new");
    // The same page once more, with another name, but its checksum is that of the first one.
    let mut again = lately[32..].to_vec();
    let at = again.windows(3).position(|three| three == b"new").unwrap();
    again[at..at + 3].copy_from_slice(b"odd");
    lately.extend(again);
    fs::write(&beside, &lately).unwrap();
    assert_eq!(name(&path), "new");
    fs::write(&beside, &lately[..300]).unwrap();
    assert_eq!(name(&path), "Sch");
}

#[test]
fn the_name_does_not_matter_and_damage_does_no_harm() {
    let folder = tempfile::tempdir().unwrap();
    let path = folder.path().join("History");
    let whole = fs::read(small()).unwrap();
    fs::write(&path, &whole).unwrap();
    assert!(
        read(&path, Limits::ALL)
            .unwrap()
            .markdown
            .contains("Schtschedryk")
    );
    // Whatever is broken, it ends and does not fall over.
    let mut dice = 7_u32;
    for _ in 0..3000 {
        let mut bytes = whole.clone();
        for _ in 0..6 {
            dice = dice.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
            let at = (dice >> 8) as usize % bytes.len();
            if at >= 100 {
                bytes[at] = (dice >> 3) as u8;
            }
        }
        if dice % 5 == 0 {
            bytes.truncate((dice >> 9) as usize % whole.len());
        }
        fs::write(&path, &bytes).unwrap();
        let _ = read(&path, Limits::LOOK);
    }
}
