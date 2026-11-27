// ChainRig.h - Kenshi/Ogre side of the plugin-driven bead chain. Author: PZA. Part of LEAF (GPLv3 or later).
//
// Milestone 2: every character with "Okranite Radiant Beads" in the belt slot gets
// a strand of beads + medallion at the hip, simulated by leaf::Chain (ChainSim.h)
// and drawn with plain Ogre entities. The item's own .phs is reduced to an
// invisible stub that only carries the Light of Okran.
//
// REQUIRES the VS2010 (v100) toolset: it calls Ogre functions that take
// std::string, and Kenshi's std::string layout only matches VS2010's.
// Under any other toolset this file compiles to no-ops and logs why.
//
// Tunables that players can change live are in Settings.h (LEAF.ini / MCM).
// How the hip point follows the body: the pelvis bone's scene position plus a
// fixed offset in the wearer's frame. Several ways to get the bone position are
// tried at run time and the first one that lands at the hips is used (the old
// bind-pose "skinning" math put the hang point ~1.4 m beside the wearer).
#pragma once

#include "ChainSim.h"
#include "BeadStep.h"   // the beads' constants, body capsules and per-frame maths (shared with the sandbox and leafcore)

class Character;
class GameWorld;
class AppearanceBase;

namespace leaf
{
    // ---------------------------------------------------------------- tunables
    // Model (bind-pose) space of the human skeleton; 1 unit ~ 10 cm.
    static const char* const RADIANT_STRING_ID = "4-OkraniteRadiantBeads.mod";
    static const char* const RADIANT_NAME      = "Okranite Radiant Beads";
    // PrayerBeads=1 test (2026-11-04): the original armour-slot beads, drawn by LEAF from the front of the neck
    static const char* const PRAYER_STRING_ID  = "4-OkranitePrayerBeads.mod";
    static const char* const PRAYER_NAME       = "Okranite Prayer Beads";
    static const char* const PRAYER_MESH_PREFIX = "okranite_beads_";   // okranite_beads_m.mesh / _f.mesh (the worn necklace)
    // Prayer Beads necklace: LEAF draws the front V itself, a chain held at BOTH sides of the neck (ChainSim end pin), its
    // beads pulled toward Kenshi's own V in a chest frame (src/NecklaceShape.h); 2 pins + 22 beads, the medallion at the
    // V's bottom. (v1, 2026-11-04 evening: pins + a chest collider only; in game it became a short high U that sank into
    // the chest and hid the medallion: user clips 20.46.)

    // The hang point, bead sizes, gravity and units: BeadStep.h (2026-11-17).

    static const char* const MESH_BEAD_A   = "okb_bead_bone.mesh";
    static const char* const MESH_BEAD_B   = "okb_bead_ochre.mesh";
    static const char* const MESH_MEDALLION= "okr_chain_medallion.mesh";
    static const char* const MATERIAL_NAME = "LEAF_OkraniteBeadsMat";

    // Cloth step 0 (TestFlap=1): a 4 x 6 unit skinned panel with a 3-bone chain, hung on the
    // upper back (+Z = front, so -Z = back) and waved by LEAF to prove skinned entities work.
    static const char* const MESH_TEST_FLAP = "leaf_testflap.mesh";
    static const char* const MESH_WAVE_TEST = "leaf_wavetest.mesh";   // F92: a copy of the flap mesh, loaded by LEAF with a dynamic vertex buffer
    static const char* const MESH_TEST_CAPE = "leaf_testcape.mesh";   // C1: 6 x 7 cloth bones (LEAF_cloth_testcape_r<r>_c<c>) + root
    static const int   FLAP_BONES = 3;
    static const float FLAP_X = 0.0f, FLAP_Y = 5.5f, FLAP_Z = -2.3f;   // from the pelvis, model units (off the coat)
    // Fallback body capsules: radii, race scale and the hull skin are in BeadStep.h (2026-11-17).
    static const float HULL_DOT_RADIUS = 0.08f; // ShowHullPoints dot size (model units)
    static const float PELVIS_DEPTH_BAND = 1.2f; // hull test 4: pelvis depth counts verts within this height of the hip line (model units, x race)
    static const float CLOTH_DOT_RADIUS = 0.10f;  // ClothScan dot size (model units)
    static const unsigned int CLOTH_COPY_MIN_PCT = 10;  // ClothCopy: copy worn meshes with at least this % of loose verts
    static const float CLOTH_RIGID_SHARE = 0.85f; // a worn mesh with this share of its vertices on one bone is a rigid accessory

    static const char* const TEX_DIFFUSE   = "okranite_beads_d.dds";
    static const char* const TEX_NORMAL    = "okranite_beads_n.dds";

    static const unsigned long long RIG_SCAN_INTERVAL_MS = 500ULL;

    // ---------------------------------------------------------------- API
    // All functions are safe to call every frame from the main-loop hook.
    void Rig_Init();                                       // once, from startPlugin
    void Rig_InstallAnimCacheFix();                        // once, from startPlugin (F56: Ogre animation-cache race)
    void Cloth_OnDeactivate(AppearanceBase* ap);   // AppearanceBase::deactivate hook (before the original)
    // the LEAF window's "Moving now" list (kind 0 cloth copies, 1 packs): MyGUI text with colour tags, one line per copy
    // (at most 8), "" when nothing; returns the line count
    int  Cloth_MovingNow(int kind, char* out, int n);
    void Rig_FrameUpdate(GameWorld* world, float realDt);  // every frame
    bool Rig_TakeCompareMessage(char* out, int n);         // side-by-side cape test: who got which value (once per change)
    void Rig_OnLoading();                                  // while a save is loading
}
