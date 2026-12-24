// Takes triangles out of models that look the same without them (slim.py writes the input and puts the result into the game's
// files). A vertex goes only if every vertex and triangle middle of the first model still lies on what is left, within the
// job's tolerance (mm) and with the same texture place, shading direction, colour and lightmap place. Vertices never move and
// no new ones are made, so only the index list gets shorter.
//
//   slim run <jobs> <out> [threads]     slim audit <jobs> <out>: measures the result anew, with random points both ways
//
// jobs: u32 count; each: u32 vertices, u32 triangles, f32 tolerance, vertices * 22 f32 (position 3, normal 3, tangent 3 and side,
// colours 2 * 4 as 0..255, lightmap 2, texture 2), triangles * 3 u32, vertices * u8 (1: another draw has a vertex here).
// out: u32 count; each: u32 triangles, triangles * 3 u32
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <queue>
#include <random>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using u32 = std::uint32_t;
using u64 = std::uint64_t;
struct V3 { double x = 0, y = 0, z = 0; };
static V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static V3 operator*(V3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
static double dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static double len(V3 a) { return std::sqrt(dot(a, a)); }
static V3 unit(V3 a) { const double l = len(a); return l > 0 ? a * (1 / l) : a; }

constexpr int kWords = 22, kRest = 19;  // the rest: normal 0..2, tangent 3..5, side 6, colours 7..14, lightmap 15..16, texture 17..18
constexpr double kNormal = 0.9945, kTangent = 0.97, kColour = 5.0;  // 6 and 14 degrees; of 255
struct Vertex { V3 p; float a[kRest]; };
struct Tri { u32 v[3]; };
struct Job { std::vector<Vertex> v; std::vector<Tri> t; std::vector<std::uint8_t> shared; double tol = 0; };
struct Sample { V3 p, n; float a[kRest]; double light, tex; };  // light, tex: how far the picture may slide, in its own units

/// The place on a triangle nearest to p, as weights.
static double nearest(V3 p, V3 a, V3 b, V3 c, double w[3]) {
    const V3 ab = b - a, ac = c - a, ap = p - a;
    const double d1 = dot(ab, ap), d2 = dot(ac, ap);
    const auto say = [&](double x, double y, double z) { w[0] = x, w[1] = y, w[2] = z; return len(p - (a * x + b * y + c * z)); };
    if (d1 <= 0 && d2 <= 0) return say(1, 0, 0);
    const V3 bp = p - b;
    const double d3 = dot(ab, bp), d4 = dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) return say(0, 1, 0);
    const double vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) { const double v = d1 / (d1 - d3); return say(1 - v, v, 0); }
    const V3 cp = p - c;
    const double d5 = dot(ab, cp), d6 = dot(ac, cp);
    if (d6 >= 0 && d5 <= d6) return say(0, 0, 1);
    const double vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) { const double v = d2 / (d2 - d6); return say(1 - v, 0, v); }
    const double va = d3 * d6 - d5 * d4;
    if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0) { const double v = (d4 - d3) / ((d4 - d3) + (d5 - d6)); return say(0, 1 - v, v); }
    const double s = 1 / (va + vb + vc);
    return say(1 - vb * s - vc * s, vb * s, vc * s);
}
static double toLine(V3 p, V3 a, V3 b) {
    const V3 d = b - a;
    const double l = dot(d, d), t = l > 0 ? std::clamp(dot(p - a, d) / l, 0.0, 1.0) : 0;
    return len(p - (a + d * t));
}
static void mix(const Vertex& a, const Vertex& b, const Vertex& c, const double w[3], float out[kRest]) {
    for (int i = 0; i < kRest; ++i) out[i] = static_cast<float>(a.a[i] * w[0] + b.a[i] * w[1] + c.a[i] * w[2]);
}
static bool turned(const float* x, const float* y, double least) {
    const V3 a{x[0], x[1], x[2]}, b{y[0], y[1], y[2]};
    const double l = len(a) * len(b);
    return l > 1e-6 && dot(a, b) < least * l;
}
/// Do the two look the same? slack: 1 when taking out, more for the audit's points between the samples.
static bool alike(const float* a, const float* b, double light, double tex, double slack = 1) {
    if (turned(a, b, 1 - (1 - kNormal) * slack * slack) || turned(a + 3, b + 3, 1 - (1 - kTangent) * slack * slack) || std::fabs(a[6] - b[6]) > 0.5) return false;
    for (int i = 7; i < 15; ++i) if (std::fabs(a[i] - b[i]) > kColour * slack) return false;
    return std::hypot(a[15] - b[15], a[16] - b[16]) <= light * slack && std::hypot(a[17] - b[17], a[18] - b[18]) <= tex * slack;
}
/// How much of a picture's width one metre of this triangle covers.
static double density(const Vertex& a, const Vertex& b, const Vertex& c, int at) {
    const double area = len(cross(b.p - a.p, c.p - a.p));
    const double uv = std::fabs((b.a[at] - a.a[at]) * (c.a[at + 1] - a.a[at + 1]) - (c.a[at] - a.a[at]) * (b.a[at + 1] - a.a[at + 1]));
    return area > 1e-14 ? std::sqrt(uv / area) : 0;
}
static Sample sample(const Job& j, const Tri& t, const double w[3]) {
    const Vertex &a = j.v[t.v[0]], &b = j.v[t.v[1]], &c = j.v[t.v[2]];
    Sample s;
    s.p = a.p * w[0] + b.p * w[1] + c.p * w[2];
    s.n = unit(cross(b.p - a.p, c.p - a.p));
    mix(a, b, c, w, s.a);
    s.light = std::max(1.0 / 8192, density(a, b, c, 15) * j.tol), s.tex = std::max(1.0 / 4096, density(a, b, c, 17) * j.tol);
    return s;
}

