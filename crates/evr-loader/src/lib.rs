//! EVR loader (PC). The only file a player installs by hand; kept small and stable.
//!
//! As it is loaded, it writes the default `_local\config.json` when the player has none (`game_config`).
//!
//! Before echovr.exe's entry point runs it:
//! 0. with `-autoupdate`, takes a newer release at once instead of offering it in the menu (`auto_update`),
//! 1. promotes a staged update and counts the boot (rollback after repeated failed boots; not on a `-server`),
//! 2. loads `evr-runtime.dll` from the active loose folder if the release ships one,
//! 3. in dev mode only (`plugins\config.json` `"dev": true`), loads every `*.dll` in `plugins\local\` by name order.
//!
//! Then a worker thread checks the feed. It never asks anything itself: the runtime's UPDATES card and panel read the
//! offer and drive the update through the `EvrUpdate*` exports below (Update downloads, verifies and stages; Skip
//! saves the skip; Restart now relaunches the game). The verified offer never leaves this DLL; the runtime only sees
//! its status as JSON.
//!
//! Layout next to echovr.exe (`bin\win10`): `hid.dll` (this loader), `plugins\` (updater state, versions,
//! active loose folder), `CDN\` (cosmetic and poster cache, filled by the runtime).

#![cfg(windows)]

use base64::{engine::general_purpose::STANDARD as B64, Engine};
use evr_manifest::PinnedKey;
use evr_updater::{channel, Config, Decision, Session, Updater};
use std::fs::OpenOptions;
use std::io::Write;
use std::path::PathBuf;
use std::sync::OnceLock;
use windows_sys::Win32::Foundation::HINSTANCE;
use windows_sys::Win32::System::Environment::{GetCommandLineA, GetCommandLineW};
use windows_sys::Win32::System::LibraryLoader::{DisableThreadLibraryCalls, GetModuleHandleW, GetProcAddress, LoadLibraryW};
use windows_sys::Win32::System::Memory::{VirtualProtect, PAGE_EXECUTE_READWRITE};
use windows_sys::Win32::System::Diagnostics::Debug::{FlushInstructionCache, IMAGE_NT_HEADERS64};
use windows_sys::Win32::System::SystemServices::IMAGE_DOS_HEADER;
use windows_sys::Win32::System::Threading::{GetCurrentProcess, TerminateProcess};
use windows_sys::Win32::System::SystemServices::DLL_PROCESS_ATTACH;

mod game_config;

mod pinned {
    include!(concat!(env!("OUT_DIR"), "/pinned.rs"));
}

/// Stable releases (built from the GitHub branch `Main`). Beta testers get their feed from Atlas (see `resolve_channel`).
const DEFAULT_FEED: &str = "https://github.com/echo-vrce/EVR-Runtime/releases/latest/download/manifest.signed.json";

#[derive(serde::Deserialize, Default)]
#[serde(default)]
struct LocalConfig {
    /// Dev override: with `feed` or `channel` set, Atlas is not asked for the channel.
    feed: Option<String>,
    channel: Option<String>,
    /// Set to true to treat a skipped update as new (the panel opens by itself again).
    show_skipped: bool,
    /// Developer machine: never count failed boots (killing the game while iterating would roll back).
    dev: bool,
    /// The runtime's own switches (runtime_main.cpp): EchoCombat and the map loader are on unless set false.
    combat: Option<bool>,
    maps: Option<bool>,
}

fn game_dir() -> PathBuf {
    std::env::current_exe().ok().and_then(|p| p.parent().map(PathBuf::from)).unwrap_or_default()
}

fn root() -> PathBuf {
    game_dir().join("plugins")
}

fn log(msg: &str) {
    let _ = std::fs::create_dir_all(root());
    if let Ok(mut f) = OpenOptions::new().create(true).append(true).open(root().join("evr-loader.log")) {
        let t = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map_or(0, |d| d.as_secs());
        let _ = writeln!(f, "{t} {msg}");
    }
}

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

fn wide(s: &str) -> Vec<u16> {
    s.encode_utf16().chain(Some(0)).collect()
}

