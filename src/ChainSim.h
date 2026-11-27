// ChainSim.h - tiny Verlet/PBD rope solver for dangling attachments. Author: PZA. Part of LEAF (GPLv3 or later).
//
// Pure C++03 (builds with VS2010 v100, VS2022 and g++). No Kenshi or Ogre
// dependencies, so it can be unit-tested off-game.
//
// Model: particle 0 is pinned to an anchor that the caller moves every frame.
// Particles 1..N-1 hang below it, linked by inextensible distance constraints.
// Each step:
//   1. Verlet integrate with drag (velocity damping) and gravity.
//   2. Stiffness: pull each link toward its rest direction (VRM spring-bone style),
//      expressed in the anchor's frame so the chain "wants" to hang a certain way.
//   3. Iterate: distance constraints (anchor-first, so the anchor never moves),
//      then push particles out of capsule colliders (thighs, belly).
//   4. Teleport guard: if the anchor jumps further than resetDistance in one step,
//      the whole chain is snapped to its rest pose (zone loads, fast travel).
// Optional END pin (SetEndAnchor, 2026-11-04): the last particle is held too (a necklace: both sides of the neck),
// the chain sags between the two pins. Off by default; with it off the solver runs exactly the single-pin code.
#pragma once

#include <math.h>

namespace leaf
{
    struct V3
    {
        float x, y, z;
        V3() : x(0), y(0), z(0) {}
        V3(float X, float Y, float Z) : x(X), y(Y), z(Z) {}
        V3 operator+(const V3& o) const { return V3(x + o.x, y + o.y, z + o.z); }
        V3 operator-(const V3& o) const { return V3(x - o.x, y - o.y, z - o.z); }
        V3 operator*(float s) const     { return V3(x * s, y * s, z * s); }
        V3& operator+=(const V3& o)     { x += o.x; y += o.y; z += o.z; return *this; }
        V3& operator-=(const V3& o)     { x -= o.x; y -= o.y; z -= o.z; return *this; }
    };
    inline float Dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    inline float Len(const V3& a)              { return sqrtf(Dot(a, a)); }
    inline V3    Norm(const V3& a, const V3& fallback)
    {
        float l = Len(a);
        return l > 1e-6f ? a * (1.0f / l) : fallback;
    }

    // Capsule collider in world space (segment a-b, radius r). r <= 0 disables it.
    struct Capsule
    {
        V3 a, b;
        float r;
        Capsule() : r(0) {}
    };

    // A capsule's segment and its box, worked out once when it is added (2026-11-08 cost cut: the poncho's strands test up to
    // 128 capsules per particle, ~12 times a substep). Far(p, m): p is surely further than m from the segment (outside the
    // box grown by m plus a margin for float rounding at coordinates up to ~1e5), so the collision test can skip it with
    // exactly the same result. ab / den are the same values the test computed itself.
    struct CapsuleCull
    {
        V3 ab, lo, hi; float den;
        CapsuleCull() : ab(0, 0, 0), lo(0, 0, 0), hi(0, 0, 0), den(0) {}
        void Set(const Capsule& c)
        {
            ab = c.b - c.a; den = Dot(ab, ab);
            lo = V3(c.a.x < c.b.x ? c.a.x : c.b.x, c.a.y < c.b.y ? c.a.y : c.b.y, c.a.z < c.b.z ? c.a.z : c.b.z);
            hi = V3(c.a.x > c.b.x ? c.a.x : c.b.x, c.a.y > c.b.y ? c.a.y : c.b.y, c.a.z > c.b.z ? c.a.z : c.b.z);
        }
        bool Far(const V3& p, float m) const
        {
            const float g = m * 1.001f + 0.02f;
            return p.x < lo.x - g || p.x > hi.x + g || p.y < lo.y - g || p.y > hi.y + g || p.z < lo.z - g || p.z > hi.z + g;
        }
    };

