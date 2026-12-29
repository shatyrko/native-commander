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

/// Appends to `out` bytes that sort like the folded text, except that a run of digits sorts by its
/// value: it is written as a mark, the number of digits without leading zeros, and those digits.
///
/// Comparing such keys is a plain comparison of bytes, which is much cheaper than parsing two names
/// for every comparison of a sort.
pub fn natural_key_into(folded: &str, out: &mut Vec<u8>) {
    let mut rest = folded.as_bytes();
    while let Some(&byte) = rest.first() {
        if !byte.is_ascii_digit() {
            out.push(byte);
            rest = &rest[1..];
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
