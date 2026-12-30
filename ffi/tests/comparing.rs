//! The C interface of the comparison, called the way a foreign caller would call it.

use std::fs;
use std::path::{Path, PathBuf};
use std::ptr::{null, null_mut};
use std::slice;
use std::thread;
use std::time::Duration;

use native_commander::*;
use tempfile::tempdir;

fn bytes(path: &Path) -> &[u8] {
    path.as_os_str().as_encoded_bytes()
}

/// # Safety
/// `comparison` is living.
unsafe fn finished(comparison: *const NcComparison) -> NcComparisonView {
    loop {
        // SAFETY: promised by the caller.
        let view = unsafe { nc_comparison_view(comparison) };
        if !view.running {
            return view;
        }
        thread::sleep(Duration::from_millis(1));
    }
}

#[test]
fn a_comparison_leads_to_a_copy() {
    let temp = tempdir().unwrap();
    // macOS has a link on the way to its temporary files, and the core follows it.
    let root = temp.path().canonicalize().unwrap();
    let place = |path: &str| root.join(path);
    for (path, text) in [
        ("l/sub/new", "new"),
        ("l/both", "b"),
        ("r/both", "bb"),
        ("r/old", ""),
    ] {
        fs::create_dir_all(place(path).parent().unwrap()).unwrap();
        fs::write(place(path), text).unwrap();
    }
    fs::create_dir(place("r/sub")).unwrap();
    let (left, right, state) = (place("l"), place("r"), place("state"));
    let (left, right, state) = (bytes(&left), bytes(&right), bytes(&state));
    // SAFETY: all texts and numbers are readable and live long enough, and everything is freed once.
    unsafe {
        let mut error = std::mem::zeroed::<NcError>();
        let start = |right: &[u8], error: &mut NcError| {
            nc_comparison_start(
                left.as_ptr(),
                left.len(),
                right.as_ptr(),
                right.len(),
                false,
                null(),
                0,
                error,
            )
        };
        assert!(start(left, &mut error).is_null());
        assert_eq!(error.code, 4);
        let comparison = start(right, &mut error);
        assert!(!comparison.is_null() && error.code == 0);
        let view = finished(comparison);
        assert!(view.matched);
        assert_eq!(view.files, [2, 2]);
        assert_eq!(view.differences.iter().sum::<u64>(), 3);

        assert_eq!(nc_comparison_show(comparison, 0b110), 2);
        assert_eq!(nc_comparison_count(comparison), 2);
        let lines = nc_comparison_lines(comparison, 0, 10);
        let found = slice::from_raw_parts((*lines).lines, (*lines).count);
        let text = |text: NcText| slice::from_raw_parts(text.bytes, text.length).to_vec();
        assert_eq!(
            (found[0].difference, text(found[0].below)),
            (2, b"old".to_vec())
        );
        assert_eq!(text(found[1].below), b"sub/new");
        assert!(found[1].left.is_there && found[1].left.size == 3 && !found[1].right.is_there);
        nc_comparison_lines_free(lines);

        assert!(!nc_comparison_arrange(comparison, 3, true));
        assert!(nc_comparison_arrange(comparison, 0, true));
        let unwanted = nc_comparison_unwanted(comparison, 1);
        let old = place("r/old");
        assert_eq!(
            slice::from_raw_parts(unwanted.data, unwanted.length),
            bytes(&old)
        );
        nc_bytes_free(unwanted);
        assert!(nc_comparison_wish_next(comparison, 0));
        assert_eq!(nc_comparison_wish(comparison, [0, 1, 7].as_ptr(), 3, 1), 1);
        assert_eq!(nc_comparison_wish(comparison, [0].as_ptr(), 1, 9), 0);
        assert!(nc_comparison_unwanted(comparison, 1).data.is_null());

        let engine = nc_engine_new(
            state.as_ptr(),
            state.len(),
            state.as_ptr(),
            state.len(),
            None,
            null_mut(),
            &mut error,
        );
        assert!(!engine.is_null());
        assert_eq!(nc_comparison_plan(engine, comparison, 0, 1, &mut error), 0);
        assert_eq!(error.code, 4);
        assert_eq!(nc_comparison_plan(engine, null(), 1, 1, &mut error), 0);
        let plan = nc_comparison_plan(engine, comparison, 1, 1, &mut error);
        assert_ne!(plan, 0);
        assert_ne!(nc_plan_start(engine, plan), 0);
        let wanted: PathBuf = place("r/sub/new");
        for _ in 0..5000 {
            if fs::read(&wanted).is_ok_and(|text| text == b"new") {
                break;
            }
            thread::sleep(Duration::from_millis(1));
        }
        assert_eq!(fs::read(&wanted).unwrap(), b"new");
        nc_engine_free(engine);
        nc_comparison_free(comparison);

        // Without a comparison nothing happens.
        assert!(!nc_comparison_view(null()).running);
        assert_eq!(nc_comparison_count(null()), 0);
        assert!(nc_comparison_lines(null(), 0, 1).is_null());
        nc_comparison_free(null_mut());
    }
}
