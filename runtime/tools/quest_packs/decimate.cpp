// Makes a skinned, textured model lighter: collapses edges onto vertices the model already has, cheapest first, so every
// vertex that is left keeps its own texture place, shading normal and skin weights (build_chassis.py writes the input).
//
//   decimate <in> <out>
//
// in:  u32 vertices, u32 triangles, u32 targets; vertices * (position 3, normal 3, texture place 2 in metres, importance: f32,
//      u32 chart, u8 joints[4], u8 weights[4]); triangles * 3 u32; targets * u32 (triangle counts, falling)
// out: for each target (more triangles when no fewer keep the shape): u32 triangles, f32 error in metres (root mean square of what was given up), triangles * 3 u32
//
// The price of moving a vertex onto its neighbour: how far the surface moves (quadrics, with walls along open edges), how far
// the picture slides on it, how much the shading and the skin weights change. A vertex on a texture seam moves only along it.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <queue>
#include <set>
#include <tuple>
#include <unordered_map>
#include <vector>

using u32 = std::uint32_t;
struct V3 { double x = 0, y = 0, z = 0; };
static V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static V3 operator*(V3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
static double dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static double len(V3 a) { return std::sqrt(dot(a, a)); }

constexpr double kNormal = 0.008;  // metres a shading change of one radian is worth
constexpr double kPicture = 0.7;   // of the distance the picture slides
constexpr double kSkin = 0.03;     // metres a complete change of joints is worth
constexpr double kWall = 4.0;      // weight of an open edge's or a seam's wall
constexpr double kFlip = 0.25;     // cosine a triangle may turn in one step
constexpr double kNever = 1e30;

#pragma pack(push, 1)
struct Vertex { float p[3], n[3], uv[2], importance; u32 chart; std::uint8_t joints[4], weights[4]; };
#pragma pack(pop)

struct Quadric {
  double a[10] = {};
  void plane(V3 n, double d, double w) {
    const double v[4] = {n.x, n.y, n.z, d};
    for (int i = 0, k = 0; i < 4; ++i)
      for (int j = i; j < 4; ++j) a[k++] += w * v[i] * v[j];
  }
  void add(const Quadric& o) { for (int i = 0; i < 10; ++i) a[i] += o.a[i]; }
  double at(V3 p) const {
    const double v[4] = {p.x, p.y, p.z, 1};
    double s = 0;
    for (int i = 0, k = 0; i < 4; ++i)
      for (int j = i; j < 4; ++j) s += (i == j ? 1 : 2) * a[k++] * v[i] * v[j];
    return std::max(0.0, s);
  }
};

struct Mesh {
  std::vector<Vertex> v;
  std::vector<std::array<u32, 3>> t;
  std::vector<char> live;
  std::vector<u32> pt;                   // vertex -> place (vertices at one position share a place)
  std::vector<V3> pos;                   // of a place
  std::vector<std::vector<u32>> around;  // place -> its triangles
  std::vector<Quadric> q;
  std::vector<double> spent, importance;
  size_t left = 0;
  bool loose = false;  // holes and tubes may close now: only when nothing else is left to do (seen from far away)
  double total = 0, area = 0, last = 0;

  V3 at(u32 vertex) const { return pos[pt[vertex]]; }
  V3 normal(const std::array<u32, 3>& f) const { return cross(at(f[1]) - at(f[0]), at(f[2]) - at(f[0])); }
  static V3 shade(const Vertex& a) { return {a.n[0], a.n[1], a.n[2]}; }

  double skin(const Vertex& a, const Vertex& b) const {
    double s = 0;
    for (int i = 0; i < 4; ++i) {
      double o = 0, twice = 0;
      for (int j = 0; j < 4; ++j) if (b.joints[j] == a.joints[i]) o += b.weights[j];
      for (int j = 0; j < i; ++j) if (a.joints[j] == a.joints[i]) twice = 1;
      if (twice) continue;
      double mine = 0;
      for (int j = 0; j < 4; ++j) if (a.joints[j] == a.joints[i]) mine += a.weights[j];
      s += std::max(0.0, mine - o);
    }
    return s / 255;
  }

  // The same for a point of a triangle: what its corners' joints make of it (weights bw, bx, by) against vertex o's own
  double skin(const Vertex& w, const Vertex& x, const Vertex& y, double bw, double bx, double by, const Vertex& o) const {
    std::array<std::pair<int, double>, 16> l;
    int n = 0;
    auto put = [&](const Vertex& a, double f) {
      for (int i = 0; i < 4; ++i) {
        if (!a.weights[i]) continue;
        int k = 0;
        while (k < n && l[k].first != a.joints[i]) ++k;
        if (k == n) l[n++] = {a.joints[i], 0};
        l[k].second += f * a.weights[i] / 255;
      }
    };
    put(w, bw); put(x, bx); put(y, by); put(o, -1);
    double s = 0;
    for (int k = 0; k < n; ++k) s += std::max(0.0, l[k].second);
    return std::min(1.0, s);
  }

  void build() {
    std::map<std::array<float, 3>, u32> seen;
    pt.resize(v.size());
    for (size_t i = 0; i < v.size(); ++i) {
      auto [it, fresh] = seen.try_emplace({v[i].p[0], v[i].p[1], v[i].p[2]}, u32(pos.size()));
      if (fresh) { pos.push_back({v[i].p[0], v[i].p[1], v[i].p[2]}); importance.push_back(v[i].importance); }
      pt[i] = it->second;
      importance[pt[i]] = std::max<double>(importance[pt[i]], v[i].importance);
    }
    around.resize(pos.size()); q.resize(pos.size()); spent.resize(pos.size());
    live.assign(t.size(), 0);
    std::map<std::array<u32, 2>, std::vector<u32>> edges;  // by place
    for (u32 i = 0; i < t.size(); ++i) {
      const auto& f = t[i];
      const u32 a = pt[f[0]], b = pt[f[1]], c = pt[f[2]];
      if (a == b || b == c || a == c || len(normal(f)) <= 1e-14) continue;
      live[i] = 1; ++left;
      for (u32 k : {a, b, c}) around[k].push_back(i);
      const V3 n = normal(f); const double twice = len(n); const V3 u = n * (1 / twice);
      area += twice / 2;
      for (u32 k : {a, b, c}) q[k].plane(u, -dot(u, pos[a]), twice / 6);
      for (int k = 0; k < 3; ++k) {
        const u32 x = pt[f[k]], y = pt[f[(k + 1) % 3]];
        edges[{std::min(x, y), std::max(x, y)}].push_back(i);
      }
    }
    for (const auto& [e, fs] : edges) {
      std::set<std::pair<u32, u32>> sides;
      for (u32 i : fs) {
        u32 x = 0, y = 0;
        for (u32 k : t[i]) { if (pt[k] == e[0]) x = v[k].chart; if (pt[k] == e[1]) y = v[k].chart; }
        sides.insert({x, y});
      }
      if (fs.size() == 2 && sides.size() == 1) continue;
      for (u32 i : fs) {
        const V3 d = pos[e[1]] - pos[e[0]], n = normal(t[i]);
        V3 w = cross(d, n);
        const double l = len(w);
        if (l <= 0) continue;
        w = w * (1 / l);
        for (u32 k : {e[0], e[1]}) q[k].plane(w, -dot(w, pos[e[0]]), kWall * dot(d, d) / 6);
      }
    }
  }

  // Would moving a onto b close a hole or pinch a tube shut? Then a neighbour of both is not the corner of a triangle they share,
  // or both lie on an open edge and the line between them does not
  bool closes(u32 a, u32 b) const {
    std::vector<std::pair<u32, int>> na, nb;  // neighbour, triangles that have it
    auto count = [&](u32 k, std::vector<std::pair<u32, int>>& l) {
      for (u32 i : around[k]) for (u32 w : t[i]) {
        const u32 o = pt[w];
        if (o == k) continue;
        auto it = std::find_if(l.begin(), l.end(), [&](const auto& x) { return x.first == o; });
        if (it == l.end()) l.push_back({o, 1}); else ++it->second;
      }
    };
    count(a, na); count(b, nb);
    int shared = 0, both = 0;
    bool open_a = false, open_b = false;
    for (u32 i : around[a]) for (u32 w : t[i]) if (pt[w] == b) { ++shared; break; }
    for (const auto& [o, n] : na) {
      open_a |= n == 1;
      if (o != b && std::any_of(nb.begin(), nb.end(), [&, k = o](const auto& x) { return x.first == k; })) ++both;
    }
    for (const auto& [o, n] : nb) open_b |= n == 1;
    return both > shared || (open_a && open_b && shared != 1);
  }

  // Where each of place a's vertices goes when a moves onto b; kNever when it cannot
  double price(u32 a, u32 b, std::vector<std::pair<u32, u32>>* moves) const {
    if (!loose && closes(a, b)) return kNever;
    std::vector<std::pair<u32, u32>> to;
    auto target = [&](u32 w) -> u32 {
      for (auto& m : to) if (m.first == w) return m.second;
      return ~0u;
    };
    auto far = [&](u32 w, u32 o) {
      const Vertex &x = v[w], &y = v[o];
      const double du = x.uv[0] - y.uv[0], dv = x.uv[1] - y.uv[1];
      return std::sqrt(du * du + dv * dv) + kNormal * len(shade(x) - shade(y));
    };
    for (int pass = 0; pass < 2; ++pass)
      for (u32 i : around[a])
        for (u32 w : t[i]) {
          if (pt[w] != a) continue;
          u32 have = target(w);
          if (pass == 0) {
            for (u32 o : t[i]) {
              if (pt[o] != b || v[o].chart != v[w].chart) continue;
              if (have == ~0u) to.push_back({w, o}); else if (far(w, o) < far(w, have)) for (auto& m : to) if (m.first == w) m.second = o;
              have = target(w);
            }
          } else if (have == ~0u) {
            for (u32 j : around[b]) for (u32 o : t[j])
              if (pt[o] == b && v[o].chart == v[w].chart && (have == ~0u || far(w, o) < far(w, have))) have = o;
            if (have == ~0u) return kNever;
            to.push_back({w, have});
          }
        }
    Quadric both = q[a]; both.add(q[b]);
    double cost = both.at(pos[b]) + spent[a];
    for (u32 i : around[a]) {
      const auto& f = t[i];
      bool goes = false;
      int me = 0;
      for (int k = 0; k < 3; ++k) { if (pt[f[k]] == b) goes = true; if (pt[f[k]] == a) me = k; }
      const V3 before = normal(f); const double twice = len(before);
      const u32 w = f[me], o = target(w), x = f[(me + 1) % 3], y = f[(me + 2) % 3];
      const V3 dn = shade(v[w]) - shade(v[o]);
      const double s = skin(v[w], v[o]);
      double e = kNormal * kNormal * dot(dn, dn) + kSkin * kSkin * s * s;
      if (!goes) {
        const V3 after = cross(at(x) - pos[b], at(y) - pos[b]);
        const double l = len(after);
        if (l <= 1e-13 || dot(after, before) < kFlip * l * twice) return kNever;
        const V3 way = shade(v[o]) + shade(v[x]) + shade(v[y]);
        if (dot(after, way) < 0 && dot(before, way) >= 0) return kNever;
        // the picture's place at b if this triangle's own mapping went on, against the one b has
        const V3 p = pos[b], n = before * (1 / (twice * twice));
        // barycentric: weights of w, x, y at p
        const double bw = dot(cross(at(x) - p, at(y) - p), n), bx = dot(cross(at(y) - p, at(w) - p), n), by = 1 - bw - bx;
        const double du = bw * v[w].uv[0] + bx * v[x].uv[0] + by * v[y].uv[0] - v[o].uv[0];
        const double dv = bw * v[w].uv[1] + bx * v[x].uv[1] + by * v[y].uv[1] - v[o].uv[1];
        const double bend = skin(v[w], v[x], v[y], bw, bx, by, v[o]);
        e += kPicture * kPicture * (du * du + dv * dv) + kSkin * kSkin * bend * bend;
        // no triangle twice
        for (u32 j : around[b]) if (j != i) {
          int same = 0;
          for (u32 k : t[j]) same += pt[k] == pt[x] || pt[k] == pt[y];
          if (same == 2 && std::none_of(t[j].begin(), t[j].end(), [&](u32 k) { return pt[k] == a; })) return kNever;
        }
      }
      cost += e * twice / 6;
    }
    if (moves) *moves = to;
    return cost * importance[a] * importance[a];
  }

  std::pair<double, u32> best(u32 a) const {
    std::pair<double, u32> r{kNever, 0};
    std::vector<u32> tried;
    for (u32 i : around[a]) for (u32 k : t[i]) {
      const u32 b = pt[k];
      if (b == a || std::find(tried.begin(), tried.end(), b) != tried.end()) continue;
      tried.push_back(b);
      const double c = price(a, b, nullptr);
      if (c < r.first) r = {c, b};
    }
    return r;
  }

  void drop(u32 i) {
    live[i] = 0; --left;
    for (u32 k : t[i]) { auto& l = around[pt[k]]; l.erase(std::remove(l.begin(), l.end(), i), l.end()); }
  }

  // Drops loose pieces whose loss is no worse than what a step costs now, the least first, down to `target` triangles
  bool pieces(double limit, size_t target) {
    std::vector<u32> root(pos.size());
    for (u32 i = 0; i < root.size(); ++i) root[i] = i;
    auto find = [&](u32 x) { while (root[x] != x) x = root[x] = root[root[x]]; return x; };
    for (u32 i = 0; i < t.size(); ++i) if (live[i]) { root[find(pt[t[i][1]])] = find(pt[t[i][0]]); root[find(pt[t[i][2]])] = find(pt[t[i][0]]); }
    struct Piece { double area = 0, weight = 0; V3 lo{1e9, 1e9, 1e9}, hi{-1e9, -1e9, -1e9}; std::vector<u32> f; };
    std::unordered_map<u32, Piece> all;
    for (u32 i = 0; i < t.size(); ++i) if (live[i]) {
      Piece& p = all[find(pt[t[i][0]])];
      p.area += len(normal(t[i])) / 2; p.f.push_back(i);
      for (u32 k : t[i]) {
        const V3 c = at(k);
        p.weight = std::max(p.weight, importance[pt[k]]);
        p.lo = {std::min(p.lo.x, c.x), std::min(p.lo.y, c.y), std::min(p.lo.z, c.z)};
        p.hi = {std::max(p.hi.x, c.x), std::max(p.hi.y, c.y), std::max(p.hi.z, c.z)};
      }
    }
    std::vector<std::pair<double, const Piece*>> small;
    for (const auto& [k, p] : all) {
      const V3 d = p.hi - p.lo;
      const double c = p.area * dot(d, d) * 0.25 * p.weight * p.weight;
      if (c <= limit) small.push_back({c, &p});
    }
    std::sort(small.begin(), small.end(), [](const auto& a, const auto& b) { return std::tie(a.first, a.second->f[0]) < std::tie(b.first, b.second->f[0]); });
    const size_t before = left;
    for (const auto& [c, p] : small) {
      if (left < target + p->f.size()) continue;
      for (u32 i : p->f) drop(i);
      total += c;
    }
    return left < before;
  }

  using Entry = std::tuple<double, u32, u32>;  // price, place, stamp
  std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
  std::vector<u32> stamp;
  void price_again(u32 a) {
    ++stamp[a];
    if (around[a].empty()) return;
    const auto b = best(a);
    if (b.first < kNever) queue.push({b.first, a, stamp[a]});
  }

  void run(size_t target) {
    if (stamp.empty()) {
      stamp.resize(pos.size());
      for (u32 a = 0; a < pos.size(); ++a) price_again(a);
    }
    size_t check = left;
    while (left > target) {
      if (left + 400 < check) { check = left; if (pieces(last, target)) continue; }
      if (queue.empty()) {  // no step is left that keeps the shape and the picture: more triangles than asked for
        if (pieces(last, target)) continue;
        if (loose) break;
        loose = true;
        for (u32 a = 0; a < pos.size(); ++a) price_again(a);
        continue;
      }
      const auto [cost, a, s] = queue.top();
      queue.pop();
      if (s != stamp[a] || around[a].empty()) continue;
      const auto now = best(a);
      if (now.first >= kNever) continue;
      if (now.first > cost * 1.0001 + 1e-30) { queue.push({now.first, a, stamp[a]}); continue; }
      const u32 b = now.second;
      std::vector<std::pair<u32, u32>> moves;
      price(a, b, &moves);
      last = std::max(last, now.first);
      total += std::max(0.0, now.first - spent[a] - spent[b]);
      const std::vector<u32> mine = around[a];
      for (u32 i : mine) {
        if (std::any_of(t[i].begin(), t[i].end(), [&](u32 k) { return pt[k] == b; })) { drop(i); continue; }
        for (u32& k : t[i]) if (pt[k] == a) for (auto& m : moves) if (m.first == k) { k = m.second; break; }
        around[b].push_back(i);
      }
      around[a].clear();
      q[b].add(q[a]);
      spent[b] += std::max(0.0, now.first / (importance[a] * importance[a]) - q[b].at(pos[b]));
      ++stamp[a];
      std::set<u32> near{b};
      for (u32 i : around[b]) for (u32 k : t[i]) near.insert(pt[k]);
      for (u32 k : near) price_again(k);
    }
  }
};

int main(int argc, char** argv) {
  if (argc != 3) return std::fprintf(stderr, "decimate <in> <out>\n"), 2;
  FILE* f = std::fopen(argv[1], "rb");
  if (!f) return std::fprintf(stderr, "cannot read %s\n", argv[1]), 1;
  u32 head[3];
  if (std::fread(head, 4, 3, f) != 3) return 1;
  Mesh m;
  m.v.resize(head[0]); m.t.resize(head[1]);
  std::vector<u32> targets(head[2]);
  static_assert(sizeof(Vertex) == 48);
  if (std::fread(m.v.data(), sizeof(Vertex), head[0], f) != head[0] || std::fread(m.t.data(), 12, head[1], f) != head[1] ||
      std::fread(targets.data(), 4, head[2], f) != head[2]) return std::fprintf(stderr, "input cut short\n"), 1;
  std::fclose(f);
  for (auto& t : m.t) for (u32 k : t) if (k >= head[0]) return std::fprintf(stderr, "a triangle names a vertex that is not there\n"), 1;
  m.build();
  FILE* o = std::fopen(argv[2], "wb");
  if (!o) return 1;
  for (u32 target : targets) {
    m.run(target);
    std::vector<u32> out;
    for (u32 i = 0; i < m.t.size(); ++i) if (m.live[i]) out.insert(out.end(), m.t[i].begin(), m.t[i].end());
    const u32 n = u32(out.size() / 3);
    const float e = float(std::sqrt(m.total / std::max(1e-9, m.area)));
    std::fwrite(&n, 4, 1, o); std::fwrite(&e, 4, 1, o); std::fwrite(out.data(), 4, out.size(), o);
    std::printf("%u triangles, error %.2f mm\n", n, e * 1000);
  }
  return std::fclose(o) ? 1 : 0;
}
