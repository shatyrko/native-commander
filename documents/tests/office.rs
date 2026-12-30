//! Documents in archives, made here from their parts.

use std::io::{Cursor, Write};
use std::path::PathBuf;

use nc_documents::{Document, Limits, Problem, read};
use tempfile::TempDir;
use zip::ZipWriter;
use zip::write::SimpleFileOptions;

const DOT: &[u8] = b"\x89PNG\r\n\x1a\n";

fn packed(parts: &[(&str, &[u8])]) -> Vec<u8> {
    let mut archive = ZipWriter::new(Cursor::new(Vec::new()));
    for (name, bytes) in parts {
        archive
            .start_file(*name, SimpleFileOptions::default())
            .unwrap();
        archive.write_all(bytes).unwrap();
    }
    archive.finish().unwrap().into_inner()
}

struct Place(TempDir);

impl Place {
    fn new() -> Self {
        Self(tempfile::tempdir().unwrap())
    }

    fn file(&self, name: &str, bytes: &[u8]) -> PathBuf {
        let path = self.0.path().join(name);
        std::fs::write(&path, bytes).unwrap();
        path
    }

    fn read(&self, name: &str, parts: &[(&str, &[u8])]) -> Document {
        read(&self.file(name, &packed(parts)), Limits::ALL).unwrap()
    }
}

/// The list of relations that every Office file begins with, or that a part has.
fn relations(all: &[(&str, &str, &str)]) -> Vec<u8> {
    let mut text = "<Relationships>".to_owned();
    for (id, kind, target) in all {
        let mode = if target.contains("://") {
            " TargetMode='External'"
        } else {
            ""
        };
        text +=
            &format!("<Relationship Id='{id}' Type='http://x/{kind}' Target='{target}'{mode}/>");
    }
    (text + "</Relationships>").into_bytes()
}

#[test]
fn word() {
    let main = relations(&[("rId1", "officeDocument", "word/document.xml")]);
    let own = relations(&[
        ("s", "styles", "styles.xml"),
        ("n", "numbering", "numbering.xml"),
        ("f", "footnotes", "footnotes.xml"),
        ("l", "hyperlink", "https://example.org/"),
        ("p", "image", "media/dot.png"),
    ]);
    let styles = r#"<w:styles><w:style w:styleId="berschrift2"><w:name w:val="heading 2"/></w:style>
        <w:style w:styleId="Mine"><w:name w:val="Mine"/><w:basedOn w:val="berschrift2"/></w:style>
        <w:style w:styleId="Strong"><w:name w:val="Strong"/><w:rPr><w:b/></w:rPr></w:style></w:styles>"#;
    let lists = r#"<w:numbering><w:abstractNum w:abstractNumId="7"><w:lvl w:ilvl="0"><w:numFmt w:val="decimal"/></w:lvl>
        <w:lvl w:ilvl="1"><w:numFmt w:val="bullet"/></w:lvl></w:abstractNum>
        <w:num w:numId="1"><w:abstractNumId w:val="7"/></w:num></w:numbering>"#;
    let notes = r#"<w:footnotes><w:footnote w:id="0" w:type="separator"><w:p/></w:footnote>
        <w:footnote w:id="2"><w:p><w:r><w:t>a note</w:t></w:r></w:p></w:footnote></w:footnotes>"#;
    let item = |depth, text| {
        format!(
            "<w:p><w:pPr><w:numPr><w:ilvl w:val='{depth}'/><w:numId w:val='1'/></w:numPr></w:pPr><w:r><w:t>{text}</w:t></w:r></w:p>"
        )
    };
    let text = format!(
        r#"<w:document><w:body>
        <w:p><w:pPr><w:pStyle w:val="Mine"/></w:pPr><w:r><w:t>Head</w:t></w:r></w:p>
        <w:p><w:r><w:t xml:space="preserve">A </w:t></w:r><w:r><w:rPr><w:rStyle w:val="Strong"/></w:rPr><w:t>strong</w:t></w:r>
        <w:r><w:rPr><w:b w:val="0"/></w:rPr><w:t xml:space="preserve"> word</w:t><w:footnoteReference w:id="2"/></w:r>
        <w:del><w:r><w:delText>gone</w:delText></w:r></w:del><w:ins><w:r><w:t>, new</w:t></w:r></w:ins>
        <w:hyperlink r:id="l"><w:r><w:t xml:space="preserve"> link</w:t></w:r></w:hyperlink></w:p>
        {}{}{}{}
        <w:p><w:r><w:drawing><wp:docPr descr="a dot"/><a:blip r:embed="p"/></w:drawing></w:r></w:p>
        <w:tbl><w:tr><w:tc><w:tcPr><w:gridSpan w:val="2"/></w:tcPr><w:p><w:r><w:t>wide</w:t></w:r></w:p></w:tc></w:tr>
        <w:tr><w:tc><w:p><w:r><w:t>a</w:t></w:r></w:p><w:p><w:r><w:t>b</w:t></w:r></w:p></w:tc>
        <w:tc><w:tcPr><w:vMerge/></w:tcPr><w:p><w:r><w:t>no</w:t></w:r></w:p></w:tc></w:tr></w:tbl>
        </w:body></w:document>"#,
        item(0, "one"),
        item(1, "in"),
        item(0, "two"),
        "<w:p/>",
    );
    let document = Place::new().read(
        "a.docx",
        &[
            ("_rels/.rels", &main),
            ("word/_rels/document.xml.rels", &own),
            ("word/document.xml", text.as_bytes()),
            ("word/styles.xml", styles.as_bytes()),
            ("word/numbering.xml", lists.as_bytes()),
            ("word/footnotes.xml", notes.as_bytes()),
            ("word/media/dot.png", DOT),
        ],
    );
    assert_eq!(
        document.markdown,
        "## Head\n\nA **strong** word (1), new [link](https://example.org/)\n\n1. one\n    - in\n2. two\n\n\
         ![a dot](image1.png)\n\n| wide |  |\n| --- | --- |\n| a<br>b |  |\n\n---\n\n1. a note\n"
    );
    assert_eq!(document.pictures[0].bytes, DOT);
}

