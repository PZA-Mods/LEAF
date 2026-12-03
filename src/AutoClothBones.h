// AutoClothBones.h - the BONE route of runtime auto-cloth (LEAF 1.0 item 8), everything that isn't Kenshi or Ogre.
// Author: PZA. Part of LEAF (GPLv3 or later).
//
// Route (AutoClothRoute=bones in LEAF.ini; the plugin glue is src/AutoClothBones.cpp):
//   1. first wear of a garment: the plugin reads the worn .mesh, the body's .skeleton and .mesh through Ogre's resource
//      system (main thread) and hands the bytes to RunJob() on LEAF's worker thread:
//        parse -> autorig::Generate (AutoRig.h) -> rigwrite (RigWriter.h: rigged .mesh + extended .skeleton, self-checked)
//        -> rigcache (RigCache.h: <Kenshi>\mods\LEAF\cache\autorig, size cap) + the drive data (RigDrive.h).
//      A cache hit skips generation: the drive data is read back and validated instead.
//   2. the plugin registers the cache folder as an Ogre resource location and builds the garment copy (method 1) from the
//      RIGGED mesh: its own skeleton = the body's bones (same order, same handles) + one bone per cloth bone.
//   3. every frame, Driver::Step: the body bones' skin matrices (copied from the body entity, like method 1) -> each cloth
//      bone's rest-follow place (autorig::RestFollow) -> GridCloth (with the F97 shape hold) / ChainSim in SCENE space
//      (so walking and turning carry inertia into the cloth) -> the cloth bones' skin matrices (autorig::ClothMatrices).
//      The plugin writes all of them into the copy's bone matrices (Entity +0x278) and lets Ogre build the GPU ones.
//
// Every rule counts when it fires (Counters, logged by the plugin). Caps: cloth bones per rig (rig limits), grids / chains
// (rig::MAX_RIGS), colliders (GridCloth::MAX_CAPS), per-step time measured.
// Tests: tests\test_autoclothbones.cpp (4 real garments: generate, cache miss -> store -> hit, drive data round trip, the
// driver under a walking / turning body), tests\fuzz\fuzz_rigdrive.cpp, tests\render\render_bonecloth.cpp (Kenshi's Ogre).
#pragma once
#include <string>
#include <vector>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "AutoRig.h"
#include "RigCache.h"
#include "RigWriter.h"
#include "RigDrive.h"
#include "MeshFile.h"
#include "SkeletonFile.h"
#include "GridCloth.h"
#include "ChainSim.h"
#include "AutoClothTuning.h"
#ifdef _WIN32
#include <windows.h>
#endif

