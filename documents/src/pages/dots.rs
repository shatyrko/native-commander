//! The dots of a picture in a PDF file: reads them, takes fewer of them, and packs them again.

use std::io::Write;

use flate2::Compression;
use flate2::write::ZlibEncoder;
use jpeg_encoder::{ColorType, Encoder, SamplingFactor};
use lopdf::{Dictionary, Document, Object, Stream, dictionary};
use zune_jpeg::JpegDecoder;
use zune_jpeg::zune_core::colorspace::ColorSpace;
use zune_jpeg::zune_core::options::DecoderOptions;

/// More dots than this stay as they are, because nobody has so much memory to spare.
const MOST: usize = 200_000_000;
/// Fewer dots than this are not worth it.
const LEAST: usize = 64 * 64;
/// If a picture has only a few dots too many, they stay.
const CLOSE: f32 = 0.8;
/// JPEG makes letters and lines dirty. A picture that was exact gets it only if this makes it so much smaller, which is
/// so with photographs.
const PHOTOGRAPH: f32 = 0.5;
/// A new picture that is hardly smaller than the old one is not worth a loss.
const WORTH: f32 = 0.85;

/// A picture without any packing.
struct Dots {
    width: usize,
    height: usize,
    /// How many bytes each dot has: 1 for gray, 3 for colors, 4 for the inks of a printer.
    parts: usize,
    bytes: Vec<u8>,
}

/// How many dots a picture has.
pub(super) fn count(dict: &Dictionary) -> usize {
    let side = |key: &[u8]| dict.get(key).and_then(Object::as_i64).unwrap_or(0).max(0) as usize;
    side(b"Width").saturating_mul(side(b"Height"))
}

/// A smaller one of the same picture, for a place of this size in inches. Nothing if it stays as it is.
pub(super) fn smaller(
    document: &Document,
    stream: &Stream,
    width: f32,
    height: f32,
    per_inch: f32,
    quality: u8,
) -> Option<Stream> {
    let dict = &stream.dict;
    let get = |key: &[u8]| Some(document.dereference(dict.get(key).ok()?).ok()?.1);
    if !(LEAST..=MOST).contains(&count(dict)) {
        return None;
    }
    // Colors that are see-through, other meanings of the numbers, and masks that are mixed in already.
    if get(b"Mask").is_some_and(|mask| mask.as_array().is_ok())
        || get(b"Decode").is_some_and(|decode| !is_usual(document, decode))
        || dict.has(b"Matte")
        || get(b"ImageMask").is_some_and(|mask| mask.as_bool().unwrap_or(true))
    {
        return None;
    }
    let mask = get(b"SMask").and_then(|mask| mask.as_stream().ok());
    if mask.is_some_and(|mask| mask.dict.has(b"Matte")) {
        return None;
    }

    let side = |key: &[u8]| get(key).and_then(|value| value.as_i64().ok());
    let wide = usize::try_from(side(b"Width")?).ok()?;
    let high = usize::try_from(side(b"Height")?).ok()?;
    let needed = |inches: f32, dots: usize| (inches * per_inch).ceil().max(1.0) / dots as f32;
    let scale = needed(width, wide).max(needed(height, high));
    let packings = filters(document, dict);
    let was_jpeg = packings.last().is_some_and(|last| last == b"DCTDecode");
    let old = stream.content.len() as f32;
    let shrinks = scale < CLOSE;
    if !shrinks && !was_jpeg && old < 20_000.0 {
        return None;
    }
    let (mut dots, space) = read(document, stream, &packings, wide, high)?;
    if shrinks {
        let less = |side: usize| ((side as f32 * scale).round() as usize).max(1);
        dots = dots.with_fewer(less(wide), less(high));
    }

    let as_jpeg = if dots.parts == 4 {
        None
    } else {
        dots.jpeg(quality)
    };
    let (bytes, is_jpeg) = if was_jpeg {
        (as_jpeg?, true)
    } else {
        let exact = dots.exact();
        match as_jpeg {
            Some(jpeg) if (jpeg.len() as f32) < exact.len() as f32 * PHOTOGRAPH => (jpeg, true),
            _ => (exact, false),
        }
    };
    if bytes.len() as f32 > old * WORTH {
        return None;
    }
    let mut dict = dict.clone();
    dict.remove(b"DecodeParms");
    dict.remove(b"Decode");
    dict.set("Width", dots.width as i64);
    dict.set("Height", dots.height as i64);
    dict.set("BitsPerComponent", 8);
    dict.set("ColorSpace", space);
    if is_jpeg {
        dict.set("Filter", "DCTDecode");
    } else {
        dict.set("Filter", "FlateDecode");
        dict.set(
            "DecodeParms",
            dictionary! {
                "Predictor" => 15,
                "Colors" => dots.parts as i64,
                "BitsPerComponent" => 8,
                "Columns" => dots.width as i64,
            },
        );
    }
    dict.set("Length", bytes.len() as i64);
    Some(Stream::new(dict, bytes))
}

