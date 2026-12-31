//! What a boot loads from the loose folder, and in which order (docs/QUEST-PARITY.md section 4).
//!
//! `versions/<installed>/` (every file checked against that version's own signed manifest) comes first, then the CDN
//! packs in use (checked against their `pack.json`), then what is inside the APK (`None` here). A version that does not
//! check out is passed over: last good, then the baseline. Nothing in here trusts a name or a path from the folder.

use crate::{State, Updater};
use evr_manifest::{self as m, FileEntry, PinnedKey, Platform, Policy, Version};
use sha2::{Digest, Sha256};
use std::collections::{HashMap, HashSet};
use std::fs;
use std::path::{Path, PathBuf};

/// A library pack or JSON file larger than this is rubbish.
const MAX_JSON: u64 = 16 << 20;

fn read_capped(p: &Path, max: u64) -> Option<Vec<u8>> {
    let md = fs::metadata(p).ok()?;
    if !md.is_file() || md.len() > max {
        return None;
    }
    fs::read(p).ok()
}

pub fn sha256_hex(b: &[u8]) -> String {
    m::hex(&Sha256::digest(b))
}

fn is_sha256(s: &str) -> bool {
    s.len() == 64 && s.bytes().all(|c| c.is_ascii_digit() || (b'a'..=b'f').contains(&c))
}

/// `lib<something>.so`, a plain file name.
pub fn is_library_name(n: &str) -> bool {
    n.len() <= 128
        && n.starts_with("lib")
        && n.ends_with(".so")
        && !n.contains("..")
        && n.bytes().all(|c| c.is_ascii_alphanumeric() || b"._-+".contains(&c))
}

/// One staged version whose manifest checked out. Files are still hashed one by one when they are read.
#[derive(Debug, Clone)]
pub struct Loose {
    pub version: Version,
    pub dir: PathBuf,
    files: HashMap<String, FileEntry>,
}

impl Loose {
    /// Opens `versions/<ver>`. The manifest must be signed by a pinned key and be that version's. Its channel and expiry
    /// were checked when it was offered; an installed version does not stop working when its offer runs out.
    pub fn open(root: &Path, ver: Version, keys: &[PinnedKey]) -> Result<Self, String> {
        let dir = root.join("versions").join(ver.to_string());
        let env = read_capped(&dir.join("manifest.signed.json"), MAX_JSON).ok_or("no readable manifest")?;
        // The channel to check against is the manifest's own: read it before the signature check, used only for that.
        let channel = serde_json::from_slice::<m::SignedEnvelope>(&env)
            .ok()
            .and_then(|e| serde_json::from_str::<m::Manifest>(&e.manifest).ok())
            .map(|x| x.channel)
            .ok_or("manifest unreadable")?;
        let p = Policy {
            keys,
            threshold: 1,
            channel: &channel,
            platform: Platform::current(),
            loader_abi: crate::LOADER_ABI,
            now: 0,
        };
        let (man, build) = m::verify(&env, &p).map_err(|e| e.to_string())?;
        if man.version != ver {
            return Err(format!("the folder holds version {}", man.version));
        }
        let files = build.files.into_iter().chain(man.changelog.images).map(|f| (f.path.clone(), f)).collect();
        Ok(Self { version: ver, dir, files })
    }

    pub fn has(&self, path: &str) -> bool {
        self.files.contains_key(path)
    }

    /// The file's bytes, only when they are what the signed manifest says.
    pub fn read(&self, path: &str) -> Option<Vec<u8>> {
        let f = self.files.get(path)?;
        let b = read_capped(&self.dir.join(path), f.size)?;
        m::check_file(f, &b).ok()?;
        Some(b)
    }

    /// The file in place when it is listed and has the listed size (not hashed: data packages are large).
    pub fn file(&self, path: &str) -> Option<PathBuf> {
        let f = self.files.get(path)?;
        let p = self.dir.join(path);
        let md = fs::metadata(&p).ok()?;
        (md.is_file() && md.len() == f.size).then_some(p)
    }
}

#[derive(serde::Deserialize)]
struct PackFile {
    sha256: String,
    size: u64,
}

#[derive(serde::Deserialize)]
struct PackJson {
    format: u32,
    #[serde(default)]
    files: HashMap<String, PackFile>,
}

/// The compiled libraries a pack may bring, by the sha256 of the whole file (docs/MAP-SCRIPTS.md). Built into the signed
/// loader: nothing in the shared folder can add to it. The runtime has the same list (runtime/src/cdn/cdn_content.h).
fn is_reviewed_library(sha256: &str) -> bool {
    static LIST: std::sync::OnceLock<HashSet<&'static str>> = std::sync::OnceLock::new();
    LIST.get_or_init(|| include_str!("../../../keys/pack_libraries.inc").lines().filter_map(|l| l.split('"').nth(1)).collect())
        .contains(sha256.to_ascii_lowercase().as_str())
}

