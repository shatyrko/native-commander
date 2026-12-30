//! Archives through the C interface, called the way a foreign caller would call it.

use std::ffi::{CStr, c_void};
use std::fs;
use std::path::{Path, PathBuf};
use std::ptr::{null, null_mut};
use std::slice;
use std::thread;
use std::time::Duration;

use native_commander::*;
use tempfile::{TempDir, tempdir};

fn raw(path: &Path) -> (*const u8, usize) {
    let bytes = path.as_os_str().as_encoded_bytes();
    (bytes.as_ptr(), bytes.len())
}

fn empty_error() -> NcError {
    NcError {
        code: 99,
        os_code: 99,
        message: [0; 248],
    }
}

fn message(error: &NcError) -> &str {
    // SAFETY: the library ends every message with a zero byte.
    unsafe { CStr::from_ptr(error.message.as_ptr()) }
        .to_str()
        .unwrap()
}

/// Reads and frees.
fn text(bytes: NcBytes) -> String {
    if bytes.data.is_null() {
        return String::new();
    }
    // SAFETY: the library gave so many bytes, and they are freed only here.
    unsafe {
        let text = String::from_utf8(slice::from_raw_parts(bytes.data, bytes.length).to_vec());
        nc_bytes_free(bytes);
        text.unwrap()
    }
}

/// An engine, and a locked archive that it has made of `a/secret.txt`.
fn locked() -> (TempDir, *mut NcEngine, PathBuf) {
    let temp = tempdir().unwrap();
    let path = |name: &str| temp.path().join(name);
    for name in ["a", "b", "state", "data"] {
        fs::create_dir(path(name)).unwrap();
    }
    fs::write(path("a/secret.txt"), "the plan").unwrap();
    let (state, data, folder, source) =
        (path("state"), path("data"), path("a"), path("a/secret.txt"));
    let mut error = empty_error();
    let (state, data) = (raw(&state), raw(&data));
    let (folder, source) = (raw(&folder), raw(&source));
    let (name, password) = (b"x.zip", b"open");
    // SAFETY: all texts are readable, and the error can be written to.
    let (engine, job) = unsafe {
        let engine = nc_engine_new(
            state.0,
            state.1,
            data.0,
            data.1,
            None,
            null_mut(),
            &mut error,
        );
        let job = nc_engine_pack(
            engine,
            source.0,
            source.1,
            folder.0,
            folder.1,
            name.as_ptr(),
            name.len(),
            password.as_ptr(),
            password.len(),
            0,
            1,
            false,
            &mut error,
        );
        (engine, job)
    };
    assert_ne!(job, 0, "{}", message(&error));
    let archive = path("a/x.zip");
    while !archive.exists() {
        thread::sleep(Duration::from_millis(1));
    }
    (temp, engine, archive)
}

#[test]
fn a_locked_archive_is_opened_with_its_password() {
    let (temp, engine, archive) = locked();
    let inside = archive.join("secret.txt");
    let look = temp.path().join("look");
    let mut error = empty_error();
    let (all, file, look) = (raw(&archive), raw(&inside), raw(&look));
    let (mut done, mut of) = (1, 1);
    unsafe extern "C" fn no(_: *mut c_void) -> bool {
        false
    }
    // SAFETY: all texts are readable, and everything else can be written to.
    unsafe {
        assert_eq!(
            text(nc_archive_of(file.0, file.1)),
            archive.to_str().unwrap()
        );
        assert!(nc_archive_is_name(all.0, all.1) && !nc_archive_is_name(file.0, file.1));
        assert!(!nc_archive_progress(all.0, all.1, &mut done, &mut of));
        assert_eq!((done, of), (0, 0));
        let listing = nc_listing_open(all.0, all.1, 0, &mut error);
        assert_eq!(nc_listing_count(listing), 1);
        nc_listing_free(listing);

        assert!(nc_archive_needs_password(file.0, file.1, &mut error));
        let take = |go_on, error: &mut NcError| {
            text(nc_archive_take_out(
                file.0,
                file.1,
                look.0,
                look.1,
                100,
                go_on,
                null_mut(),
                error,
            ))
        };
        assert_eq!((take(None, &mut error), error.code), (String::new(), 7));
        let unlock = |word: &str, error: &mut NcError| {
            nc_archive_unlock(all.0, all.1, word.as_ptr(), word.len(), error)
        };
        assert!(!unlock("wrong", &mut error));
        assert_eq!((error.code, message(&error)), (8, "the password is wrong"));
        assert!(unlock("open", &mut error));
        assert_eq!(error.code, 0);
        assert!(!nc_archive_needs_password(file.0, file.1, &mut error));
        assert_eq!(
            (take(Some(no), &mut error), error.code),
            (String::new(), 10)
        );
        assert_eq!(
            fs::read_to_string(take(None, &mut error)).unwrap(),
            "the plan"
        );
        nc_engine_free(engine);
    }
}