    struct ChainParams
    {
        int   count;          // particles including the pinned anchor (2..MAX_PARTICLES)
        float spacing;        // rest distance between neighbours (world units)
        float gravity;        // world units / s^2 (positive = down)
        float drag;           // 0..1 fraction of velocity removed per 1/60 s
        float stiffness;      // 0.. pull toward rest direction (1/s); 0 = pure rope
        float particleRadius; // for collisions
        int   iterations;     // constraint iterations per substep
        float resetDistance;  // anchor jump that triggers a snap to rest pose
        float maxStep;        // max simulated seconds per substep
        ChainParams()
            : count(8), spacing(0.14f), gravity(98.1f), drag(0.08f), stiffness(0.0f),
              particleRadius(0.07f), iterations(4), resetDistance(5.0f), maxStep(1.0f / 120.0f) {}
    };

    class Chain
    {
    public:
        enum { MAX_PARTICLES = 32, MAX_CAPSULES = 24 };   // 24: LEAF splits limb capsules in halves

        Chain() : m_n(0), m_valid(false), m_restDir(0, -1, 0), m_numCaps(0), m_hasGround(false), m_groundY(0), m_nanResets(0), m_badAnchors(0), m_endOn(false), m_tgtOn(false), m_hold(0), m_tgtClamps(0), m_snaps(0) {}

        void Init(const ChainParams& p)
        {
            m_p = p;
            if (m_p.count < 2) m_p.count = 2;
            if (m_p.count > MAX_PARTICLES) m_p.count = MAX_PARTICLES;
            if (m_p.iterations < 1) m_p.iterations = 1;
            if (m_p.iterations > 32) m_p.iterations = 32;   // same cap as GridCloth (fuzz C3)
            m_n = m_p.count;
            m_valid = false;
        }

        // restDirWorld: the direction the chain hangs at rest (normally straight down,
        // rotated with the wearer). Call before Step() every frame.
        void SetAnchor(const V3& anchorWorld, const V3& restDirWorld)
        {
            m_anchor = anchorWorld;
            m_restDir = Norm(restDirWorld, V3(0, -1, 0));
        }

        // Optional second pin: the LAST particle is held at endWorld (call every frame, like SetAnchor). on = false turns it
        // off again (the old single-pin chain). If the two pins are further apart than the chain is long, the chain is
        // held straight between them (never stretched past its length: the end pin wins only as far as the links allow).
        void SetEndAnchor(bool on, const V3& endWorld) { m_endOn = on; m_endAnchor = endWorld; }
        bool EndPinned() const { return m_endOn; }
        // Home targets for a two-pin chain (2026-11-04, the Prayer Beads necklace): each free particle is pulled toward
        // target[i] at 'hold' per second (fraction 1 - e^(-hold h) per substep), and may not end behind it along normal[i]
        // (the chest's front: never sinks into the wearer). Copied in; count must equal Count() or targets are off.
        // Used only while the end pin is on. SnapToRest then starts the chain on its targets.
        void SetTargets(bool on, const V3* target, const V3* normal, int count, float hold)
        {
            m_tgtOn = on && target && normal && count == m_n && hold == hold && hold >= 0.0f;
            if (!m_tgtOn) return;
            m_hold = hold > 1000.0f ? 1000.0f : hold;
            for (int i = 0; i < m_n; ++i)
            {
                m_tgt[i] = target[i]; m_tgtN[i] = Norm(normal[i], V3(0, 0, 1));
                if (!Finite(m_tgt[i]) || !Finite(m_tgtN[i])) { m_tgtOn = false; return; }
            }
        }

        // Carry the chain with a moving body frame (2026-11-05, the necklace jittered at a run): every particle, and its
        // previous position, is moved 'share' of the way to where it would be if it were glued to the frame. Moving pos and
        // prev together keeps the swing (velocity relative to the body) and removes that share of the body's own motion, so
        // a steady run adds nothing and a bob or a turn adds only (1 - share). Frames: origin + orthonormal side/up/front.
        // Junk frames or share are ignored; 0 = off. Returns false when nothing was done.
        bool CarryFrames(const V3& o0, const V3& s0, const V3& u0, const V3& f0,
                         const V3& o1, const V3& s1, const V3& u1, const V3& f1, float share)
        {
            if (!m_valid || !(share > 0.0f)) return false;
            if (share > 1.0f) share = 1.0f;
            if (!Finite(o0) || !Finite(s0) || !Finite(u0) || !Finite(f0) || !Finite(o1) || !Finite(s1) || !Finite(u1) || !Finite(f1)) return false;
            if (Len(o1 - o0) > m_p.resetDistance) return false;   // a teleport: Step's reset handles it
            for (int i = 0; i < m_n; ++i)
            {
                V3* ps[2] = { &m_pos[i], &m_prev[i] };
                for (int k = 0; k < 2; ++k)
                {
                    const V3 d = *ps[k] - o0;
                    const V3 glued = o1 + s1 * Dot(d, s0) + u1 * Dot(d, u0) + f1 * Dot(d, f0);
                    *ps[k] += (glued - *ps[k]) * share;
                }
            }
            return true;
        }

