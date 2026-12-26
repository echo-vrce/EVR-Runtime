use std::{env, fs, path::PathBuf};

// Generates the pinned CDN/release verification keys into OUT_DIR/pinned.rs, exactly as the PC loader does
// (crates/evr-loader/build.rs), so both loaders accept the same signed manifests. CI release builds set
// EVR_RELEASE_BUILD=1 to drop the DEV key; local builds keep it for the dev feed.
fn main() {
    let out = PathBuf::from(env::var("OUT_DIR").unwrap());
    let manifest_dir = PathBuf::from(env::var("CARGO_MANIFEST_DIR").unwrap());
    let keys_txt = manifest_dir.join("../../keys/pinned.txt");
    println!("cargo:rerun-if-changed={}", keys_txt.display());
    println!("cargo:rerun-if-env-changed=EVR_RELEASE_BUILD");
    let release = env::var("EVR_RELEASE_BUILD").as_deref() == Ok("1");
    let mut src = String::from("pub static PINNED: &[(&str, &str)] = &[\n");
    let mut pinned = 0;
    for l in fs::read_to_string(&keys_txt).unwrap().lines() {
        let l = l.trim();
        if l.is_empty() || l.starts_with('#') {
            continue;
        }
        let (label, key) = l.split_once(' ').expect("LABEL KEY");
        if release && label == "DEV" {
            continue;
        }
        src += &format!("    ({label:?}, {:?}),\n", key.trim());
        pinned += 1;
    }
    assert!(pinned > 0, "keys/pinned.txt has no key for this build (release builds need a non-DEV key)");
    src += "];\n";

    // Pinned public CDN package signing keys (for verifying CDN packs in loose.rs before loading native .so libs).
    let cdn_keys_txt = manifest_dir.join("../../keys/cdn_packages_pinned.txt");
    println!("cargo:rerun-if-changed={}", cdn_keys_txt.display());
    src += "pub static CDN_PINNED: &[(&str, &str)] = &[\n";
    let mut cdn_pinned = 0;
    for l in fs::read_to_string(&cdn_keys_txt).unwrap().lines() {
        let l = l.trim();
        if l.is_empty() || l.starts_with('#') {
            continue;
        }
        let (label, key) = l.split_once(' ').expect("LABEL KEY");
        if release && label == "DEV" {
            continue;
        }
        src += &format!("    ({label:?}, {:?}),\n", key.trim());
        cdn_pinned += 1;
    }
    assert!(cdn_pinned > 0, "keys/cdn_packages_pinned.txt has no key for this build (release builds need a non-DEV key)");
    src += "];\n";
    fs::write(out.join("pinned.rs"), src).unwrap();
    // Release loaders never load an unsigned drop (lib.rs `dev_drop`).
    println!("cargo:rustc-check-cfg=cfg(evr_release)");
    if release {
        println!("cargo:rustc-cfg=evr_release");
    }
    // A soname, so libvrapi.so's DT_NEEDED and the runtime's dlopen(NOLOAD) name it whatever folder it came from; 16 KiB
    // pages as every library of the kit.
    if env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("android") {
        println!("cargo:rustc-cdylib-link-arg=-Wl,-soname,libevr_loader.so");
        println!("cargo:rustc-cdylib-link-arg=-Wl,-z,max-page-size=16384");
    }
}