/// One unpacked CDN pack in use: `cdn/packs/<sha256>/`.
pub struct Pack {
    pub sha256: String,
    pub dir: PathBuf,
    files: HashMap<String, PackFile>,
}

impl Pack {
    /// `only`: the libraries it may hand out, by name; nothing else of the pack then. `reviewed`: whether a library with
    /// this sha256 may run. A pack with any other is not used at all: its data goes with its scripts.
    fn open(
        root: &Path,
        sha: &str,
        json_sha: Option<&str>,
        only: Option<&[&str]>,
        reviewed: &dyn Fn(&str) -> bool,
    ) -> Result<Self, String> {
        if !is_sha256(sha) {
            return Err("bad pack name".into());
        }
        let dir = root.join("cdn").join("packs").join(sha);
        let raw = read_capped(&dir.join("pack.json"), MAX_JSON).ok_or("no readable pack.json")?;
        if json_sha.is_some_and(|w| !w.eq_ignore_ascii_case(&sha256_hex(&raw))) {
            return Err("pack.json is not the one that was installed".into());
        }
        let j: PackJson = serde_json::from_slice(&raw).map_err(|e| format!("pack.json: {e}"))?;
        if j.format != 1 {
            return Err(format!("pack format {}", j.format));
        }
        if let Some(bad) = j.files.keys().find(|p| m::check_path(p).is_err()) {
            return Err(format!("unsafe path {bad:?}"));
        }
        if let Some((name, _)) = j.files.iter().find(|(p, f)| p.ends_with(".so") && !reviewed(&f.sha256)) {
            return Err(format!("{name} is a compiled library this version does not know"));
        }
        let mut files = j.files;
        if let Some(only) = only {
            files.retain(|p, _| p.strip_prefix("lib/arm64-v8a/").is_some_and(|n| only.contains(&n)));
        }
        Ok(Self { sha256: sha.into(), dir, files })
    }

    fn read(&self, path: &str) -> Option<Vec<u8>> {
        let f = self.files.get(path)?;
        let b = read_capped(&self.dir.join(path), f.size)?;
        (b.len() as u64 == f.size && f.sha256.eq_ignore_ascii_case(&sha256_hex(&b))).then_some(b)
    }

    fn file(&self, path: &str) -> Option<PathBuf> {
        let f = self.files.get(path)?;
        let p = self.dir.join(path);
        let md = fs::metadata(&p).ok()?;
        (md.is_file() && md.len() == f.size).then_some(p)
    }
}

/// The packs `cdn/cdn.json` says are in use, highest priority first. `notes` says why one was passed over.
pub fn packs_in_use(root: &Path, notes: &mut Vec<String>) -> Vec<Pack> {
    packs_with(root, notes, &is_reviewed_library)
}

pub(crate) fn packs_with(root: &Path, notes: &mut Vec<String>, reviewed: &dyn Fn(&str) -> bool) -> Vec<Pack> {
    let Some(raw) = read_capped(&root.join("cdn").join("cdn.json"), MAX_JSON) else { return Vec::new() };
    let Ok(j) = serde_json::from_slice::<serde_json::Value>(&raw) else {
        notes.push("cdn.json unreadable: no packs".into());
        return Vec::new();
    };
    let mut out: Vec<Pack> = Vec::new();
    for e in j.get("in_use").and_then(|v| v.as_array()).into_iter().flatten().take(64) {
        let (sha, want) = match e {
            serde_json::Value::String(s) => (s.as_str(), None),
            e => (
                e.get("sha256").and_then(|v| v.as_str()).unwrap_or(""),
                e.get("pack_json_sha256").and_then(|v| v.as_str()),
            ),
        };
        if out.iter().any(|p| p.sha256 == sha) {
            continue;
        }
        // Anything but a list there means none of its files.
        let only = e.get("only").map(|o| o.as_array().into_iter().flatten().filter_map(|n| n.as_str()).collect::<Vec<_>>());
        match Pack::open(root, sha, want, only.as_deref(), reviewed) {
            Ok(p) => out.push(p),
            Err(e) => notes.push(format!("pack {:.12} not used: {e}", sha.escape_debug().to_string())),
        }
    }
    out
}

