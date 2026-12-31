//! Which update channel this player gets, asked from Atlas at boot.
//!
//! Every player is on `stable` (releases built from the GitHub branch `Main`). Players a global operator added with
//! Atlas's Discord command `/beta` are on `beta` (releases built from `DevTest`). The loader asks Atlas with the
//! game's own login from `_local\config.json` (the same `discordid` + `password` the game logs in with):
//!
//! 1. `POST <apiservice_host>/evr/runtime/token {"discord_id","password"}` -> `access_token`
//! 2. `GET <apiservice_host>/evr/runtime/channel` (Bearer) -> `{"channel":"stable"}` or `{"channel":"beta","feed":"<url>"}`
//!
//! A server that cannot be asked (nobody signed in, Atlas down, a server without the route) changes nothing: the last
//! answer stays (`settle`). With none so far it is the channel this build was released on (`EVR_CHANNEL`). The manifest's own `channel` is
//! still checked against the channel chosen here, so a beta manifest is never taken on stable and the other way round.

use std::time::Duration;

/// The game's Atlas login, read from `_local\config.json`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GameLogin {
    /// `apiservice_host` without the trailing `/`.
    pub base: String,
    pub discord_id: String,
    pub password: String,
}

/// The channel of a player no server has said anything about: the one of the build they installed. release.yml sets it;
/// a build without it is stable. (0.11.2 took stable: a new install on a server that refuses the question had no content.)
const BUILT_FOR: &str = match option_env!("EVR_CHANNEL") {
    Some(name) => name,
    None => "stable",
};

/// Whether `name` can be a test channel's: small letters, digits and single '-' inside, at most 24. release.yml has the
/// same rule.
fn is_name(name: &str) -> bool {
    (1..=24).contains(&name.len())
        && name.bytes().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == b'-')
        && !name.starts_with('-')
        && !name.ends_with('-')
        && !name.contains("--")
        && !["stable", "main", "devtest"].contains(&name)
}

/// The channel called `name`, with the feed release.yml keeps for it; Atlas names the same address to its testers.
fn channel_named(name: &str) -> Channel {
    let release = match name {
        "beta" => "devtest".to_string(),
        "alpha" => "alpha".to_string(),
        x if is_name(x) => format!("channel-{x}"),
        _ => return Channel::Stable,
    };
    Channel::Beta { feed: format!("https://github.com/echo-vrce/EVR-Runtime/releases/download/{release}/manifest.signed.json") }
}

/// The feed of the channel this build was released on; empty for a local build. `stable`: that of the stable channel.
pub fn build_feed(stable: &str) -> String {
    match option_env!("EVR_CHANNEL").map(channel_named) {
        Some(Channel::Beta { feed }) => feed,
        Some(Channel::Stable) => stable.into(),
        None => String::new(),
    }
}

/// The channel whose CDN content this start uses (`EvrUpdateChannel`). A beta build always has beta's: what a server
/// answers decides which updates are offered, never what the installed build contains. `own`: the player's config.json
/// names the channel, and is taken at its word.
pub fn content(updates: &str, own: bool) -> String {
    content_for(&channel_named(BUILT_FOR), updates, own)
}

fn content_for(build: &Channel, updates: &str, own: bool) -> String {
    match build {
        Channel::Beta { .. } if !own => "beta".into(),
        _ => updates.into(),
    }
}

/// The last answer, kept in a file of the loader's: which server gave it (hashed) and its feed, empty for stable. `name`
/// is what the runtime shows for a test channel ("alpha"); empty when the server gave none.
#[derive(serde::Serialize, serde::Deserialize)]
struct Kept {
    server: String,
    feed: String,
    #[serde(default, skip_serializing_if = "String::is_empty")]
    name: String,
}

fn server_id(base: &str) -> String {
    crate::loose::sha256_hex(base.trim_end_matches('/').to_ascii_lowercase().as_bytes())[..16].to_string()
}

fn keep(file: &std::path::Path, k: &impl serde::Serialize) {
    let tmp = file.with_extension("tmp");
    if let Ok(b) = serde_json::to_vec(k) {
        if let Some(dir) = file.parent() {
            let _ = std::fs::create_dir_all(dir);
        }
        let _ = std::fs::write(&tmp, b).and_then(|_| std::fs::rename(&tmp, file));
    }
}

