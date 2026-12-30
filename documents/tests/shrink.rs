//! PDF files that get smaller.

use lopdf::{Dictionary, Document, Object, ObjectId, Stream, dictionary};
use nc_documents::{Fineness, Pdf, Problem, Shrunk, Spot, shrink};

const SMALL: Fineness = Fineness {
    dots: 100,
    quality: 60,
};

/// The dots of a picture with soft changes, as in a photograph.
fn photograph(width: usize, height: usize, parts: usize) -> Vec<u8> {
    let grain = |at: usize| (at.wrapping_mul(2_654_435_761) >> 13) % 24;
    (0..width * height * parts)
        .map(|at| {
            let (x, y) = (at / parts % width, at / parts / width);
            (20 + x * 150 / width + y * 50 / height + grain(at)) as u8
        })
        .collect()
}

/// Letters on a screen: only two colors, and hard edges.
fn letters(width: usize, height: usize) -> Vec<u8> {
    let is_ink = |at: usize| (at % width / 8) % 3 == 0 && (at / width / 8) % 2 == 0;
    (0..width * height).map(|at| u8::from(is_ink(at))).collect()
}

fn picture(width: usize, height: usize, space: impl Into<Object>, bytes: Vec<u8>) -> Stream {
    let dict = dictionary! {
        "Type" => "XObject", "Subtype" => "Image", "Width" => width as i64, "Height" => height as i64,
        "ColorSpace" => space, "BitsPerComponent" => 8,
    };
    Stream::new(dict, bytes)
}

/// A page of 200 x 300 points that draws these things.
fn page(contents: &str, objects: Dictionary, document: &mut Document) -> Dictionary {
    let contents = document.add_object(Stream::new(Dictionary::new(), contents.into()));
    dictionary! {
        "Type" => "Page", "Contents" => contents,
        "MediaBox" => vec![0.into(), 0.into(), 200.into(), 300.into()],
        "Resources" => dictionary! { "XObject" => objects },
    }
}

fn save(mut document: Document, pages: Vec<Dictionary>) -> Vec<u8> {
    let root = document.new_object_id();
    let kids: Vec<Object> = pages
        .into_iter()
        .map(|mut page| {
            page.set("Parent", root);
            document.add_object(page).into()
        })
        .collect();
    let count = kids.len() as i64;
    let groups = dictionary! { "Type" => "Pages", "Kids" => kids, "Count" => count };
    document.objects.insert(root, groups.into());
    let catalog = document.add_object(dictionary! { "Type" => "Catalog", "Pages" => root });
    document.trailer.set("Root", catalog);
    let mut bytes = Vec::new();
    document.save_to(&mut bytes).unwrap();
    bytes
}

fn open(bytes: &[u8]) -> Pdf {
    let folder = tempfile::tempdir().unwrap();
    let path = folder.path().join("a.pdf");
    std::fs::write(&path, bytes).unwrap();
    Pdf::open(&path, "").unwrap()
}

fn made(bytes: &[u8]) -> (Shrunk, Document) {
    let made = shrink(&open(bytes), SMALL, &mut || true).unwrap();
    let document = Document::load_mem(&made.bytes).unwrap();
    (made, document)
}

/// The picture with this name on a page, also inside a form.
fn drawn<'a>(document: &'a Document, page: usize, names: &[&str]) -> (ObjectId, &'a Stream) {
    let id = document.page_iter().nth(page).unwrap();
    let mut dict = document.get_dictionary(id).unwrap();
    let mut found = None;
    for name in names {
        let resources = document.get_dict_in_dict(dict, b"Resources").unwrap();
        let objects = document.get_dict_in_dict(resources, b"XObject").unwrap();
        let id = objects
            .get(name.as_bytes())
            .unwrap()
            .as_reference()
            .unwrap();
        let stream = document.get_object(id).unwrap().as_stream().unwrap();
        dict = &stream.dict;
        found = Some((id, stream));
    }
    found.unwrap()
}

fn size(stream: &Stream) -> (i64, i64) {
    let side = |key: &[u8]| stream.dict.get(key).unwrap().as_i64().unwrap();
    (side(b"Width"), side(b"Height"))
}

