// Streamer.h - a cloth streamer (strip, tassel, ribbon) for rigged-cape chains (2026-11-06). Author: PZA. GPLv3 or later.
//
// Why not ChainSim: ChainSim is the beads' rope (one spacing for every link, drag relative to the anchor, no bend limit).
// Poncho v2's sleeve strips on ChainSim read as spikes / shards in the user's review of poncho_run.gif (2026-11-06):
// straight sticks flung out sideways at a run. A strip of cloth is different: its tip carries more cloth than its root,
// it is slowed by the AIR (it trails behind a moving arm instead of whipping round with it), it cannot fold sharply,
// and it never stretches. So, per streamer:
//   - per-link rest lengths (from the bind pose), hard cap: no link longer than rest x (1 + maxStretch) (default +5 %);
//   - mass taper: particle mass grows linearly from 1 at link 01 to tipMass at the tip; heavier particles move less in
//     the length constraints and feel the air less (drag force / mass);
//   - air drag: acceleration -airDrag x (velocity - wind velocity) / mass (per second), plus a light internal damping of
//     the motion relative to the anchor (damp, per 1/60 s, as ChainSim's drag);
//   - gravity share (gravityScale x the world gravity);
//   - bend limit: the angle between two consecutive links is at most maxBend degrees; link 01 -> 02 against a root
//     direction the caller gives (where the strip would hang riding its anchor), at most rootBend degrees;
//   - capsule colliders (the body hull: arms, torso, thighs) and the ground.
// Guards: dt clamped, substeps capped, anchor jump / non-finite state = snap to rest (hanging from the anchor along the
// root direction), bad inputs refused and counted. Every rule counts when it fires (Counters).
// Pure C++03 (VS2010), no Kenshi / Ogre. Tests: tests\test_caperig.cpp (streamer section), tests\fuzz\fuzz_streamer.cpp.
#pragma once
#include "ChainSim.h"   // leaf::V3, Capsule

namespace leaf
{
    struct StreamerParams
    {
        float gravity;        // world units / s^2 (positive = down), before gravityScale
        float gravityScale;   // 0..3
        float damp;           // 0..0.95 of the motion relative to the anchor removed per 1/60 s
        float airDrag;        // 0..20 per second: pull of the velocity toward the wind's
        float tipMass;        // 1..10: the tip's mass relative to link 01's
        float maxBend;        // degrees between consecutive links (5..180; 180 = off)
        float rootBend;       // degrees between link 01 -> 02 and the root direction (5..180; 180 = off)
        float maxStretch;     // 0..0.5: links may be at most this much longer than their rest length
        float particleRadius; // for collisions
        int   iterations;     // constraint iterations per substep (1..32)
        float maxStep;        // max simulated seconds per substep
        float resetDistance;  // anchor jump that snaps the streamer to rest
        float hold;           // 0..1 per 1/60 s: pull toward the targets (SetTargets; the shape riding the anchor), 0 = off (2026-11-06,
                              // poncho v4's hood: a strand that lies on the cape should lag and bounce a little, not fly)
        float hangBias;       // 0..1: the root direction leans this share toward straight down (0 = riding the anchor only; 2026-11-06:
                              // riding a raised forearm, the root limit held the strips up along the arm, pointing past the hand)
        StreamerParams() : gravity(98.1f), gravityScale(1.3f), damp(0.08f), airDrag(1.0f), tipMass(5.0f), maxBend(20.0f), rootBend(50.0f),
                           maxStretch(0.05f), particleRadius(0.2f), iterations(6), maxStep(1.0f / 120.0f), resetDistance(30.0f), hangBias(0.5f), hold(0.0f) {}
    };
    struct StreamerCounters
    {
        long substeps, snaps, nanResets, badInputs, stretchClamps, bendClamps, rootClamps, capPushes, groundHits, holdSteps;
        long fullScans;   // collision tests that left the substep's near box and fell back to every capsule (exact either way)
        StreamerCounters() : fullScans(0), substeps(0), snaps(0), nanResets(0), badInputs(0), stretchClamps(0), bendClamps(0), rootClamps(0), capPushes(0), groundHits(0), holdSteps(0) {}
    };

