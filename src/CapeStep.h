// CapeStep.h - the rigged cape's per-frame step (UpdateCape's maths), Ogre-free. Author: PZA. GPLv3 or later.
//
// The hand-rigged cape route (a leaf.json rig_mesh with Rig Convention grids and chains: the Drifter's Poncho, the C1 test cape)
// moved here from ChainRig.cpp UpdateCape on 2026-11-17 so the plugin, the LEAF Sandbox and leafcore (LEAF on Meitou) run the same
// cape maths, the way BeadStep.h does for the beads. The user, 2026-11-17: "Yes, port the hand rig" (the Meitou poncho at a run
// "STILL just barely even flies up": Meitou ran the auto-rig, not the hand rig the user liked).
//
// What stays with the host: finding bones and reading their world places, the yoke's bone scaling, the coat measure (CoatExcess),
// weapon slots, the inertia blend, writing bone transforms, materials, logs. The host gives this file plain numbers and gets plain
// numbers back. Vector maths matches Ogre's operation for operation (beads::Rot / Inv; "/ s" is "* (1 / s)"), so the plugin's
// cape is bit for bit what it was before the move: tests\test_capestep.cpp runs the old code against this one.
//
// Order of one frame (as UpdateCape):
//   Frame -> Top / GearFor -> per grid: GridTargets, GridEnsure, GridTune, (host folds the push counters), GridColliders
//   -> per chain: StrandParams, ChainEnsure, ChainFeed -> (host: weapon colliders on the grids) -> StepAll -> ToMesh + CellLocals.
#pragma once
#include <math.h>
#include "BeadStep.h"     // V3, Capsule, CapKind (CK_*), beads::Q / Rot / Inv / Cross, GRAVITY_MPS2, UNITS_PER_METRE_MODEL
#include "CapeRig.h"      // caperig::Desc / ChainDesc / Xf / GearFit, Targets, ChainTargets, TorsoAnchor, HoldForWind, YokeScale
#include "GridCloth.h"
#include "Streamer.h"

namespace leaf
{
    namespace capestep
    {
        using beads::Q;

        // The settings the cape step reads (the plugin's g_settings fields of the same names; Settings.h has the defaults).
        struct Params
        {
            float capeDrag, liveDrag, capeGravity, liveWeight, capeInertia, capeBend, capeShear, capeDamp, capeMaxTwist; bool capeLimits;
            float capeFlutter, capeFlutterHz, capeFlutterGain;
            float capeFrontHold, capeFrontLeash, capeBackLeash, capeHoldWind;
            float capeBack, capePackBack; bool capePack;
            float capeOverArmour, capeOverMargin, capeOverMax, capeOverTop;
            float capeYoke, capeYokeMin, capeYokeMax;
            float strandGravity, strandDamp, strandAirDrag, strandMass, strandMaxBend, strandRootBend, strandStretch, strandHang, strandHold, strandHoldBody;
            // Settings.h defaults (liveWeight / liveDrag 1 = Liveliness 3)
            Params() : capeDrag(0.03f), liveDrag(1.0f), capeGravity(0.85f), liveWeight(1.0f), capeInertia(0.45f), capeBend(0.06f), capeShear(0.10f), capeDamp(0.10f), capeMaxTwist(45.0f), capeLimits(true),
                       capeFlutter(0.35f), capeFlutterHz(2.5f), capeFlutterGain(5.0f), capeFrontHold(0.4f), capeFrontLeash(0.5f), capeBackLeash(-1.0f), capeHoldWind(70.0f),
                       capeBack(0.9f), capePackBack(1.5f), capePack(false), capeOverArmour(0.35f), capeOverMargin(0.25f), capeOverMax(0.70f), capeOverTop(1.0f),
                       capeYoke(1.0f), capeYokeMin(0.8f), capeYokeMax(0.90f),
                       strandGravity(1.3f), strandDamp(0.08f), strandAirDrag(1.0f), strandMass(5.0f), strandMaxBend(20.0f), strandRootBend(50.0f), strandStretch(0.05f), strandHang(0.5f), strandHold(0.0f), strandHoldBody(0.15f) {}
        };

        // The character's model -> scene transform (the plugin's ModelToWorld): scene = p + q * (model * wpm).
        struct Pose { V3 p; Q q; };

        inline V3 Scale(const V3& v, float s) { const float inv = 1.0f / s; return V3(v.x * inv, v.y * inv, v.z * inv); }   // Ogre's v / s

