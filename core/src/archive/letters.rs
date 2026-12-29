//! Names from the time before everybody used UTF-8.
//!
//! Old zip programs wrote names in the character set of the computer and did not say which one it was. A
//! Russian name then looks like `ÄδóÑ¡ÔÑ`. This finds out what was meant.

use std::ffi::OsString;
use std::os::unix::ffi::OsStringExt;

/// The upper half of the character set of DOS in Western Europe and America.
const DOS_WEST: &str = "ÇüéâäàåçêëèïîìÄÅÉæÆôöòûùÿÖÜ¢£¥₧ƒáíóúñÑªº¿⌐¬½¼¡«»░▒▓│┤╡╢╖╕╣║╗╝╜╛┐└┴┬├─┼╞╟╚╔╩╦╠═╬╧╨╤╥╙╘╒╓╫╪┘┌█▄▌▐▀αßΓπΣσµτΦΘΩδ∞φε∩≡±≥≤⌠⌡÷≈°∙·√ⁿ²■\u{a0}";
/// The same for Cyrillic letters.
const DOS_CYRILLIC: &str = "АБВГДЕЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯабвгдежзийклмноп░▒▓│┤╡╢╖╕╣║╗╝╜╛┐└┴┬├─┼╞╟╚╔╩╦╠═╬╧╨╤╥╙╘╒╓╫╪┘┌█▄▌▐▀рстуфхцчшщъыьэюяЁёЄєЇїЎў°∙·√№¤■\u{a0}";
/// The set of Windows for Cyrillic letters.
const WINDOWS_CYRILLIC: &str = "ЂЃ‚ѓ„…†‡€‰Љ‹ЊЌЋЏђ‘’“”•–—\u{98}™љ›њќћџ\u{a0}ЎўЈ¤Ґ¦§Ё©Є«¬\u{ad}®Ї°±Ііґµ¶·ё№є»јЅѕїАБВГДЕЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯабвгдежзийклмнопрстуфхцчшщъыьэюя";

/// How rare the letters are in Russian, Ukrainian and Belarusian texts. Each step means half as many.
const RARE: [(&str, u32); 8] = [
    ("оеаинтсрв", 4),
    ("лкмдпу", 5),
    ("яыьгзбчйі", 6),
    ("хжшю", 7),
    ("цщэфёїє", 8),
    ("ўґ", 10),
    ("ъ", 11),
    ("№", 12),
];

fn decode(bytes: &[u8], upper_half: &str) -> String {
    let upper: Vec<char> = upper_half.chars().collect();
    let letter = |&byte: &u8| match byte.checked_sub(0x80) {
        None => char::from(byte),
        Some(place) => upper.get(usize::from(place)).copied().unwrap_or('\u{fffd}'),
    };
    bytes.iter().map(letter).collect()
}

/// Whether words are written completely in letters that ASCII does not have. In the West, a word has one or
/// two of them among other letters.
fn looks_cyrillic(bytes: &[u8]) -> bool {
    let is_part_of_word = |byte: &u8| byte.is_ascii_alphabetic() || *byte >= 0x80;
    let (mut cyrillic, mut western) = (0_usize, 0_usize);
    for word in bytes.split(|byte| !is_part_of_word(byte)) {
        let high = word.iter().filter(|byte| **byte >= 0x80).count();
        if high == 0 {
            continue;
        }
        if high == word.len() && high > 1 {
            cyrillic += high;
        } else {
            western += high;
        }
    }
    cyrillic > western
}

/// How unlikely it is that somebody wrote this.
fn oddness(text: &str) -> u32 {
    let mut odd = 0;
    let mut after_small = false;
    for letter in text.chars() {
        if !letter.is_ascii() {
            let small = letter.to_lowercase().next().unwrap_or(letter);
            let known = RARE.iter().find(|(letters, _)| letters.contains(small));
            odd += match known {
                Some((_, rare)) => *rare,
                None if letter.is_alphabetic() => 14,
                None => 18,
            };
            if letter.is_uppercase() {
                // Rare at the start of a word, and strange in the middle of one.
                odd += if after_small { 8 } else { 1 };
            }
        }
        after_small = letter.is_lowercase();
    }
    odd
}

fn cyrillic(bytes: &[u8]) -> String {
    let (dos, windows) = (decode(bytes, DOS_CYRILLIC), decode(bytes, WINDOWS_CYRILLIC));
    if oddness(&windows) < oddness(&dos) {
        windows
    } else {
        dos
    }
}

/// The name as text, if it is not UTF-8 already.
pub fn readable(bytes: Vec<u8>) -> OsString {
    match String::from_utf8(bytes) {
        Ok(text) => text.into(),
        Err(error) => {
            let bytes = error.into_bytes();
            if looks_cyrillic(&bytes) {
                cyrillic(&bytes).into()
            } else {
                decode(&bytes, DOS_WEST).into()
            }
        }
    }
}

/// The exact name. Only on a system whose names have to be text, bytes that are none are replaced.
pub fn exact(bytes: Vec<u8>) -> OsString {
    if cfg!(target_vendor = "apple") {
        return String::from_utf8_lossy(&bytes).into_owned().into();
    }
    OsString::from_vec(bytes)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn encode(text: &str, upper_half: &str) -> Vec<u8> {
        let place = |letter: char| upper_half.chars().position(|known| known == letter);
        text.chars()
            .map(|letter| match u8::try_from(letter) {
                Ok(byte) if byte < 0x80 => byte,
                _ => 0x80 + u8::try_from(place(letter).unwrap()).unwrap(),
            })
            .collect()
    }

    #[test]
    fn the_sets_are_complete() {
        for set in [DOS_WEST, DOS_CYRILLIC, WINDOWS_CYRILLIC] {
            assert_eq!(set.chars().count(), 128);
        }
    }

    #[test]
    fn cyrillic_names_are_found_in_both_sets() {
        for name in [
            "Документы/Отчёт за март.doc",
            "папка",
            "Новая папка (2)",
            "photo из отпуска.jpg",
            "Прайс-лист 2004.xls",
            "звіт.txt",
            "ФОТО",
            "Рабочий стол",
            "МОИ ДОКУМЕНТЫ/резюме.rtf",
            "лето",
            "Щётка.txt",
            "объявление.txt",
        ] {
            assert_eq!(readable(encode(name, WINDOWS_CYRILLIC)), *name, "Windows");
            if name != "звіт.txt" {
                assert_eq!(readable(encode(name, DOS_CYRILLIC)), *name, "DOS");
            }
        }
    }

    #[test]
    fn western_names_stay_western() {
        for name in [
            "Café.txt",
            "Grüße aus Köln.doc",
            "Año nuevo.jpg",
            "Übung/ärger.txt",
        ] {
            assert_eq!(readable(encode(name, DOS_WEST)), *name);
        }
    }

    #[test]
    fn what_is_utf8_already_is_not_touched() {
        for name in ["plain.txt", "Документы", "Grüße", "日本語.txt"] {
            assert_eq!(readable(name.as_bytes().to_vec()), *name);
        }
    }
}
