//! What goes in and out of the engine. Everything here is plain data without references, so that the
//! engine could also live in another process.

use std::ffi::OsString;
use std::fmt;
use std::path::PathBuf;
use std::sync::Arc;
use std::time::Duration;

use rustix::io::Errno;

use super::volume::Volume;
use crate::archive::Trouble;
use crate::entry::{Kind, Timestamp};

/// Names a plan for as long as the engine lives.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub struct PlanId(pub u64);

/// Names a job for as long as the engine lives.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub struct JobId(pub u64);

/// Whether the sources stay.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u8)]
pub enum TransferKind {
    /// They stay.
    Copy = 0,
    /// They are gone afterwards.
    Move = 1,
    /// The sources are archives. They stay, and what is in them comes out: a single file or folder as it is,
    /// and several in a folder with the name of the archive.
    Unpack = 2,
}

/// What a person wants to copy or move.
#[derive(Clone, Debug)]
pub struct Request {
    /// Copy, move or unpack.
    pub kind: TransferKind,
    /// Full paths of files, links and folders. A copy can also take them out of an archive, with paths like
    /// `/home/me/photos.zip/beach.jpg`.
    pub sources: Vec<PathBuf>,
    /// The full path of the folder they go to. It must exist, unless `manner` says that it may be made.
    pub destination: PathBuf,
    /// Another name there. Possible only for a single source.
    pub new_name: Option<OsString>,
    /// How exactly.
    pub manner: Manner,
}

/// How exactly to copy or to move.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Manner {
    /// Which copies are read back from the disk.
    pub check: Check,
    /// What is left out wherever it is inside the sources, as in `node_modules; *.tmp`; empty for nothing.
    /// Not possible for a move, which would leave half a folder behind.
    pub without: String,
    /// Makes the destination, with the folders above it, if it does not exist.
    pub make_destination: bool,
}

/// Which copies are read back from the disk and compared with their sources.
///
/// Nothing is read back where a copy shares its blocks with the source, and nothing that comes out of an
/// archive.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
#[repr(u8)]
pub enum Check {
    /// None.
    Never = 0,
    /// Those of a move to another disk, before the sources are removed.
    #[default]
    Moves = 1,
    /// All.
    Always = 2,
}

/// Which permissions to give and which to take. The others stay as they are, so that it fits many files that
/// are not alike. The bits are those of `chmod`: `0o644`, and `0o7000` for the special ones.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct ModeChange {
    /// Bits that are set afterwards, also if they are in `take`.
    pub give: u32,
    /// Bits that are not set afterwards.
    pub take: u32,
    /// Also for everything in the selected folders. Files in there keep what makes them programs or not, and
    /// their special bits.
    pub inside: bool,
}

/// What the permissions of several files and folders have in common.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct ModeSummary {
    /// Bits that all of them have.
    pub all: u32,
    /// Bits that at least one of them has.
    pub any: u32,
    /// Everything that is neither a folder nor a link.
    pub files: u64,
    /// Folders, without what is in them.
    pub folders: u64,
    /// Links, which have no permissions of their own.
    pub links: u64,
    /// Those that belong to somebody else, so that only an administrator can change them.
    pub foreign: u64,
    /// Those that nobody can ask any more.
    pub unknown: u64,
}

/// The kinds of archives that can be made.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u8)]
#[allow(missing_docs)] // The names say it.
pub enum PackFormat {
    Zip = 0,
    SevenZip = 1,
    TarGz = 2,
    TarXz = 3,
    TarZst = 4,
    Tar = 5,
}

/// How much time to spend to make an archive small.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u8)]
#[allow(missing_docs)] // The names say it.
pub enum PackLevel {
    Fast = 0,
    Normal = 1,
    Best = 2,
}

/// An archive that a person wants to make.
#[derive(Clone)]
pub struct PackRequest {
    /// Full paths of files, links and folders.
    pub sources: Vec<PathBuf>,
    /// The full path of the folder for the archive. It must exist.
    pub folder: PathBuf,
    /// The name of the archive, with its ending.
    pub name: OsString,
    /// What kind it is.
    pub format: PackFormat,
    /// How small it should be.
    pub level: PackLevel,
    /// Only for a zip archive. The names of the files can be read without it.
    pub password: Option<String>,
    /// Whether what has the name now goes to the trash. Otherwise the archive gets a free name.
    pub replace: bool,
}

impl fmt::Debug for PackRequest {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        // A password must never get into a log.
        f.debug_struct("PackRequest")
            .field("sources", &self.sources)
            .field("folder", &self.folder)
            .field("name", &self.name)
            .field("format", &self.format)
            .field("level", &self.level)
            .field("has_password", &self.password.is_some())
            .field("replace", &self.replace)
            .finish()
    }
}

