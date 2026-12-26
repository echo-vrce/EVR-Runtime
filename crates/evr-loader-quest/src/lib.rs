//! EVR loader (Quest / Android): the counterpart of evr-loader's `hid.dll` on PC.
//!
//! `libevr_loader.so` is in the APK; our `libvrapi.so` (quest/shim/stage.c) needs it, so its ELF constructor runs
//! [`early`] before any library of the game loads:
//! 1. promote a staged update, count the boot, choose what to run: the installed version, else the last good one, else
//!    the baseline in the APK (evr-updater `loose.rs`; every file is hashed against that version's signed manifest),
//! 2. if that version ships a `libevr_loader.so`, hand over to it: from then on this copy only forwards,
//! 3. load the runtime (`evr-runtime.so` of that version, else the APK's `libevr_runtime.so`) and call `EvrRuntimeStart`.
//!
//! Step 1 always runs in the APK's copy: a newer loader that crashes is still counted and left behind after two boots.
//!
//! Then a worker thread asks Atlas for the channel and checks the feed, as on PC. It never asks the player anything: the
//! runtime's UPDATES card drives the update through the `EvrUpdate*` exports (names and ABI of the PC loader).
//! [`EvrFind`] is the one place that knows where a library or data file comes from.
//!
//! The folder: `/sdcard/Android/media/<package>/files/EVR` (env `EVR_ROOT` overrides it). It may be empty, unreadable or
//! full of rubbish; the game then runs on the baseline. Libraries are only ever loaded from the app's private folder.
//! Switches there: `evr-off-updates` (no network check), `evr-disable` (the runtime installs nothing; boots uncounted).
//!
//! Everything Android is behind `cfg(target_os = "android")`, so the crate builds as a stub on a PC.

#![cfg_attr(not(target_os = "android"), allow(dead_code))]

use base64::{engine::general_purpose::STANDARD as B64, Engine};
use evr_manifest::{PinnedKey, Version};
use evr_updater::loose::{self, Search};
#[cfg(target_os = "android")]
use evr_updater::loose::Loose;
use evr_updater::{channel, Config, Decision, Session, Updater};
use std::ffi::{c_char, c_void, CStr};
use std::path::PathBuf;
use std::sync::OnceLock;

mod apk;
#[cfg(target_os = "android")]
mod restart;

mod pinned {
    include!(concat!(env!("OUT_DIR"), "/pinned.rs"));
}

/// Stable releases (built from the GitHub branch `Main`). Beta testers get their feed from Atlas (`resolve_channel`).
const DEFAULT_FEED: &str = "https://github.com/echo-vrce/EVR-Runtime/releases/latest/download/manifest.signed.json";

/// Used only when the process's own package name cannot be read.
const FALLBACK_PKG: &str = "com.readyatdawn.r15";

const RUNTIME: &str = "evr-runtime.so";
const LOADER: &str = "libevr_loader.so";
/// The baseline runtime's name inside the APK.
const BASELINE_RUNTIME: &str = "libevr_runtime.so";
/// What a boot loads itself: an installed version with one of these damaged is passed over whole.
const NEEDED: &[&str] = &[RUNTIME, LOADER, "lib/libvrapi.so", "libvrapi.so"];

/// Handover between the APK's loader and a newer one; a loader that does not know the number refuses.
const HANDOVER_ABI: u32 = 1;
/// Set while a loose loader is being loaded: its constructor must do nothing.
const HANDOVER_ENV: &str = "EVR_LOADER_HANDOVER";

#[derive(serde::Deserialize, Default)]
#[serde(default)]
struct LocalConfig {
    /// Dev override: with `feed` or `channel` set, Atlas is not asked for the channel.
    feed: Option<String>,
    channel: Option<String>,
    show_skipped: bool,
    /// Developer headset: failed boots are not counted.
    dev: bool,
}

/// What the APK's loader tells the one it hands over to.
#[derive(serde::Serialize, serde::Deserialize, Debug, PartialEq)]
struct Handover {
    abi: u32,
    /// The version chosen for this boot (already promoted and counted).
    version: String,
    /// The version of the APK itself.
    baseline: String,
    /// Where the APK's own libraries are, as the linker names it.
    lib_dir: String,
}

/// This process's facts, fixed at start.
struct Boot {
    baseline: Option<Version>,
    lib_dir: String,
    search: Search,
}
static BOOT: OnceLock<Boot> = OnceLock::new();
/// The installed version's runtime could not be loaded and another one runs: reaching the menu says nothing about it.
static FELL_BACK: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);