/// This start's channel, and a line for the log. `answer`: None when nobody could ask. Only the server that made this
/// player a beta tester can end it: CHANGE CONFIG to a server that refuses the question, or knows no testers, took every
/// Quest pack away with the channel (0.11.1, 2026-12-22).
pub fn settle(file: &std::path::Path, base: Option<&str>, answer: Option<Result<Answer, String>>) -> (Channel, String) {
    settle_for(BUILT_FOR, file, base, answer)
}

fn settle_for(
    build: &str,
    file: &std::path::Path,
    base: Option<&str>,
    answer: Option<Result<Answer, String>>,
) -> (Channel, String) {
    let kept = std::fs::read(file).ok().and_then(|b| serde_json::from_slice::<Kept>(&b).ok());
    let kept = kept.filter(|k| k.feed.is_empty() || k.feed.starts_with("https://") || k.feed.starts_with("http://"));
    let server = server_id(base.unwrap_or(""));
    let shown = |name: &str| if is_name(name) { name.to_string() } else { "beta".to_string() };
    match (answer, kept) {
        (Some(Ok((Channel::Beta { feed }, name))), _) => {
            let why = format!("{} (Atlas)", shown(&name));
            keep(file, &Kept { server, feed: feed.clone(), name });
            (Channel::Beta { feed }, why)
        }
        (Some(Ok((Channel::Stable, _))), Some(k)) if k.server != server && !k.feed.is_empty() => {
            (Channel::Beta { feed: k.feed }, format!("{} (kept: another server's tester)", shown(&k.name)))
        }
        (Some(Ok((Channel::Stable, _))), _) => {
            keep(file, &Kept { server, feed: String::new(), name: String::new() });
            (Channel::Stable, "stable (Atlas)".into())
        }
        (_, Some(k)) if k.feed.is_empty() => (Channel::Stable, "stable (kept: Atlas not asked)".into()),
        (_, Some(k)) => (Channel::Beta { feed: k.feed }, format!("{} (kept: Atlas not asked)", shown(&k.name))),
        (_, None) => match channel_named(build) {
            Channel::Stable => (Channel::Stable, "stable (this build's: Atlas not asked)".into()),
            beta => {
                // Only the name, for the runtime to show: without a server it is nobody's answer.
                keep(file, &serde_json::json!({ "name": build }));
                (beta, format!("{build} (this build's: Atlas not asked)"))
            }
        },
    }
}

/// The name of the sign-in by code's file for the server of this config, as features/login makes it: one per server,
/// `session-<first 16 hex digits of the SHA-256 of http(s)://host[:port]>.json`.
pub fn session_file(base: &str) -> String {
    let host = base.find("://").map_or(0, |i| i + 3);
    let end = base[host..].find('/').map_or(base.len(), |i| host + i);
    format!("session-{}.json", &crate::loose::sha256_hex(base[..end].as_bytes())[..16])
}

/// What Atlas answered.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Channel {
    Stable,
    Beta { feed: String },
}

/// The channel, and its name for showing (empty: none).
pub type Answer = (Channel, String);

fn percent_decode(s: &str) -> String {
    let b = s.as_bytes();
    let mut out = Vec::with_capacity(b.len());
    let mut i = 0;
    while i < b.len() {
        match b[i] {
            b'%' if i + 2 < b.len() => match std::str::from_utf8(&b[i + 1..i + 3]).ok().and_then(|h| u8::from_str_radix(h, 16).ok()) {
                Some(v) => {
                    out.push(v);
                    i += 3;
                    continue;
                }
                None => out.push(b'%'),
            },
            b'+' => out.push(b' '),
            c => out.push(c),
        }
        i += 1;
    }
    String::from_utf8_lossy(&out).into_owned()
}

/// The value of `key` in the query string of `url`, decoded; empty when missing.
fn query_value(url: &str, key: &str) -> String {
    let Some((_, q)) = url.split_once('?') else { return String::new() };
    q.split('&')
        .filter_map(|pair| pair.split_once('='))
        .find(|(k, _)| *k == key)
        .map(|(_, v)| percent_decode(v))
        .unwrap_or_default()
}

/// Reads the game's `_local\config.json` text: `apiservice_host`, and `discordid` (or `discord_id`) and `password`
/// from the query of `loginservice_host`. None when any of them is missing.
pub fn parse_game_config(text: &[u8]) -> Option<GameLogin> {
    let j: serde_json::Value = serde_json::from_slice(text).ok()?;
    let base = j.get("apiservice_host")?.as_str()?.trim_end_matches('/').to_string();
    let login = j.get("loginservice_host")?.as_str()?;
    let mut discord_id = query_value(login, "discordid");
    if discord_id.is_empty() {
        discord_id = query_value(login, "discord_id");
    }
    let password = query_value(login, "password");
    if base.is_empty() || discord_id.is_empty() || password.is_empty() {
        return None;
    }
    Some(GameLogin { base, discord_id, password })
}

