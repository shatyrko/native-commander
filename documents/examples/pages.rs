//! Makes a PDF file out of pages of others: `pages new.pdf one.pdf:1-3,7 two.pdf three.pdf:5+1`. `+1` turns a
//! page to the right. `PASSWORD` opens locked files.

use std::{env, fs, path::Path};

use nc_documents::{Pdf, Take, assemble};

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let mut words = env::args().skip(1);
    let new = words.next().ok_or("the name of the new file is missing")?;
    let password = env::var("PASSWORD").unwrap_or_default();
    let mut pdfs = Vec::new();
    let mut takes = Vec::new();
    for word in words {
        let (file, pages) = match word.rsplit_once(':') {
            Some((file, pages)) => (file.to_owned(), pages.to_owned()),
            None => (word, String::new()),
        };
        let pdf = Pdf::open(Path::new(&file), &password)?;
        let source = pdfs.len();
        let all = format!("1-{}", pdf.page_count());
        for part in if pages.is_empty() { &all } else { &pages }.split(',') {
            let (range, turns) = part.split_once('+').unwrap_or((part, "0"));
            let (first, last) = range.split_once('-').unwrap_or((range, range));
            let (first, last): (usize, usize) = (first.parse()?, last.parse()?);
            let mut numbers: Vec<usize> = (first.min(last)..=first.max(last)).collect();
            if first > last {
                numbers.reverse();
            }
            for number in numbers {
                takes.push(Take {
                    source,
                    page: number.checked_sub(1).ok_or("the first page is 1")?,
                    turns: turns.parse()?,
                });
            }
        }
        pdfs.push(pdf);
    }
    let sources: Vec<&Pdf> = pdfs.iter().collect();
    fs::write(new, assemble(&sources, &takes, &mut || true)?)?;
    Ok(())
}
