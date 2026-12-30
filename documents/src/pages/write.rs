//! Writes a PDF file. The one of the library makes packs of objects that other programs cannot read.

use std::io::Write;

use flate2::Compression;
use flate2::write::ZlibEncoder;
use lopdf::{Dictionary, Document, Object, ObjectId, StringFormat, dictionary};

/// So many objects are packed together. More would make a reader unpack a lot for one of them.
const IN_A_PACK: usize = 100;

/// Where an object is in the new file.
enum Place {
    At(usize),
    /// The number of the pack, and which one it is there.
    Packed(u32, usize),
}

pub(super) fn write(document: &Document) -> Vec<u8> {
    let size: usize = document
        .objects
        .values()
        .map(|object| {
            object
                .as_stream()
                .map_or(64, |stream| stream.content.len() + 200)
        })
        .sum();
    let mut out = Vec::with_capacity(size);
    // The strange letters say that this is not a text.
    out.extend_from_slice(b"%PDF-1.7\n%\xE2\xE3\xCF\xD3\n");
    let mut places: Vec<(u32, Place)> = Vec::new();
    let mut next = document.objects.keys().map(|id| id.0).max().unwrap_or(0) + 1;
    let mut loose: Vec<(ObjectId, &Object)> = Vec::new();
    for (&id, object) in &document.objects {
        if matches!(object, Object::Stream(_)) {
            places.push((id.0, Place::At(out.len())));
            write_whole(&mut out, id.0, object);
        } else {
            loose.push((id, object));
        }
    }
    for pack in loose.chunks(IN_A_PACK) {
        let mut heads = Vec::new();
        let mut bodies = Vec::new();
        for (index, (id, object)) in pack.iter().enumerate() {
            heads.extend_from_slice(format!("{} {} ", id.0, bodies.len()).as_bytes());
            write_object(&mut bodies, object);
            bodies.push(b'\n');
            places.push((id.0, Place::Packed(next, index)));
        }
        let first = heads.len();
        heads.extend_from_slice(&bodies);
        let dict =
            dictionary! { "Type" => "ObjStm", "N" => pack.len() as i64, "First" => first as i64 };
        places.push((next, Place::At(out.len())));
        write_whole(&mut out, next, &packed(dict, &heads));
        next += 1;
    }
    let start = out.len();
    places.push((next, Place::At(start)));
    let list = list_of(document, places, next);
    write_whole(&mut out, next, &list);
    out.extend_from_slice(format!("startxref\n{start}\n%%EOF\n").as_bytes());
    out
}

/// The list of all objects, which is an object itself.
fn list_of(document: &Document, mut places: Vec<(u32, Place)>, last: u32) -> Object {
    places.sort_by_key(|(number, _)| *number);
    let mut rows = Vec::with_capacity(places.len() * 7);
    let mut groups: Vec<(u32, u32)> = vec![(0, 1)];
    rows.extend_from_slice(&[0, 0, 0, 0, 0, 0xFF, 0xFF]);
    for (number, place) in places {
        match groups.last_mut() {
            Some((from, count)) if *from + *count == number => *count += 1,
            _ => groups.push((number, 1)),
        }
        let (kind, first, second) = match place {
            Place::At(offset) => (1, offset as u32, 0),
            Place::Packed(pack, index) => (2, pack, index as u16),
        };
        rows.push(kind);
        rows.extend_from_slice(&first.to_be_bytes());
        rows.extend_from_slice(&second.to_be_bytes());
    }
    let index: Vec<Object> = groups
        .into_iter()
        .flat_map(|(from, count)| [i64::from(from).into(), i64::from(count).into()])
        .collect();
    let widths: Vec<Object> = vec![1.into(), 4.into(), 2.into()];
    let mut dict = dictionary! {
        "Type" => "XRef",
        "Size" => i64::from(last) + 1,
        "W" => widths,
        "Index" => index,
    };
    for key in [b"Root".as_slice(), b"Info"] {
        if let Ok(value) = document.trailer.get(key) {
            dict.set(key, value.clone());
        }
    }
    packed(dict, &rows)
}

fn packed(mut dict: Dictionary, contents: &[u8]) -> Object {
    let mut packer = ZlibEncoder::new(Vec::new(), Compression::default());
    // Writing into the memory does not fail.
    let _ = packer.write_all(contents);
    let bytes = packer.finish().unwrap_or_default();
    dict.set("Filter", "FlateDecode");
    dict.set("Length", bytes.len() as i64);
    Object::Stream(lopdf::Stream::new(dict, bytes))
}

fn write_whole(out: &mut Vec<u8>, number: u32, object: &Object) {
    out.extend_from_slice(format!("{number} 0 obj\n").as_bytes());
    write_object(out, object);
    out.extend_from_slice(b"\nendobj\n");
}

fn write_object(out: &mut Vec<u8>, object: &Object) {
    match object {
        Object::Null => out.extend_from_slice(b"null"),
        Object::Boolean(value) => out.extend_from_slice(if *value { b"true" } else { b"false" }),
        Object::Integer(value) => out.extend_from_slice(value.to_string().as_bytes()),
        // Never written with an exponent, which PDF does not know.
        Object::Real(value) if value.is_finite() => {
            out.extend_from_slice(value.to_string().as_bytes());
        }
        Object::Real(_) => out.push(b'0'),
        Object::Name(name) => write_name(out, name),
        Object::String(text, format) => write_text(out, text, *format),
        Object::Array(all) => {
            out.push(b'[');
            for (at, one) in all.iter().enumerate() {
                if at > 0 {
                    out.push(b' ');
                }
                write_object(out, one);
            }
            out.push(b']');
        }
        Object::Dictionary(dict) => write_dictionary(out, dict),
        Object::Stream(stream) => {
            write_dictionary(out, &stream.dict);
            out.extend_from_slice(b"\nstream\n");
            out.extend_from_slice(&stream.content);
            out.extend_from_slice(b"\nendstream");
        }
        Object::Reference(id) => out.extend_from_slice(format!("{} 0 R", id.0).as_bytes()),
    }
}

fn write_dictionary(out: &mut Vec<u8>, dict: &Dictionary) {
    out.extend_from_slice(b"<<");
    for (key, value) in dict.iter() {
        write_name(out, key);
        out.push(b' ');
        write_object(out, value);
    }
    out.extend_from_slice(b">>");
}

fn write_name(out: &mut Vec<u8>, name: &[u8]) {
    out.push(b'/');
    for &byte in name {
        if byte.is_ascii_graphic() && !b"()<>[]{}/%#".contains(&byte) {
            out.push(byte);
        } else {
            out.extend_from_slice(format!("#{byte:02X}").as_bytes());
        }
    }
}

fn write_text(out: &mut Vec<u8>, text: &[u8], format: StringFormat) {
    if format == StringFormat::Hexadecimal {
        out.push(b'<');
        for byte in text {
            out.extend_from_slice(format!("{byte:02X}").as_bytes());
        }
        out.push(b'>');
        return;
    }
    out.push(b'(');
    for &byte in text {
        match byte {
            b'(' | b')' | b'\\' => out.extend_from_slice(&[b'\\', byte]),
            // Readers take every end of a line for `\n`.
            b'\r' => out.extend_from_slice(b"\\r"),
            _ => out.push(byte),
        }
    }
    out.push(b')');
}
