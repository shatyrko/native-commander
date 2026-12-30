//! Documents through the C interface.

use std::fs;
use std::ptr::{null, null_mut};
use std::slice;

use native_commander::*;
use tempfile::tempdir;

/// # Safety
/// `document` is living.
unsafe fn markdown(document: *const NcDocument) -> String {
    let mut length = 0;
    // SAFETY: the text belongs to the document, which is living.
    let text =
        unsafe { slice::from_raw_parts(nc_document_markdown(document, &mut length), length) };
    String::from_utf8(text.to_vec()).unwrap()
}

#[test]
fn a_document_is_read_and_saved() {
    let temp = tempdir().unwrap();
    let path = temp.path().join("page.html");
    fs::write(
        &path,
        "<h1>Title</h1><img src='data:image/gif;base64,R0lGODlhAQ=='>",
    )
    .unwrap();
    let name = path.as_os_str().as_encoded_bytes();
    let folder = temp.path().as_os_str().as_encoded_bytes();
    // SAFETY: all texts are readable, all places are writable, and everything is freed once.
    unsafe {
        let mut error = std::mem::zeroed::<NcError>();
        assert_eq!(nc_document_reading(name.as_ptr(), name.len()), 1);
        assert_eq!(nc_document_reading(b"a.exe".as_ptr(), 5), 0);
        let mut wish = std::mem::zeroed::<NcWish>();
        wish.whole = true;
        let document = nc_document_read(name.as_ptr(), name.len(), &wish, &mut error);
        assert!(!document.is_null() && error.code == 0);
        assert_eq!(markdown(document), "# Title\n\n![](image1.gif)\n");
        assert_eq!(nc_document_picture_count(document), 1);
        let (mut own, mut own_length, mut length) = (null(), 0, 0);
        let picture = nc_document_picture(document, 0, &mut own, &mut own_length, &mut length);
        assert_eq!(slice::from_raw_parts(own, own_length), b"image1.gif");
        assert!(slice::from_raw_parts(picture, length).starts_with(b"GIF89a"));
        nc_document_picture(document, 1, &mut own, &mut own_length, &mut length);
        assert_eq!((own_length, length), (0, 0));

        let save = |name: &[u8], error: &mut NcError| {
            nc_document_save(
                document,
                folder.as_ptr(),
                folder.len(),
                name.as_ptr(),
                name.len(),
                error,
            )
        };
        let saved = save(b"note", &mut error);
        assert_eq!(
            slice::from_raw_parts(saved.data, saved.length),
            format!("{0}/note.md\0{0}/note files\0", temp.path().display()).as_bytes()
        );
        nc_bytes_free(saved);
        assert!(temp.path().join("note files/image1.gif").exists());
        assert!(save(b"../note", &mut error).data.is_null());
        assert_eq!(error.code, NcErrorCode::InvalidArgument as u32);
        nc_document_free(document);

        fs::write(temp.path().join("a.docx"), "no").unwrap();
        let broken = temp.path().join("a.docx");
        let broken = broken.as_os_str().as_encoded_bytes();
        assert!(nc_document_read(broken.as_ptr(), broken.len(), null(), &mut error).is_null());
        assert_eq!(error.code, NcErrorCode::Damaged as u32);
        nc_document_free(null_mut());
    }
}

#[test]
fn printed_pages_become_a_document() {
    let text = |text: &'static str, top, height| NcPiece {
        text: text.as_ptr(),
        text_length: text.len(),
        link: null(),
        link_length: 0,
        left: 50.0,
        top,
        width: height * 0.5 * text.len() as f32,
        height,
        size: 0.0,
        look: 0,
    };
    let pieces = [
        text("Title", 100.0, 20.0),
        text("The text below", 140.0, 10.0),
        text("the title.", 152.0, 10.0),
    ];
    // SAFETY: the texts are readable, and the pages and the document are freed once.
    unsafe {
        let pages = nc_pages_new();
        nc_pages_add(pages, 800.0, pieces.as_ptr(), pieces.len());
        nc_pages_add(pages, 800.0, null(), 0);
        let document = nc_pages_end(pages);
        assert_eq!(markdown(document), "# Title\n\nThe text below the title.\n");
        nc_document_free(document);
        assert!(nc_pages_end(null_mut()).is_null());
    }
}
