"""One skin around a model made of many loose parts, the way the game's makers did their Quest bodies: plates, cables and bolts
flatten into the surface under them, and their look goes into the picture (build_chassis.py).

A PC body is hundreds of loose pieces. Made lighter piece by piece, each tears on its own. wrap() lays a skin a hair outside
everything (gaps narrower than twice the reach close), draws it back onto the parts and takes away what nobody can see.
unwrap() gives the light skin its own places in one picture; Look finds, for each pixel, the spot of the PC model it shows."""
import heapq

import numpy as np
import open3d as o3d

o3c = o3d.core


def scene_of(pos, tris):
    s = o3d.t.geometry.RaycastingScene()
    s.add_triangles(o3c.Tensor(np.ascontiguousarray(pos, np.float32)), o3c.Tensor(np.ascontiguousarray(tris, np.uint32)))
    return s


def closest(scene, p):
    a = scene.compute_closest_points(o3c.Tensor(np.ascontiguousarray(p, np.float32)))
    uv = a["primitive_uvs"].numpy()
    return a["points"].numpy(), a["primitive_ids"].numpy().astype(np.int64), np.c_[1 - uv.sum(1), uv]


class Grid:
    """Distances on a grid around a box, worked out only where asked"""

    def __init__(self, lo, hi, voxel):
        self.lo, self.voxel = lo - 3 * voxel, voxel
        self.n = (np.ceil((hi - self.lo) / voxel / 4).astype(int) + 2) * 4

    def places(self, at):
        return (self.lo + at * self.voxel).astype(np.float32)

    def near(self, scene, reach, band):
        """Cells whose distance to the scene is within `band` cells of `reach`; and all cells' distance, roughly"""
        ax = [np.arange(k // 4) * 4 + 1.5 for k in self.n]
        far = scene.compute_distance(o3c.Tensor(self.places(np.stack(np.meshgrid(*ax, indexing="ij"), -1)))).numpy()
        blocks = np.argwhere(np.abs(far - reach) < self.voxel * (2.7 + band))
        off = np.stack(np.meshgrid(*[np.arange(4)] * 3, indexing="ij"), -1).reshape(-1, 3)
        return (blocks[:, None] * 4 + off[None]).reshape(-1, 3), far

    def wide(self, far):
        for k in range(3):
            far = np.repeat(far, 4, k)
        return far


def surface(grid, d):
    """Surface nets: where d passes 0, triangles facing the side above 0"""
    inside = d < 0
    cell = np.zeros(tuple(x - 1 for x in d.shape), np.uint8)
    corners = [(a, b, c) for a in (0, 1) for b in (0, 1) for c in (0, 1)]
    for o in corners:
        cell += inside[tuple(slice(o[i], d.shape[i] - 1 + o[i]) for i in range(3))]
    c = np.argwhere((cell > 0) & (cell < 8))
    index = np.full(d.shape, -1, np.int32)
    index[c[:, 0], c[:, 1], c[:, 2]] = np.arange(len(c))
    total, count = np.zeros((len(c), 3)), np.zeros(len(c))
    for a in corners:
        for k in range(3):
            if a[k]:
                continue
            b = tuple(1 if i == k else a[i] for i in range(3))
            x, y = (d[c[:, 0] + o[0], c[:, 1] + o[1], c[:, 2] + o[2]] for o in (a, b))
            hit = (x < 0) != (y < 0)
            p = np.tile(np.array(a, float), (len(c), 1))
            p[:, k] = x / np.where(hit, x - y, 1)
            total[hit] += p[hit]
            count += hit
    squares = []
    for k in range(3):
        i, j = [(1, 2), (2, 0), (0, 1)][k]
        s, e = [slice(None)] * 3, [slice(None)] * 3
        s[k], e[k] = slice(0, -1), slice(1, None)
        for first, flip in ((inside[tuple(s)] & ~inside[tuple(e)], False), (~inside[tuple(s)] & inside[tuple(e)], True)):
            q = np.argwhere(first)
            m = []
            for di, dj in ((1, 1), (0, 1), (0, 0), (1, 0)):
                r = q.copy()
                r[:, i] -= di
                r[:, j] -= dj
                m.append(index[r[:, 0], r[:, 1], r[:, 2]])
            squares.append(np.stack(m[::-1] if flip else m, 1))
    m = np.concatenate(squares)
    assert (m >= 0).all()
    return grid.places(c + total / count[:, None]), np.concatenate([m[:, [0, 1, 2]], m[:, [0, 2, 3]]]).astype(np.uint32)


def pieces(tris, n):
    """A number per triangle: the connected piece it is on"""
    m = o3d.geometry.TriangleMesh(o3d.utility.Vector3dVector(np.zeros((n, 3))), o3d.utility.Vector3iVector(tris.astype(np.int32)))
    return np.asarray(m.cluster_connected_triangles()[0])


def outer(pos, tris, look=400):
    """The triangles of pieces that can be seen from outside; closed rooms inside go"""
    of = pieces(tris, len(pos))
    scene, rng, keep = scene_of(pos, tris), np.random.default_rng(1), []
    p = pos[tris].astype(np.float64)
    n = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-20)
    for k, many in zip(*np.unique(of, return_counts=True)):
        if many < 40:
            continue
        i = rng.choice(np.flatnonzero(of == k), look)
        d = rng.normal(size=(look, 16, 3))
        d /= np.linalg.norm(d, axis=2, keepdims=True)
        d *= np.where((d * n[i][:, None]).sum(2, keepdims=True) < 0, -1, 1)
        o = np.repeat((p[i].mean(1) + n[i] * 1e-4)[:, None], 16, 1)
        free = np.isinf(scene.cast_rays(o3c.Tensor(np.concatenate([o, d], 2).astype(np.float32)))["t_hit"].numpy())
        if free.mean() > 0.002:
            keep.append(k)
    return tris[np.isin(of, keep)]


def wrap(pos, tris, voxel, reach):
    """(positions, triangles) of the skin: `reach` outside everything first, then as far back in, so that gaps narrower than
    twice the reach stay closed and corners stay corners. The grid holds nothing thinner than a cell, so the skin first stays
    most of a cell outside and is then drawn onto the parts"""
    hair = 0.85 * voxel
    scene, used = scene_of(pos, tris), pos[np.unique(tris)]
    grid = Grid(used.min(0) - reach, used.max(0) + reach, voxel)
    at, far = grid.near(scene, reach, 1.8)
    d = grid.wide(np.where(far > reach, 1.0, -1.0).astype(np.float32))
    exact = scene.compute_distance(o3c.Tensor(grid.places(at))).numpy()
    d[at[:, 0], at[:, 1], at[:, 2]] = exact - reach
    v, t = surface(grid, d)
    t = outer(v, t)
    big = scene_of(v, t)
    # inside that skin, everything further than the reach from it is the closed body
    at, far = grid.near(big, reach, 1.8)
    s = d < 0
    solid = grid.wide(far) > reach
    d = np.where(solid & s, -1.0, 1.0).astype(np.float32)
    x = big.compute_distance(o3c.Tensor(grid.places(at))).numpy()
    d[at[:, 0], at[:, 1], at[:, 2]] = np.where(s[at[:, 0], at[:, 1], at[:, 2]], reach - hair - x, 1.0)
    v, t = surface(grid, d)
    t = outer(v, t)
    to = closest(scene, v)[0] - v
    far = np.linalg.norm(to, axis=1, keepdims=True)
    return (v + to * np.minimum(1, hair / np.maximum(far, 1e-9)) * 0.9).astype(np.float32), t


def thin(pos, tris, target):
    """Fewer triangles, quickly, where that costs next to nothing"""
    m = o3d.geometry.TriangleMesh(o3d.utility.Vector3dVector(pos.astype(np.float64)), o3d.utility.Vector3iVector(tris.astype(np.int32)))
    if len(tris) > target:
        m = m.simplify_quadric_decimation(target)
    m.remove_degenerate_triangles()
    m.remove_duplicated_triangles()
    m.remove_unreferenced_vertices()
    return np.asarray(m.vertices).astype(np.float32), np.asarray(m.triangles).astype(np.uint32)


def normals(pos, tris):
    """Per vertex, weighted by the triangles' corners' angles"""
    p = pos[tris].astype(np.float64)
    f = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])
    f /= np.maximum(np.linalg.norm(f, axis=1, keepdims=True), 1e-20)
    out = np.zeros((len(pos), 3))
    for k in range(3):
        a, b = p[:, (k + 1) % 3] - p[:, k], p[:, (k + 2) % 3] - p[:, k]
        w = np.arccos(np.clip((a * b).sum(1) / np.maximum(np.linalg.norm(a, axis=1) * np.linalg.norm(b, axis=1), 1e-20), -1, 1))
        for i in range(3):
            out[:, i] += np.bincount(tris[:, k], f[:, i] * w, len(pos))
    size = np.linalg.norm(out, axis=1, keepdims=True)
    return np.where(size > 1e-9, out / np.maximum(size, 1e-9), [[0, 1, 0]]).astype(np.float32)


