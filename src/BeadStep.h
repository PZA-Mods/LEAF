// BeadStep.h - the bead strands' per-frame maths (Radiant Beads at the hip, Prayer Beads necklace), Ogre-free and Kenshi-free.
// ONE copy for the RE_Kenshi plugin (ChainRig.cpp), the LEAF Sandbox and LEAF on Meitou (leafcore): 2026-11-17, the user
// ("Do it now") on the Meitou beads package's ask, so all three run the same bead code instead of three copies.
// Author: PZA. Part of LEAF (GPLv3 or later).
//
// What lives here: the fallback body capsules (BodyCaps, was ChainRig's BuildBodyCapsules), the hang point's push out of the
// body (PushOut), the chain's set-up and tuning, the necklace's sizing, anchors, lift and targets, the physics step (wind, ground,
// colliders, chest carry, chain, spring with the chest's smoothed inertia), what is drawn (spring or chain, the frozen-frame
// offset, the Inertia fade's inputs) and the medallion's frame. What stays with the caller: reading bones and settings, the hull
// fit and the coat surface (they read worn meshes), the state rules and LOD rate, the wind source, the terrain, the Inertia call's
// log line, and putting the result on screen.
//
// Exactness: the plugin did this maths with Ogre::Vector3 / Quaternion. Vector3's operators are inline and do the same float
// operations in the same order as leaf::V3's (checked against Include/ogre/OgreVector3.h: + - * dot length, and a / s = a * (1/s)).
// Quaternion's rotate and inverse are compiled into OgreMain; Rot / Inv below are Ogre's published formulas, and the plugin
// compares them with Ogre's own for its first frames and logs any difference (ChainRig.cpp, "BeadStep check"). Every block keeps
// the plugin's statement order, so the plugin's numbers do not change.
#pragma once
#include <math.h>
#include "ChainSim.h"
#include "NecklaceShape.h"
#include "Inertia.h"

namespace leaf
{
    // ---------------------------------------------------------------- the beads' constants (were in ChainRig.h)
    // Hang point: an offset from the pelvis bone in the wearer's frame (+Z = FRONT, +Y = up), model units: the front of the hip.
    static const float HIP_X = 1.35f, HIP_Y = 0.80f, HIP_Z = 1.30f;
    static const int   BEAD_COUNT     = 9;       // beads below the hang point
    static const float BEAD_SPACING   = 0.145f;  // centre-to-centre (bead radius 0.07)
    static const float MEDALLION_GAP  = 0.10f;   // extra drop before the medallion
    static const float BEAD_RADIUS    = 0.07f;
    static const float STIFFNESS      = 0.0f;    // 0 = free rope
    static const float GRAVITY_MPS2   = 9.81f;
    static const float UNITS_PER_METRE_MODEL = 10.0f;   // model units per metre (pelvis ~ 9.96 high)
    // Fallback body capsules. Human radii in model units (~10 cm), measured against Kenshi's male/female skeletons; scaled per
    // character by the thigh length / HUMAN_THIGH_LENGTH and inflated by an armour-bulk guess from worn item weights. Thighs use
    // the LegThickness setting.
    static const float HUMAN_PELVIS_HEIGHT = 9.95f;
    static const float HUMAN_THIGH_LENGTH  = 4.47f;   // thigh->calf bone length (male 4.40, female 4.53)
    static const float TORSO_TOP_T = 0.4f;            // torso capsule top: 40% of the way Spine2 -> Neck
    static const float R_TORSO = 1.35f, R_PELVIS = 1.25f, R_CALF = 0.50f;
    static const float R_UPPERARM = 0.45f, R_FOREARM = 0.38f;
    static const float R_PACK = 1.2f, R_PACK_HALFWIDTH = 1.0f, R_PACK_UP = 0.9f;
    static const float ANCHOR_MARGIN = 0.10f;   // hang point sits this far outside the body
    static const float HULL_SKIN = 0.08f;       // HullFit: gap kept outside the fitted armour surface (model units, race-scaled)