namespace leaf { namespace acb {

enum { ROUTE_VERSION = 1, MAX_BODY_CAPS = 16, MAX_EXTRA_CAPS = 8 };   // body + extra = 24 = GridCloth::MAX_CAPS
// Extra colliders a caller adds to one driver (2026-11-17, LEAF on Meitou: cloth rides over a worn backpack and a weapon on the
// back): capsules in bind (model) space, carried by one body bone, like autorig::BagCap; applied to the grids AND the chains,
// after the body capsules. With none set the driver's numbers are exactly as before.
struct ExtraCap { int bone; V3 a, b; float r; ExtraCap() : bone(-1), r(0) {} };
static const float FIXED_STEP = 1.0f / 120.0f;   // game seconds per solver slice (= GridCloth's maxStep): stiffness no longer depends on the frame (2026-11-15)

inline double NowMs()
{
#ifdef _WIN32
    static LARGE_INTEGER f = { 0 };
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    return f.QuadPart ? (double)t.QuadPart * 1000.0 / (double)f.QuadPart : 0.0;
#else
    return 0.0;
#endif
}
inline std::string Fmt(const char* f, double a = 0, double b = 0, double c = 0, double d = 0)
{
    char buf[400]; _snprintf_s(buf, sizeof(buf), _TRUNCATE, f, a, b, c, d); return buf;
}

// ------------------------------------------------------------------ the job (worker thread)
struct Job
{
    std::string garmentFile;                  // the worn mesh's resource name (e.g. "Drifter_Coat.mesh")
    std::string garmentSkelName;              // the skeleton the worn mesh links (may be the body's, or empty)
    std::string bodySkelName;                 // the body's skeleton resource name
    std::vector<unsigned char> mesh, garmentSkel, bodySkel, bodyMesh;   // file bytes (garmentSkel / bodyMesh optional)
    autorig::Params P;
    std::string cacheDir; unsigned long long cacheCap;
    Job() : cacheCap(64ULL * 1024 * 1024) {}
};

struct Outcome
{
    int state;                                // 1 ready, 0 nothing to rig (the garment keeps its own weights), -1 failed
    std::string why;                          // for 0 / -1
    rigcache::Key key;
    std::string meshRes, skelRes;             // resource names of the rig (inside the cache folder)
    autorig::Skeleton body;                   // the body skeleton's bind pose (the driver's colliders and ground)
    autorig::Result drive;                    // validated drive data (bones, grids, chains, bodyBones)
    bool fromCache;
    double msParse, msGen, msWrite, msTotal;
    int remapped, droppedWeights;             // garment weights moved to the body skeleton by name / dropped (past the body)
    std::vector<std::string> log;             // every rule that fired (the plugin logs these on the main thread)
    Outcome() : state(-1), fromCache(false), msParse(0), msGen(0), msWrite(0), msTotal(0), remapped(0), droppedWeights(0) {}
};

inline std::string DrivePath(const std::string& dir, const rigcache::Key& k) { return dir + "\\" + k.stem + ".drive.leafrig.txt"; }

// the cache key: RigCache's (garment bytes + generator version + settings) plus the BODY: skeleton and mesh bytes. The
// garment name part gets a short body tag, so two races wearing the same garment keep two rigs (RigCache invalidates by
// the garment name prefix: without the tag they would evict each other on every store).
inline rigcache::Key RigKey(const Job& j)
{
    rigcache::Key k = rigcache::MakeKey(j.mesh.empty() ? (const void*)"" : (const void*)&j.mesh[0], j.mesh.size(), j.P, j.garmentFile);
    unsigned long long body = rigcache::Fnv(j.bodySkel.empty() ? (const void*)"" : (const void*)&j.bodySkel[0], j.bodySkel.size());
    body = rigcache::Fnv(j.bodyMesh.empty() ? (const void*)"" : (const void*)&j.bodyMesh[0], j.bodyMesh.size(), body);
    k.value = rigcache::Fnv(&body, sizeof(body), k.value);
    static const char* hx = "0123456789abcdef";
    k.hex.clear(); for (int i = 15; i >= 0; --i) k.hex += hx[(k.value >> (i * 4)) & 15];
    std::string tag; for (int i = 3; i >= 0; --i) tag += hx[(body >> (i * 4)) & 15];
    std::string g = k.garment; if (g.size() > 19) g = g.substr(0, 19);
    k.garment = g + "-" + tag;
    k.stem = k.garment + "_" + k.hex;
    return k;
}

// garment bytes -> autorig::Garment on the BODY skeleton: a garment that links its own skeleton gets its bones mapped to
// the body's by name (nearest ancestor the body has), weights past the body skeleton are dropped (renormalised)
inline bool BuildGarment(const Job& j, const autorig::Skeleton& body, autorig::Garment& g, std::vector<std::string>& log, int& remapped, int& dropped, std::string& err)
{
    MeshFileData md;
    if (j.mesh.empty() || !ParseMeshFile(&j.mesh[0], j.mesh.size(), md)) { err = "garment mesh unreadable" + (md.error.empty() ? std::string() : ": " + md.error); return false; }
    autorig::GarmentFrom(md, g);
    remapped = 0; dropped = 0;
    std::string link = md.skeleton.empty() ? j.garmentSkelName : md.skeleton;
    if (!link.empty() && _stricmp(link.c_str(), j.bodySkelName.c_str()) != 0)
    {
        SkeletonFileData gs;
        if (!j.garmentSkel.empty() && ParseSkeletonFile(&j.garmentSkel[0], j.garmentSkel.size(), gs))
        {
            std::vector<int> map(gs.bones.size(), -1); int extra = 0;
            for (size_t b = 0; b < gs.bones.size(); ++b)
            {
                int k = (int)b, f = -1, guard = 0;
                while (k >= 0 && k < (int)gs.bones.size() && f < 0 && guard++ < 256) { f = body.Find(gs.bones[k].name.c_str()); if (f < 0) k = gs.bones[k].parent; }
                if (k != (int)b) ++extra;
                map[b] = f;
            }
            for (size_t k = 0; k < g.bone.size(); ++k)
                if (g.bone[k] >= 0) { const int nb = g.bone[k] < (int)map.size() ? map[g.bone[k]] : -1; if (nb != g.bone[k]) ++remapped; g.bone[k] = nb; if (nb < 0) g.weight[k] = 0; }
            log.push_back("rule: the garment links its own skeleton " + link + Fmt(" (%.0f bones, %.0f not in the body): weights mapped to the body by bone name", (double)gs.bones.size(), extra));
        }
        else log.push_back("rule: the garment links " + link + " (not the body's " + j.bodySkelName + ") but it could not be read: its bone indices are taken as the body's");
    }
    for (size_t v = 0; v < g.N(); ++v)
    {
        float s = 0;
        for (int k = 0; k < autorig::IN_W; ++k)
        {
            int& b = g.bone[v * autorig::IN_W + k]; float& w = g.weight[v * autorig::IN_W + k];
            if (b >= (int)body.name.size()) { b = -1; w = 0; ++dropped; }
            if (b >= 0) s += w; else w = 0;
        }
        if (s > 0) for (int k = 0; k < autorig::IN_W; ++k) g.weight[v * autorig::IN_W + k] /= s;
    }
    if (dropped) log.push_back(Fmt("rule: %.0f weights on bones past the body skeleton dropped (F96)", dropped));
    return true;
}

inline void CacheLog(const char* line, void* user) { ((std::vector<std::string>*)user)->push_back(line); }

// The whole first-wear flow; pure (file system through fs). Never throws on bad input: state -1 + why.
inline void RunJob(const Job& j, rigcache::Fs& fs, Outcome& o)
{
    o = Outcome();
    const double t0 = NowMs();
    SkeletonFileData sd;
    if (j.bodySkel.empty() || !ParseSkeletonFile(&j.bodySkel[0], j.bodySkel.size(), sd)) { o.why = "body skeleton " + j.bodySkelName + " unreadable"; o.msTotal = NowMs() - t0; return; }
    autorig::Skeleton& sk = o.body; autorig::SkeletonFrom(sd, sk);
    autorig::Garment g; std::string err;
    if (!BuildGarment(j, sk, g, o.log, o.remapped, o.droppedWeights, err)) { o.why = err; o.msTotal = NowMs() - t0; return; }
    std::vector<V3> body;
    if (!j.bodyMesh.empty())
    {
        MeshFileData bd;
        if (ParseMeshFile(&j.bodyMesh[0], j.bodyMesh.size(), bd))
            for (size_t s = 0; s < bd.subs.size(); ++s) for (unsigned v = 0; v < bd.subs[s].vertexCount; ++v)
                body.push_back(V3(bd.subs[s].positions[v * 3], bd.subs[s].positions[v * 3 + 1], bd.subs[s].positions[v * 3 + 2]));
        else o.log.push_back("rule: body mesh unreadable: looseness measured to the capsules");
    }
    o.msParse = NowMs() - t0;
    o.key = RigKey(j);
    o.meshRes = o.key.stem + ".mesh"; o.skelRes = rigcache::Cache::SkeletonLink(o.key);
    rigcache::Cache cache(&fs, j.cacheDir, j.cacheCap, &CacheLog, &o.log);
    rigwrite::CacheContext ctx; ctx.meshBytes = &j.mesh[0]; ctx.meshSize = j.mesh.size(); ctx.body = &sd;
    cache.SetWriter(&rigwrite::WriteForCache, &ctx);
    if (cache.Lookup(o.key))
    {   // hit: the drive data must be there and valid, and made for this body skeleton
        std::vector<unsigned char> dt; std::string derr;
        if (fs.Read(DrivePath(j.cacheDir, o.key), dt) && !dt.empty() && rigdrive::LoadDrive((const char*)&dt[0], dt.size(), o.drive, derr) && o.drive.bodyBones == (int)sk.name.size())
        {
            o.fromCache = true; o.state = 1;
            o.log.push_back(Fmt("drive data read back from the cache: %.0f cloth bones, %.0f grids, %.0f chains", (double)o.drive.bones.size(), (double)o.drive.grids.size(), (double)o.drive.chains.size()));
            o.msTotal = NowMs() - t0;
            return;
        }
        o.log.push_back("auto-rig cache: " + o.key.stem + " hit but its drive data is " + (dt.empty() ? std::string("missing") : "bad (" + derr + ")") + ": regenerated");
    }
    const double tg = NowMs();
    autorig::Result R;
    const bool ok = autorig::Generate(g, sk, body, j.garmentFile, j.P, R);
    o.msGen = NowMs() - tg;
    for (size_t i = 0; i < R.log.size(); ++i) o.log.push_back(R.log[i]);
    if (!ok) { o.why = "generator: " + R.error; o.msTotal = NowMs() - t0; return; }
    if (R.bones.empty()) { o.state = 0; o.why = "nothing loose enough to rig"; o.msTotal = NowMs() - t0; return; }
    std::string verr;
    if (!rigdrive::ValidateDrive(R, verr)) { o.why = "drive data check: " + verr; o.msTotal = NowMs() - t0; return; }
    const double tw = NowMs();
    const std::string drive = rigdrive::SaveDrive(R);
    if (!fs.MakeDirs(j.cacheDir) || !fs.Write(DrivePath(j.cacheDir, o.key), drive.data(), drive.size())) { o.why = "cannot write the drive data into " + j.cacheDir; o.msTotal = NowMs() - t0; return; }
    if (!cache.Store(o.key, R, &g)) { fs.Remove(DrivePath(j.cacheDir, o.key)); o.why = cache.LastMessage(); o.msTotal = NowMs() - t0; return; }
    o.msWrite = NowMs() - tw;
    {   // what was written is what the driver gets: read it back through the same parser a later session uses
        std::string derr;
        if (!rigdrive::LoadDrive(drive.data(), drive.size(), o.drive, derr)) { o.why = "drive data does not read back: " + derr; o.msTotal = NowMs() - t0; return; }
    }
    o.log.push_back(Fmt("rig generated in %.1f ms, written in %.1f ms (writer self-check: positions %.6f, weights %.6f)", o.msGen, o.msWrite, ctx.last.maxPosDiff, ctx.last.maxWeightDiff));
    if (ctx.last.tangentFrames) o.log.push_back(Fmt("rule: the garment file has no tangents / binormals (F77): computed for %.0f submesh(es) from its normals and uvs", (double)ctx.last.tangentFrames));
    o.state = 1;
    o.msTotal = NowMs() - t0;
}

// The copy's skeleton must be the rig's: body bones first (same count), then every cloth bone by name, in order.
inline bool CheckSkeletonNames(const std::vector<std::string>& names, const autorig::Result& R, std::string& err)
{
    const size_t want = (size_t)R.bodyBones + R.bones.size();
    if (names.size() != want) { err = Fmt("skeleton has %.0f bones, the rig %.0f (%.0f body + %.0f cloth)", (double)names.size(), (double)want, R.bodyBones, (double)R.bones.size()); return false; }
    for (size_t i = 0; i < R.bones.size(); ++i)
        if (names[R.bodyBones + i] != R.bones[i].name) { err = "cloth bone " + R.bones[i].name + " is '" + names[R.bodyBones + i] + "' in the skeleton"; return false; }
    return true;
}

// ------------------------------------------------------------------ the driver (main thread, per garment copy)
// model -> scene: scene = p + q * (s * model)
struct Xf
{
    V3 p; autorig::Quat q; float s;
    Xf() : p(0, 0, 0), s(1) {}
    V3 To(const V3& m) const { return p + autorig::QRot(q, m * s); }
    V3 Dir(const V3& m) const { return autorig::QRot(q, m); }
    V3 From(const V3& w) const { return autorig::QRot(autorig::Quat(q.w, -q.x, -q.y, -q.z), w - p) * (s != 0 ? 1.0f / s : 1.0f); }
};

// The driver's feel, in MODEL units (10 = 1 m); scaled by the scene scale inside. Defaults = the sandbox's AutoRig grid run
// (C1 cape tuning + the F97 shape hold).
struct Tuning
{
    float gravity, drag, bend, inertia, shear, damp, hold, maxTwist; int holdMode;
    float relDrag, airDrag;   // GridCloth drag frame (AutoClothTuning.h COAT_REL_DRAG / COAT_AIR_DRAG)
    float flutter, flutterHz, flutterGain; // GridCloth flutter (CapeFlutter / CapeFlutterHz, gain COAT_FLUTTER_GAIN), 0 = off
    float pushSoak, liftMargin;           // guards: COAT_PUSH_SOAK, COAT_LIFT_MARGIN (< 0 = off)
    float windFacing;                     // GridCloth: share of the wind push that depends on the cloth facing the wind (COAT_WIND_FACING)
    float maxLiftDeg;                     // GridCloth lift cap: highest angle from straight down, seen from the column's pin (COAT_MAX_LIFT_DEG; 0 = off)
    bool bagColliders;                    // a pack's tassels collide with their own bag (rig bagCaps; 2026-11-15)
    unsigned skipCapMask;                 // test only (sandbox SkipCaps=): body capsules left out, bit k = MakeBodyCaps slot k; 0 = all (2026-11-15)
    float seamSlack;                      // seam links between neighbouring grids (2026-11-15, user clip 18.14: the pack cloak's two panels
                                          // drifted apart and tore the mesh along their join): an edge point pair may stretch to rest x this;
                                          // 0 = off. 1.0-3.0
    float particleRadius, maxStretch, resetDistance;
    float chainDrag, chainRadius;
    float chainMaxDeg;   // swing cap for strips (chains): link k stays within the chord of this angle around its rest place, seen from
                         // link 01 (0 or less = off). 60 for garments (the Ninja Rags never settled: sweep 2026-11-14); packs 45.
    float chainHold;     // strips only: pull toward the rest place, per second (0 = off; headwear tails keep their modelled flare, 2026-11-16)
    float chainFlutter;  // strips only (2026-11-22, the user: tassels should flutter in wind like the poncho): a gusting push ACROSS the
                         // apparent wind (the wind, or the wearer's own motion when that is stronger), x airspeed squared like the grids'
                         // flutter, a phase of its own per chain; at flutterHz. 0 = off (LEAF.ini StripFlutter)
    bool colliders, ground;
    Tuning() : gravity(9.81f * COAT_WEIGHT * 10.0f), drag(COAT_DRAG), bend(0.06f), inertia(0.45f), shear(0.10f), damp(0.10f), hold(COAT_HOLD), maxTwist(45.0f), holdMode(COAT_HOLD_MODE),
               relDrag(COAT_REL_DRAG), airDrag(COAT_AIR_DRAG), flutter(0.0f), flutterHz(2.5f), flutterGain(COAT_FLUTTER_GAIN), pushSoak(COAT_PUSH_SOAK), liftMargin(COAT_LIFT_MARGIN), windFacing(COAT_WIND_FACING), maxLiftDeg(COAT_MAX_LIFT_DEG), bagColliders(true), skipCapMask(0), seamSlack(COAT_SEAM_SLACK), particleRadius(0.3f), maxStretch(COAT_STRETCH), resetDistance(30.0f), chainDrag(0.08f), chainRadius(0.07f), chainMaxDeg(CHAIN_MAX_DEG), chainHold(0.0f), chainFlutter(0.0f), colliders(true), ground(true) {}
};

// bare-body capsules between body bones (model units), the plugin's own sizes (ChainRig.h R_*), scaled by the thigh length
struct BodyCap { int a, b; float r; };
inline int MakeBodyCaps(const autorig::Skeleton& sk, float thighRadius, BodyCap* out, int maxCaps)
{
    const int pel = sk.Find("Bip01 Pelvis"), s1 = sk.Find("Bip01 Spine1"), s2 = sk.Find("Bip01 Spine2"), nk = sk.Find("Bip01 Neck");
    const int lt = sk.Find("Bip01 L Thigh"), lc = sk.Find("Bip01 L Calf"), lf = sk.Find("Bip01 L Foot");
    const int rt = sk.Find("Bip01 R Thigh"), rc = sk.Find("Bip01 R Calf"), rf = sk.Find("Bip01 R Foot");
    const int lu = sk.Find("Bip01 L UpperArm"), la = sk.Find("Bip01 L Forearm"), lh = sk.Find("Bip01 L Hand");
    const int ru = sk.Find("Bip01 R UpperArm"), ra = sk.Find("Bip01 R Forearm"), rh = sk.Find("Bip01 R Hand");
    float race = 1.0f;
    if (lt >= 0 && lc >= 0) race = Len(sk.pos[lc] - sk.pos[lt]) / 4.47f;
    if (!(race > 0.5f)) race = 0.5f; if (race > 2.0f) race = 2.0f;
    int n = 0;
    struct A { static void C(BodyCap* o, int& n, int m, int a, int b, float r) { if (a >= 0 && b >= 0 && a != b && n < m) { o[n].a = a; o[n].b = b; o[n].r = r; ++n; } } };
    A::C(out, n, maxCaps, s1, s2 >= 0 ? s2 : nk, 1.35f * race);
    A::C(out, n, maxCaps, s2, nk, 1.20f * race);
    A::C(out, n, maxCaps, lt, rt, 1.25f * race);
    A::C(out, n, maxCaps, pel, s1, 1.30f * race);
    A::C(out, n, maxCaps, lt, lc, thighRadius * race); A::C(out, n, maxCaps, rt, rc, thighRadius * race);
    A::C(out, n, maxCaps, lc, lf, 0.50f * race); A::C(out, n, maxCaps, rc, rf, 0.50f * race);
    A::C(out, n, maxCaps, lu, la, 0.45f * race); A::C(out, n, maxCaps, ru, ra, 0.45f * race);
    A::C(out, n, maxCaps, la, lh, 0.38f * race); A::C(out, n, maxCaps, ra, rh, 0.38f * race);
    return n;
}

struct Counters
{
    long frames, steps, paused, nonFinite, restFallback, gridsRefused, chainsRefused;
    long resetsJump, resetsNaN, capPushes, holdSteps, groundHits, tetherClamps, badBody, chainCaps;
    long dragFrameSteps;   // grid substeps with the body-relative / air drag (2026-11-15)
    long flutterSteps, windFlutterSteps;   // grid substeps with flutter on / driven by the wind (2026-11-15)
    long chainFlutterSteps, chainWindFlutterSteps;   // chain steps with the strip flutter on / driven by the wind, not the wearer (2026-11-22)
    long liftClamps;                       // cloth bones held at the lift limit (2026-11-15)
    long liftCapHolds;                     // particle-substeps held at the lift cap (maxLiftDeg)
    long bagInside;                        // tassel link-frames still inside their bag after the step (should be ~0 with bagColliders)
    long seamPairs, seamPulls;             // seam links between grids: point pairs found / pairs pulled back to rest x seamSlack (2026-11-15)
    long fixedSteps, fixedSlices, fixedHeld;   // fixed-rate stepping: frames that stepped / slices run / frames between slices (2026-11-15)
    float seamStretchMax;                  // worst seam pair length / rest BEFORE the pull (what would have torn)
    long pushByCap[MAX_BODY_CAPS];       // capsule pushes per body capsule (MakeBodyCaps order), 2026-11-15
    long pushByExtra[MAX_EXTRA_CAPS];    // grid capsule pushes per extra capsule (SetExtraCaps order), 2026-11-17
    long extraInside;                    // chain link-frames still inside an extra capsule after the step (should be ~0)
    double msSum, msMax; float swingMax;
    Counters() : frames(0), steps(0), paused(0), nonFinite(0), restFallback(0), gridsRefused(0), chainsRefused(0), resetsJump(0), resetsNaN(0), capPushes(0),
                 holdSteps(0), groundHits(0), tetherClamps(0), badBody(0), chainCaps(0), dragFrameSteps(0), flutterSteps(0), windFlutterSteps(0), liftClamps(0), liftCapHolds(0), bagInside(0), chainFlutterSteps(0), chainWindFlutterSteps(0),
                 seamPairs(0), seamPulls(0), seamStretchMax(0), fixedSteps(0), fixedSlices(0), fixedHeld(0), extraInside(0), msSum(0), msMax(0), swingMax(0) { for (int i = 0; i < MAX_BODY_CAPS; ++i) pushByCap[i] = 0; for (int i = 0; i < MAX_EXTRA_CAPS; ++i) pushByExtra[i] = 0; }
};

// Ogre Matrix4 (row-major float[16], translation in column 3) <-> autorig::M34 (rows 0-2)
inline void FromOgre(const float* m16, autorig::M34& o) { for (int r = 0; r < 3; ++r) for (int c = 0; c < 4; ++c) o.m[r][c] = m16[r * 4 + c]; }
inline void ToOgre(const autorig::M34& m, float* m16) { for (int r = 0; r < 3; ++r) for (int c = 0; c < 4; ++c) m16[r * 4 + c] = m.m[r][c]; m16[12] = m16[13] = m16[14] = 0.0f; m16[15] = 1.0f; }
inline bool FinM(const autorig::M34& m) { for (int r = 0; r < 3; ++r) for (int c = 0; c < 4; ++c) if (!autorig::Fin(m.m[r][c])) return false; return true; }

class Driver
{
public:
    Driver() : m_inited(false), m_scale(-1.0f), m_resetS(0), m_chainJumps(0), m_numCaps(0), m_toeL(-1), m_toeR(-1), m_footL(-1), m_footR(-1), m_numExtra(0), m_lastNcap(0), m_acc(0.0f), m_lastK(1) {}

