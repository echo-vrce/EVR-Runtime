use super::*;
use evr_manifest::{Changelog, Sig, SignedEnvelope};
use ed25519_dalek::{Signer, SigningKey};
use std::sync::OnceLock;

const BODY: &[u8] = b"runtime-bytes";

fn sk() -> SigningKey {
    SigningKey::from_bytes(&[7; 32])
}
fn keys() -> &'static [PinnedKey] {
    static K: OnceLock<Vec<PinnedKey>> = OnceLock::new();
    K.get_or_init(|| vec![PinnedKey { label: "K1", key: sk().verifying_key().to_bytes() }])
}

fn env(v: Version) -> Vec<u8> {
    env_files(v, &[("evr-runtime.dll", BODY)])
}

/// A signed release of `files` (path, bytes), every one applied on relaunch.
fn env_files(v: Version, files: &[(&str, &[u8])]) -> Vec<u8> {
    env_on("stable", v, files)
}

fn env_on(channel: &str, v: Version, files: &[(&str, &[u8])]) -> Vec<u8> {
    use sha2::Digest;
    let m = Manifest {
        schema: 1,
        version: v,
        channel: channel.into(),
        commit: "c".into(),
        expires: u64::MAX,
        changelog: Changelog { title: "t".into(), notes: vec![], images: vec![] },
        builds: vec![PlatformBuild {
            platform: Platform::current(),
            loader_abi: LOADER_ABI,
            files: files
                .iter()
                .map(|(path, bytes)| FileEntry {
                    path: (*path).into(),
                    url: "mem://".into(),
                    sha256: evr_manifest::hex(&sha2::Sha256::digest(bytes)),
                    size: bytes.len() as u64,
                    apply: Apply::Relaunch,
                })
                .collect(),
        }],
        kit: None,
    };
    let s = serde_json::to_string(&m).unwrap();
    let sig = base64::Engine::encode(&base64::engine::general_purpose::STANDARD, sk().sign(s.as_bytes()).to_bytes());
    serde_json::to_vec(&SignedEnvelope { manifest: s, sigs: vec![Sig { key: "K1".into(), sig }] }).unwrap()
}

fn up(dir: &Path) -> Updater {
    Updater::new(Config { root: dir.into(), feed: String::new(), channel: "stable".into(), keys: keys() })
}

fn offer(u: &Updater, v: Version) -> Offer {
    match u.decide(env(v), 0).unwrap() {
        Decision::Prompt(o) => o,
        _ => panic!("expected prompt"),
    }
}

#[test]
fn skip_then_menu_button_still_sees_it() {
    let d = tempfile::tempdir().unwrap();
    let u = up(d.path());
    let o = offer(&u, Version(1, 0, 0));
    u.skip(o.manifest.version).unwrap();
    assert!(matches!(u.decide(env(Version(1, 0, 0)), 0).unwrap(), Decision::Skipped(_)));
    // a newer release prompts again
    assert!(matches!(u.decide(env(Version(1, 0, 1)), 0).unwrap(), Decision::Prompt(_)));
}

#[test]
fn a_server_takes_the_update_and_is_never_rolled_back() {
    let d = tempfile::tempdir().unwrap();
    let u = up(d.path());
    let ok = |_: &FileEntry| Ok(BODY.to_vec());
    u.stage_with(&offer(&u, Version(1, 0, 0)), &mut |_, _| {}, ok).unwrap();
    u.boot().unwrap();
    u.boot_ok().unwrap();
    u.stage_with(&offer(&u, Version(2, 0, 0)), &mut |_, _| {}, ok).unwrap();
    for _ in 0..MAX_BOOT_FAILS + 3 {
        let s = u.boot_server().unwrap(); // a server never reaches the menu
        assert_eq!((s.installed, s.last_good, s.boot_fails), (Some(Version(2, 0, 0)), Some(Version(1, 0, 0)), 0));
        assert!(s.pending.is_none() && s.bad.is_empty());
    }
}

