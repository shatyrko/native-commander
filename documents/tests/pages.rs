//! New PDF files out of pages of others.

use std::collections::BTreeMap;
use std::path::PathBuf;
use std::sync::Arc;

use lopdf::encryption::crypt_filters::{Aes128CryptFilter, Aes256CryptFilter, CryptFilter};
use lopdf::{
    Dictionary, Document, EncryptionState, EncryptionVersion, Object, ObjectId, Permissions,
    Stream, dictionary, text_string,
};
use nc_documents::{Pdf, Problem, Take, assemble};
use tempfile::TempDir;

/// A document with four pages in two groups. The first page leads to the third one by a name and to the second
/// one directly, the second one has a field to fill in, and the list of things for all pages has a picture that
/// only the fourth one shows. Two chapters, and one inside the first.
fn book(name: &str) -> Document {
    let mut made = Document::with_version("1.4");
    let root = made.new_object_id();
    let groups = [made.new_object_id(), made.new_object_id()];
    let pages: Vec<ObjectId> = (0..4).map(|_| made.new_object_id()).collect();
    let font = made.add_object(dictionary! {
        "Type" => "Font", "Subtype" => "Type1", "BaseFont" => "Helvetica",
    });
    let picture = made.add_object(Stream::new(
        dictionary! {
            "Type" => "XObject", "Subtype" => "Image", "Width" => 1, "Height" => 1,
            "ColorSpace" => "DeviceGray", "BitsPerComponent" => 8,
        },
        format!("picture of {name}").into_bytes(),
    ));
    let shared = made.add_object(dictionary! {
        "Font" => dictionary! { "F1" => font },
        "XObject" => dictionary! { "Im1" => picture },
    });
    let link = |place: Object| {
        dictionary! {
            "Type" => "Annot", "Subtype" => "Link", "Rect" => vec![0.into(), 0.into(), 9.into(), 9.into()],
            "Dest" => place,
        }
    };
    let to_third = made.add_object(link(Object::string_literal("third")));
    let to_second = made.add_object(link(vec![pages[1].into(), "Fit".into()].into()));
    let field = made.add_object(dictionary! {
        "Type" => "Annot", "Subtype" => "Widget", "FT" => "Tx", "T" => text_string("city"),
        "V" => text_string("Київ"), "Rect" => vec![0.into(), 0.into(), 9.into(), 9.into()], "P" => pages[1],
    });
    for (index, &page) in pages.iter().enumerate() {
        let shows = if index == 3 { " /Im1 Do" } else { "" };
        let contents = made.add_object(Stream::new(
            Dictionary::new(),
            format!("BT /F1 12 Tf ({name}{}) Tj ET{shows}", index + 1).into_bytes(),
        ));
        let mut dict = dictionary! {
            "Type" => "Page", "Parent" => groups[index / 2], "Contents" => contents,
        };
        match index {
            0 => dict.set("Annots", vec![to_third.into(), to_second.into()]),
            1 => dict.set("Annots", vec![field.into()]),
            _ => {}
        }
        made.objects.insert(page, dict.into());
    }
    for (index, &group) in groups.iter().enumerate() {
        let kids: Vec<Object> = pages[index * 2..index * 2 + 2]
            .iter()
            .map(|&page| page.into())
            .collect();
        let mut dict =
            dictionary! { "Type" => "Pages", "Parent" => root, "Kids" => kids, "Count" => 2 };
        if index == 1 {
            dict.set("Rotate", 90);
        }
        made.objects.insert(group, dict.into());
    }
    made.objects.insert(
        root,
        dictionary! {
            "Type" => "Pages", "Count" => 4, "Resources" => shared,
            "Kids" => vec![groups[0].into(), groups[1].into()],
            "MediaBox" => vec![0.into(), 0.into(), 200.into(), 300.into()],
        }
        .into(),
    );
    let outlines = made.new_object_id();
    let chapters = [
        made.new_object_id(),
        made.new_object_id(),
        made.new_object_id(),
    ];
    let chapter = |title: &str, parent: ObjectId, page: ObjectId| {
        dictionary! {
            "Title" => text_string(title), "Parent" => parent, "Dest" => vec![page.into(), "Fit".into()],
        }
    };
    let mut first = chapter("One", outlines, pages[0]);
    first.set("Next", chapters[2]);
    first.set("First", chapters[1]);
    first.set("Last", chapters[1]);
    first.set("Count", 1);
    let mut last = chapter("Three", outlines, pages[2]);
    last.set("Prev", chapters[0]);
    let inner = chapter("Two", chapters[0], pages[1]);
    for (id, dict) in chapters.into_iter().zip([first, inner, last]) {
        made.objects.insert(id, dict.into());
    }
    made.objects.insert(
        outlines,
        dictionary! { "Type" => "Outlines", "First" => chapters[0], "Last" => chapters[2], "Count" => 3 }.into(),
    );
    let names = vec![
        Object::string_literal("third"),
        vec![pages[2].into(), "Fit".into()].into(),
    ];
    let catalog = made.add_object(dictionary! {
        "Type" => "Catalog", "Pages" => root, "Outlines" => outlines,
        "Names" => dictionary! { "Dests" => dictionary! { "Names" => names } },
        "AcroForm" => dictionary! { "Fields" => vec![field.into()] },
    });
    let about = made.add_object(dictionary! { "Title" => text_string("Ein Buch (süß)") });
    made.trailer.set("Root", catalog);
    made.trailer.set("Info", about);
    let own = Object::string_literal("0123456789abcdef");
    made.trailer.set("ID", vec![own.clone(), own]);
    made
}

