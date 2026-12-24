//! HTTP(S) and SHA-256 for the Quest runtime, behind a C ABI (`runtime/quest/platform/evr_http_quest.h`).
//!
//! Behaviour mirrors the PC runtime's WinHTTP `evr::Http` (`runtime/src/core/core_pc.cpp`):
//! - every request carries `Content-Type: application/json`, plus `Authorization: Bearer <t>` when a token is given;
//! - a non-empty payload is sent as the body; an empty one sends no body;
//! - redirects are followed (up to 10, WinHTTP's default count) by this crate, not by ureq, so that the token rule
//!   below holds; method handling as ureq 2.12.1 does it: 301/302/303 turn any method but GET/HEAD into a body-less
//!   GET, 307/308 are followed only for GET/HEAD/OPTIONS/TRACE (otherwise the 3xx is the reply);
//! - the token (`Authorization`, the only credential header this layer adds) is resent on a redirect only while the
//!   new URL has the SAME ORIGIN as the original request: scheme, host (case-insensitive) and port all equal, with
//!   the default ports normalised (443 for https, 80 for http). https -> http never carries it, nor does another
//!   port of the same host. Once a hop leaves the origin the token is dropped for the rest of the chain, even if a
//!   later hop comes back to the original origin (A -> B -> A gets no token at the second A);
//! - timeouts: connect 10 s, write 20 s, read 20 s (WinHttpSetTimeouts(10000, 10000, 20000, 20000));
//! - "ok" means the transfer completed, whatever the HTTP status; a body longer than `max_bytes` makes ok false and
//!   reading STOPS at `max_bytes + 1` bytes (the rest is never read);
//! - HTTPS always verifies the certificate chain and host name against the compiled-in Mozilla roots. There is no
//!   switch to turn that off: no code path builds a TLS config without verification. Plain `http://` is allowed.

use std::ffi::{c_char, CStr, CString};
use std::io::Read;
use std::sync::OnceLock;
use std::time::Duration;

use sha2::{Digest, Sha256};

fn agent() -> &'static ureq::Agent {
    static AGENT: OnceLock<ureq::Agent> = OnceLock::new();
    AGENT.get_or_init(|| {
        ureq::AgentBuilder::new()
            .timeout_connect(Duration::from_secs(10))
            .timeout_read(Duration::from_secs(20))
            .timeout_write(Duration::from_secs(20))
            // Redirects are followed in `request` below (ureq's own rule compares the host only, see `same_origin`).
            .redirects(0)
            .user_agent("evr-runtime")
            .build()
    })
}

/// WinHTTP's default redirect count.
const MAX_REDIRECTS: usize = 10;

/// (scheme, host, port) of an absolute URL, lower-cased, default port filled in; None when it does not parse or the
/// scheme has no default port. Parsed by ureq (the `url` crate inside it), so it agrees with what ureq connects to.
fn origin(url: &str) -> Option<(String, String, u16)> {
    let u = agent().request("GET", url).request_url().ok()?;
    let scheme = u.scheme().to_ascii_lowercase();
    let default = match scheme.as_str() {
        "https" => 443,
        "http" => 80,
        _ => return None,
    };
    Some((scheme, u.host().to_ascii_lowercase(), u.port().unwrap_or(default)))
}

/// The redirect token rule: true only when `next` has the same origin as `first` (both must parse).
fn same_origin(first: &str, next: &str) -> bool {
    match (origin(first), origin(next)) {
        (Some(a), Some(b)) => a == b,
        _ => false,
    }
}

