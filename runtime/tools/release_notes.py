"""The changelog of a release, from runtime/news/notes.txt: the version on the first line, then one line per change.

  python -I release_notes.py <notes.txt> <version> [<out>]

Exit 1 when the notes are for another version, missing, or longer than the UPDATES pop-up shows next to its size line
(updates_panel.h: kNewsChars). <out> gets the lines for evr-sign --notes."""
import pathlib
import sys

LIMIT = 72  # 127, less "VERSION 0.11.6: 2 FILES, 10.5 MB, RESTARTS THE GAME" and what joins them


def read(text, version):
    lines = [x.strip() for x in text.splitlines() if x.strip()]
    if not lines or lines[0] != version:
        raise ValueError(f"the notes are for {lines[0] if lines else 'nothing'}, not {version}")
    notes = [x.lstrip("-* ") for x in lines[1:]]
    shown = " / ".join(notes)
    if not shown:
        raise ValueError(f"no notes for {version}")
    if not shown.isascii() or len(shown) > LIMIT:
        raise ValueError(f"the pop-up shows {LIMIT} plain characters, these are {len(shown)}: {ascii(shown)}")
    return notes


if __name__ == "__main__":
    try:
        found = read(pathlib.Path(sys.argv[1]).read_text(encoding="utf-8"), sys.argv[2])
    except (OSError, ValueError) as e:
        sys.exit(f"::error::runtime/news/notes.txt: {e}")
    if len(sys.argv) > 3:
        pathlib.Path(sys.argv[3]).write_text("\n".join(found) + "\n", encoding="utf-8")
    print("\n".join(found))
