use std::mem::{offset_of, size_of};
use std::path::Path;
use std::ptr;
use std::sync::Arc;

use nc_core::ops::{
    Amount, Answer, Check, Conflict, Contents, Expected, Failure, FailureKind, JobKind,
    JobSnapshot, JobState, Label, ModeSummary, Note, NoteKind, PackFormat, PackLevel, PlanSnapshot,
    PlanState, Problem, ProblemKind, Relation, Step, TransferKind, Volume,
};

/// Bytes that belong to a view.
#[derive(Clone, Copy, Debug)]
#[repr(C)]
#[allow(missing_docs)] // The header describes every field, here and below.
pub struct NcText {
    pub bytes: *const u8,
    pub length: usize,
}

impl Default for NcText {
    fn default() -> Self {
        Self {
            bytes: ptr::null(),
            length: 0,
        }
    }
}

impl NcText {
    fn new(bytes: &[u8]) -> Self {
        Self {
            bytes: bytes.as_ptr(),
            length: bytes.len(),
        }
    }
}

impl From<&Path> for NcText {
    fn from(path: &Path) -> Self {
        Self::new(path.as_os_str().as_encoded_bytes())
    }
}

/// Why something did not work.
#[derive(Clone, Copy, Debug, Default)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcFailure {
    pub path: NcText,
    pub reason: NcText,
    pub os_code: i32,
    pub kind: u8,
}

/// A file system.
#[derive(Clone, Copy, Debug, Default)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcVolume {
    pub name: NcText,
    pub file_system: NcText,
    pub root: NcText,
    pub disk: NcText,
    pub free: u64,
}

/// How exactly to copy or to move.
#[derive(Clone, Copy, Debug, Default)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcManner {
    pub without: NcText,
    pub check: u8,
    pub make_destination: bool,
}

/// Which permissions to give and which to take.
#[derive(Clone, Copy, Debug, Default)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcModeChange {
    pub give: u32,
    pub take: u32,
    pub inside: bool,
}

/// What the permissions of several files and folders have in common.
#[derive(Clone, Copy, Debug, Default)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcModeSummary {
    pub all: u32,
    pub any: u32,
    pub files: u64,
    pub folders: u64,
    pub links: u64,
    pub foreign: u64,
    pub unknown: u64,
}

impl From<ModeSummary> for NcModeSummary {
    fn from(summary: ModeSummary) -> Self {
        Self {
            all: summary.all,
            any: summary.any,
            files: summary.files,
            folders: summary.folders,
            links: summary.links,
            foreign: summary.foreign,
            unknown: summary.unknown,
        }
    }
}

/// The numbers of a plan.
#[derive(Clone, Copy, Debug, Default)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcPlan {
    pub version: u64,
    pub files: u64,
    pub folders: u64,
    pub bytes: u64,
    pub left_out: u64,
    pub files_to_do: u64,
    pub bytes_to_do: u64,
    pub bytes_needed: u64,
    pub conflict_count: usize,
    pub undecided_count: usize,
    pub problem_count: usize,
    pub from_count: usize,
    pub failure: NcFailure,
    pub kind: u8,
    pub state: u8,
    pub fits: bool,
    pub has_trash: bool,
    pub makes_destination: bool,
}

/// A taken name.
#[derive(Clone, Copy, Debug, Default)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcConflict {
    pub source: NcText,
    pub target: NcText,
    pub source_size: u64,
    pub target_size: u64,
    pub source_modified_seconds: i64,
    pub target_modified_seconds: i64,
    pub vanishing: u64,
    pub source_modified_nanos: u32,
    pub target_modified_nanos: u32,
    pub question: u32,
    pub relation: u8,
    pub answer: u8,
    pub contents: u8,
    pub source_kind: u8,
    pub target_kind: u8,
    pub has_vanishing: bool,
    pub holds_source: bool,
}

/// Something that will not work.
#[derive(Clone, Copy, Debug, Default)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcProblem {
    pub path: NcText,
    pub kind: u8,
}

/// Everything, and what became of it.
#[derive(Clone, Copy, Debug, Default)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcAmount {
    pub total: u64,
    pub done: u64,
    pub skipped: u64,
    pub failed: u64,
}

/// A job without its lists.
#[derive(Clone, Copy, Debug, Default)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcJob {
    pub id: u64,
    pub items: u64,
    pub files: NcAmount,
    pub bytes: NcAmount,
    pub checked: u64,
    pub speed: u64,
    pub remaining_seconds: u64,
    pub folder: NcText,
    pub first_name: NcText,
    pub current: NcText,
    pub waits_for: NcText,
    pub failure_count: usize,
    pub failed_source_count: usize,
    pub note_count: usize,
    pub question_count: usize,
    pub created_count: usize,
    pub kind: u8,
    pub state: u8,
    pub counting: bool,
    pub has_remaining: bool,
    pub can_retry: bool,
    pub checking: bool,
}

