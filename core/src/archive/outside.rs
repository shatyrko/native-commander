//! Files from archives for other programs, which can only read what is on the disk.
//!
//! Such a program gets paths first and reads the files later, or never. So [`places_outside`] says at once where
//! the files are going to be, and [`give_out`] puts them there when somebody wants them.

use std::cell::Cell;
use std::collections::hash_map::DefaultHasher;
use std::collections::{BTreeMap, BTreeSet, HashMap};
use std::ffi::OsStr;
use std::fs::{self, DirBuilder, File, OpenOptions, Permissions};
use std::hash::{Hash, Hasher};
use std::io::{self, Read};
use std::os::unix::fs::{DirBuilderExt, OpenOptionsExt, PermissionsExt, symlink};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

use super::{
    GoOn, Index, Stamp, Trouble, came_from, index_once, read_files, set_time, split, stays_inside,
};
use crate::entry::Kind;

/// Where [`give_out`] will put copies of these files and folders. What is in no archive needs no copy and keeps
/// its path. It asks the disk about each path, but does not read any archive.
pub fn places_outside(paths: &[PathBuf], to: &Path) -> Vec<PathBuf> {
    let place = |path: &PathBuf| match in_archive(path, to) {
        Some(wanted) => wanted.place,
        None => path.clone(),
    };
    paths.iter().map(place).collect()
}

/// Copies files and folders out of their archives, to the places of [`places_outside`]. What is there already
/// is not copied again. A place has everything or nothing: other programs may look at it at any time.
///
/// All together may not have more than `largest` bytes. Links that lead out of a folder are left out.
pub fn give_out(
    paths: &[PathBuf],
    to: &Path,
    largest: u64,
    go_on: &mut dyn FnMut() -> bool,
) -> Result<(), Trouble> {
    let mut archives: BTreeMap<PathBuf, Vec<Wanted>> = BTreeMap::new();
    for wanted in paths.iter().filter_map(|path| in_archive(path, to)) {
        if fs::symlink_metadata(&wanted.place).is_err() {
            let archive = wanted.archive.clone();
            archives.entry(archive).or_default().push(wanted);
        }
    }
    let mut left = largest;
    for (archive, wanted) in archives {
        let index = index_once(&archive, &mut |_| go_on())?;
        let unfinished = Unfinished::new(to)?;
        let mut tree = Tree::new(&index);
        for (number, one) in wanted.iter().enumerate() {
            let id = index.find(&one.inside).ok_or(Trouble::Missing)?;
            // Without the rest of the archive a link leads nowhere.
            let id = index.resolve(id).ok_or(Trouble::Missing)?;
            let folder = unfinished.0.join(number.to_string());
            make_folder(&folder)?;
            tree.add(id, folder.join(name_of(&one.place)))?;
        }
        left = left.checked_sub(tree.bytes).ok_or(Trouble::TooLarge)?;
        tree.fill(&mut left, go_on)?;
        for (number, one) in wanted.iter().enumerate() {
            let folder = unfinished.0.join(number.to_string());
            make_folder(one.place.parent().unwrap_or(to))?;
            let moved = fs::rename(folder.join(name_of(&one.place)), &one.place);
            // Somebody else may have been quicker with the same.
            if moved.is_err() && fs::symlink_metadata(&one.place).is_err() {
                moved?;
            }
        }
    }
    Ok(())
}

fn name_of(place: &Path) -> &OsStr {
    place.file_name().unwrap_or_default()
}

/// Nobody else may look into it.
fn make_folder(path: &Path) -> io::Result<()> {
    DirBuilder::new().recursive(true).mode(0o700).create(path)
}

/// Something in an archive that is to come out.
struct Wanted {
    archive: PathBuf,
    inside: PathBuf,
    place: PathBuf,
}

fn in_archive(path: &Path, to: &Path) -> Option<Wanted> {
    let (archive, inside) = split(path)?;
    let name = inside.file_name()?;
    // Another state of the archive is another archive.
    let mut state = DefaultHasher::new();
    (&archive, Stamp::of(&archive).ok()?, &inside).hash(&mut state);
    let place = to.join(format!("{:016x}", state.finish())).join(name);
    Some(Wanted {
        archive,
        place,
        inside,
    })
}

/// A folder for what is not complete. It goes at the end, whatever happens.
struct Unfinished(PathBuf);