/// `[0 1 0 1 0 1]` says nothing.
fn is_usual(document: &Document, decode: &Object) -> bool {
    decode.as_array().is_ok_and(|all| {
        all.iter().enumerate().all(|(at, one)| {
            let number = document
                .dereference(one)
                .ok()
                .and_then(|(_, one)| one.as_float().ok());
            number == Some((at % 2) as f32)
        })
    })
}

/// How the bytes are packed, the outermost first.
pub(super) fn filters(document: &Document, dict: &Dictionary) -> Vec<Vec<u8>> {
    let name = |one: &Object| {
        let (_, one) = document.dereference(one).ok()?;
        one.as_name().ok().map(<[u8]>::to_vec)
    };
    match dict
        .get(b"Filter")
        .and_then(|filter| document.dereference(filter))
    {
        Ok((_, Object::Array(all))) => all
            .iter()
            .map(|one| name(one).unwrap_or_default())
            .collect(),
        Ok((_, one)) => name(one).into_iter().collect(),
        Err(_) => Vec::new(),
    }
}

/// Unpacks a stream, but not its last packing if that is one for pictures. Nothing if it is packed in an unknown way.
pub(super) fn unpacked(document: &Document, stream: &Stream, by: &[Vec<u8>]) -> Option<Vec<u8>> {
    let is_known = |one: &Vec<u8>| {
        [b"FlateDecode".as_slice(), b"LZWDecode", b"ASCII85Decode"].contains(&one.as_slice())
    };
    let plain = by.strip_suffix(&[b"DCTDecode".to_vec()]).unwrap_or(by);
    if plain.is_empty() {
        return Some(stream.content.clone());
    }
    if !plain.iter().all(is_known) {
        return None;
    }
    let mut dict = Dictionary::new();
    let names: Vec<Object> = plain.iter().map(|one| Object::Name(one.clone())).collect();
    dict.set("Filter", names);
    if let Some(details) = details(document, &stream.dict, plain.len())? {
        dict.set("DecodeParms", details);
    }
    Stream::new(dict, stream.content.clone())
        .decompressed_content()
        .ok()
}

/// How the dots were prepared for packing. The library knows this only for a single packing.
fn details(document: &Document, dict: &Dictionary, packings: usize) -> Option<Option<Dictionary>> {
    let Ok(value) = dict.get(b"DecodeParms") else {
        return Some(None);
    };
    let one = match document.dereference(value).ok()?.1 {
        Object::Null => return Some(None),
        Object::Array(all) => {
            let mut real = all.iter().take(packings).filter(|one| {
                document
                    .dereference(one)
                    .is_ok_and(|(_, one)| !one.is_null())
            });
            let Some(first) = real.next() else {
                return Some(None);
            };
            if packings > 1 {
                return None;
            }
            document.dereference(first).ok()?.1
        }
        one => one,
    };
    let mut plain = Dictionary::new();
    for (key, value) in one.as_dict().ok()?.iter() {
        plain.set(key.clone(), document.dereference(value).ok()?.1.clone());
    }
    Some(Some(plain))
}

/// What the numbers of a dot mean.
enum Space {
    /// So many numbers.
    Parts(usize),
    /// One number, which says where the color is in this list. And what the colors of the list are.
    List(Vec<u8>, usize, Object),
}

