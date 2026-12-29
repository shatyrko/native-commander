use std::panic::{AssertUnwindSafe, catch_unwind};

/// Runs `work` and returns `otherwise` if it panics: unwinding into C or Swift code is undefined.
///
/// The panic message still goes to the standard error output.
pub fn guarded<T>(otherwise: T, work: impl FnOnce() -> T) -> T {
    // A listing whose change was interrupted may show wrong rows, but it stays safe to read and to
    // free. The header tells callers to free it.
    match catch_unwind(AssertUnwindSafe(work)) {
        Ok(result) => result,
        Err(payload) => {
            // What was thrown may panic again while it is dropped. Nothing is thrown a third time.
            if let Err(again) = catch_unwind(AssertUnwindSafe(|| drop(payload))) {
                std::mem::forget(again);
            }
            otherwise
        }
    }
}

#[cfg(test)]
mod tests {
    use super::guarded;

    #[test]
    fn a_panic_becomes_the_other_value() {
        assert_eq!(guarded(1, || 2), 2);
        assert_eq!(guarded(1, || panic!("expected in this test")), 1);
    }

    #[test]
    fn a_panic_that_panics_again_does_not_get_out() {
        struct Trouble;
        impl Drop for Trouble {
            fn drop(&mut self) {
                panic!("also expected in this test");
            }
        }
        assert_eq!(guarded(1, || std::panic::panic_any(Trouble)), 1);
    }
}
