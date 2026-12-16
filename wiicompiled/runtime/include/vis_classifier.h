#pragma once
// Pure conservative map-object visibility classifier (viscensus diagnostic).
// Inputs are a joint-space AABB, row-major Mtx34 model and view matrices,
// and a row-major Mtx44 projection. It never claims an object is visible:
// class 0 means only "not proven offscreen". Same-plane NDC tests only,
// so a box enclosing the screen stays class 0. Near/far z is not used.
#include <cmath>
namespace VisCensus {
struct Result {
    int cls = 2; // 0 onscreen-or-unknown, 1 provably offscreen (m=0.1 or behind), 2 borderline, -1 invalid
    bool strict = false, m01 = false, m03 = false, behind = false, mixedW = false;
};
inline Result Classify(const float mn[3], const float mx[3], const float model[12],
                       const float view[12], const float proj[16], bool perspective) {
    Result r;
    for (int i = 0; i < 3; ++i) if (!std::isfinite(mn[i]) || !std::isfinite(mx[i]) || mn[i] > mx[i]) { r.cls = -1; return r; }
    for (int i = 0; i < 12; ++i) if (!std::isfinite(model[i]) || !std::isfinite(view[i])) { r.cls = -1; return r; }
    for (int i = 0; i < 16; ++i) if (!std::isfinite(proj[i])) { r.cls = -1; return r; }
    float x[8], y[8], w[8], ez[8];
    for (int c = 0; c < 8; ++c) {
        float p[3] = {(c & 1) ? mx[0] : mn[0], (c & 2) ? mx[1] : mn[1], (c & 4) ? mx[2] : mn[2]};
        float a[3], e[3];
        for (int i = 0; i < 3; ++i) a[i] = model[i*4]*p[0] + model[i*4+1]*p[1] + model[i*4+2]*p[2] + model[i*4+3];
        for (int i = 0; i < 3; ++i) e[i] = view[i*4]*a[0] + view[i*4+1]*a[1] + view[i*4+2]*a[2] + view[i*4+3];
        float q[4];
        for (int i = 0; i < 4; ++i) q[i] = proj[i*4]*e[0] + proj[i*4+1]*e[1] + proj[i*4+2]*e[2] + proj[i*4+3];
        if (!std::isfinite(q[0]) || !std::isfinite(q[1]) || !std::isfinite(q[3]) || !std::isfinite(e[2])) { r.cls = -1; return r; }
        x[c] = q[0]; y[c] = q[1]; w[c] = q[3]; ez[c] = e[2];
    }
    bool allBehind = true, anyPosW = false, anyNonPosW = false;
    for (int c = 0; c < 8; ++c) { allBehind &= ez[c] >= 0.0f; anyPosW |= w[c] > 0.0f; anyNonPosW |= w[c] <= 0.0f; }
    if (perspective && allBehind) { r.behind = true; r.cls = 1; return r; }
    if (anyNonPosW) { r.mixedW = anyPosW; r.cls = 2; return r; }
    float nx[8], ny[8];
    for (int c = 0; c < 8; ++c) { nx[c] = x[c]/w[c]; ny[c] = y[c]/w[c]; }
    auto off = [&](float m) {
        bool l=true, rr=true, b=true, t=true;
        for (int c=0;c<8;++c) { l &= nx[c] < -1.0f-m; rr &= nx[c] > 1.0f+m; b &= ny[c] < -1.0f-m; t &= ny[c] > 1.0f+m; }
        return l || rr || b || t;
    };
    r.strict = off(0.0f); r.m01 = off(0.1f); r.m03 = off(0.3f);
    r.cls = r.m01 ? 1 : (r.strict ? 2 : 0);
    return r;
}
} // namespace VisCensus