fn filter(stream: &Stream) -> &[u8] {
    stream.dict.get(b"Filter").unwrap().as_name().unwrap()
}

#[test]
fn pictures_get_as_many_dots_as_their_place_needs() {
    let mut document = Document::with_version("1.4");
    let mask = document.add_object(picture(800, 600, "DeviceGray", photograph(800, 600, 1)));
    let mut round = picture(800, 600, "DeviceRGB", photograph(800, 600, 3));
    round.dict.set("SMask", mask);
    let round = document.add_object(round);
    let list = Object::string_literal(vec![255, 255, 255, 10, 20, 30]);
    let space: Vec<Object> = vec!["Indexed".into(), "DeviceRGB".into(), 1.into(), list];
    let screen = document.add_object(picture(800, 600, space, letters(800, 600)));
    // 2 x 1.5 inches, and the same picture half as large beside it.
    let first = page(
        "q 144 0 0 108 10 150 cm /P Do Q q 72 0 0 54 10 20 cm /P Do Q q 72 0 0 54 90 20 cm /S#63 Do Q",
        dictionary! { "P" => round, "Sc" => screen },
        &mut document,
    );
    let (made, new) = made(&save(document, vec![first]));
    assert_eq!(made.pictures, 3);
    let (_, photo) = drawn(&new, 0, &["P"]);
    assert_eq!(
        (size(photo), filter(photo)),
        ((200, 150), &b"DCTDecode"[..])
    );
    let mask = photo.dict.get(b"SMask").unwrap().as_reference().unwrap();
    assert_eq!(
        size(new.get_object(mask).unwrap().as_stream().unwrap()),
        (200, 150)
    );
    // Letters stay exact, and have colors of their own instead of a list.
    let (_, screen) = drawn(&new, 0, &["Sc"]);
    assert_eq!(
        (size(screen), filter(screen)),
        ((100, 75), &b"FlateDecode"[..])
    );
    let dots = screen.decompressed_content().unwrap();
    assert_eq!(dots.len(), 100 * 75 * 3);
    assert_eq!(
        (&dots[..3], &dots[3..6]),
        (&[10, 20, 30][..], &[255, 255, 255][..])
    );
    let wanted = Spot {
        page: 0,
        left: 0.05,
        top: 0.14,
        width: 0.72,
        height: 0.36,
    };
    let example = made.example.unwrap();
    assert!((example.left - wanted.left).abs() < 0.001 && (example.top - wanted.top).abs() < 0.001);
    assert!((example.width - wanted.width).abs() < 0.001);
}

#[test]
fn forms_notes_and_turned_pages_are_followed() {
    let mut document = Document::with_version("1.4");
    let mut add = |seed: usize| {
        let mut bytes = photograph(800, 600, 1);
        bytes[0] = seed as u8;
        document.add_object(picture(800, 600, "DeviceGray", bytes))
    };
    let (inside, stamp, unknown, state) = (add(1), add(2), add(3), add(4));
    let form = |picture: ObjectId, contents: &str, extra: Dictionary| {
        let mut dict = dictionary! {
            "Type" => "XObject", "Subtype" => "Form",
            "BBox" => vec![0.into(), 0.into(), 100.into(), 100.into()],
            "Resources" => dictionary! { "XObject" => dictionary! { "In" => picture } },
        };
        dict.extend(&extra);
        Stream::new(dict, contents.into())
    };
    let half: Vec<Object> = vec![
        0.5.into(),
        0.into(),
        0.into(),
        0.5.into(),
        0.into(),
        0.into(),
    ];
    let outer = document.add_object(form(
        inside,
        "144 0 0 144 0 0 cm /In Do",
        dictionary! { "Matrix" => half },
    ));
    let look = document.add_object(form(stamp, "100 0 0 100 0 0 cm /In Do", Dictionary::new()));
    let mask = document.add_object(form(state, "72 0 0 72 0 0 cm /In Do", Dictionary::new()));
    let note = document.add_object(dictionary! {
        "Type" => "Annot", "Subtype" => "Stamp", "AP" => dictionary! { "N" => look },
        "Rect" => vec![0.into(), 0.into(), 144.into(), 72.into()],
    });
    let mut first = page(
        "BI /W 1 /H 1 /BPC 8 /CS /G ID Q EI q /G1 gs Q 1 0 0 1 50 0 cm /Fm Do",
        dictionary! { "Fm" => outer, "Unknown" => unknown },
        &mut document,
    );
    first.set("Annots", vec![note.into()]);
    first.set("Rotate", 90);
    let states = dictionary! {
        "G1" => dictionary! { "SMask" => dictionary! { "S" => "Luminosity", "G" => mask } },
    };
    if let Ok(resources) = first.get_mut(b"Resources").and_then(Object::as_dict_mut) {
        resources.set("ExtGState", states);
    }
    let (made, new) = made(&save(document, vec![first]));
    assert_eq!(made.pictures, 3);
    // 72 points are one inch.
    assert_eq!(size(drawn(&new, 0, &["Fm", "In"]).1), (133, 100));
    assert_eq!(size(drawn(&new, 0, &["Unknown"]).1), (800, 600));
    // The stamp is the largest: the left lower part of the page, which is turned to the right.
    let example = made.example.unwrap();
    assert_eq!((example.left, example.top), (0.0, 0.0));
    assert!((example.width - 0.24).abs() < 0.001 && (example.height - 0.72).abs() < 0.001);
}

