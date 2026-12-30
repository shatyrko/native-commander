//! Makes a PDF file smaller: `shrink old.pdf new.pdf DOTS QUALITY`. `PASSWORD` opens locked files.

use std::{env, fs, path::Path, time::Instant};

use nc_documents::{Fineness, Pdf, shrink};

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let words: Vec<String> = env::args().skip(1).collect();
    let [old, new, dots, quality] = &words[..] else {
        return Err("shrink old.pdf new.pdf DOTS QUALITY".into());
    };
    let password = env::var("PASSWORD").unwrap_or_default();
    let started = Instant::now();
    let pdf = Pdf::open(Path::new(old), &password)?;
    let fineness = Fineness {
        dots: dots.parse()?,
        quality: quality.parse()?,
    };
    let made = shrink(&pdf, fineness, &mut || true)?;
    println!(
        "{} -> {} bytes, {} pictures, {} ms, {:?}",
        fs::metadata(old)?.len(),
        made.bytes.len(),
        made.pictures,
        started.elapsed().as_millis(),
        made.example
    );
    fs::write(new, made.bytes)?;
    Ok(())
}
