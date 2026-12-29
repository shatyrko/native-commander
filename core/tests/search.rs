//! Looking for files in real folders.

use std::fs::{self, File, Permissions};
use std::os::unix::fs::{PermissionsExt, symlink};
use std::path::{Path, PathBuf};
use std::process::Command;
use std::thread;
use std::time::{Duration, Instant, UNIX_EPOCH};

use nc_core::{Direction, Kinds, Listing, Query, ReadOptions, Search, SortKey, Tree};
use tempfile::{TempDir, tempdir};

/// A small project: sources, pictures, something hidden and something that git ignores.
fn project() -> TempDir {
    let temp = tempdir().unwrap();
    let path = temp.path();
    for folder in ["src/ui", "docs", "target/debug", ".git", ".cache"] {
        fs::create_dir_all(path.join(folder)).unwrap();
    }
    for (name, text) in [
        ("README.md", "# Harbour\nBoats and Ships\n"),
        (
            "src/main.rs",
            "fn main() {\n    let boat = 1;\n    let boats = 2;\n}\n",
        ),
        ("src/ui/window.rs", "// nothing\n"),
        ("src/ui/Boat.PNG", "\0picture of a boat"),
        ("docs/boat.txt", "Лодка у причала\n"),
        ("docs/archive.tar.gz", "x"),
        ("target/debug/boat", "boat"),
        (".cache/boat.tmp", "boat"),
        (".gitignore", "target\n"),
    ] {
        fs::write(path.join(name), text).unwrap();
    }
    temp
}

fn named(text: &str) -> Query {
    Query {
        name: text.to_owned(),
        ..Query::default()
    }
}

fn containing(text: &str) -> Query {
    Query {
        contents: text.to_owned(),
        ..Query::default()
    }
}

fn finish(search: &Search) {
    let start = Instant::now();
    while search.progress().running {
        assert!(start.elapsed() < Duration::from_secs(20), "it never ends");
        thread::sleep(Duration::from_millis(1));
    }
}

fn paths(search: &Search) -> Vec<String> {
    let listing = search.listing();
    let mut paths: Vec<String> = (0..listing.len())
        .map(|row| listing.row(row).unwrap().1.name().to_string_lossy().into())
        .collect();
    paths.sort();
    paths
}

fn find(folder: &Path, query: &Query) -> Vec<String> {
    let search = Search::start(folder, query).unwrap();
    finish(&search);
    assert_eq!(search.progress().unreadable, 0);
    paths(&search)
}

#[test]
fn without_conditions_everything_is_one_list() {
    let project = project();
    let all = find(project.path(), &Query::default());
    assert_eq!(all.len(), 12, "{all:?}");
    assert!(all.contains(&"src/ui/window.rs".to_owned()));
    assert!(!all.iter().any(|path| path.starts_with('.')));

    let flat = Query {
        deep: false,
        hidden: true,
        ..Query::default()
    };
    let here = [
        ".cache",
        ".git",
        ".gitignore",
        "README.md",
        "docs",
        "src",
        "target",
    ];
    assert_eq!(find(project.path(), &flat), here);
}

#[test]
fn words_are_looked_for_in_the_name_and_on_the_way() {
    let project = project();
    let find = |text| find(project.path(), &named(text));
    assert_eq!(
        find("BOAT"),
        ["docs/boat.txt", "src/ui/Boat.PNG", "target/debug/boat"]
    );
    assert_eq!(find("src boat"), ["src/ui/Boat.PNG"]);
    assert_eq!(find("ui/bo"), ["src/ui/Boat.PNG"]);
    // Not everything below it.
    assert_eq!(find("src"), ["src"]);
    assert_eq!(
        find("*.rs; *.md | main*"),
        ["README.md", "src/ui/window.rs"]
    );
    assert!(find("ship").is_empty());

    let exactly = Query {
        case_sensitive: true,
        ..named("Boat")
    };
    assert_eq!(self::find(project.path(), &exactly), ["src/ui/Boat.PNG"]);
    let regex = Query {
        regex: true,
        ..named(r"^src/.*\.(rs|png)$")
    };
    let sources = ["src/main.rs", "src/ui/Boat.PNG", "src/ui/window.rs"];
    assert_eq!(self::find(project.path(), &regex), sources);
}

#[test]
fn hidden_and_ignored_files_are_a_choice() {
    let project = project();
    let hidden = Query {
        hidden: true,
        ..named("boat")
    };
    assert!(find(project.path(), &hidden).contains(&".cache/boat.tmp".to_owned()));
    let as_git = Query {
        ignored: false,
        ..named("boat")
    };
    assert_eq!(
        find(project.path(), &as_git),
        ["docs/boat.txt", "src/ui/Boat.PNG"]
    );
}