fn space_of(document: &Document, value: &Object) -> Option<Space> {
    let value = document.dereference(value).ok()?.1;
    if let Ok(name) = value.as_name() {
        return match name {
            b"DeviceGray" | b"G" | b"CalGray" => Some(Space::Parts(1)),
            b"DeviceRGB" | b"RGB" | b"CalRGB" => Some(Space::Parts(3)),
            b"DeviceCMYK" | b"CMYK" => Some(Space::Parts(4)),
            _ => None,
        };
    }
    let all = value.as_array().ok()?;
    let part = |at: usize| Some(document.dereference(all.get(at)?).ok()?.1);
    match part(0)?.as_name().ok()? {
        b"CalGray" | b"DeviceGray" => Some(Space::Parts(1)),
        b"CalRGB" | b"DeviceRGB" => Some(Space::Parts(3)),
        b"ICCBased" => {
            let count = part(1)?.as_stream().ok()?.dict.get(b"N").ok()?;
            match document.dereference(count).ok()?.1.as_i64().ok()? {
                count @ (1 | 3 | 4) => Some(Space::Parts(count as usize)),
                _ => None,
            }
        }
        b"Indexed" | b"I" => {
            let Space::Parts(parts) = space_of(document, all.get(1)?)? else {
                return None;
            };
            let list = match part(3)? {
                Object::String(list, _) => list.clone(),
                Object::Stream(stream) => {
                    unpacked(document, stream, &filters(document, &stream.dict))?
                }
                _ => return None,
            };
            Some(Space::List(list, parts, all[1].clone()))
        }
        _ => None,
    }
}

/// The dots, and what their numbers mean.
fn read(
    document: &Document,
    stream: &Stream,
    by: &[Vec<u8>],
    width: usize,
    height: usize,
) -> Option<(Dots, Object)> {
    let value = stream.dict.get(b"ColorSpace").ok()?;
    let space = space_of(document, value)?;
    let bytes = unpacked(document, stream, by)?;
    if by.last().is_some_and(|last| last == b"DCTDecode") {
        let Space::Parts(parts @ (1 | 3)) = space else {
            return None;
        };
        // How the colors are written is said in the picture. A page that says something else is a strange one.
        let details = stream.dict.get(b"DecodeParms").ok();
        if details.is_some_and(|one| {
            document
                .dereference(one)
                .is_ok_and(|(_, one)| one.as_dict().is_ok_and(|one| one.has(b"ColorTransform")))
        }) {
            return None;
        }
        return Some((read_jpeg(&bytes, parts)?, value.clone()));
    }
    let bits = stream.dict.get(b"BitsPerComponent").ok()?;
    if document.dereference(bits).ok()?.1.as_i64().ok()? != 8 {
        return None;
    }
    let exactly = |parts: usize| {
        let length = width.checked_mul(height)?.checked_mul(parts)?;
        (bytes.len() >= length).then_some(length)
    };
    match space {
        Space::Parts(parts) => {
            let length = exactly(parts)?;
            let mut bytes = bytes;
            bytes.truncate(length);
            let dots = Dots {
                width,
                height,
                parts,
                bytes,
            };
            Some((dots, value.clone()))
        }
        Space::List(list, parts, base) => {
            let length = exactly(1)?;
            let mut all = Vec::with_capacity(length * parts);
            for &number in &bytes[..length] {
                let from = usize::from(number) * parts;
                match list.get(from..from + parts) {
                    Some(color) => all.extend_from_slice(color),
                    None => all.resize(all.len() + parts, 0),
                }
            }
            let dots = Dots {
                width,
                height,
                parts,
                bytes: all,
            };
            Some((dots, base))
        }
    }
}

/// The library makes wrong colors out of files in which each color stands on its own, unless they are progressive.
/// They are rare.
fn is_understood(bytes: &[u8]) -> bool {
    let mut colors = None;
    let mut at = 2;
    while let Some(&[0xFF, kind, high, low]) = bytes.get(at..at + 4) {
        match kind {
            0xC0 | 0xC1 => colors = bytes.get(at + 9),
            0xC2 => return true,
            0xDA => return colors.is_some() && colors == bytes.get(at + 4),
            _ => {}
        }
        // Several of these can stand before a mark.
        at += if kind == 0xFF {
            1
        } else {
            2 + usize::from(u16::from_be_bytes([high, low]))
        };
    }
    false
}