/// Why something was refused at once, before anything was done.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Refused {
    /// Nothing was selected.
    Nothing,
    /// The path is empty, relative, or has no name at its end.
    BadPath(PathBuf),
    /// This is not a possible name.
    BadName(OsString),
    /// A new name was given for more than one source.
    OneNameForMany,
    /// A move cannot leave anything out.
    NotForMoves,
    /// What is in an archive can be copied, but nothing can be changed there.
    InArchive(PathBuf),
    /// Only a zip archive can have a password.
    NoPasswordHere,
    /// The engine is being shut down.
    Stopping,
}

impl fmt::Display for Refused {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::Nothing => f.write_str("nothing was selected"),
            Self::BadPath(path) => write!(f, "not a full path: \"{}\"", path.display()),
            Self::BadName(name) => write!(f, "not a possible name: \"{}\"", name.to_string_lossy()),
            Self::OneNameForMany => f.write_str("a new name is possible only for one item"),
            Self::NotForMoves => f.write_str("only a copy can leave something out"),
            Self::InArchive(path) => {
                write!(
                    f,
                    "nothing can be changed in an archive: \"{}\"",
                    path.display()
                )
            }
            Self::NoPasswordHere => f.write_str("only a zip archive can have a password"),
            Self::Stopping => f.write_str("the program is closing"),
        }
    }
}

impl std::error::Error for Refused {}

/// How the thing that has the name compares to the one that wants it.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
#[repr(u8)]
pub enum Relation {
    /// Two files of the same size and time, as exactly as both file systems can tell.
    Identical = 0,
    /// The source was changed later.
    SourceNewer = 1,
    /// The source was changed earlier.
    SourceOlder = 2,
    /// The same time, but not the same.
    DifferentSameTime = 3,
    /// A folder wants the name of a file.
    FolderOverFile = 4,
    /// A file wants the name of a folder.
    FileOverFolder = 5,
    /// Two folders. By default the contents of the one go into the other.
    BothFolders = 6,
    /// Both paths lead to the very same file or folder.
    SameItem = 7,
}

/// What to do about a taken name.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u8)]
pub enum Answer {
    /// The source stays where it is and nothing happens to the target.
    Skip = 1,
    /// The target goes to the trash and the source takes its place. Not for two folders.
    Replace = 2,
    /// The source gets a free name like `photo (2).jpg`.
    KeepBoth = 3,
    /// The contents of the folder go into the folder that is there. Only for two folders.
    Merge = 4,
    /// The folder that is there goes to the trash with everything in it. Only for two folders.
    ReplaceWhole = 5,
}

impl Answer {
    /// Whether this is a possible answer to a conflict of this kind.
    pub fn fits(self, relation: Relation) -> bool {
        match self {
            Self::Skip | Self::KeepBoth => true,
            Self::Replace => !matches!(relation, Relation::BothFolders | Relation::SameItem),
            Self::Merge | Self::ReplaceWhole => relation == Relation::BothFolders,
        }
    }
}

/// Size and time of one side of a conflict.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Side {
    /// File, folder, link or something else.
    pub kind: Kind,
    /// Bytes; 0 for a folder that is there already.
    pub size: u64,
    /// The last change.
    pub modified: Timestamp,
}

/// A name in the destination that is taken.
#[derive(Clone, Debug)]
pub struct Conflict {
    /// What wants the name.
    pub source: PathBuf,
    /// What has the name.
    pub target: PathBuf,
    /// How the two compare.
    pub relation: Relation,
    /// The file or folder that wants the name.
    pub from: Side,
    /// The file or folder that has it.
    pub to: Side,
    /// Whether the target holds the source, so that replacing it is not possible.
    pub holds_source: bool,
}

/// What is known about the contents of the two files of a conflict.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
#[repr(u8)]
pub enum Contents {
    /// Nobody asked.
    #[default]
    Unknown = 0,
    /// They are being read.
    Comparing = 1,
    /// Every byte is equal.
    Same = 2,
    /// They differ.
    Different = 3,
    /// One of the files cannot be read.
    Unreadable = 4,
}

/// A conflict with what was decided about it.
#[derive(Clone, Debug)]
pub struct ConflictState {
    /// The conflict itself, which does not change.
    pub conflict: Arc<Conflict>,
    /// `None`: nobody has decided, so the job will ask.
    pub answer: Option<Answer>,
    /// The result of [`Engine::compare_contents`](super::Engine::compare_contents).
    pub contents: Contents,
    /// For two folders: files in the target that the source does not have and that `ReplaceWhole`
    /// would take away. `None` while they are not counted.
    pub vanishing: Option<u64>,
}

