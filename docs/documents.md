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

Two more kinds are only shown:

| Kind | Files | How |
| --- | --- | --- |
| Databases | `sqlite`, `sqlite3`, `db`, and any file that begins like one | every table with its first rows |
| Models | `stl`, `obj`, `gltf`, `glb` | drawn by the processor, without a graphics chip |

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

A window that has the letters from somewhere else gives them to `nc_pages_add`. On macOS they come from PDFKit, and
Vision recognizes those in pictures.

## Pages of PDF files

`documents/src/pages/` makes a new PDF file out of pages of one or several others. Merging, splitting, taking pages
out, turning them and removing a password are the same thing here: a list of pages, each with its file and how it is
turned.

- **Only what the new pages need comes along.** The objects of a PDF point at each other, and the copy follows these
  ways from every page that was taken. Nothing of a page that was left out is in the new file, also not a picture that
  only stood in a common list.
- **Links, chapters, forms and layers stay right.** A link to a page that is not there disappears. If files are
  merged, each becomes a chapter with its own chapters in it. Fields of forms come along with their page.
- **A single file with all its pages keeps everything**, also attached files and the structure for people who cannot
  see the pages.
- **Slightly damaged files are repaired in the memory**: another list of objects, wrong lengths, something before the
  beginning. A file that has lost pages, fonts or pictures is refused, because the new one would hide that.
- **The new file is read again** before anybody gets it.

The library `lopdf` reads the objects. Opening locked files (`open.rs`) and writing (`write.rs`) are our own, because
there the library loses contents or makes files that others cannot read. The password of the owner is not needed if
everybody may read the file, as in other programs; the window says that the new file has none.

On Linux the pictures of the pages come from the PDF module of Qt, on a thread of their own (`pdf_files.cpp`). Without
it the window works, but shows empty sheets with numbers.

## Smaller PDF files

`shrink.rs` makes a file smaller without drawing its pages again. So texts, lines, links, forms and the structure for
people who cannot see the pages stay exactly as they are. What changes:

1. **Pictures get only the dots that their place needs.** `placed.rs` reads the commands of all pages, also in forms,
   patterns, masks and notes, and finds how large each picture stands on the paper. `dots.rs` takes the mean of the dots
   that fall together. A picture that nobody draws, or that is written in a way we do not know, stays as it is.
2. **Photographs become JPEG.** A picture that was exact, such as one of a screen, stays exact, unless JPEG makes it less
   than half as large.
3. **Equal things are kept once**: fonts and pictures that several files brought along when they were merged.
4. **Loose contents are packed**, and the private notes of the program that made the file are left out.

| Size | Dots per inch | Quality of photographs |
| --- | --- | --- |
| Small | 100 | 55 |
| Medium | 150 | 72 |
| Large | 250 | 88 |

A page that is longer than A2 counts as if it were that long, because some programs give every dot of a photograph a
point of paper. Pictures in the four inks of a printer that are JPEG already are not touched, and neither are those with
one bit for each dot, which are small anyway. The new file is read again before anybody gets it, and if it is not
smaller than the old one, the window says so and makes nothing.

## Obsidian

Obsidian keeps a list of its vaults, `obsidian.json`. It is only read. A note is written into the folder of a vault like
any other file, and then Obsidian is asked by its own address, `obsidian://open`, to show it.

## Pictures

`picture_files.cpp` reads and writes them with the plugins of Qt. Which formats there are depends on the plugins of the
computer, so the window offers only those that can be written. Photographs are turned upright, clear parts become white
where a format has none, and the new file keeps the date of the old one. What the camera wrote into the file, such as
the place, may get lost; the old file stays as it is.

The new files are made in the background (`file_work.cpp`), several at once. A name that is taken is never touched.

## Databases

`database.rs` reads the pages of an SQLite file itself. So nothing is locked, written or recovered beside a database that
another program is using. What that program has written lately stands in a second file (`-wal`) and is read too. Views,
virtual tables and the tables that SQLite keeps for itself are left out.

## Models

`model/` reads the triangles and draws them on several threads, a band of the picture on each. While a model is
turned, every dot is drawn once, and a moment after it stands still, the edges become smooth. A million triangles take
about 20 milliseconds. Colors come from the materials, textures do not. A model never reads files outside of its folder.

## Texts on one line

`tidy.rs` gives lines to JSON and XML that a program wrote without them. This changes only what is shown: "Source" and
the editor always have the text of the file. A file that has lines already is shown as it is, and so is one that is
not valid.

## Packages and archives

`core/src/archive/about.rs` reads what a package says about itself, for Debian, RPM, Arch, Android, Python, Java and disc
images, and counts what is inside. It takes at most three seconds for a look; after that the window says that there is more.