struct Slim {
    const Job& j;
    std::vector<Tri> t;
    std::vector<char> alive, fixed;
    std::vector<u32> point;                 // vertex -> place
    std::vector<V3> at;
    std::vector<std::vector<u32>> around;   // place -> triangles
    std::vector<std::vector<Sample>> on;    // triangle -> what it stands for
    std::unordered_map<u64, std::vector<V3>> rim;  // open edge -> the first model's places along it
    std::vector<u32> stamp;
    struct Try { double cost; u32 from, to, stamp; bool operator<(const Try& o) const { return cost > o.cost; } };
    std::priority_queue<Try> q;

    static u64 key(u32 a, u32 b) { return a < b ? u64(a) << 32 | b : u64(b) << 32 | a; }
    u32 P(u32 tri, int c) const { return point[t[tri].v[c]]; }
    V3 normal(const Tri& x) const { return cross(j.v[x.v[1]].p - j.v[x.v[0]].p, j.v[x.v[2]].p - j.v[x.v[0]].p); }

    explicit Slim(const Job& job) : j(job), t(job.t) {
        std::map<std::array<u32, 4>, u32> places;  // a face's back is a layer of its own: same places, side 0.5 instead of 1
        point.resize(j.v.size());
        std::vector<char> shared;
        for (std::size_t i = 0; i < j.v.size(); ++i) {
            const float f[3] = {float(j.v[i].p.x) + 0.f, float(j.v[i].p.y) + 0.f, float(j.v[i].p.z) + 0.f};
            std::array<u32, 4> k{};
            std::memcpy(k.data(), f, 12), k[3] = std::fabs(j.v[i].a[6]) < 0.75f;
            const auto [it, fresh] = places.try_emplace(k, u32(at.size()));
            if (fresh) at.push_back(j.v[i].p), shared.push_back(0);
            point[i] = it->second, shared[it->second] |= char(j.shared[i]);
        }
        around.resize(at.size()), fixed.assign(at.size(), 0), stamp.assign(at.size(), 0), alive.assign(t.size(), 1), on.resize(t.size());
        std::unordered_map<u64, int> edges;
        std::vector<char> seen(j.v.size(), 0);
        for (u32 i = 0; i < t.size(); ++i) {
            if (P(i, 0) == P(i, 1) || P(i, 1) == P(i, 2) || P(i, 0) == P(i, 2)) { alive[i] = 0; continue; }  // nothing to see
            const double mid[3] = {1 / 3., 1 / 3., 1 / 3.};
            on[i].push_back(sample(j, t[i], mid));
            for (int c = 0; c < 3; ++c) {
                around[P(i, c)].push_back(i), ++edges[key(P(i, c), P(i, (c + 1) % 3))];
                const double w[3] = {c == 0 ? 1. : 0, c == 1 ? 1. : 0, c == 2 ? 1. : 0};
                if (!seen[t[i].v[c]]) seen[t[i].v[c]] = 1, on[i].push_back(sample(j, t[i], w));
            }
        }
        std::vector<int> open(at.size(), 0);
        for (const auto& [k, n] : edges) {
            const u32 a = u32(k >> 32), b = u32(k);
            if (n > 2) fixed[a] = fixed[b] = 1;
            if (n == 1) rim[k] = {}, ++open[a], ++open[b];
        }
        for (u32 p = 0; p < at.size(); ++p) if (open[p] != 0 && (open[p] != 2 || shared[p])) fixed[p] = 1;
        for (u32 p = 0; p < at.size(); ++p) offer(p);
    }

