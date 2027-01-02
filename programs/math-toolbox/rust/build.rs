fn main() {
    cxx_build::bridge("src/lib.rs").compile("mt_latex_safe");
    let out_dir = std::env::var("OUT_DIR").expect("OUT_DIR");
    let inc = std::path::Path::new(&out_dir).join("cxxbridge").join("include");
    let dst = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("include");
    fn copy_dir(src: &std::path::Path, dst: &std::path::Path) {
        if let Ok(entries) = std::fs::read_dir(src) {
            let _ = std::fs::create_dir_all(dst);
            for e in entries.flatten() {
                let p = e.path();
                let q = dst.join(e.file_name());
                if p.is_dir() { copy_dir(&p, &q); }
                else { let _ = std::fs::copy(&p, &q); }
            }
        }
    }
    copy_dir(&inc, &dst);
    println!("cargo:rerun-if-changed=src/lib.rs");
}