/// Resolves a Location header against the absolute URL it came from (RFC 3986 section 5.2 reference forms:
/// absolute, `//authority...`, `/path`, `?query`, relative path, empty). Dot segments are left to ureq's URL parser,
/// which removes them. The fragment is dropped (it is never sent). User info in the base is not carried over.
fn join(base: &str, location: &str) -> Option<String> {
    let loc = location.split('#').next().unwrap_or("");
    let has_scheme = loc
        .find(':')
        .map(|i| {
            let s = &loc[..i];
            !s.is_empty()
                && s.as_bytes()[0].is_ascii_alphabetic()
                && s.bytes().all(|c| c.is_ascii_alphanumeric() || c == b'+' || c == b'-' || c == b'.')
        })
        .unwrap_or(false);
    if has_scheme {
        return Some(loc.to_string());
    }
    if loc.is_empty() {
        return Some(base.split('#').next().unwrap_or("").to_string());
    }
    let b = agent().request("GET", base).request_url().ok()?;
    let authority = match b.port() {
        Some(p) => format!("{}:{}", b.host(), p),
        None => b.host().to_string(),
    };
    let root = format!("{}://{}", b.scheme(), authority);
    Some(if let Some(rest) = loc.strip_prefix("//") {
        format!("{}://{}", b.scheme(), rest)
    } else if loc.starts_with('/') {
        format!("{root}{loc}")
    } else if loc.starts_with('?') {
        format!("{root}{}{loc}", b.path())
    } else {
        let p = b.path();
        let dir = &p[..p.rfind('/').map(|i| i + 1).unwrap_or(0)];
        format!("{root}{}{loc}", if dir.is_empty() { "/" } else { dir })
    })
}

struct Reply {
    ok: bool,
    status: i64,
    body: Vec<u8>,
    error: String,
}

fn fail(error: String) -> Reply {
    Reply { ok: false, status: 0, body: Vec::new(), error }
}

fn request(method: &str, url: &str, bearer: &str, payload: &[u8], max_bytes: usize) -> Reply {
    let first = url;
    let mut method = method.to_string();
    let mut url = url.to_string();
    let mut payload = payload;
    // The token goes on the first request; on each redirect it goes on only while the hop is same-origin, and once
    // dropped it stays dropped.
    let mut carry_token = !bearer.is_empty();
    let mut redirects = 0;
    let res = loop {
        if carry_token && redirects > 0 && !same_origin(first, &url) {
            carry_token = false;
        }
        let mut req = agent().request(&method, &url).set("Content-Type", "application/json");
        if carry_token {
            req = req.set("Authorization", &format!("Bearer {bearer}"));
        }
        let sent = if payload.is_empty() { req.call() } else { req.send_bytes(payload) };
        let res = match sent {
            Ok(r) => r,
            Err(ureq::Error::Status(_, r)) => r, // any HTTP status is a completed transfer, as on PC
            Err(e) => return fail(e.to_string()),
        };
        if !(300..400).contains(&res.status()) {
            break res;
        }
        let Some(location) = res.header("location") else { break res };
        let next_method = match res.status() {
            301 | 302 | 303 if method == "GET" || method == "HEAD" => method.clone(),
            301 | 302 | 303 => "GET".to_string(),
            307 | 308 if ["GET", "HEAD", "OPTIONS", "TRACE"].contains(&method.as_str()) => method.clone(),
            _ => break res,
        };
        if redirects >= MAX_REDIRECTS {
            return fail(format!("more than {MAX_REDIRECTS} redirects"));
        }
        let Some(next) = join(&url, location) else { return fail(format!("bad redirection: {location}")) };
        redirects += 1;
        method = next_method;
        url = next;
        payload = &[];
    };
    let status = i64::from(res.status());
    let mut body = Vec::new();
    let limit = (max_bytes as u64).saturating_add(1);
    match res.into_reader().take(limit).read_to_end(&mut body) {
        Ok(_) if body.len() > max_bytes => {
            body.truncate(max_bytes);
            Reply { ok: false, status, body, error: format!("body larger than {max_bytes} bytes") }
        }
        Ok(_) => Reply { ok: true, status, body, error: String::new() },
        Err(e) => Reply { ok: false, status, body, error: e.to_string() },
    }
}

unsafe fn str_arg<'a>(p: *const c_char) -> Option<&'a str> {
    if p.is_null() {
        return Some("");
    }
    CStr::from_ptr(p).to_str().ok()
}