#[test]
fn details_narrow_it_down() {
    let project = project();
    let path = project.path();
    let query = |change: fn(&mut Query)| {
        let mut query = Query::default();
        change(&mut query);
        find(path, &query)
    };
    assert_eq!(query(|query| query.kinds = Kinds::Folders).len(), 5);
    assert_eq!(query(|query| query.kinds = Kinds::Files).len(), 8 - 1);
    assert_eq!(
        query(|query| query.extensions = vec!["*.tar.gz".into(), "MD".into()]),
        ["README.md", "docs/archive.tar.gz"]
    );
    assert_eq!(
        query(|query| (query.min_size, query.max_size) = (Some(1), Some(4))),
        ["docs/archive.tar.gz", "target/debug/boat"]
    );
    let date = UNIX_EPOCH + Duration::from_secs(1_000_000_000);
    let file = File::options()
        .write(true)
        .open(path.join("README.md"))
        .unwrap();
    file.set_modified(date).unwrap();
    assert_eq!(
        query(|query| query.changed_before = Some(1_000_000_001)),
        ["README.md"]
    );
    assert!(
        !query(|query| query.changed_after = Some(1_000_000_001)).contains(&"README.md".into())
    );
}

#[test]
fn text_is_found_in_files_with_its_line() {
    let project = project();
    let search = Search::start(project.path(), &containing("boat")).unwrap();
    finish(&search);
    // Not in the picture, which is no text.
    assert_eq!(
        paths(&search),
        ["README.md", "src/main.rs", "target/debug/boat"]
    );
    let listing = search.listing();
    let line = |name: &str| {
        let id = listing.find(name.as_ref()).unwrap();
        listing.entry(id).unwrap().line.clone().unwrap()
    };
    let main = line("src/main.rs");
    assert_eq!(
        (main.number, &*main.text, main.count),
        (2, "let boat = 1;", 2)
    );
    assert_eq!(&*line("README.md").text, "Boats and Ships");

    assert_eq!(
        find(project.path(), &containing("ЛОДКА")),
        ["docs/boat.txt"]
    );
    // A dot is a dot if nobody asked for a regular expression.
    assert!(find(project.path(), &containing("b.at")).is_empty());
    let both = Query {
        name: "*.rs".into(),
        regex: false,
        ..containing("boat")
    };
    assert_eq!(find(project.path(), &both), ["src/main.rs"]);
}

#[test]
fn a_long_line_is_cut_around_the_match() {
    let temp = tempdir().unwrap();
    let text = format!("{}needle{}", "é".repeat(100_000), "я".repeat(100_000));
    fs::write(temp.path().join("packed.js"), text).unwrap();
    let search = Search::start(temp.path(), &containing("NEEDLE")).unwrap();
    finish(&search);
    let listing = search.listing();
    let line = listing.entry(0).unwrap().line.clone().unwrap();
    assert!(line.text.starts_with("…é"), "{}", line.text);
    assert!(line.text.contains("éneedleя"));
    assert!(line.text.chars().count() < 320);
}

#[test]
fn a_wrong_expression_is_explained() {
    let query = Query {
        regex: true,
        ..containing("(boat")
    };
    let error = Search::start(Path::new("/"), &query)
        .unwrap_err()
        .to_string();
    assert_eq!(error, "This is not a regular expression: unclosed group");
}

#[test]
fn unreadable_folders_are_counted_and_loops_are_not_followed() {
    let project = project();
    let path = project.path();
    symlink("..", path.join("src/up")).unwrap();
    symlink("nowhere", path.join("src/broken")).unwrap();
    fs::set_permissions(path.join("docs"), Permissions::from_mode(0o000)).unwrap();
    let search = Search::start(path, &Query::default()).unwrap();
    finish(&search);
    let found = paths(&search);
    assert!(found.contains(&"src/up".to_owned()) && found.contains(&"src/broken".to_owned()));
    assert!(!found.iter().any(|path| path.starts_with("src/up/")));
    if fs::read_dir(path.join("docs")).is_err() {
        assert_eq!(search.progress().unreadable, 1);
    }
    fs::set_permissions(path.join("docs"), Permissions::from_mode(0o755)).unwrap();
}