/// The running app's package name, from `/proc/self/cmdline` (the zygote sets it before the app's native libraries
/// load), without a `:service` suffix.
fn package() -> &'static str {
    static P: OnceLock<String> = OnceLock::new();
    P.get_or_init(|| package_from(&std::fs::read("/proc/self/cmdline").unwrap_or_default()))
}

fn package_from(cmdline: &[u8]) -> String {
    let first = cmdline.split(|&b| b == 0).next().unwrap_or(&[]);
    let s = String::from_utf8_lossy(first).to_string();
    let s = s.split(':').next().unwrap_or("").trim().to_string();
    let ok = !s.is_empty() && !s.contains("..") && s.bytes().all(|c| c.is_ascii_alphanumeric() || b"._".contains(&c));
    if ok {
        s
    } else {
        FALLBACK_PKG.to_string()
    }
}

/// The loose folder: `/sdcard/Android/media/<package>/files/EVR` (override with the env var `EVR_ROOT`).
fn root() -> PathBuf {
    std::env::var("EVR_ROOT")
        .map(PathBuf::from)
        .unwrap_or_else(|_| PathBuf::from(format!("/sdcard/Android/media/{}/files/EVR", package())))
}

/// The app's private folder: executable, and no other app can write to it.
fn private() -> PathBuf {
    #[cfg(target_os = "android")]
    let uid = unsafe { libc::getuid() };
    #[cfg(not(target_os = "android"))]
    let uid = 0;
    private_for(uid, package())
}

/// `/data/data` is the headset's first account only. A second account's apps have `/data/user/<number>`; up to 1.0.2
/// nothing could be written for them, no runtime loaded, and the player got plain Echo. uid = account * 100000 + app.
fn private_for(uid: u32, package: &str) -> PathBuf {
    match uid / 100_000 {
        0 => PathBuf::from(format!("/data/data/{package}/files/evr")),
        n => PathBuf::from(format!("/data/user/{n}/{package}/files/evr")),
    }
}

/// Every message goes to the Android log under the tag `EVR` (and, best effort, to `<root>/evr-loader.log`).
fn log(msg: &str) {
    alog(msg);
    use std::io::Write;
    let _ = std::fs::create_dir_all(root());
    if let Ok(mut f) = std::fs::OpenOptions::new().create(true).append(true).open(root().join("evr-loader.log")) {
        let t = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map_or(0, |d| d.as_secs());
        let _ = writeln!(f, "{t} {msg}");
    }
}

#[cfg(target_os = "android")]
fn alog(msg: &str) {
    #[link(name = "log")]
    extern "C" {
        fn __android_log_write(prio: i32, tag: *const c_char, text: *const c_char) -> i32;
    }
    let text = std::ffi::CString::new(format!("[EVR] loader: {}", msg.replace('\0', " "))).unwrap_or_default();
    unsafe { __android_log_write(4 /* ANDROID_LOG_INFO */, c"EVR".as_ptr(), text.as_ptr()) };
}

#[cfg(not(target_os = "android"))]
fn alog(_msg: &str) {}

fn keys() -> &'static [PinnedKey] {
    static K: OnceLock<Vec<PinnedKey>> = OnceLock::new();
    K.get_or_init(|| {
        pinned::PINNED
            .iter()
            .filter_map(|(l, k)| {
                let b: [u8; 32] = B64.decode(k).ok()?.try_into().ok()?;
                Some(PinnedKey { label: l, key: b })
            })
            .collect()
    })
}

fn cdn_keys() -> &'static [PinnedKey] {
    static K: OnceLock<Vec<PinnedKey>> = OnceLock::new();
    K.get_or_init(|| {
        pinned::CDN_PINNED
            .iter()
            .filter_map(|(l, k)| {
                let b: [u8; 32] = B64.decode(k).ok()?.try_into().ok()?;
                Some(PinnedKey { label: l, key: b })
            })
            .collect()
    })
}

fn local_config() -> LocalConfig {
    std::fs::read(root().join("config.json")).ok().and_then(|b| serde_json::from_slice(&b).ok()).unwrap_or_default()
}

fn switch(file: &str) -> bool {
    root().join(file).exists()
}

/// The (feed, channel) Atlas gave this boot; unset until the worker has asked.
static RESOLVED: OnceLock<(String, String)> = OnceLock::new();
/// The channel whose content this boot uses, once decided (`EvrUpdateChannel`).
static CHANNEL: OnceLock<String> = OnceLock::new();
/// The runtime's optional EvrRuntimeVrapiReady.
#[cfg(target_os = "android")]
static VRAPI_READY: OnceLock<extern "C" fn()> = OnceLock::new();

