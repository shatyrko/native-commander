# Architecture

## Parts

| Folder | What | Language |
| --- | --- | --- |
| `core/` | Folders, archives, sorting, marks, copying, the trash, undo, terminals. Knows nothing about windows or C. | Rust |
| `documents/` | Reads documents of other programs as Markdown. Does not need the core. | Rust |
| `ffi/` | The C interface of both, a static library and four headers. | Rust, C |
| `linux/` | The Linux window. | C++, Qt 6 Widgets |
| `macos/` | The macOS window. | Swift, AppKit |
| `bench/` | `nc-bench`: makes a test folder and measures the core. | Rust |

Whatever both systems need belongs in the core. Whatever a person sees or touches belongs in the window,
so that it can follow the habits of its system.

## The listing

A listing is one folder as it was when it was read, plus the order and the filter in which it is shown.

- Entries are stored once, in name order, folders first. The place in this order is the **id** of an
  entry. It never changes while the listing lives.
- A **row** is what is shown now. Every sort and every filter changes the rows.
- A window keeps its cursor as an id and asks for the new row after a change. The marks are in the core.
- A folder can be **opened in its place**. Its entries then follow its own row, one step deeper.
- After a change on the disk the folder is read again, and the new listing **takes over** the marks and the
  opened folders of the old one by name.

Because an id is also the rank by name, all other orders sort plain numbers and use the id for equal
values. So equal rows always come in name order, in both directions.

Names are compared and searched in a folded form: small letters, and accents always stored the same
way, because `é` can be one character or two. Numbers count by their value: `file2` comes before
`file10`. The order does not depend on the language of the system. Letters that some Cyrillic alphabets add,
such as `і` or `ґ`, stand where their readers look for them, not behind `я`.

Linux file names are bytes and need not be valid text. Each row has the exact bytes for file operations
and a readable form for people. The path of the folder itself comes from the command line as text, so a
folder whose own name is not valid text cannot be opened yet.

An archive is listed like a folder; see [archives.md](archives.md).

## The C interface

`ffi/include/native_commander.h` is the contract. Next to it are `native_commander_ops.h` for everything that
changes files, `native_commander_terminal.h` for terminals ([terminal.md](terminal.md)), and
`native_commander_documents.h` for documents ([documents.md](documents.md)). In short:

- **Ownership.** `nc_listing_open` gives a listing, `nc_listing_free` ends it. Texts in a row belong to
  the listing and stay valid until it is freed, also after a sort or a filter. A window copies the
  texts it draws.
- **Bad input.** Null pointers, rows past the end and unknown numbers do nothing and return an empty
  result. Only a freed listing and a wrong length cannot be recognised.
- **Panics.** No Rust panic crosses the border. The call returns an empty result or
  `NC_ERROR_INTERNAL`.
- **Layout.** The header and the Rust code check the same sizes and offsets while they are compiled.

### Why the window asks for rows instead of getting a list

A list of 100,000 rows would have to be copied and turned into the strings of Qt or Swift after every
sort and every letter in the filter. A window shows about 30 rows, so it asks for those. Asking for one
row takes well below a microsecond, and a sort sends nothing across the border at all.

## The Linux window

- **The list draws itself** (`FileList`) and asks the core only for the rows that can be seen. A table of Qt
  took six times as long for each frame of scrolling.
- **One list of commands** (`Commands`). The menus, the buttons, the palette and the page of the keys all come
  from it, so nothing can be reached in only one way.
- **Counting folders.** `NcDigest` walks through a folder on several threads and can be asked at any time what it
  knows by now. It stays on one disk, does not follow links, and counts a file with several names once. Whoever
  looks away frees it, and it stops without anybody waiting for the disk. Folders that come over a network are
  counted only if the person asks for that.
- **Windows inside of the window.** Questions, Quick View and the palette are drawn over the panes and take
  the keys until they are closed.
- **Changing a text** (`TextEditor`) happens in place of the view that shows it. The core reads and writes the file
  in the background: it keeps the ends of lines, permissions, attributes and links, writes a new file beside the old
  one and changes their names, and says if somebody else was faster. A text that would not come back the same
  from the field cannot be changed at all. `MarkdownStyler` only makes the signs of Markdown tiny; the text in the
  field is always the text of the file. A preview with something unsaved stays, wherever the cursor goes.
- **The list holds still** while a menu is open, files are dragged or a name is changed. Changes of the
  folder wait until then.
