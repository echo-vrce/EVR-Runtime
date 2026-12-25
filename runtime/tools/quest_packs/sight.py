"""Adds afk/evr_sight.bin to content-xmas.zip: which pieces of the Christmas lobby can be seen from where, so that the runtime
does not draw what stands behind a wall (runtime/quest/features/fullview, sight.h has the file's form).

    python -I sight.py scene --work <work of prepare.py> --pack <content-xmas.zip> --dir <folder>
    <sight.cpp built> <folder> 1 2        a quarter of an hour; then: sight audit <folder> <eyes> <seed>, until it finds next to nothing
    python -I sight.py add --pack <content-xmas.zip> --dir <folder> --out <new content-xmas.zip>

    python -I sight.py movers --work <work> --pack <content-xmas.zip> --dir <other folder>, then the same three steps with it and
    add --table movers: afk/evr_sight_movers.bin, the same for the parts of MOVERS, models the game draws whole or not at all. And with
    `blocks` for `movers` in all of them: afk/evr_sight_blocks.bin, for the blocks of blocks.py

    The ordinary lobby has only the hologram. All of the steps for `movers` and `blocks` again with --plain and content-combat.zip:
    afk/evr_sight_plain_movers.bin and _plain_blocks.bin, cast against that lobby's own walls.

    Combat's part of the lobby is a level of its own, there only while combat is in use, and its rooms have their walls in
    content-combat.zip. With `--combat <content-combat.zip>` in scene, movers and blocks those walls count too and the hub's wall is
    the opened one; `add --with-combat` then writes afk/evr_sight_combat.bin, _combat_movers.bin and _combat_blocks.bin, which the
    runtime uses instead while combat is in use. Without them everything in the lobby counts as seen from combat's rooms. --plain has
    those walls always: its tables are combat's own.

The small tables (`movers`, and both with --plain): `sight <folder> 1 2`, then audits of 300000 eyes with new seeds until they find
next to nothing; each puts what it finds into the table. For the Christmas lobby's `movers`, `sight.py grow --but-last --dir <folder>`
goes between. Its `blocks` are too many for all that: 2 3, `sight.py grow --dir <folder>`, then audits of 12000 eyes. With `--combat` the
pieces need 2 4, not 2 3: the walls are finer there and audits kept finding 0.02 to 0.03 % (0.01 % with 2 4; the tables without combat's
rooms have 0.008 %). `grow` finds more still, but draws half again as much. The caster passes over places inside walls, from where all
walls are seen through; a cell with no other place stays unknown.

A piece counts as hidden from a cell only when no straight line from any of its eye points (at most 1 m apart) to any point
of the piece misses the lobby's plain walls. Glass, screens, cages, holograms, grips and other pieces never hide anything.
Made from the game's files: never commit or upload what it writes.
"""
import argparse
import json
import struct
import sys
import tempfile
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))  # python -I leaves it out
import numpy as np  # noqa: E402
import blocks  # noqa: E402
import xmas_fix as F  # noqa: E402
from build_content import DATA, write_zip  # noqa: E402
from radstore import ANDROID, MAIN, XMAS, Store, symbol  # noqa: E402