/// One request. Returns 1 when the transfer completed (any status), 0 otherwise. `*body` receives a buffer that the
/// caller frees with `evr_http_free(*body, *body_len)` (null when empty). `err` (may be null) receives a NUL-terminated
/// reason, truncated to `err_cap`.
///
/// # Safety
/// Pointers must be valid for the lengths given; strings NUL-terminated UTF-8.
#[no_mangle]
pub unsafe extern "C" fn evr_http_request(
    method: *const c_char,
    url: *const c_char,
    bearer: *const c_char,
    payload: *const u8,
    payload_len: usize,
    max_bytes: usize,
    status: *mut i64,
    body: *mut *mut u8,
    body_len: *mut usize,
    err: *mut c_char,
    err_cap: usize,
) -> i32 {
    let reply = std::panic::catch_unwind(|| {
        let (Some(m), Some(u), Some(b)) = (str_arg(method), str_arg(url), str_arg(bearer)) else {
            return Reply { ok: false, status: 0, body: Vec::new(), error: "argument is not UTF-8".into() };
        };
        let p = if payload.is_null() || payload_len == 0 {
            &[][..]
        } else {
            std::slice::from_raw_parts(payload, payload_len)
        };
        request(m, u, b, p, max_bytes)
    })
    .unwrap_or_else(|_| Reply { ok: false, status: 0, body: Vec::new(), error: "panic".into() });

    if !status.is_null() {
        *status = reply.status;
    }
    if !body.is_null() && !body_len.is_null() {
        *body_len = reply.body.len();
        *body = if reply.body.is_empty() {
            std::ptr::null_mut()
        } else {
            Box::into_raw(reply.body.into_boxed_slice()) as *mut u8
        };
    }
    if !err.is_null() && err_cap > 0 {
        let e = reply.error.as_bytes();
        let n = e.len().min(err_cap - 1);
        std::ptr::copy_nonoverlapping(e.as_ptr(), err as *mut u8, n);
        *err.add(n) = 0;
    }
    i32::from(reply.ok)
}

/// Frees a body returned by `evr_http_request`.
///
/// # Safety
/// `p`/`len` must be exactly what `evr_http_request` returned, freed once.
#[no_mangle]
pub unsafe extern "C" fn evr_http_free(p: *mut u8, len: usize) {
    if !p.is_null() {
        drop(Box::from_raw(std::ptr::slice_from_raw_parts_mut(p, len)));
    }
}

/// SHA-256 of `len` bytes at `data` into `out[32]`.
///
/// # Safety
/// `data` valid for `len` bytes (or null with len 0); `out` valid for 32 bytes.
#[no_mangle]
pub unsafe extern "C" fn evr_sha256(data: *const u8, len: usize, out: *mut u8) {
    let d = if data.is_null() || len == 0 { &[][..] } else { std::slice::from_raw_parts(data, len) };
    let h = Sha256::digest(d);
    std::ptr::copy_nonoverlapping(h.as_ptr(), out, 32);
}

// ---- streaming GET / HEAD and file hashing (the CDN's downloads: runtime/quest/features/cdn) ----

/// Told once per transfer, before any body byte: the final status and the body length (-1 when the server does not say
/// or the transfer is chunked). Return 0 to stop there.
/// `tag` is the ETag, else Last-Modified; `sha256` the X-Sha256 header. "" for a header that is not there.
pub type HeadFn =
    unsafe extern "C" fn(user: *mut std::ffi::c_void, status: i64, length: i64, tag: *const c_char, sha256: *const c_char) -> i32;
/// Body bytes in order. Return 0 to stop.
pub type DataFn = unsafe extern "C" fn(user: *mut std::ffi::c_void, data: *const u8, len: usize) -> i32;

enum Streamed {
    Done,
    Stopped,
    Failed(String),
}