    // Body bones used for the capsules (Kenshi's male / female skeletons, 3ds Max Biped names; both have all of these).
    enum BodyBone { BB_PELVIS, BB_SPINE1, BB_SPINE2, BB_NECK,
                    BB_LTHIGH, BB_LCALF, BB_LFOOT, BB_RTHIGH, BB_RCALF, BB_RFOOT,
                    BB_LUPPER, BB_LFORE, BB_LHAND, BB_RUPPER, BB_RFORE, BB_RHAND, BB_COUNT };
    // attachment layers (BeadLayer setting)
    enum { LAYER_IGNORE = -1, LAYER_SKIN = 0, LAYER_BELT = 1, LAYER_OVER = 2, LAYER_OUTERMOST = 3 };
    // Capsule kinds (stable ids, so fitted radii survive capsules being skipped for missing bones)
    enum CapKind { CK_TORSO, CK_PELVIS, CK_LTHIGH, CK_RTHIGH, CK_LCALF, CK_RCALF,
                   CK_LUPPER, CK_RUPPER, CK_LFORE, CK_RFORE, CK_PACK, CK_COUNT };

    namespace beads
    {
        enum { KIND_RADIANT = 1, KIND_PRAYER = 2 };
        enum { ACT_SIMULATE = 0, ACT_FREEZE = 1, ACT_HIDE = 2, ACT_RESET = 3 };   // = leaf::attach::Action (AttachState.h)

        // Armour bulk per slot (model units of extra capsule radius).
        struct Bulk
        {
            float body, legs, boots, shirt;
            bool  pack;
            Bulk() : body(0), legs(0), boots(0), shirt(0), pack(false) {}
        };

