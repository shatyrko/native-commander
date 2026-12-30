# File operations

Copying, moving, renaming, deleting, creating and undoing live in `core/src/ops`, without any window. A
program has one engine. Commands go in, snapshots come out: a window never waits for the disk.

What must not happen, in this order: losing a file, changing one that nobody asked about, telling a
person something that is not true. Speed comes after that.

## Rules

1. An unfinished file never has the real name. A copy is written next to its place under a name that
   starts with `.native-commander-part-` and gets the real name when it is complete.
2. Nothing is overwritten by surprise. Giving a name fails if the name is taken, and then a person is
   asked while everything else goes on.
3. What is replaced goes to the trash, and only when the new one is complete. If the disk has no trash,
   the plan says so before the start, and a person has to agree to lose it.
4. A move to another disk removes a source only after the disk has confirmed the copy, and only if the
   source has not changed since. A source folder is removed only if it is empty.
5. Links are copied as links. Nothing follows a link while it copies, moves or deletes what is in a
   folder.
6. One failure does not stop the others. Each is listed with its path and its reason, and can be tried
   again.
7. A name is a list of bytes and need not be valid text.

## Copying and moving

**The plan.** Before the start, the engine counts the files, compares them with the destination and
lists everything that needs a decision: taken names, too little space, names or sizes that the
destination cannot store, a folder that would be copied into itself. Another destination or name does
not count the sources again.

| At the destination | Without an answer |
| --- | --- |
| A file of the same size and time | Skipped, because it is taken for the same file |
| A folder with the same name | The contents go into it |
| Any other file, or a file against a folder | A question. The job does the rest and then waits |

The answers are skip, replace, keep both (`photo (2).jpg`), and for folders merge or replace whole.
Comparing the contents of files that seem to be the same is a command of its own, because it reads both.

**The copy.** If the file system can share blocks, a copy takes no time and no space. Otherwise the
system copies, or the program reads and writes. Holes stay holes. Permissions, times, extended
attributes and access lists are copied; the owner only where the system allows it. What could not be
copied of these is a note, not a failure.

**Checking.** Copies can be read back and compared with their originals byte by byte: never, when files
move to another disk (the usual choice), or always. The program first tells the system to forget what it
has in memory, so that the answer comes from the disk. If a copy is wrong, it is removed, the original
stays, and the job lists it as a failure. Copies that share their blocks with the original are not read,
and neither is what comes out of an archive, which has checksums of its own.

**Leaving out.** A copy can leave out files and folders by their names, for example `node_modules; *.tmp`.
This counts only for what is inside the chosen folders, never for what was chosen itself. A move cannot
leave anything out, because then it would not be clear what happens to the rest.

**A destination that does not exist** is made when the job starts. Undoing the job removes it again.

**The progress** counts what the disk has taken, not what waits in memory. So the bar does not run to
the end and then stand still. On Linux that is asked for each part of a file.

**The move** within a file system is a renaming. Between two it is a copy, and then the sources are
removed in groups, each after the disk has confirmed the copies.

**Archives.** Files that come out of one are copied by the same rules, see [archives.md](archives.md).

## Comparing two folders

Both folders are read at the same time, with everything in them, and nothing is changed. Two files with the same
size and the same time count as the same; if somebody wants that, the contents of files of the same size decide
instead. On a disk that keeps times only to two seconds, two seconds make no difference. A folder that is only on
one side is one line, with everything in it.

What to do about the differences starts as a proposal and can be changed line by line:

- **One way** copies what is new or newer on one side. Nothing is replaced that is newer or that nobody can judge,
  and nothing is deleted.
- **Both ways** does the same in both directions.
- **A mirror** makes one side the same as the other. It also replaces newer files and moves what exists only
  there to the trash. The window says how many newer files that are.

The copying is a plan and a job like any other, with the same rules, one step to undo, and the trash for what is
replaced. The files that were compared are what may be replaced: if something else is there by now, or somebody
has changed the file, that is a question.

