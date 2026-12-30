# Native Commander

A file manager for macOS and Linux with a native window on each system.

The first version is nearly done on both systems and has not been released yet.

## What it does

- **One to four panes**, side by side or below each other, with tabs, a path that can be typed, and Places with
  the disks. An arrangement that works can be saved as a workspace.
- **Every pane as a list, a grid or columns**, with a preview and an inspector beside them.
- **Folders open in their place** in the list, below their own row.
- **Everything has a key**: `F5` copies, `F6` moves, `F7` makes a folder, `Tab` goes to the other pane.
  `Ctrl+Shift+P` finds every command, `F1` lists all keys and changes them. On Linux the first start asks which keys
  you know: those of Total Commander, or those of GNOME Files and Dolphin.
- **Copying shows its plan first**: where to, how much, how much room is left. Names that are taken are
  asked about all at once and before the start. `F5` again starts.
- **The progress is honest**: it counts what has reached the disk. Jobs can be paused, wait for a busy disk,
  and try again only what did not work.
- **Archives open like folders**: ZIP, 7z, RAR, TAR and many others. `F5` copies out of them, a drag also takes
  files to other programs, `Alt+F9` extracts, `Alt+F5` makes a new one, also with a password.
- **Search** by name and by what is in the files, also with patterns and inside archives. The hits are a list
  like any other. `Ctrl+Alt+F` shows the files of all folders below as one list.
- **Paste makes a file** when a text or a picture is on the clipboard.
- **A terminal below the panes** that goes to the folder of the pane, and the pane to the one of the terminal.
  `Ctrl+Click` on a name shows the file in the pane, and on an address opens it. On macOS it is `Cmd+Click`.
- **A Drop Zone** beside the panes takes files along from folder to folder: `Ctrl+D` puts them in, on macOS
  `Ctrl+Cmd+A`, and they are copied or moved from there all at once. While files are dragged, a small area at the
  edge takes them too.
- **Copies can be checked** by reading them back from the disk. When files move to another disk, that
  happens before the originals go. A copy can also leave out names such as `node_modules`.
- **A disk or network folder that goes away** does not end a job. It waits, and goes on when the disk is back.
  Large files continue where they stopped.
- **Disks are ejected with `Ctrl+E`**, on macOS `Cmd+E`, or their button in Places. If one is still in use, the
  window says by which program, and ejects it as soon as nobody uses it any more.
- **Servers** are connected with `Ctrl+K` by an address such as `me@attic:/films`: SFTP, Windows shares, WebDAV and
  FTP. After that they are folders like all others, and Places keeps them. The passwords stay in the keyring of
  the system. This is only on Linux so far.
- **Two folders are compared** with everything in them: `Ctrl+Shift+F2` shows what is new, older or missing on each
  side, by size and date or by contents, and copies what you want of it, one way or both. A mirror makes one side
  the same as the other. This is only on Linux so far.
- **Permissions** of one file or of many at once, also of everything in a folder: with a click, or as a number
  such as `640`.
- **Checksums** tell whether a download is complete: the sum that you have copied from the page is compared at once, and
  so is a list such as `SHA256SUMS` in the same folder. For several files the window says which ones are the same. This
  is only on Linux so far.
- **Undo** for copying, moving, renaming, permissions and the trash. The history undoes any step, also after days.
- **A look into files** with the space bar: Quick Look on macOS, and on Linux pictures, text, code, Markdown and
  PDF.
- **Many more files say what they are** without a program for them: tables of SQLite databases, packages of Linux
  distributions, archives and disc images, fonts, and models in 3D that can be turned. Films and music play, a log opens at
  its end, and JSON or XML that is all on one line gets lines. This is only on Linux so far.
- **Texts are changed where they are shown**: `E` in Quick View, or `Shift+F3`. Markdown looks like the finished page
  while you write, and only the line with the cursor shows its signs. The ends of the lines, the permissions and
  everything else about the file stay as they are. This is only on Linux so far.
- **Documents of other programs are shown at once**: Word, Excel, PowerPoint, OpenDocument, books, RTF, web pages,
  notebooks and CSV, without starting an office. Tables look like in a spreadsheet, and cells can be copied.
  This is only on Linux so far.
- **Any of them becomes Markdown**, also a PDF, a scan or a picture with letters in it: with pictures, tables and
  headings, as a file beside it, as a text to paste, or as a note in Obsidian. Nothing leaves your computer. This is
  only on Linux so far.
