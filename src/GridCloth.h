// GridCloth.h - a small grid cloth for LEAF's test cape (C1, 2026-11-01). Author: PZA. Licence: GPLv3 or later.
//
// Pure C++03 (VS2010 v100, VS2022, g++). No Kenshi or Ogre code, so tests/test_gridcloth.cpp checks and fuzzes it offline.
//
// A cols x rows grid of particles, row 0 pinned to targets the caller moves every frame (the shoulder line).
// Each substep: Verlet with drag, gravity and an extra acceleration (wind); pins follow their targets (interpolated across
// substeps); distance constraints (structural, shear, bend) iterated; push-out of capsule colliders (a BACK cape: a particle
// that ends up in front of a capsule's axis is put on the back side, so the cape never wraps through the body); ground;
// then a tether: no particle further from its column's pin than its rest distance x maxStretch.
// Guards: dt clamped, substeps capped, a pin jump over resetDistance or any non-finite value snaps the grid to rest.
// Counters for the log: substeps, resets (jump / NaN), capsule pushes, front-to-back pushes, tether clamps, ground hits.
#pragma once
#include "ChainSim.h"   // leaf::V3, leaf::Capsule

namespace leaf
{
    struct GridClothParams
    {
        int   cols, rows;        // particles across / down (row 0 = pins); 2..MAX_COLS, 2..MAX_ROWS
        float gravity;           // world units / s^2 (positive = down)
        float drag;              // 0..1 fraction of velocity removed per 1/60 s
        float stretchStiff;      // 0..1 per iteration, structural + shear
        float bendStiff;         // 0..1 per iteration, links two apart
        float particleRadius;    // for collisions (world units)
        float maxStretch;        // tether: >= 1 (1.08 = 8% longer than rest at most)
        int   iterations;        // constraint iterations per substep
        float maxStep;           // max simulated seconds per substep
        int   maxSubsteps;       // cap per Step
        float resetDistance;     // a pin moving further than this in one Step snaps the grid to rest
        // C1 tuning (2026-11-01 clips: near-horizontal at a run, flipped over the head on a sharp stop)
        float inertia;           // 0..1: share of the pins' average move carried into every free particle (moves WITH the body, not dragged through still air)
        float liftMargin;        // < 0 off; else no free particle above the pins' average height + this (no flipping over the head)
        float frontMargin;       // < 0 off; else no free particle more than this in FRONT of the pins (along -back)
        // feel (2026-11-02, user: "a rubber mat ... the folds oscillate"): cloth shears easily and its folds die out fast
        float shearStiff;        // < 0 = same as stretchStiff (the C1 behaviour); else 0..1 for the diagonal links only
        float strainDamp;        // 0..1: share of the RELATIVE velocity between linked particles removed per 1/60 s (internal
                                 // damping: folds stop ringing; the whole cape still swings, unlike drag); 0 = off (C1)
        // motion (2026-11-02 night, user: "needs a bit of a running start"; "more layered flappiness in the bottom third")
        float runUp;             // s; 0 = off. The cape's sense of the body's speed eases in over this time when speed RISES
                                 // (snaps down when it falls), so a run from a stop lifts the cape gradually; same lift at full speed
        float flutter;           // 0..1; 0 = off. A wave travelling down the cloth along its normal, growing toward the hem and
                                 // with airspeed (the body's eased speed now; apparent wind later)
        float flutterHz;         // wave frequency at reference airspeed (scales with airspeed)
        float hemLoose;          // 0..1; 0 = off. Bend stiffness and internal damping fall toward the hem by this share
        float maxTwist;          // degrees; 0 = off. Anti-twist (2026-11-03, the "pretzel" after a turn): each row may turn
                                 // against the shoulder line by at most maxTwist x (row / last row) about the cape's length
                                 // axis; beyond that it is turned back (half the excess per substep), which also damps the twist
        float pushSoak;          // 0..1; 0 = off. Share of a collision push's speed soaked up: the body still pushes the cloth
                                 // out of the way, but no longer THROWS it (sandbox 2026-11-02: the running legs kicked the hem
                                 // from 3 to 45 deg in 0.1 s, then on to 89 deg)
        // drag frame (2026-11-15, the Longcoat / Barbarian cloak lifted into a flat board at a run): `drag` damps WORLD velocity,
        // so a body running at 6 m/s felt a gale (0.09 per 1/60 s ~ 5.6 / s x 60 units/s against gravity's ~72: ~70 deg).
        // ClothNet (the sandbox solver the user tuned the Dustcoat on) damps velocity RELATIVE to the moving body instead.
        float relDrag;           // 0..1; 0 = off (the old world drag). Share of `drag` measured against the body's smoothed
                                 // velocity (the pins' average, 0.15 s); the inertia carry shrinks by the same share
        float maxLiftCos;        // 0 = off. cos of the highest angle from straight down a particle may reach, seen from its column's pin (2026-11-15)
        float windFacing;        // 0..1; 0 = off (every particle gets the full wind push). 2026-11-15: the share of the wind push that
                                 // depends on how squarely the cloth faces the wind (|normal . wind dir|): edge-on cloth catches little
        float flutterGain;       // x the flutter push (default 1 = the C1 prototype). The bone route's coarse grids under the body-relative
                                 // drag need more to show (2026-11-15); 0..8, NaN = 1
        float airDrag;           // 0..1 per 1/60 s of WORLD velocity; 0 = off. Real air: the loft grows with speed
                                 // (tan(angle) ~ 60 x airDrag x speed / gravity)
        bool  wrapCols;          // true = cylindrical wrap: column cols-1 links to column 0 (no unjoined seam on 360-deg skirts/ponchos)
        GridClothParams()
            : cols(6), rows(7), gravity(98.1f), drag(0.06f), stretchStiff(0.9f), bendStiff(0.25f), particleRadius(0.3f),
              maxStretch(1.08f), iterations(6), maxStep(1.0f / 120.0f), maxSubsteps(6), resetDistance(50.0f),
              inertia(0.0f), liftMargin(-1.0f), frontMargin(-1.0f), shearStiff(-1.0f), strainDamp(0.0f),
              runUp(0.0f), flutter(0.0f), flutterHz(2.5f), hemLoose(0.0f), maxTwist(0.0f), pushSoak(0.0f), relDrag(0.0f), airDrag(0.0f), flutterGain(1.0f), windFacing(0.0f), maxLiftCos(0.0f), wrapCols(false) {}
    };