/// `apiservice_host` of the game's config without the trailing `/`; None when it is no http(s) address.
pub fn api_base(text: &[u8]) -> Option<String> {
    let j: serde_json::Value = serde_json::from_slice(text).ok()?;
    let base = j.get("apiservice_host")?.as_str()?.trim_end_matches('/').to_string();
    (base.starts_with("http://") || base.starts_with("https://")).then_some(base)
}

/// What the Quest's sign-in by code left on the headset (runtime/quest/features/login, `session.json`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum StoredSession {
    /// Nobody signed in by code.
    None,
    /// Signed in, but the access token has run out: the runtime renews it when the game starts.
    Renewing,
    /// A valid access token: the same kind `/evr/runtime/token` answers with.
    Access(String),
}

pub fn parse_session(text: &[u8], now: u64) -> StoredSession {
    let Ok(j) = serde_json::from_slice::<serde_json::Value>(text) else { return StoredSession::None };
    let get = |k: &str| j.get(k).and_then(|v| v.as_str()).filter(|t| plain_token(t));
    if get("refresh_token").is_none() {
        return StoredSession::None;
    }
    let until = j.get("access_until").and_then(|v| v.as_u64()).unwrap_or(0);
    match get("access_token") {
        Some(t) if until > now + 30 => StoredSession::Access(t.to_string()),
        _ => StoredSession::Renewing,
    }
}

/// What may go into a header line.
fn plain_token(t: &str) -> bool {
    (8..=4096).contains(&t.len()) && t.bytes().all(|c| c.is_ascii_alphanumeric() || b"._-+/=".contains(&c))
}

/// Reads Atlas's `/evr/runtime/channel` reply. Beta needs an http(s) feed; anything else is stable.
pub fn parse_channel_reply(body: &[u8]) -> Channel {
    let Ok(j) = serde_json::from_slice::<serde_json::Value>(body) else { return Channel::Stable };
    let feed = j.get("feed").and_then(|v| v.as_str()).unwrap_or("");
    match j.get("channel").and_then(|v| v.as_str()) {
        Some("beta") if feed.starts_with("https://") || feed.starts_with("http://") => {
            Channel::Beta { feed: feed.to_string() }
        }
        _ => Channel::Stable,
    }
}

/// The optional `name` of that reply; empty when there is none or it is no channel's.
fn reply_name(body: &[u8]) -> String {
    let j = serde_json::from_slice::<serde_json::Value>(body).unwrap_or_default();
    j.get("name").and_then(|v| v.as_str()).filter(|n| is_name(n)).unwrap_or_default().to_string()
}

fn agent() -> ureq::Agent {
    ureq::AgentBuilder::new().timeout(Duration::from_secs(8)).user_agent("evr-runtime").build()
}

/// Asks Atlas for this player's channel (two short requests). Err when Atlas could not be asked.
pub fn ask_atlas(login: &GameLogin) -> Result<Answer, String> {
    let agent = agent();
    let token: serde_json::Value = agent
        .post(&format!("{}/evr/runtime/token", login.base))
        .send_json(serde_json::json!({"discord_id": login.discord_id, "password": login.password}))
        .map_err(|e| format!("token: {e}"))?
        .into_json()
        .map_err(|e| format!("token reply: {e}"))?;
    let access = token.get("access_token").and_then(|v| v.as_str()).ok_or("token reply has no access_token")?;
    ask_channel(&agent, &login.base, access)
}

/// The same with a session the player already has (sign-in by code).
pub fn ask_atlas_with_token(base: &str, access: &str) -> Result<Answer, String> {
    ask_channel(&agent(), base, access)
}