struct Shelf {
    folder: TempDir,
}

impl Shelf {
    fn new() -> Self {
        Self {
            folder: tempfile::tempdir().unwrap(),
        }
    }

    fn put(&self, name: &str, bytes: &[u8]) -> PathBuf {
        let path = self.folder.path().join(name);
        std::fs::write(&path, bytes).unwrap();
        path
    }

    fn save(&self, name: &str, mut document: Document) -> PathBuf {
        let mut bytes = Vec::new();
        document.save_to(&mut bytes).unwrap();
        self.put(name, &bytes)
    }

    fn book(&self, name: &str) -> Pdf {
        Pdf::open(&self.save(&format!("{name}.pdf"), book(name)), "").unwrap()
    }
}

fn take(source: usize, page: usize, turns: u8) -> Take {
    Take {
        source,
        page,
        turns,
    }
}

fn made(sources: &[&Pdf], takes: &[Take]) -> Document {
    let bytes = assemble(sources, takes, &mut || true).unwrap();
    Document::load_mem(&bytes).unwrap()
}

fn own_or_inherited<'a>(document: &'a Document, id: ObjectId, key: &[u8]) -> Option<&'a Object> {
    let dict = document.get_dictionary(id).unwrap();
    dict.get(key).ok().or_else(|| {
        let parent = dict.get(b"Parent").and_then(Object::as_reference).ok()?;
        own_or_inherited(document, parent, key)
    })
}

/// What is written on each page, and how it is turned.
fn seen(document: &Document) -> Vec<(String, i64)> {
    let page = |id: ObjectId| {
        let text = String::from_utf8(document.get_page_content(id).unwrap()).unwrap();
        let start = text.find('(').unwrap() + 1;
        assert!(own_or_inherited(document, id, b"MediaBox").is_some());
        assert!(own_or_inherited(document, id, b"Resources").is_some());
        let turns =
            own_or_inherited(document, id, b"Rotate").map_or(0, |turns| turns.as_i64().unwrap());
        (text[start..text.find(')').unwrap()].to_string(), turns)
    };
    document.page_iter().map(page).collect()
}

fn catalog(document: &Document) -> &Dictionary {
    document.catalog().unwrap()
}

/// The titles of all chapters with the number of the page they lead to, and how deep they are.
fn chapters(document: &Document) -> Vec<(usize, String, Option<usize>)> {
    fn walk(
        document: &Document,
        dict: &Dictionary,
        depth: usize,
        all: &mut Vec<(usize, String, Option<usize>)>,
    ) {
        let mut next = dict.get(b"First").and_then(Object::as_reference).ok();
        while let Some(id) = next {
            let one = document.get_dictionary(id).unwrap();
            let title = lopdf::decode_text_string(one.get(b"Title").unwrap()).unwrap();
            let page = one.get(b"Dest").ok().map(|place| page_of(document, place));
            all.push((depth, title, page));
            walk(document, one, depth + 1, all);
            next = one.get(b"Next").and_then(Object::as_reference).ok();
        }
    }
    let mut all = Vec::new();
    if let Ok(root) = catalog(document).get(b"Outlines") {
        walk(
            document,
            document.dereference(root).unwrap().1.as_dict().unwrap(),
            0,
            &mut all,
        );
    }
    all
}

