// ClothNet.h - LEAF auto-cloth step 5: a particle net over the loose part of a skinned garment.
// Header-only, no Kenshi or Ogre dependencies (uses ChainSim.h's V3/Capsule). Author: PZA. Licence: GPLv3 or later.
//
// Idea: keep the game's skinning for the whole garment and add cloth motion ON TOP of it, only where the garment
// is loose. Particles are sampled from the loose vertices (bind pose). Each frame every particle gets a "target":
// where skinning puts it. The particles are simulated (Verlet, gravity, drag, distance constraints between
// neighbours, collision with body capsules and the ground) and pulled toward their target, strongly where the
// cloth is attached and weakly at the free hem. Each loose vertex then moves by the weighted offset
// (simulated - target) of its nearest particles, scaled by its looseness. Rigid parts never move.
#pragma once
#include <vector>
#include <math.h>
#include <algorithm>
#include <utility>
#include "ChainSim.h"

namespace leaf
{
    struct ClothNetParams
    {
        float cell;          // particle spacing (model units, ~10 per metre)
        float gravity;       // units/s^2
        float drag;          // fraction of relative velocity lost per 1/60 s
        float shape;         // 0..1: pull of free particles toward their skinned target per 1/60 s
        float pin;           // 0..1: pull of attached particles (looseness 0) per 1/60 s
        float radius;        // particle collision radius
        int   iterations;    // constraint iterations per substep
        float maxStep;       // max seconds per substep
        float slack;         // >1 lets edges stretch a little before the constraint bites
        float maxSwing;      // cells: furthest a fully loose particle may drift from its skinned spot (0 = no limit)
        // defaults = the user-tuned Dustcoat (sandbox, jogging, 2026-10-30): hold 1%, spacing 0.5, stretch 15%,
        // damping 30% (x0.3 = 0.09), weight 90%
        ClothNetParams() : cell(0.5f), gravity(88.3f), drag(0.09f), shape(0.01f), pin(1.0f), radius(0.18f),
                           iterations(6), maxStep(1.0f / 120.0f), slack(1.15f), maxSwing(0.0f) {}
    };

    class ClothNet
    {
    public:
        // Mesh pieces: vertices joined by triangles, plus vertices at the same position (UV / normal seams).
        // piece[v] = a representative vertex index of v's piece. Without tris, everything is one piece (0).
        static void Pieces(const std::vector<V3>& bindPos, const std::vector<unsigned int>* tris, std::vector<int>& piece)
        {
            piece.assign(bindPos.size(), 0);
            if (tris && !tris->empty())
            {
                std::vector<int> up(bindPos.size());
                for (size_t v = 0; v < up.size(); ++v) up[v] = (int)v;
                struct UF { static int Find(std::vector<int>& u, int x) { while (u[x] != x) { u[x] = u[u[x]]; x = u[x]; } return x; } };
                const std::vector<unsigned int>& tr = *tris;
                for (size_t i = 0; i + 2 < tr.size(); i += 3)
                {
                    const unsigned int a = tr[i], b = tr[i + 1], cc = tr[i + 2];
                    if (a >= up.size() || b >= up.size() || cc >= up.size()) continue;
                    up[UF::Find(up, (int)b)] = UF::Find(up, (int)a);
                    up[UF::Find(up, (int)cc)] = UF::Find(up, (int)a);
                }
                // vertices at the same position (UV / normal seams) belong to the same piece
                std::vector<std::pair<long long, int> > keyed(bindPos.size());
                for (size_t v = 0; v < bindPos.size(); ++v)
                {
                    const V3& q = bindPos[v];
                    const long long kx = (long long)floorf(q.x * 1000.0f), ky = (long long)floorf(q.y * 1000.0f), kz = (long long)floorf(q.z * 1000.0f);
                    keyed[v] = std::make_pair(kx * 73856093LL ^ ky * 19349663LL ^ kz * 83492791LL, (int)v);
                }
                std::sort(keyed.begin(), keyed.end());
                for (size_t i = 1; i < keyed.size(); ++i)
                    if (keyed[i].first == keyed[i - 1].first && Len(bindPos[keyed[i].second] - bindPos[keyed[i - 1].second]) < 1e-3f)
                        up[UF::Find(up, keyed[i].second)] = UF::Find(up, keyed[i - 1].second);
                for (size_t v = 0; v < piece.size(); ++v) piece[v] = UF::Find(up, (int)v);
            }
        }