fn relaunch() {
    let exe = std::env::current_exe().unwrap();
    let args: Vec<String> = std::env::args().skip(1).collect();
    log(&format!("relaunch {} {:?}", exe.display(), args));
    match std::process::Command::new(&exe).args(&args).current_dir(exe.parent().unwrap()).spawn() {
        // End at once: a normal exit from a worker thread runs every DLL's detach while the game's threads still run.
        Ok(_) => unsafe {
            TerminateProcess(GetCurrentProcess(), 0);
        },
        Err(e) => log(&format!("relaunch failed: {e}")),
    }
}

/// The (feed, channel) Atlas gave this boot; unset until the worker has asked.
static RESOLVED: OnceLock<(String, String)> = OnceLock::new();
/// The channel whose content this boot uses, once decided (`EvrUpdateChannel`).
static CHANNEL: OnceLock<String> = OnceLock::new();

fn updater(lc: &LocalConfig) -> Updater {
    let (feed, channel) = match (&lc.feed, &lc.channel, RESOLVED.get()) {
        (None, None, Some((f, c))) => (f.clone(), c.clone()),
        _ => (
            lc.feed.clone().unwrap_or_else(|| DEFAULT_FEED.into()),
            lc.channel.clone().unwrap_or_else(|| "stable".into()),
        ),
    };
    Updater::new(Config { root: root(), feed, channel, keys: keys() })
}

/// Worker thread, before the feed check: asks Atlas whether this player is a beta tester (`/beta` in Discord) and
/// remembers the beta feed if so. Skipped when `plugins\config.json` sets `feed` or `channel` (dev override).
/// A server that cannot be asked leaves the last answer (`channel::settle`).
fn resolve_channel(lc: &LocalConfig) {
    if lc.feed.is_some() || lc.channel.is_some() {
        log("channel: feed/channel set in config.json, Atlas not asked");
        return;
    }
    let path = game_dir().join("..").join("..").join("_local").join("config.json");
    let login = std::fs::read(&path).ok().and_then(|b| channel::parse_game_config(&b));
    let answer = login.as_ref().map(channel::ask_atlas);
    if let Some(Err(e)) = &answer {
        log(&format!("channel: Atlas not asked: {e}"));
    }
    let base = login.as_ref().map(|l| l.base.as_str());
    let (channel, why) = channel::settle(&root().join("channel.json"), base, answer);
    log(&format!("channel: {why}"));
    if let channel::Channel::Beta { feed } = channel {
        log(&format!("channel: feed {feed}"));
        let _ = RESOLVED.set((feed, "beta".into()));
    }
}

/// This start's channel, asked once: on the worker, or before the runtime starts when that needs it (a server's
/// downloads, `-autoupdate`).
fn settle_channel(lc: &LocalConfig) {
    static ONCE: std::sync::Once = std::sync::Once::new();
    ONCE.call_once(|| {
        resolve_channel(lc);
        let _ = CHANNEL.set(channel::content(&updater(lc).cfg.channel, lc.channel.is_some()));
    });
}

fn has_arg(name: &str) -> bool {
    std::env::args_os().skip(1).any(|a| a.eq_ignore_ascii_case(name))
}

/// `-autoupdate`, ours alone: the game ends on a switch it does not know, so it is blanked in the command line before the
/// game reads it. The variable tells the runtime, and any restart of the game, which inherits it.
const AUTO_UPDATE: &str = "-autoupdate";
const AUTO_UPDATE_VAR: &str = "EVR_AUTOUPDATE";

fn take_auto_update() -> bool {
    if has_arg(AUTO_UPDATE) {
        std::env::set_var(AUTO_UPDATE_VAR, "1");
        // Both are the process's own copies, which the game's C runtime reads after us.
        unsafe {
            let w = GetCommandLineW() as *mut u16;
            let n = (0..).take_while(|&i| *w.add(i) != 0).count();
            blank(std::slice::from_raw_parts_mut(w, n), AUTO_UPDATE);
            let a = GetCommandLineA() as *mut u8;
            let n = (0..).take_while(|&i| *a.add(i) != 0).count();
            blank(std::slice::from_raw_parts_mut(a, n), AUTO_UPDATE);
        }
    }
    std::env::var_os(AUTO_UPDATE_VAR).is_some()
}