    struct GridClothCounters
    {
        long snaps;   // every SnapToRest (Inertia.h fades the jump)
        long substeps, resetsJump, resetsNaN, capPushes, frontToBack, tetherClamps, groundHits, liftClamps, frontClamps, badPins, badColliders, badInit;
        long dragFrameSteps;                         // 2026-11-15: substeps run with body-relative / air drag (logs that it fires)
        long twistSkips;                             // 2026-11-15: anti-twist rows skipped because they folded above the pins
        long windFlutterSteps;                       // 2026-11-15: flutter substeps driven by the wind rather than the body's speed
        long liftCapHolds;                           // 2026-11-15: particle-substeps held at the lift cap (maxLiftCos)
        long windEdgeOn;                             // 2026-11-15: particle-substeps where the cloth was mostly edge-on to the wind (windFacing)
        long runUpEased, flutterSteps, twistFixes;   // substeps where the run-up held the cape back / the flutter pushed (rules log when they fire)
        long holdSteps, badTargets;                  // shape hold (SetTargets): substeps it pulled / frames of targets refused (non-finite)
        long legHard, legTop;                                // 2026-11-11: pushes on a LEG capsule, where the drape allowance is off (knees through the poncho)
        long capAllow, leashClamps;                  // 2026-11-06: capsule pushes eased because the modelled drape sits inside the capsule / leash clamps
        long pushBySlot[24];                         // 2026-11-14: capsule pushes per collider slot (AddCollider order; = MAX_CAPS); the caller may zero it
        float depthBySlot[24], depthMaxBySlot[24];    // 2026-11-14: how deep each push started inside the capsule (sum / max per slot); zeroed with pushBySlot
        GridClothCounters() : snaps(0), dragFrameSteps(0), twistSkips(0), windFlutterSteps(0), windEdgeOn(0), liftCapHolds(0), runUpEased(0), flutterSteps(0), twistFixes(0), holdSteps(0), badTargets(0), legHard(0), legTop(0), capAllow(0), leashClamps(0), substeps(0), resetsJump(0), resetsNaN(0), capPushes(0), frontToBack(0), tetherClamps(0), groundHits(0), liftClamps(0), frontClamps(0), badPins(0), badColliders(0), badInit(0) { for (int i = 0; i < 24; ++i) { pushBySlot[i] = 0; depthBySlot[i] = 0.0f; depthMaxBySlot[i] = 0.0f; } }
    };

    class GridCloth
    {
    public:
        enum { MAX_COLS = 12, MAX_ROWS = 14, MAX_N = MAX_COLS * MAX_ROWS, MAX_CAPS = 24, MAX_LINKS = MAX_N * 8 };
        static_assert(MAX_CAPS == 24, "GridClothCounters::pushBySlot has 24 slots");

        GridCloth() : m_velSmooth(0, 0, 0), m_velFast(0, 0, 0), m_phase(0.0f), m_n(0), m_valid(false), m_numCaps(0), m_hasGround(false), m_groundY(0), m_numLinks(0), m_pinsSet(false), m_tgtSet(false), m_backCape(true), m_leash(-1.0f) {}

        // Shape hold (2026-11-04, auto-rig, src/AutoRig.h): targets = where the garment's own skinning puts every particle
        // this frame (row-major, cols*rows, same space as the pins), pull = per particle, 0..1 of the way per 1/60 s (the
        // same pull as ClothNet's shape / pin terms). A generated rig is not a back cape hanging straight down: without a
        // pull toward its modelled shape, a cloak draped over the shoulders crumples and side panels fly off (sandbox
        // AutoRig=1, 2026-11-04). Off until called; a call with pull == NULL switches it off again. Row 0 ignores it (pins).
        // A frame with a non-finite target is refused (counted) and the previous targets stay.
        void SetTargets(const V3* targets, const float* pull)
        {
            if (!targets || !pull || m_n == 0) { m_tgtSet = false; return; }
            for (int i = 0; i < m_n; ++i) if (!Finite(targets[i]) || !(pull[i] == pull[i])) { ++n.badTargets; return; }
            for (int i = 0; i < m_n; ++i) { m_tgtPrev[i] = m_tgtSet ? m_tgt[i] : targets[i]; m_tgt[i] = targets[i]; m_pull[i] = Clamp01(pull[i]); }
            m_tgtSet = true;
        }

