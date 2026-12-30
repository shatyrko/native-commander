//! Archives: looking into them, taking files out, and making them. Many of the archives here want to do harm.

#![cfg_attr(not(target_os = "linux"), allow(dead_code, unused_imports))]

mod ops_common;

use std::ffi::OsString;
use std::fs;
use std::os::unix::fs::{MetadataExt, PermissionsExt, symlink};
use std::path::{Path, PathBuf};
use std::slice;

use nc_core::archive::{self, Trouble};
use nc_core::ops::{
    Answer, Contents, FailureKind, JobKind, JobSnapshot, JobState, PackFormat, PackLevel,
    PackRequest, ProblemKind, Refused, Relation, TransferKind,
};
use nc_core::{Kind, Listing, ReadOptions, Target};
use ops_common::*;

// ---- Archives by hand --------------------------------------------------------------------------

/// One entry of a tar archive, exactly as somebody could write it on purpose.
struct Tar(Vec<u8>);

impl Tar {
    fn new() -> Self {
        Self(Vec::new())
    }

    fn add(mut self, name: &str, kind: u8, link: &str, contents: &[u8]) -> Self {
        let mut header = [0_u8; 512];
        let mut put = |at: usize, text: &str| {
            header[at..at + text.len()].copy_from_slice(text.as_bytes());
        };
        put(0, name);
        put(100, "0000644");
        put(108, "0000000");
        put(116, "0000000");
        put(124, &format!("{:011o}", contents.len()));
        put(136, &format!("{:011o}", 1_000_000_000));
        put(148, "        ");
        put(157, link);
        put(257, "ustar");
        put(263, "00");
        header[156] = kind;
        let sum: u32 = header.iter().map(|&byte| u32::from(byte)).sum();
        header[148..155].copy_from_slice(format!("{sum:06o}\0").as_bytes());
        self.0.extend_from_slice(&header);
        self.0.extend_from_slice(contents);
        self.0.resize(self.0.len().next_multiple_of(512), 0);
        self
    }

    fn file(self, name: &str, contents: &str) -> Self {
        self.add(name, b'0', "", contents.as_bytes())
    }

    fn folder(self, name: &str) -> Self {
        self.add(name, b'5', "", b"")
    }

    fn symlink(self, name: &str, to: &str) -> Self {
        self.add(name, b'2', to, b"")
    }

    fn hardlink(self, name: &str, to: &str) -> Self {
        self.add(name, b'1', to, b"")
    }

    fn save(mut self, path: PathBuf) -> PathBuf {
        self.0.extend_from_slice(&[0; 1024]);
        fs::write(&path, self.0).unwrap();
        path
    }
}

/// A zip archive of the old times: names are bytes of nobody knows which character set.
fn old_zip(path: &Path, files: &[(&[u8], &[u8])]) {
    let sum = |bytes: &[u8]| {
        !bytes.iter().fold(!0_u32, |sum, &byte| {
            (0..8).fold(sum ^ u32::from(byte), |sum, _| {
                (sum >> 1) ^ (0xEDB8_8320 & (sum & 1).wrapping_neg())
            })
        })
    };
    let (mut out, mut table) = (Vec::new(), Vec::new());
    for (name, contents) in files {
        let start = u32::try_from(out.len()).unwrap();
        let length = u32::try_from(contents.len()).unwrap().to_le_bytes();
        let name_length = u16::try_from(name.len()).unwrap().to_le_bytes();
        let mut common = vec![20, 0, 0, 0, 0, 0, 0, 0, 0x21, 0x28];
        common.extend(sum(contents).to_le_bytes());
        common.extend(length);
        common.extend(length);
        common.extend(name_length);
        common.extend([0, 0]);
        out.extend(b"PK\x03\x04");
        out.extend(&common);
        out.extend(*name);
        out.extend(*contents);
        table.extend(b"PK\x01\x02\x14\x00");
        table.extend(&common);
        table.extend([0; 10]);
        table.extend(start.to_le_bytes());
        table.extend(*name);
    }
    let start = u32::try_from(out.len()).unwrap().to_le_bytes();
    let count = u16::try_from(files.len()).unwrap().to_le_bytes();
    let length = u32::try_from(table.len()).unwrap().to_le_bytes();
    out.extend(table);
    out.extend(b"PK\x05\x06\0\0\0\0");
    out.extend(count);
    out.extend(count);
    out.extend(length);
    out.extend(start);
    out.extend([0, 0]);
    fs::write(path, out).unwrap();
}

// ---- Helpers -----------------------------------------------------------------------------------

fn pack(world: &World, sources: &[PathBuf], name: &str, format: PackFormat) -> PathBuf {
    let job = pack_with(world, request(world, sources, name, format));
    assert_eq!(job.state, JobState::Done, "{job:#?}");
    assert_eq!(job.kind, JobKind::Pack);
    job.created[0].clone()
}

fn request(world: &World, sources: &[PathBuf], name: &str, format: PackFormat) -> PackRequest {
    PackRequest {
        sources: sources.to_vec(),
        folder: world.path("a"),
        name: name.into(),
        format,
        level: PackLevel::Fast,
        password: None,
        replace: false,
    }
}

fn pack_with(world: &World, request: PackRequest) -> JobSnapshot {
    world.wait(world.engine().pack(request).unwrap())
}

fn unpack(world: &World, archive: &Path) -> JobSnapshot {
    world.transfer(
        TransferKind::Unpack,
        &[archive.to_owned()],
        &world.path("b"),
    )
}

fn list(path: &Path) -> Vec<(String, Kind, Option<u64>)> {
    let listing = Listing::open(path, ReadOptions::default()).unwrap();
    (0..listing.len())
        .map(|row| {
            let (_, entry) = listing.row(row).unwrap();
            (entry.display_name().to_owned(), entry.kind, entry.size)
        })
        .collect()
}

fn failures(job: &JobSnapshot) -> Vec<(String, FailureKind)> {
    let name = |path: &Path| path.file_name().unwrap().to_string_lossy().into_owned();
    let failures = job.failures.iter();
    failures
        .map(|failure| (name(&failure.path), failure.kind))
        .collect()
}

const FORMATS: [(&str, PackFormat); 6] = [
    ("zip", PackFormat::Zip),
    ("7z", PackFormat::SevenZip),
    ("tar.gz", PackFormat::TarGz),
    ("tar.xz", PackFormat::TarXz),
    ("tar.zst", PackFormat::TarZst),
    ("tar", PackFormat::Tar),
];