        // Rule counter: how often the "never behind the home spot" clamp moved a bead (log it)
        long TargetClamps() const { return m_tgtClamps; }
        long Snaps() const { return m_snaps; }   // every SnapToRest (Inertia.h fades the jump)

        // Extra acceleration applied to every free particle (wind etc.), world units/s^2.
        void SetExternalAccel(const V3& a) { m_ext = a; }
        const V3& ExternalAccel() const { return m_ext; }
        // Horizontal ground plane: particles are kept at or above groundY + radius.
        void SetGround(bool enabled, float groundY) { m_hasGround = enabled; m_groundY = groundY; }

        void ClearColliders() { m_numCaps = 0; }
        void AddCollider(const Capsule& c) { if (m_numCaps < MAX_CAPSULES && c.r > 0 && c.r < 1e4f && Finite(c.a) && Finite(c.b)) m_caps[m_numCaps++] = c; }

        // Live tuning (MCM): changes take effect next step, no reset.
        void SetTuning(float drag, float gravity) { m_p.drag = drag; m_p.gravity = gravity; }
        // Live link length (the necklace: its home V gets longer when lifted over clothing). Junk is ignored.
        void SetSpacing(float spacing) { if (spacing == spacing && spacing > 1e-4f && spacing < 1e4f) m_p.spacing = spacing; }
        float Spacing() const { return m_p.spacing; }

        void SnapToRest()
        {
            ++m_snaps;
            if (m_endOn && m_tgtOn)
            {   // start on the home shape (the pins stay on their anchors)
                for (int i = 0; i < m_n; ++i) { m_pos[i] = (i == 0) ? m_anchor : (i == m_n - 1 ? m_endAnchor : m_tgt[i]); m_prev[i] = m_pos[i]; }
                m_valid = true;
                return;
            }
            if (m_endOn && Finite(m_endAnchor))
            {   // a V between the two pins: both halves straight, the bottom where the halves' length runs out
                const float half = m_p.spacing * (float)(m_n - 1) * 0.5f;
                const V3 mid = (m_anchor + m_endAnchor) * 0.5f;
                const float d2 = Len(m_endAnchor - m_anchor) * 0.5f;
                const float sag = half > d2 ? sqrtf(half * half - d2 * d2) : 0.0f;
                const V3 bottom = mid + m_restDir * sag;
                const int m = (m_n - 1) / 2;
                for (int i = 0; i < m_n; ++i)
                {
                    const float t = i <= m ? (m > 0 ? (float)i / (float)m : 0.0f) : (float)(i - m) / (float)(m_n - 1 - m);
                    m_pos[i] = i <= m ? m_anchor + (bottom - m_anchor) * t : bottom + (m_endAnchor - bottom) * t;
                    m_prev[i] = m_pos[i];
                }
                m_valid = true;
                return;
            }
            for (int i = 0; i < m_n; ++i)
            {
                m_pos[i]  = m_anchor + m_restDir * (m_p.spacing * (float)i);
                m_prev[i] = m_pos[i];
            }
            m_valid = true;
        }