        // ---------------------------------------------------------------- the cape frame
        // The wearer's frame: across (xw), up (upw), forward (fwd), and the shoulder line. Upright = the character node's frame;
        // lying (KO, ragdoll, carried: the torso pelvis -> neck tilted past 45 deg, back under 35) = from the bones (2026-11-03).
        struct Frame
        {
            V3 xw, upw, fwd, shA, shB;
            float tilt;       // torso tilt from upright (deg), -1 when not measured
            bool switched;    // lying changed this frame (the host logs it)
        };
        inline Frame CapeFrame(const Pose& m2w, float wpm, bool haveL, const V3& lUpper, bool haveR, const V3& rUpper,
                               bool haveTorso, const V3& pelvis, const V3& neck, bool& lying)
        {
            Frame o;
            o.shA = haveL ? lUpper : m2w.p; o.shB = haveR ? rUpper : m2w.p;
            o.fwd = beads::Rot(m2w.q, V3(0, 0, 1)); o.xw = beads::Rot(m2w.q, V3(1, 0, 0)); o.upw = V3(0, 1, 0);
            o.tilt = -1.0f; o.switched = false;
            if (!haveL || !haveR) { o.shA = m2w.p + V3(0, 15.5f * wpm, 0); o.shB = o.shA; }
            if (haveTorso && haveL && haveR)
            {
                V3 tu = neck - pelvis; const float tl = sqrtf(tu.x * tu.x + tu.y * tu.y + tu.z * tu.z);
                if (tl > 1e-3f)
                {
                    { const float inv = 1.0f / tl; tu = V3(tu.x * inv, tu.y * inv, tu.z * inv); }
                    o.tilt = acosf(tu.y < -1.0f ? -1.0f : (tu.y > 1.0f ? 1.0f : tu.y)) * 57.29578f;
                    const bool was = lying;
                    lying = lying ? o.tilt > 35.0f : o.tilt > 45.0f;
                    o.switched = lying != was;
                    if (lying)
                    {
                        V3 ax = o.shA - o.shB; const float al = sqrtf(ax.x * ax.x + ax.y * ax.y + ax.z * ax.z);
                        if (al > 1e-3f)
                        {
                            { const float inv = 1.0f / al; ax = V3(ax.x * inv, ax.y * inv, ax.z * inv); }
                            // +x is the wearer's left. 2026-12-25: it was the shoulder line turned to agree with the node's x, so a body lying
                            // the other way round than its heading (a ragdoll) got its back and front swapped: the cape lay on the chest.
                            const V3 fw = beads::Cross(ax, tu); const float fl = sqrtf(fw.x * fw.x + fw.y * fw.y + fw.z * fw.z);
                            if (fl > 1e-3f) { o.xw = ax; o.upw = tu; o.fwd = Scale(fw, fl); }
                        }
                    }
                    else
                    {   // 2026-12-25: upright, but the POSE turns the body away from its heading: front and back follow the shoulders. Up to 45 deg
                        // (walking, fighting, a twist) the heading alone, as before; from 90 deg the shoulders alone; eased in between.
                        const float hx = o.shA.x - o.shB.x, hz = o.shA.z - o.shB.z, hl = sqrtf(hx * hx + hz * hz);   // the left, flat; forward = left x up
                        const float nx = o.fwd.x, nz = o.fwd.z, nl = sqrtf(nx * nx + nz * nz);
                        if (hl > 0.5f * wpm && nl > 1e-3f)
                        {
                            const float fx = -hz / hl, fz = hx / hl, ux = nx / nl, uz = nz / nl;
                            const float ang = atan2f(uz * fx - ux * fz, ux * fx + uz * fz);      // about +y, from the heading to the shoulders' forward
                            const float w0 = (fabsf(ang) - 0.7853982f) / 0.7853982f;
                            if (w0 > 0.0f)
                            {
                                const float w = w0 < 1.0f ? w0 * w0 * (3.0f - 2.0f * w0) : 1.0f, t = ang * w, cs_ = cosf(t), sn = sinf(t);
                                const V3 fo = o.fwd, xo = o.xw;
                                o.fwd = V3(fo.x * cs_ + fo.z * sn, fo.y, fo.z * cs_ - fo.x * sn);
                                o.xw = V3(xo.x * cs_ + xo.z * sn, xo.y, xo.z * cs_ - xo.x * sn);
                            }
                        }
                    }
                }
            }
            return o;
        }
        // how far behind the shoulders a LOCAL cape hangs (a backpack adds CapePackBack with CapePack=1)
        inline float BackOff(const Params& P, bool packFit) { return P.capeBack + (packFit ? P.capePackBack : 0.0f); }
        // LOCAL rigs: the mesh origin, behind and above the shoulder line
        inline V3 Top(const Frame& f, float backOff, float wpm)
        {
            return (f.shA + f.shB) * 0.5f - f.fwd * (backOff * wpm) + f.upw * (0.5f * wpm);
        }

        // ---------------------------------------------------------------- over gear (BODY rigs)
        // A backpack pushes the back cells back, body armour pushes every cell out: at least CapeOverArmour, or the measured coat
        // (hull-fit torso - bare torso, from the host) + CapeOverMargin; capped at 4 and at CapeOverMax (the torso collider is then
        // made smaller by what the cap took off, never below the bare body: GridColliders).
        struct Gear
        {
            caperig::GearFit fit; float coat;     // coat: the measure used (-1 = none)
            float torsoShrink; bool capped; float overBeforeCap;
        };
        inline Gear GearFor(const Params& P, bool body, bool packFit, bool armourOn, float coat)
        {
            Gear g; g.coat = -1.0f; g.torsoShrink = 0.0f; g.capped = false; g.overBeforeCap = 0.0f;
            if (!body) return g;
            if (packFit) g.fit.pack = P.capePackBack;
            if (armourOn) g.fit.over = P.capeOverArmour;
            g.coat = coat;
            if (coat > 0.0f) { const float m = coat + P.capeOverMargin; if (m > g.fit.over) g.fit.over = m; }
            if (g.fit.over > 4.0f) g.fit.over = 4.0f;
            if (P.capeOverMax > 0.0f && g.fit.over > P.capeOverMax)
            { g.capped = true; g.overBeforeCap = g.fit.over; g.torsoShrink = g.fit.over - P.capeOverMax; g.fit.over = P.capeOverMax; }
            g.fit.top = P.capeOverTop;
            return g;
        }
        // The armour the yoke inflate assumes: the cells' push, at least CapeYokeMin; 0 unless the armour is in CapeYokeArmour
        // (listed = the list is empty or names it); capped at CapeYokeMax. The factor: caperig::YokeScale(YokeOver(...), CapeYoke).
        inline float YokeOver(const Params& P, float over, bool listed)
        {
            float y = over > 0.0f ? (over > P.capeYokeMin ? over : P.capeYokeMin) : 0.0f;
            if (y > 0.0f && !listed) y = 0.0f;
            if (P.capeYokeMax > 0.0f && y > P.capeYokeMax) y = P.capeYokeMax;
            return y;
        }