    class Streamer
    {
    public:
        enum { MAX_PARTICLES = 32, MAX_CAPSULES = 128 };   // 128: the body hull + thin capsules along the cape's grid rows and columns (hood on the back grid)
        Streamer() : m_n(0), m_valid(false), m_pinSet(false), m_root(0, -1, 0), m_wind(0, 0, 0), m_numCaps(0), m_numNear(0), m_nearOn(false), m_hasGround(false), m_groundY(0), m_tgtOn(false) {}

        // rest: n positions (particle 0 = link 01, the pin) in any frame; only the link lengths are kept. Refused (Count()
        // == 0, counted) if n is outside 2..MAX_PARTICLES, a value is not finite, or a link is shorter than 1e-4.
        void Init(const StreamerParams& p, const V3* rest, int n)
        {
            m_n = 0; m_valid = false;
            if (!rest || n < 2 || n > MAX_PARTICLES) { ++c.badInputs; return; }
            for (int i = 0; i < n; ++i) if (!Fin(rest[i])) { ++c.badInputs; return; }
            for (int i = 1; i < n; ++i) { m_len[i] = Len(rest[i] - rest[i - 1]); if (!(m_len[i] > 1e-4f) || !(m_len[i] < 1e5f)) { ++c.badInputs; return; } }
            m_n = n; SetParams(p);
        }
        // live tuning; every value clamped (NaN = the default)
        void SetParams(const StreamerParams& p)
        {
            const StreamerParams d;
            m_p = p;
            m_p.gravity = Fin1(p.gravity) && fabsf(p.gravity) < 1e5f ? p.gravity : d.gravity;
            m_p.gravityScale = Clamp(p.gravityScale, 0.0f, 3.0f, d.gravityScale);
            m_p.damp = Clamp(p.damp, 0.0f, 0.95f, d.damp);
            m_p.airDrag = Clamp(p.airDrag, 0.0f, 20.0f, d.airDrag);
            m_p.tipMass = Clamp(p.tipMass, 1.0f, 10.0f, d.tipMass);
            m_p.maxBend = Clamp(p.maxBend, 5.0f, 180.0f, d.maxBend);
            m_p.rootBend = Clamp(p.rootBend, 5.0f, 180.0f, d.rootBend);
            m_p.maxStretch = Clamp(p.maxStretch, 0.0f, 0.5f, d.maxStretch);
            m_p.particleRadius = Clamp(p.particleRadius, 0.0f, 100.0f, d.particleRadius);
            m_p.iterations = p.iterations < 1 ? 1 : (p.iterations > 32 ? 32 : p.iterations);
            m_p.maxStep = Clamp(p.maxStep, 0.0005f, 0.1f, d.maxStep);
            m_p.resetDistance = Clamp(p.resetDistance, 1e-3f, 1e6f, d.resetDistance);
            m_p.hangBias = Clamp(p.hangBias, 0.0f, 1.0f, d.hangBias);
            m_p.hold = Clamp(p.hold, 0.0f, 1.0f, d.hold);
            for (int i = 0; i < m_n; ++i)
            {
                const float t = m_n > 1 ? (float)i / (float)(m_n - 1) : 0.0f;
                const float mass = 1.0f + (m_p.tipMass - 1.0f) * t;
                m_w[i] = i == 0 ? 0.0f : 1.0f / mass;   // inverse mass; the pin never moves
            }
        }
        // the pin (particle 0) and the direction link 01 -> 02 would have riding its anchor (unit; used by the root bend
        // limit and the rest pose). A non-finite frame is refused (counted) and the last good one stays.
        void SetAnchor(const V3& pin, const V3& rootDir)
        {
            if (!Fin(pin) || !Fin(rootDir) || !(Len(rootDir) > 1e-4f)) { ++c.badInputs; return; }
            m_pinPrev = m_pinSet ? m_pin : pin; m_pin = pin; m_pinSet = true;
            const V3 rd = Norm(rootDir, V3(0, -1, 0));
            m_root = Norm(rd * (1.0f - m_p.hangBias) + V3(0, -1, 0) * m_p.hangBias, V3(0, -1, 0));
        }
        // targets for the hold (n positions, world, particle 0 ignored); a frame with a non-finite target is refused (counted)
        // and the hold is off until good targets come again
        void SetTargets(const V3* t)
        {
            m_tgtOn = false; if (!t) return;
            for (int i = 0; i < m_n; ++i) if (!Fin(t[i])) { ++c.badInputs; return; }
            for (int i = 0; i < m_n; ++i) m_tgt[i] = t[i];
            m_tgtOn = true;
        }
        void SetWind(const V3& windVel) { m_wind = Fin(windVel) ? windVel : V3(0, 0, 0); }   // world units / s
        void SetGround(bool on, float y) { m_hasGround = on && Fin1(y); m_groundY = y; }
        void ClearColliders() { m_numCaps = 0; }
        void AddCollider(const Capsule& k)
        {
            if (!(m_numCaps < MAX_CAPSULES && k.r > 0 && k.r < 1e4f && Fin(k.a) && Fin(k.b))) { ++c.badInputs; return; }
            m_caps[m_numCaps] = k; m_capX[m_numCaps].Set(k); ++m_numCaps;
        }