/// Something that will not work, known before the start.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
#[repr(u8)]
pub enum ProblemKind {
    /// The destination is inside this folder. It is left out.
    IntoItself = 0,
    /// It already is where it should be moved to. It is left out.
    AlreadyThere = 1,
    /// The file system of the destination cannot store this name. It is left out.
    NameNotPossible = 2,
    /// Another source has the same name there. This one gets a free name.
    SameName = 3,
    /// It may not be read.
    Unreadable = 4,
    /// It is larger than the file system of the destination allows. It is left out.
    TooLarge = 5,
    /// A named pipe, a socket or a device, which cannot be copied. It is left out.
    NotAFile = 6,
    /// It does not exist any more.
    Missing = 7,
    /// The destination has no trash, so what is replaced would be deleted for good.
    NoTrash = 8,
    /// It is in an archive and would lead out of the folder it goes to. It is left out.
    LeadsOut = 9,
    /// The archive needs a password that nobody has given yet.
    Locked = 10,
    /// It is not an archive, or it cannot be read.
    NotAnArchive = 11,
}

/// One problem of a plan.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Problem {
    /// What is wrong.
    pub kind: ProblemKind,
    /// With what.
    pub path: PathBuf,
}

/// How far a plan is.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum PlanState {
    /// The numbers still grow, and conflicts are not known yet.
    Counting,
    /// Everything is known.
    Ready,
    /// The destination cannot be used, for this reason.
    Failed(Failure),
}

/// A plan as it is now.
#[derive(Clone, Debug)]
pub struct PlanSnapshot {
    /// Changes with the destination and the name. An answer names the version it was made for, so that
    /// it can never hit another conflict that has the same place in a newer list.
    pub version: u64,
    /// Copy or move.
    pub kind: TransferKind,
    /// How far it is.
    pub state: PlanState,
    /// Files, links and other things that are no folders, in all sources.
    pub files: u64,
    /// Folders in all sources.
    pub folders: u64,
    /// The size of all files.
    pub bytes: u64,
    /// Files and folders inside the sources that [`Manner::without`] leaves out.
    pub left_out: u64,
    /// What is left to do with the answers given so far. The same as `files` until conflicts are known.
    pub files_to_do: u64,
    /// The size of `files_to_do`.
    pub bytes_to_do: u64,
    /// The space that will really be needed at the destination.
    pub bytes_needed: u64,
    /// Whether that space is free now.
    pub fits: bool,
    /// Where the sources are: one entry for each file system.
    pub from: Vec<Volume>,
    /// Where they go. `None` if the folder cannot be opened.
    pub to: Option<Volume>,
    /// Whether the destination does not exist yet and will be made.
    pub makes_destination: bool,
    /// Whether something that is replaced can go to a trash there.
    pub has_trash: bool,
    /// What will not work.
    pub problems: Arc<Vec<Problem>>,
    /// All taken names. The place in this list is the number of the conflict.
    pub conflicts: Vec<ConflictState>,
}

/// What a job does.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
#[repr(u8)]
#[allow(missing_docs)] // The names say it.
pub enum JobKind {
    Copy = 0,
    Move = 1,
    Trash = 2,
    Delete = 3,
    Rename = 4,
    MakeFolder = 5,
    MakeFile = 6,
    Undo = 7,
    Redo = 8,
    Unpack = 9,
    Pack = 10,
    /// A file with contents that the program had in its memory, such as a text from the clipboard.
    WriteFile = 11,
    /// Changes permissions.
    Mode = 12,
}

/// Where a job is.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum JobState {
    /// Another job uses this disk.
    Waiting {
        /// The name of the disk for people.
        disk: String,
    },
    /// The disk or the network folder went away. The job goes on by itself when it is back.
    Away {
        /// Its name for people.
        disk: String,
    },
    /// It works.
    Running,
    /// A person stopped it for a while.
    Paused,
    /// Everything is copied; the disk is still storing it.
    Finishing,
    /// Everything that needs no answer is done.
    NeedsAnswer,
    /// Everything went well.
    Done,
    /// Some things did not work; the failures say which.
    DoneWithFailures,
    /// A person ended it early.
    Cancelled,
    /// The program ended in the middle of it.
    Interrupted,
}

impl JobState {
    /// Whether nothing will happen any more by itself.
    pub fn is_finished(&self) -> bool {
        matches!(self, Self::Done | Self::DoneWithFailures | Self::Cancelled)
    }
}

