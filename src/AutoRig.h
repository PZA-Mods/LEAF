// AutoRig.h - LEAF's auto-rig generator (LEAF 1.0 item 8, the "auto-rig" route). Author: PZA. Part of LEAF (GPLv3 or later).
//
// Turns any worn garment (its .mesh, read with MeshFile.h) on the body skeleton (SkeletonFile.h) into a cloth rig in the
// LEAF Rig Convention (RigConvention.h):
//   LEAF_cloth_<name>_g<k>_r<row>_c<col>   one grid per loose span around the body (coat tails, cape hems); row 0 is pinned
//   LEAF_chain_<name>_s<k>_NN              one chain per dangling strip (tassels, straps, fringe); link 01 is pinned
// and new skin weights that blend the loose vertices onto those bones, with a smooth falloff back to the garment's own
// body weights at the attachment line. Kenshi's skin shader limits are respected: 3 weights per vertex and 60 bones per
// submesh (data\materials\deferred\skin.hlsl, #define BONES 60; findings F95: the GPU reads 3 weights, so everything here
// that must match the game uses the garment's 3 heaviest weights, renormalised).
//
// Pure C++03 (VS2010 v100, VS2022, g++); no Kenshi or Ogre code: tests\test_autorig.cpp and tests\fuzz\fuzz_autorig.cpp
// check it offline. Deterministic: the same input gives the same rig, bit for bit (no randomness, ordered containers,
// sorts with index tie-breaks).
//
// Looseness: Loosen() is a port of the LEAF Sandbox's rules (sandbox.cpp BuildCloth):
// mesh pieces, danglers (strips), draped sheets, rigid items, legwear / footwear / bodysuit, tight wraps, distance to the
// real body mesh, height ramp below the hips, sleeve / foot rule. The sandbox's AutoRig=1 test compares the two per vertex
// (results line "looseness parity"); BuildCloth can switch to this header once the sandbox is free to change.
//
// Rig: the loose vertices are binned by their angle around the body's vertical axis (through the pelvis); arcs with
// loose cloth become spans (an empty arc >= gapDeg splits them, a span wider than spanMaxDeg is cut so each grid has one
// outward direction: GridCloth's "stay on this side of the body" rule needs it). Each span gets a cols x rows grid on the
// garment's own surface (median radius per cell), rows evenly from the span's attachment line (top of the loose region)
// to its hem. A vertex's cloth weights are the 3 bones of the grid triangle it falls in (barycentric, so never more than
// 3); its cloth share is its looseness; body and cloth weights are merged and pruned to the 3 heaviest. The cell size
// grows until every submesh fits the 60-bone palette (chains are dropped first, smallest first).
// Every cloth bone also gets "attach" weights (the body weights of the vertices it carries): row 0 and link 01 follow
// that blend as pins; the free bones can use it as their rest target. At the bind pose every bone matrix is identity, so
// the rigged garment is the original garment exactly (Validate() measures it through the full frame code).
#pragma once
#include <vector>
#include <string>
#include <map>
#include <algorithm>
#include <math.h>
#include <string.h>
#include "ChainSim.h"      // leaf::V3, Len, Dot, Norm
#include "ClothNet.h"      // ClothNet::Pieces
#include "RigConvention.h" // rig::ScanBones (the generated names are checked by the same parser the plugin uses)
#include "HeadTails.h"     // headwear tails (LooseParams::headTails, 2026-11-16)