#[test]
fn stage_boot_and_rollback() {
    let d = tempfile::tempdir().unwrap();
    let u = up(d.path());
    let ok = |_: &FileEntry| Ok(BODY.to_vec());

    u.stage_with(&offer(&u, Version(1, 0, 0)), &mut |_, _| {}, ok).unwrap();
    assert!(matches!(u.decide(env(Version(1, 0, 0)), 0).unwrap(), Decision::UpToDate));
    assert_eq!(u.boot().unwrap().installed, Some(Version(1, 0, 0)));
    u.boot_ok().unwrap();
    assert!(u.active_dir().unwrap().join("evr-runtime.dll").exists());

    assert!(u.boot().is_ok()); // a later quick restart before the menu must not forget 1.0.0 was good
    u.stage_with(&offer(&u, Version(2, 0, 0)), &mut |_, _| {}, ok).unwrap();
    for _ in 0..MAX_BOOT_FAILS {
        assert_eq!(u.boot().unwrap().installed, Some(Version(2, 0, 0)));
    }
    let s = u.boot().unwrap(); // third boot without reaching the menu
    assert_eq!(s.installed, Some(Version(1, 0, 0)));
    assert!(s.bad.contains(&Version(2, 0, 0)));
    assert!(matches!(u.decide(env(Version(2, 0, 0)), 0).unwrap(), Decision::UpToDate));
}

#[test]
fn bad_download_never_lands() {
    let d = tempfile::tempdir().unwrap();
    let u = up(d.path());
    let r = u.stage_with(&offer(&u, Version(1, 0, 0)), &mut |_, _| {}, |_| Ok(b"evil".to_vec()));
    assert!(r.is_err());
    assert!(!d.path().join("versions/1.0.0").exists());
    assert_eq!(u.state().pending, None);
}

/// Answers every request on 127.0.0.1 with `head` and `body`, in pieces.
fn serve(head: String, body: Vec<u8>) -> String {
    use std::io::{Read, Write};
    let l = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
    let at = format!("http://{}/f", l.local_addr().unwrap());
    std::thread::spawn(move || {
        for s in l.incoming() {
            let Ok(mut s) = s else { return };
            let _ = s.read(&mut [0; 4096]);
            let _ = s.write_all(head.as_bytes());
            for part in body.chunks(100_000) {
                let _ = s.write_all(part).and_then(|_| s.flush());
                std::thread::sleep(std::time::Duration::from_millis(5));
            }
        }
    });
    at
}

#[test]
fn download_over_http() {
    let body: Vec<u8> = (0..1_000_000u32).map(|i| (i * 7 >> 3) as u8).collect();
    let ok = |n: usize| format!("HTTP/1.1 200 OK\r\nContent-Length: {n}\r\nConnection: close\r\n\r\n");
    let mut damaged = body.clone();
    damaged[500_000] ^= 1;
    let mut longer = body.clone();
    longer.extend([0; 5000]);
    let cases = [
        ("whole", serve(ok(body.len()), body.clone()), true),
        ("damaged", serve(ok(body.len()), damaged), false),
        ("too long", serve(ok(longer.len()), longer), false),
        ("cut off", serve(ok(body.len()), body[..300_000].to_vec()), false),
        ("not there", serve("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n".into(), vec![]), false),
        ("no network", "http://127.0.0.1:1/f".into(), false),
    ];
    for (what, url, good) in cases {
        let d = tempfile::tempdir().unwrap();
        let u = up(d.path());
        let Decision::Prompt(mut o) = u.decide(env_files(Version(1, 0, 0), &[("evr-runtime.dll", &body)]), 0).unwrap() else { panic!() };
        o.build.files[0].url = url;
        let mut seen = vec![];
        let r = u.stage(&o, |done, total| seen.push((done, total)));
        assert_eq!(r.is_ok(), good, "{what}: {r:?}");
        assert_eq!(u.state().pending.is_some(), good, "{what}");
        assert_eq!(d.path().join("versions/1.0.0").exists(), good, "{what}");
        assert!(seen.windows(2).all(|w| w[0].0 <= w[1].0) && seen.iter().all(|s| s.1 == 1_000_000 && s.0 <= s.1), "{what}");
        if good {
            assert!(seen.len() > 4 && seen.last() == Some(&(1_000_000, 1_000_000)), "progress inside one file: {}", seen.len());
            assert_eq!(fs::read(d.path().join("versions/1.0.0/evr-runtime.dll")).unwrap(), body);
        }
    }
}