// ---- Looking into archives ---------------------------------------------------------------------

#[test]
fn an_archive_is_listed_like_a_folder() {
    let world = World::with_some_trash();
    world.write("a/trip/notes.txt", "sunny");
    world.write("a/trip/photos/beach.jpg", "blue");
    fs::create_dir(world.path("a/trip/empty")).unwrap();
    symlink("photos", world.path("a/trip/link")).unwrap();
    for (ending, format) in FORMATS {
        let archive = pack(
            &world,
            &[world.path("a/trip")],
            &format!("t.{ending}"),
            format,
        );
        assert_eq!(
            list(&archive),
            [("trip".to_owned(), Kind::Folder, None)],
            "{ending}"
        );
        let inside = list(&archive.join("trip"));
        let names: Vec<_> = inside.iter().map(|(name, ..)| name.as_str()).collect();
        assert_eq!(names, ["empty", "link", "photos", "notes.txt"], "{ending}");
        assert_eq!(inside[3].2, Some(5));
        // A link to a folder can be entered here too.
        assert_eq!(
            list(&archive.join("trip/link")),
            list(&archive.join("trip/photos"))
        );
        assert!(Listing::open(&archive.join("trip/nothing"), ReadOptions::default()).is_err());
        assert!(Listing::open(&archive.join("trip/notes.txt"), ReadOptions::default()).is_err());
    }
    let archive = world.path("a/t.zip");
    let inside = archive.join("trip/photos");
    assert_eq!(
        archive::split(&inside),
        Some((archive.clone(), "trip/photos".into()))
    );
    assert_eq!(
        archive::split(&archive),
        Some((archive.clone(), PathBuf::new()))
    );
    assert_eq!(archive::split(&world.path("a/trip")), None);
    assert_eq!(archive::split(&world.path("a/nothing/here")), None);
    assert!(archive::is_inside(&inside) && !archive::is_inside(&archive));
}

#[test]
fn a_changed_archive_is_read_again() {
    let world = World::with_some_trash();
    let path = world.path("a/x.tar");
    Tar::new().file("one", "1").save(path.clone());
    assert_eq!(list(&path).len(), 1);
    Tar::new()
        .file("one", "1")
        .file("two", "2")
        .save(path.clone());
    assert_eq!(list(&path).len(), 2);
}

#[test]
fn reading_a_large_archive_can_be_watched_and_stopped() {
    let world = World::with_some_trash();
    // The first file is small in there and takes long to read. The second one cannot be made smaller, so
    // that there is something left to read when somebody has stopped it.
    fs::write(world.path("a/1"), vec![0; 400 << 20]).unwrap();
    let mut number = 1_u64;
    let noise = std::iter::repeat_with(|| {
        number = number
            .wrapping_mul(6_364_136_223_846_793_005)
            .wrapping_add(1);
        (number >> 56) as u8
    });
    fs::write(world.path("a/2"), noise.take(4 << 20).collect::<Vec<_>>()).unwrap();
    let archive = pack(
        &world,
        &[world.path("a/1"), world.path("a/2")],
        "x.tar.gz",
        PackFormat::TarGz,
    );
    let others: Vec<_> = (0..12)
        .map(|number| world.path(format!("a/{number}.tar")))
        .collect();
    for other in &others {
        Tar::new().file("one", "1").save(other.clone());
    }
    // A busy computer may have read it to its end before anybody can stop it. Then another one is tried.
    let stopped = (0..10).any(|attempt| {
        let copy = world.path(format!("a/copy {attempt}.tar.gz"));
        fs::copy(&archive, &copy).unwrap();
        is_stopped(&copy, &others)
    });
    assert!(stopped);
}

/// Reads an archive, and many others meanwhile, and stops the first one. False if that came too late.
fn is_stopped(archive: &Path, others: &[PathBuf]) -> bool {
    assert_eq!(archive::progress(archive), None);
    let inside = archive.join("somewhere/in/it");
    let reading = std::thread::spawn({
        let archive = archive.to_owned();
        move || Listing::open(&archive, ReadOptions::default()).map(|listing| listing.len())
    });
    let all = fs::metadata(archive).unwrap().len();
    let started = std::time::Instant::now();
    for other in others {
        assert_eq!(list(other).len(), 1);
    }
    if reading.is_finished() {
        return false;
    }
    while !reading.is_finished() {
        if let Some((done, of)) = archive::progress(&inside) {
            assert!(done <= of && of == all);
            archive::stop_listing(&inside);
        }
        assert!(started.elapsed().as_secs() < 30);
        std::thread::yield_now();
    }
    assert_eq!(archive::progress(archive), None);
    match reading.join().unwrap() {
        Ok(count) => assert_eq!(count, 2),
        Err(error) => {
            assert!(error.to_string().contains("stopped"), "{error}");
            // Another time, somebody wants to see it.
            assert_eq!(list(archive).len(), 2);
            return true;
        }
    }
    false
}

#[test]
fn what_is_no_archive_says_so() {
    let world = World::with_some_trash();
    let text = world.write(
        "a/text.zip",
        "this is only a text, and quite a long one for a text",
    );
    let empty = world.write("a/empty.zip", "");
    for path in [&text, &empty] {
        let error = Listing::open(path, ReadOptions::default()).unwrap_err();
        assert!(error.to_string().contains("not an archive"), "{error}");
        let job = unpack(&world, path);
        assert_eq!(job.state, JobState::DoneWithFailures);
        assert!(
            job.failures[0].reason.contains("not an archive"),
            "{job:#?}"
        );
    }
    assert!(names_in(&world.path("b")).is_empty());
}

#[test]
fn one_compressed_file_is_an_archive_with_one_file() {
    let world = World::with_some_trash();
    // A stored block: gzip without any compression.
    let mut bytes = vec![0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 255, 1, 5, 0, 0xFA, 0xFF];
    bytes.extend(b"hello");
    bytes.extend(0x3610_A686_u32.to_le_bytes());
    bytes.extend(5_u32.to_le_bytes());
    let path = world.path("a/letter.txt.gz");
    fs::write(&path, bytes).unwrap();
    assert_eq!(list(&path), [("letter.txt".to_owned(), Kind::File, None)]);
    let job = unpack(&world, &path);
    assert_eq!(job.state, JobState::Done, "{job:#?}");
    assert_eq!((job.bytes.total, job.bytes.done), (5, 5));
    assert_eq!(read(world.path("b/letter.txt")), "hello");
}