/// Small shortcomings of one kind.
#[derive(Clone, Copy, Debug, Default)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcNote {
    pub first: NcText,
    pub count: u64,
    pub kind: u8,
}

/// What an undo or a redo would be about.
#[derive(Clone, Copy, Debug, Default)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcLabel {
    pub first_name: NcText,
    pub items: u64,
    pub kind: u8,
}

/// Something that was done.
#[derive(Clone, Copy, Debug, Default)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcStep {
    pub first_name: NcText,
    pub new_name: NcText,
    pub from: NcText,
    pub to: NcText,
    pub id: u64,
    pub items: u64,
    pub started: u64,
    pub kind: u8,
    pub state: u8,
}

/// Something that a job will create.
#[derive(Clone, Copy, Debug, Default)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcExpected {
    pub name: NcText,
    pub job: u64,
    pub bytes_total: u64,
    pub bytes_done: u64,
    pub is_folder: bool,
}

#[cfg(target_pointer_width = "64")]
const _: () = {
    assert!(size_of::<NcText>() == 16);
    assert!(size_of::<NcFailure>() == 40);
    assert!(offset_of!(NcFailure, kind) == 36);
    assert!(size_of::<NcVolume>() == 72);
    assert!(size_of::<NcPlan>() == 144);
    assert!(offset_of!(NcPlan, conflict_count) == 64);
    assert!(offset_of!(NcPlan, failure) == 96);
    assert!(offset_of!(NcPlan, makes_destination) == 140);
    assert!(size_of::<NcConflict>() == 96);
    assert!(offset_of!(NcConflict, vanishing) == 64);
    assert!(offset_of!(NcConflict, question) == 80);
    assert!(offset_of!(NcConflict, holds_source) == 90);
    assert!(size_of::<NcProblem>() == 24);
    assert!(size_of::<NcAmount>() == 32);
    assert!(size_of::<NcJob>() == 216);
    assert!(offset_of!(NcJob, speed) == 88);
    assert!(offset_of!(NcJob, folder) == 104);
    assert!(offset_of!(NcJob, failure_count) == 168);
    assert!(offset_of!(NcJob, checking) == 213);
    assert!(size_of::<NcManner>() == 24);
    assert!(offset_of!(NcManner, make_destination) == 17);
    assert!(size_of::<NcModeChange>() == 12);
    assert!(offset_of!(NcModeChange, inside) == 8);
    assert!(size_of::<NcModeSummary>() == 48);
    assert!(offset_of!(NcModeSummary, files) == 8);
    assert!(size_of::<NcNote>() == 32);
    assert!(size_of::<NcLabel>() == 32);
    assert!(size_of::<NcStep>() == 96);
    assert!(offset_of!(NcStep, kind) == 88);
    assert!(size_of::<NcExpected>() == 48);
};

