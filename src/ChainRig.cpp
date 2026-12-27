// ChainRig.cpp - see ChainRig.h. Author: PZA. Part of LEAF (GPLv3 or later).
#include <exception>
#include <ogre/OgrePrerequisites.h>
#include <Debug.h>
#include "ChainRig.h"
#include "Settings.h"
#include "FaultLog.h"
#include "StormBoost.h"
#include "LeafJson.h"         // leaf.json rules from the active mods (rig_mesh: the item -> cloth rig lookup, 2026-11-09)
#include <kenshi/ModInfo.h>
#include "CapeMath.h"
#include "GridCloth.h"
#include "VertexLayout.h"
#include "WindModel.h"
#include "LodPolicy.h"     // LEAF 1.0 item 1: LOD tiers (Lod=1)
#include "AttachState.h"   // LEAF 1.0 item 5: unhappy-path state rules (StateRules=1)
#include "NecklaceShape.h"  // the Prayer Beads necklace's home shape
#include "Inertia.h"  // fades solver snaps out (inertialization)
#include "RadiantHide.h"   // LEAF 1.0: hide Kenshi's fallback chain on wearers whose beads LEAF draws (RadiantHide=1)
#include "VertexRoute.h"
#include "SlotDedupe.h"      // one worn mesh, one slot (2026-11-13)
#include "Streamer.h"        // cloth streamers for rigged-cape chains (2026-11-06)
#include "CapeRig.h"         // rigged capes: grids, rest shapes, pins and bone parents from the skeleton (2026-11-06)
#include "CapeStep.h"        // the rigged cape's per-frame maths, shared with the sandbox and leafcore (2026-11-17)
#include "RigConvention.h"   // DiscoverRigs: generic Rig Convention discovery (LEAF 1.0 item 3; fuzz_rigconv)
#include "AutoClothVertex.h"   // ClothWobbleMode=2 + VertexClothSim=1: the vertex route's real cloth (auto-cloth step 2)
#include "AutoClothPlugin.h"   // AutoClothRoute=bones (src/AutoClothBones.cpp)
#include "AutoClothTuning.h"   // auto-cloth feel by armour class
#include "HeadTails.h"         // HeadTails=1: headwear tails (2026-11-16)
#include "Strings.h"           // T / TF: the window's "Moving now" lines (Cloth_MovingNow)
#include "PackSway.h"
#include "ChestJiggle.h"
#include "AutoClothDecide.h"   // rigid accessory / pack rig: shared with the sandbox's game mode and the sweep          // PackSway=1: rigid backpacks tilt and bob as one piece (2026-11-14)

#include <Windows.h>
#include <ogre/OgreAxisAlignedBox.h>
#include <ogre/OgreSubEntity.h>
#include <ogre/OgreSubMesh.h>        // copy guard: the mesh's own material names (2026-12-11)
#include <stdio.h>
#include <string.h>
#include <ctype.h>

#if defined(_MSC_VER) && (_MSC_VER == 1600)
#define OKB_CHAIN_ENABLED 1
#else
#define OKB_CHAIN_ENABLED 0
#endif

#if OKB_CHAIN_ENABLED

#include <core/Functions.h>
#include <kenshi/GameWorld.h>
class WeatherRegion; class Weather; class Season;   // KenshiLib's Weather.h uses these before declaring them
#include <kenshi/Weather.h>
#include <kenshi/RootObjectBase.h>
#include <kenshi/Character.h>
#include <kenshi/Appearance.h>
#include <kenshi/Inventory.h>
#include <kenshi/Item.h>
#include <kenshi/Gear.h>   // Armour: class + material (auto-cloth feel by class)
#include <kenshi/Enums.h>
#include <kenshi/util/UtilityT.h>
#include <ogre/OgreSceneManager.h>
#include <ogre/OgreSceneNode.h>
#include <ogre/OgreEntity.h>
#include <ogre/OgreOldSkeletonInstance.h>
#include <ogre/OgreOldBone.h>
#include <ogre/OgreMaterialManager.h>
#include <ogre/OgreMaterial.h>
#include <ogre/OgreTechnique.h>
#include <ogre/OgrePass.h>
#include <ogre/OgreTextureUnitState.h>
#include <ogre/OgreException.h>
#include <ogre/OgreCamera.h>
#include <kenshi/Globals.h>
#include <kenshi/KingOfRenderThread.h>
#include <kenshi/Renderer.h>

#include <vector>
#include <algorithm>
#include <string>

#include "KenshiAbi.h"
#include "MeshFile.h"
#include <ogre/OgreResourceGroupManager.h>
#include <ogre/OgreDataStream.h>
#include <set>
#include <map>

extern bool g_deactHooked;   // LEAF.cpp: the AppearanceBase::deactivate hook is in

namespace leaf
{
namespace
{
    // ------------------------------------------------------------ logging
    void RLog(const char* msg)  { char b[600]; _snprintf_s(b, sizeof(b), _TRUNCATE, "[LEAF] chain: %s", msg); DebugLog(b); }
    void RErr(const char* msg)  { char b[600]; _snprintf_s(b, sizeof(b), _TRUNCATE, "[LEAF] chain: %s", msg); ErrorLog(b); }

    inline V3 ToV3(const Ogre::Vector3& v)          { return V3(v.x, v.y, v.z); }
    inline Ogre::Vector3 ToOgre(const V3& v)        { return Ogre::Vector3(v.x, v.y, v.z); }

    // ------------------------------------------------------------ rig
    // Body bones used for the fallback collision capsules (names from Kenshi's male/female
    // skeletons, 3ds Max Biped style; both have all of these).
    // (BodyBone BB_*, CapKind CK_*, LAYER_* and Bulk: BeadStep.h, 2026-11-17)
    const char* const BODY_BONE_NAMES[BB_COUNT] = {
        "Bip01 Pelvis", "Bip01 Spine1", "Bip01 Spine2", "Bip01 Neck",
        "Bip01 L Thigh", "Bip01 L Calf", "Bip01 L Foot", "Bip01 R Thigh", "Bip01 R Calf", "Bip01 R Foot",
        "Bip01 L UpperArm", "Bip01 L Forearm", "Bip01 L Hand", "Bip01 R UpperArm", "Bip01 R Forearm", "Bip01 R Hand" };

    struct BoneSet
    {
        Ogre::OldSkeletonInstance* skel;
        Ogre::OldBone* pelvis;
        Ogre::OldBone* lThigh; Ogre::OldBone* lCalf;
        Ogre::OldBone* rThigh; Ogre::OldBone* rCalf;
        Ogre::OldBone* body[BB_COUNT];
        Ogre::OldBone* neckSkin[4];   // the Prayer necklace's skin bones (leaf::necklace::SKIN_BONES)
        BoneSet() : skel(NULL), pelvis(NULL), lThigh(NULL), lCalf(NULL), rThigh(NULL), rCalf(NULL)
        { for (int i = 0; i < BB_COUNT; ++i) body[i] = NULL; for (int i = 0; i < 4; ++i) neckSkin[i] = NULL; }
    };

    // Armour bulk per slot (model units of extra capsule radius), refreshed about once a second (BeadStep.h)
    typedef beads::Bulk Bulk;

    enum { MAX_BODY_CAPS = 24, MAX_HULL_DOTS = 400, HULL_DOTS_PER_KIND = 24 };   // 24: limbs are split in halves (hull test 5)
    // Capsule kinds (stable ids, so fitted radii survive capsules being skipped for missing bones)
    // attachment layers (BeadLayer setting), see "layers" above FitHull
    const char* const CAP_KIND_NAMES[CK_COUNT] = { "torso", "pelvis", "Lthigh", "Rthigh", "Lcalf", "Rcalf",
                                                   "Lupper", "Rupper", "Lfore", "Rfore", "pack" };
    // Bones whose armour vertices belong to each capsule kind (null-terminated)
    const char* const CAP_KIND_BONES[CK_COUNT][4] = {
        { "Bip01 Spine1", "Bip01 Spine2", 0, 0 },
        { "Bip01 Pelvis", 0, 0, 0 },   // not Bip01 Spine: the waistband above the hip line (F31)
        { "Bip01 L Thigh", 0, 0, 0 }, { "Bip01 R Thigh", 0, 0, 0 },
        { "Bip01 L Calf", 0, 0, 0 },  { "Bip01 R Calf", 0, 0, 0 },
        { "Bip01 L UpperArm", 0, 0, 0 }, { "Bip01 R UpperArm", 0, 0, 0 },
        { "Bip01 L Forearm", 0, 0, 0 },  { "Bip01 R Forearm", 0, 0, 0 },
        { 0, 0, 0, 0 } };

    // One test flap. Variants try different ways of getting a plugin entity skinned in Kenshi,
    // side by side, so one in-game test compares them (push the envelope, don't trust the docs).
    enum { FLAP_VARIANTS = 4 };
    enum FlapVariant { FLAP_GPU_SKINNED = 0, FLAP_CPU_FORCED = 1, FLAP_GPU_CHARACTER = 2, FLAP_WAVE = 3 };
    static bool PrepareWaveMesh();          // F92 vertex-wave test (defined with the route A helpers further down)
    static void WaveTick(Ogre::Entity* e);
    struct Flap
    {
        Ogre::Entity*    ent;
        Ogre::SceneNode* node;
        Ogre::OldBone*   bones[FLAP_BONES];
        Ogre::Quaternion init[FLAP_BONES];
        Ogre::Vector3    axis[FLAP_BONES];   // swing axis in each bone's own space
        Flap() : ent(NULL), node(NULL) { for (int i = 0; i < FLAP_BONES; ++i) bones[i] = NULL; }
    };

    // C1 test cape (2026-11-01): our own skinned entity with a grid of cloth bones, simulated by leaf::GridCloth.
    // 2026-11-06: any RIGGED cape (TestCapeMesh=, CapeRig.h): grid sizes, rest shapes, pins and bone parents come from the
    // cape's own skeleton (Rig Convention names); every valid grid gets its own GridCloth (the poncho: back 7 x 6 + front
    // 3 x 4). The C1 test cape (leaf_testcape.mesh: root + one 6 x 7 grid, LOCAL mode) is one rigged cape among others.
    enum { CAPE_MAX = leaf::caperig::MAX_CELLS, CAPE_MAX_GRIDS = 4 };
    struct CapeGrid
    {
        leaf::caperig::Desc rig;                 // the grid, from the skeleton (CapeRigUp)
        leaf::GridCloth cloth; bool inited; float lastWpm;
        Ogre::OldBone* bones[CAPE_MAX];          // per cell, row-major (rig.Idx)
        leaf::blend::Inertia blend; long snapsSeen; int blendLogs;   // Inertia=1: the grid's snaps faded out (Inertia.h)
        // 2026-11-14 (Grogre still pushed ~224 times a frame after the torso shrink): pushes per body part. slotKind = the
        // CapKind of each collider slot as last added; the cloth's per-slot counts are folded into kindPush every frame
        signed char slotKind[24]; int slotN; long kindPush[CK_COUNT + 1], kindPrev[CK_COUNT + 1]; long framesPrev;   // [CK_COUNT] = other
        double kindDepth[CK_COUNT + 1], kindDepthPrev[CK_COUNT + 1]; float kindDepthMax[CK_COUNT + 1];   // 2026-11-14: push depth sum / max since the last 5 s line
        CapeGrid() : inited(false), lastWpm(0), snapsSeen(0), blendLogs(0), slotN(0), framesPrev(0)
        { for (int i = 0; i < CAPE_MAX; ++i) bones[i] = NULL; for (int i = 0; i < 24; ++i) slotKind[i] = -1; for (int k = 0; k <= CK_COUNT; ++k) { kindPush[k] = kindPrev[k] = 0; kindDepth[k] = kindDepthPrev[k] = 0.0; kindDepthMax[k] = 0.0f; } }
    };
    // Rig Convention chains on the cape (poncho v2's sleeve strips): one ChainSim each, link 01 pinned where it rides its anchor
    struct CapeChain
    {
        leaf::caperig::ChainDesc rig; leaf::Streamer sim; bool inited; float lastWpm;
        Ogre::OldBone* bones[leaf::rig::MAX_CHAIN];
        CapeChain() : inited(false), lastWpm(0) { for (int i = 0; i < leaf::rig::MAX_CHAIN; ++i) bones[i] = NULL; }
    };
    enum { CAPE_MAX_CHAINS = 8 };
    struct Cape
    {
        Ogre::Entity* ent; Ogre::SceneNode* node; Ogre::SceneManager* sm;
        bool boned, failed, body;                // body: BODY mode (the cape hangs on the character node, body bones copied)
        std::vector<CapeGrid> grids;
        std::vector<CapeChain> chains;
        // leaf.json on the rig (2026-11-28, PZA's Valkyrie Harness): per-grid feel and the spread (CapeStep.h ApplyFeel / SpreadUpdate,
        // CapeRig.h MakeSpread), resolved when the grids are built (CapeLeafJson); empty = the cape steps exactly as before
        std::vector<leaf::capestep::GridFeel> feel; std::vector<leaf::caperig::Spread> spread; leaf::capestep::SpreadDrive drive;
        leaf::capestep::SpreadSpec sspec; bool anySpread; unsigned long long spreadLogT;
        std::vector<Ogre::OldBone*> bodyDst, bodySrc;   // BODY mode: cape body bones and the wearer's bones they copy
        std::vector<Ogre::OldBone*> skBones;     // the cape skeleton's bones by index
        std::vector<leaf::caperig::Xf> now;      // per cape bone: current model transform (anchors / moving parents, read each frame)
        std::string meshName, matName;
        float hold;                              // shape hold in use (CapeHold; auto: 0 LOCAL, 0.05 BODY)
        int propLogs;
        std::vector<char> yokeDesc;   // per bodyDst bone: 1 = below the anchor copy in the cape skeleton (gets the yoke scale too)
        bool yokeOff; int yokeChecked; float yokeLogged; long yokeFrames;   // the yoke inflate (CapeYoke): off after a failed check, the factor last logged
        unsigned long long rebuildAt;            // BODY mode: re-create the cape after Kenshi rebuilt the appearance (0 = no)
        long frames; int poseChecks; unsigned long long nextLog; unsigned int tuneGen; int mat; int flagFixes; int skipOn; int weaponLogs;
        bool lying; int lyingLogs;   // torso frame instead of the upright node frame (KO / ragdoll / lying / carried), 2026-11-03
        // weapon slots (0 back, 1 hip): the slot record last seen, its weapon entity and that mesh's box (model units)
        void* wAe[2]; void* wEnt[2]; bool wBox[2]; float wMin[2][3], wMax[2][3]; int wLogs[2];
        int cmpSlot; unsigned int cmpGen; float cmpWind;   // side-by-side test (CapeCompare): this cape's value
        float gearPackLogged, gearOverLogged;    // the gear fit last logged (CapePackBack / CapeOverArmour in use)
        Cape() : ent(NULL), node(NULL), sm(NULL), boned(false), failed(false), body(false), hold(0), propLogs(0), yokeOff(false), yokeChecked(0), yokeLogged(0.0f), yokeFrames(0), rebuildAt(0), frames(0), poseChecks(0), nextLog(0), tuneGen(0xFFFFFFFFu), mat(-1), flagFixes(0), skipOn(-1), weaponLogs(0), lying(false), lyingLogs(0)
        { cmpSlot = -1; cmpGen = 0xFFFFFFFFu; cmpWind = 0; gearPackLogged = gearOverLogged = -1.0f; for (int k = 0; k < 2; ++k) { wAe[k] = wEnt[k] = NULL; wBox[k] = false; wLogs[k] = 0; } }
        int Particles() const { int n = 0; for (size_t g = 0; g < grids.size(); ++g) n += grids[g].rig.n; for (size_t h = 0; h < chains.size(); ++h) n += chains[h].rig.n; return n; }
    };

    struct Rig
    {
        Character* ch;
        Chain chain;
        BoneSet bones;
        std::vector<Ogre::SceneNode*> nodes;   // [0..BEAD_COUNT-1] beads, [BEAD_COUNT] medallion
        std::vector<Ogre::Entity*>    ents;
        Ogre::SceneNode* space;                // parent of the bead nodes: the character node's own parent
        Ogre::SceneManager* sm;
        bool broken;
        unsigned int gen;
        unsigned long long lastDebugLog;       // GetTickCount64 of the last DebugLog=1 status line
        int boneSource;                        // which BoneWorld source lands at the hips (-1 = not chosen yet)
        int pickTries;                         // frames spent looking for a sane source
        // cloth step 0: skinned test flaps with their own skeleton, bent by LEAF (TestFlap=1),
        // one per skinning variant (see FLAP_VARIANTS). Their nodes/entities are also tracked in
        // nodes/ents, so cleanup covers them.
        Flap flaps[FLAP_VARIANTS];
        Cape cape;   // C1 test cape (TestCape=1)
        // body collision (fallback capsules)
        Bulk bulk;
        unsigned long long lastBulkCheck;
        // body hull test 1 (HullProbe=1): log what Kenshi's vertex lookups give us
        unsigned long long createdAt;      // GetTickCount64 when the rig first got visuals
        int   probeCount;                  // probes logged for this rig (capped)
        float probeBulkSig;                // bulk signature at the last probe (re-probe on gear change)
        Capsule caps[MAX_BODY_CAPS];
        int   capKind[MAX_BODY_CAPS];      // CapKind of each capsule
        float capBase[MAX_BODY_CAPS];      // bare-body radius (scene units) of each capsule
        float capFallback[MAX_BODY_CAPS];  // bare + armour-bulk guess (scene units)
        int numCaps;
        float raceScale;
        // body hull, test 2 (HullFit): fitted outer-layer radius per capsule kind (scene units, -1 = none)
        float fitR[CK_COUNT];
        float fitRHalf[CK_COUNT][2];       // hull test 5: limbs fitted as upper [0] and lower [1] halves (scene units, -1 = none)
        float fitShift[CK_COUNT];          // hull test 4: capsule moved along the wearer's forward axis (scene units, + = front)
        bool  fitValid;
        bool  gearPack, gearOver;          // hull fit slot map: a backpack / body armour (over layer) worn (cape gear fit, 2026-11-06)
        float fitSig;                      // bulk signature at the last fit (refit on gear change)
        int   fitCount;                    // fits run for this rig (capped)
        unsigned int fitGen;               // settings generation at the last fit (refit when settings change)
        // ShowHullPoints=1: a sample of the fitted armour vertices, kept bone-local and drawn as dots
        Ogre::OldBone* dotBone[MAX_HULL_DOTS];
        Ogre::Vector3  dotLocal[MAX_HULL_DOTS];
        int numDots;
        Ogre::OldSkeletonInstance* dotsSkel; // skeleton the dot bones belong to (dots dropped if it changes)
        std::vector<Ogre::SceneNode*> dotNodes;
        std::vector<Ogre::Entity*>    dotEnts;
        // lead L2 check: does the skeleton stop updating (off-screen)? pelvis model-space position per second
        Ogre::Vector3 l2Pelvis;
        bool  l2Frozen;
        int   l2Logs;
        // auto-cloth step 4 test (HideTest): hide the worn body armour for 10 s, watch whether Kenshi re-shows it
        Ogre::Entity* hideEnt;
        unsigned long long hideStart, hideLastLog;
        unsigned int hideGen;              // settings generation the test ran for (one run per toggle-on)
        int hideReshows;
        unsigned long long hideFirstReshowMs;
        // ShowColliders=1: spheres at both ends of every capsule (also tracked in nodes/ents)
        std::vector<Ogre::SceneNode*> vizNodes;
        std::vector<Ogre::Entity*>    vizEnts;
        // LEAF 1.0 items 1 + 5 (wired 2026-11-04): apparent wind, state rules, LOD step rate
        leaf::MotionTrack motion;          // the wearer's velocity from absolute positions (WindModel.h)
        leaf::attach::State astate;        // AttachState's per-character memory
        leaf::lod::RateAcc rate;           // simulated time owed at a reduced tier
        int   lodTier;                     // set by Rig_FrameUpdate (TIER_FULL when Lod=0)
        V3    hipAtStep;                   // hang point at the last chain step: frozen / skipped frames follow rigidly
        Ogre::Vector3 hipNow;              // hang point this frame (Radiant hide measures from here: a frozen wearer still walks)
        bool  haveHipNow;
        std::string logName;               // the wearer's name for the cape log lines (read once when the rig is made)
        std::string armourMesh;            // the mesh in the "armour" slot at the last body fit ("" = none): the yoke inflate rule
        unsigned long long radDrawnT;      // Radiant hide: tick of the last scan at which LEAF drew this wearer (0 = never)
        bool  haveHipAtStep, hidden;
        bool  placed;                      // the beads have been positioned on the wearer since they were made / last hidden far away
        int   reshowLogs;                  // lines naming who had hidden entities shown again (first 6 per wearer)
        float gearSig; bool gearSigSet, outfitFlag;   // worn-gear signature (outfit change -> reset)
        bool  indoors; float outdoorAir; int indoorLogs;   // Character::isIndoors (2026-11-06); world wind fades in/out over IndoorFade
        int   ruleLogs[leaf::attach::R_COUNT]; int motionLogs, tierLogs, lastTier;
        unsigned long long windLogT; int windLogs;
        leaf::blend::Inertia beadBlend; beads::DrawMemo drawSt; int blendLogs;   // Inertia=1 (Inertia.h); what was drawn last (BeadStep.h)
        int   kind;                        // BEADS_RADIANT (hip) or BEADS_PRAYER (neck, PrayerBeads=1 test)
        int   nBeads;                      // bead nodes [0..nBeads-1], medallion at [nBeads] (set by CreateVisuals)
        bool  neckInit;                    // the necklace's chain was re-made with this wearer's link length
        leaf::necklace::Frame neckFrame;   // this frame's chest frame (necklace)
        float neckLift; int neckLiftLogs;  // how far the V is lifted over worn clothing (world units), log lines
        V3    neckHome[leaf::necklace::N]; // this frame's bare rest spots, skinned like Kenshi's necklace (world)
        bool  neckSkinned; int neckSkinLogs;
        // 2026-11-05 (user clips 16.44: the V floated over an open coat and jittered at a run at 1x speed):
        // coat surface in front of each bead (from the hull fit's worn-mesh vertices), the post-pose placement and the scores
        struct NeckProbe : beads::Neck   // the spring, its targets, the carry frame and the chest motion: BeadStep.h
        {
            enum { MAX_PTS = 800 };
            Ogre::OldBone* ptBone[MAX_PTS]; Ogre::Vector3 ptLocal[MAX_PTS]; int nPts; const void* ptSkel;   // bone-local coat points
            float surf[leaf::necklace::N]; bool surfInit; int surfLogs, surfNone; unsigned long long surfLogT;   // smoothed coat height in front of each bare spot (model units; -1 = none)
            int carryLogs;                      // (prevFrame / havePrev, the chest frame at the last chain step: beads::Neck)
            // drawn placement, re-anchored to the FRESH pose in the post-pose hook (F32: LEAF's main loop reads last frame's pose)
            bool drawValid; unsigned int drawFrame; float wpm;
            V3 delta[leaf::necklace::N];        // bead offset from its bare home spot, in Spine2's frame (world units)
            V3 medDelta; Ogre::Quaternion medQ; // medallion offset from the V's bottom home spot and its turn, in Spine2's frame
            Ogre::Vector3 medWorldOld;          // where the main loop put the medallion (the old placement, for the A/B score)
            Ogre::Vector3 leafNodeP, leafSpineP; // body node and Spine2 as the main loop read them
            // scores, logged every 5 s
            unsigned int hookFrame; long hookCalls, hookFrames, hookOffThread, hookFaults;
            Ogre::Vector3 lastHookNodeP; bool haveHookNode;
            double sumNodeLag, sumSpineLag, sumStep; int nLag;
            V3 jNew[2], jOld[2]; int jHave; double sumJNew, sumJOld; float maxJNew, maxJOld; int nJ;
            double gapSum; float gapMin; int gapN; long clampsAtLog;
            unsigned long long lastLog; int logs;
            // the spring model (PrayerModel=2), simulated next to the chain; its inputs; the flicker score of both models
            // (the spring model, its targets and the chest motion: beads::Neck)
            double stepLast, sumUneven, sumStepAbs; int nUneven;   // body-step unevenness per drawn frame (the theory behind the shake)
            struct Jit { V3 h[3]; int have; double s2, s3; float mx2; long spikes; int n; Jit() : have(0), s2(0), s3(0), mx2(0), spikes(0), n(0) {} } jit[2];   // 0 chain, 1 spring
            NeckProbe() : stepLast(-1), sumUneven(0), sumStepAbs(0), nUneven(0), nPts(0), ptSkel(NULL), surfInit(false), surfLogs(0), surfNone(0), surfLogT(0), carryLogs(0), drawValid(false), drawFrame(0), wpm(1.0f),
                          hookFrame(0xFFFFFFFFu), hookCalls(0), hookFrames(0), hookOffThread(0), hookFaults(0), haveHookNode(false),
                          sumNodeLag(0), sumSpineLag(0), sumStep(0), nLag(0), jHave(0), sumJNew(0), sumJOld(0), maxJNew(0), maxJOld(0), nJ(0),
                          gapSum(0), gapMin(1e9f), gapN(0), clampsAtLog(0), lastLog(0), logs(0)
            { for (int i = 0; i < leaf::necklace::N; ++i) surf[i] = -BEAD_RADIUS; }
        } nk;
        std::string capeMesh, wornMesh;     // leaf.json "rig_mesh" this wearer gets, and the worn mesh it replaces (lower-case file names; empty = none)
        int   wornCapeHidden, wornCapeLogs, capeMatState;   // worn mesh hidden now / log lines / rig material: 0 not yet, 1 from the worn item, 2 LEAF's own
        int   wornHidden, wornLogs;        // Prayer Beads: Kenshi's necklace entities hidden this frame / log lines   // "wind check" line every 10 s (user 2026-11-04: is Wind catch reacting?)
        Rig() : ch(NULL), space(NULL), sm(NULL), broken(false), gen(0xFFFFFFFFu), lastDebugLog(0), boneSource(-1), pickTries(0),
                lastBulkCheck(0), createdAt(0), probeCount(0), probeBulkSig(-1.0f), numCaps(0), raceScale(1.0f),
                fitValid(false), gearPack(false), gearOver(false), fitSig(-1.0f), fitCount(0), fitGen(0xFFFFFFFFu), numDots(0), dotsSkel(NULL),
                l2Pelvis(Ogre::Vector3::ZERO), l2Frozen(false), l2Logs(0),
                hideEnt(NULL), hideStart(0), hideLastLog(0), hideGen(0xFFFFFFFFu), hideReshows(0), hideFirstReshowMs(0),
                lodTier(leaf::lod::TIER_FULL), hipAtStep(0, 0, 0), hipNow(Ogre::Vector3::ZERO), haveHipNow(false), radDrawnT(0), haveHipAtStep(false), hidden(false), placed(false), reshowLogs(0), gearSig(0), gearSigSet(false), outfitFlag(false), indoors(false), outdoorAir(1.0f), indoorLogs(0),
                motionLogs(0), tierLogs(0), lastTier(leaf::lod::TIER_FULL), windLogT(0), windLogs(0), blendLogs(0), kind(1), nBeads(BEAD_COUNT), neckInit(false), neckLift(-1.0f), neckLiftLogs(0), neckSkinned(false), neckSkinLogs(0), wornCapeHidden(0), wornCapeLogs(0), capeMatState(0), wornHidden(0), wornLogs(0)
        { for (int i = 0; i < leaf::attach::R_COUNT; ++i) ruleLogs[i] = 0; for (int i = 0; i < CK_COUNT; ++i) { fitR[i] = -1.0f; fitRHalf[i][0] = fitRHalf[i][1] = -1.0f; fitShift[i] = 0.0f; } }
    };

    // ------------------------------------------------------------ bone positions
    // Ways to get a bone's scene-space position. Which one is right is checked at run time.
    enum { BONE_SRC_CHAR_WORLD = 0, BONE_SRC_AP_RAW, BONE_SRC_AP_MODEL, BONE_SRC_DERIVED, BONE_SOURCE_COUNT };
    const char* BoneSourceName(int s)
    {
        switch (s)
        {
        case BONE_SRC_CHAR_WORLD: return "Character::getBoneWorldPosition";
        case BONE_SRC_AP_RAW:     return "AppearanceBase::getBonePosition";
        case BONE_SRC_AP_MODEL:   return "AppearanceBase::getBonePosition x node";
        case BONE_SRC_DERIVED:    return "OldBone::_getDerivedPosition x node";
        default:                  return "?";
        }
    }
    const std::string s_pelvisName("Bip01 Pelvis");

    std::vector<Rig*> s_rigs;
    bool   s_materialReady = false;
    bool   s_materialTried = false;
    unsigned long long s_lastRigScan = 0;
    unsigned int s_rigFaults = 0;
    GameWorld* s_world = NULL;     // set every frame before rig updates
    float s_clock = 0;             // simulated seconds, drives wind gusts
    double s_clockD = 0;           // the same in double, for the pack spring's frame-to-frame differences (2026-12-10: a float clock
                                   // past ~36 game hours no longer moves on a short frame at 1x, and the packs froze)

    // ------------------------------------------------------------ item check
    bool IsRadiant(Item* item)
    {
        if (!item) return false;
        GameData* gd = item->getGameData();
        if (!gd) return false;
        char buf[256];
        if (ReadKenshiStringMember(gd, OFF_GameData_stringID, buf, sizeof(buf)) && strcmp(buf, RADIANT_STRING_ID) == 0) return true;
        if (ReadKenshiStringMember(gd, OFF_GameData_name, buf, sizeof(buf)) && strcmp(buf, RADIANT_NAME) == 0) return true;
        return false;
    }

    enum { BEADS_NONE = 0, BEADS_RADIANT = 1, BEADS_PRAYER = 2 };
    enum { RIG_CAPE = 3 };   // no beads, a worn item with a leaf.json "rig_mesh": LEAF draws only that cloth rig (2026-11-09)
    bool IsPrayer(Item* item)
    {
        if (!item) return false;
        GameData* gd = item->getGameData();
        if (!gd) return false;
        char buf[256];
        if (ReadKenshiStringMember(gd, OFF_GameData_stringID, buf, sizeof(buf)) && strcmp(buf, PRAYER_STRING_ID) == 0) return true;
        if (ReadKenshiStringMember(gd, OFF_GameData_name, buf, sizeof(buf)) && strcmp(buf, PRAYER_NAME) == 0) return true;
        return false;
    }
    // which beads LEAF draws on this character (both items sit in the belt slot)
    int BeadsKind(Character* c)
    {
        Inventory* inv = c->getInventory();
        if (!inv) return BEADS_NONE;
        InventorySection* belt = inv->getSectionOfType(ATTACH_BELT);
        if (!belt) return BEADS_NONE;
        Item* it = belt->getItem();
        if (!it) it = belt->getItemAt(0, 0);
        if (IsRadiant(it)) return BEADS_RADIANT;
        if (g_settings.prayerBeads && IsPrayer(it)) return BEADS_PRAYER;
        return BEADS_NONE;
    }
    bool WearsRadiant(Character* c) { return BeadsKind(c) == BEADS_RADIANT; }

    int SafeWearsRadiant(Character* c)
    {
        __try { return WearsRadiant(c) ? 1 : 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }
    int SafeBeadsKind(Character* c)
    {
        __try { return BeadsKind(c); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    // ------------------------------------------------------------ material
    void EnsureMaterial()
    {
        if (s_materialTried) return;
        s_materialTried = true;
        Ogre::MaterialManager& mm = Ogre::MaterialManager::getSingleton();
        Ogre::MaterialPtr existing = mm.getByName(MATERIAL_NAME);
        if (!existing.isNull()) { s_materialReady = true; return; }
        Ogre::MaterialPtr base = mm.getByName("StaticObject");
        if (base.isNull()) { RErr("base material StaticObject not found - beads will use the mesh default"); return; }
        Ogre::MaterialPtr m = base->clone(MATERIAL_NAME);
        Ogre::Pass* pass = m->getTechnique(0) ? m->getTechnique(0)->getPass(0) : NULL;
        if (pass)
        {
            Ogre::TextureUnitState* d = pass->getTextureUnitState("diffuseMap");
            Ogre::TextureUnitState* n = pass->getTextureUnitState("normalMap");
            if (d) d->setTextureName(TEX_DIFFUSE);
            if (n) n->setTextureName(TEX_NORMAL);
        }
        m->load();
        s_materialReady = true;
        RLog("material ready");
    }

    // Skinned LEAF objects need a material whose vertex shader does the skinning on the GPU.
    // A StaticObject clone makes Ogre fall back to CPU skinning, which Kenshi's renderer ignores
    // (the flap posed but never deformed). Kenshi's own "Skinned" material (base of Character and
    // Hair, data/materials/deferred/skin.material) has includes_skeletal_animation and the same
    // diffuseMap/normalMap units.
    // Clone a Kenshi material and give it the bead textures. Returns false if the base is missing.
    bool EnsureMaterialClone(const char* baseName, const char* cloneName)
    {
        Ogre::MaterialManager& mm = Ogre::MaterialManager::getSingleton();
        Ogre::MaterialPtr existing = mm.getByName(cloneName);
        if (!existing.isNull()) return true;
        Ogre::MaterialPtr base = mm.getByName(baseName);
        if (base.isNull())
        {
            char b[160]; _snprintf_s(b, sizeof(b), _TRUNCATE, "base material %s not found", baseName); RErr(b);
            return false;
        }
        Ogre::MaterialPtr m = base->clone(cloneName);
        Ogre::Pass* pass = m->getTechnique(0) ? m->getTechnique(0)->getPass(0) : NULL;
        if (pass)
        {
            Ogre::TextureUnitState* d = pass->getTextureUnitState("diffuseMap");
            Ogre::TextureUnitState* n = pass->getTextureUnitState("normalMap");
            if (d) d->setTextureName(TEX_DIFFUSE);
            if (n) n->setTextureName(TEX_NORMAL);
        }
        m->load();
        char b[160]; _snprintf_s(b, sizeof(b), _TRUNCATE, "material %s ready (clone of Kenshi's '%s')", cloneName, baseName); RLog(b);
        return true;
    }

    // ------------------------------------------------------------ bones
    Ogre::OldBone* FindBone(Ogre::OldSkeletonInstance* sk, const char* name)
    {
        unsigned short n = sk->getNumBones();
        for (unsigned short i = 0; i < n; ++i)
        {
            Ogre::OldBone* b = sk->getBone(i);
            if (b && b->getName() == name) return b;
        }
        return NULL;
    }

    bool RefreshBones(Rig& r, AppearanceBase* ap)
    {
        Ogre::OldSkeletonInstance* sk = ap->getSkeleton();
        if (!sk) return false;
        if (sk == r.bones.skel && r.bones.pelvis) return true;
        BoneSet b;
        b.skel   = sk;
        b.pelvis = FindBone(sk, "Bip01 Pelvis");
        b.lThigh = FindBone(sk, "Bip01 L Thigh"); b.lCalf = FindBone(sk, "Bip01 L Calf");
        b.rThigh = FindBone(sk, "Bip01 R Thigh"); b.rCalf = FindBone(sk, "Bip01 R Calf");
        for (int i = 0; i < BB_COUNT; ++i) b.body[i] = FindBone(sk, BODY_BONE_NAMES[i]);
        for (int i = 0; i < 4; ++i) b.neckSkin[i] = FindBone(sk, leaf::necklace::SKIN_BONES[i]);
        r.bones = b;
        return b.pelvis != NULL;
    }

    // ------------------------------------------------------------ create / destroy
    static void BuryCape(Rig& r);   // defined after the graveyard
    void DestroyVisuals(Rig& r)
    {
        if (!r.sm) return;
        BuryCape(r);
        for (size_t i = 0; i < r.nodes.size(); ++i)
        {
            if (r.nodes[i]) { r.nodes[i]->detachAllObjects(); }
            if (i < r.ents.size() && r.ents[i]) r.sm->destroyEntity(r.ents[i]);
            if (r.nodes[i]) r.sm->destroySceneNode(r.nodes[i]);
        }
        r.nodes.clear(); r.ents.clear();
    }

    // Cloth step 0: load leaf_testflap.mesh (+ .skeleton) as our own skinned entity and take
    // manual control of its bones. Failure only disables the flap, never the beads.
    // ---- skeleton pointer without trusting the header's Entity layout
    // Entity::getSkeleton() is inline (reads mSkeletonInstance at the header's offset), so if
    // KenshiLib's Ogre header doesn't match Kenshi's build it returns garbage. Instead, find
    // where the body entity really stores the skeleton that Kenshi's own (exported)
    // AppearanceBase::getSkeleton() returns, and read the flap's pointer from the same offset.
    struct EntityPeek : public Ogre::Entity
    {
        static size_t HeaderSkeletonOffset() { return offsetof(EntityPeek, mSkeletonInstance); }
    };
    int  s_skelOffset = -1;        // byte offset of mSkeletonInstance in Ogre::Entity, -1 = unknown
    bool s_variantFailed[FLAP_VARIANTS] = { false, false, false, false };   // a fault turns that variant off for the session
    int  s_flapStep   = 0;         // last step reached while creating a flap (for the fault log)

    const char* FlapVariantName(int v)
    {
        switch (v)
        {
        case FLAP_GPU_SKINNED:   return "A left: GPU, clone of 'Skinned'";
        case FLAP_CPU_FORCED:    return "B middle: CPU forced, StaticObject + addSoftwareAnimationRequest";
        case FLAP_GPU_CHARACTER: return "C right: GPU, clone of 'Character'";
        case FLAP_WAVE:          return "D far right: vertex wave (own mesh, dynamic vertex buffer, F92)";
        default:                 return "?";
        }
    }
    // left / middle / right on the upper back, in model units
    const float FLAP_VARIANT_X[FLAP_VARIANTS] = { -2.6f, 0.0f, 2.6f, 5.2f };
    const float FLAP_VARIANT_SCALE = 0.6f;   // each flap is 4 x 6 units at scale 1

    int FindSkeletonOffset(Ogre::Entity* body, const void* skel)
    {
        __try
        {
            const unsigned char* p = reinterpret_cast<const unsigned char*>(body);
            for (int off = 8; off < 0x800; off += 8)
                if (*reinterpret_cast<const void* const*>(p + off) == skel) return off;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
        return -1;
    }

    // A pointer is accepted as a skeleton only if its vtable lives in OgreMain and it reports a
    // sane bone count. Guarded, so a garbage pointer is rejected instead of crashing.
    bool InOgreMain(const void* p)
    {
        static const unsigned char* base = NULL;
        static size_t size = 0;
        if (!base)
        {
            HMODULE m = GetModuleHandleA("OgreMain_x64.dll");
            if (!m) return false;
            const IMAGE_DOS_HEADER* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(m);
            const IMAGE_NT_HEADERS* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const unsigned char*>(m) + dos->e_lfanew);
            base = reinterpret_cast<const unsigned char*>(m);
            size = nt->OptionalHeader.SizeOfImage;
        }
        const unsigned char* q = reinterpret_cast<const unsigned char*>(p);
        return q >= base && q < base + size;
    }

    int SkeletonBonesOrMinus1(Ogre::OldSkeletonInstance* sk)
    {
        __try
        {
            if (!sk) return -1;
            if (!InOgreMain(*reinterpret_cast<void* const*>(sk))) return -1;   // vtable check
            int n = (int)sk->getNumBones();
            return (n > 0 && n < 256) ? n : -1;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    Ogre::OldSkeletonInstance* ReadSkeletonAt(Ogre::Entity* e, int off)
    {
        __try { return *reinterpret_cast<Ogre::OldSkeletonInstance* const*>(reinterpret_cast<const unsigned char*>(e) + off); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
    }

    Ogre::OldSkeletonInstance* EntitySkeleton(Ogre::Entity* e)
    {
        if (!e || s_skelOffset < 0) return NULL;
        return *reinterpret_cast<Ogre::OldSkeletonInstance* const*>(reinterpret_cast<const unsigned char*>(e) + s_skelOffset);
    }

    const char* FlapStepName(int s)
    {
        static const char* const names[] = { "start", "createEntity", "createSceneNode", "setMaterialName",
                                             "render settings", "attachObject", "find skeleton", "bone setup", "done" };
        return (s >= 0 && s <= 8) ? names[s] : "?";
    }

    void CreateTestFlapSteps(Rig& r, AppearanceBase* ap, Ogre::Entity* body, int v)
    {
        Flap& f = r.flaps[v];
        s_flapStep = 1; Ogre::Entity* e = r.sm->createEntity(v == FLAP_WAVE ? MESH_WAVE_TEST : MESH_TEST_FLAP);
        s_flapStep = 2; Ogre::SceneNode* n = r.space->createChildSceneNode();
        r.ents.push_back(e); r.nodes.push_back(n);          // tracked at once, so cleanup always covers them
        f.ent = e; f.node = n;
        s_flapStep = 3;
        const char* mat = MATERIAL_NAME;
        if ((v == FLAP_GPU_SKINNED || v == FLAP_WAVE) && EnsureMaterialClone("Skinned", "LEAF_TestFlap_Skinned")) mat = "LEAF_TestFlap_Skinned";
        if (v == FLAP_GPU_CHARACTER && EnsureMaterialClone("Character", "LEAF_TestFlap_Character")) mat = "LEAF_TestFlap_Character";
        if (mat != MATERIAL_NAME || s_materialReady) e->setMaterialName(mat);
        if (v == FLAP_CPU_FORCED) e->addSoftwareAnimationRequest(false);
        {
            char mb[260];
            _snprintf_s(mb, sizeof(mb), _TRUNCATE, "test flap %s: material %s, hardware skinning=%d",
                        FlapVariantName(v), mat, (int)e->isHardwareAnimationEnabled());
            RLog(mb);
        }
        s_flapStep = 4;
        if (body)
        {
            e->setVisibilityFlags(body->getVisibilityFlags());
            e->setRenderQueueGroup(body->getRenderQueueGroup());
        }
        e->setCastShadows(true);
        s_flapStep = 5; n->attachObject(e);

        s_flapStep = 6;
        if (s_skelOffset < 0)
        {
            const int headerOff = (int)EntityPeek::HeaderSkeletonOffset();
            int found = body ? FindSkeletonOffset(body, ap->getSkeleton()) : -1;
            char b[260];
            _snprintf_s(b, sizeof(b), _TRUNCATE, "Entity skeleton pointer: body scan found +0x%X, header says +0x%X%s",
                        found, headerOff, found < 0 ? " (scan failed)" : (found == headerOff ? " (match)" : " (MISMATCH: header layout differs)"));
            RLog(b);
            // use an offset only if the flap's pointer there really is a skeleton
            if (found >= 0 && SkeletonBonesOrMinus1(ReadSkeletonAt(e, found)) > 0) s_skelOffset = found;
            else if (SkeletonBonesOrMinus1(ReadSkeletonAt(e, headerOff)) > 0)     s_skelOffset = headerOff;
            _snprintf_s(b, sizeof(b), _TRUNCATE, "Entity skeleton offset in use: %s",
                        s_skelOffset < 0 ? "NONE (flap will hang without bending)" : (s_skelOffset == found ? "body scan" : "header"));
            RLog(b);
        }
        Ogre::OldSkeletonInstance* sk = EntitySkeleton(e);
        char b[260];
        _snprintf_s(b, sizeof(b), _TRUNCATE, "test flap %s created: skeleton=%s bones=%u",
                    FlapVariantName(v), sk ? "yes" : "NO", sk ? (unsigned)sk->getNumBones() : 0u);
        RLog(b);
        if (!sk) { s_flapStep = 8; return; }
        s_flapStep = 7;
        for (int i = 0; i < FLAP_BONES && i < (int)sk->getNumBones(); ++i)
        {
            Ogre::OldBone* bone = sk->getBone((unsigned short)i);
            bone->setManuallyControlled(true);
            f.bones[i] = bone;
            f.init[i]  = bone->getInitialOrientation();
            // swing axis: the flap's normal (mesh +Z) in this bone's bind-pose frame, so the flap
            // swings sideways in its own plane like a pendulum (clearly visible from behind)
            Ogre::Vector3 ax = bone->_getDerivedOrientation().Inverse() * Ogre::Vector3::UNIT_Z;
            if (!(ax.squaredLength() > 0.25f)) ax = Ogre::Vector3::UNIT_Z;   // bind pose not ready: any sane axis
            ax.normalise();
            f.axis[i] = ax;
        }
        sk->_notifyManualBonesDirty();
        s_flapStep = 8;
    }

    // Bend a flap's lower bones, then make Ogre apply it NOW: Kenshi never asks Ogre to update
    // the animation of an entity it doesn't own, so the pose (and skinning) has to be forced
    // with Entity::_updateAnimation() (exported). Guarded: a fault only disables that flap.
    int SafeAnimateFlap(Flap& f, bool still)
    {
        __try
        {
            Ogre::OldSkeletonInstance* sk = EntitySkeleton(f.ent);
            if (!sk || !f.bones[1]) return 0;
            for (int i = 1; i < FLAP_BONES; ++i)   // bone 0 stays fixed at the top
                if (f.bones[i] && !still)   // flap D keeps its bones still: any motion is the vertex writes
                {
                    float a = 0.6f * sinf(s_clock * 2.2f - 0.9f * (float)i);
                    f.bones[i]->setOrientation(f.init[i] * Ogre::Quaternion(Ogre::Radian(a), f.axis[i]));
                }
            sk->_notifyManualBonesDirty();
            f.ent->_updateAnimation();
            return 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    int SafeCreateTestFlapSteps(Rig& r, AppearanceBase* ap, Ogre::Entity* body, int v)
    {
        __try { CreateTestFlapSteps(r, ap, body, v); return 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    void DisableFlap(Flap& f)
    {
        // keep the entity tracked in nodes/ents for cleanup, but stop driving it
        for (int i = 0; i < FLAP_BONES; ++i) f.bones[i] = NULL;
        f.node = NULL;
        f.ent = NULL;
    }

    void CreateTestFlaps(Rig& r, AppearanceBase* ap, Ogre::Entity* body)
    {
        for (int v = 0; v < FLAP_VARIANTS; ++v)
        {
            if (s_variantFailed[v]) continue;
            if (v == FLAP_WAVE ? !g_settings.vertexWaveTest : !g_settings.testFlap) continue;
            if (v == FLAP_WAVE && !PrepareWaveMesh()) { s_variantFailed[v] = true; RErr("test flap D: the wave mesh could not be loaded with a dynamic buffer - flap D is off for the session"); continue; }
            s_flapStep = 0;
            if (SafeCreateTestFlapSteps(r, ap, body, v) == 0) continue;
            s_variantFailed[v] = true;
            DisableFlap(r.flaps[v]);
            char b[260];
            _snprintf_s(b, sizeof(b), _TRUNCATE, "test flap %s FAILED at step %d (%s) - this variant is off for the session; beads and other flaps keep working",
                        FlapVariantName(v), s_flapStep, FlapStepName(s_flapStep));
            RErr(b);
        }
    }

    // C1: create the cape entity and node only; skeleton, bones and the skip flag are set up on its first update
    // (the helpers for those live further down). A fault only turns the cape off for this rig.
    static int s_capeStep = 0;
    static int s_capeChildNodes = 0, s_capeOnCharNode = 0;   // F125: capes hung portrait-safe vs on the character node
    // 2026-11-01 first run: the Character clone rendered BLACK (it's the body-skin shader: maskMap white = "all skin", and
    // the cape has no skin colour). Default now: a Skinned clone (Kenshi's armour shader) with black.dds as the dye mask
    // (R = G = 0: no dye areas, so the diffuse shows as it is; F29). CapeMaterial=1 tries Character with a black skin mask.
    // 2 = the first build's exact material (Character clone + Tiling_Cloth, nothing else): seen in game (black), the control
    // 2026-11-06 (rigged capes): one material clone per cape mesh and texture set. The C1 test cape with no texture keys keeps
    // its old names (LEAF_TestCape_Skinned / _CharacterMask / _Control); any other mesh or texture adds "_<mesh stem>[_<diffuse
    // stem>]". Textures: CapeDiffuse / CapeNormal / CapeColor when Ogre can find them (else logged, Kenshi's Tiling_Cloth and
    // black.dds as before). Built from the settings at creation time (new rigs only, like TestCape).
    static char s_capeMatName[160] = { 0 };
    static void StemOf(const char* f, char* out, size_t n)
    {
        const char* s = f; for (const char* q = f; *q; ++q) if (*q == '\\' || *q == '/') s = q + 1;
        size_t k = 0; for (; s[k] && s[k] != '.' && k + 1 < n; ++k) out[k] = s[k]; out[k] = 0;
    }
    static const char* CapeMaterialName()
    {
        const char* base = g_settings.capeMaterial == 2 ? "LEAF_TestCape_Control" : (g_settings.capeMaterial == 1 ? "LEAF_TestCape_CharacterMask" : "LEAF_TestCape_Skinned");
        const bool plain = _stricmp(g_settings.testCapeMesh, MESH_TEST_CAPE) == 0 && !g_settings.capeDiffuse[0] && !g_settings.capeNormal[0] && !g_settings.capeColor[0];
        if (plain) { strcpy_s(s_capeMatName, base); return s_capeMatName; }
        char ms[64], ds[64]; StemOf(g_settings.testCapeMesh, ms, sizeof(ms)); StemOf(g_settings.capeDiffuse, ds, sizeof(ds));
        _snprintf_s(s_capeMatName, sizeof(s_capeMatName), _TRUNCATE, "%s_%s%s%s%s%s", base, ms, ds[0] ? "_" : "", ds, g_settings.capeNormal[0] ? "_n" : "", g_settings.capeColor[0] ? "_c" : "");
        return s_capeMatName;
    }
    static bool CapeTexOk(const char* t) { return t && t[0] && Ogre::ResourceGroupManager::getSingleton().resourceExistsInAnyGroup(t); }
    static bool EnsureCapeMaterial()
    {
        Ogre::MaterialManager& mm = Ogre::MaterialManager::getSingleton();
        const bool skinned = g_settings.capeMaterial == 0;
        const char* name = CapeMaterialName();
        if (!mm.getByName(name).isNull()) return true;
        Ogre::MaterialPtr base = mm.getByName(skinned ? "Skinned" : "Character");
        if (base.isNull()) { RErr(skinned ? "test cape: Kenshi material 'Skinned' not found" : "test cape: Kenshi material 'Character' not found"); return false; }
        Ogre::MaterialPtr m = base->clone(name);
        Ogre::Pass* pass = m->getTechnique(0) ? m->getTechnique(0)->getPass(0) : NULL;
        const bool cloth = Ogre::ResourceGroupManager::getSingleton().resourceExistsInAnyGroup("Tiling_Cloth_diffuse.dds");
        const bool dOk = CapeTexOk(g_settings.capeDiffuse), nOk = CapeTexOk(g_settings.capeNormal), cOk = CapeTexOk(g_settings.capeColor);
        if (g_settings.capeDiffuse[0] && !dOk) { char e[200]; _snprintf_s(e, sizeof(e), _TRUNCATE, "test cape: CapeDiffuse '%s' not found by Ogre - Tiling_Cloth used", g_settings.capeDiffuse); RErr(e); }
        if (g_settings.capeNormal[0] && !nOk) { char e[200]; _snprintf_s(e, sizeof(e), _TRUNCATE, "test cape: CapeNormal '%s' not found by Ogre - Tiling_Cloth used", g_settings.capeNormal); RErr(e); }
        if (g_settings.capeColor[0] && !cOk) { char e[200]; _snprintf_s(e, sizeof(e), _TRUNCATE, "test cape: CapeColor '%s' not found by Ogre - black.dds used", g_settings.capeColor); RErr(e); }
        if (pass)
        {
            Ogre::TextureUnitState* d = pass->getTextureUnitState("diffuseMap");
            Ogre::TextureUnitState* n = pass->getTextureUnitState("normalMap");
            if (d) d->setTextureName(dOk ? g_settings.capeDiffuse : (cloth ? "Tiling_Cloth_diffuse.dds" : TEX_DIFFUSE));
            if (n) n->setTextureName(nOk ? g_settings.capeNormal : (cloth ? "Tiling_Cloth_normal.dds" : TEX_NORMAL));
            if (g_settings.capeMaterial != 2)
            {
                Ogre::TextureUnitState* k = pass->getTextureUnitState(skinned ? "colorMap" : "maskMap");
                if (k) k->setTextureName(cOk && skinned ? g_settings.capeColor : "black.dds");
                else RErr(skinned ? "test cape: no colorMap unit in the Skinned clone" : "test cape: no maskMap unit in the Character clone");
            }
        }
        m->load();
        char b[400]; _snprintf_s(b, sizeof(b), _TRUNCATE, "test cape: material %s ready (clone of '%s', %s = %s, diffuse %s, normal %s)", name,
                                 skinned ? "Skinned" : "Character", skinned ? "dye mask colorMap" : "skin mask maskMap", cOk && skinned ? g_settings.capeColor : "black.dds",
                                 dOk ? g_settings.capeDiffuse : (cloth ? "Kenshi's Tiling_Cloth" : "the bead texture (Tiling_Cloth not found)"), nOk ? g_settings.capeNormal : "default");
        RLog(b);
        return true;
    }
    static bool MeshLayoutOk(const char* meshName, const char* matName);   // F77 guard, defined after the draw-state readout

    static void CreateTestCapeSteps(Rig& r, Ogre::Entity* body)
    {
        const char* mesh = !r.capeMesh.empty() ? r.capeMesh.c_str() : (g_settings.testCapeMesh[0] ? g_settings.testCapeMesh : MESH_TEST_CAPE);
        if (!Ogre::ResourceGroupManager::getSingleton().resourceExistsInAnyGroup(mesh))
        { char e[200]; _snprintf_s(e, sizeof(e), _TRUNCATE, "test cape: TestCapeMesh '%s' not found by Ogre (is it in an enabled mod folder?) - no cape, beads keep working", mesh); RErr(e); r.cape.failed = true; return; }
        if (EnsureCapeMaterial() && !MeshLayoutOk(mesh, CapeMaterialName())) { r.cape.failed = true; RErr("test cape: not created (layout check failed) - beads keep working"); return; }
        r.cape.meshName = mesh; r.cape.matName = CapeMaterialName(); r.capeMatState = 0;   // a new cape entity takes the worn item's materials again (SyncWornCape)
        s_capeStep = 1; Ogre::Entity* e = r.sm->createEntity(mesh);
        r.cape.ent = e; r.cape.sm = r.sm;
        s_capeStep = 2; r.cape.node = r.space->createChildSceneNode();
        s_capeStep = 3; if (EnsureCapeMaterial()) e->setMaterialName(r.cape.matName);
        s_capeStep = 4;
        if (body) { e->setVisibilityFlags(body->getVisibilityFlags()); e->setRenderQueueGroup(body->getRenderQueueGroup()); }
        e->setCastShadows(true);
        s_capeStep = 5; r.cape.node->attachObject(e);
        s_capeStep = 6;
        char b[300]; _snprintf_s(b, sizeof(b), _TRUNCATE, "test cape created: %s, material %s (hardware skinning=%d)", mesh, r.cape.matName.c_str(), (int)e->isHardwareAnimationEnabled());
        RLog(b);
    }
    static void CreateTestCape(Rig& r, Ogre::Entity* body)
    {
        s_capeStep = 0;
        __try { CreateTestCapeSteps(r, body); return; }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
        r.cape.failed = true;
        char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "test cape FAILED at creation step %d - off for this wearer (beads keep working)", s_capeStep);
        RErr(b);
    }

    bool CreateVisuals(Rig& r, AppearanceBase* ap)
    {
        Ogre::SceneNode* charNode = ap->getSceneNode();
        if (!charNode) return false;
        r.sm = charNode->getCreator();
        if (!r.sm) return false;
        EnsureMaterial();
        // Kenshi uses a floating (scene-relative) origin and its own root node, so hang the beads
        // in the same space as the character: under the character node's parent.
        r.space = charNode->getParentSceneNode();
        if (!r.space) r.space = r.sm->getRootSceneNode();
        // Copy the body's render settings so the beads draw in the same pass/visibility mask as the
        // character (defaults from createEntity don't match what Kenshi's renderer draws).
        Ogre::Entity* body = ap->getBody();
        r.nBeads = r.kind == BEADS_PRAYER ? leaf::necklace::N - 2 : (r.kind == RIG_CAPE ? -1 : BEAD_COUNT);   // the necklace: a bead on every free particle; a cape-only wearer: none
        if (r.kind == RIG_CAPE) r.nodes.push_back(r.space->createChildSceneNode());   // one empty node = "visuals made" (no entity on it)
        for (int i = 0; i <= r.nBeads; ++i)
        {
            const char* mesh = (i == r.nBeads) ? MESH_MEDALLION : ((i % 5 == 4) ? MESH_BEAD_B : MESH_BEAD_A);
            Ogre::Entity* e = r.sm->createEntity(mesh);
            if (s_materialReady) e->setMaterialName(MATERIAL_NAME);
            if (body)
            {
                e->setVisibilityFlags(body->getVisibilityFlags());
                e->setRenderQueueGroup(body->getRenderQueueGroup());
            }
            e->setCastShadows(true);
            Ogre::SceneNode* n = r.space->createChildSceneNode();
            n->attachObject(e);
            r.ents.push_back(e);
            r.nodes.push_back(n);
        }
        if ((g_settings.testFlap || g_settings.vertexWaveTest) && r.kind == BEADS_RADIANT) CreateTestFlaps(r, ap, body);
        if (!r.capeMesh.empty()) CreateTestCape(r, body);                                    // the worn item's leaf.json rig_mesh
        else if (g_settings.testCape && r.kind == BEADS_RADIANT) CreateTestCape(r, body);   // TestCape=1 (dev): on Radiant wearers
        return true;
    }

    // ------------------------------------------------------------ per frame
    struct ModelToWorld
    {
        Ogre::Vector3 p, s; Ogre::Quaternion q;
        Ogre::Vector3 operator()(const Ogre::Vector3& v) const { return p + q * (s * v); }
    };

    // Ogre::Bone offset transform applied to a bind-pose model-space point.
    // OldBone's binding-pose getters are INLINE member reads in KenshiLib's header (F6 risk; the cloth
    // scan read garbage through them, F42). Kenshi itself calls the exports, so LEAF does too.
    typedef const Ogre::Vector3& (__fastcall *BoneVecFn)(const Ogre::OldBone*);
    typedef const Ogre::Quaternion& (__fastcall *BoneQuatFn)(const Ogre::OldBone*);
    static BoneVecFn  s_bindInvPos = NULL, s_bindInvScale = NULL;
    static BoneQuatFn s_bindInvOri = NULL;
    static bool ResolveBindPose()
    {
        if (s_bindInvPos && s_bindInvScale && s_bindInvOri) return true;
        HMODULE ogre = GetModuleHandleA("OgreMain_x64.dll");
        if (!ogre) return false;
        s_bindInvPos   = (BoneVecFn)GetProcAddress(ogre, "?_getBindingPoseInversePosition@OldBone@Ogre@@QEBAAEBVVector3@2@XZ");
        s_bindInvScale = (BoneVecFn)GetProcAddress(ogre, "?_getBindingPoseInverseScale@OldBone@Ogre@@QEBAAEBVVector3@2@XZ");
        s_bindInvOri   = (BoneQuatFn)GetProcAddress(ogre, "?_getBindingPoseInverseOrientation@OldBone@Ogre@@QEBAAEBVQuaternion@2@XZ");
        return s_bindInvPos && s_bindInvScale && s_bindInvOri;
    }

    // bind-pose model-space point -> current model space (Ogre's offset transform; matches how
    // MeshDataLookup::init builds bone-local verts: local = invQ * (v + invP), F33)
    Ogre::Vector3 SkinPoint(Ogre::OldBone* b, const Ogre::Vector3& bindPoint)
    {
        if (!ResolveBindPose()) return b->_getDerivedPosition();
        Ogre::Vector3    locScale = b->_getDerivedScale() * s_bindInvScale(b);
        Ogre::Quaternion locRot   = b->_getDerivedOrientation() * s_bindInvOri(b);
        Ogre::Vector3    locPos   = b->_getDerivedPosition() + locRot * (locScale * s_bindInvPos(b));
        return locPos + locRot * (locScale * bindPoint);
    }

    Ogre::Vector3 BoneWorld(Rig& r, AppearanceBase* ap, const ModelToWorld& m2w, int source,
                            const std::string& name, Ogre::OldBone* bone)
    {
        switch (source)
        {
        case BONE_SRC_CHAR_WORLD: return r.ch->getBoneWorldPosition(name);
        case BONE_SRC_AP_RAW:     return ap->getBonePosition(name);
        case BONE_SRC_AP_MODEL:   return m2w(ap->getBonePosition(name));
        default:                  return bone ? m2w(bone->_getDerivedPosition()) : m2w.p;
        }
    }

    // ------------------------------------------------------------ body collision (fallback capsules)
    const std::string& BodyBoneName(int i)
    {
        static std::string names[BB_COUNT];
        static bool ready = false;
        if (!ready) { for (int k = 0; k < BB_COUNT; ++k) names[k] = BODY_BONE_NAMES[k]; ready = true; }
        return names[i];
    }

    // Weight (kg) of the item worn in a slot, -1 if empty. Uses the virtual getItemWeightSingle().
    float SlotWeightOrMinus1(Character* c, AttachSlot slot)
    {
        Inventory* inv = c->getInventory();
        if (!inv) return -1.0f;
        InventorySection* s = inv->getSectionOfType(slot);
        if (!s) return -1.0f;
        Item* it = s->getItem();
        if (!it) it = s->getItemAt(0, 0);
        if (!it) return -1.0f;
        return it->getItemWeightSingle();
    }

    // Armour bulk guess: heavier worn items push the capsules out further, up to a per-slot maximum
    // (model units). Heavy plate ~15-20 kg gets the full amount; a shirt barely changes anything.
    float BulkFromWeight(float kg, float maxUnits)
    {
        if (!(kg > 0)) return 0.0f;
        float t = kg / 20.0f; if (t > 1) t = 1;
        return 0.15f * maxUnits + 0.85f * maxUnits * t;   // anything worn adds a little
    }

    int SafeReadBulk(Character* c, Bulk& out)
    {
        __try
        {
            Bulk b;
            b.body  = BulkFromWeight(SlotWeightOrMinus1(c, ATTACH_BODY),  0.50f);
            b.shirt = BulkFromWeight(SlotWeightOrMinus1(c, ATTACH_SHIRT), 0.12f);
            b.legs  = BulkFromWeight(SlotWeightOrMinus1(c, ATTACH_LEGS),  0.30f);
            b.boots = BulkFromWeight(SlotWeightOrMinus1(c, ATTACH_BOOTS), 0.25f);
            b.pack  = SlotWeightOrMinus1(c, ATTACH_BACKPACK) >= 0.0f;
            out = b;
            return 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    struct ModelToWorld;   // defined below
    Ogre::Vector3 BoneWorld(Rig& r, AppearanceBase* ap, const ModelToWorld& m2w, int source,
                            const std::string& name, Ogre::OldBone* bone);

    // 2026-11-11: a thigh tilted more than ~35 deg from hanging straight down (sneak, crouch, climb, high step). Only then
    // does the leg rule apply (GridCloth AddCollider leg=true); a standing or walking leg keeps the drape allowance.
    inline bool ThighRaised(const leaf::Capsule& c)
    {
        const float dx = c.b.x - c.a.x, dy = c.b.y - c.a.y, dz = c.b.z - c.a.z, l = sqrtf(dx * dx + dy * dy + dz * dz);
        return l > 1e-4f && (-dy / l) < 0.82f;   // cos(35 deg)
    }

    // the bead settings for BeadStep.h, from LEAF.ini
    inline beads::Params BeadParams()
    {
        beads::Params p;
        p.drag = g_settings.drag; p.gravityScale = g_settings.gravityScale; p.thighRadius = g_settings.thighRadius;
        p.legCollision = g_settings.legCollision; p.groundCollision = g_settings.groundCollision; p.hullFit = g_settings.hullFit;
        p.beadLayer = g_settings.beadLayer;
        p.prayerHold = g_settings.prayerHold; p.prayerLift = g_settings.prayerLift; p.prayerWind = g_settings.prayerWind; p.prayerGap = g_settings.prayerGap;
        p.prayerModel = g_settings.prayerModel;
        p.prayerFreq = g_settings.prayerFreq; p.prayerDamp = g_settings.prayerDamp; p.prayerInertia = g_settings.prayerInertia;
        p.prayerCarry = g_settings.prayerCarry; p.prayerHang = g_settings.prayerHang; p.prayerSoftMid = g_settings.prayerSoftMid; p.prayerSwingMax = g_settings.prayerSwingMax;
        return p;
    }
    // the cape settings for CapeStep.h, from LEAF.ini
    inline leaf::capestep::Params CapeParams()
    {
        leaf::capestep::Params p;
        p.capeDrag = g_settings.capeDrag; p.liveDrag = g_settings.liveDrag; p.capeGravity = g_settings.capeGravity; p.liveWeight = g_settings.liveWeight;
        p.capeInertia = g_settings.capeInertia; p.capeBend = g_settings.capeBend; p.capeShear = g_settings.capeShear; p.capeDamp = g_settings.capeDamp;
        p.capeMaxTwist = g_settings.capeMaxTwist; p.capeLimits = g_settings.capeLimits;
        p.capeFlutter = g_settings.capeFlutter; p.capeFlutterHz = g_settings.capeFlutterHz; p.capeFlutterGain = g_settings.capeFlutterGain;
        p.capeFrontHold = g_settings.capeFrontHold; p.capeFrontLeash = g_settings.capeFrontLeash; p.capeBackLeash = g_settings.capeBackLeash; p.capeHoldWind = g_settings.capeHoldWind;
        p.capeBack = g_settings.capeBack; p.capePackBack = g_settings.capePackBack; p.capePack = g_settings.capePack;
        p.capeOverArmour = g_settings.capeOverArmour; p.capeOverMargin = g_settings.capeOverMargin; p.capeOverMax = g_settings.capeOverMax; p.capeOverTop = g_settings.capeOverTop;
        p.capeYoke = g_settings.capeYoke; p.capeYokeMin = g_settings.capeYokeMin; p.capeYokeMax = g_settings.capeYokeMax;
        p.strandGravity = g_settings.strandGravity; p.strandDamp = g_settings.strandDamp; p.strandAirDrag = g_settings.strandAirDrag; p.strandMass = g_settings.strandMass;
        p.strandMaxBend = g_settings.strandMaxBend; p.strandRootBend = g_settings.strandRootBend; p.strandStretch = g_settings.strandStretch; p.strandHang = g_settings.strandHang;
        p.strandHold = g_settings.strandHold; p.strandHoldBody = g_settings.strandHoldBody;
        return p;
    }
    inline beads::Q ToQ(const Ogre::Quaternion& q) { return beads::Q(q.w, q.x, q.y, q.z); }
    // BeadStep check (2026-11-17): BeadStep.h does Ogre's quaternion rotate / inverse with Ogre's published formulas; for the
    // first 600 calls compare them with OgreMain's own and log the outcome once (a difference would change the beads' numbers)
    static long s_bsChecks = 0, s_bsMismatch = 0; static bool s_bsLogged = false;
    inline void BeadStepCheck(const Ogre::Quaternion& q, const Ogre::Vector3& v)
    {
        if (s_bsChecks >= 600) return;
        ++s_bsChecks;
        const Ogre::Vector3 a = q * v; const V3 b = beads::Rot(ToQ(q), ToV3(v));
        const Ogre::Quaternion qi = q.Inverse(); const beads::Q bi = beads::Inv(ToQ(q));
        if (a.x != b.x || a.y != b.y || a.z != b.z || qi.w != bi.w || qi.x != bi.x || qi.y != bi.y || qi.z != bi.z) ++s_bsMismatch;
        if (s_bsChecks == 600 && !s_bsLogged)
        {
            s_bsLogged = true;
            char b2[200]; _snprintf_s(b2, sizeof(b2), _TRUNCATE, "BeadStep check: %ld rotations and inverses compared with Ogre's own, %ld different%s",
                                      s_bsChecks, s_bsMismatch, s_bsMismatch ? " - THE BEADS' NUMBERS CHANGED (BeadStep.h Rot / Inv)" : " (bit-exact)");
            if (s_bsMismatch) RErr(b2); else RLog(b2);
        }
    }

    // Build the fallback body capsules for this frame. Radii are for a human (model units), scaled
    // by the character's measured pelvis height (race size) and inflated by the armour-bulk guess.
    int BuildBodyCapsules(Rig& r, AppearanceBase* ap, const ModelToWorld& m2w, int src, float worldPerModel,
                          const Ogre::Vector3& pelvis, const Ogre::Vector3& feet, const Ogre::Quaternion& charQ)
    {
        Ogre::Vector3 P[BB_COUNT];
        bool have[BB_COUNT];
        for (int i = 0; i < BB_COUNT; ++i)
        {
            have[i] = r.bones.body[i] != NULL;
            P[i] = have[i] ? BoneWorld(r, ap, m2w, src, BodyBoneName(i), r.bones.body[i]) : Ogre::Vector3::ZERO;
        }
        V3 PV[BB_COUNT];
        for (int i = 0; i < BB_COUNT; ++i) PV[i] = ToV3(P[i]);
        const beads::Params prm = BeadParams();
        const beads::Fit fit = { r.fitR, r.fitRHalf, r.fitShift, r.fitValid };
        const beads::CapsOut o = { r.caps, r.capKind, r.capBase, r.capFallback, MAX_BODY_CAPS };
        const int n = beads::BodyCaps(PV, have, worldPerModel, pelvis.y, feet.y, r.raceScale, r.bulk, prm, fit, ToQ(charQ), o);
        r.numCaps = n;
        return n;
    }

    // LEAF's garment copies can sit on the character's own node (like Kenshi's worn items, F45);
    // every LEAF scan of that node skips them.
    static std::set<const Ogre::MovableObject*> s_leafCopies;
    static bool IsLeafCopy(const Ogre::MovableObject* mo) { return s_leafCopies.find(mo) != s_leafCopies.end(); }

    // ------------------------------------------------------------ body hull, test 1: probe
    // Logs what Kenshi's own vertex data looks like, so the hull fit can be designed on facts:
    //  - body: AppearanceBase::getRandomVertex / getVertexPosition / getVertexWorldPosition vs the bone
    //  - every object attached to the character node (type, mesh name)
    //  - Kenshi's cached MeshDataLookup per mesh (au->getMeshData): vertex count, bounds, per-bone counts
    // All exported/virtual calls; MeshDataLookup's vertCount/verts are raw members, so they're
    // sanity-checked before use. Runs inside SEH (SafeHullProbe).
    const char* const PROBE_BONES[] = { "Bip01 Pelvis", "Bip01 L Thigh", "Bip01 Spine1", "Bip01 Spine2" };

    void LogLookup(const char* tag, const std::string& meshName, MeshDataLookup* md)
    {
        char b[600];
        if (!md) { _snprintf_s(b, sizeof(b), _TRUNCATE, "hull probe %s '%s': no MeshDataLookup", tag, meshName.c_str()); RLog(b); return; }
        unsigned long long n = md->vertCount;
        const Ogre::Vector3* v = md->verts;
        if (n == 0 || n > 500000 || !v)
        {
            _snprintf_s(b, sizeof(b), _TRUNCATE, "hull probe %s '%s': lookup %p looks invalid (vertCount=%llu verts=%p)", tag, meshName.c_str(), md, n, v);
            RLog(b); return;
        }
        Ogre::Vector3 mn = v[0], mx = v[0];
        for (unsigned long long i = 1; i < n; ++i) { mn.makeFloor(v[i]); mx.makeCeil(v[i]); }
        _snprintf_s(b, sizeof(b), _TRUNCATE, "hull probe %s '%s': vertCount=%llu bbox min=(%.2f,%.2f,%.2f) max=(%.2f,%.2f,%.2f)",
                    tag, meshName.c_str(), n, mn.x, mn.y, mn.z, mx.x, mx.y, mx.z);
        RLog(b);
        // per-bone vertex lists (front/back) through the exported KingOfRenderThread::getBonesVertices
        if (au)
        {
            char line[600]; int w = _snprintf_s(line, sizeof(line), _TRUNCATE, "hull probe %s per-bone verts (front/back):", tag);
            for (int k = 0; k < 4 && w > 0 && w < (int)sizeof(line) - 60; ++k)
            {
                const std::string bone(PROBE_BONES[k]);
                const lektor<int>& f = au->getBonesVertices(meshName, bone, MeshDataLookup::FRONT);
                const lektor<int>& bk = au->getBonesVertices(meshName, bone, MeshDataLookup::BACK);
                w += _snprintf_s(line + w, sizeof(line) - w, _TRUNCATE, " %s=%u/%u", PROBE_BONES[k] + 6, (unsigned)f.count, (unsigned)bk.count);
            }
            RLog(line);
        }
    }

    void HullProbe(Rig& r, AppearanceBase* ap, const ModelToWorld& m2w, int src)
    {
        char b[600];
        _snprintf_s(b, sizeof(b), _TRUNCATE, "hull probe #%d (bulk body=%.2f shirt=%.2f legs=%.2f boots=%.2f pack=%d)",
                    r.probeCount, r.bulk.body, r.bulk.shirt, r.bulk.legs, r.bulk.boots, (int)r.bulk.pack);
        RLog(b);

        // 1. body vertex helpers vs the bone they belong to
        for (int k = 0; k < 3; ++k)
        {
            const std::string bone(PROBE_BONES[k]);
            int v = ap->getRandomVertex(bone, MeshDataLookup::FRONT);
            if (v < 0) { _snprintf_s(b, sizeof(b), _TRUNCATE, "hull probe body %s: getRandomVertex=%d", PROBE_BONES[k], v); RLog(b); continue; }
            Ogre::Vector3 vp = ap->getVertexPosition(v);
            Ogre::Vector3 vw = ap->getVertexWorldPosition(bone, v);
            Ogre::Vector3 bw = BoneWorld(r, ap, m2w, src, bone, FindBone(r.bones.skel, PROBE_BONES[k]));
            Ogre::Vector3 vwn = vw - m2w.p, bwn = bw - m2w.p;   // relative to the character node
            _snprintf_s(b, sizeof(b), _TRUNCATE,
                "hull probe body %s: vertex %d getVertexPosition=(%.2f,%.2f,%.2f) getVertexWorldPosition-node=(%.2f,%.2f,%.2f) bone-node=(%.2f,%.2f,%.2f) dist(vertexWorld,bone)=%.2f",
                PROBE_BONES[k], v, vp.x, vp.y, vp.z, vwn.x, vwn.y, vwn.z, bwn.x, bwn.y, bwn.z, (vw - bw).length());
            RLog(b);
        }

        // 2. body mesh lookup
        Ogre::Entity* body = ap->getBody();
        if (body && au)
        {
            const std::string bodyMesh = body->getMesh()->getName();
            LogLookup("body", bodyMesh, au->getMeshData(bodyMesh));
        }

        // 3. everything attached to the character node (where does worn armour live?)
        Ogre::SceneNode* cn = ap->getSceneNode();
        if (cn)
        {
            int idx = 0;
            Ogre::SceneNode::ObjectIterator it = cn->getAttachedObjectIterator();
            while (it.hasMoreElements() && idx < 24)
            {
                Ogre::MovableObject* mo = it.getNext();
                if (IsLeafCopy(mo)) continue;
                const std::string& type = mo->getMovableType();
                if (type == "Entity")
                {
                    Ogre::Entity* e = static_cast<Ogre::Entity*>(mo);
                    const std::string meshName = e->getMesh()->getName();
                    char tag[48]; _snprintf_s(tag, sizeof(tag), _TRUNCATE, "attached[%d]%s", idx, e == body ? " (body)" : "");
                    MeshDataLookup* md = au ? au->getMeshData(meshName) : NULL;
                    if (!md && au && e != body)
                    {
                        au->analyseModel(meshName, e);   // ask Kenshi to build its lookup for this mesh
                        md = au->getMeshData(meshName);
                        _snprintf_s(b, sizeof(b), _TRUNCATE, "hull probe %s '%s': no lookup yet, analyseModel -> %s", tag, meshName.c_str(), md ? "built" : "still none");
                        RLog(b);
                    }
                    LogLookup(tag, meshName, md);
                }
                else
                {
                    _snprintf_s(b, sizeof(b), _TRUNCATE, "hull probe attached[%d]: %s", idx, type.c_str());
                    RLog(b);
                }
                ++idx;
            }
            _snprintf_s(b, sizeof(b), _TRUNCATE, "hull probe: %d object(s) attached to the character node", idx);
            RLog(b);
        }
    }

    int SafeHullProbe(Rig& r, AppearanceBase* ap, const ModelToWorld& m2w, int src)
    {
        __try { HullProbe(r, ap, m2w, src); return 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    // ------------------------------------------------------------ body hull, tests 3-4: fit radii
    // For every worn armour mesh attached to the character node, take Kenshi's per-bone vertex
    // lists, place each vertex in the current pose and measure its distance to the capsule's
    // segment. All in model space (character node local), converted to scene units at the end.
    //
    // MeshDataLookup verts are BONE-LOCAL (F31, confirmed in game): pose = bone derived transform.
    // Test 2 fitted too big, so test 3:
    //  - keeps only vertices that project onto the segment's own span (t in -0.15..1.15): a
    //    helmet's neck flap weighted to Spine2 no longer widens the torso;
    //  - fits the pelvis from the Pelvis bone only (Bip01 Spine is the waistband above it);
    //  - uses a lower percentile (HullPercentile, default 60): armour verts all lie on the garment
    //    surface, so a high percentile picks up flares, straps and pads;
    //  - keeps a sample of the placed vertices for the ShowHullPoints dot view.
    const float FIT_T_MIN = -0.15f, FIT_T_MAX = 1.15f;

    static float Percentile(std::vector<float>& v, float q)
    {
        if (v.empty()) return -1.0f;
        size_t k = (size_t)(q * (float)(v.size() - 1));
        std::nth_element(v.begin(), v.begin() + k, v.end());
        return v[k];
    }

    // distance from p to segment ab; t = where p projects along it (0 at a, 1 at b)
    static float DistToSegment(const Ogre::Vector3& p, const Ogre::Vector3& a, const Ogre::Vector3& b, float& t)
    {
        Ogre::Vector3 ab = b - a;
        float d2 = ab.squaredLength();
        t = d2 > 1e-8f ? (p - a).dotProduct(ab) / d2 : 0.0f;
        float tc = t < 0 ? 0 : (t > 1 ? 1 : t);
        return (p - (a + ab * tc)).length();
    }

    static Ogre::Vector3 PlaceBoneLocal(Ogre::OldBone* bone, const Ogre::Vector3& v)
    {
        return bone->_getDerivedPosition() + bone->_getDerivedOrientation() * (bone->_getDerivedScale() * v);
    }

    // ------------------------------------------------------------ layers: which slot is each worn mesh in?
    // Layers (body-hull-plan.md): 0 skin = body only; 1 belt = + shirt, pants, boots; 2 over = + body
    // armour; 3 outermost = + backpack and cloaks. The fit for layer L uses only meshes at layer <= L.
    // Slot names come from AppearanceBase::attachedObjects (slot name -> AttachedEntity*). AttachedEntity's
    // layout isn't in KenshiLib's headers, so each one is matched to a worn Ogre::Entity by scanning its
    // first 0x200 bytes for one of the known Entity pointers (the F6 trick: only known pointers count).
    enum { MAX_SLOT_MATCH = 24 };
    struct SlotMatch { Ogre::Entity* e; char slot[40]; };

    static int LayerFromSlot(const char* slot)
    {
        char l[128]; int i = 0;
        for (; slot[i] && i < 127; ++i) l[i] = (char)tolower((unsigned char)slot[i]);
        l[i] = 0;
        // things that don't wrap the body: no collision
        if (strstr(l, "hat") || strstr(l, "hair") || strstr(l, "beard") || strstr(l, "eye") || strstr(l, "weapon") ||
            strstr(l, "belt") || strstr(l, "head") || strstr(l, "neck")) return LAYER_IGNORE;
        if (strstr(l, "shirt") || strstr(l, "pant") || strstr(l, "leg") || strstr(l, "boot") || strstr(l, "shoe") ||
            strstr(l, "glove") || strstr(l, "limb")) return LAYER_BELT;   // limbN = prosthetic limbs (seen: limb3)
        if (strstr(l, "pack") || strstr(l, "back") || strstr(l, "cape") || strstr(l, "cloak")) return LAYER_OUTERMOST;
        return LAYER_OVER;   // body armour, and anything unknown
    }

    // index of the first known entity pointer found in [p, p+0x200), or -1 (SEH: p may be junk)
    static int ScanForEntity(const unsigned char* p, Ogre::Entity* const* ents, int nEnts, int* offOut = NULL)
    {
        __try
        {
            for (int off = 0; off < 0x200; off += 8)
            {
                void* q = *(void* const*)(p + off);
                for (int i = 0; i < nEnts; ++i) if (q == ents[i]) { if (offOut) *offOut = off; return i; }
            }
            return -1;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }
    // One worn mesh, one slot (2026-11-13, user: Lord Yi's poncho ballooned after a Wheatstraw cape went on and off; log:
    // "hull fit slots: 7 of 6 worn mesh(es) matched [... shirt=backpack_small_m.mesh(L1) ... backpack_attach=
    // backpack_small_m.mesh(L3)]", then "measured coat 2.25" where it had been 0.35). The scan of an EMPTY slot's record runs
    // on into its neighbour and finds that one's mesh, so the backpack counted as a shirt = body armour, and the torso fit
    // swallowed it. A mesh found for two slots stays with the slot whose record holds it nearest its start. Pure: slot
    // index + entity index + offset in, kept flags out. Returns the number dropped.
    // (the rule itself: SlotDedupe.h, tests	est_slotdedupe.cpp)
    static long s_slotDupDrops = 0; static int s_slotDupLogs = 0;

    // Slots are looked up BY NAME through Kenshi's exported AppearanceBase::getAttachedEntity(slot).
    // (The first version walked attachedObjects, a boost map, with iteration code compiled into LEAF;
    // every session that walked it shortly before opening Options crashed, F41.) Names seen in game
    // (F42) plus likely extras; extra-slot mods' own names won't be found and count as "over".
    static const char* const KNOWN_SLOTS[] = { "armour", "legs", "boots", "shirt", "head", "belt", "backpack_attach",
        "limb1", "limb2", "limb3", "limb4", "gloves", "neck", "hat", "back", "cape", "cloak" };
    static int MapSlotsImpl(AppearanceBase* ap, Ogre::Entity* const* ents, int nEnts, SlotMatch* out)
    {
        int n = 0;
        int fEnt[MAX_SLOT_MATCH], fOff[MAX_SLOT_MATCH], fSlot[MAX_SLOT_MATCH]; bool keep[MAX_SLOT_MATCH]; int nf = 0;
        for (size_t k = 0; k < sizeof(KNOWN_SLOTS) / sizeof(KNOWN_SLOTS[0]) && nf < MAX_SLOT_MATCH; ++k)
        {
            const std::string slot(KNOWN_SLOTS[k]);
            AttachedEntity* ae = ap->getAttachedEntity(slot);
            if (!ae) continue;
            int off = 0;
            int i = ScanForEntity((const unsigned char*)ae, ents, nEnts, &off);
            if (i < 0) continue;
            fEnt[nf] = i; fOff[nf] = off; fSlot[nf] = (int)k; ++nf;
        }
        const int dropped = leaf::slots::Dedupe(fEnt, fOff, nf, keep);
        s_slotDupDrops += dropped;
        for (int f = 0; f < nf; ++f)
        {
            if (!keep[f])
            {
                if (s_slotDupLogs < 12)
                {
                    ++s_slotDupLogs;
                    int other = -1; for (int g = 0; g < nf; ++g) if (g != f && keep[g] && fEnt[g] == fEnt[f]) other = g;
                    char b[300]; _snprintf_s(b, sizeof(b), _TRUNCATE, "hull fit slots: slot '%s' pointed at the mesh of slot '%s' (found at +0x%X of its record, the other at +0x%X) - an empty slot read into its neighbour; dropped (%ld so far)",
                                             KNOWN_SLOTS[fSlot[f]], other >= 0 ? KNOWN_SLOTS[fSlot[other]] : "?", fOff[f], other >= 0 ? fOff[other] : -1, s_slotDupDrops);
                    RLog(b);
                }
                continue;
            }
            out[n].e = ents[fEnt[f]];
            _snprintf_s(out[n].slot, sizeof(out[n].slot), _TRUNCATE, "%s", KNOWN_SLOTS[fSlot[f]]);
            ++n;
        }
        return n;
    }

    int SafeMapSlots(AppearanceBase* ap, Ogre::Entity* const* ents, int nEnts, SlotMatch* out)
    {
        __try { return MapSlotsImpl(ap, ents, nEnts, out); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    // ------------------------------------------------------------ auto-cloth spike: CPU copy of a worn mesh
    // Opens the worn mesh's .mesh file through Ogre's resource system (finds it in whichever mod
    // provides it) and parses it with MeshFile.h. Only exported/virtual calls: openResource (exported),
    // DataStream::read/close (virtual). DataStream::size() is an inline member read (F6 risk), so the
    // file is read in blocks until read() returns 0. Logged once per mesh name (MeshFileProbe=1).
    static bool ReadResourceBytesImpl(const std::string& name, std::vector<unsigned char>& out)
    {
        Ogre::DataStreamPtr st = Ogre::ResourceGroupManager::getSingleton().openResource(name, "General", true, 0);
        if (st.isNull()) return false;
        unsigned char block[65536];
        for (;;)
        {
            size_t got = st->read(block, sizeof(block));
            if (got == 0 || got > sizeof(block)) break;
            out.insert(out.end(), block, block + got);
            if (out.size() > 256u * 1024u * 1024u) { out.clear(); break; }
        }
        st->close();
        return !out.empty();
    }
    static int SafeReadResourceBytes(const std::string& name, std::vector<unsigned char>& out)
    {
        __try { return ReadResourceBytesImpl(name, out) ? 1 : 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    void MeshFileProbe(const std::string& meshName, unsigned long long kenshiVerts)
    {
        static std::set<std::string> done;
        if (!g_settings.meshFileProbe || done.count(meshName) || done.size() > 200) return;
        done.insert(meshName);
        char b[700];
        std::vector<unsigned char> bytes;
        unsigned long long t0 = GetTickCount64();
        int rc = SafeReadResourceBytes(meshName, bytes);
        if (rc <= 0)
        {
            _snprintf_s(b, sizeof(b), _TRUNCATE, "mesh file '%s': %s", meshName.c_str(), rc < 0 ? "FAULT opening/reading" : "not found / empty");
            RLog(b); return;
        }
        MeshFileData m;
        bool ok = ParseMeshFile(&bytes[0], bytes.size(), m);
        unsigned long long ms = GetTickCount64() - t0;
        if (!ok)
        {
            _snprintf_s(b, sizeof(b), _TRUNCATE, "mesh file '%s': %u bytes, PARSE FAILED: %s", meshName.c_str(), (unsigned)bytes.size(), m.error.c_str());
            RLog(b); return;
        }
        size_t withN = 0, withUV = 0;
        for (size_t i = 0; i < m.subs.size(); ++i) { withN += !m.subs[i].normals.empty(); withUV += !m.subs[i].uvs.empty(); }
        _snprintf_s(b, sizeof(b), _TRUNCATE,
            "mesh file '%s': %u bytes in %llu ms, %s, skeleton='%s', %u sub(s), %u verts (Kenshi lookup %llu), %u tris, %u weights, normals in %u/%u, uvs in %u/%u, v0=(%.2f,%.2f,%.2f)",
            meshName.c_str(), (unsigned)bytes.size(), ms, m.version.c_str(), m.skeleton.c_str(), (unsigned)m.subs.size(), m.TotalVerts(),
            kenshiVerts, m.TotalTris(), (unsigned)m.TotalWeights(), (unsigned)withN, (unsigned)m.subs.size(), (unsigned)withUV, (unsigned)m.subs.size(),
            m.subs[0].positions[0], m.subs[0].positions[1], m.subs[0].positions[2]);
        RLog(b);
    }

    void FitHull(Rig& r, AppearanceBase* ap, float worldPerModel)
    {
        char b[700];
        Ogre::OldBone* const* B = r.bones.body;
        // capsule segments in model space, same shapes as BuildBodyCapsules
        Ogre::Vector3 segA[CK_COUNT], segB[CK_COUNT];
        bool segOk[CK_COUNT];
        for (int i = 0; i < CK_COUNT; ++i) segOk[i] = false;
        struct Seg { static bool Set(Ogre::OldBone* x, Ogre::OldBone* y, Ogre::Vector3& a, Ogre::Vector3& bb)
            { if (!x || !y) return false; a = x->_getDerivedPosition(); bb = y->_getDerivedPosition(); return true; } };
        if (B[BB_SPINE1] && B[BB_SPINE2] && B[BB_NECK])
        {
            Ogre::Vector3 s2 = B[BB_SPINE2]->_getDerivedPosition();
            segA[CK_TORSO] = B[BB_SPINE1]->_getDerivedPosition();
            segB[CK_TORSO] = s2 + (B[BB_NECK]->_getDerivedPosition() - s2) * TORSO_TOP_T;
            segOk[CK_TORSO] = true;
        }
        segOk[CK_PELVIS] = Seg::Set(B[BB_LTHIGH], B[BB_RTHIGH], segA[CK_PELVIS], segB[CK_PELVIS]);
        segOk[CK_LTHIGH] = Seg::Set(B[BB_LTHIGH], B[BB_LCALF],  segA[CK_LTHIGH], segB[CK_LTHIGH]);
        segOk[CK_RTHIGH] = Seg::Set(B[BB_RTHIGH], B[BB_RCALF],  segA[CK_RTHIGH], segB[CK_RTHIGH]);
        segOk[CK_LCALF]  = Seg::Set(B[BB_LCALF],  B[BB_LFOOT],  segA[CK_LCALF],  segB[CK_LCALF]);
        segOk[CK_RCALF]  = Seg::Set(B[BB_RCALF],  B[BB_RFOOT],  segA[CK_RCALF],  segB[CK_RCALF]);
        segOk[CK_LUPPER] = Seg::Set(B[BB_LUPPER], B[BB_LFORE],  segA[CK_LUPPER], segB[CK_LUPPER]);
        segOk[CK_RUPPER] = Seg::Set(B[BB_RUPPER], B[BB_RFORE],  segA[CK_RUPPER], segB[CK_RUPPER]);
        segOk[CK_LFORE]  = Seg::Set(B[BB_LFORE],  B[BB_LHAND],  segA[CK_LFORE],  segB[CK_LFORE]);
        segOk[CK_RFORE]  = Seg::Set(B[BB_RFORE],  B[BB_RHAND],  segA[CK_RFORE],  segB[CK_RFORE]);

        // the lists' bones, looked up once
        Ogre::OldBone* kb[CK_COUNT][4];
        for (int k = 0; k < CK_COUNT; ++k)
            for (int j = 0; j < 4; ++j)
                kb[k][j] = CAP_KIND_BONES[k][j] ? FindBone(r.bones.skel, CAP_KIND_BONES[k][j]) : NULL;

        const float pct = g_settings.hullPercentile;
        float fitP[CK_COUNT], p50[CK_COUNT], p75[CK_COUNT], p90[CK_COUNT];
        int   cnt[CK_COUNT], dropped[CK_COUNT], meshes[CK_COUNT];
        for (int k = 0; k < CK_COUNT; ++k) { fitP[k] = p50[k] = p75[k] = p90[k] = -1; cnt[k] = dropped[k] = meshes[k] = 0; }
        std::vector<float> all;   // every kept distance, for the sanity check
        // hull test 4: where do Kenshi's FRONT/BACK lists sit relative to the segment (model space,
        // +Z = wearer's front)? FRONT = bone-local Z > 0 (F33), so this shows each bone's Z direction.
        Ogre::Vector3 sumSide[CK_COUNT][2];
        int nSide[CK_COUNT][2];
        for (int k = 0; k < CK_COUNT; ++k) for (int sd = 0; sd < 2; ++sd) { sumSide[k][sd] = Ogre::Vector3::ZERO; nSide[k][sd] = 0; }
        // pelvis depth fit: forward/backward depth of the armour from the hip line, measured only in a
        // band around hip height (waistband above and crotch below don't count as radius)
        float pelF = -1.0f, pelB = -1.0f;
        // limb halves (hull test 5): t < 0.5 = upper half, else lower
        float fitHalf[CK_COUNT][2]; int nHalf[CK_COUNT][2];
        for (int k = 0; k < CK_COUNT; ++k) { fitHalf[k][0] = fitHalf[k][1] = -1.0f; nHalf[k][0] = nHalf[k][1] = 0; }
        for (int k = 0; k < CK_COUNT; ++k) r.fitShift[k] = 0.0f;
        r.numDots = 0;
        r.dotsSkel = r.bones.skel;
        // the necklace: every worn vertex led by a chest / neck bone (the coat's surface in front of each bead), all meshes
        std::vector<Ogre::OldBone*> chB; std::vector<Ogre::Vector3> chL;
        r.nk.nPts = 0; r.nk.ptSkel = r.bones.skel;

        Ogre::Entity* body = ap->getBody();
        Ogre::SceneNode* cn = ap->getSceneNode();
        int nMesh = 0;
        std::string names;
        // layers: map worn entities to their slots (logged), then fit only meshes at or below BeadLayer
        Ogre::Entity* worn[32]; int nWorn = 0;
        if (cn)
        {
            Ogre::SceneNode::ObjectIterator wi = cn->getAttachedObjectIterator();
            int g = 0;
            while (wi.hasMoreElements() && g++ < 32 && nWorn < 32)
            {
                Ogre::MovableObject* mo = wi.getNext();
                if (IsLeafCopy(mo)) continue;
                if (mo->getMovableType() == "Entity" && mo != body) worn[nWorn++] = static_cast<Ogre::Entity*>(mo);
            }
        }
        SlotMatch sm[MAX_SLOT_MATCH];
        const int nSm = SafeMapSlots(ap, worn, nWorn, sm);
        r.armourMesh.clear();
        for (int i = 0; i < nSm; ++i) if (!strcmp(sm[i].slot, "armour")) { r.armourMesh = sm[i].e->getMesh()->getName(); break; }
        {
            std::string sl;
            for (int i = 0; i < nSm && sl.size() < 400; ++i)
            {
                char t[120];
                _snprintf_s(t, sizeof(t), _TRUNCATE, "%s%s=%s(L%d)", i ? ", " : "", sm[i].slot,
                            sm[i].e->getMesh()->getName().c_str(), LayerFromSlot(sm[i].slot));
                sl += t;
            }
            _snprintf_s(b, sizeof(b), _TRUNCATE, "hull fit slots: %d of %d worn mesh(es) matched%s [%s], fitting layer %d",
                        nSm < 0 ? 0 : nSm, nWorn, nSm < 0 ? " (slot map FAULT/mismatch: all treated as 'over')" : "",
                        sl.c_str(), g_settings.beadLayer);
            RLog(b);
        }
        {   // gear flags for the cape fit (the slot-weight read of the pack / armour slots came back empty in game:
            // 'pack=0 body=0.00' on Beep with backpack_small + Drifter_Coat, 2026-11-06 22:24)
            bool pk = false, ov = false;
            for (int i = 0; i < nSm; ++i)
            {
                const int L = LayerFromSlot(sm[i].slot);
                if (L == LAYER_OUTERMOST) pk = true;
                else if (L == LAYER_OVER) ov = true;
            }
            if (pk != r.gearPack || ov != r.gearOver)
            {
                char gb[160]; _snprintf_s(gb, sizeof(gb), _TRUNCATE, "gear fit: backpack %s, body armour %s (from the slot map)", pk ? "yes" : "no", ov ? "yes" : "no");
                RLog(gb);
            }
            r.gearPack = pk; r.gearOver = ov;
        }
        const int maxLayer = g_settings.beadLayer;
        if (cn && au)
        {
            Ogre::SceneNode::ObjectIterator it = cn->getAttachedObjectIterator();
            int guard = 0;
            while (it.hasMoreElements() && guard++ < 32)
            {
                Ogre::MovableObject* mo = it.getNext();
                if (IsLeafCopy(mo)) continue;
                if (mo->getMovableType() != "Entity") continue;
                Ogre::Entity* e = static_cast<Ogre::Entity*>(mo);
                if (e == body) continue;   // body is a morph mesh with no lookup (F30)
                int layer = LAYER_OVER; bool slotted = false;
                for (int i = 0; i < nSm; ++i) if (sm[i].e == e) { layer = LayerFromSlot(sm[i].slot); slotted = true; break; }
                const std::string meshName = e->getMesh()->getName();
                if (!slotted)
                {   // beards and hair are attached WITHOUT a slot: judge them by the mesh name, or they count as body armour
                    // (user clip 2026-11-05 08.14: Doctor Chung's beard10.mesh made the bare torso 0.36 units "thicker",
                    // so the necklace floated above his sternum)
                    char l[128]; int q = 0;
                    for (; meshName[q] && q < 127; ++q) l[q] = (char)tolower((unsigned char)meshName[q]);
                    l[q] = 0;
                    if (LayerFromSlot(meshName.c_str()) == LAYER_IGNORE || strstr(l, "moustache") || strstr(l, "mustache") || strstr(l, "brow"))
                    {
                        layer = LAYER_IGNORE;
                        _snprintf_s(b, sizeof(b), _TRUNCATE, "hull fit: %s has no slot and is head / hair by its name - left out of the body fit", meshName.c_str());
                        RLog(b);
                    }
                }
                if (layer == LAYER_IGNORE || layer > maxLayer) continue;   // hats, weapons...; or above this layer
                MeshDataLookup* md = au->getMeshData(meshName);
                if (!md) { au->analyseModel(meshName, e); md = au->getMeshData(meshName); }
                if (!md) continue;
                unsigned long long nv = md->vertCount;
                const Ogre::Vector3* verts = md->verts;
                if (nv == 0 || nv > 500000 || !verts) continue;
                MeshFileProbe(meshName, nv);   // auto-cloth spike: can LEAF read the whole mesh file?
                ++nMesh;
                if (names.size() < 260)
                {
                    char sub[24];
                    _snprintf_s(sub, sizeof(sub), _TRUNCATE, " (%u sub)", (unsigned)e->getNumSubEntities());
                    if (!names.empty()) names += ", ";
                    names += meshName; names += sub;   // F33: Kenshi indexes sub-entity 0 only
                }
                if (r.kind == BEADS_PRAYER)
                {
                    static const std::string s_chName[5] = { leaf::necklace::SKIN_BONES[0], leaf::necklace::SKIN_BONES[1],
                                                             leaf::necklace::SKIN_BONES[2], leaf::necklace::SKIN_BONES[3], "Bip01 Spine1" };
                    Ogre::OldBone* chBone[5] = { r.bones.neckSkin[0], r.bones.neckSkin[1], r.bones.neckSkin[2], r.bones.neckSkin[3], kb[CK_TORSO][0] };
                    for (int j = 0; j < 5; ++j)
                    {
                        if (!chBone[j]) continue;
                        for (int side = 0; side < 2; ++side)
                        {
                            const lektor<int>& lst = au->getBonesVertices(meshName, s_chName[j], side ? MeshDataLookup::BACK : MeshDataLookup::FRONT);
                            if (!lst.valid() || lst.count > 200000) continue;
                            for (unsigned int i = 0; i < lst.count && chL.size() < 60000; ++i)
                            {
                                const int vi = lst[i];
                                if (vi < 0 || (unsigned long long)vi >= nv) continue;
                                chB.push_back(chBone[j]); chL.push_back(verts[vi]);
                            }
                        }
                    }
                }
                for (int k = 0; k < CK_COUNT; ++k)
                {
                    if (!segOk[k]) continue;
                    std::vector<float> d;
                    std::vector<int> keepBone, keepVi;   // for the dot sample
                    std::vector<float> dF, dB;             // pelvis: front / back depth
                    std::vector<float> dH[2];              // limbs: upper / lower half
                    for (int j = 0; j < 4 && CAP_KIND_BONES[k][j]; ++j)
                    {
                        Ogre::OldBone* bone = kb[k][j];
                        if (!bone) continue;
                        const std::string boneName(CAP_KIND_BONES[k][j]);
                        for (int side = 0; side < 2; ++side)
                        {
                            const lektor<int>& lst = au->getBonesVertices(meshName, boneName,
                                                         side ? MeshDataLookup::BACK : MeshDataLookup::FRONT);
                            if (!lst.valid() || lst.count > 200000) continue;
                            for (unsigned int i = 0; i < lst.count; ++i)
                            {
                                int vi = lst[i];
                                if (vi < 0 || (unsigned long long)vi >= nv) continue;
                                float t;
                                const Ogre::Vector3 pl = PlaceBoneLocal(bone, verts[vi]);
                                float dist = DistToSegment(pl, segA[k], segB[k], t);
                                if (t < FIT_T_MIN || t > FIT_T_MAX) { ++dropped[k]; continue; }
                                const float tc = t < 0 ? 0.0f : (t > 1 ? 1.0f : t);
                                const Ogre::Vector3 rel = pl - (segA[k] + (segB[k] - segA[k]) * tc);
                                sumSide[k][side] += rel; ++nSide[k][side];
                                if (k >= CK_LTHIGH && k <= CK_RFORE) dH[t < 0.5f ? 0 : 1].push_back(dist);
                                if (k == CK_PELVIS && fabsf(rel.y) <= PELVIS_DEPTH_BAND * r.raceScale)
                                {
                                    if (rel.z > 0) dF.push_back(rel.z); else dB.push_back(-rel.z);
                                }
                                d.push_back(dist);
                                keepBone.push_back(j); keepVi.push_back(vi);
                            }
                        }
                    }
                    if (d.size() < 20) continue;   // too few to mean anything for this mesh
                    ++meshes[k];
                    cnt[k] += (int)d.size();
                    all.insert(all.end(), d.begin(), d.end());
                    // dots: an even sample of this mesh's kept vertices (positions stay bone-local)
                    const size_t stride = d.size() / HULL_DOTS_PER_KIND + 1;
                    for (size_t i = 0; i < keepVi.size() && r.numDots < MAX_HULL_DOTS; i += stride)
                    {
                        r.dotBone[r.numDots] = kb[k][keepBone[i]];
                        r.dotLocal[r.numDots] = verts[keepVi[i]];
                        ++r.numDots;
                    }
                    float fp = Percentile(d, pct), q50 = Percentile(d, 0.5f), q75 = Percentile(d, 0.75f), q90 = Percentile(d, 0.9f);
                    if (fp > fitP[k]) { fitP[k] = fp; p50[k] = q50; p75[k] = q75; p90[k] = q90; }   // outer layer wins
                    for (int h = 0; h < 2; ++h)
                        if (dH[h].size() >= 10)
                        {
                            const float hp = Percentile(dH[h], pct);
                            if (hp > fitHalf[k][h]) fitHalf[k][h] = hp;
                            nHalf[k][h] += (int)dH[h].size();
                        }
                    if (k == CK_PELVIS && dF.size() >= 10 && dB.size() >= 10)
                    {
                        const float pf = Percentile(dF, pct), pb = Percentile(dB, pct);
                        if (pf > pelF) pelF = pf;
                        if (pb > pelB) pelB = pb;
                    }
                }
            }
        }

        if (r.kind == BEADS_PRAYER)
        {   // an even sample of the chest's worn vertices: the coat surface each bead is lifted over
            const size_t stride = chL.size() / Rig::NeckProbe::MAX_PTS + 1;
            for (size_t i = 0; i < chL.size() && r.nk.nPts < Rig::NeckProbe::MAX_PTS; i += stride)
            { r.nk.ptBone[r.nk.nPts] = chB[i]; r.nk.ptLocal[r.nk.nPts] = chL[i]; ++r.nk.nPts; }
            r.nk.surfInit = false;
            _snprintf_s(b, sizeof(b), _TRUNCATE, "Prayer Beads: %d coat point(s) in front of the chest (of %u worn chest / neck vertices) - each bead lifted over the coat in front of it (PrayerGap %.2f)",
                        r.nk.nPts, (unsigned)chL.size(), g_settings.prayerGap);
            RLog(b);
        }
        // a real fit has its median within a few units of the bones
        const float allMed = Percentile(all, 0.5f);
        const bool sane = nMesh > 0 && allMed >= 0 && allMed < 5.0f;
        if (nMesh == 0)
            _snprintf_s(b, sizeof(b), _TRUNCATE, "hull fit: no armour worn - fallback shapes (race %.2f, HullFit=%d)",
                        r.raceScale, (int)g_settings.hullFit);
        else
            _snprintf_s(b, sizeof(b), _TRUNCATE,
                "hull fit: %d armour mesh(es) [%s], median %.2f%s, percentile %d, %d dot(s) (race %.2f, HullFit=%d)",
                nMesh, names.c_str(), allMed, sane ? "" : " SUSPICIOUS: fit ignored", (int)(pct * 100.0f + 0.5f),
                r.numDots, r.raceScale, (int)g_settings.hullFit);
        RLog(b);

        // FRONT/BACK centroids (only when something was fitted)
        if (nMesh > 0)
            for (int k = 0; k < CK_COUNT; ++k)
            {
                if (k == CK_PACK || nSide[k][0] + nSide[k][1] == 0) continue;
                Ogre::Vector3 cf = nSide[k][0] ? sumSide[k][0] / (float)nSide[k][0] : Ogre::Vector3::ZERO;
                Ogre::Vector3 cb = nSide[k][1] ? sumSide[k][1] / (float)nSide[k][1] : Ogre::Vector3::ZERO;
                _snprintf_s(b, sizeof(b), _TRUNCATE,
                    "hull fit %-6s sides (model space from the segment, +Z front, +Y up): FRONT n=%d at (%.2f,%.2f,%.2f) | BACK n=%d at (%.2f,%.2f,%.2f)",
                    CAP_KIND_NAMES[k], nSide[k][0], cf.x, cf.y, cf.z, nSide[k][1], cb.x, cb.y, cb.z);
                RLog(b);
            }
        // pelvis: radius = mean of front and back depth, capsule moved forward by half their difference
        if (sane && pelF > 0 && pelB > 0)
        {
            const float rad = 0.5f * (pelF + pelB), shift = 0.5f * (pelF - pelB);
            _snprintf_s(b, sizeof(b), _TRUNCATE,
                "hull fit pelvis depth (band +-%.2f): front=%.2f back=%.2f -> radius %.2f, shifted %+.2f forward (radial fit was %.2f)",
                PELVIS_DEPTH_BAND * r.raceScale, pelF, pelB, rad, shift, fitP[CK_PELVIS]);
            RLog(b);
            fitP[CK_PELVIS] = rad;
            r.fitShift[CK_PELVIS] = shift * worldPerModel;
        }

        for (int k = 0; k < CK_COUNT; ++k) { r.fitR[k] = -1.0f; r.fitRHalf[k][0] = r.fitRHalf[k][1] = -1.0f; }
        for (int k = CK_LTHIGH; k <= CK_RFORE; ++k)
        {
            if (fitHalf[k][0] < 0 && fitHalf[k][1] < 0) continue;
            for (int h = 0; h < 2; ++h) if (sane && fitHalf[k][h] > 0) r.fitRHalf[k][h] = fitHalf[k][h] * worldPerModel;
            // a half the garment doesn't reach (no verts, e.g. the shin below a coat hem or a forearm below a
            // short sleeve) is bare: a tiny radius makes Add::Cap use the bare-body size, instead of falling
            // back to the whole-limb fit (test 5 put the hem's radius on the ankles)
            for (int h = 0; h < 2; ++h)
                if (sane && nHalf[k][h] == 0 && fitHalf[k][1 - h] > 0) r.fitRHalf[k][h] = 0.001f * worldPerModel;
            _snprintf_s(b, sizeof(b), _TRUNCATE, "hull fit %-6s halves: upper=%.2f (%d verts) lower=%.2f (%d verts) | whole=%.2f",
                        CAP_KIND_NAMES[k], fitHalf[k][0], nHalf[k][0], fitHalf[k][1], nHalf[k][1], fitP[k]);
            RLog(b);
        }
        for (int k = 0; k < CK_COUNT; ++k)
        {
            if (k == CK_PACK) continue;
            float fb = -1, base = -1;
            for (int i = 0; i < r.numCaps; ++i) if (r.capKind[i] == k) { fb = r.capFallback[i]; base = r.capBase[i]; }
            if (sane && fitP[k] > 0) r.fitR[k] = fitP[k] * worldPerModel;
            if (nMesh == 0) continue;
            const float u = worldPerModel > 0 ? 1.0f / worldPerModel : 1.0f;   // log in model units
            if (cnt[k] > 0)
                _snprintf_s(b, sizeof(b), _TRUNCATE,
                    "hull fit %-6s: %d vert(s) in %d mesh(es), %d off-span dropped | r50=%.2f r75=%.2f r90=%.2f -> fit=%.2f | fallback=%.2f bare=%.2f%s",
                    CAP_KIND_NAMES[k], cnt[k], meshes[k], dropped[k], p50[k], p75[k], p90[k], fitP[k], fb * u, base * u,
                    (base > 0 && fitP[k] * worldPerModel > 3.0f * base) ? " (clamped to 3x bare)" : "");
            else
                _snprintf_s(b, sizeof(b), _TRUNCATE, "hull fit %-6s: no armour verts (%d off-span dropped) | fallback=%.2f bare=%.2f",
                            CAP_KIND_NAMES[k], dropped[k], fb * u, base * u);
            RLog(b);
        }
        r.fitValid = sane;
    }

    // How far the worn torso garments stand out from the bare body, in model units: the hull fit's torso radius minus the
    // bare-body torso radius (both from FitHull / Add::Cap). < 0 = not measured (HullFit off, no armour verts, insane fit).
    float CoatExcess(const Rig& r, float worldPerModel)
    {
        if (!r.fitValid || !(r.fitR[CK_TORSO] > 0.0f) || !(worldPerModel > 0.0f)) return -1.0f;
        float base = -1.0f;
        for (int i = 0; i < r.numCaps; ++i) if (r.capKind[i] == CK_TORSO) { base = r.capBase[i]; break; }
        if (!(base > 0.0f)) return -1.0f;
        const float e = (r.fitR[CK_TORSO] - base) / worldPerModel;
        return (e > 0.0f && e < 4.0f) ? e : (e >= 4.0f ? 4.0f : 0.0f);
    }

    int SafeFitHull(Rig& r, AppearanceBase* ap, float worldPerModel)
    {
        __try { FitHull(r, ap, worldPerModel); return 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { r.fitValid = false; r.numDots = 0; r.nk.nPts = 0; return -1; }
    }

    // Which armour meshes are attached right now (count + names hashed); changes when gear changes
    // even if the items weigh the same. Returns 0 on a fault.
    static unsigned int AttachedSigImpl(AppearanceBase* ap)
    {
        Ogre::SceneNode* cn = ap->getSceneNode();
        if (!cn) return 0;
        unsigned int h = 2166136261u;
        Ogre::SceneNode::ObjectIterator it = cn->getAttachedObjectIterator();
        int guard = 0;
        while (it.hasMoreElements() && guard++ < 32)
        {
            Ogre::MovableObject* mo = it.getNext();
            if (IsLeafCopy(mo)) continue;
            unsigned long long p = (unsigned long long)mo;
            h = (h ^ (unsigned int)(p ^ (p >> 32))) * 16777619u;
        }
        // the full hash (PARA 2026-12-10: "% 1000" left 1 outfit change in 1,000 unnoticed, so the outfit was not read again);
        // never 0 (no node) or 0xFFFFFFFF ("read again")
        if (h == 0u || h == 0xFFFFFFFFu) h = 1u;
        return h;
    }
    unsigned int AttachedSig(AppearanceBase* ap)
    {
        __try { return AttachedSigImpl(ap); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    }

    // Keep an anchor (hang point) outside a capsule, plus a small skin margin.
    // (PushOutOfCapsule: beads::PushOut in BeadStep.h, 2026-11-17)

    // A pelvis is "at the hips" if it is roughly above the character node: within 0.3 m sideways
    // and 0.6-1.6 m up (model units ~ 10 cm).
    bool PelvisLooksRight(const Ogre::Vector3& pelvis, const ModelToWorld& m2w, float worldPerModel)
    {
        Ogre::Vector3 d = pelvis - m2w.p;
        float horiz = sqrtf(d.x * d.x + d.z * d.z);
        return horiz < 3.0f * worldPerModel && d.y > 6.0f * worldPerModel && d.y < 16.0f * worldPerModel;
    }

    // ------------------------------------------------------------ auto-cloth step 4 test: hide a worn item
    // HideTest=1 (MCM): on each bead wearer, hide the item in the 'armour' slot (else the biggest worn
    // mesh) with MovableObject::setVisible(false) for 10 s, then restore it. Every frame: is it still
    // attached (gear changes mid-test must not leave a dangling pointer), did Kenshi make it visible
    // again (logged with the time; then re-hidden)? Meanwhile the user checks stats, portrait, inventory.
    // Visibility through OgreMain's EXPORTED MovableObject::setVisible/getVisible. The header versions
    // are inline and write a member at KenshiLib's header offset (F6 risk): using them on Kenshi's own
    // entities (600 writes per test) is the prime suspect for the Options-menu crash after hide tests.
    typedef void (__fastcall *SetVisibleFn)(Ogre::MovableObject*, bool);
    typedef bool (__fastcall *GetVisibleFn)(const Ogre::MovableObject*);
    static SetVisibleFn s_setVisible = NULL;
    static GetVisibleFn s_getVisible = NULL;
    typedef bool (__fastcall *CacheBonesFn)(Ogre::Entity*);
    static CacheBonesFn s_cacheBones = NULL;
    static bool ResolveCacheBones()
    {
        if (s_cacheBones) return true;
        HMODULE ogre = GetModuleHandleA("OgreMain_x64.dll");
        if (ogre) s_cacheBones = (CacheBonesFn)GetProcAddress(ogre, "?cacheBoneMatrices@Entity@Ogre@@IEAA_NXZ");
        return s_cacheBones != NULL;
    }
    typedef void (__fastcall *SkipAnimFn)(Ogre::Entity*, bool);
    static SkipAnimFn s_setSkipAnim = NULL;
    static bool ResolveSkipAnim()
    {
        if (s_setSkipAnim) return true;
        HMODULE ogre = GetModuleHandleA("OgreMain_x64.dll");
        if (ogre) s_setSkipAnim = (SkipAnimFn)GetProcAddress(ogre, "?setSkipAnimationStateUpdate@Entity@Ogre@@QEAAX_N@Z");
        return s_setSkipAnim != NULL;
    }
    static bool ResolveVisibility()
    {
        if (s_setVisible && s_getVisible) return true;
        HMODULE ogre = GetModuleHandleA("OgreMain_x64.dll");
        if (!ogre) return false;
        s_setVisible = (SetVisibleFn)GetProcAddress(ogre, "?setVisible@MovableObject@Ogre@@QEAAX_N@Z");
        s_getVisible = (GetVisibleFn)GetProcAddress(ogre, "?getVisible@MovableObject@Ogre@@QEBA_NXZ");
        return s_setVisible && s_getVisible;
    }

    static bool EntityStillWorn(AppearanceBase* ap, Ogre::Entity* e)
    {
        Ogre::SceneNode* cn = ap->getSceneNode();
        if (!cn || !e) return false;
        Ogre::SceneNode::ObjectIterator it = cn->getAttachedObjectIterator();
        int g = 0;
        while (it.hasMoreElements() && g++ < 32) if (it.getNext() == e) return true;
        return false;
    }

    static Ogre::Entity* PickHideTarget(AppearanceBase* ap, std::string& why)
    {
        Ogre::SceneNode* cn = ap->getSceneNode();
        if (!cn) return NULL;
        Ogre::Entity* body = ap->getBody();
        Ogre::Entity* worn[32]; int nWorn = 0;
        Ogre::SceneNode::ObjectIterator it = cn->getAttachedObjectIterator();
        int g = 0;
        while (it.hasMoreElements() && g++ < 32 && nWorn < 32)
        {
            Ogre::MovableObject* mo = it.getNext();
            if (IsLeafCopy(mo)) continue;
            if (mo->getMovableType() == "Entity" && mo != body) worn[nWorn++] = static_cast<Ogre::Entity*>(mo);
        }
        SlotMatch sm[MAX_SLOT_MATCH];
        int nSm = SafeMapSlots(ap, worn, nWorn, sm);
        for (int i = 0; i < nSm; ++i)
            if (LayerFromSlot(sm[i].slot) == LAYER_OVER) { why = std::string("slot '") + sm[i].slot + "'"; return sm[i].e; }
        // no armour slot found: the worn mesh with the most vertices
        Ogre::Entity* best = NULL; unsigned long long bestN = 0;
        for (int i = 0; i < nWorn; ++i)
        {
            MeshDataLookup* md = au ? au->getMeshData(worn[i]->getMesh()->getName()) : NULL;
            unsigned long long n = md ? md->vertCount : 0;
            if (!best || n > bestN) { best = worn[i]; bestN = n; }
        }
        why = "largest worn mesh";
        return best;
    }

    static void HideTestStepImpl(Rig& r, AppearanceBase* ap)
    {
        char b[400];
        const unsigned long long now = GetTickCount64();
        if (!r.hideEnt)
        {
            if (!g_settings.hideTest || r.hideGen == g_settings.generation) return;
            if (!ResolveVisibility()) { r.hideGen = g_settings.generation; RErr("hide test: OgreMain's setVisible/getVisible exports not found - test skipped"); return; }
            r.hideGen = g_settings.generation;
            std::string why;
            Ogre::Entity* e = PickHideTarget(ap, why);
            if (!e) { RLog("hide test: no worn item to hide"); return; }
            r.hideEnt = e; r.hideStart = now; r.hideLastLog = now; r.hideReshows = 0; r.hideFirstReshowMs = 0;
            s_setVisible(e, false);
            _snprintf_s(b, sizeof(b), _TRUNCATE, "hide test: HIDING '%s' (%s) for 10 s - check stats, portrait and inventory now",
                        e->getMesh()->getName().c_str(), why.c_str());
            RLog(b);
            return;
        }
        Ogre::Entity* e = r.hideEnt;
        if (!EntityStillWorn(ap, e))
        {
            _snprintf_s(b, sizeof(b), _TRUNCATE, "hide test: the item was taken off or replaced after %llu ms - test ended (%d re-show(s))",
                        now - r.hideStart, r.hideReshows);
            RLog(b);
            r.hideEnt = NULL;
            return;
        }
        if (now - r.hideStart >= 10000)
        {
            s_setVisible(e, true);
            _snprintf_s(b, sizeof(b), _TRUNCATE,
                "hide test: RESTORED '%s' after 10 s. Kenshi re-showed it %d time(s)%s; visible now=%d",
                e->getMesh()->getName().c_str(), r.hideReshows,
                r.hideReshows ? "" : " (it stayed hidden on its own)", (int)s_getVisible(e));
            RLog(b);
            if (r.hideReshows)
            {
                _snprintf_s(b, sizeof(b), _TRUNCATE, "hide test: first re-show after %llu ms", r.hideFirstReshowMs);
                RLog(b);
            }
            r.hideEnt = NULL;
            return;
        }
        if (s_getVisible(e))
        {
            if (r.hideReshows == 0) r.hideFirstReshowMs = now - r.hideStart;
            if (r.hideReshows < 5)
            {
                _snprintf_s(b, sizeof(b), _TRUNCATE, "hide test: Kenshi made the item visible again after %llu ms (re-hiding)", now - r.hideStart);
                RLog(b);
            }
            ++r.hideReshows;
            s_setVisible(e, false);
        }
        if (now - r.hideLastLog >= 2000)
        {
            r.hideLastLog = now;
            _snprintf_s(b, sizeof(b), _TRUNCATE, "hide test: %llu ms hidden, re-shows so far %d", now - r.hideStart, r.hideReshows);
            RLog(b);
        }
    }

    static void SafeHideTestStep(Rig& r, AppearanceBase* ap)
    {
        __try { HideTestStepImpl(r, ap); }
        __except (EXCEPTION_EXECUTE_HANDLER) { r.hideEnt = NULL; RErr("hide test: fault (test stopped)"); }
    }

    struct CapeFrame
    {
        AppearanceBase* ap; const ModelToWorld* m2w; int src; float wpm, dt;
        float gameDt;   // the unscaled game seconds of this frame (dt is the cloth's, x ClothScale): the spread measures speed over it (2026-11-29)
        Ogre::Vector3 spP, spS; Ogre::Quaternion spQi; leaf::V3 wind; float groundY; bool ground, useCaps;
    };
    static int SafeUpdateCape(Rig& r, const CapeFrame& f);   // after the skinning helpers
    struct Cape; static void CapeLeafJson(Cape& c);           // leaf.json feel + spread on a rigged cape's grids (after the leaf.json loader)

    // ---- wind (user decision 2026-11-04: Kenshi's real direction + our own gentle gusts; src/WindModel.h, tests/test_wind.cpp)
    // Kenshi's direction: WeatherSystem -> active region weather -> weather instance -> getWindDirection, a unit ground
    // vector (confirmed by the wind probe in game, 2026-11-03: len 1.000, y 0). Read at most twice a second, eased in over
    // 2 s; one shared state for every wearer (the camera region's wind, F86). Falls back to the old sweep, logged.
    static leaf::WindState s_wind;
    // Scene -> absolute world offset (Kenshi's floating origin, F1), measured once per frame from any loaded character:
    // GameWorld::getWindSpeed(pos) wants the ABSOLUTE position (F104, disproves F86); LEAF's positions are scene positions.
    static Ogre::Vector3 s_sceneToAbs(0, 0, 0);
    static bool s_haveSceneToAbs = false;
    static int s_windAtLogs = 0;
    // Kenshi's wind is in game units/s (weather 'Desert-dust-swirls' 59.62 = 5.96 m/s at 10 units/m); every LEAF wind push
    // (beads, capes, vertex cloth, auto-rig) and the LEAF Sandbox it was tuned in take METRES/s (sandbox "Wind speed",
    // 0-20 m/s, x10 inside). Passing units/s made the push 10x too strong: user clip 2026-11-05 07.17, beads 75-90 deg out
    // from the hip, the cape flat as a flag (F105). So this returns m/s.
    static const float GAME_UNITS_PER_METRE = 10.0f;
    // Storm wind (StormBoost.h, user 2026-11-08): the factor every wind reading below is multiplied by; 1 = calm / off.
    static float s_stormFactor = 1.0f, s_stormTarget = 1.0f, s_stormStrength = 0.0f;
    static char  s_stormWeather[64] = "";
    static bool  s_stormDead = false, s_stormWasOn = false;
    static int   s_stormLogs = 0;
    static unsigned long long s_stormReadT = 0, s_stormLogT = 0;
    static long  s_stormFrames = 0;
    static float WindSpeedAt(GameWorld* w, const Ogre::Vector3& scenePos)
    {
        if (!w) return 0.0f;
        if (!s_haveSceneToAbs) return w->getWindSpeed(scenePos) / GAME_UNITS_PER_METRE * s_stormFactor;   // until the offset is known
        const float v = w->getWindSpeed(scenePos + s_sceneToAbs) / GAME_UNITS_PER_METRE * s_stormFactor;
        if (s_windAtLogs < 4)
        {   // falsifier: the scene-position reading (what LEAF used before) against the absolute one
            ++s_windAtLogs;
            char b[220]; _snprintf_s(b, sizeof(b), _TRUNCATE, "wind: read at the absolute position %.2f m/s (the scene position gave %.2f units/s); scene->world offset (%.0f, %.0f, %.0f)",
                                     v, w->getWindSpeed(scenePos), s_sceneToAbs.x, s_sceneToAbs.y, s_sceneToAbs.z);
            RLog(b);
        }
        return v;
    }
    // LEAF 1.0 items 1 + 5 (agent safety-wind's hook, wired 2026-11-04)
    static leaf::SharedWind s_shared;                 // one wind value per step for every wearer (F86)
    static leaf::MotionLimits s_motionLimits;
    static leaf::lod::Policy s_lod;
    static leaf::attach::Params s_attachParams;
    static unsigned long long s_leafStartMs = 0;
    static unsigned int s_lodFrame = 0;
    static long s_freezeSnaps = 0;   // 2026-11-09: rigs frozen before their first step, hung at rest from the hip first
    static long s_noStepSnaps = 0;   // 2026-11-17: rigs with no step before their first step (paused / LOD skip), hung at rest first
    static long s_resetRepins = 0;   // resets that re-pinned the frozen-frame offset (logged with the LOD line)
    // floating necklace (2026-11-07, Flashbox's beads next to the camera after a load): new bead nodes sit at their space's
    // origin, which the floating origin puts near the camera, until the first placement; and a far wearer's hide ran once,
    // so anything that showed the entities again (Kenshi re-shows, F40) left them there. Both counted for the LOD line.
    static long s_unplacedHides = 0;   // entities found visible on a rig not yet placed, hidden again
    static long s_farReHides = 0;      // entities found visible on a far (LOD none) rig already hidden, hidden again
    // ClothSpeedCap (2026-11-08, the user's Bughouse test: 15 ponchos ~8 ms at 1x, ~44 ms at 5x): the cape cloth's share of
    // this frame's game time (1 = all of it); below 1 the cloth runs a little slower than the game. Counted for the LOD line.
    static float s_clothScale = 1.0f;
    static long s_clothCappedFrames = 0;
    // Hides every visible bead / medallion / cape entity of the rig; returns how many were visible.
    static int HideRigEntities(Rig& r)
    {
        if (!ResolveVisibility()) return 0;
        int n = 0;
        for (size_t i = 0; i < r.ents.size(); ++i) if (r.ents[i] && s_getVisible(r.ents[i])) { s_setVisible(r.ents[i], false); ++n; }
        if (r.cape.ent && s_getVisible(r.cape.ent)) { s_setVisible(r.cape.ent, false); ++n; }
        return n;
    }
    // Which of a rig's entities are visible now (bit i = bead/medallion entity i, bit 31 = the cape), before hiding them.
    static unsigned VisibleMask(Rig& r)
    {
        if (!ResolveVisibility()) return 0;
        unsigned m = 0;
        for (size_t i = 0; i < r.ents.size() && i < 31; ++i) if (r.ents[i] && s_getVisible(r.ents[i])) m |= 1u << i;
        if (r.cape.ent && s_getVisible(r.cape.ent)) m |= 0x80000000u;
        return m;
    }
    // Something showed a hidden rig's entities again (2026-11-08 run: about once per frame): name the wearer, the entities
    // and the state, so the next log says who does it (the floating necklace's likely root).
    static void LogReshow(Rig& r, const char* where, unsigned mask)
    {
        if (!mask || r.reshowLogs >= 6) return;
        ++r.reshowLogs;
        char nm[64]; if (!ReadKenshiStringMember(r.ch, OFF_RootObjectBase_displayName, nm, sizeof(nm))) strcpy_s(nm, "?");
        char b[220]; _snprintf_s(b, sizeof(b), _TRUNCATE, "hidden beads shown again (%s) on '%s': entity mask 0x%08X%s, LOD tier %d, kind %d, %u entities",
                                 where, nm, mask, (mask & 0x80000000u) ? " (incl. the cape)" : "", r.lodTier, r.kind, (unsigned)r.ents.size());
        RLog(b);
    }
    static long s_ruleFired[leaf::attach::R_COUNT];   // session totals, logged every 60 s
    // Inertia=1 (Inertia.h, idea: Bollo's inertialization, GDC 2018): session totals of faded snaps, logged every 60 s
    static long s_blendStarted = 0, s_blendBig = 0, s_blendStorm = 0, s_blendBad = 0;
    // points in the wearer's frame (model units); what: "beads" / "cape"; cause: why it snapped. Logs the first 3 per wearer.
    static bool BlendApply(void* ch, leaf::blend::Inertia& b, leaf::V3* rel, int n, bool snapped, float dt, int& logs, const char* what, const char* cause)
    {
        if (!g_settings.inertia) { b.Forget(); return false; }
        const long s0 = b.started, b0 = b.skippedBig, t0 = b.skippedStorm, d0 = b.skippedBad;
        const bool began = b.Apply(rel, n, snapped, dt, g_settings.inertiaTime, 1.0f * UNITS_PER_METRE_MODEL);
        s_blendStarted += b.started - s0; s_blendBig += b.skippedBig - b0; s_blendStorm += b.skippedStorm - t0; s_blendBad += b.skippedBad - d0;
        const bool odd = b.skippedBig != b0 || b.skippedStorm != t0;
        if ((began || odd) && logs < 3)
        {
            ++logs;
            char nm[64]; if (!ch || !ReadKenshiStringMember(ch, OFF_RootObjectBase_displayName, nm, sizeof(nm))) strcpy_s(nm, "?");
            float big = 0.0f;
            if (began) for (int i = 0; i < n; ++i) { const float l = leaf::Len(b.off[i]); if (l > big) big = l; }
            char m[260]; _snprintf_s(m, sizeof(m), _TRUNCATE, "inertia '%s': %s snapped (%s) -> %s%s (largest jump %.2f model units, fade %.2f s)",
                nm, what, cause, began ? "faded" : "drawn as is: ", began ? "" : (b.skippedStorm != t0 ? "reset storm (> 3 a second)" : "jump over 1 m (a real change)"),
                big, g_settings.inertiaTime);
            RLog(m);
        }
        return began;
    }
    static float LeafNow()
    {
        if (s_leafStartMs == 0) s_leafStartMs = GetTickCount64();
        return (float)((GetTickCount64() - s_leafStartMs) / 1000.0);
    }
    static bool SafeAbsPos(Character* ch, Ogre::Vector3* out);   // further down
    // dead / down / ragdoll / bed-prison-machine, each read under SEH (a fault = false for that flag, counted)
    static long s_stateReadFaults = 0;
    static void SafeCharStates(Character* ch, bool& dead, bool& down, bool& ragdoll, bool& inBed)
    {
        dead = down = ragdoll = inBed = false;
        __try { dead = ch->isDead(); } __except (EXCEPTION_EXECUTE_HANDLER) { ++s_stateReadFaults; }
        __try { down = ch->isDown(); } __except (EXCEPTION_EXECUTE_HANDLER) { ++s_stateReadFaults; }
        __try { ragdoll = ch->isRagdoll(); } __except (EXCEPTION_EXECUTE_HANDLER) { ++s_stateReadFaults; }
        __try { inBed = ch->inSomething != IN_NOTHING; } __except (EXCEPTION_EXECUTE_HANDLER) { ++s_stateReadFaults; }
    }
    // indoors: Character::isIndoors() (KenshiLib-resolved, non-virtual) returns the handle of the building the character
    // is in; an empty handle has type NULL_ITEM (0xB). Kenshi's own CharMovement::isIndoors is exactly this test, and a
    // carried character answers with its carrier's building (read in the 1.0.65 exe, 2026-11-06). A fault = outdoors.
    static bool SafeIndoors(Character* ch)
    {
        __try { const hand& h = ch->_NV_isIndoors(); return h.type != NULL_ITEM; }
        __except (EXCEPTION_EXECUTE_HANDLER) { ++s_stateReadFaults; return false; }
    }
    static float s_windReadClock = -1.0f, s_windStepClock = -1.0f, s_windTX = 1.0f, s_windTZ = 0.0f;
    static bool  s_windHaveTarget = false, s_windDead = false;
    static int   s_windLogN = 0;
    static unsigned long long s_windLogT = 0;
    static bool ReadGameWindDirInner(float& x, float& z)
    {
        WeatherSystem* ws = WeatherSystem::getInstance();
        WeatherRegion* reg = ws ? ws->ActiveRegionWeather : NULL;
        WeatherInstance* wi = reg ? reg->getWeatherInstance() : NULL;
        if (!wi) return false;
        const Ogre::Vector3 d = wi->getWindDirection();
        x = d.x; z = d.z;
        return true;
    }
    // the weather's name and strength for the storm wind (copied out: the name lives in Kenshi's own string)
    static bool ReadStormWeatherInner(char* name, int n, float& strength)
    {
        WeatherSystem* ws = WeatherSystem::getInstance();
        WeatherRegion* reg = ws ? ws->ActiveRegionWeather : NULL;
        WeatherInstance* wi = reg ? reg->getWeatherInstance() : NULL;
        if (!wi) return false;
        Weather* w = wi->getWeather();
        strcpy_s(name, n, w ? w->getName().c_str() : "");
        strength = wi->getWeatherStrength();
        return true;
    }
    static int ReadStormWeather(char* name, int n, float& strength)   // 1 read, 0 no weather yet, -1 fault
    {
        __try { return ReadStormWeatherInner(name, n, strength) ? 1 : 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }
    // once a frame: read the weather twice a second, aim the storm factor at it and fade toward it (4 s); logs when a
    // storm boost starts or ends (first 30) and every 60 s while it is on - the rule shows it fires
    static void StormTick(float realDt)
    {
        const unsigned long long now = GetTickCount64();
        if (!s_stormDead && now - s_stormReadT >= 500)
        {
            s_stormReadT = now;
            char nm[64] = ""; float st = 0.0f;
            const int rr = ReadStormWeather(nm, sizeof(nm), st);
            if (rr < 0) { s_stormDead = true; s_stormTarget = 1.0f; RErr("storm wind: reading Kenshi's weather FAULTED - storm wind off for this session"); }
            else if (rr > 0) { strcpy_s(s_stormWeather, nm); s_stormStrength = st; }
            s_stormTarget = s_stormDead ? 1.0f : leaf::storm::Target(g_settings.stormBoost, s_stormWeather, s_stormStrength, g_settings.stormBoostPct / 100.0f);
        }
        s_stormFactor = leaf::storm::Approach(s_stormFactor, s_stormTarget, realDt, 4.0f);
        const bool on = s_stormTarget > 1.001f;
        if (s_stormFactor > 1.001f) ++s_stormFrames;
        if (on != s_stormWasOn)
        {
            s_stormWasOn = on;
            if (s_stormLogs++ < 30)
            {
                char b[260]; _snprintf_s(b, sizeof(b), _TRUNCATE, on ? "storm wind ON: weather '%s' at strength %.2f -> the wind grows to x%.2f over a few seconds (StormBoostPct %d)"
                                                                       : "storm wind off: weather '%s' (strength %.2f) -> back to the game's own wind (was aiming at x%.2f; StormBoostPct %d)",
                                         s_stormWeather, s_stormStrength, on ? s_stormTarget : s_stormFactor, g_settings.stormBoostPct);
                RLog(b);
            }
        }
        if (on && now - s_stormLogT > 60000)
        {
            s_stormLogT = now;
            char b[220]; _snprintf_s(b, sizeof(b), _TRUNCATE, "storm wind: x%.2f now (aiming at x%.2f), weather '%s' strength %.2f, %ld boosted frames this session",
                                     s_stormFactor, s_stormTarget, s_stormWeather, s_stormStrength, s_stormFrames);
            RLog(b);
        }
    }
    static int ReadGameWindDir(float& x, float& z)   // 1 read, 0 no weather yet, -1 fault
    {
        __try { return ReadGameWindDirInner(x, z) ? 1 : 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }
    // the push direction for this frame (world space, unit, on the ground); false = use the old invented sweep
    static bool WindDirection(float dt, float& x, float& z)
    {
        if (!g_settings.windSource || s_windDead) return false;
        if (s_windStepClock != s_clock)   // once per simulation step, shared by every wearer
        {
            s_windStepClock = s_clock;
            if (s_windReadClock < 0 || s_clock < s_windReadClock || s_clock - s_windReadClock > 0.5f)
            {
                s_windReadClock = s_clock;
                float tx = 0, tz = 0;
                const int rr = ReadGameWindDir(tx, tz);
                if (rr < 0) { s_windDead = true; RErr("wind: reading Kenshi's wind direction FAULTED - back to LEAF's invented sweep for this session"); return false; }
                if (rr > 0) { s_windTX = tx; s_windTZ = tz; s_windHaveTarget = true; }
            }
            if (s_windHaveTarget && !leaf::WindTurnToward(s_wind, s_windTX, s_windTZ, dt, 2.0f) && s_windLogN < 3)
            { ++s_windLogN; char b[160]; _snprintf_s(b, sizeof(b), _TRUNCATE, "wind: Kenshi's direction (%.3f, %.3f) is not a ground direction - kept the last one", s_windTX, s_windTZ); RLog(b); }
        }
        if (!s_wind.haveDir) return false;
        leaf::WindPushDir(s_wind, leaf::WindWobble(s_clock, 0.14f), x, z);
        const unsigned long long now = GetTickCount64();
        if (now - s_windLogT > 60000)
        {   // the rule logs while it works (every 60 s)
            s_windLogT = now;
            char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "wind: Kenshi's direction (%.3f, %.3f), LEAF's smoothed (%.3f, %.3f), gusts +-%.0f %%",
                                     s_windTX, s_windTZ, s_wind.dirX, s_wind.dirZ, g_settings.windGusts * 100.0f);
            RLog(b);
        }
        return true;
    }

    // Prayer Beads (PrayerBeads=1 test): hide / show Kenshi's own rigid necklace on the character's scene node. A FRESH walk
    // of the node's attached objects every frame (no stored entity pointers: nothing can go stale); entity only, by mesh
    // name prefix. Logged when it first hides, and whenever Kenshi shows it again (first 10 lines per wearer).
    static int PrayerWornInner(Rig& r, AppearanceBase* ap, bool show)
    {
        Ogre::SceneNode* cn = ap ? ap->getSceneNode() : NULL;
        if (!cn || !ResolveVisibility()) return 0;
        int n = 0, reshown = 0, guard = 0;
        Ogre::SceneNode::ObjectIterator it = cn->getAttachedObjectIterator();
        while (it.hasMoreElements() && guard++ < 64)
        {
            Ogre::MovableObject* mo = it.getNext();
            if (!mo || IsLeafCopy(mo) || mo->getMovableType() != "Entity") continue;
            Ogre::Entity* e = static_cast<Ogre::Entity*>(mo);
            const std::string& mn = e->getMesh()->getName();
            if (mn.compare(0, strlen(PRAYER_MESH_PREFIX), PRAYER_MESH_PREFIX) != 0) continue;
            const bool vis = s_getVisible(e);
            if (vis != show) { s_setVisible(e, show); if (!show && r.wornHidden > 0) ++reshown; }
            ++n;
        }
        if (!show && n > 0 && r.wornLogs < 10 && (r.wornHidden == 0 || reshown > 0))
        {
            ++r.wornLogs;
            RLog(r.wornHidden == 0 ? "Prayer Beads: Kenshi's necklace mesh hidden - LEAF draws the beads from the neck"
                                   : "Prayer Beads: Kenshi showed its necklace again - hidden again");
        }
        if (!show) r.wornHidden = n;
        return n;
    }
    static void SafeHidePrayerWorn(Rig& r, AppearanceBase* ap)
    {
        __try { PrayerWornInner(r, ap, false); }
        __except (EXCEPTION_EXECUTE_HANDLER) { if (r.wornLogs < 10) { ++r.wornLogs; RErr("Prayer Beads: FAULT while hiding the necklace mesh (ignored)"); } }
    }
    static void SafeHidePrayerWornPaused(Rig& r)
    {
        __try { PrayerWornInner(r, r.ch->getAppearance(), false); }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    static void SafeShowPrayerWorn(Rig& r)
    {
        __try { AppearanceBase* ap = r.ch->getAppearance(); if (PrayerWornInner(r, ap, true) > 0) RLog("Prayer Beads: Kenshi's necklace mesh shown again"); }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
        r.wornHidden = 0;
    }

    // The coat's height in front of each bare home spot (model units, -1 = no coat there), smoothed over ~0.25 s so a
    // vertex coming and going at the edge of the search tube never shakes the beads. Per spot: the worn vertices within
    // 0.25 units of the line out of the chest through it, the outermost one wins; then each spot takes the highest of
    // itself and its two neighbours (a bead between two lapel edges clears both) and the average of three (no kinks).
    static bool PrayerSurface(Rig& r, const ModelToWorld& m2w, float wpm, float dt, const V3* n)
    {
        const int N = leaf::necklace::N;
        if (r.nk.ptSkel != (const void*)r.bones.skel) r.nk.nPts = 0;   // skeleton changed: the bone pointers are stale
        if (r.nk.nPts <= 0 || !r.neckSkinned || !(wpm > 0)) return false;
        static V3 pw[Rig::NeckProbe::MAX_PTS];
        for (int k = 0; k < r.nk.nPts; ++k) pw[k] = ToV3(m2w(PlaceBoneLocal(r.nk.ptBone[k], r.nk.ptLocal[k])));
        const float R2 = (0.25f * wpm) * (0.25f * wpm), aMin = -0.3f * wpm, aMax = 1.2f * wpm;
        float raw[N], mx[N];
        for (int i = 0; i < N; ++i)
        {
            float best = -1e9f;
            for (int k = 0; k < r.nk.nPts; ++k)
            {
                const V3 v = pw[k] - r.neckHome[i];
                const float a = Dot(v, n[i]);
                if (a < aMin || a > aMax || a <= best) continue;
                if (Dot(v, v) - a * a < R2) best = a;
            }
            raw[i] = best;
        }
        for (int i = 0; i < N; ++i)
        {
            float m = raw[i];
            if (i > 0 && raw[i - 1] > m) m = raw[i - 1];
            if (i < N - 1 && raw[i + 1] > m) m = raw[i + 1];
            mx[i] = m;
        }
        const float alpha = r.nk.surfInit ? 1.0f - expf(-(dt > 0 ? dt : 0.0f) / 0.25f) : 1.0f;
        for (int i = 0; i < N; ++i)
        {
            float sum = 0.0f; int c = 0;
            for (int j = i - 1; j <= i + 1; ++j)
            {
                if (j < 0 || j >= N) continue;
                sum += mx[j] > -1e8f ? mx[j] / wpm : -BEAD_RADIUS;   // no coat in front: the bead rests on the body
                ++c;
            }
            const float target = sum / (float)c;
            r.nk.surf[i] = r.nk.surfInit ? r.nk.surf[i] + (target - r.nk.surf[i]) * alpha : target;   // never a jump
        }
        r.nk.surfNone = 0; for (int i = 0; i < N; ++i) if (!(raw[i] > -1e8f)) ++r.nk.surfNone;
        r.nk.surfInit = true;
        return true;
    }

    // After the main loop drew the necklace: remember each bead as an offset from its bare home spot in Spine2's frame (the
    // post-pose hook re-places it on this frame's FRESH pose, F32), and score how far the lower V sits off the coat.
    // Flicker score: the bottom of the V against the chest (Spine2's frame), per simulated frame. The 2nd difference is any
    // acceleration (a smooth sway has some); the 3rd difference is its change from frame to frame: a smooth 2 Hz sway gives
    // d3 / d2 ~ 0.2, a frame-to-frame flicker gives ~2. Spikes: d2 over 0.1 units (a visible snap).
    static void JitAdd(Rig::NeckProbe::Jit& j, const V3& x, float wpm)
    {
        if (j.have >= 2)
        {
            const V3 d2 = x - j.h[0] * 2.0f + j.h[1];
            const float a = Len(d2) / wpm;
            j.s2 += a; if (a > j.mx2) j.mx2 = a; if (a > 0.1f) ++j.spikes;
            if (j.have >= 3) { const V3 d2p = j.h[0] - j.h[1] * 2.0f + j.h[2]; j.s3 += Len(d2 - d2p) / wpm; ++j.n; }
        }
        j.h[2] = j.h[1]; j.h[1] = j.h[0]; j.h[0] = x; if (j.have < 3) ++j.have;
    }
    static void PrayerAfterDraw(Rig& r, const ModelToWorld& m2w, float wpm, const V3& drawOff, const V3& medW, const Ogre::Quaternion& medQ, bool useSpring, bool stepped, const V3* drawn)
    {
        const int N = leaf::necklace::N;
        Ogre::OldBone* sp2 = r.bones.neckSkin[0];
        if (!r.neckSkinned || !sp2 || r.chain.Count() != N || r.nBeads != N - 2) return;
        const Ogre::Quaternion Q = m2w.q * sp2->_getDerivedOrientation();
        const Ogre::Quaternion Qi = Q.Inverse();
        for (int i = 1; i < N - 1; ++i) r.nk.delta[i] = ToV3(Qi * ToOgre(drawn[i] + drawOff - r.neckHome[i]));   // what was drawn (Inertia fade included): the post-pose hook re-places exactly that
        const int mid = N / 2;
        const V3 midHome = (r.neckHome[mid - 1] + r.neckHome[mid]) * 0.5f;
        if (stepped && r.nk.spring.valid)
        {
            JitAdd(r.nk.jit[0], ToV3(Qi * ToOgre((r.chain.Pos(mid - 1) + r.chain.Pos(mid)) * 0.5f - midHome)), wpm);
            JitAdd(r.nk.jit[1], ToV3(Qi * ToOgre((r.nk.spring.p[mid - 1] + r.nk.spring.p[mid]) * 0.5f - midHome)), wpm);
        }
        r.nk.medWorldOld = ToOgre(medW);
        r.nk.medDelta = ToV3(Qi * ToOgre(medW - midHome));
        r.nk.medQ = Qi * medQ;
        r.nk.leafNodeP = m2w.p;
        r.nk.leafSpineP = m2w(sp2->_getDerivedPosition());
        r.nk.wpm = wpm; r.nk.drawFrame = s_lodFrame; r.nk.drawValid = true;
        if (r.nk.nPts > 0 && r.nk.surfInit)
            for (int i = 6; i < N - 6; ++i)
            {   // the bead's underside over the coat surface in front of its spot (model units; < 0 = inside the coat)
                const float a = Dot((useSpring ? r.nk.spring.p[i] : r.chain.Pos(i)) - r.neckHome[i], leaf::necklace::Out(r.neckFrame, i)) / wpm;
                const float g = a - BEAD_RADIUS - r.nk.surf[i];
                r.nk.gapSum += g; ++r.nk.gapN; if (g < r.nk.gapMin) r.nk.gapMin = g;
            }
    }

    void UpdateRig(Rig& r, float dt)
    {
        r.nk.drawValid = false;
        // not placed yet: hidden every frame, before any early return, so new beads never show at their space's origin
        if (!r.placed && !r.nodes.empty()) { if (r.hidden) LogReshow(r, "not placed", VisibleMask(r)); s_unplacedHides += HideRigEntities(r); r.hidden = true; }
        AppearanceBase* ap = r.ch->getAppearance();
        if (!ap) return;
        if (!RefreshBones(r, ap)) return;
        if (r.nodes.empty())
        {
            if (!CreateVisuals(r, ap)) return;
            HideRigEntities(r); r.hidden = true; r.placed = false;   // shown once the first placement below has run
        }

        Ogre::SceneNode* cn = ap->getSceneNode();
        ModelToWorld m2w;
        m2w.p = cn->_getDerivedPositionUpdated();
        m2w.q = cn->_getDerivedOrientationUpdated();
        m2w.s = cn->_getDerivedScaleUpdated();
        float worldPerModel = m2w.s.y;

        const beads::Params prm = BeadParams();   // BeadStep.h: the beads' maths, shared with the sandbox and leafcore
        BeadStepCheck(m2w.q, Ogre::Vector3(HIP_X, HIP_Y, HIP_Z));
        if (r.chain.Count() == 0) beads::InitChain(r.chain, r.kind, worldPerModel, prm);
        if (r.gen != g_settings.generation)
        {
            beads::Tune(r.chain, worldPerModel, prm);
            r.gen = g_settings.generation;
        }

        // Where is the pelvis in scene space? The bind-pose math put the hang point ~1.4 m beside the
        // wearer, so pick the first source that actually lands at the hips (checked once per rig).
        // (The first frames can be stale, e.g. the node still at a placeholder, so keep trying for ~5 s.)
        int src = r.boneSource;
        if (src < 0)
        {
            for (int s = 0; s < BONE_SOURCE_COUNT && src < 0; ++s)
                if (PelvisLooksRight(BoneWorld(r, ap, m2w, s, s_pelvisName, r.bones.pelvis), m2w, worldPerModel)) src = s;
            if (src >= 0 || ++r.pickTries >= 300)
            {
                if (src < 0) { src = BONE_SRC_DERIVED; RErr("no pelvis source lands at the hips - using the raw bone transform"); }
                r.boneSource = src;
                char b[160]; _snprintf_s(b, sizeof(b), _TRUNCATE, "pelvis source: %s", BoneSourceName(src)); RLog(b);
            }
            if (src < 0) src = BONE_SRC_DERIVED;   // for this frame only
        }
        Ogre::Vector3 pelvis = BoneWorld(r, ap, m2w, src, s_pelvisName, r.bones.pelvis);
        // hang point: a fixed offset from the pelvis in the wearer's frame (+Z = front)
        Ogre::Vector3 hip = pelvis + m2w.q * (Ogre::Vector3(HIP_X, HIP_Y, HIP_Z) * worldPerModel);
        r.hipNow = hip; r.haveHipNow = true;
        Ogre::Vector3 pinB(0, 0, 0);   // the necklace's second pin
        if (r.kind == BEADS_PRAYER)
        {   // Prayer Beads: the chest frame from four body bones (same bone source as the pelvis); pins = the V's two ends
            static const std::string s_n[4] = { "Bip01 Spine2", "Bip01 Neck", "Bip01 L UpperArm", "Bip01 R UpperArm" };
            static const int s_b[4] = { BB_SPINE2, BB_NECK, BB_LUPPER, BB_RUPPER };
            V3 bp[4];
            for (int k = 0; k < 4; ++k) bp[k] = ToV3(BoneWorld(r, ap, m2w, src, s_n[k], r.bones.body[s_b[k]]));
            const leaf::necklace::Frame nf = leaf::necklace::MakeFrame(bp[0], bp[1], bp[2], bp[3]);
            if (nf.ok) r.neckFrame = nf;
            if (nf.ok && !r.neckInit)
            {   // the link length follows this wearer's spine (races, bodies): re-make the chain once
                const float link = beads::SizeNecklace(r.chain, nf, worldPerModel, prm);
                r.gen = 0xFFFFFFFFu; r.neckInit = true;
                char nb[160]; _snprintf_s(nb, sizeof(nb), _TRUNCATE, "Prayer Beads: necklace sized to this wearer (spine scale %.3f, link %.3f units)", nf.scale, link); RLog(nb);
            }
            // the rest spots, skinned exactly like Kenshi's own necklace (Spine2, both clavicles, Neck); the chest frame
            // stays for "outward" (lift, never-into-the-body) and as the fallback when a bone or the bind pose is missing
            r.neckSkinned = false;
            if (r.bones.neckSkin[0] && r.bones.neckSkin[1] && r.bones.neckSkin[2] && r.bones.neckSkin[3] && ResolveBindPose())
            {
                bool fin = true;
                for (int i = 0; i < leaf::necklace::N && fin; ++i)
                {
                    const Ogre::Vector3 bp(leaf::necklace::BIND[i][0], leaf::necklace::BIND[i][1], leaf::necklace::BIND[i][2]);
                    Ogre::Vector3 mp(0, 0, 0); float ws = 0.0f;
                    for (int k = 0; k < 4; ++k)
                        if (leaf::necklace::W[i][k] > 0.0f) { mp += SkinPoint(r.bones.neckSkin[k], bp) * leaf::necklace::W[i][k]; ws += leaf::necklace::W[i][k]; }
                    if (!(ws > 0.01f)) { fin = false; break; }
                    r.neckHome[i] = ToV3(m2w(mp / ws));
                    fin = leaf::Chain::Finite(r.neckHome[i]);
                }
                r.neckSkinned = fin;
            }
            if (r.neckSkinLogs < 2)
            {
                ++r.neckSkinLogs;
                RLog(r.neckSkinned ? "Prayer Beads: rest shape skinned like Kenshi's necklace (Spine2, both clavicles, Neck)"
                                   : "Prayer Beads: skin bones or bind pose missing - rest shape from the chest frame (fallback)");
            }
            hip  = r.neckSkinned ? ToOgre(r.neckHome[0]) : ToOgre(leaf::necklace::Home(r.neckFrame, 0));
            pinB = r.neckSkinned ? ToOgre(r.neckHome[leaf::necklace::N - 1]) : ToOgre(leaf::necklace::Home(r.neckFrame, leaf::necklace::N - 1));
            if (g_settings.prayerHideWorn) SafeHidePrayerWorn(r, ap);
        }

        // body collision: armour bulk (about once a second) + fallback capsules for this frame
        {
            unsigned long long nowMs = GetTickCount64();
            if (nowMs - r.lastBulkCheck >= 1000)
            {
                r.lastBulkCheck = nowMs;
                if (SafeReadBulk(r.ch, r.bulk) < 0) r.bulk = Bulk();
                if (r.createdAt == 0) r.createdAt = nowMs;
                // HullProbe=1: probe 3 s after creation, then again whenever the worn gear changes
                const float sig = r.bulk.body * 1000.0f + r.bulk.shirt * 100.0f + r.bulk.legs * 10.0f + r.bulk.boots + (r.bulk.pack ? 0.5f : 0.0f);
                if (g_settings.hullProbe && r.probeCount < 12 && nowMs - r.createdAt >= 3000 && sig != r.probeBulkSig)
                {
                    r.probeBulkSig = sig;
                    if (SafeHullProbe(r, ap, m2w, src) < 0) RErr("hull probe: fault (ignored)");
                    ++r.probeCount;
                }
                // HullFit / HullProbe / ShowHullPoints: fit radii from the worn armour 3 s after creation,
                // on gear change (item weights + which meshes are attached), and when settings change
                const float fitSig = sig + (float)(AttachedSig(ap) % 1000u + 1u) * 7919.0f;   // the bead rigs keep the old 1..1000 range (a float sum)
                if (nowMs - r.createdAt >= 3000)
                {   // outfit change -> AttachState reset (StateRules=1)
                    if (r.gearSigSet && fitSig != r.gearSig) r.outfitFlag = true;
                    r.gearSig = fitSig; r.gearSigSet = true;
                }
                if ((g_settings.hullFit || g_settings.hullProbe || g_settings.showHullPoints) && r.fitCount < 40 &&
                    r.numCaps > 0 && nowMs - r.createdAt >= 3000 && (fitSig != r.fitSig || r.fitGen != g_settings.generation))
                {
                    r.fitSig = fitSig;
                    r.fitGen = g_settings.generation;
                    if (SafeFitHull(r, ap, worldPerModel) < 0) RErr("hull fit: fault (fit off for this gear)");
                    ++r.fitCount;
                }
                // lead L2 check: Lo-Fi's Ogre poses only VISIBLE skeletons (Universal Modder note). Every
                // animation moves the pelvis a little, so a bit-identical pelvis for a whole second means
                // the skeleton isn't being updated. Log the changes (capped).
                if (r.bones.pelvis)
                {
                    const Ogre::Vector3 pm = r.bones.pelvis->_getDerivedPosition();
                    const bool frozen = (pm == r.l2Pelvis);
                    if (frozen != r.l2Frozen && r.l2Logs < 12 && nowMs - r.createdAt >= 3000)
                    {
                        // getCameraPos' space is unverified, so log the distance to both the game
                        // position (absolute world) and the scene node (floating origin)
                        Ogre::Vector3 cam = s_world ? s_world->getCameraPos() : m2w.p;
                        char b[260];
                        _snprintf_s(b, sizeof(b), _TRUNCATE,
                            "L2 check: skeleton %s (pelvis model pos %s for 1 s; camera %.0f units from getPosition, %.0f from the node)",
                            frozen ? "STOPPED updating" : "updating again", frozen ? "unchanged" : "changing",
                            (cam - r.ch->getPosition()).length(), (cam - m2w.p).length());
                        RLog(b);
                        ++r.l2Logs;
                    }
                    r.l2Frozen = frozen;
                    r.l2Pelvis = pm;
                }
            }
        }
        if (g_settings.hideTest || r.hideEnt) SafeHideTestStep(r, ap);
        BuildBodyCapsules(r, ap, m2w, src, worldPerModel, pelvis, m2w.p, m2w.q);
        {   // the hang point sits ON the body: outside the pelvis and torso capsules (the Radiant; the necklace's pins are its
            // home shape's ends)
            V3 h = ToV3(hip);
            beads::PushHangPoint(h, r.kind, prm, r.caps, r.capKind, r.numCaps, worldPerModel);
            hip = ToOgre(h);
        }
        // the necklace rests down AND forward (down 55 deg toward the front): it starts over the chest, never draped behind
        // the neck (sandbox 2026-11-04: from straight down it settled over the back of the neck, on the shoulders)
        beads::Anchor(r.chain, r.kind, r.neckFrame, ToV3(hip), ToV3(pinB));
        if (r.kind == BEADS_PRAYER && r.neckInit && r.chain.Count() == leaf::necklace::N)
        {   // every bead pulled toward its spot on Kenshi's V, LIFTED over what is worn on the chest (this frame's torso
            // capsule radius minus the bare body's, from the hull fit / armour bulk; over clothing PrayerLift more), never
            // behind it toward the body (BeadStep.h)
            const float lift = beads::NecklaceLift(r.caps, r.capKind, r.capBase, r.numCaps, worldPerModel, prm);
            if (fabsf(lift - r.neckLift) > 0.02f * worldPerModel && r.neckLiftLogs < 6)
            {
                ++r.neckLiftLogs;
                char lb[160]; _snprintf_s(lb, sizeof(lb), _TRUNCATE, "Prayer Beads: necklace lifted %.2f units over what is worn on the chest (torso layer %.2f + PrayerLift %.2f)", lift / worldPerModel, lift / worldPerModel - g_settings.prayerLift, g_settings.prayerLift);
                RLog(lb);
            }
            r.neckLift = lift;
            V3 t[leaf::necklace::N], n[leaf::necklace::N];
            beads::NecklaceNormals(r.neckFrame, n);
            // per bead (2026-11-05, user clip 16.44.59: one lift for the whole V left it hanging in the air where the coat is
            // open): the coat's own surface in front of each bare spot, from the worn vertices the hull fit kept
            float liftI[leaf::necklace::N];
            const bool perBead = PrayerSurface(r, m2w, worldPerModel, dt, n);
            beads::NecklaceTargets(r.chain, r.neckFrame, r.neckSkinned, r.neckHome, n, lift, perBead, r.nk.surf, worldPerModel, prm, t, liftI);
            for (int i = 0; i < leaf::necklace::N; ++i) { r.nk.tgt[i] = t[i]; r.nk.nrm[i] = n[i]; }
            r.nk.tgtValid = true;
            if (perBead && r.nk.surfLogs < 8 && GetTickCount64() - r.nk.surfLogT >= 15000)
            {   // first frame, then every 15 s (a profile that never changes while the arms move is a failed test)
                ++r.nk.surfLogs; r.nk.surfLogT = GetTickCount64();
                const int none = r.nk.surfNone; float mx = 0.0f; for (int i = 0; i < leaf::necklace::N; ++i) if (liftI[i] > mx) mx = liftI[i];
                const int m = leaf::necklace::N / 2;
                char lb[260]; _snprintf_s(lb, sizeof(lb), _TRUNCATE,
                    "Prayer Beads: lifted per bead over the coat (model units): neck ends %.2f / %.2f, halfway %.2f / %.2f, V bottom %.2f / %.2f, most %.2f; %d of %d spots with no coat in front (rest on the body)",
                    liftI[0] / worldPerModel, liftI[leaf::necklace::N - 1] / worldPerModel, liftI[m / 2] / worldPerModel, liftI[leaf::necklace::N - 1 - m / 2] / worldPerModel,
                    liftI[m - 1] / worldPerModel, liftI[m] / worldPerModel, mx / worldPerModel, none, (int)leaf::necklace::N);
                RLog(lb);
            }
            hip = ToOgre(t[0]); pinB = ToOgre(t[leaf::necklace::N - 1]);   // (spacing, anchors and targets: NecklaceTargets above)
        }

        // LEAF 1.0 items 1 + 5: the wearer's motion (apparent wind, teleport), the state rules and the LOD step rate.
        // Every rule logs when it fires (first 3 per wearer per rule; session totals every 60 s in Rig_FrameUpdate).
        int mr = leaf::MOTION_REJECTED;
        {
            Ogre::Vector3 absPos(0, 0, 0);
            if (SafeAbsPos(r.ch, &absPos)) mr = leaf::MotionUpdate(r.motion, s_motionLimits, absPos.x, absPos.y, absPos.z, dt);
            if (mr == leaf::MOTION_TELEPORT && r.motionLogs < 10) { ++r.motionLogs; RLog("apparent wind: wearer jumped (teleport / load / far travel) - velocity reset"); }
        }
        leaf::attach::AttachOut st;
        st.action = leaf::attach::ACT_SIMULATE; st.rule = leaf::attach::R_NONE; st.lying = false; st.copiesAllowed = true;
        st.worldWind = true; st.bodyShare = 1.0f; st.speed = 1.0f; st.groundFeet = true;
        bool inBedNow = false;
        if (g_settings.stateRules)
        {
            leaf::attach::AttachIn ai;
            ai.lodTier = r.lodTier;
            SafeCharStates(r.ch, ai.dead, ai.down, ai.ragdoll, ai.inBed);
            inBedNow = ai.inBed;
            ai.teleported = (mr == leaf::MOTION_TELEPORT);
            ai.outfitChanged = r.outfitFlag; r.outfitFlag = false;
            ai.indoors = SafeIndoors(r.ch);
            if (ai.indoors != r.indoors)
            {
                r.indoors = ai.indoors;
                if (r.indoorLogs < 20)
                {   // every rule logs when it fires: the door transitions are the in-game proof of the signal
                    ++r.indoorLogs;
                    char nm[64]; if (!ReadKenshiStringMember(r.ch, OFF_RootObjectBase_displayName, nm, sizeof(nm))) strcpy_s(nm, "?");
                    char sb[160]; _snprintf_s(sb, sizeof(sb), _TRUNCATE, "state '%s': %s (world wind %s)", nm,
                                              ai.indoors ? "went indoors" : "went outdoors", ai.indoors ? "fades out" : "fades in");
                    RLog(sb);
                }
            }
            // not read yet (no proven signal): carried, carrying, on a machine. They stay false.
            st = leaf::attach::Step(r.astate, s_attachParams, ai, LeafNow());
            if (st.rule > leaf::attach::R_NONE && st.rule < leaf::attach::R_COUNT)
            {
                ++s_ruleFired[st.rule];
                if (r.ruleLogs[st.rule] < 3 && st.rule != leaf::attach::R_LOD_FROZEN && st.rule != leaf::attach::R_LOD_NONE)
                {
                    ++r.ruleLogs[st.rule];
                    char nm[64]; if (!ReadKenshiStringMember(r.ch, OFF_RootObjectBase_displayName, nm, sizeof(nm))) strcpy_s(nm, "?");
                    char sb[200]; _snprintf_s(sb, sizeof(sb), _TRUNCATE, "state '%s': %s -> %s", nm, leaf::attach::RuleName(st.rule), leaf::attach::ActionName(st.action));
                    RLog(sb);
                }
            }
        }
        else if (r.lodTier <= leaf::lod::TIER_NONE) st.action = leaf::attach::ACT_HIDE;
        else if (r.lodTier == leaf::lod::TIER_FROZEN) st.action = leaf::attach::ACT_FREEZE;
        if (st.action == leaf::attach::ACT_HIDE)
        {   // beyond the draw distance: hide every LEAF entity of this wearer (entities only, never a Kenshi node), every
            // frame (something showing them again left a far wearer's beads hanging at a stale spot, 2026-11-07); they are
            // placed again before they show
            if (r.hidden) LogReshow(r, "far", VisibleMask(r));
            const int shown = HideRigEntities(r);
            if (r.hidden && shown > 0) s_farReHides += shown;
            r.hidden = true; r.placed = false;
            r.beadBlend.Forget(); for (size_t g = 0; g < r.cape.grids.size(); ++g) r.cape.grids[g].blend.Forget();   // Inertia: nothing to fade from when it shows again
            return;
        }
        if (r.hidden && r.placed && ResolveVisibility())
        {
            for (size_t i = 0; i < r.ents.size(); ++i) s_setVisible(r.ents[i], true);
            if (r.cape.ent) s_setVisible(r.cape.ent, true);
            r.hidden = false;
        }
        if (st.action == leaf::attach::ACT_RESET)
        {   // the snap is at THIS hip: record it, or a frozen / budget-held frame right after shifts the beads by
            // (hip now - hip at the last real step) = the distance walked since then (2026-11-07: Kang's beads ~1.7 m
            // beside him after an outfit change while held; likely also the floating necklace after a load)
            beads::SnapAt(r.chain, r.hipAtStep, r.haveHipAtStep, ToV3(hip)); r.motion.Forget(); r.rate.Reset();
            ++s_resetRepins;
        }
        // the chain's time step: full rate, or the time owed since its last step at 30 / 15 Hz; none while frozen
        float chainDt = dt;
        if (st.action == leaf::attach::ACT_FREEZE && !r.haveHipAtStep)
        {   // 2026-11-09 (user screenshot, 5x to the Swamp: "two copies of beads trailing behind"): a rig made while its wearer
            // was far (back on Kenshi's update list) starts frozen and had never stepped, so its beads were drawn at the chain's
            // unset positions = the space's origin, near the camera under the floating origin. Hang it at rest from the hip first.
            beads::SnapAt(r.chain, r.hipAtStep, r.haveHipAtStep, ToV3(hip)); r.motion.Forget(); r.rate.Reset();
            if (++s_freezeSnaps <= 12) { char fb[200]; _snprintf_s(fb, sizeof(fb), _TRUNCATE, "frozen before its first step: beads hung at rest from the hip (%ld so far)", s_freezeSnaps); RLog(fb); }
        }
        if (st.action == leaf::attach::ACT_FREEZE) { chainDt = 0.0f; r.rate.Reset(); }
        else if (g_settings.lod) chainDt = r.rate.Take(leaf::lod::ShouldStep(r.lodTier, s_lodFrame, (unsigned int)(uintptr_t)r.ch), dt);
        if (beads::NeedsFirstSnap(r.haveHipAtStep, chainDt))
        {   // 2026-11-17 (LEAF on Meitou's port, WP-F): the same edge without a freeze - a rig made while the game is paused
            // (dt 0) or on a frame the LOD rate skips never steps, and only a step snaps a fresh chain to rest, so its beads were
            // drawn at the unset positions (the space's origin) and marked placed. Hang it at rest from the hip first.
            beads::SnapAt(r.chain, r.hipAtStep, r.haveHipAtStep, ToV3(hip)); r.motion.Forget();
            if (++s_noStepSnaps <= 12) { char fb[200]; _snprintf_s(fb, sizeof(fb), _TRUNCATE, "no step before its first step (paused / LOD skip): beads hung at rest from the hip (%ld so far)", s_noStepSnaps); RLog(fb); }
        }

        // wind: the game's local wind speed along Kenshi's real direction with gentle gusts (WindSource=1, default), or the
        // old invented sweep (WindSource=0, or when the weather can't be read). The mean strength is the old one (0.6 of the
        // speed), so WindPct / Liveliness keep their feel; only the swings got smaller (+-WindGusts instead of 0.2-1.0).
        // 1.0 item 1 (ApparentWind=1): air = world wind - the wearer's own velocity (WindModel.h). A standing wearer gets
        // EXACTLY the old push (WindGainForLegacy: the 0.6 moved into the gain). The cape takes wind only (bodyShare 0:
        // GridCloth's inertia already carries the body's motion; user vote 2026-11-04 "as built").
        float windSpeed = WindSpeedAt(s_world, hip);
        float dx, dz, gust;
        if (WindDirection(dt, dx, dz)) gust = leaf::WindGust(s_clock, g_settings.windGusts);
        else
        {
            const float ang = 0.6f + 0.35f * sinf(s_clock * 0.05f);
            dx = cosf(ang); dz = sinf(ang);
            gust = (0.6f + 0.4f * sinf(s_clock * 1.3f) * sinf(s_clock * 0.37f + 1.0f)) / 0.6f;
        }
        // the shared value is the WORLD wind (built by the first wearer of the step); indoors is applied per wearer below,
        // so one wearer inside a building no longer decides the wind for everyone (or the other way round)
        leaf::SharedWindSet(s_shared, s_clock, dx, dz, windSpeed, gust);
        {   // fade the world wind out indoors / back in outdoors (no snap at the door)
            const float target = st.worldWind ? 1.0f : 0.0f, fade = 0.5f;
            const float k = dt > 0.0f ? (dt / fade < 1.0f ? dt / fade : 1.0f) : 0.0f;
            r.outdoorAir += (target - r.outdoorAir) * k;
            if (!(r.outdoorAir >= 0.0f)) r.outdoorAir = 0.0f; if (r.outdoorAir > 1.0f) r.outdoorAir = 1.0f;
        }
        leaf::SharedWind wearerWind = s_shared; wearerWind.speed *= r.outdoorAir;
        leaf::AirParams air;
        air.airDrag = g_settings.beadAirDrag > 0.01f ? g_settings.beadAirDrag : 0.01f;
        air.bodyShare = g_settings.apparentWind ? st.bodyShare : 0.0f;
        air.windGain = leaf::WindGainForLegacy(g_settings.windScale, UNITS_PER_METRE_MODEL, worldPerModel, air.airDrag);
        air.maxAirSpeed = 1e9f;   // no air cap: legacy storms keep their push; the accel cap below is the guard
        air.maxAccel = 6.0f * GRAVITY_MPS2 * UNITS_PER_METRE_MODEL * worldPerModel;
        float gx, gz; leaf::ApparentAccel(wearerWind, r.motion, air, gx, gz);
        // the necklace: heavy stone beads lying on the chest - only a tenth of the bead wind (PrayerWind; user clip 2026-11-05
        // 08.51: at the full bead push it stood off the chest in a 6 m/s storm and jittered)
        // (the chain takes gx / gz in beads::Physics below; the necklace a PrayerWind share)
        leaf::AirParams capeAir = air; capeAir.bodyShare = 0.0f;
        float cgx, cgz; leaf::ApparentAccel(wearerWind, r.motion, capeAir, cgx, cgz);

        // ground: never below the terrain, but indoors the terrain can be ABOVE the floor (buildings
        // in pits), which pushed the beads up onto an invisible plane. So use the lower of the
        // terrain and the wearer's feet.
        float terrainY = UtilityT::getTerrainHeight(hip.x, hip.z);
        float feetY    = m2w.p.y;
        float groundY  = terrainY < feetY ? terrainY : feetY;
        // in bed the feet lie ON the mattress, so "the feet's height" put the floor right under the lying body: the beads
        // were squeezed between the body hull and that floor (jitter) and the cape, pushed up by it, stood on edge (user
        // clip 2026-11-06 18.48, deck test 6). In bed the floor sits 3 model units (30 cm) lower while the beads settle.
        if (inBedNow) groundY -= 3.0f * worldPerModel;
        {   // BeadStep.h: wind, ground, colliders, the chest carry, the chain step and the necklace's spring
            beads::StepIn si;
            si.kind = r.kind; si.action = st.action; si.chainDt = chainDt; si.hip = ToV3(hip); si.gx = gx; si.gz = gz; si.groundY = groundY;
            si.neckInit = r.neckInit; si.neckFrame = &r.neckFrame; si.worldPerModel = worldPerModel;
            const beads::StepOut so = beads::Physics(r.chain, r.nk, r.hipAtStep, r.haveHipAtStep, si, prm, r.caps, r.capKind, r.numCaps);
            if (so.carried && r.nk.carryLogs < 1)
            {
                ++r.nk.carryLogs;
                char cb[160]; _snprintf_s(cb, sizeof(cb), _TRUNCATE, "Prayer Beads: necklace carried with the chest (PrayerCarry %.2f: a steady run adds no swing)", g_settings.prayerCarry);
                RLog(cb);
            }
        }
        // which model is drawn (PrayerModel), the frozen-frame offset and the Inertia fade (BeadStep.h)
        static beads::Drawn s_drawn;   // big (3 x 64 points): one, reused (UpdateRig runs on the main thread only)
        beads::Drawn& dr = s_drawn;
        beads::DrawPrep(r.chain, r.nk, r.drawSt, r.kind, st.action, chainDt, ToV3(hip), r.hipAtStep, r.haveHipAtStep, ToQ(m2w.q), worldPerModel, prm, dr);
        {
            static const char* const s_cause[] = { "", "", "PrayerModel switch", "chain jump guard", "spring jump guard" };
            const char* cause = dr.cause == beads::CAUSE_RESET ? leaf::attach::RuleName(st.rule) : s_cause[dr.cause];
            BlendApply(r.ch, r.beadBlend, dr.rel, dr.n, dr.snapped, dt, r.blendLogs, "beads", cause);
            beads::DrawFinish(dr, g_settings.inertia && r.beadBlend.active, ToV3(hip), ToQ(m2w.q), worldPerModel);
        }
        const bool useSpring = dr.useSpring;
        const V3 drawOff = dr.drawOff;
        V3* drawn = dr.p;
        #define LEAF_BEAD(i) (drawn[(i)])

        // The simulation runs in world space; the bead nodes live under r.space, so convert.
        Ogre::Vector3    spP = r.space->_getDerivedPositionUpdated();
        Ogre::Quaternion spQ = r.space->_getDerivedOrientationUpdated();
        Ogre::Vector3    spS = r.space->_getDerivedScaleUpdated();
        Ogre::Quaternion spQi = spQ.Inverse();
        struct ToSpace
        {
            Ogre::Vector3 p, s; Ogre::Quaternion qi;
            Ogre::Vector3 operator()(const Ogre::Vector3& w) const { return (qi * (w - p)) / s; }
        } toSpace = { spP, spS, spQi };

        // beads sit on particles 1..nBeads; the medallion hangs below the last bead (the necklace: below the middle one)
        Ogre::Vector3 scale = Ogre::Vector3(worldPerModel, worldPerModel, worldPerModel) / spS;
        if (r.kind == RIG_CAPE) r.placed = true;   // no beads to place (the cape is placed in its own update)
        else {
        for (int i = 0; i < r.nBeads; ++i)
        {
            r.nodes[i]->setPosition(toSpace(ToOgre(LEAF_BEAD(i + 1) + drawOff)));
            r.nodes[i]->setScale(scale);
        }
        // the medallion below the last bead / the V's bottom, facing the wearer's front (BeadStep.h)
        const beads::Medallion mf = beads::MedallionFrame(dr, r.kind, r.nBeads, r.chain.Count(), r.neckFrame, ToQ(m2w.q), worldPerModel);
        const V3 last = mf.last, down = mf.down;
        Ogre::Quaternion q; q.FromAxes(ToOgre(mf.x), ToOgre(mf.y), ToOgre(mf.z));
        Ogre::SceneNode* med = r.nodes[r.nBeads];
        med->setPosition(toSpace(ToOgre(mf.pos)));
        med->setOrientation(spQi * q);
        med->setScale(scale);
        r.placed = true;   // every bead and the medallion now sit on the wearer: they may show from the next frame
        if (r.kind == BEADS_PRAYER) PrayerAfterDraw(r, m2w, worldPerModel, drawOff, last + down * (MEDALLION_GAP * worldPerModel), q, useSpring, chainDt > 0.0f, drawn);
        }   // RIG_CAPE
        #undef LEAF_BEAD

        // ShowColliders=1: a sphere at both ends of every body capsule, sized to its radius
        if (g_settings.showColliders || !r.vizEnts.empty())
        {
            const size_t need = g_settings.showColliders ? (size_t)r.numCaps * 2 : 0;
            while (r.vizEnts.size() < need)
            {
                Ogre::Entity* e = r.sm->createEntity(MESH_BEAD_A);
                Ogre::SceneNode* n = r.space->createChildSceneNode();
                r.ents.push_back(e); r.nodes.push_back(n);          // tracked for cleanup
                if (s_materialReady) e->setMaterialName(MATERIAL_NAME);
                Ogre::Entity* body = ap->getBody();
                if (body)
                {
                    e->setVisibilityFlags(body->getVisibilityFlags());
                    e->setRenderQueueGroup(body->getRenderQueueGroup());
                }
                e->setCastShadows(false);
                n->attachObject(e);
                r.vizEnts.push_back(e); r.vizNodes.push_back(n);
            }
            for (size_t i = 0; i < r.vizEnts.size(); ++i)
            {
                const bool on = i < need;
                if (ResolveVisibility()) s_setVisible(r.vizEnts[i], on);   // exported, not the inline header version
                if (!on) continue;
                const Capsule& c = r.caps[i / 2];
                const V3& p = (i % 2 == 0) ? c.a : c.b;
                r.vizNodes[i]->setPosition(toSpace(ToOgre(p)));
                const float k = c.r / BEAD_RADIUS;   // bead mesh radius is BEAD_RADIUS at scale 1
                r.vizNodes[i]->setScale(Ogre::Vector3(k, k, k) / spS);
            }
        }

        // ShowHullPoints=1: dots at a sample of the fitted armour vertices, placed bone-local every
        // frame, so they should ride on the armour surface if the fit's vertex placement is right
        if (r.dotsSkel != r.bones.skel) r.numDots = 0;   // skeleton changed: the dot bones are stale
        if (g_settings.showHullPoints || !r.dotEnts.empty())
        {
            const size_t need = g_settings.showHullPoints ? (size_t)r.numDots : 0;
            while (r.dotEnts.size() < need)
            {
                Ogre::Entity* e = r.sm->createEntity(MESH_BEAD_A);
                Ogre::SceneNode* n = r.space->createChildSceneNode();
                r.ents.push_back(e); r.nodes.push_back(n);          // tracked for cleanup
                if (s_materialReady) e->setMaterialName(MATERIAL_NAME);
                Ogre::Entity* body = ap->getBody();
                if (body)
                {
                    e->setVisibilityFlags(body->getVisibilityFlags());
                    e->setRenderQueueGroup(body->getRenderQueueGroup());
                }
                e->setCastShadows(false);
                n->attachObject(e);
                r.dotEnts.push_back(e); r.dotNodes.push_back(n);
            }
            const float k = HULL_DOT_RADIUS / BEAD_RADIUS;
            for (size_t i = 0; i < r.dotEnts.size(); ++i)
            {
                const bool on = i < need;
                if (ResolveVisibility()) s_setVisible(r.dotEnts[i], on);   // exported, not the inline header version
                if (!on) continue;
                const Ogre::Vector3 p = m2w(PlaceBoneLocal(r.dotBone[i], r.dotLocal[i]));
                r.dotNodes[i]->setPosition(toSpace(p));
                r.dotNodes[i]->setScale(Ogre::Vector3(k, k, k) * worldPerModel / spS);
            }
        }

        // cloth step 0: hang the test flaps side by side on the upper back and wave their lower bones
        for (int v = 0; v < FLAP_VARIANTS; ++v)
        {
            Flap& f = r.flaps[v];
            if (!f.node) continue;
            Ogre::Vector3 top = pelvis + m2w.q * (Ogre::Vector3(FLAP_X + FLAP_VARIANT_X[v], FLAP_Y, FLAP_Z) * worldPerModel);
            f.node->setPosition(toSpace(top));
            f.node->setOrientation(spQi * m2w.q);
            f.node->setScale(scale * FLAP_VARIANT_SCALE);
            if (v == FLAP_WAVE) WaveTick(f.ent);   // guarded inside; a failure turns the writes off, logged
            if (SafeAnimateFlap(f, v == FLAP_WAVE) < 0)
            {
                DisableFlap(f);   // stops driving it; the entity stays tracked for cleanup
                s_variantFailed[v] = true;
                char eb[220]; _snprintf_s(eb, sizeof(eb), _TRUNCATE, "test flap %s: fault while bending - this variant is off", FlapVariantName(v));
                RErr(eb);
            }
        }

        // BODY-mode cape removed at an appearance rebuild (deactivate hook): made again 3 s later, logged
        if (!r.cape.ent && r.cape.rebuildAt && GetTickCount64() >= r.cape.rebuildAt && (g_settings.testCape || !r.capeMesh.empty()))
        {
            r.cape.rebuildAt = 0; r.cape.failed = false; r.cape.boned = false;
            RLog("test cape: making the cape again after the appearance rebuild");
            CreateTestCape(r, ap->getBody());
        }
        // C1 test cape: pins on the shoulders, cloth step, bones posed (code after the skinning helpers further down)
        if (r.cape.ent && !r.cape.failed)
        {
            CapeFrame cf;
            cf.ap = ap; cf.m2w = &m2w; cf.src = src; cf.wpm = worldPerModel; cf.dt = dt * s_clothScale; cf.gameDt = dt;
            cf.spP = spP; cf.spQi = spQi; cf.spS = spS; cf.wind = V3(cgx, 0, cgz);
            cf.groundY = groundY; cf.ground = g_settings.groundCollision; cf.useCaps = g_settings.legCollision;
            if (SafeUpdateCape(r, cf) < 0)
            {
                r.cape.failed = true;
                RErr("test cape: fault while updating - cape off for this wearer (beads keep working)");
                BuryCape(r);
            }
        }

        // Wind check (user 2026-11-04: "how do we know Wind catch reacts to in-game wind?"), every 10 s per wearer, 60 lines
        // per wearer: Kenshi's wind (speed, direction), the push LEAF gave the beads and the cape (cape = wind x CapeWind), and
        // which way and how far the bead strand and the cape hem LEAN from straight down. Falsifier: with wind, the lean
        // direction should sit near the wind direction (agreement close to +1) and the cape's lean should grow with Wind catch;
        // a lean that ignores the wind direction, or the same lean with Wind off, means the push isn't what moves it.
        {
            const unsigned long long nowW = GetTickCount64();
            if (nowW - r.windLogT >= 10000 && r.windLogs < 60 && chainDt > 0.0f)
            {
                r.windLogT = nowW; ++r.windLogs;
                const float windDeg = atan2f(dz, dx) * 57.29578f;
                struct Lean { static void Of(const V3& top, const V3& low, float wdx, float wdz, float& deg, float& dir, float& agree)
                {
                    const float lx = low.x - top.x, lz = low.z - top.z, ly = top.y - low.y;
                    const float h = sqrtf(lx * lx + lz * lz);
                    deg = atan2f(h, ly > 1e-4f ? ly : 1e-4f) * 57.29578f;
                    dir = atan2f(lz, lx) * 57.29578f;
                    const float wl = sqrtf(wdx * wdx + wdz * wdz);
                    agree = (h > 1e-4f && wl > 1e-4f) ? (lx * wdx + lz * wdz) / (h * wl) : 0.0f;
                } };
                float bDeg, bDir, bAg; Lean::Of(r.chain.Pos(0), r.chain.Pos(r.kind == BEADS_PRAYER ? r.chain.Count() / 2 : r.chain.Count() - 1), dx, dz, bDeg, bDir, bAg);
                char nm[64]; if (!ReadKenshiStringMember(r.ch, OFF_RootObjectBase_displayName, nm, sizeof(nm))) strcpy_s(nm, "?");
                char wb[460];
                if (r.cape.ent && !r.cape.failed && !r.cape.grids.empty() && r.cape.grids[0].inited)
                {
                    const leaf::GridCloth& gc = r.cape.grids[0].cloth; const int gC = r.cape.grids[0].rig.cols, gR = r.cape.grids[0].rig.rows;
                    V3 top(0, 0, 0), hem(0, 0, 0);
                    for (int cc = 0; cc < gC; ++cc) { top = top + gc.Pos(0, cc); hem = hem + gc.Pos(gR - 1, cc); }
                    top = top * (1.0f / gC); hem = hem * (1.0f / gC);
                    float cDeg, cDir, cAg; Lean::Of(top, hem, dx, dz, cDeg, cDir, cAg);
                    _snprintf_s(wb, sizeof(wb), _TRUNCATE,
                        "wind check '%s': Kenshi wind %.2f m/s, storm x%.2f, toward %.0f deg (gust x%.2f, %s); push beads %.1f, cape %.1f (Wind catch %.2f); "
                        "beads lean %.1f deg toward %.0f (agreement %+.2f); cape hem lean %.1f deg toward %.0f (agreement %+.2f); wearer speed %.1f units/s",
                        nm, windSpeed / s_stormFactor, s_stormFactor, windDeg, gust, st.worldWind ? "outdoors" : "no world wind", sqrtf(gx * gx + gz * gz), sqrtf(cgx * cgx + cgz * cgz) * g_settings.capeWind,
                        g_settings.capeWind, bDeg, bDir, bAg, cDeg, cDir, cAg, sqrtf(r.motion.vx * r.motion.vx + r.motion.vz * r.motion.vz));
                }
                else
                    _snprintf_s(wb, sizeof(wb), _TRUNCATE,
                        "wind check '%s': Kenshi wind %.2f m/s, storm x%.2f, toward %.0f deg (gust x%.2f, %s); push beads %.1f; beads lean %.1f deg toward %.0f (agreement %+.2f); wearer speed %.1f units/s",
                        nm, windSpeed / s_stormFactor, s_stormFactor, windDeg, gust, st.worldWind ? "outdoors" : "no world wind", sqrtf(gx * gx + gz * gz), bDeg, bDir, bAg,
                        sqrtf(r.motion.vx * r.motion.vx + r.motion.vz * r.motion.vz));
                RLog(wb);
            }
        }

        if (g_settings.debugLog)
        {
            unsigned long long now = GetTickCount64();
            if (now - r.lastDebugLog >= 1000)
            {
                r.lastDebugLog = now;
                char name[128];
                if (!ReadKenshiStringMember(r.ch, OFF_RootObjectBase_displayName, name, sizeof(name))) strcpy_s(name, "?");
                V3 b1 = r.chain.Pos(1);
                Ogre::Entity* e0 = r.ents.empty() ? NULL : r.ents[0];
                Ogre::Entity* body = ap->getBody();
                char b[600];
                _snprintf_s(b, sizeof(b), _TRUNCATE,
                    "dbg '%s' node=(%.2f,%.2f,%.2f) hip=(%.2f,%.2f,%.2f) bead1=(%.2f,%.2f,%.2f) worldPerModel=%.4f"
                    " | bead vis=0x%08X rq=%u visible=%d | body vis=0x%08X rq=%u",
                    name, m2w.p.x, m2w.p.y, m2w.p.z, hip.x, hip.y, hip.z, b1.x, b1.y, b1.z, worldPerModel,
                    e0 ? (unsigned)e0->getVisibilityFlags() : 0u, e0 ? (unsigned)e0->getRenderQueueGroup() : 0u,
                    e0 ? (int)e0->getVisible() : -1,
                    body ? (unsigned)body->getVisibilityFlags() : 0u, body ? (unsigned)body->getRenderQueueGroup() : 0u);
                RLog(b);

                // Every pelvis source, relative to the character node, so we can see which ones are sane.
                {
                    Ogre::Vector3 c[BONE_SOURCE_COUNT];
                    for (int s = 0; s < BONE_SOURCE_COUNT; ++s) c[s] = BoneWorld(r, ap, m2w, s, s_pelvisName, r.bones.pelvis) - m2w.p;
                    Ogre::Vector3 sk = m2w(SkinPoint(r.bones.pelvis, Ogre::Vector3(1.35f, 10.80f, -0.85f))) - m2w.p;   // the old v0.2 hang point
                    _snprintf_s(b, sizeof(b), _TRUNCATE,
                        "dbg pelvis-node: charWorld=(%.2f,%.2f,%.2f) apRaw=(%.2f,%.2f,%.2f) apModel=(%.2f,%.2f,%.2f) derived=(%.2f,%.2f,%.2f)"
                        " oldSkin=(%.2f,%.2f,%.2f) | using %s | hip-node=(%.2f,%.2f,%.2f) terrain=%.2f feet=%.2f",
                        c[0].x, c[0].y, c[0].z, c[1].x, c[1].y, c[1].z, c[2].x, c[2].y, c[2].z, c[3].x, c[3].y, c[3].z,
                        sk.x, sk.y, sk.z, BoneSourceName(r.boneSource),
                        hip.x - m2w.p.x, hip.y - m2w.p.y, hip.z - m2w.p.z, terrainY, feetY);
                    RLog(b);
                }

                {
                    char rads[200]; int w = 0; rads[0] = 0;
                    for (int i = 0; i < r.numCaps && w < (int)sizeof(rads) - 8; ++i)
                        w += _snprintf_s(rads + w, sizeof(rads) - w, _TRUNCATE, "%s%.2f", i ? "," : "", r.caps[i].r / worldPerModel);
                    _snprintf_s(b, sizeof(b), _TRUNCATE,
                        "dbg body: race=%.2f bulk body=%.2f shirt=%.2f legs=%.2f boots=%.2f pack=%d | %d capsules r=[%s] (torso,pelvis,thighs,calves,arms,pack)",
                        r.raceScale, r.bulk.body, r.bulk.shirt, r.bulk.legs, r.bulk.boots, (int)r.bulk.pack, r.numCaps, rads);
                    RLog(b);
                }
                for (int v = 0; v < FLAP_VARIANTS; ++v)
                {
                    Flap& f = r.flaps[v];
                    if (!f.ent) continue;
                    Ogre::OldSkeletonInstance* fsk = EntitySkeleton(f.ent);
                    // Is the pose applied? The bottom bone's position (skeleton space) should swing
                    // sideways from second to second. Whether the MESH bends is only visible on video.
                    Ogre::Vector3 bp = f.bones[FLAP_BONES - 1] ? f.bones[FLAP_BONES - 1]->_getDerivedPosition() : Ogre::Vector3::ZERO;
                    _snprintf_s(b, sizeof(b), _TRUNCATE,
                        "dbg flap %c: hwSkin=%d skelAnimated=%d bone1Manual=%d bottomBone=(%.2f,%.2f,%.2f)",
                        'A' + v, (int)f.ent->isHardwareAnimationEnabled(), (int)f.ent->_isSkeletonAnimated(),
                        (fsk && f.bones[1]) ? (int)f.bones[1]->isManuallyControlled() : -1, bp.x, bp.y, bp.z);
                    RLog(b);
                }

                // Scene layout: Ogre root vs Kenshi's root, floating origin, camera, and where bead 1 really is.
                Ogre::SceneNode* smRoot = r.sm->getRootSceneNode();
                Renderer* rend = au ? au->render : NULL;
                Ogre::SceneNode* kRoot = rend ? rend->getRootSceneNode() : NULL;
                Ogre::Vector3 smRootP = smRoot->_getDerivedPositionUpdated();
                Ogre::Vector3 kRootP  = kRoot ? kRoot->_getDerivedPositionUpdated() : Ogre::Vector3::ZERO;
                Ogre::Vector3 origin  = rend ? rend->getSceneRelativeOrigin() : Ogre::Vector3::ZERO;
                Ogre::Camera* cam = rend ? rend->getCamera() : NULL;
                Ogre::Vector3 camP = cam ? cam->getDerivedPosition() : Ogre::Vector3::ZERO;
                const char* parentIs = (r.space == smRoot) ? "ogreRoot" : (r.space == kRoot) ? "kenshiRoot" : "other";
                Ogre::Vector3 n0 = r.nodes[0]->_getDerivedPositionUpdated();
                Ogre::Aabb bb = e0 ? e0->getWorldAabbUpdated() : Ogre::Aabb();
                _snprintf_s(b, sizeof(b), _TRUNCATE,
                    "dbg scene: sameSM=%d charParent=%s spaceP=(%.2f,%.2f,%.2f) ogreRoot=(%.2f,%.2f,%.2f) kenshiRoot=(%.2f,%.2f,%.2f)"
                    " origin=(%.1f,%.1f,%.1f) cam=(%.2f,%.2f,%.2f) bead1node=(%.2f,%.2f,%.2f) bead1aabb c=(%.2f,%.2f,%.2f) h=(%.3f,%.3f,%.3f)",
                    (rend && rend->getSceneManager() == r.sm) ? 1 : 0, parentIs, spP.x, spP.y, spP.z,
                    smRootP.x, smRootP.y, smRootP.z, kRootP.x, kRootP.y, kRootP.z, origin.x, origin.y, origin.z,
                    camP.x, camP.y, camP.z, n0.x, n0.y, n0.z,
                    bb.mCenter.x, bb.mCenter.y, bb.mCenter.z, bb.mHalfSize.x, bb.mHalfSize.y, bb.mHalfSize.z);
                RLog(b);
            }
        }
    }

    // C++ exceptions (Ogre throws e.g. when a mesh file is missing) are caught here...
    int TryUpdateRig(Rig& r, float dt)
    {
        try { UpdateRig(r, dt); return 0; }
        catch (const Ogre::Exception& e)
        {
            char b[512]; _snprintf_s(b, sizeof(b), _TRUNCATE, "Ogre error: %s", e.getFullDescription().c_str());
            RErr(b); return -1;
        }
        catch (...) { RErr("unknown C++ exception in chain update"); return -1; }
    }

    // ...and hardware faults (bad pointers) here. Separate functions: MSVC forbids
    // mixing try/catch and __try/__except in one function.
    int SafeUpdateRig(Rig& r, float dt)
    {
        __try { return TryUpdateRig(r, dt); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    int SafeDestroyVisuals(Rig& r)
    {
        __try { DestroyVisuals(r); return 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    // True if every bead node is still a child of r.space. Only compares pointers, so it is
    // safe even if the nodes were already freed by a scene clear.
    bool VisualsStillInScene(Rig& r)
    {
        if (!r.sm || !r.space || r.nodes.empty()) return false;
        if (r.space != r.sm->getRootSceneNode()) return false;   // only trust the root, which outlives loads
        size_t found = 0, n = r.space->numChildren();
        for (size_t c = 0; c < n && found < r.nodes.size(); ++c)
        {
            Ogre::Node* child = r.space->getChild(c);
            for (size_t k = 0; k < r.nodes.size(); ++k) if (child == r.nodes[k]) { ++found; break; }
        }
        return found == r.nodes.size();
    }

    int SafeVisualsStillInScene(Rig& r)
    {
        __try { return VisualsStillInScene(r) ? 1 : 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    // A rig that faulted is not rebuilt for a while (it used to be rebuilt every 0.5 s forever).
    struct Cooldown { Character* ch; unsigned long long until; };
    std::vector<Cooldown> s_cooldowns;
    const unsigned long long RIG_FAULT_COOLDOWN_MS = 10000ULL;

    bool InCooldown(Character* c, unsigned long long now)
    {
        for (size_t i = s_cooldowns.size(); i-- > 0; )
        {
            if (now >= s_cooldowns[i].until) { s_cooldowns.erase(s_cooldowns.begin() + i); continue; }
            if (s_cooldowns[i].ch == c) return true;
        }
        return false;
    }

    void RemoveRig(size_t idx, bool destroyVisuals)
    {
        Rig* r = s_rigs[idx];
        if (r->broken)
        {
            Cooldown cd = { r->ch, GetTickCount64() + RIG_FAULT_COOLDOWN_MS };
            s_cooldowns.push_back(cd);
        }
        if (destroyVisuals && SafeDestroyVisuals(*r) < 0) RErr("fault while removing a chain (ignored)");
        delete r;
        s_rigs.erase(s_rigs.begin() + idx);
    }

    int FindRig(Character* c)
    {
        for (size_t i = 0; i < s_rigs.size(); ++i) if (s_rigs[i]->ch == c) return (int)i;
        return -1;
    }

    // ------------------------------------------------------------ auto-cloth step 2: loose-region scan
    // ClothScan=1 (MCM "Show loose cloth parts"): for the player's own characters (nearest few to the
    // camera), read every worn mesh's file (F39) and mark the vertices that sit well outside the bare
    // body in the mesh's bind pose: coat tails, cape and cloak hems, skirt flaps. Every slot counts
    // except head, hair, beard and weapons (belt- and backpack-slot cloaks included). The marked
    // vertices are drawn as dots, skinned with their own bone weights, so they ride on the garment.
    // No bead wearer needed. Logged once per outfit: "cloth scan '<name>': <mesh> (<slot>) ...".
    enum { CLOTH_MAX_CHARS = 6, CLOTH_KEEP_CHARS = 9, CLOTH_DOTS_PER_CHAR = 140, CLOTH_SCAN_MS = 1000 };

    struct ClothDot { Ogre::OldBone* bone[4]; float w[4]; Ogre::Vector3 v; };

    // Auto-cloth steps 3+4 (ClothCopy): LEAF's own entity of a worn garment, posed from the body's
    // skeleton every frame, while the original is hidden every frame (Kenshi re-shows it, F40).
    // Route A for in-game cloth (findings F51): the copy is built from a CLONE of the worn mesh, whose vertex
    // buffers belong to it alone, and LEAF writes vertex positions into them. Wobble test: the part below the
    // hips waves back and forth. Raw offsets below were read from Kenshi's OgreMain (disassembly, 2026-10-30).
    struct WobbleBuf
    {
        void* buf;                         // Ogre::HardwareVertexBuffer* holding the positions
        size_t vsize, posOff, count;       // bytes per vertex, offset of the float3 position, vertices
        std::vector<float> bind;           // the original positions (xyz per vertex)
        std::vector<unsigned char> raw;    // the whole original buffer (every frame: copy, edit positions, write all)
        void* binding; void* mgr;          // VertexBufferBinding and HardwareBufferManager of this vertex data
        unsigned short source;             // binding index of the position buffer
        bool dynamic;                      // swapped to LEAF's own dynamic buffer (in-place writes failed)
        int sub;                           // the submesh this buffer belongs to
        size_t normOff; bool hasNorm;      // the normal, when it lives in the same buffer (Kenshi armour: position + normal in stream 0)
        leaf::VrMesh vr; int vrState;      // ClothWobble=2 (vertex route, F95): rest data + weights from the .mesh file; 0 not built, 1 ok, -1 off
        std::shared_ptr<leaf::acv::Cloth> acv;              // VertexClothSim=1: the cloth (AutoClothVertex.cpp), built on first use
        std::vector<unsigned char> acvImg; std::vector<float> acvRest, acvRestN;   // its buffer image (only cloth vertices change) and write-back
        WobbleBuf() : buf(NULL), vsize(0), posOff(0), count(0), binding(NULL), mgr(NULL), source(0), dynamic(false), sub(0), normOff(0), hasNorm(false), vrState(0) {}
    };
    static int s_copyChildNodes = 0;   // garment copies hung on a child of the character node (F125)
    struct GarmentCopy
    {
        Ogre::Entity* src;                 // Kenshi's worn entity (never destroyed by LEAF)
        Ogre::Entity* ent;                 // LEAF's copy
        Ogre::SceneNode* node;
        Ogre::OldSkeletonInstance* sk;     // the copy's own skeleton
        std::vector<Ogre::OldBone*> dst;   // copy bones driven by LEAF
        std::vector<Ogre::OldBone*> srcB;  // matching body bones
        std::vector<Ogre::OldBone*> srcP;  // body bone matching the copy bone's parent (NULL = root)
        std::vector<Ogre::OldBone*> dstP;  // the copy bone's own parent (NULL = root)
        bool shared;                       // shares the body's skeleton instance (method 0)
        Ogre::OldSkeletonInstance* bodySk; // the body skeleton the copy was built against
        Ogre::Entity* bodyEnt;             // and the body entity
        Ogre::SceneNode* host;             // the body's own node when attached like Kenshi's worn items (no own node)
        bool shown;                        // the copy is made visible only after its first pose
        bool guardHidLogged, guardEmptyLogged; unsigned long long guardNext;   // copy guard (PARA 2026-12-11): logged once each; next check
        int checks;                        // pose checks logged so far
        int lastLocals;                    // posing method of the last check (-1 = none yet)
        unsigned long long nextCheck;      // GetTickCount64 of the next pose check
        char who[64];                      // character name (for the retire/destroy log lines)
        char mesh[96];                     // worn mesh name
        // draw gap (2026-11-01, automated test runs): weapon-holder bones (names with "Prop") are left out: Kenshi moves them
        // for weapons, no cloth hangs on them, and in fights they made every window FAIL. Built once from the body bones.
        std::vector<unsigned char> gapSkip; std::vector<std::string> gapNames; std::vector<float> gapW; float gapWorstDist, drawBoneMax; bool gapMaskDone; int gapWorstBone, drawMaxBone, gapBonesUsed;
        std::vector<WobbleBuf> wobble;     // ClothWobble: position buffers of the cloned mesh (empty = off)
        int wobbleFrames;                  // frames written (logged once)
        int matCopy;                       // body-matrix copy: 0 unknown, 1 on (same skeleton), -1 off (other skeleton)
        unsigned long long idleNext;       // next idle check (GetTickCount64)
        unsigned int idleMatHash, idleBoneHash;   // body GPU matrices / body bone locals at the last idle check
        unsigned int idleWorldHash;               // body WORLD matrices (Entity +0x270, what SubEntity::getWorldTransforms hands the GPU)
        std::vector<unsigned char> wobbleScratch;   // per-frame buffer image
        // draw check (method 1): did _updateAnimation really rewrite the copy's GPU matrices (+0x270) this frame, and how
        // far is the copy's drawn bone position from the body's (both as drawn LAST frame: independent sources)
        unsigned long long drawNext;
        int drawFrames, drawRebuilt;
        float drawMax, drawSum;
        unsigned int drawBodyHash; int drawBodyMoved, drawFollowed, drawBodyStill;   // v2: only frames where the body was redrawn count
        void* acb;                                  // AutoClothRoute=bones: the rig's per-copy driver (acbp::Attach), NULL = plain copy
        // PackSway=1: this copy is a rigid backpack whose main bone LEAF tilts (src/PackSway.h); never auto-rigged
        int armCls, armMat;                         // armour class / material of the worn item (-1 unknown; AutoClothTuning.h)
        bool isPack; bool packWhy; leaf::pack::Rig packRig; leaf::pack::State packS;
        bool isHead;                                // HeadTails=1: headwear whose tails are rigged (HeadTails.h); copied ONLY through its tail rig
        bool isStrips;                              // class-kept armour: copied ONLY through its strips-only rig (KIND_STRIPS)
        bool isCloak;                               // leaf.json "cloak": true -> forceSheet whole-garment cloak + cape-level hem flutter
        leaf::pack::WorldTrack packW; unsigned long long packLogNext; long packFaults;   // packW: the pivot's world motion (PackSway.h StepWorld)
        float packLastTilt;                         // the last 5 s's largest tilt (degrees), for the window's "Moving now"
        GarmentCopy() : acb(NULL), armCls(-1), armMat(-1), isPack(false), packWhy(false), isHead(false), isStrips(false), isCloak(false), packLogNext(0), packFaults(0), packLastTilt(0.0f), drawNext(0), drawFrames(0), drawRebuilt(0), drawMax(0.0f), drawSum(0.0f), drawBodyHash(0), drawBodyMoved(0), drawFollowed(0), drawBodyStill(0), wobbleFrames(0), gapMaskDone(false), gapWorstBone(-1), drawMaxBone(-1), gapBonesUsed(-1), gapWorstDist(0.0f), drawBoneMax(0.0f), matCopy(0), idleNext(0), idleMatHash(0), idleBoneHash(0), idleWorldHash(0), src(NULL), ent(NULL), node(NULL), sk(NULL), shared(false), bodySk(NULL), bodyEnt(NULL), host(NULL), shown(false), guardHidLogged(false), guardEmptyLogged(false), guardNext(0), checks(0), lastLocals(-1), nextCheck(0) { who[0] = 0; mesh[0] = 0; bodyMesh[0] = 0; }
        char bodyMesh[96];                 // the body's mesh name (vertex cloth: skeleton, colliders, body distance)
    };

    struct ClothScan
    {
        Character* ch;
        unsigned int sig;                 // AttachedSig of the outfit that was analysed
        Ogre::OldSkeletonInstance* skel;
        std::vector<ClothDot> dots;
        std::vector<Ogre::SceneNode*> nodes;
        std::vector<Ogre::Entity*> ents;
        Ogre::SceneNode* space;
        Ogre::SceneManager* sm;
        bool seen;                        // still selected at the last scan
        unsigned long long lastNear;      // GetTickCount64 when it was last among the nearest CLOTH_KEEP_CHARS
        bool nodeNoted;                   // logged once: the body hangs on another node
        unsigned long long upSince;       // GetTickCount64 until which no copies are made (down/ragdoll + 3 s)
        std::vector<Ogre::Entity*> copyWanted;   // worn entities with enough loose parts to copy (ClothCopy)
        std::vector<GarmentCopy> copies;
        std::vector<Ogre::Entity*> copyFailed;   // never retried for this outfit
        struct PackWant { Ogre::Entity* e; leaf::pack::Rig rig; };
        std::vector<PackWant> packs;             // PackSway=1: worn rigid backpacks to copy and sway (also in copyWanted)
        const leaf::pack::Rig* PackFor(const Ogre::Entity* e) const { for (size_t i = 0; i < packs.size(); ++i) if (packs[i].e == e) return &packs[i].rig; return NULL; }
        std::vector<Ogre::Entity*> heads;        // HeadTails=1: worn headwear with tails to rig (also in copyWanted)
        std::vector<leaf::decide::PackCap> packCaps; const Ogre::Entity* packCapsOf;   // ClothOverPacks: the worn pack's bag (bind space)
        void* wAe[2]; void* wEnt[2]; bool wBox[2]; float wMin[2][3], wMax[2][3]; int wLogs[2];   // ClothOverWeapons: back / hip slot cache
        bool IsHead(const Ogre::Entity* e) const { for (size_t i = 0; i < heads.size(); ++i) if (heads[i] == e) return true; return false; }
        std::vector<Ogre::Entity*> strips;       // armour the class rule keeps still: copied ONLY through a strips-only rig (KIND_STRIPS, 2026-11-21)
        bool IsStrips(const Ogre::Entity* e) const { for (size_t i = 0; i < strips.size(); ++i) if (strips[i] == e) return true; return false; }
        std::vector<Ogre::Entity*> cloaks;       // leaf.json "cloak": true -> forceSheet whole-garment draped cloak (2026-11-24 parity)
        bool IsCloak(const Ogre::Entity* e) const { for (size_t i = 0; i < cloaks.size(); ++i) if (cloaks[i] == e) return true; return false; }
        // leaf.json "pin" / "wrap" (auto-rig v2, 2026-12-01): per worn entity, (pin mode 0..3, wrap); none = the legacy rules
        std::map<const Ogre::Entity*, std::pair<int, bool> > rigOpts;
        std::pair<int, bool> RigOpts(const Ogre::Entity* e) const { std::map<const Ogre::Entity*, std::pair<int, bool> >::const_iterator it = rigOpts.find(e); return it == rigOpts.end() ? std::make_pair(0, false) : it->second; }
        std::map<const Ogre::Entity*, std::pair<int, int> > armour;   // worn entity -> (armour class, material), -1 = unknown
        // chest spring (ChestJiggle.h, 2026-11-15): the body skeleton's L / R Boob bones, made manually controlled while it runs
        int copyFaults;                          // garment-copy faults on this character (the outfit is re-read after the first 3)
        // worn items that get no moving copy, and why (the window's "Moving now" list; PARA 2026-12-10: armour "missing from the
        // list"). reason: KEPT_* below. Pointers are only compared with copies' src, never read.
        struct Kept { const Ogre::Entity* e; std::string mesh; int reason; bool pack; };
        std::vector<Kept> kept;
        void Keep(const Ogre::Entity* e, const std::string& mesh, int reason, bool pack) { Kept k; k.e = e; k.mesh = mesh; k.reason = reason; k.pack = pack; kept.push_back(k); }
        int chestCls, chestMat;                  // the chest armour's class / material (body + shirt slots, the heavier), -1 = none
        int chestPctLogged;                      // the chest spring's armour share last logged (-1 = never)
        Ogre::OldSkeletonInstance* chestSk;      // the skeleton the bones below belong to (NULL = not set up)
        int chestState;                          // 0 not looked at, 1 running, -1 this skeleton has no chest bones
        Ogre::OldBone* chestBone[2]; Ogre::OldBone* chestSpine;
        Ogre::Vector3 chestInit[2];              // the bones' bind positions in Spine2's space
        Ogre::Quaternion chestInitQ[2];          // ... bind orientations and scales: written back every frame (PARA 2026-12-10, see ChestFrame)
        Ogre::Vector3 chestInitS[2];
        float chestUp[3], chestIn[3];            // Spine2-space axes: up the body / into the ribcage
        leaf::chest::Side chestSide[2];
        ClothScan() : ch(NULL), sig(0xFFFFFFFFu), skel(NULL), space(NULL), sm(NULL), seen(false), lastNear(0), nodeNoted(false), upSince(0),
                      packCapsOf(NULL), copyFaults(0), chestCls(-1), chestMat(-1), chestPctLogged(-1), chestSk(NULL), chestState(0), chestSpine(NULL) { for (int i = 0; i < 2; ++i) { wAe[i] = wEnt[i] = NULL; wBox[i] = false; wLogs[i] = 0; }  chestBone[0] = chestBone[1] = NULL; for (int i = 0; i < 2; ++i) { chestInit[i] = Ogre::Vector3::ZERO; chestInitQ[i] = Ogre::Quaternion::IDENTITY; chestInitS[i] = Ogre::Vector3::UNIT_SCALE; } for (int i = 0; i < 3; ++i) chestUp[i] = chestIn[i] = 0.0f; }
    };
    static std::vector<ClothScan*> s_cloth;
    // copy guard (PARA 2026-12-11, packs gone on Copy method 1 next to Hide your helmet / AttachmentOptimization): a copy takes the
    // worn item's material and visibility flags when it is made; another plugin that hid or swapped the item at that moment would
    // leave an invisible copy (the original hidden by LEAF). Counted for the 5 s line in CopyGuardLog.
    static long s_guardFlagsFixed = 0, s_guardMatDiff = 0, s_guardHidden = 0, s_guardEmpty = 0; static unsigned long long s_guardLogAt = 0;
    static std::set<std::string> s_guardMatLogged;   // one material line per worn mesh per session
    static void CopyGuardLog()
    {
        const unsigned long long now = GetTickCount64();
        if (now - s_guardLogAt < 5000) return;
        s_guardLogAt = now;
        if (!s_guardFlagsFixed && !s_guardMatDiff && !s_guardHidden && !s_guardEmpty) return;
        char b[300]; _snprintf_s(b, sizeof(b), _TRUNCATE, "copy guard (5 s): visibility flags fixed %ld, materials not the mesh's own %ld, copies found hidden by someone else %ld, copies drawing nothing %ld",
                                 s_guardFlagsFixed, s_guardMatDiff, s_guardHidden, s_guardEmpty);
        RLog(b);
        s_guardFlagsFixed = s_guardMatDiff = s_guardHidden = s_guardEmpty = 0;
    }
    static unsigned long long s_lastClothScan = 0;
    static unsigned long long s_meshCacheBytes = 0;   // memory held by the parsed meshes (MemLog)
    static std::map<std::string, MeshFileData*> s_meshCache;   // parsed .mesh files, by name (emptied when full: TrimMeshCache)

    // PARA's report (2026-12-10: modded armour and backpacks "often" not picked up, and it never comes right): the cache took at
    // most 400 meshes, then answered "unreadable" for every NEW mesh and kept that answer for the session; a read that failed once
    // (e.g. while the game was still indexing a mod's folder) was never tried again. Now: a cap-full cache is emptied at the next
    // scan tick (TrimMeshCache, when no caller holds a pointer), and a failed read is retried after 30 s, up to 3 times.
    static std::map<std::string, std::pair<unsigned long long, int> > s_meshFail;   // name -> (when it failed, tries)
    static const size_t MESH_CACHE_MAX = 400;
    static const unsigned long long MESH_CACHE_MAX_BYTES = 160ULL * 1024ULL * 1024ULL;
    static void FreeMeshCacheEntry(MeshFileData* m) { delete m; }
    static void TrimMeshCache()
    {   // only from the scan tick's start: every CachedMeshFile caller uses its pointer within one call, none keeps it
        if (s_meshCache.size() < MESH_CACHE_MAX && s_meshCacheBytes < MESH_CACHE_MAX_BYTES) return;
        const size_t n = s_meshCache.size(); const unsigned long long mb = s_meshCacheBytes / (1024ULL * 1024ULL);
        for (std::map<std::string, MeshFileData*>::iterator it = s_meshCache.begin(); it != s_meshCache.end(); ++it) FreeMeshCacheEntry(it->second);
        s_meshCache.clear(); s_meshCacheBytes = 0;
        char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "mesh cache: full (%u meshes, %llu MB) - emptied; worn meshes are read again as needed", (unsigned)n, mb);
        RLog(b);
    }
    static const MeshFileData* CachedMeshFile(const std::string& name)
    {
        std::map<std::string, MeshFileData*>::iterator it = s_meshCache.find(name);
        if (it != s_meshCache.end()) return it->second;
        const unsigned long long now = GetTickCount64();
        std::map<std::string, std::pair<unsigned long long, int> >::iterator f = s_meshFail.find(name);
        if (f != s_meshFail.end() && (f->second.second >= 3 || now - f->second.first < 30000)) return NULL;   // failed lately / 3 times
        MeshFileData* m = NULL;
        std::vector<unsigned char> bytes;
        const int rr = SafeReadResourceBytes(name, bytes);
        if (rr == 1 && !bytes.empty())
        {
            m = new MeshFileData();
            if (!ParseMeshFile(&bytes[0], bytes.size(), *m)) { delete m; m = NULL; }
        }
        if (!m)
        {   // not cached: a later call may try again (30 s apart, 3 tries); the reason is logged once per try
            std::pair<unsigned long long, int>& fr = s_meshFail[name]; fr.first = now; ++fr.second;
            char b[400]; _snprintf_s(b, sizeof(b), _TRUNCATE, "mesh file '%s': %s (try %d of 3%s)", name.c_str(),
                rr == 1 && !bytes.empty() ? "parse failed" : (rr < 0 ? "FAULT reading it" : "not found in the game's resources"), fr.second, fr.second < 3 ? ", again in 30 s" : ", given up for this session");
            RLog(b);
            return NULL;
        }
        s_meshFail.erase(name);
        s_meshCache[name] = m;
        for (size_t si = 0; si < m->subs.size(); ++si)
        {
            const MeshSubData& s = m->subs[si];
            s_meshCacheBytes += s.positions.capacity() * sizeof(float) + s.normals.capacity() * sizeof(float)
                              + s.uvs.capacity() * sizeof(float) + s.indices.capacity() * sizeof(unsigned int)
                              + s.weights.capacity() * sizeof(MeshVertexBoneWeight);
        }
        return m;
    }

    // cloth cares about every slot except these
    static bool ClothIgnoresSlot(const char* slot)
    {
        char l[40]; int i = 0;
        for (; slot[i] && i < 39; ++i) l[i] = (char)tolower((unsigned char)slot[i]);
        l[i] = 0;
        return strstr(l, "hat") || strstr(l, "hair") || strstr(l, "beard") || strstr(l, "eye") ||
               strstr(l, "weapon") || strstr(l, "head") || strstr(l, "limb");   // limbN = prosthetic limbs (part of the body)
    }

    // extra names for slotless attachments (the slot words above apply too)
    static bool ClothIgnoresName(const char* mesh)
    {
        char l[128]; int i = 0;
        for (; mesh[i] && i < 127; ++i) l[i] = (char)tolower((unsigned char)mesh[i]);
        l[i] = 0;
        return strstr(l, "moustache") || strstr(l, "mustache") || strstr(l, "brow") || strstr(l, "robot") ||
               strstr(l, "prosthetic") || strstr(l, "skeleton_arm") || strstr(l, "skeleton_leg");
    }

    // Armour class of the item worn in a slot (auto-cloth feel by class, AutoClothTuning.h). Slot names as SafeMapSlots
    // gives them -> Kenshi's AttachSlot (gamedata "slot": the Dustcoat 5 = body, the Armoured Rag Skirt 6 = legs).
    static int AttachSlotFromName(const char* slot)
    {
        char l[48]; int i = 0;
        for (; slot[i] && i < 47; ++i) l[i] = (char)tolower((unsigned char)slot[i]);
        l[i] = 0;
        if (strstr(l, "backpack")) return ATTACH_BACKPACK;
        if (!strcmp(l, "armour") || !strcmp(l, "armor") || !strcmp(l, "body")) return ATTACH_BODY;
        if (!strcmp(l, "legs")) return ATTACH_LEGS;
        if (!strcmp(l, "shirt")) return ATTACH_SHIRT;
        if (!strcmp(l, "boots")) return ATTACH_BOOTS;
        if (!strcmp(l, "belt")) return ATTACH_BELT;
        if (!strcmp(l, "head") || !strcmp(l, "hat")) return ATTACH_HAT;
        if (!strcmp(l, "gloves")) return ATTACH_GLOVES;
        if (!strcmp(l, "neck")) return ATTACH_NECK;
        return -1;
    }
    // 1 read, 0 not armour / empty slot, -1 fault, -2 values out of range (KenshiLib member offsets: Armour +0x240 class,
    // +0x23C material; checked against the item data, AutoClothTuning.h). Armour derives from Item alone: isArmour() must
    // return the same address, else the vtable call went somewhere else (F32 lesson) and nothing is trusted.
    static int SafeReadArmourClass(Character* c, int slot, int& cls, int& mat, float& kg)
    {
        cls = -1; mat = -1; kg = -1.0f;
        if (!c || slot < 0) return 0;
        __try
        {
            Inventory* inv = c->getInventory();
            if (!inv) return 0;
            InventorySection* s = inv->getSectionOfType((AttachSlot)slot);
            if (!s) return 0;
            Item* it = s->getItem();
            if (!it) it = s->getItemAt(0, 0);
            if (!it) return 0;
            Armour* a = it->isArmour();
            if (!a || (void*)a != (void*)it) return 0;
            const int cv = *(const int*)((const char*)a + 0x240), mv = *(const int*)((const char*)a + 0x23C);
            kg = it->getItemWeightSingle();
            if (cv < 0 || cv > 3 || mv < 0 || mv > 3) { cls = cv; mat = mv; return -2; }
            cls = cv; mat = mv;
            return 1;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    enum { KEPT_RIGID = 1, KEPT_TIGHT, KEPT_JSON, KEPT_UNREAD, KEPT_MEDIUM, KEPT_HEAVY, KEPT_PLATE, KEPT_RULED };
    // PackSway: a rigid accessory worn in the backpack slot, or a slotless one named like a pack or bag
    static bool IsPackItem(const char* slot, const char* mesh)
    {
        char l[160]; int i = 0;
        for (; slot[i] && i < 40; ++i) l[i] = (char)tolower((unsigned char)slot[i]);
        l[i] = 0;
        if (strstr(l, "backpack")) return true;
        // the name counts whatever the slot (PARA 2026-12-10, backpacks not picked up: the slot map can name a worn pack's slot
        // wrongly, e.g. "shirt", when a mod's item record is laid out differently; F-note in the hull fit). Only RIGID items get
        // here, so a coat or trousers with "bag" in the name never do. More pack words for modded packs.
        for (i = 0; mesh[i] && i < 159; ++i) l[i] = (char)tolower((unsigned char)mesh[i]);
        l[i] = 0;
        return strstr(l, "backpack") || strstr(l, "_pack") || strstr(l, "pack_") || strstr(l, "bag") || strstr(l, "rucksack") || strstr(l, "satchel")
            || strstr(l, "knapsack") || strstr(l, "haversack");
    }

    static void DestroyClothVisuals(ClothScan& c)
    {
        if (!c.sm) return;
        for (size_t i = 0; i < c.ents.size(); ++i) c.sm->destroyEntity(c.ents[i]);
        for (size_t i = 0; i < c.nodes.size(); ++i) c.sm->destroySceneNode(c.nodes[i]);
        c.ents.clear(); c.nodes.clear();
    }
    static int SafeDestroyClothVisuals(ClothScan& c)
    {
        __try { DestroyClothVisuals(c); return 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    // bare-body capsules in the skeleton's BIND pose (model space), the same shapes as BuildBodyCapsules
    struct BindCap { Ogre::Vector3 a, b; float r; };
    static int BindBodyCaps(Ogre::OldSkeletonInstance* sk, BindCap* out, float& race, float& pelvisY)
    {
        Ogre::Vector3 P[BB_COUNT]; bool have[BB_COUNT];
        for (int i = 0; i < BB_COUNT; ++i)
        {
            Ogre::OldBone* b = FindBone(sk, BODY_BONE_NAMES[i]);
            have[i] = b != NULL;
            // bind position = -bindInversePosition, in Kenshi's convention (MeshDataLookup::init uses
            // local = invQ * (v + invP), so the bone's origin is v = -invP; F33). Read through the EXPORTED
            // getter: the inline header one read garbage (race 0.5, everything "loose", F42).
            P[i] = (have[i] && ResolveBindPose()) ? -s_bindInvPos(b) : Ogre::Vector3::ZERO;
            if (!ResolveBindPose()) have[i] = false;
        }
        race = 1.0f;
        if (have[BB_LTHIGH] && have[BB_LCALF]) race = (P[BB_LCALF] - P[BB_LTHIGH]).length() / HUMAN_THIGH_LENGTH;
        if (!(race > 0.5f)) race = 0.5f; if (race > 2.0f) race = 2.0f;
        pelvisY = have[BB_PELVIS] ? P[BB_PELVIS].y : HUMAN_PELVIS_HEIGHT * race;
        const float s = race, leg = g_settings.thighRadius;
        int n = 0;
        struct Add { static void C(BindCap* o, int& n, bool ok, const Ogre::Vector3& a, const Ogre::Vector3& b, float r)
            { if (ok && n < 16) { o[n].a = a; o[n].b = b; o[n].r = r; ++n; } } };
        if (have[BB_SPINE1] && have[BB_SPINE2] && have[BB_NECK])
            Add::C(out, n, true, P[BB_SPINE1], P[BB_SPINE2] + (P[BB_NECK] - P[BB_SPINE2]) * TORSO_TOP_T, R_TORSO * s);
        Add::C(out, n, have[BB_LTHIGH] && have[BB_RTHIGH], P[BB_LTHIGH], P[BB_RTHIGH], R_PELVIS * s);
        Add::C(out, n, have[BB_LTHIGH] && have[BB_LCALF], P[BB_LTHIGH], P[BB_LCALF], leg * s);
        Add::C(out, n, have[BB_RTHIGH] && have[BB_RCALF], P[BB_RTHIGH], P[BB_RCALF], leg * s);
        Add::C(out, n, have[BB_LCALF] && have[BB_LFOOT], P[BB_LCALF], P[BB_LFOOT], R_CALF * s);
        Add::C(out, n, have[BB_RCALF] && have[BB_RFOOT], P[BB_RCALF], P[BB_RFOOT], R_CALF * s);
        Add::C(out, n, have[BB_LUPPER] && have[BB_LFORE], P[BB_LUPPER], P[BB_LFORE], R_UPPERARM * s);
        Add::C(out, n, have[BB_RUPPER] && have[BB_RFORE], P[BB_RUPPER], P[BB_RFORE], R_UPPERARM * s);
        Add::C(out, n, have[BB_LFORE] && have[BB_LHAND], P[BB_LFORE], P[BB_LHAND], R_FOREARM * s);
        Add::C(out, n, have[BB_RFORE] && have[BB_RHAND], P[BB_RFORE], P[BB_RHAND], R_FOREARM * s);
        // feet (foot -> toe): without them every sandal and boot counted as loose (22:25 log)
        for (int side = 0; side < 2; ++side)
        {
            Ogre::OldBone* toe = FindBone(sk, side ? "Bip01 R Toe0" : "Bip01 L Toe0");
            const int foot = side ? BB_RFOOT : BB_LFOOT;
            if (toe && have[foot] && ResolveBindPose()) Add::C(out, n, true, P[foot], -s_bindInvPos(toe), R_CALF * 1.1f * s);
        }
        return n;
    }

    static bool HasLeafRigRule(const char* mesh);   // below, with the leaf.json rules
    static int LeafAutoClothRule(const char* mesh, char* from, size_t fromN);   // below: leaf::data::AutoClothRule for a worn mesh (the whitelist)
    static const leaf::data::ItemRule* LeafRuleFor(const char* mesh);           // below: full leaf.json ItemRule for feel / cloak overrides

    // Analyse one character's outfit: log loose counts per worn mesh and pick the dots.
    // the hat slot (Kenshi's AttachSlot 3; SafeMapSlots names it "hat" / "head"), never hair, beards or eyes
    static bool IsHeadwearSlot(const char* slot)
    {
        char l[40]; int i = 0;
        for (; slot[i] && i < 39; ++i) l[i] = (char)tolower((unsigned char)slot[i]);
        l[i] = 0;
        return (strstr(l, "hat") || strstr(l, "head")) && !strstr(l, "hair") && !strstr(l, "beard") && !strstr(l, "eye");
    }

    // HeadTails=1 (HeadTails.h, 2026-11-16, the user: "the hachigane on these test characters does nothing"): measure the worn
    // headwear's mesh against the body skeleton's skull; with at least one tail it is copied through the bone route, which rigs
    // the tails alone (LooseParams::headTails). Heavy items never move. Logs every decision (the rule must show when it fires).
    static void ConsiderHeadTails(ClothScan& c, Ogre::Entity* e, const char* slot, Ogre::OldSkeletonInstance* sk, const char* name, int& meshesLogged)
    {
        if (!g_settings.headTails || !g_settings.autoClothRoute || !g_settings.clothCopy || g_settings.clothCopyMethod != 1) return;
        char b[400];
        const std::string meshName = e->getMesh()->getName();
        if (HasLeafRigRule(meshName.c_str())) return;   // a hand-made rig (leaf.json) wins
        {
            int cls = -1, mat = -1; float kg = -1.0f;
            const int rr = SafeReadArmourClass(c.ch, ATTACH_HAT, cls, mat, kg);
            if (rr == 1 && cls >= leaf::acb::AC_MEDIUM)
            {
                if (meshesLogged++ < 12) { _snprintf_s(b, sizeof(b), _TRUNCATE, "head tails '%s': %s (slot %s) medium/heavy armour - kept still", name, meshName.c_str(), slot); RLog(b); }
                return;
            }
            if (rr == 1) c.armour[e] = std::make_pair(cls, mat);
        }
        Ogre::OldBone* hb = FindBone(sk, "Bip01 Head"); Ogre::OldBone* nb = FindBone(sk, "Bip01 HeadNub"); Ogre::OldBone* kb = FindBone(sk, "Bip01 Neck");
        if (!hb || !kb || !ResolveBindPose())
        {
            if (meshesLogged++ < 12) { _snprintf_s(b, sizeof(b), _TRUNCATE, "head tails '%s': %s - no head / neck bone in the skeleton, skipped", name, meshName.c_str()); RLog(b); }
            return;
        }
        const Ogre::Vector3 H = -s_bindInvPos(hb), K = -s_bindInvPos(kb), N = nb ? -s_bindInvPos(nb) : Ogre::Vector3::ZERO;
        const float head[3] = { H.x, H.y, H.z }, neck[3] = { K.x, K.y, K.z }, nub[3] = { N.x, N.y, N.z };
        const leaf::headtail::Skull skull = leaf::headtail::SkullFrom(head, nb ? nub : NULL, neck);
        const MeshFileData* m = CachedMeshFile(meshName);
        if (!m || !skull.ok)
        {
            if (meshesLogged++ < 12) { _snprintf_s(b, sizeof(b), _TRUNCATE, "head tails '%s': %s - %s, skipped", name, meshName.c_str(), !m ? "mesh file unreadable" : "skull not measurable"); RLog(b); }
            return;
        }
        int tails = 0, cand = 0, tailVerts = 0;
        for (size_t si = 0; si < m->subs.size(); ++si)
        {
            const MeshSubData& s = m->subs[si];
            if (s.positions.size() < (size_t)s.vertexCount * 3 || s.indices.size() < 3) continue;
            leaf::headtail::Found F;
            leaf::headtail::FindTails(skull, &s.positions[0], s.vertexCount, 3, &s.indices[0], s.indices.size() / 3, F);
            tails += (int)F.tails.size(); cand += F.candidates;
            for (size_t t = 0; t < F.tails.size(); ++t) tailVerts += (int)F.tails[t].verts.size();
        }
        if (meshesLogged++ < 12)
        {
            _snprintf_s(b, sizeof(b), _TRUNCATE, "head tails '%s': %s (slot %s) %d tail(s), %d vertices, of %d hanging group(s) (skull radius %.2f)%s",
                        name, meshName.c_str(), slot, tails, tailVerts, cand, skull.r, tails ? " - rigged: the tails swing, the band stays" : " - nothing hangs free, kept still");
            RLog(b);
        }
        if (!tails) return;
        c.heads.push_back(e);
        c.copyWanted.push_back(e);
    }

    static void AnalyseCloth(ClothScan& c, AppearanceBase* ap)
    {
        char b[600];
        char name[128];
        if (!ReadKenshiStringMember(c.ch, OFF_RootObjectBase_displayName, name, sizeof(name))) strcpy_s(name, "?");
        c.dots.clear();
        c.copyWanted.clear();
        c.copyFailed.clear();
        c.kept.clear();
        {   // the chest spring's armour (ChestByArmour, PARA 2026-12-10: "samurai armor chestplates ... move like rubber"): the heavier
            // of the body and shirt slots, read whenever the outfit changes
            int bc = -1, bm = -1, sc = -1, sm2 = -1; float kg = 0.0f;
            const int rb = SafeReadArmourClass(c.ch, ATTACH_BODY, bc, bm, kg), rs = SafeReadArmourClass(c.ch, ATTACH_SHIRT, sc, sm2, kg);
            if (rb != 1) { bc = -1; bm = -1; } if (rs != 1) { sc = -1; sm2 = -1; }
            const int rankB = bm == 3 ? 4 : bc, rankS = sm2 == 3 ? 4 : sc;
            if (rankB >= rankS) { c.chestCls = bc; c.chestMat = bm; } else { c.chestCls = sc; c.chestMat = sm2; }
        }
        c.packs.clear();
        c.heads.clear();
        c.strips.clear();
        c.cloaks.clear(); c.rigOpts.clear();
        c.packCaps.clear(); c.packCapsOf = NULL;
        c.armour.clear();
        Ogre::OldSkeletonInstance* sk = ap->getSkeleton();
        c.skel = sk;
        if (!sk) return;
        BindCap caps[16]; float race, pelvisY;
        const int nc = BindBodyCaps(sk, caps, race, pelvisY);
        if (nc < 4) { _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth scan '%s': body bones missing - skipped", name); RLog(b); return; }
        const float looseLow = g_settings.clothLoose * race, looseHigh = 1.6f * g_settings.clothLoose * race;
        const unsigned short nBones = sk->getNumBones();

        Ogre::Entity* body = ap->getBody();
        Ogre::SceneNode* cn = ap->getSceneNode();
        if (!cn) return;
        if (body)
        {
            // animals don't fit the human body model: skip them for now. Every humanoid race uses a
            // male/female skeleton (male_skeleton, female_skeleton, AOM_ANIMATION_male...); animals have their
            // own (dog, bull_bags, goat, pack_beast...). Bulls passed the old "dog" name test.
            std::string bn = body->getMesh()->getName();
            std::string sn = sk->getName();
            for (size_t q = 0; q < bn.size(); ++q) bn[q] = (char)tolower((unsigned char)bn[q]);
            for (size_t q = 0; q < sn.size(); ++q) sn[q] = (char)tolower((unsigned char)sn[q]);
            if (bn.find("dog") != std::string::npos || sn.find("male") == std::string::npos)
            {
                _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth scan '%s': animal body (%s, skeleton %s) - skipped", name, bn.c_str(), sn.c_str());
                RLog(b); return;
            }
        }
        Ogre::Entity* worn[32]; int nWorn = 0;
        Ogre::SceneNode::ObjectIterator it = cn->getAttachedObjectIterator();
        int g = 0;
        while (it.hasMoreElements() && g++ < 32 && nWorn < 32)
        {
            Ogre::MovableObject* mo = it.getNext();
            if (IsLeafCopy(mo)) continue;
            if (mo->getMovableType() == "Entity" && mo != body) worn[nWorn++] = static_cast<Ogre::Entity*>(mo);
        }
        SlotMatch sm[MAX_SLOT_MATCH];
        const int nSm = SafeMapSlots(ap, worn, nWorn, sm);

        std::vector<ClothDot> loose;   // every loose vertex of the outfit
        int meshesLogged = 0;
        for (int w = 0; w < nWorn; ++w)
        {
            const char* slot = "?";
            for (int i = 0; i < nSm; ++i) if (sm[i].e == worn[w]) { slot = sm[i].slot; break; }
            if (strcmp(slot, "?") != 0 && ClothIgnoresSlot(slot))
            {   // headwear (HeadTails=1, 2026-11-16): a hat / headband whose tails hang free gets a rig for the tails alone
                if (IsHeadwearSlot(slot)) ConsiderHeadTails(c, worn[w], slot, sk, name, meshesLogged);
                continue;
            }
            const std::string meshName = worn[w]->getMesh()->getName();
            // beards, hair and prosthetics are attached without a slot ("?"): judge them by the mesh name
            if (strcmp(slot, "?") == 0 && (ClothIgnoresSlot(meshName.c_str()) || ClothIgnoresName(meshName.c_str()))) continue;
            const MeshFileData* m = CachedMeshFile(meshName);
            if (!m)
            {
                _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth scan '%s': %s (%s) - mesh file unreadable", name, meshName.c_str(), slot);
                RLog(b); c.Keep(worn[w], meshName, KEPT_UNREAD, false); continue;
            }
            // leaf.json's auto-cloth word for this mesh (2026-11-21, the whitelist): "none" / opt-out / another source = LEAF leaves it
            // alone; "force" = past the armour-class rule and the 10% looseness gate. LEAF's own list ranks below every mod's.
            char acFrom[160] = "";
            const int acRule = LeafAutoClothRule(meshName.c_str(), acFrom, sizeof(acFrom));
            if (acRule == leaf::data::AC_RULE_OFF)
            {
                _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth scan '%s': %s (slot %s) - leaf.json (%s) switches auto-cloth off for it", name, meshName.c_str(), slot, acFrom);
                RLog(b); c.Keep(worn[w], meshName, KEPT_JSON, IsPackItem(slot, meshName.c_str())); continue;
            }
            if (acRule == leaf::data::AC_RULE_FORCE && meshesLogged < 12)
            {
                _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth scan '%s': %s (slot %s) - leaf.json (%s) says \"autocloth\": \"force\": past the armour-class rule and the looseness gate", name, meshName.c_str(), slot, acFrom);
                RLog(b);
            }
            // rigid accessories (backpacks, bags, carried hats) are weighted to one or two bones, or put almost
            // every vertex on one bone (backpacks: 92-93% on the spine, straps on a few others). Cloaks, capes and
            // coats top out near 70% (measured offline 2026-10-25).
            {   // AutoClothDecide.h: the same code the LEAF Sandbox's game mode and the offline sweep run
                const leaf::decide::Dominance dom = leaf::decide::DominanceOf(*m);
                const int topBone = dom.topBone;
                if (dom.rigid)
                {
                    if (meshesLogged++ < 12)
                    {
                        _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth scan '%s': %s (slot %s) rigid accessory (%u bone(s), %.0f%% of verts on one bone) - not cloth",
                                    name, meshName.c_str(), slot, (unsigned)dom.bonesUsed, 100.0f * dom.topShare);
                        RLog(b);
                    }
                    if (g_settings.clothOverPacks && c.packCaps.empty() && IsPackItem(slot, meshName.c_str()) && topBone >= 0 && topBone < nBones)
                    {   // ClothOverPacks=1 (2026-11-17): the bag as colliders for the OTHER cloth (AutoClothDecide.h PackBagCaps, the same rule
                        // LEAF on Meitou uses)
                        float spineZ = -0.8f;   // Bip01 Spine2's bind z (the bag is what lies behind it)
                        { Ogre::OldBone* sb2 = FindBone(sk, "Bip01 Spine2"); if (sb2 && ResolveBindPose()) spineZ = (-s_bindInvPos(sb2)).z; }
                        leaf::decide::PackCap pc[2]; const int npc = leaf::decide::PackBagCaps(*m, topBone, spineZ, pc);
                        for (int k = 0; k < npc; ++k) c.packCaps.push_back(pc[k]);
                        c.packCapsOf = worn[w];
                        _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth over packs '%s': %s - %d bag capsule(s) on bone %s, radius %.2f", name, meshName.c_str(), npc,
                                    sk->getBone((unsigned short)topBone)->getName().c_str(), npc ? pc[0].r : 0.0f);
                        RLog(b);
                    }
                    // PackSway=1: a rigid accessory in the backpack slot (or named pack / bag) swings as one piece instead
                    if (g_settings.packSway && g_settings.clothCopy && g_settings.clothCopyMethod == 1 && topBone >= 0 && topBone < nBones
                        && IsPackItem(slot, meshName.c_str()) && !HasLeafRigRule(meshName.c_str()))
                    {
                        float spineXZ[2] = { 0.0f, 0.0f };
                        Ogre::OldBone* sb2 = FindBone(sk, "Bip01 Spine2");
                        if (sb2 && ResolveBindPose()) { const Ogre::Vector3 bp = -s_bindInvPos(sb2); spineXZ[0] = bp.x; spineXZ[1] = bp.z; }
                        ClothScan::PackWant pw; pw.e = worn[w];
                        int nPP = 0;
                        const bool ok = leaf::decide::PackRigOf(*m, topBone, spineXZ, pw.rig, &nPP);
                        if (ok) { c.packs.push_back(pw); c.copyWanted.push_back(worn[w]); }
                        _snprintf_s(b, sizeof(b), _TRUNCATE, "pack sway '%s': %s %s (main bone %s, %u verts; pivot (%.2f %.2f %.2f), centre (%.2f %.2f %.2f), out (%.2f %.2f))",
                                    name, meshName.c_str(), ok ? "will swing" : "NOT swung (no usable pivot)", sk->getBone((unsigned short)topBone)->getName().c_str(), (unsigned)nPP,
                                    pw.rig.P[0], pw.rig.P[1], pw.rig.P[2], pw.rig.C[0], pw.rig.C[1], pw.rig.C[2], pw.rig.out[0], pw.rig.out[2]);
                        RLog(b);
                    }
                    c.Keep(worn[w], meshName, KEPT_RIGID, IsPackItem(slot, meshName.c_str()));
                    continue;
                }
            }
            {   // the armour class of this item (auto-cloth feel by class; heavy and plate never bend)
                int cls = -1, mat = -1; float kg = -1.0f;
                const int rr = SafeReadArmourClass(c.ch, AttachSlotFromName(slot), cls, mat, kg);
                const leaf::data::ItemRule* lrule = LeafRuleFor(meshName.c_str());
                const int feelCls = leaf::data::FeelClassOf(lrule);
                const int effCls = feelCls >= 0 ? feelCls : (rr == 1 ? cls : -1);
                const int effMat = feelCls >= 0 ? (feelCls <= 1 ? 0 : (rr == 1 ? mat : -1)) : (rr == 1 ? mat : -1);
                const leaf::acb::ClassFeel cf = leaf::acb::ClassFeelFor(rr == 1 ? cls : -1, rr == 1 ? mat : -1);
                if (rr == 1 || feelCls >= 0) c.armour[worn[w]] = std::make_pair(effCls, effMat);
                if (lrule && lrule->cloak) c.cloaks.push_back(worn[w]);
                if (lrule && (leaf::data::PinModeOf(lrule) != 0 || lrule->wrap)) c.rigOpts[worn[w]] = std::make_pair(leaf::data::PinModeOf(lrule), lrule->wrap);
                if (meshesLogged < 12)
                {
                    _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth scan '%s': %s (slot %s) armour class %s (class %d, material %d, %.1f kg)%s",
                                name, meshName.c_str(), slot, rr == 1 ? cf.name : (rr == 0 ? "none (not armour / slot not found)" : (rr == -2 ? "OUT OF RANGE - ignored" : "read FAULT - ignored")),
                                cls, mat, kg, acRule == leaf::data::AC_RULE_FORCE ? " - leaf.json forces cloth" :
                                ((rr == 1 && g_settings.autoClothClass && (!cf.allow || cls == leaf::acb::AC_MEDIUM)) ? " - kept still, its strips only" : ""));
                    RLog(b);
                }
                // heavy, medium and metal plate stay still; their strips (cords, rags, tassels) swing (2026-11-21, the user: "heavy and
                // medium armor is not going to do any bouncing", tassels excepted). No looseness gate: the strips-only rig decides, and an
                // item whose rig finds no strip keeps Kenshi's own mesh (the copy loop below). leaf.json "force" = full cloth.
                if (rr == 1 && g_settings.autoClothClass && acRule != leaf::data::AC_RULE_FORCE && (!cf.allow || cls == leaf::acb::AC_MEDIUM))
                {
                    if (g_settings.autoClothRoute && g_settings.clothCopy && g_settings.clothCopyMethod == 1 && !HasLeafRigRule(meshName.c_str()))
                    { c.strips.push_back(worn[w]); c.copyWanted.push_back(worn[w]); }
                    c.Keep(worn[w], meshName, cls >= 3 ? KEPT_HEAVY : (mat == 3 ? KEPT_PLATE : KEPT_MEDIUM), false);   // listed only while no strip copy moves
                    continue;
                }
            }
            unsigned int total = 0, nLoose = 0; float maxD = 0;
            for (size_t si = 0; si < m->subs.size(); ++si)
            {
                const MeshSubData& s = m->subs[si];
                // up to 4 bone weights per vertex
                std::vector<ClothDot> vw(s.vertexCount);
                std::vector<int> nw(s.vertexCount, 0);
                for (unsigned int v = 0; v < s.vertexCount; ++v)
                {
                    vw[v].v = Ogre::Vector3(s.positions[v * 3], s.positions[v * 3 + 1], s.positions[v * 3 + 2]);
                    for (int k = 0; k < 4; ++k) { vw[v].bone[k] = NULL; vw[v].w[k] = 0; }
                }
                for (size_t i = 0; i < s.weights.size(); ++i)
                {
                    const MeshVertexBoneWeight& bw = s.weights[i];
                    if (bw.vertex >= s.vertexCount || bw.bone >= nBones || !(bw.weight > 0)) continue;
                    int k = nw[bw.vertex];
                    if (k >= 4)   // keep the 4 strongest
                    {
                        int lo = 0; for (int q = 1; q < 4; ++q) if (vw[bw.vertex].w[q] < vw[bw.vertex].w[lo]) lo = q;
                        if (bw.weight <= vw[bw.vertex].w[lo]) continue;
                        k = lo;
                    }
                    else nw[bw.vertex] = k + 1;
                    vw[bw.vertex].bone[k] = sk->getBone(bw.bone);
                    vw[bw.vertex].w[k] = bw.weight;
                }
                for (unsigned int v = 0; v < s.vertexCount; ++v)
                {
                    if (nw[v] == 0) continue;
                    ++total;
                    const Ogre::Vector3& p = vw[v].v;
                    float d = 1e9f;
                    for (int ci = 0; ci < nc; ++ci)
                    {
                        float t; float dd = DistToSegment(p, caps[ci].a, caps[ci].b, t) - caps[ci].r;
                        if (dd < d) d = dd;
                    }
                    const bool low = p.y < pelvisY;
                    if (d > (low ? looseLow : looseHigh))
                    {
                        ++nLoose;
                        if (d > maxD) maxD = d;
                        // normalise the weights
                        float ws = 0; for (int k = 0; k < 4; ++k) ws += vw[v].w[k];
                        if (ws > 0) for (int k = 0; k < 4; ++k) vw[v].w[k] /= ws;
                        loose.push_back(vw[v]);
                    }
                }
            }
            // a worn mesh with a leaf.json rig_mesh is hidden and replaced by its hand-made rig: never copy (or auto-rig) it
            // too (D466 2026-11-14: Hex's poncho got the hand rig AND an auto-rigged copy). Precedence: leaf.json > auto.
            const bool ruled = HasLeafRigRule(worn[w]->getMesh()->getName().c_str());
            if (ruled && meshesLogged < 12) { char rb[220]; _snprintf_s(rb, sizeof(rb), _TRUNCATE, "garment copy: '%s' has a leaf.json rig_mesh - no copy, no auto-rig (its cloth rig is drawn instead)", worn[w]->getMesh()->getName().c_str()); RLog(rb); }
            const bool gateOk = total && nLoose * 100u >= CLOTH_COPY_MIN_PCT * total;
            if (!ruled && total && (gateOk || acRule == leaf::data::AC_RULE_FORCE)) c.copyWanted.push_back(worn[w]);
            else c.Keep(worn[w], meshName, ruled ? KEPT_RULED : KEPT_TIGHT, false);
            if (!ruled && total && !gateOk && acRule == leaf::data::AC_RULE_FORCE && meshesLogged < 12)
            { char fb[300]; _snprintf_s(fb, sizeof(fb), _TRUNCATE, "cloth scan '%s': %s under the %u%% looseness gate, copied anyway (leaf.json force)", name, meshName.c_str(), CLOTH_COPY_MIN_PCT); RLog(fb); }
            if (meshesLogged++ < 12)
            {
                _snprintf_s(b, sizeof(b), _TRUNCATE,
                    "cloth scan '%s': %s (slot %s, %u sub) %u verts, %u loose (%.0f%%), farthest %.2f beyond the body (race %.2f, loose > %.2f below hips / %.2f above)",
                    name, meshName.c_str(), slot, (unsigned)m->subs.size(), total, nLoose, total ? 100.0f * nLoose / total : 0.0f,
                    maxD, race, looseLow, looseHigh);
                RLog(b);
            }
        }
        // an even sample of the loose vertices becomes the dots
        if (!loose.empty())
        {
            const size_t stride = loose.size() / CLOTH_DOTS_PER_CHAR + 1;
            for (size_t i = 0; i < loose.size() && c.dots.size() < CLOTH_DOTS_PER_CHAR; i += stride) c.dots.push_back(loose[i]);
        }
        _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth scan '%s': %u loose vertex(es) in the outfit, %u dot(s) shown",
                    name, (unsigned)loose.size(), (unsigned)c.dots.size());
        RLog(b);
    }

    static void PlaceClothDots(ClothScan& c, AppearanceBase* ap)
    {
        Ogre::SceneNode* cn = ap->getSceneNode();
        if (!cn || ap->getSkeleton() != c.skel) { c.dots.clear(); return; }
        if (!c.space) { c.space = cn->getParentSceneNode(); c.sm = cn->getCreator(); }
        if (!c.space || !c.sm) return;
        EnsureMaterial();
        Ogre::Entity* body = ap->getBody();
        while (c.ents.size() < c.dots.size())
        {
            Ogre::Entity* e = c.sm->createEntity(MESH_BEAD_A);
            Ogre::SceneNode* n = c.space->createChildSceneNode();
            c.ents.push_back(e); c.nodes.push_back(n);
            if (s_materialReady) e->setMaterialName(MATERIAL_NAME);
            if (body) { e->setVisibilityFlags(body->getVisibilityFlags()); e->setRenderQueueGroup(body->getRenderQueueGroup()); }
            e->setCastShadows(false);
            n->attachObject(e);
        }
        ModelToWorld m2w;
        m2w.p = cn->_getDerivedPositionUpdated();
        m2w.q = cn->_getDerivedOrientationUpdated();
        m2w.s = cn->_getDerivedScaleUpdated();
        const Ogre::Vector3 spP = c.space->_getDerivedPositionUpdated();
        const Ogre::Quaternion spQi = c.space->_getDerivedOrientationUpdated().Inverse();
        const Ogre::Vector3 spS = c.space->_getDerivedScaleUpdated();
        const float k = CLOTH_DOT_RADIUS / BEAD_RADIUS;
        const bool vis = ResolveVisibility();
        for (size_t i = 0; i < c.ents.size(); ++i)
        {
            const bool on = i < c.dots.size();
            if (vis) s_setVisible(c.ents[i], on);
            if (!on) continue;
            const ClothDot& d = c.dots[i];
            Ogre::Vector3 p = Ogre::Vector3::ZERO;
            for (int q = 0; q < 4; ++q) if (d.bone[q] && d.w[q] > 0) p += SkinPoint(d.bone[q], d.v) * d.w[q];
            const Ogre::Vector3 w = m2w(p);
            c.nodes[i]->setPosition((spQi * (w - spP)) / spS);
            c.nodes[i]->setScale(Ogre::Vector3(k, k, k) * m2w.s.y / spS);
        }
    }

    static int SafeAnalyseCloth(ClothScan& c, AppearanceBase* ap)
    {
        __try { AnalyseCloth(c, ap); return 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { c.dots.clear(); return -1; }
    }
    static int SafePlaceClothDots(ClothScan& c, AppearanceBase* ap)
    {
        __try { PlaceClothDots(c, ap); return 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    static void DestroyAllCopies(ClothScan& c, bool restore);
    static void RemoveCloth(size_t i)
    {
        // the character left the 6 nearest (or the game): no restore, Kenshi re-shows worn items itself (F40)
        DestroyAllCopies(*s_cloth[i], false);
        if (SafeDestroyClothVisuals(*s_cloth[i]) < 0) RErr("cloth scan: fault removing dots (ignored)");
        delete s_cloth[i];
        s_cloth.erase(s_cloth.begin() + i);
    }

    static int SafeIsPlayerCharacter(Character* c)
    {
        __try { return c->isPlayerCharacter() ? 1 : 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    // once a second: pick the player's characters nearest the camera, (re)analyse changed outfits
    static void CopyWatchdog();
    static int SafeChestRelease(ClothScan& c, const char* why);   // chest spring (defined with ChestFrame)
    static void TrimMeshCache();
    static void ClothScanTick(GameWorld* world)
    {
        CopyWatchdog();
        TrimMeshCache();
        typedef ogre_unordered_set<Character*>::type CharSet;
        const CharSet& chars = world->getCharacterUpdateList();
        const Ogre::Vector3 cam = world->getCameraPos();   // absolute world, like getPosition (F32)
        // the nearest maxC get scanned (configurable via ClothMaxChars; LodUncap=1 removes the cap); one already scanned stays
        // until it drops out of the nearest keepC (without this, copies were torn down and rebuilt every few seconds as the camera moved)
        struct Cand { Character* c; float d2; };
        const bool uncap = g_settings.lodUncap;
        const int maxC = g_settings.clothMaxChars > 0 ? g_settings.clothMaxChars : CLOTH_MAX_CHARS;
        const int keepC = maxC + (maxC / 2 > 3 ? maxC / 2 : 3);
        std::vector<Cand> best;
        if (!uncap) best.reserve((size_t)keepC);
        for (CharSet::const_iterator it = chars.begin(); it != chars.end(); ++it)
        {
            Character* c = *it;
            if (!c || SafeIsPlayerCharacter(c) != 1) continue;
            const float d2 = (c->getPosition() - cam).squaredLength();
            if (uncap || (int)best.size() < keepC) { Cand cd; cd.c = c; cd.d2 = d2; best.push_back(cd); }
            else
            {
                int worst = 0; for (int i = 1; i < (int)best.size(); ++i) if (best[i].d2 > best[worst].d2) worst = i;
                if (d2 < best[worst].d2) { best[worst].c = c; best[worst].d2 = d2; }
            }
        }
        const int nBest = (int)best.size();
        for (int i = 1; i < nBest; ++i)   // nearest first
            for (int j = i; j > 0 && best[j].d2 < best[j - 1].d2; --j) { Cand tmp = best[j]; best[j] = best[j - 1]; best[j - 1] = tmp; }
        for (size_t i = 0; i < s_cloth.size(); ++i) s_cloth[i]->seen = false;
        for (int i = 0; i < nBest; ++i)
        {
            ClothScan* cs = NULL;
            for (size_t j = 0; j < s_cloth.size(); ++j) if (s_cloth[j]->ch == best[i].c) { cs = s_cloth[j]; break; }
            if (!uncap && !cs && i >= maxC) continue;   // maxC+1..keepC nearest: kept if already scanned, never added
            if (!cs) { cs = new ClothScan(); cs->ch = best[i].c; s_cloth.push_back(cs); }
            cs->seen = true;
            cs->lastNear = GetTickCount64();
            AppearanceBase* ap = cs->ch->getAppearance();
            if (!ap) continue;
            const unsigned int sig = AttachedSig(ap) ^ (g_settings.generation * 2654435761u);
            if (sig != cs->sig)
            {
                cs->sig = sig;
                if (SafeAnalyseCloth(*cs, ap) < 0) RErr("cloth scan: fault analysing an outfit (skipped)");
            }
        }
        // a character that dropped out of the nearest 9 stays 15 s (copies were rebuilt every few seconds),
        // but only while it's still in the game's update list
        const unsigned long long nowT = GetTickCount64();
        for (size_t i = s_cloth.size(); i-- > 0; )
        {
            if (s_cloth[i]->seen) continue;
            const bool present = chars.find(s_cloth[i]->ch) != chars.end();
            if (present && nowT - s_cloth[i]->lastNear < 15000) { s_cloth[i]->seen = true; continue; }
            if (present && s_cloth[i]->chestState == 1) SafeChestRelease(*s_cloth[i], "no longer among the nearest characters");   // still in the game: give the bones back
            RemoveCloth(i);
        }
    }

    static int SafeClothScanTick(GameWorld* world)
    {
        __try { ClothScanTick(world); return 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    // ------------------------------------------------------------ auto-cloth steps 3+4: garment copies
    // Make sure s_skelOffset (where Ogre::Entity keeps its skeleton pointer in Kenshi's build) is known.
    // Same scan as the test flap's: find the body's skeleton pointer inside the body entity.
    static bool EnsureSkelOffset(AppearanceBase* ap, Ogre::Entity* body, Ogre::Entity* probe)
    {
        if (s_skelOffset >= 0) return true;
        if (!body) return false;
        const int found = FindSkeletonOffset(body, ap->getSkeleton());
        if (found >= 0 && SkeletonBonesOrMinus1(ReadSkeletonAt(probe, found)) > 0) s_skelOffset = found;
        char b[200];
        _snprintf_s(b, sizeof(b), _TRUNCATE, "garment copy: Entity skeleton pointer at +0x%X%s", found, s_skelOffset < 0 ? " (NOT usable)" : "");
        RLog(b);
        return s_skelOffset >= 0;
    }

    // Skinned LEAF entities are never destroyed at once: Ogre's animation worker threads
    // (SceneManager::updateAllOldAnimations01Thread) may still be updating them, and freeing one mid-update
    // aborted the game on squad switches (F34, F48). Detached and hidden now, destroyed 3 frames later.
    struct Grave { Ogre::SceneManager* sm; Ogre::Entity* ent; Ogre::SceneNode* node; int frames; char label[160]; };
    static unsigned int s_copiesMade = 0, s_copiesRetired = 0, s_gravesDestroyed = 0, s_gravesForgotten = 0;   // P2 counters
    static std::vector<Grave> s_graveyard;
    // F56 breadcrumbs (2026-10-31): every address LEAF creates or retires, in one machine-readable form, so a crash dump's
    // stack can be matched against them (a crash-dump triage script reads them). "PTR+" = alive from now, "PTR-" = gone or
    // hidden. Body pointers are logged too: a crash in the BODY of a character wearing a LEAF copy is a lead as well.
    static void LogPtr(const char* what, const char* who, const char* mesh, const void* ent, const void* sk, const void* bodyEnt, const void* bodySk)
    {
        char b[400];
        // who goes LAST and unquoted: retired copies pass LEAF's label ("garment copy 'X': mesh copy"), which has quotes
        _snprintf_s(b, sizeof(b), _TRUNCATE, "PTR%s ent=%p sk=%p body=%p bodysk=%p mesh=%s who=%s", what, ent, sk, bodyEnt, bodySk,
                    mesh && *mesh ? mesh : "-", who ? who : "");
        RLog(b);
    }
    static void BuryEntity(Ogre::SceneManager* sm, Ogre::Entity* ent, Ogre::SceneNode* node, const char* label = NULL)
    {
        if (!sm || (!ent && !node)) return;
        if (ent) LogPtr("- retired", label, "", ent, NULL, NULL, NULL);
        if (ent && ResolveVisibility()) s_setVisible(ent, false);
        Grave gr; gr.sm = sm; gr.ent = ent; gr.node = node; gr.frames = 3;
        gr.label[0] = 0; if (label) strncpy_s(gr.label, sizeof(gr.label), label, _TRUNCATE);
        s_graveyard.push_back(gr);
    }
    // Entity::_deinitialise (OgreMain 0xC0360) starts with OldSkeletonInstance::clearTagPoints on the entity's skeleton,
    // shared or not. A copy sharing the BODY's skeleton (method 0) therefore deleted every tag point of that character
    // when LEAF destroyed it - the tag points Kenshi's weapons hang on (F46: swords left at the ankle after a KO, upright
    // in mid-air by a bed, floating while carrying; each case is one where LEAF removed copies). Stop sharing first:
    // stopSharingSkeletonInstance (0xC3D80) gives the copy its own fresh skeleton and leaves the body's untouched.
    typedef void (*StopShareFn)(Ogre::Entity* e);
    static StopShareFn s_stopShare = NULL;
    static int s_stopShared = 0;
    static int SafeDestroyGrave(Grave& gr)
    {
        __try
        {
            if (gr.ent && gr.ent->getParentSceneNode()) gr.ent->getParentSceneNode()->detachObject(gr.ent);
            if (gr.ent && *(void* const*)(reinterpret_cast<const unsigned char*>(gr.ent) + 0x290) != NULL)   // Entity +0x290: shared-skeleton set
            {
                if (!s_stopShare)
                {
                    HMODULE og = GetModuleHandleA("OgreMain_x64.dll");
                    if (og) s_stopShare = (StopShareFn)GetProcAddress(og, "?stopSharingSkeletonInstance@Entity@Ogre@@QEAAXXZ");
                }
                if (s_stopShare) { s_stopShare(gr.ent); ++s_stopShared; }
            }
            if (gr.ent) gr.sm->destroyEntity(gr.ent);
            if (gr.node) gr.sm->destroySceneNode(gr.node);
            return 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }
    static void GraveyardTick()
    {
        for (size_t i = s_graveyard.size(); i-- > 0; )
            if (--s_graveyard[i].frames <= 0)
            {
                const int before = s_stopShared;
                const int r = SafeDestroyGrave(s_graveyard[i]);
                ++s_gravesDestroyed;
                if (r < 0) RErr("garment copy: fault destroying a retired copy (ignored)");
                if (s_graveyard[i].ent) LogPtr(r < 0 ? "- destroyed (FAULT)" : "- destroyed", s_graveyard[i].label, "", s_graveyard[i].ent, NULL, NULL, NULL);
                if (s_graveyard[i].label[0])
                {
                    char b[300]; _snprintf_s(b, sizeof(b), _TRUNCATE, "%s destroyed%s%s", s_graveyard[i].label,
                                             s_stopShared != before ? " (stopped sharing the body's skeleton first: weapons keep their tag points)" : " (own skeleton)",
                                             r < 0 ? " - FAULT" : "");
                    RLog(b);
                }
                s_graveyard.erase(s_graveyard.begin() + i);
            }
    }

    static void DestroyCopy(ClothScan& c, GarmentCopy& g, bool restore)
    {
        if (restore && g.src && ResolveVisibility()) s_setVisible(g.src, true);
        if (g.acb) { acbp::Release(g.acb, g.who); g.acb = NULL; }
        if (c.sm)
        {
            if (g.host && g.ent && g.ent->getParentSceneNode() == g.host) g.host->detachObject(g.ent);
            else if (g.host && g.node && g.ent)
            {   // on the child node: off the character now, so nothing of ours is left under its node when Kenshi rebuilds it
                if (g.ent->getParentSceneNode() == g.node) { g.node->detachObject(g.ent); c.sm->destroySceneNode(g.node); }
                g.node = NULL;   // not the copy's parent any more = destroyed with the character node
            }
            // counted only when the entity really leaves LEAF's set: copies that fail half-way through creation also
            // pass here, and a retry after a fault must not count twice (2026-11-01: made 358, retired 439)
            if (g.ent && s_leafCopies.erase(g.ent)) ++s_copiesRetired;
            char label[160]; label[0] = 0;
            if (g.ent)
            {
                // timestamped, so a stray weapon can be matched to (or ruled out from) a copy destruction (F53)
                const bool shared = *(void* const*)(reinterpret_cast<const unsigned char*>(g.ent) + 0x290) != NULL;
                _snprintf_s(label, sizeof(label), _TRUNCATE, "garment copy '%s': %s copy", g.who, g.mesh);
                char b[300]; _snprintf_s(b, sizeof(b), _TRUNCATE, "%s retired (shared skeleton: %s, original %s) - destroyed in 3 frames",
                                         label, shared ? "YES" : "no", restore ? "shown again" : "left as is");
                RLog(b);
            }
            BuryEntity(c.sm, g.ent, g.node, label);
        }
        g.ent = NULL; g.node = NULL; g.sk = NULL; g.host = NULL;
    }
    static int SafeDestroyCopy(ClothScan& c, GarmentCopy& g, bool restore)
    {
        __try { DestroyCopy(c, g, restore); return 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }
    static void DestroyAllCopies(ClothScan& c, bool restore)
    {
        for (size_t i = 0; i < c.copies.size(); ++i)
            if (SafeDestroyCopy(c, c.copies[i], restore) < 0 && restore) SafeDestroyCopy(c, c.copies[i], false);
        c.copies.clear();
    }

    // --- route A helpers (F51) -------------------------------------------------------------------------------
    // Mesh::clone returns a SharedPtr by value: MSVC x64 member call = this in RCX, return slot in RDX, then args.
    typedef void* (*MeshCloneFn)(Ogre::Mesh* self, void* retPtr, const std::string& name, const std::string& group);
    typedef const std::string& (*ResGroupFn)(const Ogre::Mesh* self);
    typedef unsigned short (*NumSubFn)(const Ogre::Mesh* self);
    typedef void* (*GetSubFn)(const Ogre::Mesh* self, unsigned short i);
    typedef const void* (*FindElemFn)(const void* decl, int semantic, unsigned short index);
    typedef void* const* (*GetBufFn)(const void* binding, unsigned short source);
    typedef void* (*LockFn)(void* buf, size_t offset, size_t length, int lockOpt, int uploadOpt);
    typedef void (*UnlockFn)(void* buf);
    typedef size_t (*BufSizeFn)(const void* buf);
    typedef bool (*BufBoolFn)(const void* buf);
    static MeshCloneFn s_meshClone = NULL; static ResGroupFn s_resGroup = NULL; static NumSubFn s_numSub = NULL;
    static GetSubFn s_getSub = NULL; static FindElemFn s_findElem = NULL; static GetBufFn s_getBuf = NULL;
    static LockFn s_lock = NULL; static UnlockFn s_unlock = NULL; static BufSizeFn s_vsize = NULL, s_nverts = NULL;
    static BufBoolFn s_hasShadow = NULL;
    static int s_wobbleClones = 0;
    static bool D3D11BuildOk();   // defined with the build guards below (review T1)
    static const int MAX_WOBBLE_CLONES = 32;   // clones are never freed (test): hard cap so nothing can eat memory
    static int s_wobStep = 0;                  // last SetupWobble step reached (logged on a fault)
    static bool SafeMeshClone(Ogre::Mesh* m, void* ret, const std::string& name, const std::string& group)
    {
        __try { s_meshClone(m, ret, name, group); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    static bool ResolveWobble()
    {
        if (s_meshClone && s_resGroup && s_numSub && s_getSub && s_findElem && s_getBuf && s_lock && s_unlock && s_vsize && s_nverts && s_hasShadow) return true;
        HMODULE og = GetModuleHandleA("OgreMain_x64.dll");
        if (!og) return false;
        s_meshClone = (MeshCloneFn)GetProcAddress(og, "?clone@Mesh@Ogre@@QEAA?AV?$SharedPtr@VMesh@Ogre@@@2@AEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@0@Z");
        s_resGroup  = (ResGroupFn)GetProcAddress(og, "?getGroup@Resource@Ogre@@UEBAAEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@XZ");
        s_numSub    = (NumSubFn)GetProcAddress(og, "?getNumSubMeshes@Mesh@Ogre@@QEBAGXZ");
        s_getSub    = (GetSubFn)GetProcAddress(og, "?getSubMesh@Mesh@Ogre@@QEBAPEAVSubMesh@2@G@Z");
        s_findElem  = (FindElemFn)GetProcAddress(og, "?findElementBySemantic@VertexDeclaration@Ogre@@UEBAPEBVVertexElement@2@W4VertexElementSemantic@2@G@Z");
        s_getBuf    = (GetBufFn)GetProcAddress(og, "?getBuffer@VertexBufferBinding@Ogre@@UEBAAEBVHardwareVertexBufferSharedPtr@2@G@Z");
        s_lock      = (LockFn)GetProcAddress(og, "?lock@HardwareBuffer@Ogre@@UEAAPEAX_K0W4LockOptions@12@W4UploadOptions@12@@Z");
        s_unlock    = (UnlockFn)GetProcAddress(og, "?unlock@HardwareBuffer@Ogre@@UEAAXXZ");
        s_vsize     = (BufSizeFn)GetProcAddress(og, "?getVertexSize@HardwareVertexBuffer@Ogre@@QEBA_KXZ");
        s_nverts    = (BufSizeFn)GetProcAddress(og, "?getNumVertices@HardwareVertexBuffer@Ogre@@QEBA_KXZ");
        s_hasShadow = (BufBoolFn)GetProcAddress(og, "?hasShadowBuffer@HardwareBuffer@Ogre@@QEBA_NXZ");
        return s_meshClone && s_resGroup && s_numSub && s_getSub && s_findElem && s_getBuf && s_lock && s_unlock && s_vsize && s_nverts && s_hasShadow;
    }
    // F92 (render harness, 2026-11-04): lock / unlock MUST go through the buffer's own vtable. Kenshi's D3D11 render system
    // compiles its own lock (slot 3) and unlock (slot 4); calling OgreMain's exported base HardwareBuffer::lock / unlock
    // instead read back all zeros and crashed at unlock (the F51 crash), for static AND dynamic buffers. Through the vtable,
    // 120 of 120 writes took and every frame moved, in Kenshi's own Ogre 2.0 + D3D11 (LEAF\tests\render). The slot numbers
    // follow OgreHardwareBuffer.h's virtual order (lockImpl, unlockImpl, ~, lock, unlock, ...); they are checked to point
    // into the render system or OgreMain before use, and a buffer that fails the check is never locked.
    typedef void* (*VLockFn)(void* buf, size_t off, size_t len, int opts, int upload);
    typedef void (*VUnlockFn)(void* buf);
    static bool InModule(const void* fn, const char* name)
    {
        HMODULE m = GetModuleHandleA(name), owner = NULL;
        return m && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)fn, &owner) && owner == m;
    }
    // The slots are PROVEN, not assumed: OgreMain exports HardwareBuffer's own vtable (??_7HardwareBuffer@Ogre@@6B@); the
    // entry that IS the exported HardwareBuffer::lock / unlock gives the slot number on whatever OgreMain is installed
    // (static audit tests\vtaudit\vt_audit.py: 3 and 4 on Kenshi 1.0.65/68). -2 = not found: never lock.
    static int s_lockSlot = -1, s_unlockSlot = -1;
    static void FindBufSlots()
    {
        if (s_lockSlot != -1) return;
        s_lockSlot = s_unlockSlot = -2;
        HMODULE og = GetModuleHandleA("OgreMain_x64.dll");
        void* const* base = og ? (void* const*)GetProcAddress(og, "??_7HardwareBuffer@Ogre@@6B@") : NULL;
        void* lk = og ? (void*)GetProcAddress(og, "?lock@HardwareBuffer@Ogre@@UEAAPEAX_K0W4LockOptions@12@W4UploadOptions@12@@Z") : NULL;
        void* ul = og ? (void*)GetProcAddress(og, "?unlock@HardwareBuffer@Ogre@@UEAAXXZ") : NULL;
        if (base && lk && ul)
            for (int i = 0; i < 24; ++i) { if (base[i] == lk && s_lockSlot < 0) s_lockSlot = i; if (base[i] == ul && s_unlockSlot < 0) s_unlockSlot = i; }
        char b[200];
        _snprintf_s(b, sizeof(b), _TRUNCATE, "vertex buffers: HardwareBuffer vtable %s, lock slot %d, unlock slot %d%s", base ? "found" : "NOT exported",
                    s_lockSlot, s_unlockSlot, (s_lockSlot >= 0 && s_unlockSlot >= 0) ? "" : " - vertex writes OFF (this OgreMain is not the one LEAF was proven on)");
        RLog(b);
    }
    static bool BufSlots(void* buf, VLockFn& lk, VUnlockFn& ul)
    {
        FindBufSlots();
        void** vt = buf ? *(void***)buf : NULL;
        if (!vt || s_lockSlot < 0 || s_unlockSlot < 0) return false;
        lk = (VLockFn)vt[s_lockSlot]; ul = (VUnlockFn)vt[s_unlockSlot];
        const bool ok = (InModule((const void*)lk, "RenderSystem_Direct3D11_x64.dll") || InModule((const void*)lk, "OgreMain_x64.dll"))
                     && (InModule((const void*)ul, "RenderSystem_Direct3D11_x64.dll") || InModule((const void*)ul, "OgreMain_x64.dll"));
        static int n_log = 0;
        if (n_log < 3)
        {
            ++n_log; char b[200];
            _snprintf_s(b, sizeof(b), _TRUNCATE, "vertex buffer lock/unlock through the buffer's own vtable (proven slots): %s",
                        ok ? (InModule((const void*)lk, "RenderSystem_Direct3D11_x64.dll") ? "in the D3D11 render system - OK" : "in OgreMain - OK")
                           : "NOT in the render system or OgreMain - buffer left alone");
            RLog(b);
        }
        return ok;
    }
    static void* BufLock(void* buf, size_t off, size_t len, int opts) { VLockFn lk; VUnlockFn ul; return BufSlots(buf, lk, ul) ? lk(buf, off, len, opts, 0) : NULL; }
    static void BufUnlock(void* buf) { VLockFn lk; VUnlockFn ul; if (BufSlots(buf, lk, ul)) ul(buf); }

    // Clone the worn mesh under a unique name; returns that name, or "" on failure. The clone is kept (one ref is
    // never released) so it outlives the copy entity's delayed destruction; a few MB per copy (test only).
    static std::string CloneWornMesh(Ogre::Mesh* m, const char* who)
    {
        char b[300];
        if (!m || !ResolveWobble()) { RLog("cloth wobble: OgreMain functions not found - not cloned"); return ""; }
        if (s_wobbleClones >= MAX_WOBBLE_CLONES)
        {
            if (s_wobbleClones++ == MAX_WOBBLE_CLONES) RLog("cloth wobble: clone limit reached (32 this session) - no more clones until restart");
            return "";
        }
        _snprintf_s(b, sizeof(b), _TRUNCATE, "LEAF_wobble_%d_%s", ++s_wobbleClones, m->getName().c_str());
        const std::string name(b);
        void* ret = calloc(1, 64);   // the returned SharedPtr<Mesh> (kept: holds the clone alive)
        if (!SafeMeshClone(m, ret, name, s_resGroup(m))) { _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth wobble '%s': Mesh::clone FAULTED", who); RLog(b); return ""; }
        if (!ret || !*(void**)ret) { _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth wobble '%s': Mesh::clone returned nothing", who); RLog(b); return ""; }
        return name;
    }
    // Find the position buffer of every submesh of the copy's (cloned) mesh and remember the original positions.
    // Offsets (Kenshi OgreMain, F51): SubMesh +0x0 useSharedVertices, +0x8 vertexData; Mesh +0x370 sharedVertexData;
    // VertexData +0x10 declaration, +0x18 buffer binding; VertexElement +0x0 source, +0x8 offset, +0x10 type.
    static int SetupWobble(GarmentCopy& g, const char* who)
    {
        char b[300];
        Ogre::Mesh* m = g.ent->getMesh().get();
        const unsigned short ns = s_numSub(m);
        for (unsigned short si = 0; si < ns; ++si)
        {
            s_wobStep = 1;
            const unsigned char* sub = (const unsigned char*)s_getSub(m, si);
            if (!sub) continue;
            const unsigned char* vd = sub[0] ? *(const unsigned char* const*)((const unsigned char*)m + 0x370) : *(const unsigned char* const*)(sub + 0x8);
            if (!vd) continue;
            s_wobStep = 2;
            const void* decl = *(const void* const*)(vd + 0x10);
            const void* bind = *(const void* const*)(vd + 0x18);
            s_wobStep = 3;
            const unsigned char* el = (const unsigned char*)s_findElem(decl, 1 /* VES_POSITION */, 0);
            if (!el) continue;
            const unsigned short src = *(const unsigned short*)el;
            const size_t off = *(const size_t*)(el + 8);
            const int type = *(const int*)(el + 0x10);
            if (type != 2 /* VET_FLOAT3 */) { _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth wobble '%s': submesh %u positions are type %d, not float3 - skipped", who, (unsigned)si, type); RLog(b); continue; }
            s_wobStep = 4;
            void* const* sp = s_getBuf(bind, src);
            void* buf = sp ? *sp : NULL;
            if (!buf) continue;
            s_wobStep = 5;
            WobbleBuf w; w.buf = buf; w.vsize = s_vsize(buf); w.count = s_nverts(buf); w.posOff = off;
            w.sub = (int)si; w.normOff = 0; w.hasNorm = false; w.vrState = 0; w.dynamic = false;
            {   // the normal in the same buffer (VES_NORMAL = 4, float3)
                const unsigned char* ne = (const unsigned char*)s_findElem(decl, 4, 0);
                if (ne && *(const unsigned short*)ne == src && *(const int*)(ne + 0x10) == 2 && *(const size_t*)(ne + 8) + 12 <= w.vsize)
                { w.normOff = *(const size_t*)(ne + 8); w.hasNorm = true; }
            }
            const bool shadow = s_hasShadow(buf);
            if (!shadow || w.vsize < off + 12 || w.count == 0 || w.count > 200000)
            {
                _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth wobble '%s': submesh %u buffer not writable this way (shadow %d, vertex size %u, offset %u, count %u) - skipped",
                            who, (unsigned)si, shadow ? 1 : 0, (unsigned)w.vsize, (unsigned)off, (unsigned)w.count);
                RLog(b); continue;
            }
            bool dup = false; for (size_t k = 0; k < g.wobble.size(); ++k) if (g.wobble[k].buf == buf) dup = true;   // shared geometry
            if (dup) continue;
            s_wobStep = 6;
            const unsigned char* p = (const unsigned char*)BufLock(buf, 0, w.vsize * w.count, 2 /* HBL_READ_ONLY */);
            if (!p) continue;
            w.raw.assign(p, p + w.vsize * w.count);
            BufUnlock(buf);
            w.bind.resize(w.count * 3);
            for (size_t v = 0; v < w.count; ++v) memcpy(&w.bind[v * 3], &w.raw[v * w.vsize + off], 12);
            w.binding = (void*)bind; w.source = src; w.mgr = *(void* const*)(vd + 0x8);   // VertexData +0x8 = buffer manager (F51)
            g.wobble.push_back(w);
            _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth wobble '%s': submesh %u: %u vertices, %u bytes each, positions at +%u, source %u",
                        who, (unsigned)si, (unsigned)w.count, (unsigned)w.vsize, (unsigned)off, (unsigned)src);
            RLog(b);
        }
        return (int)g.wobble.size();
    }
    static int SafeSetupWobble(GarmentCopy& g, const char* who)
    {
        __try { return SetupWobble(g, who); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }
    // Write a whole buffer image. C++ exceptions (Ogre::Exception derives from std::exception) are caught here and
    // their text returned; access violations are caught by the SEH wrapper below. Returns 0 = written.
    static int s_writeStage = 0;   // 1 lock, 2 copy, 3 unlock (logged on a fault)
    static int WriteBufCpp(void* buf, const unsigned char* data, size_t bytes, char* err, size_t errN)
    {
        try
        {
            s_writeStage = 1;
            void* p = BufLock(buf, 0, bytes, 1 /* HBL_DISCARD: we write every byte */);
            if (!p) { _snprintf_s(err, errN, _TRUNCATE, "lock returned NULL; buffer usage %d, shadow %d", *(const int*)((const unsigned char*)buf + 0x10), (int)*((const unsigned char*)buf + 0x2D)); return 1; }
            s_writeStage = 2;
            memcpy(p, data, bytes);
            s_writeStage = 3;
            BufUnlock(buf);
            s_writeStage = 0;
            return 0;
        }
        catch (std::exception& e) { strncpy_s(err, errN, e.what(), _TRUNCATE); return 2; }
        catch (...) { strcpy_s(err, errN, "unknown C++ exception"); return 3; }
    }
    static int WriteBuf(void* buf, const unsigned char* data, size_t bytes, char* err, size_t errN)
    {
        __try { return WriteBufCpp(buf, data, bytes, err, errN); }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            // HardwareBuffer +0x10 usage, +0x2D shadow flag (Kenshi OgreMain, F51)
            _snprintf_s(err, errN, _TRUNCATE, "SEH exception 0x%08X at stage %d (%s); buffer usage %d, shadow %d", GetExceptionCode(), s_writeStage,
                        s_writeStage == 1 ? "lock" : s_writeStage == 2 ? "copy" : s_writeStage == 3 ? "unlock" : "?",
                        *(const int*)((const unsigned char*)buf + 0x10), (int)*((const unsigned char*)buf + 0x2D));
            return 4;
        }
    }
    // Fallback: give the binding a new DYNAMIC buffer (Ogre's usual buffer for vertices rewritten every frame).
    // HardwareBufferManager::createVertexBuffer is virtual slot 8 (+0x40), returning a SharedPtr through a return
    // slot (VertexData::clone, OgreMain 0x38EC20, F51). The returned SharedPtr is kept (holds the buffer alive).
    typedef void* (*CreateVBFn)(void* mgr, void* retPtr, size_t vertexSize, size_t numVerts, int usage, bool shadow);
    typedef void (*SetBindingFn)(void* binding, unsigned short index, const void* bufSharedPtr);
    static SetBindingFn s_setBinding = NULL;
    static int SwapToDynamicCpp(WobbleBuf& w, char* err, size_t errN)
    {
        try
        {
            if (!s_setBinding)
            {
                HMODULE og = GetModuleHandleA("OgreMain_x64.dll");
                if (og) s_setBinding = (SetBindingFn)GetProcAddress(og, "?setBinding@VertexBufferBinding@Ogre@@UEAAXGAEBVHardwareVertexBufferSharedPtr@2@@Z");
            }
            if (!s_setBinding || !w.mgr || !w.binding) { strcpy_s(err, errN, "setBinding or manager missing"); return 1; }
            CreateVBFn create = (CreateVBFn)((*(void***)w.mgr)[8]);
            void* ret = calloc(1, 64);
            create(w.mgr, ret, w.vsize, w.count, 6 /* HBU_DYNAMIC_WRITE_ONLY */, false);
            void* nb = ret ? *(void**)ret : NULL;
            if (!nb) { strcpy_s(err, errN, "createVertexBuffer returned nothing"); return 1; }
            s_setBinding(w.binding, w.source, ret);
            w.buf = nb; w.dynamic = true;
            return 0;
        }
        catch (std::exception& e) { strncpy_s(err, errN, e.what(), _TRUNCATE); return 2; }
        catch (...) { strcpy_s(err, errN, "unknown C++ exception"); return 3; }
    }
    static int SwapToDynamic(WobbleBuf& w, char* err, size_t errN)
    {
        __try { return SwapToDynamicCpp(w, err, errN); }
        __except (EXCEPTION_EXECUTE_HANDLER) { _snprintf_s(err, errN, _TRUNCATE, "SEH exception 0x%08X", GetExceptionCode()); return 4; }
    }

    // ---- F92 vertex-wave test (2026-11-03), after the "Wagon" plugin (Workshop 3832616735): LEAF loads ITS OWN mesh with
    // MeshManager::load and a DYNAMIC, shadowed vertex buffer, then rewrites the positions every frame. Route A (F51) crashed
    // writing a clone of a Kenshi-loaded mesh (static buffer: the D3D11 staging path) and a buffer made through a guessed
    // virtual slot returned NULL on lock; this test uses exported calls only. Flap D's bones stay still, so any motion on
    // screen is the vertex writes. Falsifiers: usage not dynamic after the load, a lock/unlock fault, a still flap in game,
    // a crash on alt-tab or a save load. Every rule logs; writes are capped at one per 10 ms (the mesh is shared).
    typedef void* (*MeshLoadFn)(void* mgr, void* ret, const std::string& name, const std::string& group, int vbUsage, int ibUsage, bool vbShadow, bool ibShadow);
    typedef void* (*SingletonFn)();
    typedef const std::string& (*FindGroupFn)(void* rgm, const std::string& filename);
    typedef int (*UsageFn)(const void* buf);
    static int    s_waveState = 0;      // 0 not tried, 1 ready, -1 failed (for the session)
    static void*  s_waveMeshRef = NULL; // the SharedPtr<Mesh> from load, kept (holds the mesh alive)
    static void*  s_waveBuf = NULL;
    static size_t s_waveVSize = 0, s_waveCount = 0, s_wavePosOff = 0;
    static std::vector<unsigned char> s_waveRaw, s_waveImg;
    static std::vector<float> s_waveBind;
    static float  s_waveTop = 0, s_waveBottom = 0;
    static unsigned long long s_waveLast = 0, s_waveReport = 0;
    static long long s_waveWrites = 0, s_waveFails = 0;
    static int PrepareWaveCpp(char* msg, size_t n)
    {
        try
        {
            HMODULE og = GetModuleHandleA("OgreMain_x64.dll");
            if (!og || !ResolveWobble()) { strcpy_s(msg, n, "OgreMain functions not found"); return 1; }
            MeshLoadFn load = (MeshLoadFn)GetProcAddress(og, "?load@MeshManager@Ogre@@QEAA?AV?$SharedPtr@VMesh@Ogre@@@2@AEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@0W4Usage@HardwareBuffer@2@1_N2@Z");
            SingletonFn mmS = (SingletonFn)GetProcAddress(og, "?getSingletonPtr@MeshManager@Ogre@@SAPEAV12@XZ");
            SingletonFn rgS = (SingletonFn)GetProcAddress(og, "?getSingletonPtr@ResourceGroupManager@Ogre@@SAPEAV12@XZ");
            FindGroupFn find = (FindGroupFn)GetProcAddress(og, "?findGroupContainingResource@ResourceGroupManager@Ogre@@QEAAAEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@AEBV34@@Z");
            UsageFn usage = (UsageFn)GetProcAddress(og, "?getUsage@HardwareBuffer@Ogre@@QEBA?AW4Usage@12@XZ");
            if (!load || !mmS || !rgS || !find || !usage) { strcpy_s(msg, n, "MeshManager::load / singletons / findGroupContainingResource / getUsage not exported"); return 1; }
            void* mm = mmS(); void* rgm = rgS();
            if (!mm || !rgm) { strcpy_s(msg, n, "MeshManager or ResourceGroupManager not created yet"); return 1; }
            const std::string file(MESH_WAVE_TEST);
            const std::string group = find(rgm, file);   // throws if no resource location has the file
            s_waveMeshRef = calloc(1, 64);
            load(mm, s_waveMeshRef, file, group, 6 /* HBU_DYNAMIC_WRITE_ONLY */, 5 /* HBU_STATIC_WRITE_ONLY */, true, true);
            Ogre::Mesh* m = s_waveMeshRef ? *(Ogre::Mesh**)s_waveMeshRef : NULL;
            if (!m) { strcpy_s(msg, n, "MeshManager::load returned nothing"); return 1; }
            if (s_numSub(m) < 1) { strcpy_s(msg, n, "the mesh has no submesh"); return 1; }
            const unsigned char* sub = (const unsigned char*)s_getSub(m, 0);
            const unsigned char* vd = sub[0] ? *(const unsigned char* const*)((const unsigned char*)m + 0x370) : *(const unsigned char* const*)(sub + 0x8);   // F51 offsets
            if (!vd) { strcpy_s(msg, n, "no vertex data"); return 1; }
            const unsigned char* el = (const unsigned char*)s_findElem(*(const void* const*)(vd + 0x10), 1 /* VES_POSITION */, 0);
            if (!el || *(const int*)(el + 0x10) != 2 /* VET_FLOAT3 */) { strcpy_s(msg, n, "no float3 position element"); return 1; }
            void* const* sp = s_getBuf(*(const void* const*)(vd + 0x18), *(const unsigned short*)el);
            void* buf = sp ? *sp : NULL;
            if (!buf) { strcpy_s(msg, n, "no position buffer"); return 1; }
            const int u = usage(buf); const bool shadow = s_hasShadow(buf);
            s_waveVSize = s_vsize(buf); s_waveCount = s_nverts(buf); s_wavePosOff = *(const size_t*)(el + 8);
            _snprintf_s(msg, n, _TRUNCATE, "group '%s', %u vertices x %u bytes, positions at +%u, buffer usage %d (6 = dynamic write-only), shadow %d",
                        group.c_str(), (unsigned)s_waveCount, (unsigned)s_waveVSize, (unsigned)s_wavePosOff, u, shadow ? 1 : 0);
            if (!(u & 2 /* HBU_DYNAMIC */)) return 2;   // something loaded it first with a static buffer: the test would be route A again
            if (!shadow || s_waveCount == 0 || s_waveCount > 20000 || s_waveVSize < s_wavePosOff + 12) return 2;
            const unsigned char* p = (const unsigned char*)BufLock(buf, 0, s_waveVSize * s_waveCount, 2 /* HBL_READ_ONLY: from the shadow */);
            if (!p) { strcpy_s(msg, n, "read lock returned NULL"); return 1; }
            s_waveRaw.assign(p, p + s_waveVSize * s_waveCount);
            BufUnlock(buf);
            s_waveBind.resize(s_waveCount * 3);
            s_waveTop = -1e9f; s_waveBottom = 1e9f;
            for (size_t v = 0; v < s_waveCount; ++v)
            {
                memcpy(&s_waveBind[v * 3], &s_waveRaw[v * s_waveVSize + s_wavePosOff], 12);
                const float y = s_waveBind[v * 3 + 1];
                if (y > s_waveTop) s_waveTop = y;
                if (y < s_waveBottom) s_waveBottom = y;
            }
            s_waveBuf = buf;
            return 0;
        }
        catch (std::exception& e) { strncpy_s(msg, n, e.what(), _TRUNCATE); return 3; }
        catch (...) { strcpy_s(msg, n, "unknown C++ exception"); return 3; }
    }
    static bool PrepareWaveMesh()
    {
        if (s_waveState) return s_waveState > 0;
        char msg[600] = ""; int r = 4;
        __try { r = PrepareWaveCpp(msg, sizeof(msg)); }
        __except (EXCEPTION_EXECUTE_HANDLER) { _snprintf_s(msg, sizeof(msg), _TRUNCATE, "SEH exception 0x%08X", GetExceptionCode()); r = 4; }
        char b[800];
        _snprintf_s(b, sizeof(b), _TRUNCATE, "vertex wave test (F92): %s %s: %s", MESH_WAVE_TEST,
                    r == 0 ? "loaded by LEAF" : r == 2 ? "NOT usable (static or unshadowed buffer)" : "load FAILED", msg);
        if (r == 0) RLog(b); else RErr(b);
        s_waveState = r == 0 ? 1 : -1;
        return r == 0;
    }
    // Every frame (at most every 10 ms): the lower part of the flap waves front/back, 0.6 units, travelling down.
    static void WaveTick(Ogre::Entity* e)
    {
        if (s_waveState <= 0 || !s_waveBuf || !e) return;
        const unsigned long long now = GetTickCount64();
        if (now - s_waveLast < 10) return;
        s_waveLast = now;
        const float t = (float)(now % 1000000ULL) / 1000.0f;
        const float span = (s_waveTop - s_waveBottom) > 0.01f ? (s_waveTop - s_waveBottom) : 1.0f;
        s_waveImg = s_waveRaw;
        for (size_t v = 0; v < s_waveCount; ++v)
        {
            float q[3] = { s_waveBind[v * 3], s_waveBind[v * 3 + 1], s_waveBind[v * 3 + 2] };
            const float a = (s_waveTop - q[1]) / span;   // 0 at the top edge (stays put), 1 at the bottom
            q[2] += a * 0.6f * sinf(6.2832f * 0.8f * t - a * 5.0f);
            memcpy(&s_waveImg[v * s_waveVSize + s_wavePosOff], q, 12);
        }
        char err[300] = "";
        const int r = WriteBuf(s_waveBuf, &s_waveImg[0], s_waveImg.size(), err, sizeof(err));
        if (r == 0)
        {
            if (s_waveWrites++ == 0) RLog("vertex wave test (F92): first write OK (lock / copy / unlock on LEAF's dynamic buffer)");
        }
        else
        {
            ++s_waveFails;
            char b[500];
            _snprintf_s(b, sizeof(b), _TRUNCATE, "vertex wave test (F92): write FAILED after %lld good writes: %s - writes off for the session (flap D stays still)", s_waveWrites, err);
            RErr(b);
            s_waveState = -1;
        }
        if (now - s_waveReport > 30000)
        {
            s_waveReport = now;
            char b[200];
            _snprintf_s(b, sizeof(b), _TRUNCATE, "vertex wave test (F92): %lld writes, %lld failures so far", s_waveWrites, s_waveFails);
            RLog(b);
        }
    }

    // Every frame: positions below the hips move forward/back in a slow wave (bind space, ~0.8 units = 8 cm).
    // ---- ClothWobbleMode=2: the vertex route in game (F95, 2026-11-04). The copy's cloned mesh gets, every frame, the
    // rest-pose positions + normals whose GPU skinning (Kenshi's 3 weights) lands on a shape LEAF chose: here the copy's
    // own skinned shape with the hem pushed DOWNWIND (Kenshi's wind direction, world space). Falsifiers: the still parts
    // drift from the body (wrong matrices or weights), the hem doesn't stream the same world way whichever way the
    // character faces (wrong model<->world rotation), striped or black shading (normals), `write FAILED` / a crash.
    // Step 2 (next): ClothNet + the sandbox's looseness rules instead of the push.
    static void VrReadM34(const unsigned char* src, leaf::VrM34& o)
    {   // an Ogre Matrix4 (16 floats, row-major): rows 0-2
        const float* f = (const float*)src;
        for (int i = 0; i < 3; ++i) for (int j = 0; j < 4; ++j) o.m[i][j] = f[i * 4 + j];
    }
    static int VrBuild(WobbleBuf& w, const char* meshName, const char* who)
    {
        char b[400];
        std::vector<unsigned char> bytes;
        if (SafeReadResourceBytes(meshName, bytes) <= 0) { _snprintf_s(b, sizeof(b), _TRUNCATE, "vertex route '%s': mesh file '%s' not readable - off", who, meshName); RLog(b); return -1; }
        MeshFileData mf;
        if (!ParseMeshFile(&bytes[0], bytes.size(), mf)) { _snprintf_s(b, sizeof(b), _TRUNCATE, "vertex route '%s': '%s' did not parse (%s) - off", who, meshName, mf.error.c_str()); RLog(b); return -1; }
        if (w.sub < 0 || w.sub >= (int)mf.subs.size()) { RLog("vertex route: submesh index out of range - off"); return -1; }
        const MeshSubData& s = mf.subs[w.sub];
        if (s.sharedVertices || s.vertexCount != w.count || s.positions.size() != (size_t)w.count * 3)
        {
            _snprintf_s(b, sizeof(b), _TRUNCATE, "vertex route '%s': submesh %d has %u vertices in the file, %u in the buffer%s - off", who, w.sub, s.vertexCount, (unsigned)w.count, s.sharedVertices ? " (shared geometry)" : "");
            RLog(b); return -1;
        }
        leaf::VrMesh& m = w.vr;
        m.n = w.count;
        m.rest = w.bind;   // the buffer's own positions (= the file's)
        if (w.hasNorm) { m.restN.resize(m.n * 3); for (size_t v = 0; v < m.n; ++v) memcpy(&m.restN[v * 3], &w.raw[v * w.vsize + w.normOff], 12); }
        else if (s.normals.size() == m.n * 3) m.restN = s.normals;
        else m.restN.assign(m.n * 3, 0.0f);
        m.idx = s.indices;
        std::vector<unsigned int> vv; std::vector<int> bb; std::vector<float> ww;
        for (size_t k = 0; k < s.weights.size(); ++k) { vv.push_back(s.weights[k].vertex); bb.push_back(s.weights[k].bone); ww.push_back(s.weights[k].weight); }
        leaf::VrSetWeights(m, vv, bb, ww);
        leaf::VrBuildWeld(m);
        float d = 0; for (size_t v = 0; v < m.n * 3; ++v) { const float e = fabsf(m.rest[v] - s.positions[v]); if (e > d) d = e; }
        _snprintf_s(b, sizeof(b), _TRUNCATE, "vertex route '%s': submesh %d ready: %u vertices, %u triangles, %u weights (bones up to %d), normals %s; buffer vs file positions differ by at most %.5f",
                    who, w.sub, (unsigned)m.n, (unsigned)(m.idx.size() / 3), (unsigned)s.weights.size(), m.maxBone, w.hasNorm ? "in the same buffer (rewritten)" : "elsewhere (positions only)", d);
        RLog(b);
        if (d > 0.01f) { RLog("vertex route: the buffer is not the file's vertex order - off"); return -1; }
        return 1;
    }
    struct VrCounters { long long frames, writes, fails; double msSum, msMax; float errMax; size_t movedLast; unsigned long long nextLog; VrCounters() : frames(0), writes(0), fails(0), msSum(0), msMax(0), errMax(0), movedLast(0), nextLog(0) {} };
    static VrCounters s_vrc;
    // returns false = turn the vertex route off for this buffer
    static bool VrFrame(GarmentCopy& g, WobbleBuf& w, const char* who, std::vector<unsigned char>& img)
    {
        LARGE_INTEGER f0, c0, c1; QueryPerformanceFrequency(&f0); QueryPerformanceCounter(&c0);
        const unsigned char* e = reinterpret_cast<const unsigned char*>(g.ent);
        const unsigned short nb = *(const unsigned short*)(e + 0x280);
        const unsigned char* bm = *(const unsigned char* const*)(e + 0x278);
        const unsigned char* wm = *(const unsigned char* const*)(e + 0x270);
        if (!bm || !wm || nb == 0 || nb > 256 || w.vr.maxBone >= (int)nb)
        {
            char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "vertex route '%s': bone matrices not usable (%u bones, mesh uses up to %d) - off", who, (unsigned)nb, w.vr.maxBone); RLog(b);
            return false;
        }
        std::vector<leaf::VrM34> bones(nb);
        for (unsigned short i = 0; i < nb; ++i) VrReadM34(bm + (size_t)i * 64, bones[i]);
        // world wind direction -> model space: world = P * bone, so P^-1 = bone * world^-1 (bone 0 of each array)
        float dir[3] = { 0, 0, -1 };   // fallback: straight behind
        {
            leaf::VrM34 w0; VrReadM34(wm, w0);
            const float wd[3] = { s_wind.haveDir ? s_wind.dirX : 1.0f, 0.0f, s_wind.haveDir ? s_wind.dirZ : 0.0f };
            float x[3];
            if (leaf::VrSolve(w0, wd, x)) { float md[3]; leaf::VrApplyDir(bones[0], x, md); const float l = sqrtf(md[0] * md[0] + md[1] * md[1] + md[2] * md[2]); if (l > 1e-6f) { dir[0] = md[0] / l; dir[1] = md[1] / l; dir[2] = md[2] / l; } }
        }
        std::vector<float> sk; leaf::VrSkin(w.vr, &bones[0], nb, sk);
        // the push: below the pelvis (rest y < 10, F28), growing to full strength 4 units lower; 1.2 units downwind, breathing slowly
        std::vector<float> tgt = sk;
        const float t = (float)(GetTickCount64() % 1000000ULL) / 1000.0f, amp = 1.2f * (0.8f + 0.2f * sinf(t * 1.7f));
        for (size_t v = 0; v < w.vr.n; ++v)
        {
            float a = (10.0f - w.vr.rest[v * 3 + 1]) / 4.0f; a = a < 0 ? 0 : (a > 1 ? 1 : a);
            if (a <= 0) continue;
            for (int i = 0; i < 3; ++i) tgt[v * 3 + i] += a * amp * dir[i];
        }
        std::vector<float> rp, rn;
        const leaf::VrStats st = leaf::VrWriteBack(w.vr, &bones[0], nb, tgt, sk, rp, rn);
        img = w.raw;
        for (size_t v = 0; v < w.vr.n; ++v)
        {
            memcpy(&img[v * w.vsize + w.posOff], &rp[v * 3], 12);
            if (w.hasNorm) memcpy(&img[v * w.vsize + w.normOff], &rn[v * 3], 12);
        }
        QueryPerformanceCounter(&c1);
        const double ms = (double)(c1.QuadPart - c0.QuadPart) * 1000.0 / (double)f0.QuadPart;
        ++s_vrc.frames; s_vrc.msSum += ms; if (ms > s_vrc.msMax) s_vrc.msMax = ms; if (st.maxErr > s_vrc.errMax) s_vrc.errMax = st.maxErr; s_vrc.movedLast = st.moved;
        if (st.degenerate && s_vrc.frames < 5) { char b[160]; _snprintf_s(b, sizeof(b), _TRUNCATE, "vertex route '%s': %u vertices could not be inverted (left at rest)", who, (unsigned)st.degenerate); RLog(b); }
        const unsigned long long now = GetTickCount64();
        if (now >= s_vrc.nextLog)
        {   // the rule logs while it works
            s_vrc.nextLog = now + 10000;
            char b[400]; _snprintf_s(b, sizeof(b), _TRUNCATE, "vertex route: %lld frames, %lld writes, %lld failed; last frame %u of %u vertices moved; re-skin error max %.5f units; maths %.2f ms mean / %.2f max; downwind in model space (%.2f, %.2f, %.2f)",
                                     s_vrc.frames, s_vrc.writes, s_vrc.fails, (unsigned)st.moved, (unsigned)w.vr.n, s_vrc.errMax, s_vrc.msSum / s_vrc.frames, s_vrc.msMax, dir[0], dir[1], dir[2]);
            RLog(b);
        }
        return true;
    }

    // ---- ClothWobbleMode=2 + VertexClothSim=1 (default): auto-cloth step 2 on the vertex route. The cloth itself lives in
    // AutoClothVertex.cpp / VertexCloth.h (no Kenshi code; the LEAF Sandbox runs the same code with VertexCloth=1): the
    // sandbox's looseness rules, ClothNet, body colliders from the skeleton, wind, ground; this function only hands it the
    // copy's matrices, Kenshi's wind and the terrain, and copies the cloth vertices into the buffer image.
    // Falsifiers (log): no "vertex cloth '<who>': ... particles" line, or "REFUSED" / "no usable body"; the summary line
    // "vertex cloth (last 10 s)" shows bad input / mismatches / teleports every window; the coat's still parts drift.
    static int VrReadFn(const std::string& name, std::vector<unsigned char>& out) { return SafeReadResourceBytes(name, out); }
    static void VrLogFn(const char* s) { RLog(s); }
    static void VrErrFn(const char* s) { RErr(s); }
    // -1 = off for this buffer, 0 = keep the last write, 1 = w.acvImg holds a new image
    static int VrClothFrame(GarmentCopy& g, WobbleBuf& w, const char* who)
    {
        leaf::acv::Host h; h.read = VrReadFn; h.log = VrLogFn; h.err = VrErrFn;
        leaf::acv::Config cfg; cfg.hz = g_settings.vertexClothHz;
        const unsigned long long now = GetTickCount64();
        if (!w.acv)
        {
            w.acv.reset(new leaf::acv::Cloth());
            if (!w.acv->Build(h, cfg, who, g.mesh, g.bodyMesh, w.sub, w.vr, now)) return -1;
            w.acvImg = w.raw; w.acvRest = w.vr.rest; w.acvRestN = w.vr.restN;
        }
        const unsigned char* e = reinterpret_cast<const unsigned char*>(g.ent);
        const unsigned short nb = *(const unsigned short*)(e + 0x280);
        const unsigned char* bm = *(const unsigned char* const*)(e + 0x278);
        const unsigned char* wm = *(const unsigned char* const*)(e + 0x270);
        if (!bm || !wm || nb == 0 || nb > 256 || w.vr.maxBone >= (int)nb)
        {
            char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "vertex cloth '%s': bone matrices not usable (%u bones, mesh uses up to %d) - off", who, (unsigned)nb, w.vr.maxBone); RLog(b);
            return -1;
        }
        static std::vector<leaf::VrM34> s_bones, s_worlds;   // scratch (game thread only)
        s_bones.resize(nb); s_worlds.resize(nb);
        for (unsigned short i = 0; i < nb; ++i) { VrReadM34(bm + (size_t)i * 64, s_bones[i]); VrReadM34(wm + (size_t)i * 64, s_worlds[i]); }
        // wind like the beads' (UpdateRig): the local speed x WindScale x gust along Kenshi's direction; model units / s^2
        float dx, dz, gust;
        if (s_wind.haveDir) { leaf::WindPushDir(s_wind, leaf::WindWobble(s_clock, 0.14f), dx, dz); gust = 0.6f * leaf::WindGust(s_clock, g_settings.windGusts); }
        else { const float ang = 0.6f + 0.35f * sinf(s_clock * 0.05f); dx = cosf(ang); dz = sinf(ang); gust = 0.6f + 0.4f * sinf(s_clock * 1.3f) * sinf(s_clock * 0.37f + 1.0f); }
        const Ogre::Vector3 at(s_worlds[0].m[0][3], s_worlds[0].m[1][3], s_worlds[0].m[2][3]);
        const float windSpeed = WindSpeedAt(s_world, at);
        const float accel = windSpeed * g_settings.windScale * gust * UNITS_PER_METRE_MODEL * g_settings.vertexClothWind;
        const float terrainY = UtilityT::getTerrainHeight(at.x, at.z);   // the controller takes the lower of this and the feet
        const int r = w.acv->Frame(h, cfg, w.vr, s_clock, now, &s_bones[0], &s_worlds[0], nb, dx, dz, accel, true, terrainY, w.acvRest, w.acvRestN);
        if (r <= 0) return r;
        const std::vector<int>& act = w.acv->Active();
        for (size_t i = 0; i < act.size(); ++i)
        {
            const size_t v = (size_t)act[i];
            if (v >= w.count) continue;
            memcpy(&w.acvImg[v * w.vsize + w.posOff], &w.acvRest[v * 3], 12);
            if (w.hasNorm) memcpy(&w.acvImg[v * w.vsize + w.normOff], &w.acvRestN[v * 3], 12);
        }
        return 1;
    }

    static void WriteWobble(GarmentCopy& g, const char* who)
    {
        const float t = (float)(GetTickCount64() % 1000000ULL) / 1000.0f;
        const float pelvisY = 10.0f;   // Kenshi's human bind pelvis height (F28)
        for (size_t k = 0; k < g.wobble.size(); )
        {
            WobbleBuf& w = g.wobble[k];
            std::vector<unsigned char>& img = g.wobbleScratch;
            const std::vector<unsigned char>* out = &img;
            if (g_settings.clothWobbleMode == 2)
            {   // the vertex route (F95)
                if (w.vrState == 0) w.vrState = VrBuild(w, g.mesh, who);
                if (w.vrState > 0 && g_settings.vertexClothSim)
                {   // auto-cloth step 2: the real cloth (AutoClothVertex.cpp)
                    const int vc = VrClothFrame(g, w, who);
                    if (vc < 0) { w.vrState = -1; g.wobble.erase(g.wobble.begin() + k); continue; }
                    if (vc == 0) { ++k; continue; }   // nothing new this frame (paused, VertexClothHz): the buffer keeps its shape
                    out = &w.acvImg;
                }
                else if (w.vrState < 0 || !VrFrame(g, w, who, img)) { w.vrState = -1; g.wobble.erase(g.wobble.begin() + k); continue; }
            }
            else
            {
                img = w.raw;
                for (size_t v = 0; v < w.count; ++v)
                {
                    float q[3] = { w.bind[v * 3], w.bind[v * 3 + 1], w.bind[v * 3 + 2] };
                    float a = (pelvisY - q[1]) / 4.0f; a = a < 0 ? 0 : (a > 1 ? 1 : a);
                    q[2] += a * 0.8f * sinf(6.2832f * 0.6f * t + q[1] * 0.8f);
                    memcpy(&img[v * w.vsize + w.posOff], q, 12);
                }
            }
            char err[300] = "";
            const int r = WriteBuf(w.buf, &(*out)[0], out->size(), err, sizeof(err));
            if (g_settings.clothWobbleMode == 2) { if (r == 0) ++s_vrc.writes; else ++s_vrc.fails; }
            if (r == 0)
            {
                if (g.wobbleFrames == 0)
                {
                    char b[300]; _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth wobble '%s': buffer %u written (%s buffer)", who, (unsigned)k, w.dynamic ? "LEAF's dynamic" : "the clone's own");
                    RLog(b);
                }
                ++k; continue;
            }
            char b[500]; _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth wobble '%s': writing buffer %u (%s) failed: %s", who, (unsigned)k, w.dynamic ? "dynamic" : "clone's own", err);
            RLog(b);
            if (false && !w.dynamic)   // disabled 2026-10-30: the new dynamic buffer could not be locked (NULL) and left the copy drawing an empty buffer
            {
                char e2[300] = "";
                const int s = SwapToDynamic(w, e2, sizeof(e2));
                _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth wobble '%s': swap to a dynamic buffer %s%s", who, s == 0 ? "done - retrying next frame" : "FAILED: ", s == 0 ? "" : e2);
                RLog(b);
                if (s == 0) { ++k; continue; }
            }
            g.wobble.erase(g.wobble.begin() + k);   // give up on this buffer
        }
        if (++g.wobbleFrames == 120)
        {
            char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth wobble '%s': 120 frames written to %u buffer(s) - the hem should be waving", who, (unsigned)g.wobble.size());
            RLog(b);
        }
    }
    static void SafeWriteWobble(GarmentCopy& g, const char* who)
    {
        __try { WriteWobble(g, who); }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            g.wobble.clear();
            char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth wobble '%s': FAULT while writing vertices - wobble off for this copy", who); RLog(b);
        }
    }

    // The skeleton the body is really DRAWN with: the body entity's own skeleton instance. ap->getSkeleton() can
    // differ (suspected: copies froze in their last walking pose when Bombingham stopped, 2026-10-30 17:00).
    static Ogre::OldSkeletonInstance* LiveBodySkel(AppearanceBase* ap)
    {
        Ogre::Entity* b = ap->getBody();
        Ogre::OldSkeletonInstance* sk = b ? EntitySkeleton(b) : NULL;
        return sk ? sk : ap->getSkeleton();
    }

    // Build LEAF's copy of one worn entity. On any problem the copy is removed and the original stays.
    static bool CreateCopy(ClothScan& c, AppearanceBase* ap, Ogre::Entity* src, GarmentCopy& g, const char* who)
    {
        char b[400];
        Ogre::SceneNode* cn = ap->getSceneNode();
        if (!cn) return false;
        if (!c.space) { c.space = cn->getParentSceneNode(); c.sm = cn->getCreator(); }
        if (!c.space || !c.sm) return false;
        Ogre::OldSkeletonInstance* bodySk = LiveBodySkel(ap);
        if (!bodySk) return false;
        if (bodySk != ap->getSkeleton())
        {
            _snprintf_s(b, sizeof(b), _TRUNCATE, "garment copy '%s': the body entity is drawn with another skeleton than the appearance reports - following the body entity's", who);
            RLog(b);
        }
        const std::string meshName = src->getMesh()->getName();
        strncpy_s(g.who, sizeof(g.who), who, _TRUNCATE);
        strncpy_s(g.mesh, sizeof(g.mesh), meshName.c_str(), _TRUNCATE);
        g.src = src;
        g.bodySk = bodySk;
        g.bodyEnt = ap->getBody();
        if (g.bodyEnt) strncpy_s(g.bodyMesh, sizeof(g.bodyMesh), g.bodyEnt->getMesh()->getName().c_str(), _TRUNCATE);
        std::string useMesh = meshName;
        // AutoClothRoute=bones: the rigged mesh (cloth bones), checked like every LEAF skinned mesh (F77); a garment that
        // gets it never also gets the wobble / vertex route below. One line per copy says which route it got.
        // packs: only their strap tassels are rigged (PackStraps=1, LooseParams::packStraps); the bag still swings as one piece
        const std::string rigMesh = (!g.isPack || g_settings.packStraps) ? acbp::RigMesh(src, bodySk) : std::string();
        if (!rigMesh.empty())
        {
            if (MeshLayoutOk(rigMesh.c_str(), src->getNumSubEntities() ? src->getSubEntity(0)->getMaterialName().c_str() : "")) useMesh = rigMesh;
            else acbp::Refuse(src, bodySk, "layout check failed (F77)");
        }
        if (g.isHead && (rigMesh.empty() || useMesh != rigMesh))
        {   // headwear is only ever copied through its tail rig: no wobble or plain copy of a hat (it would just duplicate it)
            _snprintf_s(b, sizeof(b), _TRUNCATE, "head tails '%s' %s: no tail rig (%s) - the hat stays as Kenshi draws it", who, meshName.c_str(), acbp::Note(src, bodySk).c_str());
            RLog(b);
            return false;
        }
        if (g.isStrips && (rigMesh.empty() || useMesh != rigMesh))
        {   // class-kept armour is only ever copied through its strips-only rig (2026-11-21): never a plain copy of a plate
            _snprintf_s(b, sizeof(b), _TRUNCATE, "armour strips '%s' %s: no strips-only rig (%s) - the armour stays as Kenshi draws it", who, meshName.c_str(), acbp::Note(src, bodySk).c_str());
            RLog(b);
            return false;
        }
        if (g.isStrips)
        {
            _snprintf_s(b, sizeof(b), _TRUNCATE, "armour strips '%s' %s: copy made from the strips-only rig %s; the plate stays, its strips swing", who, meshName.c_str(), useMesh.c_str());
            RLog(b);
        }
        if (g.isHead)
        {
            _snprintf_s(b, sizeof(b), _TRUNCATE, "head tails '%s' %s: copy made from the tail rig %s; the tails swing from the band", who, meshName.c_str(), useMesh.c_str());
            RLog(b);
        }
        if (g.isPack && useMesh == rigMesh && !rigMesh.empty())
        {   // the tassels' rig: its mesh links its own skeleton (body bones + the tassels' chain bones), no re-link needed
            _snprintf_s(b, sizeof(b), _TRUNCATE, "pack sway '%s' %s: copy made from the tassel rig %s, main bone %d tilts (strength %.0f%%, %.1f Hz, damping %.2f, max %.0f deg, bob %.2f); the tassels swing from it",
                        who, meshName.c_str(), useMesh.c_str(), g.packRig.bone, g_settings.packSwayPct, g_settings.packSwayHz, g_settings.packSwayDamp, g_settings.packSwayMaxDeg, g_settings.packSwayBob);
            RLog(b);
        }
        else if (g.isPack)
        {
            // Kenshi's backpacks link no skeleton (they borrow the body's when worn): a copy of them got none and was
            // thrown away at once (D466 2026-11-14 20:15, "has no skeleton - not copied"). Copy the re-linked mesh instead.
            const std::string pm = acbp::PackMesh(src, bodySk, who);
            if (!pm.empty())
            {
                if (MeshLayoutOk(pm.c_str(), src->getNumSubEntities() ? src->getSubEntity(0)->getMaterialName().c_str() : "")) useMesh = pm;
                else { _snprintf_s(b, sizeof(b), _TRUNCATE, "pack sway '%s' %s: re-linked mesh failed the layout check (F77) - original mesh", who, meshName.c_str()); RLog(b); }
            }
            _snprintf_s(b, sizeof(b), _TRUNCATE, "pack sway '%s' %s: copy made from %s, main bone %d tilts (strength %.0f%%, %.1f Hz, damping %.2f, max %.0f deg, bob %.2f)",
                        who, meshName.c_str(), useMesh.c_str(), g.packRig.bone, g_settings.packSwayPct, g_settings.packSwayHz, g_settings.packSwayDamp, g_settings.packSwayMaxDeg, g_settings.packSwayBob);
            RLog(b);
        }
        else if (useMesh == meshName && g_settings.autoClothRoute)
        {
            _snprintf_s(b, sizeof(b), _TRUNCATE, "auto-cloth route '%s' %s: %s (%s)", who, meshName.c_str(),
                        (g_settings.clothWobble && g_settings.clothWobbleMode == 2 && g_settings.clothCopyMethod != 0) ? "VERTEX (ClothWobbleMode=2)" : "plain copy",
                        acbp::Note(src, bodySk).c_str());
            RLog(b);
        }
        if (!g.isPack && useMesh == meshName && g_settings.clothWobble && g_settings.clothCopyMethod != 0 && D3D11BuildOk())
        {
            const std::string cl = CloneWornMesh(src->getMesh().get(), who);
            if (!cl.empty())
            {
                useMesh = cl;
                _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth wobble '%s': %s cloned as %s", who, meshName.c_str(), cl.c_str());
                RLog(b);
            }
        }
        g.ent = c.sm->createEntity(useMesh);
        LogPtr("+ created", who, useMesh.c_str(), g.ent, NULL, g.bodyEnt, bodySk);   // alive from here, even if setup fails below
        if (!g.isPack && useMesh != meshName && useMesh != rigMesh)   // the wobble clone only, never the bone route's rig or a re-linked pack
        {
            s_wobStep = 0;
            const int n = SafeSetupWobble(g, who);
            if (n < 0) { g.wobble.clear(); _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth wobble '%s': FAULT setting up the buffers at step %d", who, s_wobStep); RLog(b); }
            _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth wobble '%s': %d position buffer(s) ready%s", who, n, n <= 0 ? " - NOTHING TO WAVE" : "");
            RLog(b);
        }
        // like Kenshi's worn items: keep Ogre's animation worker from applying animation states to our skeleton
        // (that path aborted the game on squad switches, F48); LEAF poses the bones itself
        // Skip Ogre's animation-state update (its path aborted on squad switches, F48). Kenshi's Entity::updateAnimation
        // then never refreshes the bone matrices (OgreMain 0xC1620: cacheBoneMatrices only when !skip), which froze the
        // copies in their bind pose since 7633290; so UpdateCopy calls the exported cacheBoneMatrices itself (F49).
        if (ResolveSkipAnim()) s_setSkipAnim(g.ent, true);
        if (s_leafCopies.insert(g.ent).second) ++s_copiesMade;   // made = entities that entered the set (see DestroyCopy)
        g.node = c.space->createChildSceneNode();
        // the worn item's own materials (Kenshi may give each character its own dyed clone)
        const size_t nSub = g.ent->getNumSubEntities(), nSrcSub = src->getNumSubEntities();
        for (size_t i = 0; i < nSub && i < nSrcSub; ++i)
            g.ent->getSubEntity(i)->setMaterialName(src->getSubEntity(i)->getMaterialName());
        {   // copy guard: a material that is not the mesh's own is logged, never replaced (Kenshi gives dyed items their own clones)
            const Ogre::MeshPtr& sm = src->getMesh();
            for (size_t i = 0; i < nSrcSub && i < (size_t)sm->getNumSubMeshes(); ++i)
            {
                const std::string& cur = src->getSubEntity(i)->getMaterialName();
                const std::string& own = sm->getSubMesh((unsigned short)i)->getMaterialName();
                if (cur == own) continue;
                ++s_guardMatDiff;
                if (s_guardMatLogged.size() < 64 && s_guardMatLogged.insert(meshName).second)
                {
                    _snprintf_s(b, sizeof(b), _TRUNCATE, "copy guard '%s': %s sub %u wears material '%s', the mesh's own is '%s' (a dyed item, or another plugin swapped it; the copy keeps what the item wears)",
                                who, meshName.c_str(), (unsigned)i, cur.c_str(), own.c_str());
                    RLog(b);
                }
                break;
            }
        }
        {   // copy guard: worn items carry visibility bit 4 (attachments research 2026-11-03); flags of 0 or without it (another plugin
            // hid the item that way) would make the copy invisible for good: take the body's flags + the worn-item bit instead
            unsigned int vf = src->getVisibilityFlags();
            if (vf == 0 || !(vf & 4u))
            {
                const Ogre::Entity* be = ap->getBody();
                const unsigned int nf = (be ? be->getVisibilityFlags() : 0u) | 4u;
                ++s_guardFlagsFixed;
                _snprintf_s(b, sizeof(b), _TRUNCATE, "copy guard '%s': %s had visibility flags 0x%X (no worn-item bit 4) - the copy uses 0x%X", who, meshName.c_str(), vf, nf);
                RLog(b);
                vf = nf;
            }
            g.ent->setVisibilityFlags(vf);
        }
        g.ent->setRenderQueueGroup(src->getRenderQueueGroup());
        g.ent->setCastShadows(true);
        s_setVisible(g.ent, false);   // shown after its first pose, so it never draws a frame in the bind pose
        g.node->attachObject(g.ent);
        if (!EnsureSkelOffset(ap, ap->getBody(), g.ent)) { DestroyCopy(c, g, false); return false; }
        if (g_settings.clothCopyMethod == 0)
        {
            // Kenshi's own recipe for worn items (AppearanceBase::attachEntity, RVA 0x52C9F0, F45):
            // setSkipAnimationStateUpdate(true), then shareSkeletonInstanceWith(the BODY entity).
            // Sharing with the worn item and without the skip crashed in Ogre's skeleton update (15:43).
            Ogre::Entity* bodyEnt = ap->getBody();
            if (!bodyEnt || !ResolveSkipAnim()) { DestroyCopy(c, g, false); return false; }
            s_setSkipAnim(g.ent, true);
            g.ent->shareSkeletonInstanceWith(bodyEnt);
            if (!g_settings.clothCopyBeside && bodyEnt->getParentSceneNode())
            {
                // like Kenshi: on the body's own node, so anything Kenshi hangs on this skeleton follows the character
                g.node->detachObject(g.ent);
                c.sm->destroySceneNode(g.node);
                g.node = NULL;
                g.host = bodyEnt->getParentSceneNode();
                g.host->attachObject(g.ent);
            }
            g.shared = true;
            g.sk = EntitySkeleton(g.ent);
            LogPtr("+ copy shared-skeleton", who, meshName.c_str(), g.ent, g.sk, bodyEnt, bodySk);
            _snprintf_s(b, sizeof(b), _TRUNCATE,
                "garment copy '%s': %s copied with a SHARED skeleton (same instance as the worn item: %s, as the body: %s); %u sub-entities' materials",
                who, meshName.c_str(), g.sk == EntitySkeleton(src) ? "yes" : "NO", g.sk == bodySk ? "yes" : "no",
                (unsigned)(nSub < nSrcSub ? nSub : nSrcSub));
            RLog(b);
            return g.sk != NULL;
        }
        g.sk = EntitySkeleton(g.ent);
        LogPtr("+ copy own-skeleton", who, meshName.c_str(), g.ent, g.sk, g.bodyEnt, bodySk);
        if (SkeletonBonesOrMinus1(g.sk) <= 0)
        {
            _snprintf_s(b, sizeof(b), _TRUNCATE, "garment copy '%s': %s has no skeleton - not copied", who, meshName.c_str());
            RLog(b); DestroyCopy(c, g, false); return false;
        }
        // drive every copy bone that has a body bone of the same name
        const unsigned short nb = g.sk->getNumBones();
        unsigned int unmatched = 0;
        for (unsigned short i = 0; i < nb; ++i)
        {
            Ogre::OldBone* d = g.sk->getBone(i);
            Ogre::OldBone* s = FindBone(bodySk, d->getName().c_str());
            if (!s) { ++unmatched; continue; }
            Ogre::OldNode* dp = d->getParent();
            Ogre::OldBone* sp = NULL;
            if (dp)
            {
                sp = FindBone(bodySk, dp->getName().c_str());
                if (!sp) { ++unmatched; continue; }   // parent not in the body: leave this bone at rest
            }
            d->setManuallyControlled(true);
            // same inheritance as the body bone (Kenshi may scale a bone, e.g. the head, without passing it on)
            d->setInheritOrientation(s->getInheritOrientation());
            d->setInheritScale(s->getInheritScale());
            g.dst.push_back(d); g.srcB.push_back(s); g.srcP.push_back(sp);
            g.dstP.push_back(dp ? static_cast<Ogre::OldBone*>(dp) : NULL);
        }
        _snprintf_s(b, sizeof(b), _TRUNCATE,
            "garment copy '%s': %s copied (%u of %u sub-entities' materials, first '%s'); %u of %u bones follow the body%s; skeletons: copy '%s', body '%s'",
            who, meshName.c_str(), (unsigned)(nSub < nSrcSub ? nSub : nSrcSub), (unsigned)nSrcSub,
            nSrcSub ? src->getSubEntity(0)->getMaterialName().c_str() : "-",
            (unsigned)g.dst.size(), (unsigned)nb, unmatched ? " (the rest stay at rest)" : "",
            g.sk->getName().c_str(), bodySk->getName().c_str());
        RLog(b);
        if (g.dst.empty() || !ResolveBindPose()) { DestroyCopy(c, g, false); return false; }
        if (!rigMesh.empty() && useMesh == rigMesh)
        {   // bone route: the copy's skeleton must be the rig's (body handles + cloth bones), then its cloth driver
            g.acb = acbp::Attach(src, bodySk, g.ent, g.sk, who);
            if (!g.acb) { DestroyCopy(c, g, false); return false; }
        }
        {
            // which body bones are special: not inheriting scale/orientation, or scaled away from 1
            std::string noInh, scaled;
            int nNo = 0, nSc = 0;
            for (size_t i = 0; i < g.srcB.size(); ++i)
            {
                const Ogre::OldBone* s = g.srcB[i];
                if ((!s->getInheritScale() || !s->getInheritOrientation()) && nNo++ < 8)
                {
                    noInh += " "; noInh += s->getName();
                    noInh += !s->getInheritScale() ? "(noScale)" : ""; noInh += !s->getInheritOrientation() ? "(noOri)" : "";
                }
                const Ogre::Vector3 ls = s->getScale();
                if ((fabsf(ls.x - 1) > 0.02f || fabsf(ls.y - 1) > 0.02f || fabsf(ls.z - 1) > 0.02f) && nSc++ < 8)
                {
                    char sb[96]; _snprintf_s(sb, sizeof(sb), _TRUNCATE, " %s(%.2f,%.2f,%.2f)", s->getName().c_str(), ls.x, ls.y, ls.z);
                    scaled += sb;
                }
            }
            _snprintf_s(b, sizeof(b), _TRUNCATE, "garment copy '%s': body bones not inheriting: %d%s | locally scaled: %d%s",
                        who, nNo, noInh.c_str(), nSc, scaled.c_str());
            RLog(b);
        }
        return true;
    }
    static int SafeCreateCopy(ClothScan& c, AppearanceBase* ap, Ogre::Entity* src, GarmentCopy& g, const char* who)
    {
        __try { return CreateCopy(c, ap, src, g, who) ? 1 : 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { SafeDestroyCopy(c, g, false); return -1; }
    }

    // Pose the copy like the body (model space, from the body bones' derived transforms, so it doesn't
    // matter how Kenshi writes its bones), place it like the character node, then hide the original.
    // Where a copy bone must be (model space) so that it SKINS a vertex exactly like the body bone does.
    // Kenshi draws the worn item with the BODY's skeleton, i.e. its binding pose; our copy has the binding
    // pose of the garment mesh's own .skeleton file, which can differ (animation mods replace the body
    // skeleton: a coat flared out huge and a cape spread like wings, clips 2026-10-26 12:50-12:52).
    // Ogre skins with  p = D.pos + R*(S*(v + BI.pos)),  R = D.ori*BI.ori,  S = D.scale*BI.scale.
    // Equal R and S for both bones, and   D.pos_copy = D.pos_body + R*(S*(BI.pos_body - BI.pos_copy)).
    struct BoneXf { Ogre::Vector3 p; Ogre::Quaternion q; Ogre::Vector3 s; };
    static BoneXf SkinMatchTarget(const Ogre::OldBone* body, const Ogre::OldBone* copy)
    {
        const Ogre::Quaternion R = body->_getDerivedOrientation() * s_bindInvOri(body);
        const Ogre::Vector3 S = body->_getDerivedScale() * s_bindInvScale(body);
        BoneXf x;
        x.q = R * s_bindInvOri(copy).Inverse();
        x.s = S / s_bindInvScale(copy);
        x.p = body->_getDerivedPosition() + R * (S * (s_bindInvPos(body) - s_bindInvPos(copy)));
        return x;
    }
    // skinned position of a model-space vertex v under one bone
    static Ogre::Vector3 SkinUnder(const Ogre::OldBone* b, const Ogre::Vector3& v)
    {
        const Ogre::Quaternion R = b->_getDerivedOrientation() * s_bindInvOri(b);
        const Ogre::Vector3 S = b->_getDerivedScale() * s_bindInvScale(b);
        return b->_getDerivedPosition() + R * (S * (v + s_bindInvPos(b)));
    }

    // OldBone's two body-proportion vectors (offsets read from this OgreMain's OldBone::updateFromParentImpl, F47)
    static const size_t OLDBONE_PROP_A = 0x168, OLDBONE_PROP_B = 0x174;
    static void CopyBoneProportions(const Ogre::OldBone* src, Ogre::OldBone* dst)
    {
        const unsigned char* s = reinterpret_cast<const unsigned char*>(src);
        unsigned char* d = reinterpret_cast<unsigned char*>(dst);
        memcpy(d + OLDBONE_PROP_A, s + OLDBONE_PROP_A, 24);   // A (3 floats) then B (3 floats)
    }
    static void BoneProportions(const Ogre::OldBone* b, float out[6])
    {
        memcpy(out, reinterpret_cast<const unsigned char*>(b) + OLDBONE_PROP_A, 24);
    }

    // The matrix Ogre actually skins with, through OgreMain's export (not LEAF's own formula).
    typedef void (__fastcall *OffsetXfFn)(const Ogre::OldBone*, Ogre::Matrix4&);
    static OffsetXfFn s_offsetXf = NULL;
    static bool ResolveOffsetXf()
    {
        if (s_offsetXf) return true;
        HMODULE ogre = GetModuleHandleA("OgreMain_x64.dll");
        if (ogre) s_offsetXf = (OffsetXfFn)GetProcAddress(ogre, "?_getOffsetTransform@OldBone@Ogre@@QEBAXAEAVMatrix4@2@@Z");
        return s_offsetXf != NULL;
    }
    static void LogOffsetCheck(GarmentCopy& g, const char* who)
    {
        if (!ResolveOffsetXf()) { RLog("garment copy: _getOffsetTransform export not found"); return; }
        float worst = 0; size_t wi = 0; Ogre::Matrix4 wb, wc;
        for (size_t i = 0; i < g.dst.size(); ++i)
        {
            Ogre::Matrix4 mb, mc;
            s_offsetXf(g.srcB[i], mb); s_offsetXf(g.dst[i], mc);
            float d = 0;
            for (int r = 0; r < 3; ++r) for (int c = 0; c < 4; ++c) { const float e = fabsf(mb[r][c] - mc[r][c]); if (e > d) d = e; }
            if (d > worst) { worst = d; wi = i; wb = mb; wc = mc; }
        }
        char b[700];
        if (worst > 0)
            _snprintf_s(b, sizeof(b), _TRUNCATE,
                "garment copy '%s': SKIN MATRIX check: worst difference %.4f at %s | body rows (%.3f %.3f %.3f %.2f)(%.3f %.3f %.3f %.2f)(%.3f %.3f %.3f %.2f) | copy rows (%.3f %.3f %.3f %.2f)(%.3f %.3f %.3f %.2f)(%.3f %.3f %.3f %.2f)",
                who, worst, g.dst[wi]->getName().c_str(),
                wb[0][0], wb[0][1], wb[0][2], wb[0][3], wb[1][0], wb[1][1], wb[1][2], wb[1][3], wb[2][0], wb[2][1], wb[2][2], wb[2][3],
                wc[0][0], wc[0][1], wc[0][2], wc[0][3], wc[1][0], wc[1][1], wc[1][2], wc[1][3], wc[2][0], wc[2][1], wc[2][2], wc[2][3]);
        else _snprintf_s(b, sizeof(b), _TRUNCATE, "garment copy '%s': SKIN MATRIX check: identical over %u bones", who, (unsigned)g.dst.size());
        RLog(b);
    }

    // Copy vs worn item, everything except the skeleton (which matched exactly, 2026-10-27): mesh, vertex animation,
    // hardware skinning, vertex programs, custom parameters, nodes. All through OgreMain exports.
    typedef const Ogre::AxisAlignedBox& (__fastcall *BoundsFn)(const Ogre::Mesh*);
    typedef size_t (__fastcall *PoseCountFn)(const Ogre::Mesh*);
    typedef bool (__fastcall *EntBoolFn)(const Ogre::Entity*);
    typedef bool (__fastcall *EntBoolNcFn)(Ogre::Entity*);
    typedef int (__fastcall *EntIntFn)(const Ogre::Entity*);
    typedef const Ogre::String& (__fastcall *VpNameFn)(const Ogre::Pass*);
    typedef const Ogre::Vector4& (__fastcall *CustomFn)(const Ogre::Renderable*, size_t);
    static int SafeCustom(CustomFn fn, const Ogre::Renderable* r, size_t i, Ogre::Vector4& out)
    {
        __try { out = fn(r, i); return 1; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    }
    static void DescribeEntity(const char* tag, Ogre::Entity* e, std::string& s)
    {
        HMODULE og = GetModuleHandleA("OgreMain_x64.dll");
        BoundsFn bounds = (BoundsFn)GetProcAddress(og, "?getBounds@Mesh@Ogre@@QEBAAEBVAxisAlignedBox@2@XZ");
        PoseCountFn poses = (PoseCountFn)GetProcAddress(og, "?getPoseCount@Mesh@Ogre@@QEBA_KXZ");
        EntBoolFn vtxAnim = (EntBoolFn)GetProcAddress(og, "?hasVertexAnimation@Entity@Ogre@@QEBA_NXZ");
        EntBoolNcFn hw = (EntBoolNcFn)GetProcAddress(og, "?isHardwareAnimationEnabled@Entity@Ogre@@QEAA_NXZ");
        EntIntFn swReq = (EntIntFn)GetProcAddress(og, "?getSoftwareAnimationRequests@Entity@Ogre@@QEBAHXZ");
        VpNameFn vp = (VpNameFn)GetProcAddress(og, "?getVertexProgramName@Pass@Ogre@@QEBAAEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@XZ");
        CustomFn cust = (CustomFn)GetProcAddress(og, "?getCustomParameter@Renderable@Ogre@@QEBAAEBVVector4@2@_K@Z");
        char b[600];
        const Ogre::Mesh* m = e->getMesh().get();
        Ogre::Vector3 mn(0, 0, 0), mx(0, 0, 0);
        if (bounds && m) { const Ogre::AxisAlignedBox& bb = bounds(m); mn = bb.getMinimum(); mx = bb.getMaximum(); }
        Ogre::SceneNode* pn = e->getParentSceneNode();
        const Ogre::Vector3 ns = pn ? pn->_getDerivedScaleUpdated() : Ogre::Vector3(0, 0, 0);
        _snprintf_s(b, sizeof(b), _TRUNCATE, " | %s: mesh %p bounds (%.2f,%.2f,%.2f)-(%.2f,%.2f,%.2f) poses %d vtxAnim %d hwSkin %d swReq %d node %p scale (%.3f,%.3f,%.3f)",
            tag, (const void*)m, mn.x, mn.y, mn.z, mx.x, mx.y, mx.z, poses && m ? (int)poses(m) : -1, vtxAnim ? (int)vtxAnim(e) : -1,
            hw ? (int)hw(e) : -1, swReq ? swReq(e) : -1, (void*)pn, ns.x, ns.y, ns.z);
        s += b;
        for (size_t i = 0; i < e->getNumSubEntities() && i < 2; ++i)
        {
            Ogre::SubEntity* se = e->getSubEntity(i);
            const Ogre::MaterialPtr& mat = se->getMaterial();
            Ogre::Technique* tq = mat.isNull() ? NULL : mat->getTechnique(0);
            Ogre::Pass* ps = tq ? tq->getPass(0) : NULL;
            _snprintf_s(b, sizeof(b), _TRUNCATE, " sub%u mat %p vp '%s'", (unsigned)i, (const void*)mat.get(), ps && vp ? vp(ps).c_str() : "?");
            s += b;
            if (cust)
                for (size_t k = 0; k < 4; ++k)
                {
                    Ogre::Vector4 v;
                    if (SafeCustom(cust, se, k, v)) { _snprintf_s(b, sizeof(b), _TRUNCATE, " c%u=(%.2f,%.2f,%.2f,%.2f)", (unsigned)k, v.x, v.y, v.z, v.w); s += b; }
                }
        }
    }
    // What the GPU really used last frame: each entity's cached bone matrices (Entity::_getBoneMatrices export),
    // and whether Kenshi edits body bones after its own hierarchy update (Kenshi's rule, F47).
    typedef const Ogre::Matrix4* (__fastcall *EntBoneMatsFn)(const Ogre::Entity*);
    static void LogGpuAndPostEdit(GarmentCopy& g, const char* who)
    {
        HMODULE og = GetModuleHandleA("OgreMain_x64.dll");
        EntBoneMatsFn bm = (EntBoneMatsFn)GetProcAddress(og, "?_getBoneMatrices@Entity@Ogre@@QEBAPEBVMatrix4@2@XZ");
        char b[900];
        if (bm && ResolveOffsetXf())
        {
            // the copy's own cached GPU matrices vs the body bones' offset transforms (= what the worn item, which
            // shares the body skeleton, is skinned with; the worn entity's own array isn't valid: shared)
            const Ogre::Matrix4* mc = bm(g.ent);
            const unsigned short nb = g.sk->getNumBones();
            if (mc && g.dst.size() == nb)
            {
                float worst = 0; int wi = -1; std::string list;
                for (unsigned short i = 0; i < nb; ++i)
                {
                    Ogre::Matrix4 mb; s_offsetXf(g.srcB[i], mb);
                    float d = 0;
                    for (int r = 0; r < 3; ++r) for (int c = 0; c < 4; ++c) { const float e = fabsf(mb[r][c] - mc[i][r][c]); if (e > d) d = e; }
                    if (d > 0.01f && list.size() < 300) { char s[64]; _snprintf_s(s, sizeof(s), _TRUNCATE, " %s=%.2f", g.dst[i]->getName().c_str(), d); list += s; }
                    if (d > worst) { worst = d; wi = i; }
                }
                Ogre::Matrix4 m0; s_offsetXf(g.srcB[wi >= 0 ? wi : 0], m0);
                const Ogre::Matrix4& c0 = mc[wi >= 0 ? wi : 0];
                _snprintf_s(b, sizeof(b), _TRUNCATE,
                    "garment copy '%s': GPU check (copy's cached matrices vs body offsets) worst %.3f at %s; off by >0.01:%s | body row0 (%.3f %.3f %.3f %.2f) copy row0 (%.3f %.3f %.3f %.2f)",
                    who, worst, wi >= 0 ? g.dst[wi]->getName().c_str() : "-", list.empty() ? " none" : list.c_str(),
                    m0[0][0], m0[0][1], m0[0][2], m0[0][3], c0[0][0], c0[0][1], c0[0][2], c0[0][3]);
            }
            else _snprintf_s(b, sizeof(b), _TRUNCATE, "garment copy '%s': GPU check skipped (matrices %p, %u of %u bones driven)", who, (const void*)mc, (unsigned)g.dst.size(), (unsigned)nb);
            RLog(b);
        }
        // Kenshi's rule: derivedPos = parentPos + parentOri*(parentScale.y*(B*localPos)), derivedOri = parentOri*localOri
        std::string list; float worst = 0; size_t wi = 0;
        for (size_t i = 0; i < g.srcB.size(); ++i)
        {
            const Ogre::OldBone* s = g.srcB[i]; const Ogre::OldBone* p = g.srcP[i];
            if (!p) continue;
            float pr[6]; BoneProportions(s, pr);
            const Ogre::Vector3 lp = s->getPosition();
            const Ogre::Vector3 pred = p->_getDerivedPosition() + p->_getDerivedOrientation() * (p->_getDerivedScale().y * Ogre::Vector3(pr[3] * lp.x, pr[4] * lp.y, pr[5] * lp.z));
            const float dp = (pred - s->_getDerivedPosition()).length();
            const Ogre::Quaternion qd = (p->_getDerivedOrientation() * s->getOrientation()).Inverse() * s->_getDerivedOrientation();
            float w = fabsf(qd.w); if (w > 1) w = 1;
            const float da = 2.0f * acosf(w) * 57.2958f;
            if ((dp > 0.01f || da > 0.5f) && list.size() < 300) { char sb[80]; _snprintf_s(sb, sizeof(sb), _TRUNCATE, " %s(%.2f,%.1fdeg)", s->getName().c_str(), dp, da); list += sb; }
            if (dp > worst) { worst = dp; wi = i; }
        }
        _snprintf_s(b, sizeof(b), _TRUNCATE, "garment copy '%s': body bones edited after Kenshi's update:%s", who, list.empty() ? " none" : list.c_str());
        RLog(b);
    }

    static void LogEntityCompare(GarmentCopy& g, const char* who)
    {
        std::string s = std::string("garment copy '") + who + "': ENTITY compare";
        DescribeEntity("worn", g.src, s);
        DescribeEntity("copy", g.ent, s);
        RLog(s.c_str());
    }

    static void LogPoseCheck(GarmentCopy& g, const char* who)
    {
        LogOffsetCheck(g, who);
        LogGpuAndPostEdit(g, who);
        // compare every driven copy bone with its body bone, both in their entity's model space:
        // if the copy is posed right these match to ~0
        // skin a few test points (the bone's own bind origin and +-1 unit) under the copy bone and the body bone:
        // if the copy is right they land in the same place. Also report how far the two skeletons' bind poses differ.
        float worstSkin = 0, worstBind = 0; size_t wi = 0, wb = 0;
        for (size_t i = 0; i < g.dst.size(); ++i)
        {
            const Ogre::Vector3 o = -s_bindInvPos(g.srcB[i]);
            const Ogre::Vector3 pts[3] = { o, o + Ogre::Vector3::UNIT_X, o + Ogre::Vector3::UNIT_Y };
            for (int k = 0; k < 3; ++k)
            {
                const float d = (SkinUnder(g.dst[i], pts[k]) - SkinUnder(g.srcB[i], pts[k])).length();
                if (d > worstSkin) { worstSkin = d; wi = i; }
            }
            const float db = (s_bindInvPos(g.dst[i]) - s_bindInvPos(g.srcB[i])).length();
            if (db > worstBind) { worstBind = db; wb = i; }
        }
        // does Kenshi's body skeleton obey Ogre's hierarchy rule (derived = parent derived (+) local)?
        float worstBody = 0; size_t wbo = 0;
        for (size_t i = 0; i < g.srcB.size(); ++i)
        {
            const Ogre::OldBone* s = g.srcB[i];
            const Ogre::OldBone* pb = g.srcP[i];
            if (!pb) continue;
            const Ogre::Vector3 pred = pb->_getDerivedPosition() + pb->_getDerivedOrientation() * (pb->_getDerivedScale() * s->getPosition());
            const float e = (pred - s->_getDerivedPosition()).length();
            if (e > worstBody) { worstBody = e; wbo = i; }
        }
        char b[900];
        if (g.checks == 1 && !g.srcB.empty())
        {
            std::string pr;
            for (size_t k = 0; k < g.srcB.size() && k < 30; k += 6)
            {
                float v[6]; BoneProportions(g.srcB[k], v);
                char pb[160]; _snprintf_s(pb, sizeof(pb), _TRUNCATE, " %s A(%.2f,%.2f,%.2f) B(%.2f,%.2f,%.2f);", g.srcB[k]->getName().c_str(), v[0], v[1], v[2], v[3], v[4], v[5]);
                pr += pb;
            }
            _snprintf_s(b, sizeof(b), _TRUNCATE, "garment copy '%s': body bone proportions:%s", who, pr.c_str());
            RLog(b);
        }
        if (!g.dst.empty())
        {
            const size_t i = wi;
            const BoneXf tg = SkinMatchTarget(g.srcB[i], g.dst[i]);
            const Ogre::Vector3 bd = g.srcB[i]->_getDerivedPosition(), cd = g.dst[i]->_getDerivedPosition();
            const Ogre::Vector3 bl = g.srcB[i]->getPosition(), cl = g.dst[i]->getPosition();
            const Ogre::OldNode* bpn = g.srcB[i]->getParent();
            const Ogre::OldNode* cpn = g.dst[i]->getParent();
            _snprintf_s(b, sizeof(b), _TRUNCATE,
                "garment copy '%s': worst bone %s: body derived (%.2f,%.2f,%.2f) copy derived (%.2f,%.2f,%.2f) target (%.2f,%.2f,%.2f) | local body (%.2f,%.2f,%.2f) copy (%.2f,%.2f,%.2f) | parent body %s copy %s | "
                "body hierarchy error up to %.3f (%s)",
                who, g.dst[i]->getName().c_str(), bd.x, bd.y, bd.z, cd.x, cd.y, cd.z, tg.p.x, tg.p.y, tg.p.z,
                bl.x, bl.y, bl.z, cl.x, cl.y, cl.z, bpn ? bpn->getName().c_str() : "-", cpn ? cpn->getName().c_str() : "-",
                worstBody, g.srcB.empty() ? "-" : g.srcB[wbo]->getName().c_str());
            RLog(b);
        }
        _snprintf_s(b, sizeof(b), _TRUNCATE,
            "garment copy '%s': %s pose check (%s): worst skinning error %.3f (%s); bind poses differ by up to %.3f (%s) over %u bones; copy visible=%d, original visible=%d",
            who, g.ent->getMesh()->getName().c_str(), g_settings.clothCopyMethod == 1 ? "body proportions" : "skin match", worstSkin, g.dst.empty() ? "-" : g.dst[wi]->getName().c_str(),
            worstBind, g.dst.empty() ? "-" : g.dst[wb]->getName().c_str(),
            (unsigned)g.dst.size(), (int)s_getVisible(g.ent), (int)s_getVisible(g.src));
        RLog(b);
    }

    // Entity::updateAnimation (OgreMain 0xC1620) only recomputes the bone WORLD matrices the GPU draws with when the
    // animation frame changed, the skeleton's manual bones are dirty, or the cached parent transform (Entity +0x30C,
    // a Matrix4) differs from the node's. With the skip flag and LEAF's own cacheBoneMatrices none of the first two
    // hold, so a standing character's copy froze in its last walking pose (2026-10-30, Bombingham).
    // F58 (2026-10-31): the NaN this used to write did NOTHING. Matrix4::operator!= (OgreMain 0xCC0B0) is UCOMISS + JNZ
    // per element: an unordered (NaN) compare sets ZF, so NaN counts as EQUAL and updateAnimation returned early
    // whenever the node hadn't moved: the copy kept old world matrices (old pose AND old world position: frozen and
    // left behind). A huge finite value always compares different; Ogre then rewrites the whole field with memcpy.
    static bool OgreBuildOk();   // below, with the build guard
    // Audit A1 (2026-11-05): a WRITE at a raw offset, so only on the OgreMain build the offset was read from (SEH can't
    // catch a write that lands in the wrong field of valid memory). Unknown build: no invalidate (the copy may freeze, logged).
    static void InvalidateParentXform(Ogre::Entity* e)
    {
        if (!OgreBuildOk()) return;
        __try { const float poison = 3.0e38f; memcpy(reinterpret_cast<unsigned char*>(e) + 0x30C, &poison, 4); }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    // ---------------- C1 test cape: burial, rig-up and per-frame update ----------------
    static void BuryCape(Rig& r)
    {
        Cape& c = r.cape;
        if (!c.ent && !c.node) return;
        __try
        {
            if (c.ent && ResolveVisibility()) s_setVisible(c.ent, false);
            if (c.ent && c.ent->getParentSceneNode()) c.ent->getParentSceneNode()->detachObject(c.ent);
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
        Grave gr; gr.sm = c.sm ? c.sm : r.sm; gr.ent = c.ent; gr.node = c.node; gr.frames = 3;
        _snprintf_s(gr.label, sizeof(gr.label), _TRUNCATE, "test cape");
        s_graveyard.push_back(gr);
        RLog("test cape retired - destroyed in 3 frames");
        c.ent = NULL; c.node = NULL; c.boned = false; c.grids.clear(); c.chains.clear(); c.bodyDst.clear(); c.bodySrc.clear();
        c.yokeOff = false; c.yokeChecked = 0; c.yokeLogged = 0.0f; c.yokeFrames = 0; c.yokeDesc.clear();
    }
    // Kenshi's skin shaders read per-object values from Ogre "custom parameters" (skin.program: waterLine = custom 1; creature
    // blood = custom 2 / 3; Visceral Blood adds vbDecay = custom 9). Kenshi sets them on every worn item; our own entity had none, so EVERY draw threw
    // "Parameter at the given index was not found" (kenshi.log, 2026-11-01 17:48, 11,430 times) and nothing showed (F75).
    // waterLine (x = water height, y = scale, z = minimum wet): x far below, y = 0, z = 0 -> never wet. Exported setter.
    typedef void (__fastcall *SetCustomFn)(Ogre::Renderable*, size_t, const Ogre::Vector4&);
    static int CapeCustomParamsInner(Ogre::Entity* e, SetCustomFn fn)
    {
        int n = 0;
        for (unsigned int i = 0; i < e->getNumSubEntities(); ++i)
        {
            Ogre::Renderable* rnd = static_cast<Ogre::Renderable*>(e->getSubEntity(i));
            fn(rnd, 1, Ogre::Vector4(-1.0e6f, 0.0f, 0.0f, 0.0f));
            fn(rnd, 2, Ogre::Vector4(0.0f, 0.0f, 0.0f, 0.0f));
            fn(rnd, 3, Ogre::Vector4(0.0f, 0.0f, 0.0f, 0.0f));
            fn(rnd, 9, Ogre::Vector4(0.0f, 0.0f, 0.0f, 0.0f));   // Visceral Blood's corpse decay (its character.material): never decayed
            ++n;
        }
        return n;
    }
    static int CapeCustomParams(Ogre::Entity* e)
    {
        static SetCustomFn fn = NULL;
        if (!fn) { HMODULE og = GetModuleHandleA("OgreMain_x64.dll"); if (og) fn = (SetCustomFn)GetProcAddress(og, "?setCustomParameter@Renderable@Ogre@@QEAAX_KAEBVVector4@2@@Z"); }
        if (!fn) return -1;
        __try { return CapeCustomParamsInner(e, fn); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -2; }
    }
    // Weapons on the back (2026-11-01, RE): a character's two weapon slots are the inventory sections "back" and "hip"
    // (Kenshi_InventoryCharacterWindow.layout); CharacterHuman::sheatheWeapon moves the model out of the "hands" slot with
    // AppearanceBase::detachItem("hands"). Kenshi exports getAttachedEntity(slot) (anything there?) and
    // getAttachmentPosition(slot, pos, rot) (where, turned how). Unverified: the space of pos (world or model) and which
    // local axis runs along the weapon: both are logged once per slot so the next session can settle them (falsifiable).
    static const std::string s_slotBack("back"), s_slotHip("hip");
    static int SlotPoseInner(AppearanceBase* ap, const std::string& slot, Ogre::Vector3* pos, Ogre::Quaternion* rot)
    {
        if (!ap->getAttachedEntity(slot)) return 0;
        return ap->getAttachmentPosition(slot, *pos, *rot) ? 1 : 0;
    }
    static int SlotPose(AppearanceBase* ap, const std::string& slot, Ogre::Vector3* pos, Ogre::Quaternion* rot)
    {
        __try { return SlotPoseInner(ap, slot, pos, rot); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }
    // The weapon entity in a slot (2026-11-01 evening, clip 19.28.59: the crossbow is slung DIAGONALLY, so a capsule
    // along a guessed axis can't fit it). Weapons hang on bone tag points, not on the character node, so the worn-item
    // lookup can't see them. The slot record (AttachedEntity) holds a pointer to its Ogre entity: accept a pointer whose
    // vtable is the body entity's (plain Ogre::Entity), never the body itself. Its mesh box comes from the exported
    // Entity::getMesh + Mesh::getBounds (MeshPtr's first member is the Mesh*; the box is min, max as 6 floats; both
    // checked for sanity before use). Everything here runs under SEH; any doubt = no box (falls back to a sphere).
    typedef const void* (*EntGetMeshFn)(const void*);
    typedef const float* (*MeshGetBoundsFn)(const void*);
    static EntGetMeshFn s_entGetMesh = NULL; static MeshGetBoundsFn s_meshBounds = NULL; static int s_boundsResolved = 0;
    static void ResolveBoundsCalls()
    {
        if (s_boundsResolved) return;
        s_boundsResolved = 1;
        HMODULE og = GetModuleHandleA("OgreMain_x64.dll");
        if (!og) return;
        s_entGetMesh = (EntGetMeshFn)GetProcAddress(og, "?getMesh@Entity@Ogre@@QEBAAEBV?$SharedPtr@VMesh@Ogre@@@2@XZ");
        s_meshBounds = (MeshGetBoundsFn)GetProcAddress(og, "?getBounds@Mesh@Ogre@@QEBAAEBVAxisAlignedBox@2@XZ");
        char b[160]; _snprintf_s(b, sizeof(b), _TRUNCATE, "test cape: weapon box calls: getMesh %s, getBounds %s", s_entGetMesh ? "found" : "MISSING", s_meshBounds ? "found" : "MISSING");
        RLog(b);
    }
    // 2026-11-03 (disassembly, AppearanceBase::createEntity, Steam 0x536C00): Kenshi keeps the slot's scene object at AttachedEntity
    // +0x80, made by its own entity factory (not the body's path), and tags it with setUserAny(AttachedEntity*). The old test
    // ("same vtable as the body") never matched: 0 weapons found in every session. Now: +0x80 first, accepted when its
    // vtable is Ogre::Entity's (OgreMain's exported vftable); else the old scan with either vtable. The first misses per
    // session log what +0x80 really is (module + offset of its vtable), so one launch settles the class (falsifiable).
    static const void* s_entityVft = NULL; static int s_entityVftResolved = 0;
    static int s_weaponDiag = 0;
    static void WeaponDiag(const void* q)
    {
        if (s_weaponDiag >= 6) return;
        ++s_weaponDiag;
        char b[240];
        if (!q) { _snprintf_s(b, sizeof(b), _TRUNCATE, "test cape: weapon slot record +0x80 is empty"); RLog(b); return; }
        const void* vt = NULL;
        __try { vt = *(void* const*)q; } __except (EXCEPTION_EXECUTE_HANDLER) { vt = NULL; }
        HMODULE m = NULL; char mn[MAX_PATH] = "?";
        if (vt && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)vt, &m) && m)
        { GetModuleFileNameA(m, mn, sizeof(mn)); const char* s = strrchr(mn, '\\'); if (s) memmove(mn, s + 1, strlen(s)); }
        _snprintf_s(b, sizeof(b), _TRUNCATE, "test cape: weapon slot record +0x80 = %p, vtable %s+0x%llX (Ogre::Entity vftable is OgreMain_x64.dll+0x%llX)",
                    q, mn, (unsigned long long)((const char*)vt - (const char*)m),
                    (unsigned long long)((const char*)s_entityVft - (const char*)GetModuleHandleA("OgreMain_x64.dll")));
        RLog(b);
    }
    static void* FindWeaponEntity(const unsigned char* ae, const void* body)
    {
        if (!s_entityVftResolved)
        {
            s_entityVftResolved = 1;
            HMODULE og = GetModuleHandleA("OgreMain_x64.dll");
            if (og) s_entityVft = (const void*)GetProcAddress(og, "??_7Entity@Ogre@@6BMovableObject@1@@");
        }
        void* at80 = NULL;
        __try
        {
            at80 = *(void* const*)(ae + 0x80);
            if (at80 && !((size_t)at80 & 7) && at80 != body && s_entityVft && *(void* const*)at80 == s_entityVft) return at80;
            const void* vt = *(void* const*)body;
            for (int off = 0; off < 0x200; off += 8)
            {
                void* q = *(void* const*)(ae + off);
                if (!q || q == body || ((size_t)q & 7)) continue;
                const void* qv = *(void* const*)q;
                if (qv == vt || (s_entityVft && qv == s_entityVft)) return q;
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
        WeaponDiag(at80);
        return NULL;
    }
    static bool WeaponBounds(void* ent, float* mn, float* mx)
    {
        if (!ent || !s_entGetMesh || !s_meshBounds) return false;
        __try
        {
            const void* sp = s_entGetMesh(ent);
            const void* mesh = sp ? *(void* const*)sp : NULL;
            if (!mesh) return false;
            const float* bb = s_meshBounds(mesh);
            if (!bb) return false;
            for (int k = 0; k < 3; ++k) { mn[k] = bb[k]; mx[k] = bb[3 + k]; }
            return leaf::capemath::BoxSane(mn, mx);   // CapeMath.h, fuzzed in tests/fuzz/fuzz_capemath.cpp
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    static void* SlotRecord(AppearanceBase* ap, const std::string& slot)
    {
        __try { return (void*)ap->getAttachedEntity(slot); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
    }
    static bool SafeAbsPos(Character* ch, Ogre::Vector3* out)
    {
        __try { *out = ch->getPosition(); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    // Rig-up of a rigged cape (2026-11-06, CapeRig.h): bone names + parents (by NAME through getName / getParent, as the
    // garment copy code does; no inline handle accessor) and the bind locals (the new entity's bones are at their initial
    // state = the binding pose), then caperig::BuildAll: every valid Rig Convention grid (TestCapeRig = keep one by name),
    // each logged with its mode / side / anchor, every rejection logged ("a rule that never logs is a failed test").
    // BODY mode (the skeleton carries Kenshi's body bones and the grids hang from them, e.g. the poncho on Bip01 Spine2):
    // the entity hangs on the character's own node (like the garment copies) and every body bone copies the wearer's
    // bone each frame (F47: proportions A / B + locals), so the top rows ride the body as they were skinned.
    static bool CapeRigUp(Rig& r, AppearanceBase* ap)
    {
        Cape& c = r.cape;
        if (!EnsureSkelOffset(ap, ap->getBody(), c.ent)) { RErr("test cape: no usable skeleton pointer - cape off"); return false; }
        Ogre::OldSkeletonInstance* sk = EntitySkeleton(c.ent);
        if (!sk) { RErr("test cape: entity has no skeleton - cape off"); return false; }
        const unsigned short nb = sk->getNumBones();
        char b[600];
        if (nb < 2 || nb > leaf::caperig::MAX_BONES) { _snprintf_s(b, sizeof(b), _TRUNCATE, "test cape: skeleton has %u bones - cape off", (unsigned)nb); RErr(b); return false; }
        std::vector<std::string> names(nb); std::vector<const char*> pn(nb); std::vector<int> par(nb, -1);
        std::vector<float> lp(nb * 3), lr(nb * 4), ls(nb * 3);
        c.skBones.assign(nb, (Ogre::OldBone*)NULL);
        for (unsigned short i = 0; i < nb; ++i)
        {
            Ogre::OldBone* bo = sk->getBone(i); c.skBones[i] = bo;
            names[i] = bo->getName(); pn[i] = names[i].c_str();
            const Ogre::Vector3 p = bo->getPosition(), sc = bo->getScale(); const Ogre::Quaternion q = bo->getOrientation();
            lp[i * 3] = p.x; lp[i * 3 + 1] = p.y; lp[i * 3 + 2] = p.z; ls[i * 3] = sc.x; ls[i * 3 + 1] = sc.y; ls[i * 3 + 2] = sc.z;
            lr[i * 4] = q.w; lr[i * 4 + 1] = q.x; lr[i * 4 + 2] = q.y; lr[i * 4 + 3] = q.z;
        }
        for (unsigned short i = 0; i < nb; ++i)
        {
            Ogre::OldNode* pnode = c.skBones[i]->getParent();
            if (!pnode) continue;
            const std::string& pnm = pnode->getName();
            for (unsigned short j = 0; j < nb; ++j) if (names[j] == pnm) { par[i] = j; break; }
        }
        std::vector<leaf::caperig::Desc> all; std::vector<leaf::caperig::ChainDesc> chs; std::string why;
        leaf::caperig::BuildAll(&pn[0], &par[0], &lp[0], &lr[0], &ls[0], (int)nb, g_settings.testCapeRig, all, why, &chs);
        if (!why.empty()) { _snprintf_s(b, sizeof(b), _TRUNCATE, "cape rig scan (%s): %s", c.meshName.c_str(), why.c_str()); RErr(b); }
        if (all.empty() && chs.empty()) { _snprintf_s(b, sizeof(b), _TRUNCATE, "test cape: %s has no usable cloth grid or chain (%u bones) - cape off", c.meshName.c_str(), (unsigned)nb); RErr(b); return false; }
        if (!all.empty() && !chs.empty() && chs[0].mode != all[0].mode) { RErr("test cape: chains and grids disagree on the mode - chains dropped"); chs.clear(); }
        if ((int)chs.size() > CAPE_MAX_CHAINS) { _snprintf_s(b, sizeof(b), _TRUNCATE, "test cape: %d chains, only the first %d are simulated (cap)", (int)chs.size(), (int)CAPE_MAX_CHAINS); RErr(b); chs.resize(CAPE_MAX_CHAINS); }
        c.chains.clear(); c.chains.resize(chs.size());
        for (size_t h = 0; h < chs.size(); ++h)
        {
            CapeChain& H = c.chains[h]; H.rig = chs[h];
            for (int k = 0; k < H.rig.n; ++k) { Ogre::OldBone* bo = c.skBones[H.rig.bone[k]]; H.bones[k] = bo; bo->setManuallyControlled(true); }
            _snprintf_s(b, sizeof(b), _TRUNCATE, "test cape: %s", leaf::caperig::DescribeChain(H.rig).c_str()); RLog(b);
        }
        if ((int)all.size() > CAPE_MAX_GRIDS) { _snprintf_s(b, sizeof(b), _TRUNCATE, "test cape: %d grids, only the first %d are simulated (cap)", (int)all.size(), (int)CAPE_MAX_GRIDS); RErr(b); all.resize(CAPE_MAX_GRIDS); }
        c.grids.clear(); c.grids.resize(all.size());
        int cells = 0;
        for (size_t g = 0; g < all.size(); ++g)
        {
            CapeGrid& G = c.grids[g]; G.rig = all[g];
            for (int i = 0; i < G.rig.n; ++i)
            {
                Ogre::OldBone* bo = c.skBones[G.rig.cell[i / G.rig.cols][i % G.rig.cols]];
                G.bones[i] = bo; bo->setManuallyControlled(true); ++cells;
            }
            _snprintf_s(b, sizeof(b), _TRUNCATE, "test cape: %s", leaf::caperig::Describe(G.rig).c_str()); RLog(b);
        }
        c.body = all.empty() ? chs[0].mode == leaf::caperig::MODE_BODY : all[0].mode == leaf::caperig::MODE_BODY;
        c.now = all.empty() ? chs[0].bind : all[0].bind;
        CapeLeafJson(c);
        c.bodyDst.clear(); c.bodySrc.clear(); c.yokeDesc.clear(); c.yokeChecked = 0; c.yokeOff = false;
        std::vector<int> bodyBones;   // every bone with a Kenshi body name (rig bones are LEAF_ names, never body bones)
        for (unsigned short i = 0; i < nb; ++i) if (leaf::caperig::IsBodyBone(pn[i])) bodyBones.push_back(i);
        if (c.body && !::g_deactHooked) { RErr("test cape: BODY-mode rig needs the AppearanceBase::deactivate hook (F46: it copies the body's bones) - cape off"); return false; }
        if (c.body)
        {
            Ogre::Entity* bodyEnt = ap->getBody();
            Ogre::OldSkeletonInstance* bodySk = bodyEnt ? EntitySkeleton(bodyEnt) : NULL;
            if (!bodySk) { RErr("test cape: BODY-mode rig but the wearer's skeleton is not readable - cape off"); return false; }
            int missing = 0;
            for (size_t k = 0; k < bodyBones.size(); ++k)
            {
                Ogre::OldBone* d = c.skBones[bodyBones[k]];
                Ogre::OldBone* src = FindBone(bodySk, d->getName().c_str());
                if (!src) { ++missing; continue; }
                d->setManuallyControlled(true);
                d->setInheritOrientation(src->getInheritOrientation());
                d->setInheritScale(src->getInheritScale());
                c.bodyDst.push_back(d); c.bodySrc.push_back(src);
            }
            for (size_t g = 0; g < c.grids.size(); ++g)
                for (int col = 0; col < c.grids[g].rig.cols; ++col)
                {
                    Ogre::OldBone* an = c.skBones[c.grids[g].rig.anchor[col]]; bool found = false;
                    for (size_t k = 0; k < c.bodyDst.size(); ++k) if (c.bodyDst[k] == an) found = true;
                    if (!found) { _snprintf_s(b, sizeof(b), _TRUNCATE, "test cape: anchor '%s' of grid '%s' is not on the wearer's skeleton - cape off", an->getName().c_str(), c.grids[g].rig.name.c_str()); RErr(b); return false; }
                }
            for (size_t h = 0; h < c.chains.size(); )
            {
                Ogre::OldBone* an = c.skBones[c.chains[h].rig.anchor]; bool found = false;
                for (size_t k = 0; k < c.bodyDst.size(); ++k) if (c.bodyDst[k] == an) found = true;
                if (found) { ++h; continue; }
                _snprintf_s(b, sizeof(b), _TRUNCATE, "test cape: anchor '%s' of chain '%s' is not on the wearer's skeleton - chain left at rest", an->getName().c_str(), c.chains[h].rig.name.c_str()); RErr(b);
                c.chains.erase(c.chains.begin() + h);
            }
            // hang on an identity CHILD node of the character node: it follows every reparenting like the character node
            // itself, but Kenshi's portrait renderer (RenderToTextureotron::renderCharacter, RVA 0x84A9C0, F125) copies
            // every object attached DIRECTLY to the body's node into its own scene and makes each share the body copy's
            // skeleton. The cape has its own skeleton, so its copy came out scrambled over the portrait (brown sheets,
            // 2026-11-09). On a child node the portrait no longer sees it and shows Kenshi's own poncho instead.
            Ogre::SceneNode* cn = ap->getSceneNode();
            if (!cn) { RErr("test cape: no character node - cape off"); return false; }
            Ogre::SceneManager* csm = c.sm ? c.sm : r.sm;
            if (c.ent->getParentSceneNode()) c.ent->getParentSceneNode()->detachObject(c.ent);
            Ogre::SceneNode* hn = (g_settings.capeChildNode && cn->getCreator() == csm) ? cn->createChildSceneNode() : NULL;
            if (hn)
            {
                if (c.node && c.node != hn) csm->destroySceneNode(c.node);   // the old free node under the space (empty now)
                c.node = hn;
                hn->attachObject(c.ent);
            }
            else cn->attachObject(c.ent);   // CapeChildNode=0, or another scene manager: the old way (portrait shows the scramble)
            ++(hn ? s_capeChildNodes : s_capeOnCharNode);
            _snprintf_s(b, sizeof(b), _TRUNCATE, "test cape: BODY mode - %d of %d body bones follow the wearer (%d not on the wearer's skeleton stay at rest); the cape hangs on %s (portrait-safe %d, on the character node %d)",
                        (int)c.bodyDst.size(), (int)bodyBones.size(), missing, hn ? "a child of the character node" : "the character node itself",
                        s_capeChildNodes, s_capeOnCharNode);
            RLog(b);
        }
        c.hold = g_settings.capeHold >= 0.0f ? g_settings.capeHold : (c.body ? 0.05f : 0.0f);
        if (ResolveSkipAnim()) { s_setSkipAnim(c.ent, g_settings.capeSkipAnim); c.skipOn = g_settings.capeSkipAnim ? 1 : 0; }   // F48 / F49; A/B via CapeSkipAnim
        {
            const int nc = CapeCustomParams(c.ent);
            char cb[200]; _snprintf_s(cb, sizeof(cb), _TRUNCATE, "test cape: shader values set (water line = never wet) on %d sub-entit%s%s", nc < 0 ? 0 : nc, nc == 1 ? "y" : "ies",
                                      nc == -1 ? " - setCustomParameter NOT exported, cape will not draw" : (nc == -2 ? " - FAULT" : ""));
            RLog(cb);
        }
        _snprintf_s(b, sizeof(b), _TRUNCATE, "test cape rigged: %s, %u bones, %d grid(s) with %d cloth bones, %d chain(s), mode %s, shape hold %.3f, %u sub-entities, skip-animation flag %s",
                    c.meshName.c_str(), (unsigned)nb, (int)c.grids.size(), cells, (int)c.chains.size(), c.body ? "BODY" : "LOCAL", c.hold, (unsigned)c.ent->getNumSubEntities(), s_setSkipAnim ? "set" : "NOT available");
        RLog(b);
        return true;
    }
    // the cape's GPU world matrices (Entity +0x270, count +0x280): no C++ objects here, so it can use __try
    static int ReadCapeGpu(Ogre::Entity* e, int hh, int* bad, float* tx, float* ty, float* tz, float* hx, float* hy, float* hz)
    {
        __try
        {
            const unsigned char* ce = reinterpret_cast<const unsigned char*>(e);
            const int nW = *(const unsigned short*)(ce + 0x280);
            const float* w = *(const float* const*)(ce + 0x270);
            if (!w) return -2;
            if (nW <= 0 || nW >= 256) return nW;
            for (int i = 0; i < nW * 16; ++i) if (!(w[i] == w[i]) || fabsf(w[i]) > 1e7f) ++*bad;
            *tx = w[3]; *ty = w[7]; *tz = w[11];
            if (hh < nW) { *hx = w[hh * 16 + 3]; *hy = w[hh * 16 + 7]; *hz = w[hh * 16 + 11]; }
            return nW;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -3; }
    }
    // ---- F77 draw-state readout (2026-11-01 night): the cape threw "no bound vertex for a slot" every frame from 20:10.
    // RenderSystem_Direct3D11 (disassembly, getD3DVertexDeclaration at RVA 0x504C0) throws that when the bound VERTEX SHADER
    // asks for an input the vertex data does not supply. skin.hlsl main_vs wants POSITION, TEXCOORD0, NORMAL, TANGENT0,
    // BINORMAL0, BLENDINDICES, BLENDWEIGHT, and TEXCOORD1 (part data) when compiled with PART_MASK or BLOOD; the test cape
    // mesh has position, normal, tangent, colour and one UV set (bone data added by Ogre). Every 5 s this logs what the
    // cape REALLY draws with, through OgreMain exports only: the sub-entity's material name, the technique in use (scheme,
    // pass count, each pass's vertex program) and whether Ogre fell back to software skinning (temp blend buffers).
    // CapeHeal=1 (default off, live): if the material name is no longer ours, set it back; if software skinning is on
    // while the pass has a skeletal vertex program, ask Ogre to re-evaluate (Entity::reevaluateVertexProcessing). Logged.
    typedef const std::string& (*SubStrFn)(const void*);
    typedef void* (*SubTechFn)(const void*);
    typedef unsigned short (*TechCountFn)(const void*);
    typedef void* (*TechPassFn)(void*, unsigned short);
    typedef bool (*PassBoolFn)(const void*);
    typedef const std::string& (*PassStrFn)(const void*);
    typedef const void* (*EntPtrFn)(const void*);
    typedef bool (*EntBoolFn2)(void*);
    typedef void (*EntVoidFn)(void*);
    static SubStrFn s_subMatName = NULL; static SubTechFn s_subTech = NULL; static TechCountFn s_techPasses = NULL;
    static TechPassFn s_techPass = NULL; static PassBoolFn s_passHasVp = NULL; static PassStrFn s_passVp = NULL;
    static PassStrFn s_techScheme = NULL; static EntPtrFn s_skelAnimData = NULL; static EntBoolFn2 s_hwAnim = NULL;
    static EntVoidFn s_reevalVp = NULL; static int s_diagResolved = 0;
    static void ResolveDiag()
    {
        if (s_diagResolved) return;
        s_diagResolved = 1;
        HMODULE og = GetModuleHandleA("OgreMain_x64.dll");
        if (!og) return;
        s_subMatName  = (SubStrFn)GetProcAddress(og, "?getMaterialName@SubEntity@Ogre@@QEBAAEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@XZ");
        s_subTech     = (SubTechFn)GetProcAddress(og, "?getTechnique@SubEntity@Ogre@@UEBAPEAVTechnique@2@XZ");
        s_techPasses  = (TechCountFn)GetProcAddress(og, "?getNumPasses@Technique@Ogre@@QEBAGXZ");
        s_techPass    = (TechPassFn)GetProcAddress(og, "?getPass@Technique@Ogre@@QEAAPEAVPass@2@G@Z");
        s_passHasVp   = (PassBoolFn)GetProcAddress(og, "?hasVertexProgram@Pass@Ogre@@QEBA_NXZ");
        s_passVp      = (PassStrFn)GetProcAddress(og, "?getVertexProgramName@Pass@Ogre@@QEBAAEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@XZ");
        s_techScheme  = (PassStrFn)GetProcAddress(og, "?getSchemeName@Technique@Ogre@@QEBAAEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@XZ");
        s_skelAnimData= (EntPtrFn)GetProcAddress(og, "?_getSkelAnimVertexData@Entity@Ogre@@QEBAPEAVVertexData@2@XZ");
        s_hwAnim      = (EntBoolFn2)GetProcAddress(og, "?isHardwareAnimationEnabled@Entity@Ogre@@QEAA_NXZ");
        s_reevalVp    = (EntVoidFn)GetProcAddress(og, "?reevaluateVertexProcessing@Entity@Ogre@@IEAAXXZ");
    }
    // fills out (one line); returns 1 = looks wrong (material not ours, or software skinning with a skeletal vertex program)
    static int CapeDrawStateInner(Ogre::Entity* ent, const char* expectMat, char* out, int n, int* soft, int* matOk, int* skelVp)
    {
        ResolveDiag();
        *soft = -1; *matOk = -1; *skelVp = 0;
        if (!s_subMatName || !s_subTech || !s_techPasses || !s_techPass || !s_passVp || !s_passHasVp) { _snprintf_s(out, n, _TRUNCATE, "draw state: exports missing"); return 0; }
        Ogre::SubEntity* se = ent->getSubEntity(0);
        if (!se) { _snprintf_s(out, n, _TRUNCATE, "draw state: no sub-entity"); return 0; }
        const std::string& mn = s_subMatName(se);
        *matOk = (mn == expectMat) ? 1 : 0;
        void* tech = s_subTech(se);
        char passes[220] = { 0 }; int np = 0;
        if (tech)
        {
            np = s_techPasses(tech);
            for (int i = 0; i < np && i < 4; ++i)
            {
                void* ps = s_techPass(tech, (unsigned short)i);
                const bool hv = ps && s_passHasVp(ps);
                const std::string vp = hv ? s_passVp(ps) : std::string("-");
                if (hv && vp.find("Skinned") != std::string::npos) *skelVp = 1;
                const size_t l = strlen(passes);
                _snprintf_s(passes + l, sizeof(passes) - l, _TRUNCATE, "%s%s", i ? ", " : "", vp.c_str());
            }
        }
        const std::string scheme = (tech && s_techScheme) ? s_techScheme(tech) : std::string("?");
        *soft = s_skelAnimData ? (s_skelAnimData(ent) != NULL ? 1 : 0) : -1;
        const int hw = s_hwAnim ? (int)s_hwAnim(ent) : -1;
        _snprintf_s(out, n, _TRUNCATE, "draw state: material '%s' (%s), technique scheme '%s', %d pass(es): %s | hardware skinning %d, software blend buffers %s",
                    mn.c_str(), *matOk ? "ours" : "NOT OURS", scheme.c_str(), np, passes[0] ? passes : "none", hw,
                    *soft < 0 ? "?" : (*soft ? "YES" : "no"));
        return (*matOk == 0 || (*soft == 1 && *skelVp)) ? 1 : 0;
    }
    static int CapeDrawState(Ogre::Entity* ent, const char* expectMat, char* out, int n, int* soft, int* matOk, int* skelVp)
    {
        __try { return CapeDrawStateInner(ent, expectMat, out, n, soft, matOk, skelVp); }
        __except (EXCEPTION_EXECUTE_HANDLER) { _snprintf_s(out, n, _TRUNCATE, "draw state: FAULT reading it"); return 0; }
    }
    // ------------------------------------------------------------ F77 guard: vertex layout vs the shader, at load
    // Before LEAF creates a skinned entity, compare what its .mesh supplies with the inputs of the vertex program its
    // material really uses (the program script and shader source are read through Ogre's resource system, so a mod
    // that replaces skin.hlsl / skin.program is checked by its own text, F82). A missing input = F77: refuse the mesh.
    // Result cached per mesh + material for the session; every outcome is logged once.
    static int LayoutProgramNames(const char* matName, std::vector<std::string>& out)
    {
        ResolveDiag();
        if (!s_techPasses || !s_techPass || !s_passHasVp || !s_passVp) return -2;
        Ogre::MaterialPtr m = Ogre::MaterialManager::getSingleton().getByName(matName);
        if (m.isNull()) return -1;
        Ogre::Technique* t = m->getTechnique(0);
        if (!t) return -1;
        const int np = s_techPasses(t);
        for (int i = 0; i < np && i < 8; ++i)
        {
            void* ps = s_techPass(t, (unsigned short)i);
            if (ps && s_passHasVp(ps)) out.push_back(s_passVp(ps));
        }
        return 0;
    }
    static int SafeLayoutProgramNames(const char* matName, std::vector<std::string>& out)
    {
        __try { return LayoutProgramNames(matName, out); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -9; }
    }
    // returns true when the mesh may be used (passed, or the check could not run: logged as UNCHECKED, never silently)
    static bool MeshLayoutOk(const char* meshName, const char* matName)
    {
        if (!g_settings.layoutCheck) return true;
        static std::map<std::string, bool> done;
        const std::string key = std::string(meshName) + "|" + matName;
        std::map<std::string, bool>::const_iterator it = done.find(key);
        if (it != done.end()) return it->second;
        char b[900];
        std::vector<std::string> progs;
        const int pr = SafeLayoutProgramNames(matName, progs);
        std::vector<unsigned char> mb;
        leaf::MeshFileData mesh;
        if (pr != 0 || progs.empty() || SafeReadResourceBytes(meshName, mb) != 1 || !leaf::ParseMeshFile(&mb[0], mb.size(), mesh))
        {
            _snprintf_s(b, sizeof(b), _TRUNCATE, "layout check UNCHECKED %s (material %s): %s - using it anyway", meshName, matName,
                        pr != 0 ? "vertex programs unreadable" : progs.empty() ? "material has no vertex program" : mb.empty() ? "mesh file not readable" : mesh.error.c_str());
            RErr(b); done[key] = true; return true;
        }
        bool ok = true;
        for (size_t p = 0; p < progs.size(); ++p)
        {
            // the program's definition: Kenshi keeps the skinned ones in skin.program (a unified program -> its HLSL delegate)
            leaf::ProgramDef def; std::string err; bool found = false;
            static const char* const scripts[] = { "skin.program", "character.program", "objects.program", "gbuffer.program" };
            for (size_t s = 0; s < sizeof(scripts) / sizeof(scripts[0]) && !found; ++s)
            {
                std::vector<unsigned char> sb;
                if (SafeReadResourceBytes(scripts[s], sb) != 1) continue;
                leaf::ProgramDef d2; std::string e2;
                if (leaf::FindProgramDef(std::string(sb.begin(), sb.end()), progs[p], d2, e2)) { def = d2; found = true; }
                else if (e2.find("not found") == std::string::npos) err = e2;
            }
            std::vector<unsigned char> hb; std::vector<leaf::ShaderInput> in;
            if (!found || def.source.empty() || SafeReadResourceBytes(def.source, hb) != 1 || !leaf::ParseShaderInputs(std::string(hb.begin(), hb.end()), def.entry, def.defines, in, err))
            {
                _snprintf_s(b, sizeof(b), _TRUNCATE, "layout check UNCHECKED %s vs %s: %s", meshName, progs[p].c_str(),
                            !found ? (err.empty() ? "program definition not found in skin/character/objects/gbuffer.program" : err.c_str()) : def.source.empty() ? "program has no source" : hb.empty() ? "shader source not readable" : err.c_str());
                RErr(b); continue;
            }
            std::string defs; for (size_t i = 0; i < def.defines.size(); ++i) defs += (i ? "," : "") + def.defines[i];
            for (size_t s = 0; s < mesh.subs.size(); ++s)
            {
                const leaf::LayoutReport rep = leaf::CheckLayout(mesh.subs[s], mesh.meshBoneAssignments > 0, in);
                _snprintf_s(b, sizeof(b), _TRUNCATE, "layout check %s %s sub %u vs %s (%s %s [%s]): has [%s], needs [%s]%s%s",
                            rep.ok ? "OK" : "FAILED", meshName, (unsigned)s, progs[p].c_str(), def.source.c_str(), def.entry.c_str(), defs.c_str(),
                            rep.have.c_str(), rep.need.c_str(), rep.ok ? "" : " - MISSING ", rep.ok ? "" : rep.missing.c_str());
                if (rep.ok) RLog(b); else { RErr(b); ok = false; }
            }
        }
        if (!ok) RErr("layout check: this mesh would fail to draw in some sessions (F77) - not used. Re-export it with tangents AND binormals (Kenshi IO export_tangents=True, export_binormals=True); LayoutCheck=0 in LEAF.ini skips the check.");
        done[key] = ok;
        return ok;
    }

    static void CapeHealInner(Ogre::Entity* ent, const char* mat, int soft, int matOk)
    {
        if (matOk == 0) ent->setMaterialName(mat);
        if (soft == 1 && s_reevalVp) s_reevalVp(ent);
    }
    static bool CapeHealSafe(Ogre::Entity* ent, const char* mat, int soft, int matOk)
    {
        __try { CapeHealInner(ent, mat, soft, matOk); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    static int  s_capeCompareNext = 0;
    static char s_compareMsg[200] = { 0 };
    static bool s_compareMsgNew = false;
    // BODY mode: the wearer's body bones -> the cape's (F47 proportions only on the OgreMain build they were read from)
    static void CapeCopyBody(Cape& c)
    {
        const bool props = OgreBuildOk();
        for (size_t k = 0; k < c.bodyDst.size(); ++k)
        {
            if (props) CopyBoneProportions(c.bodySrc[k], c.bodyDst[k]);
            c.bodyDst[k]->setPosition(c.bodySrc[k]->getPosition());
            c.bodyDst[k]->setOrientation(c.bodySrc[k]->getOrientation());
            c.bodyDst[k]->setScale(c.bodySrc[k]->getScale());
        }
    }
    // 2026-11-13 (user OK): every "test cape" line names its wearer, so a log can tell whose poncho a number belongs to
    static const char* s_capeWho = "";
    static void RLogCape(const char* msg)
    {
        if (!s_capeWho || !s_capeWho[0] || strncmp(msg, "test cape", 9) != 0) { RLog(msg); return; }
        char b[700]; _snprintf_s(b, sizeof(b), _TRUNCATE, "test cape ['%s']%s", s_capeWho, msg + 9); RLog(b);
    }
    static void UpdateCape(Rig& r, const CapeFrame& f)
    {
        s_capeWho = r.logName.c_str();
        Cape& c = r.cape;
        AppearanceBase* ap = f.ap; const ModelToWorld& m2w = *f.m2w; const float wpm = f.wpm;
        if (!c.boned)
        {
            if (!CapeRigUp(r, ap)) { c.failed = true; BuryCape(r); return; }
            c.boned = true;
        }
        {   // the body's visibility flags and render queue, every frame: copied once at creation they can be stale
            // (created while the body was being rebuilt: the cape then draws in no pass at all). 2026-11-01: the cape was
            // set visible and attached but not on screen with every material, including the first build's.
            Ogre::Entity* body = ap->getBody();
            if (body)
            {
                const Ogre::uint32 bf = body->getVisibilityFlags(), cf = c.ent->getVisibilityFlags();
                const Ogre::uint8 bq = body->getRenderQueueGroup(), cq = c.ent->getRenderQueueGroup();
                if (bf != cf || bq != cq)
                {
                    c.ent->setVisibilityFlags(bf); c.ent->setRenderQueueGroup(bq);
                    if (++c.flagFixes <= 10)
                    { char fb[200]; _snprintf_s(fb, sizeof(fb), _TRUNCATE, "test cape: visibility flags 0x%08X -> 0x%08X, render queue %u -> %u (copied from the body again, count %d)", (unsigned)cf, (unsigned)bf, (unsigned)cq, (unsigned)bq, c.flagFixes); RLogCape(fb); }
                }
            }
        }
        if (c.mat != g_settings.capeMaterial)
        {   // CapeMaterial switches live (Shift+O reload), no re-equipping (user, 2026-11-01)
            const bool first = c.mat < 0;
            c.mat = g_settings.capeMaterial;
            if (!first && EnsureCapeMaterial())
            {
                c.matName = CapeMaterialName(); c.ent->setMaterialName(c.matName);
                char mb[160]; _snprintf_s(mb, sizeof(mb), _TRUNCATE, "test cape: material switched live to %s (CapeMaterial=%d)", CapeMaterialName(), c.mat);
                RLogCape(mb);
            }
        }
        // CapeStep.h (2026-11-17): the cape's maths, shared with the sandbox and leafcore; this function keeps the Ogre side
        const leaf::capestep::Params cp = CapeParams();
        const leaf::capestep::Pose mp2 = { ToV3(m2w.p), ToQ(m2w.q) };
        BeadStepCheck(m2w.q, Ogre::Vector3::UNIT_Z);   // CapeStep uses BeadStep's Rot / Inv: the same check against OgreMain
        // shoulder line: the two upper-arm joints; the cape's top sits a little behind and above them.
        // Lying (2026-11-03, user clip of a KO + carry: the cape seemed to stand up beside the downed body like a board):
        // the frame is the character NODE's, which stays upright during a ragdoll while the bones lie on the ground.
        // When the torso (pelvis -> neck) tilts past 45 deg from up (back under 35: hysteresis), take the frame from the
        // bones: across = the shoulder line, up = the torso, forward = across x up (CapeStep CapeFrame). Logged at every switch (first 20).
        const bool haveL = r.bones.body[BB_LUPPER] != NULL, haveR = r.bones.body[BB_RUPPER] != NULL;
        const bool haveTorso = r.bones.body[BB_PELVIS] && r.bones.body[BB_NECK] && haveL && haveR;
        const Ogre::Vector3 shAo = haveL ? BoneWorld(r, ap, m2w, f.src, BodyBoneName(BB_LUPPER), r.bones.body[BB_LUPPER]) : m2w.p;
        const Ogre::Vector3 shBo = haveR ? BoneWorld(r, ap, m2w, f.src, BodyBoneName(BB_RUPPER), r.bones.body[BB_RUPPER]) : m2w.p;
        Ogre::Vector3 pelO(0, 0, 0), nekO(0, 0, 0);
        if (haveTorso)
        {
            pelO = BoneWorld(r, ap, m2w, f.src, BodyBoneName(BB_PELVIS), r.bones.body[BB_PELVIS]);
            nekO = BoneWorld(r, ap, m2w, f.src, BodyBoneName(BB_NECK), r.bones.body[BB_NECK]);
        }
        const leaf::capestep::Frame fr = leaf::capestep::CapeFrame(mp2, wpm, haveL, ToV3(shAo), haveR, ToV3(shBo), haveTorso, ToV3(pelO), ToV3(nekO), c.lying);
        if (fr.switched && c.lyingLogs < 20)
        {
            ++c.lyingLogs;
            char lb[160]; _snprintf_s(lb, sizeof(lb), _TRUNCATE, "test cape: %s (torso %.0f deg from upright) - cape frame from the %s",
                                      c.lying ? "wearer lying / tilted" : "wearer upright again", fr.tilt, c.lying ? "bones" : "character node");
            RLogCape(lb);
        }
        const Ogre::Vector3 fwd(fr.fwd.x, fr.fwd.y, fr.fwd.z), xw(fr.xw.x, fr.xw.y, fr.xw.z), upw(fr.upw.x, fr.upw.y, fr.upw.z);
        const bool packFit = g_settings.capePack && (r.bulk.pack || r.gearPack);   // CapePack=0 (default, user 2026-11-10): ignore the pack
        // LOCAL rigs (the C1 test cape): the mesh origin is the attach point behind and above the shoulder line (clears a
        // backpack / slung gear with CapePack=1)
        const V3 topV = leaf::capestep::Top(fr, leaf::capestep::BackOff(cp, packFit), wpm);
        const Ogre::Vector3 top(topV.x, topV.y, topV.z);
        Ogre::OldSkeletonInstance* sk = EntitySkeleton(c.ent);
        // BODY rigs: the body bones copy the wearer's, then the anchors' / moving parents' model transforms are read back.
        // Over gear (CapeStep GearFor): a backpack pushes the back cells back (ramped from the shoulder line), body armour pushes
        // every cell out (the mesh is modelled on the bare body); flags from the hull fit's slot map or the slot weights.
        // The coat's MEASURED thickness (2026-11-10, user screenshots: the poncho clipped by a Dust coat; log: hull fit torso
        // 2.38 vs bare 1.48, while the fixed push was 0.35 and 0.21 on the pinned row): hull fit torso - bare torso.
        // 2026-11-13 (user screenshot: "something else is making Yi's poncho balloon out"; log: his armour measured 1.16, so the
        // cells went 1.16 out and the yoke to x1.39; sandbox sheet poncho_yoke_thick_armour.jpg): capped at CapeOverMax, logged.
        // 2026-11-14 (user's choice): the torso collider follows the cap (log D466: Grogre and the Dust King measured 0.91-0.93,
        // the cloth sat inside the full-fit torso and was pushed out 300-480 times a frame); shrunk by what the cap took off.
        const leaf::capestep::Gear gearOut = leaf::capestep::GearFor(cp, c.body, packFit, r.bulk.body > 0.0f || r.gearOver, c.body ? CoatExcess(r, wpm) : -1.0f);
        leaf::caperig::GearFit gearAll = gearOut.fit; const float coatAll = gearOut.coat;
        const float torsoShrink = gearOut.torsoShrink;   // model units the cape's torso collider is made smaller by
        if (gearOut.capped)
        {
            static int s_capLogs = 0;
            if (s_capLogs < 12) { ++s_capLogs; char cb[200]; _snprintf_s(cb, sizeof(cb), _TRUNCATE, "test cape: armour measures %.2f out - the cloth is pushed out %.2f at most (CapeOverMax); thick armour may show through", gearOut.overBeforeCap, g_settings.capeOverMax); RLogCape(cb); }
        }
        if (c.body)
        {
            CapeCopyBody(c);
            {   // the yoke inflate (2026-11-13, user clip: Beep's Dust coat shoulders through the poncho; sandbox tests\beep_yoke.ini):
                // the cape parts skinned straight to body bones never got the armour push. Scale the cape's COPY of the bone
                // every grid rides (CapeCopyBody resets it each frame); its children follow (F47: child position = parent
                // position + parent orientation x (parent scale.y x local)). Checked once per cape on a child bone: if it does
                // not move and scale as expected, the inflate is off for this cape and the log says so.
                LEAF_STAGE("cape yoke inflate");
                // the armour the yoke assumes: the cells' push, but at least CapeYokeMin (log 2026-11-13: a Dust coat measured
                // 0.19-0.20 at the torso because its collar and shoulders are "off-span" for the torso fit)
                // 2026-11-13 (user: "EVERYONE's is getting ballooned ... when LEAF starts drawing its copy"; sandbox
                // tests\human_yoke.ini on a human in Police and Assassin armour: x1.27 = puffed shoulders, no inflate = a
                // normal poncho with nothing poking through): the inflate was made for the Dust coat's shoulders and is
                // used only over the armours named in CapeYokeArmour (default "Drifter_Coat"). Logged once per armour.
                const bool yokeListed = !g_settings.capeYokeArmour[0] || leaf::caperig::NameInList(r.armourMesh.c_str(), g_settings.capeYokeArmour);
                const float yokeOver = leaf::capestep::YokeOver(cp, gearAll.over, yokeListed);   // CapeStep: min, armour list, CapeYokeMax
                if (gearAll.over > 0.0f && !yokeListed)
                {
                    static std::set<std::string> s_yokeSkipLogged;
                    if (s_yokeSkipLogged.size() < 40 && s_yokeSkipLogged.insert(r.armourMesh).second)
                    { char yb[260]; _snprintf_s(yb, sizeof(yb), _TRUNCATE, "test cape: no yoke inflate over '%s' (CapeYokeArmour = '%s')", r.armourMesh.empty() ? "no armour" : r.armourMesh.c_str(), g_settings.capeYokeArmour); RLogCape(yb); }
                }
                const float k = c.yokeOff ? 1.0f : leaf::caperig::YokeScale(yokeOver, g_settings.capeYoke);
                Ogre::OldBone* pv = NULL;
                if (k > 1.0f && !c.grids.empty())
                {
                    bool same = true; const int a0 = c.grids[0].rig.anchor[0];
                    for (size_t g = 0; g < c.grids.size(); ++g) if (!leaf::caperig::SingleAnchor(c.grids[g].rig) || c.grids[g].rig.anchor[0] != a0) same = false;
                    if (same) for (size_t kk = 0; kk < c.bodyDst.size(); ++kk) if ((int)c.bodyDst[kk]->getHandle() == a0) { pv = c.bodyDst[kk]; break; }
                    if (!pv && c.yokeChecked == 0) { c.yokeChecked = -1; RLogCape("test cape: yoke inflate not used - the grids do not all ride one copied body bone"); }
                }
                if (pv && c.yokeDesc.size() != c.bodyDst.size())
                {   // which copies sit below the anchor copy. Kenshi's bones do NOT inherit scale (log 2026-11-13 16:3x: the child
                    // moved exactly as wanted, its own scale stayed), so each of them gets the factor itself: positions then
                    // grow once per level (parent scale.y x local, F47) and every bone's own vertices grow too = one uniform
                    // inflate about the anchor, as the sandbox does it
                    c.yokeDesc.assign(c.bodyDst.size(), 0);
                    for (size_t kk = 0; kk < c.bodyDst.size(); ++kk)
                    {
                        Ogre::OldNode* n = c.bodyDst[kk]->getParent(); int guard = 0;
                        while (n && n != pv && guard++ < 64) n = n->getParent();
                        if (n == pv && c.bodyDst[kk] != pv) c.yokeDesc[kk] = 1;
                    }
                }
                if (pv)
                {
                    const Ogre::Vector3 s0 = pv->getScale();
                    if (c.yokeChecked == 0)
                    {   // falsifier: a child of the anchor copy must move away from it by the factor and carry the scale
                        Ogre::OldBone* ch = NULL;
                        for (size_t kk = 0; kk < c.bodyDst.size() && !ch; ++kk) if (c.bodyDst[kk]->getParent() == pv) ch = c.bodyDst[kk];
                        if (ch)
                        {
                            if (sk) sk->_notifyManualBonesDirty();
                            const Ogre::Vector3 P = pv->_getDerivedPosition(), p0 = ch->_getDerivedPosition(); const float sc0 = ch->_getDerivedScale().y;
                            pv->setScale(s0 * k);
                            // the child's derived values were just read (cached): mark it, or it answers with the old ones.
                            // The first build's check lacked this and failed on every cape (log 2026-11-13 16:1x: "moved 0.000").
                            ch->needUpdate();
                            if (sk) sk->_notifyManualBonesDirty();
                            const Ogre::Vector3 p1 = ch->_getDerivedPosition(), want = P + (p0 - P) * k; const float sc1 = ch->_getDerivedScale().y;
                            const float arm = (p0 - P).length(), err = (p1 - want).length();
                            const bool ok = arm > 1e-3f && err <= 0.25f * arm * (k - 1.0f) + 1e-3f;   // position only: scale is not inherited, set per bone below
                            char yb[300]; _snprintf_s(yb, sizeof(yb), _TRUNCATE, "test cape: yoke inflate check x%.2f about '%s': child '%s' moved %.3f (wanted %.3f, off by %.3f), its own scale %.3f -> %.3f (not inherited: set per bone): %s",
                                                      k, pv->getName().c_str(), ch->getName().c_str(), (p1 - p0).length(), (want - p0).length(), err, sc0, sc1, ok ? "as expected" : "NOT as expected - yoke inflate OFF for this cape");
                            RLogCape(yb);
                            if (!ok) { char ib[120]; _snprintf_s(ib, sizeof(ib), _TRUNCATE, "test cape: yoke inflate check: child inherits scale: %s", ch->getInheritScale() ? "yes" : "NO"); RLogCape(ib); }
                            c.yokeChecked = 1;
                            if (!ok) { c.yokeOff = true; pv->setScale(s0); pv = NULL; }
                        }
                        else { c.yokeChecked = 1; pv->setScale(s0 * k); RLogCape("test cape: yoke inflate - no copied child bone to check, applied unchecked"); }
                    }
                    else pv->setScale(s0 * k);
                    if (pv)
                    {
                        int nd = 0;
                        for (size_t kk = 0; kk < c.bodyDst.size() && kk < c.yokeDesc.size(); ++kk) if (c.yokeDesc[kk]) { c.bodyDst[kk]->setScale(c.bodyDst[kk]->getScale() * k); ++nd; }
                        gearAll.inflate = k; ++c.yokeFrames;
                        if (fabsf(k - c.yokeLogged) > 0.03f)
                        {
                            c.yokeLogged = k;
                            char yb[220]; _snprintf_s(yb, sizeof(yb), _TRUNCATE, "test cape: yoke inflate x%.2f about '%s' + %d bones below it (cells %.2f out, yoke assumes %.2f, CapeYoke %.2f; %ld frames so far)", k, pv->getName().c_str(), nd, gearAll.over, yokeOver, g_settings.capeYoke, c.yokeFrames);
                            RLogCape(yb);
                        }
                    }
                }
                else if (c.yokeLogged > 1.0f) { c.yokeLogged = 1.0f; RLogCape("test cape: yoke inflate off (no armour push now, CapeYoke=0, or failed its check)"); }
                // every copied bone reads its parent again below (the anchor's scale changed, or was put back, after some were read)
                for (size_t kk = 0; kk < c.bodyDst.size(); ++kk) c.bodyDst[kk]->needUpdate();
            }
            if (sk) sk->_notifyManualBonesDirty();
            for (size_t k = 0; k < c.bodyDst.size(); ++k)
            {
                Ogre::OldBone* bo = c.bodyDst[k];
                const Ogre::Vector3 p = bo->_getDerivedPosition(), sc = bo->_getDerivedScale(); const Ogre::Quaternion q = bo->_getDerivedOrientation();
                const unsigned short h = bo->getHandle();
                if (h < c.now.size()) { c.now[h].p = leaf::V3(p.x, p.y, p.z); c.now[h].q = leaf::caperig::Quat(q.w, q.x, q.y, q.z); c.now[h].sy = sc.y; }
            }
            if (c.propLogs < 1 && OgreBuildOk() && !c.grids.empty() && c.grids[0].bones[0])
            {   // falsifier for "cloth bones have proportions 1" (CellLocals divides by the parent's scale only)
                ++c.propLogs; float pa[6]; BoneProportions(c.grids[0].bones[0], pa);
                char pb[200]; _snprintf_s(pb, sizeof(pb), _TRUNCATE, "test cape: cloth bone proportions A (%.2f,%.2f,%.2f) B (%.2f,%.2f,%.2f) (expected 1)", pa[0], pa[1], pa[2], pa[3], pa[4], pa[5]);
                RLogCape(pb);
            }
        }
        // scene <-> mesh space: LOCAL = the node at 'top' turned with the wearer; BODY = the character node (m2w)
        const Ogre::Vector3 org = c.body ? m2w.p : top;
        const Ogre::Quaternion qi = m2w.q.Inverse();
        const V3 orgV = leaf::capestep::Origin(c.body, mp2, topV); const leaf::beads::Q qiV = leaf::beads::Inv(mp2.q);   // CapeStep ToMesh
        if (c.tuneGen != g_settings.generation)
        {
            c.tuneGen = g_settings.generation;
            char tb[460]; _snprintf_s(tb, sizeof(tb), _TRUNCATE, "test cape tuning: drag %.3f (x%.2f liveliness), inertia %.2f, bend %.2f, shear %.2f, damp %.2f, anti-twist %.0f deg, gravity x%.2f (x%.2f liveliness), wind x%.1f of the beads' %.2f, limits %s, back %.2f (+%.2f with a pack: %s), hold %.3f",
                                      g_settings.capeDrag, g_settings.liveDrag, g_settings.capeInertia, g_settings.capeBend, g_settings.capeShear, g_settings.capeDamp, g_settings.capeMaxTwist, g_settings.capeGravity, g_settings.liveWeight,
                                      g_settings.capeWind, g_settings.windScale, g_settings.capeLimits ? "on" : "off",
                                      g_settings.capeBack, g_settings.capePackBack, packFit ? "yes" : (r.bulk.pack || r.gearPack) ? "worn, ignored (CapePack=0)" : "no", c.hold);
            RLogCape(tb);
        }
        float capeWind = g_settings.capeWind;
        if (g_settings.capeCompareN > 0)
        {   // side-by-side test: each wearer gets the next CapeCompare value, in the order their capes appear; announced
            // on screen and in the log with the character's name (falsifier for the tuning: the user compares in ONE clip)
            if (c.cmpGen != g_settings.generation)
            {
                c.cmpGen = g_settings.generation;
                if (c.cmpSlot < 0) c.cmpSlot = s_capeCompareNext++;
                c.cmpWind = g_settings.capeCompare[c.cmpSlot % g_settings.capeCompareN];
                char name[64] = { 0 };
                if (!ReadKenshiStringMember(r.ch, OFF_RootObjectBase_displayName, name, sizeof(name))) strcpy_s(name, "?");
                char mb[200]; _snprintf_s(mb, sizeof(mb), _TRUNCATE, "LEAF compare: %s = CapeWind %.1f", name, c.cmpWind);
                RLogCape(mb);
                _snprintf_s(s_compareMsg, sizeof(s_compareMsg), _TRUNCATE, "%s", mb); s_compareMsgNew = true;
            }
            capeWind = c.cmpWind;
        }
        else c.cmpGen = 0xFFFFFFFFu;

        float spreadAmount = 0.0f;
        if (c.anySpread)
        {   // the wearer's ground speed -> the spread amount (CapeStep.h SpreadUpdate); logged every 10 s while it moves
            spreadAmount = leaf::capestep::SpreadUpdate(c.drive, c.sspec, mp2.p, f.dt, wpm, f.gameDt);   // speed over game time, not the cloth's scaled dt
            if (spreadAmount > 0.01f && GetTickCount64() - c.spreadLogT > 10000)
            { c.spreadLogT = GetTickCount64(); char sb[160]; _snprintf_s(sb, sizeof(sb), _TRUNCATE, "test cape %s: spread %.2f at %.1f m/s", c.meshName.c_str(), spreadAmount, c.drive.speed); RLogCape(sb); }
        }
        for (size_t g = 0; g < c.grids.size(); ++g)
        {
            CapeGrid& G = c.grids[g]; const leaf::caperig::Desc& R = G.rig;
            // every cell's target (CapeStep GridTargets): BODY = riding its anchors over gear (row 0 = pins, the rest =
            // shape-hold targets; gearAll's inflate = the yoke factor on the anchor copy this frame); LOCAL = the bind grid in
            // the wearer's frame (row 0 = the pin line, as C1's CapeRest)
            V3 tgt[CAPE_MAX];
            if (c.body && (fabsf(gearAll.pack - c.gearPackLogged) > 0.05f || fabsf(gearAll.over - c.gearOverLogged) > 0.05f))
            {   // log a real change only: the measured coat flickers by 0.01 every frame (2026-11-11 play log: 87,041 lines,
                // 70% of LEAF's log, from 0.59 <-> 0.60)
                c.gearPackLogged = gearAll.pack; c.gearOverLogged = gearAll.over;
                char gb[300]; _snprintf_s(gb, sizeof(gb), _TRUNCATE, "test cape: gear fit - back cells +%.2f behind (backpack%s), all cells +%.2f out (body armour: measured coat %.2f + margin %.2f, minimum %.2f; top row x%.2f), model units",
                                          gearAll.pack, packFit ? "" : ((r.bulk.pack || r.gearPack) ? ", worn but ignored: CapePack=0" : ", none"), gearAll.over, coatAll, g_settings.capeOverMargin, g_settings.capeOverArmour, gearAll.top);
                RLogCape(gb);
            }
            leaf::caperig::Spread* spG = (g < c.feel.size() && c.feel[g].spread && c.spread[g].on) ? &c.spread[g] : NULL;
            if (spG) spG->amount = spreadAmount;
            leaf::capestep::GridTargets(R, c.body, c.body ? &c.now[0] : NULL, gearAll, mp2, wpm, topV, fr, tgt, spG);
            if (leaf::capestep::GridEnsure(G.cloth, G.inited, G.lastWpm, R, wpm))
            {
                char ib[200]; _snprintf_s(ib, sizeof(ib), _TRUNCATE, "test cape: grid '%s' solver ready (%d x %d, %s, %d links ok: %s)", R.name.c_str(), R.rows, R.cols,
                                          R.side == leaf::caperig::SIDE_WRAP ? "no side push" : (R.side == leaf::caperig::SIDE_FRONT ? "kept in front" : "kept behind"), G.cloth.Count(), G.cloth.Count() ? "yes" : "REFUSED");
                RLogCape(ib);
            }
            // tuning, pins, hold, leash, wind, ground (CapeStep GridTune). Front panels hug the chest (in game 2026-11-06: the
            // poncho's front grid ballooned into an apron at a run): a firmer hold and a leash to the modelled drape (CapeFrontHold /
            // CapeFrontLeash); back grids: CapeBackLeash (off by default); the back panel gives way to the wind (CapeHoldWind),
            // logged every 30 s while it acts
            leaf::capestep::Params cpG = cp; float holdG = c.hold, windG = capeWind;   // leaf.json feel on this grid (2026-11-28; none = as before)
            if (g < c.feel.size()) leaf::capestep::ApplyFeel(cpG, holdG, windG, c.feel[g], spreadAmount);
            const leaf::capestep::HoldUse hu = leaf::capestep::GridTune(G.cloth, R, c.body, holdG, cpG, wpm, fr, tgt, f.wind, windG, f.ground, f.groundY);
            if (hu.windEased)
            {
                static unsigned long long s_hwLogT = 0;
                if (hu.hold < hu.before * 0.95f && GetTickCount64() - s_hwLogT > 30000)
                { s_hwLogT = GetTickCount64(); char hb[200]; _snprintf_s(hb, sizeof(hb), _TRUNCATE, "test cape: back panel hold %.4f -> %.4f in a cape push of %.0f (CapeHoldWind %.0f)", hu.before, hu.hold, hu.push, g_settings.capeHoldWind); RLogCape(hb); }
            }
            for (int s = 0; s < 24; ++s)
            {   // last frame's pushes per collider slot -> per body part (the slots are re-added below, maybe in another order);
                // slots past the body's (weapon colliders added later) count as "other" (index CK_COUNT)
                const int k = (s < G.slotN && G.slotKind[s] >= 0 && G.slotKind[s] < CK_COUNT) ? G.slotKind[s] : CK_COUNT;
                G.kindPush[k] += G.cloth.n.pushBySlot[s];
                G.kindDepth[k] += G.cloth.n.depthBySlot[s];
                if (G.cloth.n.depthMaxBySlot[s] > G.kindDepthMax[k]) G.kindDepthMax[k] = G.cloth.n.depthMaxBySlot[s];
            }
            for (int s = 0; s < 24; ++s) { G.cloth.n.pushBySlot[s] = 0; G.cloth.n.depthBySlot[s] = 0.0f; G.cloth.n.depthMaxBySlot[s] = 0.0f; }
            // the body's capsules (CapeStep GridColliders): CapePack=0 = the pack is not there for the cloth; the torso made
            // smaller by the gear cap, never below the bare body; the leg rule only on a RAISED thigh (user 2026-11-11: standing,
            // the push-out propped the poncho front like a board)
            float torsoR[2] = { -1.0f, -1.0f };
            leaf::capestep::GridColliders(G.cloth, r.caps, r.capKind, r.capBase, r.numCaps, f.useCaps, cp, torsoShrink, wpm, G.slotKind, G.slotN, torsoR);
            if (torsoR[0] >= 0.0f && g == 0)
            {
                static long s_shrinkLogs = 0;
                if (s_shrinkLogs < 12) { ++s_shrinkLogs; char sb[220]; _snprintf_s(sb, sizeof(sb), _TRUNCATE, "test cape: torso collider %.2f -> %.2f for the cloth (the armour push was capped by %.2f, CapeOverMax)", torsoR[0] / wpm, torsoR[1] / wpm, torsoShrink); RLogCape(sb); }
            }
        }
        for (size_t h = 0; h < c.chains.size(); ++h)
        {   // chains: link 01 pinned where it rides its anchor (BODY) or at its bind place in the cape frame (LOCAL)
            // a cloth streamer (Streamer.h, 2026-11-06: the ChainSim strips read as spikes): per-link rest lengths, heavier
            // tip, air drag, bend and stretch limits; tuning = the CapeStrand* keys (live). CapeStep: StrandParams, ChainEnsure,
            // ChainFeed (link 01's pin, the root direction, the hold's targets, the wind as the air's velocity = push / air drag,
            // the body hull (+ the pack with CapePack=1), and the cape's own cloth from LAST frame as thin capsules along and
            // across every grid (2026-11-06, poncho v4's hood chain lies on the back grid): a strand never sinks through the cape)
            CapeChain& H = c.chains[h]; const leaf::caperig::ChainDesc& R = H.rig;
            const leaf::StreamerParams sp = leaf::capestep::StrandParams(cp, R, wpm);
            if (leaf::capestep::ChainEnsure(H.sim, H.inited, H.lastWpm, R, sp, wpm))
            {
                char ib[260]; _snprintf_s(ib, sizeof(ib), _TRUNCATE, "test cape: strand '%s' solver ready (%d links, mean link %.2f model units, links differ up to %.0f%%)%s",
                                          R.name.c_str(), H.sim.Count(), R.spacing, R.spacingErr * 100.0f, H.sim.Count() ? "" : " - REFUSED (bad rest shape)"); RLogCape(ib);
            }
            leaf::capestep::GridRef gr[CAPE_MAX_GRIDS]; int ngr = 0;
            for (size_t g = 0; g < c.grids.size() && ngr < CAPE_MAX_GRIDS; ++g) { gr[ngr].cloth = &c.grids[g].cloth; gr[ngr].rows = c.grids[g].rig.rows; gr[ngr].cols = c.grids[g].rig.cols; gr[ngr].inited = c.grids[g].inited; ++ngr; }
            leaf::capestep::ChainFeed(H.sim, sp, R, c.body, c.body ? &c.now[0] : NULL, mp2, wpm, topV, fr, f.wind, capeWind, f.ground, f.groundY,
                                      r.caps, r.capKind, r.numCaps, f.useCaps, cp, gr, ngr);
        }
        if (g_settings.capeWeapons)
        {
            // Kenshi's slot pose is in ABSOLUTE world coordinates (log 2026-11-01 19:2x: 43,000 units from the scene
            // node, same height): the floating origin (F1). Scene = absolute + (node scene position - absolute position).
            Ogre::Vector3 abs(0, 0, 0);
            const bool haveAbs = SafeAbsPos(r.ch, &abs);
            const Ogre::Vector3 toScene = haveAbs ? m2w.p - abs : Ogre::Vector3::ZERO;
            Ogre::Entity* bodyEnt = ap->getBody();
            ResolveBoundsCalls();
            for (int s = 0; s < 2; ++s)
            {
                const std::string& slot = s == 0 ? s_slotBack : s_slotHip;
                Ogre::Vector3 p(0, 0, 0); Ogre::Quaternion q = Ogre::Quaternion::IDENTITY;
                const int got = SlotPose(ap, slot, &p, &q);
                if (got <= 0) { if (got < 0 && c.weaponLogs < 12) { ++c.weaponLogs; RErr("test cape: fault reading a weapon slot (ignored)"); } c.wAe[s] = NULL; continue; }
                if (!haveAbs) continue;
                // the weapon entity and its box: looked up again only when the slot's record changes
                void* ae = SlotRecord(ap, slot);
                if (ae != c.wAe[s])
                {
                    c.wAe[s] = ae; c.wEnt[s] = (ae && bodyEnt) ? FindWeaponEntity((const unsigned char*)ae, bodyEnt) : NULL;
                    c.wBox[s] = WeaponBounds(c.wEnt[s], c.wMin[s], c.wMax[s]);
                    c.wLogs[s] = 0;
                }
                const Ogre::Vector3 wp = p + toScene;          // slot origin in scene space
                const float sc = wpm;                            // model units -> scene units
                leaf::Capsule wc;
                Ogre::Vector3 axis(0, 1, 0), centre = wp; float half = 0, rad = g_settings.capeWeaponRad;
                if (c.wBox[s])
                {   // capsule along the box's longest local side, through its centre; radius from the middle side
                    const leaf::capemath::BoxCapsule bc = leaf::capemath::CapsuleFromBox(c.wMin[s], c.wMax[s]);   // CapeMath.h (fuzzed)
                    const Ogre::Vector3 lc(bc.centre[0], bc.centre[1], bc.centre[2]);
                    Ogre::Vector3 la(0, 0, 0); la[bc.axis] = 1.0f;
                    axis = q * la; centre = wp + q * (lc * sc);
                    half = bc.half * sc;
                    rad = bc.radius;                             // model units
                }
                else if (!g_settings.capeWeaponGuess)
                {   // F85 (user clips 2026-11-02 13:58 / 14:04; sandbox turn test with the logged capsule: fling 32-46 -> 68-78 deg):
                    // a guessed capsule from the slot pose sits where no weapon is (behind the hips) and bats the cape flat on
                    // turns or holds it up after a stop. Without the measured box: no collider (CapeWeaponGuess=1 = old guess).
                    if (c.wLogs[s] < 2) { ++c.wLogs[s]; char nb[200]; _snprintf_s(nb, sizeof(nb), _TRUNCATE, "test cape: weapon slot '%s': entity %s, box not read -> no collider (F85; CapeWeaponGuess=1 restores the old guess)", slot.c_str(), c.wEnt[s] ? "found" : "NOT found"); RLogCape(nb); }
                    continue;
                }
                else { half = 0.5f * g_settings.capeWeaponLen * sc; axis = q * Ogre::Vector3::UNIT_Y; }
                // sanity: the weapon must be on this character (within 3 m of the node), or it isn't used
                const float dist = (centre - m2w.p).length() / wpm;
                if (!(dist < 30.0f)) { if (c.wLogs[s] < 3) { ++c.wLogs[s]; char eb[200]; _snprintf_s(eb, sizeof(eb), _TRUNCATE, "test cape: weapon slot '%s' ignored: %.1f model units from the character after the origin shift", slot.c_str(), dist); RLogCape(eb); } continue; }
                wc.a = ToV3(centre - axis * half); wc.b = ToV3(centre + axis * half); wc.r = rad * wpm;
                for (size_t g = 0; g < c.grids.size(); ++g) c.grids[g].cloth.AddCollider(wc);
                if (c.wLogs[s] < 2)
                {
                    ++c.wLogs[s];
                    const Ogre::Vector3 rel = m2w.q.Inverse() * (centre - m2w.p) / wpm, ra = m2w.q.Inverse() * axis;
                    char wb[460]; _snprintf_s(wb, sizeof(wb), _TRUNCATE,
                        "test cape: weapon slot '%s': entity %s, box %s (%.1f x %.1f x %.1f); capsule centre (%.1f, %.1f, %.1f) model units from the feet (+Z front), axis (%.2f, %.2f, %.2f) in model space, length %.1f, radius %.1f",
                        slot.c_str(), c.wEnt[s] ? "found" : "NOT found", c.wBox[s] ? "read" : "not read (default capsule)",
                        c.wBox[s] ? c.wMax[s][0] - c.wMin[s][0] : 0.0f, c.wBox[s] ? c.wMax[s][1] - c.wMin[s][1] : 0.0f, c.wBox[s] ? c.wMax[s][2] - c.wMin[s][2] : 0.0f,
                        rel.x, rel.y, rel.z, ra.x, ra.y, ra.z, 2 * half / wpm, rad);
                    RLogCape(wb);
                }
            }
        }
        for (size_t g = 0; g < c.grids.size(); ++g) c.grids[g].cloth.Step(f.dt);
        for (size_t h = 0; h < c.chains.size(); ++h) c.chains[h].sim.Step(f.dt);
        // entity: LOCAL = its own node at the cape top, turned with the wearer, model scale (floating origin rules as the
        // beads); BODY = on the character node already (CapeRigUp), nothing to place
        if (!c.body)
        {
            Ogre::Vector3 scale = Ogre::Vector3(wpm, wpm, wpm) / f.spS;
            c.node->setPosition((f.spQi * (top - f.spP)) / f.spS);
            c.node->setOrientation(f.spQi * m2w.q);
            c.node->setScale(scale);
        }
        // bones: each particle -> mesh space; orientation = the grid frame now x the bind frame's inverse x the bind
        // orientation (CapeRig.h); then local = parent^-1 x wanted (parent: the cell above, the static root, or a body bone)
        int hemI = 0; leaf::V3 hemWant(0, 0, 0);
        for (size_t g = 0; g < c.grids.size(); ++g)
        {
            CapeGrid& G = c.grids[g]; const leaf::caperig::Desc& R = G.rig;
            leaf::V3 mp[CAPE_MAX];
            for (int i = 0; i < R.n; ++i)
            {
                mp[i] = leaf::capestep::ToMesh(G.cloth.Pos(i), orgV, qiV, wpm);
            }
            {   // Inertia=1: the grid's snaps (jump guard, NaN guard, rest pose) faded out over InertiaTime
                leaf::V3 rel[CAPE_MAX];
                for (int i = 0; i < R.n; ++i) rel[i] = mp[i];
                const bool sn = G.cloth.n.snaps != G.snapsSeen; G.snapsSeen = G.cloth.n.snaps;
                BlendApply(r.ch, G.blend, rel, R.n, sn, f.dt, G.blendLogs, "cape", "grid reset");
                if (g_settings.inertia && G.blend.active) for (int i = 0; i < R.n; ++i) mp[i] = rel[i];
            }
            leaf::V3 lp[CAPE_MAX]; leaf::caperig::Quat lq[CAPE_MAX], mo[CAPE_MAX];
            leaf::caperig::CellLocals(R, mp, &c.now[0], lp, lq, mo);
            for (int i = 0; i < R.n; ++i)
            {
                G.bones[i]->setPosition(Ogre::Vector3(lp[i].x, lp[i].y, lp[i].z));
                G.bones[i]->setOrientation(Ogre::Quaternion(lq[i].w, lq[i].x, lq[i].y, lq[i].z));
            }
            if (g == 0) { hemI = (R.rows - 1) * R.cols + R.cols / 2; hemWant = mp[hemI]; }
        }
        for (size_t h = 0; h < c.chains.size(); ++h)
        {
            CapeChain& H = c.chains[h]; const leaf::caperig::ChainDesc& R = H.rig;
            leaf::V3 mp[leaf::rig::MAX_CHAIN], lp[leaf::rig::MAX_CHAIN]; leaf::caperig::Quat lq[leaf::rig::MAX_CHAIN], mo[leaf::rig::MAX_CHAIN];
            for (int k = 0; k < R.n; ++k)
            {
                mp[k] = leaf::capestep::ToMesh(H.sim.Pos(k), orgV, qiV, wpm);
            }
            leaf::caperig::ChainLocals(R, mp, &c.now[0], lp, lq, mo);
            for (int k = 0; k < R.n; ++k)
            {
                H.bones[k]->setPosition(Ogre::Vector3(lp[k].x, lp[k].y, lp[k].z));
                H.bones[k]->setOrientation(Ogre::Quaternion(lq[k].w, lq[k].x, lq[k].y, lq[k].z));
            }
        }
        if (sk) sk->_notifyManualBonesDirty();
        if (ResolveSkipAnim() && c.skipOn != (g_settings.capeSkipAnim ? 1 : 0))
        {
            s_setSkipAnim(c.ent, g_settings.capeSkipAnim); c.skipOn = g_settings.capeSkipAnim ? 1 : 0;
            RLogCape(g_settings.capeSkipAnim ? "test cape: skip-animation flag ON (A/B)" : "test cape: skip-animation flag OFF (A/B)");
        }
        if (g_settings.capeSkipAnim && ResolveCacheBones()) s_cacheBones(c.ent);
        if (g_settings.capeInvalidate) InvalidateParentXform(c.ent);
        c.ent->_updateAnimation();
        ++c.frames;
        // falsifiers for the pose maths (Kenshi's OldBone has extra per-bone proportion vectors, F47): after 30 frames,
        // read the first grid's hem bone back from Ogre and compare with where LEAF put it (mesh space); in BODY mode also
        // the first copied body bone against the wearer's. Logged 3 times.
        if (c.frames >= 30 && c.poseChecks < 3 && (c.frames % 60) == 30 && !c.grids.empty() && c.grids[0].bones[hemI])
        {
            ++c.poseChecks;
            const Ogre::Vector3 want(hemWant.x, hemWant.y, hemWant.z), got = c.grids[0].bones[hemI]->_getDerivedPosition();
            float bodyErr = -1.0f; const char* bodyName = "-";
            if (c.body && !c.bodyDst.empty())
            {
                const size_t k = c.bodyDst.size() / 2;
                bodyErr = (c.bodyDst[k]->_getDerivedPosition() - c.bodySrc[k]->_getDerivedPosition()).length();
                bodyName = c.bodyDst[k]->getName().c_str();
            }
            char b[400]; _snprintf_s(b, sizeof(b), _TRUNCATE, "test cape pose check %d: hem bone wanted (%.2f,%.2f,%.2f) got (%.2f,%.2f,%.2f), error %.3f model units%s; body bone '%s' cape vs wearer %.3f%s",
                                     c.poseChecks, want.x, want.y, want.z, got.x, got.y, got.z, (got - want).length(), (got - want).length() > 0.05f ? " - MISMATCH" : "",
                                     bodyName, bodyErr, bodyErr > 0.05f ? " - MISMATCH" : "");
            RLogCape(b);
        }
        const unsigned long long now = GetTickCount64();
        if (now >= c.nextLog && !c.grids.empty())
        {
            c.nextLog = now + 5000;
        {   // falsifiers for "invisible": is it set visible, attached, near the wearer, with which material?
                const int vis = ResolveVisibility() ? (int)s_getVisible(c.ent) : -1;
                const bool att = c.ent->getParentSceneNode() != NULL;
                Ogre::SceneNode* cn = f.ap->getSceneNode();
                const float dist = cn ? ((c.ent->getParentSceneNode() ? c.ent->getParentSceneNode() : c.node)->_getDerivedPositionUpdated() - cn->_getDerivedPositionUpdated()).length() / wpm : -1.0f;
                char vb[260]; _snprintf_s(vb, sizeof(vb), _TRUNCATE, "test cape view: material %s (CapeMaterial=%d), visible %d, attached %d, cape node %.1f model units from the wearer's node, flags 0x%08X queue %u",
                                          c.matName.c_str(), c.mat, vis, att ? 1 : 0, dist, (unsigned)c.ent->getVisibilityFlags(), (unsigned)c.ent->getRenderQueueGroup());
                RLogCape(vb);
                {   // F77: what Ogre really draws the cape with (and the optional repair)
                    char ds[420]; int soft = -1, matOk = -1, skelVp = 0;
                    const int wrong = CapeDrawState(c.ent, c.matName.c_str(), ds, sizeof(ds), &soft, &matOk, &skelVp);
                    char db[460]; _snprintf_s(db, sizeof(db), _TRUNCATE, "test cape %s", ds); RLogCape(db);
                    if (wrong && g_settings.capeHeal)
                    {
                        const bool ok = CapeHealSafe(c.ent, c.matName.c_str(), soft, matOk);
                        char hb[200]; _snprintf_s(hb, sizeof(hb), _TRUNCATE, "test cape: CapeHeal fired (%s%s) - %s", matOk == 0 ? "material set back" : "",
                                                  soft == 1 ? (matOk == 0 ? " + re-evaluated skinning" : "re-evaluated skinning") : "", ok ? "done" : "FAULTED");
                        RLogCape(hb);
                    }
                }
                // what the GPU reads (F-recipe: Entity +0x270 = world matrices, +0x280 = count): finite? where?
                int bad = 0; float tx = 0, ty = 0, tz = 0, hx = 0, hy = 0, hz = 0;
                const int hh = c.grids[0].bones[hemI] ? (int)c.grids[0].bones[hemI]->getHandle() : 0;
                const int nW = ReadCapeGpu(c.ent, hh, &bad, &tx, &ty, &tz, &hx, &hy, &hz);
                const Ogre::Vector3 np = (c.ent->getParentSceneNode() ? c.ent->getParentSceneNode() : c.node)->_getDerivedPositionUpdated();
                char gb[360]; _snprintf_s(gb, sizeof(gb), _TRUNCATE, "test cape GPU: %d world matrices, %d non-finite values; root at (%.1f,%.1f,%.1f), hem bone at (%.1f,%.1f,%.1f), cape node at (%.1f,%.1f,%.1f) | skip %d, invalidate %d",
                                          nW, bad, tx, ty, tz, hx, hy, hz, np.x, np.y, np.z, g_settings.capeSkipAnim ? 1 : 0, g_settings.capeInvalidate ? 1 : 0);
                RLogCape(gb);
            }
            for (size_t g = 0; g < c.grids.size(); ++g)
            {
                CapeGrid& G = c.grids[g]; const leaf::caperig::Desc& R = G.rig;
                const leaf::GridClothCounters& n = G.cloth.n;
                // hem centre below / behind the grid's own pin line centre, model units (C1: the shoulders)
                Ogre::Vector3 pc(0, 0, 0), hc(0, 0, 0);
                for (int cc = 0; cc < R.cols; ++cc) { const leaf::V3& a = G.cloth.Pos(0, cc); const leaf::V3& h = G.cloth.Pos(R.rows - 1, cc); pc += Ogre::Vector3(a.x, a.y, a.z); hc += Ogre::Vector3(h.x, h.y, h.z); }
                const Ogre::Vector3 d = (qi * ((hc - pc) / (float)R.cols)) / wpm;
                char b[600]; _snprintf_s(b, sizeof(b), _TRUNCATE,
                    "test cape (5 s) grid '%s': frames %ld | hem %.1f below / %.1f behind the pin line (model units) | substeps %ld, capsule pushes %ld (front-to-back %ld), tether %ld, ground %ld, lift %ld, front %ld, resets jump %ld / NaN %ld, anti-twist fixes %ld, hold steps %ld, leg pushes (no drape allowance) %ld, on top of a leg %ld, flutter %ld (wind-driven %ld) | %d colliders",
                    R.name.c_str(), c.frames, -d.y, -d.z, n.substeps, n.capPushes, n.frontToBack, n.tetherClamps, n.groundHits, n.liftClamps, n.frontClamps, n.resetsJump, n.resetsNaN, n.twistFixes, n.holdSteps, n.legHard, n.legTop, n.flutterSteps, n.windFlutterSteps, f.useCaps ? r.numCaps : 0);
                RLogCape(b);
                {   // 2026-11-14: which body part pushes the cloth, per frame since the last line (falsifier for "the torso
                    // collider makes it stiff": after the torso shrink, torso should no longer lead)
                    const long nf = c.frames - G.framesPrev; const float inv = nf > 0 ? 1.0f / (float)nf : 0.0f;
                    float pk[CK_COUNT + 1], dm[CK_COUNT + 1], dx[CK_COUNT + 1];   // pushes per frame; push depth mean / max (cloth units)
                    for (int k = 0; k <= CK_COUNT; ++k)
                    {
                        const long np = G.kindPush[k] - G.kindPrev[k];
                        pk[k] = np * inv; dm[k] = np > 0 ? (float)((G.kindDepth[k] - G.kindDepthPrev[k]) / (double)np) : 0.0f; dx[k] = G.kindDepthMax[k];
                        G.kindPrev[k] = G.kindPush[k]; G.kindDepthPrev[k] = G.kindDepth[k]; G.kindDepthMax[k] = 0.0f;
                    }
                    G.framesPrev = c.frames;
                    char pb[700]; _snprintf_s(pb, sizeof(pb), _TRUNCATE,
                        "test cape (5 s) grid '%s': pushes per frame by body part: torso %.1f, pelvis %.1f, thighs %.1f / %.1f, calves %.1f / %.1f, upper arms %.1f / %.1f, forearms %.1f / %.1f, pack %.1f, other %.1f (%ld frames)",
                        R.name.c_str(), pk[CK_TORSO], pk[CK_PELVIS], pk[CK_LTHIGH], pk[CK_RTHIGH], pk[CK_LCALF], pk[CK_RCALF], pk[CK_LUPPER], pk[CK_RUPPER], pk[CK_LFORE], pk[CK_RFORE], pk[CK_PACK], pk[CK_COUNT], nf);
                    RLogCape(pb);
                    // 2026-11-14: how deep those pushes start inside each capsule (falsifier for "a count is propping": a
                    // resting contact shows a tiny mean depth; propping cloth shows a mean that stays well above the particle radius)
                    _snprintf_s(pb, sizeof(pb), _TRUNCATE,
                        "test cape (5 s) grid '%s': push depth mean / max by body part: torso %.3f / %.3f, pelvis %.3f / %.3f, thighs %.3f / %.3f, %.3f / %.3f, calves %.3f / %.3f, %.3f / %.3f, upper arms %.3f / %.3f, %.3f / %.3f, forearms %.3f / %.3f, %.3f / %.3f, pack %.3f / %.3f, other %.3f / %.3f",
                        R.name.c_str(), dm[CK_TORSO], dx[CK_TORSO], dm[CK_PELVIS], dx[CK_PELVIS], dm[CK_LTHIGH], dx[CK_LTHIGH], dm[CK_RTHIGH], dx[CK_RTHIGH], dm[CK_LCALF], dx[CK_LCALF], dm[CK_RCALF], dx[CK_RCALF],
                        dm[CK_LUPPER], dx[CK_LUPPER], dm[CK_RUPPER], dx[CK_RUPPER], dm[CK_LFORE], dx[CK_LFORE], dm[CK_RFORE], dx[CK_RFORE], dm[CK_PACK], dx[CK_PACK], dm[CK_COUNT], dx[CK_COUNT]);
                    RLogCape(pb);
                }
            }
            for (size_t h = 0; h < c.chains.size(); ++h)
            {   // strands: every rule's counter, and the shape now (longest link vs rest, sharpest bend)
                const CapeChain& H = c.chains[h]; const leaf::StreamerCounters& n = H.sim.c;
                float st = 0, bend = 0;
                for (int k = 1; k < H.sim.Count(); ++k)
                {
                    const leaf::V3 a = H.sim.Pos(k) - H.sim.Pos(k - 1); const float l = leaf::Len(a);
                    if (H.sim.RestLen(k) > 0) { const float s = l / H.sim.RestLen(k) - 1.0f; if (s > st) st = s; }
                    if (k >= 2) { const leaf::V3 p = H.sim.Pos(k - 1) - H.sim.Pos(k - 2); const float lp = leaf::Len(p);
                                  if (l > 1e-6f && lp > 1e-6f) { float cs = leaf::Dot(a, p) / (l * lp); if (cs > 1) cs = 1; if (cs < -1) cs = -1; const float ang = acosf(cs) * 57.29578f; if (ang > bend) bend = ang; } }
                }
                char b[460]; _snprintf_s(b, sizeof(b), _TRUNCATE, "test cape (5 s) strand '%s': longest link +%.1f%%, sharpest bend %.0f deg | substeps %ld, stretch caps %ld, bend limits %ld, root limits %ld, capsule pushes %ld, ground %ld, hold steps %ld, snaps %ld, NaN resets %ld, bad inputs %ld, near-box fallbacks %ld",
                                         H.rig.name.c_str(), st * 100.0f, bend, n.substeps, n.stretchClamps, n.bendClamps, n.rootClamps, n.capPushes, n.groundHits, n.holdSteps, n.snaps, n.nanResets, n.badInputs, n.fullScans);
                RLogCape(b);
            }
        }
    }
    static int SafeUpdateCape(Rig& r, const CapeFrame& f)
    {
        __try { UpdateCape(r, f); s_capeWho = ""; return 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    // Draw check, method 1 (every frame, logged every 5 s). Before this frame's update: compare the copy's GPU world
    // matrices (+0x270, what it drew last frame) with the body's (+0x270, what the body drew last frame): the largest
    // bone-translation gap is the visible "trail". Then hash the copy's +0x270 around _updateAnimation: unchanged while
    // the body moves = Ogre skipped the rebuild (frozen copy). Falsifier: a trailing/frozen clip while this logs
    // gap ~0 and rebuilt = every frame means the GPU draws from somewhere else.
    static float DrawGapImpl(GarmentCopy& g)
    {
        const unsigned char* be = reinterpret_cast<const unsigned char*>(g.bodyEnt);
        const unsigned char* ce = reinterpret_cast<const unsigned char*>(g.ent);
        const unsigned short nb = *(const unsigned short*)(be + 0x280), nc = *(const unsigned short*)(ce + 0x280);
        const float* bw = *(const float* const*)(be + 0x270);
        const float* cw = *(const float* const*)(ce + 0x270);
        if (!bw || !cw || nb != nc || nb == 0 || nb > 256) return -1.0f;
        if (!g.gapMaskDone)
        {   // matrix index = bone handle; names from the body bones LEAF already reads (as in the pose check log)
            g.gapMaskDone = true; g.gapSkip.assign(nb, 0); g.gapNames.assign(nb, std::string());
            for (size_t k = 0; k < g.srcB.size(); ++k)
            {
                Ogre::OldBone* bone = g.srcB[k]; if (!bone) continue;
                const unsigned short h = bone->getHandle(); if (h >= nb) continue;
                g.gapNames[h] = bone->getName();
                if (g.gapNames[h].find("Prop") != std::string::npos) g.gapSkip[h] = 1;
            }
            // 2026-11-01 (F73 eye check): the gap is weighted by how much of THIS garment each bone moves (sum of its
            // vertex weights in the .mesh file; mesh-file bone index = skeleton bone handle). The old check took the
            // single worst bone: a right hand that moves 3% of Lord Yi's coat (366 of 12642) or none of Bombingham's
            // bare arm made every walk window FAIL while the clips with copies ON vs OFF looked the same. The result is
            // the average distance the garment's surface is drawn off (bone-translation proxy). No readable weights:
            // every bone counts equally (old behaviour, logged).
            const MeshFileData* mf = CachedMeshFile(g.mesh);
            g.gapW.assign(nb, 0.0f); int nUsed = 0; float tot = 0.0f;
            if (mf)
                for (size_t si = 0; si < mf->subs.size(); ++si)
                    for (size_t k = 0; k < mf->subs[si].weights.size(); ++k)
                    {
                        const MeshVertexBoneWeight& w = mf->subs[si].weights[k];
                        if (w.bone < nb && w.weight > 0.0f && w.weight <= 1.0f && !g.gapSkip[w.bone]) g.gapW[w.bone] += w.weight;
                    }
            for (unsigned short h = 0; h < nb; ++h) if (g.gapW[h] > 0.0f) { ++nUsed; tot += g.gapW[h]; }
            if (nUsed > 0 && tot > 0.0f)
            {
                for (unsigned short h = 0; h < nb; ++h) { g.gapW[h] /= tot; if (g.gapW[h] <= 0.0f) g.gapSkip[h] = 1; }
                g.gapBonesUsed = nUsed;
            }
            else g.gapW.clear();
            {   // rule log (fires once per copy)
                char b[260]; _snprintf_s(b, sizeof(b), _TRUNCATE, "garment copy '%s': draw check measures %s: %s (%d of %u bones)",
                                         g.who, g.mesh, nUsed > 0 ? "the garment's own bones, weighted by its vertices" : "ALL bones (no bone weights read from the mesh file)",
                                         nUsed > 0 ? nUsed : (int)nb, (unsigned)nb);
                RLog(b);
            }
        }
        float worst = 0.0f, wsum = 0.0f; int wi = -1;
        const bool weighted = g.gapW.size() == nb;
        for (unsigned short i = 0; i < nb; ++i)
        {
            if (i < g.gapSkip.size() && g.gapSkip[i]) continue;
            const float* a = bw + i * 16; const float* b = cw + i * 16;
            const float dx = a[3] - b[3], dy = a[7] - b[7], dz = a[11] - b[11];
            const float d = sqrtf(dx * dx + dy * dy + dz * dz);
            if (d > worst) { worst = d; wi = i; }
            if (weighted) wsum += g.gapW[i] * d;
        }
        g.gapWorstBone = wi; g.gapWorstDist = worst;
        return weighted ? wsum : worst;
    }
    static unsigned int CopyWorldHash(GarmentCopy& g)
    {
        __try
        {
            const unsigned char* ce = reinterpret_cast<const unsigned char*>(g.ent);
            const unsigned short nc = *(const unsigned short*)(ce + 0x280);
            const void* cw = *(const void* const*)(ce + 0x270);
            if (!cw || !nc || nc > 256) return 0u;
            unsigned int h = 2166136261u; const unsigned char* p = (const unsigned char*)cw;
            for (size_t i = 0, n = (size_t)nc * 64; i < n; ++i) { h ^= p[i]; h *= 16777619u; }
            return h;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return 0u; }
    }
    // Hash of the BODY's drawn (GPU) matrices. Ogre only rebuilds them when the body is animated and visible (culled bodies
    // keep stale ones), so "changed since last frame" = the body was redrawn in a new pose. 2026-10-31 logs: counting every
    // frame made off-screen characters look like huge trails (Stinks 1362 units) and still ones look "not rebuilt".
    static unsigned int BodyWorldHash(GarmentCopy& g)
    {
        if (!g.bodyEnt) return 0u;
        __try
        {
            const unsigned char* be = reinterpret_cast<const unsigned char*>(g.bodyEnt);
            const unsigned short nb = *(const unsigned short*)(be + 0x280);
            const void* bw = *(const void* const*)(be + 0x270);
            if (!bw || !nb || nb > 256) return 0u;
            unsigned int h = 2166136261u; const unsigned char* q = (const unsigned char*)bw;
            for (size_t i = 0, n = (size_t)nb * 64; i < n; ++i) { h ^= q[i]; h *= 16777619u; }
            return h;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return 0u; }
    }
    static float DrawGap(GarmentCopy& g)
    {
        if (g.matCopy != 1 || !g.bodyEnt || !g.ent) return -1.0f;
        __try { return DrawGapImpl(g); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1.0f; }
    }
    // v2 (2026-10-31): a frame counts only when the BODY was redrawn in a new pose since the last frame (bodyHash changed).
    // On those frames: the gap (copy drawn vs body drawn) and whether the copy's GPU matrices changed too ("followed").
    // Frames where the body was not redrawn (off-screen, or standing perfectly still) are counted apart and say nothing.
    // PASS for method 1: followed = moved, and gap avg < ~0.5 units. A trail/freeze seen in a clip while this passes =
    // the GPU draws from somewhere else (falsifier kept from v1).
    static void DrawCheckLog(GarmentCopy& g, const char* who, float gap, bool rebuilt, unsigned int bodyHash)
    {
        const bool bodyMoved = bodyHash != 0u && g.drawBodyHash != 0u && bodyHash != g.drawBodyHash;
        if (g.drawBodyHash != 0u)
        {
            if (bodyMoved)
            {
                ++g.drawBodyMoved;
                if (rebuilt) ++g.drawFollowed;
                if (gap >= 0.0f) { ++g.drawFrames; g.drawSum += gap; if (gap > g.drawMax) g.drawMax = gap; if (g.gapWorstDist > g.drawBoneMax) { g.drawBoneMax = g.gapWorstDist; g.drawMaxBone = g.gapWorstBone; } }
            }
            else ++g.drawBodyStill;
        }
        g.drawBodyHash = bodyHash;
        const unsigned long long now = GetTickCount64();
        if (g.drawNext == 0) { g.drawNext = now + 5000; return; }
        if (now < g.drawNext) return;
        char b[560];
        if (g.drawBodyMoved > 0)
            _snprintf_s(b, sizeof(b), _TRUNCATE, "garment copy '%s': draw check v2 (5 s, %s): body redrawn moving %d frames, copy followed %d (%s); gap on those frames max %.2f avg %.3f units (%s); body not redrawn %d frames; worst bone %s (%s; that bone max %.2f)",
                        who, g.mesh, g.drawBodyMoved, g.drawFollowed, g.drawFollowed == g.drawBodyMoved ? "all" : "MISSED SOME",
                        g.drawMax, g.drawFrames ? g.drawSum / g.drawFrames : 0.0f, (g.drawFrames && g.drawSum / g.drawFrames < 0.5f) ? "PASS" : "FAIL", g.drawBodyStill,
                        (g.drawMaxBone >= 0 && (size_t)g.drawMaxBone < g.gapNames.size() && !g.gapNames[g.drawMaxBone].empty()) ? g.gapNames[g.drawMaxBone].c_str() : "?",
                        g.gapBonesUsed > 0 ? "garment's own bones, gap weighted by its vertices" : "all bones, weapon Prop bones left out", g.drawBoneMax);
        else
            _snprintf_s(b, sizeof(b), _TRUNCATE, "garment copy '%s': draw check v2 (5 s, %s): body not redrawn in a new pose (off-screen or still) - nothing to judge (%d frames)",
                        who, g.mesh, g.drawBodyStill);
        RLog(b);
        g.drawNext = now + 5000; g.drawFrames = 0; g.drawRebuilt = 0; g.drawMax = 0.0f; g.drawSum = 0.0f; g.drawMaxBone = -1; g.drawBoneMax = 0.0f;
        g.drawBodyMoved = 0; g.drawFollowed = 0; g.drawBodyStill = 0;
    }

    // The body entity's bone matrices (Entity +0x278, Matrix4 x count at +0x280; world matrices +0x270 are built from
    // them in Entity::updateAnimation, OgreMain 0xC1620). A standing character's copy froze mid-stride although its
    // bones matched the body's bones (clip 2026-10-30 18:27): Kenshi seems to animate idle bodies without updating the
    // bones LEAF reads. Copying the body's own matrices into the copy makes the copy draw exactly what the body draws.
    static unsigned int HashBytes(const void* p, size_t n) { unsigned int h = 2166136261u; const unsigned char* b = (const unsigned char*)p; for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 16777619u; } return h; }
    static bool CopyBodyMatricesImpl(GarmentCopy& g)
    {
        const unsigned char* be = reinterpret_cast<const unsigned char*>(g.bodyEnt);
        unsigned char* ce = reinterpret_cast<unsigned char*>(g.ent);
        const unsigned short nb = *(const unsigned short*)(be + 0x280), nc = *(const unsigned short*)(ce + 0x280);
        const void* src = *(void* const*)(be + 0x278);
        void* dst = *(void* const*)(ce + 0x278);
        if (!src || !dst || nb != nc || nb == 0 || nb > 256) return false;
        memcpy(dst, src, (size_t)nb * 64);
        return true;
    }
    // SubEntity::getWorldTransforms (OgreMain 0x368740) gives the GPU the entity's WORLD matrices (+0x270), normally built
    // from the bone matrices (+0x278) in updateAnimation. Copy the body's world matrices too, after our own update.
    static bool CopyBodyWorldImpl(GarmentCopy& g)
    {
        const unsigned char* be = reinterpret_cast<const unsigned char*>(g.bodyEnt);
        unsigned char* ce = reinterpret_cast<unsigned char*>(g.ent);
        const unsigned short nb = *(const unsigned short*)(be + 0x280), nc = *(const unsigned short*)(ce + 0x280);
        const void* src = *(void* const*)(be + 0x270);
        void* dst = *(void* const*)(ce + 0x270);
        if (!src || !dst || nb != nc || nb == 0 || nb > 256) return false;
        memcpy(dst, src, (size_t)nb * 64);
        return true;
    }
    static void CopyBodyWorld(GarmentCopy& g)
    {
        if (g.matCopy != 1) return;
        __try { CopyBodyWorldImpl(g); }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    static void CopyBodyMatrices(GarmentCopy& g, const char* who)
    {
        if (g.matCopy < 0 || !g.bodyEnt || !g.ent || !g.sk || !g.bodySk) return;
        if (g.matCopy == 0)
        {
            const bool same = g.sk->getName() == g.bodySk->getName() && g.sk->getNumBones() == g.bodySk->getNumBones();
            g.matCopy = same ? 1 : -1;
            char b[300]; _snprintf_s(b, sizeof(b), _TRUNCATE, "garment copy '%s': body-matrix copy %s (copy skeleton '%s', body '%s')", who,
                                     same ? "ON" : "off: different skeletons", g.sk->getName().c_str(), g.bodySk->getName().c_str());
            RLog(b);
            if (!same) return;
        }
        bool ok = false;
        __try { ok = CopyBodyMatricesImpl(g); }
        __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
        if (!ok) { g.matCopy = -1; char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "garment copy '%s': body-matrix copy failed - off for this copy", who); RLog(b); }
    }
    // Every 5 s: did the body's GPU matrices change, and did its bones change? (Idle: matrices yes, bones no = the cause.)
    static void IdleCheck(GarmentCopy& g, const char* who)
    {
        const unsigned long long now = GetTickCount64();
        if (now < g.idleNext || !g.bodyEnt) return;
        g.idleNext = now + 5000;
        unsigned int mh = 0, bh = 0, wh = 0;
        __try
        {
            const unsigned char* be = reinterpret_cast<const unsigned char*>(g.bodyEnt);
            const unsigned short nb = *(const unsigned short*)(be + 0x280);
            const void* src = *(void* const*)(be + 0x278);
            const void* wsrc = *(void* const*)(be + 0x270);
            if (src && nb && nb <= 256) mh = HashBytes(src, (size_t)nb * 64);
            if (wsrc && nb && nb <= 256) wh = HashBytes(wsrc, (size_t)nb * 64);
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { mh = 0; }
        for (size_t i = 0; i < g.srcB.size(); ++i) { const Ogre::Quaternion q = g.srcB[i]->getOrientation(); bh ^= HashBytes(&q, sizeof(q)) + (unsigned int)i * 2654435761u; }
        if (g.idleMatHash || g.idleBoneHash)
        {
            char b[260]; _snprintf_s(b, sizeof(b), _TRUNCATE, "garment copy '%s': idle check (5 s): body world matrices %s, bone matrices %s, bones %s", who,
                                     wh != g.idleWorldHash ? "changed" : "SAME", mh != g.idleMatHash ? "changed" : "SAME", bh != g.idleBoneHash ? "changed" : "SAME");
            RLog(b);
        }
        g.idleMatHash = mh; g.idleBoneHash = bh; g.idleWorldHash = wh;
    }

    // AutoClothRoute=bones: the wind push for a rigged copy (the beads' formula x AutoRigWind, scene units / s^2), then the
    // copy's bone matrices from acbp::Pose (model -> scene = the node the copy hangs on). A failed pose keeps the matrices
    // cacheBoneMatrices gave (logged by acbp).
    static void PoseBoneCloth(GarmentCopy& g, const char* who, const float* packS = NULL)
    {
        Ogre::SceneNode* pn = g.ent->getParentSceneNode();
        if (!pn) return;
        const Ogre::Vector3 p = pn->_getDerivedPositionUpdated(), s = pn->_getDerivedScaleUpdated();
        const Ogre::Quaternion q = pn->_getDerivedOrientationUpdated();
        float dx, dz, gust;
        if (WindDirection(1.0f / 60.0f, dx, dz)) gust = 0.6f * leaf::WindGust(s_clock, g_settings.windGusts);
        else { const float ang = 0.6f + 0.35f * sinf(s_clock * 0.05f); dx = cosf(ang); dz = sinf(ang); gust = 0.6f + 0.4f * sinf(s_clock * 1.3f) * sinf(s_clock * 0.37f + 1.0f); }
        const float windSpeed = WindSpeedAt(s_world, p);
        const float w = windSpeed * g_settings.windScale * gust * UNITS_PER_METRE_MODEL * s.y * g_settings.autoRigWind;
        const float p3[3] = { p.x, p.y, p.z }, q4[4] = { q.w, q.x, q.y, q.z }, w3[3] = { dx * w, 0.0f, dz * w };
        acbp::Pose(g.acb, g.bodyEnt, g.ent, p3, q4, s.y, w3, who, g_settings.autoClothClass ? g.armCls : -1, g_settings.autoClothClass ? g.armMat : -1,
                   packS ? g.packRig.bone : -1, packS, g.isPack ? leaf::acb::KIND_PACK : (g.isHead ? leaf::acb::KIND_HEAD : (g.isStrips ? leaf::acb::KIND_STRIPS : leaf::acb::KIND_GARMENT)), g.isCloak);
    }

    // PackSway=1: after the copy's bone matrices hold the body's pose (+0x278, bind -> model), the pack's main bone matrix
    // M becomes M * S (src/PackSway.h). The spring is driven by the pivot's WORLD acceleration (finite differences on the
    // game clock, smoothed over ~50 ms), turned into the pack's bind space through the node and M. Paused = no step.
    // A pack whose tassels are rigged (PackStraps=1) reads M from the BODY's matrices (the same numbers the copy draws for body
    // bones) and hands S to the cloth step instead (PoseBoneCloth: the tassels then hang from the swinging bag); write = false.
    static bool PackSwayImpl(GarmentCopy& g, const char* who, bool write, float* Sout)
    {
        unsigned char* ce = reinterpret_cast<unsigned char*>(write ? (Ogre::Entity*)g.ent : g.bodyEnt);
        if (!ce) return false;
        const unsigned short nc = *(const unsigned short*)(ce + 0x280);
        float* mats = *(float* const*)(ce + 0x278);
        const leaf::pack::Rig& r = g.packRig;
        Ogre::SceneNode* pn = g.ent->getParentSceneNode();
        const char* why = !mats ? "the copy has no bone matrices" : (r.bone < 0 || r.bone >= (int)nc || nc > 256) ? "main bone outside the copy's bone matrices" : !pn ? "the copy hangs on no node" : NULL;
        if (why)
        {
            if (!g.packWhy) { g.packWhy = true; char b[300]; _snprintf_s(b, sizeof(b), _TRUNCATE, "pack sway '%s' %s: NOT swinging - %s (bone %d of %u, %s matrices)", who, g.mesh, why, r.bone, (unsigned)nc, write ? "copy" : "body"); RLog(b); }
            return false;
        }
        float* M = mats + r.bone * 16;   // Ogre Matrix4, row-major, translation in column 3
        const Ogre::Vector3 np = pn->_getDerivedPositionUpdated(), ns = pn->_getDerivedScaleUpdated();
        const Ogre::Quaternion nq = pn->_getDerivedOrientationUpdated();
        leaf::pack::Params p;
        p.hz = g_settings.packSwayHz; p.damp = g_settings.packSwayDamp; p.gain = g_settings.packSwayPct / 100.0f;
        p.maxDeg = g_settings.packSwayMaxDeg; p.maxBob = g_settings.packSwayBob;
        {   // the pivot's world motion -> the spring: PackSway.h StepWorld, the same code the LEAF Sandbox's game mode runs
            const float n3[3] = { np.x, np.y, np.z }, q4[4] = { nq.w, nq.x, nq.y, nq.z };
            leaf::pack::StepWorld(g.packS, g.packW, r, p, M, n3, q4, ns.y, s_clockD);
        }
        float S[12];
        leaf::pack::Matrix(g.packS, r, p, S);
        if (Sout) for (int i = 0; i < 12; ++i) Sout[i] = S[i];
        if (write)
        {
            float O[12];
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 4; ++j)
                    O[i * 4 + j] = M[i * 4] * S[j] + M[i * 4 + 1] * S[4 + j] + M[i * 4 + 2] * S[8 + j] + (j == 3 ? M[i * 4 + 3] : 0.0f);
            for (int i = 0; i < 12; ++i) M[i] = O[i];
        }
        const unsigned long long now = GetTickCount64();
        if (now >= g.packLogNext)
        {
            const bool first = g.packLogNext == 0;
            g.packLogNext = now + 5000;
            if (first) { char b[300]; _snprintf_s(b, sizeof(b), _TRUNCATE, "pack sway '%s' %s: first frame posed (bone %d of %u matrices, copy skeleton '%s'%s)", who, g.mesh, r.bone, (unsigned)nc, g.sk ? g.sk->getName().c_str() : "?", write ? "" : "; the sway goes into the tassels' cloth step"); RLog(b); }
            else
            {
                leaf::pack::Counters& n = g.packS.n;
                char b[400];
                _snprintf_s(b, sizeof(b), _TRUNCATE, "pack sway '%s' %s (5 s): %ld steps; tilt max %.1f deg, mean %.2f; caps: tilt %ld, into the back %ld, bob %ld; resets %ld, teleports %ld",
                            who, g.mesh, n.steps, n.angleMax, n.angleN ? n.angleSum / n.angleN : 0.0f, n.tiltCaps, n.intoCaps, n.bobCaps, n.resets, g.packW.teleports);
                RLog(b);
                g.packLastTilt = n.angleMax;
                n = leaf::pack::Counters();
            }
        }
        return true;
    }
    // write = true: the plain pack copy, M = M * S on the copy's matrices. write = false: a rigged pack, S only (into Sout).
    static bool PackSway(GarmentCopy& g, const char* who, bool write = true, float* Sout = NULL)
    {
        if (!g.isPack || !g_settings.packSway || g.packFaults > 3 || !g.ent) return false;
        __try { return PackSwayImpl(g, who, write, Sout); }
        __except (EXCEPTION_EXECUTE_HANDLER) { if (++g.packFaults > 3) { char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "pack sway '%s': FAULT x4 - sway off for this pack (it follows the body)", who); RErr(b); } }
        return false;
    }

    // ClothOverPacks / ClothOverWeapons (2026-11-17, the user: cloth rides over backpacks and weapons, on by default): this copy's
    // extra colliders for the bone route - the worn pack's bag (not for the pack's own tassels: they have it already) and a weapon in
    // the back / hip slot as a capsule along its measured box (the cape's rule, F85: no box read = no collider).
    static long s_extraFrames = 0, s_extraWeapons = 0, s_extraPacks = 0;
    static void ClothExtraColliders(ClothScan& c, GarmentCopy& g, const Ogre::Vector3& nodeP, float wpm, const char* who)
    {
        float bind[2 * 8]; int nb = 0; float scene[2 * 7]; int ns = 0;
        if (g_settings.clothOverPacks && !g.isPack)
            for (size_t i = 0; i < c.packCaps.size() && nb < 2; ++i)
            {
                const leaf::decide::PackCap& p = c.packCaps[i]; float* f = bind + 8 * nb;
                f[0] = (float)p.bone; f[1] = p.a[0]; f[2] = p.a[1]; f[3] = p.a[2]; f[4] = p.b[0]; f[5] = p.b[1]; f[6] = p.b[2]; f[7] = p.r; ++nb;
            }
        AppearanceBase* ap = c.ch ? c.ch->getAppearance() : NULL;
        if (g_settings.clothOverWeapons && ap)
        {
            Ogre::Vector3 abs(0, 0, 0);
            if (SafeAbsPos(c.ch, &abs))
            {
                const Ogre::Vector3 toScene = nodeP - abs;   // Kenshi's slot pose is absolute (F1): scene = absolute + (node - absolute)
                Ogre::Entity* bodyEnt = ap->getBody();
                ResolveBoundsCalls();
                for (int s = 0; s < 2; ++s)
                {
                    const std::string& slot = s == 0 ? s_slotBack : s_slotHip;
                    Ogre::Vector3 p(0, 0, 0); Ogre::Quaternion q = Ogre::Quaternion::IDENTITY;
                    if (SlotPose(ap, slot, &p, &q) <= 0) { c.wAe[s] = NULL; continue; }
                    void* ae = SlotRecord(ap, slot);
                    if (ae != c.wAe[s])
                    {
                        c.wAe[s] = ae; c.wEnt[s] = (ae && bodyEnt) ? FindWeaponEntity((const unsigned char*)ae, bodyEnt) : NULL;
                        c.wBox[s] = WeaponBounds(c.wEnt[s], c.wMin[s], c.wMax[s]);
                        if (c.wLogs[s] < 3)
                        {
                            ++c.wLogs[s];
                            char nb2[220]; _snprintf_s(nb2, sizeof(nb2), _TRUNCATE, "cloth over weapons '%s': %s slot - %s", who, slot.c_str(),
                                                       !ae ? "empty" : (c.wBox[s] ? "weapon box read: a collider" : "box not read: no collider (F85)"));
                            RLog(nb2);
                        }
                    }
                    if (!c.wBox[s]) continue;
                    const leaf::capemath::BoxCapsule bc = leaf::capemath::CapsuleFromBox(c.wMin[s], c.wMax[s]);
                    const Ogre::Vector3 lc(bc.centre[0], bc.centre[1], bc.centre[2]);
                    Ogre::Vector3 la(0, 0, 0); la[bc.axis] = 1.0f;
                    const Ogre::Vector3 axis = q * la, centre = p + toScene + q * (lc * wpm);
                    const float half = bc.half * wpm;
                    if (!((centre - nodeP).length() / wpm < 30.0f)) continue;   // must be on this character
                    const Ogre::Vector3 a = centre - axis * half, e = centre + axis * half;
                    float* f = scene + 7 * ns; f[0] = a.x; f[1] = a.y; f[2] = a.z; f[3] = e.x; f[4] = e.y; f[5] = e.z; f[6] = bc.radius * wpm; ++ns;
                }
            }
        }
        acbp::SetExtra(g.acb, bind, nb, scene, ns);
        ++s_extraFrames; if (nb) ++s_extraPacks; if (ns) ++s_extraWeapons;
    }

    static void UpdateCopy(ClothScan& c, Ogre::SceneNode* cn, GarmentCopy& g, const char* who)
    {
        const Ogre::Vector3 cP = cn->_getDerivedPositionUpdated();
        const Ogre::Quaternion cQ = cn->_getDerivedOrientationUpdated();
        const Ogre::Vector3 cS = cn->_getDerivedScaleUpdated();
        const Ogre::Vector3 spP = c.space->_getDerivedPositionUpdated();
        const Ogre::Quaternion spQi = c.space->_getDerivedOrientationUpdated().Inverse();
        const Ogre::Vector3 spS = c.space->_getDerivedScaleUpdated();
        // "beside" test view: the copy stands 4 units to the character's right and the original stays
        // Like Kenshi's worn items: hang the copy directly on the body's own node (beside view off). It then follows
        // the body through any reparenting (buildings, beds, origin shifts) with no maths; a copy under a remembered
        // "space" node was left behind or frozen (floating coats, 2026-10-27 22:56-23:10).
        if (!g.shared && !g_settings.clothCopyBeside && g.ent)
        {
            // On an identity CHILD of that node, like the cape (F125): Kenshi's portrait renderer copies every object attached directly
            // to the body's node onto the body's skeleton. This copy has its own skeleton and cloth bones, so the portrait came out
            // dark or stretched after a gear change (player report 2026-12-24). From a child node the portrait shows Kenshi's own item.
            Ogre::SceneNode* const at = g.ent->getParentSceneNode();
            if (g_settings.capeChildNode && c.sm && cn->getCreator() == c.sm)
            {
                if (!at || at != g.node || at->getParentSceneNode() != cn)
                {
                    if (at) at->detachObject(g.ent);
                    if (at && at == g.node) c.sm->destroySceneNode(g.node);   // empty now; not the copy's parent any more = gone already
                    g.node = cn->createChildSceneNode();
                    g.node->attachObject(g.ent);
                    ++s_copyChildNodes;
                    if (s_copyChildNodes == 1) RLog("garment copies hang on a child of the character node (portrait-safe)");
                }
                g.node->_getDerivedPositionUpdated();   // this frame's pose reads it below: never last frame's place
            }
            else if (at != cn)
            {
                if (at) at->detachObject(g.ent);
                cn->attachObject(g.ent);
                if (at && at == g.node) { c.sm->destroySceneNode(g.node); g.node = NULL; }
            }
            g.host = cn;
        }
        else if (!g.shared && g.host && g.ent)
        {
            // back to the beside view: move the copy to a node of its own under the space again
            Ogre::SceneNode* const at = g.ent->getParentSceneNode();
            if (at) at->detachObject(g.ent);
            if (at && at == g.node) c.sm->destroySceneNode(g.node);
            g.node = c.space->createChildSceneNode();
            g.node->attachObject(g.ent);
            g.host = NULL;
        }
        if (!g.host)
        {
            const Ogre::Vector3 beside = g_settings.clothCopyBeside ? cQ * (Ogre::Vector3::UNIT_X * (4.0f * cS.x)) : Ogre::Vector3::ZERO;
            g.node->setPosition((spQi * (cP + beside - spP)) / spS);
            g.node->setOrientation(spQi * cQ);
            g.node->setScale(cS / spS);
        }
        if (false)   // old "local values" method, disproved (F44)
        {
            // the copy runs the same OldBone code as the body, so equal locals + equal flags = equal pose
            for (size_t i = 0; i < g.dst.size(); ++i)
            {
                g.dst[i]->setPosition(g.srcB[i]->getPosition());
                g.dst[i]->setOrientation(g.srcB[i]->getOrientation());
                g.dst[i]->setScale(g.srcB[i]->getScale());
            }
            g.sk->_notifyManualBonesDirty();
            if (ResolveCacheBones()) s_cacheBones(g.ent);   // with the skip flag set: bones -> matrices, no animation states
            InvalidateParentXform(g.ent);                     // force the GPU (world) matrices to refresh even when standing still
            g.ent->_updateAnimation();
        }
        else if (!g.shared && g_settings.clothCopyMethod == 1)
        {
            // Kenshi's OldBone::updateFromParentImpl (OgreMain RVA 0x1E20E0, F47) uses two extra per-bone vectors
            // (the character's body proportions): derivedScale = A * scale, derivedPos = parentPos +
            // parentOri * (parentScale.y * (B * position)). Copy A and B and the locals, and the copy's bones run
            // the same code on the same numbers: an exact pose, whatever Kenshi's sliders did to the body.
            for (size_t i = 0; i < g.dst.size(); ++i)
            {
                CopyBoneProportions(g.srcB[i], g.dst[i]);
                g.dst[i]->setPosition(g.srcB[i]->getPosition());
                g.dst[i]->setOrientation(g.srcB[i]->getOrientation());
                g.dst[i]->setScale(g.srcB[i]->getScale());
            }
            g.sk->_notifyManualBonesDirty();
            if (ResolveCacheBones()) s_cacheBones(g.ent);   // with the skip flag set: bones -> matrices, no animation states
            if (g.acb)
            {   // bone route: body matrices + the driven cloth bones. A rigged pack (its tassels): the sway first, into the cloth step
                ClothExtraColliders(c, g, cP, cS.y, who);   // ClothOverPacks / ClothOverWeapons (2026-11-17)
                float S[12]; const bool sw = g.isPack && PackSway(g, who, false, S);
                PoseBoneCloth(g, who, sw ? S : NULL);
            }
            else
            {
                CopyBodyMatrices(g, who);                     // then draw exactly what the body draws (idle freeze, 2026-10-30)
                PackSway(g, who);                             // PackSway=1: the pack's main bone tilts (no-op for other copies)
            }
            const float gap = DrawGap(g);                     // last frame: copy drawn vs body drawn (before we rebuild)
            const unsigned int before = CopyWorldHash(g);
            InvalidateParentXform(g.ent);                     // force the GPU (world) matrices to refresh even when standing still (F58)
            g.ent->_updateAnimation();
            DrawCheckLog(g, who, gap, CopyWorldHash(g) != before, BodyWorldHash(g));
            // (no CopyBodyWorld: the body's world matrices carry its world position from Kenshi's last update, which
            // lags; Lord Yi's cape trailed a body-length behind him at a run, clip 2026-10-30 19:41. The bone matrices
            // (+0x278, pose only) change exactly when the world ones do - idle check - so they are enough.)
            IdleCheck(g, who);
            if (!g.wobble.empty()) SafeWriteWobble(g, who);
        }
        else if (!g.shared)
        {
            for (size_t i = 0; i < g.dst.size(); ++i)
            {
                const BoneXf me = SkinMatchTarget(g.srcB[i], g.dst[i]);
                if (!g.srcP[i] || !g.dstP[i]) { g.dst[i]->setPosition(me.p); g.dst[i]->setOrientation(me.q); g.dst[i]->setScale(me.s); continue; }
                const BoneXf pa = SkinMatchTarget(g.srcP[i], g.dstP[i]);   // where the copy's parent will be
                const Ogre::Quaternion pQi = pa.q.Inverse();
                // Ogre: derived pos = parent pos + parent ori * (parent scale * pos), always;
                // derived ori/scale take the parent's only when inherited
                // Kenshi's bones don't scale a child's position by a parent scale they don't pass on
                // (pose check 2026-10-26: copy local 2.51 vs body 2.16 at HeadNub = 1/0.86 = 1/parent scale).
                // Method 1: no division when the child doesn't inherit scale; method 2: the old maths.
                const bool divide = g_settings.clothCopyMethod == 2 || g.dst[i]->getInheritScale();
                g.dst[i]->setPosition(divide ? (pQi * (me.p - pa.p)) / pa.s : pQi * (me.p - pa.p));
                g.dst[i]->setOrientation(g.dst[i]->getInheritOrientation() ? pQi * me.q : me.q);
                g.dst[i]->setScale(g.dst[i]->getInheritScale() ? me.s / pa.s : me.s);
            }
            g.sk->_notifyManualBonesDirty();
            if (ResolveCacheBones()) s_cacheBones(g.ent);   // with the skip flag set: bones -> matrices, no animation states
            InvalidateParentXform(g.ent);                     // force the GPU (world) matrices to refresh even when standing still
            g.ent->_updateAnimation();
        }
        if (!g.shown) { s_setVisible(g.ent, true); g.shown = true; g.guardNext = GetTickCount64() + 2000; }
        else if (GetTickCount64() >= g.guardNext)
        {   // copy guard, every 5 s per copy: hidden by someone else (logged, not re-shown: a player's own hide in another mod stays),
            // or drawing nothing (no visibility flags, or no sub-entity with a real material)
            g.guardNext = GetTickCount64() + 5000;
            if (!s_getVisible(g.ent))
            {
                ++s_guardHidden;
                if (!g.guardHidLogged) { g.guardHidLogged = true; char gb[260]; _snprintf_s(gb, sizeof(gb), _TRUNCATE, "copy guard '%s': copy of %s was hidden by someone else (LEAF hides only the original)", who, g.mesh); RLog(gb); }
            }
            bool anySub = false; const unsigned int ns = g.ent->getNumSubEntities();
            for (unsigned int i = 0; i < ns && !anySub; ++i) { const std::string& mn = g.ent->getSubEntity(i)->getMaterialName(); if (!mn.empty() && mn != "BaseWhite") anySub = true; }
            if (g.ent->getVisibilityFlags() == 0 || !anySub)
            {
                ++s_guardEmpty;
                if (!g.guardEmptyLogged) { g.guardEmptyLogged = true; char gb[260]; _snprintf_s(gb, sizeof(gb), _TRUNCATE, "copy guard '%s': copy of %s draws nothing (visibility flags 0x%X, %u sub-entities, none with a real material: %s)", who, g.mesh, g.ent->getVisibilityFlags(), ns, anySub ? "no" : "yes"); RLog(gb); }
            }
        }
        const bool hideOriginal = !g_settings.clothCopyBeside;
        if (s_getVisible(g.src) == hideOriginal) s_setVisible(g.src, !hideOriginal);
        const unsigned long long now = GetTickCount64();
        if (g.lastLocals != g_settings.clothCopyMethod) { g.lastLocals = g_settings.clothCopyMethod; g.checks = 0; g.nextCheck = now + 1000; }
        if (!g.shared && g.checks < 6 && now >= g.nextCheck)
        {
            ++g.checks;
            g.nextCheck = now + 5000;
            LogPoseCheck(g, who);
        }
    }
    static int SafeUpdateCopy(ClothScan& c, Ogre::SceneNode* cn, GarmentCopy& g, const char* who)
    {
        __try { UpdateCopy(c, cn, g, who); return 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    static bool Contains(const std::vector<Ogre::Entity*>& v, Ogre::Entity* e)
    {
        for (size_t i = 0; i < v.size(); ++i) if (v[i] == e) return true;
        return false;
    }

    // Every frame: keep one copy per wanted garment, drop copies of items no longer worn, pose them.
    static int SafeIsDownOrRagdoll(Character* ch)
    {
        // also in a bed or prison: the sleeping pose isn't reproduced by the copy (copies stood upright and puffed
        // out over sleepers, 2026-10-27 22:49). Character::inSomething (+0x2F8, KenshiLib header).
        __try { return (ch->isRagdoll() || ch->isDown() || ch->inSomething != IN_NOTHING) ? 1 : 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    // Runaway guard: more than 40 copies created within 10 s means something keeps rebuilding them (the 2026-10-30
    // rebuild loop with mesh clones forced a hard shutdown). Stop creating copies for the rest of the session.
    // A settings change the user made (window button, hotkey, ini reload) rebuilds every copy on purpose, so it starts
    // a fresh 40-copy window (2026-10-31: six method switches in 3 s tripped the guard, ~7 copies per switch). A hard
    // backstop of 300 copies in 10 s still counts across setting changes, in case settings themselves churn.
    // 2026-11-01 (logs of 3 sessions): a save load or a long camera jump into a busy area legitimately creates many copies
    // at once (every coat and cape there), and the 40-copy window tripped, leaving copies OFF for the rest of the session
    // (1.5 h on 2026-11-01). So: a load / camera jump also starts a fresh window, and the real runaway signature, the SAME
    // wearer getting copies again and again, has its own limit: more than 8 copies for one wearer in 10 s.
    static unsigned long long s_copyWindowStart = 0, s_copyHardStart = 0;
    static int s_copyWindowCount = 0, s_copyHardCount = 0;
    static unsigned int s_copyWindowGen = 0;
    static bool s_copyHalted = false;
    // PARA 2026-12-10 (backpacks "registered at first, then stopped being updated"; settings window open most of the session,
    // pauses, camera focus, speed-ups): a trip of these guards used to switch EVERY copy off until Kenshi restarted. Now a trip
    // pauses new copies for 60 s and logs it; only the 3rd trip in a session is final.
    static unsigned long long s_copyPauseUntil = 0; static int s_copyTrips = 0;
    static void TripCopyGuard(const char* why)
    {
        ++s_copyTrips;
        if (s_copyTrips >= 3) s_copyHalted = true; else s_copyPauseUntil = GetTickCount64() + 60000ULL;
        char b[360]; _snprintf_s(b, sizeof(b), _TRUNCATE, "%s - %s (trip %d of 3)", why, s_copyHalted ? "copies are OFF until Kenshi restarts" : "no new copies for 60 s", s_copyTrips);
        RErr(b);
    }
    static bool s_copyBurstReset = false;          // set by a save load / camera jump: the next copy starts a fresh window
    static const char* s_copyBurstWhy = "";
    struct WearerCount { char who[64]; int n; unsigned long long start; };
    static WearerCount s_wearers[32];              // per-wearer counts (fixed size: no allocation per copy)
    static int s_wearerNext = 0;
    static void CopyBurstReset(const char* why) { s_copyBurstReset = true; s_copyBurstWhy = why; }
    static bool CopyBudgetOk(const char* who)
    {
        if (s_copyHalted) return false;
        const unsigned long long now = GetTickCount64();
        if (s_copyPauseUntil)
        {
            if (now < s_copyPauseUntil) return false;
            s_copyPauseUntil = 0; s_copyBurstReset = true; s_copyBurstWhy = "runaway pause over";
            RLog("garment copy: runaway pause over - copies are made again");
        }
        if (s_copyBurstReset)
        {
            if (s_copyWindowCount > 0)
            {
                char b[160]; _snprintf_s(b, sizeof(b), _TRUNCATE, "garment copy: %s - runaway window restarted after %d copies", s_copyBurstWhy, s_copyWindowCount);
                RLog(b);
            }
            s_copyBurstReset = false; s_copyWindowStart = now; s_copyWindowCount = 0;
            memset(s_wearers, 0, sizeof(s_wearers));
        }
        static unsigned int s_wearerGen = 0;
        if (s_wearerGen != g_settings.generation) { s_wearerGen = g_settings.generation; memset(s_wearers, 0, sizeof(s_wearers)); }   // a settings change rebuilds everyone on purpose
        if (who && who[0])
        {   // the same wearer again and again = a rebuild loop
            WearerCount* w = NULL;
            for (int i = 0; i < 32; ++i) if (strncmp(s_wearers[i].who, who, 63) == 0 && s_wearers[i].who[0]) { w = &s_wearers[i]; break; }
            if (!w) { w = &s_wearers[s_wearerNext]; s_wearerNext = (s_wearerNext + 1) % 32; strncpy_s(w->who, who, _TRUNCATE); w->n = 0; w->start = now; }
            if (now - w->start > 10000) { w->start = now; w->n = 0; }
            if (++w->n > 8)
            {
                char b[220]; _snprintf_s(b, sizeof(b), _TRUNCATE, "garment copy: more than 8 copies for '%s' in 10 s - something keeps rebuilding them (runaway guard, per wearer)", who);
                memset(s_wearers, 0, sizeof(s_wearers));
                TripCopyGuard(b);
                return false;
            }
        }
        if (now - s_copyHardStart > 10000) { s_copyHardStart = now; s_copyHardCount = 0; }
        if (now - s_copyWindowStart > 10000) { s_copyWindowStart = now; s_copyWindowCount = 0; }
        if (s_copyWindowGen != g_settings.generation)
        {
            if (s_copyWindowCount > 0)
            {
                char b[160];
                _snprintf_s(b, sizeof(b), _TRUNCATE, "garment copy: settings changed (generation %u) - runaway window restarted after %d copies",
                            g_settings.generation, s_copyWindowCount);
                RLog(b);
            }
            s_copyWindowGen = g_settings.generation; s_copyWindowStart = now; s_copyWindowCount = 0;
        }
        ++s_copyHardCount;
        if (++s_copyWindowCount > 120 || s_copyHardCount > 300)
        {
            TripCopyGuard(s_copyHardCount > 300
                 ? "garment copy: more than 300 copies created in 10 s across setting changes (runaway guard, backstop)"
                 : "garment copy: more than 120 copies created in 10 s without a settings change or load - something keeps rebuilding them (runaway guard)");
            s_copyHardCount = 0; s_copyWindowCount = 0;
            return false;
        }
        return true;
    }

    // Every raw offset LEAF uses on Ogre objects (Entity +0x270..+0x30C, HardwareBuffer, VertexData; F49-F53) was read
    // from ONE OgreMain build. Another build (a Kenshi patch, GOG) could move them and LEAF would corrupt memory
    // silently. Compare the loaded OgreMain's PE link time stamp and image size with that build; copies stay off
    // on a mismatch (assumption review 2026-10-30).
    static const unsigned int OGRE_TIMESTAMP = 0x5CA5F929u, OGRE_IMAGESIZE = 0x9C9000u;
    static int s_ogreOk = -1;   // -1 unchecked, 0 mismatch, 1 ok
    static bool ReadPeStamp(HMODULE m, unsigned int& ts, unsigned int& size)
    {
        __try
        {
            const unsigned char* base = (const unsigned char*)m;
            const unsigned int pe = *(const unsigned int*)(base + 0x3C);
            if (base[pe] != 'P' || base[pe + 1] != 'E') return false;
            ts = *(const unsigned int*)(base + pe + 8);
            size = *(const unsigned int*)(base + pe + 24 + 56);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    // ---- F56 fix: Ogre's Animation::buildKeyFrameTimeList (OgreMain 0x17680) empties and refills the animation's shared
    // key-frame time vector (+0x108) and only then clears the "dirty" byte (+0x128); _getTimeIndex (0x175C0) calls it whenever
    // the byte is set. Two animation worker threads applying the same animation for the first time both rebuild it at once
    // -> concurrent vector reallocation -> heap corruption -> the CRT abort / access violation in all four F56 dumps
    // (_collectKeyFrameTimes -> allocator). Fix: one lock around the rebuild, and re-check the byte inside it: the second
    // thread waits, finds the list built, and skips. Readers stay safe because the byte clears only after the list is full.
    // Counters (logged with LEAF's counters line): "skipped" = a rebuild that would have raced = a crash dodged.
    typedef void (*BuildKFFn)(void* anim);
    static BuildKFFn s_buildKFOrig = NULL;
    static CRITICAL_SECTION s_kfLock;
    static volatile LONG s_kfBuilds = 0, s_kfSkipped = 0, s_kfContended = 0;
    static bool s_kfHooked = false;
    static void BuildKFHook(void* anim)
    {
        LEAF_STAGE("Ogre animation-cache fix (animation worker thread, F56)");
        if (!TryEnterCriticalSection(&s_kfLock)) { InterlockedIncrement(&s_kfContended); EnterCriticalSection(&s_kfLock); }
        if (*(volatile unsigned char*)((unsigned char*)anim + 0x128)) { s_buildKFOrig(anim); InterlockedIncrement(&s_kfBuilds); }
        else InterlockedIncrement(&s_kfSkipped);
        LeaveCriticalSection(&s_kfLock);
    }
    static bool OgreBuildOk()
    {
        if (s_ogreOk >= 0) return s_ogreOk == 1;
        unsigned int ts = 0, size = 0;
        const HMODULE og = GetModuleHandleA("OgreMain_x64.dll");
        const bool read = og && ReadPeStamp(og, ts, size);
        s_ogreOk = (read && ts == OGRE_TIMESTAMP && size == OGRE_IMAGESIZE && !g_settings.devFakeMismatch) ? 1 : 0;
        if (g_settings.devFakeMismatch) RErr("DevFakeBuildMismatch=1: treating OgreMain and the D3D11 render system as UNKNOWN builds (build-guard test)");
        char b[300];
        _snprintf_s(b, sizeof(b), _TRUNCATE, "OgreMain build check: time stamp 0x%08X, image size 0x%X - %s", ts, size,
                    s_ogreOk ? "matches the build LEAF's offsets come from" :
                               "DIFFERENT from the build LEAF's offsets come from: garment copies are OFF (they would read wrong memory)");
        if (s_ogreOk) RLog(b); else RErr(b);
        return s_ogreOk == 1;
    }

    // The D3D11 render system: only the wobble test (route A) depends on its internals (buffer manager vtable slot,
    // lock paths, F51). Unknown build = wobble off. The game exe: LEAF's offsets into Kenshi objects come from
    // KenshiLib's 1.0.65 headers, and RE_Kenshi only runs on the 1.0.65 exes it supports, so the exe is recorded, not
    // blocked (blocking would switch off GOG players). Review row T1.
    static const unsigned int D3D11_TIMESTAMP = 0x5CA5F9E9u, D3D11_IMAGESIZE = 0xBF000u;
    static const unsigned int EXE_TIMESTAMP_STEAM_REK = 0x65D604D7u, EXE_IMAGESIZE_STEAM_REK = 0x232C000u;   // RE_Kenshi\Kenshi_x64.exe (Steam, 1.0.65-compatible)
    static int s_d3dOk = -1;
    static bool D3D11BuildOk()
    {
        if (s_d3dOk >= 0) return s_d3dOk == 1;
        unsigned int ts = 0, size = 0;
        const HMODULE m = GetModuleHandleA("RenderSystem_Direct3D11_x64.dll");
        const bool read = m && ReadPeStamp(m, ts, size);
        s_d3dOk = (read && ts == D3D11_TIMESTAMP && size == D3D11_IMAGESIZE && !g_settings.devFakeMismatch) ? 1 : 0;
        char b[300];
        _snprintf_s(b, sizeof(b), _TRUNCATE, "D3D11 render system build check: time stamp 0x%08X, image size 0x%X - %s", ts, size,
                    s_d3dOk ? "known build" : (m ? "UNKNOWN build: the wobble test (route A) is OFF" : "not loaded (another renderer): the wobble test (route A) is OFF"));
        if (s_d3dOk) RLog(b); else RErr(b);
        return s_d3dOk == 1;
    }
    static void LogExeBuild()
    {
        unsigned int ts = 0, size = 0;
        ReadPeStamp(GetModuleHandleA(NULL), ts, size);
        const bool known = ts == EXE_TIMESTAMP_STEAM_REK && size == EXE_IMAGESIZE_STEAM_REK;
        char b[300];
        _snprintf_s(b, sizeof(b), _TRUNCATE, "game exe build: time stamp 0x%08X, image size 0x%X - %s", ts, size,
                    known ? "Steam 1.0.65 via RE_Kenshi (the build LEAF is tested on)" :
                            "not the build LEAF is tested on (GOG or another version): LEAF's Kenshi offsets come from KenshiLib's 1.0.65 headers; please report problems with this line");
        if (known) RLog(b); else RErr(b);
    }

    static void CopyFrame(ClothScan& c, AppearanceBase* ap)
    {
        if (!::g_deactHooked) return;   // without the deactivate hook, copies could strand weapons (F46)
        if (!OgreBuildOk()) return;     // raw offsets only valid for one OgreMain build
        Ogre::SceneNode* cn = ap->getSceneNode();
        if (!cn || !ResolveVisibility()) return;
        // Knocked out, ragdolled, carried or dead: Kenshi re-attaches the weapon and gear when the character
        // gets up, and a copy sharing the body's skeleton then strands the sword at ankle height (clip 20:22,
        // after a KO in sparring). Remove the copies and wait until the character has been up for 3 s.
        {
            const unsigned long long nowD = GetTickCount64();
            const int down = SafeIsDownOrRagdoll(c.ch);
            if (down != 0)
            {
                if (!c.copies.empty())
                {
                    char who2[128];
                    if (!ReadKenshiStringMember(c.ch, OFF_RootObjectBase_displayName, who2, sizeof(who2))) strcpy_s(who2, "?");
                    char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "garment copy '%s': down, ragdolled or in a bed - copies removed, originals shown", who2);
                    RLog(b);
                    DestroyAllCopies(c, true);
                }
                c.upSince = nowD + 3000;
                return;
            }
            if (nowD < c.upSince) return;
        }
        char who[128];
        if (!ReadKenshiStringMember(c.ch, OFF_RootObjectBase_displayName, who, sizeof(who))) strcpy_s(who, "?");
        for (size_t i = c.copies.size(); i-- > 0; )
        {
            const bool worn = EntityStillWorn(ap, c.copies[i].src);
            // Kenshi can give the body a new skeleton instance without a deactivate (waking up, 2026-10-27): a copy
            // still reading the old skeleton's bones stops following the body. Rebuild it.
            const bool sameSkel = LiveBodySkel(ap) == c.copies[i].bodySk && ap->getBody() == c.copies[i].bodyEnt;
            if (!sameSkel && worn) { char sb[200]; _snprintf_s(sb, sizeof(sb), _TRUNCATE, "garment copy '%s': body skeleton or body entity changed - copy rebuilt", who); RLog(sb); }
            if (!worn) { char sb[200]; _snprintf_s(sb, sizeof(sb), _TRUNCATE, "garment copy '%s': worn item no longer attached - copy removed", who); RLog(sb); }
            // a copy hangs on the body's node exactly when the beside view is off (shared copies since F45, own-skeleton
            // copies since 26f7100). The old test still expected no host for own-skeleton copies, so every copy was
            // destroyed and rebuilt EVERY FRAME (found 2026-10-30: 5243 rebuilds in a minute; with the wobble test's
            // mesh clones Kenshi ran out of memory)
            const bool hostOk = (c.copies[i].host != NULL) == !g_settings.clothCopyBeside || (!c.copies[i].shared && c.copies[i].host == NULL);
            const bool routeOk = acbp::Current(c.copies[i].acb != NULL, c.copies[i].mesh, c.copies[i].bodySk);   // bone route: rebuilt once when its rig is ready
            if (worn && sameSkel && Contains(c.copyWanted, c.copies[i].src) && c.copies[i].shared == (g_settings.clothCopyMethod == 0) && hostOk && routeOk) continue;
            if (!routeOk) { char sb[200]; _snprintf_s(sb, sizeof(sb), _TRUNCATE, "garment copy '%s': %s - auto-cloth route changed (rig ready / route switched): copy rebuilt", who, c.copies[i].mesh); RLog(sb); }
            SafeDestroyCopy(c, c.copies[i], worn);   // a taken-off item may already be freed: don't touch it
            c.copies.erase(c.copies.begin() + i);
        }
        for (size_t w = 0; w < c.copyWanted.size(); ++w)
        {
            Ogre::Entity* src = c.copyWanted[w];
            bool have = false;
            for (size_t i = 0; i < c.copies.size(); ++i) if (c.copies[i].src == src) { have = true; break; }
            if (have || Contains(c.copyFailed, src) || !EntityStillWorn(ap, src)) continue;
            const leaf::pack::Rig* packRig = c.PackFor(src);   // PackSway: never auto-rigged, swung as one piece
            const bool headRig = !packRig && c.IsHead(src);   // HeadTails: only ever through its tail rig
            const bool stripsRig = !packRig && !headRig && c.IsStrips(src);   // class-kept armour: only ever through its strips-only rig
            const bool cloakRig = !packRig && !headRig && !stripsRig && c.IsCloak(src);   // leaf.json "cloak": true -> forceSheet cloak
            const std::pair<int, bool> rigOpt = c.RigOpts(src);   // leaf.json "pin" / "wrap" (auto-rig v2)
            const int gate = packRig ? 0 : acbp::Gate(src, ap->getBody(), LiveBodySkel(ap), who, headRig ? leaf::acb::KIND_HEAD : (stripsRig ? leaf::acb::KIND_STRIPS : leaf::acb::KIND_GARMENT), cloakRig,
                                                     rigOpt.first, rigOpt.second);
            if (!packRig && gate == 2) continue;   // its rig is being made: the original stays until then
            if (stripsRig && gate == 0 && acbp::WillRetry(src, LiveBodySkel(ap))) continue;   // a transient refusal: asked again in 30 s, not failed for the session (PARA 2026-12-10)
            if (stripsRig && gate != 1)
            {   // no strip to swing (or no rig budget): the armour keeps Kenshi's own mesh, never a plain copy
                c.copyFailed.push_back(src);
                char sb[260]; _snprintf_s(sb, sizeof(sb), _TRUNCATE, "garment copy '%s': armour kept still - its strips-only rig has no strip (or no rig budget): Kenshi's own mesh stays", who);
                RLog(sb); continue;
            }
            if (packRig && g_settings.packStraps && acbp::Gate(src, ap->getBody(), LiveBodySkel(ap), who, true) == 2) continue;   // a pack's tassel rig: the same wait
            if (!CopyBudgetOk(who)) break;   // keep posing the copies that exist
            GarmentCopy g;
            { std::map<const Ogre::Entity*, std::pair<int, int> >::const_iterator ai = c.armour.find(src); if (ai != c.armour.end()) { g.armCls = ai->second.first; g.armMat = ai->second.second; } }
            g.isPack = packRig != NULL;
            g.isHead = headRig;
            g.isStrips = stripsRig;
            g.isCloak = cloakRig;
            if (packRig) g.packRig = *packRig;
            const int r = SafeCreateCopy(c, ap, src, g, who);
            if (r == 1) c.copies.push_back(g);
            else
            {
                c.copyFailed.push_back(src);
                if (r < 0) { char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "garment copy '%s': fault while copying - original kept", who); RErr(b); }
            }
        }
        for (size_t i = c.copies.size(); i-- > 0; )
        {
            // place the copy where the BODY entity really hangs: sleeping, lying down and ragdolls can move the body
            // off the character node (a cloak copy stood upright beside its wearer lying on the deck, 2026-10-27)
            Ogre::Entity* bodyE = ap->getBody();
            Ogre::SceneNode* bn = bodyE ? bodyE->getParentSceneNode() : NULL;
            if (!bn) bn = cn;
            if (bn != cn && !c.nodeNoted) { c.nodeNoted = true; char nb[200]; _snprintf_s(nb, sizeof(nb), _TRUNCATE, "garment copy '%s': body entity hangs on another node than the character node - following the body", who); RLog(nb); }
            if (SafeUpdateCopy(c, bn, c.copies[i], who) == 0) continue;
            char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "garment copy '%s': fault while posing - copy removed, original shown", who); RErr(b);
            c.copyFailed.push_back(c.copies[i].src);
            SafeDestroyCopy(c, c.copies[i], true);
            c.copies.erase(c.copies.begin() + i);
        }
    }
    static int SafeCopyFrame(ClothScan& c, AppearanceBase* ap)
    {
        __try { CopyFrame(c, ap); return 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    // Once a second: a copy whose node has drifted from its body (not posed any more) is logged and removed, and
    // any LEAF copy entity no longer owned by a scan entry is hidden ("frozen floating coat", 2026-10-27 22:56/23:00).
    static void CopyWatchdogImpl()
    {
        std::set<const Ogre::MovableObject*> owned;
        for (size_t i = 0; i < s_cloth.size(); ++i)
        {
            ClothScan& c = *s_cloth[i];
            AppearanceBase* ap = c.ch->getAppearance();
            for (size_t k = 0; k < c.copies.size(); ++k)
            {
                GarmentCopy& g = c.copies[k];
                owned.insert(g.ent);
                if (!ap || !g.ent || g.host) continue;
                Ogre::Entity* body = ap->getBody();
                Ogre::SceneNode* bn = body ? body->getParentSceneNode() : NULL;
                if (!bn || !g.node) continue;
                const float d = (g.node->_getDerivedPositionUpdated() - bn->_getDerivedPositionUpdated()).length();
                const bool beside = g_settings.clothCopyBeside;
                if (!beside && d > 2.0f)
                {
                    char who[128]; if (!ReadKenshiStringMember(c.ch, OFF_RootObjectBase_displayName, who, sizeof(who))) strcpy_s(who, "?");
                    char b[300]; _snprintf_s(b, sizeof(b), _TRUNCATE,
                        "garment copy WATCHDOG '%s': %s copy is %.1f units from its body (not followed) - removed; body node %p, char node %p, space %p",
                        who, g.ent->getMesh()->getName().c_str(), d, (void*)bn, (void*)ap->getSceneNode(), (void*)c.space);
                    RLog(b);
                    g.bodySk = NULL;   // forces a rebuild next frame
                }
            }
        }
        int orphans = 0;
        for (std::set<const Ogre::MovableObject*>::iterator it = s_leafCopies.begin(); it != s_leafCopies.end(); ++it)
            if (owned.find(*it) == owned.end()) { if (ResolveVisibility()) s_setVisible(const_cast<Ogre::MovableObject*>(*it), false); ++orphans; }
        if (orphans) { char b[160]; _snprintf_s(b, sizeof(b), _TRUNCATE, "garment copy WATCHDOG: %d orphaned copy entit(ies) hidden", orphans); RLog(b); }
    }
    static void CopyWatchdog()
    {
        __try { CopyWatchdogImpl(); }
        __except (EXCEPTION_EXECUTE_HANDLER) { RErr("garment copy WATCHDOG: fault (ignored)"); }
    }

    // ---- chest spring (ChestJiggle.h; user request 2026-11-15; F152) --------------------------------------------------------
    // The female body skeleton's "L Boob" / "R Boob" bones are skinned on the body and on many female armours and no animation
    // moves them. While ChestSpring=1 they are made manually controlled and set every frame to their bind place + the spring's
    // offset (in Spine2's space). The body's skeleton instance is shared by the worn armour (F45), so armour weighted to them
    // follows. Released (bind place, manual off) when the character is down / ragdolled / in a bed, the setting is off, or the
    // skeleton changes. Unverified in game (2026-11-15): every rule logs when it fires.
    static float s_chestDt = 0.0f;                  // this frame's simulated seconds (0 = paused)
    static long s_chestSteps = 0, s_chestSetups = 0, s_chestNone = 0, s_chestReleases = 0, s_chestFaults = 0;
    static leaf::chest::Counters s_chestN;
    static unsigned long long s_chestLogAt = 0;
    static void ChestRelease(ClothScan& c, const char* why)
    {
        if (c.chestState == 1 && c.chestSk)
            for (int k = 0; k < 2; ++k)
                if (c.chestBone[k]) { c.chestBone[k]->setPosition(c.chestInit[k]); c.chestBone[k]->setOrientation(c.chestInitQ[k]); c.chestBone[k]->setScale(c.chestInitS[k]); c.chestBone[k]->setManuallyControlled(false); }
        if (c.chestState == 1 && c.chestSk) c.chestSk->_notifyManualBonesDirty();
        if (c.chestState == 1) { ++s_chestReleases; if (s_chestReleases <= 20) { char b[160]; _snprintf_s(b, sizeof(b), _TRUNCATE, "chest spring: released (%s)", why); RLog(b); } }
        c.chestState = 0; c.chestSk = NULL; c.chestBone[0] = c.chestBone[1] = NULL; c.chestSpine = NULL;
        c.chestSide[0].Reset(); c.chestSide[1].Reset();
    }
    static int SafeChestRelease(ClothScan& c, const char* why)
    {
        __try { ChestRelease(c, why); return 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { ++s_chestFaults; c.chestState = -1; c.chestBone[0] = c.chestBone[1] = NULL; c.chestSpine = NULL; return -1; }
    }
    static Ogre::Quaternion ChestBindQ(Ogre::OldBone* b)
    {   // the bone's bind orientation in model space: its initial orientations up the chain
        Ogre::Quaternion q = Ogre::Quaternion::IDENTITY;
        int guard = 0;
        for (Ogre::OldNode* n = b; n && guard < 64; n = n->getParent(), ++guard) q = n->getInitialOrientation() * q;
        return q;
    }
    static void ChestFrame(ClothScan& c, AppearanceBase* ap)
    {
        if (!g_settings.chestSpring) { if (c.chestState == 1) ChestRelease(c, "ChestSpring=0"); return; }
        if (SafeIsDownOrRagdoll(c.ch) != 0) { if (c.chestState == 1) ChestRelease(c, "down, ragdolled or in a bed"); return; }
        Ogre::OldSkeletonInstance* sk = LiveBodySkel(ap);
        if (!sk) return;
        if (sk != c.chestSk)
        {   // (re)set up on this skeleton
            if (c.chestState == 1) ChestRelease(c, "body skeleton changed");
            c.chestSk = sk; c.chestState = -1;
            Ogre::OldBone* bl = NULL; Ogre::OldBone* br = NULL; Ogre::OldBone* sp = NULL;
            const unsigned short nb = sk->getNumBones();
            for (unsigned short i = 0; i < nb; ++i)
            {
                Ogre::OldBone* b = sk->getBone(i); if (!b) continue;
                const std::string& nm = b->getName();
                if (nm == "L Boob") bl = b; else if (nm == "R Boob") br = b; else if (nm == "Bip01 Spine2") sp = b;
            }
            if (!bl || !br || !sp || bl->getParent() != sp || br->getParent() != sp) { ++s_chestNone; return; }   // male, another race, or not under Spine2
            c.chestBone[0] = bl; c.chestBone[1] = br; c.chestSpine = sp;
            c.chestInit[0] = bl->getInitialPosition(); c.chestInit[1] = br->getInitialPosition();
            c.chestInitQ[0] = bl->getInitialOrientation(); c.chestInitQ[1] = br->getInitialOrientation();
            c.chestInitS[0] = bl->getInitialScale(); c.chestInitS[1] = br->getInitialScale();
            // axes in Spine2's space: world up at bind, and into the ribcage = minus the mean of the two bones' offsets, across up
            const Ogre::Vector3 up = ChestBindQ(sp).Inverse() * Ogre::Vector3::UNIT_Y;
            Ogre::Vector3 in = -(c.chestInit[0] + c.chestInit[1]) * 0.5f; in -= up * in.dotProduct(up);
            if (!(in.squaredLength() > 1e-8f)) in = Ogre::Vector3::UNIT_Z; in.normalise();
            c.chestUp[0] = up.x; c.chestUp[1] = up.y; c.chestUp[2] = up.z; c.chestIn[0] = in.x; c.chestIn[1] = in.y; c.chestIn[2] = in.z;
            c.chestSide[0].Reset(); c.chestSide[1].Reset();
            bl->setManuallyControlled(true); br->setManuallyControlled(true);
            c.chestState = 1; ++s_chestSetups;
            if (s_chestSetups <= 20)
            {
                char who[128]; if (!ReadKenshiStringMember(c.ch, OFF_RootObjectBase_displayName, who, sizeof(who))) strcpy_s(who, "?");
                char b[260]; _snprintf_s(b, sizeof(b), _TRUNCATE, "chest spring '%s': running (up axis %.2f %.2f %.2f, in axis %.2f %.2f %.2f in Spine2's space)", who, up.x, up.y, up.z, in.x, in.y, in.z);
                RLog(b);
            }
        }
        if (c.chestState != 1) return;
        Ogre::Entity* body = ap->getBody(); Ogre::SceneNode* bn = body ? body->getParentSceneNode() : NULL;
        if (!bn) return;
        leaf::chest::Params P;
        P.hz = g_settings.chestHz; P.damp = g_settings.chestDamp; P.gain = g_settings.chestPct / 100.0f;
        P.maxUp = g_settings.chestMaxUp; P.maxSide = g_settings.chestMaxSide; P.maxIn = g_settings.chestMaxIn;
        {   // ChestByArmour=1 (PARA 2026-12-10: "does not really make sense for samurai armor chestplates to suddenly move like rubber"):
            // the chest armour's class scales the spring: cloth / light / none full, medium half, heavy or metal plate still
            const int pct = !g_settings.chestByArmour ? 100 : (c.chestCls >= 3 || c.chestMat == 3) ? 0 : (c.chestCls == 2 ? 50 : 100);
            if (pct != c.chestPctLogged)
            {
                c.chestPctLogged = pct;
                char who[128]; if (!ReadKenshiStringMember(c.ch, OFF_RootObjectBase_displayName, who, sizeof(who))) strcpy_s(who, "?");
                char b[260]; _snprintf_s(b, sizeof(b), _TRUNCATE, "chest spring '%s': chest armour class %d, material %d -> %d%% (ChestByArmour=%d)", who, c.chestCls, c.chestMat, pct, g_settings.chestByArmour ? 1 : 0);
                RLog(b);
            }
            const float f = pct / 100.0f;
            P.gain *= f; P.maxUp *= f; P.maxSide *= f; P.maxIn *= f;
        }
        // Spine2 in SCENE space (the body node's derived transform): small, precise numbers near the camera. Absolute world
        // positions are coarse floats far from the map origin (centimetre steps = fake bounce). A floating-origin shift or a
        // teleport is one huge acceleration, which the spring refuses with a counted reset (|a| > 1e5).
        const Ogre::Quaternion nq = bn->_getDerivedOrientation(); const Ogre::Vector3 ns = bn->_getDerivedScale();
        const Ogre::Vector3 nodeAbs = bn->_getDerivedPosition();
        const Ogre::Quaternion sq = nq * c.chestSpine->_getDerivedOrientation();
        Ogre::Matrix3 R; sq.ToRotationMatrix(R);
        const float Rinv[9] = { R[0][0], R[1][0], R[2][0], R[0][1], R[1][1], R[2][1], R[0][2], R[1][2], R[2][2] };   // transpose: world -> Spine2
        for (int k = 0; k < 2; ++k)
        {
            const Ogre::Vector3 model = c.chestSpine->_getDerivedPosition() + c.chestSpine->_getDerivedOrientation() * (c.chestSpine->_getDerivedScale() * c.chestInit[k]);
            const Ogre::Vector3 w = nodeAbs + nq * (ns * model);
            const float pw[3] = { w.x, w.y, w.z };
            float off[3];
            leaf::chest::Step(c.chestSide[k], s_chestN, P, pw, Rinv, c.chestUp, c.chestIn, s_chestDt, off);
            // PARA's report (2026-12-10, "crazy rotating" chest, any setting): Ogre resets only bones that are NOT manually controlled
            // before it applies the animations, but it still applies every animation track to a manual bone (rotate / scale on top of
            // what is there). All 166 female animations carry tracks for these bones (F152): near-zero keys, no reset, so the bone's
            // turn built up frame by frame. Writing the whole local transform every frame (bind orientation and scale + the offset)
            // leaves at most one frame's key on it. The game's own breast sliders use separate bone-size fields (setBoneSize /
            // setBonePositionalSize, RVA 0x52DC30), which this leaves alone.
            c.chestBone[k]->setOrientation(c.chestInitQ[k]); c.chestBone[k]->setScale(c.chestInitS[k]);
            c.chestBone[k]->setPosition(c.chestInit[k] + Ogre::Vector3(off[0], off[1], off[2]));
        }
        c.chestSk->_notifyManualBonesDirty();
        ++s_chestSteps;
    }
    static int SafeChestFrame(ClothScan& c, AppearanceBase* ap)
    {
        __try { ChestFrame(c, ap); return 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }
    static void ChestLog()
    {   // every 5 s while anything ran: the rules' counts (each rule logs when it fires)
        const unsigned long long now = GetTickCount64();
        if (now - s_chestLogAt < 5000) return;
        s_chestLogAt = now;
        if (!s_chestSteps && !s_chestReleases && !s_chestFaults) return;
        const leaf::chest::Counters& n = s_chestN;
        char b[400]; _snprintf_s(b, sizeof(b), _TRUNCATE,
            "chest spring (5 s): %ld bone steps, set up %ld, no chest bones %ld, released %ld, faults %ld; offset max %.3f units, mean %.3f; caps up %ld, side %ld, in %ld; resets %ld",
            s_chestSteps, s_chestSetups, s_chestNone, s_chestReleases, s_chestFaults, n.offMax, n.offN ? n.offSum / n.offN : 0.0f, n.upCaps, n.sideCaps, n.inCaps, n.resets);
        RLog(b);
        s_chestSteps = 0; s_chestN = leaf::chest::Counters();
    }

    static void ClothFrame(GameWorld* world)
    {
        GraveyardTick();
        if (!g_settings.clothScan && !g_settings.clothCopy)
        {
            while (!s_cloth.empty()) { if (s_cloth.back()->chestState == 1) SafeChestRelease(*s_cloth.back(), "cloth scan and copies off"); RemoveCloth(s_cloth.size() - 1); }
            return;
        }
        const unsigned long long now = GetTickCount64();
        if (now - s_lastClothScan >= CLOTH_SCAN_MS)
        {
            s_lastClothScan = now;
            if (SafeClothScanTick(world) < 0) RErr("cloth scan: fault while scanning (ignored)");
        }
        for (size_t i = 0; i < s_cloth.size(); ++i)
        {
            ClothScan& c = *s_cloth[i];
            AppearanceBase* ap = c.ch->getAppearance();
            if (!ap) continue;
            if (g_settings.clothScan) { if (SafePlaceClothDots(c, ap) < 0) c.dots.clear(); }
            else if (!c.ents.empty()) SafeDestroyClothVisuals(c);
            if (g_settings.clothCopy)
            {
                if (SafeCopyFrame(c, ap) < 0)
                {   // PARA 2026-12-10 ("does not reset itself"): the outfit used to stay unread until it changed; it is read again at the
                    // next scan (at most 3 times per character, so a fault that repeats can't loop)
                    DestroyAllCopies(c, true); c.copyWanted.clear();
                    if (++c.copyFaults <= 3) { c.sig = 0xFFFFFFFFu; RErr("garment copy: fault (copies removed; the outfit is read again in a second)"); }
                    else RErr("garment copy: fault (copies removed; 3 faults on this character - its outfit is read again only when it changes)");
                }
            }
            else if (!c.copies.empty()) DestroyAllCopies(c, true);
            if (SafeChestFrame(c, ap) < 0)
            {   // a fault: forget this character's chest bones (no further touch) and count it
                ++s_chestFaults; c.chestState = -1; c.chestBone[0] = c.chestBone[1] = NULL; c.chestSpine = NULL;
                if (s_chestFaults <= 5) RErr("chest spring: fault (off for this character until its skeleton changes)");
            }
        }
        ChestLog();
        CopyGuardLog();
    }

    static void ClothOnLoading()
    {
        // the scene survives an in-game load (F5): remove our dots, as for the bead rigs
        for (size_t i = 0; i < s_cloth.size(); ++i) { DestroyAllCopies(*s_cloth[i], false); SafeDestroyClothVisuals(*s_cloth[i]); delete s_cloth[i]; }
        s_cloth.clear();
        // Retired copies waiting their 3 frames: Kenshi may free the bodies (and a menu load the whole scene) before
        // they are destroyed, so destroying them later could touch freed memory. Forget them instead: they are
        // hidden and detached, and Ogre's scene manager frees them with the scene (assumption review 2026-10-30).
        if (!s_graveyard.empty())
        {
            char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "save loading - %u retired copy entit(ies) forgotten (hidden; the scene frees them)", (unsigned)s_graveyard.size());
            RLog(b);
            for (size_t gi = 0; gi < s_graveyard.size(); ++gi)
                if (s_graveyard[gi].ent) LogPtr("- forgotten (hidden, still attached)", s_graveyard[gi].label, "", s_graveyard[gi].ent, NULL, NULL, NULL);
            s_gravesForgotten += (unsigned int)s_graveyard.size();
            s_graveyard.clear();
        }
    }

    // ------------------------------------------------------------ leaf.json rules from the active mods (2026-11-09)
    // Kenshi's active mod list (GameWorld::activeMods, ModInfo::path) is read once, when it is first non-empty; mods only
    // change with a restart. Each mod folder may hold a leaf.json (LeafJson.h, spec docs/LEAF-modder-spec.md); later mods
    // in the load order win (FindRule searches from the last file). Logged: every file found, every rule with a rig_mesh.
    static std::vector<leaf::data::File> s_leafFiles;
    static int s_leafLoad = 0;          // 0 not yet, 1 done
    static int s_capeRules = 0;         // rules with a rig_mesh (0 = nobody is checked for a worn rig)
    static bool ReadSmallFile(const char* path, std::string& out)
    {
        FILE* f = NULL; if (fopen_s(&f, path, "rb") || !f) return false;
        char b[16384]; size_t n; out.clear();
        while ((n = fread(b, 1, sizeof(b), f)) > 0) { out.append(b, n); if (out.size() > 512 * 1024) { fclose(f); return false; } }
        fclose(f); return true;
    }
    static void LoadLeafFilesInner(GameWorld* world)
    {
        if (!world || !world->activeMods.valid()) return;
        const lektor<ModInfo*>& mods = world->activeMods;
        if (mods.begin() == mods.end()) return;
        s_leafLoad = 1;
        int nMods = 0, nFiles = 0, nRaw = 0;
        for (ModInfo* const* it = mods.begin(); it != mods.end() && nMods < 400; ++it, ++nMods)
        {
            const ModInfo* mi = *it; if (!mi) continue;
            char path[600], name[200];
            if (!ReadKenshiStringMember(mi, offsetof(ModInfo, path), path, sizeof(path))) continue;
            if (!ReadKenshiStringMember(mi, offsetof(ModInfo, name), name, sizeof(name))) strcpy_s(name, "?");
            // LEAF on Meitou's folder holds the same built-in list (both mods may be enabled): LEAF's own copy is the one read
            if (_stricmp(name, "LEAFMeitou") == 0) continue;
            if (nRaw < 3) { ++nRaw; char b[900]; _snprintf_s(b, sizeof(b), _TRUNCATE, "leaf.json: mod '%s' path '%s' (first 3 logged)", name, path); RLog(b); }
            std::string dir(path);
            const DWORD at = GetFileAttributesA(dir.c_str());
            if (at == INVALID_FILE_ATTRIBUTES || !(at & FILE_ATTRIBUTE_DIRECTORY)) { size_t sl = dir.find_last_of("\\/"); dir = sl == std::string::npos ? std::string() : dir.substr(0, sl); }
            if (dir.empty()) continue;
            const std::string file = dir + "\\leaf.json";
            std::string text;
            if (GetFileAttributesA(file.c_str()) == INVALID_FILE_ATTRIBUTES || !ReadSmallFile(file.c_str(), text)) continue;
            leaf::data::File f;
            const std::string label = std::string(name) + "/leaf.json";
            leaf::data::LoadLeafJson(text.data(), text.size(), label.c_str(), f);
            ++nFiles;
            int capes = 0; for (size_t i = 0; i < f.items.size(); ++i) if (!f.items[i].rigMesh.empty()) ++capes;
            if (f.ok) s_capeRules += capes;
            char b[600]; _snprintf_s(b, sizeof(b), _TRUNCATE, "leaf.json %s: %s - %u rule(s), %d with a rig_mesh, %u warning(s), %d item(s) dropped%s%s",
                label.c_str(), f.ok ? "loaded" : "REJECTED", (unsigned)f.items.size(), capes, (unsigned)f.warnings.size(), f.droppedItems, f.ok ? "" : ": ", f.ok ? "" : f.error.c_str());
            if (f.ok) RLog(b); else RErr(b);
            for (size_t w = 0; w < f.warnings.size() && w < 5; ++w) RLog(("leaf.json warning: " + f.warnings[w]).c_str());
            for (size_t e = 0; e < f.errors.size() && e < 5; ++e) RErr(("leaf.json: " + f.errors[e]).c_str());
            {   // "chains" (body chains, 2026-11-27): Meitou only. Kenshi shares one body skeleton per character (F53, F125), so a race body
                // with its own Sway_ bones does not exist here: parsed (the shared reader checks it), then ignored, once per file
                int chainRules = 0; for (size_t i = 0; i < f.items.size(); ++i) if (!f.items[i].chains.empty()) ++chainRules;
                if (chainRules) { char cb[300]; _snprintf_s(cb, sizeof(cb), _TRUNCATE, "leaf.json %s: %d \"chains\" rule(s): Meitou only, ignored", label.c_str(), chainRules); RLog(cb); }
            }
            for (size_t i = 0; i < f.items.size() && f.ok; ++i)
                if (!f.items[i].rigMesh.empty())
                {
                    const bool there = Ogre::ResourceGroupManager::getSingleton().resourceExistsInAnyGroup(f.items[i].rigMesh);
                    char rb[400]; _snprintf_s(rb, sizeof(rb), _TRUNCATE, "leaf.json rule: worn '%s' -> cloth rig '%s'%s", f.items[i].mesh.c_str(), f.items[i].rigMesh.c_str(), there ? "" : " (NOT found by Ogre - that rule logs and draws nothing)");
                    if (there) RLog(rb); else RErr(rb);
                }
            // LEAF's own curated list (mods\LEAF\leaf.json, 2026-11-21) ranks BELOW every other mod's leaf.json: a garment's author wins
            if (_stricmp(name, "LEAF") == 0) s_leafFiles.insert(s_leafFiles.begin(), f); else s_leafFiles.push_back(f);
        }
        char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "leaf.json: %d active mod(s) checked, %d file(s), %d rig_mesh rule(s)", nMods, nFiles, s_capeRules);
        RLog(b);
    }
    static void SafeLoadLeafFiles(GameWorld* world)
    {
        if (s_leafLoad) return;
        __try { LoadLeafFilesInner(world); }
        __except (EXCEPTION_EXECUTE_HANDLER) { s_leafLoad = 1; RErr("leaf.json: FAULT while reading the mod list - no leaf.json rules this session"); }
    }
    static bool HasLeafRigRule(const char* mesh)
    {
        if (!mesh || !*mesh || s_capeRules == 0) return false;
        const leaf::data::ItemRule* rule = leaf::data::FindRule(s_leafFiles, mesh, NULL);
        return rule && !rule->rigMesh.empty();
    }
    static const leaf::data::ItemRule* LeafRuleFor(const char* mesh)
    {
        if (!mesh || !*mesh || s_leafFiles.empty()) return NULL;
        return leaf::data::FindRule(s_leafFiles, mesh, NULL);
    }
    // The rule a rigged cape (the rig mesh LEAF draws) comes from: a "rig_mesh" naming it, else one matching it as the worn mesh;
    // the last file wins (FindRule's order). Then every grid's feel (LeafJson.h RigTuningFor) and spread (2026-11-28).
    static void CapeLeafJson(Cape& c)
    {
        c.feel.assign(c.grids.size(), leaf::capestep::GridFeel()); c.spread.assign(c.grids.size(), leaf::caperig::Spread());
        c.drive = leaf::capestep::SpreadDrive(); c.sspec = leaf::capestep::SpreadSpec(); c.anySpread = false; c.spreadLogT = 0;
        std::string base = c.meshName; const size_t sl = base.find_last_of("\\/"); if (sl != std::string::npos) base = base.substr(sl + 1);
        for (size_t i = 0; i < base.size(); ++i) base[i] = (char)tolower((unsigned char)base[i]);
        const leaf::data::ItemRule* rule = NULL; std::string from;
        for (int fi = (int)s_leafFiles.size() - 1; fi >= 0 && !rule; --fi)
            for (size_t k = 0; k < s_leafFiles[fi].items.size(); ++k)
                if (s_leafFiles[fi].items[k].rigMesh == base || s_leafFiles[fi].items[k].mesh == base) { rule = &s_leafFiles[fi].items[k]; from = s_leafFiles[fi].label; }
        if (!rule) return;
        char b[420];
        for (size_t g = 0; g < c.grids.size(); ++g)
        {
            const leaf::caperig::Desc& R = c.grids[g].rig; leaf::capestep::GridFeel& fe = c.feel[g];
            const leaf::data::Tuning t = leaf::data::RigTuningFor(*rule, R.name.c_str());
            if (t.has & leaf::data::H_STIFF) { fe.has |= leaf::capestep::FEEL_STIFF; fe.stiffness = t.stiffness; }
            if (t.has & leaf::data::H_LOOSE) { fe.has |= leaf::capestep::FEEL_LOOSE; fe.looseness = t.looseness; }
            if (t.has & leaf::data::H_DRAG) { fe.has |= leaf::capestep::FEEL_DRAG; fe.windDrag = t.windDrag; }
            if (t.has & leaf::data::H_SWING) { fe.has |= leaf::capestep::FEEL_SWING; fe.maxSwing = t.maxSwingDeg; }
            if (t.has & leaf::data::H_GRAVITY) { fe.has |= leaf::capestep::FEEL_GRAVITY; fe.gravity = t.gravity; }
            const float* dir = rule->spread.on ? rule->spread.DirFor(R.name.c_str()) : NULL;
            std::string why;
            if (dir && leaf::caperig::MakeSpread(R, leaf::V3(dir[0], dir[1], dir[2]), c.spread[g], why)) { fe.spread = true; fe.holdSpread = rule->spread.hold; c.anySpread = true; }
            if (!fe.has && !fe.spread && !dir) continue;
            _snprintf_s(b, sizeof(b), _TRUNCATE, "test cape %s: grid '%s' from %s: feel%s%s%s%s%s; spread %s%s (turn %.0f deg)", c.meshName.c_str(), R.name.c_str(), from.c_str(),
                        (fe.has & leaf::capestep::FEEL_STIFF) ? " stiffness" : "", (fe.has & leaf::capestep::FEEL_LOOSE) ? " looseness" : "", (fe.has & leaf::capestep::FEEL_SWING) ? " max_swing" : "",
                        (fe.has & leaf::capestep::FEEL_GRAVITY) ? " gravity" : "", (fe.has & leaf::capestep::FEEL_DRAG) ? " wind_drag" : "",
                        fe.spread ? "on" : (dir ? "REFUSED: " : "off"), fe.spread ? "" : why.c_str(), c.spread[g].turnDeg);
            RLogCape(b);
        }
        if (c.anySpread) { c.sspec.fromMps = rule->spread.fromMps; c.sspec.fullMps = rule->spread.fullMps; c.sspec.easeS = rule->spread.easeS; }
    }
    static int LeafAutoClothRule(const char* mesh, char* from, size_t fromN)
    {
        if (from && fromN) from[0] = 0;
        if (!mesh || !*mesh || s_leafFiles.empty()) return leaf::data::AC_RULE_NONE;
        int fi = -1;
        const leaf::data::ItemRule* rule = leaf::data::FindRule(s_leafFiles, mesh, NULL, &fi);
        const leaf::data::AutoClothRule a = leaf::data::AutoClothRuleOf(rule);
        if (a != leaf::data::AC_RULE_NONE && from && fromN && fi >= 0) _snprintf_s(from, fromN, _TRUNCATE, "%s", s_leafFiles[fi].label.c_str());
        return a;
    }
    // The first worn mesh on the character node with a rig_mesh rule. Writes the rule's file names into the buffers.
    static int CapeRuleForInner(Character* c, char* rig, size_t rn, char* worn, size_t wn)
    {
        AppearanceBase* ap = c->getAppearance();
        Ogre::SceneNode* cn = ap ? ap->getSceneNode() : NULL;
        if (!cn) return 0;
        int guard = 0;
        Ogre::SceneNode::ObjectIterator it = cn->getAttachedObjectIterator();
        while (it.hasMoreElements() && guard++ < 64)
        {
            Ogre::MovableObject* mo = it.getNext();
            if (!mo || IsLeafCopy(mo) || mo->getMovableType() != "Entity") continue;
            const Ogre::Entity* e = static_cast<const Ogre::Entity*>(mo);
            const leaf::data::ItemRule* rule = leaf::data::FindRule(s_leafFiles, e->getMesh()->getName().c_str(), NULL);
            if (!rule || rule->rigMesh.empty()) continue;
            strcpy_s(rig, rn, rule->rigMesh.c_str()); strcpy_s(worn, wn, rule->mesh.c_str());
            return 1;
        }
        return 0;
    }
    // 1 = wears an item with a rig_mesh rule, 0 = no, -1 = fault (treated as no)
    static int SafeCapeRuleFor(Character* c, char* rig, size_t rn, char* worn, size_t wn)
    {
        rig[0] = worn[0] = 0;
        if (s_capeRules <= 0 || !c) return 0;
        __try { return CapeRuleForInner(c, rig, rn, worn, wn); }
        __except (EXCEPTION_EXECUTE_HANDLER) { rig[0] = worn[0] = 0; return -1; }
    }
    // Every frame: the worn mesh is hidden exactly while LEAF's rig shows (rig failed, far LOD hide, not made yet: Kenshi's
    // own mesh shows, so the item never vanishes), and the rig takes the worn item's materials (texture + dye) once Kenshi
    // has built them; LEAF's own cape material stays when the part counts differ (CapeWornMaterial=0: always LEAF's).
    static int SyncWornCapeInner(Rig& r, bool forceShow)
    {
        AppearanceBase* ap = r.ch->getAppearance();
        Ogre::SceneNode* cn = ap ? ap->getSceneNode() : NULL;
        if (!cn || !ResolveVisibility()) return 0;
        const bool rigShows = !forceShow && r.cape.ent && !r.cape.failed && s_getVisible(r.cape.ent);
        int n = 0, guard = 0;
        Ogre::SceneNode::ObjectIterator it = cn->getAttachedObjectIterator();
        while (it.hasMoreElements() && guard++ < 64)
        {
            Ogre::MovableObject* mo = it.getNext();
            if (!mo || IsLeafCopy(mo) || mo->getMovableType() != "Entity") continue;
            Ogre::Entity* e = static_cast<Ogre::Entity*>(mo);
            if (leaf::data::detail::MeshKey(e->getMesh()->getName().c_str()) != r.wornMesh) continue;
            ++n;
            if (s_getVisible(e) == rigShows) s_setVisible(e, !rigShows);
            if (r.capeMatState == 0 && r.cape.ent && !r.cape.failed)
            {
                const unsigned ns = (unsigned)e->getNumSubEntities(), nr = (unsigned)r.cape.ent->getNumSubEntities();
                char b[400];
                if (g_settings.capeWornMaterial && ns == nr && ns > 0)
                {
                    for (unsigned k = 0; k < ns; ++k) r.cape.ent->getSubEntity(k)->setMaterialName(e->getSubEntity(k)->getMaterialName());
                    CapeCustomParams(r.cape.ent);
                    r.capeMatState = 1;
                    _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth rig '%s': materials from the worn item '%s' (%u part(s), first '%s')", r.capeMesh.c_str(), r.wornMesh.c_str(), ns, e->getSubEntity(0)->getMaterialName().c_str());
                }
                else
                {
                    r.capeMatState = 2;
                    _snprintf_s(b, sizeof(b), _TRUNCATE, "cloth rig '%s': LEAF's own cape material stays (CapeWornMaterial=%d; worn parts %u, rig parts %u)", r.capeMesh.c_str(), g_settings.capeWornMaterial ? 1 : 0, ns, nr);
                }
                RLog(b);
            }
        }
        if (n > 0 && rigShows != (r.wornCapeHidden > 0) && r.wornCapeLogs < 8)
        {
            ++r.wornCapeLogs;
            char b[260]; _snprintf_s(b, sizeof(b), _TRUNCATE, "worn '%s': %s", r.wornMesh.c_str(), rigShows ? "hidden - LEAF draws the cloth rig" : "shown - LEAF's rig is not drawn now");
            RLog(b);
        }
        r.wornCapeHidden = rigShows ? n : 0;
        return n;
    }
    static void SafeSyncWornCape(Rig& r, bool forceShow)
    {
        if (r.wornMesh.empty()) return;
        __try { SyncWornCapeInner(r, forceShow); }
        __except (EXCEPTION_EXECUTE_HANDLER) { if (r.wornCapeLogs < 8) { ++r.wornCapeLogs; RErr("worn cloth item: FAULT while hiding / showing it (ignored)"); } }
    }
    static int s_capeRigsMade = 0;

    // ------------------------------------------------------------ wearer scan
    void ScanWearers(GameWorld* world)
    {
        typedef ogre_unordered_set<Character*>::type CharSet;
        const CharSet& chars = world->getCharacterUpdateList();
        SafeLoadLeafFiles(world);   // once per session, when Kenshi's mod list is filled

        // drop rigs whose character left the update list or took the beads off
        for (size_t i = s_rigs.size(); i-- > 0; )
        {
            Character* c = s_rigs[i]->ch;
            bool present = chars.find(c) != chars.end();
            char rigM[96], wornM[96]; int want = BEADS_NONE;
            rigM[0] = wornM[0] = 0;
            if (present && !s_rigs[i]->broken)
            {
                want = SafeBeadsKind(c);
                SafeCapeRuleFor(c, rigM, sizeof(rigM), wornM, sizeof(wornM));
                if (want == BEADS_NONE && rigM[0]) want = RIG_CAPE;
            }
            if (!present || s_rigs[i]->broken || want != s_rigs[i]->kind || s_rigs[i]->capeMesh != rigM)
            {
                const bool broken = s_rigs[i]->broken;
                if (present && !broken && s_rigs[i]->kind == BEADS_PRAYER) SafeShowPrayerWorn(*s_rigs[i]);   // give Kenshi's necklace back
                if (present && !broken) SafeSyncWornCape(*s_rigs[i], true);                                   // and the worn cloth item
                RemoveRig(i, true);
                RLog(broken ? "chain faulted - removed, retrying in 10 s"
                            : (present ? "beads removed - chain destroyed" : "wearer unloaded - chain destroyed"));
            }
        }
        // add rigs for new wearers
        const unsigned long long now = GetTickCount64();
        for (CharSet::const_iterator it = chars.begin(); it != chars.end(); ++it)
        {
            Character* c = *it;
            if (!c || FindRig(c) >= 0 || InCooldown(c, now)) continue;
            int kind = SafeBeadsKind(c);
            char rigM[96], wornM[96];
            SafeCapeRuleFor(c, rigM, sizeof(rigM), wornM, sizeof(wornM));
            if (kind != BEADS_RADIANT && kind != BEADS_PRAYER) { if (!rigM[0]) continue; kind = RIG_CAPE; }
            Rig* r = new Rig();
            r->ch = c; r->kind = kind; r->capeMesh = rigM; r->wornMesh = wornM;
            s_rigs.push_back(r);
            if (rigM[0])
            {
                char nm[128]; if (!ReadKenshiStringMember(c, OFF_RootObjectBase_displayName, nm, sizeof(nm))) strcpy_s(nm, "?");
                r->logName = nm;
                char b[360]; _snprintf_s(b, sizeof(b), _TRUNCATE, "new cloth wearer '%s': worn '%s' -> cloth rig '%s'%s (%d so far)", nm, wornM, rigM, kind == RIG_CAPE ? "" : " (with beads)", ++s_capeRigsMade);
                RLog(b);
            }
            else RLog(kind == BEADS_PRAYER ? "new Prayer Beads wearer - necklace created (a V held at both sides of the neck, 22 beads + medallion; PrayerBeads=1 test)" : "new wearer - chain created");
        }
    }

    bool TakeCompareMessage(char* out, int n)
    {
        if (!s_compareMsgNew) return false;
        s_compareMsgNew = false;
        _snprintf_s(out, n, _TRUNCATE, "%s", s_compareMsg);
        return true;
    }

    // A2 (code audit 2026-11-05, user vote 2026-11-07): the full scan runs every 2 s, but a wearer Kenshi drops in between
    // must not be touched again. Every frame, before anything reads r.ch, each rig's character is looked up in Kenshi's
    // update list (the same lookup the scan uses: one hash lookup per rig); a missing one is removed at once, the way the
    // scan removes it (RemoveRig never reads the character). Logs when it fires.
    static long s_a2Drops = 0;
    void DropGoneWearers(GameWorld* world)
    {
        typedef ogre_unordered_set<Character*>::type CharSet;
        const CharSet& chars = world->getCharacterUpdateList();
        for (size_t i = s_rigs.size(); i-- > 0; )
        {
            if (chars.find(s_rigs[i]->ch) != chars.end()) continue;
            RemoveRig(i, true);
            if (++s_a2Drops <= 20) { char b[160]; _snprintf_s(b, sizeof(b), _TRUNCATE, "wearer left the update list between scans - chain destroyed at once (per-frame check, %ld so far)", s_a2Drops); RLog(b); }
        }
    }
    int SafeDropGoneWearers(GameWorld* world)
    {
        __try { DropGoneWearers(world); return 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }
    int SafeScanWearers(GameWorld* world)
    {
        __try { ScanWearers(world); return 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    // ------------------------------------------------------------ memory log (F34: squad-switch crash)
    // Process memory, Windows' commit limit, and LEAF's own share, every 30 s and on suspicious events.
    struct PMC { DWORD cb, PageFaultCount; SIZE_T PeakWorkingSetSize, WorkingSetSize, QuotaPeakPagedPoolUsage, QuotaPagedPoolUsage,
                 QuotaPeakNonPagedPoolUsage, QuotaNonPagedPoolUsage, PagefileUsage, PeakPagefileUsage, PrivateUsage; };
    typedef BOOL (WINAPI *GetPMIFn)(HANDLE, PMC*, DWORD);
    static unsigned long long s_lastMemLog = 0;
    static Ogre::Vector3 s_lastCam(0, 0, 0);
    static bool s_haveCam = false;

    static void MemLog(const char* reason)
    {
        static GetPMIFn pmi = (GetPMIFn)GetProcAddress(GetModuleHandleA("kernel32.dll"), "K32GetProcessMemoryInfo");
        PMC pc; memset(&pc, 0, sizeof(pc)); pc.cb = sizeof(pc);
        const bool havePc = pmi && pmi(GetCurrentProcess(), &pc, sizeof(pc));
        MEMORYSTATUSEX ms; memset(&ms, 0, sizeof(ms)); ms.dwLength = sizeof(ms);
        const bool haveMs = GlobalMemoryStatusEx(&ms) != 0;
        size_t copies = 0;
        for (size_t i = 0; i < s_cloth.size(); ++i) copies += s_cloth[i]->copies.size();
        const double MB = 1024.0 * 1024.0;
        char b[400];
        _snprintf_s(b, sizeof(b), _TRUNCATE,
            "mem (%s): Kenshi private %.0f MB (peak working set %.0f MB) | system commit %.0f of %.0f MB used, RAM free %.0f MB | "
            "LEAF: %u meshes cached %.1f MB, %u characters scanned, %u copies, %u bead rigs",
            reason,
            havePc ? pc.PrivateUsage / MB : -1.0, havePc ? pc.PeakWorkingSetSize / MB : -1.0,
            haveMs ? (ms.ullTotalPageFile - ms.ullAvailPageFile) / MB : -1.0, haveMs ? ms.ullTotalPageFile / MB : -1.0,
            haveMs ? ms.ullAvailPhys / MB : -1.0,
            (unsigned)s_meshCache.size(), s_meshCacheBytes / MB, (unsigned)s_cloth.size(), (unsigned)copies, (unsigned)s_rigs.size());
        RLog(b);
        // P2 counters (review): what LEAF owns, and lifetime totals. made - retired must equal copies alive; LEAF entities
        // (s_leafCopies) must track copies; the graveyard must drain. A value that only grows is the leak signal.
        char c2[400];
        _snprintf_s(c2, sizeof(c2), _TRUNCATE,
            "counters: copies alive %u, LEAF copy entities %u, graveyard %u | made %u, retired %u, destroyed %u, forgotten at loads %u | mesh clones %d%s",
            (unsigned)copies, (unsigned)s_leafCopies.size(), (unsigned)s_graveyard.size(), s_copiesMade, s_copiesRetired, s_gravesDestroyed,
            s_gravesForgotten, s_wobbleClones,
            (s_copiesMade - s_copiesRetired != copies) ? " | MISMATCH: made - retired != copies alive" : "");
        RLog(c2);
        if (s_kfHooked)
        {
            char c3[200];
            _snprintf_s(c3, sizeof(c3), _TRUNCATE, "anim cache fix (F56): rebuilds %ld, waited for another thread %ld, skipped (race dodged) %ld",
                        (long)s_kfBuilds, (long)s_kfContended, (long)s_kfSkipped);
            RLog(c3);
        }
        // warn when LEAF-owned entities only grew for 10 samples in a row (~5 min at 30 s)
        static size_t hist[10]; static int nh = 0;
        for (int i = 9; i > 0; --i) hist[i] = hist[i - 1];
        hist[0] = s_leafCopies.size() + s_graveyard.size(); if (nh < 10) ++nh;
        if (nh == 10)
        {
            bool grow = true; for (int i = 0; i < 9; ++i) if (hist[i] <= hist[i + 1]) { grow = false; break; }
            if (grow) RErr("counters: LEAF-owned copy entities grew in 10 samples in a row - possible leak (review P2)");
        }
    }

    // every 30 s; at once when the camera jumps far (squad switch / travel) or a frame takes over 2 s (loading)
    static void MemWatch(GameWorld* world, float realDt)
    {
        const unsigned long long now = GetTickCount64();
        Ogre::Vector3 cam = world->getCameraPos();
        if (s_haveCam && (cam - s_lastCam).length() > 3000.0f)
        {
            char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "camera jumped %.0f units (squad switch or travel)", (cam - s_lastCam).length());
            RLog(b);
            CopyBurstReset("camera jump (a new area: many copies at once is normal)");
            MemLog("camera jump");
            s_lastMemLog = now;
        }
        s_lastCam = cam; s_haveCam = true;
        if (realDt > 2.0f)
        {
            char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "long frame: %.1f s (loading?)", realDt);
            RLog(b);
            MemLog("after long frame");
            s_lastMemLog = now;
        }
        if (now - s_lastMemLog >= 30000) { MemLog("every 30 s"); s_lastMemLog = now; }
    }
    static void SafeMemWatch(GameWorld* world, float realDt)
    {
        __try { MemWatch(world, realDt); }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
}

// The LEAF window's "Moving now" list. Colours: green moving, amber check it, grey kept still. Names are escaped for MyGUI
// ('#' starts a colour tag). Texts: StringList.h (translated); numbers as plain digits.
static void MvEsc(const char* s, char* o, int n)
{
    int k = 0;
    for (int i = 0; s[i] && k < n - 2; ++i) { if (s[i] == '#') o[k++] = '#'; o[k++] = s[i]; }
    o[k] = 0;
}
static int MovingNowImpl(int kind, char* out, int n)
{
    std::string all; int lines = 0;
    const int maxLines = 14;   // was 8 (PARA 2026-12-10): with a squad, later characters' items never made the list
    for (size_t i = 0; i < s_cloth.size() && lines < maxLines; ++i)
    {
        const ClothScan& c = *s_cloth[i];
        for (size_t k = 0; k < c.copies.size() && lines < maxLines; ++k)
        {
            const GarmentCopy& g = c.copies[k];
            if ((kind == 1) != g.isPack) continue;
            char who[96], mesh[120], num[32], line[512], cls[64];
            MvEsc(g.who, who, sizeof(who)); MvEsc(g.mesh, mesh, sizeof(mesh));
            if (g.isPack)
            {
                _snprintf_s(num, sizeof(num), _TRUNCATE, "%.1f", g.packLastTilt);
                TF(line, sizeof(line), S_MV_PACK, who, mesh, num);
                all += (g.packLastTilt > 0.2f ? "#8FD18A" : "#9A8F82"); all += line;
            }
            else if (g.acb)
            {
                const float sw = acbp::LastSwing(g.acb);
                _snprintf_s(num, sizeof(num), _TRUNCATE, "%.1f", sw < 0 ? 0.0f : sw);
                _snprintf_s(cls, sizeof(cls), _TRUNCATE, "%s", leaf::acb::ClassFeelFor(g_settings.autoClothClass ? g.armCls : -1, g.armMat).name);
                TF(line, sizeof(line), S_MV_CLOTH, who, mesh, cls, sw < 0 ? "-" : num);
                all += (sw < 0 ? "#D6C8B0" : (sw > 0.3f ? "#8FD18A" : "#F0B44C")); all += line;
            }
            else
            {
                TF(line, sizeof(line), S_MV_PLAIN, who, mesh);
                all += "#9A8F82"; all += line;
            }
            all += "\n"; ++lines;
        }
    }
    // then every worn item that gets no moving copy, with the reason (grey). PARA 2026-12-10: medium / heavy armour, rigid pieces and
    // tight garments never showed, so armour looked "missing from the list".
    for (size_t i = 0; i < s_cloth.size() && lines < maxLines; ++i)
    {
        const ClothScan& c = *s_cloth[i];
        char who[96]; who[0] = 0; bool haveWho = false;
        for (size_t k = 0; k < c.kept.size() && lines < maxLines; ++k)
        {
            const ClothScan::Kept& kp = c.kept[k];
            if ((kind == 1) != kp.pack) continue;
            bool moving = false;
            for (size_t q = 0; q < c.copies.size(); ++q) if (c.copies[q].src == kp.e) { moving = true; break; }
            if (moving) continue;
            if (!haveWho)
            {
                char nm[128]; if (!ReadKenshiStringMember(c.ch, OFF_RootObjectBase_displayName, nm, sizeof(nm))) strcpy_s(nm, "?");
                MvEsc(nm, who, sizeof(who)); haveWho = true;
            }
            const StrId why = kp.reason == KEPT_RIGID ? S_WHY_RIGID : kp.reason == KEPT_TIGHT ? S_WHY_TIGHT : kp.reason == KEPT_JSON ? S_WHY_JSON :
                              kp.reason == KEPT_UNREAD ? S_WHY_UNREAD : kp.reason == KEPT_MEDIUM ? S_WHY_MEDIUM : kp.reason == KEPT_HEAVY ? S_WHY_HEAVY :
                              kp.reason == KEPT_PLATE ? S_WHY_PLATE : S_WHY_RULED;
            char mesh[120], line[512]; MvEsc(kp.mesh.c_str(), mesh, sizeof(mesh));
            TF(line, sizeof(line), S_MV_KEPT, who, mesh, T(why));
            all += "#9A8F82"; all += line; all += "\n"; ++lines;
        }
    }
    if (lines == 0) all = T(kind == 1 ? S_MV_NONE_PACK : S_MV_NONE);
    _snprintf_s(out, n, _TRUNCATE, "%s", all.c_str());
    return lines;
}
int Cloth_MovingNow(int kind, char* out, int n)
{
    if (!out || n <= 0) return 0;
    out[0] = 0;
    __try { return MovingNowImpl(kind, out, n); }
    __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return 0; }
}

// Called from the AppearanceBase::deactivate hook, BEFORE Kenshi tears the appearance down (body, worn items,
// weapons on bones). A LEAF copy sharing the body's skeleton must be gone by then, or the old skeleton (with the
// weapon's tag point) outlives the body: the sword then hangs at the ankle (KO, workbench; F46).
static AppearanceBase* SafeAppearance(Character* ch)
{
    __try { return ch->getAppearance(); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
}
void Cloth_OnDeactivate(AppearanceBase* ap)
{
    // BODY-mode rigged capes (2026-11-06) hang on the character node and copy the body's bones every frame: both go away
    // with the appearance, so the cape is retired first (delayed destroy) and made again 3 s later (F46 rule)
    for (size_t i = 0; i < s_rigs.size(); ++i)
    {
        Rig& r = *s_rigs[i];
        if (!r.cape.ent || !r.cape.body || SafeAppearance(r.ch) != ap) continue;
        BuryCape(r);
        r.cape.rebuildAt = GetTickCount64() + 3000;
        RLog("test cape: appearance rebuilt by Kenshi - BODY-mode cape removed first, back in 3 s");
    }
    for (size_t i = 0; i < s_cloth.size(); ++i)
    {
        ClothScan& c = *s_cloth[i];
        AppearanceBase* cap = NULL;
        __try { cap = c.ch->getAppearance(); }
        __except (EXCEPTION_EXECUTE_HANDLER) { cap = NULL; }
        if (cap != ap) continue;
        const bool had = !c.copies.empty();
        DestroyAllCopies(c, false);
        c.copyWanted.clear();
        c.sig = 0xFFFFFFFFu;                     // re-read the outfit once it's rebuilt
        c.upSince = GetTickCount64() + 3000;     // and wait 3 s before copying again
        if (had)
        {
            char who[128];
            if (!ReadKenshiStringMember(c.ch, OFF_RootObjectBase_displayName, who, sizeof(who))) strcpy_s(who, "?");
            char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "garment copy '%s': appearance rebuilt by Kenshi - copies removed first", who);
            RLog(b);
        }
    }
}

void Rig_Init()
{
    RLog("enabled (v100 build): Radiant beads get a plugin-simulated chain");
    acbp::SetHost(&SafeReadResourceBytes, &RLog, &RErr);   // AutoClothRoute=bones reads files through the same resource reader
}

// F56 fix, installed from startPlugin before the game's worker threads animate anything. Only on the OgreMain build whose
// offsets (+0x128 dirty byte) were read (OgreBuildOk); FixAnimCacheRace=0 in LEAF.ini turns it off.
void Rig_InstallAnimCacheFix()
{
    if (!g_settings.fixAnimCacheRace) { RLog("anim cache fix (F56): off (FixAnimCacheRace=0)"); return; }
    if (!OgreBuildOk()) { RErr("anim cache fix (F56): unknown OgreMain build - not installed"); return; }
    HMODULE og = GetModuleHandleA("OgreMain_x64.dll");
    void* target = og ? (void*)GetProcAddress(og, "?buildKeyFrameTimeList@Animation@Ogre@@IEBAXXZ") : NULL;
    if (!target) { RErr("anim cache fix (F56): Animation::buildKeyFrameTimeList export not found - not installed"); return; }
    InitializeCriticalSectionAndSpinCount(&s_kfLock, 4000);
    if (KenshiLib::AddHook(target, (void*)&BuildKFHook, (void**)&s_buildKFOrig) == KenshiLib::SUCCESS && s_buildKFOrig)
    { s_kfHooked = true; RLog("anim cache fix (F56): Animation::buildKeyFrameTimeList serialised (lock + dirty re-check)"); }
    else RErr("anim cache fix (F56): hook FAILED - not installed");
}

void Rig_OnLoading()
{
    {
        static unsigned long long lastLoadLog = 0;   // Rig_OnLoading fires every frame while loading
        const unsigned long long nowL = GetTickCount64();
        if (nowL - lastLoadLog >= 5000) { MemLog("save loading"); lastLoadLog = nowL; }
    }
    ClothOnLoading();
    // Loading a save from inside the game keeps Ogre's scene (Kenshi only destroys its own
    // objects), so our beads would stay behind, frozen in mid-air. Destroy them if they are
    // still in the scene; if the scene was cleared, just forget the stale pointers.
    if (!s_rigs.empty())
    {
        int destroyed = 0, forgotten = 0;
        for (size_t i = 0; i < s_rigs.size(); ++i)
        {
            if (SafeVisualsStillInScene(*s_rigs[i]) == 1 && SafeDestroyVisuals(*s_rigs[i]) == 0) ++destroyed;
            else ++forgotten;
            delete s_rigs[i];
        }
        s_rigs.clear();
        char b[160];
        _snprintf_s(b, sizeof(b), _TRUNCATE, "save loading - chains removed (%d destroyed, %d forgotten)", destroyed, forgotten);
        CopyBurstReset("save loading (a new area: many copies at once is normal)");
        RLog(b);
    }
}

// Session dump (assumption review 2026-10-30): which plugins and which OgreMain build this log came from, so two
// testers (or two sessions) can be compared. On the first frame, when RE_Kenshi has loaded every plugin.
static void LogSessionInfo()
{
    OgreBuildOk();
    D3D11BuildOk();
    LogExeBuild();
    HMODULE mods[512]; DWORD need = 0;
    typedef BOOL (WINAPI *EnumModsFn)(HANDLE, HMODULE*, DWORD, LPDWORD);
    EnumModsFn en = (EnumModsFn)GetProcAddress(GetModuleHandleA("kernel32.dll"), "K32EnumProcessModules");
    if (!en || !en(GetCurrentProcess(), mods, sizeof(mods), &need)) { RLog("session: plugin list unavailable"); return; }
    const unsigned n = (unsigned)(need / sizeof(HMODULE));
    std::string list;
    int count = 0;
    for (unsigned i = 0; i < n && i < 512; ++i)
    {
        char path[MAX_PATH]; if (!GetModuleFileNameA(mods[i], path, MAX_PATH)) continue;
        std::string s(path); for (size_t k = 0; k < s.size(); ++k) s[k] = (char)tolower((unsigned char)s[k]);
        if (s.find("\\mods\\") == std::string::npos && s.find("workshop") == std::string::npos && s.find("re_kenshi") == std::string::npos) continue;
        const char* nm = strrchr(path, '\\'); nm = nm ? nm + 1 : path;
        if (!list.empty()) list += ", ";
        list += nm; ++count;
    }
    char head[64]; _snprintf_s(head, sizeof(head), _TRUNCATE, "session: %d plugin DLL(s): ", count);
    std::string line = std::string(head) + list;
    for (size_t at = 0; at < line.size(); at += 480) RLog(line.substr(at, 480).c_str());
}

bool Rig_TakeCompareMessage(char* out, int n) { return TakeCompareMessage(out, n); }

// Wind probe (2026-11-02 night, wind research): every 10 s of real time, log what Kenshi's weather says now, so the
// research doc's static reading can be checked live. Falsifiers: (1) GameWorld::getWindSpeed(pos) is the CAMERA region's
// WeatherInstance speed for ANY position (read in the disassembly: it never reads pos); if the two values at far-apart positions differ,
// that reading is wrong. (2) The direction is a unit vector in the ground plane (cos a, 0, -sin a; MeitouClient); a length far
// from 1 or a y far from 0 disproves it. (3) Speed and direction stay put for hours of game time and move on a schedule
// (wind update time, mostly 360 game minutes); jumps every few seconds would disprove it.
// Only exported KenshiLib functions plus the WeatherSystem's first member (ActiveRegionWeather, +0x0 in Weather.h) and
// WeatherRegion::currentSeason (+0x38); every read runs under SEH, and a fault switches the probe off for the session.
static bool s_windProbeDead = false;
static unsigned long long s_windProbeT = 0;
static int s_windProbeN = 0;
static void WindProbeInner(GameWorld* world, char* out, int n)
{
    out[0] = 0;
    WeatherSystem* ws = WeatherSystem::getInstance();
    if (!ws) { _snprintf_s(out, n, _TRUNCATE, "no WeatherSystem"); return; }
    WeatherRegion* reg = ws->ActiveRegionWeather;
    if (!reg) { _snprintf_s(out, n, _TRUNCATE, "no active region weather"); return; }
    WeatherInstance* wi = reg->getWeatherInstance();
    if (!wi) { _snprintf_s(out, n, _TRUNCATE, "no weather instance"); return; }
    const float sp = wi->getWindSpeed();
    const Ogre::Vector3 d = wi->getWindDirection();
    const Ogre::Vector3 f = wi->getWindForce();
    Weather* w = wi->getWeather();
    const char* wname = w ? w->getName().c_str() : "?";
    Season* se = reg->currentSeason;
    const char* sname = se ? se->getName().c_str() : "(no season)";
    const float atOrigin = world->getWindSpeed(Ogre::Vector3(0, 0, 0));
    const float atFar = world->getWindSpeed(Ogre::Vector3(-120000.0f, 0, 90000.0f));
    const float len = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
    const float deg = atan2f(-d.z, d.x) * 57.29578f;
    _snprintf_s(out, n, _TRUNCATE,
        "wind probe: weather '%s', season '%s', speed %.2f units/s (%.2f m/s at 10 units/m), dir (%.3f, %.3f, %.3f) len %.3f angle %.1f deg, "
        "force (%.2f, %.2f, %.2f), strength %.2f, weather time %.1f; GameWorld::getWindSpeed at origin %.2f / far %.2f (%s)",
        wname, sname, sp, sp / 10.0f, d.x, d.y, d.z, len, deg, f.x, f.y, f.z, wi->getWeatherStrength(), wi->getTime(), atOrigin, atFar,
        (fabsf(atOrigin - sp) < 1e-3f && fabsf(atFar - sp) < 1e-3f) ? "both = the camera region's speed: position ignored" : "DIFFERENT: position matters");
}
static void WindProbe(GameWorld* world)
{
    if (s_windProbeDead || !g_settings.debugLog || !world) return;
    const unsigned long long now = GetTickCount64();
    if (now - s_windProbeT < 10000) return;
    s_windProbeT = now;
    char b[512];
    __try { WindProbeInner(world, b, sizeof(b)); }
    __except (EXCEPTION_EXECUTE_HANDLER) { s_windProbeDead = true; RErr("wind probe FAULTED - off for this session"); return; }
    if (++s_windProbeN <= 2000) RLog(b);
}

// LOD inputs for one rig, under SEH: distance to the camera (the smaller of absolute and scene-node distance: getCameraPos'
// space is not proven, F32; the wrong one is off by the floating-origin shift), and whether it's the player's character
static bool SafeLodIn(GameWorld* world, Rig& r, float& dist, float& absD, float& nodeD, bool& squad)
{
    __try
    {
        const Ogre::Vector3 cam = world->getCameraPos();
        absD = (cam - r.ch->getPosition()).length();
        AppearanceBase* ap = r.ch->getAppearance();
        nodeD = (ap && ap->getSceneNode()) ? (cam - ap->getSceneNode()->_getDerivedPosition()).length() : absD;
        dist = absD < nodeD ? absD : nodeD;
        squad = r.ch->isPlayerCharacter();
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static unsigned long long s_lodLogT = 0;
static int s_lodDistLogs = 0;
static void LodFrame(GameWorld* world, float realDt, float leafMs)
{
    const size_t n = s_rigs.size() < (size_t)leaf::lod::MAX_CHARS ? s_rigs.size() : (size_t)leaf::lod::MAX_CHARS;
    if (!g_settings.lod || g_settings.lodUncap)
    {
        for (size_t i = 0; i < s_rigs.size(); ++i) s_rigs[i]->lodTier = leaf::lod::TIER_FULL;
        return;
    }
    leaf::lod::Params lp;
    lp.maxSimulated = g_settings.lodMaxChars;
    lp.fullDist = g_settings.lodFullM * 10.0f; lp.hz30Dist = g_settings.lod30M * 10.0f;   // world units: 10 per metre
    lp.hz15Dist = g_settings.lod15M * 10.0f; lp.drawDist = g_settings.lodDrawM * 10.0f;
    lp.budgetMs = g_settings.lodBudgetMs;
    const float now = LeafNow();
    leaf::lod::BudgetFeed(s_lod, lp, leafMs, now, realDt);
    // the minute's true average and peak for the LOD line (the smoothed s_lod.ms is only the last ~1 s)
    static double s_minSum = 0.0; static long s_minN = 0; static float s_minPeak = 0.0f;
    if (leaf::lod::Fin(leafMs) && leafMs >= 0.0f && leafMs < 10000.0f) { s_minSum += leafMs; ++s_minN; if (leafMs > s_minPeak) s_minPeak = leafMs; }
    leaf::lod::CharIn in[leaf::lod::MAX_CHARS]; int tiers[leaf::lod::MAX_CHARS];
    for (size_t i = 0; i < n; ++i)
    {
        Rig& r = *s_rigs[i];
        float d = -1.0f, absD = -1.0f, nodeD = -1.0f; bool squad = false;
        if (!SafeLodIn(world, r, d, absD, nodeD, squad)) d = -1.0f;   // a bad distance -> TIER_NONE, counted
        in[i].id = (unsigned int)(uintptr_t)r.ch; in[i].dist = d; in[i].onScreen = true;   // on-screen test not proven yet: distance only
        in[i].playerSquad = squad; in[i].hasLeaf = true;
        in[i].particles = (r.chain.Count() > 0 ? r.chain.Count() : BEAD_COUNT + 1) + (r.cape.ent ? r.cape.Particles() : 0);
        if (s_lodDistLogs < 6 && absD >= 0.0f && fabsf(absD - nodeD) > 50.0f)
        {   // falsifier for the camera space: which distance was used, and how far apart the two are
            ++s_lodDistLogs;
            char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "LOD: camera distance %.0f units from getPosition, %.0f from the node - using %.0f", absD, nodeD, d);
            RLog(b);
        }
    }
    leaf::lod::Decide(s_lod, lp, in, (int)n, now, tiers);
    for (size_t i = 0; i < s_rigs.size(); ++i)
    {
        Rig& r = *s_rigs[i];
        r.lodTier = i < n ? tiers[i] : leaf::lod::TIER_NONE;
        if (r.lodTier != r.lastTier && r.tierLogs < 6)
        {
            ++r.tierLogs;
            char nm[64]; if (!ReadKenshiStringMember(r.ch, OFF_RootObjectBase_displayName, nm, sizeof(nm))) strcpy_s(nm, "?");
            char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "LOD '%s': %s -> %s (%.0f m)", nm, leaf::lod::TierName(r.lastTier), leaf::lod::TierName(r.lodTier), i < n ? in[i].dist / 10.0f : -1.0f);
            RLog(b);
        }
        r.lastTier = r.lodTier;
    }
    const unsigned long long t = GetTickCount64();
    if (t - s_lodLogT >= 60000)
    {
        s_lodLogT = t;
        int sim = 0; for (size_t i = 0; i < s_rigs.size(); ++i) if (leaf::lod::Simulated(s_rigs[i]->lodTier)) ++sim;
        const leaf::lod::Counters& c = s_lod.c;
        char b[600]; _snprintf_s(b, sizeof(b), _TRUNCATE,
            "LOD (60 s): %d of %d wearers simulated, cap %d (budget %d), LEAF %.2f ms/frame (minute avg %.2f, peak %.2f over %ld frames); counters: capCount %ld, capParticles %ld, capBudget %ld, held %ld, badDist %ld, overflow %ld, budget -%ld/+%ld, reset re-pins %ld, unplaced hides %ld, far re-hides %ld, cloth speed-capped frames %ld (cap %.1fx)",
            sim, (int)s_rigs.size(), lp.maxSimulated, s_lod.budgetCap, s_lod.ms, s_minN ? (float)(s_minSum / s_minN) : 0.0f, s_minPeak, s_minN,
            c.capCount, c.capParticles, c.capBudget, c.held, c.badDist, c.overflow, c.budgetDown, c.budgetUp, s_resetRepins, s_unplacedHides, s_farReHides, s_clothCappedFrames, g_settings.clothSpeedCap);
        s_minSum = 0.0; s_minN = 0; s_minPeak = 0.0f;
        RLog(b);
        std::string rl = "state rules (session): ";
        bool any = false;
        for (int k = 1; k < leaf::attach::R_COUNT; ++k)
            if (s_ruleFired[k]) { char e[64]; _snprintf_s(e, sizeof(e), _TRUNCATE, "%s%s %ld", any ? ", " : "", leaf::attach::RuleName(k), s_ruleFired[k]); rl += e; any = true; }
        if (!any) rl += "none fired";
        if (s_stateReadFaults) { char e[64]; _snprintf_s(e, sizeof(e), _TRUNCATE, "; %ld state read faults", s_stateReadFaults); rl += e; }
        RLog(rl.c_str());
        char ib[200]; _snprintf_s(ib, sizeof(ib), _TRUNCATE, "inertia (session, Inertia=%d, %.2f s): %ld snaps faded, %ld too big, %ld reset storms, %ld junk",
            g_settings.inertia ? 1 : 0, g_settings.inertiaTime, s_blendStarted, s_blendBig, s_blendStorm, s_blendBad);
        RLog(ib);
    }
}

// ---- Radiant fallback hide (1.0, user vote 2026-11-04 "in 1.0"). With the fallback .mod the Radiant item carries Kenshi's
// own simple chain (okranite_chain3b.phs), so players without LEAF see beads; with LEAF that chain must be hidden wherever
// LEAF draws its own beads. Every 0.5 s: list Ogre's entities through OgreMain's EXPORTED getMovableObjectIterator (Kenshi's
// Ogre returns a VectorIterator over a std::vector, not a map: read as {begin, current, end} pointers, checked), keep the
// three chain meshes, and hide (entity only, never a node: the Light of Okran hangs on the medallion actor's node) those
// whose NEAREST Radiant wearer within RADIANT_HIDE_DIST is LEAF-drawn. Only entities found in THIS scan are touched (no
// stale pointers). Every hide / unhide / re-show is logged (first 20).
typedef void* (*MovIterFn)(Ogre::SceneManager* sm, void* ret, const std::string* type);
typedef Ogre::SceneNode* (*ParentSceneNodeFn)(const Ogre::MovableObject* mo);
static MovIterFn s_movIter = NULL; static ParentSceneNodeFn s_parentSN = NULL;   // visibility: ResolveVisibility()
static int s_radiantResolved = 0;   // 0 not tried, 1 ok, -1 missing (rule off, logged)
static bool s_radiantDead = false;
static unsigned long long s_radiantT = 0;
static int s_radiantLogs = 0, s_radiantDistLogs = 0;
static long s_radiantHidden = 0, s_radiantShown = 0, s_radiantReshows = 0;
static std::vector<Ogre::Entity*> s_radiantHiddenEnts;   // hidden by us at the last scan (compared only, never dereferenced)
static Ogre::SceneManager* s_radiantSM = NULL;            // the scene manager of the last scan (fast re-hide)
static long s_radiantFastMain = 0, s_radiantFastPost = 0, s_radiantFastLogged = 0; static unsigned long long s_radiantFastLogT = 0;
static const float RADIANT_HIDE_DIST = 25.0f;            // world units (~2.5 m); nearest distances are logged to measure it
// sticky rule (2026-11-09, deck BD1 fail at 5x: Kenshi's PhysX chain fell behind and was shown lying on the ground): a piece
// hidden for a wearer stays hidden while that wearer is LEAF-drawn and within this distance (world units, ~300 m: well past
// the LOD tiers, a sanity cap only)
static const float RADIANT_STICKY_DIST = 3000.0f;
static const unsigned long long RADIANT_GRACE_MS = 3000;   // a wearer LEAF stopped drawing this recently keeps its pieces hidden
static long s_radiantGrace = 0, s_radiantKeptOwner = 0, s_radiantPausedScans = 0;
static std::vector<std::pair<Ogre::Entity*, const void*> > s_radiantOwners;   // piece -> wearer key (compared only, never dereferenced)
static long s_radiantStickyHolds = 0, s_radiantReleased = 0; static int s_radiantStickyLogs = 0, s_radiantReleaseLogs = 0;
static bool ResolveRadiant()
{
    if (s_radiantResolved) return s_radiantResolved > 0;
    HMODULE ogre = GetModuleHandleA("OgreMain_x64.dll");
    if (ogre)
    {
        s_movIter = (MovIterFn)GetProcAddress(ogre, "?getMovableObjectIterator@SceneManager@Ogre@@UEAA?AV?$VectorIterator@V?$vector@PEAVMovableObject@Ogre@@V?$STLAllocator@PEAVMovableObject@Ogre@@V?$CategorisedAllocPolicy@$0A@@2@@2@@std@@@2@AEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@@Z");
        s_parentSN = (ParentSceneNodeFn)GetProcAddress(ogre, "?getParentSceneNode@MovableObject@Ogre@@QEBAPEAVSceneNode@2@XZ");
    }
    s_radiantResolved = (s_movIter && s_parentSN && ResolveVisibility()) ? 1 : -1;
    if (s_radiantResolved < 0) RErr("Radiant hide: OgreMain exports not found - Kenshi's fallback chain stays visible");
    return s_radiantResolved > 0;
}
// ---- render-queue hide (2026-11-06, user screenshot 20:3x: "there's still 2 beads"). setVisible(false) is undone by Kenshi
// every frame (about 105,000 re-shows in one session), and after LEAF's last hook, so the fallback chain was drawn anyway.
// Instead its entities are moved to render-queue group RQ_HIDE, and a RenderQueueListener (Ogre's own class: its vtable
// copied from OgreMain, only renderQueueStarted replaced, the slot found by comparing with the exported function) skips
// that group, shadows included. Everything is exported (Entity::setRenderQueueGroup, MovableObject::getRenderQueueGroup,
// SceneManager::addRenderQueueListener): no header offsets. Any missing piece -> the old setVisible path only (logged).
typedef void (*SetRqgFn)(Ogre::Entity*, unsigned char);
typedef unsigned char (*GetRqgFn)(const Ogre::MovableObject*);
typedef void (*AddRqlFn)(Ogre::SceneManager*, void*);
typedef void (*RqlCtorFn)(void*);
static SetRqgFn s_setRqg = NULL; static GetRqgFn s_getRqg = NULL; static AddRqlFn s_addRql = NULL;
static int s_rqState = 0;                 // 0 not tried, 1 ready, -1 off
static const unsigned char RQ_HIDE = 1;   // an early group nothing of Kenshi's uses (the log lists the groups seen)
static void* s_rqVtbl[16]; static void* s_rqObj[4] = { 0 }; static Ogre::SceneManager* s_rqSM = NULL;
static long s_rqSkips = 0, s_rqCalls = 0, s_rqMoved = 0, s_rqRestored = 0, s_rqReset = 0; static unsigned int s_rqSeen[8] = { 0 };
static std::vector<std::pair<Ogre::Entity*, unsigned char> > s_rqOrig;   // entity -> its group before (compared only)
static void RqStarted(void* self, void* rq, unsigned char id, const std::string& inv, bool& skip)
{
    (void)self; (void)rq; (void)inv;
    ++s_rqCalls; s_rqSeen[id >> 5] |= 1u << (id & 31);
    if (id == RQ_HIDE) { skip = true; ++s_rqSkips; }
}
static bool RqResolveInner(Ogre::SceneManager* sm)
{
    HMODULE ogre = GetModuleHandleA("OgreMain_x64.dll"); if (!ogre) return false;
    s_setRqg = (SetRqgFn)GetProcAddress(ogre, "?setRenderQueueGroup@Entity@Ogre@@UEAAXE@Z");
    s_getRqg = (GetRqgFn)GetProcAddress(ogre, "?getRenderQueueGroup@MovableObject@Ogre@@QEBAEXZ");
    s_addRql = (AddRqlFn)GetProcAddress(ogre, "?addRenderQueueListener@SceneManager@Ogre@@UEAAXPEAVRenderQueueListener@2@@Z");
    RqlCtorFn ctor = (RqlCtorFn)GetProcAddress(ogre, "??0RenderQueueListener@Ogre@@QEAA@XZ");
    void** vt = (void**)GetProcAddress(ogre, "??_7RenderQueueListener@Ogre@@6B@");
    void* started = (void*)GetProcAddress(ogre, "?renderQueueStarted@RenderQueueListener@Ogre@@UEAAXPEAVRenderQueue@2@EAEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@AEA_N@Z");
    if (!s_setRqg || !s_getRqg || !s_addRql || !ctor || !vt || !started) { RErr("Radiant hide: render-queue exports missing - setVisible path only"); return false; }
    int slot = -1, n = 0;
    for (int i = 0; i < 16; ++i)
    {
        MEMORY_BASIC_INFORMATION mi;
        if (!VirtualQuery(vt[i], &mi, sizeof(mi)) || mi.State != MEM_COMMIT || !(mi.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE | PAGE_EXECUTE_READWRITE))) break;
        if (vt[i] == started && slot < 0) slot = i;
        ++n;
    }
    if (slot < 0 || n < 2) { char b[160]; _snprintf_s(b, sizeof(b), _TRUNCATE, "Radiant hide: renderQueueStarted not found in Ogre's RenderQueueListener vtable (%d slots) - setVisible path only", n); RErr(b); return false; }
    for (int i = 0; i < 16; ++i) s_rqVtbl[i] = i < n ? vt[i] : NULL;
    s_rqVtbl[slot] = (void*)&RqStarted;
    ctor(s_rqObj);
    s_rqObj[0] = (void*)s_rqVtbl;
    s_addRql(sm, s_rqObj); s_rqSM = sm;
    char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "Radiant hide: render-queue hide ready (listener on the scene manager; renderQueueStarted at vtable slot %d of %d; Kenshi's chain goes to group %d, which is skipped)", slot, n, (int)RQ_HIDE);
    RLog(b);
    return true;
}
static bool RqReady(Ogre::SceneManager* sm)
{
    if (s_rqState < 0 || !sm) return false;
    if (s_rqState == 0) { bool ok = false; __try { ok = RqResolveInner(sm); } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; RErr("Radiant hide: FAULT setting up the render-queue hide - setVisible path only"); } s_rqState = ok ? 1 : -1; return ok; }
    if (sm != s_rqSM)
    {   // another scene manager (new game / load): register there too
        __try { s_addRql(sm, s_rqObj); s_rqSM = sm; RLog("Radiant hide: render-queue listener added to a new scene manager"); }
        __except (EXCEPTION_EXECUTE_HANDLER) { s_rqState = -1; RErr("Radiant hide: FAULT adding the listener to a new scene manager - setVisible path only"); return false; }
    }
    return true;
}
static void RqHide(Ogre::Entity* e)
{
    if (s_rqState <= 0 || !e) return;
    __try
    {
        const unsigned char g = s_getRqg(e);
        if (g == RQ_HIDE) return;
        bool have = false;
        for (size_t i = 0; i < s_rqOrig.size(); ++i) if (s_rqOrig[i].first == e) { s_rqOrig[i].second = g; have = true; ++s_rqReset; break; }
        if (!have && s_rqOrig.size() < 256) s_rqOrig.push_back(std::make_pair(e, g));
        s_setRqg(e, RQ_HIDE); ++s_rqMoved;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { s_rqState = -1; RErr("Radiant hide: FAULT moving a chain piece's render group - setVisible path only"); }
}
static void RqRestore(Ogre::Entity* e)
{
    if (s_rqState <= 0 || !e) return;
    for (size_t i = 0; i < s_rqOrig.size(); ++i)
        if (s_rqOrig[i].first == e)
        {
            __try { if (s_getRqg(e) == RQ_HIDE) { s_setRqg(e, s_rqOrig[i].second); ++s_rqRestored; } } __except (EXCEPTION_EXECUTE_HANDLER) { s_rqState = -1; }
            s_rqOrig.erase(s_rqOrig.begin() + i); return;
        }
}
// ---- visibility-flags hide (2026-11-13, user screenshot 17:4x, deck BD2: paused at 5x, Kenshi's chain hung in the air beside
// Beep although the log of that minute shows all three of its pieces held, re-hidden and their render group "skipped" 650
// times a second). While paused Kenshi shows the pieces again AFTER LEAF's last hook, and the group skip does not stop the
// draw. Ogre's MovableObject::isVisible() also wants (visibility flags & the scene manager's mask) != 0, so the pieces'
// flags are set to 0: a test Kenshi's setVisible(true) cannot undo. Falsifier, in the log: "set back by Kenshi" counts up
// (Kenshi rewrites the flags too), or the paused dump shows a piece with flags 0 while the user still sees it.
static std::vector<std::pair<Ogre::Entity*, unsigned int> > s_vfOrig;   // entity -> its flags before (compared only)
static long s_vfMasked = 0, s_vfRestored = 0, s_vfReset = 0; static bool s_vfOff = false;
static void VfHide(Ogre::Entity* e)
{
    if (s_vfOff || !e) return;
    __try
    {
        const unsigned int f = (unsigned int)e->getVisibilityFlags();
        if (f == 0) return;
        bool have = false;
        for (size_t i = 0; i < s_vfOrig.size(); ++i) if (s_vfOrig[i].first == e) { have = true; ++s_vfReset; break; }   // the first saved value stays
        if (!have) { if (s_vfOrig.size() >= 256) return; s_vfOrig.push_back(std::make_pair(e, f)); }
        e->setVisibilityFlags(0); ++s_vfMasked;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { s_vfOff = true; RErr("Radiant hide: FAULT masking a chain piece's visibility flags - that hide is off for this session"); }
}
static void VfRestore(Ogre::Entity* e)
{
    if (!e) return;
    for (size_t i = 0; i < s_vfOrig.size(); ++i)
        if (s_vfOrig[i].first == e)
        {
            __try { if (e->getVisibilityFlags() == 0) { e->setVisibilityFlags(s_vfOrig[i].second); ++s_vfRestored; } } __except (EXCEPTION_EXECUTE_HANDLER) { s_vfOff = true; }
            s_vfOrig.erase(s_vfOrig.begin() + i); return;
        }
}
static unsigned int RadiantFlagsOf(Ogre::Entity* e) { __try { return (unsigned int)e->getVisibilityFlags(); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0xDEADu; } }
static int RadiantGroupOf(Ogre::Entity* e) { if (s_rqState <= 0) return -1; __try { return (int)s_getRqg(e); } __except (EXCEPTION_EXECUTE_HANDLER) { return -2; } }
struct RadiantEnt { Ogre::Entity* e; float x, y, z; bool vis; char mesh[64]; };
static int RadiantListInner(Ogre::SceneManager* sm, RadiantEnt* out, int cap, long& total)
{
    void* buf[8] = { 0 };
    static const std::string type("Entity");
    s_movIter(sm, buf, &type);
    Ogre::MovableObject** b = (Ogre::MovableObject**)buf[0];
    Ogre::MovableObject** c = (Ogre::MovableObject**)buf[1];
    Ogre::MovableObject** e = (Ogre::MovableObject**)buf[2];
    if (!(b <= c && c <= e) || (e - b) > 200000) return -2;   // not the {begin, current, end} layout expected
    total = (long)(e - b);
    int n = 0;
    for (Ogre::MovableObject** it = c; it < e && n < cap; ++it)
    {
        Ogre::Entity* en = (Ogre::Entity*)*it;
        if (!en) continue;
        const std::string& mn = en->getMesh()->getName();
        if (!leaf::radiant::IsFallbackChainMesh(mn.c_str())) continue;
        Ogre::SceneNode* sn = s_parentSN(en);
        if (!sn) continue;
        const Ogre::Vector3 pp = sn->_getDerivedPosition();
        RadiantEnt& r = out[n++];
        r.e = en; r.x = pp.x; r.y = pp.y; r.z = pp.z; r.vis = s_getVisible(en);
        strncpy_s(r.mesh, sizeof(r.mesh), mn.c_str(), _TRUNCATE);
    }
    return n;
}
static int SafeRadiantList(Ogre::SceneManager* sm, RadiantEnt* out, int cap, long& total)
{
    __try { return RadiantListInner(sm, out, cap, total); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
static void RadiantSetVisible(Ogre::Entity* e, bool v) { __try { s_setVisible(e, v); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
static void RadiantHideFrame()
{
    if (!g_settings.radiantHide || s_radiantDead) return;
    const unsigned long long t = GetTickCount64();
    if (t - s_radiantT < 500) return;
    s_radiantT = t;
    if (s_rigs.empty() || !ResolveRadiant()) return;
    Ogre::SceneManager* sm = NULL;
    for (size_t i = 0; i < s_rigs.size() && !sm; ++i) sm = s_rigs[i]->sm;
    if (!sm) return;
    s_radiantSM = sm;
    static RadiantEnt ents[64]; long total = 0;
    const int n = SafeRadiantList(sm, ents, 64, total);
    if (n < 0)
    {
        s_radiantDead = true;
        RErr(n == -2 ? "Radiant hide: Ogre's entity list has an unexpected layout - rule off for this session (Kenshi's chain stays visible)"
                     : "Radiant hide: FAULT while listing entities - rule off for this session (Kenshi's chain stays visible)");
        return;
    }
    leaf::radiant::Piece pc[64]; bool hide[64];
    leaf::radiant::Wearer wr[leaf::lod::MAX_CHARS]; Rig* wrRig[leaf::lod::MAX_CHARS]; int m = 0;
    for (size_t i = 0; i < s_rigs.size() && m < leaf::lod::MAX_CHARS; ++i)
    {
        Rig& r = *s_rigs[i];
        if (!r.haveHipAtStep && !r.haveHipNow) continue;
        // where the wearer IS: a frozen (LOD) wearer keeps walking while its hipAtStep stays where its beads last stepped
        const Ogre::Vector3 hp = r.haveHipNow ? r.hipNow : ToOgre(r.hipAtStep);
        wr[m].x = hp.x; wr[m].y = hp.y; wr[m].z = hp.z;
        // Grace (2026-11-13, BD3, user screenshot 19:5x: two of Kenshi's strands behind Beep, paused at 5x; this session's
        // log: 147 held pieces "shown again", every one "LEAF no longer draws its wearer", beside 85 "reset re-pins" and
        // 7 "unplaced hides"). At 5x a rig is not drawn for a moment (re-pin, not placed yet, a LOD flip): the piece was let
        // go, and Kenshi's chain trails further behind than RADIANT_HIDE_DIST, so it was never taken back. A wearer counts
        // as drawn until RADIANT_GRACE_MS after LEAF last drew it; every use of the grace is counted and logged.
        const bool drawnNow = !r.hidden && !r.nodes.empty() && !r.broken && r.lodTier >= leaf::lod::TIER_FROZEN;
        if (drawnNow) r.radDrawnT = t;
        const bool grace = !drawnNow && !r.broken && r.radDrawnT && t - r.radDrawnT <= RADIANT_GRACE_MS;
        if (grace) ++s_radiantGrace;
        wr[m].leafDrawn = drawnNow || grace;
        wr[m].key = r.ch; wrRig[m] = &r;
        ++m;
    }
    // LEAF's OWN medallion uses the same mesh as Kenshi's fallback chain (okr_chain_medallion.mesh): it is never a
    // fallback piece (user clip 2026-11-05 08.51: the Prayer necklace had no medallion - this rule had hidden it). Marked
    // "never touched"; one this rule hid before is shown again below (wasOurs && hidden).
    static int s_radiantOwnLogs = 0;
    for (int i = 0; i < n; ++i)
    {
        pc[i].x = ents[i].x; pc[i].y = ents[i].y; pc[i].z = ents[i].z; pc[i].mesh = ents[i].mesh; pc[i].onCharacterNode = false;
        pc[i].owner = NULL;   // the wearer it was hidden for at the last scan (pointer compare only)
        for (size_t k = 0; k < s_radiantOwners.size(); ++k) if (s_radiantOwners[k].first == ents[i].e) { pc[i].owner = s_radiantOwners[k].second; break; }
        for (size_t k = 0; k < s_rigs.size() && !pc[i].onCharacterNode; ++k)
        {
            const std::vector<Ogre::Entity*>& own = s_rigs[k]->ents;
            if (std::find(own.begin(), own.end(), ents[i].e) != own.end()) pc[i].onCharacterNode = true;
        }
        if (pc[i].onCharacterNode && s_radiantOwnLogs < 3) { ++s_radiantOwnLogs; RLog("Radiant hide: LEAF's own medallion left alone (same mesh as Kenshi's fallback chain)"); }
    }
    const void* owner[64]; bool sticky[64];
    leaf::radiant::DecideHideSticky(pc, n, wr, m, RADIANT_HIDE_DIST, RADIANT_STICKY_DIST, hide, owner, sticky);
    std::vector<std::pair<Ogre::Entity*, const void*> > owners;
    std::vector<Ogre::Entity*> now;
    for (int i = 0; i < n; ++i)
    {
        if (hide[i] && owner[i]) owners.push_back(std::make_pair(ents[i].e, owner[i]));
        else if (!hide[i] && pc[i].owner)
        {   // shown again, but still that wearer's: when LEAF draws the wearer again the sticky rule takes the piece back
            // wherever it trails (before, the wearer was forgotten here and only a piece within the hide distance came back)
            for (int j = 0; j < m; ++j) if (wr[j].key == pc[i].owner) { owners.push_back(std::make_pair(ents[i].e, pc[i].owner)); ++s_radiantKeptOwner; break; }
        }
        if (sticky[i])
        {   // every rule logs when it fires: how far behind its wearer Kenshi's chain piece was, and whose it is
            ++s_radiantStickyHolds;
            if (s_radiantStickyLogs < 8)
            {
                ++s_radiantStickyLogs;
                float d = -1.0f; char nm[64]; strcpy_s(nm, "?");
                for (int j = 0; j < m; ++j)
                    if (wr[j].key == owner[i])
                    {
                        const float dx = pc[i].x - wr[j].x, dy = pc[i].y - wr[j].y, dz = pc[i].z - wr[j].z; d = sqrtf(dx * dx + dy * dy + dz * dz);
                        if (!ReadKenshiStringMember(wrRig[j]->ch, OFF_RootObjectBase_displayName, nm, sizeof(nm))) strcpy_s(nm, "?");
                        break;
                    }
                char b[220]; _snprintf_s(b, sizeof(b), _TRUNCATE, "Radiant hide: chain piece '%s' %.0f units behind its wearer '%s' (limit %.0f) -> kept hidden (sticky; %ld so far)", ents[i].mesh, d, nm, RADIANT_HIDE_DIST, s_radiantStickyHolds);
                RLog(b);
            }
        }
        else if (!hide[i] && pc[i].owner && std::find(s_radiantHiddenEnts.begin(), s_radiantHiddenEnts.end(), ents[i].e) != s_radiantHiddenEnts.end())
        {   // a piece we held is shown again (counted once: a shown piece keeps its wearer since 2026-11-13): say why (its wearer not drawn any more, gone, or too far)
            ++s_radiantReleased;
            if (s_radiantReleaseLogs < 8)
            {
                ++s_radiantReleaseLogs;
                const char* why = "its wearer has no beads any more (item dropped / rig gone)";
                for (int j = 0; j < m; ++j) if (wr[j].key == pc[i].owner) { why = wr[j].leafDrawn ? "too far from its wearer, or another wearer LEAF doesn't draw is closer" : "LEAF no longer draws its wearer (far away / off)"; break; }
                char b[220]; _snprintf_s(b, sizeof(b), _TRUNCATE, "Radiant hide: chain piece '%s' shown again: %s (%ld so far)", ents[i].mesh, why, s_radiantReleased);
                RLog(b);
            }
        }
        if (s_radiantDistLogs < 8 && m > 0)   // 2026-11-06: before any wearer existed it logged -1.0 and spent its lines
        {   // measure the hide distance: how far is each chain piece from the nearest wearer's hang point?
            float bd = -1.0f;
            for (int j = 0; j < m; ++j) { const float dx = pc[i].x - wr[j].x, dy = pc[i].y - wr[j].y, dz = pc[i].z - wr[j].z; const float d = sqrtf(dx * dx + dy * dy + dz * dz); if (bd < 0 || d < bd) bd = d; }
            ++s_radiantDistLogs;
            char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "Radiant hide: chain piece '%s' %.1f units from the nearest wearer (limit %.0f) -> %s", ents[i].mesh, bd, RADIANT_HIDE_DIST, hide[i] ? "hide" : "keep");
            RLog(b);
        }
        const bool wasOurs = std::find(s_radiantHiddenEnts.begin(), s_radiantHiddenEnts.end(), ents[i].e) != s_radiantHiddenEnts.end();
        if (hide[i])
        {
            if (ents[i].vis)
            {
                RadiantSetVisible(ents[i].e, false);
                if (wasOurs) ++s_radiantReshows; else ++s_radiantHidden;
                if (s_radiantLogs < 20) { ++s_radiantLogs; RLog(wasOurs ? "Radiant hide: Kenshi showed a hidden chain piece again - hidden again" : "Radiant hide: Kenshi's fallback chain hidden (LEAF draws these beads)"); }
            }
            if (RqReady(sm)) RqHide(ents[i].e);   // render-queue group skipped (does not stop the draw while paused, 2026-11-13)
            VfHide(ents[i].e);                    // visibility flags 0: the hide Kenshi's setVisible cannot undo
            now.push_back(ents[i].e);
        }
        else if (wasOurs) { RqRestore(ents[i].e); VfRestore(ents[i].e); }
        if (!hide[i] && wasOurs && !ents[i].vis)
        {
            RadiantSetVisible(ents[i].e, true); ++s_radiantShown; RqRestore(ents[i].e); VfRestore(ents[i].e);
            if (s_radiantLogs < 20) { ++s_radiantLogs; RLog("Radiant hide: fallback chain shown again (LEAF no longer draws that wearer)"); }
        }
    }
    s_radiantHiddenEnts.swap(now);
    s_radiantOwners.swap(owners);
}

// Fast re-hide (user clip 2026-11-06 15.20: two strands - Kenshi's flailing physics chain next to LEAF's beads). Kenshi turns
// the hidden chain pieces visible again all the time ("hidden again" on every 0.5 s scan); the scan above only catches it
// twice a second, so Kenshi's chain showed almost every frame. Every frame (main loop AND right after posing, before
// drawing) the pieces hidden at the last scan are hidden again. Safety: a remembered pointer is used only while it is still
// in Ogre's own entity list this frame (pointer compare, never dereferenced before that) and still carries a fallback chain
// mesh, so an entity Kenshi destroyed (item dropped) is never touched. Counted per hook, logged every 10 s while it fires.
static int RadiantFastInner(Ogre::SceneManager* sm, Ogre::Entity* const* hid, int k)
{
    void* buf[8] = { 0 };
    static const std::string type("Entity");
    s_movIter(sm, buf, &type);
    Ogre::MovableObject** b = (Ogre::MovableObject**)buf[0];
    Ogre::MovableObject** c = (Ogre::MovableObject**)buf[1];
    Ogre::MovableObject** e = (Ogre::MovableObject**)buf[2];
    if (!(b <= c && c <= e) || (e - b) > 200000) return -2;
    int n = 0;
    for (Ogre::MovableObject** it = c; it < e; ++it)
    {
        Ogre::Entity* en = (Ogre::Entity*)*it;
        if (!en || !std::binary_search(hid, hid + k, en)) continue;
        if (!leaf::radiant::IsFallbackChainMesh(en->getMesh()->getName().c_str())) continue;   // address reused by another entity
        if (s_getVisible(en)) { s_setVisible(en, false); ++n; }
        if (s_rqState > 0 && s_getRqg(en) != RQ_HIDE) RqHide(en);
        if (!s_vfOff && en->getVisibilityFlags() != 0) VfHide(en);
    }
    return n;
}
static void RadiantFastRehide(bool post)
{
    if (!g_settings.radiantHide || s_radiantDead || s_radiantResolved <= 0 || !s_radiantSM || s_rigs.empty() || s_radiantHiddenEnts.empty()) return;
    Ogre::Entity* hid[64]; int k = 0;
    for (size_t i = 0; i < s_radiantHiddenEnts.size() && k < 64; ++i) hid[k++] = s_radiantHiddenEnts[i];
    std::sort(hid, hid + k);
    int n;
    __try { n = RadiantFastInner(s_radiantSM, hid, k); }
    __except (EXCEPTION_EXECUTE_HANDLER) { n = -1; }
    if (n < 0) { s_radiantDead = true; RErr(n == -2 ? "Radiant hide: fast re-hide saw an unexpected entity list - rule off for this session" : "Radiant hide: FAULT in the fast re-hide - rule off for this session (Kenshi's chain stays visible)"); return; }
    if (post) s_radiantFastPost += n; else s_radiantFastMain += n;
    const unsigned long long t = GetTickCount64();
    if (t - s_radiantFastLogT >= 10000)
    {
        s_radiantFastLogT = t;
        const long tot = s_radiantFastMain + s_radiantFastPost;
        if (tot != s_radiantFastLogged)
        {
            char b[220]; _snprintf_s(b, sizeof(b), _TRUNCATE, "Radiant hide: Kenshi showed its chain again %ld times so far, hidden again at once (main loop %ld, after posing %ld); %d piece(s) kept hidden; left behind but held (sticky) %ld, held pieces shown again %ld", tot, s_radiantFastMain, s_radiantFastPost, k, s_radiantStickyHolds, s_radiantReleased);
            RLog(b); s_radiantFastLogged = tot;
            if (s_rqState > 0)
            {
                char g[16]; int gn = 0; char gl[200]; gl[0] = 0;
                for (int id = 0; id < 256 && gn < 24; ++id) if (s_rqSeen[id >> 5] & (1u << (id & 31))) { _snprintf_s(g, sizeof(g), _TRUNCATE, "%s%d", gn ? "," : "", id); strncat_s(gl, sizeof(gl), g, _TRUNCATE); ++gn; }
                char b2[400]; _snprintf_s(b2, sizeof(b2), _TRUNCATE, "Radiant hide: render queue: group %d skipped %ld times (of %ld queue starts), pieces moved %ld, restored %ld, moved back by Kenshi %ld; groups seen: %s", (int)RQ_HIDE, s_rqSkips, s_rqCalls, s_rqMoved, s_rqRestored, s_rqReset, gl);
                RLog(b2);
            }
            char b3[240]; _snprintf_s(b3, sizeof(b3), _TRUNCATE, "Radiant hide: visibility flags: pieces masked %ld times, restored %ld, set back by Kenshi %ld%s | wearer grace used %ld, shown pieces that kept their wearer %ld, scans while paused %ld", s_vfMasked, s_vfRestored, s_vfReset, s_vfOff ? " (OFF after a fault)" : "", s_radiantGrace, s_radiantKeptOwner, s_radiantPausedScans);
            RLog(b3);
        }
    }
}
// Paused dump (2026-11-13, BD2): half a second into a pause, every fallback-chain entity in the scene with what each hide says
// about it, so a piece the user still sees can be named: one LEAF holds (then a hide fails) or one LEAF never took (then the
// rule that picks the pieces fails). First 6 pauses, at most 12 pieces each. Read-only.
static void RadiantPausedDump()
{
    static unsigned long long s_lastPausedT = 0, s_pauseStart = 0; static bool s_dumped = false; static int s_dumps = 0;
    const unsigned long long t = GetTickCount64();
    if (t - s_lastPausedT > 300) { s_pauseStart = t; s_dumped = false; }
    s_lastPausedT = t;
    if (s_dumped || s_dumps >= 12 || t - s_pauseStart < 1200) return;   // after the paused scan had two turns
    s_dumped = true;
    if (!g_settings.radiantHide || s_radiantDead || s_radiantResolved <= 0 || !s_radiantSM || s_rigs.empty()) return;
    static RadiantEnt ents[64]; long total = 0;
    const int n = SafeRadiantList(s_radiantSM, ents, 64, total);
    if (n < 0) return;
    int shown = 0, held = 0, loose = 0; bool counted = false;
    for (int i = 0; i < n; ++i)
    {
        const bool ours = std::find(s_radiantHiddenEnts.begin(), s_radiantHiddenEnts.end(), ents[i].e) != s_radiantHiddenEnts.end();
        bool own = false;
        for (size_t k = 0; k < s_rigs.size() && !own; ++k) own = std::find(s_rigs[k]->ents.begin(), s_rigs[k]->ents.end(), ents[i].e) != s_rigs[k]->ents.end();
        if (own) continue;
        if (ours) { ++held; continue; }
        // a piece LEAF does not hold: its nearest wearer, and the nearest wearer LEAF draws (within 600 units = on screen)
        float bd = -1.0f, dd = -1.0f; const Rig* br = NULL;
        for (size_t k = 0; k < s_rigs.size(); ++k)
        {
            const Rig& r = *s_rigs[k];
            if (!r.haveHipAtStep && !r.haveHipNow) continue;
            const Ogre::Vector3 hp = r.haveHipNow ? r.hipNow : ToOgre(r.hipAtStep);
            const float dx = ents[i].x - hp.x, dy = ents[i].y - hp.y, dz = ents[i].z - hp.z; const float d = sqrtf(dx * dx + dy * dy + dz * dz);
            if (bd < 0 || d < bd) { bd = d; br = &r; }
            if (!r.hidden && !r.nodes.empty() && !r.broken && r.lodTier >= leaf::lod::TIER_FROZEN && (dd < 0 || d < dd)) dd = d;
        }
        if (!(dd >= 0 && dd <= 600.0f)) continue;   // nobody LEAF draws is near it: Kenshi's chain is the intended fallback there
        ++loose;
        if (!counted) { counted = true; ++s_dumps; }
        if (shown++ >= 9) continue;
        bool knows = false;
        for (size_t k = 0; k < s_radiantOwners.size(); ++k) if (s_radiantOwners[k].first == ents[i].e) { knows = true; break; }
        char nm[64]; strcpy_s(nm, "?");
        if (br && !ReadKenshiStringMember(br->ch, OFF_RootObjectBase_displayName, nm, sizeof(nm))) strcpy_s(nm, "?");
        char b[400]; _snprintf_s(b, sizeof(b), _TRUNCATE,
            "Radiant hide: paused dump %d: '%s' NOT held, visible %d, flags 0x%X; nearest wearer '%s' %.0f units (kind %d, LOD tier %d, hidden %d, placed %d, broken %d, last drawn %ld ms ago); nearest wearer LEAF draws %.0f units; wearer remembered %d",
            s_dumps, ents[i].mesh, ents[i].vis ? 1 : 0, RadiantFlagsOf(ents[i].e), nm, bd, br ? br->kind : -1, br ? (int)br->lodTier : -1, br ? (int)br->hidden : -1, br ? (int)br->placed : -1, br ? (int)br->broken : -1,
            br && br->radDrawnT ? (long)(t - br->radDrawnT) : -1L, dd, knows ? 1 : 0);
        RLog(b);
    }
    if (loose)
    {
        char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "Radiant hide: paused dump %d: %d Kenshi chain piece(s) NOT held near a wearer LEAF draws, %d held (limit of the hide distance %.0f)", s_dumps, loose, held, RADIANT_HIDE_DIST);
        RLog(b);
    }
}

// the floating-origin offset from the first character with a scene node (SEH: any fault keeps last frame's value)
static void SceneToAbsInner(GameWorld* world)
{
    typedef ogre_unordered_set<Character*>::type CharSet;
    const CharSet& chars = world->getCharacterUpdateList();
    int tries = 0;
    for (CharSet::const_iterator it = chars.begin(); it != chars.end() && tries < 8; ++it, ++tries)
    {
        Character* c = *it; if (!c) continue;
        AppearanceBase* ap = c->getAppearance(); if (!ap || !ap->getSceneNode()) continue;
        s_sceneToAbs = c->getPosition() - ap->getSceneNode()->_getDerivedPosition();
        s_haveSceneToAbs = true;
        return;
    }
}
static void SafeSceneToAbs(GameWorld* world)
{
    __try { if (world) SceneToAbsInner(world); }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
}

} // namespace leaf (reopened below)
// ------------------------------------------------------------ post-pose hook (F32, 2026-11-05)
// LEAF's main loop (mainLoop_GPUSensitiveStuff) runs BEFORE Kenshi poses the skeletons (in _cullPhase01), so the necklace
// was placed on last frame's pose while the body drew this frame's: at a run the beads shook against the chest (user clips
// 16.44, 1x speed only). Ogre calls framePostAnimationUpdates right after posing, before drawing. There LEAF re-places the
// necklace on the FRESH pose (same offsets from the bare home spots) and measures how far the body moved after its own read
// (the falsifier: ~0 = no lag, ~one frame's step = the main loop is a frame behind).
// The vtable must match Kenshi's Ogre::FrameListener (F32): [0] frameStarted [1] frameRenderingQueued
// [2] framePostAnimationUpdates [3] frameEnded [4] destructor. KenshiLib's header lacks slot 2, so it isn't used.
namespace
{
    class LeafPostPose
    {
    public:
        virtual bool frameStarted(const void*) { return true; }
        virtual bool frameRenderingQueued(const void*) { return true; }
        virtual void framePostAnimationUpdates();
        virtual bool frameEnded(const void*) { return true; }
        virtual ~LeafPostPose() {}
    };
}
namespace leaf
{
    static LeafPostPose s_postPose;
    static bool  s_postPoseOn = false, s_postPoseTried = false;
    static DWORD s_mainThread = 0;
    static long  s_ppCalls = 0, s_ppOffThread = 0, s_ppFaults = 0;

    static void PostPoseRig(Rig& r)
    {
        const int N = leaf::necklace::N;
        AppearanceBase* ap = r.ch->getAppearance();
        Ogre::SceneNode* cn = ap ? ap->getSceneNode() : NULL;
        if (!cn || !r.space || (int)r.nodes.size() < N - 1) return;
        for (int k = 0; k < 4; ++k) if (!r.bones.neckSkin[k]) return;
        if (!ResolveBindPose()) return;
        ModelToWorld m;
        m.p = cn->_getDerivedPositionUpdated(); m.q = cn->_getDerivedOrientationUpdated(); m.s = cn->_getDerivedScaleUpdated();
        V3 home[leaf::necklace::N];
        for (int i = 0; i < N; ++i)
        {
            const Ogre::Vector3 bp(leaf::necklace::BIND[i][0], leaf::necklace::BIND[i][1], leaf::necklace::BIND[i][2]);
            Ogre::Vector3 mp(0, 0, 0); float ws = 0.0f;
            for (int k = 0; k < 4; ++k)
                if (leaf::necklace::W[i][k] > 0.0f) { mp += SkinPoint(r.bones.neckSkin[k], bp) * leaf::necklace::W[i][k]; ws += leaf::necklace::W[i][k]; }
            if (!(ws > 0.01f)) return;
            home[i] = ToV3(m(mp / ws));
            if (!leaf::Chain::Finite(home[i])) return;
        }
        Ogre::OldBone* sp2 = r.bones.neckSkin[0];
        const Ogre::Quaternion Q = m.q * sp2->_getDerivedOrientation();
        const Ogre::Vector3 spP = r.space->_getDerivedPositionUpdated();
        const Ogre::Quaternion spQi = r.space->_getDerivedOrientationUpdated().Inverse();
        const Ogre::Vector3 spS = r.space->_getDerivedScaleUpdated();
        for (int i = 1; i < N - 1; ++i)
        {
            const Ogre::Vector3 w = ToOgre(home[i]) + Q * ToOgre(r.nk.delta[i]);
            Ogre::SceneNode* nd = r.nodes[i - 1];
            nd->setPosition((spQi * (w - spP)) / spS);
            nd->_getDerivedPositionUpdated();   // this draw uses it: the scene graph was updated before posing
        }
        const int mid = N / 2;
        const V3 midHome = (home[mid - 1] + home[mid]) * 0.5f;
        Ogre::SceneNode* med = r.nodes[r.nBeads];
        med->setPosition((spQi * (ToOgre(midHome) + Q * ToOgre(r.nk.medDelta) - spP)) / spS);
        med->setOrientation(spQi * (Q * r.nk.medQ));
        med->_getDerivedPositionUpdated();

        if (r.nk.hookFrame == s_lodFrame) return;   // scores once per frame (Ogre poses once per camera pass)
        r.nk.hookFrame = s_lodFrame; ++r.nk.hookFrames;
        const float wpm = r.nk.wpm > 0 ? r.nk.wpm : 1.0f;
        if (r.nk.drawFrame == s_lodFrame)
        {   // the falsifier: the body's move between LEAF's read and the draw
            r.nk.sumNodeLag  += (m.p - r.nk.leafNodeP).length() / wpm;
            r.nk.sumSpineLag += (m(sp2->_getDerivedPosition()) - r.nk.leafSpineP).length() / wpm;
            r.nk.sumStep     += r.nk.haveHookNode ? (m.p - r.nk.lastHookNodeP).length() / wpm : 0.0f;
            if (r.nk.haveHookNode)
            {   // how uneven the body's per-frame step is: mean |step - last step| against the mean step
                const double st = (m.p - r.nk.lastHookNodeP).length() / wpm;
                if (r.nk.stepLast >= 0) { r.nk.sumUneven += fabs(st - r.nk.stepLast); r.nk.sumStepAbs += st; ++r.nk.nUneven; }
                r.nk.stepLast = st;
            }
            if (r.nk.haveHookNode) ++r.nk.nLag;
        }
        r.nk.lastHookNodeP = m.p; r.nk.haveHookNode = true;
        // the shake score: the medallion's jerk against the chest, now (re-placed) and as the main loop alone placed it
        const V3 nowL = r.nk.medDelta;
        const V3 oldL = ToV3(Q.Inverse() * (r.nk.medWorldOld - ToOgre(midHome)));
        if (r.nk.jHave >= 2)
        {
            const float jn = Len(nowL - r.nk.jNew[0] * 2.0f + r.nk.jNew[1]) / wpm;
            const float jo = Len(oldL - r.nk.jOld[0] * 2.0f + r.nk.jOld[1]) / wpm;
            r.nk.sumJNew += jn; r.nk.sumJOld += jo; ++r.nk.nJ;
            if (jn > r.nk.maxJNew) r.nk.maxJNew = jn;
            if (jo > r.nk.maxJOld) r.nk.maxJOld = jo;
        }
        r.nk.jNew[1] = r.nk.jNew[0]; r.nk.jNew[0] = nowL; r.nk.jOld[1] = r.nk.jOld[0]; r.nk.jOld[0] = oldL;
        if (r.nk.jHave < 2) ++r.nk.jHave;
    }
    static void PostPoseAll()
    {
        RadiantFastRehide(true);   // last chance before drawing (fast re-hide, 2026-11-06)
        for (size_t i = 0; i < s_rigs.size(); ++i)
        {
            Rig& r = *s_rigs[i];
            // audit A3 (2026-11-05, MEM50-CPP): only rigs the main loop updated THIS frame (s_lodFrame does not move while
            // paused, so a paused frame keeps its rigs); a rig left over from an earlier frame may hold a freed character
            if (r.kind == BEADS_PRAYER && r.nk.drawValid && r.nk.drawFrame == s_lodFrame && !r.hidden && !r.broken) PostPoseRig(r);
        }
    }
    static void SafePostPoseAll()
    {
        __try { PostPoseAll(); }
        __except (EXCEPTION_EXECUTE_HANDLER) { if (s_ppFaults++ < 5) RErr("post-pose hook: FAULT (ignored; the main loop's placement stays)"); }
    }
    // Every 5 s per necklace wearer: the falsifier (did the body move after LEAF read it?), the shake score (old placement vs
    // the re-placed one, the same run), the gap score and the rule counters. The run tests read these.
    static long s_ppCallsAtLog = 0;
    static void PrayerProbeLog(Rig& r)
    {
        const unsigned long long now = GetTickCount64();
        if (r.nk.lastLog == 0) { r.nk.lastLog = now; r.nk.clampsAtLog = r.chain.TargetClamps(); return; }
        if (now - r.nk.lastLog < 5000) return;
        const double secs = (now - r.nk.lastLog) / 1000.0;
        if (r.nk.logs < 200)
        {
            ++r.nk.logs;
            char nm[64]; if (!ReadKenshiStringMember(r.ch, OFF_RootObjectBase_displayName, nm, sizeof(nm))) strcpy_s(nm, "?");
            const double nl = r.nk.nLag > 0 ? r.nk.nLag : 1, nj = r.nk.nJ > 0 ? r.nk.nJ : 1;
            char b[700];
            _snprintf_s(b, sizeof(b), _TRUNCATE,
                "Prayer probe '%s' (%.1f s): body moved %.3f / Spine2 %.3f units AFTER LEAF read them (one frame's step %.3f; %d frames) | "
                "shake (medallion jerk vs the chest, units/frame^2): old placement mean %.4f max %.3f, re-placed mean %.4f max %.3f (%d frames) | "
                "gap over the coat (lower V): mean %.3f min %.3f units (%d) | snap clamps %ld | hook %s, %.1f calls/frame, %ld frames, off-thread %ld, faults %ld | PrayerCarry %.2f PostPose %d",
                nm, secs, r.nk.sumNodeLag / nl, r.nk.sumSpineLag / nl, r.nk.sumStep / nl, r.nk.nLag,
                r.nk.sumJOld / nj, r.nk.maxJOld, r.nk.sumJNew / nj, r.nk.maxJNew, r.nk.nJ,
                r.nk.gapN ? r.nk.gapSum / r.nk.gapN : 0.0, r.nk.gapN ? r.nk.gapMin : 0.0f, r.nk.gapN,
                r.chain.TargetClamps() - r.nk.clampsAtLog,
                s_postPoseOn ? "on" : "OFF", r.nk.hookFrames > 0 ? (double)(s_ppCalls - s_ppCallsAtLog) / (double)r.nk.hookFrames : 0.0,
                r.nk.hookFrames, s_ppOffThread, s_ppFaults, g_settings.prayerCarry, (int)g_settings.postPose);
            RLog(b);
            const Rig::NeckProbe::Jit& jc = r.nk.jit[0]; const Rig::NeckProbe::Jit& js = r.nk.jit[1];
            const double nc = jc.n > 0 ? jc.n : 1, ns = js.n > 0 ? js.n : 1;
            _snprintf_s(b, sizeof(b), _TRUNCATE,
                "Prayer flicker '%s': chain d2 %.4f d3 %.4f (ratio %.2f) max %.3f spikes %ld | spring d2 %.4f d3 %.4f (ratio %.2f) max %.3f spikes %ld, soft pushes %ld, resets %ld | %d frames | body step unevenness %.2f (mean |step change| / mean step) | shown: %s (PrayerModel %d, %.1f Hz, damping %.2f, inertia %.2f)",
                nm, jc.s2 / nc, jc.s3 / nc, jc.s2 > 0 ? jc.s3 / jc.s2 : 0.0, jc.mx2, jc.spikes,
                js.s2 / ns, js.s3 / ns, js.s2 > 0 ? js.s3 / js.s2 : 0.0, js.mx2, js.spikes, r.nk.spring.softPushes, r.nk.spring.resets, jc.n,
                r.nk.sumStepAbs > 1e-6 ? r.nk.sumUneven / r.nk.sumStepAbs : 0.0,
                g_settings.prayerModel == 2 ? "springs" : "chain", g_settings.prayerModel, g_settings.prayerFreq, g_settings.prayerDamp, g_settings.prayerInertia);
            RLog(b);
        }
        for (int k = 0; k < 2; ++k) { Rig::NeckProbe::Jit& j = r.nk.jit[k]; j.s2 = j.s3 = 0; j.mx2 = 0; j.spikes = 0; j.n = 0; }
        r.nk.spring.softPushes = 0; r.nk.sumUneven = r.nk.sumStepAbs = 0; r.nk.nUneven = 0;
        r.nk.lastLog = now; r.nk.clampsAtLog = r.chain.TargetClamps(); s_ppCallsAtLog = s_ppCalls;
        r.nk.sumNodeLag = r.nk.sumSpineLag = r.nk.sumStep = 0; r.nk.nLag = 0; r.nk.hookFrames = 0;
        r.nk.sumJNew = r.nk.sumJOld = 0; r.nk.maxJNew = r.nk.maxJOld = 0; r.nk.nJ = 0;
        r.nk.gapSum = 0; r.nk.gapMin = 1e9f; r.nk.gapN = 0;
    }
    // Registered once, from the main loop (Root::addFrameListener, exported). PostPose=0 in LEAF.ini skips the work.
    static void InstallPostPose()
    {
        if (s_postPoseTried) return;
        s_postPoseTried = true;
        s_mainThread = GetCurrentThreadId();
        HMODULE og = GetModuleHandleA("OgreMain_x64.dll");
        typedef void* (*RootPtrFn)();
        typedef void (*AddListenerFn)(void* root, void* listener);
        RootPtrFn rootPtr = og ? (RootPtrFn)GetProcAddress(og, "?getSingletonPtr@Root@Ogre@@SAPEAV12@XZ") : NULL;
        AddListenerFn add = og ? (AddListenerFn)GetProcAddress(og, "?addFrameListener@Root@Ogre@@QEAAXPEAVFrameListener@2@@Z") : NULL;
        void* root = rootPtr ? rootPtr() : NULL;
        if (!root || !add) { RErr("post-pose hook: Ogre Root or addFrameListener not found - beads placed by the main loop only"); return; }
        add(root, &s_postPose);
        s_postPoseOn = true;
        RLog("post-pose hook: registered (Ogre FrameListener, framePostAnimationUpdates in slot 2, F32) - the necklace is re-placed on this frame's pose");
    }
}
void LeafPostPose::framePostAnimationUpdates()
{
    ++leaf::s_ppCalls;
    if (!leaf::g_settings.enabled || !leaf::g_settings.postPose) return;
    LEAF_STAGE("post-pose hook (necklace re-place)");
    if (GetCurrentThreadId() != leaf::s_mainThread) { if (leaf::s_ppOffThread++ < 3) leaf::RErr("post-pose hook: called off the main thread - skipped (beads stay on the main loop's placement)"); return; }
    leaf::SafePostPoseAll();
}
namespace leaf
{

void Rig_FrameUpdate(GameWorld* world, float realDt)
{
    LEAF_STAGE("rig frame");
    { static bool once = false; if (!once) { once = true; LogSessionInfo(); } }
    SafeMemWatch(world, realDt);   // runs even with LEAF disabled, so A/B runs are comparable
    if (!g_settings.enabled)
    {
        for (size_t i = 0; i < s_rigs.size(); ++i) if (s_rigs[i]->kind == BEADS_PRAYER) SafeShowPrayerWorn(*s_rigs[i]);
        while (!s_rigs.empty()) RemoveRig(s_rigs.size() - 1, true);
        ClothOnLoading();
        GraveyardTick();
        return;
    }
    unsigned long long now = GetTickCount64();
    if (now - s_lastRigScan >= RIG_SCAN_INTERVAL_MS)
    {
        s_lastRigScan = now;
        LEAF_STAGE("scan wearers");
        if (SafeScanWearers(world) < 0 && s_rigFaults++ < 5) RErr("fault while scanning wearers");
    }
    else { LEAF_STAGE("per-frame wearer check"); if (SafeDropGoneWearers(world) < 0 && s_rigFaults++ < 5) RErr("fault in the per-frame wearer check"); }

    s_world = world;
    { LEAF_STAGE("install post-pose hook"); InstallPostPose(); }       // once: Ogre's post-pose hook (F32)
    { LEAF_STAGE("wind"); SafeSceneToAbs(world); WindProbe(world); StormTick(realDt); }   // SceneToAbs before anything reads the wind this frame
    {   // AutoClothRoute=bones: this frame's simulated seconds (0 = paused) and the finished rig jobs, before the copies
        float sp = world->isPaused() ? 0.0f : world->getFrameSpeedMultiplier();
        if (!(sp > 0)) sp = 0; if (sp > 10) sp = 10;
        LEAF_STAGE("auto-cloth bones frame");
        acbp::Frame(realDt * sp);
    }
    {   // the chest spring's seconds this frame (0 = paused), like the bone route's
        float sp = world->isPaused() ? 0.0f : world->getFrameSpeedMultiplier();
        if (!(sp > 0)) sp = 0; if (sp > 10) sp = 10;
        s_chestDt = realDt * sp;
    }
    { LEAF_STAGE("garment copies frame"); ClothFrame(world); }   // auto-cloth step 2 test (ClothScan): dots on the loose parts of the squad's gear
    if (world->isPaused())
    {   // paused: nothing moves, but Kenshi shows its rigid necklace again unless it is hidden every frame (clips 20.46)
        {   // ... and its Radiant chain too (user clip 2026-11-13 15:27, deck BD1: paused at 5x, two chain pieces hung ~15 units
            // behind Beep; at 5x Kenshi's PhysX chain trails its wearer, and the re-hide below this block never ran while paused)
            LEAF_STAGE("Radiant hide (paused)");
            static long s_pausedRehides = 0; static int s_pausedRehideLogs = 0;
            const long before = s_radiantFastMain;
            { const unsigned long long t0 = s_radiantT; RadiantHideFrame(); if (s_radiantT != t0) ++s_radiantPausedScans; }
            RadiantFastRehide(false);
            RadiantPausedDump();
            if (s_radiantFastMain > before)
            {
                s_pausedRehides += s_radiantFastMain - before;
                if (s_pausedRehideLogs < 6 && (s_pausedRehides == s_radiantFastMain - before || s_pausedRehides > 200L * (s_pausedRehideLogs + 1)))
                {
                    ++s_pausedRehideLogs;
                    char b[160]; _snprintf_s(b, sizeof(b), _TRUNCATE, "Radiant hide: Kenshi showed its chain while PAUSED, hidden again (%ld times so far)", s_pausedRehides);
                    RLog(b);
                }
            }
        }
        for (size_t i = 0; i < s_rigs.size(); ++i)
        {
            if (s_rigs[i]->kind == BEADS_PRAYER && g_settings.prayerHideWorn && !s_rigs[i]->hidden) SafeHidePrayerWornPaused(*s_rigs[i]);
            SafeSyncWornCape(*s_rigs[i], s_rigs[i]->broken);
        }
        return;
    }
    float speed = world->getFrameSpeedMultiplier();
    if (!(speed > 0)) return;
    if (speed > 10) speed = 10;
    float dt = realDt * speed;
    s_clothScale = (g_settings.clothSpeedCap > 0.0f && speed > g_settings.clothSpeedCap) ? g_settings.clothSpeedCap / speed : 1.0f;
    if (s_clothScale < 1.0f) ++s_clothCappedFrames;
    s_clock += dt;
    s_clockD += dt;

    ++s_lodFrame;
    static float s_lastLeafMs = 0.0f;
    { LEAF_STAGE("LOD tiers"); LodFrame(world, realDt, s_lastLeafMs); }   // 1.0 item 1: tiers for this frame (last frame's LEAF time feeds the budget)
    LARGE_INTEGER q0, q1, qf; QueryPerformanceCounter(&q0);
    for (size_t i = 0; i < s_rigs.size(); ++i)
    {
        LEAF_STAGE2("bead/cape update (rig index)", i);
        if (SafeUpdateRig(*s_rigs[i], dt) < 0)
        {
            s_rigs[i]->broken = true;          // removed at the next scan
            if (s_rigFaults++ < 5) RErr("fault while updating a chain - it will be removed");
        }
        else if (s_rigs[i]->kind == BEADS_PRAYER) PrayerProbeLog(*s_rigs[i]);
        SafeSyncWornCape(*s_rigs[i], s_rigs[i]->broken);   // the worn cloth item: hidden only while LEAF's rig shows
    }
    { LEAF_STAGE("Radiant hide"); RadiantHideFrame(); RadiantFastRehide(false); }
    // the meter: bead + cape updates AND the Radiant hiding pass (2026-11-07: it now times all of LEAF's per-frame work here)
    QueryPerformanceCounter(&q1); QueryPerformanceFrequency(&qf);
    s_lastLeafMs = qf.QuadPart > 0 ? (float)((q1.QuadPart - q0.QuadPart) * 1000.0 / (double)qf.QuadPart) : 0.0f;
}
} // namespace leaf

#else  // !OKB_CHAIN_ENABLED

namespace leaf
{
    void Rig_Init()
    {
        ErrorLog("[LEAF] chain: DISABLED - this DLL was not built with the VS2010 (v100) toolset. "
                 "Set Platform Toolset to v100 and rebuild to enable the swinging chain.");
    }
    void Cloth_OnDeactivate(AppearanceBase*) {}
    int  Cloth_MovingNow(int, char* out, int n) { if (out && n > 0) out[0] = 0; return 0; }
    void Rig_InstallAnimCacheFix() {}
    void Rig_OnLoading() {}
    void Rig_FrameUpdate(GameWorld*, float) {}
    bool Rig_TakeCompareMessage(char*, int) { return false; }
}

#endif
