//! The game's own `_local\config.json`: written with EchoVRCE's public addresses when the player has none, so the very
//! first start reaches a server. A file that exists, whatever is in it, is the player's and is never touched.

use std::io::{ErrorKind, Write};
use std::path::Path;
use windows_sys::Win32::Storage::FileSystem::{MoveFileExW, MOVEFILE_WRITE_THROUGH};

/// The same text as `DefaultGameConfig` on Quest (`runtime/quest/features/login/login_core.cpp`).
pub const DEFAULT: &str = r#"{
    "apiservice_host": "http://g.echovrce.com/api",
    "configservice_host": "ws://g.echovrce.com:80/config",
    "loginservice_host": "ws://g.echovrce.com:80/login",
    "matchingservice_host": "ws://g.echovrce.com:80/matching",
    "transactionservice_host": "ws://g.echovrce.com:80/transaction",
    "publisher_lock": "echovrce"
}
"#;

/// Makes sure `<game>\_local\config.json` exists. Returns what happened, for the log (never the file's contents: it can
/// hold the player's password). Uses only file calls, so it may run while the DLL is being loaded.
pub fn ensure(game: &Path) -> String {
    let local = game.join("_local");
    let path = local.join("config.json");
    match std::fs::symlink_metadata(&path) {
        Ok(_) => return existing(&path),
        Err(e) if e.kind() == ErrorKind::NotFound => {}
        Err(e) => return format!("cannot be looked at, left alone: {e}"),
    }
    match create(&local, &path) {
        Ok(()) => "missing: the default one was written (g.echovrce.com, no account)".into(),
        Err(_) if path.exists() => existing(&path), // somebody else was first
        Err(e) => format!("MISSING, and the default one could not be written to {}: {e}", local.display()),
    }
}

fn existing(path: &Path) -> String {
    let text = match std::fs::read(path) {
        Ok(t) => t,
        Err(e) => return format!("the player's own, but it cannot be read: {e}"),
    };
    if text.iter().all(u8::is_ascii_whitespace) {
        return "the player's own, but it is EMPTY: left as it is; delete it to get the default one".into();
    }
    let json = text.strip_prefix(b"\xEF\xBB\xBF").unwrap_or(&text);
    match serde_json::from_slice::<serde_json::Value>(json) {
        Ok(v) if v.is_object() => "the player's own".into(),
        // Only the place: serde's text can quote the file.
        Err(e) => format!(
            "the player's own, but it is NOT VALID JSON (line {}, column {}): left as it is; delete it to get the default one",
            e.line(),
            e.column()
        ),
        Ok(_) => "the player's own, but it is NOT A JSON OBJECT: left as it is; delete it to get the default one".into(),
    }
}

/// The whole file or none of it, and never over another one: a finished file is renamed into place, which Windows
/// refuses when the name is taken (MoveFileEx without MOVEFILE_REPLACE_EXISTING; `std::fs::rename` would replace it).
fn create(local: &Path, path: &Path) -> std::io::Result<()> {
    std::fs::create_dir_all(local)?;
    let tmp = local.join(format!("config.json.evr-new-{}", std::process::id()));
    let done = (|| {
        let mut f = std::fs::File::create(&tmp)?;
        f.write_all(DEFAULT.as_bytes())?;
        f.sync_all()?;
        drop(f);
        move_new(&tmp, path)
    })();
    if done.is_err() {
        let _ = std::fs::remove_file(&tmp);
    }
    done
}