        // Build from the garment's bind-pose vertices and a per-vertex looseness (0 = rigid, 1 = free).
        // Returns the number of particles (0 = nothing loose).
        // tris (optional): the garment's triangle list. With it, the net only links particles on the same mesh
        // piece (connected triangles; split UV seams count as joined), so separate strips (the Straw Cape Mino) and
        // panels swing on their own instead of being stretched into spikes (sandbox 2026-10-30).
        int Build(const std::vector<V3>& bindPos, const std::vector<float>& loose, const ClothNetParams& p,
                  const std::vector<unsigned int>* tris = 0)
        {
            m_p = p;
            m_parts.clear(); m_edges.clear(); m_vtx.clear();
            const float c = p.cell;
            std::vector<int> piece; Pieces(bindPos, tris, piece);
            // 1. particles: one per occupied cell of loose vertices (average position, its most central vertex)
            struct Cell { long long key; int piece; V3 sum; int n; int rep; float repD; float looseSum; };
            std::vector<Cell> cells;
            for (size_t v = 0; v < bindPos.size(); ++v)
            {
                if (loose[v] <= 0.02f) continue;
                const V3& q = bindPos[v];
                const long long kx = (long long)floorf(q.x / c), ky = (long long)floorf(q.y / c), kz = (long long)floorf(q.z / c);
                const long long key = (kx + 4096) * 67108864LL + (ky + 4096) * 8192LL + (kz + 4096);
                size_t i = 0; for (; i < cells.size(); ++i) if (cells[i].key == key && cells[i].piece == piece[v]) break;
                if (i == cells.size()) { Cell nc; nc.key = key; nc.piece = piece[v]; nc.sum = V3(0, 0, 0); nc.n = 0; nc.rep = (int)v; nc.repD = 1e9f; nc.looseSum = 0; cells.push_back(nc); }
                cells[i].sum = cells[i].sum + q; cells[i].n++; cells[i].looseSum += loose[v];
            }
            for (size_t i = 0; i < cells.size(); ++i)
            {
                const V3 mid = cells[i].sum * (1.0f / cells[i].n);
                // representative vertex: closest loose vertex to the cell centre (its skinning drives the target)
                for (size_t v = 0; v < bindPos.size(); ++v)
                {
                    if (loose[v] <= 0.02f || piece[v] != cells[i].piece) continue;
                    const float d = Len(bindPos[v] - mid);
                    if (d < cells[i].repD && d < c * 1.5f) { cells[i].repD = d; cells[i].rep = (int)v; }
                }
                Part pt; pt.bind = mid; pt.rep = cells[i].rep; pt.loose = cells[i].looseSum / cells[i].n; pt.piece = cells[i].piece;
                pt.pos = pt.prev = pt.target = mid; pt.repBind = bindPos[pt.rep];
                m_parts.push_back(pt);
            }
            // 2. edges between neighbouring particles
            for (size_t a = 0; a < m_parts.size(); ++a)
                for (size_t b = a + 1; b < m_parts.size(); ++b)
                {
                    if (m_parts[a].piece != m_parts[b].piece) continue;
                    const float d = Len(m_parts[a].bind - m_parts[b].bind);
                    if (d < c * 1.75f) { Edge e; e.a = (int)a; e.b = (int)b; e.rest = d; m_edges.push_back(e); }
                }
            // 2b. tethers (long-range attachments): neighbour constraints alone let long capes stretch to ~3x
            //     (sandbox batch 2026-10-30). Each free particle is tied to its nearest attached particle.
            m_tethers.clear();
            for (size_t i = 0; i < m_parts.size(); ++i)
            {
                if (m_parts[i].loose < 0.35f) continue;
                int best = -1; float bd = 1e9f;
                for (size_t j = 0; j < m_parts.size(); ++j)
                {
                    if (m_parts[j].loose >= 0.35f || m_parts[j].piece != m_parts[i].piece) continue;
                    const float d = Len(m_parts[j].bind - m_parts[i].bind);
                    if (d < bd) { bd = d; best = (int)j; }
                }
                Tether th; th.p = (int)i; th.a = best; th.rest = best >= 0 ? bd : 0.0f;
                m_tethers.push_back(th);
            }
            // 3. each loose vertex follows up to 3 nearest particles
            m_vtx.resize(bindPos.size());
            for (size_t v = 0; v < bindPos.size(); ++v)
            {
                VBind& vb = m_vtx[v]; vb.loose = loose[v]; vb.n = 0;
                if (loose[v] <= 0.02f) continue;
                int best[3] = { -1, -1, -1 }; float bd[3] = { 1e9f, 1e9f, 1e9f };
                for (size_t i = 0; i < m_parts.size(); ++i)
                {
                    if (m_parts[i].piece != piece[v]) continue;
                    const float d = Len(m_parts[i].bind - bindPos[v]);
                    for (int k = 0; k < 3; ++k) if (d < bd[k]) { for (int j = 2; j > k; --j) { bd[j] = bd[j - 1]; best[j] = best[j - 1]; } bd[k] = d; best[k] = (int)i; break; }
                }
                float ws = 0;
                for (int k = 0; k < 3; ++k) if (best[k] >= 0 && bd[k] < c * 2.5f) { vb.p[vb.n] = best[k]; vb.w[vb.n] = 1.0f / (bd[k] + 0.05f); ws += vb.w[vb.n]; ++vb.n; }
                for (int k = 0; k < vb.n; ++k) vb.w[k] /= ws;
            }
            m_valid = false;
            m_lastTarget.clear();   // fuzz N2: a rebuild with the same particle count used to start from the old targets
            return (int)m_parts.size();
        }