#[test]
fn the_list_is_like_a_folder() {
    let project = project();
    let search = Search::start(project.path(), &named("boat")).unwrap();
    finish(&search);
    let mut tree = Tree::new(search.listing());
    let names = |tree: &Tree| -> Vec<(String, String)> {
        (0..tree.len())
            .map(|row| tree.row(row).unwrap().entry)
            .map(|entry| (entry.display_name().into(), entry.display_place().into()))
            .collect()
    };
    let expected = [
        ("boat", "target/debug"),
        ("Boat.PNG", "src/ui"),
        ("boat.txt", "docs"),
    ]
    .map(|(name, place)| (name.to_owned(), place.to_owned()));
    assert_eq!(names(&tree), expected);
    tree.sort(SortKey::Name, Direction::Descending);
    assert_eq!(names(&tree)[0].0, "boat.txt");
    // The filter is for names, not for the way to them.
    tree.filter("docs");
    assert_eq!(tree.len(), 0);
    tree.filter("txt");
    let id = tree.row(0).unwrap().id;
    assert_eq!(tree.path(id), Path::new("docs/boat.txt"));
    assert_eq!(tree.find(Path::new("docs/boat.txt")), Some(id));

    // The marks stay when more was found.
    tree.mark(id, true);
    let mut later = Tree::new(search.listing());
    later.take_over(tree);
    assert_eq!(later.marks().count, 1);
    assert_eq!(later.path(later.chosen()[0]), Path::new("docs/boat.txt"));
}

#[test]
fn a_folder_that_was_found_can_be_opened() {
    let project = project();
    let search = Search::start(project.path(), &named("ui")).unwrap();
    finish(&search);
    let mut tree = Tree::new(search.listing());
    let id = tree.find(Path::new("src/ui")).unwrap();
    let inside = Listing::open(&project.path().join("src/ui"), ReadOptions::default()).unwrap();
    assert!(tree.open_folder(id, inside));
    let boat = tree.find(Path::new("src/ui/Boat.PNG")).unwrap();
    assert_eq!(tree.path(boat), Path::new("src/ui/Boat.PNG"));
    assert_eq!(tree.find(Path::new("src/ui/none")), None);
    assert_eq!(tree.find(Path::new("")), None);
}

#[test]
fn a_folder_stands_for_what_was_found_in_it() {
    let project = project();
    let search = Search::start(project.path(), &Query::default()).unwrap();
    finish(&search);
    let mut tree = Tree::new(search.listing());
    for row in 0..tree.len() {
        let id = tree.row(row).unwrap().id;
        tree.mark(id, true);
    }
    let mut chosen: Vec<_> = tree.chosen().iter().map(|&id| tree.path(id)).collect();
    chosen.sort();
    assert_eq!(
        chosen,
        ["README.md", "docs", "src", "target"].map(Path::new)
    );
}

#[test]
fn the_list_follows_what_is_done_with_the_files() {
    let project = project();
    let path = project.path();
    let search = Search::start(path, &named("boat")).unwrap();
    finish(&search);
    let version = search.progress().version;
    search.look_again();
    assert_eq!(search.progress().version, version, "nothing has changed");

    fs::rename(path.join("docs/boat.txt"), path.join("away")).unwrap();
    search.look_again();
    assert!(search.progress().version > version);
    assert_eq!(paths(&search), ["src/ui/Boat.PNG", "target/debug/boat"]);
    assert_eq!(search.progress().found, 2);
    fs::rename(path.join("away"), path.join("docs/boat.txt")).unwrap();
    search.look_again();
    assert_eq!(paths(&search).len(), 3);

    fs::rename(path.join("src/ui"), path.join("src/view")).unwrap();
    search.renamed(Path::new("src/ui"), Path::new("src/view"));
    search.look_again();
    assert!(paths(&search).contains(&"src/view/Boat.PNG".to_owned()));
    // And back again, as an undo does it.
    fs::rename(path.join("src/view"), path.join("src/ui")).unwrap();
    search.look_again();
    assert!(paths(&search).contains(&"src/ui/Boat.PNG".to_owned()));
    assert_eq!(paths(&search).len(), 3);
}

// ---- In archives ----

/// Packs a folder with the program `tar`, which also exists on every Mac.
fn pack(folder: &Path, archive: &Path) {
    let done = Command::new("tar")
        .args(["-czf".as_ref(), archive.as_os_str(), "-C".as_ref()])
        .args([folder.as_os_str(), ".".as_ref()])
        .status();
    assert!(done.unwrap().success());
}

/// The small project, and next to it the same once more in an archive.
fn packed_project() -> (TempDir, PathBuf) {
    let project = project();
    let whole = tempdir().unwrap();
    fs::create_dir(whole.path().join("old")).unwrap();
    let archive = whole.path().join("old/project.tar.gz");
    pack(project.path(), &archive);
    for name in ["README.md", "docs"] {
        fs::rename(project.path().join(name), whole.path().join(name)).unwrap();
    }
    (whole, archive)
}

fn in_archives(query: Query) -> Query {
    Query {
        archives: true,
        ..query
    }
}

