// The ray caster of sight.py: from which cells of a level can each piece be seen? README.md.
//
//   g++ -O3 -march=native -ffast-math -std=c++17 -static -o sight sight.cpp
//   sight <folder> <cell, m> <eyes per cell and axis>     writes seen.bin
//   sight refine <folder> <eyes per cell> <seed>           random eyes in every cell, that look only for what the cells around it see:
//                                                         far more eyes in the same time. What they see goes into seen.bin
//   sight audit <folder> <eyes> <seed>                     random eyes; what they see after all goes into seen.bin too
//
// In the folder (sight.py scene): occ.bin wall triangles, cells.bin the rooms' boxes, off.bin and pts.bin points per piece.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <thread>
#include <vector>

struct V {
    float a[3];
    float operator[](int k) const { return a[k]; }
};
static V operator-(V p, V q) { return {p[0] - q[0], p[1] - q[1], p[2] - q[2]}; }
static V operator+(V p, V q) { return {p[0] + q[0], p[1] + q[1], p[2] + q[2]}; }
static V operator*(V p, float s) { return {p[0] * s, p[1] * s, p[2] * s}; }
static float Dot(V p, V q) { return p[0] * q[0] + p[1] * q[1] + p[2] * q[2]; }
static V Cross(V p, V q) { return {p[1] * q[2] - p[2] * q[1], p[2] * q[0] - p[0] * q[2], p[0] * q[1] - p[1] * q[0]}; }

struct Triangle {
    V a, e1, e2, n;
};
struct Node {
    V lo, hi;
    int first, count;  // count 0: children first and first + 1
};
static std::vector<Triangle> g_tris;
static std::vector<Node> g_nodes;

static void Build(int node, int b, int e) {
    V lo{{1e9f, 1e9f, 1e9f}}, hi{{-1e9f, -1e9f, -1e9f}};
    for (int i = b; i < e; ++i)
        for (V p : {g_tris[i].a, g_tris[i].a + g_tris[i].e1, g_tris[i].a + g_tris[i].e2})
            for (int k = 0; k < 3; ++k) lo.a[k] = std::min(lo[k], p[k]), hi.a[k] = std::max(hi[k], p[k]);
    g_nodes[node] = {lo, hi, b, e - b};
    if (e - b <= 4) return;
    // Cut where the two halves have the least surface for their number of triangles; in the middle if no cut is found.
    constexpr int kBins = 32;
    const auto middle = [](const Triangle& t, int k) { return t.a[k] + (t.e1[k] + t.e2[k]) / 3; };
    const auto surface = [](V l, V h) {
        const V d = h - l;
        return d[0] * d[1] + d[1] * d[2] + d[2] * d[0];
    };
    float best = 1e30f, from = 0, step = 0;
    int axis = 0, cut = -1;
    for (int k = 0; k < 3; ++k) {
        float l = 1e9f, h = -1e9f;
        for (int i = b; i < e; ++i) l = std::min(l, middle(g_tris[i], k)), h = std::max(h, middle(g_tris[i], k));
        if (!(h - l > 1e-4f)) continue;
        const float s = (h - l) / kBins * 1.0001f;
        V bl[kBins], bh[kBins];
        int count[kBins] = {0};
        for (int j = 0; j < kBins; ++j) bl[j] = {{1e9f, 1e9f, 1e9f}}, bh[j] = {{-1e9f, -1e9f, -1e9f}};
        for (int i = b; i < e; ++i) {
            const Triangle& t = g_tris[i];
            const int j = std::clamp(int((middle(t, k) - l) / s), 0, kBins - 1);
            ++count[j];
            for (V p : {t.a, t.a + t.e1, t.a + t.e2})
                for (int x = 0; x < 3; ++x) bl[j].a[x] = std::min(bl[j][x], p[x]), bh[j].a[x] = std::max(bh[j][x], p[x]);
        }
        float right[kBins] = {0};
        V rl{{1e9f, 1e9f, 1e9f}}, rh{{-1e9f, -1e9f, -1e9f}}, ll = rl, lh = rh;
        for (int j = kBins - 1, n = 0; j > 0; --j) {
            for (int x = 0; x < 3; ++x) rl.a[x] = std::min(rl[x], bl[j][x]), rh.a[x] = std::max(rh[x], bh[j][x]);
            n += count[j], right[j] = n != 0 ? surface(rl, rh) * float(n) : 1e30f;
        }
        for (int j = 0, n = 0; j + 1 < kBins; ++j) {
            for (int x = 0; x < 3; ++x) ll.a[x] = std::min(ll[x], bl[j][x]), lh.a[x] = std::max(lh[x], bh[j][x]);
            n += count[j];
            const float cost = n != 0 ? surface(ll, lh) * float(n) + right[j + 1] : 1e30f;
            if (cost < best) best = cost, axis = k, cut = j, from = l, step = s;
        }
    }
    int m = b;
    if (cut >= 0)
        m = int(std::partition(g_tris.begin() + b, g_tris.begin() + e,
                               [&](const Triangle& t) { return std::clamp(int((middle(t, axis) - from) / step), 0, kBins - 1) <= cut; }) -
                g_tris.begin());
    if (m == b || m == e) m = (b + e) / 2;
    const int child = int(g_nodes.size());
    g_nodes.resize(child + 2);
    g_nodes[node].first = child, g_nodes[node].count = 0;
    Build(child, b, m);
    Build(child + 1, m, e);
}

