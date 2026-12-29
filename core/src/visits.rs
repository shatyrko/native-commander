//! Which folders a person goes to, so that two or three letters are enough to get there again.

use std::fs::{self, File};
use std::io::{self, Write};
use std::os::unix::ffi::{OsStrExt, OsStringExt};
use std::path::{Path, PathBuf};

use crate::names::fold;

/// When the visits add up to more than this, all of them count less, and what then counts almost
/// nothing is forgotten.
const MOST: f64 = 5_000.0;
const HOUR: u64 = 3_600;

/// The folders and how often and when each one was visited.
#[derive(Debug, Default)]
pub struct Visits {
    file: PathBuf,
    all: Vec<Visit>,
}

#[derive(Debug)]
struct Visit {
    path: PathBuf,
    /// The path as it is searched.
    folded: String,
    count: f64,
    last: u64,
}

impl Visits {
    /// Reads what was saved in this file. A file that is missing or damaged is an empty beginning:
    /// nothing in it is worth an error.
    pub fn open(file: &Path) -> Self {
        let text = fs::read(file).unwrap_or_default();
        let all = text.split(|&byte| byte == b'\n').filter_map(parse);
        Self {
            file: file.to_owned(),
            all: all.collect(),
        }
    }

    /// Counts a visit at `now`, in seconds since 1970.
    pub fn add(&mut self, path: &Path, now: u64) {
        if !path.is_absolute() {
            return;
        }
        match self.all.iter_mut().find(|visit| visit.path == path) {
            Some(visit) => {
                visit.count += 1.0;
                visit.last = now;
            }
            None => self.all.push(Visit {
                folded: fold(&path.to_string_lossy()),
                path: path.to_owned(),
                count: 1.0,
                last: now,
            }),
        }
        if self.all.iter().map(|visit| visit.count).sum::<f64>() > MOST {
            for visit in &mut self.all {
                visit.count *= 0.9;
            }
            self.all.retain(|visit| visit.count >= 0.5);
        }
    }

    /// Forgets a folder, for example because it is gone.
    pub fn forget(&mut self, path: &Path) {
        self.all.retain(|visit| visit.path != path);
    }

    /// The best folders for what was typed, the best one first. Without a text these are the ones
    /// visited often and lately.
    pub fn search(&self, typed: &str, now: u64, most: usize) -> Vec<&Path> {
        let typed = fold(typed);
        let mut found: Vec<(f64, &Path)> = (self.all.iter())
            .filter_map(|visit| {
                let fit = fit(&typed, &visit.folded)?;
                Some((fit * visit.weight(now), visit.path.as_path()))
            })
            .collect();
        found.sort_by(|a, b| b.0.total_cmp(&a.0).then_with(|| a.1.cmp(b.1)));
        found.into_iter().take(most).map(|(_, path)| path).collect()
    }

    /// Writes the file: the old one stays until the new one is complete.
    pub fn save(&self) -> io::Result<()> {
        let mut text = Vec::new();
        for visit in &self.all {
            write!(text, "{:.2} {} ", visit.count, visit.last)?;
            for &byte in visit.path.as_os_str().as_bytes() {
                match byte {
                    b'\n' => text.extend_from_slice(b"\\n"),
                    b'\\' => text.extend_from_slice(b"\\\\"),
                    _ => text.push(byte),
                }
            }
            text.push(b'\n');
        }
        let new = self.file.with_extension("new");
        File::create(&new)?.write_all(&text)?;
        fs::rename(new, &self.file)
    }
}

impl Visit {
    /// A folder of this hour counts more than one of last month.
    fn weight(&self, now: u64) -> f64 {
        let age = now.saturating_sub(self.last);
        let recent = match age {
            _ if age < HOUR => 4.0,
            _ if age < 24 * HOUR => 2.0,
            _ if age < 7 * 24 * HOUR => 1.0,
            _ if age < 30 * 24 * HOUR => 0.5,
            _ => 0.25,
        };
        (self.count + 1.0).ln() * recent
    }
}

fn parse(line: &[u8]) -> Option<Visit> {
    let mut parts = line.splitn(3, |&byte| byte == b' ');
    let count: f64 = std::str::from_utf8(parts.next()?).ok()?.parse().ok()?;
    let last = std::str::from_utf8(parts.next()?).ok()?.parse().ok()?;
    let mut path = Vec::new();
    let mut bytes = parts.next()?.iter();
    while let Some(&byte) = bytes.next() {
        path.push(match byte {
            b'\\' if bytes.next()? == &b'n' => b'\n',
            _ => byte,
        });
    }
    let path = PathBuf::from(std::ffi::OsString::from_vec(path));
    (path.is_absolute() && count.is_finite() && count > 0.0).then(|| Visit {
        folded: fold(&path.to_string_lossy()),
        path,
        count,
        last,
    })
}