fn ask_channel(agent: &ureq::Agent, base: &str, access: &str) -> Result<Answer, String> {
    let mut body = Vec::new();
    agent
        .get(&format!("{base}/evr/runtime/channel"))
        .set("Authorization", &format!("Bearer {access}"))
        .call()
        .map_err(|e| format!("channel: {e}"))?
        .into_reader()
        .take(64 * 1024)
        .read_to_end(&mut body)
        .map_err(|e| format!("channel reply: {e}"))?;
    Ok((parse_channel_reply(&body), reply_name(&body)))
}
use std::io::Read as _;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reads_the_game_login() {
        let cfg = br#"{"apiservice_host":"http://127.0.0.1:7350/","loginservice_host":"ws://127.0.0.1:7350/ws?format=evr&discordid=800000000000000001&password=a%20b%2Bc"}"#;
        assert_eq!(
            parse_game_config(cfg),
            Some(GameLogin {
                base: "http://127.0.0.1:7350".into(),
                discord_id: "800000000000000001".into(),
                password: "a b+c".into()
            })
        );
    }

    #[test]
    fn accepts_discord_id_spelling_and_refuses_missing_parts() {
        let ok = br#"{"apiservice_host":"http://a","loginservice_host":"ws://a/ws?discord_id=1&password=p"}"#;
        assert_eq!(parse_game_config(ok).unwrap().discord_id, "1");
        for bad in [
            &br#"{"loginservice_host":"ws://a/ws?discordid=1&password=p"}"#[..],
            br#"{"apiservice_host":"http://a","loginservice_host":"ws://a/ws?discordid=1"}"#,
            br#"{"apiservice_host":"http://a","loginservice_host":"ws://a/ws"}"#,
            b"not json",
        ] {
            assert_eq!(parse_game_config(bad), None);
        }
    }

    #[test]
    fn session_of_a_code_sign_in() {
        let s = |access: &str, until: u64| {
            serde_json::to_vec(&serde_json::json!({"refresh_token": "refresh.tok", "access_token": access, "access_until": until})).unwrap()
        };
        assert_eq!(parse_session(&s("access.tok", 5000), 1000), StoredSession::Access("access.tok".into()));
        assert_eq!(parse_session(&s("access.tok", 1010), 1000), StoredSession::Renewing, "about to run out");
        assert_eq!(parse_session(&s("", 5000), 1000), StoredSession::Renewing);
        assert_eq!(parse_session(&s("evil\r\nX: 1", 5000), 1000), StoredSession::Renewing, "never into a header");
        for bad in [&b""[..], b"null", b"[]", b"{}", br#"{"access_token":"access.tok","access_until":5000}"#] {
            assert_eq!(parse_session(bad, 1000), StoredSession::None);
        }
        assert_eq!(api_base(br#"{"apiservice_host":"http://a:80/"}"#), Some("http://a:80".into()));
        for bad in [&b"{}"[..], b"x", br#"{"apiservice_host":"ftp://a"}"#] {
            assert_eq!(api_base(bad), None);
        }
    }

    #[test]
    fn a_server_that_cannot_be_asked_changes_nothing() {
        let dir = std::env::temp_dir().join(format!("evr-channel-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        let f = dir.join("channel.json");
        let beta = || Channel::Beta { feed: "https://x/devtest/manifest.signed.json".into() };
        let (a, b) = (Some("http://a:1"), Some("http://b:1"));
        let named = |answer: Option<Result<Channel, String>>| answer.map(|r| r.map(|c| (c, String::new())));
        let of = |base, answer| settle_for("stable", &f, base, named(answer)).0;
        assert_eq!(of(a, Some(Err("401".into()))), Channel::Stable, "never answered");
        assert_eq!(of(None, None), Channel::Stable);
        assert_eq!(of(a, Some(Ok(beta()))), beta());
        assert_eq!(of(b, Some(Err("401".into()))), beta(), "CHANGE CONFIG to a server that refuses the question");
        assert_eq!(of(None, None), beta());
        assert_eq!(of(b, Some(Ok(Channel::Stable))), beta(), "only the server that said beta can end it");
        assert_eq!(of(Some("http://A:1/"), Some(Ok(Channel::Stable))), Channel::Stable);
        assert_eq!(of(a, Some(Err("down".into()))), Channel::Stable, "ended for good");
        std::fs::write(&f, br#"{"server":"","feed":"file:///x"}"#).unwrap();
        assert_eq!(of(a, None), Channel::Stable);
        std::fs::write(&f, b"not json").unwrap();
        assert_eq!(of(a, None), Channel::Stable);
        // A beta build that no server has said anything about; a server's own "stable" goes before it, and stays.
        let _ = std::fs::remove_file(&f);
        let of = |base, answer| settle_for("beta", &f, base, named(answer)).0;
        assert_eq!(of(b, Some(Err("401".into()))), channel_named("beta"));
        assert_eq!(of(None, None), channel_named("beta"));
        assert_eq!(of(a, Some(Ok(Channel::Stable))), Channel::Stable);
        assert_eq!(of(a, Some(Err("down".into()))), Channel::Stable);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// The runtime asks after the login for players without a password (runtime/src/updates/channel_after_login.h) and
    /// writes this file; the next start goes by it.
    #[test]
    fn the_runtimes_answer_counts_at_the_next_start() {
        let f = std::env::temp_dir().join(format!("evr-channel-runtime-{}.json", std::process::id()));
        std::fs::write(&f, br#"{"changed":true,"feed":"https://x/devtest/manifest.signed.json","server":"0123456789abcdef"}"#).unwrap();
        let beta = Channel::Beta { feed: "https://x/devtest/manifest.signed.json".into() };
        assert_eq!(settle_for("stable", &f, None, None).0, beta, "no password in the config: Atlas not asked");
        std::fs::write(&f, br#"{"changed":true,"feed":"","server":"0123456789abcdef"}"#).unwrap();
        assert_eq!(settle_for("beta", &f, None, None).0, Channel::Stable);
        let _ = std::fs::remove_file(&f);
    }

    #[test]
    fn a_test_channel_has_its_own_feed_and_name() {
        let feed = |name| match channel_named(name) {
            Channel::Beta { feed } => feed.rsplit('/').nth(1).unwrap().to_string(),
            Channel::Stable => "stable".into(),
        };
        let want = [("beta", "devtest"), ("alpha", "alpha"), ("testing123", "channel-testing123"), ("stable", "stable")];
        for (name, release) in want.into_iter().chain(["", "Bad_Name", "a--b", "-a", "a-", "main", "devtest"].map(|n| (n, "stable"))) {
            assert_eq!(feed(name), release, "{name}");
        }
        assert_eq!(reply_name(br#"{"channel":"beta","feed":"https://x","name":"testing123"}"#), "testing123");
        for none in [&br#"{"channel":"beta"}"#[..], br#"{"name":"Bad_Name"}"#, br#"{"name":5}"#, b"<html>"] {
            assert_eq!(reply_name(none), "");
        }

        let f = std::env::temp_dir().join(format!("evr-channel-name-{}.json", std::process::id()));
        let _ = std::fs::remove_file(&f);
        let (channel, why) = settle_for("alpha", &f, None, None);
        assert_eq!((channel, why.as_str()), (channel_named("alpha"), "alpha (this build's: Atlas not asked)"));
        assert_eq!(std::fs::read(&f).unwrap(), br#"{"name":"alpha"}"#);
        assert_eq!(settle_for("stable", &f, None, None).0, Channel::Stable, "the name alone is no answer");
        let answer = (channel_named("testing123"), "testing123".to_string());
        assert_eq!(settle_for("alpha", &f, Some("http://a:1"), Some(Ok(answer))).1, "testing123 (Atlas)");
        let (channel, why) = settle_for("alpha", &f, None, None);
        assert_eq!((channel, why.as_str()), (channel_named("testing123"), "testing123 (kept: Atlas not asked)"));
        let _ = std::fs::remove_file(&f);
    }

    #[test]
    fn content_belongs_to_the_build() {
        let beta = Channel::Beta { feed: "https://x".into() };
        assert_eq!(content_for(&beta, "stable", false), "beta", "whatever the server answered");
        assert_eq!(content_for(&beta, "stable", true), "stable");
        assert_eq!(content_for(&Channel::Stable, "beta", false), "beta");
        assert_eq!(content_for(&Channel::Stable, "stable", false), "stable");
    }

    #[test]
    fn session_file_of_a_server() {
        let want = format!("session-{}.json", &crate::loose::sha256_hex(b"http://a:80")[..16]);
        assert_eq!(session_file("http://a:80"), want);
        assert_eq!(session_file("http://a:80/api"), want);
        assert_ne!(session_file("http://b:80"), want);
    }

    #[test]
    fn channel_reply() {
        assert_eq!(
            parse_channel_reply(br#"{"channel":"beta","feed":"https://x/devtest/manifest.signed.json"}"#),
            Channel::Beta { feed: "https://x/devtest/manifest.signed.json".into() }
        );
        assert_eq!(parse_channel_reply(br#"{"channel":"stable"}"#), Channel::Stable);
        assert_eq!(parse_channel_reply(br#"{"channel":"beta"}"#), Channel::Stable, "beta without a feed");
        assert_eq!(parse_channel_reply(br#"{"channel":"beta","feed":"file:///c:/x"}"#), Channel::Stable);
        assert_eq!(parse_channel_reply(b"<html>"), Channel::Stable);
    }
}
