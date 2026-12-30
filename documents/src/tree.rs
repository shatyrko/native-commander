//! XML as a tree. Documents are small enough for that, and a tree is easier to understand than a stream.

use quick_xml::XmlVersion;
use quick_xml::events::{BytesStart, Event};

use crate::Problem;

/// An element. The names are without the short name of their space: `p` for `w:p`.
#[derive(Clone, Debug, Default)]
pub(crate) struct Node {
    pub name: String,
    attributes: Vec<(String, String)>,
    pub children: Vec<Child>,
}

#[derive(Clone, Debug)]
pub(crate) enum Child {
    Node(Node),
    Text(String),
}

/// Nobody writes a document with more elements inside of each other, and each costs room on the stack.
const DEEPEST: usize = 400;

impl Node {
    pub fn new(name: String, attributes: Vec<(String, String)>) -> Self {
        Self {
            name,
            attributes,
            children: Vec::new(),
        }
    }

    pub fn parse(xml: &[u8]) -> Result<Self, Problem> {
        let broken = |_| Problem::Broken;
        // Files that begin with a mark for UTF-16 are rare, but Windows makes them.
        let (text, _, _) = encoding_rs::UTF_8.decode(xml);
        let mut reader = quick_xml::Reader::from_str(&text);
        reader.config_mut().check_end_names = false;
        reader.config_mut().expand_empty_elements = true;
        let mut open = vec![Self::default()];
        loop {
            match reader.read_event().map_err(|_| Problem::Broken)? {
                Event::Start(start) => {
                    if open.len() > DEEPEST {
                        return Err(Problem::Broken);
                    }
                    open.push(Self::started(&start));
                }
                Event::End(_) => {
                    let done = open.pop().ok_or(Problem::Broken)?;
                    open.last_mut()
                        .ok_or(Problem::Broken)?
                        .children
                        .push(Child::Node(done));
                }
                Event::Text(text) => {
                    let text = text.decode().map_err(|_| Problem::Broken)?;
                    add_text(&mut open, &text);
                }
                Event::CData(text) => {
                    let text = text.decode().map_err(|_| Problem::Broken)?;
                    add_text(&mut open, &text);
                }
                Event::GeneralRef(name) => {
                    let letter = name.resolve_char_ref().map_err(broken)?;
                    let name = name.decode().map_err(|_| Problem::Broken)?;
                    let text = letter
                        .map(String::from)
                        .or_else(|| crate::entities::entity(&name).map(str::to_owned));
                    add_text(&mut open, &text.unwrap_or_default());
                }
                Event::Eof => break,
                _ => {}
            }
        }
        // What was never closed is closed by the end of the file.
        while open.len() > 1 {
            let done = open.pop().expect("there is more than one");
            open.last_mut()
                .expect("there is one more")
                .children
                .push(Child::Node(done));
        }
        Ok(open.pop().unwrap_or_default())
    }

    fn started(start: &BytesStart<'_>) -> Self {
        let own = |bytes: &[u8]| String::from_utf8_lossy(bytes).into_owned();
        Self {
            name: own(start.local_name().as_ref()),
            attributes: start
                .attributes()
                .with_checks(false)
                .flatten()
                .map(|attribute| {
                    let value = attribute
                        .normalized_value(XmlVersion::Implicit1_0)
                        .map_or_else(|_| own(&attribute.value), |value| value.into_owned());
                    (own(attribute.key.local_name().as_ref()), value)
                })
                .collect(),
            children: Vec::new(),
        }
    }

    pub fn attribute(&self, name: &str) -> Option<&str> {
        self.attributes
            .iter()
            .find(|(own, _)| own == name)
            .map(|(_, value)| value.as_str())
    }

    /// For the few elements that have two attributes of the same name from two spaces.
    pub fn last_attribute(&self, name: &str) -> Option<&str> {
        self.attributes
            .iter()
            .rev()
            .find(|(own, _)| own == name)
            .map(|(_, value)| value.as_str())
    }

    pub fn nodes(&self) -> impl Iterator<Item = &Self> {
        self.children.iter().filter_map(|child| match child {
            Child::Node(node) => Some(node),
            Child::Text(_) => None,
        })
    }

    /// The first child of this name.
    pub fn child(&self, name: &str) -> Option<&Self> {
        self.nodes().find(|node| node.name == name)
    }

    /// Children of children, by the names on the way.
    pub fn find(&self, way: &[&str]) -> Option<&Self> {
        way.iter().try_fold(self, |node, name| node.child(name))
    }

    /// Calls this for every element below, from the top to the bottom.
    pub fn each<'a>(&'a self, found: &mut dyn FnMut(&'a Self)) {
        for node in self.nodes() {
            found(node);
            node.each(found);
        }
    }

    /// The first element below with this name.
    pub fn below(&self, name: &str) -> Option<&Self> {
        self.nodes().find_map(|node| {
            if node.name == name {
                Some(node)
            } else {
                node.below(name)
            }
        })
    }

    /// All letters below.
    pub fn text(&self) -> String {
        let mut all = String::new();
        self.add_text_to(&mut all);
        all
    }

    fn add_text_to(&self, all: &mut String) {
        for child in &self.children {
            match child {
                Child::Text(text) => all.push_str(text),
                Child::Node(node) => node.add_text_to(all),
            }
        }
    }
}

fn add_text(open: &mut [Node], text: &str) {
    let Some(node) = open.last_mut() else { return };
    if let Some(Child::Text(before)) = node.children.last_mut() {
        before.push_str(text);
    } else if !text.is_empty() {
        node.children.push(Child::Text(text.to_owned()));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn elements_attributes_and_letters() {
        let tree = Node::parse(
            b"<?xml version='1.0'?><w:a x:k='1 &amp; 2'><w:b/>one &lt;&#65;&eacute;<![CDATA[<c>]]></w:a>",
        )
        .unwrap();
        let a = tree.child("a").unwrap();
        assert_eq!(a.attribute("k"), Some("1 & 2"));
        assert_eq!(a.nodes().count(), 1);
        assert_eq!(a.text(), "one <A\u{e9}<c>");
    }

    #[test]
    fn too_deep_and_unfinished_trees() {
        assert!(Node::parse("<a>".repeat(100_000).as_bytes()).is_err());
        assert_eq!(Node::parse(b"<a><b>text").unwrap().text(), "text");
    }
}