- **Operations** (`Operations`) sends commands to the engine of the core and asks it for a picture of all jobs a
  few times a second while something is going on. No thread of the engine calls the window.
- **Other programs** are found with GIO (`apps.cpp`), which reads the entries of the menu. `share.cpp` knows how the
  usual messengers and mail programs take files: some have an argument for it, all others only take what is pasted.
  Both stand behind `AppSystem`, so that no test starts a program.
- **Films and music** (`MediaView`) are played by Qt Multimedia if it was there when the program was built. The player is made
  when the first film is shown, and it lets go of the file when something else is. In the preview beside the panes
  nothing plays by itself.
- **Typing in a menu** also brings the entries of the menus in it, so rare commands can be in groups.

## The macOS window

- **What macOS has is used**: the menu bar, Quick Look, sharing, tags, the trash, "Open With", services, and the
  window for permissions. Only the list, the tabs and the job bar are made here.
- **AppKit for the window, SwiftUI for forms.** The list, the panes and the toolbar are AppKit. The settings,
  the plan of a copy and the list of jobs are SwiftUI, which gives them the look of the system.
- **One list of commands** here too (`Commands`). The menu bar, the toolbar, the menus of the right mouse
  button and the page of the keys come from it. Commands that text fields know as well, such as Copy and
  Undo, go to whoever has the keys.
- **The selection of the list is the marks of the core.** The table tells the core what is selected, so sorting,
  filtering and reading the folder again keep it.
- **The list follows the disk** with FSEvents (`FolderWatcher`), and holds still like the one on Linux.
- **Quick Look shows pages of this program too** (`LookPage`). For Markdown, program texts, logs, books, databases
  and packages it gets a small HTML file instead of the file itself, in the preview and with the space bar. Nothing in
  such a page is run or fetched. What macOS shows well stays with macOS.
- **One text, two homes** (`TextEditor`). A text is changed in the preview if that is open, and otherwise in a window
  of its own. If the preview goes away while something is not saved, the text moves into a window. The menu bar has the
  same keys for files, so a text takes its own ones first.

The tests in `macos/Tests` open real windows with real folders, press keys and look at the disk. `macos/run-tests.py`
runs them after `macos/build.sh`. A test that stands still or crashes does not keep the others from running. They
need the whole Xcode, because the command line tools have no XCTest.

## Apple silicon and Intel

The macOS version runs on both. The code has no part that is written for one processor, so there is one
app to give to people, not two: `macos/build.sh --universal` builds the core and the window for each
processor and joins the halves with `lipo`. A Mac runs only its own half, so the app is as fast as one
built for that processor alone; it is only larger. For daily work the scripts build one half.

`x86_64-apple-darwin` is no longer in the first support tier of Rust. It is still built and offered for
download, but not tested with every change. So the tests also run on an Intel Mac.

## Threads

- Reading a folder can take long, on a network folder even minutes. It runs on a background thread.
- The finished listing moves to the thread of the window. From then on only that thread uses it.
- Sorting and filtering run on the thread of the window. They take a few milliseconds for 100,000
  files. If they ever become slow, they can move to the background too.
- An answer that arrives after another folder was opened is thrown away.
- Inside the core several threads ask for sizes and dates. `nc-bench` measures how many are useful. On macOS
  the core asks one question for many files at once instead (`getattrlistbulk`), and goes back to the threads
  if a file system does not answer it.

Two threads may read a listing at the same time. While one changes or frees it, nobody else may use it.
The core does not lock; the windows keep this rule.

## The list on macOS

- **A row is one view that draws itself** (`FileRowView`). The usual way, a view for every cell with a
  text field and an image inside, took five times as long for each frame of fast scrolling: AppKit
  spent the time on making, placing and removing about ten views for each row, not on drawing.
- **Sorting and filtering keep the views of the rows** and only change what they show.
- **There are no constraints in the window**, and AppKit does not work out the order of the Tab key by
  itself. Both cost time for each row that scrolls into view.
- **Icons are fetched in the background.** The first question to the icon service of macOS can block
  for minutes on a Mac that has just started. The title bar shows the icon of the folder, so it gets
  its folder only after that service has answered once.
- **VoiceOver** hears a row as one text. Single cells are not announced yet.

## What to look at next

- **Links into a dead network folder** can hold up reading, because the core looks where a link leads.
- **Stopping.** A read that has started cannot be stopped, only ignored.