fn page_of(document: &Document, place: &Object) -> usize {
    let place = document.dereference(place).unwrap().1.as_array().unwrap();
    let page = place[0].as_reference().unwrap();
    document.page_iter().position(|id| id == page).unwrap()
}

/// Where the links of a page lead to.
fn links(document: &Document, page: usize) -> Vec<usize> {
    let id = document.page_iter().nth(page).unwrap();
    let Ok(notes) = document.get_dictionary(id).unwrap().get(b"Annots") else {
        return Vec::new();
    };
    let notes = document.dereference(notes).unwrap().1.as_array().unwrap();
    notes
        .iter()
        .map(|note| document.dereference(note).unwrap().1.as_dict().unwrap())
        .filter(|note| note.get(b"Subtype").unwrap().as_name().unwrap() == b"Link")
        .map(|note| page_of(document, note.get(b"Dest").unwrap()))
        .collect()
}

fn holds(document: &Document, text: &str) -> bool {
    let streams = document
        .objects
        .values()
        .filter_map(|object| object.as_stream().ok());
    streams.into_iter().any(|stream| {
        let plain = stream
            .decompressed_content()
            .unwrap_or(stream.content.clone());
        plain
            .windows(text.len())
            .any(|part| part == text.as_bytes())
    })
}

#[test]
fn pages_in_any_order() {
    let shelf = Shelf::new();
    let (a, b) = (shelf.book("a"), shelf.book("b"));
    assert_eq!((a.page_count(), a.is_locked()), (4, false));
    let mixed = made(
        &[&a, &b],
        &[
            take(1, 2, 0),
            take(0, 0, 1),
            take(1, 0, 3),
            take(0, 2, 3),
            take(0, 0, 0),
        ],
    );
    let expected = [("b3", 90), ("a1", 90), ("b1", 270), ("a3", 0), ("a1", 0)];
    assert_eq!(
        seen(&mixed),
        expected.map(|(text, turns)| (text.to_string(), turns))
    );
    // A link leads to the page of its own file, and one to a page that did not come along is gone.
    assert_eq!(links(&mixed, 1), [3]);
    assert_eq!(links(&mixed, 2), [0]);
    // Nobody shows the picture.
    assert!(!holds(&mixed, "picture of"));
    let fourth = made(&[&a], &[take(0, 3, 0)]);
    assert!(holds(&fourth, "picture of a"));
    assert!(!holds(&fourth, "(a1)"));
}

#[test]
fn whole_files_one_after_the_other() {
    let shelf = Shelf::new();
    let (a, b) = (shelf.book("a"), shelf.book("b"));
    let all: Vec<Take> = (0..8).map(|at| take(at / 4, at % 4, 0)).collect();
    let both = made(&[&a, &b], &all);
    assert_eq!(both.page_iter().count(), 8);
    assert_eq!((links(&both, 0), links(&both, 4)), (vec![2, 1], vec![6, 5]));
    let titles: Vec<(usize, String, Option<usize>)> = chapters(&both);
    let expected = [
        (0, "a", 0),
        (1, "One", 0),
        (2, "Two", 1),
        (1, "Three", 2),
        (0, "b", 4),
        (1, "One", 4),
        (2, "Two", 5),
        (1, "Three", 6),
    ];
    assert_eq!(
        titles,
        expected.map(|(depth, title, page)| (depth, title.to_string(), Some(page)))
    );
    let form = both
        .dereference(catalog(&both).get(b"AcroForm").unwrap())
        .unwrap()
        .1
        .as_dict()
        .unwrap();
    let fields = both
        .dereference(form.get(b"Fields").unwrap())
        .unwrap()
        .1
        .as_array()
        .unwrap();
    assert_eq!(fields.len(), 2);
}

#[test]
fn everything_of_a_single_file_stays() {
    let shelf = Shelf::new();
    let a = shelf.book("a");
    let all: Vec<Take> = (0..4)
        .map(|page| take(0, page, u8::from(page == 1)))
        .collect();
    let copy = made(&[&a], &all);
    assert_eq!(
        seen(&copy).iter().map(|page| page.1).collect::<Vec<_>>(),
        [0, 90, 90, 90]
    );
    assert!(catalog(&copy).has(b"Names"));
    let about = copy.trailer.get(b"Info").unwrap().as_reference().unwrap();
    let title = copy.get_dictionary(about).unwrap().get(b"Title").unwrap();
    assert_eq!(lopdf::decode_text_string(title).unwrap(), "Ein Buch (süß)");
    // A part of it has only its own chapters and fields.
    let part = made(&[&a], &[take(0, 2, 0), take(0, 3, 0)]);
    assert_eq!(chapters(&part), [(0, "Three".to_string(), Some(0))]);
    assert!(!catalog(&part).has(b"AcroForm"));
}

