//! Update client: query the feed, offer, skip, download + verify + stage, and promote at boot.
//!
//! On-disk layout under `root` (PC `%LOCALAPPDATA%\evr`, Quest `<files>/evr`):
//! ```text
//! state.json               installed / skipped / pending / last_good / boot_fails
//! versions/<ver>/...       one fully verified tree per version (the loose folder)
//! versions/<ver>/feed.json where it came from (`Origin`)
//! staging/<ver>/...        download in progress, never loaded
//! ```

use evr_manifest::{self as m, Apply, FileEntry, Manifest, PinnedKey, Platform, PlatformBuild, Policy, Version};
use serde::{Deserialize, Serialize};
use std::fs;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

pub mod channel;
pub mod loose;
pub mod session;
pub use session::{Phase, Session, Status};

pub const LOADER_ABI: u32 = 1;
/// Boots that fail to reach the menu before the loader reverts to `last_good`.
pub const MAX_BOOT_FAILS: u32 = 2;
/// The first version offered below the app's own (Quest) after a channel switch. An earlier one brings its own old
/// loader, which would never offer the way back.
const LOADS_OLDER: Version = Version(1, 0, 14);

#[derive(Debug, thiserror::Error)]
pub enum Error {
    #[error("network: {0}")]
    Net(String),
    #[error("manifest: {0}")]
    Manifest(#[from] m::Error),
    #[error("io: {0}")]
    Io(#[from] std::io::Error),
}

#[derive(Debug, Default, Clone, PartialEq, Serialize, Deserialize)]
pub struct State {
    pub installed: Option<Version>,
    pub skipped: Option<Version>,
    /// Staged and verified; becomes `installed` at next boot.
    pub pending: Option<Version>,
    pub last_good: Option<Version>,
    pub boot_fails: u32,
    /// Versions that failed to boot; never offered again.
    #[serde(default)]
    pub bad: Vec<Version>,
    /// Versions that have reached the menu at least once; only these become `last_good`.
    #[serde(default)]
    pub ok: Vec<Version>,
}

/// Where a version came from. A file beside the version, not in state.json: a loader from before 1.0.14 writes that anew
/// at every start and would drop it.
#[derive(Debug, Default, Serialize, Deserialize)]
struct Origin {
    /// Empty: not known.
    #[serde(default)]
    feed: String,
    /// The app's own version when the player accepted this one.
    #[serde(default)]
    baseline: Option<Version>,
}

pub struct Config {
    pub root: PathBuf,
    /// URL of `manifest.signed.json` (GitHub: `.../releases/latest/download/manifest.signed.json`).
    pub feed: String,
    pub channel: String,
    pub keys: &'static [PinnedKey],
}

#[derive(Debug, Clone)]
pub struct Offer {
    pub manifest: Manifest,
    pub build: PlatformBuild,
    pub envelope: Vec<u8>,
}

impl Offer {
    pub fn needs_relaunch(&self) -> bool {
        self.build.files.iter().any(|f| f.apply == Apply::Relaunch)
    }
}

pub enum Decision {
    /// Show the panel.
    Prompt(Offer),
    /// Newer exists but the player skipped it; the menu button can still open it.
    Skipped(Offer),
    UpToDate,
}

pub struct Updater {
    pub cfg: Config,
    /// The version built into the app itself (Quest: the APK's baseline). Nothing up to it is offered or loaded,
    /// unless a channel switch brought it under this very app. PC: none.
    pub baseline: Option<Version>,
    /// The feed the baseline belongs to; empty: not known.
    pub app_feed: String,
}

fn now() -> u64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0)
}

fn get(url: &str) -> Result<Vec<u8>, Error> {
    fetch(url, 512 << 20, 30, &mut |_| {})
}

/// `secs` is for the whole request. `progress(bytes so far)`.
fn fetch(url: &str, max: u64, secs: u64, progress: &mut dyn FnMut(u64)) -> Result<Vec<u8>, Error> {
    let r = ureq::get(url)
        .set("User-Agent", "evr-runtime")
        .timeout(std::time::Duration::from_secs(secs))
        .call()
        .map_err(|e| Error::Net(e.to_string()))?;
    let mut from = r.into_reader().take(max);
    let (mut buf, mut part) = (Vec::new(), vec![0u8; 64 << 10]);
    loop {
        match from.read(&mut part) {
            Ok(0) => return Ok(buf),
            Ok(n) => {
                buf.extend_from_slice(&part[..n]);
                progress(buf.len() as u64);
            }
            Err(e) if e.kind() == std::io::ErrorKind::Interrupted => {}
            Err(e) => return Err(Error::Net(e.to_string())),
        }
    }
}
use std::io::Read as _;

