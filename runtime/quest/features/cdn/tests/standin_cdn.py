"""A stand-in for the public CDN: makes small packs and serves them, well or badly (cdn_test.cpp reads them).

  python -I standin_cdn.py <new folder> <port> $(cdn_test --symbols)

http://<host>:<port>/<scenario>/manifest.json is a CDN manifest, /<scenario>/<path> its files. What goes wrong is the
scenario's name (SCENARIOS below). /<scenario>/phase/2 is the CDN right after an update (SWAPS). /<scenario>/log gives the requests so far, one a line: "GET path range".
Everything is made here from nothing: no game data. The posters pack goes through runtime/tools/make_cdn_pack.py.
"""
import base64
import hashlib
import http.server
import io
import json
import pathlib
import struct
import subprocess
import sys
import threading
import zipfile

import zstandard

# Pure-Python RFC 8032 Ed25519 signer (zero external dependencies) for the stand-in test CDN.
_P = 2**255 - 19
_L = 2**252 + 27742317777372353535851937790883648493
_D = -121665 * pow(121666, _P - 2, _P) % _P
_I = pow(2, (_P - 1) // 4, _P)
_By = 4 * pow(5, _P - 2, _P) % _P
_Bx = pow((_By * _By - 1) * pow(_D * _By * _By + 1, _P - 2, _P), (_P + 3) // 8, _P)
if (_Bx * _Bx - (_By * _By - 1) * pow(_D * _By * _By + 1, _P - 2, _P)) % _P != 0:
    _Bx = (_Bx * _I) % _P
if _Bx % 2 != 0:
    _Bx = _P - _Bx
_B = (_Bx, _By, 1, (_Bx * _By) % _P)


def _ed_add(P, Q):
    A = ((P[1] - P[0]) * (Q[1] - Q[0])) % _P
    B = ((P[1] + P[0]) * (Q[1] + Q[0])) % _P
    C = (2 * P[3] * Q[3] * _D) % _P
    D = (2 * P[2] * Q[2]) % _P
    E, F, G, H = (B - A) % _P, (D - C) % _P, (D + C) % _P, (B + A) % _P
    return ((E * F) % _P, (G * H) % _P, (F * G) % _P, (E * H) % _P)


def _ed_mul(P, n):
    Q = (0, 1, 1, 0)
    while n > 0:
        if n & 1:
            Q = _ed_add(Q, P)
        P = _ed_add(P, P)
        n >>= 1
    return Q


def _ed_enc(P):
    z = pow(P[2], _P - 2, _P)
    x, y = (P[0] * z) % _P, (P[1] * z) % _P
    return (y | ((x & 1) << 255)).to_bytes(32, "little")


def _ed_keypair(seed):
    h = hashlib.sha512(seed).digest()
    a = int.from_bytes(h[:32], "little")
    a &= (1 << 254) - 8
    a |= 1 << 254
    return a, h[32:], _ed_enc(_ed_mul(_B, a))


def _ed_sign(seed, msg):
    a, prefix, pk = _ed_keypair(seed)
    r = int.from_bytes(hashlib.sha512(prefix + msg).digest(), "little") % _L
    R = _ed_enc(_ed_mul(_B, r))
    k = int.from_bytes(hashlib.sha512(R + pk + msg).digest(), "little") % _L
    s = (r + k * a) % _L
    return R + s.to_bytes(32, "little")


TEST_SEED = b"\x07" * 32
TEST_KEY_LABEL = "TEST"
TEST_PUBKEY_B64 = base64.b64encode(_ed_keypair(TEST_SEED)[2]).decode("ascii")


def pack_content_hashes(blob):
    hashes = {}
    try:
        with zipfile.ZipFile(io.BytesIO(blob), "r") as z:
            names = z.namelist()
            if "pack.json" in names:
                hashes["pack.json"] = sha(z.read("pack.json"))
            elif "evr_cdn.json" in names:
                hashes["evr_cdn.json"] = sha(z.read("evr_cdn.json"))
                for n in sorted(names):
                    if n.startswith("data/rad15/") and not n.endswith("/"):
                        hashes[n] = sha(z.read(n))
    except zipfile.BadZipFile:
        pass
    return hashes


def sign_manifest_bytes(manifest_bytes, serial):
    meta = json.dumps({
        "schema": 1,
        "domain": "evr-cdn-manifest",
        "serial": serial,
        "manifest_sha256": sha(manifest_bytes),
        "signed_at": 1700000000,
    }, separators=(",", ":"))
    sig = base64.b64encode(_ed_sign(TEST_SEED, meta.encode("utf-8"))).decode("ascii")
    return json.dumps({"manifest_meta": meta, "sigs": [{"key": TEST_KEY_LABEL, "sig": sig}]}).encode("utf-8")


def sign_package_bytes(rel_path, blob, fake_sha=None):
    pkg = json.dumps({
        "schema": 1,
        "domain": "evr-cdn-package",
        "path": rel_path,
        "sha256": fake_sha or sha(blob),
        "size": len(blob),
        "content_hashes": pack_content_hashes(blob),
        "signed_at": 1700000000,
    }, separators=(",", ":"))
    sig = base64.b64encode(_ed_sign(TEST_SEED, pkg.encode("utf-8"))).decode("ascii")
    return json.dumps({"package": pkg, "sigs": [{"key": TEST_KEY_LABEL, "sig": sig}]}).encode("utf-8")

STOCK = "48037dc70b0ecab2"
SECOND = "f1125a8b2192945f"
LOBBY = 0x05361c73bb73db19  # maps/lobby_swap.h kLobbyLowspec
SET = "data/rad15/android/"


def sha(b):
    return hashlib.sha256(b).hexdigest()


def quest_set(rows, stock_packages, repacked):
    """A manifest file and its last package. rows: [(type, name, bytes)]. `repacked`: the packs' layout (every end
    record at the end, then a zero one), else the installed one."""
    package, blocks, res, info = b"", [], b"", b""
    for i, (t, n, data) in enumerate(rows):
        frame = zstandard.ZstdCompressor().compress(data)
        blocks.append(struct.pack("<IIII", stock_packages, len(package), len(frame), len(data)))
        package += frame
        res += struct.pack("<QQIIII", t, n, i, 0, len(data), 0)
        info += struct.pack("<QQ", t, n) + b"\x07" * 24
    if repacked:
        blocks += [struct.pack("<IIII", p, len(package) if p == stock_packages else 5, 0, 0) for p in range(stock_packages + 1)]
        blocks.append(b"\0" * 16)
    else:
        assert stock_packages == 0
        blocks.append(struct.pack("<IIII", 0, len(package), 0x4897, 0))
    m = struct.pack("<IIQ", stock_packages + 1, 0x80000, 0)
    for count, size in ((len(rows), 32), (len(rows), 40), (len(blocks), 16)):
        m += struct.pack("<QQQQQQQQ", count * size, 0, 0x100000000, 32, count, count, 0, 0)
    body = m[:0xC0] + res + info + b"".join(blocks)
    z = zstandard.ZstdCompressor().compress(body)
    return b"ZSTD" + struct.pack("<IQQ", 16, len(body), len(z)) + z, package


def zipped(members, store=False):
    b = io.BytesIO()
    with zipfile.ZipFile(b, "w", zipfile.ZIP_STORED if store else zipfile.ZIP_DEFLATED) as z:
        for name, data in members.items():
            z.writestr(name, data)
    return b.getvalue()


def content(id, files, base_sha, **more):
    j = {"format": 1, "id": id, "version": "1", "season": None,
         "files": {n: {"sha256": sha(b), "size": len(b)} for n, b in files.items()}}
    if any(n == SET + "manifests/" + STOCK for n in files):
        j["base_manifest_sha256"] = {STOCK: base_sha}
    j.update(more)
    return zipped({"pack.json": json.dumps(j).encode(), **files})


def set_files(hash, rows, first):
    m, p = quest_set(rows, first, first > 0)
    return {f"{SET}manifests/{hash}": m, f"{SET}packages/{hash}_{first}": p}


def make(out):
    """What the installed game has (out/installed) and the good packs."""
    installed = out / "installed" / "files" / "_data" / "5932408047" / "rad15" / "android"
    m, p = quest_set([(1, 10, b"stock ten"), (1, 20, b"stock twenty"), (2, 5, b"stock five"), (4, LOBBY, b"stock lobby")], 0, False)
    for name, data in (("manifests/" + STOCK, m), ("packages/" + STOCK + "_0", p)):
        (installed / name).parent.mkdir(parents=True, exist_ok=True)
        (installed / name).write_bytes(data)
    base = sha(m)
    combat = content("combat", {**set_files(STOCK, [(1, 20, b"combat twenty"), (3, 1, b"combat new"), (4, LOBBY, b"combat lobby")], 1),
                                "lib/arm64-v8a/lib0123456789abcdef.so": b"\x7fELF not really",
                                "lib/arm64-v8a/libf808c072bb49da47.so": b"\x7fELF loads the section",
                                "afk/decals.bin": b"decals of combat"}, base, order=10)
    xmas = content("xmas", {**set_files(STOCK, [(1, 20, b"xmas twenty"), (3, 2, b"xmas new"), (4, LOBBY, b"xmas lobby")], 1),
                            **set_files(SECOND, [(3, 1, b"xmas over combat")], 1),
                            "afk/season.xmas": b"", "afk/decals.bin": b"decals of xmas",
                            "afk/evr_sight.bin": b"seen", "afk/evr_sight_combat.bin": b"seen with combat",
                            "afk/evr_sight_combat_pieces.bin": b"combat's pieces"}, base,
                   order=5,  # below combat: it must come last all the same
                   season={"from": "12-01", "to": "01-07"},
                   **{"with": {"combat": [SECOND]}})
    whole = content("other", set_files(SECOND, [(9, 9, b"a set of its own")], 0), base)

    # Posters and cosmetics as Atlas exports them, through the real tool.
    atlas = out / "atlas"
    (atlas / "files").mkdir(parents=True)
    entries = []

    def entry(id, kind, type, name, data, **more):
        (atlas / "files" / sha(data)).write_bytes(data)
        entries.append({"id": id, "type": type, "name": name, "sha256": sha(data), "size": len(data), "kind": kind, **more})

    DESC, PAY = "e2efe7289d5985b8", "489bb35d53ca50e9"
    poster, new = "85c8a8ec5d6c774a", "00000000000abcde"
    entry("poster.d", "poster", DESC, poster, b"D" * 248, platform="quest")
    entry("poster.p", "poster", PAY, poster, b"P" * 4096, platform="quest")
    entry("poster.x", "poster", PAY, poster, b"X" * 4096, platform="quest", when="christmas_lobby")
    entry("poster.pc", "poster", "11" * 8, poster, b"pc", platform="pc")
    entry("skin.d", "cosmetic", DESC, new, b"d" * 248, platform="quest")
    entry("skin.p", "cosmetic", PAY, new, b"p" * 2048, platform="quest")
    entry("item", "cosmetic", ITEM, "1" * 16,
          json.dumps({"template": "rwd_booster_default", "internal_name": "rwd_booster_evr_test", "display_name": "Test",
                      "source": "Test Item"}).encode())
    entry("fix", "stock_fix", FIX, "2" * 16,
          json.dumps({"internal_name": "rwd_booster_s10", "display_name": "Fixed"}).encode())
    (atlas / "evr_cdn.json").write_text(json.dumps({"schema": 1, "entries": entries}), encoding="utf-8")
    models = out / "models"
    for name, data in set_files("c96127ee5f10ed19", [(7, 7, b"a model")], 0).items():
        f = models / name[len("data/"):]
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_bytes(data)
    tool = pathlib.Path(__file__).resolve().parents[4] / "tools" / "make_cdn_pack.py"
    for what in ("posters", "cosmetics"):
        cmd = [sys.executable, str(tool), "--atlas", str(atlas), "--platform", "quest", "--what", what,
               "--out", str(out / f"{what}.zip")]
        if what == "cosmetics":
            cmd += ["--data", str(models)]
        subprocess.run(cmd, check=True)
    return {"content-combat.zip": combat, "content-xmas.zip": xmas, "content-other.zip": whole,
            "posters.zip": (out / "posters.zip").read_bytes(), "cosmetics.zip": (out / "cosmetics.zip").read_bytes()}


def spoiled(pack, how):
    if how == "truncated":
        return pack[: len(pack) // 2]
    if how == "crc":  # a stored member with one byte changed: the zip opens, its CRC is wrong
        z = zipped({"evr_cdn.json": b'{"schema":1,"entries":[]}' + b" " * 50}, store=True)
        at = z.index(b'"entries"')
        return z[:at] + b"X" + z[at + 1:]
    raise KeyError(how)


SCENARIOS = {}
# A new combat pack: phase 1 before it, phase 2 the manifest lists it while the server still has the old file, phase 3 both.
SWAPS = {}  # scenario -> [phase, {"content-combat.zip": new}]


def scenarios(good):
    big = zipped({"evr_cdn.json": b'{"schema":1,"entries":[]}', "files/" + "a" * 64: bytes(range(256)) * 6000}, store=True)
    posters = good["posters.zip"]
    j = json.loads(zipfile.ZipFile(io.BytesIO(good["content-combat.zip"])).read("pack.json"))
    inside = {n: zipfile.ZipFile(io.BytesIO(good["content-combat.zip"])).read(n) for n in j["files"]}
    wrong_inside = zipped({"pack.json": json.dumps(j).encode(), **{**inside, "afk/decals.bin": b"DECALS OF COMBAT"}})
    escape = zipped({"evr_cdn.json": b'{"schema":1,"entries":[]}', "../../escaped": b"out"})
    unlisted = zipped({"pack.json": json.dumps(j).encode(), **inside, "afk/extra": b"?"})
    all_good = dict(good)
    SCENARIOS.update({
        "good": (all_good, {}),
        "less": ({"posters.zip": posters}, {}),              # an entry is gone from the manifest
        "none": ({}, {}),                                    # the channel's folder is empty
        "drop": ({"posters.zip": big}, {"drop": 1}),         # the first GET stops half way
        "drop_norange": ({"posters.zip": big}, {"drop": 1, "norange": True}),
        "wronghash": ({"posters.zip": posters, "cosmetics.zip": good["cosmetics.zip"]}, {"lie": "posters.zip"}),
        "missing": ({"posters.zip": posters, "cosmetics.zip": good["cosmetics.zip"]}, {"missing": "posters.zip"}),
        "busy": ({"posters.zip": posters}, {"busy": 1}),     # 503 once
        "truncated": ({"posters.zip": spoiled(posters, "truncated")}, {}),
        "crc": ({"posters.zip": spoiled(posters, "crc")}, {}),
        "escape": ({"posters.zip": escape}, {}),
        "inside": ({"content-combat.zip": wrong_inside}, {}),
        "unlisted": ({"content-combat.zip": unlisted}, {}),
        "misnamed": ({"content-xmas.zip": good["content-combat.zip"]}, {}),
        "big": ({"posters.zip": big}, {}),
        "dead": (all_good, {"busy": 1000}),                  # says how large its files are, never gives one
        "drop_main": ({"posters.zip": big}, {"drop": 1000}), # always stops half way
        "drop_backup": ({"posters.zip": big}, {}),
        "backup": (all_good, {}),
        "backup2": (all_good, {}),
        "unused": (all_good, {}),
        "noindex": ({}, {"noindex": True}),
    })
    new = {"content-combat.zip": zipped({"pack.json": json.dumps({**j, "version": "2"}).encode(), **inside}, store=True)}
    for name, how in (("swap", {}), ("swapfresh", {}), ("swapmix", {"drop": 1}), ("swaphash", {"says": True}), ("swapmain", {}),
                      ("swapnotag", {"notag": True})):
        SCENARIOS[name] = ({"content-combat.zip": good["content-combat.zip"], "posters.zip": posters}, how)
        SWAPS[name] = [1, new]
    SCENARIOS["swapbackup"] = ({**new, "posters.zip": posters}, {})


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    gets, log, lock = {}, {}, threading.Lock()

    def log_message(self, *a):
        pass

    def reply(self, status, body, headers=(), send=None):
        self.send_response(status)
        self.send_header("Content-Length", str(len(body)))
        for k, v in headers:
            self.send_header(k, v)
        self.end_headers()
        if self.command == "HEAD":
            return
        self.wfile.write(body if send is None else body[:send])
        if send is not None:
            self.wfile.flush()
            self.close_connection = True
            self.connection.shutdown(2)

    def do_HEAD(self):
        self.do_GET()

    def do_GET(self):
        if self.path == "/pubkey":
            return self.reply(200, f"{TEST_KEY_LABEL} {TEST_PUBKEY_B64}\n".encode("utf-8"))
        scenario, _, path = self.path.lstrip("/").partition("/")
        if scenario not in SCENARIOS:
            return self.reply(404, b"")
        files, how = SCENARIOS[scenario]
        phase, new = SWAPS.get(scenario, (1, {}))
        if path.startswith("phase/"):
            SWAPS[scenario][0] = int(path[-1])
            return self.reply(200, b"")
        listed = {**files, **new} if phase >= 2 else files
        files = {**files, **new} if phase >= 3 else files
        if path == "log":
            return self.reply(200, "\n".join(self.log.get(scenario, [])).encode())
        if path == "manifest.json" or path == "manifest.json.sig":
            if how.get("noindex"):
                return self.reply(200, b"<html>not a manifest")
            entries = {f"quest/dev/{n}": {"sha256": "0" * 64 if how.get("lie") == n else sha(b)} for n, b in listed.items()}
            entries["quest/prod/posters.zip"] = {"sha256": "1" * 64}
            entries["quest/dev/some-map.kfclvl"] = {"sha256": "2" * 64}
            manifest_bytes = json.dumps({"version": 1, "files": entries}).encode()
            if path == "manifest.json":
                return self.reply(200, manifest_bytes)
            return self.reply(200, sign_manifest_bytes(manifest_bytes, max(1, phase)))
        if path.endswith(".sig"):
            base_path = path[:-4]
            base_name = base_path.removeprefix("quest/dev/")
            if base_name not in listed or how.get("missing") == base_name:
                return self.reply(404, b"no")
            fake_sha = "0" * 64 if how.get("lie") == base_name else None
            return self.reply(200, sign_package_bytes(base_path, listed[base_name], fake_sha=fake_sha))
        name = path.removeprefix("quest/dev/")
        with self.lock:
            self.log.setdefault(scenario, []).append(f"{self.command} {path} {self.headers.get('Range', '-')}")
            n = 0
            if self.command == "GET":
                n = self.gets[(scenario, name)] = self.gets.get((scenario, name), 0) + 1
        if name not in files or how.get("missing") == name:
            return self.reply(404, b"no")
        body, start = files[name], 0
        about = [] if how.get("notag") else [("ETag", f'"{scenario}-{sha(body)[:12]}"')]  # each server has tags of its own
        if how.get("says"):
            about.append(("X-Sha256", sha(body).upper()))
        if self.command == "GET" and n <= how.get("busy", 0):
            return self.reply(503, b"later")
        status, headers = 200, about
        if self.headers.get("Range") and not how.get("norange"):
            start = int(self.headers["Range"].removeprefix("bytes=").rstrip("-"))
            if start >= len(body):
                return self.reply(416, b"")
            status, headers = 206, about + [("Content-Range", f"bytes {start}-{len(body) - 1}/{len(body)}")]
        if self.command == "GET" and n <= how.get("drop", 0):
            return self.reply(status, body[start:], headers, send=(len(body) - start) // 2)
        self.reply(status, body[start:], headers)


if __name__ == "__main__":
    folder = pathlib.Path(sys.argv[1])
    folder.mkdir(parents=True)
    ITEM, FIX = sys.argv[3:5]
    scenarios(make(folder))
    server = http.server.ThreadingHTTPServer(("127.0.0.1", int(sys.argv[2])), Handler)
    print("ready", flush=True)
    server.serve_forever()
