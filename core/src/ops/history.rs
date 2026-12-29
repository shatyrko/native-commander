//! What can be undone and repeated, in which order.

use std::collections::HashMap;
use std::ffi::OsString;
use std::path::{Path, PathBuf};

use super::journal::{End, Header, Peek, Selected};
use super::types::{JobKind, Label, Step, StepState};

/// Something that a person sees as one step.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Entry {
    /// The journals whose facts together are this step. More than one if an undo was cancelled and
    /// then done again.
    pub journals: Vec<u64>,
    /// Journals of cancelled tries to turn it back. They have done a part of it.
    pub tried: Vec<u64>,
    /// The journal of the job with which it all began.
    origin: u64,
    /// It could not be turned back when somebody tried. It is not in the way of the others then, but
    /// can be tried again by its name.
    stuck: bool,
    kind: JobKind,
    items: u64,
    first_name: OsString,
}

impl Entry {
    pub fn label(&self) -> Label {
        Label {
            kind: self.kind,
            items: self.items,
            first_name: self.first_name.clone(),
        }
    }
}

/// Which of the two lists.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Way {
    Undo,
    Redo,
}

impl Way {
    pub fn kind(self) -> JobKind {
        match self {
            Self::Undo => JobKind::Undo,
            Self::Redo => JobKind::Redo,
        }
    }
}

/// A finished job, for the list of everything that was done.
#[derive(Debug)]
struct Past {
    number: u64,
    label: Label,
    started: u64,
    from: PathBuf,
    to: PathBuf,
    new_name: OsString,
    undone: bool,
}

/// The steps that can be undone and those that can be repeated, the newest last.
#[derive(Debug, Default)]
pub struct History {
    past: Vec<Past>,
    undo: Vec<Entry>,
    redo: Vec<Entry>,
    /// Steps that are being turned back or that a crash cut off in the middle of it, by the number of
    /// the journal that does it.
    busy: HashMap<u64, (Way, Entry)>,
}

impl History {
    /// Goes through all jobs of the past, from the oldest to the newest.
    pub fn of(past: &[Peek]) -> Self {
        let mut history = Self::default();
        for peek in past {
            let way = match peek.header.kind {
                JobKind::Undo => Way::Undo,
                JobKind::Redo => Way::Redo,
                _ => {
                    if peek.end.is_some() {
                        let first = peek.first.as_ref();
                        history.add(peek.number, &peek.header, first, peek.can_undo);
                    }
                    continue;
                }
            };
            let list = history.list(way);
            let place = peek.header.undoes.and_then(|undone| {
                list.iter()
                    .rposition(|entry| entry.journals.contains(&undone))
            });
            // The step may be so old that it was forgotten.
            let Some(place) = place else {
                continue;
            };
            let entry = list.remove(place);
            history.begin(peek.number, way, entry);
            if let Some(end) = peek.end {
                history.end(peek.number, peek.can_undo, end);
            }
        }
        history
    }

    fn list(&mut self, way: Way) -> &mut Vec<Entry> {
        match way {
            Way::Undo => &mut self.undo,
            Way::Redo => &mut self.redo,
        }
    }

    /// An ordinary job has ended. What was undone before it cannot be repeated any more.
    /// `first` is the first item that a person had selected.
    pub fn add(&mut self, journal: u64, header: &Header, first: Option<&Selected>, can_undo: bool) {
        self.redo.clear();
        let goal = first.and_then(|first| first.goal.as_ref());
        // Without a journal there is no number.
        if journal != 0 {
            self.past.push(Past {
                number: journal,
                label: Label {
                    kind: header.kind,
                    items: header.items,
                    first_name: header.first_name.clone(),
                },
                started: header.started,
                from: first
                    .and_then(|first| first.path.parent())
                    .map_or_else(PathBuf::new, Path::to_owned),
                to: goal.map_or_else(PathBuf::new, |(folder, _)| folder.clone()),
                new_name: goal.map_or_else(OsString::new, |(_, name)| name.clone()),
                undone: false,
            });
        }
        if can_undo {
            self.undo.push(Entry {
                journals: vec![journal],
                tried: Vec::new(),
                origin: journal,
                stuck: false,
                kind: header.kind,
                items: header.items,
                first_name: header.first_name.clone(),
            });
        }
    }

    pub fn label(&self, way: Way) -> Option<Label> {
        let list = match way {
            Way::Undo => &self.undo,
            Way::Redo => &self.redo,
        };
        list.iter().rfind(|entry| !entry.stuck).map(Entry::label)
    }