    // R: validated drive data (rigdrive::ValidateDrive); body: the body skeleton's bind pose (for the colliders, optional)
    bool Init(const autorig::Result& R, const autorig::Skeleton* body, float thighRadius, std::string& err)
    {
        m_inited = false;
        if (!rigdrive::ValidateDrive(R, err)) return false;
        m_R = R;
        m_grids.assign(R.grids.size(), GridCloth());
        m_chains.assign(R.chains.size(), Chain());
        m_gridOn.assign(R.grids.size(), 0); m_chainOn.assign(R.chains.size(), 0);
        m_numCaps = 0; m_toeL = m_toeR = m_footL = m_footR = -1;
        if (body && (int)body->name.size() == R.bodyBones)
        {
            m_numCaps = MakeBodyCaps(*body, thighRadius, m_caps, MAX_BODY_CAPS);
            m_toeL = body->Find("Bip01 L Toe0"); m_toeR = body->Find("Bip01 R Toe0"); m_footL = body->Find("Bip01 L Foot"); m_footR = body->Find("Bip01 R Foot");
            m_bindBody = body->pos;
        }
        m_chainJumps = 0; n = Counters();
        m_scale = -1.0f;   // grids are built on the first Step (they need the scene scale)
        m_inited = true;
        return true;
    }
    bool Ready() const { return m_inited; }
    int BodyBones() const { return m_R.bodyBones; }
    int ClothBones() const { return (int)m_R.bones.size(); }
    int Colliders() const { return m_numCaps; }
    // Extra colliders (see ExtraCap): replaces the set; a capsule with a bad bone, a non-finite point or a radius outside
    // (0, 100) is dropped. At most MAX_EXTRA_CAPS. Returns how many were kept. Call any time; they apply from the next Step.
    int SetExtraCaps(const ExtraCap* c, int count)
    {
        m_numExtra = 0;
        for (int i = 0; c && i < count && m_numExtra < MAX_EXTRA_CAPS; ++i)
        {
            const ExtraCap& e = c[i];
            if (e.bone < 0 || e.bone >= m_R.bodyBones || !autorig::Fin(e.a) || !autorig::Fin(e.b) || !(e.r > 0.0f && e.r < 100.0f)) continue;
            m_extra[m_numExtra++] = e;
        }
        return m_numExtra;
    }
    int ExtraColliders() const { return m_numExtra; }
    const autorig::Result& Rig() const { return m_R; }
    const std::vector<V3>& BonesModel() const { return m_pos; }

