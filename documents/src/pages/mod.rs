//! Pages of PDF files: a new file out of pages of one or several others, in any order and turned if somebody
//! wants that, and smaller files with the same pages. The old files are only read.

mod build;
mod dots;
mod links;
mod open;
mod placed;
mod shrink;
mod write;

pub use build::{Take, assemble};
pub use open::Pdf;
pub use placed::Spot;
pub use shrink::{Fineness, Shrunk, shrink};