        void SnapToRest()
        {
            ++c.snaps;
            m_pos[0] = m_prev[0] = m_pin;
            for (int i = 1; i < m_n; ++i)
            {   // straight along the root direction, but never starting inside a collider (test_caperig caught it)
                m_pos[i] = m_pos[i - 1] + m_root * m_len[i];
                for (int k = 0; k < 6; ++k) { Collide(m_pos[i]); const V3 b = m_pos[i] - m_pos[i - 1]; const float l = Len(b); if (l > 1e-6f) m_pos[i] = m_pos[i - 1] + b * (m_len[i] / l); }
                Collide(m_pos[i]);
                const V3 b = m_pos[i] - m_pos[i - 1]; const float l = Len(b), hi = m_len[i] * (1.0f + m_p.maxStretch);
                if (l > hi && l > 1e-6f) m_pos[i] = m_pos[i - 1] + b * (hi / l);   // the stretch cap stays the hard bound
                m_prev[i] = m_pos[i];
            }
            m_valid = true;
        }

        void Step(float dt)
        {
            if (m_n < 2 || !m_pinSet) return;
            if (m_valid) for (int i = 0; i < m_n; ++i) if (!Fin(m_pos[i]) || !Fin(m_prev[i])) { ++c.nanResets; m_valid = false; break; }
            if (!m_valid || !(Len(m_pin - m_pos[0]) <= m_p.resetDistance)) { SnapToRest(); return; }
            if (!(dt > 0.0f)) return;
            if (dt > 0.25f) dt = 0.25f;
            int sub = (int)ceilf(dt / m_p.maxStep); if (sub < 1) sub = 1; if (sub > 32) sub = 32;
            const float h = dt / (float)sub;
            const V3 start = m_pos[0];
            for (int s = 1; s <= sub; ++s)
            {
                ++c.substeps;
                const V3 a = start + (m_pin - start) * ((float)s / (float)sub);
                Substep(h, a);
            }
            for (int i = 0; i < m_n; ++i) if (!Fin(m_pos[i])) { ++c.nanResets; SnapToRest(); break; }
        }

        int Count() const { return m_n; }
        const V3& Pos(int i) const { return m_pos[i]; }
        float RestLen(int i) const { return (i >= 1 && i < m_n) ? m_len[i] : 0.0f; }
        StreamerCounters c;

