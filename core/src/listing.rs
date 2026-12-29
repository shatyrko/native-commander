//! One folder in memory, with the order and the filter in which it is shown.

use std::collections::HashMap;
use std::ffi::OsStr;
use std::io;
use std::path::Path;

use crate::entry::Entry;
use crate::names::{fold, fold_into, natural_key_into};
use crate::order::{Direction, SortKey, as_id, sorted_ids};
use crate::read::{ReadOptions, read_folder};

/// Marks an entry that the filter hides in `Listing::row_of_id`.
const HIDDEN: u32 = u32::MAX;

/// One folder as it was when it was read. It does not follow later changes on the disk.
///
/// Rows are what is shown now: they change with every sort and filter. An id names the same entry
/// for as long as the listing lives, so a front end keeps its cursor on an id.
#[derive(Debug)]
pub struct Listing {
    /// In name order, folders first. The index is the id.
    entries: Vec<Entry>,
    folders: usize,
    complete: bool,
    folded: FoldedNames,

    /// All ids in the current order.
    order: Vec<u32>,
    filter: String,
    hidden_shown: bool,
    /// By id: whether the name contains `filter`.
    matches: Vec<bool>,
    /// The ids that are shown: `order` without those that do not match.
    rows: Vec<u32>,
    /// By id: the row in which it is shown, or `HIDDEN`.
    row_of_id: Vec<u32>,
}

impl Listing {
    /// Reads a folder and puts it in name order.
    ///
    /// This may take long (a slow disk, a network folder), so it does not belong on the thread that
    /// draws the window. It fails only if the folder itself cannot be read: an entry whose details
    /// are not accessible is listed without them.
    pub fn open(path: &Path, options: ReadOptions) -> io::Result<Self> {
        let folder = read_folder(path, options)?;
        let mut listing = Self::from_entries(folder.entries);
        listing.complete = folder.complete;
        Ok(listing)
    }

    /// A listing of entries that are already known, in name order.
    pub fn from_entries(mut entries: Vec<Entry>) -> Self {
        entries.truncate(HIDDEN as usize);
        let (entries, folded) = in_name_order(entries);
        let folders = entries.partition_point(Entry::is_folder_like);
        let order: Vec<u32> = (0..entries.len()).map(as_id).collect();
        Self {
            folders,
            complete: true,
            folded,
            filter: String::new(),
            hidden_shown: true,
            matches: vec![true; entries.len()],
            rows: order.clone(),
            row_of_id: order.clone(),
            order,
            entries,
        }
    }

    /// Changes the order of the rows. The filter stays.
    pub fn sort(&mut self, key: SortKey, direction: Direction) {
        let name = |id| self.folded.get(id);
        self.order = sorted_ids(&self.entries, self.folders, name, key, direction);
        self.update_rows();
    }

    /// Shows only entries whose name contains `text`, ignoring case. An empty text shows everything.
    pub fn filter(&mut self, text: &str) {
        let wanted = fold(text);
        // Typing one more letter can only hide rows, so names that are already hidden are skipped.
        let narrows = wanted.contains(&self.filter);
        for (id, matches) in self.matches.iter_mut().enumerate() {
            if *matches || !narrows {
                *matches = self.folded.get(id).contains(&wanted);
            }
        }
        self.filter = wanted;
        self.update_rows();
    }

    /// Shows or leaves out entries whose name starts with a dot. At first they are shown.
    pub fn show_hidden(&mut self, shown: bool) {
        if self.hidden_shown != shown {
            self.hidden_shown = shown;
            self.update_rows();
        }
    }

    /// The number of rows that are shown.
    pub fn len(&self) -> usize {
        self.rows.len()
    }

    /// Whether no row is shown.
    pub fn is_empty(&self) -> bool {
        self.rows.is_empty()
    }

    /// The number of entries in the folder, shown or not.
    pub fn total(&self) -> usize {
        self.entries.len()
    }

    /// How many entries of the folder are folders or links to folders.
    pub fn total_folders(&self) -> usize {
        self.folders
    }

    /// `false` if the system stopped with an error in the middle of the folder, so entries may be missing.
    pub fn is_complete(&self) -> bool {
        self.complete
    }

    /// The entry in a row, with its id.
    pub fn row(&self, row: usize) -> Option<(u32, &Entry)> {
        let id = *self.rows.get(row)?;
        Some((id, self.entries.get(id as usize)?))
    }

    /// The row in which an entry is shown now; `None` if the filter hides it.
    pub fn row_of(&self, id: u32) -> Option<usize> {
        match self.row_of_id.get(id as usize) {
            None | Some(&HIDDEN) => None,
            Some(&row) => Some(row as usize),
        }
    }

    /// The entry with this id, shown or not.
    pub fn entry(&self, id: u32) -> Option<&Entry> {
        self.entries.get(id as usize)
    }

    /// The id of the entry with exactly this name.
    pub fn find(&self, name: &OsStr) -> Option<u32> {
        let index = self.entries.iter().position(|entry| entry.name() == name)?;
        Some(as_id(index))
    }