/// The feed and channel to use: config.json's, else Atlas's, else stable.
fn feed_and_channel(lc: &LocalConfig, resolved: Option<&(String, String)>) -> (String, String) {
    match (&lc.feed, &lc.channel, resolved) {
        (None, None, Some((f, c))) => (f.clone(), c.clone()),
        _ => (
            lc.feed.clone().unwrap_or_else(|| DEFAULT_FEED.into()),
            lc.channel.clone().unwrap_or_else(|| "stable".into()),
        ),
    }
}

fn updater_for(lc: &LocalConfig, baseline: Option<Version>) -> Updater {
    let (feed, channel) = feed_and_channel(lc, RESOLVED.get());
    Updater::new(Config { root: root(), feed, channel, keys: keys() }).with_baseline(baseline)
}

fn updater(lc: &LocalConfig) -> Updater {
    updater_for(lc, BOOT.get().and_then(|b| b.baseline))
}

fn session() -> &'static Session {
    static S: OnceLock<Session> = OnceLock::new();
    S.get_or_init(Session::new)
}

/// The game's own config, `/sdcard/Android/media/<package>/config.json` (features/social reads the same file).
fn game_config() -> Option<PathBuf> {
    Some(root().parent()?.parent()?.join("config.json"))
}

/// Worker thread, before the feed check: asks Atlas whether this player is a beta tester, as the PC loader does.
/// A server that cannot be asked leaves the last answer (`channel::settle`). Neither the config nor the login is ever
/// logged.
fn resolve_channel(lc: &LocalConfig) {
    if lc.feed.is_some() || lc.channel.is_some() {
        return log("channel: feed/channel set in config.json, Atlas not asked");
    }
    // The runtime writes the config on a first start: read it only now. A player without a password there signed in by
    // code; the session of that is as good for this question.
    let config = game_config().and_then(|p| std::fs::read(p).ok()).unwrap_or_default();
    let base = channel::api_base(&config);
    let answer = match channel::parse_game_config(&config) {
        Some(login) => Some(channel::ask_atlas(&login)),
        None => base.as_ref().and_then(|b| Some(channel::ask_atlas_with_token(b, &code_session(b)?))),
    };
    let (channel, why) = channel::settle(&private().join("channel.json"), base.as_deref(), answer);
    log(&format!("channel: {why}"));
    if let channel::Channel::Beta { feed } = channel {
        let _ = RESOLVED.set((feed, "beta".into()));
    }
}

/// The access token of a sign-in by code (features/login keeps it in the app's private folder). One that has run out is
/// renewed by the runtime as the game starts, so it is waited for a little.
fn code_session(base: &str) -> Option<String> {
    let data = private().join("data"); // evr::DataDir(), beside the runtime
    let path = Some(data.join(channel::session_file(base))).filter(|p| p.exists());
    let path = path.unwrap_or_else(|| data.join("session.json")); // up to 0.10.12; the runtime renames it
    for _ in 0..20 {
        let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map_or(0, |d| d.as_secs());
        match channel::parse_session(&std::fs::read(&path).unwrap_or_default(), now) {
            channel::StoredSession::Access(t) => return Some(t),
            channel::StoredSession::None => return None,
            channel::StoredSession::Renewing => std::thread::sleep(std::time::Duration::from_secs(1)),
        }
    }
    None
}

/// Worker thread: check the feed once and hand the result to the session the runtime reads.
fn run() {
    let lc = local_config();
    if switch("evr-off-updates") {
        log("updates off by file (evr-off-updates): the feed is not asked");
        let _ = CHANNEL.set(channel::content(&feed_and_channel(&lc, None).1, lc.channel.is_some()));
        return session().set_checked(Ok(Decision::UpToDate));
    }
    resolve_channel(&lc);
    let u = updater(&lc);
    let _ = CHANNEL.set(channel::content(&u.cfg.channel, lc.channel.is_some()));
    let r = match u.check() {
        Ok(Decision::Skipped(o)) if lc.show_skipped => Ok(Decision::Prompt(o)),
        r => r,
    };
    match &r {
        Ok(Decision::Prompt(o)) => log(&format!("offer {} ({} files)", o.manifest.version, o.build.files.len())),
        Ok(Decision::Skipped(o)) => log(&format!("update {} skipped by player (card still offers it)", o.manifest.version)),
        Ok(Decision::UpToDate) => log("up to date"),
        Err(e) => log(&format!("check failed: {e}")),
    }
    session().set_checked(r);
}

// ---- start ----

