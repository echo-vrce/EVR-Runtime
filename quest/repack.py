"""Rewrite an APK with some entries replaced or added; drops the old v1 signature files (the APK is re-signed after).
Usage: repack.py <in.apk> <out.apk> <entry>=<file> [<entry>=<file> ...]
An entry that exists keeps its place and compression; a new one is appended, deflated (like the app's other .so)."""
import sys, zipfile

src, out, pairs = sys.argv[1], sys.argv[2], sys.argv[3:]
repl = dict(p.split('=', 1) for p in pairs)
zin = zipfile.ZipFile(src)
zout = zipfile.ZipFile(out, 'w')
seen, dropped = set(), 0
for i in zin.infolist():
    n = i.filename
    if n.startswith('META-INF/') and n.rsplit('.', 1)[-1] in ('SF', 'RSA', 'DSA', 'EC', 'MF'):
        dropped += 1
        continue
    data = open(repl[n], 'rb').read() if n in repl else zin.read(n)
    zi = zipfile.ZipInfo(n, date_time=i.date_time)
    zi.compress_type, zi.external_attr = i.compress_type, i.external_attr
    zout.writestr(zi, data)
    seen.add(n)
for n, f in repl.items():
    if n in seen:
        continue
    zi = zipfile.ZipInfo(n, date_time=(2026, 1, 1, 0, 0, 0))
    zi.compress_type, zi.external_attr = zipfile.ZIP_DEFLATED, 0o644 << 16
    zout.writestr(zi, open(f, 'rb').read())
    print('added', n)
zout.close()
print('wrote %s: %d entries, %d replaced, %d old signature files dropped' % (out, len(seen) + len(set(repl) - seen), len(set(repl) & seen), dropped))