    /// The name in the form in which names are compared and searched.
    pub(crate) fn folded_name(&self, id: u32) -> &str {
        self.folded.get(id as usize)
    }

    /// The ids that are shown, in the order of the rows.
    pub(crate) fn shown_ids(&self) -> &[u32] {
        &self.rows
    }

    /// All ids in the current order, also of entries that are not shown.
    pub(crate) fn ordered_ids(&self) -> &[u32] {
        &self.order
    }

    /// Whether the entry would be shown if there were no filter.
    pub(crate) fn passes_hidden(&self, id: u32) -> bool {
        self.hidden_shown || !self.entries[id as usize].hidden
    }

    /// Stores the sizes of folders, which only somebody who has walked through them knows. `size` is asked for
    /// each folder and may not know it. Returns whether something is new. The order stays.
    pub(crate) fn take_sizes(&mut self, size: impl Fn(&OsStr) -> Option<u64>) -> bool {
        let mut is_new = false;
        for entry in &mut self.entries[..self.folders] {
            let known = size(entry.name());
            if known.is_some() && known != entry.size {
                entry.size = known;
                is_new = true;
            }
        }
        is_new
    }

    /// Takes the sizes of the folders over from a listing that was read earlier, except of folders in which
    /// something came or went since.
    pub(crate) fn keep_sizes(&mut self, old: &Listing) {
        let sizes: HashMap<&OsStr, _> = (old.entries[..old.folders].iter())
            .filter_map(|entry| Some((entry.name(), (entry.size?, entry.modified))))
            .collect();
        if sizes.is_empty() {
            return;
        }
        for entry in &mut self.entries[..self.folders] {
            if let Some(&(size, modified)) = sizes.get(entry.name()) {
                if modified == entry.modified {
                    entry.size = Some(size);
                }
            }
        }
    }

    fn update_rows(&mut self) {
        self.rows.clear();
        self.row_of_id.fill(HIDDEN);
        for &id in &self.order {
            let hidden = !self.hidden_shown && self.entries[id as usize].hidden;
            if self.matches[id as usize] && !hidden {
                self.row_of_id[id as usize] = as_id(self.rows.len());
                self.rows.push(id);
            }
        }
    }
}

/// All names in their folded form, by id, in one piece of memory: a filter reads every one of them.
#[derive(Debug, Default)]
struct FoldedNames {
    text: String,
    /// Where each name ends; it starts where the one before ends.
    ends: Vec<usize>,
}

impl FoldedNames {
    fn get(&self, index: usize) -> &str {
        let start = match index {
            0 => 0,
            _ => self.ends[index - 1],
        };
        &self.text[start..self.ends[index]]
    }

    fn push(&mut self, add: impl FnOnce(&mut String)) {
        add(&mut self.text);
        self.ends.push(self.text.len());
    }
}

/// Sorts by name, folders first, and returns the folded names in the same order.
fn in_name_order(entries: Vec<Entry>) -> (Vec<Entry>, FoldedNames) {
    struct Key {
        is_file: bool,
        /// The first bytes of the full key as a number: enough to decide most comparisons.
        start: u64,
        from: usize,
        to: usize,
        index: usize,
    }

    let mut folded = FoldedNames::default();
    let mut bytes = Vec::new();
    let mut keys = Vec::with_capacity(entries.len());
    for (index, entry) in entries.iter().enumerate() {
        folded.push(|text| fold_into(entry.display_name(), text));
        let from = bytes.len();
        natural_key_into(folded.get(index), &mut bytes);
        keys.push(Key {
            is_file: !entry.is_folder_like(),
            start: first_bytes(&bytes[from..]),
            from,
            to: bytes.len(),
            index,
        });
    }

    keys.sort_unstable_by(|a, b| {
        a.is_file
            .cmp(&b.is_file)
            .then_with(|| a.start.cmp(&b.start))
            .then_with(|| bytes[a.from..a.to].cmp(&bytes[b.from..b.to]))
            .then_with(|| {
                // "a.txt" and "A.txt", or "1" and "01": different files with equal keys.
                let (a, b) = (&entries[a.index], &entries[b.index]);
                a.name().cmp(b.name())
            })
    });

    let mut sorted_names = FoldedNames {
        text: String::with_capacity(folded.text.len()),
        ends: Vec::with_capacity(entries.len()),
    };
    let mut unsorted: Vec<Option<Entry>> = entries.into_iter().map(Some).collect();
    let mut sorted = Vec::with_capacity(unsorted.len());
    for key in &keys {
        sorted_names.push(|text| text.push_str(folded.get(key.index)));
        sorted.extend(unsorted[key.index].take());
    }
    (sorted, sorted_names)
}

fn first_bytes(key: &[u8]) -> u64 {
    let mut start = [0; 8];
    let length = key.len().min(8);
    start[..length].copy_from_slice(&key[..length]);
    u64::from_be_bytes(start)
}
