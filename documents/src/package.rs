//! Most documents are ZIP archives with XML and pictures in them.

use std::fs::File;
use std::io::{BufReader, Read};
use std::path::Path;

use zip::ZipArchive;
use zip::result::ZipError;

use crate::Problem;
use crate::tree::Node;

pub(crate) struct Package(ZipArchive<BufReader<File>>);

/// More text than this is no document but a trap that unpacks to something huge.
const MOST: u64 = 128 * 1024 * 1024;

impl Package {
    pub fn open(path: &Path) -> Result<Self, Problem> {
        let file = File::open(path).map_err(Problem::System)?;
        ZipArchive::new(BufReader::new(file))
            .map(Self)
            .map_err(|error| match error {
                ZipError::Io(error) if error.kind() != std::io::ErrorKind::UnexpectedEof => {
                    Problem::System(error)
                }
                _ => Problem::Broken,
            })
    }

    /// What is under this name, or nothing if there is no such thing.
    pub fn bytes(&mut self, name: &str) -> Result<Option<Vec<u8>>, Problem> {
        let name = name.trim_start_matches('/');
        let entry = match self.0.by_name(name) {
            Ok(entry) => entry,
            Err(ZipError::FileNotFound) => return Ok(None),
            Err(ZipError::UnsupportedArchive(what)) if what == ZipError::PASSWORD_REQUIRED => {
                return Err(Problem::Locked);
            }
            Err(_) => return Err(Problem::Broken),
        };
        let mut bytes = Vec::new();
        entry
            .take(MOST + 1)
            .read_to_end(&mut bytes)
            .map_err(|_| Problem::Broken)?;
        if bytes.len() as u64 > MOST {
            return Err(Problem::TooLarge);
        }
        Ok(Some(bytes))
    }

    pub fn tree(&mut self, name: &str) -> Result<Option<Node>, Problem> {
        self.bytes(name)?.map(|xml| Node::parse(&xml)).transpose()
    }
}

/// Where a name leads that stands in the file `from`, like a link in a page of the web.
pub(crate) fn beside(from: &str, name: &str) -> String {
    if let Some(name) = name.strip_prefix('/') {
        return name.to_owned();
    }
    let mut way: Vec<&str> = from.split('/').collect();
    way.pop();
    for part in name.split('/') {
        match part {
            "" | "." => {}
            ".." => {
                way.pop();
            }
            part => way.push(part),
        }
    }
    way.join("/")
}

/// The relations of a part of an Office document: what `rId7` stands for.
pub(crate) struct Relations {
    all: Vec<(String, String, String)>,
}

impl Relations {
    pub fn of(package: &mut Package, part: &str) -> Result<Self, Problem> {
        let (folder, name) = part.rsplit_once('/').unwrap_or(("", part));
        let own = if folder.is_empty() {
            format!("_rels/{name}.rels")
        } else {
            format!("{folder}/_rels/{name}.rels")
        };
        let mut all = Vec::new();
        if let Some(tree) = package.tree(&own)? {
            tree.each(&mut |node| {
                let (Some(id), Some(target)) = (node.attribute("Id"), node.attribute("Target"))
                else {
                    return;
                };
                let target = if node.attribute("TargetMode") == Some("External") {
                    target.to_owned()
                } else {
                    beside(part, target)
                };
                let kind = node.attribute("Type").unwrap_or_default();
                let kind = kind.rsplit('/').next().unwrap_or_default();
                all.push((id.to_owned(), target, kind.to_owned()));
            });
        }
        Ok(Self { all })
    }

    pub fn target(&self, id: &str) -> Option<&str> {
        self.all
            .iter()
            .find(|(own, _, _)| own == id)
            .map(|(_, target, _)| target.as_str())
    }

    /// The first one of this kind, such as `notesSlide`.
    pub fn of_kind(&self, kind: &str) -> Option<&str> {
        self.all
            .iter()
            .find(|(_, _, own)| own == kind)
            .map(|(_, target, _)| target.as_str())
    }
}

#[cfg(test)]
mod tests {
    use super::beside;

    #[test]
    fn names_lead_from_where_they_stand() {
        assert_eq!(
            beside("ppt/slides/slide1.xml", "../media/a.png"),
            "ppt/media/a.png"
        );
        assert_eq!(beside("word/document.xml", "/word/b.xml"), "word/b.xml");
        assert_eq!(beside("a.xml", "./b.xml"), "b.xml");
    }
}
