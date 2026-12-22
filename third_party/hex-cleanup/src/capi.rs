//! UTF-8 C interface. Rust errors and panics become C error results.
use crate::{dictation::cleanup::v2::Model, install, speakers::CampPlus};
use std::{
    ffi::{CStr, CString, c_char, c_int, c_uint},
    panic::{AssertUnwindSafe, catch_unwind},
    path::Path,
    ptr,
    time::{Duration, Instant},
};

pub struct HexCleanup(Model);

#[repr(C)]
pub struct HexCleanupOptions {
    punctuated: c_int,
    remove_fillers: c_int,
    write_digits: c_int,
    protected_terms: *const *const c_char,
    protected_count: usize,
    deadline_ms: c_uint,
}

fn ffi<T>(error: *mut *mut c_char, failure: T, operation: impl FnOnce() -> Result<T, String>) -> T {
    // All non-null output pointers must be writable and owned by the caller.
    if !error.is_null() {
        unsafe { *error = ptr::null_mut() };
    }
    let message = match catch_unwind(AssertUnwindSafe(operation)) {
        Ok(Ok(value)) => return value,
        Ok(Err(message)) => message,
        Err(_) => "The model panicked".into(),
    };
    if !error.is_null() {
        // A filesystem diagnostic can contain NULs from an invalid input.
        let message = CString::new(message).unwrap_or_default();
        unsafe { *error = message.into_raw() };
    }
    failure
}

unsafe fn utf8<'a>(input: *const c_char, name: &str) -> Result<&'a str, String> {
    if input.is_null() {
        return Err(format!("{name} is null"));
    }
    unsafe { CStr::from_ptr(input) }
        .to_str()
        .map_err(|error| format!("{name} is not UTF-8: {error}"))
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn hex_cleanup_load(
    model_dir: *const c_char,
    error: *mut *mut c_char,
) -> *mut HexCleanup {
    ffi(error, ptr::null_mut(), || {
        let dir = unsafe { utf8(model_dir, "model directory") }?;
        let model = Model::load(Path::new(dir))?;
        Ok(Box::into_raw(Box::new(HexCleanup(model))))
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn hex_cleanup_run(
    model: *mut HexCleanup,
    text: *const c_char,
    options: *const HexCleanupOptions,
    out: *mut *mut c_char,
    error: *mut *mut c_char,
) -> c_int {
    ffi(error, 1, || {
        if out.is_null() {
            return Err("output is null".into());
        }
        unsafe { *out = ptr::null_mut() };
        let model = unsafe { model.as_mut() }.ok_or("model handle is null")?;
        let text = unsafe { utf8(text, "text") }?;
        let options = unsafe { options.as_ref() }.ok_or("options are null")?;
        let deadline = Instant::now() + Duration::from_millis(options.deadline_ms.into());
        let mut terms = Vec::new();
        if options.protected_count != 0 {
            if options.protected_terms.is_null() {
                return Err("protected terms are null".into());
            }
            for &term in unsafe {
                std::slice::from_raw_parts(options.protected_terms, options.protected_count)
            } {
                terms.push(unsafe { utf8(term, "protected term") }?);
            }
        }
        let result = model.0.run(
            text,
            options.punctuated != 0,
            options.remove_fillers != 0,
            options.write_digits != 0,
            &terms,
            deadline,
        )?;
        let result = CString::new(result).map_err(|error| error.to_string())?;
        unsafe { *out = result.into_raw() };
        Ok(0)
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn hex_cleanup_install(
    zip_path: *const c_char,
    dest_dir: *const c_char,
    error: *mut *mut c_char,
) -> c_int {
    ffi(error, 1, || {
        let zip = unsafe { utf8(zip_path, "ZIP path") }?;
        let dest = unsafe { utf8(dest_dir, "destination directory") }?;
        install::install(Path::new(zip), Path::new(dest))?;
        Ok(0)
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn hex_cleanup_free(model: *mut HexCleanup) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if !model.is_null() {
            drop(unsafe { Box::from_raw(model) });
        }
    }));
}

pub struct HexVoices(CampPlus);

#[unsafe(no_mangle)]
pub unsafe extern "C" fn hex_voices_load(
    model_file: *const c_char,
    error: *mut *mut c_char,
) -> *mut HexVoices {
    ffi(error, ptr::null_mut(), || {
        let file = unsafe { utf8(model_file, "model file") }?;
        let model = CampPlus::from_path(Path::new(file))?;
        Ok(Box::into_raw(Box::new(HexVoices(model))))
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn hex_voices_size(voices: *const HexVoices) -> usize {
    unsafe { voices.as_ref() }.map_or(0, |voices| voices.0.dim())
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn hex_voices_embed(
    voices: *const HexVoices,
    samples: *const f32,
    count: usize,
    out: *mut f32,
) -> c_int {
    ffi(ptr::null_mut(), 1, || {
        let voices = unsafe { voices.as_ref() }.ok_or("voices handle is null")?;
        if samples.is_null() || out.is_null() {
            return Err("samples or output is null".into());
        }
        let samples = unsafe { std::slice::from_raw_parts(samples, count) };
        let voice = voices.0.embed(samples).ok_or("too little speech")?;
        unsafe { ptr::copy_nonoverlapping(voice.as_ptr(), out, voice.len()) };
        Ok(0)
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn hex_voices_free(voices: *mut HexVoices) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if !voices.is_null() {
            drop(unsafe { Box::from_raw(voices) });
        }
    }));
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn hex_cleanup_free_string(text: *mut c_char) {
    let _ = catch_unwind(|| {
        if !text.is_null() {
            drop(unsafe { CString::from_raw(text) });
        }
    });
}

#[cfg(test)]
mod tests;