        // Targets: the skinned position of every garment vertex this frame (same space as the colliders).
        // skinnedPos is indexed like the bind positions given to Build.
        void Step(float dt, const std::vector<V3>& skinnedPos, const std::vector<Capsule>& caps, float groundY, const V3& wind)
        {
            if (m_parts.empty()) return;
            // NaN guards (fuzz N1, 2026-11-01): a non-finite input frame is skipped; a non-finite particle resets the
            // net onto its targets at the next good frame. Counted in nanSkips / nanResets.
            if (!FiniteV(wind) || !(groundY == groundY)) { ++nanSkips; return; }
            for (size_t i = 0; i < m_parts.size(); ++i) if (!FiniteV(skinnedPos[m_parts[i].rep])) { ++nanSkips; return; }
            for (size_t i = 0; i < m_parts.size(); ++i) m_parts[i].target = skinnedPos[m_parts[i].rep] + (m_parts[i].bind - m_parts[i].repBind);
            const bool badDt = !(dt > 0) || !(dt < 1e30f);
            if (!m_valid || badDt)
            {
                for (size_t i = 0; i < m_parts.size(); ++i) m_parts[i].pos = m_parts[i].prev = m_parts[i].target;
                m_valid = true; m_lastTarget.clear();
                if (badDt) return;
            }
            if (dt > 0.5f) dt = 0.5f;
            // fuzz sweep 2026-11-07 (seeds 425691, 426261): a maxStep of 1e-9 (or 0 / negative) diverged; outside 1/480..0.1 s
            // the default 1/120 s is used
            const float maxStep = (m_p.maxStep >= 1.0f / 480.0f && m_p.maxStep <= 0.1f) ? m_p.maxStep : 1.0f / 120.0f;
            int sub = (int)ceilf(dt / maxStep); if (sub < 1) sub = 1; if (sub > 64) sub = 64;
            const float h = dt / sub;
            // where the targets were at the start of this frame, to move them smoothly through the substeps
            if (m_lastTarget.size() != m_parts.size()) { m_lastTarget.resize(m_parts.size()); for (size_t i = 0; i < m_parts.size(); ++i) m_lastTarget[i] = m_parts[i].target; }
            const float keep = powf(1.0f - clampf(m_p.drag, 0.0f, 0.95f), h * 60.0f);
            const float grav = (m_p.gravity == m_p.gravity && fabsf(m_p.gravity) < 1e6f) ? m_p.gravity : 88.3f;
            // fuzz sweep 2026-11-07 (seeds 424295, 426261, 20263382): iterations <= 0 skipped the whole constraint loop, and
            // with it the ground, the colliders, the swing cap and the tethers: under strong gravity the net fell for ever.
            // At least one pass always runs; more than 32 is capped (cost guard).
            const int iters = m_p.iterations < 1 ? 1 : (m_p.iterations > 32 ? 32 : m_p.iterations);
            for (int s = 1; s <= sub; ++s)
            {
                const float t = (float)s / sub;
                for (size_t i = 0; i < m_parts.size(); ++i)
                {
                    Part& pt = m_parts[i];
                    const V3 tgt = m_lastTarget[i] + (pt.target - m_lastTarget[i]) * t;
                    const V3 tgtPrev = m_lastTarget[i] + (pt.target - m_lastTarget[i]) * ((float)(s - 1) / sub);
                    // velocity relative to the moving target is damped (walking itself costs nothing)
                    const V3 tgtVel = tgt - tgtPrev;
                    V3 vel = tgtVel + ((pt.pos - pt.prev) - tgtVel) * keep;
                    pt.prev = pt.pos;
                    pt.pos = pt.pos + vel + (V3(0, -grav, 0) + wind * pt.loose) * (h * h);
                    // pull toward the skinned target: strong where attached, weak where free
                    const float pull = m_p.pin * (1.0f - pt.loose) + m_p.shape * pt.loose;
                    const float k = 1.0f - powf(1.0f - clampf(pull, 0.0f, 1.0f), h * 60.0f);
                    pt.pos = pt.pos + (tgt - pt.pos) * k;
                }
                for (int it = 0; it < iters; ++it)
                {
                    for (size_t e = 0; e < m_edges.size(); ++e)
                    {
                        Part& a = m_parts[m_edges[e].a]; Part& b = m_parts[m_edges[e].b];
                        const V3 d = b.pos - a.pos; const float len = Len(d);
                        const float maxLen = m_edges[e].rest * m_p.slack;
                        if (len <= maxLen || len < 1e-6f) continue;   // cloth: resists stretch, folds freely
                        // the more attached end moves less
                        const float ia = a.loose / (a.loose + b.loose + 1e-4f), ib = 1.0f - ia;
                        const V3 corr = d * ((len - maxLen) / len);
                        a.pos = a.pos + corr * ia;
                        b.pos = b.pos - corr * ib;
                    }
                    for (size_t k = 0; k < m_tethers.size(); ++k)
                    {
                        const Tether& th = m_tethers[k];
                        Part& pt = m_parts[th.p];
                        // anchor: the attached particle, or (no attached particle at all) the particle's own target
                        const V3 anc = th.a >= 0 ? m_parts[th.a].pos : pt.target;
                        const float maxLen = th.a >= 0 ? th.rest * m_p.slack + m_p.cell * 0.5f : m_p.cell * 2.0f;
                        const V3 d = pt.pos - anc; const float len = Len(d);
                        if (len > maxLen && len > 1e-6f) pt.pos = anc + d * (maxLen / len);
                    }
                    for (size_t i = 0; i < m_parts.size(); ++i)
                    {
                        Part& pt = m_parts[i];
                        // swing cap: a loose particle never drifts more than maxSwing cells from its skinned spot.
                        // Vertices follow particle offsets by translation, so big offsets read as spikes (Mino at a run).
                        const float lim = m_p.cell * m_p.maxSwing * (0.25f + 0.75f * pt.loose);
                        const V3 off = pt.pos - tgtNow(i, s, sub); const float ol = Len(off);
                        if (m_p.maxSwing > 0 && ol > lim && ol > 1e-6f) pt.pos = tgtNow(i, s, sub) + off * (lim / ol);
                        for (size_t c = 0; c < caps.size(); ++c) PushOut(pt.pos, caps[c], m_p.radius);
                        if (pt.pos.y < groundY + m_p.radius) pt.pos.y = groundY + m_p.radius;
                    }
                }
            }
            for (size_t i = 0; i < m_parts.size(); ++i) m_lastTarget[i] = m_parts[i].target;
            for (size_t i = 0; i < m_parts.size(); ++i)
                if (!FiniteV(m_parts[i].pos) || !FiniteV(m_parts[i].prev)) { ++nanResets; m_valid = false; m_lastTarget.clear(); break; }
        }
        long nanSkips, nanResets;   // rule counters
        static bool FiniteV(const V3& v) { return v.x == v.x && v.y == v.y && v.z == v.z && fabsf(v.x) < 1e9f && fabsf(v.y) < 1e9f && fabsf(v.z) < 1e9f; }