    void offer(u32 p) {
        if (fixed[p]) return;
        double A[6] = {};
        std::vector<u32> near;
        const V3 o = at[p];
        for (u32 i : around[p]) {
            const V3 n = normal(t[i]);
            const double l = len(n);
            if (l > 0) { const V3 m = n * (1 / l); const double k = l / 2; A[0] += k * m.x * m.x, A[1] += k * m.x * m.y, A[2] += k * m.x * m.z, A[3] += k * m.y * m.y, A[4] += k * m.y * m.z, A[5] += k * m.z * m.z; }
            for (int c = 0; c < 3; ++c) if (P(i, c) != p) near.push_back(P(i, c));
        }
        std::sort(near.begin(), near.end()), near.erase(std::unique(near.begin(), near.end()), near.end());
        for (u32 n : near) {
            const V3 d = at[n] - o;
            q.push({A[0] * d.x * d.x + 2 * A[1] * d.x * d.y + 2 * A[2] * d.x * d.z + A[3] * d.y * d.y + 2 * A[4] * d.y * d.z + A[5] * d.z * d.z + 1e-6 * dot(d, d), p, n, stamp[p]});
        }
    }

    bool take(u32 from, u32 to) {
        std::vector<u32> gone, stay, a, b;
        for (u32 i : around[from]) (P(i, 0) == to || P(i, 1) == to || P(i, 2) == to ? gone : stay).push_back(i);
        if (gone.empty() || stay.empty() || gone.size() > 2) return false;
        const bool open = [&] { for (u32 i : around[from]) for (int c = 0; c < 3; ++c) if (P(i, c) != from && rim.count(key(from, P(i, c)))) return true; return false; }();
        if (open && !rim.count(key(from, to))) return false;
        for (u32 i : around[from]) for (int c = 0; c < 3; ++c) if (P(i, c) != from) a.push_back(P(i, c));
        for (u32 i : around[to]) for (int c = 0; c < 3; ++c) if (P(i, c) != to) b.push_back(P(i, c));
        for (auto* x : {&a, &b}) std::sort(x->begin(), x->end()), x->erase(std::unique(x->begin(), x->end()), x->end());
        std::vector<u32> both;
        std::set_intersection(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(both));
        if (both.size() != gone.size()) return false;
        // Each corner of `from` (one per side of a texture or shading seam) needs its own counterpart.
        std::vector<std::pair<u32, u32>> to_;
        for (u32 i : gone) {
            u32 f = 0, g = 0;
            for (int c = 0; c < 3; ++c) { if (P(i, c) == from) f = t[i].v[c]; if (P(i, c) == to) g = t[i].v[c]; }
            for (const auto& [x, y] : to_) if (x == f && y != g) return false;
            to_.push_back({f, g});
        }
        std::vector<Tri> now;
        std::vector<V3> face;
        for (u32 i : stay) {
            Tri n = t[i];
            for (int c = 0; c < 3; ++c) if (P(i, c) == from) {
                const auto it = std::find_if(to_.begin(), to_.end(), [&](const auto& x) { return x.first == n.v[c]; });
                if (it == to_.end()) return false;
                n.v[c] = it->second;
            }
            const V3 was = normal(t[i]), is = normal(n);
            double longest = 0;
            for (int c = 0; c < 3; ++c) longest = std::max(longest, len(j.v[n.v[c]].p - j.v[n.v[(c + 1) % 3]].p));
            if (len(is) < 1e-12 || len(is) / longest < j.tol * 0.25 || dot(was, is) < 0.7 * len(was) * len(is)) {
                if (len(is) < 1e-12 || dot(was, is) <= 0 || len(is) / longest < len(was) / std::max(longest, 1e-12)) return false;
            }
            now.push_back(n), face.push_back(unit(is));
        }
        u64 rimKey = 0;
        std::vector<V3> along;
        if (open) {
            u32 other = to;
            for (u32 n : a) if (n != to && rim.count(key(from, n))) other = n;
            if (other == to || rim.count(key(to, other))) return false;
            along = rim[key(from, to)];
            const auto& more = rim[key(from, other)];
            along.insert(along.end(), more.begin(), more.end()), along.push_back(at[from]);
            for (V3 p : along) if (toLine(p, at[to], at[other]) > j.tol * 0.5) return false;
            rimKey = key(to, other);
        }
        std::vector<std::vector<Sample>> keep(now.size());
        for (const auto* list : {&gone, &stay}) for (u32 i : *list) for (const Sample& s : on[i]) {
            int best = -1;
            double least = j.tol;
            for (std::size_t k = 0; k < now.size(); ++k) {
                if (dot(face[k], s.n) < 0.5) continue;
                double w[3];
                const Vertex &x = j.v[now[k].v[0]], &y = j.v[now[k].v[1]], &z = j.v[now[k].v[2]];
                const double d = nearest(s.p, x.p, y.p, z.p, w);
                if (d > least) continue;
                float m[kRest];
                mix(x, y, z, w, m);
                if (alike(s.a, m, s.light, s.tex)) best = int(k), least = d;
            }
            if (best < 0) return false;
            keep[best].push_back(s);
        }
        for (u32 i : gone) {
            alive[i] = 0, on[i].clear();
            for (int c = 0; c < 3; ++c) if (P(i, c) != from) std::erase(around[P(i, c)], i);
        }
        if (open) {
            for (u32 n : a) rim.erase(key(from, n));
            rim[rimKey] = std::move(along);
        }
        for (std::size_t k = 0; k < stay.size(); ++k) t[stay[k]] = now[k], on[stay[k]] = std::move(keep[k]), around[to].push_back(stay[k]);
        around[from].clear();
        for (u32 n : a) ++stamp[n];
        ++stamp[from];
        for (u32 n : a) offer(n);
        return true;
    }