#[test]
fn old_russian_names_can_be_read() {
    let world = World::with_some_trash();
    let path = world.path("a/old.zip");
    // "Привет/мир.txt" as DOS wrote it, and "Café.txt" from the West.
    old_zip(
        &path,
        &[
            (b"\x8F\xE0\xA8\xA2\xA5\xE2/\xAC\xA8\xE0.txt", b"one"),
            (b"Caf\x82.txt", b"two"),
        ],
    );
    let names: Vec<_> = list(&path).into_iter().map(|(name, ..)| name).collect();
    assert_eq!(names, ["Привет", "Café.txt"]);
    let job = unpack(&world, &path);
    assert_eq!(job.state, JobState::Done, "{job:#?}");
    assert_eq!(read(world.path("b/old/Привет/мир.txt")), "one");
    assert_eq!(read(world.path("b/old/Café.txt")), "two");
}

// ---- Taking files out --------------------------------------------------------------------------

#[test]
fn everything_comes_back_as_it_was() {
    for (ending, format) in FORMATS {
        let world = World::with_some_trash();
        world.write("a/trip/notes.txt", "sunny");
        world.write("a/trip/photos/beach.jpg", &"blue ".repeat(100_000));
        world.write("a/trip/photos/empty", "");
        world.write("a/trip/Отпуск и ещё/日本.txt", "text");
        fs::create_dir(world.path("a/trip/nothing")).unwrap();
        symlink("photos/beach.jpg", world.path("a/trip/link")).unwrap();
        symlink("../notes.txt", world.path("a/trip/photos/up")).unwrap();
        set_mode(&world.path("a/trip/notes.txt"), 0o600);
        set_mode(&world.path("a/trip/photos/beach.jpg"), 0o755);
        for path in [
            "notes.txt",
            "photos/beach.jpg",
            "photos/empty",
            "Отпуск и ещё/日本.txt",
        ] {
            set_time(&world.path("a/trip").join(path), 1_000_000_000);
        }
        for path in ["photos", "nothing", "Отпуск и ещё", ""] {
            set_time(&world.path("a/trip").join(path), 1_100_000_000);
        }
        let archive = pack(
            &world,
            &[world.path("a/trip")],
            &format!("t.{ending}"),
            format,
        );
        let job = unpack(&world, &archive);
        assert_eq!(job.state, JobState::Done, "{ending}: {job:#?}");
        assert_eq!(job.kind, JobKind::Unpack);
        assert_eq!(job.created, [world.path("b/trip")]);
        assert_eq!((job.files.done, job.files.total), (6, 6));
        assert_eq!((job.bytes.done, job.bytes.total), (500_009, 500_009));
        assert!(job.notes.is_empty(), "{ending}: {:?}", job.notes);
        let (before, after) = (world.path("a/trip"), world.path("b/trip"));
        let (before, after) = (everything_in(&before), everything_in(&after));
        assert!(
            before.keys().eq(after.keys()),
            "{ending}: {:?}",
            after.keys()
        );
        for (path, seen) in &before {
            let copy = &after[path];
            assert!(seen.what == copy.what, "{ending}: {path:?} is different");
            // Links have no time and no permissions of their own here.
            if !seen.what.starts_with("link") {
                // Not every format knows parts of a second.
                let details = |seen: &Seen| (format!("{:o}", seen.mode), seen.modified.0);
                assert_eq!(details(copy), details(seen), "{ending}: {path:?}");
            }
        }
        world.assert_tidy();
    }
}

#[test]
fn a_part_of_an_archive_is_copied_like_files() {
    let world = World::with_some_trash();
    let archive = Tar::new()
        .file("top.txt", "top")
        .file("f/one.txt", "one")
        .file("f/sub/two.txt", "two")
        .file("g/three.txt", "three")
        .save(world.path("a/x.tar"));
    let sources = [archive.join("f"), archive.join("top.txt")];
    let plan = world.plan(TransferKind::Copy, &sources, &world.path("b"));
    let ready = world.ready(plan);
    assert_eq!((ready.files, ready.bytes), (3, 9));
    assert!(ready.problems.is_empty() && ready.conflicts.is_empty());
    let job = world.done(world.engine().start(plan).unwrap());
    assert_eq!(names_in(&world.path("b")), ["f", "top.txt"]);
    assert_eq!(read(world.path("b/f/sub/two.txt")), "two");
    assert_eq!(job.created, [world.path("b/f"), world.path("b/top.txt")]);
    world.assert_tidy();

    // One undo takes everything away again, and one redo brings it back.
    world.done(world.engine().undo().unwrap());
    assert!(names_in(&world.path("b")).is_empty());
    world.done(world.engine().redo().unwrap());
    assert_eq!(read(world.path("b/f/one.txt")), "one");
    world.assert_tidy();
}

#[test]
fn several_things_get_a_folder_of_their_own() {
    let world = World::with_some_trash();
    let many = Tar::new()
        .file("one", "1")
        .file("two", "2")
        .save(world.path("a/many.tar"));
    let single = Tar::new()
        .file("only/one", "1")
        .save(world.path("a/single.tar"));
    let both = [many.clone(), single];
    let job = world.transfer(TransferKind::Unpack, &both, &world.path("b"));
    assert_eq!(job.state, JobState::Done, "{job:#?}");
    assert_eq!(names_in(&world.path("b")), ["many", "only"]);
    assert_eq!(names_in(&world.path("b/many")), ["one", "two"]);
    assert_eq!(mode_of(&world.path("b/many")) & 0o700, 0o700);

    // A second time, the same files are left out without a question.
    let job = unpack(&world, &many);
    assert_eq!((job.state, job.files.skipped), (JobState::Done, 2));
    world.assert_tidy();
}