fn locked(way: u8, user: &str, owner: &str) -> Document {
    let mut document = book("secret");
    let permissions = Permissions::PRINTABLE;
    let filters = |filter: Arc<dyn CryptFilter>| BTreeMap::from([(b"StdCF".to_vec(), filter)]);
    let state = match way {
        1 => EncryptionState::try_from(EncryptionVersion::V1 {
            document: &document,
            owner_password: owner,
            user_password: user,
            permissions,
        }),
        2 => EncryptionState::try_from(EncryptionVersion::V2 {
            document: &document,
            owner_password: owner,
            user_password: user,
            key_length: 128,
            permissions,
        }),
        4 => EncryptionState::try_from(EncryptionVersion::V4 {
            document: &document,
            encrypt_metadata: true,
            crypt_filters: filters(Arc::new(Aes128CryptFilter)),
            stream_filter: b"StdCF".to_vec(),
            string_filter: b"StdCF".to_vec(),
            owner_password: owner,
            user_password: user,
            permissions,
        }),
        _ => EncryptionState::try_from(EncryptionVersion::V5 {
            encrypt_metadata: true,
            crypt_filters: filters(Arc::new(Aes256CryptFilter)),
            file_encryption_key: &[7; 32],
            stream_filter: b"StdCF".to_vec(),
            string_filter: b"StdCF".to_vec(),
            owner_password: owner,
            user_password: user,
            permissions,
        }),
    };
    document.encrypt(&state.unwrap()).unwrap();
    document
}

#[test]
fn locked_files() {
    let shelf = Shelf::new();
    for way in [1, 2, 4, 5] {
        let path = shelf.save("locked.pdf", locked(way, "open", "boss"));
        assert!(
            matches!(Pdf::open(&path, ""), Err(Problem::Locked)),
            "way {way}"
        );
        assert!(
            matches!(Pdf::open(&path, "Open"), Err(Problem::WrongPassword)),
            "way {way}"
        );
        for password in ["open", "boss"] {
            let pdf = Pdf::open(&path, password).unwrap();
            assert!(pdf.is_locked());
            let all: Vec<Take> = (0..4).map(|page| take(0, page, 0)).collect();
            let open = made(&[&pdf], &all);
            assert!(!open.trailer.has(b"Encrypt"));
            assert_eq!(seen(&open)[0].0, "secret1", "way {way}, {password}");
            assert_eq!(chapters(&open)[2].1, "Three");
        }
        // Everybody may read this one, but not change it.
        let path = shelf.save("limited.pdf", locked(way, "", "boss"));
        assert_eq!(
            seen(&made(&[&Pdf::open(&path, "").unwrap()], &[take(0, 1, 0)]))[0].0,
            "secret2"
        );
    }
}

