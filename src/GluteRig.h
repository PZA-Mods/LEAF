// GluteRig.h - LEAF's body extras, the shared core (no Kenshi / Ogre types): the glute region and its weight blend
// and auto-tails (a race body's rigid tail found by its shape and given a chain of
// LEAF's own bones, 2026-11-27). Both add bones to a COPY of the body; this file only decides where and with which weights.
// Author: PZA. Licence: GPLv3 or later.
//
// Units: model units (0.1 = 1 cm), model +Z = front, +Y = up (engine-rules). The caller passes the body's bind skeleton (autorig::Skeleton,
// model space) and per-vertex bone weights (up to 4 in, 3 out: the GPU reads 3, F95).
//
// Falsifiers carried as tests (tests/test_gluterig.cpp, tests/fuzz/fuzz_gluterig.cpp):
//   glute: the hands hang at hip height in the bind pose; their vertices must score 0 (the hip-weight gate). Left / right by the x sign
//          against the matching Thigh bone's x, so a mirrored race mesh keeps its sides. A score-0 vertex keeps its weights bit for bit.
//   tail:  only geometry well behind the hips, weighted to the core (Pelvis / Spine), joined through the mesh to a seed far behind,
//          one long thin piece by its spread (a cape or loincloth is a wide sheet and is refused), at least TAIL_MIN_VERTS vertices; the
//          hands at hip height fail the core-weight gate.
#pragma once
#include <vector>
#include <map>
#include <string>
#include <math.h>
#include <string.h>
#include "AutoRig.h"   // autorig::Skeleton, V3