    // body: nb skin matrices (model space, the body entity's own); out: nb + cloth bones skin matrices. dt <= 0 = paused
    // (cloth holds where it is, re-expressed in model space). windScene: acceleration (scene units / s^2).
    bool Step(const autorig::M34* body, int nb, const Xf& m2s, float dt, const V3& windScene, const Tuning& t, autorig::M34* out, int nOut)
    {
        if (!m_inited || !body || nb != m_R.bodyBones || !out || nOut != nb + (int)m_R.bones.size()) { ++n.badBody; return false; }
        const double t0 = NowMs();
        const int nc = (int)m_R.bones.size();
        ++n.frames;
        for (int b = 0; b < nb; ++b) { if (!FinM(body[b])) { ++n.badBody; return false; } out[b] = body[b]; }
        m_mats.assign(out, out + nb); m_mats.resize(nb + nc);
        autorig::RestFollow(m_R, m_mats);
        m_rest.resize(nc); m_restS.resize(nc); m_pos.resize(nc);
        for (int c = 0; c < nc; ++c) { m_rest[c] = m_mats[nb + c].Pt(m_R.bones[c].pos); m_restS[c] = m2s.To(m_rest[c]); }
        const float s = m2s.s > 1e-6f ? m2s.s : 1e-6f;
        if (m_scale < 0 || fabsf(s - m_scale) > 1e-4f * m_scale) Build(s, t);
        const bool run = dt > 0.0f;
        if (!run) ++n.paused; else ++n.steps;
        // fixed-rate stepping (2026-11-15, W4's Meitou finding, confirmed in the sandbox: the solvers' stiffness depended on the
        // frame's game time; at PZA Slow Motion 0.15 the cloth moved 40-45 % less). The solvers now always step in whole
        // FIXED_STEP slices of game time (k slices this frame, the rest carried over); a frame between slices extrapolates the
        // last slice's motion by the carried-over fraction, so slow motion stays smooth.
        float stepDt = 0.0f, alpha = 0.0f;
        if (run)
        {
            m_acc += dt; if (m_acc > 0.25f) m_acc = 0.25f;   // a hitch never runs more than 30 slices
            int k = (int)floorf(m_acc / FIXED_STEP + 1e-5f); if (k > 30) k = 30; if (k < 0) k = 0;
            stepDt = k * FIXED_STEP; m_acc -= stepDt; if (m_acc < 0.0f) m_acc = 0.0f;
            alpha = m_acc / FIXED_STEP;
            if (k > 0) { m_lastK = k; ++n.fixedSteps; n.fixedSlices += k; } else ++n.fixedHeld;
        }
        const bool runStep = run && stepDt > 0.0f;
        float ground = -1e30f; bool haveGround = false;
        if (t.ground)
        {   // the lowest toe (or foot) bone, a little below it: the sole
            const int fb[4] = { m_toeL, m_toeR, m_footL, m_footR };
            for (int k = 0; k < 4; ++k)
                if (fb[k] >= 0 && fb[k] < (int)m_bindBody.size())
                {
                    const V3 w = m2s.To(body[fb[k]].Pt(m_bindBody[fb[k]]));
                    const float y = w.y - (k < 2 ? 0.25f : 0.9f) * s;
                    if (!haveGround || y < ground) { ground = y; haveGround = true; }
                    if (k == 1 && haveGround) break;   // toes found: feet not needed
                }
        }
        Capsule caps[MAX_BODY_CAPS]; int ncap = 0;
        if (t.colliders)
            for (int k = 0; k < m_numCaps; ++k)
            {
                if (k < 32 && ((t.skipCapMask >> k) & 1u)) continue;
                Capsule c; c.a = m2s.To(body[m_caps[k].a].Pt(m_bindBody[m_caps[k].a])); c.b = m2s.To(body[m_caps[k].b].Pt(m_bindBody[m_caps[k].b])); c.r = m_caps[k].r * s;
                caps[ncap++] = c;
            }
        Capsule extraS[MAX_EXTRA_CAPS]; int nextra = 0;   // the caller's extra capsules (SetExtraCaps), posed by their bones
        if (t.colliders)
            for (int k = 0; k < m_numExtra; ++k)
            {
                const ExtraCap& e = m_extra[k]; if (e.bone >= nb) continue;
                Capsule c; c.a = m2s.To(body[e.bone].Pt(e.a)); c.b = m2s.To(body[e.bone].Pt(e.b)); c.r = e.r * s;
                if (autorig::Fin(c.a) && autorig::Fin(c.b)) extraS[nextra++] = c;
            }
        m_lastNcap = ncap;
        const V3 down(0, -1, 0);
        for (size_t gi = 0; gi < m_R.grids.size(); ++gi)
        {
            const autorig::Grid& gr = m_R.grids[gi];
            GridCloth& gc = m_grids[gi];
            if (!m_gridOn[gi] || gc.Count() != (int)gr.bone.size() || (!runStep && !m_gridLive[gi])) { for (size_t k = 0; k < gr.bone.size(); ++k) m_pos[gr.bone[k]] = m_rest[gr.bone[k]]; continue; }
            if (runStep)
            {
                V3 pins[GridCloth::MAX_COLS];
                for (int c = 0; c < gr.cols; ++c) pins[c] = m_restS[gr.bone[c]];
                gc.SetTuning(t.drag, t.gravity * s);
                gc.SetShapeTuning(t.bend, t.inertia, t.liftMargin >= 0.0f ? t.liftMargin * s : -1.0f, -1.0f);
                gc.SetPushSoak(t.pushSoak); gc.SetWindFacing(t.windFacing); gc.SetMaxLift(t.maxLiftDeg);
                gc.SetFeelTuning(t.shear, t.damp);
                gc.SetDragFrame(t.relDrag, t.airDrag);
                gc.SetMotionTuning(0.0f, t.flutter, t.flutterHz, 0.0f); gc.SetFlutterGain(t.flutterGain);
                gc.SetMaxTwist(t.maxTwist);
                gc.SetPins(pins, down, Norm(m2s.Dir(gr.out), V3(0, 0, -1)));
                if (t.hold >= 0.0f)
                {   // F97 shape hold: hard where the bone's cloth is barely loose, `hold` where fully loose
                    V3 tg[GridCloth::MAX_N]; float pull[GridCloth::MAX_N];
                    for (size_t k = 0; k < gr.bone.size(); ++k) { const float L = m_R.bones[gr.bone[k]].loose; tg[k] = m_restS[gr.bone[k]]; pull[k] = HoldPull(L, t.hold, t.holdMode); }
                    gc.SetTargets(tg, pull);
                }
                else gc.SetTargets(0, 0);
                gc.SetExternalAccel(windScene);
                gc.SetGround(haveGround, ground);
                gc.ClearColliders(); for (int k = 0; k < ncap; ++k) gc.AddCollider(caps[k]);
                for (int k = 0; k < nextra; ++k) gc.AddCollider(extraS[k]);   // slots ncap.. (pushByExtra)
                std::vector<V3>& pv = m_gridPrev[gi]; pv.resize(gr.bone.size());
                for (size_t k = 0; k < gr.bone.size(); ++k) pv[k] = gc.Pos((int)k);   // before this frame's slices
                const bool wasLive = m_gridLive[gi] != 0;
                gc.Step(stepDt);
                m_gridLive[gi] = 1;
                if (!wasLive) for (size_t k = 0; k < gr.bone.size(); ++k) pv[k] = gc.Pos((int)k);   // first step: nothing to extrapolate
            }
            // paused: the cloth keeps its last shape relative to the body (m_pos, model space); row 0 is pinned on its
            // attach blend exactly, every frame
            for (int c = 0; c < gr.cols; ++c) m_pos[gr.bone[c]] = m_rest[gr.bone[c]];
        }
        if (runStep && t.seamSlack > 0.0f && !m_seams.empty())
        {   // seam links: an edge point of one grid and its neighbour on the next grid may stretch to rest x slack; both
            // move half the excess (2026-11-15: independent panels drifted apart and tore the garment along their join)
            const float slack = t.seamSlack < 1.0f ? 1.0f : (t.seamSlack > 3.0f ? 3.0f : t.seamSlack);
            for (int pass = 0; pass < 2; ++pass)
                for (size_t q = 0; q < m_seams.size(); ++q)
                {
                    const Seam& S = m_seams[q];
                    if (!m_gridOn[S.ga] || !m_gridOn[S.gb] || !m_gridLive[S.ga] || !m_gridLive[S.gb]) continue;
                    GridCloth& A = m_grids[S.ga]; GridCloth& B = m_grids[S.gb];
                    const V3 d = A.Pos(S.ka) - B.Pos(S.kb); const float L = Len(d), mx = S.rest * slack;
                    if (pass == 0 && S.rest > 1e-5f && L / S.rest > n.seamStretchMax && L / S.rest < 1e6f) n.seamStretchMax = L / S.rest;
                    if (!(L > mx) || !(L < 1e6f)) continue;
                    const V3 corr = d * ((1.0f - mx / L) * 0.5f);
                    const bool okA = A.Nudge(S.ka, corr * -1.0f), okB = B.Nudge(S.kb, corr);
                    if (pass == 0 && (okA || okB)) ++n.seamPulls;
                }
        }
        if (run)
            for (size_t gi = 0; gi < m_R.grids.size(); ++gi)
            {   // grid output: the last slice, extrapolated by the carried-over fraction (alpha / slices of that step); pins exact
                const autorig::Grid& gr = m_R.grids[gi]; GridCloth& gc = m_grids[gi];
                if (!m_gridOn[gi] || !m_gridLive[gi] || gc.Count() != (int)gr.bone.size() || m_gridPrev[gi].size() != gr.bone.size()) continue;
                const float f = alpha / (float)(m_lastK > 0 ? m_lastK : 1);
                for (size_t k = 0; k < gr.bone.size(); ++k)
                {
                    const V3 cur = gc.Pos((int)k), e = cur + (cur - m_gridPrev[gi][k]) * f;
                    m_pos[gr.bone[k]] = m2s.From(autorig::Fin(e) ? e : cur);
                }
                for (int c = 0; c < gr.cols; ++c) m_pos[gr.bone[c]] = m_rest[gr.bone[c]];
            }
        for (size_t ci = 0; ci < m_R.chains.size(); ++ci)
        {
            const autorig::Chain& ch = m_R.chains[ci];
            Chain& cs = m_chains[ci];
            if (!m_chainOn[ci] || cs.Count() < 2 || (!runStep && !m_chainLive[ci])) { for (size_t k = 0; k < ch.bone.size(); ++k) m_pos[ch.bone[k]] = m_rest[ch.bone[k]]; continue; }
            if (run && !runStep)
            {   // between slices: the last slice extrapolated (see the grids)
                const std::vector<V3>& pv = m_chainPrev[ci]; const float f = alpha / (float)(m_lastK > 0 ? m_lastK : 1);
                if ((int)pv.size() == cs.Count())
                    for (int k = 0; k < cs.Count() && k < (int)ch.bone.size(); ++k) { const V3 cur = cs.Pos(k), e = cur + (cur - pv[k]) * f; m_pos[ch.bone[k]] = m2s.From(autorig::Fin(e) ? e : cur); }
            }
            if (runStep)
            {
                const bool chWasLive = m_chainLive[ci] != 0;
                if (m_chainLive[ci] && !(Len(m_restS[ch.bone[0]] - m_chainAnchor[ci]) <= m_resetS)) ++m_chainJumps;   // ChainSim snaps to rest; counted here
                V3 flut(0, 0, 0);
                if (t.chainFlutter > 0.0f && t.chainFlutter <= 8.0f && ci < m_chainVel.size())
                {   // strip flutter (2026-11-22): the grids' flutter for strips. Airspeed factor as GridCloth's: the wearer's eased speed over
                    // 0.6 x gravity per second (about a run), or the wind's push over gravity when that is more; capped at 1.5
                    if (chWasLive)
                    {
                        const V3 v = (m_restS[ch.bone[0]] - m_chainAnchor[ci]) * (1.0f / stepDt);
                        if (autorig::Fin(v) && Len(v) < m_resetS / stepDt) m_chainVel[ci] = m_chainVel[ci] + (v - m_chainVel[ci]) * 0.2f;
                    }
                    const float g = t.gravity * s > 1e-3f ? t.gravity * s : 98.1f * s;
                    const V3 wh(windScene.x, 0.0f, windScene.z), vh(m_chainVel[ci].x, 0.0f, m_chainVel[ci].z);
                    const float sw = Len(wh) / g, sv = Len(vh) / (0.6f * g);
                    float sf = sw > sv ? sw : sv;
                    const V3 dir = sw > sv ? wh : vh * -1.0f;   // the apparent wind: the wind, or the air the wearer runs into
                    const float dl = Len(dir);
                    if (autorig::Fin(dir) && dl > 1e-6f && sf > 1e-3f)
                    {
                        if (!(sf <= 1.5f)) sf = 1.5f;
                        const float hz = t.flutterHz > 0.0f && t.flutterHz <= 20.0f ? t.flutterHz : 2.5f;
                        float& ph = m_chainPhase[ci]; ph += 6.2831853f * hz * sf * stepDt; if (!(ph < 6283.1853f)) ph = fmodf(ph == ph ? ph : 0.0f, 6.2831853f);
                        const V3 d = dir * (1.0f / dl), side(d.z, 0.0f, -d.x);   // across the wind, horizontal
                        const float amp = t.chainFlutter * sf * sf * g;
                        flut = side * (amp * sinf(ph)) + d * (0.3f * amp * sinf(2.0f * ph + 1.0f));
                        if (!autorig::Fin(flut)) flut = V3(0, 0, 0); else { ++n.chainFlutterSteps; if (sw > sv) ++n.chainWindFlutterSteps; }
                    }
                }
                m_chainAnchor[ci] = m_restS[ch.bone[0]]; m_chainLive[ci] = 1;
                cs.SetAnchor(m_restS[ch.bone[0]], down);
                cs.SetExternalAccel(windScene + flut); cs.SetGround(haveGround, ground);
                cs.ClearColliders(); for (int k = 0; k < ncap; ++k) cs.AddCollider(caps[k]);
                Capsule bagS[autorig::MAX_BAG_CAPS]; int nbag = 0;   // the pack's bag (2026-11-15): posed by its bone, scene space; the chains only
                for (size_t k = 0; k < m_R.bagCaps.size() && nbag < autorig::MAX_BAG_CAPS; ++k)
                {
                    const autorig::BagCap& B = m_R.bagCaps[k]; if (B.bone < 0 || B.bone >= nb) continue;
                    bagS[nbag].a = m2s.To(body[B.bone].Pt(B.a)); bagS[nbag].b = m2s.To(body[B.bone].Pt(B.b)); bagS[nbag].r = B.r * s; ++nbag;
                }
                if (t.bagColliders) for (int k = 0; k < nbag; ++k) cs.AddCollider(bagS[k]);
                for (int k = 0; k < nextra; ++k) cs.AddCollider(extraS[k]);
                std::vector<V3>& cpv = m_chainPrev[ci]; cpv.resize(cs.Count());
                for (int k = 0; k < cs.Count(); ++k) cpv[k] = cs.Pos(k);
                cs.Step(stepDt);
                if (!chWasLive) for (int k = 0; k < cs.Count(); ++k) cpv[k] = cs.Pos(k);   // first step: nothing to extrapolate
                if (t.chainMaxDeg > 0.0f && t.chainMaxDeg < 180.0f && cs.Count() == (int)ch.bone.size() && cs.Count() <= Chain::MAX_PARTICLES)
                {   // swing cap: link k within the chord of chainMaxDeg around its rest place, seen from link 01
                    V3 cen[Chain::MAX_PARTICLES]; float rad[Chain::MAX_PARTICLES];
                    const float chord = 2.0f * sinf(t.chainMaxDeg * 0.5f * 0.01745329f);
                    for (int k = 0; k < cs.Count(); ++k) { cen[k] = m_restS[ch.bone[k]]; rad[k] = chord * Len(m_restS[ch.bone[k]] - m_restS[ch.bone[0]]); }
                    n.chainCaps += cs.Limit(cen, rad);
                }
                if (t.chainHold > 0.0f && cs.Count() == (int)ch.bone.size() && cs.Count() <= Chain::MAX_PARTICLES)
                {   // shape hold (headwear tails): toward the rest place, 1 - e^(-hold dt) of the way
                    V3 home[Chain::MAX_PARTICLES];
                    for (int k = 0; k < cs.Count(); ++k) home[k] = m_restS[ch.bone[k]];
                    cs.Home(home, 1.0f - expf(-t.chainHold * stepDt));
                }
                {   // output: extrapolated by the carried-over fraction (a fresh chain has no motion yet)
                    const float f = alpha / (float)(m_lastK > 0 ? m_lastK : 1);
                    for (int k = 0; k < cs.Count() && k < (int)ch.bone.size(); ++k) { const V3 cur = cs.Pos(k), e = cur + (cur - cpv[k]) * f; m_pos[ch.bone[k]] = m2s.From(autorig::Fin(e) ? e : cur); }
                }
                for (int k = 1; k < cs.Count(); ++k)   // tassel links still inside their bag after the step (the clipping, measured)
                    for (int q = 0; q < nbag; ++q)
                    {
                        const V3 p = cs.Pos(k), ab = bagS[q].b - bagS[q].a; const float l2 = Dot(ab, ab);
                        float u = l2 > 1e-8f ? Dot(p - bagS[q].a, ab) / l2 : 0.0f; u = u < 0 ? 0 : (u > 1 ? 1 : u);
                        if (Len(p - (bagS[q].a + ab * u)) < bagS[q].r) { ++n.bagInside; break; }
                    }
                for (int k = 1; k < cs.Count() && nextra > 0; ++k)   // chain links still inside an extra capsule after the step
                    for (int q = 0; q < nextra; ++q)
                    {
                        const V3 p = cs.Pos(k), ab = extraS[q].b - extraS[q].a; const float l2 = Dot(ab, ab);
                        float u = l2 > 1e-8f ? Dot(p - extraS[q].a, ab) / l2 : 0.0f; u = u < 0 ? 0 : (u > 1 ? 1 : u);
                        if (Len(p - (extraS[q].a + ab * u)) < extraS[q].r) { ++n.extraInside; break; }
                    }
            }
            m_pos[ch.bone[0]] = m_rest[ch.bone[0]];   // link 01 is pinned on its attach blend, exactly
        }
        for (int c = 0; c < nc; ++c) if (!autorig::Fin(m_pos[c])) { m_pos[c] = m_rest[c]; ++n.nonFinite; }
        autorig::ClothMatrices(m_R, m_pos, m_mats);
        for (int c = 0; c < nc; ++c)
        {
            if (FinM(m_mats[nb + c])) out[nb + c] = m_mats[nb + c];
            else { ++n.restFallback; autorig::M34 r; RestOne(c, out, r); out[nb + c] = r; }
            const float d = Len(m_pos[c] - m_rest[c]); if (d > n.swingMax) n.swingMax = d;
        }
        long rj = 0, rn = 0, cp = 0, hs = 0, gh = 0, tc = 0, df = 0, fs = 0, wf = 0, lc = 0, lh = 0;
        for (size_t gi = 0; gi < m_grids.size(); ++gi) { const GridClothCounters& k = m_grids[gi].n; rj += k.resetsJump; rn += k.resetsNaN; cp += k.capPushes; hs += k.holdSteps; gh += k.groundHits; tc += k.tetherClamps; df += k.dragFrameSteps; fs += k.flutterSteps; wf += k.windFlutterSteps; lc += k.liftClamps; lh += k.liftCapHolds; for (int ci = 0; ci < MAX_BODY_CAPS && ci < 24; ++ci) n.pushByCap[ci] += m_grids[gi].n.pushBySlot[ci];
            for (int ei = 0; ei < MAX_EXTRA_CAPS && m_lastNcap + ei < 24; ++ei) n.pushByExtra[ei] += m_grids[gi].n.pushBySlot[m_lastNcap + ei]; }
        for (size_t gi = 0; gi < m_grids.size(); ++gi) for (int ci = 0; ci < 24; ++ci) m_grids[gi].n.pushBySlot[ci] = 0;   // per-slot counts are per call
        n.dragFrameSteps = df; n.flutterSteps = fs; n.windFlutterSteps = wf; n.liftClamps = lc; n.liftCapHolds = lh;
        for (size_t ci = 0; ci < m_chains.size(); ++ci) rn += m_chains[ci].NanResets();
        n.resetsJump = rj + m_chainJumps; n.resetsNaN = rn; n.capPushes = cp; n.holdSteps = hs; n.groundHits = gh; n.tetherClamps = tc;
        const double ms = NowMs() - t0; n.msSum += ms; if (ms > n.msMax) n.msMax = ms;
        return true;
    }

