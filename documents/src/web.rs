//! Pages of the web. Scripts and styles are left out, and nothing is fetched.

use crate::entities::entity;
use crate::page::{Item, Page, Style, Text};
use crate::tree::{Child, Node};
use crate::{Document, Limits, Pictures, Problem, base64};

pub(crate) fn read(bytes: &[u8], limits: Limits) -> Result<Document, Problem> {
    let mut pictures = Pictures::new(limits);
    let mut page = Page::default();
    write(&letters_of_page(bytes), &mut page, false, &mut |address| {
        if let Some(data) = address.strip_prefix("data:") {
            let (kind, data) = data.split_once(',')?;
            let bytes = if kind.ends_with(";base64") {
                base64::decode(data.as_bytes())
            } else {
                unescaped(data)
            };
            return pictures.add(address, bytes);
        }
        // They stay where they are.
        Some(address.to_owned())
    });
    Ok(Document {
        markdown: page.finish(),
        pictures: pictures.done(),
    })
}

/// Old pages say in themselves how their letters are written.
fn letters_of_page(bytes: &[u8]) -> String {
    if std::str::from_utf8(bytes).is_err() {
        let start = String::from_utf8_lossy(&bytes[..bytes.len().min(4096)]).to_ascii_lowercase();
        if let Some((_, rest)) = start.split_once("charset=") {
            let name: String = rest
                .trim_start_matches(['"', '\''])
                .chars()
                .take_while(|letter| letter.is_ascii_alphanumeric() || matches!(letter, '-' | '_'))
                .collect();
            if let Some(encoding) = encoding_rs::Encoding::for_label(name.as_bytes()) {
                return encoding.decode(bytes).0.into_owned();
            }
        }
    }
    crate::letters_of(bytes)
}

/// `%20` and the like as bytes.
pub(crate) fn unescaped(text: &str) -> Vec<u8> {
    let bytes = text.as_bytes();
    let mut out = Vec::with_capacity(bytes.len());
    let mut at = 0;
    while at < bytes.len() {
        let code = (bytes[at] == b'%')
            .then(|| text.get(at + 1..at + 3))
            .flatten()
            .and_then(|code| u8::from_str_radix(code, 16).ok());
        if let Some(byte) = code {
            out.push(byte);
            at += 3;
        } else {
            out.push(bytes[at]);
            at += 1;
        }
    }
    out
}

/// Elements that never have an end.
const EMPTY: &[&str] = &[
    "area", "base", "br", "col", "embed", "hr", "img", "input", "link", "meta", "param", "source",
    "track", "wbr",
];

/// Elements with letters that are no text, up to their end.
const RAW: &[&str] = &[
    "script", "style", "textarea", "title", "xmp", "noembed", "noframes",
];

/// More elements inside of each other than this are opened beside each other.
const DEEPEST: usize = 200;

/// The page as a tree. Real pages leave out ends and close things that were never open, and everybody shows them
/// all the same.
pub(crate) fn parse(page: &str) -> Node {
    let mut open = vec![Node::default()];
    let mut rest = page;
    while let Some(at) = rest.find('<') {
        add_letters(&mut open, &rest[..at]);
        rest = &rest[at..];
        if let Some(after) = rest.strip_prefix("<!--") {
            rest = after.split_once("-->").map_or("", |(_, rest)| rest);
        } else if let Some(after) = rest.strip_prefix("<![CDATA[") {
            let (text, after) = after.split_once("]]>").unwrap_or((after, ""));
            add_plain(&mut open, text);
            rest = after;
        } else if rest.starts_with("<!") || rest.starts_with("<?") {
            rest = rest.split_once('>').map_or("", |(_, rest)| rest);
        } else if let Some(after) = rest.strip_prefix("</") {
            let (name, after) = after.split_once('>').unwrap_or((after, ""));
            let name = name.trim().to_ascii_lowercase();
            // An end that belongs to nothing ends nothing.
            if let Some(place) = open.iter().skip(1).rposition(|node| node.name == name) {
                close(&mut open, place + 1);
            }
            rest = after;
        } else if rest[1..].starts_with(|letter: char| letter.is_ascii_alphabetic()) {
            let (node, is_closed, after) = element(&rest[1..]);
            rest = after;
            end_before(&mut open, &node.name);
            let name = node.name.clone();
            if is_closed || EMPTY.contains(&name.as_str()) || open.len() > DEEPEST {
                last(&mut open).children.push(Child::Node(node));
            } else if RAW.contains(&name.as_str()) {
                let end = end_of_raw(rest, &name);
                rest = rest[end..].split_once('>').map_or("", |(_, rest)| rest);
            } else {
                open.push(node);
            }
        } else {
            add_plain(&mut open, "<");
            rest = &rest[1..];
        }
    }
    add_letters(&mut open, rest);
    close(&mut open, 1);
    open.pop().unwrap_or_default()
}

