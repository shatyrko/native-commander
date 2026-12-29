use std::ffi::OsString;
use std::path::PathBuf;

pub const HELP: &str = "\
Usage: nc-bench [options]

  --files N       entries in the test folder (default 100000)
  --runs N        repetitions of every measurement (default 9)
  --dir FOLDER    where to make the test folder (default: the folder for temporary files)
  --json          print JSON instead of a table
  --keep          do not remove the test folder; its path is printed
  --use PATH      measure this folder instead of making one; nothing in it is changed
  --make-only     make the test folder, print its path, measure nothing
  --remove PATH   remove a test folder that was kept, and only what nc-bench made in it
  --help          this text
";

#[derive(Debug, PartialEq, Eq)]
pub enum Command {
    Measure,
    Use(PathBuf),
    MakeOnly,
    Remove(PathBuf),
    Help,
}

#[derive(Debug)]
pub struct Args {
    pub command: Command,
    pub files: usize,
    pub runs: usize,
    pub parent: PathBuf,
    pub json: bool,
    pub keep: bool,
}

impl Args {
    pub fn parse(mut words: impl Iterator<Item = OsString>) -> Result<Self, String> {
        let mut args = Self {
            command: Command::Measure,
            files: 100_000,
            runs: 9,
            parent: std::env::temp_dir(),
            json: false,
            keep: false,
        };
        while let Some(word) = words.next() {
            let name = word.to_string_lossy().into_owned();
            let mut value = || words.next().ok_or(format!("{name} needs a value"));
            match name.as_str() {
                "--files" => args.files = number(&name, &value()?)?,
                "--runs" => args.runs = number(&name, &value()?)?,
                "--dir" => args.parent = value()?.into(),
                "--remove" => args.command = Command::Remove(value()?.into()),
                "--use" => args.command = Command::Use(value()?.into()),
                "--make-only" => args.command = Command::MakeOnly,
                "--help" | "-h" => args.command = Command::Help,
                "--json" => args.json = true,
                "--keep" => args.keep = true,
                _ => return Err(format!("unknown option {name}")),
            }
        }
        Ok(args)
    }
}

fn number(name: &str, value: &OsString) -> Result<usize, String> {
    let value = value.to_string_lossy();
    match value.parse() {
        Ok(number) if (1..=10_000_000).contains(&number) => Ok(number),
        _ => Err(format!("{name} needs a number from 1 to 10000000")),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn parse(words: &[&str]) -> Result<Args, String> {
        Args::parse(words.iter().map(OsString::from))
    }

    #[test]
    fn reads_options() {
        let args = parse(&["--files", "500", "--json", "--dir", "/x"]).unwrap();
        assert_eq!(args.command, Command::Measure);
        assert_eq!((args.files, args.json, args.keep), (500, true, false));
        assert_eq!(args.parent, PathBuf::from("/x"));
    }

    #[test]
    fn refuses_what_it_does_not_understand() {
        assert!(parse(&["--files"]).is_err());
        assert!(parse(&["--files", "0"]).is_err());
        assert!(parse(&["--files", "many"]).is_err());
        assert!(parse(&["folder"]).is_err());
    }
}