#[test]
fn excel() {
    let main = relations(&[("rId1", "officeDocument", "/xl/workbook.xml")]);
    let own = relations(&[
        ("s", "sharedStrings", "sharedStrings.xml"),
        ("t", "styles", "styles.xml"),
        ("a", "worksheet", "worksheets/one.xml"),
        ("b", "worksheet", "worksheets/two.xml"),
        ("c", "worksheet", "worksheets/three.xml"),
    ]);
    let book = r#"<workbook><sheets><sheet name="Boats" sheetId="1" r:id="a"/><sheet name="Secret" state="hidden" r:id="c"/>
        <sheet name="Crew" r:id="b"/></sheets></workbook>"#;
    let words = r#"<sst><si><t>Name</t></si><si><r><t xml:space="preserve">Sea </t></r><r><t>gull</t></r><rPh><t>no</t></rPh></si></sst>"#;
    let styles = r#"<styleSheet><numFmts><numFmt numFmtId="170" formatCode="dd/mm/yyyy"/></numFmts>
        <cellXfs><xf numFmtId="0"/><xf numFmtId="170"/><xf numFmtId="9"/></cellXfs></styleSheet>"#;
    let one = r#"<worksheet><sheetData><row r="2"><c r="B2" t="s"><v>0</v></c><c r="C2" t="inlineStr"><is><t>Built</t></is></c><c r="D2"/></row>
        <row r="3"><c r="B3" t="s"><v>1</v></c><c r="C3" s="1"><v>46386</v></c><c r="D3" s="2"><v>0.25</v></c><c r="E3" t="b"><v>1</v></c></row>
        <row r="900000"><c r="A900000" s="1"/></row></sheetData></worksheet>"#;
    let two = r#"<worksheet><sheetData><row><c><v>1.5</v></c><c t="str"><f>A1</f><v>x</v></c></row></sheetData></worksheet>"#;
    let document = Place::new().read(
        "a.xlsx",
        &[
            ("_rels/.rels", &main),
            ("xl/_rels/workbook.xml.rels", &own),
            ("xl/workbook.xml", book.as_bytes()),
            ("xl/sharedStrings.xml", words.as_bytes()),
            ("xl/styles.xml", styles.as_bytes()),
            ("xl/worksheets/one.xml", one.as_bytes()),
            ("xl/worksheets/two.xml", two.as_bytes()),
        ],
    );
    assert_eq!(
        document.markdown,
        "## Boats\n\n| Name | Built |  |  |\n| --- | --- | --- | --- |\n| Sea gull | 2026-12-30 | 25% | TRUE |\n\n\
         ## Crew\n\n| 1.5 | x |\n| --- | --- |\n"
    );
}