fn last(open: &mut [Node]) -> &mut Node {
    open.last_mut().expect("the page itself is never closed")
}

/// Closes this one and all that are inside of it.
fn close(open: &mut Vec<Node>, place: usize) {
    while open.len() > place.max(1) {
        let node = open.pop().expect("there is more than one");
        last(open).children.push(Child::Node(node));
    }
}

fn end_of_raw(text: &str, name: &str) -> usize {
    let bytes = text.as_bytes();
    let mut from = 0;
    while let Some(at) = text[from..].find("</") {
        let start = from + at + 2;
        let end = start + name.len();
        if bytes.len() >= end && bytes[start..end].eq_ignore_ascii_case(name.as_bytes()) {
            return from + at;
        }
        from = start;
    }
    text.len()
}

/// Closes what this element ends without saying so, such as the item before in a list.
fn end_before(open: &mut Vec<Node>, name: &str) {
    let (ends, inside): (&[&str], &[&str]) = match name {
        "li" => (&["li"], &["ul", "ol", "menu"]),
        "dt" | "dd" => (&["dt", "dd"], &["dl"]),
        "td" | "th" => (&["td", "th"], &["table"]),
        "tr" => (&["tr"], &["table"]),
        "tbody" | "tfoot" | "thead" => (&["tbody", "tfoot", "thead"], &["table"]),
        "option" => (&["option"], &["select"]),
        "p" | "div" | "ul" | "ol" | "dl" | "table" | "h1" | "h2" | "h3" | "h4" | "h5" | "h6"
        | "pre" | "hr" | "blockquote" | "section" | "article" | "header" | "footer" | "main"
        | "nav" | "aside" | "figure" | "form" | "address" => {
            (&["p"], &["td", "th", "li", "div", "button", "object"])
        }
        _ => return,
    };
    for place in (1..open.len()).rev() {
        let own = open[place].name.as_str();
        if ends.contains(&own) {
            close(open, place);
            return;
        }
        if inside.contains(&own) {
            return;
        }
    }
}

/// An element with its attributes, whether it closes itself, and what comes behind it.
fn element(text: &str) -> (Node, bool, &str) {
    let end = text
        .find(|letter: char| letter.is_ascii_whitespace() || matches!(letter, '>' | '/'))
        .unwrap_or(text.len());
    let name = text[..end].to_ascii_lowercase();
    // In books the names can have a short name of their space.
    let name = name.rsplit(':').next().unwrap_or_default().to_owned();
    let mut attributes = Vec::new();
    let mut rest = &text[end..];
    let mut is_closed = false;
    loop {
        rest = rest.trim_start();
        if let Some(after) = rest.strip_prefix('>') {
            rest = after;
            break;
        }
        if let Some(after) = rest.strip_prefix('/') {
            is_closed = after.starts_with('>');
            rest = after;
            continue;
        }
        if rest.is_empty() {
            break;
        }
        // The first letter can be anything, even the sign that ends the name.
        let end = rest
            .char_indices()
            .skip(1)
            .find(|(_, letter)| letter.is_ascii_whitespace() || matches!(letter, '>' | '/' | '='))
            .map_or(rest.len(), |(end, _)| end);
        let own = rest[..end].to_ascii_lowercase();
        rest = rest[end..].trim_start();
        let mut value = "";
        if let Some(after) = rest.strip_prefix('=') {
            let after = after.trim_start();
            let quote = after
                .chars()
                .next()
                .filter(|letter| matches!(letter, '"' | '\''));
            if let Some(quote) = quote {
                (value, rest) = after[1..].split_once(quote).unwrap_or((&after[1..], ""));
            } else {
                let end = after
                    .find(|letter: char| letter.is_ascii_whitespace() || letter == '>')
                    .unwrap_or(after.len());
                (value, rest) = after.split_at(end);
            }
        }
        attributes.push((own, resolved(value)));
    }
    (Node::new(name, attributes), is_closed, rest)
}

