//! Archives, models and texts that are shown, as a C program uses them.

#![allow(clippy::unwrap_used)]

use std::ffi::c_void;
use std::fs;
use std::os::unix::ffi::OsStrExt;
use std::ptr::{null, null_mut};
use std::slice;

use native_commander::*;

unsafe extern "C" fn no(_: *mut c_void) -> bool {
    false
}

/// # Safety
/// The text can be read.
unsafe fn read(text: NcText) -> String {
    // SAFETY: the same promise.
    String::from_utf8_lossy(unsafe { slice::from_raw_parts(text.bytes, text.length) }).into_owned()
}

/// A ZIP file with files that are not compressed.
fn zip(files: &[(&str, &str)]) -> Vec<u8> {
    let (mut out, mut list) = (Vec::new(), Vec::new());
    for (name, text) in files {
        let at = out.len() as u32;
        let mut sum = !0_u32;
        for byte in text.bytes() {
            sum ^= u32::from(byte);
            for _ in 0..8 {
                sum = if sum & 1 == 1 {
                    sum >> 1 ^ 0xedb8_8320
                } else {
                    sum >> 1
                };
            }
        }
        let length = text.len() as u32;
        let mut same = vec![20, 0, 0, 8, 0, 0, 0, 0, 0x21, 0x5c];
        for number in [!sum, length, length] {
            same.extend(number.to_le_bytes());
        }
        same.extend([name.len() as u8, 0, 0, 0]);
        out.extend(b"PK\x03\x04");
        out.extend(&same);
        out.extend([name.as_bytes(), text.as_bytes()].concat());
        list.extend(b"PK\x01\x02\x14\0");
        list.extend(&same);
        list.extend([0; 10]);
        list.extend(at.to_le_bytes());
        list.extend(name.as_bytes());
    }
    let (at, count) = (out.len() as u32, files.len() as u8);
    out.extend(&list);
    out.extend([b'P', b'K', 5, 6, 0, 0, 0, 0, count, 0, count, 0]);
    out.extend((list.len() as u32).to_le_bytes());
    out.extend(at.to_le_bytes());
    out.extend([0, 0]);
    out
}

#[test]
fn an_archive_tells_about_itself() {
    let folder = tempfile::tempdir().unwrap();
    let path = folder.path().join("a.zip");
    let files = [
        ("sea/one.txt", "hello"),
        ("sea/two.txt", "you"),
        ("read.me", "x"),
    ];
    fs::write(&path, zip(&files)).unwrap();
    let path = path.as_os_str().as_bytes();
    // SAFETY: all texts are readable, all places are writable, and everything is freed once.
    unsafe {
        assert!(nc_about_is_name(b"a.jar".as_ptr(), 5) && !nc_about_is_name(b"a.txt".as_ptr(), 5));
        let mut error = std::mem::zeroed::<NcError>();
        let about = nc_about_read(path.as_ptr(), path.len(), None, null_mut(), &mut error);
        let view = &*about;
        assert_eq!((error.code, view.sort, view.files, view.size), (0, 0, 3, 9));
        assert!(!view.is_locked && !view.is_cut);
        let top = slice::from_raw_parts(view.top, view.top_count);
        assert_eq!(
            (read(top[0].name), top[0].files, top[0].size),
            ("sea".to_owned(), 2, 8)
        );
        assert!(top[0].is_folder && !top[1].is_folder && read(top[1].name) == "read.me");
        assert_eq!((view.name.length, view.need_count), (0, 0));
        nc_about_free(about);
        let cut = nc_about_read(path.as_ptr(), path.len(), Some(no), null_mut(), null_mut());
        assert!(cut.is_null() || (*cut).is_cut);
        nc_about_free(cut);
        assert!(nc_about_read(b"/no.zip".as_ptr(), 7, None, null_mut(), &mut error).is_null());
        assert_eq!(error.code, 1);
        assert!(nc_about_read(null(), 0, None, null_mut(), null_mut()).is_null());
        nc_about_free(null_mut());
    }
}

#[test]
fn a_model_is_drawn() {
    let folder = tempfile::tempdir().unwrap();
    let path = folder.path().join("a.obj");
    fs::write(&path, "v 0 0 0\nv 4 0 0\nv 4 3 0\nv 0 3 0\nf 1 2 3 4\n").unwrap();
    let path = path.as_os_str().as_bytes();
    // SAFETY: all texts are readable, all places are writable, and everything is freed once.
    unsafe {
        assert!(nc_model_is_name(path.as_ptr(), path.len()));
        let mut error = std::mem::zeroed::<NcError>();
        let model = nc_model_open(path.as_ptr(), path.len(), None, null_mut(), &mut error);
        let mut size = [9.0; 3];
        assert_eq!(
            (nc_model_triangles(model, size.as_mut_ptr()), size),
            (2, [4.0, 3.0, 0.0])
        );
        let view = NcView {
            turn: 0.0,
            tilt: 0.0,
            zoom: 1.0,
            shift_x: 0.0,
            shift_y: 0.0,
            color: 0xff00_00ff,
            is_fine: false,
        };
        let mut pixels = vec![7_u32; 40 * 30];
        nc_model_draw(model, &view, pixels.as_mut_ptr(), 40, 30);
        assert_eq!(
            (pixels[0], pixels[15 * 40 + 20] & 0xffff_ff00),
            (0, 0xff00_0000)
        );
        assert!(pixels[15 * 40 + 20] & 0xff > 80);
        nc_model_draw(null(), &view, pixels.as_mut_ptr(), 40, 30);
        assert!(pixels.iter().all(|pixel| *pixel == 0));
        nc_model_draw(model, null(), null_mut(), 40, 30);
        nc_model_free(model);
        nc_model_free(null_mut());
        assert_eq!(nc_model_triangles(null(), null_mut()), 0);
        assert!(
            nc_model_open(path.as_ptr(), path.len(), Some(no), null_mut(), &mut error).is_null()
        );
        assert_eq!(error.code, 10);
        assert!(nc_model_open(b"/no.stl".as_ptr(), 7, None, null_mut(), &mut error).is_null());
        assert_eq!(error.code, 1);
    }
}

#[test]
fn a_text_gets_lines() {
    let text = b"{\"a\":[1,2],\"b\":{\"c\":null}}";
    // SAFETY: all texts are readable, and everything is freed once.
    unsafe {
        let tidied = nc_text_tidy(b"a.json".as_ptr(), 6, text.as_ptr(), text.len());
        let lines = slice::from_raw_parts(tidied.data, tidied.length);
        assert!(
            lines.starts_with(b"{\n") && lines.iter().filter(|byte| **byte == b'\n').count() > 4
        );
        nc_bytes_free(tidied);
        for (name, text) in [
            ("a.txt", "{\"a\":1}"),
            ("a.json", "{\"a\":"),
            ("a.json", ""),
        ] {
            assert_eq!(
                nc_text_tidy(name.as_ptr(), name.len(), text.as_ptr(), text.len()).length,
                0
            );
        }
        assert_eq!(nc_text_tidy(null(), 0, null(), 0).length, 0);
    }
}