        // ---------------------------------------------------------------- grids
        // a model point riding the character, in scene space
        inline V3 ModelToScene(const Pose& m2w, const V3& m, float wpm) { return m2w.p + beads::Rot(m2w.q, m * wpm); }
        // a LOCAL rig's point in the cape frame, in scene space
        inline V3 LocalToScene(const V3& top, const Frame& f, const V3& o, float wpm) { return top + (f.xw * o.x + f.upw * o.y + f.fwd * o.z) * wpm; }

        // Every cell's target: BODY = riding its anchors over gear (row 0 = pins, the rest = shape-hold targets); LOCAL = the bind
        // grid in the cape frame. spread (optional, BODY): the grid turned toward its spread pose by spread->amount.
        inline void GridTargets(const caperig::Desc& R, bool body, const caperig::Xf* now, const caperig::GearFit& gear, const Pose& m2w, float wpm,
                                const V3& top, const Frame& f, V3* tgt, const caperig::Spread* spread = 0)
        {
            if (body)
            {
                V3 tm[caperig::MAX_CELLS]; caperig::Targets(R, now, tm, gear, spread);
                for (int i = 0; i < R.n; ++i) tgt[i] = ModelToScene(m2w, tm[i], wpm);
            }
            else for (int i = 0; i < R.n; ++i) tgt[i] = LocalToScene(top, f, R.rest[i], wpm);
        }
        // (Re)initialise the grid's solver at this scale; true when it did (the host logs "solver ready")
        inline bool GridEnsure(GridCloth& cl, bool& inited, float& lastWpm, const caperig::Desc& R, float wpm)
        {
            if (inited && !(fabsf(wpm - lastWpm) > 1e-4f * (wpm > 0 ? wpm : 1))) return false;
            V3 rest[caperig::MAX_CELLS];
            for (int i = 0; i < R.n; ++i) rest[i] = R.rest[i] * wpm;
            GridClothParams p;
            p.cols = R.cols; p.rows = R.rows;
            p.gravity = GRAVITY_MPS2 * UNITS_PER_METRE_MODEL * wpm;   // full gravity: cloth, not the floaty bead setting
            p.drag = 0.06f; p.particleRadius = 0.35f * wpm; p.maxStretch = 1.08f; p.iterations = 6; p.maxSubsteps = 16;
            p.resetDistance = 3.0f * UNITS_PER_METRE_MODEL * wpm;
            cl.Init(p, rest);
            cl.SetBackCape(R.side != caperig::SIDE_WRAP);
            inited = true; lastWpm = wpm;
            return true;
        }
        // What GridTune did with the shape hold (the host logs the back panel giving way to the wind).
        struct HoldUse { float hold, before, push; bool windEased; };
        // This frame's tuning, pins, hold targets, leash, wind and ground. capeHold = the cape's hold (CapeHold; auto 0 LOCAL /
        // 0.05 BODY); wind = the cape's wind push (the beads' world wind, an acceleration) x capeWind.
        inline HoldUse GridTune(GridCloth& cl, const caperig::Desc& R, bool body, float capeHold, const Params& P, float wpm, const Frame& f,
                                const V3* tgt, const V3& wind, float capeWind, bool ground, float groundY)
        {
            // a front panel is kept in FRONT: its "back" (the side push and the rest pose) is the wearer's front
            const V3 back = R.side == caperig::SIDE_FRONT ? f.fwd : V3(-f.fwd.x, -f.fwd.y, -f.fwd.z);
            cl.SetTuning(P.capeDrag * P.liveDrag, GRAVITY_MPS2 * P.capeGravity * P.liveWeight * UNITS_PER_METRE_MODEL * wpm);
            cl.SetShapeTuning(P.capeBend, P.capeInertia, P.capeLimits ? 0.5f * wpm : -1.0f,
                              (P.capeLimits && R.side == caperig::SIDE_BACK) ? 1.0f * wpm : -1.0f);   // front panels: the leash instead
            cl.SetFeelTuning(P.capeShear, P.capeDamp);
            cl.SetMaxTwist(P.capeMaxTwist);
            cl.SetMotionTuning(0.0f, P.capeFlutter, P.capeFlutterHz, 0.0f);   // 2026-11-15: flutter in game (wind or speed)
            cl.SetFlutterGain(P.capeFlutterGain);
            cl.SetPins(tgt, V3(0, -1, 0), back);
            // front panels hug the chest (CapeFrontHold / CapeFrontLeash); back grids: CapeBackLeash (off by default)
            const bool frontG = R.side == caperig::SIDE_FRONT;
            HoldUse h; h.hold = frontG && body ? P.capeFrontHold : capeHold; h.before = h.hold; h.push = 0.0f; h.windEased = false;
            if (!frontG && body && h.hold > 0.0f)
            {   // the back panel gives way to the wind (CapeHoldWind)
                h.push = sqrtf(wind.x * wind.x + wind.z * wind.z) * capeWind;
                h.hold = caperig::HoldForWind(h.hold, h.push, P.capeHoldWind);
                h.windEased = true;
            }
            cl.SetLeash(body ? (frontG ? P.capeFrontLeash : P.capeBackLeash) * wpm : -1.0f);
            if (h.hold > 0.0f || body)
            {   // shape hold toward the modelled drape (BODY rigs; also snaps start in the modelled shape)
                float pull[caperig::MAX_CELLS]; for (int i = 0; i < R.n; ++i) pull[i] = h.hold;
                cl.SetTargets(tgt, pull);
            }
            cl.SetExternalAccel(wind * capeWind);   // the cape catches more wind than beads (CapeWind)
            cl.SetGround(ground, groundY);
            return h;
        }
        // a thigh lifted forward (cos 35 deg from straight down): only then the leg pushes the cloth fully out (2026-11-11)
        inline bool ThighRaised(const Capsule& c)
        {
            const float dx = c.b.x - c.a.x, dy = c.b.y - c.a.y, dz = c.b.z - c.a.z, l = sqrtf(dx * dx + dy * dy + dz * dz);
            return l > 1e-4f && (-dy / l) < 0.82f;
        }
        // The body's capsules for this grid (CapePack=0: not the pack; the torso made smaller by the gear cap, never below the bare
        // body). slotKind / slotN: the CapKind of each collider slot as added (the host's per-body-part push counters).
        // torsoR (optional): the torso radius before / after the shrink, when one was shrunk (the host logs it).
        inline void GridColliders(GridCloth& cl, const Capsule* caps, const int* kind, const float* capBase, int n, bool useCaps, const Params& P,
                                  float torsoShrink, float wpm, signed char* slotKind, int& slotN, float* torsoR = 0)
        {
            slotN = 0;
            cl.ClearColliders();
            if (!useCaps) return;
            for (int i = 0; i < n; ++i)
            {
                if (!P.capePack && kind[i] == CK_PACK) continue;
                const int k = kind[i];
                Capsule cap = caps[i];
                if (k == CK_TORSO && torsoShrink > 0.0f)
                {
                    const float rr = cap.r - torsoShrink * wpm;
                    cap.r = rr > capBase[i] ? rr : capBase[i];
                    if (torsoR) { torsoR[0] = caps[i].r; torsoR[1] = cap.r; }
                }
                const int before = cl.NumColliders();
                cl.AddCollider(cap, (k == CK_LTHIGH || k == CK_RTHIGH) && ThighRaised(caps[i]));   // leg rule on a RAISED thigh only
                if (cl.NumColliders() > before && before < 24) { slotKind[before] = (signed char)k; slotN = before + 1; }
            }
        }