/// The letters behind `&amp;` and the like.
fn resolved(text: &str) -> String {
    let mut out = String::with_capacity(text.len());
    let mut rest = text;
    while let Some(at) = rest.find('&') {
        out.push_str(&rest[..at]);
        rest = &rest[at + 1..];
        let end = rest
            .bytes()
            .take(32)
            .take_while(|byte| byte.is_ascii_alphanumeric() || *byte == b'#')
            .count();
        let name = &rest[..end];
        let number = name.strip_prefix('#').and_then(|number| {
            let code = match number.strip_prefix(['x', 'X']) {
                Some(number) => u32::from_str_radix(number, 16),
                None => number.parse(),
            };
            char::from_u32(code.ok()?)
        });
        if let Some(letter) = number {
            out.push(letter);
        } else if let Some(letter) = entity(name) {
            out.push_str(letter);
        } else {
            out.push('&');
            continue;
        }
        rest = &rest[end..];
        rest = rest.strip_prefix(';').unwrap_or(rest);
    }
    out.push_str(rest);
    out
}

fn add_letters(open: &mut [Node], text: &str) {
    if !text.is_empty() {
        add_plain(open, &resolved(text));
    }
}

fn add_plain(open: &mut [Node], text: &str) {
    last(open).children.push(Child::Text(text.to_owned()));
}

/// Writes a page. `picture` says under which name a picture is found, if it is to be shown.
/// If `is_part` is set, links to other parts of the same thing are left out, because they lead nowhere.
pub(crate) fn write(
    text: &str,
    page: &mut Page,
    is_part: bool,
    picture: &mut dyn FnMut(&str) -> Option<String>,
) {
    let tree = parse(text);
    let mut writer = Writer {
        page,
        picture,
        is_part,
        text: Text::default(),
        lists: Vec::new(),
        item: None,
    };
    writer.walk(&tree, &Style::default());
    writer.flush();
}

struct Writer<'a> {
    page: &'a mut Page,
    picture: &'a mut dyn FnMut(&str) -> Option<String>,
    is_part: bool,
    /// The letters since the last block.
    text: Text,
    /// The numbers of the lists we are in, or nothing for one with dots.
    lists: Vec<Option<u64>>,
    /// The next block is the beginning of this item.
    item: Option<Item>,
}

fn is_hidden(node: &Node) -> bool {
    node.attribute("hidden").is_some()
        || node.attribute("aria-hidden") == Some("true") && node.name != "img"
        || node.attribute("style").is_some_and(|style| {
            let style = style.to_ascii_lowercase().replace(' ', "");
            style.contains("display:none") || style.contains("visibility:hidden")
        })
}

