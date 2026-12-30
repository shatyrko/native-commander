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
        let mut wish = std::mem::zeroed::<NcReadWish>();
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

/// A PDF file with two empty pages, the second one wider than the first.
const TWO_PAGES: &[u8] = b"%PDF-1.4
1 0 obj <</Type/Catalog/Pages 2 0 R>> endobj
2 0 obj <</Type/Pages/Count 2/Kids[3 0 R 4 0 R]>> endobj
3 0 obj <</Type/Page/Parent 2 0 R/MediaBox[0 0 100 200]>> endobj
4 0 obj <</Type/Page/Parent 2 0 R/MediaBox[0 0 300 200]>> endobj
trailer <</Root 1 0 R>>
";

#[test]
fn pages_of_pdf_files() {
    unsafe extern "C" fn no(_: *mut std::ffi::c_void) -> bool {
        false
    }
    let temp = tempdir().unwrap();
    let path = temp.path().join("a.pdf");
    fs::write(&path, TWO_PAGES).unwrap();
    let name = path.as_os_str().as_encoded_bytes();
    // SAFETY: all texts are readable, all places are writable, and everything is freed once.
    unsafe {
        let mut error = std::mem::zeroed::<NcError>();
        let open = |name: &[u8], error: &mut NcError| {
            nc_pdf_open(name.as_ptr(), name.len(), null(), 0, error)
        };
        let pdf = open(name, &mut error);
        assert!(!pdf.is_null() && error.code == 0);
        assert_eq!((nc_pdf_page_count(pdf), nc_pdf_is_locked(pdf)), (2, false));
        let sources = [pdf.cast_const()];
        let make = |takes: &[NcTake], go_on, error: &mut NcError| {
            nc_pdf_assemble(
                sources.as_ptr(),
                1,
                takes.as_ptr(),
                takes.len(),
                go_on,
                null_mut(),
                error,
            )
        };
        let second = NcTake {
            source: 0,
            page: 1,
            turns: 5,
        };
        let made = make(&[second], None, &mut error);
        assert_eq!(error.code, 0);
        assert!(slice::from_raw_parts(made.data, made.length).starts_with(b"%PDF-"));
        let new = temp.path().join("b.pdf");
        fs::write(&new, slice::from_raw_parts(made.data, made.length)).unwrap();
        nc_bytes_free(made);
        let again = open(new.as_os_str().as_encoded_bytes(), &mut error);
        assert_eq!(nc_pdf_page_count(again), 1);
        nc_pdf_free(again);

        let made = make(&[second], Some(no), &mut error);
        assert_eq!((made.length, error.code), (0, 10));
        nc_bytes_free(made);
        let made = make(&[NcTake { page: 2, ..second }], None, &mut error);
        assert_eq!((made.length, error.code), (0, 4));
        nc_bytes_free(made);

        let mut facts = std::mem::zeroed::<NcShrunk>();
        facts.pictures = 9;
        let made = nc_pdf_shrink(pdf, 150, 70, &mut facts, None, null_mut(), &mut error);
        assert_eq!((error.code, facts.pictures), (0, 0));
        assert!(slice::from_raw_parts(made.data, made.length).starts_with(b"%PDF-"));
        nc_bytes_free(made);
        let made = nc_pdf_shrink(pdf, 0, 900, null_mut(), Some(no), null_mut(), &mut error);
        assert_eq!((made.length, error.code), (0, 10));
        nc_bytes_free(made);
        let made = nc_pdf_shrink(null(), 1, 1, null_mut(), None, null_mut(), &mut error);
        assert_eq!((made.length, error.code), (0, 4));
        nc_bytes_free(made);
        nc_pdf_free(pdf);

        assert!(open(b"/nowhere.pdf", &mut error).is_null());
        assert_eq!(nc_pdf_page_count(null()), 0);
        nc_pdf_free(null_mut());
    }
}