    /// Takes a step out of the list, so that nobody turns it back twice: the one with this name, or the
    /// newest.
    pub fn take(&mut self, way: Way, step: Option<u64>) -> Option<Entry> {
        let list = self.list(way);
        let place = list.iter().rposition(|entry| match step {
            Some(step) => entry.origin == step,
            None => !entry.stuck,
        })?;
        Some(list.remove(place))
    }

    /// Nothing was done with it after all. It gets the place that it had.
    pub fn give_back(&mut self, way: Way, entry: Entry) {
        let list = self.list(way);
        let place = list.partition_point(|other| other.journals.last() < entry.journals.last());
        list.insert(place, entry);
    }

    /// Everything that was done, the newest first.
    pub fn steps(&self) -> Vec<Step> {
        let has = |list: &[Entry], number| list.iter().any(|entry| entry.origin == number);
        let state = |past: &Past| {
            if self
                .busy
                .values()
                .any(|(_, entry)| entry.origin == past.number)
            {
                StepState::Busy
            } else if has(&self.undo, past.number) {
                StepState::CanUndo
            } else if has(&self.redo, past.number) {
                StepState::CanRedo
            } else if past.undone {
                StepState::Undone
            } else {
                StepState::Final
            }
        };
        let step = |past: &Past| Step {
            id: past.number,
            label: past.label.clone(),
            started: past.started,
            from: past.from.clone(),
            to: past.to.clone(),
            new_name: past.new_name.clone(),
            state: state(past),
        };
        self.past.iter().rev().map(step).collect()
    }

    pub fn begin(&mut self, journal: u64, way: Way, entry: Entry) {
        self.busy.insert(journal, (way, entry));
    }

    pub fn busy_with(&self, journal: u64) -> Option<(Way, Entry)> {
        self.busy.get(&journal).cloned()
    }

    /// The job that turned a step back has ended. `can_undo`: it has done something.
    pub fn end(&mut self, journal: u64, can_undo: bool, end: End) {
        let Some((way, mut entry)) = self.busy.remove(&journal) else {
            return;
        };
        if can_undo {
            entry.tried.push(journal);
        }
        if end == End::Cancelled {
            // The rest of it can still be turned back.
            self.give_back(way, entry);
        } else if entry.tried.is_empty() {
            // Nothing could be turned back, perhaps because of something that was done later. When that
            // is undone, this may work.
            entry.stuck = true;
            self.give_back(way, entry);
        } else {
            entry.stuck = false;
            if let Some(past) = self
                .past
                .iter_mut()
                .find(|past| past.number == entry.origin)
            {
                past.undone = way == Way::Undo;
            }
            entry.journals = std::mem::take(&mut entry.tried);
            let other = match way {
                Way::Undo => Way::Redo,
                Way::Redo => Way::Undo,
            };
            self.give_back(other, entry);
        }
    }

    /// Journals that a job at work still needs.
    pub fn in_use(&self) -> Vec<u64> {
        let entries = self.busy.values().map(|(_, entry)| entry);
        entries
            .flat_map(|entry| entry.journals.iter().chain(&entry.tried))
            .copied()
            .collect()
    }

