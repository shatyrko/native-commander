//! The test folder: made from numbers, and removed by the same numbers. Nothing is ever deleted
//! recursively, so a file that somebody else put there survives.

use std::fs::{self, DirBuilder, File};
use std::io;
use std::os::unix::fs::{DirBuilderExt, MetadataExt, symlink};
use std::path::{Path, PathBuf};
use std::process;
use std::time::{Duration, UNIX_EPOCH};

use crate::names::{Item, item};

/// Lies next to the test files, not among them, and says how many there are.
const MARKER: &str = "made-by-nc-bench";
const FILES: &str = "files";

pub struct TestFolder {
    root: PathBuf,
    files: PathBuf,
    count: usize,
}

impl TestFolder {
    pub fn make(parent: &Path, count: usize) -> io::Result<Self> {
        let root = new_folder(parent)?;
        let folder = Self::at(root, count);
        let made = fs::write(folder.root.join(MARKER), count.to_string())
            .and_then(|()| fs::create_dir(&folder.files))
            .and_then(|()| folder.fill());
        if let Err(error) = made {
            // The first error is the one to report; the disk may be full.
            let _ = folder.remove();
            return Err(error);
        }
        Ok(folder)
    }

    /// A folder that an earlier run kept. `path` is the folder with the files.
    pub fn reopen(path: &Path) -> io::Result<Self> {
        let not_ours = || io::Error::other("this folder was not made by nc-bench");
        let path = fs::canonicalize(path)?;
        let root = path.parent().ok_or_else(not_ours)?;
        if !path.ends_with(FILES) {
            return Err(not_ours());
        }
        let marker = fs::read_to_string(root.join(MARKER)).map_err(|_| not_ours())?;
        let count = marker.trim().parse().map_err(|_| not_ours())?;
        Ok(Self::at(root.to_owned(), count))
    }

    pub fn files(&self) -> &Path {
        &self.files
    }

    /// Removes what `make` made. `true` if something else is in the folder, which then stays.
    pub fn remove(self) -> io::Result<bool> {
        for number in 0..self.count {
            let (name, item) = item(number);
            let path = self.files.join(name);
            let removed = match item {
                Item::Folder => fs::remove_dir(path),
                Item::File { .. } | Item::Link(_) => fs::remove_file(path),
            };
            ignore_missing(removed)?;
        }
        if let Err(error) = ignore_missing(fs::remove_dir(&self.files)) {
            return match error.kind() {
                io::ErrorKind::DirectoryNotEmpty => Ok(true),
                _ => Err(error),
            };
        }
        ignore_missing(fs::remove_file(self.root.join(MARKER)))?;
        fs::remove_dir(&self.root)?;
        Ok(false)
    }

    fn at(root: PathBuf, count: usize) -> Self {
        Self {
            files: root.join(FILES),
            root,
            count,
        }
    }

    fn fill(&self) -> io::Result<()> {
        let holes = self.allows_holes()?;
        for number in 0..self.count {
            let (name, item) = item(number);
            let path = self.files.join(name);
            match item {
                Item::Folder => fs::create_dir(path)?,
                Item::Link(target) => symlink(target, path)?,
                Item::File { size, modified } => {
                    let file = File::create_new(path)?;
                    // The file gets its size without contents, so the folder takes hardly any space.
                    file.set_len(if holes { size } else { size % 1024 })?;
                    file.set_modified(UNIX_EPOCH + Duration::from_secs(modified))?;
                }
            }
        }
        Ok(())
    }

    /// Whether a file can have a size without taking that much space on the disk.
    fn allows_holes(&self) -> io::Result<bool> {
        const SIZE: u64 = 8 << 20;
        let path = self.root.join("probe");
        let file = File::create_new(&path)?;
        let probed = file
            .set_len(SIZE)
            .and_then(|()| file.sync_all())
            .and_then(|()| file.metadata());
        fs::remove_file(path)?;
        Ok(probed?.blocks() * 512 < SIZE / 2)
    }
}

/// A folder of our own with a name that nobody has, readable only for this user.
fn new_folder(parent: &Path) -> io::Result<PathBuf> {
    let mut attempt = 0;
    loop {
        let path = parent.join(format!("nc-bench-{}-{attempt}", process::id()));
        match DirBuilder::new().mode(0o700).create(&path) {
            Ok(()) => return fs::canonicalize(path),
            Err(error) if error.kind() == io::ErrorKind::AlreadyExists && attempt < 100 => {
                attempt += 1;
            }
            Err(error) => return Err(error),
        }
    }
}

fn ignore_missing(result: io::Result<()>) -> io::Result<()> {
    match result {
        Err(error) if error.kind() == io::ErrorKind::NotFound => Ok(()),
        other => other,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use tempfile::tempdir;

    #[test]
    fn makes_the_wanted_number_and_removes_all_of_it() {
        let temp = tempdir().unwrap();
        let folder = TestFolder::make(temp.path(), 1_500).unwrap();
        assert_eq!(fs::read_dir(folder.files()).unwrap().count(), 1_500);
        assert!(!folder.remove().unwrap());
        assert_eq!(fs::read_dir(temp.path()).unwrap().count(), 0);
    }

    #[test]
    fn a_kept_folder_can_be_removed_later() {
        let temp = tempdir().unwrap();
        let kept = TestFolder::make(temp.path(), 50)
            .unwrap()
            .files()
            .to_owned();
        assert!(!TestFolder::reopen(&kept).unwrap().remove().unwrap());
        assert!(!kept.exists());
    }

    #[test]
    fn foreign_files_and_foreign_folders_are_left_alone() {
        let temp = tempdir().unwrap();
        let folder = TestFolder::make(temp.path(), 50).unwrap();
        let foreign = folder.files().join("mine.txt");
        fs::write(&foreign, b"keep me").unwrap();
        assert!(folder.remove().unwrap());
        assert_eq!(fs::read(&foreign).unwrap(), b"keep me");

        assert!(TestFolder::reopen(temp.path()).is_err());
        fs::create_dir(temp.path().join(FILES)).unwrap();
        assert!(TestFolder::reopen(&temp.path().join(FILES)).is_err());
    }
}