    std::vector<Tri> run() {
        while (!q.empty()) {
            const Try x = q.top();
            q.pop();
            if (stamp[x.from] == x.stamp && !around[x.from].empty()) take(x.from, x.to);
        }
        std::vector<Tri> out;
        for (u32 i = 0; i < t.size(); ++i) if (alive[i]) out.push_back(t[i]);
        return out;
    }
};

static std::vector<Job> jobs(const char* path) {
    std::FILE* f = std::fopen(path, "rb");
    const auto get = [&](void* p, std::size_t n) { if (f == nullptr || std::fread(p, 1, n, f) != n) std::fprintf(stderr, "cannot read %s\n", path), std::exit(1); };
    u32 n = 0;
    get(&n, 4);
    std::vector<Job> out(n);
    for (Job& j : out) {
        u32 v = 0, t = 0;
        float tol = 0;
        get(&v, 4), get(&t, 4), get(&tol, 4);
        std::vector<float> raw(std::size_t(v) * kWords);
        get(raw.data(), raw.size() * 4);
        j.v.resize(v), j.t.resize(t), j.shared.resize(v), j.tol = tol;
        for (u32 i = 0; i < v; ++i) j.v[i].p = {raw[i * kWords], raw[i * kWords + 1], raw[i * kWords + 2]}, std::memcpy(j.v[i].a, &raw[i * kWords + 3], kRest * 4);
        get(j.t.data(), std::size_t(t) * 12), get(j.shared.data(), v);
    }
    std::fclose(f);
    return out;
}