        // ---------------------------------------------------------------- per-grid feel and the spread (2026-11-28)
        // leaf.json tuning on a hand rig's grid (until now the hand-rig route took LEAF.ini at the player's Liveliness for every
        // cape; the Valkyrie's stiff wings flapped "around too much", user 2026-11-28). Given on top of the player's settings, as
        // the modder spec promises ("the player's Liveliness setting still applies on top"):
        //   stiffness s   bend >= 0.06 + 0.9 s, shear >= 0.10 + 0.8 s, shape hold >= 0.4 s^2 (s 0.85: bend 0.83, hold 0.29)
        //   looseness l   flutter x 2 l (0.5 = as the settings)
        //   max_swing     the twist cap, degrees
        //   gravity       x the cape's gravity;   wind_drag   x the drag and x the cape's wind push
        // spread: while the grid spreads, the hold moves toward holdSpread (default 0.5) by the amount, so the wing holds its pose.
        enum { FEEL_STIFF = 1, FEEL_LOOSE = 2, FEEL_DRAG = 4, FEEL_SWING = 8, FEEL_GRAVITY = 16 };
        struct GridFeel
        {
            unsigned has; float stiffness, looseness, windDrag, maxSwing, gravity;
            bool spread; V3 dir; float holdSpread;
            GridFeel() : has(0), stiffness(0.5f), looseness(0.5f), windDrag(1.0f), maxSwing(90.0f), gravity(1.0f), spread(false), dir(0, 0, 0), holdSpread(0.5f) {}
        };
        inline float Clamp01f(float v) { return v == v ? (v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v)) : 0.0f; }
        inline bool SpreadFin(const V3& v) { return v.x == v.x && v.y == v.y && v.z == v.z && fabsf(v.x) < 1e9f && fabsf(v.y) < 1e9f && fabsf(v.z) < 1e9f; }
        // P, hold and capeWind for one grid this frame (amount: the cape's spread amount, 0 without one)
        inline void ApplyFeel(Params& P, float& hold, float& capeWind, const GridFeel& g, float amount)
        {
            if (g.has & FEEL_STIFF)
            {
                const float s = Clamp01f(g.stiffness);
                const float b = 0.06f + 0.9f * s, sh = 0.10f + 0.8f * s, h = 0.4f * s * s;
                if (P.capeBend < b) P.capeBend = b;
                if (P.capeShear < sh) P.capeShear = sh;
                if (hold < h) hold = h;
            }
            if (g.has & FEEL_LOOSE) P.capeFlutter *= 2.0f * Clamp01f(g.looseness);
            if (g.has & FEEL_SWING)
            {   // Gemini 2026-11-29: a cap, never looser than the player's settings (like stiffness); 0 in P = no cap there
                const float d = g.maxSwing, m = (d == d && d > 0.0f) ? (d < 180.0f ? d : 180.0f) : 0.0f;
                if (m > 0.0f && (!(P.capeMaxTwist > 0.0f) || m < P.capeMaxTwist)) P.capeMaxTwist = m;
            }
            if (g.has & FEEL_GRAVITY) { const float m = g.gravity == g.gravity ? (g.gravity < 0.0f ? 0.0f : (g.gravity > 4.0f ? 4.0f : g.gravity)) : 1.0f; P.capeGravity *= m; }
            if (g.has & FEEL_DRAG) { const float m = g.windDrag == g.windDrag ? (g.windDrag < 0.0f ? 0.0f : (g.windDrag > 4.0f ? 4.0f : g.windDrag)) : 1.0f; P.capeDrag *= m; capeWind *= m; }
            if (g.spread && amount > 0.0f)
            {
                const float hs = Clamp01f(g.holdSpread), a = Clamp01f(amount);
                if (hs > hold) hold = hold + (hs - hold) * a;
                // 2026-11-29 (flight sandbox: the upper wings bent 16-27 deg, the lift limit held their tips at the pins 5,859 times in
                // a hover, 5,746 on a 0.2.0 run): past half open the cape limits (no lift over the pins, nothing in front of the
                // shoulders) step aside for a spreading grid; the hold carries the pose there. Below half the tip is under the pins
                // anyway, so the limits come back without a snap.
                if (a >= 0.5f) P.capeLimits = false;
            }
        }
        // The wearer's ground speed -> the spread amount: below fromMps folded, at fullMps and above fully spread, eased in and out
        // over easeS (a first-order lag, so a stop folds the wings back smoothly). dt <= 0 (paused) changes nothing; a jump of more
        // than 40 m/s (a teleport, a load) restarts the measure without moving the amount.
        // gameDt (2026-11-29, found writing the Gemini review brief): the GAME seconds since the last call, unscaled. The hosts give
        // the cloth a scaled / clamped dt (Meitou: game dt x the cloth speed cap, at most 0.1 s; the plugin: dt x ClothScale) while the
        // wearer still covers the full distance, so the speed must be measured over game time or it reads too high (wings open at a
        // walk at 5x speed or on a long frame). gameDt <= 0 / NaN = use dt (a host that has no separate game time).
        struct SpreadDrive
        {
            bool have; V3 last; float speed, amount; long teleports;
            SpreadDrive() : have(false), last(0, 0, 0), speed(0.0f), amount(0.0f), teleports(0) {}
        };
        struct SpreadSpec { float fromMps, fullMps, easeS; SpreadSpec() : fromMps(3.5f), fullMps(6.0f), easeS(0.4f) {} };
        inline float SpreadUpdate(SpreadDrive& d, const SpreadSpec& sp, const V3& pScene, float dtIn, float wpm, float gameDt = -1.0f)
        {
            const float dt = gameDt > 0.0f ? gameDt : dtIn;   // game time for the speed and the ease (see above); NaN gameDt -> dtIn
            if (!(wpm > 0.0f) || !(wpm < 1e6f) || !SpreadFin(pScene)) return d.amount;
            if (!(dt > 0.0f)) return d.amount;                                   // paused
            if (!(dt < 1.0f)) { d.last = pScene; d.have = true; return d.amount; }   // a hitch: restart the measure here (Gemini 2026-11-29:
                                                                                 // the old last made the next frame read a fake sprint)
            if (!d.have) { d.have = true; d.last = pScene; return d.amount; }
            const float dx = pScene.x - d.last.x, dz = pScene.z - d.last.z;
            d.last = pScene;
            const float mps = sqrtf(dx * dx + dz * dz) / (wpm * UNITS_PER_METRE_MODEL) / dt;
            if (!(mps == mps) || mps > 40.0f) { ++d.teleports; return d.amount; }
            d.speed += (mps - d.speed) * (1.0f - expf(-dt / 0.2f));            // the speed itself, smoothed over 0.2 s (footfalls)
            float lo = sp.fromMps, hi = sp.fullMps; if (!(hi > lo + 0.05f)) hi = lo + 0.05f;
            const float want = Clamp01f((d.speed - lo) / (hi - lo));
            const float tau = sp.easeS > 0.02f ? (sp.easeS < 30.0f ? sp.easeS : 30.0f) : 0.02f;   // +Inf would freeze the amount
            d.amount += (want - d.amount) * (1.0f - expf(-dt / tau));
            d.amount = Clamp01f(d.amount);
            return d.amount;
        }
        // Flight (2026-11-29, CapeRig.h FlightSpread): WASD's flight mode -> the pose weights (eased over easeS both ways) and the beat.
        // Hover beats hoverDeg each way at hoverHz; cruise beats cruiseDeg at cruiseHz, fading out between fadeFromMps and fadeToMps
        // (a boost glides); dive and the ground pose do not beat. Rates capped at 6 Hz (Meitou steps the cloth at 30 Hz: faster
        // beats alias), sizes at 45 deg. gameDt <= 0 (paused) changes nothing; a long frame eases at most 0.25 s.
        struct FlightSpec
        {
            float easeS, hoverHz, hoverDeg, cruiseHz, cruiseDeg, fadeFromMps, fadeToMps;
            FlightSpec() : easeS(0.3f), hoverHz(4.0f), hoverDeg(25.0f), cruiseHz(2.0f), cruiseDeg(8.0f), fadeFromMps(10.0f), fadeToMps(20.0f) {}
        };
        struct FlightDrive
        {
            caperig::FlightMix mix; float hz; int lastMode; long modeChanges;
            FlightDrive() : hz(0.0f), lastMode(caperig::FLY_GROUND), modeChanges(0) {}
        };
        inline float FlightRange(float v, float lo, float hi, float bad) { return v == v ? (v < lo ? lo : (v > hi ? hi : v)) : bad; }
        inline void FlightUpdate(FlightDrive& d, const FlightSpec& sp, int mode, float mps, float gameDt)
        {
            {   // a clean state even when nothing moves (junk weights -> 0..1, summing to 1; junk beat / phase -> 0)
                float s0 = 0.0f; for (int i = 0; i < 4; ++i) { float& w = d.mix.w[i]; if (!(w == w) || w < 0.0f) w = 0.0f; if (w > 1.0f) w = 1.0f; s0 += w; }
                if (s0 > 1e-6f) { for (int i = 0; i < 4; ++i) d.mix.w[i] /= s0; } else { d.mix.w[0] = 1.0f; d.mix.w[1] = d.mix.w[2] = d.mix.w[3] = 0.0f; }
                if (!(d.mix.flapDeg >= 0.0f && d.mix.flapDeg <= 45.0f)) d.mix.flapDeg = 0.0f;
                if (!(d.mix.phase >= 0.0f && d.mix.phase <= 6.2831853f)) d.mix.phase = 0.0f;
                if (!(d.hz >= 0.0f && d.hz <= 6.0f)) d.hz = 0.0f;
            }
            if (!(gameDt > 0.0f)) return;
            const float dt = gameDt < 0.25f ? gameDt : 0.25f;
            if (mode < caperig::FLY_GROUND || mode > caperig::FLY_GLIDE) mode = caperig::FLY_GROUND;
            if (mode != d.lastMode) { d.lastMode = mode; ++d.modeChanges; }
            // glide (2026-11-29, user "Yes, add glide": WASD's glider): the cruise pose without a beat
            const bool glide = mode == caperig::FLY_GLIDE; if (glide) mode = caperig::FLY_CRUISE;
            const float tau = FlightRange(sp.easeS, 0.02f, 10.0f, 0.3f), k = 1.0f - expf(-dt / tau);
            float sum = 0.0f;
            for (int i = 0; i < 4; ++i)
            {
                float& w = d.mix.w[i]; if (!(w == w) || w < 0.0f) w = 0.0f; if (w > 1.0f) w = 1.0f;
                w += ((i == mode ? 1.0f : 0.0f) - w) * k; sum += w;
            }
            if (sum > 1e-6f) { for (int i = 0; i < 4; ++i) d.mix.w[i] /= sum; } else { d.mix.w[0] = 1.0f; d.mix.w[1] = d.mix.w[2] = d.mix.w[3] = 0.0f; }
            const float lo = FlightRange(sp.fadeFromMps, 0.0f, 100.0f, 10.0f); float hi = FlightRange(sp.fadeToMps, 0.0f, 100.0f, 20.0f); if (!(hi > lo + 0.1f)) hi = lo + 0.1f;
            const float fade = mps == mps ? Clamp01f((hi - mps) / (hi - lo)) : 1.0f;
            const float wh = d.mix.w[caperig::FLY_HOVER], wc = glide ? 0.0f : d.mix.w[caperig::FLY_CRUISE] * fade;
            const float hzH = FlightRange(sp.hoverHz, 0.0f, 6.0f, 0.0f), hzC = FlightRange(sp.cruiseHz, 0.0f, 6.0f, 0.0f);
            // the beat's size eases like the poses (a glide <-> cruise switch keeps the weights, so it must not pop the beat in)
            const float wantDeg = wh * FlightRange(sp.hoverDeg, 0.0f, 45.0f, 0.0f) + wc * FlightRange(sp.cruiseDeg, 0.0f, 45.0f, 0.0f);
            d.mix.flapDeg += (wantDeg - d.mix.flapDeg) * k;
            if (!(d.mix.flapDeg > 1e-4f)) d.mix.flapDeg = 0.0f; if (d.mix.flapDeg > 45.0f) d.mix.flapDeg = 45.0f;
            d.hz = (wh + wc > 1e-6f) ? (wh * hzH + wc * hzC) / (wh + wc) : 0.0f;
            d.mix.phase += 6.2831853f * d.hz * dt;
            if (d.mix.phase > 6.2831853f) d.mix.phase = fmodf(d.mix.phase, 6.2831853f);
            if (!(d.mix.phase == d.mix.phase)) d.mix.phase = 0.0f;
        }
        // Flight air (2026-11-30, the user after flying with WASD & Controller Support: a LEAF cape "droops down due to gravity as it
        // was never wired up to recognize and react as if you're flying"). LEAF's cloth answers the body's motion in the body's frame
        // (the 2026-11-15 drag frame: no boards at a sprint), so at a steady 9-22 m/s it hangs as if standing. While the wearer flies or
        // glides, this is the air against the motion as a push (scene units / s^2) for the cloth's wind input: k x speed^2 (m/s^2),
        // capped at capG g, along -velocity (3D: a dive lifts the cloth, a climb presses it down), eased in and out over easeS. The
        // velocity is measured from the wearer's scene position (smoothed 0.15 s; a jump over 80 m/s is a teleport and is not
        // counted); the speed is the host's (WASD's) when given, else the measured one; when the position does not move with the
        // flight (an engine that moves only the visual), the air comes from the front (fwd). The cloth's own caps and hem guards
        // still hold. Not flying and eased out: zero, so a host passes nothing extra.
        struct FlightAirTrack
        {
            bool have; V3 last, vel, push; float weight; long teleports, steps;
            FlightAirTrack() : have(false), last(0, 0, 0), vel(0, 0, 0), push(0, 0, 0), weight(0.0f), teleports(0), steps(0) {}
        };
        struct FlightAirSpec { float k, capG, easeS; FlightAirSpec() : k(0.2f), capG(4.0f), easeS(0.4f) {} };
        inline V3 FlightAirPush(FlightAirTrack& t, const FlightAirSpec& sp, const V3& pScene, const V3& fwdIn, bool flying, float hostMps, float upm, float gameDt)
        {
            if (!(gameDt > 0.0f) || !(upm > 1e-4f && upm < 1e6f) || !SpreadFin(pScene)) return t.push;   // paused / junk: as last step
            const float dt = gameDt < 0.25f ? gameDt : 0.25f;
            if (!t.have || !(gameDt < 1.0f)) { t.have = true; t.last = pScene; }          // first step or a hitch: restart the measure here
            else
            {
                const V3 v = (pScene - t.last) * (1.0f / (gameDt * upm)); t.last = pScene;
                if (SpreadFin(v) && Len(v) < 80.0f) t.vel = t.vel + (v - t.vel) * (1.0f - expf(-dt / 0.15f));
                else ++t.teleports;
            }
            if (!SpreadFin(t.vel)) t.vel = V3(0, 0, 0);
            const float tau = FlightRange(sp.easeS, 0.02f, 10.0f, 0.4f);
            if (!(t.weight >= 0.0f && t.weight <= 1.0f)) t.weight = 0.0f;
            t.weight += ((flying ? 1.0f : 0.0f) - t.weight) * (1.0f - expf(-dt / tau));
            if (!(t.weight > 1e-4f)) { t.weight = 0.0f; t.push = V3(0, 0, 0); return t.push; }
            ++t.steps;
            const float meas = Len(t.vel);
            float spd = (flying && hostMps == hostMps && hostMps >= 0.0f) ? hostMps : meas;
            if (!(spd >= 0.0f)) spd = 0.0f; if (spd > 80.0f) spd = 80.0f;
            V3 dir;
            if (meas > 0.5f && meas >= 0.3f * spd) dir = t.vel * (-1.0f / meas);                // the air against the measured motion
            else { const float fl = Len(fwdIn); dir = (SpreadFin(fwdIn) && fl > 1e-4f) ? fwdIn * (-1.0f / fl) : V3(0, 0, -1); }   // from the front
            const float capA = FlightRange(sp.capG, 0.0f, 10.0f, 4.0f) * GRAVITY_MPS2, kk = FlightRange(sp.k, 0.0f, 10.0f, 0.2f);
            float a = kk * spd * spd; if (a > capA) a = capA;
            t.push = dir * (a * upm * t.weight);
            if (!SpreadFin(t.push)) t.push = V3(0, 0, 0);
            return t.push;
        }
        // Sail sway (2026-11-30, the user: the WASD glider "should be effected by LEAF. something very light that makes it look like
        // it's picking up some wind"). The glider's canopy is a rigid bone mesh (Meitou BoneMesh), so LEAF gives angles for its
        // turn instead of bending it: a slow breath in pitch (2 deg at full drive, 0.45 + 0.71 Hz, plus 1 deg of world-wind gust at
        // 1.3 Hz), a roll wander (1.5 deg, 0.33 + 0.9 Hz) and a trailing-edge flutter (1.2 deg per m/s of air + 0.4 per m/s of wind,
        // at most 10, at 2.5 Hz + 0.25 Hz per m/s, at most 6). drive = (air + wind / 2) / 8 m/s, at most 1.5. Pitch and roll ease
        // over 0.15 s, the flutter's size over 0.3 s, so nothing snaps. Caps: pitch 4, roll 3, edge 12 deg. Still air: all fade to 0.
        struct SailTrack
        {
            float phase[7]; float pitch, roll, edgeAmp, edge; long steps;
            SailTrack() : pitch(0.0f), roll(0.0f), edgeAmp(0.0f), edge(0.0f), steps(0) { for (int i = 0; i < 7; ++i) phase[i] = 0.37f * i; }
        };
        inline float SailClamp(float v, float c) { return v == v ? (v < -c ? -c : (v > c ? c : v)) : 0.0f; }
        // out3: pitch, roll, edge (degrees). gameDt <= 0 / NaN: the last angles again.
        inline void SailSwayStep(SailTrack& s, float airMps, float windMps, float gameDt, float* out3)
        {
            for (int i = 0; i < 7; ++i) if (!(s.phase[i] == s.phase[i]) || fabsf(s.phase[i]) > 100.0f) s.phase[i] = 0.0f;
            s.pitch = SailClamp(s.pitch, 4.0f); s.roll = SailClamp(s.roll, 3.0f);   // NaN -> 0, junk -> the cap
            if (!(s.edgeAmp >= 0.0f && s.edgeAmp <= 12.0f)) s.edgeAmp = 0.0f; s.edge = SailClamp(s.edge, 12.0f);
            if (gameDt > 0.0f)
            {
                const float dt = gameDt < 0.25f ? gameDt : 0.25f;
                const float air = FlightRange(airMps, 0.0f, 40.0f, 0.0f), wind = FlightRange(windMps, 0.0f, 40.0f, 0.0f);
                float drive = (air + 0.5f * wind) / 8.0f; if (drive > 1.5f) drive = 1.5f;
                static const float hz[7] = { 0.45f, 0.71f, 1.3f, 0.33f, 0.9f, 0.0f, 0.23f };
                for (int i = 0; i < 7; ++i) if (i != 5) { s.phase[i] += 6.2831853f * hz[i] * dt; if (s.phase[i] > 6.2831853f) s.phase[i] -= 6.2831853f; }
                const float pitchT = 2.0f * drive * (0.6f * sinf(s.phase[0]) + 0.4f * sinf(s.phase[1])) + 1.0f * (wind / 10.0f < 1.0f ? wind / 10.0f : 1.0f) * sinf(s.phase[2]);
                const float rollT = 1.5f * drive * (0.7f * sinf(s.phase[3]) + 0.3f * sinf(s.phase[4]));
                float ampT = 1.2f * air + 0.4f * wind; if (ampT > 10.0f) ampT = 10.0f; ampT *= 0.85f + 0.15f * sinf(s.phase[6]);
                float f = 2.5f + 0.25f * air; if (f > 6.0f) f = 6.0f;
                s.phase[5] += 6.2831853f * f * dt; if (s.phase[5] > 6.2831853f) s.phase[5] = fmodf(s.phase[5], 6.2831853f);
                const float k1 = 1.0f - expf(-dt / 0.15f), k2 = 1.0f - expf(-dt / 0.3f);
                s.pitch += (pitchT - s.pitch) * k1; s.roll += (rollT - s.roll) * k1; s.edgeAmp += (ampT - s.edgeAmp) * k2;
                s.pitch = SailClamp(s.pitch, 4.0f); s.roll = SailClamp(s.roll, 3.0f);
                if (!(s.edgeAmp >= 0.0f)) s.edgeAmp = 0.0f; if (s.edgeAmp > 12.0f) s.edgeAmp = 12.0f;
                s.edge = SailClamp(s.edgeAmp * sinf(s.phase[5]), 12.0f);
                ++s.steps;
            }
            out3[0] = s.pitch; out3[1] = s.roll; out3[2] = s.edge;
        }
        // ---------------------------------------------------------------- chains (cloth streamers, Streamer.h)
        inline StreamerParams StrandParams(const Params& P, const caperig::ChainDesc& R, float wpm)
        {
            StreamerParams sp;
            sp.gravity = GRAVITY_MPS2 * P.capeGravity * P.liveWeight * UNITS_PER_METRE_MODEL * wpm; sp.gravityScale = P.strandGravity;
            sp.damp = P.strandDamp; sp.airDrag = P.strandAirDrag; sp.tipMass = P.strandMass;
            sp.maxBend = P.strandMaxBend; sp.rootBend = P.strandRootBend; sp.maxStretch = P.strandStretch; sp.hangBias = P.strandHang;
            sp.hold = caperig::TorsoAnchor(R) ? P.strandHoldBody : P.strandHold;
            sp.particleRadius = 0.2f * wpm; sp.iterations = 6; sp.resetDistance = 3.0f * UNITS_PER_METRE_MODEL * wpm;
            return sp;
        }
        // (Re)initialise at this scale (true = it did: the host logs "solver ready"), else take the live tuning
        inline bool ChainEnsure(Streamer& sim, bool& inited, float& lastWpm, const caperig::ChainDesc& R, const StreamerParams& sp, float wpm)
        {
            if (!inited || fabsf(wpm - lastWpm) > 1e-4f * (wpm > 0 ? wpm : 1))
            {
                V3 rest[rig::MAX_CHAIN]; for (int k = 0; k < R.n; ++k) rest[k] = R.rest[k] * wpm;
                sim.Init(sp, rest, R.n); inited = true; lastWpm = wpm;
                return true;
            }
            sim.SetParams(sp);
            return false;
        }
        // One of the cape's grids, for the strands' cloth colliders (last frame's cloth).
        struct GridRef { const GridCloth* cloth; int rows, cols; bool inited; };
        // Link 01 pinned where it rides its anchor (BODY) or at its bind place in the cape frame (LOCAL); the hold's targets; the
        // wind as the air's velocity (push / air drag); the body's capsules; thin capsules along and across every grid (a strand
        // never sinks through the cape).
        inline void ChainFeed(Streamer& sim, const StreamerParams& sp, const caperig::ChainDesc& R, bool body, const caperig::Xf* now, const Pose& m2w,
                              float wpm, const V3& top, const Frame& f, const V3& wind, float capeWind, bool ground, float groundY,
                              const Capsule* caps, const int* kind, int n, bool useCaps, const Params& P, const GridRef* grids, int nGrids)
        {
            V3 tm[rig::MAX_CHAIN]; caperig::ChainTargets(R, body ? now : 0, tm);
            const V3 pin = body ? ModelToScene(m2w, tm[0], wpm) : LocalToScene(top, f, tm[0], wpm);
            // root direction: where link 01 -> 02 points riding its anchor (the bend limit's reference at the cuff)
            const V3 d01(tm[1].x - tm[0].x, tm[1].y - tm[0].y, tm[1].z - tm[0].z);
            const V3 rd = body ? beads::Rot(m2w.q, d01) : (f.xw * d01.x + f.upw * d01.y + f.fwd * d01.z);
            sim.SetAnchor(pin, rd);
            if (sp.hold > 0.0f)
            {
                V3 tw[rig::MAX_CHAIN];
                for (int k = 0; k < R.n; ++k) tw[k] = body ? ModelToScene(m2w, tm[k], wpm) : LocalToScene(top, f, tm[k], wpm);
                sim.SetTargets(tw);
            }
            else sim.SetTargets(0);
            sim.SetWind(sp.airDrag > 0.01f ? wind * (capeWind / sp.airDrag) : V3(0, 0, 0));
            sim.SetGround(ground, groundY);
            sim.ClearColliders();
            if (useCaps) for (int i = 0; i < n; ++i) { if (!P.capePack && kind[i] == CK_PACK) continue; sim.AddCollider(caps[i]); }
            for (int g = 0; g < nGrids; ++g)
            {
                const GridRef& G = grids[g]; if (!G.inited || !G.cloth || G.cloth->Count() == 0) continue;
                for (int cc = 0; cc < G.cols; ++cc) for (int rr = 0; rr + 1 < G.rows; ++rr)
                { Capsule k; k.a = G.cloth->Pos(rr, cc); k.b = G.cloth->Pos(rr + 1, cc); k.r = 0.15f * wpm; sim.AddCollider(k); }
                for (int rr = 0; rr < G.rows; ++rr) for (int cc = 0; cc + 1 < G.cols; ++cc)   // and across (no gaps between columns)
                { Capsule k; k.a = G.cloth->Pos(rr, cc); k.b = G.cloth->Pos(rr, cc + 1); k.r = 0.15f * wpm; sim.AddCollider(k); }
            }
        }

        // ---------------------------------------------------------------- back to the mesh
        // the solver's origin: BODY = the character node, LOCAL = the cape top
        inline V3 Origin(bool body, const Pose& m2w, const V3& top) { return body ? m2w.p : top; }
        // a solved scene point -> mesh space (then caperig::CellLocals / ChainLocals give the bone transforms)
        inline V3 ToMesh(const V3& w, const V3& org, const Q& qi, float wpm) { return Scale(beads::Rot(qi, w - org), wpm); }
    }
}