#[test]
fn session_reports_offer_progress_and_staged() {
    let d = tempfile::tempdir().unwrap();
    let u = up(d.path());
    let s = Session::new();
    assert_eq!(s.status().state, Phase::Checking);
    s.set_checked(u.decide(env(Version(1, 0, 0)), 0));
    let st = s.status();
    assert_eq!((st.state, st.version.as_str(), st.files, st.relaunch), (Phase::Offer, "1.0.0", 1, true));
    assert!(s.status_json().contains("\"state\":\"offer\""));

    let o = s.begin().unwrap();
    assert!(s.begin().is_none()); // one download at a time
    let r = u.stage_with(&o, &mut |d, t| s.progress(d, t), |_| Ok(BODY.to_vec())).map(|_| ());
    s.finish(r);
    let st = s.status();
    assert_eq!((st.state, st.done, st.total), (Phase::Staged, BODY.len() as u64, BODY.len() as u64));
    assert_eq!(u.state().pending, Some(Version(1, 0, 0)));
}

#[test]
fn session_skip_persists_and_failure_can_retry() {
    let d = tempfile::tempdir().unwrap();
    let u = up(d.path());
    let s = Session::new();
    s.set_checked(u.decide(env(Version(1, 0, 0)), 0));
    let o = s.begin().unwrap();
    s.finish(u.stage_with(&o, &mut |_, _| {}, |_| Ok(b"evil".to_vec())).map(|_| ()));
    assert_eq!(s.status().state, Phase::Failed);
    assert!(s.begin().is_some()); // TRY AGAIN
    s.finish(Err(Error::Net("x".into())));
    s.skip(&u).unwrap();
    let st = s.status();
    assert!(st.skipped && st.state == Phase::Offer && st.error.is_empty());
    assert_eq!(u.state().skipped, Some(Version(1, 0, 0)));
    // next launch: the card still offers it, flagged as skipped
    let s2 = Session::new();
    s2.set_checked(u.decide(env(Version(1, 0, 0)), 0));
    assert!(s2.status().skipped);
}

#[test]
fn session_up_to_date_and_errors_offer_nothing() {
    let s = Session::new();
    s.set_checked(Ok(Decision::UpToDate));
    assert_eq!(s.status().state, Phase::None);
    s.set_checked(Err(Error::Net("offline".into())));
    assert_eq!(s.status().state, Phase::None);
    assert!(s.begin().is_none());
}

#[test]
fn package_set_lands_in_the_version_data_folder() {
    // A release's own package set (runtime content/): data/rad15/win10/{manifests,packages} under the version folder.
    const MANIFEST: &[u8] = b"manifest-bytes";
    const PACKAGE: &[u8] = b"package-bytes";
    let files: [(&str, &[u8]); 3] = [
        ("evr-runtime.dll", BODY),
        ("data/rad15/win10/manifests/54b96321fb9b6ed8", MANIFEST),
        ("data/rad15/win10/packages/54b96321fb9b6ed8_0", PACKAGE),
    ];
    let d = tempfile::tempdir().unwrap();
    let u = up(d.path());
    let o = match u.decide(env_files(Version(1, 0, 0), &files), 0).unwrap() {
        Decision::Prompt(o) => o,
        _ => panic!("expected prompt"),
    };
    assert!(o.needs_relaunch());
    u.stage_with(&o, &mut |_, _| {}, |f| Ok(files.iter().find(|x| x.0 == f.path).unwrap().1.to_vec())).unwrap();
    u.boot().unwrap();
    let dir = u.active_dir().unwrap();
    assert_eq!(fs::read(dir.join("data/rad15/win10/manifests/54b96321fb9b6ed8")).unwrap(), MANIFEST);
    assert_eq!(fs::read(dir.join("data/rad15/win10/packages/54b96321fb9b6ed8_0")).unwrap(), PACKAGE);
}