#[test]
fn powerpoint() {
    let main = relations(&[("rId1", "officeDocument", "ppt/presentation.xml")]);
    let own = relations(&[
        ("rId5", "slide", "slides/slide2.xml"),
        ("rId6", "slide", "slides/slide1.xml"),
    ]);
    let list = r#"<p:presentation><p:sldIdLst><p:sldId id="256" r:id="rId6"/><p:sldId id="257" r:id="rId5"/></p:sldIdLst></p:presentation>"#;
    let shape = |role: &str, body: &str| {
        format!(
            "<p:sp><p:nvSpPr><p:nvPr><p:ph type='{role}'/></p:nvPr></p:nvSpPr><p:txBody>{body}</p:txBody></p:sp>"
        )
    };
    let words = |level: u8, text: &str| {
        format!("<a:p><a:pPr lvl='{level}'/><a:r><a:rPr b='1'/><a:t>{text}</a:t></a:r></a:p>")
    };
    let slide =
        |shapes: String| format!("<p:sld><p:cSld><p:spTree>{shapes}</p:spTree></p:cSld></p:sld>");
    let first = slide(
        shape(
            "body",
            &(words(0, "one") + &words(1, "in") + &words(0, "two")),
        ) + &shape(
            "title",
            "<a:p><a:r><a:t>Ti</a:t></a:r><a:r><a:t>tle</a:t></a:r></a:p>",
        ) + &shape("sldNum", &words(0, "1")),
    );
    let second = slide(
        "<p:pic><p:nvPicPr><p:cNvPr descr='dot'/></p:nvPicPr><p:blipFill><a:blip r:embed='i'/></p:blipFill></p:pic>"
            .to_owned(),
    );
    let notes = format!(
        "<p:notes><p:cSld><p:spTree>{}</p:spTree></p:cSld></p:notes>",
        shape("body", "<a:p><a:r><a:t>Speak slowly.</a:t></a:r></a:p>")
    );
    let document = Place::new().read(
        "a.pptx",
        &[
            ("_rels/.rels", &main),
            ("ppt/_rels/presentation.xml.rels", &own),
            ("ppt/presentation.xml", list.as_bytes()),
            ("ppt/slides/slide1.xml", first.as_bytes()),
            ("ppt/slides/slide2.xml", second.as_bytes()),
            (
                "ppt/slides/_rels/slide1.xml.rels",
                &relations(&[("n", "notesSlide", "../notes/one.xml")]),
            ),
            (
                "ppt/slides/_rels/slide2.xml.rels",
                &relations(&[("i", "image", "../media/dot.png")]),
            ),
            ("ppt/notes/one.xml", notes.as_bytes()),
            ("ppt/media/dot.png", DOT),
        ],
    );
    assert_eq!(
        document.markdown,
        "## Title\n\n- **one**\n    - **in**\n- **two**\n\n> Speak slowly.\n\n---\n\n## Slide 2\n\n![dot](image1.png)\n"
    );
}

#[test]
fn open_document() {
    let text = r#"<office:document-content><office:automatic-styles>
        <style:style style:name="P1" style:parent-style-name="Quotations"/>
        <style:style style:name="T1"><style:text-properties fo:font-weight="bold"/></style:style>
        <text:list-style style:name="L1"><text:list-level-style-number style:num-format="1"/><text:list-level-style-bullet/></text:list-style>
        </office:automatic-styles><office:body><office:text><text:tracked-changes><text:p>gone</text:p></text:tracked-changes>
        <text:h text:outline-level="2">Head</text:h>
        <text:p>a<text:s text:c="2"/>b <text:span text:style-name="T1">bold</text:span><text:note><text:note-body><text:p>a note</text:p></text:note-body></text:note><office:annotation><text:p>no</text:p></office:annotation></text:p>
        <text:list text:style-name="L1"><text:list-item><text:p>one</text:p><text:list><text:list-item><text:p>in</text:p></text:list-item></text:list></text:list-item><text:list-item><text:p>two</text:p></text:list-item></text:list>
        <text:p text:style-name="P1">said</text:p>
        <text:p><draw:frame><draw:image xlink:href="Pictures/dot.png"/><svg:desc>a dot</svg:desc></draw:frame></text:p>
        <table:table><table:table-row><table:table-cell table:number-columns-repeated="2"><text:p>x</text:p></table:table-cell><table:table-cell table:number-columns-repeated="16000"/></table:table-row>
        <table:table-row table:number-rows-repeated="1000000"><table:table-cell/></table:table-row></table:table>
        </office:text></office:body></office:document-content>"#;
    let styles = r#"<office:document-styles><style:style style:name="Quotations" style:display-name="Quotations"/></office:document-styles>"#;
    let place = Place::new();
    let document = place.read(
        "a.odt",
        &[
            ("content.xml", text.as_bytes()),
            ("styles.xml", styles.as_bytes()),
            ("Pictures/dot.png", DOT),
        ],
    );
    assert_eq!(
        document.markdown,
        "## Head\n\na  b **bold** (1)\n\n1. one\n    - in\n2. two\n\n> said\n\n![a dot](image1.png)\n\n\
         | x | x |\n| --- | --- |\n\n---\n\n1. a note\n"
    );
    let locked = "<manifest><file-entry><encryption-data/></file-entry></manifest>";
    let locked = packed(&[
        ("META-INF/manifest.xml", locked.as_bytes()),
        ("content.xml", b"\x01"),
    ]);
    assert!(matches!(
        read(&place.file("b.odt", &locked), Limits::ALL),
        Err(Problem::Locked)
    ));
}