        // Moves each loose vertex by its particles' offsets. skinned is read, out is written (same size).
        void Apply(const std::vector<V3>& skinned, std::vector<V3>& out) const
        {
            out = skinned;
            if (m_parts.empty() || m_vtx.size() != skinned.size()) return;
            for (size_t v = 0; v < skinned.size(); ++v)
            {
                const VBind& vb = m_vtx[v];
                if (vb.n == 0) continue;
                V3 off(0, 0, 0);
                for (int k = 0; k < vb.n; ++k) { const Part& pt = m_parts[vb.p[k]]; off = off + (pt.pos - pt.target) * vb.w[k]; }
                out[v] = skinned[v] + off * vb.loose;
            }
        }

        // Apply, then push every moved vertex out of the colliders (margin in model units). The particles collide,
        // but vertices between particles could still sink into a limb (hip strips into the thigh, sandbox 2026-10-30).
        void Apply(const std::vector<V3>& skinned, std::vector<V3>& out, const std::vector<Capsule>& caps, float margin) const
        {
            Apply(skinned, out);
            if (m_parts.empty() || m_vtx.size() != skinned.size()) return;
            for (size_t v = 0; v < out.size(); ++v)
            {
                if (m_vtx[v].n == 0) continue;
                for (size_t c = 0; c < caps.size(); ++c) PushOut(out[v], caps[c], margin);
            }
        }