namespace leaf { namespace autorig {

enum { VERSION = 1, MAX_W = 3, IN_W = 4, SKIN_BONES = 60, ANGLE_BINS = 72 };

struct Quat { float w, x, y, z; Quat() : w(1), x(0), y(0), z(0) {} Quat(float w_, float x_, float y_, float z_) : w(w_), x(x_), y(y_), z(z_) {} };
inline Quat QMul(const Quat& a, const Quat& b)
{
    return Quat(a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
                a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w);
}
inline V3 QRot(const Quat& q, const V3& v)
{
    const V3 u(q.x, q.y, q.z);
    const V3 t(2.0f * (u.y * v.z - u.z * v.y), 2.0f * (u.z * v.x - u.x * v.z), 2.0f * (u.x * v.y - u.y * v.x));
    return v + t * q.w + V3(u.y * t.z - u.z * t.y, u.z * t.x - u.x * t.z, u.x * t.y - u.y * t.x);
}
inline V3 Cross(const V3& a, const V3& b) { return V3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
inline bool Fin(float v) { return v == v && v < 1e18f && v > -1e18f; }
inline bool Fin(const V3& v) { return Fin(v.x) && Fin(v.y) && Fin(v.z); }
// rotation matrix with columns X, Y, Z (orthonormal) -> quaternion (w, x, y, z)
inline Quat QFromAxes(const V3& X, const V3& Y, const V3& Z)
{
    const float m00 = X.x, m01 = Y.x, m02 = Z.x, m10 = X.y, m11 = Y.y, m12 = Z.y, m20 = X.z, m21 = Y.z, m22 = Z.z;
    const float tr = m00 + m11 + m22;
    Quat q;
    if (tr > 0) { const float s = sqrtf(tr + 1.0f) * 2; q = Quat(0.25f * s, (m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s); }
    else if (m00 > m11 && m00 > m22) { const float s = sqrtf(1.0f + m00 - m11 - m22) * 2; q = Quat((m21 - m12) / s, 0.25f * s, (m01 + m10) / s, (m02 + m20) / s); }
    else if (m11 > m22) { const float s = sqrtf(1.0f + m11 - m00 - m22) * 2; q = Quat((m02 - m20) / s, (m01 + m10) / s, 0.25f * s, (m12 + m21) / s); }
    else { const float s = sqrtf(1.0f + m22 - m00 - m11) * 2; q = Quat((m10 - m01) / s, (m02 + m20) / s, (m12 + m21) / s, 0.25f * s); }
    const float l = sqrtf(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
    if (l > 1e-8f) { q.w /= l; q.x /= l; q.y /= l; q.z /= l; } else q = Quat();
    return q;
}

// An affine bone (skin) matrix, rows of Ogre's Matrix4 0-2 (same layout as VertexRoute.h's VrM34)
struct M34
{
    float m[3][4];
    static M34 Identity() { M34 r; for (int i = 0; i < 3; ++i) for (int j = 0; j < 4; ++j) r.m[i][j] = (i == j) ? 1.0f : 0.0f; return r; }
    V3 Pt(const V3& v) const { return V3(m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z + m[0][3], m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z + m[1][3], m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z + m[2][3]); }
    V3 Dir(const V3& v) const { return V3(m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z, m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z, m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z); }
};

// ------------------------------------------------------------------ inputs
// The garment as the plugin / sandbox sees it: all submeshes in sequence (MeshFile order), up to 4 weights per vertex
// (bone indices into the BODY skeleton, -1 = unused), normalised.
struct Garment
{
    std::vector<V3> pos, nrm;          // bind pose, model space
    std::vector<unsigned int> tri;     // triangle list over the concatenated vertices
    std::vector<int> sub;              // submesh index per vertex
    int numSubs;
    std::vector<int> bone;             // IN_W per vertex
    std::vector<float> weight;         // IN_W per vertex
    Garment() : numSubs(0) {}
    size_t N() const { return pos.size(); }
};

// The body skeleton's bind pose, derived (model space)
struct Skeleton
{
    std::vector<std::string> name;
    std::vector<int> parent;
    std::vector<V3> pos;
    std::vector<Quat> rot;
    int Find(const char* n) const { for (size_t i = 0; i < name.size(); ++i) if (name[i] == n) return (int)i; return -1; }
};

// from a parsed .skeleton file (derived = parent * local, Ogre's inherit-scale convention)
template <class SkelData> inline void SkeletonFrom(const SkelData& sd, Skeleton& out)
{
    const size_t n = sd.bones.size();
    out = Skeleton();
    out.name.resize(n); out.parent.resize(n); out.pos.assign(n, V3(0, 0, 0)); out.rot.assign(n, Quat());
    std::vector<V3> sc(n, V3(1, 1, 1)); std::vector<char> done(n, 0);
    for (size_t i = 0; i < n; ++i) { out.name[i] = sd.bones[i].name; out.parent[i] = sd.bones[i].parent; }
    for (size_t pass = 0; pass <= n; ++pass)
    {
        bool any = false;
        for (size_t i = 0; i < n; ++i)
        {
            if (done[i]) continue;
            const int p = sd.bones[i].parent;
            if (p >= 0 && (p >= (int)n || !done[p])) { if (p >= (int)n || p == (int)i) { done[i] = 1; } continue; }
            Quat q(sd.bones[i].rot[0], sd.bones[i].rot[1], sd.bones[i].rot[2], sd.bones[i].rot[3]);
            const float l = sqrtf(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z); if (l > 1e-8f) { q.w /= l; q.x /= l; q.y /= l; q.z /= l; } else q = Quat();
            const V3 lp(sd.bones[i].pos[0], sd.bones[i].pos[1], sd.bones[i].pos[2]), ls(sd.bones[i].scale[0], sd.bones[i].scale[1], sd.bones[i].scale[2]);
            if (p < 0) { out.pos[i] = lp; out.rot[i] = q; sc[i] = ls; }
            else
            {
                out.rot[i] = QMul(out.rot[p], q);
                out.pos[i] = out.pos[p] + QRot(out.rot[p], V3(sc[p].x * lp.x, sc[p].y * lp.y, sc[p].z * lp.z));
                sc[i] = V3(sc[p].x * ls.x, sc[p].y * ls.y, sc[p].z * ls.z);
            }
            done[i] = 1; any = true;
        }
        if (!any) break;
    }
}

// from a parsed .mesh file: concatenates submeshes, keeps each vertex's 4 heaviest weights (normalised)
template <class MeshData> inline void GarmentFrom(const MeshData& md, Garment& g)
{
    g = Garment();
    g.numSubs = (int)md.subs.size();
    for (size_t si = 0; si < md.subs.size(); ++si)
    {
        const size_t base = g.pos.size();
        const unsigned int nv = md.subs[si].vertexCount;
        for (unsigned int v = 0; v < nv; ++v)
        {
            const float* p = &md.subs[si].positions[(size_t)v * 3];
            g.pos.push_back(V3(p[0], p[1], p[2]));
            if (md.subs[si].normals.size() >= (size_t)(v + 1) * 3) { const float* q = &md.subs[si].normals[(size_t)v * 3]; g.nrm.push_back(V3(q[0], q[1], q[2])); }
            else g.nrm.push_back(V3(0, 1, 0));
            g.sub.push_back((int)si);
            for (int k = 0; k < IN_W; ++k) { g.bone.push_back(-1); g.weight.push_back(0.0f); }
        }
        for (size_t i = 0; i < md.subs[si].indices.size(); ++i) g.tri.push_back((unsigned int)(base + md.subs[si].indices[i]));
        for (size_t i = 0; i < md.subs[si].weights.size(); ++i)
        {
            const unsigned int v = md.subs[si].weights[i].vertex; const float w = md.subs[si].weights[i].weight;
            if (v >= nv || !(w > 0.0f)) continue;
            int* B = &g.bone[(base + v) * IN_W]; float* W = &g.weight[(base + v) * IN_W];
            int slot = -1, lo = 0;
            for (int k = 0; k < IN_W; ++k) { if (B[k] < 0) { slot = k; break; } if (W[k] < W[lo]) lo = k; }
            if (slot < 0) { if (w <= W[lo]) continue; slot = lo; }
            B[slot] = md.subs[si].weights[i].bone; W[slot] = w;
        }
    }
    for (size_t v = 0; v < g.pos.size(); ++v)
    {
        float s = 0; for (int k = 0; k < IN_W; ++k) if (g.bone[v * IN_W + k] >= 0) s += g.weight[v * IN_W + k];
        if (s > 0.01f) for (int k = 0; k < IN_W; ++k) g.weight[v * IN_W + k] /= s;
    }
}

// ------------------------------------------------------------------ looseness (port of the sandbox's BuildCloth rules)
struct LooseParams
{
    float gap;        // "Cloth: loose from distance": how far from the body counts as loose (model units)
    float fromY;      // "Cloth: loose from height": loose only below pelvis + this
    float legRadius;  // "Leg thickness" (the fallback capsules, when there is no body mesh)
    bool dangle;      // strips and draped sheets
    bool bodyDist;    // measure distance to the body mesh (else to the capsules)
    float legMargin;  // legwear (nothing above pelvis + 4): extra distance before it counts as loose (model units)
    bool legwearStrips; // legwear: only dangling strips move (the bone route: its grids bin cloth around the body axis, so a grid
                        // over two trouser legs cannot follow each leg; cloth-presets.md 10-30: "trousers follow the legs").
                        // Off by default (the sandbox's BuildCloth parity); the plugin turns it on (AutoClothBones.cpp).
    bool packStraps;    // a rigid backpack (PackSway): only its strap tassels move. A tassel is a dangler piece no longer than 60% of
                        // the bag (the biggest piece) that does not reach the bag's top (wooden frame poles and the rain cover's
                        // poles fail both, measured 2026-11-15 on the vanilla packs); pinned over its top third (the buckle),
                        // free from 60% down. Everything else stays on its own bone.
    bool headTails;     // headwear (a head-slot item; 2026-11-16, the user: "the hachigane ... does nothing"): only its tails move,
                        // found by HeadTails.h (hang below the skull, narrow, beside or behind the head, free at the tip); each tail
                        // becomes a strip of its own (a chain), the band stays on its bone. Every other rule is skipped.
    bool stripsOnly;    // armour the class rule keeps still (heavy, medium, metal plate; 2026-11-21, the user: "heavy and medium armor is
                        // not going to do any bouncing", tassels and hanging strips excepted): only its dangler strips move, no draped
                        // sheets, no grids; everything else stays on its own bones (as packStraps, without the bag rules)
    bool bodysuitStill; // a bodysuit (head to feet, the Human Skin suits) is fitted: only its strips move (2026-11-21; the sweep had the
                        // skin suits moving 99.5% / stretching x70 as cloth). On by default.
    float sheetBelow;   // draped sheet (a cape hanging off the back): its piece must reach below pelvis - this (model units).
                        // 3.0 until 2026-11-15; the Barbarian cloak's hem stops at pelvis - 2.94 (female) / - 2.97 (male), so it
                        // never counted and only its hem moved. tests\sheet_sweep.cpp over all 219 vanilla armour meshes: 2.5
                        // changes none of them (2.0 would turn the captain's longcoats into sheets).
    float sheetOffAxis; // draped sheet: its piece's centre must sit at least this far (model units, across the ground) from the
                        // pelvis's vertical line - a cape hangs off the back or a side, a coat wraps the torso (2026-11-29, a tester:
                        // the Sleeveless Dustcoat F "incredibly broken and glitches around all over the place"). Its whole-garment piece
                        // centres 0.06 off the line, but 0.9 above the pelvis, in the gap between the body capsules, so the 0.6
                        // capsule test passed and the coat hung from the collar as a cape: 91% of its vertices cloth, up to 12% pushed
                        // into the body in one frame. Barbarian cloak 2.4-2.65; the other garments the rule took 0.06-0.3 (that coat,
                        // Manskin, KenshiRaces' race suits): tests\out\sheet_probe over 222 vanilla + 1,068 Workshop meshes.
    bool forceSheet;    // leaf.json "cloak": true (2026-11-24): whole-garment draped cloak mode. Ramps smoothly from 0 at the
                        // shoulder/collar top down to 0.85 across the whole cloak (including shoulder-wrapping or multi-layer cloaks
                        // like Warlord Cloak that otherwise miss sheetP and tear at the pelvisY cutoff). Default false.
    int pinMode;        // 0 = legacy body-relative rules (bit-exact default), 1 = PIN_AUTO (geodesic from body contact + rigid junctions),
                        // 2 = PIN_TOP (geodesic from top edge of each component), 3 = PIN_RIGID (geodesic from rigid-piece junctions)
    float pinRamp;      // geodesic distance (model units) over which looseness ramps 0 -> 1 in pinMode != 0 (default 2.5)
    float pinGap;       // rigid-junction weld distance (model units) for PIN_AUTO / PIN_RIGID (default 0.35)
    LooseParams() : gap(0.3f), fromY(0.0f), legRadius(0.62f), dangle(true), bodyDist(true), legMargin(0.5f), legwearStrips(false), packStraps(false), headTails(false), stripsOnly(false), bodysuitStill(true), sheetBelow(2.5f), sheetOffAxis(1.0f), forceSheet(false), pinMode(0), pinRamp(2.5f), pinGap(0.35f) {}
};

enum { PIN_LEGACY = 0, PIN_AUTO = 1, PIN_TOP = 2, PIN_RIGID = 3 };

struct LooseResult
{
    std::vector<float> loose;        // 0 rigid .. 1 free, per vertex (= the sandbox's g.garmentLoose)
    std::vector<float> dangle;       // the strip / sheet part of it
    std::vector<float> pinDist;      // geodesic distance from attachment seeds (filled when pinMode != PIN_LEGACY)
    std::vector<int> piece;          // mesh piece per vertex (ClothNet::Pieces)
    std::vector<int> stripPieces;    // pieces the dangler rule took for strips (ascending piece id)
    std::map<int, std::pair<V3, V3> > box;   // piece bounding boxes
    int danglers, sheets; bool rigidItem, legwear, footwear, bodysuit;
    int packStraps, packPoles;       // packStraps mode: tassels taken / dangler-shaped pieces kept still (poles)
    int headTails, headCandidates, headShort, headWrap, headFront, headTip;   // headTails mode: tails taken / groups looked at / why refused
    headtail::Skull skull;           // headTails mode: the skull the tails were measured from (its collider)
    bool skirt; int skirtBelow, skirtGap;   // legwear with nothing between the legs (2026-11-15): swings like a coat's skirt, not trousers
    float pelvisY;
    int cloakArmKept;                // leaf.json "cloak": vertices >= 50% on the arms kept on their arm (2026-11-30)
    int cloakArmFree;                // leaf.json "cloak": arm-skinned vertices behind the arm, left free as the back panel (2026-12-20)
    LooseResult() : danglers(0), sheets(0), rigidItem(false), legwear(false), footwear(false), bodysuit(false), packStraps(0), packPoles(0),
                    headTails(0), headCandidates(0), headShort(0), headWrap(0), headFront(0), headTip(0), skirt(false), skirtBelow(0), skirtGap(0), pelvisY(10.0f), cloakArmKept(0), cloakArmFree(0) {}
};

// leaf.json "cloak" (2026-12-20, the Wheatstraw Cape in game: "barely moves"): whether an arm-skinned vertex hangs BEHIND its arm at
// the bind pose (offset from the nearest point on the UpperArm-Forearm-Hand bones points backwards, -z, by more than 0.6 x its
// distance). That cape's author skinned most of its back panel to the upper arms (121 / 146 of its 210 / 242 arm-led vertices
// are behind the arm), so the quarter share kept the back stiff (6 % of the cape mostly cloth); a vertex behind the arm is the
// back panel and swings, one beside or in front of the arm is a drape and stays on the arm. False without the arm bones.
inline bool CloakArmBehind(const Skeleton& sk, const V3& q)
{
    static const char* const seg[4][2] = { { "Bip01 L UpperArm", "Bip01 L Forearm" }, { "Bip01 L Forearm", "Bip01 L Hand" },
                                           { "Bip01 R UpperArm", "Bip01 R Forearm" }, { "Bip01 R Forearm", "Bip01 R Hand" } };
    float bd = 1e9f; V3 nearP(0, 0, 0);
    for (int s = 0; s < 4; ++s)
    {
        const int a = sk.Find(seg[s][0]), b = sk.Find(seg[s][1]);
        if (a < 0 || b < 0 || (size_t)a >= sk.pos.size() || (size_t)b >= sk.pos.size()) continue;
        const V3 A = sk.pos[a], ab = sk.pos[b] - A;
        const float l2 = Dot(ab, ab); float tt = l2 > 1e-8f ? Dot(q - A, ab) / l2 : 0.0f; tt = tt < 0 ? 0 : (tt > 1 ? 1 : tt);
        const V3 c = A + ab * tt; const float dd = Len(q - c);
        if (dd < bd) { bd = dd; nearP = c; }
    }
    return bd < 1e8f && bd > 1e-6f && q.z - nearP.z < -0.6f * bd;
}

namespace detail
{
    struct Cap { V3 a, b; float r; };
    inline float SegDist(const V3& q, const Cap& c, float* tOut = 0)
    {
        const V3 ab = c.b - c.a; const float l2 = Dot(ab, ab);
        float tt = l2 > 1e-8f ? Dot(q - c.a, ab) / l2 : 0.0f; if (tOut) *tOut = tt; tt = tt < 0 ? 0 : (tt > 1 ? 1 : tt);
        return Len(q - (c.a + ab * tt));
    }
    // the sandbox's BuildCapsules list at the bind pose (fixed bead radii; the cloth's fitted radii are not used here)
    inline void BindCapsules(const Skeleton& s, float leg, std::vector<Cap>& out)
    {
        struct C { const char* a; const char* b; float r; float bTowardC; const char* c; };
        const C list[] = {
            { "Bip01 Spine1", "Bip01 Spine2", 1.35f, 0.4f, "Bip01 Neck" },
            { "Bip01 L Thigh", "Bip01 R Thigh", 1.25f, 0, 0 },
            { "Bip01 L Thigh", "Bip01 L Calf", leg, 0, 0 }, { "Bip01 R Thigh", "Bip01 R Calf", leg, 0, 0 },
            { "Bip01 L Calf", "Bip01 L Foot", 0.50f, 0, 0 }, { "Bip01 R Calf", "Bip01 R Foot", 0.50f, 0, 0 },
            { "Bip01 L UpperArm", "Bip01 L Forearm", 0.45f, 0, 0 }, { "Bip01 R UpperArm", "Bip01 R Forearm", 0.45f, 0, 0 },
            { "Bip01 L Forearm", "Bip01 L Hand", 0.38f, 0, 0 }, { "Bip01 R Forearm", "Bip01 R Hand", 0.38f, 0, 0 },
            { "Bip01 L UpperArm", "Bip01 R UpperArm", 0.85f, 0, 0 },
            { "Bip01 Neck", "Bip01 Head", 0.65f, 0, 0 },
        };
        out.clear();
        for (size_t i = 0; i < sizeof(list) / sizeof(list[0]); ++i)
        {
            const int a = s.Find(list[i].a), b = s.Find(list[i].b);
            if (a < 0 || b < 0) continue;
            V3 pb = s.pos[b];
            if (list[i].c) { const int c = s.Find(list[i].c); if (c >= 0) pb = pb + (s.pos[c] - pb) * list[i].bTowardC; }
            Cap cap; cap.a = s.pos[a]; cap.b = pb; cap.r = list[i].r;
            out.push_back(cap);
        }
    }
    inline long long BodyKey(int x, int y, int z) { return ((long long)(x + 4096) << 26) ^ ((long long)(y + 4096) << 13) ^ (long long)(z + 4096); }
}

// body: the body mesh's bind-pose positions (may be empty: distance to the capsules then)
inline void Loosen(const Garment& gm, const Skeleton& sk, const std::vector<V3>& body, const LooseParams& lp, LooseResult& R)
{
    using namespace detail;
    R = LooseResult();
    const size_t n = gm.N();
    if (!n || sk.name.empty()) return;
    std::vector<Cap> bindCaps; BindCapsules(sk, lp.legRadius, bindCaps);
    const int pel = sk.Find("Bip01 Pelvis");
    const float pelvisY = pel >= 0 ? sk.pos[pel].y : 10.0f;
    R.pelvisY = pelvisY;
    R.loose.assign(n, 0.0f);
    ClothNet::Pieces(gm.pos, &gm.tri, R.piece);
    const std::vector<int>& piece = R.piece;
    R.dangle.assign(n, 0.0f);
    std::vector<float>& dangle = R.dangle;
    std::vector<char> cloakBehind;   // leaf.json "cloak": arm-skinned vertices behind their arm (the back panel), left free
    if (lp.headTails)
    {   // headwear (HeadTails.h): each tail becomes a piece of its own (a strip -> one chain), pinned where it leaves the band;
        // everything else keeps the item's own weights. No other rule applies to a hat.
        typedef char V3IsThreeFloats[sizeof(V3) == 3 * sizeof(float) ? 1 : -1]; (void)sizeof(V3IsThreeFloats);
        R.rigidItem = true;
        const int hb = sk.Find("Bip01 Head"), nub = sk.Find("Bip01 HeadNub"), nk = sk.Find("Bip01 Neck");
        if (hb < 0 || nk < 0) return;
        const float head[3] = { sk.pos[hb].x, sk.pos[hb].y, sk.pos[hb].z }, neck[3] = { sk.pos[nk].x, sk.pos[nk].y, sk.pos[nk].z };
        const float nubP[3] = { nub >= 0 ? sk.pos[nub].x : 0.0f, nub >= 0 ? sk.pos[nub].y : 0.0f, nub >= 0 ? sk.pos[nub].z : 0.0f };
        R.skull = headtail::SkullFrom(head, nub >= 0 ? nubP : 0, neck);
        headtail::Found F;
        headtail::FindTails(R.skull, &gm.pos[0].x, n, 3, gm.tri.empty() ? 0 : &gm.tri[0], gm.tri.size() / 3, F);
        R.headTails = (int)F.tails.size(); R.headCandidates = F.candidates;
        R.headShort = F.rejectShort; R.headWrap = F.rejectWrap; R.headFront = F.rejectFront; R.headTip = F.rejectTip;
        int next = 0; for (size_t v = 0; v < n; ++v) if (R.piece[v] >= next) next = R.piece[v] + 1;
        for (size_t t = 0; t < F.tails.size(); ++t, ++next)
        {
            const std::vector<int>& vs = F.tails[t].verts;
            V3 lo = gm.pos[vs[0]], hi = gm.pos[vs[0]];
            for (size_t i = 0; i < vs.size(); ++i)
            {
                const int v = vs[i]; const V3& q = gm.pos[v];
                R.piece[v] = next; dangle[v] = F.share[v]; R.loose[v] = F.share[v];
                if (q.x < lo.x) lo.x = q.x; if (q.y < lo.y) lo.y = q.y; if (q.z < lo.z) lo.z = q.z;
                if (q.x > hi.x) hi.x = q.x; if (q.y > hi.y) hi.y = q.y; if (q.z > hi.z) hi.z = q.z;
            }
            R.box[next] = std::make_pair(lo, hi);
            R.stripPieces.push_back(next); ++R.danglers;
        }
        return;
    }
    std::map<int, bool> wrapsP, sheetP, isD;
    {
        std::map<int, std::pair<V3, V3> >& box = R.box; std::map<int, int> cnt; std::map<int, V3> sum;
        for (size_t v = 0; v < n; ++v)
        {
            const V3& q = gm.pos[v];
            sum[piece[v]] = sum[piece[v]] + q;
            std::map<int, std::pair<V3, V3> >::iterator it = box.find(piece[v]);
            if (it == box.end()) { box[piece[v]] = std::make_pair(q, q); cnt[piece[v]] = 1; continue; }
            V3& lo = it->second.first; V3& hi = it->second.second; ++cnt[piece[v]];
            if (q.x < lo.x) lo.x = q.x; if (q.y < lo.y) lo.y = q.y; if (q.z < lo.z) lo.z = q.z;
            if (q.x > hi.x) hi.x = q.x; if (q.y > hi.y) hi.y = q.y; if (q.z > hi.z) hi.z = q.z;
        }
        int bagP = -1; { int bc = 0; for (std::map<int, int>::iterator it = cnt.begin(); it != cnt.end(); ++it) if (it->second > bc) { bc = it->second; bagP = it->first; } }
        const float bagTop = bagP >= 0 ? box[bagP].second.y : 0.0f, bagH = bagP >= 0 ? box[bagP].second.y - box[bagP].first.y : 0.0f;
        for (std::map<int, std::pair<V3, V3> >::iterator it = box.begin(); it != box.end(); ++it)
        {
            const V3 sz = it->second.second - it->second.first;
            const float across = sz.x > sz.z ? sz.x : sz.z;
            const V3 cen = sum[it->first] * (1.0f / cnt[it->first]);
            float axisD = 1e9f;
            for (size_t c = 0; c < bindCaps.size(); ++c) { const float dd = SegDist(cen, bindCaps[c]); if (dd < axisD) axisD = dd; }
            const bool wrapsLimb = axisD < 0.3f && across > 0.6f;
            wrapsP[it->first] = wrapsLimb;
            const float thin = sz.x < sz.z ? sz.x : sz.z;
            bool d = lp.dangle && sz.y >= 0.6f && sz.y >= 2.5f * across && thin < 0.8f && !wrapsLimb && cnt[it->first] * 3 < (int)piece.size();
            if (d && lp.packStraps && (it->first == bagP || sz.y > 0.6f * bagH || it->second.second.y > bagTop - 0.3f)) { d = false; ++R.packPoles; }
            else if (d && lp.packStraps) ++R.packStraps;
            isD[it->first] = d; if (d) { ++R.danglers; R.stripPieces.push_back(it->first); }
            const bool sh = lp.dangle && !lp.packStraps && !lp.stripsOnly && !d && !wrapsLimb && axisD > 0.6f && sz.y >= 8.0f && cnt[it->first] * 20 >= (int)piece.size()
                         && it->second.second.y > pelvisY + 5.0f && it->second.first.y < pelvisY - lp.sheetBelow
                         && (pel < 0 || sqrtf((cen.x - sk.pos[pel].x) * (cen.x - sk.pos[pel].x) + (cen.z - sk.pos[pel].z) * (cen.z - sk.pos[pel].z)) >= lp.sheetOffAxis);
            sheetP[it->first] = sh; if (sh) ++R.sheets;
        }
        std::vector<float> cloakArm;   // leaf.json "cloak": each vertex's own weight share on the arm bones (empty: not a cloak sheet)
        if (lp.forceSheet && !lp.packStraps && !lp.stripsOnly)
        {
            float gTop = -1e9f, gBot = 1e9f;
            for (size_t v = 0; v < n; ++v) { if (gm.pos[v].y > gTop) gTop = gm.pos[v].y; if (gm.pos[v].y < gBot) gBot = gm.pos[v].y; }
            const float gH = gTop - gBot;
            if (gH > 4.0f)
            {
                // a mantle's side panels skinned to the arms mostly follow the arms (2026-11-30, the Wheatstraw Cape, Workshop
                // 2143799545: 30-33% of its 710 vertices are >= 50% on UpperArm / Forearm / Hand; fully freed, the arm swing threw them
                // over the head, grid stretch x3.46 at a jog; fully pinned, the grids shrank to a narrow back strip that stretched
                // x8.5). A vertex >= 50% on the arms keeps a quarter of its sheet share, below that it loses 1.5 x its arm share,
                // so the grids still span the panels while the arms carry them. The Warlord cloak has 0 arm-skinned vertices.
                std::vector<char> armBone(sk.name.size(), 0);
                for (size_t b = 0; b < sk.name.size(); ++b)
                {
                    const std::string& nm = sk.name[b];
                    armBone[b] = (nm.find("UpperArm") != std::string::npos || nm.find("Forearm") != std::string::npos ||
                                  nm.find("Hand") != std::string::npos || nm.find("Finger") != std::string::npos) ? 1 : 0;
                }
                cloakArm.assign(n, 0.0f);
                for (size_t v = 0; v < n; ++v)
                {
                    if (isD[piece[v]]) continue;
                    float r = (gTop - gm.pos[v].y) / gH * 2.0f - 0.25f;   // top ~12.5% (collar/shoulders) pinned; smooth ramp to 0.85
                    dangle[v] = r < 0 ? 0 : (r > 0.85f ? 0.85f : r);
                    float tot = 0.0f, arm = 0.0f;
                    for (int k = 0; k < IN_W; ++k)
                    {
                        const float w = gm.weight[v * IN_W + k]; const int bi = gm.bone[v * IN_W + k];
                        if (!(w > 0.0f) || !(w < 1e30f)) continue;
                        tot += w; if (bi >= 0 && (size_t)bi < armBone.size() && armBone[bi]) arm += w;
                    }
                    cloakArm[v] = tot > 0.0f ? arm / tot : 0.0f;   // applied after the sheet / strip pass below, so nothing frees them again
                    if (cloakArm[v] >= 0.5f && CloakArmBehind(sk, gm.pos[v])) { if (cloakBehind.size() != n) cloakBehind.assign(n, 0); cloakBehind[v] = 1; }
                }
                ++R.sheets;
            }
        }
        for (size_t v = 0; v < n; ++v)
        {
            if (sheetP[piece[v]])
            {
                const std::pair<V3, V3>& b = box[piece[v]];
                float r = (b.second.y - gm.pos[v].y) / (b.second.y - b.first.y) * 2.0f - 0.1f;
                const float sv = r < 0 ? 0 : (r > 0.8f ? 0.8f : r);
                if (sv > dangle[v]) dangle[v] = sv;
                continue;
            }
            if (!isD[piece[v]]) continue;
            const std::pair<V3, V3>& b = box[piece[v]];
            const float u = (b.second.y - gm.pos[v].y) / (b.second.y - b.first.y);   // 0 at the strip's top .. 1 at its end
            float r = lp.packStraps ? u * 2.5f - 0.5f : u * 6.0f - 0.25f;           // pack tassel: the buckle third stays on the bag
            dangle[v] = r < 0 ? 0 : (r > 1 ? 1 : r);
        }
        if (cloakArm.size() == n)
            for (size_t v = 0; v < n; ++v)
            {
                if (isD[piece[v]]) continue;   // a strip keeps its own ramp
                const float share = cloakArm[v];
                if (cloakBehind.size() == n && cloakBehind[v]) { ++R.cloakArmFree; continue; }   // behind the arm: the back panel swings
                if (share >= 0.5f) { dangle[v] *= 0.25f; ++R.cloakArmKept; }
                else if (share > 0.0f) dangle[v] *= 1.0f - 1.5f * share;
            }
    }
    {   // rigid item: >= 85% of vertices follow one bone
        std::map<int, int> dom;
        for (size_t v = 0; v < n; ++v)
        {
            int best = -1; float bw = 0;
            for (int k = 0; k < IN_W; ++k) if (gm.weight[v * IN_W + k] > bw) { bw = gm.weight[v * IN_W + k]; best = gm.bone[v * IN_W + k]; }
            ++dom[best];
        }
        int top = 0; for (std::map<int, int>::iterator it = dom.begin(); it != dom.end(); ++it) if (it->second > top) top = it->second;
        R.rigidItem = top >= (int)(n * 0.85f);
    }
    {
        float topY = -1e9f; for (size_t v = 0; v < n; ++v) if (gm.pos[v].y > topY) topY = gm.pos[v].y;
        R.legwear = topY < pelvisY + 4.0f && topY > pelvisY - 9.0f;
        R.footwear = topY < pelvisY - 3.5f;
        float lowY = 1e9f; for (size_t v = 0; v < n; ++v) if (gm.pos[v].y < lowY) lowY = gm.pos[v].y;
        float headY = pelvisY + 9.5f;
        if (!body.empty()) { headY = -1e9f; for (size_t i = 0; i < body.size(); ++i) if (body[i].y > headY) headY = body[i].y; }
        R.bodysuit = topY > headY - 1.5f && lowY < pelvisY - 8.0f;
        if (R.legwear)
        {   // skirt vs trousers (2026-11-15, the user: "can it not intelligently see that it's a skirt"): trousers have inner-leg
            // surfaces in the gap between the legs below the crotch; a skirt has none. Vanilla sweep (male meshes, pelvis - 1.7
            // .. pelvis - 8, |x| < 0.45, |z| < 0.6 x the race's thigh length): Armoured Rag Skirt 0.0%; every trousers 5.9-22.5%;
            // Rag Loincloth 2.7%. A skirt: under 1.5% of at least 200 vertices.
            float race = 1.0f;
            { const int lt = sk.Find("Bip01 L Thigh"), lc = sk.Find("Bip01 L Calf"); if (lt >= 0 && lc >= 0) race = Len(sk.pos[lc] - sk.pos[lt]) / 4.47f; }
            if (!(race > 0.5f)) race = 0.5f; if (race > 2.0f) race = 2.0f;
            for (size_t v = 0; v < n; ++v)
            {
                const V3& q = gm.pos[v];
                if (!(q.y < pelvisY - 1.7f * race && q.y > pelvisY - 8.0f * race)) continue;
                ++R.skirtBelow;
                if (fabsf(q.x) < 0.45f * race && fabsf(q.z) < 0.6f * race) ++R.skirtGap;
            }
            R.skirt = R.skirtBelow >= 200 && R.skirtGap * 1000 < R.skirtBelow * 15;
        }
    }
    const float BC = 0.5f; const int BR = 4;
    std::map<long long, std::vector<int> > bodyGrid;
    const bool useBody = lp.bodyDist && !body.empty();
    if (useBody)
        for (size_t i = 0; i < body.size(); ++i)
            bodyGrid[BodyKey((int)floorf(body[i].x / BC), (int)floorf(body[i].y / BC), (int)floorf(body[i].z / BC))].push_back((int)i);
    std::vector<float> distV(n, 1e9f);
    for (size_t v = 0; v < n; ++v)
    {
        const V3& q = gm.pos[v];
        float d = 1e9f;
        if (useBody)
        {
            const int cx = (int)floorf(q.x / BC), cy = (int)floorf(q.y / BC), cz = (int)floorf(q.z / BC);
            for (int dx = -BR; dx <= BR; ++dx) for (int dy = -BR; dy <= BR; ++dy) for (int dz = -BR; dz <= BR; ++dz)
            {
                std::map<long long, std::vector<int> >::const_iterator it = bodyGrid.find(BodyKey(cx + dx, cy + dy, cz + dz));
                if (it == bodyGrid.end()) continue;
                for (size_t k = 0; k < it->second.size(); ++k) { const float dd = Len(q - body[it->second[k]]); if (dd < d) d = dd; }
            }
        }
        else
            for (size_t c = 0; c < bindCaps.size(); ++c) { const float dd = SegDist(q, bindCaps[c]) - bindCaps[c].r; if (dd < d) d = dd; }
        distV[v] = d;
    }
    std::map<int, bool> tightP;
    {
        std::map<int, std::vector<float> > below;
        for (size_t v = 0; v < n; ++v) if (gm.pos[v].y < pelvisY - 0.5f && wrapsP[piece[v]]) below[piece[v]].push_back(distV[v]);
        for (std::map<int, std::vector<float> >::iterator it = below.begin(); it != below.end(); ++it)
        {
            if (it->second.size() < 50) continue;
            std::sort(it->second.begin(), it->second.end());
            if (it->second[it->second.size() / 2] < 0.5f) tightP[it->first] = true;
        }
    }
    if (lp.pinMode != PIN_LEGACY)
    {   // Auto-rig v2 (B1 + B3): geodesic attachment-based pin field + shape-based strip/chain detection
        std::map<long long, int> weldMap;
        std::vector<int> v2w(n, 0);
        std::vector<V3> wPos;
        for (size_t v = 0; v < n; ++v)
        {
            const V3& q = gm.pos[v];
            const long long k = BodyKey((int)floorf(q.x * 100.0f + 0.5f), (int)floorf(q.y * 100.0f + 0.5f), (int)floorf(q.z * 100.0f + 0.5f));
            std::map<long long, int>::iterator it = weldMap.find(k);
            if (it == weldMap.end()) { const int id = (int)wPos.size(); weldMap[k] = id; wPos.push_back(q); v2w[v] = id; }
            else v2w[v] = it->second;
        }
        const size_t nw = wPos.size();
        std::vector<std::vector<std::pair<int, float> > > adj(nw);
        for (size_t t = 0; t + 2 < gm.tri.size(); t += 3)
        {
            const int a = v2w[gm.tri[t]], b = v2w[gm.tri[t + 1]], c = v2w[gm.tri[t + 2]];
            const int e[3][2] = { { a, b }, { b, c }, { c, a } };
            for (int k = 0; k < 3; ++k)
            {
                const int u = e[k][0], w = e[k][1];
                if (u == w) continue;
                const float d = Len(wPos[u] - wPos[w]);
                adj[u].push_back(std::make_pair(w, d));
                adj[w].push_back(std::make_pair(u, d));
            }
        }
        std::vector<char> seed(nw, 0);
        std::map<int, bool> rigidPiece;
        for (std::map<int, std::pair<V3, V3> >::const_iterator it = R.box.begin(); it != R.box.end(); ++it)
        {
            int pc = it->first, tot = 0, close = 0;
            for (size_t v = 0; v < n; ++v) if (R.piece[v] == pc) { ++tot; if (distV[v] < lp.gap) ++close; }
            rigidPiece[pc] = wrapsP[pc] || (tot > 0 && close * 2 >= tot);
        }
        const float pg = lp.pinGap > 0.05f ? lp.pinGap : 0.35f;
        std::map<long long, std::vector<int> > rigidGrid;
        if (lp.pinMode == PIN_AUTO || lp.pinMode == PIN_RIGID)
        {
            for (size_t v = 0; v < n; ++v)
            {
                if (!rigidPiece[R.piece[v]]) continue;
                const V3& q = gm.pos[v];
                rigidGrid[BodyKey((int)floorf(q.x / pg), (int)floorf(q.y / pg), (int)floorf(q.z / pg))].push_back((int)v);
            }
        }
        for (size_t v = 0; v < n; ++v)
        {
            const int w = v2w[v];
            if (lp.pinMode == PIN_AUTO && distV[v] < lp.gap) { seed[w] = 1; continue; }
            if ((lp.pinMode == PIN_AUTO || lp.pinMode == PIN_RIGID) && !rigidPiece[R.piece[v]] && !rigidGrid.empty())
            {
                const V3& q = gm.pos[v];
                const int cx = (int)floorf(q.x / pg), cy = (int)floorf(q.y / pg), cz = (int)floorf(q.z / pg);
                bool hit = false;
                for (int dx = -1; dx <= 1 && !hit; ++dx) for (int dy = -1; dy <= 1 && !hit; ++dy) for (int dz = -1; dz <= 1 && !hit; ++dz)
                {
                    std::map<long long, std::vector<int> >::const_iterator it = rigidGrid.find(BodyKey(cx + dx, cy + dy, cz + dz));
                    if (it == rigidGrid.end()) continue;
                    for (size_t k = 0; k < it->second.size(); ++k) if (Len(q - gm.pos[it->second[k]]) <= pg) { hit = true; break; }
                }
                if (hit) seed[w] = 1;
            }
        }
        for (std::map<int, std::pair<V3, V3> >::const_iterator it = R.box.begin(); it != R.box.end(); ++it)
        {
            const int pc = it->first;
            bool hasSeed = false;
            if (lp.pinMode != PIN_TOP)
                for (size_t v = 0; v < n; ++v) if (R.piece[v] == pc && seed[v2w[v]]) { hasSeed = true; break; }
            if (hasSeed) continue;
            const float topY = it->second.second.y, h = topY - it->second.first.y;
            const float cut = topY - (h > 0.2f ? h * 0.12f : 0.05f);
            for (size_t v = 0; v < n; ++v) if (R.piece[v] == pc && gm.pos[v].y >= cut) seed[v2w[v]] = 1;
        }
        std::vector<float> distW(nw, 1e30f);
        std::vector<std::pair<float, int> > heap;
        for (size_t w = 0; w < nw; ++w) if (seed[w]) { distW[w] = 0.0f; heap.push_back(std::make_pair(0.0f, (int)w)); }
        while (!heap.empty())
        {
            const std::pair<float, int> cur = heap[0];
            heap[0] = heap.back(); heap.pop_back();
            size_t idx = 0;
            for (;;)
            {
                size_t l = idx * 2 + 1, r = l + 1, sm = idx;
                if (l < heap.size() && (heap[l].first < heap[sm].first || (heap[l].first == heap[sm].first && heap[l].second < heap[sm].second))) sm = l;
                if (r < heap.size() && (heap[r].first < heap[sm].first || (heap[r].first == heap[sm].first && heap[r].second < heap[sm].second))) sm = r;
                if (sm == idx) break;
                std::swap(heap[idx], heap[sm]); idx = sm;
            }
            if (cur.first > distW[cur.second] + 1e-6f) continue;
            const std::vector<std::pair<int, float> >& nb = adj[cur.second];
            for (size_t i = 0; i < nb.size(); ++i)
            {
                const int nxt = nb[i].first; const float nd = cur.first + nb[i].second;
                if (nd + 1e-6f < distW[nxt])
                {
                    distW[nxt] = nd;
                    heap.push_back(std::make_pair(nd, nxt));
                    size_t c = heap.size() - 1;
                    while (c > 0)
                    {
                        size_t p = (c - 1) / 2;
                        if (heap[c].first < heap[p].first || (heap[c].first == heap[p].first && heap[c].second < heap[p].second)) { std::swap(heap[c], heap[p]); c = p; }
                        else break;
                    }
                }
            }
        }
        R.pinDist.assign(n, 0.0f);
        const float ramp = lp.pinRamp > 0.1f ? lp.pinRamp : 2.5f;
        for (size_t v = 0; v < n; ++v)
        {
            const float d = distW[v2w[v]] < 1e20f ? distW[v2w[v]] : 0.0f;
            R.pinDist[v] = d;
            float t = d / ramp; if (t < 0.0f) t = 0.0f; if (t > 1.0f) t = 1.0f;
            R.loose[v] = t * t * (3.0f - 2.0f * t);
            if (R.footwear) R.loose[v] = 0.0f;
        }
        R.stripPieces.clear(); R.danglers = 0;
        std::vector<int> comp(nw, -1); int nComp = 0;
        std::vector<int> qbuf;
        for (size_t w = 0; w < nw; ++w)
        {
            if (comp[w] >= 0 || !(distW[w] > 0.05f && distW[w] < 1e20f)) continue;
            comp[w] = nComp; qbuf.clear(); qbuf.push_back((int)w);
            for (size_t qi = 0; qi < qbuf.size(); ++qi)
            {
                const std::vector<std::pair<int, float> >& nb = adj[qbuf[qi]];
                for (size_t i = 0; i < nb.size(); ++i)
                {
                    const int nxt = nb[i].first;
                    if (comp[nxt] < 0 && distW[nxt] > 0.05f && distW[nxt] < 1e20f) { comp[nxt] = nComp; qbuf.push_back(nxt); }
                }
            }
            ++nComp;
        }
        int nextPiece = 0; for (size_t v = 0; v < n; ++v) if (R.piece[v] >= nextPiece) nextPiece = R.piece[v] + 1;
        for (int ci = 0; ci < nComp; ++ci)
        {
            std::vector<int> vs; float maxD = 0.0f;
            for (size_t v = 0; v < n; ++v) if (comp[v2w[v]] == ci) { vs.push_back((int)v); if (R.pinDist[v] > maxD) maxD = R.pinDist[v]; }
            if (vs.size() < 12 || maxD < 0.8f) continue;
            std::vector<float> widths;
            for (int sl = 1; sl <= 4; ++sl)
            {
                const float d0 = maxD * (sl - 0.5f) / 5.0f, d1 = maxD * (sl + 0.5f) / 5.0f;
                V3 lo(1e9f, 1e9f, 1e9f), hi(-1e9f, -1e9f, -1e9f); int sc = 0;
                for (size_t i = 0; i < vs.size(); ++i)
                {
                    const int v = vs[i]; if (R.pinDist[v] < d0 || R.pinDist[v] > d1) continue;
                    const V3& p = gm.pos[v];
                    if (p.x < lo.x) lo.x = p.x; if (p.y < lo.y) lo.y = p.y; if (p.z < lo.z) lo.z = p.z;
                    if (p.x > hi.x) hi.x = p.x; if (p.y > hi.y) hi.y = p.y; if (p.z > hi.z) hi.z = p.z;
                    ++sc;
                }
                if (sc >= 2) widths.push_back(Len(hi - lo));
            }
            if (widths.empty()) continue;
            std::sort(widths.begin(), widths.end());
            const float medW = widths[widths.size() / 2];
            if (maxD >= 2.2f * (medW > 0.05f ? medW : 0.05f) && medW < 1.8f)
            {
                V3 lo = gm.pos[vs[0]], hi = gm.pos[vs[0]];
                for (size_t i = 0; i < vs.size(); ++i)
                {
                    const int v = vs[i]; const V3& p = gm.pos[v];
                    R.piece[v] = nextPiece;
                    if (p.x < lo.x) lo.x = p.x; if (p.y < lo.y) lo.y = p.y; if (p.z < lo.z) lo.z = p.z;
                    if (p.x > hi.x) hi.x = p.x; if (p.y > hi.y) hi.y = p.y; if (p.z > hi.z) hi.z = p.z;
                }
                R.box[nextPiece] = std::make_pair(lo, hi);
                R.stripPieces.push_back(nextPiece); ++R.danglers; ++nextPiece;
            }
        }
        if (R.footwear) { R.stripPieces.clear(); R.danglers = 0; }
        return;
    }
    for (size_t v = 0; v < n; ++v)
    {
        const V3& q = gm.pos[v];
        const float d = distV[v];
        const bool tight = tightP.count(piece[v]) > 0;
        const float gap = lp.gap + (tight ? 0.5f : (R.legwear ? lp.legMargin : 0.0f));
        float l = (d - gap) / 0.9f; l = l < 0 ? 0 : (l > 1 ? 1 : l);
        const float fromY = pelvisY + lp.fromY;
        float h = (fromY - q.y) / 3.0f; h = h < 0 ? 0 : (h > 1 ? 1 : h);
        float armW = 0, lowArmW = 0;
        for (int k = 0; k < IN_W; ++k)
        {
            const int bi = gm.bone[v * IN_W + k];
            if (bi < 0 || bi >= (int)sk.name.size()) continue;
            const std::string& bn = sk.name[bi];
            const float w = gm.weight[v * IN_W + k];
            if (bn.find("Arm") != std::string::npos || bn.find("Forearm") != std::string::npos || bn.find("Hand") != std::string::npos || bn.find("Finger") != std::string::npos || bn.find("Foot") != std::string::npos || bn.find("Toe") != std::string::npos) armW += w;
            if (bn.find("Forearm") != std::string::npos || bn.find("Hand") != std::string::npos || bn.find("Foot") != std::string::npos || bn.find("Toe") != std::string::npos) lowArmW += w;
        }
        const bool stripsNow = lp.stripsOnly || (lp.bodysuitStill && R.bodysuit);   // only dangler strips: no grids, no draped sheets
        float lv = (R.rigidItem || lp.packStraps || stripsNow || (R.legwear && lp.legwearStrips && !R.skirt)) ? 0.0f : l * h;
        if (dangle[v] > lv && !(stripsNow && sheetP[piece[v]])) lv = dangle[v];
        if (armW > 0.5f && !(cloakBehind.size() == n && cloakBehind[v])) lv = (d < 0.6f || (lowArmW > 0.5f && d < 1.0f)) ? 0.0f : lv * 0.5f;
        if (R.footwear) lv = 0;
        R.loose[v] = lv;
    }
    if (R.footwear) { R.stripPieces.clear(); R.danglers = 0; }
}

// ------------------------------------------------------------------ the rig
struct Params
{
    LooseParams loose;
    float cell;          // wanted spacing between cloth bones (model units; 10 = 1 m); grows to fit the bone budget
    float minLoose;      // vertices looser than this get cloth weights; the rest keep their own
    float spanMaxDeg;    // one grid covers at most this arc around the body
    float fullClothRow;  // grid vertices from this row down are cloth only (share ramps to 1 over the row above); 0 = off (2026-11-15)
    float gapDeg;        // an empty arc this wide splits two spans
    int maxRows, maxCols, maxGrids, maxChains, maxChainLinks;
    int boneLimit;       // per submesh (Kenshi's skin.hlsl: BONES 60)
    int maxWeights;      // per RIGGED vertex, 1..3 (Kenshi's skin shader reads 3; untouched vertices always keep their own 3)
    float minWeight;     // weights below this are dropped (then the rest renormalised)
    int minGridVerts;    // a span with fewer loose vertices is not rigged (its vertices keep their own weights)
    int maxTries;        // budget loop
    bool wrapGrids;      // true = keep 360-deg spans (>= 330 deg) as one cylindrical wrapped grid (no unjoined seam)
    Params() : cell(2.0f), minLoose(0.05f), spanMaxDeg(150.0f), fullClothRow(0.0f), gapDeg(15.0f), maxRows(rig::MAX_ROWS), maxCols(rig::MAX_COLS),
               maxGrids(rig::MAX_RIGS), maxChains(rig::MAX_RIGS), maxChainLinks(8), boneLimit(SKIN_BONES), maxWeights(MAX_W),
               minWeight(0.01f), minGridVerts(12), maxTries(16), wrapGrids(false) {}
};

struct Bone
{
    std::string name;
    int parent;              // body bone index (the heaviest attach bone)
    V3 pos;                  // bind position, model space
    V3 X, Y, Z;              // bind frame (columns of the bind rotation), from the rig's neighbours
    Quat rot;                // = QFromAxes(X, Y, Z)
    int attachB[MAX_W]; float attachW[MAX_W];   // body weights this bone follows at rest (pins: exactly)
    int grid, row, col;      // grid bone (-1 if not)
    int chain, link;         // chain bone (-1 if not); link 0 = "01" (pinned)
    int verts;               // garment vertices weighted to it
    float loose;             // the cloth share of the vertices it carries (weighted mean): how free a driver should let it swing
    Bone() : parent(-1), grid(-1), row(-1), col(-1), chain(-1), link(-1), verts(0), loose(0) { for (int k = 0; k < MAX_W; ++k) { attachB[k] = -1; attachW[k] = 0; } }
};

struct Grid
{
    std::string name;        // the <name> part of LEAF_cloth_<name>_r_c
    int rows, cols;
    std::vector<int> bone;   // rows x cols, row-major, row 0 first: index into Result::bones
    V3 out;                  // outward direction (model space) at the span's middle: GridCloth's "back"
    float a0, a1;            // span, radians around the body axis (a0 may be < 0 / a1 > 2 pi: unwrapped)
    int verts;
    bool wrap;               // true = cylindrical wrap (column cols-1 links to column 0 in GridCloth)
    Grid() : rows(0), cols(0), out(0, 0, 1), a0(0), a1(0), verts(0), wrap(false) {}
};

struct Chain { std::string name; std::vector<int> bone; int piece, verts; float length; Chain() : piece(-1), verts(0), length(0) {} };
// a pack's bag as colliders for its own tassels (2026-11-15, user: "the tassels ... are clipping" into the backpack): capsules in
// bind (model) space, carried by one body bone (the bag's dominant bone); the driver adds them to the CHAINS only
struct BagCap { int bone; V3 a, b; float r; BagCap() : bone(-1), r(0) {} };
enum { MAX_BAG_CAPS = 4 };

struct Report
{
    int vertices, looseVerts, riggedVerts, keptVerts, unweightedIn, unweightedOut, prunedVerts;
    int hemFullCloth;        // grid vertices whose cloth share the fullClothRow ramp raised (2026-11-15)
    float maxDropped;        // largest weight share dropped by the 3-weight prune (vertices with share > 0)
    int maxWeightsPerVertex;
    float weightSumErr;      // max |sum - 1| over weighted vertices
    float bindError;         // max distance between the rigged garment at the bind pose and the original (units)
    float bindNormalError;
    std::vector<int> subBody, subCloth;   // bones per submesh
    int maxSubBones;
    int clothBones, gridCount, chainCount, tries, stripsSkipped, spansSkipped;
    float cellUsed;
    int scanCloth, scanChain, scanRejected;   // rig::ScanBones on the generated names
    bool nonFinite;
    Report() : vertices(0), looseVerts(0), riggedVerts(0), keptVerts(0), unweightedIn(0), unweightedOut(0), prunedVerts(0), hemFullCloth(0), maxDropped(0),
               maxWeightsPerVertex(0), weightSumErr(0), bindError(0), bindNormalError(0), maxSubBones(0), clothBones(0), gridCount(0),
               chainCount(0), tries(0), stripsSkipped(0), spansSkipped(0), cellUsed(0), scanCloth(0), scanChain(0), scanRejected(0), nonFinite(false) {}
};

struct Result
{
    bool ok; std::string error;
    std::string name;        // sanitised garment name
    int bodyBones;           // cloth bone k has extended-skeleton index bodyBones + k
    std::vector<Bone> bones;
    std::vector<Grid> grids;
    std::vector<Chain> chains;
    std::vector<BagCap> bagCaps;   // packs only (Params.loose.packStraps): the bag, for its tassels
    std::vector<int> wb;     // MAX_W per vertex: extended-skeleton bone indices (-1 unused), heaviest first
    std::vector<float> ww;   // MAX_W per vertex, normalised
    std::vector<float> share;// cloth share per vertex (0 = own weights kept)
    LooseResult loose;
    Report rep;
    std::vector<std::string> log;   // every rule that fired, one line each
    Result() : ok(false), bodyBones(0) {}
};

// [A-Za-z0-9-] only (underscores would make the convention parse ambiguous with _g / _s / _r / _c), at most 24 characters
inline std::string SanitiseName(const std::string& in)
{
    std::string s;
    for (size_t i = 0; i < in.size() && s.size() < 24; ++i)
    {
        const char c = in[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-') s += c;
    }
    if (s.empty()) s = "garment";
    return s;
}

namespace detail
{
    inline float Angle(const V3& p, const V3& axis)
    {
        float a = atan2f(p.x - axis.x, p.z - axis.z);   // 0 = +Z = the wearer's front
        if (a < 0) a += 6.2831853f;
        if (!(a >= 0 && a < 6.2831853f)) a = 0;
        return a;
    }
    inline float Median(std::vector<float>& v, float dflt) { if (v.empty()) return dflt; std::sort(v.begin(), v.end()); return v[v.size() / 2]; }
    inline std::string Num(int v)
    {
        char t[16]; int n = 0; const bool neg = v < 0; unsigned int u = neg ? 0u - (unsigned int)v : (unsigned int)v;
        do { t[n++] = (char)('0' + u % 10); u /= 10; } while (u && n < 12);
        std::string s(neg ? "-" : ""); while (n) s += t[--n]; return s;
    }
    inline std::string Num2(int v) { return v < 10 ? "0" + Num(v) : Num(v); }
    inline std::string Fmt(const char* f, double a, double b = 0, double c = 0, double d = 0)
    {
        char buf[256];
#ifdef _MSC_VER
        _snprintf(buf, sizeof(buf) - 1, f, a, b, c, d);
#else
        snprintf(buf, sizeof(buf) - 1, f, a, b, c, d);
#endif
        buf[sizeof(buf) - 1] = 0; return buf;
    }
    // the garment's own weights the way Kenshi's GPU reads them: the 3 heaviest, renormalised
    inline int Own3(const Garment& g, size_t v, int* b, float* w)
    {
        int n = 0; int B[IN_W]; float W[IN_W];
        for (int k = 0; k < IN_W; ++k) { const int bb = g.bone[v * IN_W + k]; const float x = g.weight[v * IN_W + k]; if (bb < 0 || !(x > 0)) continue; B[n] = bb; W[n] = x; ++n; }
        for (int i = 0; i < n; ++i) for (int j = i + 1; j < n; ++j) if (W[j] > W[i] || (W[j] == W[i] && B[j] < B[i])) { std::swap(W[i], W[j]); std::swap(B[i], B[j]); }
        if (n > MAX_W) n = MAX_W;
        float s = 0; for (int i = 0; i < n; ++i) s += W[i];
        for (int i = 0; i < n; ++i) { b[i] = B[i]; w[i] = s > 0 ? W[i] / s : 0; }
        return n;
    }
    // frame of grid bone (r, c) from its neighbours' positions: X across (increasing column), Y up (toward row 0)
    inline void GridFrame(const V3* p, int R, int C, int r, int c, V3& X, V3& Y, V3& Z)
    {
        const int cl = c > 0 ? c - 1 : c, cr = c < C - 1 ? c + 1 : c, ru = r > 0 ? r - 1 : r, rd = r < R - 1 ? r + 1 : r;
        V3 x = p[r * C + cr] - p[r * C + cl], y = p[ru * C + c] - p[rd * C + c];
        y = Norm(y, V3(0, 1, 0));
        x = x - y * Dot(x, y);
        if (Len(x) < 1e-6f) { x = Cross(y, V3(0, 0, 1)); if (Len(x) < 1e-6f) x = Cross(y, V3(1, 0, 0)); }
        x = Norm(x, V3(1, 0, 0));
        X = x; Y = y; Z = Cross(x, y);
    }
    // frame of chain link k: Y up the chain (toward link 0), X = world X made perpendicular
    inline void ChainFrame(const V3* p, int n, int k, V3& X, V3& Y, V3& Z)
    {
        const int ku = k > 0 ? k - 1 : k, kd = k < n - 1 ? k + 1 : k;
        V3 y = Norm(p[ku] - p[kd], V3(0, 1, 0));
        V3 x = V3(1, 0, 0) - y * y.x;
        if (Len(x) < 1e-4f) x = V3(0, 0, 1) - y * y.z;
        x = Norm(x, V3(1, 0, 0));
        X = x; Y = y; Z = Cross(x, y);
    }
    // skin matrix of a bone that moved from (pb, Xb Yb Zb) to (pp, Xp Yp Zp): S = Rp Rb^T, t = pp - S pb
    inline M34 FrameMatrix(const V3& pb, const V3& Xb, const V3& Yb, const V3& Zb, const V3& pp, const V3& Xp, const V3& Yp, const V3& Zp)
    {
        M34 m;
        const float P[3][3] = { { Xp.x, Xp.y, Xp.z }, { Yp.x, Yp.y, Yp.z }, { Zp.x, Zp.y, Zp.z } };   // P[k] = column k
        const float B[3][3] = { { Xb.x, Xb.y, Xb.z }, { Yb.x, Yb.y, Yb.z }, { Zb.x, Zb.y, Zb.z } };
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) m.m[i][j] = P[0][i] * B[0][j] + P[1][i] * B[1][j] + P[2][i] * B[2][j];
        const V3 sp = m.Dir(pb);
        m.m[0][3] = pp.x - sp.x; m.m[1][3] = pp.y - sp.y; m.m[2][3] = pp.z - sp.z;
        return m;
    }

    struct Span { float a0, a1; bool wrap; std::vector<int> verts; Span() : a0(0), a1(0), wrap(false) {} };
    struct Cand { int b; float w; };
    inline bool CandLess(const Cand& a, const Cand& b) { return a.w > b.w || (a.w == b.w && a.b < b.b); }
}

// One pass at a given cell size and chain count. Fills bones / grids / chains / weights (not the report).
inline void BuildPass(const Garment& gm, const Skeleton& sk, const Params& P, float cell, int chainsAllowed, Result& R)
{
    using namespace detail;
    const LooseResult& L = R.loose;
    const size_t n = gm.N();
    const int nb = (int)sk.name.size();
    R.bones.clear(); R.grids.clear(); R.chains.clear();
    R.share.assign(n, 0.0f); R.rep.hemFullCloth = 0;
    R.rep.stripsSkipped = 0; R.rep.spansSkipped = 0;
    const int pel = sk.Find("Bip01 Pelvis");
    const V3 axis = pel >= 0 ? sk.pos[pel] : V3(0, 10, 0);
    // per vertex: cloth bones + weights (up to 3), later merged with the body weights
    std::vector<int> cb(n * MAX_W, -1); std::vector<float> cw(n * MAX_W, 0.0f);
    std::vector<char> taken(n, 0);
    // ---- chains: the dangler rule's strips, biggest first
    {
        std::vector<std::pair<int, int> > order;   // (-count, piece)
        std::map<int, int> cnt; for (size_t v = 0; v < n; ++v) ++cnt[L.piece[v]];
        for (size_t i = 0; i < L.stripPieces.size(); ++i) order.push_back(std::make_pair(-cnt[L.stripPieces[i]], L.stripPieces[i]));
        std::sort(order.begin(), order.end());
        int made = 0;
        for (size_t i = 0; i < order.size(); ++i)
        {
            if (made >= chainsAllowed || made >= P.maxChains) { ++R.rep.stripsSkipped; continue; }
            const int pc = order[i].second;
            std::map<int, std::pair<V3, V3> >::const_iterator bx = L.box.find(pc);
            if (bx == L.box.end()) continue;
            const bool useGeo = L.pinDist.size() == n;
            float top = bx->second.second.y, bot = bx->second.first.y, len = top - bot;
            float minD = 1e9f, maxD = 0.0f;
            if (useGeo)
            {
                for (size_t v = 0; v < n; ++v) if (L.piece[v] == pc) { if (L.pinDist[v] < minD) minD = L.pinDist[v]; if (L.pinDist[v] > maxD) maxD = L.pinDist[v]; }
                len = maxD - minD;
            }
            if (!(len > 1e-3f)) { ++R.rep.stripsSkipped; continue; }
            const float chainCell = cell * 0.35f > 0.4f ? cell * 0.35f : 0.4f;
            int N = (int)floorf(len / chainCell + 0.5f) + 1; if (N < 2) N = 2; if (N > P.maxChainLinks) N = P.maxChainLinks; if (N > rig::MAX_CHAIN) N = rig::MAX_CHAIN;
            Chain ch; ch.piece = pc; ch.length = len;
            ch.name = R.name + "_s" + Num((int)R.chains.size());
            std::vector<V3> lp(N);
            const V3 boxC = (bx->second.first + bx->second.second) * 0.5f;
            for (int k = 0; k < N; ++k)
            {
                if (useGeo)
                {
                    const float d = minD + len * k / (float)(N - 1), dd = len / (float)(N - 1) * 0.75f;
                    V3 s(0, 0, 0); int c = 0;
                    for (size_t v = 0; v < n; ++v) if (L.piece[v] == pc && fabsf(L.pinDist[v] - d) <= dd) { s = s + gm.pos[v]; ++c; }
                    lp[k] = c ? s * (1.0f / (float)c) : boxC;
                }
                else
                {
                    const float y = top - len * k / (float)(N - 1), dy = len / (float)(N - 1) * 0.75f;
                    V3 s(0, 0, 0); int c = 0;
                    for (size_t v = 0; v < n; ++v) if (L.piece[v] == pc && fabsf(gm.pos[v].y - y) <= dy) { s = s + gm.pos[v]; ++c; }
                    lp[k] = c ? V3(s.x / c, y, s.z / c) : V3(boxC.x, y, boxC.z);
                }
            }
            for (int k = 0; k < N; ++k)
            {
                Bone b; b.name = "LEAF_chain_" + ch.name + "_" + Num2(k + 1); b.pos = lp[k]; b.chain = (int)R.chains.size(); b.link = k;
                ChainFrame(&lp[0], N, k, b.X, b.Y, b.Z); b.rot = QFromAxes(b.X, b.Y, b.Z);
                ch.bone.push_back((int)R.bones.size()); R.bones.push_back(b);
            }
            for (size_t v = 0; v < n; ++v)
            {
                if (L.piece[v] != pc) continue;
                taken[v] = 1;
                if (!(L.loose[v] > P.minLoose)) continue;
                float t = (useGeo ? (L.pinDist[v] - minD) : (top - gm.pos[v].y)) / len * (N - 1); if (t < 0) t = 0; if (t > N - 1) t = (float)(N - 1);
                int i0 = (int)floorf(t); if (i0 > N - 2) i0 = N - 2; const float ft = t - i0;
                cb[v * MAX_W] = ch.bone[i0]; cw[v * MAX_W] = 1.0f - ft;
                cb[v * MAX_W + 1] = ch.bone[i0 + 1]; cw[v * MAX_W + 1] = ft;
                R.share[v] = L.loose[v]; ++ch.verts;
            }
            R.chains.push_back(ch); ++made;
        }
    }
    // ---- spans of loose cloth around the body (stripsOnly never builds grids from leftover strip pieces)
    std::vector<int> cand; std::vector<float> ang(n, 0.0f);
    if (!P.loose.stripsOnly)
        for (size_t v = 0; v < n; ++v) if (!taken[v] && L.loose[v] > P.minLoose) { cand.push_back((int)v); ang[v] = Angle(gm.pos[v], axis); }
    std::vector<Span> spans;
    if (!cand.empty())
    {
        const float binW = 6.2831853f / ANGLE_BINS;
        int count[ANGLE_BINS] = { 0 };
        for (size_t i = 0; i < cand.size(); ++i) { int b = (int)(ang[cand[i]] / binW); if (b < 0) b = 0; if (b >= ANGLE_BINS) b = ANGLE_BINS - 1; ++count[b]; }
        int start = -1;
        for (int b = 0; b < ANGLE_BINS; ++b) if (count[b] == 0 && count[(b + 1) % ANGLE_BINS] > 0) { start = (b + 1) % ANGLE_BINS; break; }
        if (start < 0)
        {   // cloth all the way round (a coat skirt): cut at the thinnest bin
            int lo = 0; for (int b = 1; b < ANGLE_BINS; ++b) if (count[b] < count[lo]) lo = b;
            start = (lo + 1) % ANGLE_BINS;
        }
        int gapBins = (int)floorf(P.gapDeg / 5.0f + 0.5f); if (gapBins < 1) gapBins = 1;
        std::vector<std::pair<int, int> > runs; int rs = -1, last = -1;
        for (int i = 0; i < ANGLE_BINS; ++i)
        {
            const int b = (start + i) % ANGLE_BINS;
            if (!count[b]) continue;
            if (rs < 0) rs = i;
            else if (i - last - 1 >= gapBins) { runs.push_back(std::make_pair(rs, last)); rs = i; }
            last = i;
        }
        if (rs >= 0) runs.push_back(std::make_pair(rs, last));
        const float base = start * binW;
        for (size_t r = 0; r < runs.size(); ++r)
        {
            Span s; s.a0 = 1e9f; s.a1 = -1e9f;
            for (size_t i = 0; i < cand.size(); ++i)
            {
                float u = ang[cand[i]] - base; if (u < 0) u += 6.2831853f;
                int bi = (int)(u / binW); if (bi >= ANGLE_BINS) bi = ANGLE_BINS - 1;
                if (bi < runs[r].first || bi > runs[r].second) continue;
                s.verts.push_back(cand[i]);
                if (u < s.a0) s.a0 = u; if (u > s.a1) s.a1 = u;
            }
            if (s.verts.empty()) continue;
            s.a0 += base; s.a1 += base;
            const float ext = s.a1 - s.a0;
            const float effMaxDeg = (P.loose.forceSheet && P.spanMaxDeg < 220.0f) ? 220.0f : P.spanMaxDeg;
            const float maxE = effMaxDeg * 0.01745329f;
            const bool doWrap = P.wrapGrids && ext >= 5.75959f;   // >= 330 deg: one seamless cylindrical grid
            int parts = doWrap ? 1 : (maxE > 0.01f ? (int)ceilf(ext / maxE - 1e-4f) : 1); if (parts < 1) parts = 1;
            std::vector<Span> part(parts);
            for (int k = 0; k < parts; ++k) { part[k].a0 = s.a0 + ext * k / parts; part[k].a1 = s.a0 + ext * (k + 1) / parts; part[k].wrap = doWrap; }
            for (size_t i = 0; i < s.verts.size(); ++i)
            {
                float u = ang[s.verts[i]] - s.a0; while (u < -1e-4f) u += 6.2831853f; while (u > 6.2831853f) u -= 6.2831853f;
                int k = ext > 1e-6f ? (int)floorf(u / ext * parts) : 0; if (k < 0) k = 0; if (k >= parts) k = parts - 1;
                part[k].verts.push_back(s.verts[i]);
            }
            for (int k = 0; k < parts; ++k) if (!part[k].verts.empty()) spans.push_back(part[k]);
        }
        // drop tiny spans, keep the biggest maxGrids, then back in angle order
        std::vector<std::pair<int, int> > bysize;
        for (size_t i = 0; i < spans.size(); ++i) bysize.push_back(std::make_pair(-(int)spans[i].verts.size(), (int)i));
        std::sort(bysize.begin(), bysize.end());
        std::vector<char> keep(spans.size(), 0);
        int kept = 0;
        for (size_t i = 0; i < bysize.size(); ++i)
        {
            if ((int)-bysize[i].first < P.minGridVerts || kept >= P.maxGrids) { ++R.rep.spansSkipped; continue; }
            keep[bysize[i].second] = 1; ++kept;
        }
        std::vector<Span> ks; for (size_t i = 0; i < spans.size(); ++i) if (keep[i]) ks.push_back(spans[i]);
        spans.swap(ks);
    }
    // ---- one grid per span
    for (size_t si = 0; si < spans.size(); ++si)
    {
        const Span& s = spans[si];
        Grid gr; gr.name = R.name + "_g" + Num((int)si); gr.verts = (int)s.verts.size(); gr.wrap = s.wrap;
        float ext = s.a1 - s.a0;
        std::vector<float> rad; for (size_t i = 0; i < s.verts.size(); ++i) { const V3 d = gm.pos[s.verts[i]] - axis; rad.push_back(sqrtf(d.x * d.x + d.z * d.z)); }
        const float rMed = Median(rad, 1.0f);
        float a0 = s.a0, a1 = s.a1;
        const float minExt = (cell * 0.5f) / (rMed > 0.1f ? rMed : 0.1f);
        if (ext < minExt) { const float m = (a0 + a1) * 0.5f; a0 = m - minExt * 0.5f; a1 = m + minExt * 0.5f; ext = minExt; }
        gr.a0 = a0; gr.a1 = a1;
        const float mid = (a0 + a1) * 0.5f; gr.out = V3(sinf(mid), 0, cosf(mid));
        int C = (int)floorf(ext * rMed / cell + 0.5f) + 1; if (C < 2) C = 2; if (C > P.maxCols) C = P.maxCols;
        const float sp = ext / (C - 1);
        // unwrapped angle of every member, relative to a0
        std::vector<float> ua(s.verts.size());
        for (size_t i = 0; i < s.verts.size(); ++i)
        {   // into [0, 2 pi), then the far side of the circle counts as "before a0" (a span is at most spanMaxDeg wide)
            float u = fmodf(ang[s.verts[i]] - a0 + 4.0f * 6.2831853f, 6.2831853f);
            if (u > ext + (6.2831853f - ext) * 0.5f) u -= 6.2831853f;
            ua[i] = u;
        }
        std::vector<float> top(C, -1e9f), bot(C, 1e9f);
        float sTop = -1e9f, sBot = 1e9f;
        for (size_t i = 0; i < s.verts.size(); ++i) { const float y = gm.pos[s.verts[i]].y; if (y > sTop) sTop = y; if (y < sBot) sBot = y; }
        for (int c = 0; c < C; ++c)
        {
            int k = 0;
            for (size_t i = 0; i < s.verts.size(); ++i)
            {
                if (fabsf(ua[i] - sp * c) > sp * 0.75f) continue;
                const float y = gm.pos[s.verts[i]].y; if (y > top[c]) top[c] = y; if (y < bot[c]) bot[c] = y; ++k;
            }
            if (k < 3) { top[c] = sTop; bot[c] = sBot; }
            if (top[c] - bot[c] < 0.2f) { const float m = (top[c] + bot[c]) * 0.5f; top[c] = m + 0.1f; bot[c] = m - 0.1f; }
        }
        std::vector<float> hs; for (int c = 0; c < C; ++c) hs.push_back(top[c] - bot[c]);
        const float hMed = Median(hs, 1.0f);
        int Rr = (int)floorf(hMed / cell + 0.5f) + 1; if (Rr < 2) Rr = 2; if (Rr > P.maxRows) Rr = P.maxRows;
        gr.rows = Rr; gr.cols = C;
        std::vector<V3> gp(Rr * C);
        // O(V) column-bucketed radius medians (same condition as nested loop, avoids O(R*C*V) on 300k-vert meshes)
        std::vector<std::vector<int> > colVerts(C);
        for (size_t i = 0; i < s.verts.size(); ++i)
        {
            const float u = ua[i] / sp;
            int c0 = (int)floorf(u - 0.75f); if (c0 < 0) c0 = 0;
            int c1 = (int)ceilf(u + 0.75f); if (c1 >= C) c1 = C - 1;
            for (int c = c0; c <= c1; ++c)
                if (fabsf(ua[i] - sp * c) <= sp * 0.75f) colVerts[c].push_back((int)i);
        }
        for (int c = 0; c < C; ++c)
        {
            const std::vector<int>& cv = colVerts[c];
            std::vector<float> colR; colR.reserve(cv.size());
            for (size_t j = 0; j < cv.size(); ++j) colR.push_back(rad[cv[j]]);
            const float cMed = Median(colR, rMed);
            const float th = a0 + sp * c;
            for (int r = 0; r < Rr; ++r)
            {
                const float y = top[c] - (top[c] - bot[c]) * r / (float)(Rr - 1), dy = (top[c] - bot[c]) / (float)(Rr - 1);
                const float band = dy * 0.75f > 0.25f ? dy * 0.75f : 0.25f;
                std::vector<float> cr;
                for (size_t j = 0; j < cv.size(); ++j)
                    if (fabsf(gm.pos[s.verts[cv[j]]].y - y) <= band) cr.push_back(rad[cv[j]]);
                const float rr = Median(cr, cMed);
                gp[r * C + c] = V3(axis.x + sinf(th) * rr, y, axis.z + cosf(th) * rr);
            }
        }
        for (int r = 0; r < Rr; ++r)
            for (int c = 0; c < C; ++c)
            {
                Bone b; b.name = "LEAF_cloth_" + gr.name + "_r" + Num(r) + "_c" + Num(c); b.pos = gp[r * C + c];
                b.grid = (int)R.grids.size(); b.row = r; b.col = c;
                GridFrame(&gp[0], Rr, C, r, c, b.X, b.Y, b.Z); b.rot = QFromAxes(b.X, b.Y, b.Z);
                gr.bone.push_back((int)R.bones.size()); R.bones.push_back(b);
            }
        // each member's grid triangle (barycentric: never more than 3 bones)
        for (size_t i = 0; i < s.verts.size(); ++i)
        {
            const int v = s.verts[i];
            float u = ua[i] / sp; if (u < 0) u = 0; if (u > C - 1) u = (float)(C - 1);
            int j = (int)floorf(u); if (j > C - 2) j = C - 2; const float fu = u - j;
            const float tY = top[j] + (top[j + 1] - top[j]) * fu, bY = bot[j] + (bot[j + 1] - bot[j]) * fu;
            float t = (tY - gm.pos[v].y) / (tY - bY > 1e-4f ? tY - bY : 1e-4f) * (Rr - 1); if (t < 0) t = 0; if (t > Rr - 1) t = (float)(Rr - 1);
            int ii = (int)floorf(t); if (ii > Rr - 2) ii = Rr - 2; const float ft = t - ii;
            int B[3]; float W[3];
            if (fu + ft <= 1.0f) { B[0] = gr.bone[ii * C + j]; W[0] = 1 - fu - ft; B[1] = gr.bone[ii * C + j + 1]; W[1] = fu; B[2] = gr.bone[(ii + 1) * C + j]; W[2] = ft; }
            else { B[0] = gr.bone[(ii + 1) * C + j + 1]; W[0] = fu + ft - 1; B[1] = gr.bone[ii * C + j + 1]; W[1] = 1 - ft; B[2] = gr.bone[(ii + 1) * C + j]; W[2] = 1 - fu; }
            for (int k = 0; k < 3; ++k) { cb[v * MAX_W + k] = B[k]; cw[v * MAX_W + k] = W[k]; }
            R.share[v] = L.loose[v];
            if (P.fullClothRow > 0.0f)
            {   // 2026-11-15 (user clips 21.19 / 21.21: hem spikes even PAUSED, the Dustcoat dragging behind the shins): below the
                // attachment rows the cloth share ramps smoothly to 1. Before, each hem vertex kept (1 - looseness) of its own body
                // weights (pelvis 0-25 % on the pack cloak, thighs ~40 % on the Dustcoat): neighbours with different shares split
                // apart by a quarter of the swing, legs dragged the coat hem, and the 3-weight prune dropped different bones on
                // neighbouring vertices. Ramp: share unchanged at row (fullClothRow - 1) and above, 1 at row fullClothRow and below.
                float k = t - (P.fullClothRow - 1.0f); k = k < 0 ? 0 : (k > 1 ? 1 : k); k = k * k * (3.0f - 2.0f * k);
                const float s0 = R.share[v] < 0 ? 0 : R.share[v];
                const float s1 = s0 + (1.0f - s0) * k;
                if (s1 > R.share[v]) { R.share[v] = s1; ++R.rep.hemFullCloth; }
            }
        }
        R.grids.push_back(gr);
    }
    // ---- attach weights per cloth bone: the body weights of the vertices it carries
    const int nc = (int)R.bones.size();
    std::vector<std::map<int, float> > acc(nc);
    std::vector<float> lsum(nc, 0.0f), lw(nc, 0.0f);
    for (size_t v = 0; v < n; ++v)
    {
        if (!(R.share[v] > 0)) continue;
        int ob[MAX_W]; float ow[MAX_W]; const int on = Own3(gm, v, ob, ow);
        for (int k = 0; k < MAX_W; ++k)
        {
            const int c = cb[v * MAX_W + k]; const float w = cw[v * MAX_W + k];
            if (c < 0 || !(w > 0)) continue;
            for (int j = 0; j < on; ++j) if (ob[j] >= 0 && ob[j] < nb) acc[c][ob[j]] += w * ow[j];
            ++R.bones[c].verts; lsum[c] += w * R.share[v]; lw[c] += w;
        }
    }
    for (int c = 0; c < nc; ++c) R.bones[c].loose = lw[c] > 0 ? lsum[c] / lw[c] : 0.0f;
    for (int c = 0; c < nc; ++c)
    {
        Bone& b = R.bones[c];
        if (acc[c].empty())
        {   // a bone over a hole in the cloth: the nearest weighted vertex's weights
            float bd = 1e30f; size_t best = 0; bool any = false;
            for (size_t v = 0; v < n; ++v) { int ob[MAX_W]; float ow[MAX_W]; if (!Own3(gm, v, ob, ow)) continue; const float d = Len(gm.pos[v] - b.pos); if (d < bd) { bd = d; best = v; any = true; } }
            if (any) { int ob[MAX_W]; float ow[MAX_W]; const int on = Own3(gm, best, ob, ow); for (int j = 0; j < on; ++j) if (ob[j] < nb) acc[c][ob[j]] += ow[j]; }
        }
        std::vector<Cand> cs; for (std::map<int, float>::iterator it = acc[c].begin(); it != acc[c].end(); ++it) { Cand x; x.b = it->first; x.w = it->second; cs.push_back(x); }
        std::sort(cs.begin(), cs.end(), CandLess);
        float s = 0; for (size_t k = 0; k < cs.size() && k < (size_t)MAX_W; ++k) s += cs[k].w;
        for (size_t k = 0; k < cs.size() && k < (size_t)MAX_W; ++k) { b.attachB[k] = cs[k].b; b.attachW[k] = s > 0 ? cs[k].w / s : 0; }
        if (b.attachB[0] < 0 && pel >= 0) { b.attachB[0] = pel; b.attachW[0] = 1; }
        b.parent = b.attachB[0];
    }
    // ---- final weights: (1 - share) x own 3 + share x cloth 3, the heaviest maxWeights kept, renormalised
    const int mw = P.maxWeights < 1 ? 1 : (P.maxWeights > MAX_W ? MAX_W : P.maxWeights);
    R.wb.assign(n * MAX_W, -1); R.ww.assign(n * MAX_W, 0.0f);
    R.rep.prunedVerts = 0; R.rep.maxDropped = 0;
    for (size_t v = 0; v < n; ++v)
    {
        int ob[MAX_W]; float ow[MAX_W]; const int on = Own3(gm, v, ob, ow);
        const float s = R.share[v] > 1.0f ? 1.0f : R.share[v];
        if (!(s > 0))
        {   // untouched: exactly what Kenshi's GPU reads from the original (no trim, no reorder)
            for (int k = 0; k < on; ++k) { R.wb[v * MAX_W + k] = ob[k]; R.ww[v * MAX_W + k] = ow[k]; }
            continue;
        }
        std::vector<Cand> cs;
        for (int j = 0; j < on; ++j) { Cand x; x.b = ob[j]; x.w = ow[j] * (1.0f - s); if (x.w > 0) cs.push_back(x); }
        if (s > 0) for (int k = 0; k < MAX_W; ++k) { const int c = cb[v * MAX_W + k]; const float w = cw[v * MAX_W + k]; if (c >= 0 && w > 0) { Cand x; x.b = nb + c; x.w = w * s; cs.push_back(x); } }
        std::sort(cs.begin(), cs.end(), CandLess);
        float total = 0; for (size_t k = 0; k < cs.size(); ++k) total += cs[k].w;
        float keptW = 0; int kept = 0;
        for (size_t k = 0; k < cs.size() && kept < mw; ++k) { if (cs[k].w < P.minWeight * total && kept > 0) break; keptW += cs[k].w; ++kept; }
        if (kept < (int)cs.size() && s > 0) { ++R.rep.prunedVerts; const float dropped = total > 0 ? 1.0f - keptW / total : 0; if (dropped > R.rep.maxDropped) R.rep.maxDropped = dropped; }
        for (int k = 0; k < kept; ++k) { R.wb[v * MAX_W + k] = cs[k].b; R.ww[v * MAX_W + k] = keptW > 0 ? cs[k].w / keptW : 0; }
    }
}

// skin with Kenshi's GPU formula: sum over (up to) 3 weights of w * M_b * p; mats: extended skeleton (body, then cloth)
inline void Skin(const Result& R, const Garment& gm, const std::vector<M34>& mats, std::vector<V3>& out, std::vector<V3>* outN = 0)
{
    const size_t n = gm.N();
    out.resize(n); if (outN) outN->resize(n);
    for (size_t v = 0; v < n; ++v)
    {
        V3 p(0, 0, 0), q(0, 0, 0); bool any = false;
        for (int k = 0; k < MAX_W; ++k)
        {
            const int b = R.wb[v * MAX_W + k]; const float w = R.ww[v * MAX_W + k];
            if (b < 0 || b >= (int)mats.size() || !(w > 0)) continue;
            p = p + mats[b].Pt(gm.pos[v]) * w; q = q + mats[b].Dir(gm.nrm[v]) * w; any = true;
        }
        if (!any) { p = gm.pos[v]; q = gm.nrm[v]; }   // Kenshi would draw such a vertex at the origin: Validate counts them
        out[v] = p; if (outN) (*outN)[v] = Norm(q, gm.nrm[v]);
    }
}

// body matrices -> each cloth bone's rest-follow matrix (the blend of its attach weights): where the cloth sits unsimulated
inline void RestFollow(const Result& R, std::vector<M34>& mats)
{
    mats.resize(R.bodyBones + R.bones.size());
    for (size_t c = 0; c < R.bones.size(); ++c)
    {
        M34 a; for (int i = 0; i < 3; ++i) for (int j = 0; j < 4; ++j) a.m[i][j] = 0;
        float s = 0;
        for (int k = 0; k < MAX_W; ++k)
        {
            const int b = R.bones[c].attachB[k]; const float w = R.bones[c].attachW[k];
            if (b < 0 || b >= R.bodyBones || !(w > 0)) continue;
            for (int i = 0; i < 3; ++i) for (int j = 0; j < 4; ++j) a.m[i][j] += w * mats[b].m[i][j];
            s += w;
        }
        if (s > 0) { for (int i = 0; i < 3; ++i) for (int j = 0; j < 4; ++j) a.m[i][j] /= s; }
        else a = M34::Identity();
        mats[R.bodyBones + c] = a;
    }
}

// cloth bone positions (model space, one per Result::bones) -> their skin matrices, frames rebuilt from the rig's
// neighbours exactly like the bind frames (so the bind positions give identity matrices)
inline void ClothMatrices(const Result& R, const std::vector<V3>& pos, std::vector<M34>& mats)
{
    using namespace detail;
    mats.resize(R.bodyBones + R.bones.size());
    for (size_t gi = 0; gi < R.grids.size(); ++gi)
    {
        const Grid& g = R.grids[gi];
        std::vector<V3> p(g.bone.size()); for (size_t i = 0; i < g.bone.size(); ++i) p[i] = pos[g.bone[i]];
        for (int r = 0; r < g.rows; ++r)
            for (int c = 0; c < g.cols; ++c)
            {
                const Bone& b = R.bones[g.bone[r * g.cols + c]];
                V3 X, Y, Z; GridFrame(&p[0], g.rows, g.cols, r, c, X, Y, Z);
                mats[R.bodyBones + g.bone[r * g.cols + c]] = FrameMatrix(b.pos, b.X, b.Y, b.Z, p[r * g.cols + c], X, Y, Z);
            }
    }
    for (size_t ci = 0; ci < R.chains.size(); ++ci)
    {
        const Chain& ch = R.chains[ci];
        std::vector<V3> p(ch.bone.size()); for (size_t i = 0; i < ch.bone.size(); ++i) p[i] = pos[ch.bone[i]];
        for (int k = 0; k < (int)ch.bone.size(); ++k)
        {
            const Bone& b = R.bones[ch.bone[k]];
            V3 X, Y, Z; ChainFrame(&p[0], (int)p.size(), k, X, Y, Z);
            mats[R.bodyBones + ch.bone[k]] = FrameMatrix(b.pos, b.X, b.Y, b.Z, p[k], X, Y, Z);
        }
    }
}

// the validation report (also run by the tests on any result)
inline void Validate(const Garment& gm, Result& R)
{
    Report& rp = R.rep;
    const size_t n = gm.N();
    rp.vertices = (int)n; rp.looseVerts = 0; rp.riggedVerts = 0; rp.keptVerts = 0; rp.unweightedIn = 0; rp.unweightedOut = 0;
    rp.maxWeightsPerVertex = 0; rp.weightSumErr = 0; rp.nonFinite = false;
    for (size_t v = 0; v < n; ++v)
    {
        if (R.loose.loose.size() == n && R.loose.loose[v] > 0.02f) ++rp.looseVerts;
        if (R.share[v] > 0) ++rp.riggedVerts; else ++rp.keptVerts;
        float sIn = 0; for (int k = 0; k < IN_W; ++k) if (gm.bone[v * IN_W + k] >= 0) sIn += gm.weight[v * IN_W + k];
        if (!(sIn > 0)) ++rp.unweightedIn;
        int c = 0; float s = 0;
        for (int k = 0; k < MAX_W; ++k) if (R.wb[v * MAX_W + k] >= 0) { ++c; s += R.ww[v * MAX_W + k]; if (!Fin(R.ww[v * MAX_W + k])) rp.nonFinite = true; }
        if (c > rp.maxWeightsPerVertex) rp.maxWeightsPerVertex = c;
        if (!c) ++rp.unweightedOut; else if (fabsf(s - 1.0f) > rp.weightSumErr) rp.weightSumErr = fabsf(s - 1.0f);
    }
    // bones per submesh (Ogre builds one palette per submesh from the bones its vertices use)
    rp.subBody.assign(gm.numSubs > 0 ? gm.numSubs : 1, 0); rp.subCloth.assign(rp.subBody.size(), 0); rp.maxSubBones = 0;
    for (size_t s = 0; s < rp.subBody.size(); ++s)
    {
        std::map<int, int> used;
        for (size_t v = 0; v < n; ++v) if (gm.sub.size() == n ? gm.sub[v] == (int)s : s == 0) for (int k = 0; k < MAX_W; ++k) if (R.wb[v * MAX_W + k] >= 0) used[R.wb[v * MAX_W + k]] = 1;
        for (std::map<int, int>::iterator it = used.begin(); it != used.end(); ++it) { if (it->first < R.bodyBones) ++rp.subBody[s]; else ++rp.subCloth[s]; }
        if (rp.subBody[s] + rp.subCloth[s] > rp.maxSubBones) rp.maxSubBones = rp.subBody[s] + rp.subCloth[s];
    }
    // bind pose through the full path: body = identity, cloth = frames rebuilt from the bind positions
    std::vector<M34> mats(R.bodyBones, M34::Identity());
    std::vector<V3> bp(R.bones.size()); for (size_t i = 0; i < R.bones.size(); ++i) bp[i] = R.bones[i].pos;
    ClothMatrices(R, bp, mats);
    std::vector<V3> sp, sn; Skin(R, gm, mats, sp, &sn);
    rp.bindError = 0; rp.bindNormalError = 0;
    for (size_t v = 0; v < n; ++v)
    {
        if (!Fin(sp[v])) { rp.nonFinite = true; continue; }
        const float e = Len(sp[v] - gm.pos[v]); if (e > rp.bindError) rp.bindError = e;
        const V3 nn = Norm(gm.nrm[v], V3(0, 1, 0)); const float en = Len(sn[v] - nn); if (en > rp.bindNormalError) rp.bindNormalError = en;
    }
    for (size_t i = 0; i < R.bones.size(); ++i) if (!Fin(R.bones[i].pos)) rp.nonFinite = true;
    rp.clothBones = (int)R.bones.size(); rp.gridCount = (int)R.grids.size(); rp.chainCount = (int)R.chains.size();
    // the names, through the plugin's own convention parser
    std::vector<const char*> names; for (size_t i = 0; i < R.bones.size(); ++i) names.push_back(R.bones[i].name.c_str());
    rig::Scan* sc = new rig::Scan;
    rig::ScanBones(names.empty() ? 0 : &names[0], (int)names.size(), *sc);
    rp.scanCloth = sc->nCloth; rp.scanChain = sc->nChain; rp.scanRejected = sc->rejectedRigs + sc->malformed;
    delete sc;
}

// The generator. name: the garment's file name (sanitised into the bone names); body: body mesh bind positions (optional).
inline bool Generate(const Garment& gm, const Skeleton& sk, const std::vector<V3>& body, const std::string& name, const Params& P, Result& R)
{
    using namespace detail;
    R = Result();
    R.name = SanitiseName(name);
    R.bodyBones = (int)sk.name.size();
    if (!gm.N()) { R.error = "garment has no vertices"; return false; }
    if (sk.name.empty() || sk.pos.size() != sk.name.size()) { R.error = "no skeleton"; return false; }
    if (gm.bone.size() != gm.N() * IN_W || gm.weight.size() != gm.N() * IN_W || gm.nrm.size() != gm.N() || (!gm.sub.empty() && gm.sub.size() != gm.N()))
    { R.error = "garment arrays have inconsistent sizes"; return false; }
    for (size_t i = 0; i < gm.tri.size(); ++i) if (gm.tri[i] >= gm.N()) { R.error = "triangle index out of range"; return false; }
    for (size_t v = 0; v < gm.N(); ++v)
    {
        if (!Fin(gm.pos[v])) { R.error = "non-finite vertex position"; return false; }
        for (int k = 0; k < IN_W; ++k) { const int b = gm.bone[v * IN_W + k]; if (b >= R.bodyBones) { R.error = "bone weight on a bone the skeleton lacks"; return false; }
                                         if (b >= 0 && !Fin(gm.weight[v * IN_W + k])) { R.error = "non-finite weight"; return false; } }
    }
    {   // the garment's own 3-weight palette per submesh: if that alone is over the limit, no rig can fit
        const int ns = gm.numSubs > 0 ? gm.numSubs : 1;
        int worst = 0;
        for (int s = 0; s < ns; ++s)
        {
            std::vector<char> used(R.bodyBones, 0); int c = 0;
            for (size_t v = 0; v < gm.N(); ++v)
            {
                if (!gm.sub.empty() && gm.sub[v] != s) continue;
                int b[MAX_W]; float w[MAX_W]; const int n = Own3(gm, v, b, w);
                for (int k = 0; k < n; ++k) if (b[k] >= 0 && !used[b[k]]) { used[b[k]] = 1; ++c; }
            }
            if (c > worst) worst = c;
        }
        if (worst > P.boneLimit) { R.error = Fmt("the garment's own weights already use %.0f bones in one submesh (limit %.0f)", worst, P.boneLimit); return false; }
    }
    Loosen(gm, sk, body, P.loose, R.loose);
    if (R.loose.rigidItem) R.log.push_back("rule: rigid item (>= 85% of vertices on one bone): only strips move");
    if (R.loose.legwear && R.loose.skirt) R.log.push_back(Fmt("rule: legwear is a SKIRT (%.0f of %.0f vertices below the crotch between the legs, under 1.5%%): it swings like a coat's skirt (+0.5 distance margin)", R.loose.skirtGap, R.loose.skirtBelow));
    else if (R.loose.legwear) R.log.push_back((P.loose.legwearStrips ? std::string("rule: legwear (nothing above pelvis + 4): only dangling strips move (trousers follow the legs)") : std::string("rule: legwear (nothing above pelvis + 4): +0.5 distance margin")) +
                                         Fmt("; trousers: %.0f of %.0f vertices below the crotch between the legs", R.loose.skirtGap, R.loose.skirtBelow));
    if (R.loose.footwear) R.log.push_back("rule: footwear (top below the knee): no cloth");
    if (R.loose.bodysuit) R.log.push_back(P.loose.bodysuitStill ? "rule: bodysuit (head to feet): fitted, only its strips move (" + Num(R.loose.danglers) + " strip piece(s))" : std::string("rule: bodysuit (head to feet), reported only"));
    if (P.loose.stripsOnly) R.log.push_back("rule: strips only (armour the class rule keeps still): " + Num(R.loose.danglers) + " strip piece(s) swing, the rest stays on its bones");
    if (P.loose.packStraps) R.log.push_back("rule: pack straps: " + Num(R.loose.packStraps) + " tassel(s) swing from their buckle third, " + Num(R.loose.packPoles) + " strip-shaped piece(s) kept still (longer than 60% of the bag or reaching its top: frame poles); the bag itself stays on its bone");
    if (P.loose.packStraps)
    {   // the bag (the biggest piece) as two upright capsules inside its box, on the bag's dominant bone: a rounded block the
        // tassels collide with. 0.8 of the half depth keeps the buckles (on the bag's surface) outside the capsules.
        std::map<int, int> cnt; for (size_t v = 0; v < gm.N(); ++v) ++cnt[R.loose.piece[v]];
        int bagP = -1, bc = 0; for (std::map<int, int>::iterator it = cnt.begin(); it != cnt.end(); ++it) if (it->second > bc) { bc = it->second; bagP = it->first; }
        std::map<int, int> dom;
        for (size_t v = 0; v < gm.N(); ++v)
        {
            if (R.loose.piece[v] != bagP) continue;
            int b = -1; float bw = 0; for (int k = 0; k < IN_W; ++k) if (gm.bone[v * IN_W + k] >= 0 && gm.weight[v * IN_W + k] > bw) { bw = gm.weight[v * IN_W + k]; b = gm.bone[v * IN_W + k]; }
            ++dom[b];
        }
        int bone = -1, best = 0; for (std::map<int, int>::iterator it = dom.begin(); it != dom.end(); ++it) if (it->first >= 0 && it->second > best) { best = it->second; bone = it->first; }
        std::map<int, std::pair<V3, V3> >::const_iterator bx = R.loose.box.find(bagP);
        if (bone >= 0 && bx != R.loose.box.end())
        {
            const V3 lo = bx->second.first, hi = bx->second.second, c = (lo + hi) * 0.5f, d = hi - lo;
            const bool alongX = d.x >= d.z;                          // the wide side
            const float thin = alongX ? d.z : d.x, wide = alongX ? d.x : d.z;
            const float r = 0.4f * thin;                             // 0.8 x the half depth
            const float y0 = lo.y + r, y1 = hi.y - r;
            const float off = wide * 0.5f - r > 0.0f ? wide * 0.5f - r : 0.0f;
            for (int s = -1; s <= 1; s += 2)
            {
                BagCap bcap; bcap.bone = bone; bcap.r = r;
                const V3 side = alongX ? V3(off * s, 0, 0) : V3(0, 0, off * s);
                bcap.a = V3(c.x, y0 < y1 ? y0 : c.y, c.z) + side; bcap.b = V3(c.x, y0 < y1 ? y1 : c.y, c.z) + side;
                if (Fin(bcap.a) && Fin(bcap.b) && Fin(bcap.r) && bcap.r > 0.01f) R.bagCaps.push_back(bcap);
                if (off <= 0.0f) break;   // a narrow bag: one capsule
            }
            R.log.push_back(Fmt("rule: pack bag collider: %.0f capsule(s), radius %.2f, on bone %.0f", (int)R.bagCaps.size(), r, bone) +
                            Fmt(" (bag box %.2f wide x %.2f high x %.2f deep): the tassels collide with their own bag", wide, d.y, thin));
        }
        else R.log.push_back("rule: pack bag collider: none (no bag piece / bone found)");
    }
    if (P.loose.headTails)
    {   // headwear: the tails collide with the skull (a capsule on the head bone, like a pack's bag for its tassels)
        const headtail::Skull& K = R.loose.skull;
        R.log.push_back("rule: headwear tails: " + Num(R.loose.headTails) + " tail(s) swing from the band, " + Num(R.loose.headCandidates) + " hanging group(s) looked at" +
                        Fmt(" (refused: %.0f short, %.0f wrap round, %.0f in front of the face, ", R.loose.headShort, R.loose.headWrap, R.loose.headFront) +
                        Fmt("%.0f not free at the tip); skull radius %.2f; the band stays on its bone", R.loose.headTip, K.r));
        const int hb = sk.Find("Bip01 Head");
        if (R.loose.headTails && K.ok && hb >= 0)
        {
            float a[3], b[3], r = 0; headtail::SkullCapsule(K, a, b, r);
            BagCap bcap; bcap.bone = hb; bcap.r = r; bcap.a = V3(a[0], a[1], a[2]); bcap.b = V3(b[0], b[1], b[2]);
            if (Fin(bcap.a) && Fin(bcap.b) && Fin(bcap.r) && bcap.r > 0.01f) R.bagCaps.push_back(bcap);
            R.log.push_back(Fmt("rule: skull collider: capsule radius %.2f on the head bone (%.0f)", r, hb));
        }
    }
    if (R.loose.danglers) R.log.push_back("rule: " + Num(R.loose.danglers) + " dangling strips");
    if (R.loose.sheets) R.log.push_back("rule: " + Num(R.loose.sheets) + " draped sheets (looseness capped at 0.8)");
    if (R.loose.cloakArmKept) R.log.push_back("rule: cloak sheet: " + Num(R.loose.cloakArmKept) + " vertices skinned to the arms mostly follow the arms (a quarter share)");
    if (R.loose.cloakArmFree) R.log.push_back("rule: cloak sheet: " + Num(R.loose.cloakArmFree) + " arm-skinned vertices hang behind the arm: they swing with the back panel");
    float cell = P.cell > 0.2f ? P.cell : 0.2f;
    int chains = P.maxChains;
    for (int t = 1; t <= P.maxTries; ++t)
    {
        R.rep.tries = t;
        BuildPass(gm, sk, P, cell, chains, R);
        Validate(gm, R);
        R.rep.cellUsed = cell;
        if (R.rep.maxSubBones <= P.boneLimit) break;
        // coarser grids first (up to 2.5 x the wanted cell), then one chain fewer at a time, then coarser again
        const bool dropChain = !R.chains.empty() && cell * 1.2f > P.cell * 2.5f;
        R.log.push_back(Fmt("budget: %.0f bones in one submesh > %.0f at cell %.2f: ", R.rep.maxSubBones, P.boneLimit, cell) +
                        (dropChain ? std::string("one chain fewer") : std::string("larger cells")));
        if (dropChain) chains = (int)R.chains.size() - 1; else cell *= 1.2f;
        if (t == P.maxTries) { R.error = Fmt("the rig does not fit %.0f bones per submesh after %.0f tries", P.boneLimit, P.maxTries); R.ok = false; return false; }
    }
    // (after the build: logged before it, the count was always 0 - in-game log 2026-11-15 21:35)
    if (P.fullClothRow > 0.0f) R.log.push_back("rule: " + Num(R.rep.hemFullCloth) + Fmt(" grid vertices from row %.1f down follow the cloth only (no body weights left on the hem)", P.fullClothRow));
    if (R.rep.stripsSkipped) R.log.push_back("rule: " + Num(R.rep.stripsSkipped) + " strips not chained (chain cap or budget)");
    if (R.rep.spansSkipped) R.log.push_back("rule: " + Num(R.rep.spansSkipped) + " loose spans too small or over the grid cap: kept their own weights");
    if (R.bones.empty()) R.log.push_back("result: nothing loose enough to rig (the garment keeps its own weights)");
    for (size_t i = 0; i < R.grids.size(); ++i)
        R.log.push_back("grid " + R.grids[i].name + Fmt(": %.0f rows x %.0f cols, %.0f vertices, arc %.0f deg", R.grids[i].rows, R.grids[i].cols, R.grids[i].verts, (R.grids[i].a1 - R.grids[i].a0) * 57.29578f)
                        + Fmt(" centred at %.0f deg (0 = front)", fmodf((R.grids[i].a0 + R.grids[i].a1) * 0.5f * 57.29578f + 720.0f, 360.0f)));
    for (size_t i = 0; i < R.chains.size(); ++i)
        R.log.push_back("chain " + R.chains[i].name + Fmt(": %.0f links, %.0f vertices, length %.2f", (double)R.chains[i].bone.size(), R.chains[i].verts, R.chains[i].length));
    R.ok = !R.rep.nonFinite && R.rep.maxWeightsPerVertex <= MAX_W && R.rep.maxSubBones <= P.boneLimit &&
           R.rep.scanCloth == (int)R.grids.size() && R.rep.scanChain == (int)R.chains.size() && R.rep.scanRejected == 0;
    if (!R.ok && R.error.empty()) R.error = "validation failed (see report)";
    return R.ok;
}

}} // namespace leaf::autorig