- **Share** puts a file on the clipboard as a picture, a text, a file or a path with one key, and gives it to
  Telegram, the mail program and other messengers. Folders are packed on the way. **Open With** finds any program by a
  few letters; `Shift+Enter` makes it the one for such files. On macOS both are those of the system.
- **Pictures become WebP, AVIF, PNG, JPEG, TIFF, BMP or ICO**, many at once and smaller if you want. The window shows
  the new names and the size of the first one before anything happens. This is only on Linux so far.
- **Pages of PDF files** are merged, split, moved, turned and left out in one window that shows them all. A file with
  a password asks for it, and the new one has none. The old files are never changed. This is only on Linux so far.
- **PDF files get smaller** for mail or for reading. Every size is made at once and shown with a piece of the largest
  picture, now and then. Letters stay sharp, and links and forms stay. This is only on Linux so far.
- **A folder describes itself** with the same key, on macOS in the preview: how much is in it, what fills it, its
  largest and latest files, and its README. A click goes there. `Ctrl+Alt+S`, or `Shift+Cmd+S` on macOS, fills in
  the sizes of folders.
- **Go to a folder by two or three letters** with `Ctrl+P`, or `Cmd+P` on macOS.
- Nine themes, light and dark, and a toolbar that can be put together from all commands. The Mac version looks
  like macOS, unless you choose a theme.

Settings, tabs and the journal of the operations are in `~/.native-commander`.

## How the parts connect

```
   Linux: Qt 6 Widgets (C++)            macOS: AppKit (Swift)
   linux/                               macos/
              \                          /
               \                        /
             C interface: ffi/include/native_commander.h
                          |
             core/   the core (Rust): folders, sorting, marks, copying, the trash, undo,
                    archives, terminals
             documents/   documents of other programs as Markdown (Rust)
                          |
             bench/  nc-bench: test folder and measurements
```

The windows hold no list of files. They ask the core for each row they draw.
[docs/architecture.md](docs/architecture.md) explains the rules of the interface,
[docs/operations.md](docs/operations.md) how files are copied, moved and thrown away,
[docs/archives.md](docs/archives.md) what may come out of an archive,
[docs/terminal.md](docs/terminal.md) what a terminal may do,
[docs/servers.md](docs/servers.md) how servers become folders, and
[docs/documents.md](docs/documents.md) how documents are read.

## macOS

Needs macOS 14 or newer on Apple silicon or Intel, the Xcode command line tools with Swift 6, and Rust
1.85 or newer. The scripts say what is missing and never install anything.

```
macos/test.sh                 # build, make 100,000 test files, measure, print the results, clean up
macos/run.sh [folder]         # build and open the window
macos/build.sh --universal    # one app for Apple silicon and Intel, in macos/build/
```

The first two build only for the processor of your Mac, which is faster. The universal app needs Rust for
both processors; `build.sh` names the command that adds the missing one.

`macos/test.sh` prints one block to copy and also saves it in `results/`. A window opens for about ten
seconds; leave it alone in that time. The app is signed for your own Mac only, so macOS asks again for
access to folders like Documents after every build.

## Linux

Needs Qt 6.8, GLib, libarchive, CMake, Ninja, a C++20 compiler and Rust 1.85 or newer. Debian 13 has all
of them. With the PDF module of Qt, Quick View and the window for PDF pages also show what is on them, and with
Qt Multimedia it plays films and music; the AppImage has no player. Servers are connected by the GVfs of the
system, which most desktops bring along; the window names the package if something is missing. To turn PDF files
into texts it uses `pdftohtml` of Poppler, and to recognize letters Tesseract, both only if they are installed.

```
linux/test.sh                                      # build, test, measure, print the results, clean up
linux/build/native-commander [left [right]]        # open the window after that
QT_QPA_PLATFORM=offscreen linux/test.sh            # without opening a window
```

On Arch, `cd linux/packaging/arch && makepkg -si` builds and installs a package from the main
branch. The program is then in the menu, and in the terminal as `native-commander` or `ncmd`.

For systems with an older Qt there is an AppImage that brings its own. It is built in a container:

```
docker run --rm -v "$PWD:/src" ubuntu:22.04 /src/linux/packaging/build-appimage.sh
```

## Measuring

`cargo run --release -p nc-bench -- --help` lists the options of the core benchmark. Both apps have
`--bench FOLDER`, `--json` and `--screenshot FILE`. A measurement without a real screen
(`offscreen`, a build server) shows the cost of the work, not how smooth it looks.

## Licence

No licence chosen yet, all rights reserved.