        // rest: cols*rows positions (row-major, row 0 first) in any frame; only the distances between them are used
        void Init(const GridClothParams& p, const V3* rest)
        {
            m_p = p;
            m_n = 0; m_valid = false; m_pinsSet = false; m_numLinks = 0; m_tgtSet = false;
            // A size outside 2..MAX is refused, never clamped: clamping cols/rows up read past the caller's rest array
            // (fuzz G1, 2026-11-01). A refused cloth has Count() == 0 and Step() does nothing.
            if (!rest || m_p.cols < 2 || m_p.cols > MAX_COLS || m_p.rows < 2 || m_p.rows > MAX_ROWS) { ++n.badInit; return; }
            for (int i = 0; i < m_p.cols * m_p.rows; ++i) if (!Finite(rest[i])) { ++n.badInit; return; }
            if (m_p.iterations < 1) m_p.iterations = 1; if (m_p.iterations > 32) m_p.iterations = 32;
            if (m_p.maxSubsteps < 1) m_p.maxSubsteps = 1; if (m_p.maxSubsteps > 32) m_p.maxSubsteps = 32;
            if (!(m_p.maxStretch >= 1.0f)) m_p.maxStretch = 1.0f;
            if (!(m_p.maxStep > 0.0005f)) m_p.maxStep = 1.0f / 120.0f;
            if (!(m_p.inertia >= 0.0f)) m_p.inertia = 0.0f; if (m_p.inertia > 1.0f) m_p.inertia = 1.0f;
            SetFeelTuning(m_p.shearStiff, m_p.strainDamp);   // same clamps as the live setter
            SetMotionTuning(m_p.runUp, m_p.flutter, m_p.flutterHz, m_p.hemLoose);
            SetPushSoak(m_p.pushSoak);
            SetDragFrame(m_p.relDrag, m_p.airDrag);
            SetFlutterGain(m_p.flutterGain);
            SetWindFacing(m_p.windFacing);
            if (!(m_p.maxLiftCos > 0.0f)) m_p.maxLiftCos = 0.0f; else if (m_p.maxLiftCos > 1.0f) m_p.maxLiftCos = 1.0f;   // NaN / <= 0 = off; 1 = straight down only
            SetMaxTwist(m_p.maxTwist);
            m_n = m_p.cols * m_p.rows;
            for (int i = 0; i < m_n; ++i) m_rest[i] = rest[i];
            m_numLinks = 0;
            for (int r = 0; r < m_p.rows; ++r)
                for (int c = 0; c < m_p.cols; ++c)
                {
                    const int i = Idx(r, c);
                    if (c + 1 < m_p.cols) AddLink(i, Idx(r, c + 1), 0);
                    else if (m_p.wrapCols && m_p.cols >= 3) AddLink(i, Idx(r, 0), 0);
                    if (r + 1 < m_p.rows) AddLink(i, Idx(r + 1, c), 0);
                    if (c + 1 < m_p.cols && r + 1 < m_p.rows) { AddLink(i, Idx(r + 1, c + 1), 2); AddLink(Idx(r, c + 1), Idx(r + 1, c), 2); }
                    else if (m_p.wrapCols && m_p.cols >= 3 && r + 1 < m_p.rows) { AddLink(i, Idx(r + 1, 0), 2); AddLink(Idx(r, 0), Idx(r + 1, c), 2); }
                    if (c + 2 < m_p.cols) AddLink(i, Idx(r, c + 2), 1);
                    else if (m_p.wrapCols && m_p.cols >= 4) AddLink(i, Idx(r, (c + 2) % m_p.cols), 1);
                    if (r + 2 < m_p.rows) AddLink(i, Idx(r + 2, c), 1);
                }
            for (int r = 0; r < m_p.rows; ++r)
                for (int c = 0; c < m_p.cols; ++c) m_tether[Idx(r, c)] = Len(m_rest[Idx(r, c)] - m_rest[Idx(0, c)]);
            m_valid = false; m_pinsSet = false;
        }
        void SetTuning(float drag, float gravity) { m_p.drag = drag; m_p.gravity = gravity; }
        void SetShapeTuning(float bendStiff, float inertia, float liftMargin, float frontMargin)
        {
            m_p.bendStiff = Clamp01(bendStiff); m_p.inertia = Clamp01(inertia); m_p.liftMargin = liftMargin; m_p.frontMargin = frontMargin;
        }
        // shearStiff < 0 = same as stretch; NaN is treated as "off" for both (a bad ini value must not freeze the cloth)
        void SetFeelTuning(float shearStiff, float strainDamp)
        {
            m_p.shearStiff = (shearStiff >= 0.0f) ? Clamp01(shearStiff) : -1.0f;
            m_p.strainDamp = (strainDamp > 0.0f) ? Clamp01(strainDamp) : 0.0f;
        }

