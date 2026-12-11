//! Exercises the public C interface with the published ONNX bundle.
use super::*;

struct ModelHandle(*mut HexCleanup);

impl Drop for ModelHandle {
    fn drop(&mut self) {
        unsafe { hex_cleanup_free(self.0) };
    }
}

fn take_string(ptr: *mut c_char) -> String {
    if ptr.is_null() {
        return String::new();
    }
    let text = unsafe { CStr::from_ptr(ptr) }
        .to_string_lossy()
        .into_owned();
    unsafe { hex_cleanup_free_string(ptr) };
    text
}

fn run(
    model: *mut HexCleanup,
    text: *const c_char,
    fillers: bool,
    digits: bool,
    protected: &[*const c_char],
) -> Result<String, String> {
    let options = HexCleanupOptions {
        punctuated: 0,
        remove_fillers: fillers.into(),
        write_digits: digits.into(),
        protected_terms: protected.as_ptr(),
        protected_count: protected.len(),
        deadline_ms: 1000,
    };
    let (mut out, mut error) = (ptr::null_mut(), ptr::null_mut());
    let status = unsafe { hex_cleanup_run(model, text, &options, &mut out, &mut error) };
    if status == 0 {
        assert!(error.is_null());
        Ok(take_string(out))
    } else {
        assert!(out.is_null());
        Err(take_string(error))
    }
}

#[test]
fn rejects_a_null_handle() {
    assert_eq!(
        run(ptr::null_mut(), c"words".as_ptr(), true, true, &[]).unwrap_err(),
        "model handle is null"
    );
}

#[test]
fn real_model_applies_rules_and_protects_terms() {
    let Ok(folder) = std::env::var("HEX_CLEANUP_MODEL_DIR") else {
        return;
    };
    let folder = CString::new(folder).unwrap();
    let mut error = ptr::null_mut();
    let model = ModelHandle(unsafe { hex_cleanup_load(folder.as_ptr(), &mut error) });
    assert!(!model.0.is_null(), "{}", take_string(error));
    assert_eq!(
        run(model.0, ptr::null(), true, true, &[]).unwrap_err(),
        "text is null"
    );

    let sample = c"so um can you send me the the numbers from last quarter before thursday no wait friday thanks";
    let cleaned = run(model.0, sample.as_ptr(), true, true, &[])
        .unwrap()
        .to_lowercase();
    let has_um = |text: &str| {
        text.split(|c: char| !c.is_alphabetic())
            .any(|word| word == "um")
    };
    assert!(
        !has_um(&cleaned) && !cleaned.contains("thursday"),
        "{cleaned}"
    );
    let kept = run(model.0, sample.as_ptr(), false, true, &[])
        .unwrap()
        .to_lowercase();
    assert!(has_um(&kept), "{kept}");

    let written = run(model.0, c"meet at four thirty".as_ptr(), true, false, &[]).unwrap();
    assert!(!written.contains(|c: char| c.is_ascii_digit()), "{written}");
    let protected = run(
        model.0,
        c"before thursday no wait friday for SPEECHER_BINDING_0".as_ptr(),
        true,
        true,
        &[c"thursday".as_ptr(), c"SPEECHER_BINDING_0".as_ptr()],
    )
    .unwrap();
    assert!(
        protected.contains("thursday") && protected.contains("SPEECHER_BINDING_0"),
        "{protected}"
    );

    let price = c"the stock is trading at 2.30 today";
    let baseline = run(model.0, price.as_ptr(), true, true, &[]).unwrap();
    assert!(baseline.contains("at 2.30 today"), "{baseline}");
    assert_eq!(
        run(model.0, price.as_ptr(), true, true, &[c"trading".as_ptr()]).unwrap(),
        baseline
    );

    assert_eq!(
        run(
            model.0,
            c"Meet at 4.45 today and call at 2.30 tomorrow.".as_ptr(),
            true,
            true,
            &[c"2.30".as_ptr()],
        )
        .unwrap(),
        "Meet at 4:45 today and call at 2.30 tomorrow."
    );
}