#[test]
fn taken_names_are_asked_about_before_anything_is_unpacked() {
    let world = World::with_some_trash();
    let archive = Tar::new()
        .file("f/same", "same")
        .file("f/other", "from the archive")
        .file("f/third", "3")
        .save(world.path("a/x.tar"));
    world.write("b/f/other", "mine");
    let plan = world.plan(TransferKind::Copy, &[archive.join("f")], &world.path("b"));
    let ready = world.ready(plan);
    let relations: Vec<_> = ready
        .conflicts
        .iter()
        .map(|c| c.conflict.relation)
        .collect();
    assert_eq!(relations, [Relation::BothFolders, Relation::SourceOlder]);
    assert_eq!(ready.conflicts[1].conflict.source, archive.join("f/other"));
    assert!(
        world
            .engine()
            .answer_conflict(plan, ready.version, 1, Answer::Replace)
    );
    world.done(world.engine().start(plan).unwrap());
    assert_eq!(read(world.path("b/f/other")), "from the archive");
    assert_eq!(world.trash().len(), 1);

    // Nobody has decided this time. The question comes from the job, and everything else is done meanwhile.
    world.write("b/f/other", "mine again");
    fs::remove_file(world.path("b/f/third")).unwrap();
    let job = world.copy(&[archive.join("f")], &world.path("b"));
    assert_eq!(job.state, JobState::NeedsAnswer);
    assert_eq!(read(world.path("b/f/third")), "3");
    world.engine().answer_all(job.id, Answer::Skip);
    let job = world.done(job.id);
    // "same" and "third" were there or came, "other" was left out.
    assert_eq!((job.files.done, job.files.skipped), (1, 2));
    assert_eq!(job.bytes.done + job.bytes.skipped, job.bytes.total);
    assert_eq!(read(world.path("b/f/other")), "mine again");
    world.assert_tidy();
}

#[test]
fn a_file_in_an_archive_can_be_compared_with_one_on_the_disk() {
    let world = World::with_some_trash();
    let text = "0123456789".repeat(50_000);
    world.write("a/f/same", &text);
    world.write("a/f/longer", &text);
    world.write("a/f/other", &text);
    let archive = pack(&world, &[world.path("a/f")], "x.zip", PackFormat::Zip);
    world.write("b/f/same", &text);
    world.write("b/f/longer", &format!("{text}\0\0"));
    world.write("b/f/other", &text.replacen("12", "21", 1));
    let plan = world.plan(TransferKind::Copy, &[archive.join("f")], &world.path("b"));
    let ready = world.ready(plan);
    for (index, listed) in ready.conflicts.iter().enumerate().skip(1) {
        let wanted = if listed.conflict.source.ends_with("same") {
            Contents::Same
        } else {
            Contents::Different
        };
        assert!(world.engine().compare_contents(plan, ready.version, index));
        let started = std::time::Instant::now();
        loop {
            let now = world.engine().plan_snapshot(plan).unwrap().conflicts[index].contents;
            if now == wanted {
                break;
            }
            assert_eq!(now, Contents::Comparing, "{listed:?}");
            assert!(started.elapsed().as_secs() < 20);
            std::thread::sleep(std::time::Duration::from_millis(1));
        }
    }
    assert_eq!(ready.conflicts.len(), 4);
}

#[test]
fn an_unanswered_question_survives_the_end_of_the_program() {
    let mut world = World::with_some_trash();
    let archive = Tar::new()
        .file("f/a", "new")
        .file("f/b", "b")
        .save(world.path("a/x.tar"));
    world.write("b/f/a", "old");
    let job = world.copy(&[archive.join("f")], &world.path("b"));
    assert_eq!(job.state, JobState::NeedsAnswer);
    world.restart();
    let interrupted = world.engine().interrupted();
    assert_eq!(interrupted.len(), 1);
    world.engine().resume(interrupted[0].id);
    let job = world.wait_until(interrupted[0].id, |job| job.state == JobState::NeedsAnswer);
    world.engine().answer_all(job.id, Answer::KeepBoth);
    world.done(job.id);
    assert_eq!(names_in(&world.path("b/f")), ["a", "a (2)", "b"]);
    assert_eq!(read(world.path("b/f/a (2)")), "new");
    world.assert_tidy();

    // The same, but the person does not want to go on.
    world.write("b/f/b", "changed");
    let job = world.copy(&[archive.join("f/b")], &world.path("b/f"));
    assert_eq!(job.state, JobState::NeedsAnswer);
    world.restart();
    let interrupted = world.engine().interrupted();
    world.engine().clean_up(interrupted[0].id);
    world.wait(interrupted[0].id);
    assert_eq!(read(world.path("b/f/b")), "changed");
    world.assert_tidy();
}

#[test]
fn after_a_restart_of_the_computer_the_archive_has_the_last_word() {
    let mut world = World::with_some_trash();
    let archive = Tar::new()
        .file("f/a", "new")
        .file("f/b", "good")
        .file("f/c", "good")
        .save(world.path("a/x.tar"));
    world.write("b/f/a", "old");
    let job = world.copy(&[archive.join("f")], &world.path("b"));
    assert_eq!(job.state, JobState::NeedsAnswer);
    // The disk has the name, the size and the time of one of them, but not what was in it.
    let lost = world.path("b/f/b");
    let time = fs::metadata(&lost).unwrap().modified().unwrap();
    fs::write(&lost, "\0\0\0\0").unwrap();
    let file = fs::File::options().write(true).open(&lost).unwrap();
    file.set_modified(time).unwrap();
    drop(file);
    world.restart_computer();
    let interrupted = world.engine().interrupted();
    world.engine().resume(interrupted[0].id);
    let job = world.wait_until(interrupted[0].id, |job| job.state == JobState::NeedsAnswer);
    world.engine().answer_all(job.id, Answer::Skip);
    world.done(job.id);
    for name in ["b", "c"] {
        assert_eq!(read(world.path("b/f").join(name)), "good", "{name}");
    }
    assert_eq!(names_in(&world.path("b/f")), ["a", "b", "c"]);
    world.assert_tidy();
}

// ---- Archives that want to do harm -------------------------------------------------------------

