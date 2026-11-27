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
                        V3 ax = o.shB - o.shA; const float al = sqrtf(ax.x * ax.x + ax.y * ax.y + ax.z * ax.z);
                        if (al > 1e-3f)
                        {
                            { const float inv = 1.0f / al; ax = V3(ax.x * inv, ax.y * inv, ax.z * inv); }
                            if (ax.x * o.xw.x + ax.y * o.xw.y + ax.z * o.xw.z < 0.0f) ax = V3(-ax.x, -ax.y, -ax.z);   // keep left and right
                            const V3 fw = beads::Cross(ax, tu); const float fl = sqrtf(fw.x * fw.x + fw.y * fw.y + fw.z * fw.z);
                            if (fl > 1e-3f) { o.xw = ax; o.upw = tu; o.fwd = Scale(fw, fl); }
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
        // grid in the cape frame.
        inline void GridTargets(const caperig::Desc& R, bool body, const caperig::Xf* now, const caperig::GearFit& gear, const Pose& m2w, float wpm,
                                const V3& top, const Frame& f, V3* tgt)
        {
            if (body)
            {
                V3 tm[caperig::MAX_CELLS]; caperig::Targets(R, now, tm, gear);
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