impl Unfinished {
    fn new(to: &Path) -> io::Result<Self> {
        static COUNT: AtomicU64 = AtomicU64::new(0);
        let number = COUNT.fetch_add(1, Ordering::Relaxed);
        let path = to.join(format!(".{}-{number}.unfinished", std::process::id()));
        make_folder(&path)?;
        Ok(Self(path))
    }
}

impl Drop for Unfinished {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

/// What comes out of one archive: folders and links are made at once, files in the order of the archive.
struct Tree<'a> {
    index: &'a Index,
    /// By the entry with the contents. Several names can stand for the same.
    files: HashMap<u32, Vec<(u32, PathBuf)>>,
    bytes: u64,
}

impl<'a> Tree<'a> {
    fn new(index: &'a Index) -> Self {
        Self {
            index,
            files: HashMap::new(),
            bytes: 0,
        }
    }

    fn add(&mut self, id: u32, path: PathBuf) -> io::Result<()> {
        // How many folders lie between it and the one that a person has chosen.
        let mut open = vec![(id, path, 0)];
        while let Some((id, path, depth)) = open.pop() {
            let node = self.index.node(id);
            match (node.kind, node.entry, &node.link) {
                (Kind::Folder, ..) => {
                    make_folder(&path)?;
                    for &child in self.index.children(id) {
                        let path = path.join(&self.index.node(child).name);
                        open.push((child, path, depth + 1));
                    }
                }
                (Kind::File, Some(entry), _) => {
                    let names = self.files.entry(entry).or_default();
                    if names.is_empty() {
                        self.bytes = self.bytes.saturating_add(node.size.unwrap_or(0));
                    }
                    names.push((id, path));
                }
                (Kind::Symlink, _, Some(link)) if depth > 0 && stays_inside(link, depth - 1) => {
                    symlink(link, &path)?;
                }
                _ => {}
            }
        }
        Ok(())
    }

    /// `left`: how many more bytes are allowed if the archive says less than the truth.
    fn fill(&self, left: &mut u64, go_on: &mut dyn FnMut() -> bool) -> Result<(), Trouble> {
        let wanted: BTreeSet<u32> = self.files.keys().copied().collect();
        // One file less would be a lie, so the first trouble ends it.
        let trouble = Cell::new(None);
        let is_over = Cell::new(false);
        let go_on: &mut GoOn<'_> = &mut |_| !is_over.get() && go_on();
        let result = read_files(self.index, &wanted, go_on, &mut |entry, from| {
            let result = match is_over.get() {
                true => Err(Trouble::Stopped),
                false => self.write(&self.files[&entry], from, left),
            };
            if let (Err(error), false) = (&result, is_over.replace(result.is_err())) {
                trouble.set(Some(error.clone()));
            }
            result.map_err(io::Error::from)
        });
        match trouble.take() {
            Some(trouble) => Err(trouble),
            None => result.map(|_| ()),
        }
    }

    fn write(
        &self,
        names: &[(u32, PathBuf)],
        from: &mut dyn Read,
        left: &mut u64,
    ) -> Result<(), Trouble> {
        let Some(((id, first), others)) = names.split_first() else {
            return Ok(());
        };
        let node = self.index.node(*id);
        let promised = node.size.unwrap_or(0);
        let mut file = OpenOptions::new()
            .write(true)
            .create_new(true)
            .mode(0o600)
            .open(first)?;
        let most = promised.saturating_add(*left);
        let count = match io::copy(&mut from.take(most.saturating_add(1)), &mut file) {
            Ok(count) => count,
            Err(error) => {
                return Err(match error.downcast::<Trouble>() {
                    Ok(trouble) => trouble,
                    Err(error) => error.into(),
                });
            }
        };
        if count > most {
            return Err(Trouble::TooLarge);
        }
        *left -= count.saturating_sub(promised);
        if count < promised {
            // A hole at the end.
            file.set_len(promised)?;
        }
        self.finish(&file, *id)?;
        for (id, path) in others {
            fs::copy(first, path)?;
            self.finish(&File::options().write(true).open(path)?, *id)?;
        }
        Ok(())
    }

    fn finish(&self, file: &File, id: u32) -> io::Result<()> {
        let node = self.index.node(id);
        // Not every format knows the permissions.
        let mode = if node.mode == 0 { 0o644 } else { node.mode };
        file.set_permissions(Permissions::from_mode((mode & 0o755) | 0o600))?;
        set_time(file, node.modified);
        came_from(&self.index.path, file);
        Ok(())
    }
}