#[test]
fn unchanged_files_are_copied_from_the_installed_version() {
    // 1.0.0 installed with a package set; 1.1.0 ships the same set and a new dll: only the dll is fetched.
    const PACKAGE: &[u8] = b"package-bytes";
    let v1: [(&str, &[u8]); 2] = [("evr-runtime.dll", BODY), ("data/rad15/win10/packages/54b96321fb9b6ed8_0", PACKAGE)];
    let v2: [(&str, &[u8]); 2] = [("evr-runtime.dll", b"new-dll"), ("data/rad15/win10/packages/54b96321fb9b6ed8_0", PACKAGE)];
    let d = tempfile::tempdir().unwrap();
    let u = up(d.path());
    let o = match u.decide(env_files(Version(1, 0, 0), &v1), 0).unwrap() {
        Decision::Prompt(o) => o,
        _ => panic!("expected prompt"),
    };
    u.stage_with(&o, &mut |_, _| {}, |f| Ok(v1.iter().find(|x| x.0 == f.path).unwrap().1.to_vec())).unwrap();
    u.boot().unwrap();
    let o = match u.decide(env_files(Version(1, 1, 0), &v2), 0).unwrap() {
        Decision::Prompt(o) => o,
        _ => panic!("expected prompt"),
    };
    let mut fetched = Vec::new();
    u.stage_with(&o, &mut |_, _| {}, |f| {
        fetched.push(f.path.clone());
        Ok(v2.iter().find(|x| x.0 == f.path).unwrap().1.to_vec())
    })
    .unwrap();
    assert_eq!(fetched, vec!["evr-runtime.dll".to_string()]);
    let staged = d.path().join("versions/1.1.0/data/rad15/win10/packages/54b96321fb9b6ed8_0");
    assert_eq!(fs::read(staged).unwrap(), PACKAGE);
}

// ---- switching channels ----

const V13: Version = Version(1, 0, 13);
const V14: Version = Version(1, 0, 14);
const V15: Version = Version(1, 0, 15);
const V16: Version = Version(1, 0, 16);

fn on(dir: &Path, channel: &str) -> Updater {
    Updater::new(Config { root: dir.into(), feed: format!("https://x/{channel}"), channel: channel.into(), keys: keys() })
}

/// What a start on `u`'s channel is offered while its feed holds `v`.
fn offered(u: &Updater, v: Version) -> Option<Offer> {
    match u.decide(env_on(&u.cfg.channel, v, &[("evr-runtime.so", BODY)]), 0).unwrap() {
        Decision::Prompt(o) => Some(o),
        Decision::Skipped(_) => panic!("skipped"),
        Decision::UpToDate => None,
    }
}

fn accept(u: &Updater, v: Version) {
    let o = offered(u, v).expect("an offer");
    u.stage_with(&o, &mut |_, _| {}, |_| Ok(BODY.to_vec())).unwrap();
}

fn plays(u: &Updater, v: Version) {
    assert_eq!(u.boot().unwrap().installed, Some(v));
    u.boot_ok().unwrap();
}

#[test]
fn another_channel_offers_its_version_once_also_a_lower_one() {
    let d = tempfile::tempdir().unwrap();
    let (stable, beta) = (on(d.path(), "stable"), on(d.path(), "beta"));
    accept(&beta, V15);
    assert!(offered(&beta, V14).is_none(), "the same channel, before the restart");
    plays(&beta, V15);
    assert!(offered(&beta, V14).is_none(), "the same channel");
    assert!(stable.decide(env_on("beta", V14, &[("evr-runtime.so", BODY)]), 0).is_err(), "another channel's manifest");
    for _ in 0..2 {
        for (to, v) in [(&stable, V14), (&beta, V15)] {
            assert!(offered(to, v).is_some());
            accept(to, v); // not answered the first time: offered again
            assert!(offered(to, v).is_none(), "staged");
            plays(to, v);
            assert!(offered(to, v).is_none(), "installed");
        }
    }
    // Skipped: it stays so, also after a start on the other channel.
    stable.skip(V14).unwrap();
    assert!(offered(&beta, V15).is_none());
    assert!(matches!(stable.decide(env(V14), 0).unwrap(), Decision::Skipped(_)));
    // The same number: nothing to install, and from then on it is stable's.
    assert!(offered(&stable, V15).is_none());
    assert!(offered(&stable, V13).is_none());
    assert!(offered(&beta, V13).is_some());
}

#[test]
fn a_switch_that_never_boots_is_rolled_back_and_not_offered_again() {
    let d = tempfile::tempdir().unwrap();
    let (stable, beta) = (on(d.path(), "stable"), on(d.path(), "beta"));
    accept(&beta, V15);
    plays(&beta, V15);
    accept(&stable, V14);
    for _ in 0..MAX_BOOT_FAILS {
        assert_eq!(stable.boot().unwrap().installed, Some(V14));
    }
    assert_eq!(stable.boot().unwrap().installed, Some(V15));
    assert!(offered(&stable, V14).is_none());
    assert!(offered(&beta, V15).is_none());
    assert!(offered(&stable, V13).is_some(), "1.0.15 is still beta's");
}

