//! What a pane shows: a folder, the folders that were opened inside of it, and the marks.

use std::collections::{HashMap, HashSet};
use std::ffi::{OsStr, OsString};
use std::io;
use std::path::{Path, PathBuf};

use crate::digest::Digest;
use crate::entry::Entry;
use crate::listing::Listing;
use crate::names::fold;
use crate::order::{Direction, SortKey, as_id, extension};
use crate::pattern::Pattern;
use crate::read::ReadOptions;

const NOT_SHOWN: u32 = u32::MAX;

/// A folder with opened folders in it. Each of them is a [`Listing`] of its own; the tree puts them
/// into one list of rows.
///
/// An id names the same entry for as long as the tree lives. The ids of the first folder are the ids
/// of its listing. A folder that is opened later gets the numbers after all others, and they are not
/// used again when it is closed.
#[derive(Debug)]
pub struct Tree {
    /// The first one is the folder of the pane and always there.
    branches: Vec<Branch>,
    key: SortKey,
    direction: Direction,
    filter: String,
    hidden_shown: bool,
    /// Ids in the order in which they are shown. Empty while there is only one branch: then its
    /// listing knows the rows.
    rows: Vec<u32>,
    /// The marks before they were all taken away, to bring them back.
    last_marks: Vec<PathBuf>,
}

#[derive(Debug)]
struct Branch {
    listing: Listing,
    /// The id of its first entry.
    base: u32,
    /// The id of the folder that was opened; `None` for the first branch.
    folder: Option<u32>,
    depth: u8,
    /// `false` after the folder was closed. Its listing is empty then.
    open: bool,
    marked: Vec<bool>,
    row_of: Vec<u32>,
    /// By id inside of the listing: the branch of an opened folder.
    opened: HashMap<u32, usize>,
}

/// One row of a pane.
#[derive(Clone, Copy, Debug)]
pub struct TreeRow<'a> {
    /// Names the entry as long as the tree lives.
    pub id: u32,
    /// What is known about it.
    pub entry: &'a Entry,
    /// 0 for the folder of the pane, 1 for a folder opened in it, and so on.
    pub depth: u8,
    /// Whether this is a folder whose contents are shown below it.
    pub opened: bool,
    /// Whether the person has marked it.
    pub marked: bool,
}

/// How much is marked.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Marks {
    /// All marked entries.
    pub count: usize,
    /// How many of them are folders.
    pub folders: usize,
    /// The bytes of all that have a known size.
    pub bytes: u64,
    /// How many of them lie in an archive.
    pub packed: usize,
}

impl Branch {
    fn new(listing: Listing, base: u32, folder: Option<u32>, depth: u8) -> Self {
        let total = listing.total();
        Self {
            listing,
            base,
            folder,
            depth,
            open: true,
            marked: vec![false; total],
            row_of: Vec::new(),
            opened: HashMap::new(),
        }
    }

    fn entry(&self, local: u32) -> Option<&Entry> {
        self.listing.entry(local)
    }
}

impl Tree {
    /// Reads a folder. See [`Listing::open`].
    pub fn open(path: &Path, options: ReadOptions) -> io::Result<Self> {
        Listing::open(path, options).map(Self::new)
    }

    /// A tree in which no folder is opened yet.
    pub fn new(listing: Listing) -> Self {
        Self {
            branches: vec![Branch::new(listing, 0, None, 0)],
            key: SortKey::Name,
            direction: Direction::Ascending,
            filter: String::new(),
            hidden_shown: true,
            rows: Vec::new(),
            last_marks: Vec::new(),
        }
    }

    /// The folder of the pane, without the folders opened in it.
    pub fn listing(&self) -> &Listing {
        &self.branches[0].listing
    }

    /// The folder alone, to be shown inside of another tree.
    pub fn into_listing(mut self) -> Listing {
        self.branches.swap_remove(0).listing
    }

    /// Changes the order in every opened folder.
    pub fn sort(&mut self, key: SortKey, direction: Direction) {
        (self.key, self.direction) = (key, direction);
        for branch in &mut self.branches {
            branch.listing.sort(key, direction);
        }
        self.update_rows();
    }