fn read_jpeg(bytes: &[u8], parts: usize) -> Option<Dots> {
    if !is_understood(bytes) {
        return None;
    }
    let wanted = if parts == 1 {
        ColorSpace::Luma
    } else {
        ColorSpace::RGB
    };
    let options = DecoderOptions::default()
        .set_max_width(usize::from(u16::MAX))
        .set_max_height(usize::from(u16::MAX))
        .jpeg_set_out_colorspace(wanted);
    let mut decoder = JpegDecoder::new_with_options(bytes, options);
    decoder.decode_headers().ok()?;
    let info = decoder.info()?;
    let (width, height) = (usize::from(info.width), usize::from(info.height));
    if usize::from(info.components) != parts || width * height > MOST {
        return None;
    }
    let bytes = decoder.decode().ok()?;
    (bytes.len() == width * height * parts).then_some(Dots {
        width,
        height,
        parts,
        bytes,
    })
}

impl Dots {
    /// Every new dot is the mean of those that were in its place.
    fn with_fewer(self, width: usize, height: usize) -> Self {
        let (width, height) = (width.min(self.width), height.min(self.height));
        let parts = self.parts;
        let columns = shares(self.width, width);
        let rows = shares(self.height, height);
        let mut bytes = Vec::with_capacity(width * height * parts);
        let mut sum = vec![0.0_f32; width * parts];
        let mut line = vec![0.0_f32; width * parts];
        // Two new rows can have a part of the same old one.
        let mut known = usize::MAX;
        for row in &rows {
            sum.fill(0.0);
            for (at, share) in row.clone() {
                if known != at {
                    let old = &self.bytes[at * self.width * parts..][..self.width * parts];
                    squeeze(old, &columns, parts, &mut line);
                    known = at;
                }
                for (all, one) in sum.iter_mut().zip(&line) {
                    *all += one * share;
                }
            }
            bytes.extend(sum.iter().map(|value| (value + 0.5) as u8));
        }
        Self {
            width,
            height,
            parts,
            bytes,
        }
    }

    fn jpeg(&self, quality: u8) -> Option<Vec<u8>> {
        let (width, height) = (
            u16::try_from(self.width).ok()?,
            u16::try_from(self.height).ok()?,
        );
        let colors = if self.parts == 1 {
            ColorType::Luma
        } else {
            ColorType::Rgb
        };
        let mut bytes = Vec::new();
        let mut encoder = Encoder::new(&mut bytes, quality);
        encoder.set_optimized_huffman_tables(true);
        encoder.set_progressive(true);
        encoder.set_sampling_factor(if quality < 85 {
            SamplingFactor::F_2_2
        } else {
            SamplingFactor::F_1_1
        });
        encoder.encode(&self.bytes, width, height, colors).ok()?;
        Some(bytes)
    }

    /// Without any loss. Each line says how it differs from what is before it or above it, in the way that makes the
    /// smallest numbers, as in PNG files.
    fn exact(&self) -> Vec<u8> {
        let length = self.width * self.parts;
        let mut packer = ZlibEncoder::new(Vec::new(), Compression::best());
        let mut above = vec![0_u8; length];
        let mut tries: [Vec<u8>; 5] = std::array::from_fn(|_| vec![0; length]);
        for line in self.bytes.chunks_exact(length) {
            for (at, &value) in line.iter().enumerate() {
                let left = if at < self.parts {
                    0
                } else {
                    line[at - self.parts]
                };
                let corner = if at < self.parts {
                    0
                } else {
                    above[at - self.parts]
                };
                let up = above[at];
                let mean = ((u16::from(left) + u16::from(up)) / 2) as u8;
                for (one, guess) in
                    tries
                        .iter_mut()
                        .zip([0, left, up, mean, nearest(left, up, corner)])
                {
                    one[at] = value.wrapping_sub(guess);
                }
            }
            let cost = |one: &Vec<u8>| -> u64 {
                one.iter()
                    .map(|&byte| u64::from((byte as i8).unsigned_abs()))
                    .sum()
            };
            let best = (0..tries.len())
                .min_by_key(|&at| cost(&tries[at]))
                .unwrap_or(0);
            // Writing into the memory does not fail.
            let _ = packer.write_all(&[best as u8]);
            let _ = packer.write_all(&tries[best]);
            above.copy_from_slice(line);
        }
        packer.finish().unwrap_or_default()
    }
}