#[test]
fn nothing_ever_leaves_the_folder() {
    let world = World::with_some_trash();
    let outside = world.path("outside");
    fs::create_dir(&outside).unwrap();
    world.write("secret", "secret");
    let out = outside.to_str().unwrap();
    let archive = Tar::new()
        .file("good.txt", "good")
        .file("../evil1", "x")
        .file("f/../../evil2", "x")
        // The slash at the start means nothing: it stays inside.
        .file("/absolute.txt", "inside")
        // A link to somewhere else, and then a file through this link.
        .symlink("door", out)
        .file("door/evil3", "x")
        .symlink("up", "../outside")
        .file("up/evil4", "x")
        .symlink("f/hidden", "good/../../../outside")
        .symlink("fine", "good.txt")
        .hardlink("stolen", "../secret")
        .hardlink("stolen2", "/not/in/the/archive")
        .hardlink("second", "good.txt")
        .add("device", b'3', "", b"")
        .add("pipe", b'6', "", b"")
        .save(world.path("a/evil.tar"));

    let plan = world.plan(
        TransferKind::Unpack,
        slice::from_ref(&archive),
        &world.path("b"),
    );
    let ready = world.ready(plan);
    let leading_out = ready
        .problems
        .iter()
        .filter(|p| p.kind == ProblemKind::LeadsOut);
    assert!(leading_out.count() >= 5, "{:#?}", ready.problems);
    let job = world.wait(world.engine().start(plan).unwrap());
    assert_eq!(job.state, JobState::DoneWithFailures, "{job:#?}");

    assert!(names_in(&outside).is_empty(), "{:?}", names_in(&outside));
    let left = names_in(&world.path(""));
    assert_eq!(left, ["a", "b", "data", "outside", "secret", "state"]);
    assert_eq!(names_in(&world.path("b")), ["evil"]);
    let inside = world.path("b/evil");
    assert_eq!(
        names_in(&inside),
        ["absolute.txt", "f", "fine", "good.txt", "second"]
    );
    assert!(names_in(&inside.join("f")).is_empty());
    assert_eq!(read(inside.join("fine")), "good");
    assert_eq!(read(inside.join("second")), "good");
    assert_eq!(read(inside.join("absolute.txt")), "inside");
    let failed = failures(&job);
    for name in [
        "evil1", "evil2", "door", "up", "hidden", "stolen", "stolen2", "device", "pipe",
    ] {
        assert!(
            failed.iter().any(|(failed, _)| failed == name),
            "{name}: {failed:?}"
        );
    }
    world.assert_tidy();
}

#[test]
fn a_link_at_the_destination_is_not_followed() {
    let world = World::with_some_trash();
    fs::create_dir(world.path("outside")).unwrap();
    symlink(world.path("outside"), world.path("b/f")).unwrap();
    let archive = Tar::new().file("f/file", "x").save(world.path("a/x.tar"));
    let job = world.copy(&[archive.join("f")], &world.path("b"));
    assert_eq!(job.state, JobState::NeedsAnswer);
    world.engine().answer_all(job.id, Answer::KeepBoth);
    world.done(job.id);
    assert!(names_in(&world.path("outside")).is_empty());
    assert_eq!(read(world.path("b/f (2)/file")), "x");
}

#[test]
fn dangerous_permissions_do_not_come_out() {
    let world = World::with_some_trash();
    let mut tar = Tar::new()
        .file("root", "x")
        .folder("closed")
        .file("closed/x", "x");
    // Set-user-id, and a folder that nobody may enter.
    for (entry, mode) in [(0, "0004777"), (2, "0000000")] {
        let start = entry * 512;
        tar.0[start + 100..start + 107].copy_from_slice(mode.as_bytes());
        tar.0[start + 148..start + 156].copy_from_slice(b"        ");
        let sum: u32 = tar.0[start..start + 512]
            .iter()
            .map(|&byte| u32::from(byte))
            .sum();
        tar.0[start + 148..start + 155].copy_from_slice(format!("{sum:06o}\0").as_bytes());
    }
    let archive = tar.save(world.path("a/x.tar"));
    let job = unpack(&world, &archive);
    assert_eq!(job.state, JobState::Done, "{job:#?}");
    let mode = mode_of(&world.path("b/x/root"));
    assert_eq!(mode & 0o7000, 0, "{mode:o}");
    assert_eq!(mode & 0o022, 0, "others cannot write: {mode:o}");
    assert_eq!(read(world.path("b/x/closed/x")), "x");
}

#[test]
fn a_damaged_archive_gives_what_is_still_good() {
    let world = World::with_some_trash();
    world.write("a/f/1", &"first ".repeat(1000));
    world.write("a/f/2", &"second ".repeat(50_000));
    world.write("a/f/3", &"third ".repeat(1000));
    let archive = pack(&world, &[world.path("a/f")], "x.tar", PackFormat::Tar);
    let bytes = fs::read(&archive).unwrap();
    fs::write(&archive, &bytes[..100_000]).unwrap();
    // The table of contents of a tar archive is spread over all of it.
    let error = Listing::open(&archive, ReadOptions::default()).unwrap_err();
    assert!(
        error.to_string().to_lowercase().contains("truncated"),
        "{error}"
    );

    let archive = pack(&world, &[world.path("a/f")], "x.zip", PackFormat::Zip);
    let mut bytes = fs::read(&archive).unwrap();
    let place = bytes.windows(3).position(|part| part == b"f/2").unwrap() + 100;
    for byte in &mut bytes[place..place + 40] {
        *byte ^= 0x55;
    }
    fs::write(&archive, bytes).unwrap();
    let job = unpack(&world, &archive);
    assert_eq!(job.state, JobState::DoneWithFailures, "{job:#?}");
    assert_eq!(failures(&job), [("2".to_owned(), FailureKind::NotPossible)]);
    assert_eq!(names_in(&world.path("b/f")), ["1", "3"]);
    assert_eq!((job.files.done, job.files.failed), (2, 1));
    assert_eq!(job.bytes.done + job.bytes.failed, job.bytes.total);
    world.assert_tidy();
}

#[test]
fn an_archive_with_names_in_the_way_of_each_other() {
    let world = World::with_some_trash();
    let archive = Tar::new()
        .file("a", "file first")
        .file("a/b", "then a folder")
        .file("c/d", "folder first")
        .file("c", "then a file")
        .file("twice", "old")
        .file("twice", "new")
        .save(world.path("a/x.tar"));
    let job = unpack(&world, &archive);
    assert_eq!(job.state, JobState::DoneWithFailures);
    assert_eq!(read(world.path("b/x/a")), "file first");
    assert_eq!(read(world.path("b/x/c/d")), "folder first");
    assert_eq!(read(world.path("b/x/twice")), "new", "the last one counts");
}

// ---- Passwords ---------------------------------------------------------------------------------