def skin(g, tri, bary):
    """The four strongest joints at spots on g's triangles"""
    n, v = len(tri), g["tris"][tri]
    j = g["joints"][v].reshape(n, 12).astype(np.int64)
    w = (g["weights"][v] * bary[..., None]).reshape(n, 12)
    order = np.argsort(j, 1, kind="stable")
    j, w = np.take_along_axis(j, order, 1), np.take_along_axis(w, order, 1)
    for k in range(10, -1, -1):  # the same joint twice counts once
        same = j[:, k] == j[:, k + 1]
        w[same, k] += w[same, k + 1]
        w[same, k + 1] = 0
    top = np.argsort(-w, 1, kind="stable")[:, :4]
    j, w = np.take_along_axis(j, top, 1), np.take_along_axis(w, top, 1)
    w = w / np.maximum(w.sum(1, keepdims=True), 1e-9) * 255
    out = np.floor(w).astype(np.int64)
    out[:, 0] += 255 - out.sum(1)
    j[out == 0] = 0
    return j.astype(np.uint8), out.astype(np.uint8)


def unwrap(pos, tris, count=300, rounds=5):
    """Cuts the skin into pieces that lie nearly flat: (vertex each new vertex comes from, its place in metres on its flat piece,
    its piece, triangles)"""
    p = pos[tris].astype(np.float64)
    n = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])
    size = np.linalg.norm(n, axis=1)
    n /= np.maximum(size, 1e-20)[:, None]
    mid = p.mean(1)
    sides = {}
    for i, t in enumerate(tris.tolist()):
        for k in range(3):
            sides.setdefault((min(t[k], t[k - 1]), max(t[k], t[k - 1])), []).append(i)
    by = [[] for _ in tris]
    for x in sides.values():
        for i in x:
            by[i] += [j for j in x if j != i]
    # seeds far from one another, then grown together, cheapest triangle first; the middles become the next round's seeds
    feature = np.c_[n * 0.12, mid]
    seeds, d = [int(size.argmax())], np.full(len(tris), np.inf)
    for _ in range(count - 1):
        d = np.minimum(d, ((feature - feature[seeds[-1]]) ** 2).sum(1))
        seeds.append(int((d * np.sqrt(size + 1e-9)).argmax()))
    way = n[seeds]
    for r in range(rounds):
        piece = np.full(len(tris), -1)
        heap = [(0.0, s, k) for k, s in enumerate(seeds)]
        heapq.heapify(heap)
        while True:
            while heap:
                c, i, k = heapq.heappop(heap)
                if piece[i] >= 0:
                    continue
                piece[i] = k
                for j in by[i]:
                    if piece[j] < 0:
                        turn = 1 - n[j] @ way[k]
                        if turn < 0.8 or r < rounds - 1:
                            heapq.heappush(heap, (c * 0.3 + turn + 0.4 * np.linalg.norm(mid[j] - mid[seeds[k]]), j, k))
            left = np.flatnonzero(piece < 0)  # what nothing reached starts pieces of its own
            if not len(left):
                break
            seeds.append(int(left[size[left].argmax()]))
            way = np.vstack([way, n[seeds[-1]]])
            heap = [(0.0, seeds[-1], len(seeds) - 1)]
        if r == rounds - 1:
            break
        way = np.stack([np.bincount(piece, n[:, k] * size, len(seeds)) for k in range(3)], 1)
        way /= np.maximum(np.linalg.norm(way, axis=1, keepdims=True), 1e-20)
        middle = np.stack([np.bincount(piece, mid[:, k] * size, len(seeds)) for k in range(3)], 1) / np.maximum(np.bincount(piece, size, len(seeds)), 1e-20)[:, None]
        cost = (1 - (n * way[piece]).sum(1)) + 2 * np.linalg.norm(mid - middle[piece], axis=1)
        order = np.lexsort((cost, piece))
        k, first = np.unique(piece[order], return_index=True)
        seeds, way = order[first].tolist(), way[k]
    key = np.unique(np.c_[np.repeat(piece, 3), tris.reshape(-1)], axis=0, return_inverse=True)
    of, back = key[0], key[1].reshape(-1, 3)
    w = np.stack([np.bincount(piece, n[:, k] * size, len(seeds)) for k in range(3)], 1)[of[:, 0]]
    w /= np.maximum(np.linalg.norm(w, axis=1, keepdims=True), 1e-20)
    side = np.cross(w, np.where(abs(w[:, 1:2]) < 0.9, [[0, 1, 0]], [[1, 0, 0]]))
    side /= np.linalg.norm(side, axis=1, keepdims=True)
    q = pos[of[:, 1]].astype(np.float64)
    return of[:, 1], np.c_[(q * side).sum(1), (q * np.cross(w, side)).sum(1)], of[:, 0], back.astype(np.uint32)