namespace leaf { namespace bodyrig {

using autorig::Skeleton;

enum { MAX_OUT_W = 3, GLUTE_MIN_VERTS = 40, GLUTE_MAX_VERTS = 3000, TAIL_MIN_VERTS = 20, TAIL_MAX_VERTS = 6000,
       TAIL_MIN_LINKS = 2, TAIL_MAX_LINKS = 5 };

struct VW                       // one vertex's skin weights (up to 4 in; 3 out)
{
    int n; int bone[4]; float w[4];
    VW() : n(0) { for (int i = 0; i < 4; ++i) { bone[i] = -1; w[i] = 0; } }
    float Of(int b) const { float s = 0; for (int i = 0; i < n; ++i) if (bone[i] == b) s += w[i]; return s; }
    float Sum() const { float s = 0; for (int i = 0; i < n; ++i) s += w[i]; return s; }
};

struct Roles                    // the body bones the rules read (-1 = missing)
{
    int pelvis, spine, spine1, thighL, thighR, calfL, calfR;
    Roles() : pelvis(-1), spine(-1), spine1(-1), thighL(-1), thighR(-1), calfL(-1), calfR(-1) {}
    bool Glute() const { return pelvis >= 0 && thighL >= 0 && thighR >= 0 && calfL >= 0 && calfR >= 0; }
    bool Tail() const { return pelvis >= 0; }
};

inline Roles RolesOf(const Skeleton& s)
{
    Roles r;
    r.pelvis = s.Find("Bip01 Pelvis"); r.spine = s.Find("Bip01 Spine"); r.spine1 = s.Find("Bip01 Spine1");
    r.thighL = s.Find("Bip01 L Thigh"); r.thighR = s.Find("Bip01 R Thigh"); r.calfL = s.Find("Bip01 L Calf"); r.calfR = s.Find("Bip01 R Calf");
    return r;
}

inline bool Finite(float a) { return a == a && a > -1e30f && a < 1e30f; }
inline bool FiniteV(const V3& v) { return Finite(v.x) && Finite(v.y) && Finite(v.z); }
inline float Smooth(float e0, float e1, float x)
{
    if (!(e1 > e0)) return x >= e1 ? 1.0f : 0.0f;
    float t = (x - e0) / (e1 - e0); t = t < 0 ? 0 : t > 1 ? 1 : t; return t * t * (3 - 2 * t);
}
inline bool BoneOk(const Skeleton& s, int b) { return b >= 0 && b < (int)s.pos.size() && FiniteV(s.pos[b]); }

/// Rigid shells get no flesh extras (the scope's list): robot and Skeleton bodies, and robot / crab race bodies ("...bot.mesh", "crab"). Case
/// ignored, the file name only. Neither glutes nor a tail.
inline bool RigidBody(const char* mesh)
{
    if (!mesh) return false;
    std::string m; for (const char* p = mesh; *p; ++p) m += (char)(*p >= 'A' && *p <= 'Z' ? *p + 32 : *p);
    const size_t sl = m.find_last_of("/\\"); if (sl != std::string::npos) m = m.substr(sl + 1);
    static const char* const rigid[] = { "robot", "skeleton", "bone_male", "bone_female", "mkii", "bot.mesh", "crab", 0 };   // + Meitou Races' beepbot / chibot and crabs (bench 2026-11-27)
    for (int i = 0; rigid[i]; ++i) if (m.find(rigid[i]) != std::string::npos) return true;
    return false;
}

// ======================================================================================================== glute region + weight blend
struct GluteRegion
{
    bool ok; std::string reason;
    std::vector<float> score;   // per vertex, 0..1
    std::vector<int> side;      // per vertex: 0 left, 1 right, -1 none
    V3 bindL, bindR;            // score-weighted centroids: the two bones' bind points (parented to the Pelvis)
    int countL, countR;
    GluteRegion() : ok(false), bindL(0, 0, 0), bindR(0, 0, 0), countL(0), countR(0) {}
};

/// The glute score per vertex: (a) hip weight (Pelvis + L / R Thigh share >= 0.9: the hands, which hang at hip height, fail it), (b) behind
/// the Pelvis plane, (c) from 10 % of the thigh length above the Thigh root down to 40 % below, (d) the side by x against the matching Thigh.
inline GluteRegion ScoreGlutes(const std::vector<V3>& pos, const std::vector<VW>& vw, const Skeleton& s, const Roles& r)
{
    GluteRegion g;
    const size_t n = pos.size() < vw.size() ? pos.size() : vw.size();
    g.score.assign(n, 0.0f); g.side.assign(n, -1);
    if (!r.Glute() || !BoneOk(s, r.pelvis) || !BoneOk(s, r.thighL) || !BoneOk(s, r.thighR) || !BoneOk(s, r.calfL) || !BoneOk(s, r.calfR))
    { g.reason = "no Pelvis / Thigh / Calf bones"; return g; }
    const V3 pel = s.pos[r.pelvis], tl = s.pos[r.thighL], tr = s.pos[r.thighR];
    const float thighLen = 0.5f * (Len(s.pos[r.calfL] - tl) + Len(s.pos[r.calfR] - tr));
    if (!(thighLen > 0.5f) || !Finite(thighLen)) { g.reason = "thigh length not usable"; return g; }
    const float rootY = 0.5f * (tl.y + tr.y);
    const float sideRef = tl.x - tr.x;      // + : left thigh at +x; mirrored meshes flip it
    if (!(fabsf(sideRef) > 1e-3f)) { g.reason = "the thighs share an x: no side"; return g; }
    V3 sumL(0, 0, 0), sumR(0, 0, 0); float wl = 0, wr = 0;
    for (size_t i = 0; i < n; ++i)
    {
        const V3& p = pos[i]; const VW& v = vw[i];
        if (!FiniteV(p) || v.n <= 0) continue;
        const float tot = v.Sum();
        if (!(tot > 1e-6f) || !Finite(tot)) continue;
        const float hip = (v.Of(r.pelvis) + v.Of(r.thighL) + v.Of(r.thighR)) / tot;
        if (hip < 0.9f) continue;                                                     // (a)
        const float behind = Smooth(0.0f, 0.6f, pel.z - p.z);                        // (b)
        const float up = Smooth(rootY - 0.40f * thighLen, rootY - 0.15f * thighLen, p.y) * (1.0f - Smooth(rootY + 0.02f * thighLen, rootY + 0.10f * thighLen, p.y));   // (c)
        const float sc = behind * up;
        if (!(sc > 0.02f)) continue;
        const int sd = ((p.x - 0.5f * (tl.x + tr.x)) * sideRef > 0) ? 0 : 1;          // (d)
        g.score[i] = sc > 1 ? 1 : sc; g.side[i] = sd;
        if (sd == 0) { sumL = sumL + p * sc; wl += sc; ++g.countL; } else { sumR = sumR + p * sc; wr += sc; ++g.countR; }
    }
    const int total = g.countL + g.countR;
    if (total < GLUTE_MIN_VERTS) { g.reason = "too few glute vertices"; return g; }
    if (total > GLUTE_MAX_VERTS) { g.reason = "too many glute vertices"; return g; }
    if (g.countL == 0 || g.countR == 0) { g.reason = "a side has no glute vertices"; return g; }
    g.bindL = sumL * (1.0f / wl); g.bindR = sumR * (1.0f / wr);
    g.ok = true;
    return g;
}

/// Keeps the top MAX_OUT_W weights and renormalises; a vertex with no weight keeps none.
inline void TopAndNormalise(VW& v)
{
    for (int a = 0; a < v.n; ++a) for (int b = a + 1; b < v.n; ++b) if (v.w[b] > v.w[a]) { float tw = v.w[a]; v.w[a] = v.w[b]; v.w[b] = tw; int tb = v.bone[a]; v.bone[a] = v.bone[b]; v.bone[b] = tb; }
    if (v.n > MAX_OUT_W) v.n = MAX_OUT_W;
    float s = 0; for (int i = 0; i < v.n; ++i) s += v.w[i];
    if (s > 1e-9f) for (int i = 0; i < v.n; ++i) v.w[i] /= s;
    for (int i = v.n; i < 4; ++i) { v.bone[i] = -1; v.w[i] = 0; }
}

/// The glute share g = 0.85 x score taken out of the vertex's Pelvis / Thigh weights in proportion, the glute bone of its side added, then
/// 1 glute + 2 body slots and a renormalise. Score 0: the vertex is returned unchanged (bit for bit).
inline VW BlendGlute(const VW& in, float score, int side, const Roles& r, int gluteL, int gluteR)
{
    if (!(score > 0) || side < 0 || !Finite(score)) return in;
    VW v = in;
    const float tot = v.Sum();
    if (!(tot > 1e-6f)) return in;
    const float g = 0.85f * (score > 1 ? 1 : score);
    float hip = 0; for (int i = 0; i < v.n; ++i) if (v.bone[i] == r.pelvis || v.bone[i] == r.thighL || v.bone[i] == r.thighR) hip += v.w[i] / tot;
    if (!(hip > 1e-6f)) return in;
    for (int i = 0; i < v.n; ++i)
    {
        v.w[i] /= tot;
        if (v.bone[i] == r.pelvis || v.bone[i] == r.thighL || v.bone[i] == r.thighR) v.w[i] -= g * (v.w[i] / hip);
    }
    // the glute takes one slot of three; the two largest body weights the other two
    for (int a = 0; a < v.n; ++a) for (int b = a + 1; b < v.n; ++b) if (v.w[b] > v.w[a]) { float tw = v.w[a]; v.w[a] = v.w[b]; v.w[b] = tw; int tb = v.bone[a]; v.bone[a] = v.bone[b]; v.bone[b] = tb; }
    if (v.n > MAX_OUT_W - 1) v.n = MAX_OUT_W - 1;
    v.bone[v.n] = side == 0 ? gluteL : gluteR; v.w[v.n] = g; ++v.n;
    TopAndNormalise(v);
    return v;
}

// ======================================================================================================== auto-tail
struct TailResult
{
    bool ok; std::string reason;
    int anchor;                          // the body bone the tail hangs from (Pelvis or a Spine bone: the one most of it is weighted to)
    std::vector<int> verts;              // the tail's vertices
    std::vector<V3> bones;               // the chain's bind points, root first (bones.size() = links + 1: the last is the tip)
    float width, length;                 // twice the second spread (the thickness); root-to-tip distance
    bool stub;                           // a short stub (under 0.18 x the hip width every way): only its part 1.6+ behind the Pelvis
    TailResult() : ok(false), anchor(-1), width(0), length(0), stub(false) {}
};

/// The spread of a point set: the square roots of the two largest eigenvalues of its covariance (s1 >= s2), by power iteration.
inline void Spread(const std::vector<V3>& pts, float& s1, float& s2, V3& axis)
{
    s1 = s2 = 0; axis = V3(0, 1, 0);
    const size_t n = pts.size(); if (n < 2) return;
    V3 c(0, 0, 0); for (size_t i = 0; i < n; ++i) c = c + pts[i]; c = c * (1.0f / (float)n);
    double m[3][3] = { { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 } };
    for (size_t i = 0; i < n; ++i)
    {
        const double d[3] = { pts[i].x - c.x, pts[i].y - c.y, pts[i].z - c.z };
        for (int r = 0; r < 3; ++r) for (int q = 0; q < 3; ++q) m[r][q] += d[r] * d[q] / (double)n;
    }
    double best[2] = { 0, 0 }; double v1[3] = { 0, 0, 0 };
    for (int e = 0; e < 2; ++e)
    {
        double v[3] = { 0.577, 0.577 + 0.1 * e, 0.577 - 0.2 * e }, lam = 0;
        for (int it = 0; it < 64; ++it)
        {
            double w[3]; for (int r = 0; r < 3; ++r) w[r] = m[r][0] * v[0] + m[r][1] * v[1] + m[r][2] * v[2];
            if (e == 1) { const double dd = w[0] * v1[0] + w[1] * v1[1] + w[2] * v1[2]; for (int r = 0; r < 3; ++r) w[r] -= dd * v1[r]; }
            const double l = sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
            if (!(l > 1e-12)) { lam = 0; break; }
            for (int r = 0; r < 3; ++r) v[r] = w[r] / l;
            lam = l;
        }
        best[e] = lam;
        if (e == 0) { for (int r = 0; r < 3; ++r) v1[r] = v[r]; axis = V3((float)v[0], (float)v[1], (float)v[2]); }
    }
    s1 = (float)sqrt(best[0]); s2 = (float)sqrt(best[1]);
}

/// Finds a rigid tail on a body. Candidates: vertices at least TAIL_BEHIND units behind the Pelvis, between 7 below and 1.5 above it, at
/// least 85 % weighted to Pelvis / Spine / Spine1 (the hands at hip height fail this). Seeds: candidates TAIL_SEED behind. The tail: the
/// candidates joined to a seed through the mesh's triangles and seam welds (tris; without them every candidate counts), each piece judged on
/// its own. Its shape must be one long direction and two thin ones (second spread <= 0.35 x the first, thin against the hips), or a stub
/// small against the hips every way: a cape or loincloth is a wide sheet. Rigid
/// shells (RigidBody) and bodies without a Pelvis get none.
inline TailResult FindTail(const std::vector<V3>& pos, const std::vector<VW>& vw, const std::vector<unsigned>& tris, const Skeleton& s,
                           const Roles& r, const char* mesh = 0)
{
    const float TAIL_BEHIND = 1.4f, TAIL_SEED = 2.0f, TAIL_STUB_BEHIND = 1.6f;
    TailResult t;
    if (mesh && RigidBody(mesh)) { t.reason = "a rigid shell (robot / skeleton): no tail"; return t; }
    if (!r.Tail() || !BoneOk(s, r.pelvis)) { t.reason = "no Pelvis bone"; return t; }
    const V3 pel = s.pos[r.pelvis];
    const size_t n = pos.size() < vw.size() ? pos.size() : vw.size();
    float hx0 = 1e30f, hx1 = -1e30f;
    for (size_t i = 0; i < n; ++i)
    {   // the hip width from hip-weighted vertices only (the hands hang beside the hips at that height)
        if (!FiniteV(pos[i]) || !(fabsf(pos[i].y - pel.y) < 1.0f) || !(fabsf(pos[i].z - pel.z) < 2.0f)) continue;
        const VW& v = vw[i]; const float tot = v.Sum();
        if (!(tot > 1e-6f) || !Finite(tot)) continue;
        const float hip = v.Of(r.pelvis) + (r.thighL >= 0 ? v.Of(r.thighL) : 0.0f) + (r.thighR >= 0 ? v.Of(r.thighR) : 0.0f) + (r.spine >= 0 ? v.Of(r.spine) : 0.0f);
        if (hip / tot < 0.5f) continue;
        if (pos[i].x < hx0) hx0 = pos[i].x; if (pos[i].x > hx1) hx1 = pos[i].x;
    }
    const float hipW = hx1 > hx0 ? hx1 - hx0 : 0.0f;
    if (!(hipW > 1.0f)) { t.reason = "no hip width (no vertices at the Pelvis)"; return t; }
    std::vector<char> cand(n, 0), in(n, 0);
    std::vector<int> stack;
    for (size_t i = 0; i < n; ++i)
    {
        const V3& p = pos[i]; const VW& v = vw[i];
        if (!FiniteV(p) || v.n <= 0) continue;
        if (!(pel.z - p.z >= TAIL_BEHIND) || p.y < pel.y - 7.0f || p.y > pel.y + 1.5f) continue;
        const float tot = v.Sum();
        if (!(tot > 1e-6f) || !Finite(tot)) continue;
        const float core = v.Of(r.pelvis) + (r.spine >= 0 ? v.Of(r.spine) : 0.0f) + (r.spine1 >= 0 ? v.Of(r.spine1) : 0.0f);
        if (core / tot < 0.85f) continue;
        cand[i] = 1;
        if (pel.z - p.z >= TAIL_SEED) { in[i] = 1; stack.push_back((int)i); }
    }
    if (stack.empty()) { t.reason = "no tail (nothing far behind the hips)"; return t; }
    // the pieces: candidates joined through triangle edges (without triangles: one piece); each piece with a seed is judged on its own,
    // so a cape beside a tail can never ride along with it
    std::vector<int> comp(n, -1); int ncomp = 0;
    if (!tris.empty())
    {
        std::vector<std::vector<int> > adj(n);
        for (size_t k = 0; k + 2 < tris.size(); k += 3)
        {
            const unsigned a = tris[k], b = tris[k + 1], c = tris[k + 2];
            if (a >= n || b >= n || c >= n) continue;
            if (cand[a] && cand[b]) { adj[a].push_back((int)b); adj[b].push_back((int)a); }
            if (cand[b] && cand[c]) { adj[b].push_back((int)c); adj[c].push_back((int)b); }
            if (cand[a] && cand[c]) { adj[a].push_back((int)c); adj[c].push_back((int)a); }
        }
        {   // seam welds: real meshes split a vertex at UV seams (same place, separate indices); candidates at one place are one
            std::map<long long, int> at;
            for (size_t i = 0; i < n; ++i)
            {
                if (!cand[i]) continue;
                const long long key = ((long long)floorf(pos[i].x * 1000.0f + 0.5f) * 73856093LL) ^ ((long long)floorf(pos[i].y * 1000.0f + 0.5f) * 19349663LL)
                                    ^ ((long long)floorf(pos[i].z * 1000.0f + 0.5f) * 83492791LL);
                std::map<long long, int>::iterator it = at.find(key);
                if (it == at.end()) at[key] = (int)i;
                else if (Len(pos[it->second] - pos[i]) < 2e-3f) { adj[i].push_back(it->second); adj[it->second].push_back((int)i); }
            }
        }
        for (size_t si = 0; si < stack.size(); ++si)
        {
            const int s0 = stack[si];
            if (comp[s0] >= 0) continue;
            std::vector<int> st(1, s0); comp[s0] = ncomp;
            while (!st.empty())
            {
                const int i = st.back(); st.pop_back();
                for (size_t e = 0; e < adj[i].size(); ++e) { const int j = adj[i][e]; if (comp[j] < 0) { comp[j] = ncomp; st.push_back(j); } }
            }
            ++ncomp;
        }
    }
    else { for (size_t i = 0; i < n; ++i) if (cand[i]) comp[i] = 0; ncomp = 1; }
    (void)in;
    std::string why = "no tail (too few vertices behind the hips)";
    // each piece: size, spread, root (the vertices nearest the body); then a pair of mirrored pieces (wings, side flaps) is refused
    struct Piece { int n; float s1, s2; V3 root; bool shape, stub; };
    std::vector<Piece> pieces(ncomp);
    for (int ci = 0; ci < ncomp; ++ci)
    {
        std::vector<V3> pts; for (size_t i = 0; i < n; ++i) if (comp[i] == ci) pts.push_back(pos[i]);
        Piece& pc = pieces[ci]; pc.n = (int)pts.size(); pc.s1 = pc.s2 = 0; pc.shape = false; pc.stub = false; pc.root = V3(0, 0, 0);
        if (pc.n < TAIL_MIN_VERTS) continue;
        if (pc.n > TAIL_MAX_VERTS) { why = "too many vertices behind the hips for a tail"; continue; }
        V3 axis; Spread(pts, pc.s1, pc.s2, axis);
        float zm = -1e30f; for (size_t k = 0; k < pts.size(); ++k) if (pts[k].z > zm) zm = pts[k].z;
        int rn = 0; for (size_t k = 0; k < pts.size(); ++k) if (pts[k].z >= zm - 0.3f) { pc.root = pc.root + pts[k]; ++rn; }
        pc.root = pc.root * (1.0f / (float)(rn ? rn : 1));
        // one long thin piece (a spade tip allowed); or a stub, small against the hips in every direction (no cape or loincloth is that small)
        pc.stub = pc.s1 <= 0.18f * hipW && pc.s2 > 0.45f * pc.s1;
        if (!(pc.s1 > 0.05f) || (pc.s2 > 0.45f * pc.s1 && !pc.stub))
        {
            char d[160]; _snprintf_s(d, sizeof(d), _TRUNCATE, "not one long thin piece (a sheet, a cape or loincloth?): %d verts, spread %.2f / %.2f, hips %.2f", pc.n, pc.s1, pc.s2, hipW);
            why = d; continue;
        }
        if (2.0f * pc.s2 > 0.4f * hipW) { why = "too thick for a tail"; continue; }
        pc.shape = true;
    }
    const float mid = 0.5f * (hx0 + hx1);
    int bestComp = -1, bestN = 0; float bestW = 0; bool bestStub = false;
    for (int ci = 0; ci < ncomp; ++ci)
    {
        const Piece& a = pieces[ci];
        if (!a.shape) continue;
        // paired: another piece mirrors it across the midline at about the same height and size (folded wings, side flaps). Known limit:
        // a pair that inconsistent weights split into fragments under TAIL_MIN_VERTS on one side, or one whose partner other geometry
        // behind the hips joins (the fuzzer's junk triangles, a sheet beside it), is not seen as a pair.
        bool paired = false;
        for (int cj = 0; cj < ncomp && !paired; ++cj)
        {
            const Piece& b = pieces[cj];
            if (cj == ci || b.n < TAIL_MIN_VERTS) continue;
            const float da = a.root.x - mid, db = b.root.x - mid;
            if (fabsf(da) > 0.1f * hipW && da * db < 0 && fabsf(da + db) < 0.15f * hipW && fabsf(a.root.y - b.root.y) < 1.0f
                && b.n * 2 >= a.n && a.n * 2 >= b.n) paired = true;
        }
        if (paired) { why = "one of a mirrored pair behind the hips (wings or side flaps, not a tail)"; continue; }
        if (a.n > bestN) { bestComp = ci; bestN = a.n; bestW = 2.0f * a.s2; bestStub = a.stub; }
    }
    if (bestComp < 0) { t.reason = why; return t; }
    t.width = bestW; t.stub = bestStub;
    int votes[3] = { 0, 0, 0 };
    for (size_t i = 0; i < n; ++i)
    {
        if (comp[i] != bestComp) continue;
        if (bestStub && !(pel.z - pos[i].z >= TAIL_STUB_BEHIND)) continue;   // a stub: only its part well behind (not the back it grows from)
        t.verts.push_back((int)i);
        const VW& v = vw[i];
        const float wp = v.Of(r.pelvis), ws = r.spine >= 0 ? v.Of(r.spine) : 0.0f, ws1 = r.spine1 >= 0 ? v.Of(r.spine1) : 0.0f;
        if (wp >= ws && wp >= ws1) ++votes[0]; else if (ws >= ws1) ++votes[1]; else ++votes[2];
    }
    const int nv = (int)t.verts.size();
    t.anchor = votes[0] >= votes[1] && votes[0] >= votes[2] ? r.pelvis : votes[1] >= votes[2] ? r.spine : r.spine1;
    // root: the centroid of the vertices nearest the body (the largest z); distances from it order the chain
    float zmax = -1e30f; for (int k = 0; k < nv; ++k) if (pos[t.verts[k]].z > zmax) zmax = pos[t.verts[k]].z;
    V3 root(0, 0, 0); int nr = 0;
    for (int k = 0; k < nv; ++k) if (pos[t.verts[k]].z >= zmax - 0.3f) { root = root + pos[t.verts[k]]; ++nr; }
    root = root * (1.0f / (float)nr);
    std::vector<float> d(nv);
    for (int k = 0; k < nv; ++k) d[k] = Len(pos[t.verts[k]] - root);
    std::vector<float> sorted(d); std::sort(sorted.begin(), sorted.end());
    t.length = sorted[(size_t)((nv - 1) * 0.95f)];
    if (!(t.length > 0.3f)) { t.reason = "too short for a tail"; t.verts.clear(); return t; }
    int links = (int)floorf(t.length / 2.5f + 0.5f);
    links = links < TAIL_MIN_LINKS ? TAIL_MIN_LINKS : links > TAIL_MAX_LINKS ? TAIL_MAX_LINKS : links;
    t.bones.assign(links + 1, root);
    for (int b = 1; b <= links; ++b)
    {
        const float c = t.length * (float)b / (float)links, h = 0.5f * t.length / (float)links;
        V3 acc(0, 0, 0); int na = 0;
        for (int k = 0; k < nv; ++k) if (fabsf(d[k] - c) <= h) { acc = acc + pos[t.verts[k]]; ++na; }
        t.bones[b] = na ? acc * (1.0f / (float)na) : t.bones[b - 1];
        if (Len(t.bones[b] - t.bones[b - 1]) < 1e-3f) { t.reason = "the tail's bones collapse"; t.bones.clear(); t.verts.clear(); return t; }
    }
    t.ok = true;
    return t;
}

/// A tail vertex's weights: by its distance along the tail, a linear blend of the two chain bones around it (bone k at k / links of the
/// length), and near the root a share of the anchor (the body bone) that fades out by half a link. firstBone = the handle of tail bone 0.
inline VW TailWeights(const V3& p, const TailResult& t, int firstBone)
{
    VW v;
    const int links = (int)t.bones.size() - 1;
    if (!t.ok || links < 1 || !FiniteV(p)) return v;
    const float u = Len(p - t.bones[0]) / t.length * (float)links;            // 0 at the root .. links at the tip
    float f = u < 0 ? 0 : u > (float)links ? (float)links : u;
    int k = (int)floorf(f); if (k >= links) k = links - 1;
    const float a = f - (float)k;
    v.n = 0;
    v.bone[v.n] = firstBone + k; v.w[v.n] = 1.0f - a; ++v.n;
    v.bone[v.n] = firstBone + k + 1; v.w[v.n] = a; ++v.n;
    const float anchorShare = u < 0.5f ? 1.0f - 2.0f * (u < 0 ? 0 : u) : 0.0f;
    if (anchorShare > 0) { v.w[0] *= 1.0f - anchorShare; v.w[1] *= 1.0f - anchorShare; v.bone[v.n] = t.anchor; v.w[v.n] = anchorShare; ++v.n; }
    TopAndNormalise(v);
    return v;
}

}} // namespace leaf::bodyrig