        // run-up / flutter / hem looseness; NaN or out of range = off (a bad ini value must not freeze or explode the cloth)
        void SetMotionTuning(float runUp, float flutter, float flutterHz, float hemLoose)
        {
            m_p.runUp = (runUp > 0.0f && runUp <= 5.0f) ? runUp : 0.0f;
            m_p.flutter = (flutter > 0.0f) ? Clamp01(flutter) : 0.0f;
            m_p.flutterHz = (flutterHz > 0.0f && flutterHz <= 20.0f) ? flutterHz : 2.5f;
            m_p.hemLoose = (hemLoose > 0.0f) ? Clamp01(hemLoose) : 0.0f;
        }
        void SetPushSoak(float k) { m_p.pushSoak = (k > 0.0f) ? Clamp01(k) : 0.0f; }
        // drag frame; NaN or negative = off
        void SetMaxLift(float deg) { m_p.maxLiftCos = (deg > 0.0f && deg < 180.0f) ? cosf(deg * 0.01745329f) : 0.0f; if (m_p.maxLiftCos < 0.0f) m_p.maxLiftCos = 0.0f; }   // caps above 90 deg = off
        void SetWindFacing(float k) { m_p.windFacing = (k > 0.0f) ? Clamp01(k) : 0.0f; }
        void SetFlutterGain(float g) { m_p.flutterGain = (g >= 0.0f && g <= 8.0f) ? g : (g > 8.0f ? 8.0f : 1.0f); }
        void SetDragFrame(float relDrag, float airDrag) { m_p.relDrag = (relDrag > 0.0f) ? Clamp01(relDrag) : 0.0f; m_p.airDrag = (airDrag > 0.0f) ? Clamp01(airDrag) : 0.0f; }
        void SetMaxTwist(float deg) { m_p.maxTwist = (deg > 0.0f && deg < 360.0f) ? deg : 0.0f; }
        // back cape (default, the C1 rule): a particle pushed out of a capsule on its FRONT side is put on the back side.
        // Off for a garment with front panels (a poncho: CapeRig.h "wrap"), where the push goes straight out (2026-11-06).
        void SetBackCape(bool on) { m_backCape = on; }
        bool BackCape() const { return m_backCape; }
        // leash (2026-11-06, poncho front grid ballooned into an apron in game): with targets set (SetTargets), no free particle
        // ends further than this from its target (world units); < 0 = off. Applied before the tether (the tether stays the
        // hard bound). Also, with targets set, a capsule never pushes a particle further from its axis than its TARGET sits:
        // the modelled drape is the body surface where it lies inside a coarse capsule (counted: capAllow).
        void SetLeash(float d) { m_leash = (d > 0.0f && d < 1e6f) ? d : -1.0f; }

        // targets for row 0 (cols entries); down / back: the wearer's down and back directions (unit), for the rest pose
        // and the front-to-back push
        void SetPins(const V3* pins, const V3& down, const V3& back)
        {
            // a frame with a non-finite pin is ignored (fuzz G3: "d > jump" is false for NaN, so it was never caught)
            for (int c = 0; c < m_p.cols; ++c) if (!Finite(pins[c])) { ++n.badPins; return; }
            for (int c = 0; c < m_p.cols; ++c) { m_pinPrev[c] = m_pinsSet ? m_pin[c] : pins[c]; m_pin[c] = pins[c]; }
            m_down = Norm(down, V3(0, -1, 0)); m_back = Norm(back, V3(0, 0, -1));
            m_pinsSet = true;
        }
        void SetExternalAccel(const V3& a) { m_ext = a; }
        void SetGround(bool enabled, float y) { m_hasGround = enabled; m_groundY = y; }
        void ClearColliders() { m_numCaps = 0; }
        int NumColliders() const { return m_numCaps; }
        // leg = a thigh / calf capsule (2026-11-11, user screenshot: knee through the poncho front): the modelled drape follows
        // the body frame, not the leg, so a raised knee swallowed the drape target and the allowance below let the cloth
        // sit inside the thigh. Leg capsules always push fully out.
        void AddCollider(const Capsule& c, bool leg = false)
        {
            if (!(c.r > 0 && c.r < 1e4f) || !Finite(c.a) || !Finite(c.b)) { ++n.badColliders; return; }
            if (m_numCaps < MAX_CAPS) { m_caps[m_numCaps] = c; m_capX[m_numCaps].Set(c); m_capLeg[m_numCaps] = leg; ++m_numCaps; }
        }

        // rest pose under the current pins: each column hangs straight down (the wearer's down), a little behind
        void SnapToRest()
        {
            ++n.snaps;
            for (int r = 0; r < m_p.rows; ++r)
                for (int c = 0; c < m_p.cols; ++c)
                {
                    const int i = Idx(r, c);
                    m_pos[i] = m_pin[c] + m_down * m_tether[i] + m_back * (0.15f * m_tether[i]);
                    if (m_tgtSet && r > 0) m_pos[i] = m_tgt[i];   // shape hold: start in the garment's own shape
                    if (r > 0) { Collide(m_pos[i], i); Tether(i); }   // a short wearer: the rest pose must not start under the ground
                    m_prev[i] = m_pos[i];
                }
            m_valid = true;
        }