/// A wall stops a ray only from its front, as the game draws it.
static bool Stops(const Triangle& t, V o, V d, float far) {
    if (Dot(t.n, d) >= 0) return false;
    const V p = Cross(d, t.e2);
    const float det = Dot(t.e1, p);
    if (std::fabs(det) < 1e-12f) return false;
    const V r = o - t.a;
    const float u = Dot(r, p) / det;
    if (u < 0 || u > 1) return false;
    const V q = Cross(r, t.e1);
    const float v = Dot(d, q) / det, h = Dot(t.e2, q) / det;
    return v >= 0 && u + v <= 1 && h > 1e-3f && h < far;
}

/// `last`: the triangle that stopped the ray to this point before; tried first.
static bool Blocked(V o, V d, float far, int* last) {
    if (Stops(g_tris[*last], o, d, far)) return true;
    int stack[256] = {0}, n = 1;
    while (n != 0) {
        const Node& node = g_nodes[stack[--n]];
        float t0 = 0, t1 = far;
        for (int k = 0; k < 3; ++k) {
            float p = (node.lo[k] - o[k]) / d[k], q = (node.hi[k] - o[k]) / d[k];
            if (p > q) std::swap(p, q);
            t0 = std::max(t0, p), t1 = std::min(t1, q);
        }
        if (!(t0 <= t1)) continue;
        if (node.count == 0) {
            stack[n++] = node.first, stack[n++] = node.first + 1;
            continue;
        }
        for (int i = node.first; i < node.first + node.count; ++i)
            if (Stops(g_tris[i], o, d, far)) return *last = i, true;
    }
    return false;
}

template <class T>
static std::vector<T> Load(const std::string& file) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in) std::printf("no %s\n", file.c_str()), std::exit(1);
    std::vector<T> v(std::size_t(in.tellg()) / sizeof(T));
    in.seekg(0).read(reinterpret_cast<char*>(v.data()), std::streamsize(v.size() * sizeof(T)));
    return v;
}

static std::vector<V> g_points;
static std::vector<std::uint32_t> g_off;
static std::vector<float> g_rooms;

static bool Sees(V eye, int piece, std::vector<int>* memory) {
    for (std::uint32_t i = g_off[piece]; i < g_off[piece + 1]; ++i) {
        const V d = g_points[i] - eye;
        const float len = std::sqrt(Dot(d, d));
        if (len < 0.3f || !Blocked(eye, d * (1 / len), len - 0.1f, &(*memory)[i])) return true;
    }
    return false;
}

