// VertexCloth.h - the vertex route's cloth (auto-cloth step 2, 2026-11-04). Author: PZA. Part of LEAF (GPLv3 or later).
//
// One worn garment submesh, simulated with LEAF's own cloth solver and handed to Kenshi through the vertex route:
//   1. skin the loose vertices (and their triangle neighbours) with Kenshi's 3 weights (VertexRoute.h: VrBlend),
//   2. move them into the simulation space (model space carried rigidly into the world, so walking, turning and
//      gravity act like they do in the LEAF Sandbox),
//   3. ClothNet (ClothNet.h, the sandbox's solver): particles on the loose vertices, pinned to the skinned shape by
//      their looseness, body capsules (the sandbox's BuildCapsules list, radii fitted to the body mesh), wind, ground,
//   4. back to model space, and the write-back: the rest positions + normals whose GPU skin lands on the cloth
//      (exactly VertexRoute.h's VrWriteBack, restricted to the vertices that can move: tests\test_vertexcloth.cpp
//      checks they agree bit for bit).
// Looseness comes from autorig::Loosen (AutoRig.h), the port of the sandbox's BuildCloth rules (parity proven by the
// sandbox's AutoRig=1 and VertexCloth=1 reports).
//
// Pure C++03, no Kenshi or Ogre code (VS2010 v100, VS2022, g++). The plugin (AutoClothVertex.cpp) and the LEAF Sandbox
// (VertexCloth=1) run this same header. Fuzzed by tests\fuzz\fuzz_vertexcloth.cpp.
#pragma once
#include <vector>
#include <string>
#include <math.h>
#include "ChainSim.h"
#include "ClothNet.h"
#include "VertexRoute.h"
#include "AutoRig.h"

