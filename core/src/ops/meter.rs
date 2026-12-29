//! How fast a job is, and the bell that tells the window about changes.

use std::collections::VecDeque;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Condvar, Mutex, PoisonError};
use std::time::{Duration, Instant};

/// The speed is the mean over this long.
const MEMORY: Duration = Duration::from_secs(6);
const STEP: Duration = Duration::from_millis(250);
/// Nothing is said about the speed before this much is known.
const FIRST_GUESS: Duration = Duration::from_millis(900);
/// Making a file costs about as much time as writing this many bytes. Without it, the remaining time of
/// a job with small files after large ones would be far off.
const FILE_COSTS: u64 = 64 << 10;

/// How much was done when.
#[derive(Debug, Default)]
pub struct Meter {
    /// Time, bytes, and bytes with the cost of files.
    seen: VecDeque<(Instant, u64, u64)>,
}

impl Meter {
    /// Hears how much is done. May be called at any time and as often as anybody likes.
    pub fn tick(&mut self, now: Instant, bytes: u64, files: u64) {
        let work = bytes.saturating_add(files.saturating_mul(FILE_COSTS));
        if self
            .seen
            .back()
            .is_some_and(|last| now.saturating_duration_since(last.0) < STEP)
        {
            return;
        }
        self.seen.push_back((now, bytes, work));
        while self.seen.len() > 2
            && self
                .seen
                .front()
                .is_some_and(|first| now.saturating_duration_since(first.0) > MEMORY)
        {
            self.seen.pop_front();
        }
    }

    /// Time that passes now does not count, because the job stands still on purpose.
    pub fn forget(&mut self) {
        self.seen.clear();
    }

    fn known(&self) -> Option<(Duration, u64, u64)> {
        let (first, last) = (self.seen.front()?, self.seen.back()?);
        let passed = last.0.saturating_duration_since(first.0);
        (passed >= FIRST_GUESS).then(|| {
            (
                passed,
                last.1.saturating_sub(first.1),
                last.2.saturating_sub(first.2),
            )
        })
    }

    /// Bytes per second, or 0 while that is unknown.
    pub fn speed(&self) -> u64 {
        self.known()
            .map_or(0, |(passed, bytes, _)| per_second(bytes, passed) as u64)
    }

    /// How long the rest will take.
    pub fn remaining(&self, bytes: u64, files: u64) -> Option<Duration> {
        let (passed, _, work) = self.known()?;
        let left = bytes.saturating_add(files.saturating_mul(FILE_COSTS));
        let speed = per_second(work, passed);
        // Longer than a month means that nothing moves.
        let seconds = left as f64 / speed;
        (speed > 0.0 && seconds < 2_592_000.0).then(|| Duration::from_secs_f64(seconds))
    }
}

fn per_second(amount: u64, passed: Duration) -> f64 {
    amount as f64 / passed.as_secs_f64().max(0.001)
}

/// Tells the window that something changed, at most about twenty times in a second.
#[derive(Debug, Default)]
pub struct Bell {
    rung: AtomicBool,
    /// Whether the thread should end.
    stop: Mutex<bool>,
    wake: Condvar,
}

const PAUSE: Duration = Duration::from_millis(50);

impl Bell {
    /// Something changed. Cheap enough to be called for every file.
    pub fn ring(&self) {
        if !self.rung.swap(true, Ordering::AcqRel) {
            // With the lock, so that the thread cannot miss it between looking and falling asleep.
            drop(self.stop.lock().unwrap_or_else(PoisonError::into_inner));
            self.wake.notify_all();
        }
    }

    pub fn stop(&self) {
        *self.stop.lock().unwrap_or_else(PoisonError::into_inner) = true;
        self.wake.notify_all();
    }

    /// The work of the thread that calls `notify`. Ends after [`Bell::stop`].
    ///
    /// The first change is told at once. Changes during the pause are told together after it, so the
    /// last one always arrives.
    pub fn listen(&self, notify: &(dyn Fn() + Send + Sync)) {
        let mut stop = self.stop.lock().unwrap_or_else(PoisonError::into_inner);
        loop {
            while !*stop && !self.rung.load(Ordering::Acquire) {
                stop = self.wake.wait(stop).unwrap_or_else(PoisonError::into_inner);
            }
            if *stop {
                return;
            }
            self.rung.store(false, Ordering::Release);
            drop(stop);
            notify();
            stop = self.stop.lock().unwrap_or_else(PoisonError::into_inner);
            let until = Instant::now() + PAUSE;
            while !*stop {
                let left = until.saturating_duration_since(Instant::now());
                if left.is_zero() {
                    break;
                }
                stop = self
                    .wake
                    .wait_timeout(stop, left)
                    .unwrap_or_else(PoisonError::into_inner)
                    .0;
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::Arc;
    use std::sync::atomic::AtomicU32;
    use std::thread;

    #[test]
    fn speed_and_remaining_time_follow_the_work() {
        let mut meter = Meter::default();
        let start = Instant::now();
        assert_eq!((meter.speed(), meter.remaining(1, 0)), (0, None));
        for second in 0..10_u64 {
            meter.tick(
                start + Duration::from_secs(second),
                second * 100_000_000,
                second,
            );
        }
        assert_eq!(meter.speed(), 100_000_000);
        let left = meter.remaining(1_000_000_000, 10).unwrap().as_secs_f64();
        assert!((left - 10.0).abs() < 0.1, "{left}");
        meter.forget();
        assert_eq!(meter.speed(), 0);
    }

    #[test]
    fn a_job_that_stands_still_has_no_remaining_time() {
        let mut meter = Meter::default();
        let start = Instant::now();
        for second in 0..10 {
            meter.tick(start + Duration::from_secs(second), 5, 1);
        }
        assert_eq!(meter.remaining(100, 1), None);
    }

    #[test]
    fn many_changes_are_told_seldom_and_the_last_one_is_never_lost() {
        let bell = Arc::new(Bell::default());
        let told = Arc::new(AtomicU32::new(0));
        let listener = thread::spawn({
            let (bell, told) = (bell.clone(), told.clone());
            move || {
                bell.listen(&move || {
                    told.fetch_add(1, Ordering::Relaxed);
                })
            }
        });
        let start = Instant::now();
        while start.elapsed() < Duration::from_millis(230) {
            bell.ring();
        }
        let busy = told.load(Ordering::Relaxed);
        assert!((1..=6).contains(&busy), "{busy}");
        // The last one is told after the pause. A busy machine may need much longer than that.
        let start = Instant::now();
        while bell.rung.load(Ordering::Relaxed) {
            assert!(start.elapsed() < Duration::from_secs(20), "it was lost");
            thread::sleep(Duration::from_millis(5));
        }
        bell.stop();
        listener.join().unwrap();
    }
}
