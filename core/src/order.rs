//! The orders in which a folder can be shown.
//!
//! Entries are stored in name order, folders before files, so the position of an entry (its id) is
//! already its rank by name. Every other order needs only a cheap key and the id to break ties.
//! Ids are unique, so equal keys always come out in name order and no order is ever random.

use std::collections::HashMap;
use std::ops::Range;

use crate::entry::{Entry, Kind};

/// The column to sort by.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum SortKey {
    /// By name, ignoring case, numbers by their value.
    #[default]
    Name,
    /// By size in bytes. Folders have none and stay in name order.
    Size,
    /// By the time of the last change.
    Modified,
    /// By file name extension; links and devices after ordinary files.
    Kind,
}

/// Which end comes first. Folders come before files in both directions.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum Direction {
    /// A to Z, small to large, old to new.
    #[default]
    Ascending,
    /// The other way round. Entries that compare equal still come in name order.
    Descending,
}

/// The ids of all entries in the wanted order. The first `folders` entries are the folders, and
/// `folded_name` gives the name of an id in its folded form.
pub fn sorted_ids<'a>(
    entries: &[Entry],
    folders: usize,
    folded_name: impl Fn(usize) -> &'a str,
    key: SortKey,
    direction: Direction,
) -> Vec<u32> {
    let mut ids = Vec::with_capacity(entries.len());
    for part in [0..folders, folders..entries.len()] {
        match key {
            SortKey::Name => match direction {
                Direction::Ascending => ids.extend(part.map(as_id)),
                Direction::Descending => ids.extend(part.rev().map(as_id)),
            },
            SortKey::Size => push_sorted(&mut ids, part, direction, |id| entries[id].size),
            SortKey::Modified => push_sorted(&mut ids, part, direction, |id| entries[id].modified),
            SortKey::Kind => {
                let ranks = extension_ranks(entries, part.clone(), &folded_name);
                let first = part.start;
                push_sorted(&mut ids, part, direction, |id| {
                    (entries[id].kind as u8, ranks[id - first])
                });
            }
        }
    }
    ids
}

fn push_sorted<K: Ord>(
    ids: &mut Vec<u32>,
    part: Range<usize>,
    direction: Direction,
    key: impl Fn(usize) -> K,
) {
    let mut keyed: Vec<(K, u32)> = part.map(|id| (key(id), as_id(id))).collect();
    match direction {
        Direction::Ascending => keyed.sort_unstable(),
        Direction::Descending => {
            keyed.sort_unstable_by(|a, b| b.0.cmp(&a.0).then_with(|| a.1.cmp(&b.1)));
        }
    }
    ids.extend(keyed.into_iter().map(|(_, id)| id));
}

/// Gives every extension a number in alphabetical order. A folder of 100,000 files has only a few
/// dozen extensions, so sorting these numbers is far cheaper than comparing texts.
fn extension_ranks<'a>(
    entries: &[Entry],
    part: Range<usize>,
    folded_name: impl Fn(usize) -> &'a str,
) -> Vec<u32> {
    let mut numbers: HashMap<&str, u32> = HashMap::new();
    let seen: Vec<u32> = part
        .map(|id| {
            let extension = match entries[id].kind {
                Kind::File => extension(folded_name(id)),
                _ => "",
            };
            let next = as_id(numbers.len());
            *numbers.entry(extension).or_insert(next)
        })
        .collect();

    let mut sorted: Vec<(&str, u32)> = numbers.into_iter().collect();
    sorted.sort_unstable();
    let mut rank_of = vec![0; sorted.len()];
    for (rank, (_, number)) in sorted.into_iter().enumerate() {
        rank_of[number as usize] = as_id(rank);
    }
    seen.into_iter()
        .map(|number| rank_of[number as usize])
        .collect()
}

/// The part after the last dot. A leading dot marks a hidden file and does not start an extension.
pub fn extension(name: &str) -> &str {
    match name.rfind('.') {
        Some(dot) if dot > 0 => &name[dot + 1..],
        _ => "",
    }
}

/// Ids are 32 bits wide; [`crate::Listing`] never holds more entries than that.
pub fn as_id(index: usize) -> u32 {
    debug_assert!(u32::try_from(index).is_ok());
    index as u32
}

#[cfg(test)]
mod tests {
    use super::extension;

    #[test]
    fn extensions() {
        assert_eq!(extension("photo.jpg"), "jpg");
        assert_eq!(extension("backup.tar.gz"), "gz");
        assert_eq!(extension(".bashrc"), "");
        assert_eq!(extension(".config.toml"), "toml");
        assert_eq!(extension("makefile"), "");
        assert_eq!(extension("ends with a dot."), "");
    }
}