/// How well a path fits, or `None` if it does not. Words may be typed in any order, but the last one
/// must fit the name of the folder itself, not only the way to it. Letters may be left out: `ncmd`
/// finds `native-commander`.
fn fit(typed: &str, path: &str) -> Option<f64> {
    let name_start = path.rfind('/').map_or(0, |slash| slash + 1);
    let name = &path[name_start..];
    let mut total = 1.0;
    let words: Vec<&str> = typed
        .split([' ', '/'])
        .filter(|word| !word.is_empty())
        .collect();
    for (index, word) in words.iter().enumerate() {
        let last = index + 1 == words.len();
        let in_name = fit_word(word, name);
        total *= match last {
            true => in_name?,
            false => in_name.or_else(|| fit_word(word, path))?,
        };
    }
    Some(total)
}

fn fit_word(word: &str, text: &str) -> Option<f64> {
    let starts_word = |at: usize| {
        let before = text[..at].chars().next_back();
        before.is_none_or(|before| !before.is_alphanumeric())
    };
    if let Some(at) = text.find(word) {
        return Some(match () {
            () if text == word => 10.0,
            () if at == 0 => 8.0,
            () if starts_word(at) => 6.0,
            () => 3.0,
        });
    }
    // In order, but not in a row: then most of the letters must start a word or follow each other.
    let mut from = 0;
    let mut good = 0;
    for letter in word.chars() {
        let at = from + text[from..].find(letter)?;
        if starts_word(at) || (at == from && from > 0) {
            good += 1;
        }
        from = at + letter.len_utf8();
    }
    (good * 2 >= word.chars().count()).then_some(1.0)
}

#[cfg(test)]
mod tests {
    use super::*;

    const NOW: u64 = 2_000_000_000;

    fn visits(paths: &[(&str, usize, u64)]) -> Visits {
        let mut visits = Visits::default();
        for &(path, times, age) in paths {
            for _ in 0..times {
                visits.add(Path::new(path), NOW - age);
            }
        }
        visits
    }

    fn found(visits: &Visits, typed: &str) -> Vec<String> {
        let found = visits.search(typed, NOW, 10);
        found
            .iter()
            .map(|path| path.display().to_string())
            .collect()
    }

    #[test]
    fn a_few_letters_are_enough() {
        let visits = visits(&[
            ("/home/u/projects/native-commander", 3, 0),
            ("/home/u/projects/website", 3, 0),
            ("/home/u/music", 3, 0),
        ]);
        assert_eq!(found(&visits, "nc"), ["/home/u/projects/native-commander"]);
        assert_eq!(
            found(&visits, "comm"),
            ["/home/u/projects/native-commander"]
        );
        assert_eq!(found(&visits, "pro web"), ["/home/u/projects/website"]);
        assert!(
            found(&visits, "projects").is_empty(),
            "the folder itself must fit"
        );
        assert_eq!(found(&visits, "xyz"), [""; 0]);
    }

    #[test]
    fn often_and_lately_comes_first() {
        let day = 24 * HOUR;
        let visits = visits(&[
            ("/a/work", 2, 0),
            ("/b/work", 20, 0),
            ("/c/work", 20, 60 * day),
        ]);
        assert_eq!(found(&visits, "work"), ["/b/work", "/a/work", "/c/work"]);
        assert_eq!(found(&visits, "")[0], "/b/work");
    }

    #[test]
    fn a_better_fit_wins() {
        let visits = visits(&[("/a/homework", 3, 0), ("/a/work", 2, 0)]);
        assert_eq!(found(&visits, "work"), ["/a/work", "/a/homework"]);
    }

    #[test]
    fn saved_and_read_again() {
        let folder = tempfile::tempdir().unwrap();
        let file = folder.path().join("visits");
        let mut visits = Visits::open(&file);
        let strange = PathBuf::from(std::ffi::OsString::from_vec(b"/a\\n\n b\xff".to_vec()));
        visits.add(&strange, NOW);
        visits.add(Path::new("/x"), NOW);
        visits.add(Path::new("relative"), NOW);
        visits.save().unwrap();
        let mut again = Visits::open(&file);
        assert_eq!(again.search("", NOW, 9).len(), 2);
        assert!(again.search("", NOW, 9).contains(&strange.as_path()));
        again.forget(&strange);
        assert_eq!(again.search("", NOW, 9), [Path::new("/x")]);
    }

    #[test]
    fn a_damaged_file_does_no_harm() {
        let folder = tempfile::tempdir().unwrap();
        let file = folder.path().join("visits");
        fs::write(&file, b"nonsense\n1 2\nNaN 1 /a\n1.0 5 /good\n1.0 5 /bad\\").unwrap();
        assert_eq!(Visits::open(&file).search("", NOW, 9), [Path::new("/good")]);
    }

    #[test]
    fn old_visits_fade() {
        let mut visits = visits(&[("/once", 1, 9 * HOUR)]);
        for _ in 0..60_000 {
            visits.add(Path::new("/often"), NOW);
        }
        assert_eq!(found(&visits, ""), ["/often"]);
    }
}
