//! Extracts the three model files and publishes them together.
use std::{
    fs::{self, File},
    io,
    path::Path,
};

pub(crate) const MODEL_FILE: &str = "cleanup_tagger_v3.int8.onnx";
const FILES: [&str; 3] = [MODEL_FILE, "runtime.json", "tokenizer.json"];

pub(crate) fn install(zip: &Path, destination: &Path) -> Result<(), String> {
    let extract = || -> Result<(), Box<dyn std::error::Error>> {
        let parent = destination
            .parent()
            .filter(|p| !p.as_os_str().is_empty())
            .unwrap_or(Path::new("."));
        fs::create_dir_all(parent)?;
        let staged = tempfile::Builder::new()
            .prefix(".cleanup-")
            .tempdir_in(parent)?;
        let mut archive = zip::ZipArchive::new(File::open(zip)?)?;
        for index in 0..archive.len() {
            let mut entry = archive.by_index(index)?;
            let name = entry.name();
            if name.starts_with(['/', '\\'])
                || name.as_bytes().get(1) == Some(&b':')
                || name.split(['/', '\\']).any(|part| part == "..")
            {
                return Err("unsafe path in cleanup bundle".into());
            }
            let path = entry
                .enclosed_name()
                .ok_or("unsafe path in cleanup bundle")?;
            if !entry.is_file() || entry.is_symlink() {
                continue;
            }
            let Some(name) = path.file_name().and_then(|name| name.to_str()) else {
                continue;
            };
            if FILES.contains(&name) {
                io::copy(&mut entry, &mut File::create_new(staged.path().join(name))?)?;
            }
        }
        if !FILES.iter().all(|name| staged.path().join(name).is_file()) {
            return Err("cleanup bundle is missing model files".into());
        }
        // The destination may contain leftovers from an interrupted or old install.
        if destination.is_dir() {
            let backup = tempfile::tempdir_in(parent)?;
            let previous = backup.path().join("previous");
            fs::rename(destination, &previous)?;
            if let Err(error) = fs::rename(staged.path(), destination) {
                if fs::rename(&previous, destination).is_err() {
                    let saved = backup.keep();
                    return Err(format!(
                        "could not publish cleanup files: {error}; previous files saved at {}",
                        saved.display()
                    )
                    .into());
                }
                return Err(error.into());
            }
        } else {
            fs::rename(staged.path(), destination)?;
        }
        Ok(())
    };
    extract().map_err(|error| format!("Could not install Quick cleanup: {error}"))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Write;
    use zip::write::SimpleFileOptions;

    #[test]
    fn rejects_absolute_and_parent_paths_without_publishing_any_files() {
        let dir = tempfile::tempdir().unwrap();
        let zip_path = dir.path().join("bad.zip");
        let destination = dir.path().join("model");
        for bad in ["../evil", "folder/../evil", "/evil", "C:\\evil"] {
            let mut zip = zip::ZipWriter::new(File::create(&zip_path).unwrap());
            for name in FILES.into_iter().chain([bad]) {
                zip.start_file(name, SimpleFileOptions::default()).unwrap();
                zip.write_all(b"test").unwrap();
            }
            zip.finish().unwrap();
            assert!(
                install(&zip_path, &destination)
                    .unwrap_err()
                    .contains("unsafe path"),
                "{bad}"
            );
            assert!(!destination.exists());
            assert!(!dir.path().join("evil").exists());
        }
    }
}