impl Writer<'_> {
    fn flush(&mut self) {
        let text = std::mem::take(&mut self.text);
        if text.is_empty() {
            return;
        }
        match self.item.take() {
            Some(item) => self.page.item(item, &text),
            None => self.page.paragraph(&text),
        }
    }

    fn walk(&mut self, parent: &Node, style: &Style) {
        for child in &parent.children {
            match child {
                Child::Text(text) => self.text.push_flowing(style, text),
                Child::Node(node) if is_hidden(node) => {}
                Child::Node(node) => self.element(node, style),
            }
        }
    }

    fn block(&mut self, node: &Node, style: &Style) {
        self.flush();
        self.walk(node, style);
        self.flush();
    }

    fn element(&mut self, node: &Node, style: &Style) {
        let mut own = style.clone();
        match node.name.as_str() {
            "head" | "template" | "iframe" | "object" | "canvas" | "video" | "audio" | "svg"
            | "math" | "select" | "button" | "noscript" | "rp" | "rt" => return,
            "h1" | "h2" | "h3" | "h4" | "h5" | "h6" => {
                self.flush();
                let level = usize::from(node.name.as_bytes()[1] - b'0');
                self.walk(node, style);
                let text = std::mem::take(&mut self.text);
                self.item = None;
                self.page.heading(level, &text);
                return;
            }
            "br" => {
                self.text.push(style, "\n");
                return;
            }
            "wbr" | "input" => return,
            "hr" => {
                self.flush();
                self.page.rule();
                return;
            }
            "pre" => {
                self.flush();
                let language = node
                    .child("code")
                    .and_then(|code| code.attribute("class"))
                    .or_else(|| node.attribute("class"))
                    .and_then(|class| {
                        class
                            .split_whitespace()
                            .find_map(|name| name.strip_prefix("language-"))
                    })
                    .unwrap_or("");
                let text = node.text();
                self.page
                    .code(language, text.strip_prefix('\n').unwrap_or(&text));
                return;
            }
            "ul" | "ol" | "menu" => {
                self.flush();
                let start = node
                    .attribute("start")
                    .and_then(|start| start.parse::<u64>().ok());
                self.lists
                    .push((node.name == "ol").then(|| start.unwrap_or(1)));
                self.walk(node, style);
                self.flush();
                self.lists.pop();
                return;
            }
            "li" => {
                self.flush();
                let depth = self.lists.len().saturating_sub(1);
                let number = self.lists.last_mut().and_then(|number| {
                    let now = (*number)?;
                    *number = Some(now + 1);
                    Some(now)
                });
                self.item = Some(Item { depth, number });
                self.walk(node, style);
                self.flush();
                self.item = None;
                return;
            }
            "blockquote" => {
                self.flush();
                self.page.quotes += 1;
                self.walk(node, style);
                self.flush();
                self.page.quotes -= 1;
                return;
            }
            "table" => {
                self.table(node, style);
                return;
            }
            "img" | "image" => {
                let address = node.attribute("src").or_else(|| node.attribute("href"));
                if let Some(name) = address.and_then(|address| (self.picture)(address)) {
                    self.flush();
                    self.page
                        .picture(&name, node.attribute("alt").unwrap_or_default());
                }
                return;
            }
            "b" | "strong" => own.bold = true,
            "i" | "em" | "cite" | "var" | "dfn" => own.italic = true,
            "s" | "del" | "strike" => own.struck = true,
            "code" | "kbd" | "samp" | "tt" => own.code = true,
            "a" => {
                // Places inside of the page and buttons have no address outside.
                if let Some(link) = node.attribute("href").map(str::trim) {
                    let is_useful = !link.is_empty()
                        && !link.starts_with('#')
                        && !link.to_ascii_lowercase().starts_with("javascript:")
                        && (!self.is_part || link.contains(':'));
                    if is_useful {
                        link.clone_into(&mut own.link);
                    }
                }
            }
            "span" | "font" | "u" | "small" | "big" | "sub" | "sup" | "abbr" | "label" | "time"
            | "mark" | "q" | "ins" | "bdi" | "bdo" | "data" | "ruby" | "rb" | "acronym"
            | "nobr" => {}
            "dt" => {
                own.bold = true;
                self.block(node, &own);
                return;
            }
            _ => {
                self.block(node, style);
                return;
            }
        }
        self.walk(node, &own);
    }

    fn table(&mut self, table: &Node, style: &Style) {
        self.flush();
        let mut rows = Vec::new();
        rows_of(table, &mut rows);
        let widest = rows
            .iter()
            .map(|row| cells_of(row).count())
            .max()
            .unwrap_or(0);
        // Old pages use tables to put things beside each other.
        let is_frame = widest < 2
            || rows
                .iter()
                .any(|row| cells_of(row).any(|cell| cell.below("table").is_some()));
        if is_frame {
            for row in rows {
                for cell in cells_of(row) {
                    self.block(cell, style);
                }
            }
            return;
        }
        let mut all = Vec::new();
        for row in rows {
            let mut texts = Vec::new();
            for cell in cells_of(row) {
                let mut text = Text::default();
                words_of_cell(cell, style, &mut text);
                texts.push(text);
                let width = cell
                    .attribute("colspan")
                    .and_then(|width| width.parse::<usize>().ok())
                    .unwrap_or(1);
                texts.resize(texts.len() + width.clamp(1, 64) - 1, Text::default());
            }
            all.push(texts);
        }
        self.page.table(all);
    }
}

fn rows_of<'a>(node: &'a Node, rows: &mut Vec<&'a Node>) {
    for inner in node.nodes() {
        match inner.name.as_str() {
            "tr" => rows.push(inner),
            "tbody" | "thead" | "tfoot" => rows_of(inner, rows),
            _ => {}
        }
    }
}