    /// Shows only entries whose name contains `text`, and the opened folders that lead to them.
    pub fn filter(&mut self, text: &str) {
        text.clone_into(&mut self.filter);
        for branch in &mut self.branches {
            branch.listing.filter(text);
        }
        self.update_rows();
    }

    /// Shows or leaves out entries whose name starts with a dot.
    pub fn show_hidden(&mut self, shown: bool) {
        self.hidden_shown = shown;
        for branch in &mut self.branches {
            branch.listing.show_hidden(shown);
        }
        self.update_rows();
    }

    /// Shows the contents of a folder below its row. `false` if this is not a folder of this tree or
    /// it is open already.
    pub fn open_folder(&mut self, id: u32, mut listing: Listing) -> bool {
        let Some((index, local)) = self.find_branch(id) else {
            return false;
        };
        let branch = &self.branches[index];
        let depth = branch.depth;
        let is_folder = branch.entry(local).is_some_and(Entry::is_folder_like);
        if !is_folder || branch.opened.contains_key(&local) || depth == u8::MAX {
            return false;
        }
        let last = &self.branches[self.branches.len() - 1];
        let base = u64::from(last.base) + last.marked.len() as u64;
        let Ok(base) =
            u32::try_from(base + listing.total() as u64).map(|end| end - as_id(listing.total()))
        else {
            return false;
        };

        listing.show_hidden(self.hidden_shown);
        listing.filter(&self.filter);
        listing.sort(self.key, self.direction);
        let new = self.branches.len();
        self.branches[index].opened.insert(local, new);
        self.branches
            .push(Branch::new(listing, base, Some(id), depth + 1));
        self.update_rows();
        true
    }

    /// Hides the contents of a folder again, with everything opened and marked in it.
    pub fn close_folder(&mut self, id: u32) -> bool {
        let Some((index, local)) = self.find_branch(id) else {
            return false;
        };
        let Some(closed) = self.branches[index].opened.remove(&local) else {
            return false;
        };
        let mut closing = vec![closed];
        while let Some(index) = closing.pop() {
            let branch = &mut self.branches[index];
            closing.extend(branch.opened.drain().map(|(_, index)| index));
            branch.open = false;
            branch.listing = Listing::from_entries(Vec::new());
            branch.marked.fill(false);
            branch.row_of = Vec::new();
        }
        self.update_rows();
        true
    }

    /// The ids of all opened folders, outer ones before the folders inside of them.
    pub fn opened_folders(&self) -> Vec<u32> {
        let open = self.branches.iter().filter(|branch| branch.open);
        open.filter_map(|branch| branch.folder).collect()
    }

    /// Takes over the order, the filter, the marks and the opened folders of a tree of the same
    /// folder that was read earlier. Entries are the same if they have the same name.
    ///
    /// The opened folders keep what was read then; whoever knows that they changed reads them again.
    pub fn take_over(&mut self, mut old: Tree) {
        self.hidden_shown = old.hidden_shown;
        self.filter.clone_from(&old.filter);
        (self.key, self.direction) = (old.key, old.direction);
        let first = &mut self.branches[0].listing;
        first.show_hidden(self.hidden_shown);
        first.filter(&self.filter);
        first.keep_sizes(&old.branches[0].listing);
        if (self.key, self.direction) != (SortKey::Name, Direction::Ascending) {
            first.sort(self.key, self.direction);
        }

        let marks: Vec<PathBuf> = old.marked_ids().map(|id| old.path(id)).collect();
        // All paths first: they lead through the listings that are taken out below.
        let opened: Vec<(usize, PathBuf)> = (old.branches.iter().enumerate())
            .filter(|(_, branch)| branch.open)
            .filter_map(|(index, branch)| Some((index, old.path(branch.folder?))))
            .collect();
        for (index, path) in opened {
            if let Some(id) = self.find(&path) {
                let empty = Listing::from_entries(Vec::new());
                let listing = std::mem::replace(&mut old.branches[index].listing, empty);
                self.open_folder(id, listing);
            }
        }
        self.mark_paths(&marks);
        self.last_marks = old.last_marks;
        self.update_rows();
    }