impl Updater {
    pub fn new(cfg: Config) -> Self {
        Self { cfg, baseline: None, app_feed: String::new() }
    }

    pub fn with_baseline(mut self, v: Option<Version>) -> Self {
        self.baseline = v;
        self
    }

    fn state_path(&self) -> PathBuf {
        self.cfg.root.join("state.json")
    }

    pub fn state(&self) -> State {
        fs::read(self.state_path()).ok().and_then(|b| serde_json::from_slice(&b).ok()).unwrap_or_default()
    }

    pub fn save(&self, s: &State) -> Result<(), Error> {
        fs::create_dir_all(&self.cfg.root)?;
        let tmp = self.cfg.root.join("state.json.tmp");
        fs::write(&tmp, serde_json::to_vec_pretty(s).unwrap())?;
        fs::rename(tmp, self.state_path())?;
        Ok(())
    }

    fn version_dir(&self, v: Version) -> PathBuf {
        self.cfg.root.join("versions").join(v.to_string())
    }

    /// The loose folder the game should read from this boot, if any.
    pub fn active_dir(&self) -> Option<PathBuf> {
        self.state().installed.map(|v| self.version_dir(v))
    }

    fn origin(&self, v: Version) -> Origin {
        let file = self.version_dir(v).join("feed.json");
        fs::read(file).ok().and_then(|b| serde_json::from_slice(&b).ok()).unwrap_or_default()
    }

    /// Whether `v` goes before the app's own version: a newer one, or one accepted under this very app.
    fn beats_app(&self, v: Version) -> bool {
        !self.baseline.is_some_and(|b| v <= b && self.origin(v).baseline != Some(b))
    }

    pub fn check(&self) -> Result<Decision, Error> {
        let env = get(&self.cfg.feed)?;
        self.decide(env, now())
    }

    /// On the channel the installed version came from only a higher number is offered, on another one any other number.
    pub fn decide(&self, envelope: Vec<u8>, now: u64) -> Result<Decision, Error> {
        let p = Policy {
            keys: self.cfg.keys,
            threshold: 1,
            channel: &self.cfg.channel,
            platform: Platform::current(),
            loader_abi: LOADER_ABI,
            now,
        };
        let (manifest, build) = m::verify(&envelope, &p)?;
        let st = self.state();
        let v = manifest.version;
        let loose = st.pending.or(st.installed).filter(|h| self.beats_app(*h));
        let have = loose.or(self.baseline);
        let mut from = match loose {
            Some(h) => self.origin(h),
            None => Origin { feed: self.app_feed.clone(), baseline: None },
        };
        let switched = !from.feed.is_empty() && from.feed != self.cfg.feed;
        // A version without a noted feed counts as this one's; the same number on another channel changes over.
        if let Some(h) = loose.filter(|h| from.feed.is_empty() || (switched && *h == v)) {
            from.feed = self.cfg.feed.clone();
            let _ = fs::write(self.version_dir(h).join("feed.json"), serde_json::to_vec(&from).unwrap());
        }
        let settled = if switched { have == Some(v) } else { have.is_some_and(|h| v <= h) };
        let no_way_back = self.baseline.is_some_and(|b| v <= b && v < LOADS_OLDER);
        if settled || no_way_back || st.bad.contains(&v) {
            return Ok(Decision::UpToDate);
        }
        let offer = Offer { manifest, build, envelope };
        Ok(if st.skipped == Some(v) { Decision::Skipped(offer) } else { Decision::Prompt(offer) })
    }

    pub fn skip(&self, v: Version) -> Result<(), Error> {
        let mut s = self.state();
        s.skipped = Some(v);
        self.save(&s)
    }

    /// Download every file, verify, and move the tree into `versions/`. `progress(done, total)` in bytes.
    pub fn stage(&self, o: &Offer, progress: impl FnMut(u64, u64)) -> Result<PathBuf, Error> {
        let progress = std::cell::RefCell::new(progress);
        let done = std::cell::Cell::new(0);
        let total = o.build.files.iter().chain(&o.manifest.changelog.images).map(|f| f.size).sum();
        self.stage_with(
            o,
            &mut |d, t| {
                done.set(d);
                (progress.borrow_mut())(d, t)
            },
            |f| {
                // One byte more than listed is enough to see that it is the wrong file. At least 30 s, and no less
                // than 50 kB/s would need: a headset's Wi-Fi can be slow.
                fetch(&f.url, f.size + 1, 30 + f.size / 50_000, &mut |n| {
                    (progress.borrow_mut())(done.get() + n.min(f.size), total)
                })
            },
        )
    }