/// The APK's copy: choose the version, then hand over or go on.
#[cfg(target_os = "android")]
fn early() {
    let path = root().join("evr-loader.log");
    if std::fs::metadata(&path).is_ok_and(|m| m.len() > 1 << 20) {
        let _ = std::fs::remove_file(&path);
    }
    let baseline = Version::parse(env!("CARGO_PKG_VERSION"));
    let lib_dir = own_dir();
    log(&format!(
        "loader start v{} pid {} pkg={} root={} net-update={}",
        env!("CARGO_PKG_VERSION"),
        std::process::id(),
        package(),
        root().display(),
        cfg!(feature = "net-update")
    ));
    let lc = local_config();
    let u = updater_for(&lc, baseline);
    let mut notes = Vec::new();
    let got = u.boot_loose(NEEDED, &mut notes);
    // With the runtime off nothing can say "menu reached": such a boot must not count against the version.
    if got.is_some() && (lc.dev || switch("evr-disable")) {
        let _ = u.boot_ok();
        notes.push("this boot is not counted (dev or evr-disable)".into());
    }
    for n in notes {
        log(&n);
    }
    let s = u.state();
    let name = got.as_ref().map_or("baseline".to_string(), |l| l.version.to_string());
    log(&format!("boot {name} (last_good={:?} fails={})", s.last_good.map(|v| v.to_string()), s.boot_fails));
    if let Some(l) = &got {
        let h = Handover {
            abi: HANDOVER_ABI,
            version: l.version.to_string(),
            baseline: env!("CARGO_PKG_VERSION").into(),
            lib_dir: lib_dir.clone(),
        };
        match hand_over(l, &h) {
            Ok(true) => return log(&format!("handed over to the loader of {}", l.version)),
            Ok(false) => {}
            Err(e) => log(&format!("loader of {} not used: {e}; this one goes on", l.version)),
        }
    }
    go_on(baseline, lib_dir, got);
}

/// Step 3 and the worker: the same in the APK's loader and in one it handed over to.
#[cfg(target_os = "android")]
fn go_on(baseline: Option<Version>, lib_dir: String, version: Option<Loose>) {
    let mut notes = Vec::new();
    let packs = loose::packs_in_use_signed(&root(), cdn_keys(), &mut notes);
    let search = Search { loose: version, packs };
    let gone = loose::prune_private(&private(), &search.library_hashes());
    log(&format!("packs in use {}; {gone} old private copies removed", search.packs.len()));
    for n in notes {
        log(&n);
    }
    let _ = BOOT.set(Boot { baseline, lib_dir, search });
    if let Some(b) = BOOT.get() {
        load_runtime(b);
    }
    // Test builds: the file `evr-test-restart` (used up) restarts Echo after 25 s, as CHANGE CONFIG does.
    let test = root().join("evr-test-restart");
    if option_env!("EVR_RELEASE_BUILD") != Some("1") && test.exists() && std::fs::remove_file(&test).is_ok() {
        std::thread::spawn(|| {
            std::thread::sleep(std::time::Duration::from_secs(25));
            log("test: restart");
            EvrRestart()
        });
    }
    if cfg!(feature = "net-update") {
        std::thread::spawn(|| {
            if std::panic::catch_unwind(run).is_err() {
                log("panic in the update check (caught)");
            }
        });
    }
}

/// The folder part of this library's path, as the linker names it.
#[cfg(target_os = "android")]
fn own_dir() -> String {
    let mut i: libc::Dl_info = unsafe { std::mem::zeroed() };
    if unsafe { libc::dladdr(EvrFind as *const c_void, &mut i) } == 0 || i.dli_fname.is_null() {
        return String::new();
    }
    let p = unsafe { CStr::from_ptr(i.dli_fname) }.to_string_lossy().to_string();
    p.rsplit_once('/').map_or(String::new(), |x| x.0.to_string())
}

#[cfg(target_os = "android")]
fn open(path: &std::path::Path) -> Result<*mut c_void, String> {
    let c = std::ffi::CString::new(path.to_string_lossy().as_bytes()).map_err(|_| "bad path")?;
    let h = unsafe { libc::dlopen(c.as_ptr(), libc::RTLD_NOW | libc::RTLD_GLOBAL) };
    if !h.is_null() {
        return Ok(h);
    }
    let e = unsafe { libc::dlerror() };
    Err(if e.is_null() { "dlopen failed".into() } else { unsafe { CStr::from_ptr(e) }.to_string_lossy().to_string() })
}

// ---- handover ----