#[test]
fn files_go_out_to_other_programs() {
    let (temp, engine, archive) = locked();
    let to = temp.path().join("out");
    let inside = archive.join("secret.txt");
    let ordinary = temp.path().join("none");
    let paths = [&inside, &ordinary].map(|path| {
        let (bytes, length) = raw(path);
        NcText { bytes, length }
    });
    let mut error = empty_error();
    // SAFETY: the texts are readable or null, and the error can be written to.
    unsafe {
        let mut give = |largest, error: &mut NcError| {
            nc_archive_give_out(
                paths.as_ptr(),
                2,
                raw(&to).0,
                raw(&to).1,
                largest,
                None,
                null_mut(),
                error,
            )
        };
        assert!(!give(99, &mut error));
        assert_eq!(error.code, NcErrorCode::Locked as u32);
        let (path, word) = (raw(&archive), b"open");
        assert!(nc_archive_unlock(
            path.0,
            path.1,
            word.as_ptr(),
            word.len(),
            null_mut()
        ));
        assert!(!give(3, &mut error));
        assert_eq!(error.code, NcErrorCode::TooLarge as u32);
        assert!(give(99, &mut error));
        let places = nc_archive_places_outside(paths.as_ptr(), 2, raw(&to).0, raw(&to).1);
        let places = text(places);
        let (first, second) = places.split_once('\0').unwrap();
        assert_eq!(fs::read_to_string(first).unwrap(), "the plan");
        assert_eq!(second, ordinary.to_str().unwrap());
        assert_eq!(text(nc_archive_places_outside(null(), 2, null(), 0)), "");
        assert!(nc_archive_give_out(
            null(),
            2,
            raw(&to).0,
            raw(&to).1,
            1,
            None,
            null_mut(),
            null_mut()
        ));
        nc_engine_free(engine);
    }
}

#[test]
fn null_is_harmless_and_mistakes_are_explained() {
    let (_temp, engine, archive) = locked();
    let mut error = empty_error();
    let (path, name) = (raw(&archive), b"x.7z");
    // SAFETY: the texts are readable or null, and the error can be written to.
    unsafe {
        assert!(!nc_archive_is_name(null(), 0));
        assert_eq!(text(nc_archive_of(null(), 0)), "");
        assert!(!nc_archive_progress(null(), 0, null_mut(), null_mut()));
        nc_archive_stop_listing(null(), 0);
        assert!(!nc_archive_needs_password(null(), 0, null_mut()));
        assert!(!nc_archive_unlock(null(), 0, null(), 0, null_mut()));
        let nothing =
            nc_archive_take_out(path.0, path.1, null(), 0, 1, None, null_mut(), &mut error);
        assert_eq!(text(nothing), "");
        assert_ne!(error.code, 0);
        assert_eq!(text(nc_pack_proposed_name(null(), 0)), "Archive");
        assert_eq!(text(nc_pack_proposed_name(path.0, path.1)), "x");
        nc_plan_look_again(engine, 5);
        nc_plan_look_again(null_mut(), 5);
        let folder = raw(archive.parent().unwrap());
        let mut pack = |engine, password: &[u8], format, level| {
            let job = nc_engine_pack(
                engine,
                path.0,
                path.1,
                folder.0,
                folder.1,
                name.as_ptr(),
                name.len(),
                password.as_ptr(),
                password.len(),
                format,
                level,
                false,
                &mut error,
            );
            assert_eq!(job, 0);
            message(&error).to_owned()
        };
        assert_eq!(
            pack(engine, b"x", 1, 1),
            "only a zip archive can have a password"
        );
        assert_eq!(pack(engine, b"", 6, 1), "there is no such kind of archive");
        assert_eq!(pack(engine, b"", 1, 3), "there is no such level");
        assert_ne!(pack(engine, b"\xFF", 0, 1), "");
        assert_eq!(pack(null_mut(), b"", 1, 1), "there is no engine");
        nc_engine_free(engine);
    }
}
