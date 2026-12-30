# Archives

An archive is shown like a folder. The path `/home/me/photos.zip/2026/beach.jpg` means a file in it, and
everything that reads folders understands such a path. The code is in `core/src/archive`; taking files out
and making an archive are operations, in `core/src/ops/transfer/unpack.rs` and `core/src/ops/pack.rs`.

libarchive does the reading and writing. It is a part of macOS and of every Linux distribution, so its
security fixes come with the system. Only the AppImage brings its own copy.

The libarchive of macOS does not know zstd. It would start a program named `zstd`, which almost no Mac has, and
two of these can wait for each other for ever. So on macOS the core packs and unpacks zstd itself, in
`core/src/archive/squeezed.rs`, and libarchive gets what is inside. LZ4 has the same problem and is so rare
that it is left out there.

## What opens

| | Formats |
| --- | --- |
| Read | ZIP, 7z, RAR, TAR with any usual compression, ISO, CAB, DEB, RPM, CPIO, LHA, XAR, CBZ, CBR, and single files such as `notes.txt.gz` |
| Made | ZIP, 7z, TAR, TAR.GZ, TAR.XZ, TAR.ZST |
| Password, reading | ZIP |
| Password, making | ZIP with AES-256 |

The name decides what `Enter` opens like a folder. A document or a program can be an archive too (`.docx`,
`.jar`, `.epub`), but opening it means something else, so it goes to its program. "Open as Folder" looks
into any file.

An archive in an archive is a file like any other. It has to be taken out before it can be opened like a
folder.

## Reading

What is in an archive is read once. The result stays in memory until the file changes or eight other archives
were opened. A ZIP has a table at its end, so that takes a moment. A `.tar.xz` has to be read as a whole; the
window shows how far it is, and leaving the folder stops it.

For the same reason small pictures are shown only for ZIP and CBZ: in the other formats each picture could mean
reading everything before it.

Old ZIP programs wrote names in the character set of the computer without saying which. If names are not
valid UTF-8, the core guesses between the two usual Cyrillic sets and the western one, by which letters come
out.

## Searching

In a folder of an archive a search works as in any other folder. In an ordinary folder it goes past the archives,
unless "In Archives Too" is chosen, because reading them can take long. What it finds in them stands in the list
next to ordinary files, and each command looks at what is chosen: a file in an archive can be opened and
copied, but not renamed.

For a text, an archive is read once from its start to the last file that could fit, whatever its size, and never
into memory as a whole. A line of more than 64 MB is not searched. What needs a password that nobody has given is
counted as unreadable.

## Taking files out

It is a copy, with the same plan, the same questions, the same journal and the same undo as in
[operations.md](operations.md). What is different:

- An archive is read from its start to its end, once. So everything that is wanted first comes into one
  hidden folder at the destination and then gets its place by a renaming. Whoever looks at the
  destination sees only finished files.
- "Extract" makes one folder for the contents, named after the archive. If the archive has just one thing at the
  top, no second folder is put around it.
- After a damaged place the reading starts again and goes past it. What is still good comes out, and the rest
  is listed with its reason.

## Files for other programs

A file from an archive can be dragged into another program or copied and pasted there. Such a program can only
read what is on the disk, so it gets a copy:

- The other program learns at once where the files are going to be. They are unpacked when it asks for them, or
  a moment earlier: when a drag leaves the window, or when a person goes to another program after "Copy" and it
  is not much.
- A place has all files or none. Nobody ever sees a half unpacked one.
- The other program is kept waiting for five seconds at most, and gets nothing for more than 2 GB. Then a short
  message says why, or that the files are ready now.
- These copies are ordinary files that can be changed. They stay until the next start of Native Commander, because
  nobody knows when the other program reads them.

## What comes out is somebody else's work

An archive can be made to do harm. These rules have no switch:

1. Nothing is written outside of the destination. Names that lead out with `..` are refused and listed. A
   path from the top of the disk starts at the destination instead.
2. A link may only lead to something in the same archive. Others are refused and listed. A link that is
   already at the destination is not followed.
3. Files do not get the bits that let a program run with the rights of another person, and others cannot
   write to them.
4. Devices, pipes and sockets are not made.
5. On macOS, what comes out of an archive from the network has the same mark as the archive. The system then
   asks before it starts a program.
6. An archive with more than five million entries is not opened.

## Passwords

A password is tried on the smallest locked file. If it is right, it stays in memory until the program ends or
the archive changes. It is never written to the disk, also not into the journal: a job that goes on after
a restart needs it again.

## Nothing is changed inside

Files cannot be added, renamed or deleted in an archive. libarchive can only write a new one, and a crash
in the middle of that must not cost the old one. The commands say so instead of failing.

To open a file with a program, the program gets a copy that cannot be written to, because no change would
come back. The copies are in `~/.native-commander/taken-out` and are removed when Native Commander ends, or at
the next start if it could not do that.

## Making an archive

The archive has an unfinished name until it is complete and safe on the disk. So nobody ever finds half
an archive. A taken name is not replaced unless a person says so, and then the old file goes to the trash. What
cannot be read is listed, and the rest is packed.

## Known limits

- An archive that was cut into pieces is opened by its first piece.
- libarchive cannot read some rare kinds of RAR and 7z, and no locked ones. The message says so.