    /// Replaces the contents of an opened folder by what was read now, like [`Tree::take_over`].
    pub fn refresh_folder(&mut self, id: u32, listing: Listing) -> bool {
        if !self.describe(id).is_some_and(|row| row.opened) {
            return false;
        }
        let own = self.path(id);
        let mut listing = listing;
        if let Some(index) = (self.find_branch(id))
            .and_then(|(branch, local)| self.branches[branch].opened.get(&local).copied())
        {
            listing.keep_sizes(&self.branches[index].listing);
        }
        let inside = |path: &PathBuf| path.starts_with(&own) && *path != own;
        let marks: Vec<PathBuf> = self
            .marked_ids()
            .map(|id| self.path(id))
            .filter(inside)
            .collect();
        // The folders opened inside of it move over with their contents, outer ones first.
        let opened: Vec<(usize, PathBuf)> = (self.branches.iter().enumerate())
            .filter(|(_, branch)| branch.open)
            .filter_map(|(index, branch)| Some((index, self.path(branch.folder?))))
            .filter(|(_, path)| inside(path))
            .collect();
        let empty = || Listing::from_entries(Vec::new());
        let opened: Vec<(PathBuf, Listing)> = (opened.into_iter())
            .map(|(index, path)| {
                let listing = std::mem::replace(&mut self.branches[index].listing, empty());
                (path, listing)
            })
            .collect();
        self.close_folder(id);
        if !self.open_folder(id, listing) {
            return false;
        }
        for (path, listing) in opened {
            if let Some(id) = self.find(&path) {
                self.open_folder(id, listing);
            }
        }
        self.mark_paths(&marks);
        true
    }

    /// The number of rows that are shown.
    pub fn len(&self) -> usize {
        match self.is_flat() {
            true => self.listing().len(),
            false => self.rows.len(),
        }
    }

