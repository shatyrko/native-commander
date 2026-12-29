//! What is measured.

use std::hint::black_box;
use std::io;
use std::path::Path;
use std::time::{Duration, Instant};

use nc_core::{Direction, Listing, ReadOptions, SortKey, default_threads};

use crate::report::{Line, Report};

const SORTS: [(&str, SortKey); 4] = [
    ("name", SortKey::Name),
    ("size", SortKey::Size),
    ("modified", SortKey::Modified),
    ("kind", SortKey::Kind),
];

const FILTERS: [(&str, &str); 4] = [
    ("a letter", "e"),
    ("a word", "report"),
    ("not Latin", "ЗВІТ"),
    ("no match", "zzzz"),
];

pub fn measure(folder: &Path, runs: usize) -> io::Result<Report> {
    let mut lines = Vec::new();

    // Not measured: afterwards the system has the folder in memory for all runs alike.
    let mut listing = Listing::open(folder, ReadOptions::default())?;

    let mut ways = Vec::new();
    if cfg!(target_os = "macos") {
        ways.push((
            "read (many files at once, default)".to_owned(),
            ReadOptions::default(),
        ));
    }
    for count in [1, 2, 4, 8] {
        if count > 1 && count > available_cores() {
            continue;
        }
        let default = if count == default_threads() && !cfg!(target_os = "macos") {
            ", default"
        } else {
            ""
        };
        let plural = if count == 1 { "" } else { "s" };
        ways.push((
            format!("read ({count} thread{plural}{default})"),
            ReadOptions { threads: count },
        ));
    }
    // In turns: while the system is still busy with the new files, all of them have the same trouble.
    let mut times = vec![Vec::with_capacity(runs); ways.len()];
    for _ in 0..runs {
        for ((_, options), times) in ways.iter().zip(&mut times) {
            times.extend(repeat(1, || Listing::open(folder, *options))?);
        }
    }
    for ((name, _), times) in ways.into_iter().zip(times) {
        lines.push(Line::new(name, times));
    }

    for (name, key) in SORTS {
        for (arrow, direction) in [
            ("up", Direction::Ascending),
            ("down", Direction::Descending),
        ] {
            let times = repeat(runs, || {
                listing.sort(key, direction);
                Ok(black_box(listing.len()))
            })?;
            lines.push(Line::new(format!("sort by {name}, {arrow}"), times));
        }
    }
    listing.sort(SortKey::Name, Direction::Ascending);

    for (name, text) in FILTERS {
        let mut times = Vec::with_capacity(runs);
        for _ in 0..runs {
            listing.filter("");
            let start = Instant::now();
            listing.filter(text);
            times.push(start.elapsed());
        }
        lines.push(Line::new(
            format!("filter, {name} ({} rows)", listing.len()),
            times,
        ));
    }
    listing.filter("");

    let rows = listing.len();
    let times = repeat(runs, || {
        for row in 0..rows {
            black_box(listing.row(black_box(row)));
        }
        Ok(())
    })?;
    lines.push(Line::new("look at every row once".to_owned(), times));

    Ok(Report {
        entries: listing.total(),
        folders: listing.total_folders(),
        runs,
        lines,
    })
}

fn available_cores() -> usize {
    std::thread::available_parallelism().map_or(1, usize::from)
}

/// The time of the work without the time of freeing its result.
fn repeat<T>(runs: usize, mut work: impl FnMut() -> io::Result<T>) -> io::Result<Vec<Duration>> {
    (0..runs)
        .map(|_| {
            let start = Instant::now();
            let result = black_box(work()?);
            let time = start.elapsed();
            drop(result);
            Ok(time)
        })
        .collect()
}