/// Overwrites every whole argument `name` (any case, quoted or not) in a command line with spaces.
fn blank<C: Copy + Into<u32> + From<u8>>(line: &mut [C], name: &str) {
    let is = |c: C, b: u8| c.into() < 128 && (c.into() as u8).eq_ignore_ascii_case(&b);
    let edge = |c: Option<&C>| c.is_none_or(|&c| matches!(c.into(), 0x20 | 0x09 | 0x22));
    let n = name.len();
    for at in 1..(line.len() + 1).saturating_sub(n) {
        let here = line[at..at + n].iter().zip(name.bytes()).all(|(&c, b)| is(c, b));
        if !here || !edge(line.get(at - 1)) || !edge(line.get(at + n)) {
            continue;
        }
        let quoted = is(line[at - 1], b'"') && line.get(at + n).is_some_and(|&c| is(c, b'"'));
        let (from, to) = if quoted { (at - 1, at + n + 1) } else { (at, at + n) };
        line[from..to].fill(C::from(b' '));
    }
}

/// Servers of one install start together: one updates and promotes, the others wait here and find it installed. Held
/// until dropped. (Opened for writing: Windows refuses to lock a file opened for appending only.)
fn update_turn(root: &std::path::Path) -> std::io::Result<std::fs::File> {
    std::fs::create_dir_all(root)?;
    let f = OpenOptions::new().create(true).truncate(false).read(true).write(true).open(root.join("update.lock"))?;
    f.lock()?;
    Ok(f)
}

/// `-autoupdate`: a newer release (a skipped one too) is downloaded, checked and staged now, before `boot` promotes it, so
/// this very start runs it: nothing to click and no restart. Anything that fails leaves the installed version to start.
fn auto_update(lc: &LocalConfig) {
    let u = updater(lc);
    match u.check() {
        Ok(Decision::Prompt(o) | Decision::Skipped(o)) => {
            log(&format!("autoupdate: {} ({} files)", o.manifest.version, o.build.files.len()));
            match u.stage(&o, |_, _| {}) {
                Ok(_) => log(&format!("autoupdate: {} staged", o.manifest.version)),
                Err(e) => log(&format!("autoupdate failed, the installed version starts: {e}")),
            }
        }
        Ok(Decision::UpToDate) => log("autoupdate: up to date"),
        Err(e) => log(&format!("autoupdate: check failed, the installed version starts: {e}")),
    }
}

fn local_config() -> LocalConfig {
    std::fs::read(root().join("config.json")).ok().and_then(|b| serde_json::from_slice(&b).ok()).unwrap_or_default()
}

/// What `game_config::ensure` did in this process.
static GAME_CONFIG: OnceLock<String> = OnceLock::new();

/// Runs on the game's main thread, before echovr.exe's entry point: promote a staged update, then load and start the
/// runtime so its engine hooks are in place before the engine initialises.
fn early() {
    let _ = std::fs::create_dir_all(game_dir().join("CDN"));
    log(&format!("loader start v{} pid {}", env!("CARGO_PKG_VERSION"), std::process::id()));
    if let Some(s) = GAME_CONFIG.get() {
        log(&format!("game config: {s}"));
    }
    let lc = local_config();
    let (server, auto) = (has_arg("-server"), take_auto_update());
    if server || auto {
        settle_channel(&lc);
    }
    let turn = (server || auto).then(|| update_turn(&root()));
    let alone = !matches!(turn, Some(Err(_)));
    if let Some(Err(e)) = &turn {
        log(&format!("update.lock not held, no autoupdate this time: {e}"));
    }
    if auto && alone && std::panic::catch_unwind(|| auto_update(&lc)).is_err() {
        log("autoupdate panicked: the installed version starts");
    }
    let u = updater(&lc);
    if lc.dev {
        log("dev mode: boot failure counting off");
    }
    let booted = if server { u.boot_server() } else { u.boot() };
    if lc.dev {
        let _ = u.boot_ok();
    }
    match booted {
        Ok(s) => log(&format!("boot installed={:?} last_good={:?} fails={}", s.installed, s.last_good, s.boot_fails)),
        Err(e) => log(&format!("boot error: {e}")),
    }
    drop(turn);
    let runtime = load_runtime(&u);
    if lc.dev {
        let skip = if runtime { built_in(&lc) } else { Vec::new() };
        load_local_plugins(&skip);
    }
}

