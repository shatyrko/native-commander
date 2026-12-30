# Documents

`documents/` reads files of other programs and writes them as Markdown. The windows use it to show a document
without its program, to turn it into a Markdown file, and to copy its text.

| Kind | Files | How |
| --- | --- | --- |
| Texts | `docx`, `odt`, `rtf`, `html`, `epub`, `ipynb` | headings, bold and italic, links, lists, tables, quotes, code, pictures |
| Tables | `xlsx`, `ods`, `csv`, `tsv` | every sheet is a table; dates and numbers as the program shows them |
| Slides | `pptx`, `odp` | every slide with its title, its texts, tables, pictures and notes |
| Printed pages | `pdf` | the letters and their places come from another program, the rest is put together here |
| Pictures of letters | scans in a `pdf`, `png`, `jpg`, `tiff` and others | the letters are recognized by another program |

## Rules

- **Nothing in a document is run or fetched.** Macros, scripts and fields stay where they are, and pictures from the
  network become links.
- **A document is not trusted.** Its size, the depth of its tree, and how much is unpacked from it are limited. A
  damaged one gives an error, not a crash.
- **Reading never changes the document**, and saving never replaces a file: a name that is taken gets a number.
- **A look is short.** For the preview only the beginning of a long document is read. Whoever saves it gets all of it.

## Printed pages

A PDF knows where letters stand, but not what they are. `layout.rs` puts them together again:

1. Letters on the same height are a line. A wide gap that goes through many lines separates two columns.
2. The size that most letters have is the usual text. Larger or bold lines on their own are headings.
3. Lines that begin with a sign or a number are lists, and how far to the right they begin says how deep.
4. Pieces that stand below each other in several lines are a table.
5. What stands at the edge of many pages, such as a page number, belongs to the paper and is left out.

On Linux `pdftohtml` of Poppler gives the letters. If there are none, the pages are scans: `pdftoppm` draws
them, and Tesseract recognizes the letters. The window asks for the languages first. All of them are programs that run
beside this one, so that a broken file can only stop them, and they are stopped when the person does not want to wait.

A window that has the letters from somewhere else gives them to `nc_pages_add`.

## Obsidian

Obsidian keeps a list of its vaults, `obsidian.json`. It is only read. A note is written into the folder of a vault like
any other file, and then Obsidian is asked by its own address, `obsidian://open`, to show it.

## Pictures

`picture_files.cpp` reads and writes them with the plugins of Qt. Which formats there are depends on the plugins of the
computer, so the window offers only those that can be written. Photographs are turned upright, clear parts become white
where a format has none, and the new file keeps the date of the old one. What the camera wrote into the file, such as
the place, may get lost; the old file stays as it is.

The new files are made in the background (`file_work.cpp`), several at once. A name that is taken is never touched.
