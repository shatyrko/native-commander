//! JSON and XML with a line for each thing, for files that a program has written on one line. Nothing but the space
//! between the signs changes: numbers, texts and their order stay as they are written.

/// A list of short things stays on one line up to this length.
const WIDEST: usize = 100;
/// Files that are nested deeper than this were made to hurt.
const DEEPEST: usize = 500;

/// The text with better line breaks, or nothing if it is neither JSON nor XML, is damaged, or has good ones. `name`
/// is that of the file.
#[must_use]
pub fn tidy(name: &str, text: &str) -> Option<String> {
    let ending = name
        .rsplit_once('.')
        .map_or("", |(_, ending)| ending)
        .to_ascii_lowercase();
    let text = text.trim_start_matches('\u{feff}');
    let start = text.trim_start();
    let is_json = matches!(
        ending.as_str(),
        "json"
            | "jsonl"
            | "ndjson"
            | "geojson"
            | "webmanifest"
            | "har"
            | "map"
            | "avsc"
            | "topojson"
            | "lottie"
    );
    let is_xml = matches!(
        ending.as_str(),
        "xml" | "xsd" | "xsl" | "xslt" | "rss" | "atom" | "gpx" | "kml" | "plist"
    ) || start.starts_with("<?xml");
    let tidied = if is_json {
        json(text)
    } else if is_xml {
        xml(text)
    } else {
        None
    }?;
    // Somebody who has a style of their own gets no other one.
    let lines = |text: &str| text.trim().lines().count();
    (lines(&tidied) >= (lines(text) * 2).max(2)).then_some(tidied)
}

fn new_line(out: &mut String, depth: usize) {
    out.push('\n');
    for _ in 0..depth {
        out.push_str("  ");
    }
}

// ---- JSON ----

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Sign<'a> {
    Open(char),
    Close(char),
    Comma,
    Colon,
    /// A text with its quotes, a number, `true`.
    Value(&'a str),
}

fn signs(text: &str) -> Option<Vec<Sign<'_>>> {
    let bytes = text.as_bytes();
    let mut signs = Vec::new();
    let mut at = 0;
    while let Some(&byte) = bytes.get(at) {
        let start = at;
        at += 1;
        signs.push(match byte {
            b' ' | b'\t' | b'\r' | b'\n' => continue,
            b'{' | b'[' => Sign::Open(byte as char),
            b'}' | b']' => Sign::Close(byte as char),
            b',' => Sign::Comma,
            b':' => Sign::Colon,
            b'"' => {
                loop {
                    match bytes.get(at)? {
                        b'\\' => at += 2,
                        b'"' => break,
                        b'\n' => return None,
                        _ => at += 1,
                    }
                }
                at += 1;
                Sign::Value(text.get(start..at)?)
            }
            b'-' | b'0'..=b'9' | b'a'..=b'z' | b'N' | b'I' => {
                let is_part = |byte: &u8| byte.is_ascii_alphanumeric() || b"+-.".contains(byte);
                at += bytes[at..].iter().take_while(|byte| is_part(byte)).count();
                Sign::Value(&text[start..at])
            }
            _ => return None,
        });
    }
    Some(signs)
}

fn json(text: &str) -> Option<String> {
    let signs = signs(text)?;
    let mut out = String::with_capacity(text.len() * 2);
    let mut open = Vec::new();
    let mut at = 0;
    while at < signs.len() {
        match signs[at] {
            Sign::Open(sign) => {
                if let Some(end) = short_list(&signs, at) {
                    out.push('[');
                    for sign in &signs[at + 1..end] {
                        match sign {
                            Sign::Value(value) => out.push_str(value),
                            _ => out.push_str(", "),
                        }
                    }
                    out.push(']');
                    at = end;
                } else {
                    open.push(sign);
                    out.push(sign);
                    if open.len() > DEEPEST {
                        return None;
                    }
                    if matches!(signs.get(at + 1)?, Sign::Close(_)) {
                        at += 1;
                        out.push(closing(open.pop()?, signs[at])?);
                    } else {
                        new_line(&mut out, open.len());
                        at += 1;
                        continue;
                    }
                }
            }
            Sign::Close(_) => {
                let sign = closing(open.pop()?, signs[at])?;
                new_line(&mut out, open.len());
                out.push(sign);
            }
            Sign::Comma => {
                if open.is_empty() {
                    return None;
                }
                out.push(',');
                new_line(&mut out, open.len());
                at += 1;
                continue;
            }
            Sign::Colon => {
                if open.last() != Some(&'{') {
                    return None;
                }
                out.push_str(": ");
                at += 1;
                continue;
            }
            Sign::Value(value) => out.push_str(value),
        }
        at += 1;
        // Behind a value comes a sign, or, in a file of many texts, the next one.
        match signs.get(at) {
            Some(Sign::Open(_) | Sign::Value(_)) if open.is_empty() => out.push('\n'),
            Some(Sign::Open(_) | Sign::Value(_)) => return None,
            _ => {}
        }
    }
    out.push('\n');
    open.is_empty().then_some(out)
}