#[test]
fn a_password_opens_an_archive() {
    let world = World::with_some_trash();
    world.write("a/f/secret.txt", "the plan");
    let locked = PackRequest {
        password: Some("пароль 1".to_owned()),
        ..request(&world, &[world.path("a/f")], "x.zip", PackFormat::Zip)
    };
    assert!(!format!("{locked:?}").contains("пароль"), "never in a log");
    let archive = pack_with(&world, locked).created[0].clone();
    // The names can be read, the contents cannot.
    assert_eq!(list(&archive.join("f"))[0].0, "secret.txt");
    assert!(archive::needs_password(&archive).unwrap());
    assert!(archive::needs_password(&archive.join("f/secret.txt")).unwrap());
    let plan = world.plan(
        TransferKind::Unpack,
        slice::from_ref(&archive),
        &world.path("b"),
    );
    assert_eq!(world.ready(plan).problems[0].kind, ProblemKind::Locked);
    let job = world.wait(world.engine().start(plan).unwrap());
    assert_eq!(
        failures(&job),
        [("secret.txt".to_owned(), FailureKind::Locked)]
    );
    assert!(!exists(world.path("b/f/secret.txt")));

    assert_eq!(
        archive::unlock(&archive, "wrong"),
        Err(Trouble::WrongPassword)
    );
    assert!(archive::needs_password(&archive).unwrap());
    let plan = world.plan(
        TransferKind::Unpack,
        slice::from_ref(&archive),
        &world.path("b"),
    );
    assert_eq!(world.ready(plan).problems.len(), 1);
    archive::unlock(&archive, "пароль 1").unwrap();
    assert!(!archive::needs_password(&archive).unwrap());
    world.engine().look_again(plan);
    assert!(world.ready(plan).problems.is_empty());
    world.done(world.engine().start(plan).unwrap());
    assert_eq!(read(world.path("b/f/secret.txt")), "the plan");
    world.assert_tidy();
    // Nothing about it is in the files of the program.
    for name in names_in(&world.path("state")) {
        let path = world.path("state").join(name);
        if path.is_file() {
            let text = String::from_utf8_lossy(&fs::read(path).unwrap()).into_owned();
            assert!(!text.contains("пароль"));
        }
    }
}

// ---- One file for a look -----------------------------------------------------------------------

#[test]
fn one_file_is_taken_out_for_a_look() {
    let world = World::with_some_trash();
    let archive = Tar::new()
        .file("f/other", "other")
        .file("f/page.html", "text")
        .save(world.path("a/x.tar"));
    let to = world.path("look");
    let out =
        |name: &str, largest| archive::take_out(&archive.join(name), &to, largest, &mut || true);
    let first = out("f/page.html", 100).unwrap();
    assert!(first.starts_with(&to) && first.ends_with("page.html"));
    assert_eq!(read(&first), "text");
    assert_eq!(mode_of(&first) & 0o777, 0o400, "changes would be lost");
    let made = fs::metadata(&first).unwrap().ino();
    assert_eq!(out("f/page.html", 100).unwrap(), first);
    assert_eq!(fs::metadata(&first).unwrap().ino(), made, "not made twice");
    assert_eq!(out("f/other", 3), Err(Trouble::TooLarge));
    assert_eq!(out("f/missing", 3), Err(Trouble::Missing));
    assert_eq!(out("f", 3), Err(Trouble::Missing));
    let stopped = archive::take_out(&archive.join("f/other"), &to, 100, &mut || false);
    assert_eq!(stopped, Err(Trouble::Stopped));
}

#[test]
fn other_programs_get_real_files() {
    let world = World::with_some_trash();
    let archive = Tar::new()
        .file("f/other", "other")
        .file("f/deep/page.html", "text")
        .symlink("f/deep/near", "page.html")
        .symlink("f/deep/up", "../other")
        .symlink("f/away", "../g")
        .symlink("f/far", "/etc/passwd")
        .hardlink("f/twin", "f/other")
        .symlink("short", "f/deep/page.html")
        .file("g", "last")
        .save(world.path("a/x.tar"));
    let to = world.path("look");
    let ordinary = world.write("a/ordinary", "x");
    let paths = [archive.join("f"), ordinary.clone(), archive.join("short")];
    let places = archive::places_outside(&paths, &to);
    assert!(!to.exists(), "only the places are known yet");
    assert_eq!(places[1], ordinary);
    assert!(places[0].starts_with(&to) && places[0].ends_with("f"));
    assert!(places[2].ends_with("short"));

    let give = |paths: &[PathBuf], largest| archive::give_out(paths, &to, largest, &mut || true);
    // What has several names counts once.
    assert_eq!(give(&paths, 8), Err(Trouble::TooLarge));
    assert!(
        places
            .iter()
            .all(|place| *place == ordinary || !place.exists())
    );
    assert_eq!(names_in(&to), [""; 0], "nothing half done is left");
    give(&paths, 9).unwrap();
    assert_eq!(read(places[0].join("deep/page.html")), "text");
    assert_eq!(read(places[0].join("deep/near")), "text");
    assert_eq!(read(places[0].join("deep/up")), "other");
    assert_eq!(read(places[0].join("twin")), "other");
    assert_eq!(read(&places[2]), "text");
    assert!(fs::symlink_metadata(&places[2]).unwrap().is_file());
    assert_eq!(names_in(&places[0]), ["deep", "other", "twin"]);
    assert_eq!(mode_of(&places[0].join("other")) & 0o777, 0o644);
    assert_eq!(names_in(&to).len(), 2);
    let made = fs::metadata(&places[2]).unwrap().ino();
    give(&paths, 0).unwrap();
    assert_eq!(fs::metadata(&places[2]).unwrap().ino(), made, "not twice");

    assert_eq!(give(&[archive.join("none")], 99), Err(Trouble::Missing));
    let stopped = archive::give_out(&[archive.join("g")], &to, 99, &mut || false);
    assert_eq!(stopped, Err(Trouble::Stopped));
    // A changed archive is another one.
    Tar::new().file("g", "newer").save(archive.clone());
    let newer = archive::places_outside(&[archive.join("g")], &to);
    give(&[archive.join("g")], 99).unwrap();
    assert_eq!(read(&newer[0]), "newer");
}