/// `*.dll` files directly in `dir` (any case of the extension), sorted by file name; empty when `dir` is missing.
fn local_plugin_paths(dir: &std::path::Path) -> Vec<PathBuf> {
    let Ok(entries) = std::fs::read_dir(dir) else { return Vec::new() };
    let mut out: Vec<PathBuf> = entries
        .filter_map(|e| e.ok())
        .filter(|e| e.file_type().map(|t| t.is_file()).unwrap_or(false))
        .map(|e| e.path())
        .filter(|p| p.extension().map(|x| x.eq_ignore_ascii_case("dll")).unwrap_or(false))
        .collect();
    out.sort_by_key(|p| p.file_name().map(|n| n.to_ascii_lowercase()));
    out
}

/// Dev mode only: your own DLLs from `plugins\local\`, after the runtime (so its hooks are in place first). Each is
/// loaded with LoadLibrary (its DllMain runs); a DLL that exports `EvrPluginStart` (extern "C" fn() -> i32) has it
/// called once. Off outside dev mode: otherwise any DLL dropped there would run inside every player's game.
/// Local plugins the running runtime has built in (lower-case file names): EchoCombat's VeilNet, DroneFix, PowerBoost
/// and its content loader, and the map loader. A copy left in `plugins\local\` from before EVR-Runtime ran next to the
/// runtime's own, two of each fighting (an old VeilNet hid the tac mods and reset the RULES every frame, 2026-12-21):
/// the runtime's wins and the copy isn't loaded (the file stays).
fn built_in(lc: &LocalConfig) -> Vec<&'static str> {
    let mut v = Vec::new();
    if lc.combat != Some(false) {
        v.extend(["veilnet.dll", "dronefix.dll", "powerboost.dll", "echocombatcontent.dll"]);
    }
    if lc.maps != Some(false) {
        v.push("echomaploader.dll");
    }
    v
}

fn load_local_plugins(skip: &[&str]) {
    let dir = root().join("local");
    let _ = std::fs::create_dir_all(&dir);
    for p in local_plugin_paths(&dir) {
        let name = p.file_name().map(|n| n.to_string_lossy().to_ascii_lowercase()).unwrap_or_default();
        if skip.contains(&name.as_str()) {
            log(&format!("local plugin {} not loaded: EVR-Runtime has it built in", p.display()));
            continue;
        }
        let threads = process_threads();
        let h = unsafe { LoadLibraryW(wide(&p.to_string_lossy()).as_ptr()) };
        if h.is_null() {
            log(&format!("local plugin {} loaded=false", p.display()));
            continue;
        }
        match unsafe { GetProcAddress(h, b"EvrPluginStart\0".as_ptr()) } {
            Some(f) => {
                let f: extern "C" fn() -> i32 = unsafe { std::mem::transmute(f) };
                log(&format!("local plugin {} loaded=true start -> {}", p.display(), f()));
            }
            None => log(&format!("local plugin {} loaded=true", p.display())),
        }
        // A plugin that starts threads usually hooks the engine from them. The next plugin hooking the same function
        // at the same moment can copy the stock bytes from before the first one's jump went in, and its call-through
        // then skips that plugin for good (EDITHHud's thread cut ForceGrab out of CR15NetGame::Update, 2026-12-21).
        // So the next plugin waits until this one's start-up threads have had their moment.
        if process_threads() > threads {
            std::thread::sleep(std::time::Duration::from_millis(300));
        }
    }
}