/// GET (or HEAD) without a token, with `Range: bytes=<from>-` when from > 0, following redirects as `request` does.
fn stream(
    url: &str,
    from: u64,
    head: bool,
    on_head: &mut dyn FnMut(i64, i64, &str, &str) -> bool,
    on_data: &mut dyn FnMut(&[u8]) -> bool,
) -> Streamed {
    let mut url = url.to_string();
    let mut redirects = 0;
    let res = loop {
        let mut req = agent().request(if head { "HEAD" } else { "GET" }, &url);
        if from > 0 {
            req = req.set("Range", &format!("bytes={from}-"));
        }
        let res = match req.call() {
            Ok(r) => r,
            Err(ureq::Error::Status(_, r)) => r,
            Err(e) => return Streamed::Failed(e.to_string()),
        };
        if ![301, 302, 303, 307, 308].contains(&res.status()) {
            break res;
        }
        let Some(location) = res.header("location") else { break res };
        if redirects >= MAX_REDIRECTS {
            return Streamed::Failed(format!("more than {MAX_REDIRECTS} redirects"));
        }
        let Some(next) = join(&url, location) else { return Streamed::Failed("bad redirection".into()) };
        redirects += 1;
        url = next;
    };
    let length = res.header("content-length").and_then(|v| v.trim().parse::<i64>().ok()).unwrap_or(-1);
    let tag = res.header("etag").or_else(|| res.header("last-modified")).unwrap_or("").trim();
    let sha256 = res.header("x-sha256").unwrap_or("").trim();
    if !on_head(i64::from(res.status()), length, tag, sha256) {
        return Streamed::Stopped;
    }
    if head {
        return Streamed::Done;
    }
    let mut body = res.into_reader();
    let mut buf = vec![0u8; 256 << 10];
    let mut got: i64 = 0;
    loop {
        match body.read(&mut buf) {
            Ok(0) if length >= 0 && got != length => {
                return Streamed::Failed(format!("the body ended after {got} of {length} bytes"))
            }
            Ok(0) => return Streamed::Done,
            Ok(n) => {
                got += n as i64;
                if !on_data(&buf[..n]) {
                    return Streamed::Stopped;
                }
            }
            Err(e) if e.kind() == std::io::ErrorKind::Interrupted => {}
            Err(e) => return Streamed::Failed(e.to_string()),
        }
    }
}

/// One streamed GET (`head` 0) or HEAD (`head` 1). Returns 1 when the whole body arrived, 0 on a failed transfer
/// (reason in `err`), 2 when a callback stopped it. No credential is ever sent.
///
/// # Safety
/// `url` NUL-terminated; the callbacks valid for `user`; `err` valid for `err_cap` bytes or null.
#[no_mangle]
pub unsafe extern "C" fn evr_http_stream(
    url: *const c_char,
    from: u64,
    head: i32,
    on_head: HeadFn,
    on_data: DataFn,
    user: *mut std::ffi::c_void,
    err: *mut c_char,
    err_cap: usize,
) -> i32 {
    let r = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        let Some(u) = str_arg(url) else { return Streamed::Failed("argument is not UTF-8".into()) };
        let mut head_fn = |s: i64, n: i64, tag: &str, sha256: &str| {
            let (tag, sha256) = (CString::new(tag).unwrap_or_default(), CString::new(sha256).unwrap_or_default());
            on_head(user, s, n, tag.as_ptr(), sha256.as_ptr()) != 0
        };
        stream(u, from, head != 0, &mut head_fn, &mut |b| on_data(user, b.as_ptr(), b.len()) != 0)
    }))
    .unwrap_or_else(|_| Streamed::Failed("panic".into()));
    let (code, text) = match r {
        Streamed::Done => (1, String::new()),
        Streamed::Stopped => (2, String::new()),
        Streamed::Failed(e) => (0, e),
    };
    if !err.is_null() && err_cap > 0 {
        let n = text.len().min(err_cap - 1);
        std::ptr::copy_nonoverlapping(text.as_ptr(), err as *mut u8, n);
        *err.add(n) = 0;
    }
    code
}