    Counters n;

private:
    void RestOne(int c, const autorig::M34* out, autorig::M34& r) const
    {   // the cloth bone on its attach blend (what RestFollow gives), from the body matrices in out
        std::vector<autorig::M34> m(out, out + m_R.bodyBones); autorig::RestFollow(m_R, m);
        r = m[m_R.bodyBones + c];
    }
    void Build(float s, const Tuning& t)
    {   // (re)build the solvers for this scene scale; they start at the current rest-follow places (scene space)
        m_scale = s; m_resetS = t.resetDistance * s;
        m_acc = 0.0f; m_lastK = 1; m_gridPrev.assign(m_R.grids.size(), std::vector<V3>()); m_chainPrev.assign(m_R.chains.size(), std::vector<V3>());
        m_gridLive.assign(m_R.grids.size(), 0); m_chainLive.assign(m_R.chains.size(), 0); m_chainAnchor.assign(m_R.chains.size(), V3(0, 0, 0));
        m_chainVel.assign(m_R.chains.size(), V3(0, 0, 0)); m_chainPhase.resize(m_R.chains.size());
        for (size_t ci = 0; ci < m_R.chains.size(); ++ci) m_chainPhase[ci] = 2.3999632f * (float)ci;   // golden angle: no two tassels wave in step
        for (size_t gi = 0; gi < m_R.grids.size(); ++gi)
        {
            const autorig::Grid& gr = m_R.grids[gi];
            V3 restP[GridCloth::MAX_N];
            for (size_t k = 0; k < gr.bone.size(); ++k) restP[k] = m_restS[gr.bone[k]];
            GridClothParams p; p.cols = gr.cols; p.rows = gr.rows; p.gravity = t.gravity * s; p.drag = t.drag; p.particleRadius = t.particleRadius * s;
            p.maxStretch = t.maxStretch; p.iterations = 6; p.maxSubsteps = 16; p.resetDistance = t.resetDistance * s; p.wrapCols = gr.wrap;
            m_grids[gi].Init(p, restP);
            m_gridOn[gi] = m_grids[gi].Count() == (int)gr.bone.size() ? 1 : 0;
            if (!m_gridOn[gi]) ++n.gridsRefused;
        }
        // seam pairs: for each free edge point (first / last column, rows 1..) of one grid, the nearest edge point of the SAME
        // row on another grid, if it is closer than 1.5 x this grid's mean column spacing (neighbouring panels, not across the body)
        m_seams.clear();
        for (size_t ga = 0; ga < m_R.grids.size(); ++ga)
            for (size_t gb = ga + 1; gb < m_R.grids.size(); ++gb)
            {
                const autorig::Grid& A = m_R.grids[ga]; const autorig::Grid& B = m_R.grids[gb];
                if (A.rows != B.rows || A.cols < 2 || B.cols < 2) continue;
                float sp = 0; int spn = 0;
                for (int r = 0; r < A.rows; ++r) for (int c = 0; c + 1 < A.cols; ++c) { sp += Len(m_restS[A.bone[r * A.cols + c + 1]] - m_restS[A.bone[r * A.cols + c]]); ++spn; }
                const float nearLim = spn ? 1.5f * sp / spn : 0.0f;   // ("near" is a Windows macro)
                for (int r = 1; r < A.rows; ++r)
                    for (int ea = 0; ea < 2; ++ea)
                    {
                        const int ka = r * A.cols + (ea ? A.cols - 1 : 0);
                        int best = -1; float bd = nearLim;
                        for (int eb = 0; eb < 2; ++eb)
                        {
                            const int kb = r * B.cols + (eb ? B.cols - 1 : 0);
                            const float dd = Len(m_restS[A.bone[ka]] - m_restS[B.bone[kb]]);
                            if (dd < bd) { bd = dd; best = kb; }
                        }
                        if (best >= 0 && m_seams.size() < 256) { Seam S; S.ga = (int)ga; S.gb = (int)gb; S.ka = ka; S.kb = best; S.rest = bd > 1e-4f ? bd : 1e-4f; m_seams.push_back(S); }
                    }
            }
        n.seamPairs = (long)m_seams.size();
        for (size_t ci = 0; ci < m_R.chains.size(); ++ci)
        {
            const autorig::Chain& c = m_R.chains[ci];
            ChainParams p; p.count = (int)c.bone.size(); p.spacing = c.length / (float)(c.bone.size() > 1 ? c.bone.size() - 1 : 1) * s;
            p.gravity = t.gravity * s; p.drag = t.chainDrag; p.particleRadius = t.chainRadius * s; p.resetDistance = t.resetDistance * s;
            m_chains[ci].Init(p);
            m_chainOn[ci] = m_chains[ci].Count() == (int)c.bone.size() ? 1 : 0;
            if (!m_chainOn[ci]) ++n.chainsRefused;
        }
    }

