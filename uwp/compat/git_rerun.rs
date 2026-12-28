pub(crate) fn emit() {
    let git_path = |spec: &str| -> Option<std::path::PathBuf> {
        let out = std::process::Command::new("git")
            .args(["rev-parse", "--git-path", spec])
            .output()
            .ok()?;
        if !out.status.success() {
            return None;
        }
        let path = String::from_utf8(out.stdout).ok()?;
        let path = path.trim();
        if path.is_empty() {
            None
        } else {
            Some(std::path::PathBuf::from(path))
        }
    };

    let watch = |path: &std::path::Path| {
        if path.exists() {
            println!("cargo::rerun-if-changed={}", path.display());
        }
    };

    if let Some(head) = git_path("HEAD") {
        watch(&head);
    }
    if let Ok(sym) = std::process::Command::new("git")
        .args(["symbolic-ref", "-q", "HEAD"])
        .output()
        && sym.status.success()
    {
        let ref_name = String::from_utf8_lossy(&sym.stdout);
        let ref_name = ref_name.trim();
        if !ref_name.is_empty()
            && let Some(ref_path) = git_path(ref_name)
        {
            if ref_path.exists() {
                watch(&ref_path);
            } else if let Some(parent) = ref_path.parent() {
                watch(parent);
            }
        }
    }
    if let Some(packed) = git_path("packed-refs") {
        watch(&packed);
    }
    if let Some(tags) = git_path("refs/tags") {
        watch(&tags);
    }
}