fn closing(open: char, sign: Sign<'_>) -> Option<char> {
    match (open, sign) {
        ('{', Sign::Close('}')) => Some('}'),
        ('[', Sign::Close(']')) => Some(']'),
        _ => None,
    }
}

/// Where a list ends that is short and has nothing but texts and numbers.
fn short_list(signs: &[Sign<'_>], start: usize) -> Option<usize> {
    if signs[start] != Sign::Open('[') {
        return None;
    }
    let mut width = 0;
    for (at, sign) in signs.iter().enumerate().skip(start + 1) {
        let is_value_wanted = (at - start) % 2 == 1;
        match sign {
            Sign::Value(value) if is_value_wanted => width += value.len() + 2,
            Sign::Comma if !is_value_wanted => {}
            Sign::Close(']') if !is_value_wanted => return Some(at),
            _ => return None,
        }
        if width > WIDEST {
            return None;
        }
    }
    None
}

// ---- XML ----

#[derive(Debug)]
struct Part<'a> {
    kind: PartKind,
    text: &'a str,
    /// Where it begins in the file.
    start: usize,
    /// Of the beginning of an element: which part is its end.
    end: usize,
    /// Of the beginning of an element: whether letters stand directly in it. Then every space counts.
    is_text: bool,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum PartKind {
    Start,
    End,
    /// `<a/>`, a remark, `<?…?>`, `<!DOCTYPE …>`.
    Alone,
    Text,
}

/// The name behind `<` or `</`.
fn name_of(tag: &str) -> &str {
    let name = tag.trim_start_matches(['<', '/']);
    let end = name.find(|letter: char| letter.is_whitespace() || "/>".contains(letter));
    &name[..end.unwrap_or(name.len())]
}

/// How long the tag is with which the text begins.
fn tag_length(text: &str) -> Option<usize> {
    for (start, end) in [("<!--", "-->"), ("<![CDATA[", "]]>"), ("<?", "?>")] {
        if text.starts_with(start) {
            return Some(text.get(start.len()..)?.find(end)? + start.len() + end.len());
        }
    }
    let (mut quote, mut brackets) = (None, 0);
    for (at, byte) in text.bytes().enumerate() {
        match (quote, byte) {
            (Some(sign), _) => quote = (sign != byte).then_some(sign),
            (None, b'"' | b'\'') => quote = Some(byte),
            // The rules in a DOCTYPE have tags of their own.
            (None, b'[') => brackets += 1,
            (None, b']') => brackets -= 1,
            (None, b'>') if brackets <= 0 => return Some(at + 1),
            (None, b'<') if at > 0 && brackets == 0 => return None,
            _ => {}
        }
    }
    None
}

fn parts(text: &str) -> Option<Vec<Part<'_>>> {
    let mut parts: Vec<Part<'_>> = Vec::new();
    let mut open: Vec<usize> = Vec::new();
    let mut at = 0;
    while at < text.len() {
        let rest = &text[at..];
        let (kind, length) = if rest.starts_with('<') {
            let length = tag_length(rest)?;
            let tag = &rest[..length];
            let kind = if tag.starts_with("<![CDATA[") {
                PartKind::Text
            } else if tag.starts_with("</") {
                PartKind::End
            } else if tag.starts_with(['<'])
                && (tag.starts_with("<!") || tag.starts_with("<?") || tag.ends_with("/>"))
            {
                PartKind::Alone
            } else {
                PartKind::Start
            };
            (kind, length)
        } else {
            (PartKind::Text, rest.find('<').unwrap_or(rest.len()))
        };
        let own = &rest[..length];
        let index = parts.len();
        match kind {
            PartKind::Start => {
                let keeps_space = own.contains("xml:space=\"preserve\"");
                open.push(index);
                if open.len() > DEEPEST {
                    return None;
                }
                parts.push(Part {
                    kind,
                    text: own,
                    start: at,
                    end: 0,
                    is_text: keeps_space,
                });
            }
            PartKind::End => {
                let start = open.pop()?;
                if name_of(parts[start].text) != name_of(own) {
                    return None;
                }
                parts[start].end = index;
                parts.push(Part {
                    kind,
                    text: own,
                    start: at,
                    end: 0,
                    is_text: false,
                });
            }
            PartKind::Alone => parts.push(Part {
                kind,
                text: own,
                start: at,
                end: 0,
                is_text: false,
            }),
            PartKind::Text if own.trim().is_empty() => {}
            PartKind::Text => {
                // Letters outside of everything: this is something else.
                let around = *open.last()?;
                parts[around].is_text = true;
                parts.push(Part {
                    kind,
                    text: own,
                    start: at,
                    end: 0,
                    is_text: false,
                });
            }
        }
        at += length;
    }
    (open.is_empty() && !parts.is_empty()).then_some(parts)
}

