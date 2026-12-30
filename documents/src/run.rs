//! Other programs that do a part of the work. They read a file and say something, and can be stopped at any time.

use std::io::{self, Read};
use std::path::Path;
use std::process::{Child, Command, Stdio};
use std::thread;
use std::time::Duration;

use crate::Problem;

/// How often somebody is asked whether to go on.
const PAUSE: Duration = Duration::from_millis(25);

/// What a program said.
pub(crate) struct Said {
    pub out: Vec<u8>,
    pub errors: String,
    pub is_fine: bool,
}

fn listen(from: Option<impl Read + Send + 'static>, most: u64) -> thread::JoinHandle<Vec<u8>> {
    thread::spawn(move || {
        let mut bytes = Vec::new();
        if let Some(mut from) = from {
            let _ = from.by_ref().take(most).read_to_end(&mut bytes);
            // It must not wait for somebody to take the rest.
            let _ = io::copy(&mut from, &mut io::sink());
        }
        bytes
    })
}

fn end(child: &mut Child) {
    let _ = child.kill();
    let _ = child.wait();
}

/// Runs a program to its end. `name` is only for the message if it is not there.
pub(crate) fn run(command: &mut Command, go_on: &mut dyn FnMut() -> bool) -> Result<Said, Problem> {
    let name = Path::new(command.get_program())
        .file_name()
        .unwrap_or_default()
        .to_string_lossy()
        .into_owned();
    let mut child = command
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        // Messages are compared with known words.
        .env("LC_ALL", "C.UTF-8")
        .spawn()
        .map_err(|error| match error.kind() {
            io::ErrorKind::NotFound => Problem::Missing(name),
            _ => Problem::System(error),
        })?;
    let out = listen(child.stdout.take(), crate::LONGEST * 4);
    let errors = listen(child.stderr.take(), 64 * 1024);
    let status = loop {
        match child.try_wait() {
            Ok(Some(status)) => break status,
            Ok(None) if go_on() => thread::sleep(PAUSE),
            Ok(None) => {
                end(&mut child);
                return Err(Problem::Stopped);
            }
            Err(error) => {
                end(&mut child);
                return Err(Problem::System(error));
            }
        }
    };
    Ok(Said {
        out: out.join().unwrap_or_default(),
        errors: String::from_utf8_lossy(&errors.join().unwrap_or_default()).into_owned(),
        is_fine: status.success(),
    })
}