#[test]
fn a_locked_file_does_not_go_out() {
    let world = World::with_some_trash();
    let file = world.write("a/file", "secret");
    let order = PackRequest {
        password: Some("word".into()),
        ..request(&world, slice::from_ref(&file), "x.zip", PackFormat::Zip)
    };
    let job = world.engine().pack(order).unwrap();
    assert_eq!(world.wait(job).state, JobState::Done);
    let to = world.path("look");
    let wanted = [world.path("a/x.zip/file")];
    let give = || archive::give_out(&wanted, &to, 99, &mut || true);
    assert_eq!(give(), Err(Trouble::Locked));
    assert_eq!(names_in(&to), [""; 0]);
    archive::unlock(&wanted[0], "word").unwrap();
    give().unwrap();
    assert_eq!(read(&archive::places_outside(&wanted, &to)[0]), "secret");
}

// ---- Making archives ---------------------------------------------------------------------------

#[test]
fn a_new_archive_never_takes_a_name_by_surprise() {
    let world = World::with_some_trash();
    let file = world.write("a/file", "x");
    world.write("a/x.zip", "old");
    let second = pack(&world, slice::from_ref(&file), "x.zip", PackFormat::Zip);
    assert_eq!(second, world.path("a/x (2).zip"));
    assert_eq!(read(world.path("a/x.zip")), "old");

    let replacing = PackRequest {
        replace: true,
        ..request(&world, slice::from_ref(&file), "x.zip", PackFormat::Zip)
    };
    let job = pack_with(&world, replacing);
    assert_eq!(job.created, [world.path("a/x.zip")]);
    if world.trash_kind != TrashKind::Odd {
        assert_eq!(world.trash(), ["x.zip"]);
    }
    assert_eq!(list(&world.path("a/x.zip")).len(), 1);
    world.done(world.engine().undo().unwrap());
    assert_eq!(read(world.path("a/x.zip")), "old");
    world.assert_tidy();
}

#[test]
fn what_cannot_be_read_is_reported_and_the_rest_is_packed() {
    let world = World::with_some_trash();
    world.write("a/f/good", "good");
    let bad = world.write("a/f/bad", "bad");
    set_mode(&bad, 0);
    if fs::read(&bad).is_ok() {
        return; // The tests run as the administrator.
    }
    let job = pack_with(
        &world,
        request(&world, &[world.path("a/f")], "x.zip", PackFormat::Zip),
    );
    assert_eq!(job.state, JobState::DoneWithFailures);
    assert_eq!(failures(&job), [("bad".to_owned(), FailureKind::System)]);
    assert_eq!((job.files.done, job.files.failed), (1, 1));
    let names: Vec<_> = list(&world.path("a/x.zip/f"))
        .into_iter()
        .map(|(name, ..)| name)
        .collect();
    assert_eq!(names, ["good"]);
    set_mode(&bad, 0o600);
}

#[test]
fn an_archive_can_be_made_in_the_folder_that_goes_into_it() {
    let world = World::with_some_trash();
    world.write("a/one", "1");
    let job = pack_with(
        &world,
        request(&world, &[world.path("a")], "a.zip", PackFormat::Zip),
    );
    assert_eq!(job.state, JobState::Done, "{job:#?}");
    assert_eq!(list(&world.path("a/a.zip/a")).len(), 1);
    world.assert_tidy();
}

#[test]
fn files_of_the_same_name_both_go_in() {
    let world = World::with_some_trash();
    let sources = [
        world.write("a/1/same.txt", "1"),
        world.write("a/2/same.txt", "2"),
    ];
    let archive = pack(&world, &sources, "x.zip", PackFormat::Zip);
    let names: Vec<_> = list(&archive).into_iter().map(|(name, ..)| name).collect();
    assert_eq!(names, ["same (2).txt", "same.txt"]);
}

#[test]
fn a_stopped_job_leaves_nothing_behind() {
    let world = World::with_some_trash();
    let big: String = (0..3_000_000_u64)
        .map(|n| char::from(b'a' + (n * n % 26) as u8))
        .collect();
    for number in 0..20 {
        world.write(format!("a/f/{number}"), &big);
    }
    let slow = PackRequest {
        level: PackLevel::Best,
        ..request(&world, &[world.path("a/f")], "x.tar.xz", PackFormat::TarXz)
    };
    let job = world.engine().pack(slow).unwrap();
    world.wait_until(job, |job| job.bytes.done > 0);
    world.engine().cancel(job);
    assert_eq!(world.wait(job).state, JobState::Cancelled);
    assert_eq!(names_in(&world.path("a")), ["f"]);

    let archive = pack(&world, &[world.path("a/f")], "x.zip", PackFormat::Zip);
    let plan = world.plan(
        TransferKind::Unpack,
        slice::from_ref(&archive),
        &world.path("b"),
    );
    let job = world.engine().start(plan).unwrap();
    world.wait_until(job, |job| job.bytes.done > 0 || job.state.is_finished());
    world.engine().cancel(job);
    world.wait(job);
    world.assert_tidy();
}

// ---- What is not possible ----------------------------------------------------------------------

#[test]
fn nothing_can_be_changed_in_an_archive() {
    let world = World::with_some_trash();
    let archive = Tar::new().file("f/x", "x").save(world.path("a/x.tar"));
    let (inside, folder) = (archive.join("f/x"), archive.join("f"));
    let engine = world.engine();
    let refused = |path: &Path| Refused::InArchive(path.to_owned());
    assert_eq!(engine.trash(vec![inside.clone()]), Err(refused(&folder)));
    assert_eq!(
        engine.delete_for_good(vec![folder.clone()]),
        Err(refused(&archive))
    );
    let change = vec![(inside.clone(), OsString::from("y"))];
    assert_eq!(engine.rename(change), Err(refused(&folder)));
    assert_eq!(
        engine.make_folder(&folder, Path::new("n")),
        Err(refused(&folder))
    );
    assert_eq!(
        engine.make_file(&archive, "n".into()),
        Err(refused(&archive))
    );
    let plan = |kind, source: PathBuf, destination: PathBuf| {
        engine.plan(nc_core::ops::Request {
            kind,
            sources: vec![source],
            destination,
            new_name: None,
            manner: nc_core::ops::Manner::default(),
        })
    };
    let file = world.write("a/file", "x");
    assert!(plan(TransferKind::Move, inside.clone(), world.path("b")).is_err());
    assert!(plan(TransferKind::Copy, file.clone(), folder.clone()).is_err());
    assert!(plan(TransferKind::Copy, file, archive.clone()).is_err());
    let locked = PackRequest {
        password: Some("x".to_owned()),
        ..request(
            &world,
            &[world.path("a/file")],
            "x.7z",
            PackFormat::SevenZip,
        )
    };
    assert_eq!(engine.pack(locked), Err(Refused::NoPasswordHere));
    assert_eq!(list(&folder).len(), 1);
}