#[test]
fn a_version_without_a_noted_feed_counts_as_this_channels() {
    let d = tempfile::tempdir().unwrap();
    let (stable, beta) = (on(d.path(), "stable"), on(d.path(), "beta"));
    accept(&beta, V15);
    plays(&beta, V15);
    fs::remove_file(d.path().join("versions/1.0.15/feed.json")).unwrap(); // as an older loader installs it
    assert!(beta.decide(b"no manifest".to_vec(), 0).is_err());
    assert!(offered(&beta, V14).is_none());
    assert!(offered(&stable, V14).is_some(), "noted by the check before");
}

#[test]
fn loose_older_version_of_another_channel_loads_until_the_app_changes() {
    let d = tempfile::tempdir().unwrap();
    // An app released on alpha.
    let app = |dir: &Path, channel: &str, v| {
        let mut u = on(dir, channel).with_baseline(Some(v));
        u.app_feed = "https://x/alpha".into();
        u
    };
    let u = app(d.path(), "stable", V16);
    assert!(offered(&app(d.path(), "alpha", V16), V15).is_none(), "the app's own channel");
    assert!(offered(&u, V16).is_none(), "the app's own version");
    assert!(offered(&u, V13).is_none(), "its loader would never offer the way back");
    accept(&u, V14);
    for _ in 0..2 {
        assert_eq!(boots(&u), Some(V14));
        u.boot_ok().unwrap();
        assert!(offered(&u, V14).is_none());
    }
    accept(&u, V15); // stable's next one, still below the app
    assert_eq!(boots(&u), Some(V15));
    let newer = Version(1, 0, 17);
    assert_eq!(boots(&app(d.path(), "stable", newer)), None, "a newer app wins");
    assert!(offered(&app(d.path(), "alpha", newer), V15).is_none());
    // An app from before 1.0.14 would pass it over at every start.
    let d = tempfile::tempdir().unwrap();
    let old = app(d.path(), "stable", V13);
    assert!(offered(&old, Version(1, 0, 12)).is_none());
    assert!(offered(&old, V14).is_some());
}

// ---- the loose folder of a headset (loose.rs) ----

use crate::loose::{self, From, Search};

const RT: &str = "evr-runtime.so";
const LDR: &str = "libevr_loader.so";
const NEEDED: &[&str] = &[RT, LDR, "lib/libvrapi.so"];

fn quest(dir: &Path) -> Updater {
    up(dir).with_baseline(Some(Version(0, 9, 0)))
}

fn install(u: &Updater, v: Version, files: &[(&str, &[u8])]) {
    let Decision::Prompt(o) = u.decide(env_files(v, files), 0).unwrap() else { panic!("expected prompt") };
    u.stage_with(&o, &mut |_, _| {}, |f| Ok(files.iter().find(|x| x.0 == f.path).unwrap().1.to_vec())).unwrap();
}

fn boots(u: &Updater) -> Option<Version> {
    u.boot_loose(NEEDED, &mut Vec::new()).map(|l| l.version)
}

#[test]
fn loose_empty_folder_is_the_baseline() {
    let d = tempfile::tempdir().unwrap();
    assert_eq!(boots(&quest(d.path())), None);
    assert_eq!(boots(&quest(&d.path().join("not/there/yet"))), None);
}

#[test]
fn loose_rollback_to_last_good_then_baseline() {
    let d = tempfile::tempdir().unwrap();
    let u = quest(d.path());
    install(&u, Version(1, 0, 0), &[(RT, BODY)]);
    assert_eq!(boots(&u), Some(Version(1, 0, 0)));
    u.boot_ok().unwrap();
    install(&u, Version(1, 1, 0), &[(RT, b"two")]);
    for _ in 0..MAX_BOOT_FAILS {
        assert_eq!(boots(&u), Some(Version(1, 1, 0)));
    }
    assert_eq!(boots(&u), Some(Version(1, 0, 0)), "1.1.0 never reached the menu");
    // last good now fails too: nothing is left but the APK
    for _ in 1..MAX_BOOT_FAILS {
        assert_eq!(boots(&u), Some(Version(1, 0, 0)));
    }
    assert_eq!(boots(&u), None);
    assert_eq!(boots(&u), None, "and it stays there");
    let s = u.state();
    assert!(s.bad.contains(&Version(1, 0, 0)) && s.bad.contains(&Version(1, 1, 0)));
}