/// SHA-256 of a whole file, read in pieces, into `out[32]`. 1 on success, 0 when it cannot be read to its end.
///
/// # Safety
/// `path` NUL-terminated; `out` valid for 32 bytes.
#[no_mangle]
pub unsafe extern "C" fn evr_sha256_file(path: *const c_char, out: *mut u8) -> i32 {
    let digest = std::panic::catch_unwind(|| -> Option<[u8; 32]> {
        let mut f = std::fs::File::open(str_arg(path)?).ok()?;
        let mut h = Sha256::new();
        let mut buf = vec![0u8; 1 << 20];
        loop {
            match f.read(&mut buf) {
                Ok(0) => return Some(h.finalize().into()),
                Ok(n) => h.update(&buf[..n]),
                Err(e) if e.kind() == std::io::ErrorKind::Interrupted => {}
                Err(_) => return None,
            }
        }
    });
    match digest {
        Ok(Some(d)) => {
            std::ptr::copy_nonoverlapping(d.as_ptr(), out, 32);
            1
        }
        _ => 0,
    }
}

#[cfg(test)]
mod tests {
    #[test]
    fn sha256_known_vectors() {
        let mut out = [0u8; 32];
        unsafe { super::evr_sha256(b"abc".as_ptr(), 3, out.as_mut_ptr()) };
        assert_eq!(out[..4], [0xba, 0x78, 0x16, 0xbf]);
    }

    // The redirect token rule at the unit level (no network). The scheme cases live here because a local TLS stand-in
    // would need a certificate under the compiled-in Mozilla roots, which no test can have.
    #[test]
    fn same_origin_keeps_token() {
        use super::same_origin;
        assert!(same_origin("https://api.example.com/a", "https://api.example.com/b?x=1"));
        assert!(same_origin("https://api.example.com/a", "https://API.Example.COM:443/b"));
        assert!(same_origin("http://127.0.0.1:8080/a", "http://127.0.0.1:8080/b"));
        assert!(same_origin("http://h.test/a", "http://h.test:80/b"));
        assert!(same_origin("HTTPS://h.test/a", "https://h.test/b"));
    }

    #[test]
    fn other_origin_drops_token() {
        use super::same_origin;
        assert!(!same_origin("https://h.test/a", "http://h.test/a"), "https -> http");
        assert!(!same_origin("http://h.test/a", "https://h.test/a"), "http -> https");
        assert!(!same_origin("https://h.test/a", "https://h.test:8443/a"), "another port");
        assert!(!same_origin("http://127.0.0.1:1000/a", "http://127.0.0.1:1001/a"), "another port");
        assert!(!same_origin("https://h.test/a", "https://evil.test/a"), "another host");
        assert!(!same_origin("https://h.test/a", "https://sub.h.test/a"), "a subdomain is another host");
        assert!(!same_origin("https://h.test:443/a", "http://h.test:443/a"), "same port number, other scheme");
        assert!(!same_origin("https://h.test/a", "ftp://h.test/a"), "unknown scheme");
        assert!(!same_origin("https://h.test/a", "not a url"), "unparseable");
    }

    #[test]
    fn join_resolves_locations() {
        use super::join;
        let b = "http://127.0.0.1:81/x/y?q=1";
        assert_eq!(join(b, "https://e.test/z").as_deref(), Some("https://e.test/z"));
        assert_eq!(join(b, "//e.test:9/z").as_deref(), Some("http://e.test:9/z"));
        assert_eq!(join(b, "/z?k=v").as_deref(), Some("http://127.0.0.1:81/z?k=v"));
        assert_eq!(join(b, "z").as_deref(), Some("http://127.0.0.1:81/x/z"));
        assert_eq!(join(b, "?k=v").as_deref(), Some("http://127.0.0.1:81/x/y?k=v"));
        assert_eq!(join(b, "/z#frag").as_deref(), Some("http://127.0.0.1:81/z"));
        assert_eq!(join("https://h.test", "z").as_deref(), Some("https://h.test/z"));
        assert_eq!(join("https://h.test:443/a/b", "../c").as_deref(), Some("https://h.test/a/../c"));
    }
}