#[test]
fn a_broken_link_in_an_archive_is_shown_as_one() {
    let world = World::with_some_trash();
    let archive = Tar::new()
        .symlink("nowhere", "missing")
        .symlink("round", "round")
        .file("x", "x")
        .symlink("good", "x")
        .save(world.path("a/x.tar"));
    let listing = Listing::open(&archive, ReadOptions::default()).unwrap();
    let targets: Vec<_> = (0..listing.len())
        .map(|row| listing.row(row).unwrap().1.target)
        .collect();
    let expected = [
        Target::File,
        Target::Broken,
        Target::Broken,
        Target::NotALink,
    ];
    assert_eq!(targets, expected);
}

fn mode_of(path: &Path) -> u32 {
    fs::metadata(path).unwrap().permissions().mode()
}

// ---- Other programs ----------------------------------------------------------------------------

/// Runs a program in a folder. `false` if it, or a program that it needs, is not installed here.
fn run(folder: &Path, line: &str) -> bool {
    let mut words = line.split(' ');
    let mut command = std::process::Command::new(words.next().unwrap());
    match command.args(words).current_dir(folder).output() {
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => false,
        done => {
            let done = done.unwrap();
            let text = [done.stdout, done.stderr].concat();
            let text = String::from_utf8_lossy(&text);
            // tar leaves some formats to xz, bzip2 or zstd.
            let has_no_helper = ["Cannot exec", "status 127", "external program"]
                .iter()
                .any(|part| text.contains(part));
            if has_no_helper {
                return false;
            }
            assert!(done.status.success(), "{line}: {text}");
            true
        }
    }
}

fn some_files(world: &World) {
    world.write("a/f/one.txt", &"one ".repeat(100_000));
    world.write("a/f/sub/Отчёт.txt", "two");
    world.write("a/f/empty", "");
}

fn assert_all_there(folder: &Path, about: &str) {
    assert_eq!(names_in(folder), ["empty", "one.txt", "sub"], "{about}");
    assert!(
        read(folder.join("one.txt")) == "one ".repeat(100_000),
        "{about}"
    );
    assert_eq!(read(folder.join("sub/Отчёт.txt")), "two", "{about}");
}

#[test]
fn other_programs_can_read_our_archives() {
    let world = World::with_some_trash();
    some_files(&world);
    for (ending, format) in FORMATS {
        let archive = pack(&world, &[world.path("a/f")], &format!("x.{ending}"), format);
        let name = archive.display();
        let lines = [
            format!("7z x -y {name}"),
            format!("unzip -q {name}"),
            format!("tar -xf {name}"),
        ];
        let lines = match format {
            PackFormat::Zip => &lines[..2],
            PackFormat::SevenZip => &lines[..1],
            _ => &lines[2..],
        };
        for (number, line) in lines.iter().enumerate() {
            let to = world.path(format!("b/{ending}{number}"));
            fs::create_dir(&to).unwrap();
            if run(&to, line) {
                assert_all_there(&to.join("f"), line);
            }
        }
    }
    let locked = PackRequest {
        password: Some("secret".to_owned()),
        ..request(&world, &[world.path("a/f")], "locked.zip", PackFormat::Zip)
    };
    let archive = pack_with(&world, locked).created[0].clone();
    let to = world.path("b/locked");
    fs::create_dir(&to).unwrap();
    if run(&to, &format!("7z x -y -psecret {}", archive.display())) {
        assert_all_there(&to.join("f"), "locked");
    }
}

#[test]
fn we_can_read_archives_of_other_programs() {
    let world = World::with_some_trash();
    some_files(&world);
    let inside = world.path("a");
    for line in [
        "tar -czf x.tar.gz f",
        "tar -cjf x.tar.bz2 f",
        "tar -cJf x.txz f",
        "tar -cf x.tar f",
        "7z a x.7z f",
        "7z a -m0=PPMd ppmd.7z f",
        "7z a -mx=9 -ms=on solid.7z f",
        "7z a x.zip f",
        "7z a -mm=LZMA lzma.zip f",
        "7z a -v100b parts.7z f",
    ] {
        if !run(&inside, line) {
            continue;
        }
        let name = line.split(' ').rev().nth(1).unwrap();
        let mut archive = inside.join(name);
        if name.starts_with("parts") {
            archive = inside.join("parts.7z.001");
            assert!(exists(inside.join("parts.7z.002")), "it has only one part");
        }
        assert_eq!(list(&archive.join("f")).len(), 3, "{line}");
        let job = unpack(&world, &archive);
        assert_eq!(job.state, JobState::Done, "{line}: {job:#?}");
        assert_all_there(&world.path("b/f"), line);
        world.done(world.engine().undo().unwrap());
        assert!(names_in(&world.path("b")).is_empty(), "{line}");
    }
    // Locked in the ways of other programs.
    for (line, name) in [
        ("7z a -tzip -psecret old.zip f", "old.zip"),
        ("7z a -tzip -psecret -mem=AES256 new.zip f", "new.zip"),
    ] {
        if run(&inside, line) {
            let archive = inside.join(name);
            assert_eq!(
                archive::unlock(&archive, "nonsense"),
                Err(Trouble::WrongPassword)
            );
            archive::unlock(&archive, "secret").unwrap();
            let job = unpack(&world, &archive);
            assert_eq!(job.state, JobState::Done, "{line}: {job:#?}");
            assert_all_there(&world.path("b/f"), line);
            world.done(world.engine().undo().unwrap());
        }
    }
    for (line, name) in [
        ("7z a -psecret locked.7z f", "locked.7z"),
        ("7z a -psecret -mhe=on hidden.7z f", "hidden.7z"),
    ] {
        if run(&inside, line) {
            // The library cannot read these. That has to be said, and not "the password is wrong".
            let answer = archive::unlock(&inside.join(name), "secret");
            assert!(
                matches!(answer, Err(Trouble::NotSupported(_))),
                "{answer:?}"
            );
            let job = unpack(&world, &inside.join(name));
            assert_eq!(job.state, JobState::DoneWithFailures);
            assert!(
                names_in(&world.path("b/f"))
                    .iter()
                    .all(|name| name != "one.txt")
            );
        }
    }
}