namespace leaf { namespace vcloth {

typedef autorig::Skeleton Skeleton;

inline bool Fin3(const V3& v) { return v.x == v.x && v.y == v.y && v.z == v.z && fabsf(v.x) < 1e8f && fabsf(v.y) < 1e8f && fabsf(v.z) < 1e8f; }
inline V3 M34Pt(const VrM34& a, const V3& p) { float i[3] = { p.x, p.y, p.z }, o[3]; VrApply(a, i, o); return V3(o[0], o[1], o[2]); }
inline V3 M34Dir(const VrM34& a, const V3& p) { float i[3] = { p.x, p.y, p.z }, o[3]; VrApplyDir(a, i, o); return V3(o[0], o[1], o[2]); }

// affine inverse (3x3 part inverted, translation carried); false when singular or not finite
inline bool Invert(const VrM34& a, VrM34& o)
{
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 4; ++j) if (!(a.m[i][j] == a.m[i][j]) || fabsf(a.m[i][j]) > 1e12f) return false;
    const float (*m)[4] = a.m;
    const float det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    if (!(fabsf(det) > 1e-12f)) return false;
    const float id = 1.0f / det;
    o.m[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) * id; o.m[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * id; o.m[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * id;
    o.m[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) * id; o.m[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * id; o.m[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * id;
    o.m[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) * id; o.m[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * id; o.m[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * id;
    for (int i = 0; i < 3; ++i) o.m[i][3] = -(o.m[i][0] * m[0][3] + o.m[i][1] * m[1][3] + o.m[i][2] * m[2][3]);
    return true;
}
inline VrM34 Mul(const VrM34& a, const VrM34& b)   // a * b (affine)
{
    VrM34 r;
    for (int i = 0; i < 3; ++i)
    {
        for (int j = 0; j < 4; ++j) r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j];
        r.m[i][3] += a.m[i][3];
    }
    return r;
}

// ------------------------------------------------------------------ the body: colliders from the skeleton
// The sandbox's BuildCapsules list (ChainRig's fallback body), by bone index. Endpoint b moves toward bone c by t.
struct CapSpec { int a, b, c; float t, r; };
struct Body
{
    std::vector<V3> bind;          // every skeleton bone's bind position (model space)
    std::vector<CapSpec> caps;     // colliders
    int fitted;                    // capsules whose radius was fitted to the body mesh (sandbox FitBodyRadii)
    Body() : fitted(0) {}
};

// leg = "Leg thickness" (the sandbox's legPct / 100, default 0.62). bodyMesh: the body mesh's bind positions (may be
// empty: the fixed radii stay). Same fit as the sandbox's FitBodyRadii: each body vertex belongs to its nearest capsule
// axis (not near an end), the radius is the median distance of at least 20 such vertices.
inline void BuildBody(const Skeleton& sk, const std::vector<V3>& bodyMesh, float leg, Body& out)
{
    out = Body();
    out.bind = sk.pos;
    struct C { const char* a; const char* b; float r; float t; const char* c; };
    const C list[] = {
        { "Bip01 Spine1", "Bip01 Spine2", 1.35f, 0.4f, "Bip01 Neck" },
        { "Bip01 L Thigh", "Bip01 R Thigh", 1.25f, 0, 0 },
        { "Bip01 L Thigh", "Bip01 L Calf", leg, 0, 0 }, { "Bip01 R Thigh", "Bip01 R Calf", leg, 0, 0 },
        { "Bip01 L Calf", "Bip01 L Foot", 0.50f, 0, 0 }, { "Bip01 R Calf", "Bip01 R Foot", 0.50f, 0, 0 },
        { "Bip01 L UpperArm", "Bip01 L Forearm", 0.45f, 0, 0 }, { "Bip01 R UpperArm", "Bip01 R Forearm", 0.45f, 0, 0 },
        { "Bip01 L Forearm", "Bip01 L Hand", 0.38f, 0, 0 }, { "Bip01 R Forearm", "Bip01 R Hand", 0.38f, 0, 0 },
        { "Bip01 L UpperArm", "Bip01 R UpperArm", 0.85f, 0, 0 },
        { "Bip01 Neck", "Bip01 Head", 0.65f, 0, 0 },
    };
    for (size_t i = 0; i < sizeof(list) / sizeof(list[0]); ++i)
    {
        CapSpec s; s.a = sk.Find(list[i].a); s.b = sk.Find(list[i].b); s.c = list[i].c ? sk.Find(list[i].c) : -1; s.t = list[i].t; s.r = list[i].r;
        if (s.a < 0 || s.b < 0 || s.a >= (int)sk.pos.size() || s.b >= (int)sk.pos.size() || s.c >= (int)sk.pos.size()) continue;
        out.caps.push_back(s);
    }
    if (bodyMesh.empty() || out.caps.empty()) return;
    std::vector<V3> A(out.caps.size()), B(out.caps.size());
    for (size_t c = 0; c < out.caps.size(); ++c)
    {
        const CapSpec& s = out.caps[c];
        A[c] = sk.pos[s.a]; B[c] = sk.pos[s.b]; if (s.c >= 0) B[c] = B[c] + (sk.pos[s.c] - B[c]) * s.t;
    }
    std::vector<std::vector<float> > dist(out.caps.size());
    for (size_t v = 0; v < bodyMesh.size(); ++v)
    {
        const V3& q = bodyMesh[v];
        if (!Fin3(q)) continue;
        int best = -1; float bd = 1e9f, bt = 0;
        for (size_t c = 0; c < out.caps.size(); ++c)
        {
            const V3 ab = B[c] - A[c]; const float l2 = Dot(ab, ab);
            const float tt = l2 > 1e-8f ? Dot(q - A[c], ab) / l2 : 0.0f; const float tc = tt < 0 ? 0 : (tt > 1 ? 1 : tt);
            const float d = Len(q - (A[c] + ab * tc));
            if (d < bd) { bd = d; best = (int)c; bt = tt; }
        }
        if (best >= 0 && bt > 0.1f && bt < 0.9f) dist[best].push_back(bd);
    }
    for (size_t c = 0; c < out.caps.size(); ++c)
    {
        if (dist[c].size() < 20) continue;
        std::sort(dist[c].begin(), dist[c].end());
        out.caps[c].r = dist[c][dist[c].size() / 2]; ++out.fitted;
    }
}

// the colliders this frame: posed bone positions (bone matrix x bind position), carried into the simulation space
inline void CapsAt(const Body& body, const VrM34* bones, int nb, const VrM34& toSim, std::vector<Capsule>& out)
{
    out.clear();
    for (size_t i = 0; i < body.caps.size(); ++i)
    {
        const CapSpec& s = body.caps[i];
        if (s.a >= nb || s.b >= nb || s.c >= nb || s.a >= (int)body.bind.size() || s.b >= (int)body.bind.size() || s.c >= (int)body.bind.size()) continue;
        const V3 pa = M34Pt(bones[s.a], body.bind[s.a]);
        V3 pb = M34Pt(bones[s.b], body.bind[s.b]);
        if (s.c >= 0) pb = pb + (M34Pt(bones[s.c], body.bind[s.c]) - pb) * s.t;
        Capsule cap; cap.a = M34Pt(toSim, pa); cap.b = M34Pt(toSim, pb); cap.r = s.r;
        if (Fin3(cap.a) && Fin3(cap.b)) out.push_back(cap);
    }
}

// ------------------------------------------------------------------ the simulation
struct Params
{
    ClothNetParams net;    // the sandbox's tuned Dustcoat by default
    float margin;          // vertices pushed out of the colliders by this much (sandbox Apply margin 0.04)
    float still;           // a vertex closer than this to its skinned place keeps its own rest data (VrWriteBack's 1e-3)
    float teleport;        // the model origin jumped further than this in one step: restart on the skinned shape (model units)
    float maxDt;           // a longer step (hitch, load) restarts on the skinned shape
    int   maxParticles;    // cap: the cell grows until the net fits (ClothNet::Build is quadratic in particles)
    int   maxActive;       // cap: loose vertices per submesh
    Params() : margin(0.04f), still(1e-3f), teleport(30.0f), maxDt(0.25f), maxParticles(2000), maxActive(40000) {}
};

struct Stats
{
    size_t active, moved, degenerate;
    float maxErr, maxOffset;
    Stats() : active(0), moved(0), degenerate(0), maxErr(0), maxOffset(0) {}
};

// rule counters (cumulative per Sim): every special case counts when it fires
struct Counters
{
    long frames, steps, paused, teleports, hitches, badInput, badOutput, degenerate, cellGrown;
    Counters() : frames(0), steps(0), paused(0), teleports(0), hitches(0), badInput(0), badOutput(0), degenerate(0), cellGrown(0) {}
};

class Sim
{
public:
    Sim() : m_ok(false), m_haveT(false), m_n(0), m_unweighted(0) {}

    // m: the submesh (rest data, 3 weights, weld; VertexRoute.h). loose: per vertex of m (0 rigid .. 1 free).
    // Returns the particle count (0 = nothing loose here), -1 = refused (why says it).
    int Build(const VrMesh& m, const std::vector<float>& loose, const Params& p, std::string& why)
    {
        m_ok = false; m_p = p; why.clear(); m_unweighted = 0; m_act.clear(); m_need.clear(); m_tris.clear(); m_touch.clear(); m_n = m.n;
        if (loose.size() != m.n || m.rest.size() != m.n * 3 || m.restN.size() != m.n * 3 || m.b.size() != m.n * 3 || m.w.size() != m.n * 3 || m.weld.size() != m.n)
        { why = "mesh data and looseness sizes don't match"; return -1; }
        if (m.n > 200000) { why = "submesh too big (cap 200000 vertices)"; return -1; }
        std::vector<float> lz(loose);
        for (size_t v = 0; v < m.n; ++v)
        {
            if (!(lz[v] == lz[v]) || lz[v] < 0) lz[v] = 0; else if (lz[v] > 1) lz[v] = 1;
            if (m.weld[v] < 0 || m.weld[v] >= (int)m.n) { why = "weld table out of range"; return -1; }
            // a vertex without bone weights has no blend to invert (Kenshi's GPU divides by a zero weight sum: it isn't
            // drawn where any rest position could put it): never cloth (Dustcoat has 1, the Mino 24; the sandbox borrows a
            // neighbour's weights, the game doesn't)
            bool weighted = false; for (int k = 0; k < 3; ++k) if (m.b[v * 3 + k] >= 0 && m.w[v * 3 + k] > 0.0f) weighted = true;
            if (!weighted) { if (lz[v] > 0.02f) ++m_unweighted; lz[v] = 0; }
            if (lz[v] > 0.02f) m_act.push_back((int)v);
        }
        if (m_act.empty()) return 0;
        if ((int)m_act.size() > m_p.maxActive) { why = "too many loose vertices (cap)"; return -1; }
        std::vector<V3> bindPos(m.n);
        for (size_t v = 0; v < m.n; ++v) bindPos[v] = V3(m.rest[v * 3], m.rest[v * 3 + 1], m.rest[v * 3 + 2]);
        for (size_t v = 0; v < m.n; ++v) if (!Fin3(bindPos[v])) { why = "rest positions not finite"; return -1; }
        // particle cap: count the cells the net would make (per cell, not per piece: an upper bound / piece count),
        // grow the cell until it fits
        if (!(m_p.net.cell > 0.01f && m_p.net.cell < 100.0f)) m_p.net.cell = 0.5f;
        for (int tries = 0; ; ++tries)
        {
            std::vector<long long> keys; keys.reserve(m_act.size());
            const float c = m_p.net.cell;
            for (size_t i = 0; i < m_act.size(); ++i)
            {
                const V3& q = bindPos[m_act[i]];
                const long long kx = (long long)floorf(q.x / c), ky = (long long)floorf(q.y / c), kz = (long long)floorf(q.z / c);
                keys.push_back((kx + 4096) * 67108864LL + (ky + 4096) * 8192LL + (kz + 4096));
            }
            std::sort(keys.begin(), keys.end());
            const int cells = (int)(std::unique(keys.begin(), keys.end()) - keys.begin());
            if (cells <= m_p.maxParticles) break;
            if (tries >= 12) { why = "cloth net over the particle cap even at a coarse cell"; return -1; }
            m_p.net.cell *= 1.25f; ++m_c.cellGrown;
        }
        const int parts = m_net.Build(bindPos, lz, m_p.net, &m.idx);
        // the triangles that can change normals: any vertex welded to a loose vertex; everything they touch is skinned
        std::vector<unsigned char> weldAct(m.n, 0), need(m.n, 0), touch(m.n, 0);
        for (size_t i = 0; i < m_act.size(); ++i) { weldAct[m.weld[m_act[i]]] = 1; need[m_act[i]] = 1; }
        for (size_t t = 0; t + 2 < m.idx.size(); t += 3)
        {
            const unsigned int a = m.idx[t], b = m.idx[t + 1], c = m.idx[t + 2];
            if (a >= m.n || b >= m.n || c >= m.n) continue;
            if (!(weldAct[m.weld[a]] | weldAct[m.weld[b]] | weldAct[m.weld[c]])) continue;
            m_tris.push_back(a); m_tris.push_back(b); m_tris.push_back(c);
            need[a] = need[b] = need[c] = 1;
            touch[m.weld[a]] = touch[m.weld[b]] = touch[m.weld[c]] = 1;
        }
        for (size_t v = 0; v < m.n; ++v) { if (need[v]) m_need.push_back((int)v); if (touch[v]) m_touch.push_back((int)v); }
        m_skinM.assign(m.n, V3(0, 0, 0)); m_skinS.assign(m.n, V3(0, 0, 0)); m_tgtM.assign(m.n, V3(0, 0, 0)); m_out.clear();
        m_tn.assign(m.n * 3, 0.0f); m_mv.assign(m.n, 0);
        m_haveT = false; m_ok = true;
        return parts;
    }

    // One frame. bones: the garment's skin matrices (model space, Kenshi's +0x278 array); toSim: model -> simulation
    // space (rigid); wind: acceleration in the simulation space (model units / s^2); groundY: in the simulation space.
    // outRest / outRestN: xyz per vertex, initialised to the rest data on first use; only Active() entries change.
    // Returns 1 = a new shape is in outRest / outRestN, 0 = nothing new (keep the last write), -1 = unusable (bones).
    int Frame(const VrMesh& m, float dt, const VrM34* bones, int nb, const VrM34& toSim, const Body& body, const V3& wind, float groundY,
              std::vector<float>& outRest, std::vector<float>& outRestN, Stats& st)
    {
        st = Stats();
        if (!m_ok || m.n != m_n) return -1;
        if (!bones || nb <= 0 || m.maxBone >= nb) return -1;
        ++m_c.frames;
        if (outRest.size() != m.n * 3 || outRestN.size() != m.n * 3) { outRest = m.rest; outRestN = m.restN; }
        st.active = m_act.size();
        if (!(dt > 0)) { ++m_c.paused; return 0; }   // paused game: the body doesn't move either
        VrM34 inv;
        if (!Invert(toSim, inv) || !Fin3(wind) || !(groundY == groundY)) { ++m_c.badInput; m_net.Reset(); return 0; }
        const V3 t(toSim.m[0][3], toSim.m[1][3], toSim.m[2][3]);
        if (m_haveT && !(Len(t - m_lastT) <= m_p.teleport)) { ++m_c.teleports; m_net.Reset(); }   // teleport / floating-origin shift
        if (dt > m_p.maxDt) { ++m_c.hitches; m_net.Reset(); dt = 1.0f / 60.0f; }
        m_lastT = t; m_haveT = true;
        // 1. skin (Kenshi's 3 weights) everything that can move or shade differently
        for (size_t i = 0; i < m_need.size(); ++i)
        {
            const int v = m_need[i];
            VrM34 a; float o[3];
            if (VrBlend(m, v, bones, nb, a)) VrApply(a, &m.rest[v * 3], o);
            else { o[0] = m.rest[v * 3]; o[1] = m.rest[v * 3 + 1]; o[2] = m.rest[v * 3 + 2]; }
            m_skinM[v] = V3(o[0], o[1], o[2]);
            if (!Fin3(m_skinM[v])) { ++m_c.badInput; m_net.Reset(); return 0; }
        }
        for (size_t i = 0; i < m_act.size(); ++i) m_skinS[m_act[i]] = M34Pt(toSim, m_skinM[m_act[i]]);
        // 2. cloth
        CapsAt(body, bones, nb, toSim, m_caps);
        m_net.Step(dt, m_skinS, m_caps, groundY, wind);
        m_net.Apply(m_skinS, m_out, m_caps, m_p.margin);
        ++m_c.steps;
        st.maxOffset = m_net.MaxOffset();
        // 3. back to model space; which vertices moved
        for (size_t i = 0; i < m_need.size(); ++i) { const int v = m_need[i]; m_tgtM[v] = m_skinM[v]; m_mv[v] = 0; }
        for (size_t i = 0; i < m_act.size(); ++i)
        {
            const int v = m_act[i];
            V3 q = M34Pt(inv, m_out[v]);
            if (!Fin3(q)) { q = m_skinM[v]; ++m_c.badOutput; }
            m_tgtM[v] = q;
            const V3 d = q - m_skinM[v];
            if (d.x * d.x + d.y * d.y + d.z * d.z > m_p.still * m_p.still) { m_mv[v] = 1; ++st.moved; }
        }
        // 4. write-back (VrWriteBack, restricted): welded normals of the wanted shape where something moved
        for (size_t i = 0; i < m_touch.size(); ++i) { const int w = m_touch[i]; m_tn[w * 3] = m_tn[w * 3 + 1] = m_tn[w * 3 + 2] = 0.0f; }
        for (size_t k = 0; k + 2 < m_tris.size(); k += 3)
        {
            const unsigned int a = m_tris[k], b = m_tris[k + 1], c = m_tris[k + 2];
            if (!(m_mv[a] | m_mv[b] | m_mv[c])) continue;
            const V3 &A = m_tgtM[a], &B = m_tgtM[b], &C = m_tgtM[c];
            const float ux = B.x - A.x, uy = B.y - A.y, uz = B.z - A.z, vx = C.x - A.x, vy = C.y - A.y, vz = C.z - A.z;
            const float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
            const int wa = m.weld[a], wb = m.weld[b], wc = m.weld[c];
            m_tn[wa * 3] += nx; m_tn[wa * 3 + 1] += ny; m_tn[wa * 3 + 2] += nz;
            m_tn[wb * 3] += nx; m_tn[wb * 3 + 1] += ny; m_tn[wb * 3 + 2] += nz;
            m_tn[wc * 3] += nx; m_tn[wc * 3 + 1] += ny; m_tn[wc * 3 + 2] += nz;
        }
        for (size_t i = 0; i < m_act.size(); ++i)
        {
            const int v = m_act[i];
            float* P = &outRest[v * 3]; float* N = &outRestN[v * 3];
            P[0] = m.rest[v * 3]; P[1] = m.rest[v * 3 + 1]; P[2] = m.rest[v * 3 + 2];
            N[0] = m.restN[v * 3]; N[1] = m.restN[v * 3 + 1]; N[2] = m.restN[v * 3 + 2];
            if (!m_mv[v]) continue;
            VrM34 a;
            if (!VrBlend(m, v, bones, nb, a)) continue;
            const V3& T = m_tgtM[v];
            const float y[3] = { T.x - a.m[0][3], T.y - a.m[1][3], T.z - a.m[2][3] };
            float x[3];
            if (!VrSolve(a, y, x)) { ++st.degenerate; continue; }
            P[0] = x[0]; P[1] = x[1]; P[2] = x[2];
            float back[3]; VrApply(a, x, back);
            const float e = sqrtf((back[0] - T.x) * (back[0] - T.x) + (back[1] - T.y) * (back[1] - T.y) + (back[2] - T.z) * (back[2] - T.z));
            if (e > st.maxErr) st.maxErr = e;
            const float* n = &m_tn[m.weld[v] * 3];
            const float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (l > 1e-12f)
            {
                const float want[3] = { n[0] / l, n[1] / l, n[2] / l };
                float rn[3];
                if (VrSolve(a, want, rn)) { const float rl = sqrtf(rn[0] * rn[0] + rn[1] * rn[1] + rn[2] * rn[2]); if (rl > 1e-12f) { N[0] = rn[0] / rl; N[1] = rn[1] / rl; N[2] = rn[2] / rl; } }
            }
        }
        m_c.degenerate += (long)st.degenerate;
        return 1;
    }

    void Reset() { m_net.Reset(); m_haveT = false; }
    bool Ok() const { return m_ok; }
    const std::vector<int>& Active() const { return m_act; }
    const std::vector<V3>& TargetModel() const { return m_tgtM; }   // last frame's wanted shape (model space), Active() + neighbours
    const std::vector<V3>& SkinnedModel() const { return m_skinM; }
    const ClothNet& Net() const { return m_net; }
    const Counters& Count() const { return m_c; }
    const Params& Used() const { return m_p; }       // after the particle cap (cell may have grown)
    size_t Skinned() const { return m_need.size(); }
    size_t Triangles() const { return m_tris.size() / 3; }
    int Unweighted() const { return m_unweighted; }   // loose vertices left out: no bone weights

private:
    Params m_p; Counters m_c; bool m_ok, m_haveT; size_t m_n; int m_unweighted; V3 m_lastT;
    ClothNet m_net;
    std::vector<int> m_act, m_need, m_touch;
    std::vector<unsigned int> m_tris;
    std::vector<V3> m_skinM, m_skinS, m_tgtM, m_out;
    std::vector<float> m_tn;
    std::vector<unsigned char> m_mv;
    std::vector<Capsule> m_caps;
};

// ------------------------------------------------------------------ helpers shared by the plugin and the sandbox
// A submesh of a parsed .mesh file (MeshFile.h) -> VrMesh: rest data from the file, Kenshi's 3 weights, the seam weld.
template <class SubData> inline void MeshFromSub(const SubData& s, VrMesh& m)
{
    m = VrMesh();
    m.n = s.vertexCount;
    m.rest.assign(s.positions.begin(), s.positions.end()); m.rest.resize(m.n * 3, 0.0f);
    if (s.normals.size() >= m.n * 3) m.restN.assign(s.normals.begin(), s.normals.begin() + m.n * 3); else m.restN.assign(m.n * 3, 0.0f);
    m.idx = s.indices;
    std::vector<unsigned int> vv; std::vector<int> bb; std::vector<float> ww;
    for (size_t k = 0; k < s.weights.size(); ++k) { vv.push_back(s.weights[k].vertex); bb.push_back(s.weights[k].bone); ww.push_back(s.weights[k].weight); }
    VrSetWeights(m, vv, bb, ww);
    VrBuildWeld(m);
}

// Looseness of every submesh of a garment (the whole garment decides the rules: pieces, rigid item, legwear...).
// Bone indices past the skeleton are dropped (like the sandbox's skin). perSub[s] = submesh s's looseness.
template <class MeshData> inline void LoosenGarment(const MeshData& md, const Skeleton& sk, const std::vector<V3>& body, const autorig::LooseParams& lp,
                                                    std::vector<std::vector<float> >& perSub, autorig::LooseResult& R)
{
    autorig::Garment gm; autorig::GarmentFrom(md, gm);
    for (size_t v = 0; v < gm.N(); ++v)
    {
        float s = 0;
        for (int k = 0; k < autorig::IN_W; ++k)
        {
            int& b = gm.bone[v * autorig::IN_W + k]; float& w = gm.weight[v * autorig::IN_W + k];
            if (b >= (int)sk.name.size()) { b = -1; w = 0; }
            if (b >= 0) s += w;
        }
        if (s > 0) for (int k = 0; k < autorig::IN_W; ++k) gm.weight[v * autorig::IN_W + k] /= s;
    }
    autorig::Loosen(gm, sk, body, lp, R);
    perSub.assign(md.subs.size(), std::vector<float>());
    size_t at = 0;
    for (size_t s = 0; s < md.subs.size(); ++s)
    {
        const size_t nv = md.subs[s].vertexCount;
        if (at + nv <= R.loose.size()) perSub[s].assign(R.loose.begin() + at, R.loose.begin() + at + nv);
        else perSub[s].assign(nv, 0.0f);
        at += nv;
    }
}

}} // namespace leaf::vcloth