        // dt: simulated seconds since the last call (already scaled by game speed).
        void Step(float dt)
        {
            if (m_n < 2) return;   // audit 2026-11-05 (/analyze C6385): a Chain never Init-ed must not read m_pos[m_n - 1] = m_pos[-1]
            // NaN guards (fuzz C1, 2026-11-01): one NaN anchor frame used to poison the chain for good, because
            // "distance > resetDistance" is false for NaN. A bad anchor frame is skipped (counted); a non-finite
            // particle snaps the chain back to rest at the next good anchor (counted).
            if (!Finite(m_anchor) || !Finite(m_restDir) || (m_endOn && !Finite(m_endAnchor))) { ++m_badAnchors; return; }
            if (m_valid) for (int i = 0; i < m_n; ++i) if (!Finite(m_pos[i]) || !Finite(m_prev[i])) { ++m_nanResets; m_valid = false; break; }
            if (!m_valid || !(Len(m_anchor - m_pos[0]) <= m_p.resetDistance) ||
                (m_endOn && !(Len(m_endAnchor - m_pos[m_n - 1]) <= m_p.resetDistance))) { SnapToRest(); return; }
            if (!(dt > 0)) return;
            // Hitch guard only for real hitches. At high game speed one frame covers more than 0.1 s of game
            // time; clamping that made the anchor move further per simulated second, so beads acted as if
            // the wearer was running (2026-10-26 clip 22.18.33). Simulate the whole frame in more substeps.
            if (dt > 0.5f) dt = 0.5f;
            int sub = (int)ceilf(dt / m_p.maxStep);
            if (sub < 1) sub = 1;
            if (sub > 64) sub = 64;
            float h = dt / (float)sub;
            V3 start = m_pos[0], startEnd = m_pos[m_n - 1];
            for (int s = 1; s <= sub; ++s)
            {
                // move the pinned particle(s) smoothly toward this frame's anchor(s)
                float t = (float)s / (float)sub;
                V3 a = start + (m_anchor - start) * t;
                if (m_endOn) SubstepTwoPins(h, a, startEnd + (m_endAnchor - startEnd) * t);
                else Substep(h, a);
            }
        }

        int Count() const { return m_n; }
        int NanResets() const { return m_nanResets; }     // rule counters: log them
        int BadAnchors() const { return m_badAnchors; }
        static bool Finite(float v) { return v == v && v < 3e38f && v > -3e38f; }
        static bool Finite(const V3& v) { return Finite(v.x) && Finite(v.y) && Finite(v.z); }
        const V3& Pos(int i) const { return m_pos[i]; }

        // Swing cap (2026-11-15; the bone route's strips had none: Ninja Rags swung 6-7 units and never settled): every free
        // particle i is kept within maxDist[i] of centre[i]; its previous position moves by the same amount, so the cap removes
        // the excess position, not the swing back. Junk inputs are skipped. Returns how many particles it moved (log it).
        int Limit(const V3* centre, const float* maxDist)
        {
            if (!m_valid || !centre || !maxDist) return 0;
            int moved = 0;
            for (int i = 1; i < m_n; ++i)
            {
                const float r = maxDist[i];
                if (!Finite(centre[i]) || !(r >= 0.0f && r < 1e6f)) continue;
                const V3 d = m_pos[i] - centre[i]; const float l = Len(d);
                if (!(l > r) || !(l < 1e30f)) continue;
                const V3 np = centre[i] + d * (r / l);
                m_prev[i] += np - m_pos[i]; m_pos[i] = np; ++moved;
            }
            return moved;
        }

        // Pull every free particle 'frac' of the way toward target[i] (a soft shape hold: only the position moves, so the pull acts
        // like a spring and the chain's own drag damps it; 2026-11-16, headwear tails keep their modelled flare). Junk is ignored.
        int Home(const V3* target, float frac)
        {
            if (!m_valid || !target || !(frac > 0.0f)) return 0;
            if (frac > 1.0f) frac = 1.0f;
            int moved = 0;
            for (int i = 1; i < m_n; ++i)
            {
                if (!Finite(target[i])) continue;
                const V3 np = m_pos[i] + (target[i] - m_pos[i]) * frac;
                if (!Finite(np)) continue;
                m_pos[i] = np; ++moved;
            }
            return moved;
        }