/// The exports of the loader that took over; this copy's exports then only forward.
struct Next {
    status: extern "C" fn(*mut u8, usize) -> usize,
    channel: extern "C" fn(*mut u8, usize) -> usize,
    start: extern "C" fn() -> i32,
    skip: extern "C" fn() -> i32,
    relaunch: extern "C" fn() -> i32,
    /// None: a version from before CHANGE CONFIG.
    restart: Option<extern "C" fn() -> i32>,
    boot_ok: extern "C" fn() -> i32,
    find: extern "C" fn(*const c_char, *mut u8, usize) -> usize,
    set_vm: extern "C" fn(*mut c_void),
}
static NEXT: OnceLock<Next> = OnceLock::new();

/// Ok(false): the version ships no loader of its own.
#[cfg(target_os = "android")]
fn hand_over(l: &Loose, h: &Handover) -> Result<bool, String> {
    if !l.has(LOADER) {
        return Ok(false);
    }
    let bytes = l.read(LOADER).ok_or("damaged")?;
    let p = loose::private_copy(&private(), LOADER, &bytes).map_err(|e| e.to_string())?;
    std::env::set_var(HANDOVER_ENV, "1");
    let lib = open(&p);
    std::env::remove_var(HANDOVER_ENV);
    let lib = lib?;
    let sym = |n: &CStr| {
        let p = unsafe { libc::dlsym(lib, n.as_ptr()) };
        if p.is_null() {
            Err(format!("no {}", n.to_string_lossy()))
        } else {
            Ok(p)
        }
    };
    // Every symbol first: once Enter answers 0 the newer loader owns the session.
    unsafe {
        use std::mem::transmute as t;
        let next = Next {
            status: t::<*mut c_void, extern "C" fn(*mut u8, usize) -> usize>(sym(c"EvrUpdateStatus")?),
            channel: t::<*mut c_void, extern "C" fn(*mut u8, usize) -> usize>(sym(c"EvrUpdateChannel")?),
            start: t::<*mut c_void, extern "C" fn() -> i32>(sym(c"EvrUpdateStart")?),
            skip: t::<*mut c_void, extern "C" fn() -> i32>(sym(c"EvrUpdateSkip")?),
            relaunch: t::<*mut c_void, extern "C" fn() -> i32>(sym(c"EvrUpdateRelaunch")?),
            restart: sym(c"EvrRestart").ok().map(|p| t::<*mut c_void, extern "C" fn() -> i32>(p)),
            boot_ok: t::<*mut c_void, extern "C" fn() -> i32>(sym(c"EvrUpdateBootOk")?),
            find: t::<*mut c_void, extern "C" fn(*const c_char, *mut u8, usize) -> usize>(sym(c"EvrFind")?),
            set_vm: t::<*mut c_void, extern "C" fn(*mut c_void)>(sym(c"EvrSetJavaVm")?),
        };
        let enter = t::<*mut c_void, extern "C" fn(*const c_char) -> i32>(sym(c"EvrLoaderEnter")?);
        let j = std::ffi::CString::new(serde_json::to_string(h).unwrap_or_default()).map_err(|_| "handover text")?;
        match enter(j.as_ptr()) {
            0 => {
                let _ = NEXT.set(next);
                Ok(true)
            }
            r => Err(format!("it answered {r}")),
        }
    }
}

/// Called by the APK's loader in the newer one. 0 = took over; anything else: the caller goes on by itself.
#[no_mangle]
pub extern "C" fn EvrLoaderEnter(text: *const c_char) -> i32 {
    guarded(-1, || {
        if text.is_null() {
            return -2;
        }
        let t = unsafe { CStr::from_ptr(text) }.to_bytes();
        let Some((baseline, version, lib_dir)) = read_handover(t) else { return -2 };
        enter(baseline, version, lib_dir)
    })
}

/// (baseline, version, lib_dir)
fn read_handover(t: &[u8]) -> Option<(Version, Version, String)> {
    let h: Handover = serde_json::from_slice(t).ok()?;
    if h.abi != HANDOVER_ABI {
        return None;
    }
    Some((Version::parse(&h.baseline)?, Version::parse(&h.version)?, h.lib_dir))
}

#[cfg(target_os = "android")]
fn enter(baseline: Version, version: Version, lib_dir: String) -> i32 {
    let l = match Loose::open(&root(), version, keys()) {
        Ok(l) => l,
        Err(e) => {
            log(&format!("loader v{}: version {version}: {e}", env!("CARGO_PKG_VERSION")));
            return -3;
        }
    };
    log(&format!("loader v{} takes over (app {baseline})", env!("CARGO_PKG_VERSION")));
    go_on(Some(baseline), lib_dir, Some(l));
    0
}

