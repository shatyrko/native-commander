//! Patterns such as `*.jpg; *.png | draft*`, with which a person picks files.

use crate::names::fold;

/// What to take, and what to leave out of that.
#[derive(Debug)]
pub struct Pattern {
    wanted: Vec<String>,
    unwanted: Vec<String>,
}

impl Pattern {
    /// `;` separates patterns, and everything behind `|` is left out. `*` stands for any text and `?`
    /// for one character. A part without them matches anywhere in the name.
    pub fn new(text: &str) -> Self {
        let text = fold(text);
        let (wanted, unwanted) = text.split_once('|').unwrap_or((&text, ""));
        Self {
            wanted: parts(wanted),
            unwanted: parts(unwanted),
        }
    }

    /// The same, but a part without `*` and `?` is a whole name: `.git` does not take `.gitignore`. A `/`
    /// at its end does no harm.
    pub fn of_names(text: &str) -> Self {
        let text = fold(text);
        let (wanted, unwanted) = text.split_once('|').unwrap_or((&text, ""));
        let names = |text: &str| {
            let names = text
                .split(';')
                .map(|name| name.trim().trim_end_matches('/'));
            let names = names.filter(|name| !name.is_empty());
            names.map(str::to_owned).collect()
        };
        Self {
            wanted: names(wanted),
            unwanted: names(unwanted),
        }
    }

    /// Whether there is nothing in it, so that it takes nothing.
    pub fn is_empty(&self) -> bool {
        self.wanted.is_empty() && self.unwanted.is_empty()
    }

    /// Whether the pattern takes this name, which must be folded.
    pub fn matches(&self, folded_name: &str) -> bool {
        let any = |parts: &[String]| parts.iter().any(|part| part_matches(part, folded_name));
        // Only `| draft*` means: everything except that.
        let wanted = match self.wanted.is_empty() {
            true => !self.unwanted.is_empty(),
            false => any(&self.wanted),
        };
        wanted && !any(&self.unwanted)
    }
}

fn parts(text: &str) -> Vec<String> {
    let parts = text.split(';').map(str::trim);
    parts
        .filter(|part| !part.is_empty())
        .map(|part| match part {
            // On other systems `*.*` means every file, also one without a dot.
            "*.*" => "*".to_owned(),
            _ if part.contains(['*', '?']) => part.to_owned(),
            _ => format!("*{part}*"),
        })
        .collect()
}

/// Compares with one way back to the last `*`, so the time is at most pattern times name.
fn part_matches(pattern: &str, name: &str) -> bool {
    let (mut pattern, mut name) = (pattern.chars(), name.chars());
    let mut retry = None;
    loop {
        let mut next_pattern = pattern.clone();
        match next_pattern.next() {
            Some('*') => {
                retry = Some((next_pattern.clone(), name.clone()));
                pattern = next_pattern;
                continue;
            }
            Some(wanted) => {
                let mut next_name = name.clone();
                match next_name.next() {
                    Some(found) if wanted == '?' || wanted == found => {
                        (pattern, name) = (next_pattern, next_name);
                        continue;
                    }
                    Some(_) => {}
                    None => return false,
                }
            }
            None if name.as_str().is_empty() => return true,
            None => {}
        }
        // Let the last `*` take one character more.
        let Some((after_star, mut from)) = retry.take() else {
            return false;
        };
        if from.next().is_none() {
            return false;
        }
        retry = Some((after_star.clone(), from.clone()));
        (pattern, name) = (after_star, from);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn matches(pattern: &str, name: &str) -> bool {
        Pattern::new(pattern).matches(&fold(name))
    }

    #[test]
    fn stars_and_question_marks() {
        assert!(matches("*.jpg", "Photo.JPG"));
        assert!(!matches("*.jpg", "photo.jpg.txt"));
        assert!(matches("a*b*c", "aXbYbZc"));
        assert!(!matches("a*b*c", "aXbYbZ"));
        assert!(matches("img_??.png", "img_07.png"));
        assert!(!matches("img_??.png", "img_7.png"));
        assert!(matches("*", ""));
        assert!(matches("звіт*", "Звіт за рік.odt"));
    }

    #[test]
    fn several_patterns_and_exceptions() {
        assert!(matches("*.jpg; *.png", "a.png"));
        assert!(!matches("*.jpg | draft*", "Draft 1.jpg"));
        assert!(matches("*.jpg | draft*", "final.jpg"));
        assert!(matches("| *.tmp", "a.txt"));
        assert!(!matches("| *.tmp", "a.tmp"));
    }

    #[test]
    fn plain_text_matches_anywhere() {
        assert!(matches("report", "Yearly Report.pdf"));
        assert!(!matches("report", "summary.pdf"));
    }

    #[test]
    fn whole_names() {
        let takes = |pattern: &str, name: &str| Pattern::of_names(pattern).matches(&fold(name));
        assert!(takes("node_modules/; .git", ".git"));
        assert!(takes("node_modules/; .git", "node_modules"));
        assert!(!takes("node_modules/; .git", ".gitignore"));
        assert!(takes("*.LOG | important.log", "today.log"));
        assert!(!takes("*.log | important.log", "Important.log"));
        assert!(Pattern::of_names(" ;; ").is_empty());
    }

    #[test]
    fn all_files_the_old_way() {
        assert!(matches("*.*", "makefile"));
    }

    #[test]
    fn nothing_matches_nothing() {
        assert!(!matches("", "a"));
        assert!(!matches(" ; ", "a"));
    }

    #[test]
    fn many_stars_stay_fast() {
        let pattern = "*a".repeat(40) + "b";
        assert!(!matches(&pattern, &"a".repeat(2_000)));
    }
}