- A folder that could not be read is never taken for an empty one. Nothing can be done about it.
- What was left out, such as `node_modules`, stays on both sides. A folder that contains something of that kind is
  not deleted by a mirror, because nobody has seen everything in it. A person can still ask for that.
- The two folders must not be the same or in each other. Folders in archives cannot be compared.

## Checksums

`core/src/checksums.rs` counts MD5, SHA-1, SHA-256 and SHA-512 of a file in one pass: one thread reads, and each way of
counting has a thread of its own.

It also reads and writes lists of checksums, as `sha256sum` and its brothers write them, and reads the kind that BSD and
macOS write. A sum alone, without a name, belongs to the file that is called like the list: `film.mkv.md5`. A text that
somebody has copied from a page may have the name of the way in front, spaces or colons between the digits, or be in
Base 64 like `sha256-…`. If two different sums are in it, none is taken.

A list that lies beside a file is read without being asked for. If the two do not agree, the window says so. MD5 and
SHA-1 can be forged, and the window says that too.

## The trash

Linux: the [specification of freedesktop.org](https://specifications.freedesktop.org/trash-spec/latest/)
with the trash of the person and the ones at the top of other disks. If there is no usable trash, the
job says so. It never deletes instead. The optional file `directorysizes` is not written.

macOS: the system moves things to its trash itself, so that "Put Back" works in the Finder. It takes a path,
chooses the name in the trash and tells it only afterwards. So the journal gets the likely name first and
the right one then. If the program dies in between, the recovery finds the file in the trash by its
number. What is replaced goes there in two steps, so its name is free for a moment. A disk without a
trash, for example most network folders, is recognised before the start.

## Permissions

A change says which permissions to give and which to take. Everything else stays as it is, so one change fits
many files that are not alike. An exact number such as `640` is the same with everything else taken.

- If it is also for what is **in the folders**, files in there keep what makes them programs or not, and their
  special bits. Whoever opens a folder for others does not mean to make programs out of texts.
- Folders that the change locks come after everything in them, and folders that it opens come before.
- Links are left alone, and so is what they lead to. They have no permissions of their own.
- What is on another disk that is attached inside a folder is left alone.
- The engine looks at the result. If the file system has no permissions and says nothing about it, that is a
  failure and not a success.

## Undo and redo

| Done | Undone by |
| --- | --- |
| Copied, extracted, packed | Moving the copies to the trash, if nobody has changed them |
| Moved, renamed | Moving back |
| Replaced | Moving back or to the trash as above, then bringing the old one back |
| Moved to the trash | Bringing it back |
| Created | Removing it, if it is still empty |
| Permissions changed | Giving back the old ones, if they are still as they were set |

Undoing follows the same rules: it never overwrites, and it leaves alone what was changed in the
meantime. It lists what it could not undo and why. Redo is undoing the undo. Deleting for good, and
replacing without a trash, cannot be undone.

**The history** lists every job of the past with its time, its folders and what can still be done about it.
Any step can be undone or repeated, whatever was done after it. If a later step is in the way, for example
because it gave the file another name, nothing happens to that file, and the step can be tried again once
the later one is undone. Until then it does not hold up the ordinary undo.

The history survives a restart of the program. It has the last 500 jobs, or fewer if they need more than
64 MiB. A single job that writes more than 128 MiB into its journal cannot be undone.

## The journal and crashes

Each job has a journal in the state folder. It writes every change down **before** making it, with the
number of the file (inode). After a crash one look at the disk shows whether the last change happened.

When the program starts again, the job is listed as interrupted. There are two ways on:

- **Resume** brings order into the last changes, then does what is left with the answers that were given.
- **Clean up** removes the unfinished files and leaves the rest as it is. What was done can be undone.

If the program is killed, at any moment:

- Every file still exists: at its old place, at its new place, or in the trash. Only what was to be
  deleted for good may be gone already.
- No file with a real name is half written.
- Going on leads to the same result as without the crash, and the job can then be undone.

The tests kill a process before each single change that it makes to the disk, let it go on, and compare.
They also do that a second time while it goes on.

After a **power cut** the same rules hold for moves, because sources only go after the disk has confirmed
their copies. The end of a journal may be missing then, and a copy that had just been finished may be
damaged on some file systems. If a large job is resumed, it checks the copies that were not confirmed.
This is built but was never tested with a real power cut.

## Disks that go away

A stick is pulled out, the network ends, a server restarts. Then a job stops where it is, says which disk is
missing, and looks every two seconds whether that is back. It goes on by itself, with the answers that were
given, and comes to the same end as without the interruption.

- It has to be the same disk. Each file system has a number of its own, and a network folder its address.
  Another stick with the same name is left alone.
- Nothing is reported as failed because its disk is missing. A folder that somebody deleted is still a
  failure. So is a job that finds no disk when it starts.
- An error does not prove that nothing happened: a server may have done its work and only the answer was
  lost. Such a step stays in the journal, and a look at the disk decides later.
- If only the connection breaks for a moment, the file that was being copied is tried again, up to three
  times.
- Other jobs do not wait for it. The program can be closed: the job is listed as interrupted then.
- Undo, redo, the trash, deleting and renaming wait in the same way. Only the making of an archive fails,
  because the end of an archive is written last and half of one is worth nothing.
- **Stop** ends the job without the disk. Nobody can remove the unfinished file there, so a note says in which
  folder it may be. What was done can be undone when the disk is back.

**Large files go on where they were**, also after a crash. After every 256 MiB, or every ten seconds if at
least 16 MiB are new, the copy waits until the disk has confirmed what it has, and writes the place into the
journal. When the job goes on, the size and time of the source must be the same as before, and the last MiB
of the copy is compared with it. Otherwise the file starts again.

The tests take a disk away before each single change that a job makes, bring it back, and compare the end.
They do the same with a connection that breaks in one single call. On Linux they also attach and detach real
file systems. A real stick and a real server were not tried yet.

## The queue

Two copies on one disk at the same time are slower than one after the other. So jobs on the same
physical disk wait for each other, and jobs on different disks run side by side. Partitions, btrfs
subvolumes, encrypted and logical volumes are followed down to the disk they are on. Where that is not
possible, the device number decides.

- A waiting job says for which disk it waits, and can be told to start at once.
- Renaming, moving within a file system, and jobs under 64 MiB and 500 files do not wait.
- A job that is paused or waits for an answer lets the others use the disk.

## File systems with fewer abilities

- **No shared blocks, no exchange of two names, no renaming that refuses taken names** (many network and
  FUSE file systems): the engine takes more steps. During a replacement the name is free for a moment. A
  crash there is put right on the next start.
- **Files do not keep their numbers** (FAT, exFAT, NTFS, network and FUSE file systems): size and time
  have to do instead. Two names are never exchanged there, because nobody could tell afterwards.

The tests can imitate both, and on Linux also a trash like the one of macOS, see
`core/tests/ops_common/mod.rs`.

## Known limits

- A file with several names (hard links) becomes several files at the destination.
- Named pipes, sockets and devices are reported and not copied.
- A file that another program writes while it is copied may mix old and new. If size or time have
  changed, there is a note, and a move keeps the source.
- The same size and time do not prove the same contents. Those who need to know can let the plan compare.
- On a file system that has neither second names nor a renaming that refuses taken names, a crash in the
  wrong moment can leave an empty file.
- Cancelling waits up to three seconds if the disk is just confirming what it has.
- macOS: the tests that kill the program and those with two disks only run on Linux. Blocks are not shared
  there yet.
- macOS protects the trash. Without full access to the disk, the system may refuse to bring something back
  from it. The file stays in the trash then, and the job says so.
- Reasons for failures are in English. Each also has a number, so that a window can use its own words.
