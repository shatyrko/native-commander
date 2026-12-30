//! The part of the C interface that compares two folders.

use std::mem::{offset_of, size_of};
use std::ptr;
use std::slice;

use nc_core::ops::{Comparing, Course, Differences, Fact, Hand, Line, Overview, Tally, Wish};

use super::{NcEngine, check_of, command, path, report};
use crate::bytes;
use crate::error::NcError;
use crate::guard::guarded;
use crate::marks::NcBytes;

use super::types::NcText;

/// Two folders that are compared. C code sees only a pointer to it.
pub struct NcComparison(Differences);

/// What one side of a line is.
#[derive(Clone, Copy, Debug, Default)]
#[repr(C)]
#[allow(missing_docs)] // The header describes every field, here and below.
pub struct NcSide {
    pub size: u64,
    pub files: u64,
    pub modified: i64,
    pub kind: u8,
    pub is_there: bool,
}

/// One thing that is in at least one of the folders.
#[derive(Clone, Copy, Debug)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcComparisonLine {
    pub below: NcText,
    pub left: NcSide,
    pub right: NcSide,
    pub difference: u8,
    pub wish: u8,
    pub is_open: bool,
}

/// Some lines. The array and the texts belong to it.
#[derive(Debug)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcComparisonLines {
    pub lines: *const NcComparisonLine,
    pub count: usize,
}

/// How many lines, and how much is in them.
#[derive(Clone, Copy, Debug, Default)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcTally {
    pub lines: u64,
    pub files: u64,
    pub bytes: u64,
}

/// How far a comparison is.
#[derive(Clone, Copy, Debug, Default)]
#[repr(C)]
#[allow(missing_docs)]
pub struct NcComparisonView {
    pub files: [u64; 2],
    pub to_read: u64,
    pub read: u64,
    pub differences: [u64; 8],
    pub wishes: [NcTally; 5],
    pub newer_lost: u64,
    pub version: u64,
    pub running: bool,
    pub matched: bool,
}

/// What [`NcComparisonLines`] points into.
#[repr(C)]
struct Kept {
    view: NcComparisonLines,
    lines: Box<[NcComparisonLine]>,
    found: Vec<Line>,
}

const _: () = {
    use nc_core::ops::Difference as D;
    assert!(offset_of!(Kept, view) == 0);
    assert!(size_of::<NcSide>() == 32 && size_of::<NcComparisonLine>() == 88);
    assert!(offset_of!(NcComparisonLine, difference) == 80);
    assert!(size_of::<NcComparisonView>() == 240);
    assert!(offset_of!(NcComparisonView, newer_lost) == 216);
    assert!(D::Same as u8 == 0 && D::OnlyLeft as u8 == 1 && D::OnlyRight as u8 == 2);
    assert!(D::LeftNewer as u8 == 3 && D::RightNewer as u8 == 4 && D::Different as u8 == 5);
    assert!(D::Kinds as u8 == 6 && D::Unreadable as u8 == 7);
};

impl From<Option<Fact>> for NcSide {
    fn from(fact: Option<Fact>) -> Self {
        fact.map_or_else(Self::default, |fact| Self {
            size: fact.size,
            files: fact.files,
            modified: fact.modified.seconds,
            kind: fact.kind as u8,
            is_there: true,
        })
    }
}

impl From<Tally> for NcTally {
    fn from(tally: Tally) -> Self {
        Self {
            lines: tally.lines,
            files: tally.files,
            bytes: tally.bytes,
        }
    }
}

impl From<Overview> for NcComparisonView {
    fn from(overview: Overview) -> Self {
        Self {
            files: overview.files,
            to_read: overview.contents.0,
            read: overview.contents.1,
            differences: overview.differences,
            wishes: overview.wishes.map(NcTally::from),
            newer_lost: overview.newer_lost,
            version: overview.version,
            running: overview.is_running,
            matched: overview.is_matched,
        }
    }
}

fn wish_of(number: u32) -> Option<Wish> {
    [
        Wish::Nothing,
        Wish::ToRight,
        Wish::ToLeft,
        Wish::DeleteLeft,
        Wish::DeleteRight,
    ]
    .get(number as usize)
    .copied()
}

fn hand_of(number: u32) -> Option<Hand> {
    [Hand::Left, Hand::Right].get(number as usize).copied()
}

/// Runs `ask` on a comparison, or returns the usual value for a null pointer or after a panic.
///
/// # Safety
/// `comparison` is null or living.
unsafe fn ask<T: Default>(
    comparison: *const NcComparison,
    ask: impl FnOnce(&Differences) -> T,
) -> T {
    // SAFETY: promised by the caller.
    match unsafe { comparison.as_ref() } {
        Some(comparison) => guarded(T::default(), || ask(&comparison.0)),
        None => T::default(),
    }
}

/// Begins to compare two folders.
///
/// # Safety
/// The texts are null or point to that many readable bytes. `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_comparison_start(
    left: *const u8,
    left_length: usize,
    right: *const u8,
    right_length: usize,
    contents: bool,
    without: *const u8,
    without_length: usize,
    error: *mut NcError,
) -> *mut NcComparison {
    let start = || {
        // SAFETY: the caller promises that the bytes are readable.
        let (left, right, without) = unsafe {
            (
                path(left, left_length),
                path(right, right_length),
                bytes(without, without_length),
            )
        };
        let without = String::from_utf8_lossy(without).into_owned();
        let differences = Differences::start(left, right, Comparing { contents, without })?;
        Ok(Box::into_raw(Box::new(NcComparison(differences))))
    };
    // SAFETY: the same promise.
    unsafe { report(ptr::null_mut(), error, start) }
}