/// How many threads this process has now (0 if it can't tell).
fn process_threads() -> usize {
    use windows_sys::Win32::Foundation::{CloseHandle, INVALID_HANDLE_VALUE};
    use windows_sys::Win32::System::Diagnostics::ToolHelp::{
        CreateToolhelp32Snapshot, Thread32First, Thread32Next, TH32CS_SNAPTHREAD, THREADENTRY32,
    };
    let me = std::process::id();
    let snap = unsafe { CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0) };
    if snap == INVALID_HANDLE_VALUE {
        return 0;
    }
    let mut e: THREADENTRY32 = unsafe { std::mem::zeroed() };
    e.dwSize = std::mem::size_of::<THREADENTRY32>() as u32;
    let mut n = 0;
    let mut ok = unsafe { Thread32First(snap, &mut e) } != 0;
    while ok {
        if e.th32OwnerProcessID == me {
            n += 1;
        }
        ok = unsafe { Thread32Next(snap, &mut e) } != 0;
    }
    unsafe { CloseHandle(snap) };
    n
}

fn load_runtime(u: &Updater) -> bool {
    let Some(dir) = u.active_dir() else { return false };
    let rt = dir.join("evr-runtime.dll");
    if !rt.exists() {
        return false;
    }
    let h = unsafe { LoadLibraryW(wide(&rt.to_string_lossy()).as_ptr()) };
    log(&format!("runtime {} loaded={}", rt.display(), !h.is_null()));
    if h.is_null() {
        return false;
    }
    let Some(start) = (unsafe { GetProcAddress(h, b"EvrRuntimeStart\0".as_ptr()) }) else {
        log("runtime has no EvrRuntimeStart");
        return false;
    };
    let start: extern "C" fn(*const u8) -> i32 = unsafe { std::mem::transmute(start) };
    let ver = format!("{}\0", u.state().installed.map(|v| v.to_string()).unwrap_or_default());
    log(&format!("runtime start -> {}", start(ver.as_ptr())));
    true
}

fn session() -> &'static Session {
    static S: OnceLock<Session> = OnceLock::new();
    S.get_or_init(Session::new)
}