fn move_new(from: &Path, to: &Path) -> std::io::Result<()> {
    use std::os::windows::ffi::OsStrExt;
    let w = |p: &Path| p.as_os_str().encode_wide().chain(Some(0)).collect::<Vec<u16>>();
    match unsafe { MoveFileExW(w(from).as_ptr(), w(to).as_ptr(), MOVEFILE_WRITE_THROUGH) } {
        0 => Err(std::io::Error::last_os_error()),
        _ => Ok(()),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::path::PathBuf;

    struct Game(PathBuf);
    impl Game {
        fn new(name: &str) -> Game {
            let d = std::env::temp_dir().join(format!("evr-game-config-{name}-{}", std::process::id()));
            let _ = std::fs::remove_dir_all(&d);
            std::fs::create_dir_all(&d).unwrap();
            Game(d)
        }
        fn local(&self) -> PathBuf {
            self.0.join("_local")
        }
        fn with(self, text: &[u8]) -> Game {
            std::fs::create_dir_all(self.local()).unwrap();
            std::fs::write(self.local().join("config.json"), text).unwrap();
            self
        }
        fn text(&self) -> Vec<u8> {
            std::fs::read(self.local().join("config.json")).unwrap()
        }
        fn files(&self) -> usize {
            std::fs::read_dir(self.local()).unwrap().count()
        }
    }
    impl Drop for Game {
        fn drop(&mut self) {
            let _ = std::fs::remove_dir_all(&self.0);
        }
    }

    #[test]
    fn missing_file_and_folder_get_the_default() {
        let g = Game::new("missing");
        assert!(ensure(&g.0).starts_with("missing: the default"));
        assert_eq!(g.text(), DEFAULT.as_bytes());
        assert_eq!(g.files(), 1, "no temporary file stays");
        assert_eq!(ensure(&g.0), "the player's own"); // the next start
    }

    #[test]
    fn default_is_what_was_asked_for() {
        let j: serde_json::Value = serde_json::from_str(DEFAULT).unwrap();
        let want = serde_json::json!({
            "apiservice_host": "http://g.echovrce.com/api",
            "configservice_host": "ws://g.echovrce.com:80/config",
            "loginservice_host": "ws://g.echovrce.com:80/login",
            "matchingservice_host": "ws://g.echovrce.com:80/matching",
            "transactionservice_host": "ws://g.echovrce.com:80/transaction",
            "publisher_lock": "echovrce"
        });
        assert_eq!(j, want);
    }

    #[test]
    fn quest_has_the_same_default() {
        let cpp = include_str!("../../../runtime/quest/features/login/login_core.cpp").replace("\r\n", "\n");
        assert!(cpp.contains(&format!("R\"({DEFAULT})\"")), "login_core.cpp DefaultGameConfig differs from DEFAULT");
    }

    #[test]
    fn existing_files_keep_their_bytes() {
        let cases: [(&[u8], &str); 7] = [
            (b"{\r\n \"loginservice_host\" : \"ws://x/login?password=secret\"}", "the player's own"),
            (b"\xEF\xBB\xBF{}", "the player's own"),
            (b"", "EMPTY"),
            (b" \r\n", "EMPTY"),
            (b"{\"loginservice_host\": \"ws://x/login?password=secret", "NOT VALID JSON"),
            (b"[1]", "NOT A JSON OBJECT"),
            (b"\xff\xfe{\0}\0", "NOT VALID JSON"),
        ];
        for (text, says) in cases {
            let g = Game::new("existing").with(text);
            let said = ensure(&g.0);
            assert!(said.contains(says), "{said}");
            assert!(!said.contains("secret") && !said.contains("ws:"), "{said}");
            assert_eq!(g.text(), text);
            assert_eq!(g.files(), 1);
        }
    }

    #[test]
    fn a_file_that_appears_meanwhile_wins() {
        let g = Game::new("race").with(b"mine");
        assert!(create(&g.local(), &g.local().join("config.json")).is_err());
        assert_eq!(g.text(), b"mine");
        assert_eq!(g.files(), 1);
    }

    #[test]
    fn unwritable_place_is_only_reported() {
        let g = Game::new("unwritable");
        std::fs::write(g.local(), b"a file where the folder should be").unwrap();
        assert!(ensure(&g.0).contains("could not be written"));
        assert!(ensure(Path::new("Z:/no/such/evr/drive")).contains("could not be written"));
    }

    /// A folder the player may not write to, as under Program Files.
    #[test]
    fn denied_folder_is_only_reported() {
        let g = Game::new("denied");
        std::fs::create_dir_all(g.local()).unwrap();
        let acl = |args: &[&str]| {
            std::process::Command::new("icacls").arg(g.local()).args(args).output().unwrap().status.success()
        };
        assert!(acl(&["/deny", "*S-1-1-0:(W)"]));
        let said = ensure(&g.0);
        assert!(acl(&["/remove:d", "*S-1-1-0"]));
        assert!(said.contains("could not be written"), "{said}");
        assert_eq!(g.files(), 0);
    }
}