fn xml(text: &str) -> Option<String> {
    let parts = parts(text)?;
    let mut out = String::with_capacity(text.len() * 2);
    let (mut depth, mut at) = (0_usize, 0);
    while let Some(part) = parts.get(at) {
        if part.kind == PartKind::End {
            depth = depth.saturating_sub(1);
        }
        if !out.is_empty() {
            new_line(&mut out, depth);
        }
        if part.kind == PartKind::Start && (part.is_text || part.end == at + 1) {
            let end = &parts[part.end];
            if part.is_text {
                out.push_str(&text[part.start..end.start + end.text.len()]);
            } else {
                out.push_str(part.text);
                out.push_str(end.text);
            }
            at = part.end + 1;
            continue;
        }
        if part.kind == PartKind::Start {
            depth += 1;
        }
        out.push_str(part.text);
        at += 1;
    }
    out.push('\n');
    Some(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn json_gets_a_line_for_each_thing() {
        let text = r#"{"a":1.50,"b":[1,2,"x, y"],"c":{},"d":[{"e":null},[]],"f":"\"{"}"#;
        let tidied = "{\n  \"a\": 1.50,\n  \"b\": [1, 2, \"x, y\"],\n  \"c\": {},\n  \"d\": [\n    {\n      \"e\": \
                      null\n    },\n    []\n  ],\n  \"f\": \"\\\"{\"\n}\n";
        assert_eq!(tidy("a.json", text).as_deref(), Some(tidied));
        // It is good already.
        assert_eq!(tidy("a.json", tidied), None);
        assert_eq!(tidy("a.json", &tidied.replace("  ", "\t")), None);
        assert_eq!(tidy("a.txt", text), None);
        let long = format!("[{}1]", "1,".repeat(100));
        assert_eq!(tidy("a.json", &long).unwrap().lines().count(), 103);
        assert_eq!(
            tidy("a.jsonl", "{\"a\":1}\n{\"a\":2}\n").unwrap(),
            "{\n  \"a\": 1\n}\n{\n  \"a\": 2\n}\n"
        );
    }

    #[test]
    fn what_is_no_json_stays() {
        for text in [
            "{",
            "[1,2",
            "[}",
            "{\"a\" 1}",
            "[1 2]",
            "{\"a\":\"x\ny\"}",
            "// a\n[1,2]",
            "]",
            "1,2",
            "\"a",
            "\"\\",
        ] {
            assert_eq!(tidy("a.json", text), None, "{text}");
        }
        assert_eq!(tidy("a.json", &"[".repeat(100_000)), None);
    }

    #[test]
    fn xml_gets_a_line_for_each_element() {
        let text = "<?xml version=\"1.0\"?><!DOCTYPE a [<!ENTITY x \"<y>\">]><a k=\"1>2\"><b>one <i>two</i> three</b>\
                    <c/><d></d><!-- a > b --><e><f><![CDATA[<x>]]></f></e></a>";
        let tidied = "<?xml version=\"1.0\"?>\n<!DOCTYPE a [<!ENTITY x \"<y>\">]>\n<a k=\"1>2\">\n  <b>one <i>two</i> \
                      three</b>\n  <c/>\n  <d></d>\n  <!-- a > b -->\n  <e>\n    <f><![CDATA[<x>]]></f>\n  </e>\n</a>\n";
        assert_eq!(tidy("a.xml", text).as_deref(), Some(tidied));
        assert_eq!(tidy("feed", text).as_deref(), Some(tidied));
        assert_eq!(tidy("a.xml", tidied), None);
        let kept = "<a xml:space=\"preserve\">\n<b> </b></a>";
        assert_eq!(tidy("a.xml", kept), None);
    }

    #[test]
    fn what_is_no_xml_stays() {
        for text in [
            "",
            "<a>",
            "<a></b>",
            "</a>",
            "a<b/>",
            "<a",
            "<a k=\"></a>",
            "<!-- ",
            "<?xml",
            "<a><b></a></b>",
        ] {
            assert_eq!(tidy("a.xml", text), None, "{text}");
        }
        assert_eq!(tidy("a.xml", &"<a>".repeat(100_000)), None);
    }
}
