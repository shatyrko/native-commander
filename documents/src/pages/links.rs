//! Where links and chapters of a PDF file lead.

use std::collections::{HashMap, HashSet};

use lopdf::{Dictionary, Object, ObjectId};

use super::open::Pdf;

/// Files that lead in circles or are made to be endless end here.
const DEEPEST: usize = 40;
const MOST: usize = 100_000;

/// A place in a document: the page, and what follows it, such as `/XYZ 72 700 0`.
#[derive(Clone, Debug)]
pub(super) struct Target {
    pub page: ObjectId,
    pub place: Vec<Object>,
}

/// A chapter in the list beside the pages.
#[derive(Clone, Debug)]
pub(super) struct Chapter {
    pub title: Object,
    pub target: Option<Target>,
    pub is_open: bool,
    /// Its color and style.
    pub looks: Vec<(&'static str, Object)>,
    pub inside: Vec<Chapter>,
}

/// The places of a document that have names.
pub(super) type Names = HashMap<Vec<u8>, Object>;

/// Everything in a tree of names, such as the attached files.
pub(super) fn tree(pdf: &Pdf, root: &Object) -> Vec<(Vec<u8>, Object)> {
    let mut found = Vec::new();
    let mut seen = HashSet::new();
    let mut todo = vec![root];
    while let Some(node) = todo.pop() {
        if let Object::Reference(id) = node {
            if !seen.insert(*id) {
                continue;
            }
        }
        let Some(Object::Dictionary(node)) = pdf.get(node) else {
            continue;
        };
        if let Some(Object::Array(names)) = pdf.entry(node, b"Names") {
            for pair in names.chunks_exact(2) {
                if let Some(Object::String(name, _)) = pdf.get(&pair[0]) {
                    found.push((name.clone(), pair[1].clone()));
                }
            }
        }
        if let Some(Object::Array(kids)) = pdf.entry(node, b"Kids") {
            todo.extend(kids.iter().rev());
        }
        if found.len() > MOST {
            break;
        }
    }
    found
}

pub(super) fn names(pdf: &Pdf) -> Names {
    let mut names = Names::new();
    let Ok(catalog) = pdf.document.catalog() else {
        return names;
    };
    if let Some(Object::Dictionary(old)) = pdf.entry(catalog, b"Dests") {
        names.extend(
            old.iter()
                .map(|(name, place)| (name.clone(), place.clone())),
        );
    }
    if let Some(Object::Dictionary(all)) = pdf.entry(catalog, b"Names") {
        if let Ok(root) = all.get(b"Dests") {
            names.extend(tree(pdf, root));
        }
    }
    names
}

/// Where something leads that is a place itself, or the name of one.
fn target(pdf: &Pdf, names: &Names, place: &Object, depth: usize) -> Option<Target> {
    if depth > 4 {
        return None;
    }
    match pdf.get(place)? {
        Object::Name(name) | Object::String(name, _) => {
            target(pdf, names, names.get(name)?, depth + 1)
        }
        Object::Dictionary(dict) => target(pdf, names, dict.get(b"D").ok()?, depth + 1),
        Object::Array(parts) => {
            let page = match parts.first()? {
                Object::Reference(id) => *id,
                Object::Integer(number) => *pdf.pages.get(usize::try_from(*number).ok()?)?,
                _ => return None,
            };
            Some(Target {
                page,
                place: parts[1..].to_vec(),
            })
        }
        _ => None,
    }
}

/// What a link or a chapter does.
pub(super) enum Leads {
    /// To a place in this document.
    Here(Target),
    /// To a place in this document that does not exist.
    Nowhere,
    /// To something else, or it is no link.
    Elsewhere,
}

pub(super) fn leads(pdf: &Pdf, names: &Names, of: &Dictionary) -> Leads {
    let found = |place: &Object| target(pdf, names, place, 0).map_or(Leads::Nowhere, Leads::Here);
    if let Ok(place) = of.get(b"Dest") {
        return found(place);
    }
    if let Some(Object::Dictionary(action)) = pdf.entry(of, b"A") {
        let kind = pdf.entry(action, b"S").and_then(|kind| kind.as_name().ok());
        if kind == Some(b"GoTo") {
            return action.get(b"D").map_or(Leads::Nowhere, found);
        }
    }
    Leads::Elsewhere
}

/// The chapters of a document.
pub(super) fn chapters(pdf: &Pdf, names: &Names) -> Vec<Chapter> {
    let mut seen = HashSet::new();
    pdf.document
        .catalog()
        .ok()
        .and_then(|catalog| pdf.entry(catalog, b"Outlines"))
        .and_then(|root| root.as_dict().ok())
        .map(|root| chapters_in(pdf, names, root, &mut seen, 0))
        .unwrap_or_default()
}

fn chapters_in(
    pdf: &Pdf,
    names: &Names,
    parent: &Dictionary,
    seen: &mut HashSet<ObjectId>,
    depth: usize,
) -> Vec<Chapter> {
    let mut chapters = Vec::new();
    if depth > DEEPEST {
        return chapters;
    }
    let mut next = parent.get(b"First").and_then(Object::as_reference).ok();
    while let Some(id) = next {
        if seen.len() > MOST || !seen.insert(id) {
            break;
        }
        let Ok(one) = pdf.document.get_dictionary(id) else {
            break;
        };
        chapters.push(Chapter {
            title: pdf
                .entry(one, b"Title")
                .cloned()
                .unwrap_or_else(|| Object::string_literal("")),
            target: match leads(pdf, names, one) {
                Leads::Here(target) => Some(target),
                _ => None,
            },
            is_open: pdf
                .entry(one, b"Count")
                .and_then(|count| count.as_i64().ok())
                .is_some_and(|count| count > 0),
            looks: ["C", "F"]
                .into_iter()
                .filter_map(|key| Some((key, pdf.entry(one, key.as_bytes())?.clone())))
                .collect(),
            inside: chapters_in(pdf, names, one, seen, depth + 1),
        });
        next = one.get(b"Next").and_then(Object::as_reference).ok();
    }
    chapters
}
