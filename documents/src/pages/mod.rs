//! Pages of PDF files: a new file out of pages of one or several others, in any order and turned if somebody
//! wants that. The old files are only read.

mod build;
mod links;
mod open;
mod write;

pub use build::{Take, assemble};
pub use open::Pdf;
