//! Names and details for the test files. The same number always gives the same file, so a folder can
//! be made on one machine like on another, and removed without a list of what is in it.

/// A small, well mixed sequence of numbers (SplitMix64).
pub struct Random(u64);

impl Random {
    pub fn new(seed: u64) -> Self {
        Self(seed)
    }

    pub fn next(&mut self) -> u64 {
        self.0 = self.0.wrapping_add(0x9e37_79b9_7f4a_7c15);
        let mut z = self.0;
        z = (z ^ (z >> 30)).wrapping_mul(0xbf58_476d_1ce4_e5b9);
        z = (z ^ (z >> 27)).wrapping_mul(0x94d0_49bb_1331_11eb);
        z ^ (z >> 31)
    }

    pub fn below(&mut self, limit: u64) -> u64 {
        self.next() % limit
    }

    fn pick<'a>(&mut self, from: &[&'a str]) -> &'a str {
        from[self.below(from.len() as u64) as usize]
    }
}

#[derive(Debug, PartialEq, Eq)]
pub enum Item {
    Folder,
    /// Size in bytes and date in seconds since 1970.
    File {
        size: u64,
        modified: u64,
    },
    /// What the link says.
    Link(String),
}

const WORDS: &[&str] = &[
    "report",
    "Invoice",
    "notes",
    "Budget",
    "draft",
    "Meeting Minutes",
    "backup",
    "SCAN",
    "holiday",
    "Recipe",
    "contract",
    "main",
    "index",
    "Design",
    "test-data",
    "summary",
];
const WORLD: &[&str] = &[
    "звіт",
    "Фото з відпустки",
    "Їжа",
    "отчёт",
    "Café",
    "Cafe\u{301}",
    "Übersicht",
    "ñandú",
    "写真",
    "報告書",
    "한국어",
    "ملف",
    "Ελλάδα",
    "🎵 mix",
    "żółw",
];
const EXTENSIONS: &[&str] = &[
    "txt", "pdf", "PDF", "docx", "xlsx", "md", "rs", "cpp", "h", "json", "html", "css", "png",
    "zip", "tar.gz", "log", "csv", "mp3",
];

/// Name and contents of the test file with this number. The number is part of every name, so no two
/// names are the same, also on a file system that ignores case.
pub fn item(number: usize) -> (String, Item) {
    let mut random = Random::new(number as u64);
    let word = random.pick(WORDS);
    let extension = random.pick(EXTENSIONS);

    let name = match random.below(100) {
        0..=4 => return (format!("{word} {number}"), Item::Folder),
        5 => {
            let target = match random.below(3) {
                0 => "missing".to_owned(),
                1 => ".".to_owned(),
                _ => "..".to_owned(),
            };
            return (format!("link to {word} {number}"), Item::Link(target));
        }
        6..=8 => format!(".{word}-{number}"),
        9..=33 => format!("IMG_{number:06}.JPG"),
        34..=43 => format!(
            "Screenshot 2026-{:02}-{:02} {number}.png",
            1 + random.below(12),
            1 + random.below(28)
        ),
        44..=53 => format!("{} {number}.{extension}", random.pick(WORLD)),
        54..=63 => format!(
            "{word}_v{}.{}_{number}.{extension}",
            random.below(4),
            random.below(20)
        ),
        64..=68 => format!("{:016x}-{number}", random.next()),
        _ => format!("{word} {number}.{extension}"),
    };
    // Sizes as people have them: many small files, a few large ones. None is above 1 MB, because on a
    // file system without holes in files they would take real space.
    let digits = random.below(21);
    let size = random.below(1 << digits);
    let ten_years = 10 * 365 * 24 * 60 * 60;
    let modified = 1_450_000_000 + random.below(ten_years);
    (name, Item::File { size, modified })
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::HashSet;

    #[test]
    fn names_are_unique_even_without_case_and_accents() {
        let names: HashSet<String> = (0..50_000)
            .map(|number| item(number).0.to_lowercase().replace("e\u{301}", "é"))
            .collect();
        assert_eq!(names.len(), 50_000);
    }

    #[test]
    fn the_same_number_gives_the_same_file() {
        assert_eq!(item(12_345), item(12_345));
    }

    #[test]
    fn there_is_something_of_everything() {
        let items: Vec<_> = (0..2_000).map(item).collect();
        assert!(items.iter().any(|(_, item)| *item == Item::Folder));
        assert!(items.iter().any(|(_, item)| matches!(item, Item::Link(_))));
        assert!(items.iter().any(|(name, _)| name.starts_with('.')));
        assert!(items.iter().any(|(name, _)| !name.is_ascii()));
    }
}