        V3 tgtNow(size_t i, int s, int sub) const { return m_lastTarget[i] + (m_parts[i].target - m_lastTarget[i]) * ((float)s / sub); }
        void Reset() { m_valid = false; m_lastTarget.clear(); }
        void SetParams(const ClothNetParams& p) { const float cell = m_p.cell; m_p = p; m_p.cell = cell; }
        int  Particles() const { return (int)m_parts.size(); }
        int  Edges() const { return (int)m_edges.size(); }
        int  Tethers() const { return (int)m_tethers.size(); }
        const V3& ParticlePos(int i) const { return m_parts[i].pos; }
        float ParticleLoose(int i) const { return m_parts[i].loose; }
        float MaxOffset() const { float m = 0; for (size_t i = 0; i < m_parts.size(); ++i) { const float d = Len(m_parts[i].pos - m_parts[i].target); if (d > m) m = d; } return m; }
        // longest edge / rest length (1 = unstretched)
        float MaxStretch() const { float m = 1; for (size_t e = 0; e < m_edges.size(); ++e) { const float r = m_edges[e].rest; if (r > 1e-6f) { const float s = Len(m_parts[m_edges[e].b].pos - m_parts[m_edges[e].a].pos) / r; if (s > m) m = s; } } return m; }
        bool  Finite() const { for (size_t i = 0; i < m_parts.size(); ++i) { const V3& q = m_parts[i].pos; if (!(q.x == q.x && q.y == q.y && q.z == q.z) || fabsf(q.x) > 1e6f) return false; } return true; }

    private:
        struct Part { V3 bind, repBind, pos, prev, target; int rep; float loose; int piece; };
        struct Edge { int a, b; float rest; };
        struct VBind { int p[3]; float w[3]; int n; float loose; };
        struct Tether { int p, a; float rest; };
        static float clampf(float x, float lo, float hi) { return !(x >= lo) ? lo : (x > hi ? hi : x); }   // NaN -> lo (fuzz N1)
        static void PushOut(V3& q, const Capsule& c, float r)
        {
            if (!(c.r > 0 && c.r < 1e4f) || !FiniteV(c.a) || !FiniteV(c.b)) return;   // fuzz N3: absurd capsules are ignored
            const V3 ab = c.b - c.a; const float l2 = Dot(ab, ab);
            float t = l2 > 1e-8f ? Dot(q - c.a, ab) / l2 : 0.0f; t = clampf(t, 0.0f, 1.0f);
            const V3 p = c.a + ab * t; const V3 d = q - p; const float dl = Len(d); const float rr = c.r + r;
            if (dl < rr && dl > 1e-6f) q = p + d * (rr / dl);
        }
        ClothNetParams m_p;
        std::vector<Part> m_parts;
        std::vector<Edge> m_edges;
        std::vector<VBind> m_vtx;
        std::vector<Tether> m_tethers;
        std::vector<V3> m_lastTarget;
        bool m_valid;
    public:
        ClothNet() : nanSkips(0), nanResets(0), m_valid(false) {}
    };
}