#[test]
fn archives_are_looked_into_if_somebody_wants_that() {
    let (whole, _) = packed_project();
    assert_eq!(find(whole.path(), &named("boat")), ["docs/boat.txt"]);
    // `docs/archive.tar.gz` is none, and that is said.
    let search = Search::start(whole.path(), &in_archives(named("boat"))).unwrap();
    finish(&search);
    assert_eq!(search.progress().unreadable, 1);
    let expected = [
        "docs/boat.txt",
        "old/project.tar.gz/docs/boat.txt",
        "old/project.tar.gz/src/ui/Boat.PNG",
        "old/project.tar.gz/target/debug/boat",
    ];
    assert_eq!(paths(&search), expected);
    let tree = Tree::new(search.listing());
    let packed = |path: &str| {
        let id = tree.find(Path::new(path)).unwrap();
        tree.describe(id).unwrap().entry.packed
    };
    assert!(!packed(expected[0]));
    assert!(packed(expected[1]));

    // Everything that narrows it down counts there too.
    let hidden = Query {
        hidden: true,
        extensions: vec!["tmp".into()],
        ..Query::default()
    };
    let found = Search::start(whole.path(), &in_archives(hidden)).unwrap();
    finish(&found);
    assert_eq!(paths(&found), ["old/project.tar.gz/.cache/boat.tmp"]);
    let here = Query {
        deep: false,
        ..in_archives(Query::default())
    };
    assert_eq!(find(&whole.path().join("old"), &here), ["project.tar.gz"]);
}

#[test]
fn text_is_found_in_archives() {
    let (whole, _) = packed_project();
    let search = Search::start(whole.path(), &in_archives(containing("boat"))).unwrap();
    finish(&search);
    let expected = [
        "README.md",
        "old/project.tar.gz/README.md",
        "old/project.tar.gz/src/main.rs",
        "old/project.tar.gz/target/debug/boat",
    ];
    assert_eq!(paths(&search), expected);
    let tree = Tree::new(search.listing());
    let id = tree.find(Path::new(expected[2])).unwrap();
    let line = tree.describe(id).unwrap().entry.line.clone().unwrap();
    assert_eq!((line.number, line.count), (2, 2));
    assert_eq!(&*line.text, "let boat = 1;");
}

#[test]
fn a_folder_in_an_archive_can_be_searched() {
    let (_whole, archive) = packed_project();
    assert_eq!(
        find(&archive, &named("boat")),
        ["docs/boat.txt", "src/ui/Boat.PNG", "target/debug/boat"]
    );
    assert_eq!(find(&archive.join("src"), &containing("boat")), ["main.rs"]);
    let here = Query {
        deep: false,
        ..Query::default()
    };
    assert_eq!(find(&archive.join("src"), &here), ["main.rs", "ui"]);
    // A folder that is not there.
    let search = Search::start(&archive.join("none"), &Query::default()).unwrap();
    finish(&search);
    assert_eq!(
        (search.progress().found, search.progress().unreadable),
        (0, 1)
    );
}

#[test]
fn the_list_follows_what_is_done_with_an_archive() {
    let (whole, archive) = packed_project();
    let path = whole.path();
    let query = in_archives(named("boat.png"));
    let search = Search::start(path, &query).unwrap();
    finish(&search);
    let version = search.progress().version;
    search.look_again();
    assert_eq!(search.progress().version, version, "nothing has changed");
    assert_eq!(paths(&search), ["old/project.tar.gz/src/ui/Boat.PNG"]);

    fs::rename(path.join("old"), path.join("new")).unwrap();
    search.renamed(Path::new("old"), Path::new("new"));
    search.look_again();
    assert_eq!(paths(&search), ["new/project.tar.gz/src/ui/Boat.PNG"]);
    fs::rename(path.join("new"), path.join("old")).unwrap();
    search.look_again();
    assert_eq!(paths(&search), ["old/project.tar.gz/src/ui/Boat.PNG"]);

    // Another archive under the same name, with another picture and then without one.
    let other = tempdir().unwrap();
    fs::create_dir_all(other.path().join("src/ui")).unwrap();
    fs::write(
        other.path().join("src/ui/Boat.PNG"),
        "a larger picture of it",
    )
    .unwrap();
    pack(other.path(), &archive);
    search.look_again();
    let listing = search.listing();
    assert_eq!(listing.row(0).unwrap().1.size, Some(22));
    fs::remove_file(other.path().join("src/ui/Boat.PNG")).unwrap();
    pack(other.path(), &archive);
    search.look_again();
    assert_eq!(search.progress().found, 0);
    fs::remove_file(&archive).unwrap();
    search.look_again();
    assert_eq!(search.progress().found, 0);
}

#[test]
fn a_search_can_be_stopped() {
    let search = Search::start(Path::new("/"), &Query::default()).unwrap();
    while search.progress().found == 0 {
        thread::sleep(Duration::from_millis(1));
    }
    let start = Instant::now();
    search.stop();
    finish(&search);
    assert!(start.elapsed() < Duration::from_secs(5));
    assert!(search.progress().found > 0);
}