#[test]
fn loose_first_update_that_never_boots_goes_back_to_the_baseline() {
    let d = tempfile::tempdir().unwrap();
    let u = quest(d.path());
    install(&u, Version(1, 0, 0), &[(RT, BODY)]);
    for _ in 0..MAX_BOOT_FAILS {
        assert_eq!(boots(&u), Some(Version(1, 0, 0)));
    }
    assert_eq!(boots(&u), None);
    assert!(matches!(u.decide(env_files(Version(1, 0, 0), &[(RT, BODY)]), 0).unwrap(), Decision::UpToDate));
}

#[test]
fn loose_damaged_version_is_passed_over_and_offered_again() {
    for how in 0..5 {
        let d = tempfile::tempdir().unwrap();
        let u = quest(d.path());
        install(&u, Version(1, 0, 0), &[(RT, BODY)]);
        assert_eq!(boots(&u), Some(Version(1, 0, 0)));
        u.boot_ok().unwrap();
        install(&u, Version(1, 1, 0), &[(RT, b"two"), (LDR, b"loader")]);
        let v = d.path().join("versions/1.1.0");
        match how {
            0 => fs::write(v.join(RT), b"twx").unwrap(),
            1 => fs::remove_file(v.join(LDR)).unwrap(),
            2 => fs::remove_dir_all(&v).unwrap(),
            3 => fs::write(v.join("manifest.signed.json"), b"\0\xffnot json").unwrap(),
            _ => {
                // another version's files under this name
                fs::remove_dir_all(&v).unwrap();
                fs::create_dir(&v).unwrap();
                for f in [RT, "manifest.signed.json"] {
                    fs::copy(d.path().join("versions/1.0.0").join(f), v.join(f)).unwrap();
                }
            }
        }
        assert_eq!(boots(&u), Some(Version(1, 0, 0)), "case {how}");
        assert!(u.state().bad.is_empty(), "damage is not a bad release");
        let again = u.decide(env_files(Version(1, 1, 0), &[(RT, b"two")]), 0).unwrap();
        assert!(matches!(again, Decision::Prompt(_)), "case {how}");
    }
}

#[test]
fn loose_unsigned_manifest_never_loads() {
    let d = tempfile::tempdir().unwrap();
    let u = quest(d.path());
    install(&u, Version(1, 0, 0), &[(RT, BODY)]);
    let p = d.path().join("versions/1.0.0/manifest.signed.json");
    let mut e: SignedEnvelope = serde_json::from_slice(&fs::read(&p).unwrap()).unwrap();
    e.manifest = e.manifest.replace(&loose::sha256_hex(BODY), &loose::sha256_hex(b"evil"));
    fs::write(&p, serde_json::to_vec(&e).unwrap()).unwrap();
    fs::write(d.path().join("versions/1.0.0").join(RT), b"evil").unwrap();
    assert_eq!(boots(&u), None);
}

#[test]
fn loose_newer_app_beats_an_older_loose_version() {
    let d = tempfile::tempdir().unwrap();
    install(&quest(d.path()), Version(1, 0, 0), &[(RT, BODY)]);
    // the player installed a newer APK over it
    let u = up(d.path()).with_baseline(Some(Version(1, 0, 0)));
    assert_eq!(boots(&u), None);
    assert!(matches!(u.decide(env_files(Version(1, 0, 0), &[(RT, BODY)]), 0).unwrap(), Decision::UpToDate));
    assert!(matches!(u.decide(env_files(Version(1, 0, 1), &[(RT, BODY)]), 0).unwrap(), Decision::Prompt(_)));
}

#[test]
fn loose_folder_full_of_rubbish() {
    let rubbish: [&[u8]; 6] = [b"", b"\0\0\0", b"[1,2", b"{\"installed\":\"../../x\"}", b"{\"installed\":7}", b"null"];
    for r in rubbish {
        let d = tempfile::tempdir().unwrap();
        fs::write(d.path().join("state.json"), r).unwrap();
        fs::create_dir_all(d.path().join("cdn/packs/zz")).unwrap();
        fs::write(d.path().join("cdn/cdn.json"), r).unwrap();
        fs::write(d.path().join("versions"), b"a file, not a folder").unwrap();
        assert_eq!(boots(&quest(d.path())), None);
        assert!(loose::packs_in_use(d.path(), &mut Vec::new()).is_empty());
    }
    // state.json is a folder: it cannot be saved, so nothing loose is trusted (no boot count, no way back)
    let d = tempfile::tempdir().unwrap();
    install(&quest(d.path()), Version(1, 0, 0), &[(RT, BODY)]);
    fs::remove_file(d.path().join("state.json")).unwrap();
    fs::create_dir_all(d.path().join("state.json/x")).unwrap();
    assert_eq!(boots(&quest(d.path())), None);
    // the whole EVR folder is a file
    let f = d.path().join("EVR");
    fs::write(&f, b"x").unwrap();
    assert_eq!(boots(&quest(&f)), None);
}

