//! The part of Native Commander that does not know about any window.
//!
//! [`Listing`] is one folder read into memory, together with the order and the filter in which it is
//! shown. A front end asks it for one row at a time.
//!
//! [`ops`] is everything that changes files.

mod entry;
mod listing;
mod names;
pub mod ops;
mod order;
mod read;

pub use entry::{Entry, Kind, Target, Timestamp};
pub use listing::Listing;
pub use order::{Direction, SortKey};
pub use read::{ReadOptions, default_threads};
