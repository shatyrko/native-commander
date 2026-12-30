//! The part of Native Commander that does not know about any window.
//!
//! [`Listing`] is one folder read into memory, together with the order and the filter in which it is
//! shown. [`Tree`] is what a pane shows: a listing, the folders opened inside of it, and the marks. A
//! front end asks it for one row at a time.
//!
//! [`ops`] is everything that changes files. [`archive`] lets archives look like folders. [`terminal`] is a
//! shell and its screen. [`checksums`] tells whether two files are the same.

pub mod archive;
pub mod checksums;
mod digest;
mod disguised;
mod entry;
mod holders;
mod listing;
mod names;
pub mod ops;
mod order;
mod pattern;
mod process;
mod read;
#[cfg(target_os = "macos")]
mod read_bulk;
mod search;
pub mod terminal;
mod tree;
mod visits;

pub use digest::{Digest, FileClass, FileFact, Part, Sum, Summary};
pub use disguised::{LinkTeller, Links, tell_links_with};
pub use entry::{Entry, Kind, LineFound, Target, Timestamp};
pub use holders::{Holder, Whose, who_holds};
pub use listing::Listing;
pub use order::{Direction, SortKey};
pub use pattern::Pattern;
pub use read::{ReadOptions, default_threads};
pub use search::{Kinds, Progress, Query, Search};
pub use tree::{Marks, Tree, TreeRow};
pub use visits::Visits;