fn pack(root: &Path, id: char, files: &[(&str, &[u8])]) -> (String, String) {
    let sha: String = std::iter::repeat_n(id, 64).collect();
    let dir = root.join("cdn/packs").join(&sha);
    let mut j = serde_json::Map::new();
    for (p, b) in files {
        if evr_manifest::check_path(p).is_ok() {
            fs::create_dir_all(dir.join(p).parent().unwrap()).unwrap();
            fs::write(dir.join(p), b).unwrap();
        }
        j.insert(p.to_string(), serde_json::json!({"sha256": loose::sha256_hex(b), "size": b.len()}));
    }
    fs::create_dir_all(&dir).unwrap();
    let raw = serde_json::to_vec(&serde_json::json!({"format": 1, "id": "combat", "files": j})).unwrap();
    fs::write(dir.join("pack.json"), &raw).unwrap();
    (sha, loose::sha256_hex(&raw))
}

fn use_packs(root: &Path, list: serde_json::Value) -> Vec<loose::Pack> {
    fs::write(root.join("cdn/cdn.json"), serde_json::to_vec(&serde_json::json!({"in_use": list, "x": 1})).unwrap()).unwrap();
    loose::packs_with(root, &mut Vec::new(), &|_| true)
}

#[test]
fn finder_order_version_then_packs_then_apk() {
    let d = tempfile::tempdir().unwrap();
    let u = quest(d.path());
    install(&u, Version(1, 0, 0), &[(RT, BODY), ("lib/liba.so", b"A-ver"), ("data/x", b"xv")]);
    let l = u.boot_loose(NEEDED, &mut Vec::new());
    let (p1, h1) = pack(d.path(), 'a', &[("lib/arm64-v8a/liba.so", b"A-p1"), ("lib/arm64-v8a/libb.so", b"B-p1")]);
    let (p2, _) = pack(
        d.path(),
        'b',
        &[("lib/arm64-v8a/libb.so", b"B-p2"), ("lib/arm64-v8a/libc.so", b"C-p2"), ("data/x", b"xp"), ("afk/y", b"yp")],
    );
    let packs = use_packs(d.path(), serde_json::json!([{"sha256": p1, "pack_json_sha256": h1}, p2]));
    assert_eq!(packs.len(), 2);
    let s = Search { loose: l, packs };
    assert_eq!(s.library("liba.so"), Some((b"A-ver".to_vec(), From::Version)));
    assert_eq!(s.library("libb.so"), Some((b"B-p1".to_vec(), From::Pack)));
    assert_eq!(s.library("libc.so"), Some((b"C-p2".to_vec(), From::Pack)));
    assert_eq!(s.library("libd.so"), None);
    assert_eq!(fs::read(s.file("data/x").unwrap()).unwrap(), b"xv");
    assert_eq!(fs::read(s.file("afk/y").unwrap()).unwrap(), b"yp");
    assert_eq!(s.file("afk/z"), None);
    assert_eq!(s.library_hashes().len(), 6); // evr-runtime.so, A-ver, A-p1, B-p1, B-p2, C-p2
}

#[test]
fn finder_refuses_damage_and_strange_names() {
    let d = tempfile::tempdir().unwrap();
    let (p, _) = pack(d.path(), 'a', &[("lib/arm64-v8a/liba.so", b"good")]);
    fs::write(d.path().join("cdn/packs").join(&p).join("lib/arm64-v8a/liba.so"), b"evil").unwrap();
    fs::write(d.path().join("cdn/packs").join(&p).join("lib/arm64-v8a/libnew.so"), b"unlisted").unwrap();
    fs::write(d.path().join("secret.so"), b"s").unwrap();
    let s = Search { loose: None, packs: use_packs(d.path(), serde_json::json!([p])) };
    assert_eq!(s.packs.len(), 1);
    for n in ["liba.so", "libnew.so", "../secret.so", "lib/../../secret.so", "/etc/hosts", "", "lib..so", "liba.so\0", "lib a.so"] {
        assert_eq!(s.library(n), None, "{n:?}");
    }
    for n in ["../secret.so", "/etc/hosts", "a//b", "C:/x", "a\\b", "./x"] {
        assert_eq!(s.file(n), None, "{n:?}");
    }
    // a pack that lists an unsafe path, one with the wrong pack.json, one with a bad name: none is used
    let (bad, _) = pack(d.path(), 'c', &[("../../out", b"x")]);
    let (ok, _) = pack(d.path(), 'd', &[("lib/arm64-v8a/libd.so", b"d")]);
    let zero = "0".repeat(64);
    let list = serde_json::json!([bad, {"sha256": ok, "pack_json_sha256": zero}, "../packs", {"sha256": 5}, null, zero]);
    assert!(use_packs(d.path(), list).is_empty());
}