// The numbers of the enums in the header.
const _: () = {
    assert!(TransferKind::Copy as u8 == 0 && TransferKind::Move as u8 == 1);
    assert!(TransferKind::Unpack as u8 == 2);
    assert!(Relation::Identical as u8 == 0 && Relation::SourceNewer as u8 == 1);
    assert!(Relation::SourceOlder as u8 == 2 && Relation::DifferentSameTime as u8 == 3);
    assert!(Relation::FolderOverFile as u8 == 4 && Relation::FileOverFolder as u8 == 5);
    assert!(Relation::BothFolders as u8 == 6 && Relation::SameItem as u8 == 7);
    assert!(Answer::Skip as u8 == 1 && Answer::Replace as u8 == 2);
    assert!(Answer::KeepBoth as u8 == 3 && Answer::Merge as u8 == 4);
    assert!(Answer::ReplaceWhole as u8 == 5);
    assert!(Contents::Unknown as u8 == 0 && Contents::Comparing as u8 == 1);
    assert!(Contents::Same as u8 == 2 && Contents::Different as u8 == 3);
    assert!(Contents::Unreadable as u8 == 4);
    assert!(ProblemKind::IntoItself as u8 == 0 && ProblemKind::AlreadyThere as u8 == 1);
    assert!(ProblemKind::NameNotPossible as u8 == 2 && ProblemKind::SameName as u8 == 3);
    assert!(ProblemKind::Unreadable as u8 == 4 && ProblemKind::TooLarge as u8 == 5);
    assert!(ProblemKind::NotAFile as u8 == 6 && ProblemKind::Missing as u8 == 7);
    assert!(ProblemKind::NoTrash as u8 == 8 && ProblemKind::LeadsOut as u8 == 9);
    assert!(ProblemKind::Locked as u8 == 10 && ProblemKind::NotAnArchive as u8 == 11);
    assert!(JobKind::Copy as u8 == 0 && JobKind::Move as u8 == 1);
    assert!(JobKind::Trash as u8 == 2 && JobKind::Delete as u8 == 3);
    assert!(JobKind::Rename as u8 == 4 && JobKind::MakeFolder as u8 == 5);
    assert!(JobKind::MakeFile as u8 == 6 && JobKind::Undo as u8 == 7);
    assert!(JobKind::Redo as u8 == 8 && JobKind::Unpack as u8 == 9);
    assert!(JobKind::Pack as u8 == 10 && JobKind::WriteFile as u8 == 11);
    assert!(JobKind::Mode as u8 == 12);
    assert!(FailureKind::System as u8 == 0 && FailureKind::NoTrash as u8 == 1);
    assert!(FailureKind::Changed as u8 == 2 && FailureKind::Taken as u8 == 3);
    assert!(FailureKind::NotPossible as u8 == 4 && FailureKind::Missing as u8 == 5);
    assert!(FailureKind::Locked as u8 == 6 && FailureKind::Damaged as u8 == 7);
    assert!(Check::Never as u8 == 0 && Check::Moves as u8 == 1 && Check::Always as u8 == 2);
    assert!(PackFormat::Zip as u8 == 0 && PackFormat::SevenZip as u8 == 1);
    assert!(PackFormat::TarGz as u8 == 2 && PackFormat::TarXz as u8 == 3);
    assert!(PackFormat::TarZst as u8 == 4 && PackFormat::Tar as u8 == 5);
    assert!(PackLevel::Fast as u8 == 0 && PackLevel::Normal as u8 == 1);
    assert!(PackLevel::Best as u8 == 2);
    assert!(NoteKind::Details as u8 == 0 && NoteKind::ChangedMeanwhile as u8 == 1);
    assert!(NoteKind::NoJournal as u8 == 2 && NoteKind::NotConfirmed as u8 == 3);
    assert!(NoteKind::LeftBehind as u8 == 4);
};

fn number_of_state(state: &JobState) -> u8 {
    match state {
        JobState::Waiting { .. } => 0,
        JobState::Running => 1,
        JobState::Paused => 2,
        JobState::Finishing => 3,
        JobState::NeedsAnswer => 4,
        JobState::Done => 5,
        JobState::DoneWithFailures => 6,
        JobState::Cancelled => 7,
        JobState::Interrupted => 8,
        JobState::Away { .. } => 9,
    }
}

pub(super) fn answer(number: u32) -> Option<Answer> {
    Some(match number {
        1 => Answer::Skip,
        2 => Answer::Replace,
        3 => Answer::KeepBoth,
        4 => Answer::Merge,
        5 => Answer::ReplaceWhole,
        _ => return None,
    })
}

pub(super) fn pack_format(number: u32) -> Option<PackFormat> {
    Some(match number {
        0 => PackFormat::Zip,
        1 => PackFormat::SevenZip,
        2 => PackFormat::TarGz,
        3 => PackFormat::TarXz,
        4 => PackFormat::TarZst,
        5 => PackFormat::Tar,
        _ => return None,
    })
}

pub(super) fn pack_level(number: u32) -> Option<PackLevel> {
    Some(match number {
        0 => PackLevel::Fast,
        1 => PackLevel::Normal,
        2 => PackLevel::Best,
        _ => return None,
    })
}

pub(super) fn relation(number: u32) -> Option<Relation> {
    Some(match number {
        0 => Relation::Identical,
        1 => Relation::SourceNewer,
        2 => Relation::SourceOlder,
        3 => Relation::DifferentSameTime,
        4 => Relation::FolderOverFile,
        5 => Relation::FileOverFolder,
        6 => Relation::BothFolders,
        7 => Relation::SameItem,
        _ => return None,
    })
}

impl From<&Failure> for NcFailure {
    fn from(failure: &Failure) -> Self {
        Self {
            path: failure.path.as_path().into(),
            reason: NcText::new(failure.reason.as_bytes()),
            os_code: failure.os_code,
            kind: failure.kind as u8,
        }
    }
}

impl From<&Volume> for NcVolume {
    fn from(volume: &Volume) -> Self {
        let disk = volume.disks.first().map_or("", |disk| &disk.name);
        Self {
            name: NcText::new(volume.name.as_bytes()),
            file_system: NcText::new(volume.file_system.as_bytes()),
            root: volume.root.as_path().into(),
            disk: NcText::new(disk.as_bytes()),
            free: volume.free,
        }
    }
}

