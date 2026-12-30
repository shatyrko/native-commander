//! Writes a document as Markdown.
fn main() {
    let path = std::env::args_os().nth(1).unwrap_or_default();
    match nc_documents::read(path.as_ref(), nc_documents::Limits::LOOK) {
        Ok(document) => print!("{}", document.markdown),
        Err(problem) => eprintln!("{problem}"),
    }
}
