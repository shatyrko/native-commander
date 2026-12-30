//! Things in three dimensions, for C.

use std::ffi::c_void;
use std::mem::offset_of;
use std::ptr;
use std::slice;

use nc_documents::{Model, View, is_model};

use crate::archive::NcGoOn;
use crate::document::{path_of, tell};
use crate::error::NcError;
use crate::guard::guarded;

/// A model that was read. C code sees only a pointer to it.
#[derive(Debug)]
pub struct NcModel(Model);

/// From where somebody looks at it.
#[derive(Clone, Copy, Debug)]
#[repr(C)]
pub struct NcView {
    /// Around the upright axis, in radians.
    pub turn: f32,
    /// From above, in radians.
    pub tilt: f32,
    /// 1 shows the whole model.
    pub zoom: f32,
    /// How far the middle is moved to the right, in parts of the smaller side.
    pub shift_x: f32,
    /// The same downwards.
    pub shift_y: f32,
    /// For surfaces without a color, as `0xff_rr_gg_bb`.
    pub color: u32,
    /// Smooth edges.
    pub is_fine: bool,
}

const _: () = assert!(size_of::<NcView>() == 28 && offset_of!(NcView, is_fine) == 24);

/// Whether a file with this name can be a model.
///
/// # Safety
/// `path` is null or points to `path_length` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_model_is_name(path: *const u8, path_length: usize) -> bool {
    // SAFETY: the same promise.
    let path = unsafe { path_of(path, path_length) };
    guarded(false, || is_model(path))
}

/// Reads a model.
///
/// # Safety
/// `path` is null or points to `path_length` readable bytes. `go_on` is null or may be called with `context` until this
/// returns. `error` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_model_open(
    path: *const u8,
    path_length: usize,
    go_on: NcGoOn,
    context: *mut c_void,
    error: *mut NcError,
) -> *mut NcModel {
    // SAFETY: the same promise.
    let path = unsafe { path_of(path, path_length) };
    // SAFETY: the same promise.
    let mut ask = || go_on.is_none_or(|ask| unsafe { ask(context) });
    let read = || match Model::open(path, &mut ask) {
        Ok(model) => (Box::into_raw(Box::new(NcModel(model))), NcError::none()),
        Err(problem) => (ptr::null_mut(), NcError::from(&problem)),
    };
    let (model, report) = guarded((ptr::null_mut(), NcError::internal()), read);
    // SAFETY: the same promise.
    unsafe { tell(error, report) };
    model
}

/// How many triangles it has, and how large it is.
///
/// # Safety
/// `model` is null or alive. `size` is null or has room for three numbers.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_model_triangles(model: *const NcModel, size: *mut f32) -> usize {
    // SAFETY: the same promise.
    let model = unsafe { model.as_ref() };
    let (count, sides) = guarded((0, [0.0; 3]), || {
        model.map_or((0, [0.0; 3]), |model| (model.0.triangles(), model.0.size()))
    });
    if !size.is_null() {
        // SAFETY: the same promise.
        unsafe { ptr::copy_nonoverlapping(sides.as_ptr(), size, sides.len()) };
    }
    count
}

/// Draws it.
///
/// # Safety
/// `model` is null or alive, and `view` is null or readable. `pixels` is null or has room for `width * height` of them,
/// which nobody else uses until this returns.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_model_draw(
    model: *const NcModel,
    view: *const NcView,
    pixels: *mut u32,
    width: usize,
    height: usize,
) {
    let count = width.checked_mul(height).filter(|count| *count > 0);
    let (Some(count), false) = (count, pixels.is_null()) else {
        return;
    };
    // SAFETY: the same promise. They are written before they are used as numbers.
    let pixels = unsafe {
        ptr::write_bytes(pixels, 0, count);
        slice::from_raw_parts_mut(pixels, count)
    };
    // SAFETY: the same promises.
    let (model, view) = unsafe { (model.as_ref(), view.as_ref()) };
    if let (Some(model), Some(view)) = (model, view) {
        let view = View {
            turn: view.turn,
            tilt: view.tilt,
            zoom: view.zoom,
            shift: [view.shift_x, view.shift_y],
            color: view.color,
            is_fine: view.is_fine,
        };
        guarded((), || model.0.draw(&view, pixels, width));
    }
}

/// Frees a model.
///
/// # Safety
/// `model` is null or came from [`nc_model_open`] and was not freed before.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nc_model_free(model: *mut NcModel) {
    if !model.is_null() {
        // SAFETY: the same promise.
        guarded((), || drop(unsafe { Box::from_raw(model) }));
    }
}