/// A place inside or behind a wall, from where walls are seen through: most of what surrounds it shows its back. No player looks from there.
static bool Outside(V eye) {
    constexpr int kWays = 96;
    int front = 0, back = 0;
    for (int i = 0; i < kWays; ++i) {
        const float y = 1 - (2 * float(i) + 1) / kWays, r = std::sqrt(1 - y * y), a = 2.39996323f * float(i);
        const V d{{r * std::cos(a) + 1e-6f, y, r * std::sin(a) + 1e-6f}};
        float far = 1e6f;
        bool isBack = false;
        int stack[256] = {0}, n = 1;
        while (n != 0) {
            const Node& node = g_nodes[stack[--n]];
            float t0 = 0, t1 = far;
            for (int k = 0; k < 3; ++k) {
                float p = (node.lo[k] - eye[k]) / d[k], q = (node.hi[k] - eye[k]) / d[k];
                if (p > q) std::swap(p, q);
                t0 = std::max(t0, p), t1 = std::min(t1, q);
            }
            if (!(t0 <= t1)) continue;
            if (node.count == 0) {
                stack[n++] = node.first, stack[n++] = node.first + 1;
                continue;
            }
            for (int j = node.first; j < node.first + node.count; ++j) {
                const Triangle& t = g_tris[j];
                const V p = Cross(d, t.e2);
                const float det = Dot(t.e1, p);
                if (std::fabs(det) < 1e-12f) continue;
                const V o = eye - t.a, q = Cross(o, t.e1);
                const float u = Dot(o, p) / det, v = Dot(d, q) / det, h = Dot(t.e2, q) / det;
                if (u >= 0 && v >= 0 && u + v <= 1 && h > 1e-3f && h < far) far = h, isBack = Dot(t.n, d) >= 0;
            }
        }
        if (far < 1e6f) ++(isBack ? back : front);
    }
    return back > front;
}

static bool InARoom(V p, float grow) {
    for (std::size_t i = 0; i + 10 <= g_rooms.size(); i += 10) {
        const float* r = &g_rooms[i];
        const V d = p - V{{r[0], r[1], r[2]}}, q{{-r[3], -r[4], -r[5]}}, t = Cross(q, d) * 2, l = d + t * r[6] + Cross(q, t);
        if (std::fabs(l[0]) <= r[7] + grow && std::fabs(l[1]) <= r[8] + grow && std::fabs(l[2]) <= r[9] + grow) return true;
    }
    return false;
}

template <class F>
static void OnThreads(F f) {
    std::vector<std::thread> all;
    for (unsigned n = std::max(1u, std::thread::hardware_concurrency() * 5 / 8); n != 0; --n) all.emplace_back(f);
    for (std::thread& t : all) t.join();
}