NAME, NAME_MOVERS, NAME_BLOCKS = "afk/evr_sight.bin", "afk/evr_sight_movers.bin", "afk/evr_sight_blocks.bin"
WITH_COMBAT = {n: n.replace("evr_sight", "evr_sight_combat") for n in (NAME, NAME_MOVERS, NAME_BLOCKS)}
PLAIN_MOVERS, PLAIN_BLOCKS = "afk/evr_sight_plain_movers.bin", "afk/evr_sight_plain_blocks.bin"
# Models of the lobbies that the game tests as one box, or not at all: (their level, model, mesh by mesh?). The string of lights
# spans the whole lobby; the hologram of the arena stands in combat's part of it.
COMBAT_LOBBY = 0xC4E45D08ACBBF6E1
MOVERS = ((F.HUB, 0x7F0E0BEE8F7FBB1D, True), (F.HUB, 0x9F04C19C6DD1CAE7, False), (COMBAT_LOBBY, 0x2A164EAB3CEEC39F, False))
WHOLE = 0xFFFFFFFF
NOWHERE = -5000.0  # m, height
MOST_ROWS = 40000  # different ones in a table: some MB
DRAWN_ANYWHERE = 100.0  # m; what is not drawn from further away hides nothing there
MATERIAL = symbol("CGMaterialResourceAndroid")
MESHES, MESHES_GPU = symbol("CGMeshListResourceAndroid"), symbol("CGMeshListResourceAndroidGPU")
SCENE = (symbol("CGSceneResourceAndroid"), F.HUB)
CELLS = (symbol("CGVisibilityResourceAndroid"), F.HUB)
WALLS = {symbol(n) for n in (
    "mpl_lobby_quest_atlas_a_tile", "mpl_arena_quest_atlas_a_tile", "mpl_lobby_quest_door_frames", "mpl_lobby_quest_tube_rings",
    "mpl_arena_goal_frame_lowspec", "mpl_arena_quest_islands")} | {0x8CA69C84E436FF3C}  # the last: the Christmas lobby's main room