    private:
        // Both ends pinned (necklace). Same integration and drag as Substep; constraints shared between neighbours, a pinned
        // end never moves; more iterations (a 24-link chain held at both ends needs them to settle); no stiffness pull.
        void SubstepTwoPins(float h, const V3& anchor, const V3& endAnchor)
        {
            float keep = powf(1.0f - (m_p.drag < 0 ? 0 : (m_p.drag > 0.95f ? 0.95f : m_p.drag)), h * 60.0f);
            V3 ext = Finite(m_ext) ? m_ext : V3(0, 0, 0);
            float grav = Finite(m_p.gravity) ? m_p.gravity : 98.1f;
            V3 g = (V3(0, -grav, 0) + ext) * (h * h);
            const int last = m_n - 1;
            m_prev[0] = m_pos[0]; m_pos[0] = anchor;
            m_prev[last] = m_pos[last]; m_pos[last] = endAnchor;
            // drag relative to the pins' mean motion (the necklace rides with the body, only its swing is damped)
            V3 pinVel = ((m_pos[0] - m_prev[0]) + (m_pos[last] - m_prev[last])) * 0.5f;
            for (int i = 1; i < last; ++i)
            {
                V3 vel = pinVel + ((m_pos[i] - m_prev[i]) - pinVel) * keep;
                m_prev[i] = m_pos[i];
                m_pos[i] += vel + g;
            }
            if (m_tgtOn)
            {   // the home shape's pull (the swing is what the pull hasn't caught up with yet)
                const float pull = 1.0f - expf(-m_hold * h);
                for (int i = 1; i < last; ++i) m_pos[i] += (m_tgt[i] - m_pos[i]) * pull;
            }
            // a chain held at both ends needs about 3 x its particle count of sweeps to stop stretching (fuzz P3, 2026-11-04:
            // 12 sweeps left the 24-bead necklace 3.4 % long); sweeps alternate direction so neither pin is favoured
            int iters = m_p.iterations * 3; if (iters < 3 * m_n) iters = 3 * m_n; if (iters > 128) iters = 128;
            for (int it = 0; it < iters; ++it)
            {
                const bool fwd = (it & 1) == 0;
                for (int k = 1; k < m_n; ++k)
                {
                    const int i = fwd ? k : m_n - k;
                    V3 d = m_pos[i] - m_pos[i - 1];
                    float l = Len(d);
                    if (!(l > 1e-6f)) continue;
                    const float err = l - m_p.spacing;
                    const V3 dir = d * (1.0f / l);
                    const bool fixA = (i - 1 == 0), fixB = (i == last);
                    if (fixA && fixB) continue;
                    if (fixA) m_pos[i] -= dir * err;
                    else if (fixB) m_pos[i - 1] += dir * err;
                    else { m_pos[i - 1] += dir * (err * 0.5f); m_pos[i] -= dir * (err * 0.5f); }
                }
                for (int i = 1; i < last; ++i) Collide(m_pos[i]);
            }
            // FABRIK finish (fuzz 2026-11-04: sweeps alone left the necklace 7 % long when its wearer starts a sprint or turns):
            // exact link lengths walked from the end pin back to the start pin, then from the start pin out again, 4 rounds.
            // A reachable chain converges to both pins with exact links; an unreachable one ends straight toward the end pin.
            for (int round = 0; round < 16; ++round)
            {
                for (int i = last - 1; i >= 1; --i) { const V3 dir = Norm(m_pos[i] - m_pos[i + 1], m_restDir); m_pos[i] = m_pos[i + 1] + dir * m_p.spacing; }
                for (int i = 1; i < last; ++i) { const V3 dir = Norm(m_pos[i] - m_pos[i - 1], m_restDir * -1.0f); m_pos[i] = m_pos[i - 1] + dir * m_p.spacing; Collide(m_pos[i]); }
            }
            if (m_tgtOn)
                for (int i = 1; i < last; ++i)
                {   // never behind the home spot toward the body
                    const float d = Dot(m_pos[i] - m_tgt[i], m_tgtN[i]);
                    if (d < 0.0f) { m_pos[i] -= m_tgtN[i] * d; ++m_tgtClamps; }
                }
        }
        void Substep(float h, const V3& anchor)
        {
            // per-substep velocity retention from a per-1/60s drag figure
            float keep = powf(1.0f - (m_p.drag < 0 ? 0 : (m_p.drag > 0.95f ? 0.95f : m_p.drag)), h * 60.0f);
            V3 ext = Finite(m_ext) ? m_ext : V3(0, 0, 0);
            float grav = Finite(m_p.gravity) ? m_p.gravity : 98.1f;
            V3 g = (V3(0, -grav, 0) + ext) * (h * h);

            m_prev[0] = m_pos[0];
            m_pos[0]  = anchor;
            // Drag acts on motion RELATIVE to the anchor (VRM "center space"): walking carries
            // the chain along at no cost, and only its own swinging is damped. Damping absolute
            // velocity instead behaves like a headwind and makes the chain trail when walking.
            V3 anchorVel = m_pos[0] - m_prev[0];
            for (int i = 1; i < m_n; ++i)
            {
                V3 vel = anchorVel + ((m_pos[i] - m_prev[i]) - anchorVel) * keep;
                m_prev[i] = m_pos[i];
                m_pos[i] += vel + g;
            }

            // stiffness: nudge each particle toward parent + restDir*spacing
            if (m_p.stiffness > 0)
            {
                float k = m_p.stiffness * h; if (k > 1) k = 1;
                for (int i = 1; i < m_n; ++i)
                {
                    V3 target = m_pos[i - 1] + m_restDir * m_p.spacing;
                    m_pos[i] += (target - m_pos[i]) * k;
                }
            }

            for (int it = 0; it < m_p.iterations; ++it)
            {
                for (int i = 1; i < m_n; ++i)
                {
                    V3 d = m_pos[i] - m_pos[i - 1];
                    V3 dir = Norm(d, m_restDir);
                    if (i == 1) m_pos[i] = m_pos[0] + dir * m_p.spacing;           // anchor is immovable
                    else
                    {
                        float err = Len(d) - m_p.spacing;
                        m_pos[i - 1] += dir * (err * 0.5f);
                        m_pos[i]     -= dir * (err * 0.5f);
                    }
                }
                for (int i = 1; i < m_n; ++i) Collide(m_pos[i]);
            }
            // final pass: exact link lengths from the anchor down, colliding as we go,
            // so the chain neither stretches nor ends inside a collider
            for (int i = 1; i < m_n; ++i)
            {
                V3 dir = Norm(m_pos[i] - m_pos[i - 1], m_restDir);
                m_pos[i] = m_pos[i - 1] + dir * m_p.spacing;
                Collide(m_pos[i]);
            }
        }

