// AutoClothGame.h - the parts of the bone route's in-game recipe that are not Ogre: the job's parameters and the driver's
// tuning from LEAF.ini (leaf::Settings), and the armour-class feel. ONE copy, called by the plugin (AutoClothBones.cpp) and by
// the LEAF Sandbox's game mode (AutoRigSolver=game) and the offline tests, so a value seen in the sandbox is the value the
// game runs (2026-11-15, the user: "Why doesn't it translate immediately over to in-game?" - the sandbox had its own copy of
// the loop: other colliders, other looseness inputs, fixed bend / inertia, no Liveliness, no class feel, no pack sway).
// Author: PZA. Part of LEAF (GPLv3 or later).
#pragma once
#include "Settings.h"
#include "AutoClothBones.h"

namespace leaf { namespace acb {

// The job's generator parameters for a garment (pack = a rigid backpack: only its strap tassels; head = headwear: only its tails;
// forceSheet = whole-garment draped cloak sheet mode from leaf.json "cloak": true).
inline void JobParams(const Settings& s, int kind, autorig::Params& P, bool forceSheet = false)
{
    P.cell = s.autoRigCell; P.loose.fromY = s.autoRigFrom; P.loose.legRadius = s.thighRadius;
    P.loose.legwearStrips = true;   // the bone route: trousers follow the legs (cloth-presets.md 10-30)
    P.loose.packStraps = kind == KIND_PACK;   // 2026-11-15
    P.loose.headTails = kind == KIND_HEAD;    // 2026-11-16
    P.loose.stripsOnly = kind == KIND_STRIPS; // 2026-11-21: heavy / medium / plate armour, only its strips
    P.loose.forceSheet = forceSheet;          // 2026-11-24: whole-garment draped cloak sheet (leaf.json "cloak": true)
    P.spanMaxDeg = AUTORIG_SPAN_MAX_DEG;
    P.fullClothRow = AUTORIG_FULL_CLOTH_ROW;   // 2026-11-15: hems follow the cloth only (AutoClothTuning.h)   // 2026-11-15: a back cloak's 176 deg was cut into two grids that tore apart (AutoClothTuning.h)
}

// The driver's feel for one garment: the sliders (light baseline) x Liveliness x the armour class (AutoClothTuning.h).
inline Tuning GameTuning(const Settings& s, int armourClass, int armourMaterial, int kind, ClassFeel* feelOut = 0, bool cloakSheet = false)
{
    // headwear tails are cloth hanging off a band (the item's class and material describe the band: both vanilla hachiganes are
    // "metal plate"): they get the cloth feel (2026-11-16)
    if (kind == KIND_HEAD) { armourClass = AC_CLOTH; armourMaterial = 0; }
    // an armour piece's strips (cords, rags on a plate skirt) hang off the plate: the medium feel, never "kept still" (2026-11-21)
    if (kind == KIND_STRIPS) { armourClass = AC_MEDIUM; if (armourMaterial == 3) armourMaterial = 1; }
    Tuning t;
    t.gravity = 9.81f * s.autoRigWeight * s.liveWeight * 10.0f;
    t.maxStretch = s.autoRigStretch; t.holdMode = s.autoRigHoldMode;
    t.drag = s.autoRigDrag * s.liveDrag; t.bend = s.capeBend; t.inertia = s.capeInertia;
    t.shear = s.capeShear; t.damp = s.capeDamp; t.maxTwist = s.capeMaxTwist; t.hold = s.autoRigHold;
    t.flutter = s.capeFlutter; t.flutterHz = s.capeFlutterHz;
    t.chainFlutter = s.stripFlutter;   // 2026-11-22: strips (tassels, straps, head tails) flutter too
    t.colliders = s.legCollision; t.ground = s.groundCollision;
    const ClassFeel cf = ClassFeelFor(s.autoClothClass ? armourClass : -1, s.autoClothClass ? armourMaterial : -1);
    t.gravity *= cf.weightMul; t.drag *= cf.dragMul; t.airDrag *= cf.dragMul; if (t.hold >= 0.0f) t.hold += cf.holdAdd;
    if (cf.stretch > 0.0f && cf.stretch < t.maxStretch) t.maxStretch = cf.stretch;
    if (kind == KIND_PACK) t.chainMaxDeg = PACK_STRAP_MAX_DEG;
    if (kind == KIND_HEAD) { t.chainMaxDeg = HEAD_TAIL_MAX_DEG; t.chainHold = HEAD_TAIL_HOLD; }
    // 2026-11-24 parity with LEAFMeitou (bafffc7): whole-garment draped cloaks (leaf.json "cloak": true) have no centre
    // seam and get cape-level hem flutter + softer bend/damping so the bottom hem ripples visibly.
    if (cloakSheet)
    {
        if (t.flutterGain < 5.5f) t.flutterGain = 5.5f;
        if (t.bend > 0.03f) t.bend = 0.03f;
        if (t.damp > 0.05f) t.damp = 0.05f;
    }
    if (feelOut) *feelOut = cf;
    return t;
}

} }
