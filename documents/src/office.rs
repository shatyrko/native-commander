//! What Word, Excel and PowerPoint have in common.

use crate::page::Style;
use crate::tree::Node;

/// Whether a switch such as `<w:b/>` is on. It can also say `w:val="0"`.
pub(crate) fn is_on(node: &Node) -> bool {
    !matches!(node.attribute("val"), Some("0" | "false" | "none" | "off"))
}

/// The look of the letters by the `rPr` of Word. What is not said there stays as it was.
pub(crate) fn styled(style: &mut Style, properties: &Node) {
    for node in properties.nodes() {
        match node.name.as_str() {
            "b" => style.bold = is_on(node),
            "i" => style.italic = is_on(node),
            "strike" | "dstrike" => style.struck = is_on(node),
            "rFonts" => {
                if let Some(font) = node.attribute("ascii").or_else(|| node.attribute("hAnsi")) {
                    style.code = is_for_code(font);
                }
            }
            _ => {}
        }
    }
}

/// Whether all letters of the font are equally wide, by its name.
pub(crate) fn is_for_code(font: &str) -> bool {
    let font = font.to_ascii_lowercase();
    [
        "courier",
        "consolas",
        "mono",
        "menlo",
        "monaco",
        "lucida console",
        "source code",
        "fira code",
        "cascadia",
    ]
    .iter()
    .any(|name| font.contains(name))
}

/// In files with parts for old and new programs, only the part for the new ones counts.
pub(crate) fn is_for_old_programs(node: &Node) -> bool {
    node.name == "Fallback"
}