/// Worker thread: check the feed once and hand the result to the session the runtime reads.
fn run() {
    let lc = local_config();
    settle_channel(&lc);
    let u = updater(&lc);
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

// ---- the runtime's interface (C ABI; the Quest loader exports the same names) ----

/// Writes the update status as UTF-8 JSON (no NUL) into `buf` when it fits; returns its length either way.
/// `{"state": "checking|none|offer|downloading|staged|failed", "version", "title", "notes": [..], "files", "bytes",
/// "relaunch", "skipped", "done", "total", "error"}`.
#[no_mangle]
pub extern "C" fn EvrUpdateStatus(buf: *mut u8, cap: usize) -> usize {
    let json = session().status_json();
    if !buf.is_null() && json.len() <= cap {
        unsafe { std::ptr::copy_nonoverlapping(json.as_ptr(), buf, json.len()) };
    }
    json.len()
}

/// Writes this boot's update channel ("stable" / "beta"; UTF-8, no NUL) into `buf` when it fits and returns its
/// length either way; 0 while the worker has not decided yet (it asks Atlas first).
#[no_mangle]
pub extern "C" fn EvrUpdateChannel(buf: *mut u8, cap: usize) -> usize {
    let Some(c) = CHANNEL.get() else { return 0 };
    if !buf.is_null() && c.len() <= cap {
        unsafe { std::ptr::copy_nonoverlapping(c.as_ptr(), buf, c.len()) };
    }
    c.len()
}

/// Download, verify and stage the offer (blocks until done; call it from a worker thread). 0 started, 1 nothing to do.
#[no_mangle]
pub extern "C" fn EvrUpdateStart() -> i32 {
    let u = updater(&local_config());
    match std::panic::catch_unwind(|| session().start(&u)) {
        Ok(true) => {
            let st = session().status();
            log(&format!("update {}: {:?} {}", st.version, st.state, st.error));
            0
        }
        Ok(false) => 1,
        Err(_) => {
            log("update panicked");
            -1
        }
    }
}

/// Save `skipped = <offered version>`. 0 ok, -1 failed.
#[no_mangle]
pub extern "C" fn EvrUpdateSkip() -> i32 {
    let u = updater(&local_config());
    match session().skip(&u) {
        Ok(()) => {
            log(&format!("skip {}", session().status().version));
            0
        }
        Err(e) => {
            log(&format!("skip failed: {e}"));
            -1
        }
    }
}

/// Relaunch the game (same arguments) once a staged update needs it, then end this process. Returns only on failure.
#[no_mangle]
pub extern "C" fn EvrUpdateRelaunch() -> i32 {
    let st = session().status();
    if st.state != evr_updater::Phase::Staged || !st.relaunch {
        return 1;
    }
    relaunch();
    -1
}

/// The main menu is up: the installed version boots (it can become `last_good`).
#[no_mangle]
pub extern "C" fn EvrUpdateBootOk() -> i32 {
    let u = updater(&local_config());
    match u.boot_ok() {
        Ok(()) => {
            log("boot ok (main menu reached)");
            0
        }
        Err(e) => {
            log(&format!("boot ok failed: {e}"));
            -1
        }
    }
}

// ---- entry-point hook: run `early()` on the main thread before echovr.exe's own entry ----

static mut ENTRY: usize = 0;
static mut SAVED: [u8; 14] = [0; 14];

unsafe fn write_code(at: usize, bytes: &[u8]) {
    let mut old = 0u32;
    VirtualProtect(at as _, bytes.len(), PAGE_EXECUTE_READWRITE, &mut old);
    std::ptr::copy_nonoverlapping(bytes.as_ptr(), at as *mut u8, bytes.len());
    VirtualProtect(at as _, bytes.len(), old, &mut old);
    FlushInstructionCache(GetCurrentProcess(), at as _, bytes.len());
}

extern "system" fn entry_hook() -> u32 {
    unsafe {
        let entry = ENTRY;
        write_code(entry, &*std::ptr::addr_of!(SAVED));
        if std::panic::catch_unwind(early).is_err() {
            log("early panicked");
        }
        std::thread::spawn(|| {
            if std::panic::catch_unwind(run).is_err() {
                log("loader panicked");
            }
        });
        let original: extern "system" fn() -> u32 = std::mem::transmute(entry);
        original()
    }
}

unsafe fn hook_entry() -> bool {
    let base = GetModuleHandleW(std::ptr::null()) as usize;
    let dos = &*(base as *const IMAGE_DOS_HEADER);
    let nt = &*((base + dos.e_lfanew as usize) as *const IMAGE_NT_HEADERS64);
    let entry = base + nt.OptionalHeader.AddressOfEntryPoint as usize;
    ENTRY = entry;
    std::ptr::copy_nonoverlapping(entry as *const u8, std::ptr::addr_of_mut!(SAVED) as *mut u8, 14);
    let mut jmp = [0xFFu8, 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]; // jmp [rip+0]; dq target
    jmp[6..].copy_from_slice(&(entry_hook as usize as u64).to_le_bytes());
    write_code(entry, &jmp);
    true
}

/// The game's own executable names, lowercased. echovr.exe is the stock live build; echovr_openxr.exe is EchoXR's
/// patched copy (it renames the game so its OpenXR runtime loads), and echoarena.exe / echocombat.exe are the
/// classic-build names. A tool that loads hid.dll under any other name is left alone, so the loader never patches a
/// process whose entry point is not the game's.
fn is_game_exe(name: &str) -> bool {
    matches!(name, "echovr.exe" | "echovr_openxr.exe" | "echoarena.exe" | "echocombat.exe")
}

#[no_mangle]
extern "system" fn DllMain(h: HINSTANCE, reason: u32, _: *mut core::ffi::c_void) -> i32 {
    if reason == DLL_PROCESS_ATTACH {
        unsafe {
            DisableThreadLibraryCalls(h);
            // Only patch the entry when loaded by the game itself (not a tool that loads hid.dll).
            let exe = std::env::current_exe().ok().and_then(|p| p.file_name().map(|n| n.to_string_lossy().to_lowercase()));
            if exe.as_deref().map(is_game_exe).unwrap_or(false) {
                // Now and not in `early()`: other loaders (nEVR's) may read the config from a thread before that.
                let game = game_dir().join("..").join("..");
                let done = std::panic::catch_unwind(|| game_config::ensure(&game));
                let _ = GAME_CONFIG.set(done.unwrap_or_else(|_| "panicked".into()));
                hook_entry();
            }
        }
    }
    1
}

#[cfg(test)]
mod game_exe_tests {
    use super::is_game_exe;

    #[test]
    fn matches_game_executables() {
        for n in ["echovr.exe", "echovr_openxr.exe", "echoarena.exe", "echocombat.exe"] {
            assert!(is_game_exe(n), "{n} should be a game exe");
        }
    }

    #[test]
    fn rejects_tools_and_launchers() {
        for n in ["echoxr.exe", "echoxrhands.exe", "echoxrsettings.exe", "echoquest.exe", "notepad.exe", ""] {
            assert!(!is_game_exe(n), "{n} should not be a game exe");
        }
    }
}

#[cfg(test)]
mod command_line_tests {
    use super::blank;

    fn blanked(line: &str) -> String {
        let mut b = line.as_bytes().to_vec();
        blank(&mut b, "-autoupdate");
        let mut w: Vec<u16> = line.encode_utf16().collect();
        blank(&mut w, "-autoupdate");
        assert_eq!(String::from_utf16(&w).unwrap().as_bytes(), b);
        String::from_utf8(b).unwrap()
    }

    #[test]
    fn takes_only_the_switch() {
        assert_eq!(
            blanked(r#""C:\Echo VR\echovr.exe" -server -autoupdate -timestep "120-180""#),
            format!(r#""C:\Echo VR\echovr.exe" -server {} -timestep "120-180""#, " ".repeat(11))
        );
        assert_eq!(blanked("e.exe -AutoUpdate"), format!("e.exe {}", " ".repeat(11)));
        assert_eq!(blanked(r#"e.exe "-autoupdate" -x"#), format!("e.exe {} -x", " ".repeat(13)));
    }

    #[test]
    fn leaves_everything_else() {
        for l in ["e.exe -autoupdater", "e.exe x-autoupdate", "-autoupdate", "e.exe", ""] {
            assert_eq!(blanked(l), l);
        }
    }
}

#[cfg(test)]
mod update_turn_tests {
    #[test]
    fn one_at_a_time() {
        let dir = std::env::temp_dir().join(format!("evr-update-turn-{}", std::process::id()));
        let first = super::update_turn(&dir).unwrap();
        let second = std::fs::OpenOptions::new().read(true).write(true).open(dir.join("update.lock")).unwrap();
        assert!(second.try_lock().is_err());
        drop(first);
        assert!(second.try_lock().is_ok());
        drop(second);
        let _ = std::fs::remove_dir_all(&dir);
    }
}

#[cfg(test)]
mod local_plugin_tests {
    use super::local_plugin_paths;

    #[test]
    fn lists_only_dlls_in_name_order() {
        let dir = std::env::temp_dir().join(format!("evr-local-plugins-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(dir.join("sub.dll")).unwrap();
        for f in ["b.dll", "A.DLL", "notes.txt", "c.dll.off"] {
            std::fs::write(dir.join(f), b"x").unwrap();
        }
        let names: Vec<String> =
            local_plugin_paths(&dir).iter().map(|p| p.file_name().unwrap().to_string_lossy().into_owned()).collect();
        let _ = std::fs::remove_dir_all(&dir);
        assert_eq!(names, ["A.DLL", "b.dll"]);
    }

    #[test]
    fn missing_folder_is_empty() {
        assert!(local_plugin_paths(std::path::Path::new("Z:/no/such/evr/folder")).is_empty());
    }
}
