//! Comparing and searching names the way people expect: upper and lower case are the same letter,
//! an accented letter is the same whether it is stored as one character or two (macOS programs write
//! both), and `file2` comes before `file10`.

use unicode_normalization::{IsNormalized, UnicodeNormalization, is_nfc_quick};

/// Appends `text` to `out` in the form in which names are compared and searched.
pub fn fold_into(text: &str, out: &mut String) {
    if text.is_ascii() {
        let start = out.len();
        out.push_str(text);
        out[start..].make_ascii_lowercase();
    } else if is_nfc_quick(text.chars()) == IsNormalized::Yes {
        out.extend(text.chars().flat_map(char::to_lowercase));
    } else {
        out.extend(text.nfc().flat_map(char::to_lowercase));
    }
}

/// [`fold_into`] for a single text.
pub fn fold(text: &str) -> String {
    let mut out = String::with_capacity(text.len());
    fold_into(text, &mut out);
    out
}

/// The small Cyrillic letters in the order of the alphabets that use them. Unicode puts the letters
/// that Russian does not have, such as the Ukrainian `і`, `ї`, `є` and `ґ`, behind `я`.
const CYRILLIC: &str = "абвгґдђѓеѐёєжзѕиѝіїйјклљмнњопрстћќуўфхцчџшщъыьэюя";

/// By code point from `а` (U+0430) to `ґ` (U+0491): the letter that stands at this place of
/// [`CYRILLIC`] when the alphabet is written without gaps. 0 for everything else.
const CYRILLIC_PLACES: [u8; 0x62] = {
    let mut places = [0; 0x62];
    let bytes = CYRILLIC.as_bytes();
    let mut index = 0;
    while index < bytes.len() {
        // Every letter takes two bytes: 110xxxxx 10xxxxxx.
        let letter = ((bytes[index] as usize & 0x1f) << 6) | (bytes[index + 1] as usize & 0x3f);
        places[letter - 0x430] = (index / 2) as u8 + 1;
        index += 2;
    }
    places
};

/// The two bytes of a Cyrillic letter, moved to its place in the alphabet.
fn alphabetical(first: u8, second: u8) -> Option<[u8; 2]> {
    if !matches!(first, 0xd0..=0xd2) {
        return None;
    }
    let letter = ((usize::from(first) & 0x1f) << 6) | (usize::from(second) & 0x3f);
    let place = *CYRILLIC_PLACES.get(letter.checked_sub(0x430)?)?;
    let moved = 0x430 + usize::from(place.checked_sub(1)?);
    Some([0xc0 | (moved >> 6) as u8, 0x80 | (moved & 0x3f) as u8])
}

/// Appends to `out` bytes that sort like the folded text, with two exceptions. Cyrillic letters come
/// in the order of the alphabet. A run of digits sorts by its value: it is written as a mark, the
/// number of digits without leading zeros, and those digits.
///
/// Comparing such keys is a plain comparison of bytes, which is much cheaper than parsing two names
/// for every comparison of a sort.
pub fn natural_key_into(folded: &str, out: &mut Vec<u8>) {
    let mut rest = folded.as_bytes();
    while let Some(&byte) = rest.first() {
        if !byte.is_ascii_digit() {
            if let Some(letter) = rest.get(1).and_then(|&next| alphabetical(byte, next)) {
                out.extend_from_slice(&letter);
                rest = &rest[2..];
            } else {
                out.push(byte);
                rest = &rest[1..];
            }
            continue;
        }
        let run = rest.iter().take_while(|b| b.is_ascii_digit()).count();
        let digits = &rest[..run];
        let zeros = digits.iter().take_while(|&&b| b == b'0').count();
        let digits = &digits[zeros..];

        out.push(b'0');
        match u8::try_from(digits.len()) {
            Ok(length) if length < u8::MAX => out.push(length),
            _ => {
                out.push(u8::MAX);
                let length = u32::try_from(digits.len()).unwrap_or(u32::MAX);
                out.extend_from_slice(&length.to_be_bytes());
            }
        }
        out.extend_from_slice(digits);
        rest = &rest[run..];
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn key(text: &str) -> Vec<u8> {
        let mut out = Vec::new();
        natural_key_into(&fold(text), &mut out);
        out
    }

    #[test]
    fn numbers_sort_by_value() {
        assert!(key("file2") < key("file10"));
        assert!(key("file9.txt") < key("file10.txt"));
        assert!(key("v1.9.3") < key("v1.10.0"));
        assert!(key("2026-01-31") < key("2026-02-01"));
        assert!(key("a0") < key("a1"));
    }

    #[test]
    fn leading_zeros_do_not_change_the_value() {
        assert_eq!(key("file002"), key("file2"));
        assert!(key("file002") < key("file10"));
        assert_eq!(key("0"), key("000"));
    }

    #[test]
    fn a_number_of_hundreds_of_digits_still_sorts() {
        let long = "9".repeat(254);
        let longer = "1".repeat(255);
        let longest = "1".repeat(300);
        assert!(key(&long) < key(&longer));
        assert!(key(&longer) < key(&longest));
    }

    #[test]
    fn a_shorter_name_comes_first() {
        assert!(key("file") < key("file1"));
        assert!(key("file") < key("files"));
        assert!(key("") < key("a"));
    }

    #[test]
    fn case_is_ignored_in_every_alphabet() {
        assert_eq!(key("README"), key("readme"));
        assert_eq!(key("ЗВІТ"), key("звіт"));
        assert_eq!(key("ÉTÉ"), key("été"));
    }

    #[test]
    fn cyrillic_letters_follow_their_alphabets() {
        for alphabet in [
            "абвгґдеєжзиіїйклмнопрстуфхцчшщьюя",
            "абвгдеёжзийклмнопрстуфхцчшщъыьэюя",
            "абвгдеёжзійклмнопрстуўфхцчшыьэюя",
            "абвгдђежзијклљмнњопрстћуфхцчџш",
        ] {
            let letters: Vec<String> = alphabet.chars().map(String::from).collect();
            assert!(letters.is_sorted_by(|a, b| key(a) < key(b)), "{alphabet}");
        }
        assert!(key("Їжак") < key("Йод"));
        assert!(key("Звіт") < key("Іван"));
        assert!(key("latin") < key("абетка"));
        assert!(key("я") < key("\u{561}"));
    }

    #[test]
    fn composed_and_decomposed_letters_are_the_same() {
        assert_eq!(fold("Caf\u{e9}"), fold("Cafe\u{301}"));
        assert_eq!(fold("\u{439}"), fold("\u{438}\u{306}"));
    }

    #[test]
    fn only_ascii_digits_are_numbers() {
        // Arabic-Indic digits keep their character order; they must not break the key.
        assert!(key("\u{661}") < key("\u{662}"));
    }
}