#[cfg(not(target_os = "android"))]
fn enter(_: Version, _: Version, _: String) -> i32 {
    -4
}

// ---- runtime load ----

/// The version's runtime, else (never in a release loader) an unsigned one put there by adb, else the APK's. The next
/// one is tried when the linker refuses one. Copied to `<private>/evr-runtime.so`: its data folder is beside it.
#[cfg(target_os = "android")]
fn load_runtime(b: &Boot) {
    let version = b.search.loose.as_ref().map(|l| l.version.to_string());
    let base = b.baseline.map_or(env!("CARGO_PKG_VERSION").to_string(), |v| v.to_string());
    let tries = [
        ("installed", version, b.search.loose.as_ref().and_then(|l| l.read(RUNTIME))),
        ("dev drop", Some("dev".to_string()), dev_drop()),
        ("app", Some(base), apk::sibling(&b.lib_dir, BASELINE_RUNTIME)),
    ];
    let installed = b.search.loose.is_some();
    for (what, ver, bytes) in tries {
        let Some(bytes) = bytes else { continue };
        let p = private().join(RUNTIME);
        // Never write over a mapped file: remove first (a mapped library keeps its old inode).
        let _ = std::fs::remove_file(&p);
        if let Err(e) = std::fs::create_dir_all(private()).and_then(|_| std::fs::write(&p, &bytes)) {
            log(&format!("runtime ({what}): cannot write the private copy: {e}"));
            continue;
        }
        let h = match open(&p) {
            Ok(h) => h,
            Err(e) => {
                log(&format!("runtime ({what}) refused by the linker: {e}"));
                continue;
            }
        };
        let f = unsafe { libc::dlsym(h, c"EvrRuntimeStart".as_ptr()) };
        if f.is_null() {
            log(&format!("runtime ({what}) has no EvrRuntimeStart"));
            continue;
        }
        let start = unsafe { std::mem::transmute::<*mut c_void, extern "C" fn(*const c_char) -> i32>(f) };
        FELL_BACK.store(installed && what != "installed", std::sync::atomic::Ordering::Relaxed);
        let ver = std::ffi::CString::new(ver.unwrap_or_else(|| "?".into())).unwrap_or_default();
        log(&format!("runtime ({what}) {} start -> {}", ver.to_string_lossy(), start(ver.as_ptr())));
        let ready = unsafe { libc::dlsym(h, c"EvrRuntimeVrapiReady".as_ptr()) };
        if !ready.is_null() {
            let _ = VRAPI_READY.set(unsafe { std::mem::transmute::<*mut c_void, extern "C" fn()>(ready) });
        }
        return;
    }
    log("no runtime could be loaded; the game goes on without it");
}

/// `<root>/evr-runtime.so`, for developers. Release loaders do not look at it: it is not signed.
fn dev_drop() -> Option<Vec<u8>> {
    if cfg!(evr_release) {
        return None;
    }
    std::fs::read(root().join(RUNTIME)).ok()
}

// ---- ELF constructor ----

#[cfg(target_os = "android")]
#[used]
#[link_section = ".init_array"]
static CTOR: extern "C" fn() = {
    extern "C" fn ctor() {
        if std::env::var_os(HANDOVER_ENV).is_some() {
            return; // the newer copy: the APK's loader calls EvrLoaderEnter
        }
        if std::panic::catch_unwind(early).is_err() {
            alog("panic in the loader constructor (caught; the game goes on)");
        }
    }
    ctor
};

// ---- exports ----

/// "evr-loader-quest <version>": quest/kit/check_release.py looks for it in what a release publishes.
#[no_mangle]
pub extern "C" fn EvrLoaderVersion() -> *const c_char {
    concat!("evr-loader-quest ", env!("CARGO_PKG_VERSION"), "\0").as_ptr().cast()
}

fn guarded<T>(bad: T, f: impl FnOnce() -> T) -> T {
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(f)).unwrap_or_else(|_| {
        alog("panic in an export (caught)");
        bad
    })
}

/// Writes `s` (no NUL) when it fits; returns its length either way.
fn give(s: &str, buf: *mut u8, cap: usize) -> usize {
    if !buf.is_null() && s.len() <= cap {
        unsafe { std::ptr::copy_nonoverlapping(s.as_ptr(), buf, s.len()) };
    }
    s.len()
}