        // A rotation in Ogre's layout and convention (w, x, y, z).
        struct Q
        {
            float w, x, y, z;
            Q() : w(1), x(0), y(0), z(0) {}
            Q(float W, float X, float Y, float Z) : w(W), x(X), y(Y), z(Z) {}
        };
        inline V3 Cross(const V3& a, const V3& b) { return V3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
        // Ogre's Quaternion::operator*(Vector3) (the nVidia SDK form), operation for operation
        inline V3 Rot(const Q& q, const V3& v)
        {
            const V3 qv(q.x, q.y, q.z);
            V3 uv = Cross(qv, v), uuv = Cross(qv, uv);
            const float w2 = 2.0f * q.w;
            uv = V3(uv.x * w2, uv.y * w2, uv.z * w2);
            uuv = V3(uuv.x * 2.0f, uuv.y * 2.0f, uuv.z * 2.0f);
            return v + uv + uuv;
        }
        // Ogre's Quaternion::Inverse
        inline Q Inv(const Q& q)
        {
            const float n = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
            if (n > 0.0) { const float inv = 1.0f / n; return Q(q.w * inv, -q.x * inv, -q.y * inv, -q.z * inv); }
            return Q(0, 0, 0, 0);
        }

        // Settings the bead step reads (the plugin's g_settings fields of the same names; Settings.h has the defaults).
        struct Params
        {
            float drag, gravityScale, thighRadius;
            bool  legCollision, groundCollision, hullFit;
            int   beadLayer;
            float prayerHold, prayerLift, prayerWind, prayerGap;
            int   prayerModel;
            float prayerFreq, prayerDamp, prayerInertia, prayerCarry, prayerHang, prayerSoftMid, prayerSwingMax;
            Params() : drag(0.35f), gravityScale(0.85f), thighRadius(0.62f), legCollision(true), groundCollision(true), hullFit(true), beadLayer(LAYER_OVER),
                       prayerHold(6.0f), prayerLift(0.15f), prayerWind(0.1f), prayerGap(0.03f), prayerModel(2),
                       prayerFreq(2.0f), prayerDamp(0.35f), prayerInertia(0.15f), prayerCarry(0.85f), prayerHang(0.0f), prayerSoftMid(0.0f), prayerSwingMax(0.6f) {}
        };

        // The capsules of this frame, in the caller's arrays (the plugin's Rig fields).
        struct CapsOut
        {
            Capsule* caps; int* kind; float* base; float* fallback; int max;
        };
        struct Fit   // HullFit's per-kind radii (scene units, -1 = none) and the pelvis' forward shift
        {
            const float* r; const float (*rHalf)[2]; const float* shift; bool valid;
        };

        namespace detail
        {
            inline void Cap(const CapsOut& o, const Fit& fit, int& n, bool ok, int kind, const V3& a, const V3& b, float base, float bulk, float s, bool useFit, int half = -1)
            {
                if (!ok || n >= o.max || !(base > 0)) return;
                float rad = (base + bulk) * s;
                // a limb half uses its own fitted radius; without one, the whole limb's
                const float fr = (half >= 0 && fit.rHalf[kind][half] > 0) ? fit.rHalf[kind][half] : fit.r[kind];
                if (useFit && fr > 0)
                {
                    float f = fr + HULL_SKIN * s;
                    rad = f > base * s ? f : base * s;
                    if (rad > 3.0f * base * s) rad = 3.0f * base * s;
                }
                o.caps[n].a = a; o.caps[n].b = b; o.caps[n].r = rad;
                o.kind[n] = kind; o.base[n] = base * s; o.fallback[n] = (base + bulk) * s;
                ++n;
            }
            // a limb is two capsules (upper and lower half), so a flared hem only widens the half it hangs around
            inline void Limb(const CapsOut& o, const Fit& fit, int& n, bool ok, int kind, const V3& a, const V3& b, float base, float bulk, float s, bool useFit)
            {
                if (!ok) return;
                const V3 mid = (a + b) * 0.5f;
                Cap(o, fit, n, true, kind, a, mid, base, bulk, s, useFit, 0);
                Cap(o, fit, n, true, kind, mid, b, base, bulk, s, useFit, 1);
            }
        }

        // The fallback body capsules for this frame (scene space). P / have: the BB_* bones; pelvisY / feetY: the race guess
        // when the leg bones are missing; raceScale: in = last frame's, out = this frame's. Returns the capsule count.
        inline int BodyCaps(const V3* P, const bool* have, float worldPerModel, float pelvisY, float feetY, float& raceScale,
                            const Bulk& bulk, const Params& prm, const Fit& fit, const Q& charQ, const CapsOut& o)
        {
            using namespace detail;
            // Race size from thigh BONE LENGTH (pose-invariant). Pelvis height above the feet changed with crouching and
            // sitting, so the capsules "breathed".
            float race = raceScale;
            {
                float sum = 0; int cnt = 0;
                if (have[BB_LTHIGH] && have[BB_LCALF]) { sum += Len(P[BB_LCALF] - P[BB_LTHIGH]); ++cnt; }
                if (have[BB_RTHIGH] && have[BB_RCALF]) { sum += Len(P[BB_RCALF] - P[BB_RTHIGH]); ++cnt; }
                if (cnt) race = (sum / cnt) / (HUMAN_THIGH_LENGTH * worldPerModel);
                else     race = (pelvisY - feetY) / (HUMAN_PELVIS_HEIGHT * worldPerModel);   // no leg bones: old guess
            }
            if (!(race > 0.5f)) race = 0.5f;
            if (race > 2.0f) race = 2.0f;
            raceScale = race;
            const float s = race * worldPerModel;
            // layers: the weight guess only counts slots at or below BeadLayer (skin: none, belt: no body armour, backpack only
            // at outermost)
            Bulk kb = bulk;
            if (prm.beadLayer <= LAYER_SKIN) kb = Bulk();
            if (prm.beadLayer <= LAYER_BELT) kb.body = 0.0f;
            if (prm.beadLayer < LAYER_OUTERMOST) kb.pack = false;
            const Bulk& k = kb;
            const float leg = prm.thighRadius;
            int n = 0;
            const bool useFit = prm.hullFit && fit.valid;
            // torso: Spine1 up to upper-chest height (40% from Spine2 to the neck)
            Cap(o, fit, n, have[BB_SPINE1] && have[BB_SPINE2] && have[BB_NECK], CK_TORSO, P[BB_SPINE1],
                P[BB_SPINE2] + (P[BB_NECK] - P[BB_SPINE2]) * TORSO_TOP_T, R_TORSO, k.body + k.shirt, s, useFit);
            // pelvis: across the hip joints; the fitted pelvis can sit forward or back of them
            {
                const V3 ps = (useFit && fit.r[CK_PELVIS] > 0) ? Rot(charQ, V3(0.0f * fit.shift[CK_PELVIS], 0.0f * fit.shift[CK_PELVIS], 1.0f * fit.shift[CK_PELVIS])) : V3(0, 0, 0);
                Cap(o, fit, n, have[BB_LTHIGH] && have[BB_RTHIGH], CK_PELVIS, P[BB_LTHIGH] + ps, P[BB_RTHIGH] + ps, R_PELVIS, k.body + k.legs, s, useFit);
            }
            Limb(o, fit, n, have[BB_LTHIGH] && have[BB_LCALF], CK_LTHIGH, P[BB_LTHIGH], P[BB_LCALF], leg, k.legs, s, useFit);
            Limb(o, fit, n, have[BB_RTHIGH] && have[BB_RCALF], CK_RTHIGH, P[BB_RTHIGH], P[BB_RCALF], leg, k.legs, s, useFit);
            Limb(o, fit, n, have[BB_LCALF] && have[BB_LFOOT], CK_LCALF, P[BB_LCALF], P[BB_LFOOT], R_CALF, k.legs * 0.5f + k.boots, s, useFit);
            Limb(o, fit, n, have[BB_RCALF] && have[BB_RFOOT], CK_RCALF, P[BB_RCALF], P[BB_RFOOT], R_CALF, k.legs * 0.5f + k.boots, s, useFit);
            Limb(o, fit, n, have[BB_LUPPER] && have[BB_LFORE], CK_LUPPER, P[BB_LUPPER], P[BB_LFORE], R_UPPERARM, k.body * 0.6f + k.shirt, s, useFit);
            Limb(o, fit, n, have[BB_RUPPER] && have[BB_RFORE], CK_RUPPER, P[BB_RUPPER], P[BB_RFORE], R_UPPERARM, k.body * 0.6f + k.shirt, s, useFit);
            Limb(o, fit, n, have[BB_LFORE] && have[BB_LHAND], CK_LFORE, P[BB_LFORE], P[BB_LHAND], R_FOREARM, k.body * 0.4f, s, useFit);
            Limb(o, fit, n, have[BB_RFORE] && have[BB_RHAND], CK_RFORE, P[BB_RFORE], P[BB_RHAND], R_FOREARM, k.body * 0.4f, s, useFit);
            // backpack: a wide capsule across the back, above Spine2 (not fitted: packs share Spine2 with coats)
            if (k.pack && have[BB_SPINE2])
            {
                const V3 back = P[BB_SPINE2] + Rot(charQ, V3(0, R_PACK_UP, -(R_TORSO + k.body + R_PACK * 0.8f)) * s);
                const V3 side = Rot(charQ, V3(R_PACK_HALFWIDTH, 0, 0) * s);
                Cap(o, fit, n, true, CK_PACK, back - side, back + side, R_PACK, 0.0f, s, false);   // useFit false: the fit is not read
            }
            return n;
        }

        // Keep p at least cap.r + margin from the capsule's segment.
        inline void PushOut(V3& p, const Capsule& cap, float margin)
        {
            const V3 a = cap.a, b = cap.b;
            const V3 ab = b - a;
            const float d2 = Dot(ab, ab);
            float t = d2 > 1e-8f ? Dot(p - a, ab) / d2 : 0.0f;
            if (t < 0) t = 0; else if (t > 1) t = 1;
            const V3 closest = a + ab * t;
            const V3 d = p - closest;
            const float minD = cap.r + margin;
            const float l = Len(d);
            if (l < minD) p = closest + (l > 1e-6f ? d * (1.0f / l) : V3(0, 0, 1)) * minD;
        }
        // The hang point sits ON the body: outside the torso and pelvis capsules (the Radiant only; the necklace's pins are its
        // home shape's ends)
        inline void PushHangPoint(V3& hip, int kind, const Params& prm, const Capsule* caps, const int* capKind, int numCaps, float worldPerModel)
        {
            if (!prm.legCollision || kind == KIND_PRAYER) return;
            for (int i = 0; i < numCaps; ++i)
                if (capKind[i] == CK_TORSO || capKind[i] == CK_PELVIS) PushOut(hip, caps[i], ANCHOR_MARGIN * worldPerModel);
        }

        // ---------------------------------------------------------------- the chain
        inline void InitChain(Chain& c, int kind, float worldPerModel, const Params& prm)
        {
            ChainParams p;
            p.count          = kind == KIND_PRAYER ? necklace::N : BEAD_COUNT + 1;   // + the pinned hang point(s)
            p.spacing        = BEAD_SPACING * worldPerModel;
            p.gravity        = GRAVITY_MPS2 * UNITS_PER_METRE_MODEL * worldPerModel;
            p.drag           = prm.drag;
            p.stiffness      = STIFFNESS;
            p.particleRadius = BEAD_RADIUS * worldPerModel;
            p.resetDistance  = 3.0f * UNITS_PER_METRE_MODEL * worldPerModel;   // 3 m jump = teleport
            c.Init(p);
        }
        inline void Tune(Chain& c, float worldPerModel, const Params& prm)
        {
            c.SetTuning(prm.drag, GRAVITY_MPS2 * prm.gravityScale * UNITS_PER_METRE_MODEL * worldPerModel);
        }
        // The necklace's link length follows this wearer's spine (races, bodies): the chain is re-made once. Returns the link.
        inline float SizeNecklace(Chain& c, const necklace::Frame& nf, float worldPerModel, const Params& prm)
        {
            ChainParams p;
            p.count = necklace::N; p.spacing = necklace::SPACING * nf.scale;
            p.gravity = GRAVITY_MPS2 * UNITS_PER_METRE_MODEL * worldPerModel; p.drag = prm.drag; p.stiffness = 0.0f;
            p.particleRadius = BEAD_RADIUS * worldPerModel; p.resetDistance = 3.0f * UNITS_PER_METRE_MODEL * worldPerModel;
            c.Init(p);
            return p.spacing;
        }
        // The rest direction: the Radiant hangs straight down; the necklace down AND forward (55 deg toward the front), so it
        // starts over the chest, never draped behind the neck.
        inline V3 RestDir(int kind, const necklace::Frame& nf)
        {
            return kind == KIND_PRAYER ? Norm(nf.U * -0.819f + nf.F * 0.573f, V3(0, -1, 0)) : V3(0, -1, 0);
        }
        inline void Anchor(Chain& c, int kind, const necklace::Frame& nf, const V3& hip, const V3& pinB)
        {
            c.SetAnchor(hip, RestDir(kind, nf));
            c.SetEndAnchor(kind == KIND_PRAYER, pinB);
        }

        // The necklace's lift over what is worn on the chest: this frame's torso capsule radius minus the bare body's (hull fit
        // or armour bulk), capped at 15 cm; over clothing PrayerLift more (a coat's lapels stand off the chest), on bare skin none.
        inline float NecklaceLift(const Capsule* caps, const int* capKind, const float* capBase, int numCaps, float worldPerModel, const Params& prm)
        {
            float lift = 0.0f;
            for (int i = 0; i < numCaps; ++i) if (capKind[i] == CK_TORSO) { const float d = caps[i].r - capBase[i]; if (d > lift) lift = d; }
            if (lift > 1.5f * worldPerModel) lift = 1.5f * worldPerModel;   // guard: never more than 15 cm
            if (lift > 0.02f * worldPerModel) lift += prm.prayerLift * worldPerModel;
            return lift;
        }
        // Each bead's outward normal (the chest frame's "out" at its spot).
        inline void NecklaceNormals(const necklace::Frame& nf, V3* n)
        {
            for (int i = 0; i < necklace::N; ++i) n[i] = necklace::Out(nf, i);
        }
        // Every bead pulled toward its spot on Kenshi's V, lifted (one lift, or per bead over the coat's own surface: surf[] in
        // model units from the hull fit), never behind it. home[]: the bare spots skinned like Kenshi's necklace (skinned), else
        // the chest frame's. Sets the chain's spacing (the lifted V is longer), anchors and targets; t[] / liftI[] out.
        inline void NecklaceTargets(Chain& c, const necklace::Frame& nf, bool skinned, const V3* home, const V3* n, float lift,
                                    bool perBead, const float* surf, float worldPerModel, const Params& prm, V3* t, float* liftI)
        {
            for (int i = 0; i < necklace::N; ++i)
            {
                float l = lift;
                if (perBead)
                {
                    l = (surf[i] + BEAD_RADIUS + prm.prayerGap) * worldPerModel;
                    if (l < 0.0f) l = 0.0f;
                    if (l > 1.5f * worldPerModel) l = 1.5f * worldPerModel;   // guard: never more than 15 cm
                }
                liftI[i] = l;
                t[i] = skinned ? home[i] + n[i] * l : necklace::Home(nf, i, l);
            }
            {   // the lifted V is longer than the bare one: the links follow it, or the beads can't reach their spots
                const float sp = necklace::SpacingFor(t);
                if (fabsf(sp - c.Spacing()) > 0.005f * sp) c.SetSpacing(sp);
            }
            c.SetAnchor(t[0], Norm(nf.U * -0.819f + nf.F * 0.573f, V3(0, -1, 0)));
            c.SetEndAnchor(true, t[necklace::N - 1]);
            c.SetTargets(true, t, n, necklace::N, prm.prayerHold);
        }

        // ---------------------------------------------------------------- the step
        // The necklace's per-wearer memory beside its chain (the plugin keeps these in Rig::nk).
        struct Neck
        {
            necklace::Spring spring; V3 tgt[necklace::N], nrm[necklace::N]; bool tgtValid;
            necklace::Frame prevFrame; bool havePrev;
            V3 chestO, chestV, chestA; int chestHave;   // the chest (Neck) motion, smoothed over ~0.08 s (PrayerInertia)
            Neck() : tgtValid(false), havePrev(false), chestHave(0) {}
        };
        // A reset or a freeze before the first step: the chain hangs at rest from THIS hang point (a frozen or held frame right
        // after shifts the beads by the distance walked since the last real step otherwise).
        inline void SnapAt(Chain& c, V3& hipAtStep, bool& haveHipAtStep, const V3& hip)
        {
            c.SnapToRest();
            hipAtStep = hip; haveHipAtStep = true;
        }
        // A chain that has never stepped holds no positions: only a step snaps it to rest. A frame that will not step it
        // (frozen, the game paused, an LOD-skipped frame) must hang it at rest from the hip first (SnapAt), or it is drawn at
        // the space's origin (2026-11-09 freeze case; 2026-11-17 paused / skipped case, found by the Meitou port).
        inline bool NeedsFirstSnap(bool haveHipAtStep, float chainDt) { return !haveHipAtStep && !(chainDt > 0.0f); }
        struct StepIn
        {
            int kind; int action;               // KIND_*, ACT_* (hide is the caller's: nothing to step)
            float chainDt;                      // the chain's time step (0: frozen / skipped by the LOD rate)
            V3 hip;                             // the hang point (necklace: its first pin)
            float gx, gz;                       // the apparent wind's push on a bead (scene units / s^2)
            float groundY;                      // the ground line: min(terrain, feet), lower in bed
            bool neckInit; const necklace::Frame* neckFrame;
            float worldPerModel;
        };
        struct StepOut { bool carried, stepped; };
        // Wind, ground, colliders (the Radiant: every capsule; the necklace: the arms only), the chest carry, the chain step and
        // the necklace's spring with the chest's smoothed acceleration.
        inline StepOut Physics(Chain& c, Neck& nk, V3& hipAtStep, bool& haveHipAtStep, const StepIn& in, const Params& prm,
                               const Capsule* caps, const int* capKind, int numCaps)
        {
            StepOut out; out.carried = false; out.stepped = false;
            const float worldPerModel = in.worldPerModel, chainDt = in.chainDt;
            // the necklace: heavy stone beads lying on the chest - only a tenth of the bead wind (PrayerWind)
            if (in.kind == KIND_PRAYER) c.SetExternalAccel(V3(in.gx, 0, in.gz) * prm.prayerWind);
            else c.SetExternalAccel(V3(in.gx, 0, in.gz));
            c.SetGround(prm.groundCollision, in.groundY);
            c.ClearColliders();
            if (prm.legCollision)
                for (int i = 0; i < numCaps; ++i)
                {   // the necklace collides with the arms only: its home shape keeps it on the chest (the torso hull pushed it up)
                    if (in.kind == KIND_PRAYER && !(capKind[i] == CK_LUPPER || capKind[i] == CK_RUPPER || capKind[i] == CK_LFORE || capKind[i] == CK_RFORE)) continue;
                    c.AddCollider(caps[i]);
                }
            if (in.action == ACT_RESET) nk.havePrev = false;
            if (in.kind == KIND_PRAYER && in.neckInit && chainDt > 0.0f && in.neckFrame->ok)
            {   // PrayerCarry: the necklace rides with the chest; only (1 - share) of the chest's own motion reaches the swing
                const necklace::Frame& a = nk.prevFrame; const necklace::Frame& cf = *in.neckFrame;
                if (nk.havePrev && prm.prayerCarry > 0.0f &&
                    (nk.spring.Carry(a.origin, a.S, a.U, a.F, cf.origin, cf.S, cf.U, cf.F, 1.0f), true) &&   // springs: glued, inertia below
                    c.CarryFrames(a.origin, a.S, a.U, a.F, cf.origin, cf.S, cf.U, cf.F, prm.prayerCarry))
                    out.carried = true;
                nk.prevFrame = cf; nk.havePrev = true;
            }
            if (chainDt > 0.0f) { c.Step(chainDt); hipAtStep = in.hip; haveHipAtStep = true; out.stepped = true; }
            if (in.kind == KIND_PRAYER && nk.tgtValid && (chainDt > 0.0f || !nk.spring.valid))
            {   // the chest's acceleration, smoothed: velocity and acceleration each averaged over ~0.08 s, capped at 3 g (Kenshi
                // moves the body unevenly from frame to frame: only a smooth acceleration may reach the beads)
                V3 inertia(0, 0, 0);
                if (chainDt > 0.0f && in.neckFrame->ok)
                {
                    const V3 o = in.neckFrame->origin;
                    const float al = 1.0f - expf(-chainDt / 0.08f);
                    if (nk.chestHave >= 1)
                    {
                        const V3 v = (o - nk.chestO) * (1.0f / chainDt);
                        const V3 vPrev = nk.chestV;
                        nk.chestV = nk.chestHave >= 2 ? nk.chestV + (v - nk.chestV) * al : v;
                        if (nk.chestHave >= 2) nk.chestA = nk.chestA + ((nk.chestV - vPrev) * (1.0f / chainDt) - nk.chestA) * al;
                        if (nk.chestHave < 3) ++nk.chestHave;
                    }
                    else { nk.chestA = V3(0, 0, 0); nk.chestHave = 1; }
                    nk.chestO = o;
                    const float cap = 3.0f * GRAVITY_MPS2 * UNITS_PER_METRE_MODEL * worldPerModel, la = Len(nk.chestA);
                    if (!(la == la)) { nk.chestA = V3(0, 0, 0); nk.chestHave = 0; }
                    else if (la > cap) nk.chestA = nk.chestA * (cap / la);
                    if (nk.chestHave >= 3) inertia = nk.chestA * -prm.prayerInertia;
                }
                if (in.action == ACT_RESET) nk.chestHave = 0;
                necklace::Spring::Hang hang;   // PrayerHang / SoftMid / SwingMax: gravity relative to the chest's own lean
                if (in.neckFrame->ok && prm.prayerHang > 0.0f)
                {
                    const float G = GRAVITY_MPS2 * UNITS_PER_METRE_MODEL * worldPerModel;
                    hang.accel = (in.neckFrame->U - V3(0, 1, 0)) * (G * prm.prayerHang);
                }
                hang.softMid = prm.prayerSoftMid; hang.maxOffMid = prm.prayerSwingMax * worldPerModel;
                nk.spring.Step(nk.tgt, nk.nrm, chainDt, prm.prayerFreq, prm.prayerDamp, V3(in.gx, 0, in.gz) * prm.prayerWind + inertia,
                               0.6f * worldPerModel, 3.0f * UNITS_PER_METRE_MODEL * worldPerModel, hang);
            }
            return out;
        }

        // What is drawn: the spring model once it has run (PrayerModel=2), else the chain; frozen / skipped frames follow the
        // hang point rigidly (drawOff, never left behind a walking wearer). rel[] = the drawn points in the wearer's frame for
        // the Inertia fade (model units); snapped / cause = why a fade should start.
        enum { CAUSE_NONE = 0, CAUSE_RESET, CAUSE_MODEL_SWITCH, CAUSE_CHAIN_JUMP, CAUSE_SPRING_JUMP };
        struct DrawMemo { long chainSnapsSeen, springResetsSeen; int useSpringLast; DrawMemo() : chainSnapsSeen(0), springResetsSeen(0), useSpringLast(-1) {} };
        struct Drawn
        {
            V3 p[blend::MAXP]; int n;            // drawn points (world, before drawOff)
            V3 rel[blend::MAXP];                 // the same in the wearer's frame (model units), for the fade
            V3 drawOff; bool useSpring, snapped; int cause;
        };
        inline void DrawPrep(const Chain& c, const Neck& nk, DrawMemo& ds, int kind, int action, float chainDt, const V3& hip,
                             const V3& hipAtStep, bool haveHipAtStep, const Q& nodeQ, float worldPerModel, const Params& prm, Drawn& d)
        {
            d.useSpring = kind == KIND_PRAYER && prm.prayerModel == 2 && nk.spring.valid && c.Count() == necklace::N;
            d.drawOff = (chainDt > 0.0f || !haveHipAtStep) ? V3(0, 0, 0) : (hip - hipAtStep);
            d.n = c.Count() < blend::MAXP ? c.Count() : blend::MAXP;
            for (int i = 0; i < d.n; ++i) d.p[i] = d.useSpring ? nk.spring.p[i] : c.Pos(i);
            const bool rs = action == ACT_RESET, cs = !d.useSpring && c.Snaps() != ds.chainSnapsSeen,
                       ss = d.useSpring && nk.spring.resets != ds.springResetsSeen, ms = ds.useSpringLast >= 0 && ds.useSpringLast != (d.useSpring ? 1 : 0);
            ds.chainSnapsSeen = c.Snaps(); ds.springResetsSeen = nk.spring.resets; ds.useSpringLast = d.useSpring ? 1 : 0;
            const Q qi = Inv(nodeQ);
            for (int i = 0; i < d.n; ++i) d.rel[i] = Rot(qi, d.p[i] + d.drawOff - hip) * (1.0f / worldPerModel);
            d.snapped = rs || cs || ss || ms;
            d.cause = rs ? CAUSE_RESET : (ms ? CAUSE_MODEL_SWITCH : (cs ? CAUSE_CHAIN_JUMP : CAUSE_SPRING_JUMP));
        }
        // after the fade: the drawn points from rel[] (only while a fade runs)
        inline void DrawFinish(Drawn& d, bool fading, const V3& hip, const Q& nodeQ, float worldPerModel)
        {
            if (!fading) return;
            for (int i = 0; i < d.n; ++i) d.p[i] = Rot(nodeQ, d.rel[i] * worldPerModel) + hip - d.drawOff;
        }

        // The medallion: below the last bead (the necklace: below the V's bottom, down the chest), hanging along -Y, facing the
        // wearer's front / back. Axes are the columns of its world rotation (Ogre's Quaternion::FromAxes takes them).
        struct Medallion { V3 pos, x, y, z; V3 last, down; };
        inline Medallion MedallionFrame(const Drawn& d, int kind, int nBeads, int chainCount, const necklace::Frame& nf, const Q& nodeQ, float worldPerModel)
        {
            Medallion m;
            V3 last = d.p[nBeads] + d.drawOff, prev = d.p[nBeads - 1] + d.drawOff;
            V3 down = Norm(last - prev, V3(0, -1, 0));
            if (kind == KIND_PRAYER)
            {   // the V's bottom (between its two lowest particles); the medallion hangs down the chest (-U of the chest frame)
                const int mid = chainCount / 2;
                last = (d.p[mid - 1] + d.p[mid]) * 0.5f + d.drawOff;
                down = Norm(nf.U * -1.0f, V3(0, -1, 0));
            }
            const V3 yAxis = V3(-down.x, -down.y, -down.z);                   // medallion mesh hangs along -Y
            V3 zAxis = Rot(nodeQ, V3(0, 0, 1));                               // keep it facing the wearer's front/back
            zAxis = zAxis - yAxis * Dot(zAxis, yAxis);
            if (Dot(zAxis, zAxis) < 1e-6f) zAxis = V3(0, 0, 1);
            {   // Ogre's Vector3::normalise
                const float l = sqrtf(zAxis.x * zAxis.x + zAxis.y * zAxis.y + zAxis.z * zAxis.z);
                if (l > 0.0f) { const float inv = 1.0f / l; zAxis = V3(zAxis.x * inv, zAxis.y * inv, zAxis.z * inv); }
            }
            m.x = Cross(yAxis, zAxis); m.y = yAxis; m.z = zAxis;
            m.last = last; m.down = down;
            m.pos = last + down * (MEDALLION_GAP * worldPerModel);
            return m;
        }
    }
}