    /// Whether no row is shown.
    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }

    /// What is shown in a row.
    pub fn row(&self, row: usize) -> Option<TreeRow<'_>> {
        self.describe(self.id_at(row)?)
    }

    /// What is known about an entry, shown or not.
    pub fn describe(&self, id: u32) -> Option<TreeRow<'_>> {
        let (index, local) = self.find_branch(id)?;
        let branch = &self.branches[index];
        Some(TreeRow {
            id,
            entry: branch.entry(local)?,
            depth: branch.depth,
            opened: branch.opened.contains_key(&local),
            marked: branch.marked[local as usize],
        })
    }

    /// The row in which an entry is shown now.
    pub fn row_of(&self, id: u32) -> Option<usize> {
        let (index, local) = self.find_branch(id)?;
        let branch = &self.branches[index];
        if self.is_flat() {
            return branch.listing.row_of(local);
        }
        match branch.row_of.get(local as usize) {
            None | Some(&NOT_SHOWN) => None,
            Some(&row) => Some(row as usize),
        }
    }

    /// The opened folder in which an entry lies; `None` for an entry of the first folder.
    pub fn parent(&self, id: u32) -> Option<u32> {
        let (index, _) = self.find_branch(id)?;
        self.branches[index].folder
    }

    /// The path of an entry, starting inside of the folder of the pane. Empty for an unknown id.
    pub fn path(&self, id: u32) -> PathBuf {
        let mut names: Vec<&OsStr> = Vec::new();
        let mut next = Some(id);
        while let Some((index, local)) = next.and_then(|id| self.find_branch(id)) {
            let branch = &self.branches[index];
            names.extend(branch.entry(local).map(Entry::name));
            next = branch.folder;
        }
        names.iter().rev().collect()
    }

    /// The entry with this path inside of the folder of the pane.
    pub fn find(&self, path: &Path) -> Option<u32> {
        // What a search has found is one entry with a path of several names.
        let first = &self.branches[0].listing;
        let (mut found, start) = (path.ancestors())
            .filter(|start| !start.as_os_str().is_empty())
            .find_map(|start| Some((first.find(start.as_os_str())?, start)))?;
        for name in path.strip_prefix(start).ok()?.iter() {
            let (branch, local) = self.find_branch(found)?;
            let branch = &self.branches[*self.branches[branch].opened.get(&local)?];
            found = branch.base + branch.listing.find(name)?;
        }
        Some(found)
    }

    /// The first row at or after `from` whose name starts with `text`, going round at the end.
    pub fn find_start(&self, text: &str, from: usize) -> Option<usize> {
        let wanted = fold(text);
        let rows = self.len();
        let starts = |&row: &usize| {
            let id = self.id_at(row);
            let place = id.and_then(|id| self.find_branch(id));
            place.is_some_and(|(index, local)| {
                let listing = &self.branches[index].listing;
                listing.folded_name(local).starts_with(&wanted)
            })
        };
        let from = from.min(rows);
        (from..rows).chain(0..from).find(starts)
    }

    /// Marks or unmarks one entry.
    pub fn mark(&mut self, id: u32, marked: bool) -> bool {
        let Some((index, local)) = self.find_branch(id) else {
            return false;
        };
        let branch = &mut self.branches[index];
        match branch.marked.get_mut(local as usize) {
            Some(mark) if branch.open => *mark = marked,
            _ => return false,
        }
        true
    }

    /// Marks or unmarks the rows from `first` to `last`, both included.
    pub fn mark_rows(&mut self, first: usize, last: usize, marked: bool) {
        for row in first..=last.min(self.len().wrapping_sub(1)) {
            match self.id_at(row) {
                Some(id) => self.mark(id, marked),
                None => break,
            };
        }
    }

    /// Marks every row of the folder of the pane, but not what is shown in opened folders: a marked
    /// folder already stands for its contents.
    pub fn mark_all(&mut self) {
        let branch = &mut self.branches[0];
        for &id in branch.listing.shown_ids() {
            branch.marked[id as usize] = true;
        }
    }

    /// Marks what is not marked and the other way round, in the folder of the pane.
    pub fn mark_opposite(&mut self) {
        self.remember_marks();
        for branch in &mut self.branches[1..] {
            branch.marked.fill(false);
        }
        let branch = &mut self.branches[0];
        for &id in branch.listing.shown_ids() {
            let mark = &mut branch.marked[id as usize];
            *mark = !*mark;
        }
    }

    /// Takes all marks away. [`Tree::mark_again`] brings them back.
    pub fn unmark_all(&mut self) {
        self.remember_marks();
        for branch in &mut self.branches {
            branch.marked.fill(false);
        }
    }

    /// Brings back the marks that were taken away last. `false` if there are none.
    pub fn mark_again(&mut self) -> bool {
        let last = std::mem::take(&mut self.last_marks);
        self.mark_paths(&last);
        self.last_marks = last;
        self.marked_ids().next().is_some()
    }

    /// Marks or unmarks the shown files whose name fits `pattern`, and also folders if wanted.
    /// Returns how many fit. See [`Pattern`] for what can be written.
    pub fn mark_pattern(&mut self, pattern: &str, with_folders: bool, marked: bool) -> usize {
        let pattern = Pattern::new(pattern);
        self.mark_where(marked, |listing, id| {
            let folder = listing.entry(id).is_some_and(Entry::is_folder_like);
            (with_folders || !folder) && pattern.matches(listing.folded_name(id))
        })
    }

    /// Marks or unmarks all shown files with the same extension as this one.
    pub fn mark_same_extension(&mut self, id: u32, marked: bool) -> usize {
        let Some((index, local)) = self.find_branch(id) else {
            return 0;
        };
        let listing = &self.branches[index].listing;
        let is_folder = listing.entry(local).is_none_or(Entry::is_folder_like);
        if is_folder {
            return 0;
        }
        let wanted = extension(listing.folded_name(local)).to_owned();
        self.mark_where(marked, |listing, id| {
            let folder = listing.entry(id).is_none_or(Entry::is_folder_like);
            !folder && extension(listing.folded_name(id)) == wanted
        })
    }

    /// Marks in this folder what the other one does not have, or has in an older or different state.
    /// Doing the same the other way round shows everything in which two panes differ. Folders are
    /// compared by name only.
    pub fn mark_differences(&mut self, other: &Tree) -> usize {
        self.unmark_all();
        let there: HashMap<&OsStr, &Entry> = {
            let listing = other.listing();
            let entries = listing
                .shown_ids()
                .iter()
                .filter_map(|&id| listing.entry(id));
            entries.map(|entry| (entry.name(), entry)).collect()
        };
        self.mark_where(true, |listing, id| {
            let Some(mine) = listing.entry(id) else {
                return false;
            };
            let Some(theirs) = there.get(mine.name()) else {
                return true;
            };
            if mine.is_folder_like() || theirs.is_folder_like() {
                return mine.is_folder_like() != theirs.is_folder_like();
            }
            let seconds = |entry: &Entry| entry.modified.map_or(0, |time| time.seconds);
            // FAT keeps the time in steps of two seconds.
            let same_time = (seconds(mine) - seconds(theirs)).abs() < 2;
            match same_time {
                true => mine.size != theirs.size,
                false => seconds(mine) > seconds(theirs),
            }
        })
    }

    /// How much is marked.
    pub fn marks(&self) -> Marks {
        let mut marks = Marks::default();
        for entry in self.marked_ids().filter_map(|id| self.describe(id)) {
            marks.count += 1;
            marks.folders += usize::from(entry.entry.is_folder_like());
            marks.bytes += entry.entry.size.unwrap_or(0);
            marks.packed += usize::from(entry.entry.packed);
        }
        marks
    }

    /// The marked entries for an operation, in the order of their folder. What lies in a marked
    /// folder is left out, because the folder already stands for it.
    pub fn chosen(&self) -> Vec<u32> {
        let marked: HashSet<u32> = self.marked_ids().collect();
        let inside_marked = |id: u32| {
            let mut parent = self.parent(id);
            while let Some(folder) = parent {
                if marked.contains(&folder) {
                    return true;
                }
                parent = self.parent(folder);
            }
            false
        };
        let mut chosen: Vec<u32> = marked.iter().copied().collect();
        chosen.retain(|&id| !inside_marked(id));
        // A search can find a folder and also what lies in it.
        let is_found = |id: &u32| {
            (self.describe(*id)).is_some_and(|row| !row.entry.display_place().is_empty())
        };
        if chosen.iter().any(is_found) {
            let paths: HashSet<PathBuf> = chosen.iter().map(|&id| self.path(id)).collect();
            chosen.retain(|&id| {
                let path = self.path(id);
                !path
                    .ancestors()
                    .skip(1)
                    .any(|folder| paths.contains(folder))
            });
        }
        chosen.sort_unstable();
        chosen
    }

    /// Takes over how large folders are, from somebody who counts or has counted that for this folder. Returns
    /// whether something is new. The rows stay where they are, also if they are sorted by size: nobody could
    /// follow them while numbers grow. Sort again at the end.
    pub fn take_sizes(&mut self, digest: &Digest) -> bool {
        let mut is_new = false;
        for index in 0..self.branches.len() {
            if !self.branches[index].open {
                continue;
            }
            let folder = self.branches[index].folder.map(|id| self.path(id));
            let size = |name: &OsStr| {
                let sum = match &folder {
                    Some(folder) => digest.sum_of(folder.join(name).as_os_str()),
                    None => digest.sum_of(name),
                };
                Some(sum?.bytes)
            };
            is_new |= self.branches[index].listing.take_sizes(size);
        }
        is_new
    }

    fn mark_where(&mut self, marked: bool, wanted: impl Fn(&Listing, u32) -> bool) -> usize {
        let branch = &mut self.branches[0];
        let mut count = 0;
        for &id in branch.listing.shown_ids() {
            if wanted(&branch.listing, id) {
                branch.marked[id as usize] = marked;
                count += 1;
            }
        }
        count
    }

    fn remember_marks(&mut self) {
        let marks: Vec<PathBuf> = self.marked_ids().map(|id| self.path(id)).collect();
        if !marks.is_empty() {
            self.last_marks = marks;
        }
    }

    fn mark_paths(&mut self, paths: &[PathBuf]) {
        if paths.is_empty() {
            return;
        }
        // Looking for each of 100,000 names in 100,000 entries would take minutes.
        let whole: HashSet<&OsStr> = paths.iter().map(|path| path.as_os_str()).collect();
        let parts: HashSet<(Option<OsString>, &OsStr)> = paths
            .iter()
            .filter_map(|path| {
                let folder = path
                    .parent()
                    .filter(|folder| !folder.as_os_str().is_empty());
                Some((folder.map(|f| f.as_os_str().to_owned()), path.file_name()?))
            })
            .collect();
        for index in 0..self.branches.len() {
            if !self.branches[index].open {
                continue;
            }
            let folder = self.branches[index].folder.map(|id| self.path(id));
            let folder = folder.map(PathBuf::into_os_string);
            let branch = &mut self.branches[index];
            for (local, mark) in branch.marked.iter_mut().enumerate() {
                if let Some(entry) = branch.listing.entry(as_id(local)) {
                    *mark |= match &folder {
                        None => whole.contains(entry.name()),
                        Some(_) => parts.contains(&(folder.clone(), entry.name())),
                    };
                }
            }
        }
    }

    fn marked_ids(&self) -> impl Iterator<Item = u32> {
        self.branches.iter().flat_map(|branch| {
            let marked = branch
                .marked
                .iter()
                .enumerate()
                .filter(|(_, marked)| **marked);
            marked.map(|(local, _)| branch.base + as_id(local))
        })
    }

    fn is_flat(&self) -> bool {
        self.branches[0].opened.is_empty()
    }

    fn id_at(&self, row: usize) -> Option<u32> {
        match self.is_flat() {
            true => self.listing().shown_ids().get(row).copied(),
            false => self.rows.get(row).copied(),
        }
    }

    /// The branch of an id and the id inside of its listing.
    fn find_branch(&self, id: u32) -> Option<(usize, u32)> {
        let index = self.branches.partition_point(|branch| branch.base <= id) - 1;
        // Empty branches share their base with the next one, which is then found instead.
        let branch = &self.branches[index];
        let local = id - branch.base;
        (branch.open && (local as usize) < branch.marked.len()).then_some((index, local))
    }

    fn update_rows(&mut self) {
        self.rows.clear();
        if self.is_flat() {
            return;
        }
        let shown = self.shown_in_branches();
        for (branch, shown) in self.branches.iter_mut().zip(&shown) {
            branch.row_of.clear();
            branch.row_of.resize(shown.len(), NOT_SHOWN);
        }

        // Where to go on in each folder that is being written, the innermost last.
        let mut at = vec![(0, 0)];
        while let Some((index, next)) = at.pop() {
            let branch = &self.branches[index];
            let order = branch.listing.ordered_ids();
            let Some(&local) = order.get(next) else {
                continue;
            };
            at.push((index, next + 1));
            if !shown[index][local as usize] {
                continue;
            }
            if let Some(&inner) = branch.opened.get(&local) {
                at.push((inner, 0));
            }
            let id = branch.base + local;
            self.branches[index].row_of[local as usize] = as_id(self.rows.len());
            self.rows.push(id);
        }
    }

    /// By branch and entry: whether it gets a row. An opened folder that the filter would hide stays
    /// if something in it is shown.
    fn shown_in_branches(&self) -> Vec<Vec<bool>> {
        let mut shown: Vec<Vec<bool>> = Vec::with_capacity(self.branches.len());
        for branch in &self.branches {
            let ids = 0..as_id(branch.listing.total());
            shown.push(ids.map(|id| branch.listing.row_of(id).is_some()).collect());
        }
        // Inner folders come after the folders in which they lie.
        for (index, branch) in self.branches.iter().enumerate().skip(1).rev() {
            let outer = branch.folder.and_then(|id| self.find_branch(id));
            if let (true, Some((outer, local))) = (branch.open, outer) {
                let leads_somewhere = shown[index].contains(&true);
                let allowed = self.branches[outer].listing.passes_hidden(local);
                shown[outer][local as usize] |= leads_somewhere && allowed;
            }
        }
        shown
    }
}
