"""The CDN manifest entries for the packs in a folder, to merge into cdn-manifest/manifest.json when they are uploaded.

    python -I manifest_entries.py <folder with the zips> [<folder on the CDN, default quest/dev>]
"""
import hashlib
import json
import sys
from pathlib import Path

names = ("posters.zip", "posters-xmas.zip", "cosmetics.zip", "content-combat.zip", "content-xmas.zip")
folder, at = Path(sys.argv[1]), sys.argv[2] if len(sys.argv) > 2 else "quest/dev"
out = {}
for n in names:
    with open(folder / n, "rb") as f:
        out[f"{at}/{n}"] = {"sha256": hashlib.file_digest(f, "sha256").hexdigest()}
print(json.dumps({"files": out}, indent=2))