/// Where a file comes from: `versions/<installed>`, then the CDN packs in use. 0: nothing loose, use the APK's (a
/// library: dlopen its plain name). Else the length of the path written to `buf` (with a NUL when it is < `cap`).
///
/// * `name` = `lib<x>.so`: a library. It is hashed and copied to the app's private folder; the path is ready for dlopen.
/// * a name with a `/`: a data file by its path in the version or pack, returned in place, size checked.
#[no_mangle]
pub extern "C" fn EvrFind(name: *const c_char, buf: *mut u8, cap: usize) -> usize {
    if let Some(n) = NEXT.get() {
        return (n.find)(name, buf, cap);
    }
    guarded(0, || {
        if name.is_null() {
            return 0;
        }
        let Ok(name) = (unsafe { CStr::from_ptr(name) }).to_str() else { return 0 };
        let Some(p) = BOOT.get().and_then(|b| find(&b.search, &private(), name)) else { return 0 };
        let n = give(&p, buf, cap);
        if !buf.is_null() && n < cap {
            unsafe { *buf.add(n) = 0 };
        }
        n
    })
}

fn find(s: &Search, private: &std::path::Path, name: &str) -> Option<String> {
    if name.contains('/') {
        return s.file(name).map(|p| p.to_string_lossy().to_string());
    }
    let (bytes, from) = s.library(name)?;
    match loose::private_copy(private, name, &bytes) {
        Ok(p) => {
            log(&format!("{name} from the {}", if from == loose::From::Pack { "CDN pack" } else { "installed version" }));
            Some(p.to_string_lossy().to_string())
        }
        Err(e) => {
            log(&format!("{name}: no private copy ({e}); the app's is used"));
            None
        }
    }
}

/// The Java VM, from our libvrapi.so's JNI_OnLoad: only the restart needs it.
#[no_mangle]
pub extern "C" fn EvrSetJavaVm(vm: *mut c_void) {
    if let Some(n) = NEXT.get() {
        return (n.set_vm)(vm);
    }
    #[cfg(target_os = "android")]
    {
        restart::set_vm(vm);
        // Called from libvrapi.so's JNI_OnLoad: the VrApi library in use is in memory, and the game has not started.
        if let Some(ready) = VRAPI_READY.get() {
            ready();
        }
    }
    #[cfg(not(target_os = "android"))]
    let _ = vm;
}

/// Writes the update status as UTF-8 JSON (no NUL) into `buf` when it fits; returns its length either way.
#[no_mangle]
pub extern "C" fn EvrUpdateStatus(buf: *mut u8, cap: usize) -> usize {
    match NEXT.get() {
        Some(n) => (n.status)(buf, cap),
        None => guarded(0, || give(&session().status_json(), buf, cap)),
    }
}

/// Writes this boot's update channel ("stable"/"beta") into `buf` when it fits; returns its length either way. 0 until
/// the worker has decided it.
#[no_mangle]
pub extern "C" fn EvrUpdateChannel(buf: *mut u8, cap: usize) -> usize {
    match NEXT.get() {
        Some(n) => (n.channel)(buf, cap),
        None => guarded(0, || CHANNEL.get().map_or(0, |c| give(c, buf, cap))),
    }
}

/// Download, verify and stage the offer (blocks; call from a worker thread). 0 started, 1 nothing to do, -1 panicked.
#[no_mangle]
pub extern "C" fn EvrUpdateStart() -> i32 {
    if let Some(n) = NEXT.get() {
        return (n.start)();
    }
    guarded(-1, || {
        if !session().start(&updater(&local_config())) {
            return 1;
        }
        let st = session().status();
        log(&format!("update {}: {:?} {}", st.version, st.state, st.error));
        0
    })
}

/// Save `skipped = <offered version>`. 0 ok, -1 failed.
#[no_mangle]
pub extern "C" fn EvrUpdateSkip() -> i32 {
    if let Some(n) = NEXT.get() {
        return (n.skip)();
    }
    guarded(-1, || match session().skip(&updater(&local_config())) {
        Ok(()) => {
            log(&format!("skip {}", session().status().version));
            0
        }
        Err(e) => {
            log(&format!("skip failed: {e}"));
            -1
        }
    })
}

/// Opens the app again and ends this process, so the staged version boots. If Android does not open it, the process ends
/// all the same and the player opens it. Returns only when nothing is staged (1).
#[no_mangle]
pub extern "C" fn EvrUpdateRelaunch() -> i32 {
    if let Some(n) = NEXT.get() {
        return (n.relaunch)();
    }
    let st = session().status();
    if st.state != evr_updater::Phase::Staged || !st.relaunch {
        return 1;
    }
    end_and_reopen()
}

