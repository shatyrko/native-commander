//! Notebooks of Jupyter (`.ipynb`): texts, code, and what the code has said.

use serde_json::Value;

use crate::page::Page;
use crate::{Document, Limits, Pictures, Problem, base64};

pub(crate) fn read(bytes: &[u8], limits: Limits) -> Result<Document, Problem> {
    let book: Value = serde_json::from_slice(bytes).map_err(|_| Problem::Broken)?;
    let language = [
        "/metadata/language_info/name",
        "/metadata/kernelspec/language",
    ]
    .iter()
    .find_map(|way| book.pointer(way)?.as_str())
    .unwrap_or("python");
    // Old notebooks have the cells one floor deeper.
    let cells = book
        .get("cells")
        .or_else(|| book.pointer("/worksheets/0/cells"))
        .and_then(Value::as_array)
        .ok_or(Problem::Broken)?;
    let mut page = Page::default();
    let mut pictures = Pictures::new(limits);
    for (number, cell) in cells.iter().enumerate() {
        if page.len() > limits.text {
            break;
        }
        let source = letters(cell.get("source").or_else(|| cell.get("input")));
        match cell.get("cell_type").and_then(Value::as_str) {
            Some("markdown") => page.markdown(&source),
            Some("code") => {
                if !source.trim().is_empty() {
                    page.code(language, &source);
                }
                for output in cell
                    .get("outputs")
                    .and_then(Value::as_array)
                    .into_iter()
                    .flatten()
                {
                    write_output(output, number, &mut page, &mut pictures);
                }
            }
            _ => {
                if !source.trim().is_empty() {
                    page.code("", &source);
                }
            }
        }
    }
    Ok(Document {
        markdown: page.finish(),
        pictures: pictures.done(),
    })
}

/// A text, or its lines.
fn letters(value: Option<&Value>) -> String {
    match value {
        Some(Value::String(text)) => text.clone(),
        Some(Value::Array(lines)) => lines.iter().filter_map(Value::as_str).collect(),
        _ => String::new(),
    }
}

fn write_output(output: &Value, cell: usize, page: &mut Page, pictures: &mut Pictures) {
    let data = output.get("data").unwrap_or(output);
    for kind in ["image/png", "image/jpeg", "png", "jpeg"] {
        let text = letters(data.get(kind));
        if !text.is_empty() {
            // The same picture can come out of two cells, so the text itself tells them apart.
            let part = format!("{cell}/{kind}/{}", pictures.count());
            if let Some(name) = pictures.add(&part, base64::decode(text.as_bytes())) {
                page.picture(&name, "");
                return;
            }
        }
    }
    let markdown = letters(data.get("text/markdown"));
    if !markdown.is_empty() {
        page.markdown(&markdown);
        return;
    }
    let mut text = letters(output.get("traceback"));
    if let Some(lines) = output.get("traceback").and_then(Value::as_array) {
        let lines: Vec<&str> = lines.iter().filter_map(Value::as_str).collect();
        text = lines.join("\n");
    }
    if text.is_empty() {
        text = letters(data.get("text/plain").or_else(|| output.get("text")));
    }
    let text = without_colors(&text);
    if !text.trim().is_empty() {
        page.code("", &text);
    }
}

/// Without the signs with which programs color their lines in a terminal.
fn without_colors(text: &str) -> String {
    let mut out = String::with_capacity(text.len());
    let mut letters = text.chars();
    while let Some(letter) = letters.next() {
        if letter == '\u{1b}' {
            if letters.next() == Some('[') {
                let _ = letters.by_ref().find(|letter| ('@'..='~').contains(letter));
            }
        } else {
            out.push(letter);
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn cells_and_what_they_said() {
        let book = r##"{"cells":[
            {"cell_type":"markdown","source":["# Title\n","\n","text"]},
            {"cell_type":"code","source":"print(1)","outputs":[
                {"output_type":"stream","text":["1\n"]},
                {"output_type":"error","traceback":["\u001b[0;31mNo\u001b[0m"]},
                {"output_type":"display_data","data":{"image/png":"iVBORw0KGgo=","text/plain":"<Figure>"}}]}],
            "metadata":{"language_info":{"name":"julia"}}}"##;
        let read = read(book.as_bytes(), Limits::ALL).unwrap();
        assert_eq!(
            read.markdown,
            "# Title\n\ntext\n\n```julia\nprint(1)\n```\n\n```\n1\n```\n\n```\nNo\n```\n\n![](image1.png)\n"
        );
        assert_eq!(read.pictures.len(), 1);
        assert!(super::read(b"[]", Limits::ALL).is_err());
    }
}
