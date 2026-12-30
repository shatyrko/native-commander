//! Changing texts through the C interface.

use std::fs;
use std::ptr::{null, null_mut};
use std::slice;

use native_commander::*;
use tempfile::tempdir;

#[test]
fn a_text_is_opened_changed_and_saved() {
    let temp = tempdir().unwrap();
    let path = temp.path().join("note.txt");
    fs::write(&path, "one\r\ntwo\r\n").unwrap();
    let name = path.as_os_str().as_encoded_bytes();
    // SAFETY: all texts are readable, all places are writable, and everything is freed once.
    unsafe {
        let mut error = std::mem::zeroed::<NcError>();
        let mut text = std::mem::zeroed::<NcBytes>();
        let too_large = nc_text_open(name.as_ptr(), name.len(), 3, &mut text, &mut error);
        assert!(too_large.is_null() && text.data.is_null());
        assert_eq!(error.code, NcErrorCode::TooLarge as u32);

        let file = nc_text_open(name.as_ptr(), name.len(), 1000, &mut text, &mut error);
        assert!(!file.is_null() && error.code == 0);
        assert_eq!(slice::from_raw_parts(text.data, text.length), b"one\ntwo\n");
        nc_bytes_free(text);
        assert!(!nc_text_is_outdated(file));

        let save = |new: &[u8], anyway, error: &mut NcError| {
            nc_text_save(file, new.as_ptr(), new.len(), anyway, error)
        };
        assert!(save(b"one\nnew\ntwo\n", false, &mut error));
        assert_eq!(fs::read(&path).unwrap(), b"one\r\nnew\r\ntwo\r\n");
        assert!(!save(b"\xFF", false, &mut error));

        fs::write(&path, "somebody else").unwrap();
        assert!(nc_text_is_outdated(file));
        assert!(!save(b"mine", false, &mut error));
        assert_eq!(error.code, NcErrorCode::Changed as u32);
        assert!(save(b"mine", true, &mut error));
        assert_eq!(fs::read(&path).unwrap(), b"mine");
        fs::remove_file(&path).unwrap();
        assert!(!save(b"mine", false, &mut error));
        assert_eq!(error.code, NcErrorCode::NotFound as u32);
        // An empty text is a text, also as a null pointer.
        assert!(nc_text_save(file, null(), 0, true, &mut error));
        assert_eq!(fs::read(&path).unwrap(), b"");
        nc_text_free(file);

        assert!(!nc_text_save(null_mut(), null(), 0, true, null_mut()));
        assert!(!nc_text_is_outdated(null()));
        nc_text_free(null_mut());
    }
}