/// Opens the app again and ends this process with nothing staged: CHANGE CONFIG wrote another config.json. Returns
/// only when it cannot (1).
#[no_mangle]
pub extern "C" fn EvrRestart() -> i32 {
    match NEXT.get() {
        Some(n) => n.restart.map_or(1, |f| f()),
        None => end_and_reopen(),
    }
}

#[cfg(target_os = "android")]
fn end_and_reopen() -> i32 {
    match std::panic::catch_unwind(restart::relaunch) {
        Ok(Ok(())) => log("restart: Android was asked to open the app again"),
        Ok(Err(e)) => log(&format!("restart: {e}; open the app again by hand")),
        Err(_) => log("restart: panic (caught); open the app again by hand"),
    }
    // At once: startActivity comes back with the request already in the system server (restart.rs says why not later).
    unsafe { libc::_exit(0) } // no destructors while the game's threads run
}

#[cfg(not(target_os = "android"))]
fn end_and_reopen() -> i32 {
    1
}

/// The main menu is up: the installed version boots (it can become `last_good`).
#[no_mangle]
pub extern "C" fn EvrUpdateBootOk() -> i32 {
    if let Some(n) = NEXT.get() {
        return (n.boot_ok)();
    }
    if FELL_BACK.load(std::sync::atomic::Ordering::Relaxed) {
        log("main menu reached, but not with the installed version's runtime: the boot stays counted against it");
        return -1;
    }
    guarded(-1, || match updater(&local_config()).boot_ok() {
        Ok(()) => {
            log("boot ok (main menu reached)");
            0
        }
        Err(e) => {
            log(&format!("boot ok failed: {e}"));
            -1
        }
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn every_account_has_its_own_private_folder() {
        let p = |uid| private_for(uid, "com.readyatdawn.r15").to_string_lossy().to_string();
        assert_eq!(p(10_194), "/data/data/com.readyatdawn.r15/files/evr");
        assert_eq!(p(1_010_194), "/data/user/10/com.readyatdawn.r15/files/evr");
        assert_eq!(p(1_110_001), "/data/user/11/com.readyatdawn.r15/files/evr");
    }

    #[test]
    fn package_name_from_cmdline() {
        assert_eq!(package_from(b"com.readyatdawn.r15\0\0\0"), "com.readyatdawn.r15");
        assert_eq!(package_from(b"com.readyatdawn.afk:remote\0x"), "com.readyatdawn.afk");
        for bad in [&b""[..], b"\0", b"<pre-initialized>", b"zygote64/x", b"../../x", b"\xff\xfe"] {
            assert_eq!(package_from(bad), FALLBACK_PKG);
        }
    }

    #[test]
    fn channel_order_config_then_atlas_then_stable() {
        let atlas = ("https://x/devtest/manifest.signed.json".to_string(), "beta".to_string());
        let none = LocalConfig::default();
        assert_eq!(feed_and_channel(&none, None), (DEFAULT_FEED.into(), "stable".into()));
        assert_eq!(feed_and_channel(&none, Some(&atlas)), atlas);
        let own = LocalConfig { channel: Some("beta".into()), ..Default::default() };
        assert_eq!(feed_and_channel(&own, Some(&atlas)), (DEFAULT_FEED.into(), "beta".into()));
    }

    #[test]
    fn handover_text() {
        let h = Handover { abi: HANDOVER_ABI, version: "0.10.12".into(), baseline: "0.10.11".into(), lib_dir: "/x!/lib".into() };
        let t = serde_json::to_vec(&h).unwrap();
        assert_eq!(read_handover(&t), Some((Version(0, 10, 11), Version(0, 10, 12), "/x!/lib".into())));
        let other = serde_json::to_vec(&Handover { abi: 99, ..h }).unwrap();
        for bad in [&other[..], b"", b"{}", b"[]"] {
            assert_eq!(read_handover(bad), None);
        }
    }

    #[test]
    fn exports_answer_before_and_without_a_start() {
        let mut b = [0u8; 8];
        for n in [c"libx.so", c"a/b", c"../x", c""] {
            assert_eq!(EvrFind(n.as_ptr(), b.as_mut_ptr(), b.len()), 0);
        }
        assert_eq!(EvrFind(std::ptr::null(), std::ptr::null_mut(), 0), 0);
        assert_eq!(EvrUpdateChannel(b.as_mut_ptr(), b.len()), 0);
        let n = EvrUpdateStatus(b.as_mut_ptr(), b.len());
        assert!(n > b.len() && b == [0; 8], "too small: only the length");
        assert_eq!(EvrUpdateRelaunch(), 1);
        assert_eq!(EvrRestart(), 1);
    }
}