        void Collide(V3& p) const
        {
            if (m_hasGround)
            {
                float minY = m_groundY + m_p.particleRadius;
                if (p.y < minY) p.y = minY;
            }
            for (int c = 0; c < m_numCaps; ++c)
            {
                const Capsule& cap = m_caps[c];
                V3 ab = cap.b - cap.a;
                float denom = Dot(ab, ab);
                float t = denom > 1e-8f ? Dot(p - cap.a, ab) / denom : 0.0f;
                if (t < 0) t = 0; else if (t > 1) t = 1;
                V3 closest = cap.a + ab * t;
                V3 d = p - closest;
                float minD = cap.r + m_p.particleRadius;
                float l = Len(d);
                if (l < minD)
                {
                    V3 n = l > 1e-6f ? d * (1.0f / l) : V3(0, 0, -1);
                    p = closest + n * minD;
                }
            }
        }

        ChainParams m_p;
        int  m_n;
        bool m_valid;
        V3   m_anchor, m_restDir, m_ext;
        V3   m_pos[MAX_PARTICLES], m_prev[MAX_PARTICLES];
        Capsule m_caps[MAX_CAPSULES];
        int  m_numCaps;
        bool m_hasGround;
        float m_groundY;
        int  m_nanResets, m_badAnchors;
        bool m_endOn; V3 m_endAnchor;   // optional end pin (SetEndAnchor)
        bool m_tgtOn; float m_hold; long m_tgtClamps, m_snaps; V3 m_tgt[MAX_PARTICLES], m_tgtN[MAX_PARTICLES];   // home targets (SetTargets)
    };
}