#[test]
fn books() {
    let container =
        r#"<container><rootfiles><rootfile full-path="OPS/book.opf"/></rootfiles></container>"#;
    let list = r#"<package><metadata><dc:title>The Sea</dc:title><dc:creator>A. Writer</dc:creator></metadata><manifest>
        <item id="b" href="two.xhtml"/><item id="a" href="text/one%201.xhtml"/><item id="i" href="dot.png"/></manifest>
        <spine><itemref idref="a"/><itemref idref="b"/></spine></package>"#;
    let one = r#"<html><head><title>x</title></head><body><h2>One</h2><p>See <a href="../two.xhtml">two</a> and <a href="https://example.org">that</a>.</p><img src="../dot.png" alt="dot"/></body></html>"#;
    let two = "<html><body><p>Two</p><img src='../dot.png'/><img src='dot.png'/></body></html>";
    let parts: [(&str, &[u8]); 5] = [
        ("META-INF/container.xml", container.as_bytes()),
        ("OPS/book.opf", list.as_bytes()),
        ("OPS/text/one 1.xhtml", one.as_bytes()),
        ("OPS/two.xhtml", two.as_bytes()),
        ("OPS/dot.png", DOT),
    ];
    let place = Place::new();
    let document = place.read("a.epub", &parts);
    assert_eq!(
        document.markdown,
        "# The Sea\n\nA. Writer\n\n## One\n\nSee two and [that](https://example.org).\n\n![dot](image1.png)\n\n\
         Two\n\n![](image1.png)\n"
    );
    assert_eq!(document.pictures.len(), 1);
    let hidden = r#"<encryption><CipherReference URI="OPS/two.xhtml"/></encryption>"#;
    let mut parts = parts.to_vec();
    parts.push(("META-INF/encryption.xml", hidden.as_bytes()));
    assert!(matches!(
        read(&place.file("b.epub", &packed(&parts)), Limits::ALL),
        Err(Problem::Locked)
    ));
}

#[test]
fn files_that_are_something_else() {
    let place = Place::new();
    for name in [
        "a.docx", "a.xlsx", "a.pptx", "a.odt", "a.epub", "a.fodt", "a.rtf", "a.ipynb",
    ] {
        assert!(matches!(
            read(&place.file(name, b"something else"), Limits::ALL),
            Err(Problem::Broken)
        ));
        assert!(
            read(&place.file(name, b""), Limits::ALL)
                .unwrap()
                .markdown
                .is_empty()
        );
        if name.ends_with('x') {
            assert!(read(&place.file(name, &packed(&[("a", b"b")])), Limits::ALL).is_err());
        }
    }
    assert!(matches!(
        read(&place.file("a.exe", b"x"), Limits::ALL),
        Err(Problem::Unknown)
    ));
    assert!(matches!(
        read(&place.0.path().join("gone.docx"), Limits::ALL),
        Err(Problem::System(_))
    ));
}

#[test]
fn long_documents_are_cut_between_two_blocks() {
    let place = Place::new();
    let page = "<p>word word</p>".repeat(1000);
    let limits = Limits {
        text: 100,
        ..Limits::ALL
    };
    let document = read(&place.file("a.html", page.as_bytes()), limits).unwrap();
    assert!(document.markdown.len() < 120);
    assert!(document.markdown.ends_with("word word\n\n\u{2026}\n"));
}