        void Step(float dt)
        {
            if (!m_pinsSet || m_n == 0) return;
            if (!(dt > 0.0f)) return;
            if (dt > 0.25f) dt = 0.25f;   // 2026-11-01: at 5x game speed a frame is often > 0.1 game-s; the old 0.1 cap made the cloth
                                          // simulate less time than the body moved (it swung in slow motion: "REALLY heavy at 5x")
            if (!m_valid) { SnapToRest(); return; }
            float jump = 0.0f;
            for (int c = 0; c < m_p.cols; ++c) { const float d = Len(m_pin[c] - m_pinPrev[c]); if (d > jump) jump = d; }
            if (!(jump <= m_p.resetDistance)) { ++n.resetsJump; SnapToRest(); return; }
            int subs = (int)ceilf(dt / m_p.maxStep); if (subs < 1) subs = 1; if (subs > m_p.maxSubsteps) subs = m_p.maxSubsteps;
            const float h = dt / (float)subs;
            const float keep = powf(1.0f - Clamp01(m_p.drag), h * 60.0f);
            const float keepAir = m_p.airDrag > 0.0f ? powf(1.0f - m_p.airDrag, h * 60.0f) : 1.0f;
            V3 acc = V3(0, -m_p.gravity, 0) + m_ext;
            if (!Finite(acc)) acc = V3(0, -98.1f, 0);   // a NaN wind or gravity value must not reset the cape every frame
            for (int s = 1; s <= subs; ++s)
            {
                ++n.substeps;
                const float t = (float)s / (float)subs;
                V3 pinMove(0, 0, 0), pinCentre(0, 0, 0);
                for (int c = 0; c < m_p.cols; ++c)
                {
                    const V3 np = m_pinPrev[c] + (m_pin[c] - m_pinPrev[c]) * t;
                    pinMove += np - m_pos[c]; pinCentre += np;
                    m_pos[c] = np; m_prev[c] = np;
                }
                pinMove = pinMove * (1.0f / (float)m_p.cols); pinCentre = pinCentre * (1.0f / (float)m_p.cols);
                // the cape's sense of the body's velocity: eased in when speed rises (run-up), snapped down when it falls
                const V3 pinVel = pinMove * (1.0f / h);
                // 2026-11-03 fix (user: "the cape never reaches full loft"): the stride's speed wobble used to feed the
                // rise-slow / fall-fast filter directly, which then sat on the wobble's troughs: the eased speed stayed
                // below the real one at a steady run and cost ~4 deg of loft. Now the wobble is smoothed out first
                // (symmetric 0.15 s), and only that steady speed goes through the run-up.
                m_velFast += (pinVel - m_velFast) * (1.0f - expf(-h / 0.15f));
                if (!Finite(m_velFast)) m_velFast = V3(0, 0, 0);
                float soakNow = m_p.pushSoak;
                if (m_p.runUp > 0.0f)
                {
                    const bool rising = Len(m_velFast) > Len(m_velSmooth);
                    if (rising) m_velSmooth += (m_velFast - m_velSmooth) * (1.0f - expf(-h / m_p.runUp));
                    else m_velSmooth = m_velFast;
                    if (rising && Len(m_velFast - m_velSmooth) > 0.25f * Len(m_velFast) + 1e-3f) ++n.runUpEased;
                    // push-soak only while the run-up is still pending: at a steady run the legs' push is part of the
                    // loft (soaking it for good cost ~7 deg). Standing (no speed): full soak.
                    const float vf = Len(m_velFast);
                    if (vf > 1e-3f) soakNow *= Clamp01(1.0f - Len(m_velSmooth) / vf);
                }
                else m_velSmooth = pinVel;
                if (!Finite(m_velSmooth)) m_velSmooth = V3(0, 0, 0);
                if (m_p.inertia > 0.0f || m_p.runUp > 0.0f)
                {   // carry the body's move into the cloth without adding velocity (both pos and prev move). Steady speed:
                    // inertia x the move, as before. Run-up: the part of the move the cape hasn't "felt" yet is carried
                    // fully, so the cape moves WITH the body at first instead of being left behind at once.
                    V3 carry = pinMove * m_p.inertia;
                    if (m_p.runUp > 0.0f) carry += (pinMove - m_velSmooth * h) * (1.0f - m_p.inertia);
                    carry = carry * (1.0f - m_p.relDrag);   // body-relative drag already moves the cloth with the body
                    for (int i = m_p.cols; i < m_n; ++i) { m_pos[i] += carry; m_prev[i] += carry; }
                }
                // flutter: speed factor from the eased body speed (reference = 0.6 x gravity per second, about a run)
                float fl = 0.0f;
                if (m_p.flutter > 0.0f)
                {
                    const float ref = 0.6f * (m_p.gravity > 1e-3f ? m_p.gravity : 98.1f);
                    float sf = Len(m_velSmooth) / ref;
                    // 2026-11-15 (user clip 12.42: "lots of lift, but zero flutter" standing in wind): the wind counts too. Its
                    // push over gravity is the loft it gives (1 = 45 deg, the lift of a run), so a wind that lifts the cloth
                    // like a run flutters it like a run
                    {
                        const float gAbs = m_p.gravity > 1e-3f ? m_p.gravity : 98.1f;
                        const float sw = sqrtf(m_ext.x * m_ext.x + m_ext.z * m_ext.z) / gAbs;
                        if (sw > sf) { sf = sw; ++n.windFlutterSteps; }
                    }
                    if (!(sf <= 1.5f)) sf = 1.5f;
                    m_phase += 6.2831853f * m_p.flutterHz * sf * h;
                    if (!(m_phase < 6283.1853f)) m_phase = 0.0f;
                    fl = m_p.flutter * m_p.flutterGain * sf * sf * m_p.gravity;   // grows with airspeed squared, like drag
                    if (fl > 1e-4f) ++n.flutterSteps;
                }
                const V3 bodyStep = m_velFast * (h * m_p.relDrag);   // the body's move per substep, the drag's frame
                if (m_p.relDrag > 0.0f || m_p.airDrag > 0.0f) ++n.dragFrameSteps;
                for (int i = m_p.cols; i < m_n; ++i)
                {
                    const V3 v = (bodyStep + ((m_pos[i] - m_prev[i]) - bodyStep) * keep) * keepAir;
                    V3 a = acc;
                    if (m_p.windFacing > 0.0f && Finite(m_ext))
                    {   // wind on cloth goes with the area facing it: k = |n . w|; edge-on (k 0) keeps (1 - windFacing) of the push
                        const float wl = Len(m_ext);
                        if (wl > 1e-4f)
                        {
                            const int r = i / m_p.cols, c = i % m_p.cols;
                            float k = Dot(Normal(r, c), m_ext * (1.0f / wl)); if (k < 0.0f) k = -k; if (!(k <= 1.0f)) k = 1.0f;
                            a = a - m_ext * (m_p.windFacing * (1.0f - k));
                            if (k < 0.5f) ++n.windEdgeOn;
                        }
                    }
                    if (fl > 1e-4f)
                    {
                        const int r = i / m_p.cols, c = i % m_p.cols;
                        const float w = HemWeight(r);
                        if (w > 0.0f)
                        {   // a wave travelling down the cape (toward the hem), neighbouring columns slightly out of phase
                            const float fr = r / (float)(m_p.rows - 1);
                            a += Normal(r, c) * (fl * w * sinf(6.2831853f * 1.5f * fr - m_phase + 0.5f * c));
                        }
                    }
                    m_prev[i] = m_pos[i];
                    m_pos[i] = m_pos[i] + v + a * (h * h);
                    if (m_tgtSet && m_pull[i] > 0.0f)
                    {   // shape hold, targets moved through the substeps like the pins
                        const V3 tg = m_tgtPrev[i] + (m_tgt[i] - m_tgtPrev[i]) * t;
                        m_pos[i] += (tg - m_pos[i]) * (1.0f - powf(1.0f - m_pull[i], h * 60.0f));
                    }
                }
                if (m_tgtSet) ++n.holdSteps;
                for (int it = 0; it < m_p.iterations; ++it)
                {
                    for (int k = 0; k < m_numLinks; ++k) Solve(m_links[k]);
                    for (int i = m_p.cols; i < m_n; ++i)
                    {
                        const V3 before = m_pos[i];
                        Collide(m_pos[i], i);
                        if (soakNow > 0.0f) m_prev[i] += (m_pos[i] - before) * soakNow;   // moved, not thrown
                    }
                }
                // Limits first, Tether last: the tether is the hard bound (rest x maxStretch from the pin) and the
                // lift / front clamps used to push points past it afterwards (fuzz G2, 2026-11-01)
                if (m_p.maxTwist > 0.0f) Untwist();
                for (int i = m_p.cols; i < m_n; ++i)
                {
                    Limits(m_pos[i], pinCentre);
                    if (m_p.maxLiftCos > 0.0f)
                    {   // lift cap (2026-11-15, Oracle recordings: pack cloaks above horizontal at a 10-11 m/s sprint): no particle higher than
                        // its rest distance from its column's pin at the cap angle allows (drop >= cos(cap) x rest distance)
                        const float pinY = m_pos[i % m_p.cols].y, minDrop = m_p.maxLiftCos * m_tether[i];
                        if (pinY - m_pos[i].y < minDrop) { m_pos[i].y = pinY - minDrop; ++n.liftCapHolds; }
                    }
                    Leash(i, t); Tether(i);
                }
                if (m_p.strainDamp > 0.0f) Damp(1.0f - powf(1.0f - m_p.strainDamp, h * 60.0f));
            }
            for (int i = 0; i < m_n; ++i)
                if (!Finite(m_pos[i]) || !Finite(m_prev[i])) { ++n.resetsNaN; SnapToRest(); break; }
        }

