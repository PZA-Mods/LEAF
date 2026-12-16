// Settings.h - LEAF user settings (LEAF.ini next to the DLL; the LEAF window, Shift+O by default, re-reads it). Author: PZA. Part of LEAF (GPLv3 or later).
#pragma once
#include <string.h>   // strcpy_s (rigged cape file names)

namespace leaf
{
    struct Settings
    {
        bool  enabled;        // master switch (live)
        float drag;           // 0..0.9 per 1/60 s - how quickly swinging dies down (live)
        float windScale;      // 0..3.2 - multiplier on the game's local wind: WindPct (0..2) or the Liveliness row, times the Wind preset (0 / 0.5 / 1 / 1.6) (live; fuzz_settings 2026-11-07)
        int   windSource;     // 1 = Kenshi's real wind direction (default, user 2026-11-04), 0 = LEAF's old invented sweep (live)
        float windGusts;      // gentle gusts around the average: 0.15 = +-15 % (0..0.5, live)
        float gravityScale;   // 0.5..2 (live)
        bool  legCollision;   // beads collide with thighs (live)
        bool  groundCollision;// beads stay above terrain (live)
        float thighRadius;    // collision capsule radius, model units (live)
        bool  debugLog;       // extra log lines
        bool  testFlap;       // cloth step 0: hang a skinned test flap on bead wearers (new rigs only)
        bool  vertexWaveTest; // F92 (2026-11-03): flap D, own mesh loaded with a DYNAMIC vertex buffer, vertices rewritten each frame (new rigs only)
        bool  layoutCheck;    // F77 guard (2026-11-02): refuse a LEAF skinned mesh that lacks an input its shader needs
        bool  testCape;       // C1 (2026-11-01): a simulated test cape (grid of cloth bones) on bead wearers (new rigs only)
        // C1 tuning (live; CapeMaterial needs a new rig)
        int   capeMaterial;   // 0 = Skinned clone + black dye mask, 1 = Character clone + black skin mask, 2 = Character clone as in the first build (control)
        float capeDrag;       // 0..0.3 velocity removed per 1/60 s (air resistance)
        float capeInertia;    // 0..1 share of the body's move carried into the cloth
        float capeBend;       // 0..1 bend stiffness (heavier, smoother folds)
        float capeShear;      // < 0 = as stiff as stretch (C1); else 0..1 for the diagonal links: low = cloth, high = rubber mat (2026-11-02)
        float capeDamp;       // 0..1 internal damping of folds (relative velocity between neighbours); 0 = off (C1)
        float capeMaxTwist;   // degrees the hem may turn against the shoulders (anti-twist, 2026-11-03); 0 = off
        float capeFlutter;    // 0..1 flutter wave along the cloth (GridCloth), grows with wind push or own speed (2026-11-15); 0 = off
        float capeFlutterHz;  // flutter frequency at a run's airspeed (scales with it)
        float stripFlutter;   // strips (tassels, straps, rags, head tails) flutter across the wind, x airspeed squared (2026-11-22); 0 = off
        float capeFlutterGain; // x the flutter push on the cape route (GridCloth flutterGain); the bone route keeps 1 (its grids open a seam)
        int   clothRecord;      // 0 off, 1 on: the cloth flight recorder (src/ClothRecorder.h) keeps the last ClothRecordSeconds per rigged copy
        int   clothRecordSeconds; // ring length (5..60 s)
        int   clothRecordEvery;   // 0 = dump only on a guard trip; N = also dump every N s (offline / Oracle runs: whole sessions)
        int   clothRecordMax;     // at most this many copies recorded at once (memory: ~2 KB per frame per copy)
        float capeGravity;    // 0.2..3 x real gravity
        bool  capeLimits;     // no flipping above the shoulders, nothing far in front of them
        float capeBack;       // model units the cape top sits behind the shoulder joints
        float capePackBack;   // extra model units behind when a backpack is worn
        float capeOverArmour; // BODY capes: model units every cell is pushed out over body armour (the mesh fits the bare body); the minimum
        bool  capePack;       // CapePack (2026-11-10, user): the cape rides over the backpack (pushed back + collides with it); off = ignores it
        float capeOverMargin; // CapeOverMargin: model units added to the MEASURED coat thickness (hull fit torso - bare torso)
        float capeOverTop;    // CapeOverTop: share of the armour push the top (pinned) row gets, 0..1 (was 0.6 fixed)
        float capeOverMax;    // CapeOverMax: the most the cloth is pushed out over body armour, whatever the armour measures (thick armour made the poncho a tent)
        float capeYokeMax;    // CapeYokeMax: the most armour the yoke inflate assumes
        float capeHoldWind;   // CapeHoldWind: the cape push at which the back panel's shape hold is halved (0 = the hold ignores the wind)
        float capeYokeMin;    // CapeYokeMin: the armour thickness the yoke inflate assumes at least when body armour is worn (the torso measure misses collars and shoulder pads)
        float capeYoke;       // CapeYoke: strength of the yoke inflate over worn armour (the cape parts skinned to body bones), 0 = off, 1 = default
        bool  capeWornMaterial;   // a leaf.json cloth rig takes the worn item's materials (texture + dye); 0 = LEAF's own cape material
        bool  capeChildNode;  // cape on an identity child of the character node, not the node itself (portrait-safe, F125)
        bool  capeSkipAnim;   // A/B (invisible cape, 2026-11-01): Ogre's skip-animation flag on the cape (F48/F49 recipe)
        bool  capeInvalidate; // A/B: force the world-matrix rebuild each frame (F58 poison of +0x30C)
        bool  capeWeapons; bool capeWeaponGuess;    // a collider for weapons in the "back" / "hip" slots (Kenshi's two weapon slots)
        float capeWeaponLen;  // model units along the weapon (guess until measured)
        float capeWeaponRad;  // model units
        float capeCompare[4]; int capeCompareN;   // CapeCompare=1.8,2.5,3.5: side-by-side test, each cape wearer gets the next value (0 = off)
        bool  capeHeal;       // F77 repair attempt: re-set the cape's material / re-evaluate skinning when the draw state looks wrong (logged)
        // rigged capes (2026-11-06, CapeRig.h): which cape a test wearer gets (new rigs only). The default is the C1 test cape.
        char  capeYokeArmour[160];   // CapeYokeArmour: the yoke inflate is used only over these body armours (comma list, part of the mesh name; empty = every armour). 2026-11-13: on everyone else the poncho ballooned
        char  testCapeMesh[96];    // TestCapeMesh: any .mesh whose skeleton has a LEAF_cloth_<name>_r<row>_c<col> grid
        char  testCapeRig[48];     // TestCapeRig: the grid name to prefer ("" = the first valid grid)
        char  capeDiffuse[96], capeNormal[96], capeColor[96];   // CapeDiffuse / CapeNormal / CapeColor: textures for the cape's
                                                                // Skinned clone ("" = Kenshi's Tiling_Cloth, black.dds dye mask)
        float capeHold;            // CapeHold: shape hold toward the modelled drape, 0..1 per 1/60 s; < 0 = auto (0 back cape, 0.05 body-anchored rig)
        // rigged-cape strands (LEAF_chain_ on a cape, Streamer.h, 2026-11-06; live): CapeStrandMass = tip mass vs link 01 (1..10),
        // CapeStrandAirDrag (0..20 /s), CapeStrandGravity (x the cape gravity, 0..3), CapeStrandMaxBend / CapeStrandRootBend (deg),
        // CapeStrandStretch (0..0.5 over the bind link length), CapeStrandDamp (0..0.95 per 1/60 s, relative to the pin)
        float strandMass, strandAirDrag, strandGravity, strandMaxBend, strandRootBend, strandStretch, strandDamp, strandHang;   // CapeStrandHang: 0..1 root direction toward straight down
        float capeFrontHold, capeFrontLeash, capeBackLeash, strandHold, strandHoldBody;   // strands' hold toward riding the anchor: limb-anchored (CapeStrandHold) / torso-anchored, e.g. the hood (CapeStrandHoldBody)   // body-anchored front panels: hold (0..1 per 1/60 s), leash to the drape (model units, < 0 off); back grids' leash
        float capeWind;       // the cape's wind response x the beads' wind (a cape is a sail; 2026-11-01: 'heavy unless Dramatic + High')
        float liveWeight, liveDrag;   // Liveliness factors for cloth (row / Normal; 1 at Normal and with raw values)
        bool  showColliders;  // debug: draw the body collision capsules as spheres (live)
        bool  hullProbe;      // debug: log what Kenshi's vertex lookups give (body hull test 1)
        float hullPercentile; // HullFit: which percentile of armour-vertex distances is the radius (0.5..0.9, live)
        bool  showHullPoints; // debug: dots at a sample of the fitted armour vertices (live)
        int   beadLayer;      // layers: 0 skin, 1 belt (under body armour), 2 over armour (default), 3 outermost (live)
        bool  meshFileProbe;  // auto-cloth spike: log a CPU copy of each worn mesh file, once per mesh
        bool  hideTest;       // auto-cloth step 4 test: hide the worn body armour for 10 s on each toggle-on (live)
        bool  clothScan;      // auto-cloth step 2 test: dots on the loose parts of the squad's worn gear (live)
        bool  clothCopy;      // auto-cloth steps 3+4 test: LEAF draws its own copy of each loose garment and hides the original (live)
        bool  clothCopyBeside; // ClothCopy test view: the copy stands beside the character, the original stays (live)
        bool  devFakeMismatch; // dev (ini only, no MCM): pretend OgreMain and the D3D11 render system are unknown builds, to prove the build guard (review T1)
        bool  clothWobble;     // ClothCopy test (route A, F51): the copy uses a cloned mesh and its hem waves (vertex writes); new copies only
        int   clothWobbleMode; // 1 = the old sine wobble, 2 = the vertex route (F95: rest-pose write-back)
        bool  vertexClothSim;  // ClothWobbleMode=2: 1 = real cloth (ClothNet + looseness rules, AutoClothVertex.cpp), 0 = the F95 test push downwind
        float vertexClothHz;   // ClothWobbleMode=2 cloth: 0 = simulate + write every frame, else at most this often (e.g. 30)
        float vertexClothWind; // ClothWobbleMode=2 cloth: wind strength x this (1 = the beads' wind)
        bool  clothCopyShare;  // unused: sharing the worn item's skeleton crashed the game (F44)
        // Auto-cloth, BONE route (LEAF 1.0 item 8, src/AutoClothBones.*; needs ClothCopy=1 + ClothCopyMethod=1). New copies only.
        // On first wear LEAF generates a cloth-bone rig for the garment (cached in the cache/autorig folder inside mods/LEAF), draws the copy from
        // the rigged mesh and drives its cloth bones. A garment that gets a rig never also gets the vertex route (ClothWobbleMode=2).
        int   autoClothRoute;  // AutoClothRoute=bones|off (1|0; default off)
        float autoRigFrom;     // AutoRigFrom: loose only below pelvis + this (model units; 0 = the generator's default; capes like 5)
        float autoRigCell;     // AutoRigCell: wanted spacing of cloth bones (model units, 10 = 1 m; default 2)
        float autoRigHold;     // AutoRigHold: shape hold for fully loose bones, 0..1 per 1/60 s (F97; default 0.01, the Dustcoat's 1%; -1 = off)
        float autoRigWind;     // AutoRigWind: x the beads' wind push (default 1)
        float autoRigWeight;   // AutoRigWeight: x real gravity (default 0.90, the user's sandbox Dustcoat), x Liveliness weight
        float autoRigDrag;     // AutoRigDrag: air drag per 1/60 s (default 0.09 = the Dustcoat's swing damping 30%), x Liveliness drag
        float autoRigStretch;  // AutoRigStretch: tether, longest a cloth row may get vs rest (default 1.15)
        int   autoRigHoldMode; // AutoRigHoldMode: 1 = hold only (default since 2026-11-14 20:40), 0 = (1-L) + hold*L per bone (AutoClothTuning.h)
        bool  autoClothClass;  // AutoClothClass=1 (default): feel by armour class (AutoClothTuning.h): heavy / plate never bend, medium firmer, cloth livelier
        // Pack sway (src/PackSway.h; needs ClothCopy=1 + ClothCopyMethod=1): rigid backpacks tilt and bob on a damped spring
        bool  packSway;        // PackSway=1 (default on)
        float packSwayPct;     // PackSwayPct: strength, % of the physical push (default 100; 0 = still)
        float packSwayHz;      // PackSwayHz: spring frequency (default 2.2; lower = heavier, lazier pack)
        float packSwayDamp;    // PackSwayDamp: damping ratio (default 0.35; 1 = no overshoot)
        float packSwayMaxDeg;  // PackSwayMaxDeg: largest tilt in degrees (default 12; toward the body only 2)
        float packSwayBob;     // PackSwayBob: largest bounce up / down, model units (default 0.25)
        // Chest spring (src/ChestJiggle.h, user request 2026-11-15): the female skeleton's "L Boob" / "R Boob" bones (skinned on the
        // body and 31 vanilla female armours, never animated: F152) bounce on a damped spring. Nearest characters only.
        bool  chestSpring;     // ChestSpring=1 (default on)
        bool  chestByArmour;   // ChestByArmour=1 (default on, PARA 2026-12-10): chest armour class scales the spring (medium half, heavy / plate still)
        float chestPct;        // ChestSpringPct: strength, % of the physical push (default 100; 0 = still)
        float chestHz;         // ChestSpringHz: spring frequency (default 3.2; lower = softer, slower)
        float chestDamp;       // ChestSpringDamp: damping ratio (default 0.22; higher = settles sooner)
        float chestMaxUp;      // ChestSpringMaxUp: largest bounce up / down, model units (default 0.22 = 2.2 cm)
        float chestMaxSide;    // ChestSpringMaxSide: largest sideways / outward sway (default 0.25)
        float chestMaxIn;      // ChestSpringMaxIn: largest push into the ribcage (default 0.15; was a fixed 0.04 = 4 mm: inward
                               // motion stopped dead while outward travelled, "weird motion", W4 2026-11-16)
        bool  packStraps;      // PackStraps=1 (default on): a soft pack's strap tassels swing on their own (needs AutoClothRoute=bones; 2026-11-15)
        bool  clothOverPacks;  // ClothOverPacks=1 (default on, 2026-11-17): auto-cloth rides over a worn backpack (its bag as colliders)
        bool  clothOverWeapons; // ClothOverWeapons=1 (default on, 2026-11-17): auto-cloth rides over weapons in the back / hip slots
        bool  headTails;       // HeadTails=1 (default on): the tails of a headband, hachigane, bandana or turban swing (HeadTails.h; needs AutoClothRoute=bones; 2026-11-16)
        // LEAF 1.0 items 1 + 5 (user votes 2026-11-04; src/WindModel.h, src/LodPolicy.h, src/AttachState.h)
        bool  apparentWind;    // ApparentWind=1: beads feel the air of their wearer's own motion (trail ~7 deg at a run); the cape keeps wind only
        float beadAirDrag;     // BeadAirDrag (1/s, 0.3): how strongly beads follow the air
        bool  stateRules;      // StateRules=1: AttachState (resets on teleport / outfit change / resume, reset-storm guard, KO/bed/dead reads)
        bool  lod;             // Lod=1: nearest LodMaxChars wearers simulated, the rest at 30/15 Hz, frozen or hidden by distance
        bool  lodUncap;        // LodUncap=0 (default off): remove the simulation cap on how many characters are scanned & simulated
        int   clothMaxChars;   // ClothMaxChars (6, 1..64): configurable cap on how many characters get auto-cloth scanned
        int   lodMaxChars;     // LodMaxChars (10, user vote: "make it configurable by hardware")
        float lodFullM, lod30M, lod15M, lodDrawM;   // LodFullM / Lod30M / Lod15M / LodDrawM: tier distances in metres (25/50/90/150)
        bool  prayerBeads;     // PrayerBeads=1 (test, off by default): LEAF also draws the Okranite Prayer Beads, from the neck
        bool  prayerHideWorn;  // PrayerHideWorn=1 (default): hide Kenshi's rigid necklace while LEAF draws the swinging one
        float prayerLift;      // PrayerLift (0.15 model units): extra lift over clothing (none on bare skin)
        bool  inertia;         // Inertia (1): fade a solver's snap (reset, teleport guard, model switch) out over InertiaTime instead of jumping (Inertia.h)
        float inertiaTime;     // InertiaTime (0.2 s)
        bool  stormBoost;      // StormBoost (1): extra wind in sand / dust storms, scaled by the weather's strength (StormBoost.h); the LEAF window's Storm wind button
        int   stormBoostPct;   // 100..500: StormBoostPct (250), the boost at a full-strength storm in percent of the game's wind
        bool  faultLog;        // FaultLog (1): LEAF-faults.log next to LEAF.dll, hard faults with LEAF on the stack or a LEAF stage label (FaultLog.h, F124)
        int   faultLogMax;     // 1..1000: FaultLogMax (20), entries per session; the same fault address is written once
        bool  faultLogAbort;   // FaultLogAbort (1): also log abort() (Ogre's animation-thread abort, F34), then hand over to the previous handler; read at startup
        bool  postPose;        // PostPose (1): re-place the necklace in Ogre's post-pose hook on this frame's pose (F32); 0 = the main loop's placement only (A/B)
        int   prayerModel;     // PrayerModel (2): 1 = the chain (links + clamps), 2 = springs to the home spots (NecklaceShape.h Spring); both are simulated and scored
        float prayerFreq;      // PrayerFreq (2.0 Hz): the spring model's sway frequency
        float prayerDamp;      // PrayerDamp (0.35): the spring model's damping ratio (1 = no overshoot)
        float prayerInertia;   // PrayerInertia (0.15): the spring model's share of the chest's SMOOTHED acceleration (it is glued to the chest, so frame-to-frame unevenness never reaches it)
        float prayerCarry;     // PrayerCarry (0.85): share of the chest's own motion the necklace rides with (1 = glued, 0 = all inertia); a steady run then adds no swing
        float prayerHang;      // PrayerHang (0): spring model: share of gravity's pull away from the chest when the chest leans (0 = pinned to the V as before)
        float prayerSoftMid;   // PrayerSoftMid (0): spring model: how much softer the middle of the V is than the pins (0..0.95)
        float prayerSwingMax;  // PrayerSwingMax (0.6 model units): spring model: how far the middle of the V may swing from its spot
        float prayerGap;       // PrayerGap (0.03 model units): the beads' margin over the coat surface measured in front of each bead
        float prayerWind;      // PrayerWind (0.1): the necklace's share of the bead wind (heavy stone beads on a chest barely move)
        float prayerHold;      // PrayerHold (6, 1/s): how strongly the necklace's beads return to their spot on the V; lower = more swing
        bool  radiantHide;     // RadiantHide=1: hide Kenshi's fallback Radiant chain where LEAF draws the beads (needs the fallback .mod)
        float lodBudgetMs;     // LodBudgetMs (2): LEAF's frame budget; over it, one fewer simulated wearer every 2 s; 0 = off
        float clothSpeedCap;   // ClothSpeedCap (1.5; user vote 2026-11-08, was 2): above this game speed the cape cloth gets at most this much simulated time per frame (runs a little slower than the game; 15 ponchos cost ~5x more at 5x, 2026-11-08); 0 = off
        int   autoRigMaxRigs;  // AutoRigMaxRigs: rigs generated / loaded per session (default 32)
        int   autoRigMaxCopies;// AutoRigMaxCopies: rigged copies alive at once (default 12)
        int   autoRigCacheMB;  // AutoRigCacheMB: size cap of the cache folder (default 64)
        int   clothCopyMethod; // ClothCopy: 0 share the body's skeleton (Kenshi's recipe), 1 own skeleton + skin match, 2 own skeleton + local values (live)
        float clothLoose;     // ClothScan: how far beyond the bare body counts as loose, below the hips (model units)
        bool  hullFit;        // experimental: size the body capsules from the worn armour meshes (body hull test 2, live)
        int   keyReload, keyMethod, keyCopy; // <HotkeyModifier>+<key> hotkeys (virtual-key codes, 0 = off): LEAF window, switch copy method 0/1, toggle ClothCopy
        int   keyModCtrl, keyModShift, keyModAlt; // HotkeyModifier (default Shift): exactly these must be held (2026-10-31: Ctrl clashed with Direct Control's camera and Kenshi's rotate)
        bool  hotkeyMessages; // hotkeys also show a message in game (GameWorld::showPlayerAMessage); the log line is always written
        bool  fixAnimCacheRace; // F56: serialise Ogre's lazy Animation::buildKeyFrameTimeList (vanilla worker-thread race, crash)
        int   liveliness;     // 0 custom (raw SwingDampingPct/WindPct/WeightPct), 1 Calm .. 5 Dramatic (sets drag, wind and weight together)
        int   windPreset;     // 0 Off, 1 Low, 2 Normal, 3 High: multiplies the wind
        unsigned int generation; // bumped on every reload so rigs pick up changes
        Settings() : enabled(true), drag(0.35f), windScale(0.80f), windSource(1), windGusts(0.15f), gravityScale(0.85f),   // tuned in game (2026-10-25)
                     legCollision(true), groundCollision(true), thighRadius(0.62f),
                     debugLog(false), testFlap(false), vertexWaveTest(false), layoutCheck(true), testCape(false), capeMaterial(0), capeDrag(0.03f), capeInertia(0.45f), capeBend(0.06f), capeShear(0.10f), capeDamp(0.10f), capeMaxTwist(45.0f), capeFlutter(0.35f), capeFlutterHz(2.5f), capeFlutterGain(5.0f), stripFlutter(0.8f), clothRecord(0), clothRecordSeconds(20), clothRecordEvery(0), clothRecordMax(6), capeGravity(0.85f), capeLimits(true), capeBack(0.9f), capePackBack(1.5f), capeOverArmour(0.35f), capePack(false), capeOverMargin(0.25f), capeOverTop(1.0f), capeHoldWind(70.0f), capeOverMax(0.70f), capeYokeMax(0.90f), capeYokeMin(0.8f), capeYoke(1.0f), capeWornMaterial(true), capeChildNode(true), capeSkipAnim(true), capeInvalidate(true), capeWeapons(true), capeWeaponGuess(false), capeWeaponLen(9.0f), capeWeaponRad(0.9f), capeWind(2.5f), capeCompareN(0), capeHeal(false), capeHold(-1.0f), strandMass(5.0f), strandAirDrag(1.0f), strandGravity(1.3f), strandMaxBend(20.0f), strandRootBend(50.0f), strandStretch(0.05f), strandDamp(0.08f), strandHang(0.5f), capeFrontHold(0.4f), capeFrontLeash(0.5f), capeBackLeash(-1.0f), strandHold(0.0f), strandHoldBody(0.15f), liveWeight(1.0f), liveDrag(1.0f), showColliders(false), hullProbe(false), hullFit(true), clothScan(false), clothCopy(true), clothCopyBeside(false), devFakeMismatch(false), clothWobble(false), clothWobbleMode(1), vertexClothSim(true), vertexClothHz(0.0f), vertexClothWind(1.0f), clothCopyShare(false), autoClothRoute(1), autoRigFrom(0.0f), autoRigCell(2.0f), autoRigHold(0.01f), autoRigWind(1.0f), autoRigWeight(0.90f), autoRigDrag(0.09f), autoRigStretch(1.15f), autoRigHoldMode(1), autoClothClass(true), packSway(true), packSwayPct(100.0f), packSwayHz(2.2f), packSwayDamp(0.35f), packSwayMaxDeg(12.0f), packSwayBob(0.25f), chestSpring(true), chestByArmour(true), chestPct(100.0f), chestHz(3.4f), chestDamp(0.32f), chestMaxUp(0.50f), chestMaxSide(0.25f), chestMaxIn(0.15f), packStraps(true), clothOverPacks(true), clothOverWeapons(true), headTails(true), apparentWind(true), beadAirDrag(0.3f), stateRules(true), lod(true), lodUncap(false), clothMaxChars(6), lodMaxChars(10), lodFullM(25.0f), lod30M(50.0f), lod15M(90.0f), lodDrawM(150.0f), lodBudgetMs(2.0f), clothSpeedCap(1.5f), radiantHide(true), prayerBeads(false), prayerHideWorn(true), prayerHold(6.0f), prayerLift(0.15f), prayerWind(0.1f), inertia(true), inertiaTime(0.2f), stormBoost(true), stormBoostPct(250), faultLog(true), faultLogMax(20), faultLogAbort(true), postPose(true), prayerModel(2), prayerFreq(2.0f), prayerDamp(0.35f), prayerInertia(0.15f), prayerCarry(0.85f), prayerHang(0.0f), prayerSoftMid(0.0f), prayerSwingMax(0.6f), prayerGap(0.03f), autoRigMaxRigs(32), autoRigMaxCopies(12), autoRigCacheMB(64), clothCopyMethod(1), clothLoose(0.90f), hideTest(false), meshFileProbe(true), beadLayer(2), hullPercentile(0.60f), showHullPoints(false), keyReload('O'), keyMethod('U'), keyCopy('N'), hotkeyMessages(true), keyModCtrl(0), keyModShift(1), keyModAlt(0), fixAnimCacheRace(true), liveliness(3), windPreset(2), generation(0)
        { strcpy_s(capeYokeArmour, "Drifter_Coat"); strcpy_s(testCapeMesh, "leaf_testcape.mesh"); testCapeRig[0] = 0; capeDiffuse[0] = 0; capeNormal[0] = 0; capeColor[0] = 0; }
    };

    extern Settings g_settings;
    const char* IniPath();            // full path of LEAF.ini (next to LEAF.dll)
    void SetIniPathForTools(const char* path);   // tools only (sandbox game mode): read this ini COPY instead
    void __cdecl LoadSettings();      // (re)reads LEAF.ini (hotkeys, and MCM when built with /p:LEAFMcm=1)
    void SetIniInt(const char* key, int value);   // writes one [LEAF] key (hotkeys); call LoadSettings after
    const char* LivelinessName(int level);        // "Custom", "Calm" .. "Dramatic"
    const char* WindName(int preset);             // "Off" .. "High"
}