/// The search order of one process: fixed when it starts.
#[derive(Default)]
pub struct Search {
    pub loose: Option<Loose>,
    pub packs: Vec<Pack>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum From {
    Version,
    Pack,
}

impl Search {
    /// A library by its plain file name, hashed. None: use the APK's.
    pub fn library(&self, name: &str) -> Option<(Vec<u8>, From)> {
        if !is_library_name(name) {
            return None;
        }
        if let Some(l) = &self.loose {
            if let Some(b) = l.read(&format!("lib/{name}")).or_else(|| l.read(name)) {
                return Some((b, From::Version));
            }
        }
        let p = format!("lib/arm64-v8a/{name}");
        self.packs.iter().find_map(|k| k.read(&p)).map(|b| (b, From::Pack))
    }

    /// A data file by its path inside the version or the pack, in place, size checked. None: use the installed one.
    pub fn file(&self, path: &str) -> Option<PathBuf> {
        m::check_path(path).ok()?;
        self.loose.as_ref().and_then(|l| l.file(path)).or_else(|| self.packs.iter().find_map(|k| k.file(path)))
    }

    /// Hashes of every library this search can return (what the private copies may keep).
    pub fn library_hashes(&self) -> HashSet<String> {
        let so = |p: &str| p.ends_with(".so");
        let a = self.loose.iter().flat_map(|l| l.files.values()).filter(|f| so(&f.path)).map(|f| f.sha256.clone());
        let b = self.packs.iter().flat_map(|k| &k.files).filter(|(p, _)| so(p)).map(|(_, f)| f.sha256.clone());
        a.chain(b).map(|s| s.to_ascii_lowercase()).collect()
    }
}

/// Writes `bytes` to `<private>/libs/<sha256>/<name>` unless exactly that is already there; returns the path.
/// Shared storage is mounted noexec and writable by others: only this copy is ever given to the linker.
pub fn private_copy(private: &Path, name: &str, bytes: &[u8]) -> std::io::Result<PathBuf> {
    if !is_library_name(name) {
        return Err(std::io::Error::new(std::io::ErrorKind::InvalidInput, "library name"));
    }
    let dir = private.join("libs").join(sha256_hex(bytes));
    let dst = dir.join(name);
    if fs::read(&dst).is_ok_and(|b| b == bytes) {
        return Ok(dst);
    }
    fs::create_dir_all(&dir)?;
    // A name of its own per write: two threads may ask for the same library at once.
    static N: std::sync::atomic::AtomicU32 = std::sync::atomic::AtomicU32::new(0);
    let n = N.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
    let tmp = dir.join(format!("{name}.{}.{n}.tmp", std::process::id()));
    let r = fs::write(&tmp, bytes).and_then(|_| fs::rename(&tmp, &dst));
    if let Err(e) = r {
        let _ = fs::remove_file(&tmp);
        return Err(e);
    }
    Ok(dst)
}

/// Removes private copies no search of this boot can return. Returns how many folders went.
pub fn prune_private(private: &Path, keep: &HashSet<String>) -> usize {
    let mut n = 0;
    for e in fs::read_dir(private.join("libs")).into_iter().flatten().flatten() {
        let name = e.file_name().to_string_lossy().to_string();
        if is_sha256(&name) && !keep.contains(&name) && fs::remove_dir_all(e.path()).is_ok() {
            n += 1;
        }
    }
    n
}

impl Updater {
    /// [`Updater::boot`] plus the checks a phone's shared folder needs. `needed` are the files the loader itself loads;
    /// those the manifest lists must be intact. A version that is not (deleted, cut short, edited) is dropped without
    /// being called bad, so the feed offers it again; then last good is tried the same way, then None = the baseline
    /// inside the APK. None too when the state cannot be saved: without a boot count a bad version could never be
    /// left again.
    pub fn boot_loose(&self, needed: &[&str], notes: &mut Vec<String>) -> Option<Loose> {
        let s = match self.boot() {
            Ok(s) => s,
            Err(e) => {
                notes.push(format!("state cannot be saved ({e}): baseline"));
                return None;
            }
        };
        let (mut s, start): (State, _) = (s.clone(), s);
        let got = loop {
            let Some(v) = s.installed else { break None };
            let r = if !self.beats_app(v) {
                Err("not newer than the installed app".to_string())
            } else {
                Loose::open(&self.cfg.root, v, self.cfg.keys).and_then(|l| {
                    match needed.iter().find(|p| l.has(p) && l.read(p).is_none()) {
                        Some(p) => Err(format!("{p} is missing or damaged")),
                        None => Ok(l),
                    }
                })
            };
            match r {
                Ok(l) => break Some(l),
                Err(e) => {
                    notes.push(format!("version {v} passed over: {e}"));
                    s.ok.retain(|x| *x != v);
                    s.installed = s.last_good.take().filter(|g| *g != v);
                    s.boot_fails = s.installed.is_some() as u32;
                }
            }
        };
        if s != start {
            if let Err(e) = self.save(&s) {
                notes.push(format!("state not saved: {e}"));
            }
        }
        got
    }
}
