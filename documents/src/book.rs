//! Books (`.epub`): pages of the web in an archive, with a list that says their order.

use std::collections::HashMap;

use crate::package::{Package, beside};
use crate::page::{Page, Text};
use crate::tree::Node;
use crate::{Document, Limits, Pictures, Problem, web};

pub(crate) fn read(package: &mut Package, limits: Limits) -> Result<Document, Problem> {
    let container = package
        .tree("META-INF/container.xml")?
        .ok_or(Problem::Broken)?;
    let main = container
        .below("rootfile")
        .and_then(|node| node.attribute("full-path"))
        .ok_or(Problem::Broken)?
        .to_owned();
    // Fonts are often hidden a little, but hidden pages mean that the shop wants its own program.
    if let Some(hidden) = package.tree("META-INF/encryption.xml")? {
        let mut has_pages = false;
        hidden.each(&mut |node| {
            has_pages |= node.name == "CipherReference"
                && node.attribute("URI").is_some_and(|name| {
                    let name = name.to_ascii_lowercase();
                    name.ends_with("html") || name.ends_with("htm") || name.ends_with("xml")
                });
        });
        if has_pages {
            return Err(Problem::Locked);
        }
    }
    let tree = package.tree(&main)?.ok_or(Problem::Broken)?;
    let book = tree.child("package").ok_or(Problem::Broken)?;
    let files: HashMap<&str, String> = book
        .child("manifest")
        .into_iter()
        .flat_map(Node::nodes)
        .filter_map(|item| {
            let name = web::unescaped(item.attribute("href")?);
            let name = String::from_utf8(name).ok()?;
            Some((item.attribute("id")?, beside(&main, &name)))
        })
        .collect();
    let mut page = Page::default();
    let mut pictures = Pictures::new(limits);
    let about = |name| {
        book.child("metadata")
            .and_then(|about| about.child(name))
            .map(Node::text)
            .filter(|text| !text.trim().is_empty())
    };
    let title = about("title");
    if let Some(title) = &title {
        page.heading(1, &Text::plain(title.trim()));
    }
    if let Some(author) = about("creator") {
        page.paragraph(&Text::plain(author.trim()));
    }
    let chapters = book.child("spine").into_iter().flat_map(Node::nodes);
    for chapter in chapters {
        if page.len() > limits.text {
            break;
        }
        let Some(name) = chapter.attribute("idref").and_then(|id| files.get(id)) else {
            continue;
        };
        let Some(bytes) = package.bytes(name)? else {
            continue;
        };
        web::write(
            &crate::letters_of(&bytes),
            &mut page,
            true,
            &mut |address| {
                if address.contains("://") {
                    return Some(address.to_owned());
                }
                let address = String::from_utf8(web::unescaped(address)).ok()?;
                pictures.from(package, &beside(name, &address))
            },
        );
    }
    Ok(Document {
        markdown: page.finish(),
        pictures: pictures.done(),
    })
}
