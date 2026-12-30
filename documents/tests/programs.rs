//! What is done by other programs. Here they are small scripts, so that it is known what they say.

use std::os::unix::fs::PermissionsExt;
use std::path::Path;
use std::time::{Duration, Instant};

use nc_documents::{Limits, Problem, Wish, languages, read, read_with};

fn script(folder: &Path, name: &str, text: &str) {
    let path = folder.join(name);
    std::fs::write(&path, format!("#!/bin/sh\n{text}\n")).unwrap();
    std::fs::set_permissions(&path, std::fs::Permissions::from_mode(0o755)).unwrap();
}

/// One test for all, because the place where programs are looked for belongs to the whole process.
#[test]
fn printed_pages_and_scans() {
    let temp = tempfile::tempdir().unwrap();
    let programs = temp.path().join("bin");
    std::fs::create_dir(&programs).unwrap();
    let file = temp.path().join("-a.pdf");
    std::fs::write(&file, "%PDF-1.4").unwrap();
    let picture = temp.path().join("a.png");
    std::fs::write(&picture, "x").unwrap();
    // SAFETY: this is the only test in this process, and it has no other threads now.
    unsafe { std::env::set_var("PATH", &programs) };

    assert!(matches!(read(&file, Limits::ALL), Err(Problem::Missing(name)) if name == "pdftohtml"));
    assert!(languages().is_empty());

    let page = r#"<page number="1" height="1000" width="800"><fontspec id="0" size="18" family="A-Bold"/><text top="200" left="50" width="100" height="20" font="0"><b>Title of a page</b></text></page>"#;
    script(
        &programs,
        "pdftohtml",
        &format!("echo '<pdf2xml>{page}{page}</pdf2xml>'"),
    );
    assert!(
        read(&file, Limits::ALL)
            .unwrap()
            .markdown
            .contains("Title of a page")
    );

    script(
        &programs,
        "pdftohtml",
        "echo 'Command Line Error: Incorrect password' >&2; exit 1",
    );
    assert!(matches!(read(&file, Limits::ALL), Err(Problem::Locked)));
    script(&programs, "pdftohtml", "exit 1");
    assert!(matches!(read(&file, Limits::ALL), Err(Problem::Broken)));

    // A scan: two pages without a letter.
    let page = r#"<page number="1" height="1000" width="800"></page>"#;
    script(
        &programs,
        "pdftohtml",
        &format!("echo '<pdf2xml>{page}{page}</pdf2xml>'"),
    );
    assert!(matches!(read(&file, Limits::ALL), Err(Problem::NoText)));
    assert!(matches!(read(&picture, Limits::ALL), Err(Problem::NoText)));
    // It draws a page by writing its number into the file.
    script(
        &programs,
        "pdftoppm",
        "while [ $# -gt 1 ]; do [ \"$1\" = -f ] && page=$2; shift; done; echo $page >$1.pgm",
    );
    let line = |left: &str, text: &str| {
        format!("5\\t1\\t1\\t1\\t1\\t1\\t{left}\\t500\\t300\\t40\\t90\\t{text}\\n")
    };
    script(
        &programs,
        "tesseract",
        &format!(
            "case $1 in --list-langs) printf 'List of available languages in \"/x\" (2):\\neng\\nosd\\nukr\\n'; exit;; esac\n\
             printf 'level\\n1\\t1\\t0\\t0\\t0\\t0\\t0\\t0\\t2000\\t3000\\t-1\\t\\n4\\t1\\t1\\t1\\t1\\t0\\t100\\t500\\t900\\t40\\t-1\\t\\n{}{}'\n\
             read number <$1; printf \"5\\t1\\t1\\t1\\t1\\t3\\t800\\t500\\t50\\t40\\t90\\t$number$6.\\n\"",
            line("100", "Read"),
            line("420", "page")
        ),
    );
    assert_eq!(languages(), ["eng", "ukr"]);
    let mut told = Vec::new();
    let mut go_on = |done, of| {
        if told.last() != Some(&(done, of)) {
            told.push((done, of));
        }
        true
    };
    let mut wish = Wish {
        languages: Some("eng+ukr".to_owned()),
        go_on: &mut go_on,
    };
    assert_eq!(
        read_with(&file, Limits::ALL, &mut wish).unwrap().markdown,
        "Read page 1eng+ukr.\n\nRead page 2eng+ukr.\n"
    );
    assert!(told.ends_with(&[(0, 2), (1, 2)]), "{told:?}");

    // Nobody waits for a program that was stopped.
    script(&programs, "pdftohtml", "exec /bin/sleep 20");
    let start = Instant::now();
    let mut wish = Wish {
        languages: None,
        go_on: &mut |_, _| start.elapsed() < Duration::from_millis(100),
    };
    assert!(matches!(
        read_with(&file, Limits::ALL, &mut wish),
        Err(Problem::Stopped)
    ));
    assert!(start.elapsed() < Duration::from_secs(5));
}
