"""Models as large as the lobby are always drawn whole: one box around them is always in view. Here their triangles are put in
an order in which every BLOCK of them lies together, so that the runtime can leave out the blocks out of sight
(runtime/quest/features/fullview, blocks.h). Same triangles, same vertices, solid materials only: the picture is the same.

Where a block starts follows from the number of triangles alone, so sight.py finds the blocks again in the finished pack.
"""
import struct

import numpy as np

import xmas_fix as F
from radstore import symbol
from slim import Draws

BLOCK = 384   # triangles at most
LEAST = 600   # a draw with fewer stays whole
LARGE = 8.0   # m, corner to corner
SKY = 200.0   # m: what is larger surrounds the level
MATERIAL = symbol("CGMaterialResourceAndroid")
SOLID = bytes.fromhex("00000100")  # of a material, at 24: no blending, drawn with the solid ones


def sizes(n):
    """The blocks' triangles, in order"""
    return [n] if n <= BLOCK else sizes(n // 2) + sizes(n - n // 2)


def grouped(middle, index):
    """The triangles' new order: halves along the longest side, as sizes() halves them"""
    if len(index) <= BLOCK:
        return [index]
    c = middle[index]
    order = index[np.argsort(c[:, int(np.argmax(c.max(0) - c.min(0)))], kind="stable")]
    return grouped(middle, order[:len(index) // 2]) + grouped(middle, order[len(index) // 2:])


def chosen(lobby):
    """{model: its only piece} of the large ones"""
    pieces = {}
    for e, m in lobby.placed.items():
        if max(lobby.actors.get(e)[7:10]) > 2 * F.HIDDEN:
            pieces.setdefault(m, []).append(e)
    out = {}
    for m, es in sorted(pieces.items()):
        if len(es) == 1:
            t = lobby.piece(es[0]).reshape(-1, 3)
            if np.linalg.norm(t.max(0) - t.min(0)) >= LARGE:
                out[m] = es[0]
    return out


def rows(d, solid):
    """The draws of a model worth cutting. solid(material) -> bool"""
    t = F._tables(d.raw)
    first = t[5][0] + t[5][2]  # the materials stand behind the index buffers
    return [r for r in d.rows if r[5] >= 3 * LEAST
            and solid(struct.unpack_from("<Q", d.raw, first + 8 * struct.unpack_from("<I", d.raw, r[1] + 40)[0])[0])]


def regrouped(d, some):
    """The GPU resource with the triangles of these draws in their new order"""
    gpu = bytearray(d.gpu)
    corners = {}
    for r in some:
        if r[0] not in corners:
            corners[r[0]] = F.triangles(d.gpu, F.model_meshes(d.raw)[r[0]])
        middle = corners[r[0]][r[4] // 3:(r[4] + r[5]) // 3].mean(1)
        w = d.width[r[0]]
        at = d.start[r[0]] + r[4] * w
        t = np.frombuffer(d.gpu, {2: "<u2", 4: "<u4"}[w], r[5], at).reshape(-1, 3)
        gpu[at:at + r[5] * w] = t[np.concatenate(grouped(middle, np.arange(len(middle))))].tobytes()
    return bytes(gpu)


def solid(read):
    return lambda m: read((MATERIAL, m))[24:28] == SOLID


def cut(read, lobby, keys):
    """{row: new bytes} for the lobby's large models among `keys`"""
    out = {}
    for m in chosen(lobby):
        if (F.MODEL, m) in keys and (F.MODEL_GPU, m) in keys:
            d = Draws(read((F.MODEL, m)), read((F.MODEL_GPU, m)), True)
            if some := rows(d, solid(read)):
                out[(F.MODEL_GPU, m)] = regrouped(d, some)
    return out


def whole_draws(raw, gpu, place):
    """table()'s rows for a mesh list that stands at `place`: every draw one block, in the order it has"""
    d, out, corners = Draws(raw, gpu, False), [], {}
    for r in d.rows:
        if r[0] not in corners:
            t = F.triangles(gpu, F.meshes(raw)[r[0]])
            corners[r[0]] = (np.array(F.turned_all(place[:4], t.reshape(-1, 3) * place[7:10])) + place[4:7]).reshape(-1, 3, 3)
        out.append(((struct.unpack_from("<Q", raw, d.mesh + 152 * r[0])[0], r[4], r[5]), [corners[r[0]][r[4] // 3:(r[4] + r[5]) // 3]]))
    names = [k for k, _ in out]
    return [(k, p) for k, p in out if names.count(k) == 1]


def level_draws(versions):
    """table()'s rows for a level's own meshes, in the order their triangles have. versions: [(raw, gpu)] of the same list, which may
    differ in where corners lie (the Christmas lobby's with and without the wall to combat's part): a block has the triangles of all.
    A draw of nothing but triangles without a surface, a thing taken out of the lobby, comes with no surface: it is never drawn."""
    out, lists = [], [(Draws(raw, gpu, False), gpu, F.meshes(raw)) for raw, gpu in versions]
    if len({raw for raw, _ in versions}) != 1:
        raise F.FixError("the level's mesh lists are not the same")
    corners = {}
    for r in lists[0][0].rows:
        if r[0] not in corners:
            corners[r[0]] = [F.triangles(gpu, found[r[0]]) for _, gpu, found in lists]
        t = [c[r[4] // 3:(r[4] + r[5]) // 3] for c in corners[r[0]]]
        q = np.concatenate(t).reshape(-1, 3)
        if len(q) == 0 or not np.isfinite(q).all() or np.linalg.norm(q.max(0) - q.min(0)) > SKY:
            continue
        at, parts = 0, []
        for n in sizes(len(t[0])):
            parts.append([c[at:at + n] for c in t])
            at += n
        out.append(((struct.unpack_from("<Q", lists[0][0].raw, lists[0][0].mesh + 152 * r[0])[0], r[4], r[5]), parts))
    names = [k for k, _ in out]
    return [(k, p) for k, p in out if names.count(k) == 1]


def surface(t):
    """m2"""
    return float(np.linalg.norm(np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0]), axis=1).sum() / 2)


def table(read, lobby, others):
    """[(mesh name, first index, indices, [world triangles of each block])] of a finished pack. others(): (name, first, count) of
    every draw of every other model: a draw that is not one of a kind is left out, the runtime could take it for the other."""
    out, names = [], {}
    large = chosen(lobby)
    for m, e in large.items():
        d = Draws(read((F.MODEL, m)), read((F.MODEL_GPU, m)), True)
        v, corners = lobby.actors.get(e), {}
        for r in rows(d, solid(read)):
            if r[0] not in corners:
                t = F.triangles(d.gpu, F.model_meshes(d.raw)[r[0]])
                corners[r[0]] = (np.array(F.turned_all(v[:4], t.reshape(-1, 3) * v[7:10])) + v[4:7]).reshape(-1, 3, 3)
            t, at, parts = corners[r[0]][r[4] // 3:(r[4] + r[5]) // 3], 0, []
            for n in sizes(len(t)):
                parts.append(t[at:at + n])
                at += n
            key = struct.unpack_from("<Q", d.raw, d.mesh + 152 * r[0])[0], r[4], r[5]
            names[key] = names.get(key, 0) + 1
            out.append((key, parts))
    for key in others(large):
        if key in names:
            names[key] += 1
    return [(k, p) for k, p in out if names[k] == 1]
