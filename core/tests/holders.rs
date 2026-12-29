//! Who uses a disk.

use std::time::{Duration, Instant};

use nc_core::{Holder, Whose, who_holds};

fn wait_for(folder: &std::path::Path, name: &str) -> Holder {
    let start = Instant::now();
    loop {
        let found = who_holds(folder);
        if let Some(holder) = found.iter().find(|holder| holder.name == name) {
            return holder.clone();
        }
        assert!(start.elapsed() < Duration::from_secs(10), "{found:?}");
        std::thread::sleep(Duration::from_millis(10));
    }
}

/// On macOS the question is about a whole disk, and the one with the folder for temporary files is in use by
/// half of the system.
#[cfg(target_os = "linux")]
#[test]
fn programs_are_found_by_their_files() {
    use std::fs::{self, File};
    use std::process::{Command, Stdio};

    let folder = tempfile::tempdir().unwrap();
    let folder = fs::canonicalize(folder.path()).unwrap();
    assert_eq!(who_holds(&folder), []);
    fs::write(folder.join("a film"), "x").unwrap();

    // This program itself.
    let open = File::open(folder.join("a film")).unwrap();
    let holders = who_holds(&folder);
    assert_eq!(holders.len(), 1, "{holders:?}");
    assert_eq!(holders[0].whose, Whose::Ours);
    assert_eq!(holders[0].processes, [std::process::id()]);
    assert_eq!(holders[0].files, [folder.join("a film")]);
    drop(open);
    assert_eq!(who_holds(&folder), []);

    // One that works there, twice, and one that reads a file. The file is gone, but still in use.
    let sleep = |_| {
        let mut sleep = Command::new("sleep");
        sleep.arg("60").current_dir(&folder).spawn().unwrap()
    };
    let mut programs: Vec<_> = (0..2).map(sleep).collect();
    let mut tail = Command::new("tail");
    tail.arg("-f").arg("/dev/null");
    tail.stdin(Stdio::from(File::open(folder.join("a film")).unwrap()));
    programs.push(tail.spawn().unwrap());
    // It would keep the file open here too.
    drop(tail);
    fs::remove_file(folder.join("a film")).unwrap();
    let start = Instant::now();
    while wait_for(&folder, "sleep").processes.len() < 2 {
        assert!(start.elapsed() < Duration::from_secs(10));
    }
    let sleep = wait_for(&folder, "sleep");
    assert_eq!(
        (sleep.whose, sleep.files),
        (Whose::Started, vec![folder.clone()])
    );
    assert_eq!(wait_for(&folder, "tail").files, [folder.join("a film")]);
    // A folder with a similar name is something else.
    assert_eq!(who_holds(&folder.with_extension("x")), []);
    for mut program in programs {
        program.kill().unwrap();
        program.wait().unwrap();
    }
    assert_eq!(who_holds(&folder), []);
}

/// There is always somebody on the disk of the system.
#[test]
fn the_disk_of_the_system_is_in_use() {
    let holder = wait_for("/".as_ref(), &own_name());
    assert_eq!(holder.whose, Whose::Ours);
    assert!(holder.processes.contains(&std::process::id()));
}

fn own_name() -> String {
    let holders = who_holds("/".as_ref());
    let own = holders.iter().find(|holder| holder.whose == Whose::Ours);
    own.expect("this program is on it").name.clone()
}
