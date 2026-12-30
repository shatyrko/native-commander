//! Documents as files: a Markdown file, and its pictures in a folder beside it.

use std::fs::{self, OpenOptions};
use std::io::{self, Write};
use std::path::{Path, PathBuf};

use serde_json::Value;

use crate::Document;

/// The most names that are tried when all of them are taken.
const TRIES: usize = 1000;

/// Makes something under this name, or under the same one with a number if it is taken.
fn with_free_name<T>(
    folder: &Path,
    name: &str,
    ending: &str,
    make: impl Fn(&Path) -> io::Result<T>,
) -> io::Result<(PathBuf, T)> {
    for number in 1..TRIES {
        let own = if number == 1 {
            format!("{name}{ending}")
        } else {
            format!("{name} ({number}){ending}")
        };
        let path = folder.join(own);
        match make(&path) {
            Ok(made) => return Ok((path, made)),
            Err(error) if error.kind() == io::ErrorKind::AlreadyExists => {}
            Err(error) => return Err(error),
        }
    }
    Err(io::ErrorKind::AlreadyExists.into())
}

/// Spaces and brackets in an address of Markdown.
fn escaped(name: &str) -> String {
    let mut out = String::with_capacity(name.len());
    for letter in name.chars() {
        match letter {
            ' ' => out.push_str("%20"),
            '%' => out.push_str("%25"),
            '(' => out.push_str("%28"),
            ')' => out.push_str("%29"),
            '<' => out.push_str("%3C"),
            '>' => out.push_str("%3E"),
            '#' => out.push_str("%23"),
            '?' => out.push_str("%3F"),
            _ => out.push(letter),
        }
    }
    out
}

/// What was written.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Saved {
    /// The Markdown file.
    pub file: PathBuf,
    /// The folder with the pictures, if there are any.
    pub pictures: Option<PathBuf>,
}

/// Writes a document into a folder as `name.md`, or `name (2).md` if that is taken. Nothing is ever overwritten.
/// Pictures go into a folder `name files` beside it.
///
/// # Errors
/// If something could not be written. Then nothing of the document is left there.
pub fn save(document: &Document, folder: &Path, name: &str) -> io::Result<Saved> {
    let mut markdown = document.markdown.clone();
    let mut made = None;
    if !document.pictures.is_empty() {
        let (beside, ()) = with_free_name(folder, &format!("{name} files"), "", |path| {
            fs::create_dir(path)
        })?;
        let own = beside.file_name().unwrap_or_default().to_string_lossy();
        for picture in &document.pictures {
            let from = format!("]({})", picture.name);
            let to = format!("]({}/{})", escaped(&own), picture.name);
            markdown = markdown.replace(&from, &to);
        }
        made = Some(beside);
    }
    let written = write_all(document, folder, name, &markdown, made.as_deref());
    if let (Err(_), Some(beside)) = (&written, &made) {
        let _ = fs::remove_dir_all(beside);
    }
    Ok(Saved {
        file: written?,
        pictures: made,
    })
}

fn write_all(
    document: &Document,
    folder: &Path,
    name: &str,
    markdown: &str,
    beside: Option<&Path>,
) -> io::Result<PathBuf> {
    for (picture, beside) in document.pictures.iter().zip(std::iter::repeat(beside)) {
        if let Some(beside) = beside {
            fs::write(beside.join(&picture.name), &picture.bytes)?;
        }
    }
    let (path, mut file) = with_free_name(folder, name, ".md", |path| {
        OpenOptions::new().write(true).create_new(true).open(path)
    })?;
    let written = file
        .write_all(markdown.as_bytes())
        .and_then(|()| file.sync_all());
    if let Err(error) = written {
        let _ = fs::remove_file(&path);
        return Err(error);
    }
    Ok(path)
}

/// A folder in which Obsidian keeps notes.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Vault {
    /// The folder.
    pub path: PathBuf,
    /// Whether it is open in Obsidian just now, or was the last time.
    pub is_open: bool,
}

/// The vaults that Obsidian knows, by its own list (`obsidian.json`). The one used last comes first, and those that
/// are not there any more are left out.
#[must_use]
pub fn vaults(list: &Path) -> Vec<Vault> {
    let Some(list) = fs::read(list)
        .ok()
        .and_then(|text| serde_json::from_slice::<Value>(&text).ok())
    else {
        return Vec::new();
    };
    let mut all: Vec<(u64, Vault)> = list
        .get("vaults")
        .and_then(Value::as_object)
        .into_iter()
        .flat_map(serde_json::Map::values)
        .filter_map(|vault| {
            let path = PathBuf::from(vault.get("path")?.as_str()?);
            let used = vault.get("ts").and_then(Value::as_u64).unwrap_or(0);
            let is_open = vault.get("open").and_then(Value::as_bool).unwrap_or(false);
            path.is_dir().then_some((used, Vault { path, is_open }))
        })
        .collect();
    all.sort_by_key(|(used, vault)| std::cmp::Reverse((vault.is_open, *used)));
    all.into_iter().map(|(_, vault)| vault).collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::Picture;

    #[test]
    fn names_that_are_taken_stay() {
        let folder = tempfile::tempdir().unwrap();
        let document = Document {
            markdown: "![](image1.png)\n".to_owned(),
            pictures: vec![Picture {
                name: "image1.png".to_owned(),
                bytes: vec![1, 2],
            }],
        };
        let first = save(&document, folder.path(), "My (old) notes")
            .unwrap()
            .file;
        let second = save(&document, folder.path(), "My (old) notes")
            .unwrap()
            .file;
        assert_eq!(first, folder.path().join("My (old) notes.md"));
        assert_eq!(second, folder.path().join("My (old) notes (2).md"));
        assert_eq!(
            fs::read_to_string(second).unwrap(),
            "![](My%20%28old%29%20notes%20files%20%282%29/image1.png)\n"
        );
        assert_eq!(
            fs::read(folder.path().join("My (old) notes files (2)/image1.png")).unwrap(),
            [1, 2]
        );
        // A folder that is not there: nothing is left.
        assert!(save(&document, &folder.path().join("no"), "a").is_err());
    }

    #[test]
    fn the_list_of_obsidian() {
        let folder = tempfile::tempdir().unwrap();
        let place = folder.path().display();
        for name in ["old", "new", "open"] {
            fs::create_dir(folder.path().join(name)).unwrap();
        }
        let list = folder.path().join("obsidian.json");
        fs::write(
            &list,
            format!(
                r#"{{"vaults":{{"a":{{"path":"{place}/old","ts":1}},"b":{{"path":"{place}/new","ts":3}},
                "c":{{"path":"{place}/open","ts":2,"open":true}},"d":{{"path":"{place}/gone","ts":9}}}}}}"#
            ),
        )
        .unwrap();
        let names: Vec<_> = vaults(&list)
            .iter()
            .map(|vault| vault.path.file_name().unwrap().to_owned())
            .collect();
        assert_eq!(names, ["open", "new", "old"]);
        assert!(vaults(folder.path()).is_empty());
    }
}
