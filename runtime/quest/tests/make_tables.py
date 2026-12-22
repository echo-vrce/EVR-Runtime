"""The Quest tables that the createjoin, updates and regions tests read, out of the game's own data (never commit them).

python -I make_tables.py <.../_data/<number>/rad15/android> <out>   (the folder holding manifests/ and packages/)"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "quest_packs"))
from radstore import Store, symbol  # noqa: E402

store, out = Store.open(sys.argv[1]), Path(sys.argv[2])
out.mkdir(parents=True, exist_ok=True)
level = symbol("mnu_master_lowspec")
for cls in ("CR15UIPage2CR", "CTransformCR", "CR15PointerMeshCR", "CActorDataResource"):
    key = next(k for k in ((symbol(cls), level), (symbol(cls + "Android"), level)) if k in store.rows)
    data = store.read(key)
    (out / f"9f0d727d-54ba92c.mnu_master_lowspec.{cls}.bin").write_bytes(data)
    print(cls, len(data))
# the CREATE GAME wizard: its language table (in the APK's own package) and its option definitions, under the same id
wizard = 0xBC825C6476DC43B9
for source, kind, name in ((Store.open(sys.argv[1], "2b47aab238f60515"), 0x073874EC44073724, "stock.langtable.073874ec44073724.bin"),
                           (store, 0x321319F39EE54FF6, "stock.wizard.321319f39ee54ff6.bin")):
    data = source.read((kind, wizard))
    (out / name).write_bytes(data)
    print(name, len(data))