/// The guess of Paeth, as PNG has it.
fn nearest(left: u8, up: u8, corner: u8) -> u8 {
    let guess = i16::from(left) + i16::from(up) - i16::from(corner);
    let far = |value: u8| (guess - i16::from(value)).abs();
    if far(left) <= far(up) && far(left) <= far(corner) {
        left
    } else if far(up) <= far(corner) {
        up
    } else {
        corner
    }
}

/// Which of the old dots are in each new one, and how much of it they are.
fn shares(old: usize, new: usize) -> Vec<Vec<(usize, f32)>> {
    let size = old as f64 / new as f64;
    (0..new)
        .map(|at| {
            let (from, to) = (at as f64 * size, (at + 1) as f64 * size);
            let last = (to.ceil() as usize).min(old);
            (from as usize..last)
                .map(|one| {
                    let part = (to.min((one + 1) as f64) - from.max(one as f64)).max(0.0);
                    (one, (part / size) as f32)
                })
                .filter(|(_, share)| *share > 0.0)
                .collect()
        })
        .collect()
}

fn squeeze(old: &[u8], columns: &[Vec<(usize, f32)>], parts: usize, new: &mut [f32]) {
    for (place, column) in new.chunks_exact_mut(parts).zip(columns) {
        place.fill(0.0);
        for &(at, share) in column {
            for (all, &one) in place.iter_mut().zip(&old[at * parts..]) {
                *all += f32::from(one) * share;
            }
        }
    }
}

#[cfg(test)]
#[allow(clippy::unwrap_used)]
mod tests {
    use super::*;

    fn wave(width: usize, height: usize, parts: usize) -> Dots {
        let value = |x: usize, y: usize, part: usize| (x * 3 + y * 2 + part * 45) as u8;
        let bytes = (0..height)
            .flat_map(|y| (0..width).flat_map(move |x| (0..parts).map(move |p| value(x, y, p))))
            .collect();
        Dots {
            width,
            height,
            parts,
            bytes,
        }
    }

    #[test]
    fn fewer_dots_are_the_mean_of_all() {
        let dots = Dots {
            width: 4,
            height: 2,
            parts: 1,
            bytes: vec![0, 100, 10, 10, 100, 200, 10, 10],
        };
        assert_eq!(dots.with_fewer(2, 1).bytes, [100, 10]);
        let dots = Dots {
            width: 3,
            height: 1,
            parts: 1,
            bytes: vec![0, 90, 240],
        };
        assert_eq!(dots.with_fewer(2, 1).bytes, [30, 190]);
        for (old, new) in [(7, 3), (1000, 999), (5, 1), (4, 4)] {
            for column in shares(old, new) {
                let sum: f32 = column.iter().map(|(_, share)| share).sum();
                assert!((sum - 1.0).abs() < 0.001, "{old} {new} {sum}");
            }
        }
    }

    #[test]
    fn nothing_is_lost_without_jpeg() {
        for parts in [1, 3, 4] {
            let dots = wave(33, 21, parts);
            let mut dict = dictionary! { "Filter" => "FlateDecode" };
            dict.set(
                "DecodeParms",
                dictionary! { "Predictor" => 15, "Colors" => parts as i64, "BitsPerComponent" => 8,
                "Columns" => 33 },
            );
            let stream = Stream::new(dict, dots.exact());
            assert_eq!(stream.decompressed_content().unwrap(), dots.bytes);
        }
    }

    #[test]
    fn a_jpeg_is_read_again() {
        for parts in [1, 3] {
            for quality in [80, 95] {
                // Without jumps, which JPEG does not like.
                let dots = wave(35, 21, parts);
                let again = read_jpeg(&dots.jpeg(quality).unwrap(), parts).unwrap();
                assert_eq!((again.width, again.height), (35, 21));
                let far = |(one, two): (&u8, &u8)| one.abs_diff(*two);
                let most = dots.bytes.iter().zip(&again.bytes).map(far).max().unwrap();
                assert!(most < 20, "{parts} {quality}: {most}");
            }
        }
    }
}