        int  Cols() const { return m_p.cols; }
        int  Rows() const { return m_p.rows; }
        int  Count() const { return m_n; }
        const V3& Pos(int r, int c) const { return m_pos[Idx(r, c)]; }
        const V3& Pos(int i) const { return m_pos[i]; }
        // moves one free particle (not row 0) by d after a step; its previous position stays, so the move also changes its
        // velocity, like any position constraint. Used by the driver's seam links between grids (2026-11-15). False = refused.
        bool Nudge(int i, const V3& d)
        {
            if (i < m_p.cols || i >= m_n || !Finite(d) || !(Len(d) < m_p.resetDistance)) return false;
            m_pos[i] += d; return true;
        }
        float RestTether(int i) const { return m_tether[i]; }
        GridClothCounters n;

    private:
        struct Link { int a, b; float rest; int kind; };   // kind 0 stretch, 1 bend, 2 shear (diagonals)
        int Idx(int r, int c) const { return r * m_p.cols + c; }
        static float Clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
        static bool Finite(const V3& v) { return v.x == v.x && v.y == v.y && v.z == v.z && fabsf(v.x) < 1e9f && fabsf(v.y) < 1e9f && fabsf(v.z) < 1e9f; }
        void AddLink(int a, int b, int kind)
        {
            if (m_numLinks >= MAX_LINKS) return;
            Link& l = m_links[m_numLinks++]; l.a = a; l.b = b; l.kind = kind; l.rest = Len(m_rest[a] - m_rest[b]);
        }
        void Solve(const Link& l)
        {
            const bool pa = l.a < m_p.cols, pb = l.b < m_p.cols;   // row 0 is pinned
            if (pa && pb) return;
            V3 d = m_pos[l.b] - m_pos[l.a];
            const float len = Len(d);
            if (len < 1e-6f) return;
            float k = Clamp01(l.kind == 1 ? m_p.bendStiff : (l.kind == 2 && m_p.shearStiff >= 0.0f) ? m_p.shearStiff : m_p.stretchStiff);
            if (l.kind == 1 && m_p.hemLoose > 0.0f) k *= 1.0f - m_p.hemLoose * HemWeight((l.a + l.b) / (2 * m_p.cols));
            const V3 corr = d * (k * (len - l.rest) / len);
            if (pa)      m_pos[l.b] -= corr;
            else if (pb) m_pos[l.a] += corr;
            else { m_pos[l.a] += corr * 0.5f; m_pos[l.b] -= corr * 0.5f; }
        }
        // internal damping: velocities live in pos - prev (Verlet). For each link, move both ends' velocities toward their
        // average by share k (pinned ends keep theirs and take no share). Damps folds ringing against each other, not the
        // swing of the whole cape (a rigid swing has almost no relative velocity between neighbours).
        void Damp(float k)
        {
            if (!(k > 0.0f)) return;
            for (int j = 0; j < m_numLinks; ++j)
            {
                const Link& l = m_links[j];
                const bool pa = l.a < m_p.cols, pb = l.b < m_p.cols;
                if (pa && pb) continue;
                const V3 va = m_pos[l.a] - m_prev[l.a], vb = m_pos[l.b] - m_prev[l.b];
                const float kk = m_p.hemLoose > 0.0f ? k * (1.0f - m_p.hemLoose * HemWeight((l.a + l.b) / (2 * m_p.cols))) : k;
                const V3 dv = (vb - va) * (0.5f * kk);
                if (pa)      m_prev[l.b] += dv * 2.0f;          // b moves toward a's velocity (prev up = velocity down)
                else if (pb) m_prev[l.a] -= dv * 2.0f;
                else { m_prev[l.a] -= dv; m_prev[l.b] += dv; }
            }
        }
        // anti-twist: see maxTwist. Rows are rotated about their own centre, around the axis from the top row's centre.
        void Untwist()
        {
            const int C = m_p.cols, R = m_p.rows;
            V3 c0(0, 0, 0); for (int c = 0; c < C; ++c) c0 += m_pos[c]; c0 = c0 * (1.0f / C);
            const V3 a0 = m_pos[C - 1] - m_pos[0];
            const float lim = m_p.maxTwist * 0.01745329f;
            for (int r = 1; r < R; ++r)
            {
                V3 cr(0, 0, 0); for (int c = 0; c < C; ++c) cr += m_pos[Idx(r, c)]; cr = cr * (1.0f / C);
                const V3 d = Norm(cr - c0, m_down);
                // 2026-11-15: a row folded ABOVE the pins (its axis points up) has no meaningful twist about that axis; turning it
                // "back" held the Drifter Coat's hip panel folded up (sandbox drag_frame3.ini: twist off 52 deg mean, on 122)
                if (Dot(d, m_down) < 0.0f) { ++n.twistSkips; continue; }
                V3 p0 = a0 - d * Dot(a0, d), pr = (m_pos[Idx(r, C - 1)] - m_pos[Idx(r, 0)]); pr = pr - d * Dot(pr, d);
                const float l0 = Len(p0), lr = Len(pr);
                if (l0 < 1e-5f || lr < 1e-5f) continue;
                p0 = p0 * (1.0f / l0); pr = pr * (1.0f / lr);
                float cs = Dot(p0, pr); if (cs > 1.0f) cs = 1.0f; if (cs < -1.0f) cs = -1.0f;
                const float ang = acosf(cs), allowed = lim * r / (float)(R - 1);
                if (!(ang > allowed)) continue;
                const V3 cx(p0.y * pr.z - p0.z * pr.y, p0.z * pr.x - p0.x * pr.z, p0.x * pr.y - p0.y * pr.x);
                const float rot = -(ang - allowed) * 0.5f * (Dot(cx, d) < 0.0f ? -1.0f : 1.0f);
                const float cr0 = cosf(rot), sr0 = sinf(rot);
                for (int c = 0; c < C; ++c)
                {   // Rodrigues about d through cr; position only (the turned-back part of the motion is not kept: it damps)
                    const int i = Idx(r, c);
                    const V3 v = m_pos[i] - cr;
                    const V3 kv(d.y * v.z - d.z * v.y, d.z * v.x - d.x * v.z, d.x * v.y - d.y * v.x);
                    m_pos[i] = cr + v * cr0 + kv * sr0 + d * (Dot(d, v) * (1.0f - cr0));
                }
                ++n.twistFixes;
            }
        }
        // 0 in the top third, rising smoothly to 1 at the hem: where the flutter and the hem looseness act
        float HemWeight(int r) const
        {
            if (m_p.rows < 2) return 0.0f;
            float x = (r / (float)(m_p.rows - 1) - 0.33f) / 0.67f;
            if (x <= 0.0f) return 0.0f; if (x > 1.0f) x = 1.0f;
            return x * x * (3.0f - 2.0f * x);
        }
        // the cloth's normal at a particle, from its neighbours (falls back to the back direction)
        V3 Normal(int r, int c) const
        {
            const int c0 = c > 0 ? c - 1 : c, c1 = c + 1 < m_p.cols ? c + 1 : c;
            const int r0 = r > 0 ? r - 1 : r, r1 = r + 1 < m_p.rows ? r + 1 : r;
            const V3 ac = m_pos[Idx(r, c1)] - m_pos[Idx(r, c0)], dn = m_pos[Idx(r1, c)] - m_pos[Idx(r0, c)];
            const V3 nn(ac.y * dn.z - ac.z * dn.y, ac.z * dn.x - ac.x * dn.z, ac.x * dn.y - ac.y * dn.x);
            return Norm(nn, m_back);
        }
        void Leash(int i, float t)
        {
            if (!(m_leash > 0.0f) || !m_tgtSet) return;
            const V3 tg = m_tgtPrev[i] + (m_tgt[i] - m_tgtPrev[i]) * t;
            const V3 d = m_pos[i] - tg; const float l = Len(d);
            if (l > m_leash && l > 1e-6f) { m_pos[i] = tg + d * (m_leash / l); ++n.leashClamps; }
        }
        void Collide(V3& p, int i = -1)
        {
            if (m_hasGround) { const float minY = m_groundY + m_p.particleRadius; if (p.y < minY) { p.y = minY; ++n.groundHits; } }
            for (int c = 0; c < m_numCaps; ++c)
            {
                const Capsule& cap = m_caps[c]; const CapsuleCull& x = m_capX[c];
                if (x.Far(p, cap.r + m_p.particleRadius)) continue;   // exact: outside the box it cannot touch (2026-11-08 cost cut)
                const V3& ab = x.ab;
                const float den = x.den;
                float t = den > 1e-8f ? Dot(p - cap.a, ab) / den : 0.0f;
                if (t < 0) t = 0; else if (t > 1) t = 1;
                const V3 q = cap.a + ab * t;
                V3 d = p - q;
                float minD = cap.r + m_p.particleRadius;
                const float l = Len(d);
                if (l >= minD) continue;
                if (m_capLeg[c]) ++n.legHard;
                else if (i >= 0 && m_tgtSet)
                {   // the modelled drape inside this capsule: don't push further out than the target sits from the axis
                    const V3 tg = m_tgt[i];
                    float tt = den > 1e-8f ? Dot(tg - cap.a, ab) / den : 0.0f; if (tt < 0) tt = 0; else if (tt > 1) tt = 1;
                    const float lt = Len(tg - (cap.a + ab * tt));
                    if (lt < minD) { minD = lt; ++n.capAllow; if (l >= minD) continue; }
                }
                ++n.capPushes; ++n.pushBySlot[c];   // c < m_numCaps <= MAX_CAPS = 24
                { const float dep = minD - l; n.depthBySlot[c] += dep; if (dep > n.depthMaxBySlot[c]) n.depthMaxBySlot[c] = dep; }   // 2026-11-14: depth, > 0 here
                V3 side = m_back;   // which side of the capsule the cloth belongs on
                if (m_capLeg[c] && m_backCape)
                {   // a leg (2026-11-11): its side AND above it. On a thigh raised forward, the wearer's front runs along the
                    // leg and picks no side, so the hem slid under the thigh and the knee came through. (side + up), minus
                    // its part along the leg: in front of a standing leg, on top of a raised one.
                    V3 pr = m_back - m_down; pr = pr - ab * (den > 1e-8f ? Dot(pr, ab) / den : 0.0f);
                    if (Len(pr) > 0.2f) { side = Norm(pr, m_back); ++n.legTop; }
                }
                const float fb = Dot(d, side);
                if (m_backCape && fb < 0.0f) { d = d - side * (2.0f * fb); ++n.frontToBack; }   // a back cape stays behind the body
                p = q + Norm(d, side) * minD;
            }
        }
        void Limits(V3& p, const V3& centre)
        {
            if (m_p.liftMargin >= 0.0f && p.y > centre.y + m_p.liftMargin) { p.y = centre.y + m_p.liftMargin; ++n.liftClamps; }
            if (m_p.frontMargin >= 0.0f)
            {
                const float behind = Dot(p - centre, m_back);   // < 0 = in front of the shoulder line
                if (behind < -m_p.frontMargin) { p += m_back * (-m_p.frontMargin - behind); ++n.frontClamps; }
            }
        }
        void Tether(int i)
        {
            const int c = i % m_p.cols;
            const V3 d = m_pos[i] - m_pos[c];
            const float l = Len(d), maxL = m_tether[i] * m_p.maxStretch;
            if (l > maxL && l > 1e-6f) { m_pos[i] = m_pos[c] + d * (maxL / l); ++n.tetherClamps; }
        }

        GridClothParams m_p;
        int  m_n;
        bool m_valid;
        V3   m_rest[MAX_N], m_pos[MAX_N], m_prev[MAX_N];
        float m_tether[MAX_N];
        V3   m_pin[MAX_COLS], m_pinPrev[MAX_COLS], m_down, m_back, m_ext;
        V3   m_velFast;     // the body velocity with the stride wobble smoothed out (0.15 s)
        V3   m_velSmooth;   // the cape's eased sense of the body's velocity (run-up)
        float m_phase;      // flutter wave phase
        Capsule m_caps[MAX_CAPS]; CapsuleCull m_capX[MAX_CAPS]; bool m_capLeg[MAX_CAPS];
        int  m_numCaps;
        bool m_hasGround;
        float m_groundY;
        Link m_links[MAX_LINKS];
        int  m_numLinks;
        bool m_pinsSet;
        bool m_backCape;    // SetBackCape
        float m_leash;      // SetLeash
        V3   m_tgt[MAX_N], m_tgtPrev[MAX_N]; float m_pull[MAX_N]; bool m_tgtSet;   // shape hold (SetTargets)
    };
}