#[test]
fn files_that_are_not_quite_right() {
    let shelf = Shelf::new();
    // As somebody would write it by hand.
    let simple = b"%PDF-1.4
1 0 obj <</Type/Catalog/Pages 2 0 R>> endobj
2 0 obj <</Type/Pages/Count 2/Kids[3 0 R 4 0 R]>> endobj
3 0 obj <</Type/Page/Parent 2 0 R/MediaBox[0 0 100 200]>> endobj
4 0 obj <</Type/Page/Parent 2 0 R/MediaBox[0 0 300 200]>> endobj
trailer <</Root 1 0 R>>
";
    let simple = shelf.put("simple.pdf", simple);
    assert_eq!(Pdf::open(&simple, "").unwrap().page_count(), 2);
    let mut bytes = Vec::new();
    book("a").save_to(&mut bytes).unwrap();
    let opens = |bytes: &[u8]| {
        let pdf = Pdf::open(&shelf.put("odd.pdf", bytes), "").unwrap();
        assert_eq!(
            seen(&made(&[&pdf], &[take(0, 1, 0), take(0, 0, 0)]))[0].0,
            "a2"
        );
    };
    opens(&bytes);
    opens(&[b"HTTP/1.1 200 OK\r\n\r\n".as_slice(), &bytes].concat());
    let last = |word: &[u8]| {
        bytes
            .windows(word.len())
            .rposition(|part| part == word)
            .unwrap()
    };
    let list = last(b"startxref");
    // The list of all objects is somewhere else, or not there at all.
    opens(&[&bytes[..list], b"startxref\n12\n%%EOF"].concat());
    opens(&bytes[..last(b"endobj") + 6]);
    // But not if a page is missing, or what is on it.
    let refuses = |bytes: &[u8]| {
        let path = shelf.put("odd.pdf", bytes);
        assert!(matches!(Pdf::open(&path, ""), Err(Problem::Broken)));
    };
    for word in [b"(a4)".as_slice(), b"/Contents"] {
        let mut without = bytes[..last(b"endobj") + 6].to_vec();
        let place = last(word);
        let start = without[..place]
            .windows(4)
            .rposition(|part| part == b" obj")
            .unwrap();
        without[start + 1] = b'x';
        refuses(&without);
    }
    // The length of the contents of a page is not true.
    let mut wrong = bytes.clone();
    let place = wrong.windows(4).position(|part| part == b"(a2)").unwrap();
    let length = wrong[..place]
        .windows(8)
        .rposition(|part| part == b"/Length ")
        .unwrap()
        + 8;
    wrong[length] = b'9';
    opens(&wrong);
    // A text about locks does not make a locked file.
    let mut speaks = book("a");
    speaks.add_object(Stream::new(Dictionary::new(), b"/Encrypt 5 0 R".to_vec()));
    let mut bytes = Vec::new();
    speaks.save_to(&mut bytes).unwrap();
    opens(&bytes);
}

#[test]
fn what_is_refused() {
    let shelf = Shelf::new();
    let open = |bytes: &[u8]| Pdf::open(&shelf.put("no.pdf", bytes), "").map(|_| ());
    assert!(matches!(open(b""), Err(Problem::Broken)));
    assert!(matches!(open(b"%PDF-1.4\n"), Err(Problem::Broken)));
    assert!(matches!(open(&[0; 5000]), Err(Problem::Broken)));
    assert!(matches!(
        Pdf::open(&shelf.folder.path().join("gone"), ""),
        Err(Problem::System(_))
    ));
    let a = shelf.book("a");
    let mut always = || true;
    assert!(matches!(
        assemble(&[&a], &[], &mut always),
        Err(Problem::Unknown)
    ));
    assert!(matches!(
        assemble(&[&a], &[take(0, 4, 0)], &mut always),
        Err(Problem::Unknown)
    ));
    assert!(matches!(
        assemble(&[&a], &[take(1, 0, 0)], &mut always),
        Err(Problem::Unknown)
    ));
    assert!(matches!(
        assemble(&[&a], &[take(0, 1, 0)], &mut || false),
        Err(Problem::Stopped)
    ));
}

#[test]
fn names_texts_and_numbers_are_written_as_they_were() {
    let shelf = Shelf::new();
    let mut odd = book("a");
    let values = dictionary! {
        "A#b c/ü" => Object::Name(b"x y(z)#".to_vec()),
        "Text" => Object::string_literal(b"a(b\\c)\r\n\rd\0\xFF(".to_vec()),
        "Hex" => Object::String(b"\x01\xFE".to_vec(), lopdf::StringFormat::Hexadecimal),
        "Small" => 0.000_001_5_f32,
        "Large" => -1_234_567.5_f32,
        "Nothing" => Object::Null,
        "Yes" => true,
        "List" => vec![1.into(), Object::Boolean(false), Object::Array(Vec::new())],
    };
    let id = odd
        .catalog()
        .unwrap()
        .get(b"Pages")
        .unwrap()
        .as_reference()
        .unwrap();
    let page = odd.page_iter().next().unwrap();
    assert_ne!(id, page);
    odd.get_dictionary_mut(page)
        .unwrap()
        .set("PieceInfo", values.clone());
    let pdf = Pdf::open(&shelf.save("odd.pdf", odd), "").unwrap();
    let copy = made(
        &[&pdf],
        &(0..4).map(|page| take(0, page, 0)).collect::<Vec<_>>(),
    );
    let page = copy.page_iter().next().unwrap();
    let kept = copy
        .get_dictionary(page)
        .unwrap()
        .get(b"PieceInfo")
        .unwrap();
    let kept = copy.dereference(kept).unwrap().1.as_dict().unwrap();
    for (key, value) in values.iter() {
        assert_eq!(
            kept.get(key).unwrap(),
            value,
            "{}",
            String::from_utf8_lossy(key)
        );
    }
}
