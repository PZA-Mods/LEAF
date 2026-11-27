// AutoClothTuning.h - the feel of auto-cloth's BONE route, shared by the plugin (AutoClothBones.*) and the LEAF Sandbox
// (AutoRig=1), so a value tuned in the sandbox is the value the game runs. Author: PZA. Part of LEAF (GPLv3 or later).
//
// Defaults = the user's tuned Dustcoat (LEAF Sandbox, jogging, 2026-10-30): weight 90%,
// swing damping 30% (drag 0.09), stretch allowed 15%, shape hold 1%. Until 2026-11-14 the bone route borrowed the
// poncho's C1 tuning in game (CapeGravity 0.50, CapeDrag 0.15): half weight + 1.7x drag = the "rubbery and stiff"
// Drifter Coat of the user's play test (Digna, D466).
#pragma once

namespace leaf { namespace acb {

static const float COAT_WEIGHT  = 0.90f;   // x real gravity
static const float COAT_DRAG    = 0.09f;   // per 1/60 s (the sandbox's "Swing damping 30%" x 0.3)
static const float COAT_STRETCH = 1.15f;   // tether: 15% longer than rest at most
static const float COAT_HOLD    = 0.01f;   // shape hold of a fully loose bone, per 1/60 s
static const float CHAIN_MAX_DEG = 60.0f;  // strips (chains): swing cap, degrees around the rest shape (2026-11-15)
static const float PACK_STRAP_MAX_DEG = 45.0f;   // pack tassels: tighter, they hang beside a solid bag
// What a worn item is to the bone route (Gate / Pose / JobParams / GameTuning). Old callers pass a bool "pack": false = garment, true = pack.
enum { KIND_GARMENT = 0, KIND_PACK = 1, KIND_HEAD = 2, KIND_STRIPS = 3 };   // KIND_STRIPS (2026-11-21): armour the class rule keeps still, its strips swing
static const float HEAD_TAIL_MAX_DEG = 40.0f;    // headwear tails (2026-11-16): trail behind a running head, never up over it or across the neck
static const float HEAD_TAIL_HOLD = 4.0f;        // headwear tails: pull toward the modelled shape, per second (the flare stays; 0 = rope)
// drag frame (2026-11-15, GridCloth.h relDrag / airDrag): the swing damping above is measured against the BODY's motion
// (as in ClothNet, where the Dustcoat was tuned); only this small air drag acts on world motion. tan(loft) ~ 60 x air x
// speed / gravity: 0.014 at a 6 m/s run and gravity ~72 -> ~35 deg, at a 1.6 m/s walk ~10 deg. World drag alone gave
// ~70 deg at a run: the Longcoat's and the Barbarian cloak's flat "board". The share is 0.75, not 1: from ~0.85 up the
// anti-twist (maxTwist) locked the Drifter Coat's right-back hip panel folded up (122 deg in 286 of 299 frames; cause not
// found; sandbox tests\drag_frame2.ini / drag_frame3.ini / twist_turn.ini). Anti-twist itself stays: without it the
// cloak twists to 179 deg in a turning run.
static const float COAT_REL_DRAG = 0.75f;
static const float COAT_AIR_DRAG = 0.014f;
static const float COAT_FLUTTER_GAIN = 1.0f;   // x GridCloth's flutter push on the bone route (sandbox flutter.ini, 2026-11-15)
// guards (2026-11-15, in game: the Barbarian pack cloak blew out sideways and flipped over (swing 20 units), the female Drifter
// Coat flared like a ballgown; the bone route had neither guard the C1 cape has): a collision push MOVES the cloth but no longer
// THROWS it (share of the push's speed soaked), and no cloth bone rises more than this above its grid's pinned row
static const float COAT_PUSH_SOAK = 0.7f;
static const float COAT_LIFT_MARGIN = 0.5f;   // model units (x the scene scale)
// wind (2026-11-15, Oracle recording: Bombingham standing in a ~65 units/s^2 wind, about gravity: the whole pack cloak blew out
// sideways - every particle got the full push whichever way the cloth faced): the share that goes with |normal . wind dir|
static const float COAT_WIND_FACING = 0.0f;   // set after the replay test (cloth_record_run + ReplayFile)
// lift cap (2026-11-15, Oracle replays: pack cloaks stream past horizontal at a 10-11 m/s sprint and tear between grids)
// one grid may cover this arc around the body (the generator's default is 150). User clip 18.14 (2026-11-15): the pack cloak's
// loose cloth spans 176 deg across the back, was cut into two 88 deg grids simulated apart, and 322 of its 410 hard weight
// breaks sat on that cut. Tried 180 (one 7x8 grid): WORSE in the sandbox (tether clamps 5,036 vs 978 at 6 m/s, jagged edge
// 2.3 vs 1.4, torn edges 741 vs 628 with seam links), so the generator keeps 150 and the seam links join the two panels.
// Sandbox key AutoRigSpanMax= tries other values.
static const float AUTORIG_SPAN_MAX_DEG = 150.0f;
// grid vertices from this row down keep no body weights (share ramps to 1 over the row above). User clips 21.19 / 21.21:
// the pack cloak's hem spiked even when paused (pelvis 0-25 % left per vertex, different on neighbours) and the Dustcoat's
// hem followed the thighs (~40 %). Row 0 = the pins, so 2.0 keeps the top two rows blended with the body.
static const float AUTORIG_FULL_CLOTH_ROW = 2.0f;
static const float COAT_SEAM_SLACK = 1.15f;   // seam links between neighbouring grids may stretch to rest x 1.15 (user clip 18.14, 2026-11-15)
static const float COAT_MAX_LIFT_DEG = 70.0f;  // replays (sandbox tests\replay_liftcap.ini): frames past 75 deg 170 -> 1 (Slim Shady's pack cloak), 215 -> 0 (a Drifter Coat); 80 still let 115 through
static const int   COAT_HOLD_MODE = 1;     // HoldPull below: 1 share (2026-11-14 20:40: mode 0 froze every garment at a walk, user "doing NOTHING"), 0 legacy

// ---- the feel by ARMOUR CLASS (user 2026-11-14: "tuned to whatever the armor is"). Kenshi's own item data
// (gamedata.base, kmod dump): class 0 cloth, 1 light, 2 medium, 3 heavy (KenshiLib Armour::armourClassEnum, +0x240);
// material 0 cloth, 1 leather, 2 chain, 3 metal plate (Armour::materialType, +0x23C). Read checks in game: the Dustcoat is
// class 1 "Light", material 1, 4 kg; Assassin's Rags 1 / 1 / 2 kg; the Armoured Rag Skirt 2 "Medium" / 3 (plate) / 7 kg;
// Samurai Armour 3 "Heavy" / 3 / 20 kg. The user's tuned Dustcoat is a LIGHT item: its values are the light baseline.
//   heavy, or metal plate      no cloth (cloth-presets.md safety net: plate never bends)
//   medium                     heavier, more damped, firmer, stretches less (leather / padded coats)
//   light                      the user's Dustcoat as tuned
//   cloth (shirts, capes)      lighter and livelier than the Dustcoat
//   chain (any class)          x1.25 weight (mail hangs heavy)
// The sliders set the light baseline; these factors scale it per garment, so one slider moves every class together.
enum { AC_CLOTH = 0, AC_LIGHT = 1, AC_MEDIUM = 2, AC_HEAVY = 3, AC_UNKNOWN = -1 };
struct ClassFeel { bool allow; float weightMul, dragMul, holdAdd, stretch; const char* name; };
inline ClassFeel ClassFeelFor(int cls, int material)
{
    ClassFeel f; f.allow = true; f.weightMul = 1.0f; f.dragMul = 1.0f; f.holdAdd = 0.0f; f.stretch = 0.0f; f.name = "unknown (light feel)";
    if (cls == AC_HEAVY || material == 3) { f.allow = false; f.name = cls == AC_HEAVY ? "heavy" : "metal plate"; return f; }
    // drag here is AIR drag against world motion (GridCloth): more drag = the cloth trails further behind a walking body.
    // Thin cloth catches more air for its weight than leather (test_autoclothbones 2026-11-14: the first table had it
    // backwards and "cloth" came out no livelier than light).
    if (cls == AC_MEDIUM) { f.weightMul = 1.15f; f.dragMul = 0.8f; f.holdAdd = 0.03f; f.stretch = 1.08f; f.name = "medium"; }
    else if (cls == AC_LIGHT) f.name = "light";
    else if (cls == AC_CLOTH) { f.weightMul = 0.9f; f.dragMul = 1.3f; f.name = "cloth"; }
    if (material == 2) { f.weightMul *= 1.25f; f.name = cls == AC_MEDIUM ? "medium chain" : "chain"; }
    return f;
}

// Shape hold per cloth bone (F97), L = the bone's looseness (mean cloth share of the vertices it carries, 0..1).
//   mode 0 "legacy": (1 - L) + hold * L. The pull grows as the bone gets less loose; a bone with L 0.3 is pulled 70%
//          back to its rest place every 1/60 s: the coat's second row barely moves.
//   mode 1 "share":  hold for every bone. The looseness is applied ONCE, by the skin: a vertex follows its cloth bone only
//          by its cloth share, and row 0 is pinned. The per-vertex reference (ClothNet) applies it once too.
inline float HoldPull(float L, float hold, int mode)
{
    if (!(L >= 0.0f)) L = 0.0f;
    if (L > 1.0f) L = 1.0f;
    if (!(hold >= 0.0f)) hold = 0.0f;
    if (hold > 1.0f) hold = 1.0f;
    return mode == 0 ? (1.0f - L) + hold * L : hold;
}

} }
