//! Where the app's own libraries are, and how to read one: either extracted (`/data/app/<x>/lib/arm64/libfoo.so`) or
//! still inside the APK (`/data/app/<x>/base.apk!/lib/arm64-v8a/libfoo.so`, stored uncompressed).
//! No Android code: the zip reader is tested on the PC.

use std::fs::File;
use std::io::{Read, Seek, SeekFrom};
use std::path::Path;

/// Bytes of `name` beside the library whose path the linker gave (`dir` = that path without its last component).
pub fn sibling(dir: &str, name: &str) -> Option<Vec<u8>> {
    match dir.split_once("!/") {
        Some((apk, inner)) => stored_entry(Path::new(apk), &format!("{inner}/{name}")),
        None => std::fs::read(Path::new(dir).join(name)).ok(),
    }
}

fn u16at(b: &[u8], i: usize) -> Option<usize> {
    Some(u16::from_le_bytes(b.get(i..i + 2)?.try_into().ok()?) as usize)
}
fn u32at(b: &[u8], i: usize) -> Option<usize> {
    Some(u32::from_le_bytes(b.get(i..i + 4)?.try_into().ok()?) as usize)
}

/// One stored (not deflated) entry of a zip. None for anything else; a wrong zip never panics.
pub fn stored_entry(zip: &Path, name: &str) -> Option<Vec<u8>> {
    let mut f = File::open(zip).ok()?;
    let len = f.metadata().ok()?.len();
    let tail_len = len.min(65_557);
    let mut tail = vec![0; tail_len as usize];
    f.seek(SeekFrom::Start(len - tail_len)).ok()?;
    f.read_exact(&mut tail).ok()?;
    let end = tail.windows(4).rposition(|w| w == b"PK\x05\x06")?;
    let (size, at) = (u32at(&tail, end + 12)?, u32at(&tail, end + 16)?);
    if at as u64 + size as u64 > len {
        return None;
    }
    let mut dir = vec![0; size];
    f.seek(SeekFrom::Start(at as u64)).ok()?;
    f.read_exact(&mut dir).ok()?;
    let mut i = 0;
    while dir.get(i..i + 4)? == b"PK\x01\x02" {
        let (n, x, c) = (u16at(&dir, i + 28)?, u16at(&dir, i + 30)?, u16at(&dir, i + 32)?);
        if dir.get(i + 46..i + 46 + n)? == name.as_bytes() {
            let (method, packed, plain, local) =
                (u16at(&dir, i + 10)?, u32at(&dir, i + 20)?, u32at(&dir, i + 24)?, u32at(&dir, i + 42)?);
            if method != 0 || packed != plain || plain as u64 > len {
                return None;
            }
            let mut h = [0; 30];
            f.seek(SeekFrom::Start(local as u64)).ok()?;
            f.read_exact(&mut h).ok()?;
            if &h[..4] != b"PK\x03\x04" {
                return None;
            }
            let skip = u16at(&h, 26)? + u16at(&h, 28)?;
            f.seek(SeekFrom::Current(skip as i64)).ok()?;
            let mut out = vec![0; plain];
            f.read_exact(&mut out).ok()?;
            return Some(out);
        }
        i += 46 + n + x + c;
    }
    None
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A zip with one stored entry (a.so = "hello") and one marked deflated (b.so), laid out as in an APK.
    fn zip() -> Vec<u8> {
        let (mut z, mut cd) = (Vec::new(), Vec::new());
        for (name, body, method) in [("lib/arm64-v8a/a.so", &b"hello"[..], 0u16), ("lib/arm64-v8a/b.so", b"xx", 8)] {
            let at = z.len() as u32;
            z.extend(b"PK\x03\x04\x0a\0\0\0");
            z.extend(method.to_le_bytes());
            z.extend([0; 8]);
            z.extend((body.len() as u32).to_le_bytes());
            z.extend((body.len() as u32).to_le_bytes());
            z.extend((name.len() as u16).to_le_bytes());
            z.extend(4u16.to_le_bytes()); // zipalign's padding is in the local extra field only
            z.extend(name.as_bytes());
            z.extend([0; 4]);
            z.extend(body);
            cd.extend(b"PK\x01\x02\0\0\0\0\0\0");
            cd.extend(method.to_le_bytes());
            cd.extend([0; 8]);
            cd.extend((body.len() as u32).to_le_bytes());
            cd.extend((body.len() as u32).to_le_bytes());
            cd.extend((name.len() as u16).to_le_bytes());
            cd.extend([0; 12]);
            cd.extend(at.to_le_bytes());
            cd.extend(name.as_bytes());
        }
        let at = z.len() as u32;
        z.extend(&cd);
        z.extend(b"PK\x05\x06\0\0\0\0\x02\0\x02\0");
        z.extend((cd.len() as u32).to_le_bytes());
        z.extend(at.to_le_bytes());
        z.extend([0, 0]);
        z
    }

    #[test]
    fn reads_a_stored_library_and_refuses_the_rest() {
        let p = std::env::temp_dir().join(format!("evr-apk-test-{}.apk", std::process::id()));
        let z = zip();
        std::fs::write(&p, &z).unwrap();
        let dir = format!("{}!/lib/arm64-v8a", p.display());
        assert_eq!(sibling(&dir, "a.so").as_deref(), Some(&b"hello"[..]));
        assert_eq!(sibling(&dir, "b.so"), None, "deflated");
        assert_eq!(sibling(&dir, "c.so"), None);
        for cut in 0..z.len() - 2 {
            std::fs::write(&p, &z[..cut]).unwrap();
            assert_eq!(sibling(&dir, "a.so"), None, "cut at {cut}");
        }
        std::fs::remove_file(&p).unwrap();
        assert_eq!(sibling(&dir, "a.so"), None);
    }
}
