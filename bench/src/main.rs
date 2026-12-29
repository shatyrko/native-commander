//! `nc-bench` makes a folder with many files, measures how fast the core reads, sorts and filters it,
//! and removes the folder again.

mod args;
mod folder;
mod names;
mod report;
mod runs;

use std::error::Error;
use std::process::ExitCode;

use args::{Args, Command};
use folder::TestFolder;
use report::Report;

fn main() -> ExitCode {
    let args = match Args::parse(std::env::args_os().skip(1)) {
        Ok(args) => args,
        Err(message) => {
            eprintln!("nc-bench: {message}\n\n{}", args::HELP);
            return ExitCode::from(2);
        }
    };
    match run(args) {
        Ok(()) => ExitCode::SUCCESS,
        Err(error) => {
            eprintln!("nc-bench: {error}");
            ExitCode::FAILURE
        }
    }
}

fn run(args: Args) -> Result<(), Box<dyn Error>> {
    match &args.command {
        Command::Help => print!("{}", args::HELP),
        Command::Remove(path) => {
            let left = TestFolder::reopen(path)?.remove()?;
            if left {
                eprintln!("Files that nc-bench did not make are still there, so the folder stays.");
            }
        }
        Command::MakeOnly => {
            let folder = make(&args)?;
            println!("{}", folder.files().display());
        }
        Command::Use(path) => print(&runs::measure(path, args.runs)?, &args),
        Command::Measure => {
            let folder = make(&args)?;
            let result = runs::measure(folder.files(), args.runs);
            if args.keep {
                eprintln!("Kept: {}", folder.files().display());
            } else {
                folder.remove()?;
            }
            print(&result?, &args);
        }
    }
    Ok(())
}

fn print(report: &Report, args: &Args) {
    if args.json {
        println!("{}", report.to_json());
    } else {
        print!("{}", report.to_table());
    }
}

fn make(args: &Args) -> Result<TestFolder, Box<dyn Error>> {
    eprintln!("Making a folder with {} entries ...", args.files);
    Ok(TestFolder::make(&args.parent, args.files)?)
}