#[test]
fn private_copies_are_written_once_repaired_and_pruned() {
    let d = tempfile::tempdir().unwrap();
    let a = loose::private_copy(d.path(), "liba.so", b"one").unwrap();
    assert_eq!(a.file_name().unwrap(), "liba.so");
    assert_eq!(loose::private_copy(d.path(), "liba.so", b"one").unwrap(), a);
    fs::write(&a, b"broken").unwrap();
    loose::private_copy(d.path(), "liba.so", b"one").unwrap();
    assert_eq!(fs::read(&a).unwrap(), b"one");
    let b = loose::private_copy(d.path(), "libb.so", b"two").unwrap();
    assert!(loose::private_copy(d.path(), "../x.so", b"two").is_err());
    fs::create_dir_all(d.path().join("libs/other")).unwrap();
    assert_eq!(loose::prune_private(d.path(), &[loose::sha256_hex(b"two")].into()), 1);
    assert!(!a.exists() && b.exists() && d.path().join("libs/other").exists());
}

#[test]
fn a_pack_with_an_unknown_library_is_not_used() {
    let d = tempfile::tempdir().unwrap();
    let (known, _) = pack(d.path(), 'a', &[("lib/arm64-v8a/liba.so", b"known")]);
    let (mixed, _) = pack(d.path(), 'b', &[("lib/arm64-v8a/liba.so", b"known"), ("lib/arm64-v8a/libb.so", b"new"), ("data/x", b"x")]);
    let (data, _) = pack(d.path(), 'c', &[("data/x", b"x")]);
    let list = serde_json::json!([known, mixed, {"sha256": mixed, "only": ["liba.so"]}, data]);
    use_packs(d.path(), list);
    let names = |packs: Vec<loose::Pack>| packs.into_iter().map(|p| p.sha256).collect::<Vec<_>>();
    let reviewed = loose::sha256_hex(b"known");
    let mut notes = Vec::new();
    assert_eq!(names(loose::packs_with(d.path(), &mut notes, &|s| s == reviewed)), [known, data.clone()]);
    assert!(notes.iter().all(|n| n.contains("libb.so")) && notes.len() == 2, "{notes:?}");
    // The built-in list knows none of these.
    assert_eq!(names(loose::packs_in_use(d.path(), &mut Vec::new())), [data]);
}

#[test]
fn a_pack_listed_with_only_gives_nothing_else() {
    let d = tempfile::tempdir().unwrap();
    let files: [(&str, &[u8]); 3] =
        [("lib/arm64-v8a/libvrapi.so", b"vr"), ("lib/arm64-v8a/lib0123456789abcdef.so", b"script"), ("afk/a.on", b"")];
    let (sha, j) = pack(d.path(), 'a', &files);
    let search = |only: Option<serde_json::Value>| {
        let mut one = serde_json::json!({"sha256": sha, "pack_json_sha256": j});
        if let Some(o) = only {
            one["only"] = o;
        }
        loose::Search { loose: None, packs: use_packs(d.path(), serde_json::json!([one])) }
    };
    let s = search(None);
    assert!(s.library("libvrapi.so").is_some() && s.library("lib0123456789abcdef.so").is_some() && s.file("afk/a.on").is_some());
    let s = search(Some(serde_json::json!(["libvrapi.so"])));
    assert_eq!(s.library("libvrapi.so").unwrap().0, b"vr");
    assert!(s.library("lib0123456789abcdef.so").is_none() && s.file("afk/a.on").is_none());
    assert_eq!(s.library_hashes().len(), 1);
    assert!(search(Some(serde_json::json!(7))).library("libvrapi.so").is_none());
}
