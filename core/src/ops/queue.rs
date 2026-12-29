//! Which job may use a disk. Two copies on one disk at the same time take longer than one after the
//! other, and on a disk with moving parts much longer. Copies on different disks do not disturb each
//! other.

use std::sync::{Condvar, Mutex, MutexGuard, PoisonError};

use super::types::JobId;
use super::volume::Disk;

/// The jobs that use a disk or want one, in the order in which they were started.
#[derive(Debug, Default)]
pub struct Queue {
    entries: Mutex<Vec<Entry>>,
    wake: Condvar,
}

#[derive(Debug)]
struct Entry {
    job: JobId,
    disks: Vec<Disk>,
    working: bool,
}

/// What a waiting job should do now.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Wish {
    Wait,
    /// A person wants it to start, whatever the disk is doing.
    StartNow,
    /// It was paused, cancelled, or the program ends.
    GiveUp,
}

impl Queue {
    fn lock(&self) -> MutexGuard<'_, Vec<Entry>> {
        self.entries.lock().unwrap_or_else(PoisonError::into_inner)
    }

    /// Waits until no other job uses one of these disks and no earlier one waits for them. `false` if
    /// the job gave up.
    ///
    /// `waits` hears the name of the disk, `wish` is asked each time something changed.
    pub fn enter(
        &self,
        job: JobId,
        disks: &[Disk],
        mut waits: impl FnMut(&str),
        wish: impl Fn() -> Wish,
    ) -> bool {
        let mut entries = self.lock();
        let place = entries.partition_point(|entry| entry.job < job);
        entries.insert(
            place,
            Entry {
                job,
                disks: disks.to_vec(),
                working: false,
            },
        );
        loop {
            let wish = wish();
            if wish == Wish::GiveUp {
                entries.retain(|entry| entry.job != job);
                self.wake.notify_all();
                return false;
            }
            let busy = match wish {
                Wish::StartNow => None,
                _ => busy_disk(&entries, job, disks),
            };
            let Some(disk) = busy else {
                for entry in entries.iter_mut().filter(|entry| entry.job == job) {
                    entry.working = true;
                }
                return true;
            };
            waits(&disk);
            entries = self
                .wake
                .wait(entries)
                .unwrap_or_else(PoisonError::into_inner);
        }
    }

    pub fn leave(&self, job: JobId) {
        self.lock().retain(|entry| entry.job != job);
        self.wake.notify_all();
    }

    /// Lets every waiting job ask again what it should do.
    pub fn look_again(&self) {
        // With the lock, so that nobody misses it between asking and falling asleep.
        drop(self.lock());
        self.wake.notify_all();
    }
}

fn busy_disk(entries: &[Entry], job: JobId, disks: &[Disk]) -> Option<String> {
    entries
        .iter()
        .filter(|other| other.job != job && (other.working || other.job < job))
        .find_map(|other| {
            let shared = |disk: &&Disk| other.disks.iter().any(|used| used.id == disk.id);
            disks.iter().find(shared).map(|disk| disk.name.clone())
        })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn disks(ids: &str) -> Vec<Disk> {
        ids.chars()
            .map(|id| Disk {
                id: id.to_string(),
                name: format!("disk {id}"),
            })
            .collect()
    }

    fn entry(job: u64, ids: &str, working: bool) -> Entry {
        Entry {
            job: JobId(job),
            disks: disks(ids),
            working,
        }
    }

    #[test]
    fn one_disk_serves_one_job_and_the_earlier_one_first() {
        let entries = [
            entry(1, "ab", true),
            entry(2, "b", false),
            entry(3, "c", false),
            entry(4, "cd", false),
        ];
        let busy = |job, ids| busy_disk(&entries, JobId(job), &disks(ids));
        assert_eq!(busy(2, "b").as_deref(), Some("disk b"));
        assert_eq!(busy(3, "c"), None);
        assert_eq!(busy(4, "cd").as_deref(), Some("disk c"));
        assert_eq!(busy(5, "e"), None);
        // A later job that works already keeps the disk.
        assert_eq!(busy(0, "a").as_deref(), Some("disk a"));
    }

    #[test]
    fn giving_up_leaves_no_trace() {
        let queue = Queue::default();
        let nothing = |_: &str| {};
        assert!(queue.enter(JobId(1), &disks("a"), nothing, || Wish::Wait));
        assert!(!queue.enter(JobId(2), &disks("a"), nothing, || Wish::GiveUp));
        assert!(queue.enter(JobId(3), &disks("a"), nothing, || Wish::StartNow));
        assert_eq!(queue.lock().len(), 2);
        queue.leave(JobId(1));
        queue.leave(JobId(3));
        assert!(queue.lock().is_empty());
    }
}