/// Numbers of one kind: everything, and what became of it.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Amount {
    /// Everything the job is about. Grows while a job still counts.
    pub total: u64,
    /// Finished. Bytes count once they have really reached the disk.
    pub done: u64,
    /// Left out by an answer.
    pub skipped: u64,
    /// Did not work.
    pub failed: u64,
}

/// Why one thing did not work.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
#[repr(u8)]
pub enum FailureKind {
    /// The system refused; see the number of the error.
    System = 0,
    /// There is no trash on this disk. The person has to decide about deleting for good.
    NoTrash = 1,
    /// It was changed or replaced by somebody else in the meantime.
    Changed = 2,
    /// The name is taken.
    Taken = 3,
    /// It cannot be done with this kind of thing or on this file system.
    NotPossible = 4,
    /// It is not there any more.
    Missing = 5,
    /// It needs a password, or another one.
    Locked = 6,
    /// The copy, read back from the disk, was not the same as the source.
    Damaged = 7,
}

/// One thing that did not work.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Failure {
    /// Why, for a program.
    pub kind: FailureKind,
    /// With which file or folder.
    pub path: PathBuf,
    /// Why, for people, in English.
    pub reason: String,
    /// The error number of the system, or 0.
    pub os_code: i32,
}

impl Failure {
    pub(super) fn system(path: impl Into<PathBuf>, error: Errno) -> Self {
        let code = error.raw_os_error();
        let kind = match error {
            Errno::NOENT => FailureKind::Missing,
            Errno::EXIST => FailureKind::Taken,
            Errno::OPNOTSUPP => FailureKind::NotPossible,
            _ => FailureKind::System,
        };
        let reason = match error {
            Errno::NOENT => "it is not there any more".to_owned(),
            Errno::EXIST => "the name is taken".to_owned(),
            Errno::ACCESS | Errno::PERM => "no permission".to_owned(),
            Errno::NOSPC => "the disk is full".to_owned(),
            Errno::DQUOT => "the space of this user is used up".to_owned(),
            Errno::FBIG => "the file is too large for this file system".to_owned(),
            Errno::ROFS => "the disk is read-only".to_owned(),
            Errno::NOTEMPTY => "the folder is not empty".to_owned(),
            Errno::BUSY => "it is in use".to_owned(),
            Errno::IO => "the disk could not read or write".to_owned(),
            Errno::LOOP => "it was replaced by a link".to_owned(),
            Errno::OPNOTSUPP => "this file system cannot do it".to_owned(),
            _ => std::io::Error::from_raw_os_error(code).to_string(),
        };
        Self {
            kind,
            path: path.into(),
            reason,
            os_code: code,
        }
    }

    /// Something about an archive.
    pub(super) fn archive(path: impl Into<PathBuf>, trouble: &Trouble) -> Self {
        let kind = match trouble {
            Trouble::Locked | Trouble::WrongPassword => FailureKind::Locked,
            Trouble::Changed => FailureKind::Changed,
            Trouble::Missing => FailureKind::Missing,
            Trouble::System(..) => FailureKind::System,
            _ => FailureKind::NotPossible,
        };
        Self::because(path, kind, &trouble.to_string())
    }

    /// Whether it may only mean that the disk is not there any more. The other reasons need a disk that
    /// answers.
    pub(super) fn may_mean_a_lost_disk(&self) -> bool {
        let answers = [
            Errno::EXIST,
            Errno::ACCESS,
            Errno::PERM,
            Errno::NOSPC,
            Errno::DQUOT,
            Errno::FBIG,
            Errno::NOTEMPTY,
            Errno::NAMETOOLONG,
        ];
        self.kind != FailureKind::Locked
            && !answers
                .iter()
                .any(|error| error.raw_os_error() == self.os_code)
    }

    /// Whether something that was missing is there now. Much time can pass between looking for a file and
    /// telling that it was not found, and the disk may have come back meanwhile.
    pub(super) fn is_over(&self) -> bool {
        self.os_code == Errno::NOENT.raw_os_error() && std::fs::symlink_metadata(&self.path).is_ok()
    }

    /// Whether a connection to a server broke, even if the server answers again by now.
    pub(super) fn is_broken_connection(&self) -> bool {
        [
            Errno::NOTCONN,
            Errno::CONNRESET,
            Errno::CONNABORTED,
            Errno::CONNREFUSED,
            Errno::TIMEDOUT,
            Errno::HOSTDOWN,
            Errno::HOSTUNREACH,
            Errno::NETDOWN,
            Errno::NETUNREACH,
            Errno::STALE,
        ]
        .iter()
        .any(|error| error.raw_os_error() == self.os_code)
    }

