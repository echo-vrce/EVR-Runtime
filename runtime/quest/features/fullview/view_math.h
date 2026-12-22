// How wide the culling view must be so that it holds both eyes. Pure: PC and Quest tests run it.
#pragma once

#include <algorithm>
#include <cmath>

namespace evr::quest::fullview {

/// Echo's C44Matrix, row vectors: clip = [x y z 1] * m, so clip.x is m[0], m[4], m[8], m[12].
struct Matrix {
    float m[16];
};

/// The tangent of the widest half angle a projection shows, across and up.
struct Reach {
    float x = 0, y = 0;
};
inline Reach ReachOf(const Matrix& p) {
    Reach r;
    if (std::fabs(p.m[0]) > 1e-3f) r.x = (1 + std::fabs(p.m[8])) / std::fabs(p.m[0]);
    if (std::fabs(p.m[5]) > 1e-3f) r.y = (1 + std::fabs(p.m[9])) / std::fabs(p.m[5]);
    return r;
}

constexpr float kMargin = 0.03f;  // of the tangent: about one degree
constexpr float kApex = 0.05f;    // metres: the eyes sit 32 mm beside the culling view's own point

/// The factor for the culling view's x or y: `have` its tangent, `need` the widest eye's. Never narrower; 1 on nonsense.
inline float Factor(float have, float need) {
    if (!(have > 0.2f && have < 5) || !(need > 0.2f && need < 5)) return 1;
    return std::clamp(have / (need + kMargin), 0.4f, 1.0f);
}

/// Widens a view-projection matrix in place.
inline void Widen(Matrix& vp, float fx, float fy) {
    for (int i = 0; i < 16; i += 4) {
        vp.m[i] *= fx;
        vp.m[i + 1] *= fy;
    }
    vp.m[15] += kApex;  // the point moves back, so both eyes are inside
}

inline float Degrees(float tangent) { return std::atan(tangent) * 57.29578f; }

}  // namespace evr::quest::fullview