    pub fn stage_with(
        &self,
        o: &Offer,
        progress: &mut dyn FnMut(u64, u64),
        mut fetch: impl FnMut(&FileEntry) -> Result<Vec<u8>, Error>,
    ) -> Result<PathBuf, Error> {
        let ver = o.manifest.version.to_string();
        let staging = self.cfg.root.join("staging").join(&ver);
        let dest = self.version_dir(o.manifest.version);
        let _ = fs::remove_dir_all(&staging);
        let files: Vec<&FileEntry> = o.build.files.iter().chain(&o.manifest.changelog.images).collect();
        let total: u64 = files.iter().map(|f| f.size).sum();
        let mut done = 0;
        // A file the installed (or pending) version already has with the same hash is copied, not downloaded:
        // release package sets (data/...) are large and rarely change between versions.
        let st = self.state();
        let have: Vec<PathBuf> = [st.pending, st.installed, st.last_good]
            .into_iter()
            .flatten()
            .filter(|v| *v != o.manifest.version)
            .map(|v| self.version_dir(v))
            .collect();
        for f in files {
            m::check_path(&f.path)?;
            let local = have.iter().find_map(|d| {
                let p = d.join(&f.path);
                let b = fs::read(p).ok()?;
                m::check_file(f, &b).ok().map(|_| b)
            });
            let bytes = match local {
                Some(b) => b,
                None => fetch(f)?,
            };
            m::check_file(f, &bytes)?;
            let p = staging.join(&f.path);
            fs::create_dir_all(p.parent().unwrap())?;
            fs::write(p, &bytes)?;
            done += f.size;
            progress(done, total);
        }
        fs::write(staging.join("manifest.signed.json"), &o.envelope)?;
        let from = Origin { feed: self.cfg.feed.clone(), baseline: self.baseline };
        fs::write(staging.join("feed.json"), serde_json::to_vec(&from).unwrap())?;
        let _ = fs::remove_dir_all(&dest);
        fs::create_dir_all(dest.parent().unwrap())?;
        fs::rename(&staging, &dest)?;
        let mut s = self.state();
        s.pending = Some(o.manifest.version);
        s.skipped = None;
        self.save(&s)?;
        Ok(dest)
    }

    /// A dedicated server's `boot`: promotes a pending version and counts nothing. A server never reaches the menu, and
    /// several of one install start at once, so counting would roll a good version back at the third start.
    pub fn boot_server(&self) -> Result<State, Error> {
        let mut s = self.state();
        if promote(&mut s) {
            self.save(&s)?;
        }
        Ok(s)
    }

    /// Called by the loader at process start, before anything from the loose folder loads.
    /// Promotes a pending version, counts the boot, and reverts after repeated failures.
    pub fn boot(&self) -> Result<State, Error> {
        let mut s = self.state();
        promote(&mut s);
        if s.installed.is_some() {
            s.boot_fails += 1;
            if s.boot_fails > MAX_BOOT_FAILS {
                if let Some(bad) = s.installed {
                    s.bad.push(bad);
                }
                s.installed = s.last_good.take();
                s.boot_fails = 1;
            }
        }
        self.save(&s)?;
        Ok(s)
    }

    /// Called once the main menu is up: this version is good.
    pub fn boot_ok(&self) -> Result<(), Error> {
        let mut s = self.state();
        s.boot_fails = 0;
        if let Some(v) = s.installed {
            if !s.ok.contains(&v) {
                s.ok.push(v);
            }
        }
        self.save(&s)
    }
}

/// Makes the pending version the installed one; false when there is none.
fn promote(s: &mut State) -> bool {
    let Some(p) = s.pending.take() else { return false };
    if s.installed.is_some_and(|v| s.ok.contains(&v)) {
        s.last_good = s.installed;
    }
    s.installed = Some(p);
    s.boot_fails = 0;
    true
}

pub fn dir_size(p: &Path) -> u64 {
    fs::read_dir(p)
        .into_iter()
        .flatten()
        .flatten()
        .map(|e| {
            let md = e.metadata().ok();
            if md.as_ref().is_some_and(|m| m.is_dir()) { dir_size(&e.path()) } else { md.map_or(0, |m| m.len()) }
        })
        .sum()
}

#[cfg(test)]
mod tests;