impl From<&PlanSnapshot> for NcPlan {
    fn from(plan: &PlanSnapshot) -> Self {
        let undecided = plan.conflicts.iter().filter(|found| found.answer.is_none());
        let (state, failure) = match &plan.state {
            PlanState::Counting => (0, NcFailure::default()),
            PlanState::Ready => (1, NcFailure::default()),
            PlanState::Failed(failure) => (2, failure.into()),
        };
        Self {
            version: plan.version,
            files: plan.files,
            folders: plan.folders,
            bytes: plan.bytes,
            left_out: plan.left_out,
            files_to_do: plan.files_to_do,
            bytes_to_do: plan.bytes_to_do,
            bytes_needed: plan.bytes_needed,
            conflict_count: plan.conflicts.len(),
            undecided_count: undecided.count(),
            problem_count: plan.problems.len(),
            from_count: plan.from.len(),
            failure,
            kind: plan.kind as u8,
            state,
            fits: plan.fits,
            has_trash: plan.has_trash,
            makes_destination: plan.makes_destination,
        }
    }
}

impl From<&Problem> for NcProblem {
    fn from(problem: &Problem) -> Self {
        Self {
            path: problem.path.as_path().into(),
            kind: problem.kind as u8,
        }
    }
}

impl From<&Arc<Conflict>> for NcConflict {
    fn from(conflict: &Arc<Conflict>) -> Self {
        let (from, to) = (&conflict.from, &conflict.to);
        Self {
            source: conflict.source.as_path().into(),
            target: conflict.target.as_path().into(),
            source_size: from.size,
            target_size: to.size,
            source_modified_seconds: from.modified.seconds,
            target_modified_seconds: to.modified.seconds,
            vanishing: 0,
            source_modified_nanos: from.modified.nanos,
            target_modified_nanos: to.modified.nanos,
            question: 0,
            relation: conflict.relation as u8,
            answer: 0,
            contents: Contents::Unknown as u8,
            source_kind: from.kind as u8,
            target_kind: to.kind as u8,
            has_vanishing: false,
            holds_source: conflict.holds_source,
        }
    }
}

impl From<Amount> for NcAmount {
    fn from(amount: Amount) -> Self {
        Self {
            total: amount.total,
            done: amount.done,
            skipped: amount.skipped,
            failed: amount.failed,
        }
    }
}

impl From<&JobSnapshot> for NcJob {
    fn from(job: &JobSnapshot) -> Self {
        let current = job.current.as_deref().unwrap_or(Path::new(""));
        let waits_for = match &job.state {
            JobState::Waiting { disk } | JobState::Away { disk } => disk,
            _ => "",
        };
        Self {
            id: job.id.0,
            items: job.items,
            files: job.files.into(),
            bytes: job.bytes.into(),
            speed: job.speed,
            remaining_seconds: job.remaining.map_or(0, |time| time.as_secs()),
            folder: job.folder.as_path().into(),
            first_name: Path::new(&job.first_name).into(),
            current: current.into(),
            waits_for: NcText::new(waits_for.as_bytes()),
            failure_count: job.failures.len(),
            failed_source_count: job.failed_sources.len(),
            note_count: job.notes.len(),
            question_count: job.questions.len(),
            created_count: job.created.len(),
            kind: job.kind as u8,
            state: number_of_state(&job.state),
            counting: job.counting,
            has_remaining: job.remaining.is_some(),
            can_retry: job.can_retry,
            checking: job.checking,
            checked: job.checked,
        }
    }
}

impl From<&Note> for NcNote {
    fn from(note: &Note) -> Self {
        Self {
            first: note.first.as_path().into(),
            count: note.count,
            kind: note.kind as u8,
        }
    }
}

impl From<&Label> for NcLabel {
    fn from(label: &Label) -> Self {
        Self {
            first_name: Path::new(&label.first_name).into(),
            items: label.items,
            kind: label.kind as u8,
        }
    }
}

impl From<&Step> for NcStep {
    fn from(step: &Step) -> Self {
        Self {
            first_name: Path::new(&step.label.first_name).into(),
            new_name: Path::new(&step.new_name).into(),
            from: step.from.as_path().into(),
            to: step.to.as_path().into(),
            id: step.id,
            items: step.label.items,
            started: step.started,
            kind: step.label.kind as u8,
            state: step.state as u8,
        }
    }
}

impl From<&Expected> for NcExpected {
    fn from(expected: &Expected) -> Self {
        Self {
            name: Path::new(&expected.name).into(),
            job: expected.job.0,
            bytes_total: expected.bytes_total,
            bytes_done: expected.bytes_done,
            is_folder: expected.is_folder,
        }
    }
}
