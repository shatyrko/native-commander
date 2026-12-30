//! Copying, moving, renaming, deleting and creating, without losing anything.
//!
//! A program has one [`Engine`]. Commands go in, snapshots come out, and nothing is shared between the
//! two: `docs/operations.md` has the rules that everything here follows.

mod compare;
mod copy;
mod delete;
mod differences;
mod engine;
mod history;
mod job;
mod journal;
mod make;
mod meter;
mod mode;
mod names;
mod pack;
mod plan;
mod queue;
mod recover;
mod rename;
mod run;
mod sys;
mod text;
mod transfer;
mod trash;
#[cfg(target_os = "macos")]
mod trash_mac;
mod tree;
mod types;
mod undo;
mod volume;

pub use differences::{
    Comparing, Course, Difference, Differences, Fact, Hand, Hopeless, Line, Overview, Tally, Wish,
};
pub use engine::{Config, Engine};
pub use mode::summary_of_modes;
pub use pack::proposed_name;
pub use text::{NotSaved, TextFile, Unfit};
pub use trash::SystemTrash;
pub use types::{
    Amount, Answer, Check, Conflict, ConflictState, Contents, Expected, Failure, FailureKind,
    JobId, JobKind, JobSnapshot, JobState, Label, Manner, ModeChange, ModeSummary, Note, NoteKind,
    PackFormat, PackLevel, PackRequest, PlanId, PlanSnapshot, PlanState, Problem, ProblemKind,
    Question, Refused, Relation, Request, Side, Step, StepState, TransferKind,
};
pub use volume::{Attached, Disk, NameRules, SystemVolumes, Volume, Volumes};