/// Ends the comparing and frees it.
///
/// # Safety
/// `comparison` is null or came from [`nc_comparison_start`], was not freed before, and no other thread
/// uses it.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_comparison_free(comparison: *mut NcComparison) {
    guarded((), || {
        if !comparison.is_null() {
            // SAFETY: the pointer came from `Box::into_raw`, and the caller frees it only once.
            drop(unsafe { Box::from_raw(comparison) });
        }
    });
}

/// How far it is.
///
/// # Safety
/// `comparison` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_comparison_view(comparison: *const NcComparison) -> NcComparisonView {
    // SAFETY: the same promise.
    unsafe { ask(comparison, |differences| differences.overview().into()) }
}

/// Which differences are shown.
///
/// # Safety
/// `comparison` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_comparison_show(comparison: *const NcComparison, mask: u32) -> usize {
    let show = |differences: &Differences| {
        differences.show(mask);
        differences.count()
    };
    // SAFETY: the same promise.
    unsafe { ask(comparison, show) }
}

/// How many lines are shown.
///
/// # Safety
/// `comparison` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_comparison_count(comparison: *const NcComparison) -> usize {
    // SAFETY: the same promise.
    unsafe { ask(comparison, Differences::count) }
}

/// Some of the lines that are shown.
///
/// # Safety
/// `comparison` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_comparison_lines(
    comparison: *const NcComparison,
    from: usize,
    count: usize,
) -> *mut NcComparisonLines {
    // SAFETY: the same promise.
    let Some(comparison) = (unsafe { comparison.as_ref() }) else {
        return ptr::null_mut();
    };
    guarded(ptr::null_mut(), || {
        let found = comparison.0.lines(from, count);
        // The texts stay where they are when the lines move into the box.
        let line = |line: &Line| NcComparisonLine {
            below: line.below.as_path().into(),
            left: line.left.into(),
            right: line.right.into(),
            difference: line.difference as u8,
            wish: line.wish as u8,
            is_open: line.is_open,
        };
        let lines: Box<[NcComparisonLine]> = found.iter().map(line).collect();
        let view = NcComparisonLines {
            lines: lines.as_ptr(),
            count: lines.len(),
        };
        Box::into_raw(Box::new(Kept { view, lines, found })).cast()
    })
}

/// Frees lines.
///
/// # Safety
/// `lines` is null or came from [`nc_comparison_lines`] and was not freed before.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_comparison_lines_free(lines: *mut NcComparisonLines) {
    guarded((), || {
        if !lines.is_null() {
            // SAFETY: the pointer came from a box of `Kept`, whose first field is the view.
            let kept = unsafe { Box::from_raw(lines.cast::<Kept>()) };
            let Kept { lines, found, .. } = *kept;
            drop((lines, found));
        }
    });
}

/// New first wishes for all lines.
///
/// # Safety
/// `comparison` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_comparison_arrange(
    comparison: *const NcComparison,
    course: u32,
    mirror: bool,
) -> bool {
    let arrange = |differences: &Differences| {
        let courses = [Course::ToRight, Course::BothWays, Course::ToLeft];
        let course = courses.get(course as usize);
        course
            .map(|&course| differences.arrange(course, mirror))
            .is_some()
    };
    // SAFETY: the same promise.
    unsafe { ask(comparison, arrange) }
}

/// A wish for some of the shown lines.
///
/// # Safety
/// `comparison` is null or living. `lines` is null or points to `count` readable numbers.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_comparison_wish(
    comparison: *const NcComparison,
    lines: *const usize,
    count: usize,
    wish: u32,
) -> usize {
    let change = |differences: &Differences| {
        let (false, Some(wish)) = (lines.is_null(), wish_of(wish)) else {
            return 0;
        };
        // SAFETY: not null, and the caller promises that there are so many.
        differences.wish(unsafe { slice::from_raw_parts(lines, count) }, wish)
    };
    // SAFETY: the same promise.
    unsafe { ask(comparison, change) }
}

/// The next wish that a shown line can have.
///
/// # Safety
/// `comparison` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_comparison_wish_next(
    comparison: *const NcComparison,
    line: usize,
) -> bool {
    // SAFETY: the same promise.
    unsafe { ask(comparison, |it| it.wish_next(line).is_some()) }
}

/// What is to go away on one side.
///
/// # Safety
/// `comparison` is null or living.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_comparison_unwanted(
    comparison: *const NcComparison,
    hand: u32,
) -> NcBytes {
    let list = |differences: &Differences| {
        let paths = hand_of(hand).map(|hand| differences.unwanted(hand));
        let mut list = Vec::new();
        for path in paths.unwrap_or_default() {
            if !list.is_empty() {
                list.push(0);
            }
            list.extend_from_slice(path.as_os_str().as_encoded_bytes());
        }
        list
    };
    // SAFETY: the same promise.
    NcBytes::new(unsafe { ask(comparison, list) })
}

/// Plans to copy what is wanted on one side.
///
/// # Safety
/// `engine` is null or a living engine, `comparison` is null or living. `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_comparison_plan(
    engine: *mut NcEngine,
    comparison: *const NcComparison,
    hand: u32,
    check: u32,
    error: *mut NcError,
) -> u64 {
    // SAFETY: the caller promises that it is null or living.
    let comparison = unsafe { comparison.as_ref() };
    let plan = |engine: &nc_core::ops::Engine| {
        let comparison = comparison.ok_or("nothing was compared")?;
        let hand = hand_of(hand).ok_or("neither left nor right")?;
        let check = u8::try_from(check).ok().and_then(check_of);
        let check = check.ok_or("nobody knows this way to check")?;
        Ok(engine.plan_differences(&comparison.0, hand, check)?.0)
    };
    // SAFETY: the same promises.
    unsafe { command(engine, 0, error, plan) }
}
