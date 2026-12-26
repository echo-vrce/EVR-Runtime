"""Packs the tables see.py made (evr_sight_combat*.bin) for the runtime: python make.py <content-xmas.zip with them>

The runtime uses them only with the two packs they were made for (cdn_sight.h): change the hashes there with the tables."""
import concurrent.futures
import pathlib
import sys
import zipfile

import zstandard

NAMES = {"": "wall", "_pieces": "pieces", "_movers": "movers", "_blocks": "blocks"}


def pack(raw):
    return zstandard.ZstdCompressor(level=19, write_checksum=True, write_content_size=True).compress(raw)


if __name__ == "__main__":
    with zipfile.ZipFile(sys.argv[1]) as z:
        raw = [z.read(f"afk/evr_sight_combat{n}.bin") for n in NAMES]
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        for out, data in zip(NAMES.values(), pool.map(pack, raw)):
            (pathlib.Path(__file__).parent / f"{out}.zst").write_bytes(data)
            print(out, len(data))