fn cells_of(row: &Node) -> impl Iterator<Item = &Node> {
    row.nodes()
        .filter(|node| matches!(node.name.as_str(), "td" | "th"))
}

/// Everything in a cell on lines of one text.
fn words_of_cell(node: &Node, style: &Style, text: &mut Text) {
    for child in &node.children {
        let inner = match child {
            Child::Text(letters) => {
                text.push_flowing(style, letters);
                continue;
            }
            Child::Node(inner) if is_hidden(inner) => continue,
            Child::Node(inner) => inner,
        };
        let mut own = style.clone();
        match inner.name.as_str() {
            "br" => {
                text.push(style, "\n");
                continue;
            }
            "p" | "div" | "li" | "ul" | "ol" => {
                if !text.is_empty() && !text.ends_with_space() {
                    text.push(style, "\n");
                }
            }
            "b" | "strong" => own.bold = true,
            "i" | "em" => own.italic = true,
            "s" | "del" => own.struck = true,
            "code" | "tt" | "kbd" => own.code = true,
            "a" => {
                if let Some(link) = inner
                    .attribute("href")
                    .filter(|link| !link.starts_with('#'))
                {
                    link.clone_into(&mut own.link);
                }
            }
            _ => {}
        }
        words_of_cell(inner, &own, text);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn written(page: &str) -> String {
        read(page.as_bytes(), Limits::ALL).unwrap().markdown
    }

    #[test]
    fn a_page_becomes_markdown() {
        assert_eq!(
            written(
                "<!DOCTYPE html><html><head><title>no</title><style>p > a {}</style></head><body>\
                 <h1>The <i>title</i></h1><p>One\n  <b>two</b> &amp; <a href='https://example.org/?a=1&amp;b=2'>three</a>\
                 <p>Next<br>line<script>if (a < b) document.write('<p>no</p>')</script>\
                 <ul><li>a<li>b<ol start=3><li>c</ol><li>d</ul><blockquote><p>said</blockquote>\
                 <pre><code class=\"x language-rust\">fn a() {\n    b &lt; c\n}\n</code></pre></body></html>"
            ),
            "# The *title*\n\nOne **two** & [three](https://example.org/?a=1&b=2)\n\nNext\\\nline\n\n\
             - a\n- b\n    3. c\n- d\n\n> said\n\n```rust\nfn a() {\n    b < c\n}\n```\n"
        );
    }

    #[test]
    fn tables_and_tables_as_frames() {
        assert_eq!(
            written(
                "<table><tr><th>a<th>b<tr><td colspan=2>c<tr><td>d<p>e<td><a href=x>f</a></table>"
            ),
            "| a | b |\n| --- | --- |\n| c |  |\n| d<br>e | [f](x) |\n"
        );
        assert_eq!(
            written("<table><tr><td>left<td><table><tr><td>a<td>b</table></table>"),
            "left\n\n| a | b |\n| --- | --- |\n"
        );
    }

    #[test]
    fn pictures_in_the_page_come_out() {
        let page =
            "<img alt='dot' src='data:image/gif;base64,R0lGODlhAQABAAAAACw='><img src=a.png>";
        let read = read(page.as_bytes(), Limits::ALL).unwrap();
        assert_eq!(read.markdown, "![dot](image1.gif)\n\n![](a.png)\n");
        assert_eq!(read.pictures.len(), 1);
    }

    #[test]
    fn broken_pages_do_no_harm() {
        for page in [
            "<",
            "<a",
            "<a b",
            "<a b='",
            "</",
            "<!--",
            "&#xffffff; &",
            "<\u{e9}>",
            "<p \u{e9}=1>x",
            "<script>",
        ] {
            written(page);
        }
        assert_eq!(written("a < b </i> &unknown; c"), "a < b \\&unknown; c\n");
        // Deep pages must not use up the stack.
        assert_eq!(written(&("<div>".repeat(50_000) + "x")), "x\n");
    }

    #[test]
    fn old_letters_are_read_as_the_page_says() {
        let page = b"<meta charset=windows-1251><p>\xcf\xf0\xe8\xe2\xe5\xf2";
        assert_eq!(
            read(page, Limits::ALL).unwrap().markdown,
            "\u{41f}\u{440}\u{438}\u{432}\u{435}\u{442}\n"
        );
    }
}