def materials(scene, known):
    """{number: material}: the scene's list of 24-byte rows (material, u32, u32 number, 8 more)."""
    ids = np.array(sorted(known), "<u8")
    for off in (0, 4):
        w = np.frombuffer(scene[off:off + (len(scene) - off) // 8 * 8], "<u8")
        for i in np.where(np.isin(w, ids))[0]:
            o, out = int(i) * 8 + off, {}
            while o + 24 <= len(scene) and struct.unpack_from("<Q", scene, o)[0] in known:
                m, _, n = struct.unpack_from("<QII", scene, o)
                out.setdefault(n, m)
                o += 24
            if len(out) >= 20:
                return out
    raise F.FixError("the scene has no list of materials")


def rooms(raw):
    """The rooms' boxes of the game's own visibility data: position, rotation, half size."""
    n = struct.unpack_from("<I", raw, 0)[0]
    o = 4 + 4 * n
    o += 4 + 12 * struct.unpack_from("<I", raw, o)[0]
    n = struct.unpack_from("<I", raw, o)[0]
    return np.frombuffer(raw, "<f4", 10 * n, o + 4).copy()


def combat_walls(read):
    """(triangles, rooms) of combat's own part of the lobby: its placed pieces, solid materials only, and only models the game
    draws from anywhere in the lobby. read: of content-combat.zip"""
    placed, actors = F.placed_models(read((F.PLACED[0], COMBAT_LOBBY))), F.Actors(read((F.ACTORS[0], COMBAT_LOBBY)))
    solid, models, out = blocks.solid(read), {}, []
    for e, m in placed.items():
        v = actors.get(e)
        if m not in models:
            raw, parts = read((F.MODEL, m)), []
            size = struct.unpack_from("<Q", raw, 0x2B8)[0]  # as F.detail(), but combat's models end in another word
            at = len(raw) - 8 - size
            rows = [struct.unpack_from("<2I4f", raw, at + 24 * i) for i in range(size // 24)]
            if size % 24 or not rows or rows[0][2] != 0 or any(p[4] != q[2] for p, q in zip(rows, rows[1:])):
                raise F.FixError(f"{m:016x}: the table of detail is not the known one")
            t = F._tables(raw)
            corners, first = F.model_meshes(raw), t[5][0] + t[5][2]
            for i in range(rows[0][0], rows[0][0] + rows[0][1]):
                draw, many = struct.unpack_from("<2I", raw, t[0][0] + 152 * i + 52)
                for d in range(t[1][0] + 112 * draw, t[1][0] + 112 * (draw + many), 112):
                    if solid(struct.unpack_from("<Q", raw, first + 8 * struct.unpack_from("<I", raw, d + 40)[0])[0]):
                        begin, count = struct.unpack_from("<2I", raw, d + 76)
                        parts.append(F.triangles(read((F.MODEL_GPU, m)), corners[i])[begin // 3:(begin + count) // 3])
            models[m] = np.concatenate(parts) if parts else None, rows[-1][4]
        t, far = models[m]
        if t is not None and min(v[7:10]) > 2 * F.HIDDEN and far * max(v[7:10]) >= DRAWN_ANYWHERE:
            t = (np.array(F.turned_all(v[:4], t.reshape(-1, 3) * v[7:10])) + v[4:7]).reshape(-1, 3, 3)
            out.append(t[np.linalg.norm(np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0]), axis=1) > 1e-9].astype("<f4"))
    return out, rooms(read((CELLS[0], COMBAT_LOBBY)))


def opened(pack, tmp, name):
    """A Store of one of a pack's sets, unpacked below tmp"""
    with zipfile.ZipFile(pack) as z:
        for n in (f"{DATA}/manifests/{name}", f"{DATA}/packages/{name}_1"):
            z.extract(n, tmp)
    return Store(Path(tmp) / DATA / "manifests" / name, {1: Path(tmp) / DATA / "packages" / f"{name}_1"})


def with_combat(a, tmp, base, walls):
    """Adds combat's walls to `walls`; the rooms to look from"""
    here = rooms(base.read(CELLS))
    pack = a.pack if a.plain else a.combat
    if pack is None:
        return here
    s = opened(pack, Path(tmp) / "combat", MAIN)
    more, theirs = combat_walls(lambda k: s.read(k) if k in s.rows and s.package(k) == 1 else base.read(k))
    walls += more
    for m in s.maps.values():
        m.close()
    return np.concatenate([here, theirs])


def scene(a):
    base = Store.open(a.work / "base" / ANDROID)
    with tempfile.TemporaryDirectory(dir=a.dir) as tmp:
        packs = [opened(a.pack, tmp, n) for n in ((XMAS, MAIN) if a.combat else (MAIN,))]  # XMAS: the wall to combat's part is open

        def rd(k):
            return next((s for s in packs if k in s.rows and s.package(k) == 1), base).read(k)

        raw, gpu = rd(F.MESH), rd(F.MESH_GPU)
        mats = materials(rd(SCENE), {k[1] for st in (*packs, base) for k in st.rows if k[0] == MATERIAL})
        found, walls, n = F.meshes(raw), [], struct.unpack_from("<I", raw, 0)[0]
        for i, q in enumerate(found):
            surface = struct.unpack_from("<I", raw, 4 + 152 * i + 52)[0]
            t = F.triangles(gpu, q).astype("<f4")
            if mats.get(struct.unpack_from("<I", raw, 4 + 152 * n + 4 + 112 * surface + 40)[0]) in WALLS and len(t) >= 150:
                walls.append(t)
        with_combat(a, tmp, base, walls).tofile(a.dir / "cells.bin")
        np.concatenate(walls).tofile(a.dir / "occ.bin")
        lobby = F.Lobby(rd)
        w = np.frombuffer(rd(F.PLACED)[:len(rd(F.PLACED)) // 8 * 8], "<u8")
        order = list(dict.fromkeys(int(x) for x in w[np.isin(w, np.array(list(lobby.placed), "<u8"))]))
        listed = rd((symbol("COcclusionCullCRAndroid"), F.HUB))  # the runtime meets the pieces by their place in this list
        if [struct.unpack_from("<Q", listed, 0x38 + 32 * i + 8)[0] for i in range(len(order))] != order:
            raise F.FixError("the culling list has another order than the pieces")
        rng, pts, off, box = np.random.default_rng(1), [], [0], []
        for e in order:
            t = lobby.piece(e).reshape(-1, 3, 3).astype(np.float64)
            lo, hi = t.reshape(-1, 3).min(0), t.reshape(-1, 3).max(0)
            box.append((*lo, *hi))
            area = np.linalg.norm(np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0]), axis=1) / 2
            m = int(min(600, max(48, area.sum() * 6)))
            ix = rng.choice(len(t), m, p=area / area.sum()) if area.sum() > 0 else rng.integers(0, len(t), m)
            u, v = rng.random((2, m))
            f = u + v > 1
            u[f], v[f] = 1 - u[f], 1 - v[f]
            p = t[ix, 0] + u[:, None] * (t[ix, 1] - t[ix, 0]) + v[:, None] * (t[ix, 2] - t[ix, 0])
            corner = [lo + (hi - lo) * (x, y, z) for x in (0, .5, 1) for y in (0, .5, 1) for z in (0, .5, 1)]
            pts.append(np.concatenate([p, corner]))
            off.append(off[-1] + len(pts[-1]))
        np.concatenate(pts).astype("<f4").tofile(a.dir / "pts.bin")
        np.array(off, "<u4").tofile(a.dir / "off.bin")
        np.array(box, "<f4").tofile(a.dir / "box.bin")
        for s in packs:
            for m in s.maps.values():
                m.close()
    print(f"{sum(map(len, walls))} wall triangles, {len(order)} pieces, {off[-1]} points")


def placed_movers(rd, level, model):
    """The places (rotation, place, scale) of a CModelCR's models"""
    raw, actors = rd((symbol("CModelCRAndroid"), level)), F.Actors(rd((symbol("CActorDataResourceAndroid"), level)))
    w = np.frombuffer(raw[:len(raw) // 8 * 8], "<u8")
    return [actors.get(int(w[i - 3])) for i in np.flatnonzero(w == model) if int(w[i - 3]) in actors.at and w[i - 2] == 0xFFFFFFFF]


def drawn(raw, model):
    """(mesh name, first index, indices) of every draw of a model or mesh list"""
    if model:
        t = F._tables(raw)
        (mesh, n, _), draw = t[0], t[1][0]
    else:
        mesh, n = 4, struct.unpack_from("<I", raw, 0)[0]
        draw = 8 + 152 * n
    for i in range(n):
        first, many = struct.unpack_from("<2I", raw, mesh + 152 * i + 52)
        for d in range(first, first + many):
            yield (struct.unpack_from("<Q", raw, mesh + 152 * i)[0], *struct.unpack_from("<2I", raw, draw + 112 * d + 76))


def movers(a):
    """`movers` and `blocks`"""
    base, addon = Store.open(a.work / "base" / ANDROID), Store.open(a.work / "addon" / ANDROID, only=[1])
    with tempfile.TemporaryDirectory(dir=a.dir) as tmp:
        with zipfile.ZipFile(a.pack) as z:
            ours = (MAIN,) if a.plain else (XMAS, MAIN)
            names = [f"{DATA}/{k}/{n}{e}" for n in ours for k, e in (("manifests", ""), ("packages", "_1"))]
            for n in names:
                z.extract(n, tmp)
        packs = [Store(Path(tmp) / DATA / "manifests" / n, {1: Path(tmp) / DATA / "packages" / f"{n}_1"}) for n in ours]

        def rd(k):
            for s in (*packs, addon):
                if k in s.rows and s.package(k) == 1:
                    return s.read(k)
            return base.read(k)

        raw, gpu = rd(F.MESH), rd(F.MESH_GPU)  # as with combat: the way to its part is open
        mats = materials(rd(SCENE), {k[1] for st in (*packs, base) for k in st.rows if k[0] == MATERIAL})
        walls, n, solid = [], struct.unpack_from("<I", raw, 0)[0], WALLS | {symbol("mpl_lobby_grips_quest")}  # its floors and shelves
        for i, q in enumerate(F.meshes(raw)):
            surface = struct.unpack_from("<I", raw, 4 + 152 * i + 52)[0]
            t = F.triangles(gpu, q).astype("<f4")
            t = t[np.linalg.norm(np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0]), axis=1) > 1e-9]
            if mats.get(struct.unpack_from("<I", raw, 4 + 152 * n + 4 + 112 * surface + 40)[0]) in solid and len(t) >= 150:
                walls.append(t)
        with_combat(a, tmp, base, walls).tofile(a.dir / "cells.bin")
        np.concatenate(walls).tofile(a.dir / "occ.bin")
        if a.what == "blocks":
            lobby = None if a.plain else F.Lobby(rd)

            def others(large):
                for st in (*packs, addon, base):
                    for t, m in st.rows:
                        if t in (F.MODEL, MESHES) and not (t == F.MODEL and m in large) and (st is base or st.package((t, m)) == 1):
                            yield from drawn(st.read((t, m)), t == F.MODEL)
            level, model, _ = MOVERS[-1]  # the hologram: many draws of a few pixels each, seen from afar
            draws = [] if a.plain else blocks.table(rd, lobby, others)
            # The runtime knows a draw by its mesh's name and stretch, and mesh names repeat: one that another model has too stays out.
            taken = {k for st in (*packs, addon, base) for t, m in st.rows if t in (F.MODEL, MESHES) and m != model
                     and (st is base or st.package((t, m)) == 1) for k in drawn(st.read((t, m)), t == F.MODEL)}
            whole = blocks.whole_draws(rd((MESHES, model)), rd((MESHES_GPU, model)), placed_movers(rd, level, model)[0])
            draws += [d for d in whole if d[0] not in taken]
            draws = [(key, [[t] for t in parts]) for key, parts in draws]
            if not a.plain:  # the lobby itself: Echo tests each of its meshes as one box, and most of them reach across a room
                level = blocks.level_draws([(s.read(F.MESH) if F.MESH in s.rows else raw, s.read(F.MESH_GPU)) for s in packs])
                mine, others = {d[0] for d in level}, set()
                for st in (*packs, addon, base):
                    for t, m in st.rows:
                        if t in (F.MODEL, MESHES) and (t, m) != F.MESH and (st is base or st.package((t, m)) == 1):
                            same = mine.intersection(drawn(st.read((t, m)), t == F.MODEL))
                            if len(same) * 2 < len(mine):  # else a level made from this one, never there with it
                                others |= same
                draws += [d for d in level if d[0] not in others]
            rng, pts, off, box, head = np.random.default_rng(1), [], [0], [], b""
            for (name, first, count), parts in draws:
                head += struct.pack("<Q4I", name, first, count, len(box), len(parts))
                for same in parts:  # the block's triangles, in each version of them
                    if max(map(blocks.surface, same)) < 1e-9:  # taken out of the lobby: nothing to see anywhere
                        same = [np.full((1, 3, 3), (0, NOWHERE, 0), "<f4")]
                    q = np.concatenate(same).reshape(-1, 3)
                    lo, hi = q.min(0), q.max(0)
                    pts.append(np.concatenate([p for t in same for p in (t[rng.integers(0, len(t), 48)].mean(1),
                                                                          t.reshape(-1, 3)[rng.integers(0, 3 * len(t), 32)])]))
                    off.append(off[-1] + len(pts[-1]))
                    box.append((*(lo - 0.02), *(hi + 0.02)))
            sizes = b"".join(struct.pack("<If", 3 * len(same[0]), max(map(blocks.surface, same))) for _, parts in draws for same in parts)
            (a.dir / "blocks.bin").write_bytes(b"EVRB" + struct.pack("<2I", len(draws), len(box)) + head + sizes)
            what = f"{len(draws)} draws in {len(box)} blocks"
        else:
            rng, rows, pts, off, box = np.random.default_rng(1), [], [], [0], []
            for level, model, parts in MOVERS[-1:] if a.plain else MOVERS:
                found = [F.triangles(rd((MESHES_GPU, model)), q).astype(float) for q in F.meshes(rd((MESHES, model)))]
                places = placed_movers(rd, level, model)
                if not places:
                    raise F.FixError(f"{model:016x} is not in its level")
                for v in places:
                    for part, t in enumerate(found if parts else [np.concatenate(found)]):
                        t = (np.array(F.turned_all(v[:4], t.reshape(-1, 3) * v[7:10])) + v[4:7]).reshape(-1, 3, 3)
                        lo, hi = t.reshape(-1, 3).min(0) - 0.05, t.reshape(-1, 3).max(0) + 0.05
                        corner = [lo + (hi - lo) * (x, y, z) for x in (0, .5, 1) for y in (0, .5, 1) for z in (0, .5, 1)]
                        pts.append(np.concatenate([t[rng.integers(0, len(t), min(2400, 96 + int(400 * (hi - lo).max())))].mean(1), corner]))
                        off.append(off[-1] + len(pts[-1]))
                        box.append((*lo, *hi))
                        rows.append(struct.pack("<Q3fI", model, *v[4:7], part if parts else WHOLE))
            (a.dir / "movers.bin").write_bytes(b"EVRM" + struct.pack("<I", len(rows)) + b"".join(rows))
            what = f"{len(rows)} parts"
        np.concatenate(pts).astype("<f4").tofile(a.dir / "pts.bin")
        np.array(off, "<u4").tofile(a.dir / "off.bin")
        np.array(box, "<f4").tofile(a.dir / "box.bin")
        for s in packs:
            for m in s.maps.values():
                m.close()
    print(f"{sum(map(len, walls))} wall triangles, {what}, {off[-1]} points")


def fewer(rows, near, most):
    """(rows, the new number of each old one): rows of neighbouring cells made one, seen from either, until `most` are left.
    near: pairs of rows of cells side by side. Those that differ least go first, so what is hidden stays nearly the same."""
    bits = [int.from_bytes(r.tobytes(), "little") for r in rows]
    head = list(range(len(rows)))

    def top(i):
        while head[i] != i:
            head[i] = head[head[i]]
            i = head[i]
        return i
    left, allowed, pairs = len(rows), 1, [(int(x), int(y)) for x, y in near]
    while left > most:
        again = []
        for x, y in pairs:
            x, y = top(x), top(y)
            if x == y:
                continue
            both = bits[x] | bits[y]
            if both.bit_count() - min(bits[x].bit_count(), bits[y].bit_count()) > allowed:
                again.append((x, y))
            elif left > most:
                head[y], bits[x] = x, both
                left -= 1
        if not again and left > most:
            raise F.FixError("too many cells")
        pairs, allowed = again, allowed + 1
    ends = sorted({top(i) for i in range(len(rows))})
    number = {e: i for i, e in enumerate(ends)}
    size = rows.shape[1]
    return (np.array([np.frombuffer(bits[e].to_bytes(size, "little"), "u1") for e in ends]),
            np.array([number[top(i)] for i in range(len(rows))]))


def table(d):
    b, box = (d / "seen.bin").read_bytes(), np.fromfile(d / "box.bin", "<f4")
    lo, (nx, ny, nz, n) = struct.unpack_from("<4f", b), map(int, struct.unpack_from("<4f", b, 16))
    if n * 6 != len(box):
        raise F.FixError("seen.bin is for other pieces")
    cells, stride = nx * ny * nz, (n + 7) // 8
    seen = np.frombuffer(b, "u1", cells * stride, 32).reshape(cells, stride)
    done = np.frombuffer(b, "u1", cells, 32 + cells * stride).astype(bool)
    rows, back = np.unique(seen[done], axis=0, return_inverse=True)
    back = back.reshape(-1)
    if len(rows) > MOST_ROWS:
        at = np.full(cells, -1)
        at[done] = back
        at, near = at.reshape(nz, ny, nx), []
        for x, y in ((at[1:], at[:-1]), (at[:, 1:], at[:, :-1]), (at[:, :, 1:], at[:, :, :-1])):
            x, y = x.reshape(-1), y.reshape(-1)
            near.append(np.stack([x, y], 1)[(x >= 0) & (y >= 0) & (x != y)])
        rows, new = fewer(rows, np.unique(np.concatenate(near), axis=0), MOST_ROWS)
        back = new[back]
    index = np.full(cells, 0xFFFF, "<u2")
    index[done] = back
    bits = np.unpackbits(rows, axis=1, bitorder="little")[:, :n].sum(1)[back]
    if not done.any():
        raise F.FixError("nothing was cast: the table would know no place")  # once shipped so
    print(f"{done.sum()} cells of {lo[3]} m, {len(rows)} different; seen of {n} pieces: {np.percentile(bits, [10, 50, 90])}")
    return b"EVRV" + struct.pack("<I4f5I", 1, *lo, nx, ny, nz, n, len(rows)) + box.tobytes() + index.tobytes() + rows.tobytes()


def grow(a):
    """A piece seen from a cell counts as seen from the cells around it too: the caster's few eyes and points miss narrow gaps."""
    f = a.dir / "seen.bin"
    b = bytearray(f.read_bytes())
    nx, ny, nz, n = map(int, struct.unpack_from("<4f", b, 16))
    cells, stride = nx * ny * nz, (n + 7) // 8
    seen = np.frombuffer(bytes(b), "u1", cells * stride, 32).reshape(nz, ny, nx, stride)
    done = np.frombuffer(bytes(b), "u1", cells, 32 + cells * stride).reshape(nz, ny, nx, 1)
    before, was = int(np.unpackbits(seen).sum()), seen
    for axis in range(3):
        wide = np.pad(seen, [(1, 1) if k == axis else (0, 0) for k in range(4)])
        at = lambda i: tuple(slice(i, wide.shape[axis] - 2 + i) if k == axis else slice(None) for k in range(4))  # noqa: E731
        seen = wide[at(0)] | wide[at(1)] | wide[at(2)]
    if a.but_last:  # the hologram: cast from many points, and worth hiding wherever it can be
        bit = np.uint8(1 << (n - 1) % 8)
        seen[..., (n - 1) // 8] = seen[..., (n - 1) // 8] & ~bit | was[..., (n - 1) // 8] & bit
    seen = seen * (done != 0)
    b[32:32 + cells * stride] = seen.astype("u1").tobytes()
    f.write_bytes(b)
    print(f"seen: {before / max(1, done.sum()) / n:.1%} of the pieces from a cell before, {np.unpackbits(seen).sum() / max(1, done.sum()) / n:.1%} now")


def add(a):
    name, first = {"movers": (NAME_MOVERS, "movers.bin"), "blocks": (NAME_BLOCKS, "blocks.bin"), "pieces": (NAME, None)}[a.table]
    if a.plain:
        name = {"movers": PLAIN_MOVERS, "blocks": PLAIN_BLOCKS}[a.table]
    elif a.with_combat:
        name = WITH_COMBAT[name]
    new = {name: ((a.dir / first).read_bytes() if first else b"") + table(a.dir)}
    with zipfile.ZipFile(a.pack) as z, tempfile.TemporaryDirectory(dir=a.dir) as tmp:
        pack = json.loads(z.read("pack.json"))
        files = {n: Path(z.extract(n, tmp)) for n in pack.pop("files") if n not in new}
        write_zip(a.out, pack, files | new)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("what", choices=("scene", "movers", "blocks", "grow", "add"))
    ap.add_argument("--work", type=Path)
    ap.add_argument("--pack", type=Path)
    ap.add_argument("--dir", type=Path, required=True)
    ap.add_argument("--out", type=Path)
    ap.add_argument("--table", choices=("pieces", "movers", "blocks"), default="pieces", help="add: what the folder is of")
    ap.add_argument("--but-last", action="store_true", help="grow: leave the last piece (movers: the hologram) as it is")
    ap.add_argument("--combat", type=Path, help="scene, movers, blocks: content-combat.zip, whose rooms' walls count too")
    ap.add_argument("--with-combat", action="store_true", help="add: the folder was made with --combat")
    ap.add_argument("--plain", action="store_true", help="the ordinary lobby's, for content-combat.zip")
    a = ap.parse_args()
    if a.pack is None and a.what != "grow":
        ap.error("--pack is missing")
    if a.plain and (a.what == "scene" or (a.what == "add" and a.table == "pieces")):
        ap.error("--plain is for movers and blocks")
    a.dir.mkdir(parents=True, exist_ok=True)
    {"scene": scene, "movers": movers, "blocks": movers, "grow": grow, "add": add}[a.what](a)


if __name__ == "__main__":
    main()