    private:
        static bool Fin1(float v) { return v == v && v < 3e38f && v > -3e38f; }
        static bool Fin(const V3& v) { return Fin1(v.x) && Fin1(v.y) && Fin1(v.z); }
        static float Clamp(float v, float lo, float hi, float def) { if (!(v == v)) return def; return v < lo ? lo : (v > hi ? hi : v); }
        // turn b (a link vector) toward reference direction ref (unit) so that the angle between them is at most maxDeg;
        // the length of b is kept. Returns true if it turned b.
        static bool LimitAngle(V3& b, const V3& ref, float maxDeg)
        {
            if (maxDeg >= 179.9f) return false;
            const float l = Len(b); if (!(l > 1e-6f)) return false;
            const V3 u = b * (1.0f / l);
            float cs = Dot(u, ref); if (cs > 1.0f) cs = 1.0f; if (cs < -1.0f) cs = -1.0f;
            const float lim = maxDeg * 0.01745329f;
            if (acosf(cs) <= lim) return false;
            V3 perp = u - ref * cs; float pl = Len(perp);
            if (!(pl > 1e-6f))
            {   // straight back against ref: any perpendicular
                perp = V3(ref.y, -ref.x, 0); if (Len(perp) < 1e-3f) perp = V3(0, ref.z, -ref.y);
                pl = Len(perp);
            }
            perp = perp * (1.0f / pl);
            b = (ref * cosf(lim) + perp * sinf(lim)) * l;
            return true;
        }
        void Substep(float h, const V3& anchor)
        {
            const float keep = powf(1.0f - m_p.damp, h * 60.0f);
            m_prev[0] = m_pos[0]; m_pos[0] = anchor;
            const V3 anchorVel = (m_pos[0] - m_prev[0]) * (1.0f / h);
            const V3 grav(0, -m_p.gravity * m_p.gravityScale, 0);
            for (int i = 1; i < m_n; ++i)
            {
                V3 v = (m_pos[i] - m_prev[i]) * (1.0f / h);
                v = anchorVel + (v - anchorVel) * keep;                          // internal damping (relative to the anchor)
                const float k = m_p.airDrag * m_w[i] * h; const float kk = k > 1.0f ? 1.0f : k;
                v = v + (m_wind - v) * kk;                                      // the air, felt less by heavier cloth
                m_prev[i] = m_pos[i];
                m_pos[i] = m_pos[i] + v * h + grav * (h * h);
                if (m_tgtOn && m_p.hold > 0.0f) { m_pos[i] += (m_tgt[i] - m_pos[i]) * (1.0f - powf(1.0f - m_p.hold, h * 60.0f)); ++c.holdSteps; }
            }
            BuildNear();
            for (int it = 0; it < m_p.iterations; ++it)
            {
                for (int i = 1; i < m_n; ++i)
                {   // length (exact rest), shared by inverse mass
                    const V3 d = m_pos[i] - m_pos[i - 1]; const float l = Len(d);
                    if (!(l > 1e-6f)) continue;
                    const float wa = m_w[i - 1], wb = m_w[i], ws = wa + wb; if (!(ws > 0.0f)) continue;
                    const V3 corr = d * ((l - m_len[i]) / l);
                    m_pos[i - 1] += corr * (wa / ws); m_pos[i] -= corr * (wb / ws);
                }
                for (int i = 1; i < m_n; ++i) Collide(m_pos[i]);
            }
            // final pass from the pin down: bend limits, then each link at its exact rest length, colliding as we go; a
            // collider push may lengthen a link again, but never past rest x (1 + maxStretch) (the hard cap)
            for (int i = 1; i < m_n; ++i)
            {
                V3 b = m_pos[i] - m_pos[i - 1];
                if (i == 1) { if (LimitAngle(b, m_root, m_p.rootBend)) ++c.rootClamps; }
                else { const V3 ref = Norm(m_pos[i - 1] - m_pos[i - 2], m_root); if (LimitAngle(b, ref, m_p.maxBend)) ++c.bendClamps; }
                float l = Len(b);
                const float hi = m_len[i] * (1.0f + m_p.maxStretch);
                if (l > hi) ++c.stretchClamps;                   // the rule: a link the iterations left over the cap
                b = Norm(b, m_root) * m_len[i];                  // exact rest length from the pin down (cloth doesn't stretch)
                m_pos[i] = m_pos[i - 1] + b;
                // a collider push may lengthen the link: alternate push and length cap a few times (the link slides round the
                // capsule toward its surface), ending on the cap (the hard bound; test_caperig: a strip draped over a forearm)
                for (int k = 0; k < 6; ++k)
                {
                    Collide(m_pos[i]);
                    b = m_pos[i] - m_pos[i - 1]; l = Len(b);
                    if (!(l > m_len[i] * (1.0f + 0.25f * m_p.maxStretch)) || !(l > 1e-6f)) break;
                    m_pos[i] = m_pos[i - 1] + b * (m_len[i] / l);
                }
                b = m_pos[i] - m_pos[i - 1]; l = Len(b);
                if (l > hi && l > 1e-6f) { m_pos[i] = m_pos[i - 1] + b * (hi / l); ++c.stretchClamps; }
            }
            m_nearOn = false;
        }
        // 2026-11-08 cost cut: the capsules that can touch anything inside the near box (the particles after this substep's
        // move, grown by half the longest link). A particle inside the box only needs those; a capsule left out is one
        // CapsuleCull::Far would skip for any point in the box (same grown box, same float maths), so the result is exact.
        void BuildNear()
        {
            m_nearOn = false; m_numNear = 0;
            if (m_numCaps < 8) return;   // too few to be worth it
            V3 lo = m_pos[0], hi = m_pos[0]; float maxLen = 0.0f;
            for (int i = 1; i < m_n; ++i)
            {
                const V3& q = m_pos[i];
                if (q.x < lo.x) lo.x = q.x; if (q.y < lo.y) lo.y = q.y; if (q.z < lo.z) lo.z = q.z;
                if (q.x > hi.x) hi.x = q.x; if (q.y > hi.y) hi.y = q.y; if (q.z > hi.z) hi.z = q.z;
                if (m_len[i] > maxLen) maxLen = m_len[i];
            }
            const float grow = 0.5f * maxLen;
            m_regLo = V3(lo.x - grow, lo.y - grow, lo.z - grow); m_regHi = V3(hi.x + grow, hi.y + grow, hi.z + grow);
            if (!Fin(m_regLo) || !Fin(m_regHi)) return;
            for (int k = 0; k < m_numCaps; ++k)
            {
                const CapsuleCull& x = m_capX[k];
                const float g = (m_caps[k].r + m_p.particleRadius) * 1.001f + 0.02f;   // exactly CapsuleCull::Far's growth
                if (x.hi.x + g < m_regLo.x || x.lo.x - g > m_regHi.x || x.hi.y + g < m_regLo.y || x.lo.y - g > m_regHi.y ||
                    x.hi.z + g < m_regLo.z || x.lo.z - g > m_regHi.z) continue;
                m_near[m_numNear++] = k;
            }
            m_nearOn = true;
        }
        bool InNear(const V3& p) const
        {
            return p.x >= m_regLo.x && p.x <= m_regHi.x && p.y >= m_regLo.y && p.y <= m_regHi.y && p.z >= m_regLo.z && p.z <= m_regHi.z;
        }
        void Collide(V3& p)
        {
            if (m_hasGround) { const float minY = m_groundY + m_p.particleRadius; if (p.y < minY) { p.y = minY; ++c.groundHits; } }
            int from = 0;   // first capsule index the full scan still has to test
            if (m_nearOn && InNear(p))
            {   // same order as the full list; if a push moves p out of the box, the full scan carries on after that capsule
                bool left = false;
                for (int j = 0; j < m_numNear && !left; ++j)
                {
                    const int k = m_near[j];
                    if (CollideOne(p, k)) { if (!InNear(p)) { left = true; from = k + 1; ++c.fullScans; } }
                }
                if (!left) return;
            }
            else if (m_nearOn) ++c.fullScans;
            for (int k = from; k < m_numCaps; ++k) CollideOne(p, k);
        }
        bool CollideOne(V3& p, int k)
        {
            {
                const Capsule& cap = m_caps[k]; const CapsuleCull& x = m_capX[k];
                if (x.Far(p, cap.r + m_p.particleRadius)) return false;   // exact: outside the box it cannot touch (2026-11-08 cost cut)
                const V3& ab = x.ab; const float den = x.den;
                float t = den > 1e-8f ? Dot(p - cap.a, ab) / den : 0.0f; if (t < 0) t = 0; else if (t > 1) t = 1;
                const V3 q = cap.a + ab * t; const V3 d = p - q;
                const float minD = cap.r + m_p.particleRadius, l = Len(d);
                if (l >= minD) return false;
                p = q + Norm(d, m_root * -1.0f) * minD; ++c.capPushes;
                return true;
            }
        }

        StreamerParams m_p;
        int m_n; bool m_valid;
        bool m_pinSet;
        float m_len[MAX_PARTICLES], m_w[MAX_PARTICLES];
        V3 m_pos[MAX_PARTICLES], m_prev[MAX_PARTICLES], m_pin, m_pinPrev, m_root, m_wind;
        V3 m_tgt[MAX_PARTICLES]; bool m_tgtOn;
        Capsule m_caps[MAX_CAPSULES]; CapsuleCull m_capX[MAX_CAPSULES]; int m_numCaps;
        int m_near[MAX_CAPSULES]; int m_numNear; bool m_nearOn; V3 m_regLo, m_regHi;   // BuildNear
        bool m_hasGround; float m_groundY;
    };
}