int main(int argc, char** argv) {
    const bool refine = argc == 5 && std::string(argv[1]) == "refine", audit = refine || (argc == 5 && std::string(argv[1]) == "audit");
    if (!audit && argc != 4) return std::puts("see the top of sight.cpp"), 2;
    const std::string dir = std::string(argv[audit ? 2 : 1]) + "/";
    const std::vector<V> walls = Load<V>(dir + "occ.bin");
    for (std::size_t i = 0; i + 2 < walls.size(); i += 3) {
        const V e1 = walls[i + 1] - walls[i], e2 = walls[i + 2] - walls[i];
        g_tris.push_back({walls[i], e1, e2, Cross(e1, e2)});
    }
    g_nodes.resize(1);
    Build(0, 0, int(g_tris.size()));
    g_points = Load<V>(dir + "pts.bin");
    g_off = Load<std::uint32_t>(dir + "off.bin");
    g_rooms = Load<float>(dir + "cells.bin");
    const int pieces = int(g_off.size()) - 1, stride = (pieces + 7) / 8;

    // seen.bin: 8 floats (corner, cell size, cells x y z, pieces), the rows, a byte per cell: 1 = looked at.
    float head[8];
    std::vector<std::uint8_t> rows, done;
    if (audit) {
        const std::vector<char> f = Load<char>(dir + "seen.bin");
        std::memcpy(head, f.data(), sizeof head);
        const std::size_t cells = std::size_t(head[4] * head[5] * head[6]);
        if (int(head[7]) != pieces || f.size() != sizeof head + cells * (stride + 1)) return std::puts("seen.bin is for another scene"), 1;
        rows.assign(f.begin() + sizeof head, f.end() - std::ptrdiff_t(cells));
        done.assign(f.end() - std::ptrdiff_t(cells), f.end());
    } else {
        const float cell = float(std::atof(argv[2]));
        V lo{{1e9f, 1e9f, 1e9f}}, hi{{-1e9f, -1e9f, -1e9f}};
        for (std::size_t i = 0; i + 10 <= g_rooms.size(); i += 10) {
            const float r = std::sqrt(g_rooms[i + 7] * g_rooms[i + 7] + g_rooms[i + 8] * g_rooms[i + 8] + g_rooms[i + 9] * g_rooms[i + 9]);
            for (int k = 0; k < 3; ++k)
                lo.a[k] = std::min(lo[k], g_rooms[i + k] - r - cell), hi.a[k] = std::max(hi[k], g_rooms[i + k] + r + cell);
        }
        for (int k = 0; k < 3; ++k) head[k] = std::floor(lo[k]), head[4 + k] = std::ceil((hi[k] - head[k]) / cell);
        head[3] = cell, head[7] = float(pieces);
        const std::size_t cells = std::size_t(head[4] * head[5] * head[6]);
        rows.assign(cells * stride, 0), done.assign(cells, 0);
    }
    const V lo{{head[0], head[1], head[2]}};
    const float cell = head[3];
    const int nx = int(head[4]), ny = int(head[5]), nz = int(head[6]);
    const auto corner = [&](int i) { return lo + V{{i % nx * cell, i / nx % ny * cell, i / nx / ny * cell}}; };
    const auto start = std::chrono::steady_clock::now();

    if (!audit) {
        const int per = std::atoi(argv[3]);
        std::vector<int> todo;
        for (int i = 0; i < nx * ny * nz; ++i)
            if (InARoom(corner(i) + V{{cell / 2, cell / 2, cell / 2}}, cell / 2 + 0.5f)) todo.push_back(i), done[i] = 1;
        std::atomic<int> none{0};
        std::printf("%d x %d x %d cells, %zu to look from, %d pieces, %zu wall triangles\n", nx, ny, nz, todo.size(), pieces, g_tris.size());
        std::atomic<std::size_t> next{0};
        OnThreads([&] {
            std::vector<int> memory(g_points.size());
            std::vector<char> seen(pieces);
            for (std::size_t j; (j = next++) < todo.size();) {
                if (j % (todo.size() / 20 + 1) == 0) std::printf("%zu\n", j), std::fflush(stdout);
                std::fill(seen.begin(), seen.end(), 0);
                bool any = false;
                for (int e = 0; e < per * per * per; ++e) {
                    const float s = cell / float(std::max(1, per - 1));
                    const V eye = corner(todo[j]) + V{{e % per * s, e / per % per * s, e / per / per * s}};
                    if (Outside(eye)) continue;
                    any = true;
                    for (int p = 0; p < pieces; ++p)
                        if (!seen[p] && Sees(eye, p, &memory)) seen[p] = 1, rows[std::size_t(todo[j]) * stride + p / 8] |= 1 << p % 8;
                }
                if (!any) done[todo[j]] = 0, ++none;  // not known: all of it is drawn
            }
        });
        std::printf("%d cells have no place to look from\n", none.load());
    } else if (refine) {
        std::vector<int> cells;
        for (int i = 0; i < nx * ny * nz; ++i)
            if (done[i]) cells.push_back(i);
        const std::vector<std::uint8_t> was = rows;
        std::atomic<std::size_t> next{0};
        std::atomic<long long> asked{0}, found{0};
        OnThreads([&] {
            std::vector<int> memory(g_points.size()), look;
            std::vector<std::uint8_t> near(stride);
            for (std::size_t j; (j = next++) < cells.size();) {
                const int at = cells[j], c[3] = {at % nx, at / nx % ny, at / nx / ny};
                std::fill(near.begin(), near.end(), 0);
                for (int z = std::max(0, c[2] - 1); z <= std::min(nz - 1, c[2] + 1); ++z)
                    for (int y = std::max(0, c[1] - 1); y <= std::min(ny - 1, c[1] + 1); ++y)
                        for (int x = std::max(0, c[0] - 1); x <= std::min(nx - 1, c[0] + 1); ++x)
                            for (int b = 0; b < stride; ++b) near[b] |= was[std::size_t(x + nx * (y + ny * z)) * stride + b];
                look.clear();
                std::uint8_t* row = &rows[std::size_t(at) * stride];
                for (int p = 0; p < pieces; ++p)
                    if ((near[p / 8] & ~row[p / 8]) >> p % 8 & 1) look.push_back(p);
                asked += (long long)look.size();
                std::mt19937 random(unsigned(at) * 7919u + unsigned(std::atoi(argv[4])) * 104729u);
                std::uniform_real_distribution<float> in(0, cell);
                for (int e = std::atoi(argv[3]); e > 0 && !look.empty(); --e) {
                    const V eye = corner(at) + V{{in(random), in(random), in(random)}};
                    if (Outside(eye)) continue;
                    look.erase(std::remove_if(look.begin(), look.end(), [&](int p) {
                        if (!Sees(eye, p, &memory)) return false;
                        row[p / 8] |= 1 << p % 8, ++found;
                        return true;
                    }), look.end());
                }
            }
        });
        std::printf("%zu cells, %lld pieces that only cells beside them saw, %lld of those seen after all\n", cells.size(), asked.load(), found.load());
    } else {
        std::vector<int> cells;
        for (int i = 0; i < nx * ny * nz; ++i)
            if (done[i]) cells.push_back(i);
        const std::vector<std::uint8_t> was = rows;
        std::vector<std::vector<int>> found(std::size_t(std::atoi(argv[3])));  // per eye: cell, then pieces
        std::atomic<std::size_t> next{0};
        std::atomic<long long> hidden{0};
        OnThreads([&] {
            std::vector<int> memory(g_points.size());
            std::vector<std::uint8_t> known(stride);
            for (std::size_t j; (j = next++) < found.size();) {
                std::mt19937 random(unsigned(j) * 7919u + unsigned(std::atoi(argv[4])) * 104729u);
                std::uniform_real_distribution<float> in(0, cell);
                int at = 0;
                V eye{};
                do {
                    at = cells[random() % cells.size()];
                    eye = corner(at) + V{{in(random), in(random), in(random)}};
                } while (Outside(eye));
                std::fill(known.begin(), known.end(), 0);  // as the game reads the table: every cell within 0.35 m
                for (int k = 0; k < 8; ++k) {
                    int c[3];
                    for (int x = 0; x < 3; ++x) c[x] = int(std::floor((eye[x] + (k >> x & 1 ? 0.35f : -0.35f) - lo[x]) / cell));
                    if (c[0] < 0 || c[1] < 0 || c[2] < 0 || c[0] >= nx || c[1] >= ny || c[2] >= nz) continue;
                    const std::uint8_t* row = &was[std::size_t(c[0] + nx * (c[1] + ny * c[2])) * stride];
                    for (int b = 0; b < stride; ++b) known[b] |= row[b];
                }
                found[j].push_back(at);
                for (int p = 0; p < pieces; ++p) {
                    if (known[p / 8] >> p % 8 & 1) continue;
                    ++hidden;
                    if (Sees(eye, p, &memory)) found[j].push_back(p);
                }
            }
        });
        std::size_t wrong = 0, eyes = 0;
        for (const std::vector<int>& f : found) {
            wrong += f.size() - 1, eyes += f.size() > 1;
            for (std::size_t i = 1; i < f.size(); ++i) rows[std::size_t(f[0]) * stride + f[i] / 8] |= 1 << f[i] % 8;
        }
        std::printf("%zu eyes, %lld pieces hidden from them, %zu of those seen after all (%.4f %%), from %zu eyes\n", found.size(),
                    hidden.load(), wrong, 100.0 * double(wrong) / double(std::max(1ll, hidden.load())), eyes);
    }
    std::ofstream out(dir + "seen.bin", std::ios::binary);
    out.write(reinterpret_cast<const char*>(head), sizeof head);
    out.write(reinterpret_cast<const char*>(rows.data()), std::streamsize(rows.size()));
    out.write(reinterpret_cast<const char*>(done.data()), std::streamsize(done.size()));
    std::printf("%.0f s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
}