    /// These journals are gone.
    pub fn forget(&mut self, gone: &[u64]) {
        if gone.is_empty() {
            return;
        }
        self.past.retain(|past| !gone.contains(&past.number));
        for list in [&mut self.undo, &mut self.redo] {
            list.retain(|entry| {
                let mut needed = entry.journals.iter().chain(&entry.tried);
                !needed.any(|journal| gone.contains(journal))
            });
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn peek(number: u64, kind: JobKind, undoes: Option<u64>, end: Option<End>) -> Peek {
        Peek {
            number,
            header: Header {
                kind,
                token: String::new(),
                started: 0,
                items: number,
                first_name: OsString::new(),
                undoes,
                boot: String::new(),
            },
            first: None,
            end,
            can_undo: true,
        }
    }

    fn journals(list: &[Entry]) -> Vec<&[u64]> {
        list.iter().map(|entry| &entry.journals[..]).collect()
    }

    #[test]
    fn undo_and_redo_go_back_and_forth() {
        let done = Some(End::Done);
        let mut past = vec![
            peek(1, JobKind::Copy, None, done),
            peek(2, JobKind::Move, None, done),
            peek(3, JobKind::Undo, Some(2), done),
        ];
        let history = History::of(&past);
        assert_eq!(journals(&history.undo), [[1]]);
        assert_eq!(journals(&history.redo), [[3]]);
        assert_eq!(history.label(Way::Redo).unwrap().kind, JobKind::Move);

        past.push(peek(4, JobKind::Redo, Some(3), done));
        let history = History::of(&past);
        assert_eq!(journals(&history.undo), [[1], [4]]);
        assert!(history.redo.is_empty());
        assert_eq!(history.label(Way::Undo).unwrap().items, 2);

        past.push(peek(5, JobKind::Undo, Some(4), done));
        past.push(peek(6, JobKind::Trash, None, done));
        let mut history = History::of(&past);
        assert_eq!(journals(&history.undo), [[1], [6]]);
        assert!(history.redo.is_empty(), "a new job ends the way forward");
        history.forget(&[1]);
        assert_eq!(journals(&history.undo), [[6]]);
    }

    #[test]
    fn a_cancelled_undo_can_be_completed_and_repeated_as_one() {
        let done = Some(End::Done);
        let mut past = vec![
            peek(1, JobKind::Copy, None, done),
            peek(2, JobKind::Undo, Some(1), Some(End::Cancelled)),
        ];
        let history = History::of(&past);
        assert_eq!(history.undo[0].tried, [2]);
        assert!(history.redo.is_empty());

        past.push(peek(3, JobKind::Undo, Some(1), done));
        let history = History::of(&past);
        assert!(history.undo.is_empty());
        assert_eq!(journals(&history.redo), [[2, 3]]);
    }

    #[test]
    fn an_interrupted_undo_keeps_its_step() {
        let past = [
            peek(1, JobKind::Copy, None, Some(End::Done)),
            peek(2, JobKind::Undo, Some(1), None),
        ];
        let history = History::of(&past);
        assert!(history.undo.is_empty() && history.redo.is_empty());
        assert_eq!(history.busy_with(2).unwrap().1.journals, [1]);
        assert_eq!(history.in_use(), [1]);
    }

    #[test]
    fn a_step_that_is_stuck_does_not_hold_up_the_others() {
        let done = Some(End::Done);
        let mut useless = peek(4, JobKind::Undo, Some(3), Some(End::Failed));
        useless.can_undo = false;
        let past = [
            peek(1, JobKind::Copy, None, done),
            peek(2, JobKind::Move, None, done),
            peek(3, JobKind::Rename, None, done),
            useless,
        ];
        let mut history = History::of(&past);
        assert_eq!(history.label(Way::Undo).unwrap().kind, JobKind::Move);
        let states = |history: &History| -> Vec<_> {
            let steps = history.steps();
            steps.iter().map(|step| (step.id, step.state)).collect()
        };
        let all = [
            (3, StepState::CanUndo),
            (2, StepState::CanUndo),
            (1, StepState::CanUndo),
        ];
        assert_eq!(states(&history), all);
        let stuck = history.take(Way::Undo, Some(3)).unwrap();
        history.begin(5, Way::Undo, stuck);
        assert_eq!(states(&history)[0], (3, StepState::Busy));
        history.end(5, true, End::Done);
        assert_eq!(states(&history)[0], (3, StepState::CanRedo));
        assert_eq!(history.take(Way::Undo, Some(3)), None);
        assert_eq!(history.take(Way::Undo, None).unwrap().journals, [2]);
    }

    #[test]
    fn a_step_in_the_middle_is_undone_and_keeps_its_place() {
        let done = Some(End::Done);
        let mut past = vec![
            peek(1, JobKind::Copy, None, done),
            peek(2, JobKind::Move, None, done),
            peek(3, JobKind::Trash, None, done),
            peek(4, JobKind::Undo, Some(2), Some(End::Cancelled)),
        ];
        assert_eq!(journals(&History::of(&past).undo), [[1], [2], [3]]);
        past.push(peek(5, JobKind::Undo, Some(2), done));
        let history = History::of(&past);
        assert_eq!(journals(&history.undo), [[1], [3]]);
        assert_eq!(history.steps()[1].state, StepState::CanRedo);
        past.push(peek(6, JobKind::Copy, None, done));
        let mut history = History::of(&past);
        assert_eq!(history.steps()[2].state, StepState::Undone);
        history.forget(&[2]);
        assert_eq!(history.steps().len(), 3);
    }
}