    bool m_inited; float m_scale, m_resetS; long m_chainJumps;
    std::vector<char> m_gridLive, m_chainLive; std::vector<V3> m_chainAnchor;   // solvers stepped at least once / last chain anchors
    std::vector<V3> m_chainVel; std::vector<float> m_chainPhase;   // strip flutter: each chain's eased anchor velocity (scene units / s) and phase
    autorig::Result m_R;
    std::vector<GridCloth> m_grids; std::vector<Chain> m_chains; std::vector<char> m_gridOn, m_chainOn;
    BodyCap m_caps[MAX_BODY_CAPS]; int m_numCaps; int m_toeL, m_toeR, m_footL, m_footR;
    ExtraCap m_extra[MAX_EXTRA_CAPS]; int m_numExtra, m_lastNcap;   // SetExtraCaps; the body capsule count of the last Step (extra slots start there)
    std::vector<V3> m_bindBody;
    std::vector<autorig::M34> m_mats; std::vector<V3> m_rest, m_restS, m_pos;
    struct Seam { int ga, gb, ka, kb; float rest; };   // grid particle indices (row-major), rest distance in scene units
    std::vector<Seam> m_seams;
    float m_acc; int m_lastK;                                   // fixed-rate stepping: carried-over game time, slices of the last step
    std::vector<std::vector<V3> > m_gridPrev, m_chainPrev;      // solver positions before the last step (scene space)
};

}} // namespace leaf::acb