/// Random points of `from` that have nothing alike on `to` nearby; far: the greatest distance to `to` found, in tolerances.
static double strays(const Job& j, const std::vector<Tri>& from, const std::vector<Tri>& to, int count, bool looks, double* far) {
    if (from.empty()) return 0;
    std::vector<double> sum;
    double all = 0;
    V3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
    for (const Tri& x : from) {
        sum.push_back(all += len(cross(j.v[x.v[1]].p - j.v[x.v[0]].p, j.v[x.v[2]].p - j.v[x.v[0]].p)));
        for (u32 v : x.v) { const V3 p = j.v[v].p; lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)}, hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)}; }
    }
    const double reach = j.tol * 4, cell = std::max({(hi.x - lo.x) / 60, (hi.y - lo.y) / 60, (hi.z - lo.z) / 60, reach, 1e-6});
    const auto at = [&](double v, double l) { return int(std::floor((v - l) / cell)); };
    std::unordered_map<u64, std::vector<u32>> grid;
    const auto id = [](int x, int y, int z) { return u64(u32(x + 1000)) << 42 | u64(u32(y + 1000)) << 21 | u64(u32(z + 1000)); };
    for (u32 i = 0; i < to.size(); ++i) {
        const V3 a = j.v[to[i].v[0]].p, b = j.v[to[i].v[1]].p, c = j.v[to[i].v[2]].p;
        for (int x = at(std::min({a.x, b.x, c.x}) - reach, lo.x); x <= at(std::max({a.x, b.x, c.x}) + reach, lo.x); ++x)
            for (int y = at(std::min({a.y, b.y, c.y}) - reach, lo.y); y <= at(std::max({a.y, b.y, c.y}) + reach, lo.y); ++y)
                for (int z = at(std::min({a.z, b.z, c.z}) - reach, lo.z); z <= at(std::max({a.z, b.z, c.z}) + reach, lo.z); ++z) grid[id(x, y, z)].push_back(i);
    }
    std::mt19937 r(7);
    std::uniform_real_distribution<double> u(0, 1);
    int bad = 0;
    for (int k = 0; k < count; ++k) {
        const std::size_t i = std::min<std::size_t>(from.size() - 1, std::size_t(std::lower_bound(sum.begin(), sum.end(), u(r) * all) - sum.begin()));
        double a = u(r), b = u(r);
        if (a + b > 1) a = 1 - a, b = 1 - b;
        const double w[3] = {1 - a - b, a, b};
        const Sample s = sample(j, from[i], w);
        double least = reach;
        bool ok = false;
        const auto it = grid.find(id(at(s.p.x, lo.x), at(s.p.y, lo.y), at(s.p.z, lo.z)));
        if (it != grid.end()) for (u32 n : it->second) {
            double m[3];
            const Vertex &x = j.v[to[n].v[0]], &y = j.v[to[n].v[1]], &z = j.v[to[n].v[2]];
            if (dot(unit(cross(y.p - x.p, z.p - x.p)), s.n) < 0.3) continue;
            const double d = nearest(s.p, x.p, y.p, z.p, m);
            least = std::min(least, d);
            float f[kRest];
            mix(x, y, z, m, f);
            ok |= d <= j.tol * 1.5 && (!looks || alike(s.a, f, s.light * 1.5, s.tex * 1.5, 1.5));
        }
        *far = std::max(*far, least / j.tol), bad += !ok;
    }
    return double(bad) / count;
}

int main(int n, char** a) {
    if (n < 4) return std::fprintf(stderr, "slim run|audit <jobs> <out> [threads]\n"), 2;
    const std::vector<Job> all = jobs(a[2]);
    std::vector<std::vector<Tri>> out(all.size());
    std::vector<std::string> said(all.size());
    const bool audit = std::string(a[1]) == "audit";
    if (audit) {
        std::FILE* f = std::fopen(a[3], "rb");
        u32 c = 0;
        if (f == nullptr || std::fread(&c, 4, 1, f) != 1 || c != all.size()) return 1;
        for (auto& t : out) {
            if (std::fread(&c, 4, 1, f) != 1) return 1;
            t.resize(c);
            if (std::fread(t.data(), 12, c, f) != c) return 1;
        }
        std::fclose(f);
    }
    std::vector<u32> order(all.size());
    for (u32 i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](u32 x, u32 y) { return all[x].t.size() > all[y].t.size(); });
    std::atomic<std::size_t> next{0};
    std::atomic<int> failed{0};
    std::vector<std::thread> pool;
    for (int k = 0; k < (n > 4 ? std::atoi(a[4]) : 6); ++k) pool.emplace_back([&] {
        for (std::size_t o; (o = next++) < all.size();) {
            const u32 i = order[o];
            if (!audit) { out[i] = Slim(all[i]).run(); continue; }
            double far = 0, back = 0;
            const int points = int(std::clamp<std::size_t>(all[i].t.size() * 6, 2000, 200000));
            const double lost = strays(all[i], all[i].t, out[i], points, true, &far), extra = strays(all[i], out[i], all[i].t, points, false, &back);
            if (lost > 0.002 || extra > 0.0005 || far >= 4 || back >= 4) ++failed;
            char b[160];
            std::snprintf(b, sizeof b, "%u %zu %zu %.5f %.5f %.2f %.2f\n", i, all[i].t.size(), out[i].size(), lost, extra, far, back);
            said[i] = b;
        }
    });
    for (auto& t : pool) t.join();
    if (audit) {
        std::puts("job triangles left unlike-share stray-share furthest furthest-back");
        for (const auto& s : said) std::fputs(s.c_str(), stdout);
        return failed ? 1 : 0;
    }
    std::FILE* f = std::fopen(a[3], "wb");
    if (f == nullptr) return 1;
    u32 c = u32(out.size());
    std::fwrite(&c, 4, 1, f);
    for (const auto& t : out) c = u32(t.size()), std::fwrite(&c, 4, 1, f), std::fwrite(t.data(), 12, t.size(), f);
    return std::fclose(f);
}