    pub(super) fn because(path: impl Into<PathBuf>, kind: FailureKind, reason: &str) -> Self {
        Self {
            kind,
            path: path.into(),
            reason: reason.to_owned(),
            os_code: 0,
        }
    }
}

/// Something that is not quite as it should be, although the file itself is fine.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
#[repr(u8)]
pub enum NoteKind {
    /// Permissions, dates or other details could not be copied.
    Details = 0,
    /// The source was changed while it was copied, so the copy may mix old and new.
    ChangedMeanwhile = 1,
    /// The journal could not be written: the job cannot be undone or continued after a crash.
    NoJournal = 2,
    /// The disk did not confirm in time that everything is stored.
    NotConfirmed = 3,
    /// The job was ended while its disk was away, so something unfinished may still be in this folder.
    LeftBehind = 4,
}

/// The notes of one kind, counted instead of listed.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Note {
    /// What the note is about.
    pub kind: NoteKind,
    /// How many files it is about.
    pub count: u64,
    /// The first of them.
    pub first: PathBuf,
}

/// A name that was taken only after the plan had been made.
#[derive(Clone, Debug)]
pub struct Question {
    /// Names the question within its job.
    pub id: u32,
    /// The two sides.
    pub conflict: Arc<Conflict>,
}

/// A job as it is now.
#[derive(Clone, Debug)]
pub struct JobSnapshot {
    /// Its name for commands.
    pub id: JobId,
    /// What it does.
    pub kind: JobKind,
    /// Where it is.
    pub state: JobState,
    /// Whether the totals are still growing.
    pub counting: bool,
    /// The destination folder of a copy or a move, or the folder of the first item.
    pub folder: PathBuf,
    /// The name of the first item.
    pub first_name: OsString,
    /// How many items a person selected.
    pub items: u64,
    /// Files, links and everything else that is not a folder.
    pub files: Amount,
    /// The contents of the files.
    pub bytes: Amount,
    /// Copies that were read back from the disk and are the same as their sources.
    pub checked: u64,
    /// Whether it is reading copies back just now.
    pub checking: bool,
    /// The file it works on.
    pub current: Option<PathBuf>,
    /// Bytes per second, smoothed. 0 while unknown.
    pub speed: u64,
    /// `None` while it cannot be known.
    pub remaining: Option<Duration>,
    /// What did not work.
    pub failures: Vec<Arc<Failure>>,
    /// Which of the selected items did not work completely.
    pub failed_sources: Vec<PathBuf>,
    /// Small shortcomings.
    pub notes: Vec<Note>,
    /// Open questions, in the order in which they came up.
    pub questions: Vec<Question>,
    /// What now exists directly in the destination, by its full path.
    pub created: Vec<PathBuf>,
    /// Whether [`Engine::retry_failed`](super::Engine::retry_failed) has something to do.
    pub can_retry: bool,
}

/// Something that a job will create in a folder.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Expected {
    /// The job that will create it.
    pub job: JobId,
    /// The name it will have.
    pub name: OsString,
    /// Whether it is a folder.
    pub is_folder: bool,
    /// Its size with everything in it.
    pub bytes_total: u64,
    /// How much of it is there.
    pub bytes_done: u64,
}

/// What can still be done about a step of the past.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u8)]
pub enum StepState {
    /// It can be undone.
    CanUndo = 0,
    /// It was undone and can be repeated.
    CanRedo = 1,
    /// It was undone, and something else was done after that.
    Undone = 2,
    /// It cannot be undone, for example because it deleted something for good.
    Final = 3,
    /// It is being undone or repeated right now.
    Busy = 4,
}

/// Something that was done with files, now or in an earlier run of the program.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Step {
    /// Names the step, also after a restart of the program.
    pub id: u64,
    /// What it was about.
    pub label: Label,
    /// When it started, in seconds since 1970.
    pub started: u64,
    /// Where the first item was.
    pub from: PathBuf,
    /// Where it went. Empty for a job that brings nothing anywhere.
    pub to: PathBuf,
    /// The name that the first item was to get there. Empty like `to`.
    pub new_name: OsString,
    /// What can be done about it.
    pub state: StepState,
}

/// What an undo or a redo would be about.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Label {
    /// The job that would be undone or repeated.
    pub kind: JobKind,
    /// How many items it was about.
    pub items: u64,
    /// The name of the first of them.
    pub first_name: OsString,
}
