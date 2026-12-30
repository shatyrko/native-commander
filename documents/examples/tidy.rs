//! Writes JSON or XML with better line breaks.
fn main() {
    let path = std::env::args().nth(1).unwrap_or_default();
    let text = std::fs::read_to_string(&path).unwrap_or_default();
    match nc_documents::tidy(&path, &text) {
        Some(tidied) => print!("{tidied}"),
        None => eprintln!("unchanged"),
    }
}
