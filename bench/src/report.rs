//! The results as a table for people and as JSON for programs.

use std::fmt::Write;
use std::time::Duration;

pub struct Report {
    pub entries: usize,
    pub folders: usize,
    pub runs: usize,
    pub lines: Vec<Line>,
}

pub struct Line {
    name: String,
    median: Duration,
    worst: Duration,
}

impl Line {
    pub fn new(name: String, mut times: Vec<Duration>) -> Self {
        times.sort_unstable();
        Self {
            name,
            median: times.get(times.len() / 2).copied().unwrap_or_default(),
            worst: times.last().copied().unwrap_or_default(),
        }
    }
}

impl Report {
    pub fn to_table(&self) -> String {
        let mut out = format!(
            "Core: {} entries ({} folders), {} runs, folder already in the system's memory\n",
            self.entries, self.folders, self.runs
        );
        let _ = writeln!(out, "{:<40}{:>12}{:>12}", "", "median", "worst");
        for line in &self.lines {
            let _ = writeln!(
                out,
                "{:<40}{:>9.2} ms{:>9.2} ms",
                line.name,
                milliseconds(line.median),
                milliseconds(line.worst)
            );
        }
        out
    }

    /// All names are made in this program from plain letters, so nothing has to be escaped.
    pub fn to_json(&self) -> String {
        let lines: Vec<String> = self
            .lines
            .iter()
            .map(|line| {
                format!(
                    "    {{\"name\": \"{}\", \"median_ms\": {:.3}, \"worst_ms\": {:.3}}}",
                    line.name,
                    milliseconds(line.median),
                    milliseconds(line.worst)
                )
            })
            .collect();
        format!(
            "{{\n  \"benchmark\": \"core\",\n  \"system\": \"{}-{}\",\n  \"entries\": {},\n  \
             \"folders\": {},\n  \"runs\": {},\n  \"results\": [\n{}\n  ]\n}}",
            std::env::consts::OS,
            std::env::consts::ARCH,
            self.entries,
            self.folders,
            self.runs,
            lines.join(",\n")
        )
    }
}

fn milliseconds(time: Duration) -> f64 {
    time.as_secs_f64() * 1_000.0
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn median_and_worst() {
        let times = [5, 1, 9, 2, 3].map(Duration::from_millis).to_vec();
        let line = Line::new("x".to_owned(), times);
        assert_eq!(line.median, Duration::from_millis(3));
        assert_eq!(line.worst, Duration::from_millis(9));
    }
}