class Look:
    """Where on model g (its triangles, corners' shares) each pixel of the light skin's picture looks"""

    def __init__(self, g, pos, nrm, uv, tris, size, depth, grid=2):
        self.size, self.grid = size, grid
        n = size * grid
        flat = np.c_[uv[:, 0] * n, uv[:, 1] * n, np.zeros(len(uv))].astype(np.float32)
        s = scene_of(flat, tris)
        c = np.arange(n) + 0.5
        x, y = np.meshgrid(c, c)
        ray = np.stack([x, y, np.full_like(x, 1), np.zeros_like(x), np.zeros_like(x), np.full_like(x, -1)], -1).astype(np.float32)
        a = s.cast_rays(o3c.Tensor(ray))
        have = np.isfinite(a["t_hit"].numpy())
        t = tris[a["primitive_ids"].numpy()[have].astype(np.int64)]
        b = a["primitive_uvs"].numpy()[have]
        b = np.c_[1 - b.sum(1), b][..., None]
        p, k = (pos[t] * b).sum(1), (nrm[t] * b).sum(1)
        k /= np.maximum(np.linalg.norm(k, axis=1, keepdims=True), 1e-9)
        high = scene_of(g["pos"], g["tris"])
        hit = high.cast_rays(o3c.Tensor(np.c_[p + k * depth, -k].astype(np.float32)))
        far = hit["t_hit"].numpy()
        tri, w = hit["primitive_ids"].numpy().astype(np.int64), hit["primitive_uvs"].numpy()
        w = np.c_[1 - w.sum(1), w]
        # a ray that finds nothing close, or a face's back, takes the nearest spot
        facing = -(hit["primitive_normals"].numpy() * -k).sum(1)
        bad = ~(far < 2.5 * depth) | (facing < 0.05)
        _, tri[bad], w[bad] = closest(high, p[bad])
        self.have, self.tri, self.bary, self.normal = have, tri, w, k
        self.near = 1 - bad.mean()

    def picture(self, value):
        """value: one row a pixel found -> size x size x parts, gaps filled from the nearest edge"""
        n, g = self.size, self.grid
        full = np.zeros((n * g, n * g, value.shape[1]), np.float32)
        full[self.have] = value
        w = self.have.reshape(n, g, n, g).sum((1, 3)).astype(np.float32)
        a = full.reshape(n, g, n, g, -1).sum((1, 3))
        levels = [(a, w)]
        while levels[-1][0].shape[0] > 1:
            a, w = levels[-1]
            k = a.shape[0] // 2
            levels.append((a.reshape(k, 2, k, 2, -1).sum((1, 3)), w.reshape(k, 2, k, 2).sum((1, 3))))
        fill = levels[-1][0] / np.maximum(levels[-1][1], 1e-9)[..., None]
        for a, w in reversed(levels[:-1]):
            up = fill.repeat(2, 0).repeat(2, 1)
            fill = np.where(w[..., None] > 0, a / np.maximum(w, 1e-9)[..., None], up)
        return fill
