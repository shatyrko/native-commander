//! Prints a document as Markdown: `cargo run --example markdown -- FILE [FOLDER FOR THE PICTURES]`.

use std::path::Path;

fn main() {
    let mut words = std::env::args_os().skip(1);
    let Some(file) = words.next() else {
        eprintln!("markdown FILE [FOLDER FOR THE PICTURES]");
        std::process::exit(2);
    };
    match nc_documents::read(Path::new(&file), nc_documents::Limits::ALL) {
        Ok(document) => {
            print!("{}", document.markdown);
            for picture in document.pictures {
                eprintln!("{}: {} bytes", picture.name, picture.bytes.len());
                if let Some(folder) = words.next() {
                    let _ = std::fs::write(Path::new(&folder).join(&picture.name), &picture.bytes);
                }
            }
        }
        Err(problem) => {
            eprintln!("{}: {problem}", Path::new(&file).display());
            std::process::exit(1);
        }
    }
}