#[test]
fn strange_pictures_stay_as_they_are() {
    let mut document = Document::with_version("1.4");
    let bytes = photograph(800, 600, 1);
    let mut objects = Dictionary::new();
    let changes: [(&str, Object); 4] = [
        ("Decode", vec![1.into(), 0.into()].into()),
        ("Mask", vec![3.into(), 5.into()].into()),
        ("ColorSpace", "Unheard".into()),
        ("Filter", "JPXDecode".into()),
    ];
    let mut contents = String::from("100 0 0 100 0 0 cm");
    for (number, (key, value)) in changes.into_iter().enumerate() {
        let mut one = picture(800, 600, "DeviceGray", bytes.clone());
        one.dict.set(key, value);
        objects.set(format!("P{number}"), document.add_object(one));
        contents += &format!(" /P{number} Do");
    }
    // Cut off, and only a few dots too many.
    let cut = picture(800, 600, "DeviceRGB", bytes.clone());
    objects.set("P4", document.add_object(cut));
    contents += " /P4 Do 6 0 0 5 0 0 cm /P5 Do";
    objects.set(
        "P5",
        document.add_object(picture(800, 600, "DeviceGray", bytes)),
    );
    let first = page(&contents, objects, &mut document);
    let (made, new) = made(&save(document, vec![first]));
    // Only the last one, which gets less as a photograph.
    assert_eq!(made.pictures, 1);
    assert_eq!(size(drawn(&new, 0, &["P5"]).1), (800, 600));
    for number in 0..5 {
        assert_eq!(size(drawn(&new, 0, &[&format!("P{number}")]).1), (800, 600));
    }
}

#[test]
fn equal_things_are_kept_once() {
    let mut document = Document::with_version("1.4");
    let pages = (0..3)
        .map(|_| {
            let bytes = photograph(120, 90, 1);
            let one = document.add_object(picture(120, 90, "DeviceGray", bytes));
            page(
                "100 0 0 75 0 0 cm /P Do",
                dictionary! { "P" => one },
                &mut document,
            )
        })
        .collect();
    let bytes = save(document, pages);
    let (made, new) = made(&bytes);
    let ids: Vec<ObjectId> = (0..3).map(|page| drawn(&new, page, &["P"]).0).collect();
    assert_eq!((ids[0], ids[1]), (ids[1], ids[2]));
    assert_eq!(new.page_iter().count(), 3);
    assert!(made.bytes.len() * 2 < bytes.len());
}

#[test]
fn shrinking_can_be_stopped() {
    let mut document = Document::with_version("1.4");
    let one = document.add_object(picture(800, 600, "DeviceGray", photograph(800, 600, 1)));
    let first = page(
        "72 0 0 72 0 0 cm /P Do",
        dictionary! { "P" => one },
        &mut document,
    );
    let pdf = open(&save(document, vec![first]));
    let stopped = shrink(&pdf, SMALL, &mut || false);
    assert!(matches!(stopped, Err(Problem::Stopped)));
}
