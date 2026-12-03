// CapeRig.h - a hand-rigged (or generated) cape, described from its skeleton alone (LEAF 1.0 items 2 + 3, 2026-11-06).
// Author: PZA. Licence: GPLv3 or later.
//
// The C1 test cape had its grid size, rest shape and pin line hard-coded (6 x 7, CapeRest, the shoulder line). This
// header turns ANY skeleton that carries a Rig Convention cloth grid (RigConvention.h) into what the cape driver needs:
//   - the grid: rows x cols, the bone of every cell (picked by name, or the first valid grid);
//   - the rest shape: every cell's bind position and orientation in model space (the skeleton's derived bind pose);
//   - the mode:
//       LOCAL  the grid hangs from nothing the wearer moves (the test cape: root + cells, no body bones). The caller pins
//              row 0 to the wearer's shoulder line as before: pin = attach point + frame x (bind position of the cell).
//       BODY   the skeleton also has body bones (Kenshi's "Bip01 ..." names, copied from the wearer every frame) and the
//              grid's row 0 hangs, directly or through the root, from one of them: that bone is the column's ANCHOR.
//              Pins and the shape-hold targets ride their anchor rigidly (its current transform x the bind offset):
//              the top row stays where the modeller skinned / parented it on the body.
//   - side: BACK (a back cape: GridCloth's back-cape push, as C1), FRONT (a front panel: the push mirrored, so it stays
//     in front of the body) or WRAP (cells on both sides: no side push, GridCloth::SetBackCape(false)).
//   - several grids per skeleton (BuildAll): the poncho has a back grid and a front grid; each gets its own solver.
//   - per cell: what its parent is (a cell above, the static root / a static bone, or a moving body bone), so the driver
//     can turn wanted MODEL transforms into the bone-local values Ogre wants (CellLocals).
// Every rejection has a reason (the caller logs it). Caps: bones per skeleton (MAX_BONES), grid size (RigConvention).
// Pure code (no Ogre / Kenshi), C++03 / VS2010; the plugin (ChainRig.cpp), the sandbox and the tests use the same header.
// Tests: tests\test_caperig.cpp (the real leaf_testcape.skeleton + a synthetic body-mode poncho), tests\fuzz\fuzz_caperig.cpp.
#pragma once
#include <string>
#include <vector>
#include <string.h>
#include <math.h>
#include "ChainSim.h"        // leaf::V3
#include "AutoRig.h"         // autorig::Quat, QMul, QRot, QFromAxes, Cross
#include "RigConvention.h"   // rig::DiscoverRigs / FindCloth

namespace leaf { namespace caperig {

using autorig::Quat; using autorig::QMul; using autorig::QRot; using autorig::QFromAxes;

enum { MODE_LOCAL = 0, MODE_BODY = 1 };
enum { PARENT_STATIC = 0, PARENT_MOVING = 1, PARENT_CELL = 2 };
enum { SIDE_BACK = 0, SIDE_FRONT = 1, SIDE_WRAP = 2 };
enum { MAX_BONES = 1024, MAX_CELLS = rig::MAX_ROWS * rig::MAX_COLS };

inline Quat QConj(const Quat& q) { return Quat(q.w, -q.x, -q.y, -q.z); }
inline Quat QNorm(const Quat& q)
{
    const float l = sqrtf(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
    if (!(l > 1e-8f) || !(l < 1e8f)) return Quat();
    return Quat(q.w / l, q.x / l, q.y / l, q.z / l);
}
inline bool Fin(float v) { return v == v && v < 1e9f && v > -1e9f; }
inline bool Fin(const V3& v) { return Fin(v.x) && Fin(v.y) && Fin(v.z); }
inline bool Fin(const Quat& q) { return Fin(q.w) && Fin(q.x) && Fin(q.y) && Fin(q.z); }

// a bone's model-space transform (scale: Kenshi's derived pos uses the parent's scale.y only, F47; 1 for our own bones)
struct Xf { V3 p; Quat q; float sy; Xf() : sy(1.0f) {} Xf(const V3& P, const Quat& Q, float S) : p(P), q(Q), sy(S) {} };

// true for a bone the wearer's skeleton owns (copied from the wearer every frame in BODY mode)
inline bool IsBodyBone(const char* n) { return n && strncmp(n, "Bip01", 5) == 0; }

struct Desc
{
    bool ok; std::string why;              // why = the reason when !ok
    std::string name; int rows, cols, root, mode, side; bool wrap;   // side: SIDE_* (wrap = SIDE_WRAP)
    int cell[rig::MAX_ROWS][rig::MAX_COLS];
    int n;                                  // rows * cols
    std::vector<V3> rest;                   // per cell (row-major): bind position, model space
    std::vector<Quat> bindOri;              // per cell: bind orientation, model space
    std::vector<Quat> frameInv;             // per cell: the inverse of the grid frame at bind (GridFrame on rest)
    std::vector<int> parentKind, parentBone;// per cell: PARENT_*, and the parent bone index (-1: none)
    int anchor[rig::MAX_COLS];              // BODY: per column, the moving bone row 0 rides (-1 in LOCAL mode)
    std::vector<V3> offset;                 // BODY: per cell, bind position in its column anchor's bind frame (unscaled)
    std::vector<int> bodyBones;             // bones copied from the wearer (by name), in skeleton order
    std::vector<int> moving;                // per bone: 1 if a copied body bone is it or an ancestor
    std::vector<std::string> names; std::vector<int> parent;
    std::vector<Xf> bind;                   // per bone: derived bind transform, model space
    float minLink, frontMax;                // shortest rest distance between grid neighbours; how far a free cell sits in front of the pins
    int nonUnitScale;                       // bones with a bind scale other than 1 (logged: the driver assumes 1 on the grid)
    Desc() : ok(false), rows(0), cols(0), root(-1), mode(MODE_LOCAL), side(SIDE_BACK), wrap(false), n(0), minLink(0), frontMax(0), nonUnitScale(0)
    { for (int c = 0; c < rig::MAX_COLS; ++c) anchor[c] = -1; for (int r = 0; r < rig::MAX_ROWS; ++r) for (int c = 0; c < rig::MAX_COLS; ++c) cell[r][c] = -1; }
    int Idx(int r, int c) const { return r * cols + c; }
};

// The grid's local frame at a cell (ChainRig's test-cape formula): X = across (right minus left neighbour), Y = up the
// cloth (row above minus row below), orthonormalised, Z = X x Y. Falls back to the unit axes on degenerate input.
inline Quat GridFrame(const V3* p, int rows, int cols, int r, int c)
{
    const int cl = c > 0 ? c - 1 : c, cr = c < cols - 1 ? c + 1 : c, ru = r > 0 ? r - 1 : r, rd = r < rows - 1 ? r + 1 : r;
    V3 X = p[r * cols + cr] - p[r * cols + cl], Y = p[ru * cols + c] - p[rd * cols + c];
    float ly = Len(Y); if (!(ly > 1e-6f) || !Fin(Y)) Y = V3(0, 1, 0); else Y = Y * (1.0f / ly);
    X = X - Y * Dot(X, Y);
    float lx = Len(X); if (!(lx > 1e-6f) || !Fin(X)) { X = V3(1, 0, 0); X = X - Y * Dot(X, Y); lx = Len(X); if (!(lx > 1e-6f)) { X = V3(0, 0, 1); X = X - Y * Dot(X, Y); lx = Len(X); } }
    X = X * (1.0f / (lx > 1e-12f ? lx : 1.0f));
    return QFromAxes(X, Y, autorig::Cross(X, Y));
}

namespace detail
{
    inline bool Fail(Desc& d, const std::string& why) { d.ok = false; d.why = why; return false; }
    inline bool IsCell(const Desc& d, int b, int& r, int& c)
    {
        for (int y = 0; y < d.rows; ++y) for (int x = 0; x < d.cols; ++x) if (d.cell[y][x] == b) { r = y; c = x; return true; }
        return false;
    }
}

// names / parents / local bind pose (pos xyz, rot wxyz, scale xyz per bone) -> Desc. wantName: a grid name to prefer
// (null / "" = the first valid grid). Returns d.ok.
inline bool Build(const char* const* names, const int* parents, const float* lpos, const float* lrot, const float* lscale,
                  int count, const char* wantName, Desc& d)
{
    d = Desc();
    if (!names || !parents || !lpos || !lrot || count < 2 || count > MAX_BONES) return detail::Fail(d, "skeleton empty or larger than 1024 bones");
    rig::Scan scan; rig::DiscoverRigs(names, parents, count, scan);
    int gi = rig::FindCloth(scan, wantName, 0, 0);
    if (gi < 0 && wantName && *wantName) gi = rig::FindCloth(scan, "", 0, 0);
    if (gi < 0)
    {
        std::string w = "no valid LEAF_cloth_ grid";
        for (int k = 0; k < scan.nReasons; ++k) { w += "; rejected "; w += scan.reason[k]; }
        return detail::Fail(d, w);
    }
    const rig::ClothRig& g = scan.cloth[gi];
    d.name = g.name; d.rows = g.rows; d.cols = g.cols; d.root = g.root; d.n = g.rows * g.cols;
    for (int r = 0; r < g.rows; ++r) for (int c = 0; c < g.cols; ++c) d.cell[r][c] = g.bone[r][c];
    // derived bind pose (parents were checked by DiscoverRigs for the rig's bones only: walk every bone with a loop guard)
    d.names.resize(count); d.parent.assign(parents, parents + count); d.bind.assign(count, Xf());
    std::vector<V3> sc(count, V3(1, 1, 1)); std::vector<char> done(count, 0);
    for (int i = 0; i < count; ++i) d.names[i] = names[i] ? names[i] : "";
    for (int pass = 0; pass <= count; ++pass)
    {
        bool any = false;
        for (int i = 0; i < count; ++i)
        {
            if (done[i]) continue;
            const int p = parents[i];
            if (p >= count || p == i || p < -1) { d.parent[i] = -1; }
            else if (p >= 0 && !done[p]) continue;
            const int pp = d.parent[i];
            const V3 lp(lpos[i * 3], lpos[i * 3 + 1], lpos[i * 3 + 2]);
            const Quat lq = QNorm(Quat(lrot[i * 4], lrot[i * 4 + 1], lrot[i * 4 + 2], lrot[i * 4 + 3]));
            const V3 ls = lscale ? V3(lscale[i * 3], lscale[i * 3 + 1], lscale[i * 3 + 2]) : V3(1, 1, 1);
            if (!Fin(lp) || !Fin(lq) || !Fin(ls)) return detail::Fail(d, "a bind pose value is not finite");
            if (fabsf(ls.x - 1) > 1e-3f || fabsf(ls.y - 1) > 1e-3f || fabsf(ls.z - 1) > 1e-3f) ++d.nonUnitScale;
            if (pp < 0) { d.bind[i] = Xf(lp, lq, ls.y); sc[i] = ls; }
            else
            {
                d.bind[i].q = QNorm(QMul(d.bind[pp].q, lq));
                d.bind[i].p = d.bind[pp].p + QRot(d.bind[pp].q, V3(sc[pp].x * lp.x, sc[pp].y * lp.y, sc[pp].z * lp.z));
                sc[i] = V3(sc[pp].x * ls.x, sc[pp].y * ls.y, sc[pp].z * ls.z); d.bind[i].sy = sc[i].y;
            }
            if (!Fin(d.bind[i].p) || fabsf(d.bind[i].p.x) > 1e5f || fabsf(d.bind[i].p.y) > 1e5f || fabsf(d.bind[i].p.z) > 1e5f)
                return detail::Fail(d, "a bone's bind position is out of range");
            done[i] = 1; any = true;
        }
        if (!any) break;
    }
    for (int i = 0; i < count; ++i) if (!done[i]) return detail::Fail(d, "the skeleton's parents loop");
    // body bones (copied from the wearer) and what moves with them
    d.moving.assign(count, 0);
    for (int i = 0; i < count; ++i) { int rr, cc; if (IsBodyBone(d.names[i].c_str()) && !detail::IsCell(d, i, rr, cc) && i != d.root) d.bodyBones.push_back(i); }
    for (int i = 0; i < count; ++i)
    {
        int b = i;
        for (int steps = 0; steps <= count && b >= 0; ++steps)
        {
            int rr, cc;
            if (IsBodyBone(d.names[b].c_str()) && !detail::IsCell(d, b, rr, cc) && b != d.root) { d.moving[i] = 1; break; }
            b = d.parent[b];
        }
    }
    // rest shape, frames, parents
    d.rest.resize(d.n); d.bindOri.resize(d.n); d.frameInv.resize(d.n); d.parentKind.resize(d.n); d.parentBone.resize(d.n); d.offset.resize(d.n);
    for (int r = 0; r < d.rows; ++r) for (int c = 0; c < d.cols; ++c)
    { const int i = d.Idx(r, c), b = d.cell[r][c]; d.rest[i] = d.bind[b].p; d.bindOri[i] = d.bind[b].q; }
    d.minLink = 1e30f;
    for (int r = 0; r < d.rows; ++r) for (int c = 0; c < d.cols; ++c)
    {
        const int i = d.Idx(r, c);
        if (c + 1 < d.cols) { const float l = Len(d.rest[i] - d.rest[d.Idx(r, c + 1)]); if (l < d.minLink) d.minLink = l; }
        if (r + 1 < d.rows) { const float l = Len(d.rest[i] - d.rest[d.Idx(r + 1, c)]); if (l < d.minLink) d.minLink = l; }
        d.frameInv[i] = QConj(GridFrame(&d.rest[0], d.rows, d.cols, r, c));
        const int b = d.cell[r][c], p = d.parent[b];
        int pr, pc;
        d.parentBone[i] = p;
        if (p >= 0 && detail::IsCell(d, p, pr, pc)) d.parentKind[i] = PARENT_CELL;
        else if (p >= 0 && d.moving[p]) d.parentKind[i] = PARENT_MOVING;
        else d.parentKind[i] = PARENT_STATIC;
    }
    if (!(d.minLink > 1e-3f)) return detail::Fail(d, "two neighbouring grid bones sit on the same spot (rest distance under 0.001)");
    // mode: BODY when a column's row-0 cell moves with a copied body bone (its first copied ancestor is the anchor)
    int anchored = 0;
    for (int c = 0; c < d.cols; ++c)
    {
        int b = d.parent[d.cell[0][c]];
        for (int steps = 0; steps <= count && b >= 0; ++steps)
        {
            int rr, cc;
            if (IsBodyBone(d.names[b].c_str()) && !detail::IsCell(d, b, rr, cc) && b != d.root) { d.anchor[c] = b; break; }
            b = d.parent[b];
        }
        if (d.anchor[c] >= 0) ++anchored;
    }
    if (anchored != 0 && anchored != d.cols) return detail::Fail(d, "only some row-0 cells hang from a body bone (all or none)");
    d.mode = anchored ? MODE_BODY : MODE_LOCAL;
    if (d.mode == MODE_LOCAL) d.bodyBones.clear();   // nothing to copy: the grid doesn't hang from them (vertices skinned to them stay at bind, logged)
    for (int r = 0; r < d.rows; ++r) for (int c = 0; c < d.cols; ++c)
    {
        const int i = d.Idx(r, c);
        if (d.mode == MODE_BODY) { const Xf& a = d.bind[d.anchor[c]]; d.offset[i] = QRot(QConj(a.q), d.rest[i] - a.p); }
        else d.offset[i] = d.rest[i];
    }
    // side (2026-11-06, the poncho: a back grid AND a front grid on one skeleton): which side of the body the grid hangs
    // on, from its cells' bind Z (+Z = the wearer's front) against a reference: BODY = the anchors' bind Z (the body bone
    // inside the torso), LOCAL = the pin line's mean Z. Cells within a quarter link of it count for neither side.
    // BACK: GridCloth's back-cape push (as C1). FRONT: the same push mirrored (the driver gives +front as "back": the
    // panel is kept in FRONT of the body). WRAP: cells on both sides: no side push at all (straight out of a capsule).
    float ref = 0;
    if (d.mode == MODE_BODY) { for (int c = 0; c < d.cols; ++c) ref += d.bind[d.anchor[c]].p.z; }
    else { for (int c = 0; c < d.cols; ++c) ref += d.rest[c].z; }
    ref /= (float)d.cols;
    int front = 0, back = 0; d.frontMax = 0;
    for (int i = (d.mode == MODE_BODY ? 0 : d.cols); i < d.n; ++i)
    {
        const float f = d.rest[i].z - ref;
        if (f > d.frontMax) d.frontMax = f;
        if (f > 0.25f * d.minLink) ++front; else if (f < -0.25f * d.minLink) ++back;
    }
    d.side = (front && back) ? SIDE_WRAP : (front ? SIDE_FRONT : SIDE_BACK);
    d.wrap = d.side == SIDE_WRAP;
    d.ok = true;
    return true;
}

// From a parsed .skeleton file (SkeletonFile.h's SkeletonFileData)
template <class SkelData> inline bool BuildFromFile(const SkelData& sd, const char* wantName, Desc& d)
{
    const size_t n = sd.bones.size();
    if (n < 2 || n > MAX_BONES) { d = Desc(); return detail::Fail(d, "skeleton empty or larger than 1024 bones"); }
    std::vector<const char*> nm(n); std::vector<int> par(n); std::vector<float> lp(n * 3), lr(n * 4), ls(n * 3);
    for (size_t i = 0; i < n; ++i)
    {
        nm[i] = sd.bones[i].name.c_str(); par[i] = sd.bones[i].parent;
        for (int k = 0; k < 3; ++k) { lp[i * 3 + k] = sd.bones[i].pos[k]; ls[i * 3 + k] = sd.bones[i].scale[k]; }
        for (int k = 0; k < 4; ++k) lr[i * 4 + k] = sd.bones[i].rot[k];
    }
    return Build(&nm[0], &par[0], &lp[0], &lr[0], &ls[0], (int)n, wantName, d);
}

// ------------------------------------------------------------------ chains (2026-11-06, poncho v2: streaming sleeve strips)
// LEAF_chain_<name>_01..NN: link 01 is pinned. BODY mode: link 01 hangs (directly or through other bones) from a copied
// body bone (e.g. a forearm) = the chain's anchor; LOCAL: no body bone above it. The driver runs one ChainSim per chain
// (uniform spacing = the mean bind link length; the largest deviation is logged), pins particle 0 where link 01 rides its
// anchor, and poses each link along the chain: its bind orientation turned by the shortest arc from its bind direction
// (to the next link; the last link uses the one before) to its current one.
struct ChainDesc
{
    bool ok; std::string name, why, anchorName; int n, mode, anchor;
    int bone[rig::MAX_CHAIN];
    std::vector<V3> rest, dir, offset;       // per link: bind position (model), bind direction, offset in the anchor's bind frame
    std::vector<Quat> bindOri;
    std::vector<int> parentKind, parentBone;
    std::vector<Xf> bind;                    // per skeleton bone (static parents read from here)
    float spacing, spacingErr;               // mean bind link length; worst |link - mean| / mean
    ChainDesc() : ok(false), n(0), mode(MODE_LOCAL), anchor(-1), spacing(0), spacingErr(0) { for (int k = 0; k < rig::MAX_CHAIN; ++k) bone[k] = -1; }
};

// the shortest-arc rotation taking unit a to unit b (identity for degenerate input; a half turn about any perpendicular)
inline Quat FromTo(const V3& a, const V3& b)
{
    const float d = Dot(a, b);
    if (!Fin(d)) return Quat();
    if (d < -0.99999f) { V3 ax = autorig::Cross(V3(1, 0, 0), a); if (Len(ax) < 1e-3f) ax = autorig::Cross(V3(0, 1, 0), a); ax = Norm(ax, V3(0, 0, 1)); return Quat(0, ax.x, ax.y, ax.z); }
    const V3 c = autorig::Cross(a, b);
    return QNorm(Quat(1.0f + d, c.x, c.y, c.z));
}

namespace detail
{
    // derived bind pose of every bone, parents fixed (-1) when out of range; false (with why) on a loop / bad value
    inline bool Derive(const int* parents, const float* lpos, const float* lrot, const float* lscale, int count,
                       std::vector<int>& par, std::vector<Xf>& bind, std::string& why)
    {
        par.assign(parents, parents + count); bind.assign(count, Xf());
        std::vector<V3> sc(count, V3(1, 1, 1)); std::vector<char> done(count, 0);
        for (int i = 0; i < count; ++i) if (par[i] >= count || par[i] == i || par[i] < -1) par[i] = -1;
        for (int pass = 0; pass <= count; ++pass)
        {
            bool any = false;
            for (int i = 0; i < count; ++i)
            {
                if (done[i]) continue;
                const int pp = par[i];
                if (pp >= 0 && !done[pp]) continue;
                const V3 lp(lpos[i * 3], lpos[i * 3 + 1], lpos[i * 3 + 2]);
                const Quat lq = QNorm(Quat(lrot[i * 4], lrot[i * 4 + 1], lrot[i * 4 + 2], lrot[i * 4 + 3]));
                const V3 ls = lscale ? V3(lscale[i * 3], lscale[i * 3 + 1], lscale[i * 3 + 2]) : V3(1, 1, 1);
                if (!Fin(lp) || !Fin(lq) || !Fin(ls)) { why = "a bind pose value is not finite"; return false; }
                if (pp < 0) { bind[i] = Xf(lp, lq, ls.y); sc[i] = ls; }
                else
                {
                    bind[i].q = QNorm(QMul(bind[pp].q, lq));
                    bind[i].p = bind[pp].p + QRot(bind[pp].q, V3(sc[pp].x * lp.x, sc[pp].y * lp.y, sc[pp].z * lp.z));
                    sc[i] = V3(sc[pp].x * ls.x, sc[pp].y * ls.y, sc[pp].z * ls.z); bind[i].sy = sc[i].y;
                }
                if (!Fin(bind[i].p) || fabsf(bind[i].p.x) > 1e5f || fabsf(bind[i].p.y) > 1e5f || fabsf(bind[i].p.z) > 1e5f) { why = "a bone's bind position is out of range"; return false; }
                done[i] = 1; any = true;
            }
            if (!any) break;
        }
        for (int i = 0; i < count; ++i) if (!done[i]) { why = "the skeleton's parents loop"; return false; }
        return true;
    }
}

inline bool BuildChain(const char* const* names, const int* parents, const float* lpos, const float* lrot, const float* lscale,
                       int count, const rig::ChainRig& h, ChainDesc& d)
{
    d = ChainDesc(); d.name = h.name; d.n = h.n;
    if (h.n < 2 || h.n > rig::MAX_CHAIN) { d.why = "chain length out of range"; return false; }
    std::vector<int> par;
    if (!detail::Derive(parents, lpos, lrot, lscale, count, par, d.bind, d.why)) return false;
    for (int k = 0; k < h.n; ++k) { d.bone[k] = h.bone[k]; if (d.bone[k] < 0 || d.bone[k] >= count) { d.why = "a link bone is out of range"; return false; } }
    // anchor: the first body bone above link 01 (not a link of this chain)
    int b = par[d.bone[0]];
    for (int steps = 0; steps <= count && b >= 0; ++steps)
    {
        bool own = false; for (int k = 0; k < h.n; ++k) if (d.bone[k] == b) own = true;
        if (!own && names[b] && IsBodyBone(names[b])) { d.anchor = b; d.anchorName = names[b]; break; }
        b = par[b];
    }
    d.mode = d.anchor >= 0 ? MODE_BODY : MODE_LOCAL;
    d.rest.resize(h.n); d.bindOri.resize(h.n); d.dir.resize(h.n); d.offset.resize(h.n); d.parentKind.resize(h.n); d.parentBone.resize(h.n);
    float sum = 0;
    for (int k = 0; k < h.n; ++k) { d.rest[k] = d.bind[d.bone[k]].p; d.bindOri[k] = d.bind[d.bone[k]].q; }
    for (int k = 0; k + 1 < h.n; ++k) sum += Len(d.rest[k + 1] - d.rest[k]);
    d.spacing = sum / (float)(h.n - 1);
    if (!(d.spacing > 1e-3f)) { d.why = "the links sit on the same spot"; return false; }
    for (int k = 0; k + 1 < h.n; ++k) { const float e = fabsf(Len(d.rest[k + 1] - d.rest[k]) - d.spacing) / d.spacing; if (e > d.spacingErr) d.spacingErr = e; }
    for (int k = 0; k < h.n; ++k)
    {
        const V3 v = k + 1 < h.n ? d.rest[k + 1] - d.rest[k] : d.rest[k] - d.rest[k - 1];
        d.dir[k] = Norm(v, V3(0, -1, 0));
        const int p = par[d.bone[k]]; d.parentBone[k] = p;
        bool link = false; for (int j = 0; j < h.n; ++j) if (d.bone[j] == p && p >= 0) link = true;
        if (link) d.parentKind[k] = PARENT_CELL;
        else
        {   // moving: a body bone at or above the parent
            bool mv = false; int q = p;
            for (int steps = 0; steps <= count && q >= 0; ++steps) { if (names[q] && IsBodyBone(names[q])) { mv = true; break; } q = par[q]; }
            d.parentKind[k] = mv ? PARENT_MOVING : PARENT_STATIC;
        }
        if (d.mode == MODE_BODY) { const Xf& a = d.bind[d.anchor]; d.offset[k] = QRot(QConj(a.q), d.rest[k] - a.p); }
        else d.offset[k] = d.rest[k];
    }
    d.ok = true;
    return true;
}

// link 01's pin (and, for reference, where every link would be riding the anchor rigidly), model space
inline void ChainTargets(const ChainDesc& d, const Xf* now, V3* out)
{
    for (int k = 0; k < d.n; ++k)
    {
        if (d.mode != MODE_BODY || !now) { out[k] = d.rest[k]; continue; }
        const Xf& a = now[d.anchor];
        const float s = (a.sy > 1e-3f && a.sy < 1e3f) ? a.sy / (d.bind[d.anchor].sy > 1e-3f ? d.bind[d.anchor].sy : 1.0f) : 1.0f;
        out[k] = a.p + QRot(a.q, d.offset[k] * s);
    }
}

// link transforms from the particle positions mp (model space): orientation = shortest arc (bind dir -> current dir) x
// bind orientation; local = parent^-1 x wanted (the link before, or a non-link bone from now[]), Kenshi's scale.y rule
inline void ChainLocals(const ChainDesc& d, const V3* mp, const Xf* now, V3* localPos, Quat* localOri, Quat* modelOri)
{
    for (int k = 0; k < d.n; ++k)
    {
        const V3 v = k + 1 < d.n ? mp[k + 1] - mp[k] : mp[k] - mp[k - 1];
        modelOri[k] = QNorm(QMul(FromTo(d.dir[k], Norm(v, d.dir[k])), d.bindOri[k]));
    }
    for (int k = 0; k < d.n; ++k)
    {
        const int pb = d.parentBone[k];
        Xf par;
        if (d.parentKind[k] == PARENT_CELL) { for (int j = 0; j < d.n; ++j) if (d.bone[j] == pb) par = Xf(mp[j], modelOri[j], 1.0f); }
        else if (pb >= 0) par = now ? now[pb] : d.bind[pb];
        const Quat pinv = QConj(QNorm(par.q));
        const float s = (par.sy > 1e-3f && par.sy < 1e3f) ? par.sy : 1.0f;
        localPos[k] = QRot(pinv, mp[k] - par.p) * (1.0f / s);
        localOri[k] = QNorm(QMul(pinv, modelOri[k]));
        if (!Fin(localPos[k]) || !Fin(localOri[k])) { localPos[k] = QRot(pinv, d.rest[k] - par.p); localOri[k] = QNorm(QMul(pinv, d.bindOri[k])); }
    }
}

// a chain hanging from the torso (spine, neck, head, pelvis: poncho v4's hood) rather than a limb (sleeve strips): the
// drivers give these the body hold (CapeStrandHoldBody) so they lag and bounce on the cape instead of flying
inline bool TorsoAnchor(const ChainDesc& d)
{
    const char* n = d.anchorName.c_str();
    return d.mode == MODE_BODY && (strstr(n, "Spine") || strstr(n, "Neck") || strstr(n, "Head") || strstr(n, "Pelvis"));
}
inline std::string DescribeChain(const ChainDesc& d)
{
    char b[300];
    if (!d.ok) { _snprintf_s(b, sizeof(b), _TRUNCATE, "chain '%s' not used: %s", d.name.c_str(), d.why.c_str()); return b; }
    _snprintf_s(b, sizeof(b), _TRUNCATE, "cape chain '%s': %d links, mode %s, spacing %.2f (links differ up to %.0f%%)", d.name.c_str(), d.n,
                d.mode == MODE_BODY ? "BODY" : "LOCAL", d.spacing, d.spacingErr * 100.0f);
    std::string s = b;
    if (d.mode == MODE_BODY) { s += ", pinned to '"; s += d.anchorName; s += "'"; }
    return s;
}

// Every grid on one skeleton (2026-11-06, the poncho: a 7 x 6 back grid + a 3 x 4 front grid, both on Bip01 Spine2), each
// as its own Desc (the driver gives each its own GridCloth). only: a grid name to keep alone ("" / null = all). Grids that
// fail Build are skipped, each with its reason in 'why' (the caller logs it). All grids of one cape must agree on the
// mode (a LOCAL grid next to BODY grids would hang in a different frame): the odd ones are dropped, logged. chains (may be
// null): every valid Rig Convention chain, same mode rule (only = "" keeps all; a name keeps only rigs of that name).
// Returns the grid count.
inline int BuildAll(const char* const* names, const int* parents, const float* lpos, const float* lrot, const float* lscale,
                    int count, const char* only, std::vector<Desc>& out, std::string& why, std::vector<ChainDesc>* chains = 0)
{
    out.clear(); why.clear(); if (chains) chains->clear();
    if (!names || !parents || !lpos || !lrot || count < 2 || count > MAX_BONES) { why = "skeleton empty or larger than 1024 bones"; return 0; }
    rig::Scan scan; rig::DiscoverRigs(names, parents, count, scan);
    for (int k = 0; k < scan.nReasons; ++k) { why += why.empty() ? "" : "; "; why += "rejected "; why += scan.reason[k]; }
    for (int i = 0; i < scan.nCloth; ++i)
    {
        if (only && *only && strcmp(scan.cloth[i].name, only) != 0) continue;
        Desc d;
        if (Build(names, parents, lpos, lrot, lscale, count, scan.cloth[i].name, d) && d.name == scan.cloth[i].name) out.push_back(d);
        else { why += why.empty() ? "" : "; "; why += "grid '"; why += scan.cloth[i].name; why += "': "; why += d.ok ? "picked another grid" : d.why; }
    }
    if (out.size() > 1)
    {
        const int mode = out[0].mode;
        for (size_t i = 1; i < out.size(); )
            if (out[i].mode != mode) { why += why.empty() ? "" : "; "; why += "grid '" + out[i].name + "': mode differs from the first grid (dropped)"; out.erase(out.begin() + i); }
            else ++i;
    }
    if (chains)
        for (int i = 0; i < scan.nChain; ++i)
        {
            if (only && *only && strcmp(scan.chain[i].name, only) != 0) continue;
            ChainDesc c;
            if (!BuildChain(names, parents, lpos, lrot, lscale, count, scan.chain[i], c)) { why += why.empty() ? "" : "; "; why += "chain '" + c.name + "': " + c.why; continue; }
            const int mode = !out.empty() ? out[0].mode : (!chains->empty() ? (*chains)[0].mode : c.mode);
            if (c.mode != mode) { why += why.empty() ? "" : "; "; why += "chain '" + c.name + "': mode differs from the cape's (dropped)"; continue; }
            chains->push_back(c);
        }
    if (out.empty() && (!chains || chains->empty()) && why.empty()) why = (only && *only) ? "no valid LEAF rig of that name" : "no valid LEAF_cloth_ grid or LEAF_chain_";
    return (int)out.size();
}
template <class SkelData> inline int BuildAllFromFile(const SkelData& sd, const char* only, std::vector<Desc>& out, std::string& why, std::vector<ChainDesc>* chains = 0)
{
    const size_t n = sd.bones.size();
    if (n < 2 || n > MAX_BONES) { out.clear(); why = "skeleton empty or larger than 1024 bones"; return 0; }
    std::vector<const char*> nm(n); std::vector<int> par(n); std::vector<float> lp(n * 3), lr(n * 4), ls(n * 3);
    for (size_t i = 0; i < n; ++i)
    {
        nm[i] = sd.bones[i].name.c_str(); par[i] = sd.bones[i].parent;
        for (int k = 0; k < 3; ++k) { lp[i * 3 + k] = sd.bones[i].pos[k]; ls[i * 3 + k] = sd.bones[i].scale[k]; }
        for (int k = 0; k < 4; ++k) lr[i * 4 + k] = sd.bones[i].rot[k];
    }
    return BuildAll(&nm[0], &par[0], &lp[0], &lr[0], &ls[0], (int)n, only, out, why, chains);
}

// BODY mode: where each cell would be if it rode its column's anchor rigidly (pins = row 0; the rest = shape-hold
// targets). now[b] = the anchor bones' current model transforms (only the anchors are read). LOCAL mode: the bind
// positions (the caller places them in its own frame). out: n entries, model space.
// Over gear (2026-11-06, in game: the poncho on a Drifter coat + small backpack let both through, it is modelled on the
// bare body). BODY mode only, model units, applied to the targets the cloth is held to (pins included):
//   over = every cell pushed out from its anchor across the body (model X/Z), row 0 at 60 % (the shoulder line);
//   pack = back cells (behind the anchor) pushed further back, ramping from 0 at row 0 to full at row 2 and below.
//   top  = the share of 'over' the top row (row 0, the pins at the shoulder line) gets (2026-11-10: 0.6 left a Dust coat's
//          shoulders through the poncho; LEAF passes CapeOverTop)
// inflate (2026-11-13, user clip: Beep's Dust coat shoulders through the poncho): the parts of a cape skinned straight to
// body bones (the yoke round the neck, the shoulder / arm sides) never got the armour push, only the grid cells did. The
// caller scales the cape's COPY of the anchor bone by this factor (everything above the chest grows about the chest
// centre); the grid offsets are divided by it here, so the cells stay where the push below puts them.
struct GearFit { float over, pack, top, inflate; GearFit() : over(0.0f), pack(0.0f), top(0.6f), inflate(1.0f) {} };
inline bool GearFitOk(const GearFit& g) { return g.over >= 0.0f && g.over <= 4.0f && g.pack >= 0.0f && g.pack <= 6.0f && g.top >= 0.0f && g.top <= 1.0f && g.inflate >= 1.0f && g.inflate <= 2.0f; }
// The yoke factor for an armour thickness: 1 + strength x over / 3 (3 model units = the shoulder half-width the push is
// meant to reach in full), capped at 1.5. strength 0 = off.
// The back panel's shape hold weakens as the wind grows (2026-11-13, user in the Great Desert: "it seems to barely react to
// wind"; game log: hem lean 2-10 deg at a cape push of 28-340; sandbox tests\wind_hold.ini: the hold is the limiter, every
// other limiter off changed nothing). A plain lower hold also lengthens the run trail (sandbox Run: 59 -> 72 deg), so the
// hold stays as set in calm air and while running, and drops with the wind's push: hold / (1 + push / pushHalf).
// pushHalf <= 0 = off. Never below a quarter of the hold, never above it.
inline float HoldForWind(float hold, float push, float pushHalf)
{
    if (!(hold > 0.0f) || !(pushHalf > 0.0f) || !(push > 0.0f)) return hold;
    float h = hold / (1.0f + push / pushHalf);
    if (!(h >= hold * 0.25f)) h = hold * 0.25f;   // also NaN
    return h > hold ? hold : h;
}
// true when `name` contains one of the comma-separated parts of `list`, case-insensitively (an empty part never matches)
inline bool NameInList(const char* name, const char* list)
{
    if (!name || !list) return false;
    for (const char* p = list; *p; )
    {
        while (*p == ',' || *p == ' ') ++p;
        const char* e = p; while (*e && *e != ',') ++e;
        const char* q = e; while (q > p && q[-1] == ' ') --q;
        const int n = (int)(q - p);
        if (n > 0)
            for (const char* s = name; *s; ++s)
            {
                int k = 0;
                while (k < n && s[k] && ((s[k] | 32) == (p[k] | 32) || s[k] == p[k])) ++k;
                if (k == n) return true;
            }
        p = e;
    }
    return false;
}
inline float YokeScale(float over, float strength)
{
    if (!(over > 0.0f) || !(strength > 0.0f)) return 1.0f;
    const float k = 1.0f + strength * over / 3.0f;
    return k < 1.0f ? 1.0f : (k > 1.5f ? 1.5f : k);
}
// true when every column of the grid rides the same body bone (the yoke inflate is only exact then)
inline bool SingleAnchor(const Desc& d) { if (d.mode != MODE_BODY || d.cols < 1) return false; for (int c = 1; c < d.cols; ++c) if (d.anchor[c] != d.anchor[0]) return false; return d.anchor[0] >= 0; }

// ---------------------------------------------------------------- spread (2026-11-28, PZA's Valkyrie Harness)
// A grid turned about its pin line toward a target direction, blended in by an amount 0..1 (the host: the wearer's speed,
// capestep::SpreadUpdate). User, after the first in-game try: "I thought when running they'd actually fan out like an angel but
// they kinda just dangle". Every cell's TARGET (row 0 = the pins, the rest = the shape hold) is turned, so with a firm hold the
// whole grid swings open like a rigid wing and the cloth still moves around it; nothing changes in the rig or the Rig Convention.
// The turn: the grid's frame at bind (long axis = pin line centre -> bottom row centre, across = row 0 first -> last column, the
// sheet's normal facing the wearer's back, -Z) onto the target frame (long axis = dir, the normal as close to -Z as dir allows).
// Kept per column in that column's anchor bind frame, like Desc::offset, so it rides the anchor exactly as the offsets do.
struct Spread
{
    bool on; float amount;                       // amount 0 = folded (bind), 1 = the full turn
    Quat colRot[rig::MAX_COLS]; V3 colPivot[rig::MAX_COLS];
    V3 colHinge[rig::MAX_COLS];                  // the pin line (unit) in the anchor's bind frame: a flight beat turns about it (2026-11-29)
    float turnDeg;                               // the full turn's angle (logged)
    Spread() : on(false), amount(0.0f), turnDeg(0.0f) {}
};
namespace detail
{
    inline V3 SpreadUnit(const V3& v, const V3& fb) { const float l = sqrtf(v.x * v.x + v.y * v.y + v.z * v.z); return (l > 1e-6f && Fin(v)) ? v * (1.0f / l) : fb; }
}
// q^t from the identity (the short way round), t clamped to 0..1
inline Quat QPow01(const Quat& qIn, float t)
{
    Quat q = QNorm(qIn); if (q.w < 0.0f) q = Quat(-q.w, -q.x, -q.y, -q.z);
    if (!(t > 0.0f)) return Quat(); if (t > 1.0f) t = 1.0f;
    const float w = q.w > 1.0f ? 1.0f : q.w, half = acosf(w), sh = sinf(half);
    if (!(sh > 1e-6f)) return Quat();
    const float k = sinf(half * t) / sh;
    return QNorm(Quat(cosf(half * t), q.x * k, q.y * k, q.z * k));
}
// The full turn for a BODY grid toward dir (model space, need not be unit). false (why set) for a LOCAL grid, a degenerate grid or
// a dir that is not finite / zero; then the grid never spreads.
inline bool MakeSpread(const Desc& d, const V3& dirIn, Spread& out, std::string& why)
{
    out = Spread();
    if (!d.ok || d.mode != MODE_BODY || d.rows < 2 || d.cols < 1 || (int)d.rest.size() < d.n) { why = "spread: only a BODY grid of 2+ rows can spread"; return false; }
    if (d.rows > rig::MAX_ROWS || d.cols > rig::MAX_COLS) { why = "spread: the grid is larger than the rig limit"; return false; }   // Gemini 2026-11-29
    if (!Fin(dirIn) || !(Len(dirIn) > 1e-4f)) { why = "spread: the direction is zero or not finite"; return false; }
    V3 piv(0, 0, 0), tip(0, 0, 0);
    for (int c = 0; c < d.cols; ++c) { piv = piv + d.rest[d.Idx(0, c)]; tip = tip + d.rest[d.Idx(d.rows - 1, c)]; }
    piv = piv * (1.0f / d.cols); tip = tip * (1.0f / d.cols);
    // Gemini 2026-11-29: a collapsed or non-finite bind grid used to fall back to "down" and spread with a made-up turn
    if (!Fin(piv) || !Fin(tip) || !(Len(tip - piv) > 1e-3f)) { why = "spread: the grid's pin row and bottom row are at the same place (or not finite)"; return false; }
    const V3 a = detail::SpreadUnit(tip - piv, V3(0, -1, 0));
    V3 across = d.cols > 1 ? d.rest[d.Idx(0, d.cols - 1)] - d.rest[d.Idx(0, 0)] : V3(1, 0, 0);
    across = across - a * Dot(across, a);
    if (!(Len(across) > 1e-5f)) { across = autorig::Cross(V3(0, 0, 1), a); if (!(Len(across) > 1e-5f)) across = V3(1, 0, 0); }
    V3 n = detail::SpreadUnit(autorig::Cross(across, a), V3(0, 0, -1));
    if (n.z > 0.0f) n = n * -1.0f;                               // the sheet's normal faces the wearer's back
    const V3 c0 = autorig::Cross(n, a);                           // right-handed: a x c0 = n
    const V3 t = detail::SpreadUnit(dirIn, a);
    V3 tn = V3(0, 0, -1) - t * Dot(V3(0, 0, -1), t);
    tn = detail::SpreadUnit(tn, autorig::Cross(t, V3(1, 0, 0)));
    const V3 tc = autorig::Cross(tn, t);
    const Quat from = QNorm(QFromAxes(a, c0, n)), to = QNorm(QFromAxes(t, tc, tn));
    const Quat Rm = QNorm(QMul(to, QConj(from)));
    if (!Fin(Rm)) { why = "spread: the turn is not finite"; return false; }
    { const float w = fabsf(Rm.w) > 1.0f ? 1.0f : fabsf(Rm.w); out.turnDeg = 2.0f * acosf(w) * 57.29578f; }
    // Gemini 2026-11-29: near 180 deg "the short way round" is a coin toss (a left and a right wing could open opposite ways,
    // one through the wearer); refuse, the modder picks a direction less than 170 deg from the folded wing
    if (out.turnDeg > 170.0f) { why = "spread: the turn is more than 170 degrees (the way round is not clear); choose a direction nearer the folded grid"; out.turnDeg = 0.0f; return false; }
    for (int c = 0; c < d.cols; ++c)
    {
        const int an = d.anchor[c];
        if (an < 0 || an >= (int)d.bind.size()) { why = "spread: a column without an anchor"; return false; }
        const Xf& b = d.bind[an];
        out.colRot[c] = QNorm(QMul(QMul(QConj(b.q), Rm), b.q));   // the model turn, seen in the anchor's bind frame
        out.colPivot[c] = QRot(QConj(b.q), piv - b.p);            // as Desc::offset is built
        out.colHinge[c] = QRot(QConj(b.q), c0);                   // c0 x a = -n: a positive turn about it moves the tip toward the front
        if (!Fin(out.colRot[c]) || !Fin(out.colPivot[c])) { why = "spread: an anchor's bind pose is not finite"; return false; }
    }
    out.on = true;
    return true;
}

// ---- Flight poses (2026-11-29, PZA's Valkyrie Harness + WASD and Controller Support's flight).
// While the wearer flies, a spreading grid blends between four poses: the
// ground pose (the speed spread, open^amount), hover (fully open), cruise and dive (their own directions, made like the spread);
// on top, a beat about the grid's pin line (Spread::colHinge) of flapDeg x sin(phase). The result is handed to Targets as a spread
// of amount 1, so the pins and the shape hold carry it exactly as they carry the speed spread. Not flying (ground weight 1, no
// beat) the host passes the plain spread and nothing changes.
struct FlightGrid
{
    bool on; Spread cruise, dive;                // a pose with .on false falls back: dive -> cruise -> hover (the open pose)
    FlightGrid() : on(false) {}
};
inline bool MakeFlight(const Desc& d, const Spread& open, const V3* cruiseDir, const V3* diveDir, FlightGrid& out, std::string& why)
{
    out = FlightGrid();
    if (!open.on) { why = "flight: the grid needs a spread direction first (\"spread\".\"rigs\")"; return false; }
    if (cruiseDir && !MakeSpread(d, *cruiseDir, out.cruise, why)) { why = "flight cruise: " + why; out = FlightGrid(); return false; }
    if (diveDir && !MakeSpread(d, *diveDir, out.dive, why)) { why = "flight dive: " + why; out = FlightGrid(); return false; }
    out.on = true;
    return true;
}
enum { FLY_GROUND = 0, FLY_HOVER = 1, FLY_CRUISE = 2, FLY_DIVE = 3, FLY_GLIDE = 4 };   // GLIDE (2026-11-29): the cruise pose, no beat
struct FlightMix
{
    float w[4];                                  // ground, hover, cruise, dive (sum 1)
    float flapDeg, phase;                        // the beat's size (degrees, each way) and phase (radians)
    FlightMix() : flapDeg(0.0f), phase(0.0f) { w[0] = 1.0f; w[1] = w[2] = w[3] = 0.0f; }
};
inline bool FlightActive(const FlightMix& m) { return !(m.w[0] >= 1.0f - 1e-6f) || m.flapDeg > 1e-4f; }
namespace detail
{
    inline Quat QAlign(const Quat& q, const Quat& ref) { return (q.w * ref.w + q.x * ref.x + q.y * ref.y + q.z * ref.z) < 0.0f ? Quat(-q.w, -q.x, -q.y, -q.z) : q; }
    inline Quat QAxisDeg(const V3& axis, float deg)
    {
        const float l = Len(axis); if (!(l > 1e-6f) || !(deg == deg) || !Fin(axis)) return Quat();
        const float h = 0.5f * deg * 0.017453293f, s = sinf(h) / l;
        return Quat(cosf(h), axis.x * s, axis.y * s, axis.z * s);
    }
}
// The flown spread for one grid: out.colRot = blend(ground, hover, cruise, dive) x beat, out.amount = 1. groundAmount = the speed
// spread's amount (0..1). A grid without flight poses (fg.on false) still hovers and beats with its open pose.
inline void FlightSpread(const Spread& open, const FlightGrid& fg, const FlightMix& m, float groundAmount, int cols, Spread& out)
{
    out = open; out.amount = 1.0f;
    if (!open.on) { out.amount = 0.0f; return; }
    float w[4], sum = 0.0f;
    for (int i = 0; i < 4; ++i) { w[i] = (m.w[i] == m.w[i] && m.w[i] > 0.0f) ? (m.w[i] < 1.0f ? m.w[i] : 1.0f) : 0.0f; sum += w[i]; }
    if (!(sum > 1e-6f)) { w[0] = 1.0f; sum = 1.0f; }
    const float deg = (m.flapDeg == m.flapDeg && m.flapDeg > 0.0f) ? (m.flapDeg < 45.0f ? m.flapDeg : 45.0f) : 0.0f;
    const float beat = (m.phase == m.phase && fabsf(m.phase) < 1e6f) ? deg * sinf(m.phase) : 0.0f;
    const int nc = cols < rig::MAX_COLS ? cols : rig::MAX_COLS;
    for (int c = 0; c < nc; ++c)
    {
        const Quat qh = QPow01(open.colRot[c], 1.0f);
        const Quat qg = detail::QAlign(QPow01(open.colRot[c], groundAmount), qh);
        const Quat qc = (fg.on && fg.cruise.on) ? detail::QAlign(QPow01(fg.cruise.colRot[c], 1.0f), qh) : qh;
        const Quat qd = (fg.on && fg.dive.on) ? detail::QAlign(QPow01(fg.dive.colRot[c], 1.0f), qh) : qc;
        const Quat* q[4] = { &qg, &qh, &qc, &qd };
        Quat s(0.0f, 0.0f, 0.0f, 0.0f);
        for (int i = 0; i < 4; ++i) { const float k = w[i] / sum; s = Quat(s.w + q[i]->w * k, s.x + q[i]->x * k, s.y + q[i]->y * k, s.z + q[i]->z * k); }
        const float sl = sqrtf(s.w * s.w + s.x * s.x + s.y * s.y + s.z * s.z);
        s = (sl > 1e-6f && Fin(s)) ? QNorm(s) : qh;
        const Quat r = QNorm(QMul(s, detail::QAxisDeg(open.colHinge[c], beat)));
        out.colRot[c] = Fin(r) ? r : qh;
    }
}

inline void Targets(const Desc& d, const Xf* now, V3* out, const GearFit& gear = GearFit(), const Spread* spread = 0)
{
    const bool fit = GearFitOk(gear) && (gear.over > 0.0f || gear.pack > 0.0f);
    const bool turn = spread && spread->on && spread->amount > 0.0f && d.mode == MODE_BODY && now;
    Quat colQ[rig::MAX_COLS];
    if (turn) for (int c = 0; c < d.cols && c < rig::MAX_COLS; ++c) colQ[c] = QPow01(spread->colRot[c], spread->amount);
    for (int r = 0; r < d.rows; ++r) for (int c = 0; c < d.cols; ++c)
    {
        const int i = d.Idx(r, c);
        if (d.mode != MODE_BODY || !now) { out[i] = d.rest[i]; continue; }
        const Xf& a = now[d.anchor[c]];
        float s = (a.sy > 1e-3f && a.sy < 1e3f) ? a.sy / (d.bind[d.anchor[c]].sy > 1e-3f ? d.bind[d.anchor[c]].sy : 1.0f) : 1.0f;
        if (fit && gear.inflate > 1.0f) s /= gear.inflate;   // the anchor copy carries the yoke inflate: not for the cells
        V3 off = d.offset[i];
        if (turn && c < rig::MAX_COLS) off = spread->colPivot[c] + QRot(colQ[c], off - spread->colPivot[c]);
        out[i] = a.p + QRot(a.q, off * s);
        if (!fit) continue;
        float rx = out[i].x - a.p.x, rz = out[i].z - a.p.z;
        const float rl = sqrtf(rx * rx + rz * rz);
        if (rl > 1e-3f && gear.over > 0.0f)
        {
            const float k = gear.over * s * (r == 0 ? gear.top : 1.0f) / rl;
            out[i].x += rx * k; out[i].z += rz * k;
        }
        if (gear.pack > 0.0f && rz < 0.0f)   // model +Z = the wearer's front
        {
            const float ramp = r >= 2 ? 1.0f : r * 0.5f;
            out[i].z -= gear.pack * s * ramp;
        }
    }
}

// The cells' wanted model transforms (positions mp from the cloth, orientations = the grid frame now x the bind frame's
// inverse x the bind orientation: the bind pose gives back exactly the bind orientations) and the bone-local values
// Ogre needs: local = parent^-1 x wanted, the parent being the cell above (its wanted transform), or a non-cell bone
// whose current model transform the caller gives in now[] (static root: its bind; a copied body bone: read from Ogre).
// Kenshi's derived position = parentPos + parentOri x (parentScale.y x local) (F47): divided out here.
inline void CellLocals(const Desc& d, const V3* mp, const Xf* now, V3* localPos, Quat* localOri, Quat* modelOri)
{
    for (int r = 0; r < d.rows; ++r) for (int c = 0; c < d.cols; ++c)
    {
        const int i = d.Idx(r, c);
        modelOri[i] = QNorm(QMul(QMul(GridFrame(mp, d.rows, d.cols, r, c), d.frameInv[i]), d.bindOri[i]));
    }
    for (int r = 0; r < d.rows; ++r) for (int c = 0; c < d.cols; ++c)
    {
        const int i = d.Idx(r, c), pb = d.parentBone[i];
        Xf par;   // identity: a cell without a parent is in model space already
        if (d.parentKind[i] == PARENT_CELL) { int pr = 0, pc = 0; detail::IsCell(d, pb, pr, pc); par = Xf(mp[d.Idx(pr, pc)], modelOri[d.Idx(pr, pc)], 1.0f); }
        else if (pb >= 0) par = now ? now[pb] : d.bind[pb];
        const Quat pinv = QConj(QNorm(par.q));
        const float s = (par.sy > 1e-3f && par.sy < 1e3f) ? par.sy : 1.0f;
        localPos[i] = QRot(pinv, mp[i] - par.p) * (1.0f / s);
        localOri[i] = QNorm(QMul(pinv, modelOri[i]));
        if (!Fin(localPos[i]) || !Fin(localOri[i])) { localPos[i] = QRot(pinv, d.rest[i] - par.p); localOri[i] = QNorm(QMul(pinv, d.bindOri[i])); }
    }
}

// One-line summary for the log
inline std::string Describe(const Desc& d)
{
    char b[400];
    if (!d.ok) { _snprintf_s(b, sizeof(b), _TRUNCATE, "no cape rig: %s", d.why.c_str()); return b; }
    int moving = 0, chained = 0; for (int i = 0; i < d.n; ++i) { if (d.parentKind[i] == PARENT_MOVING) ++moving; if (d.parentKind[i] == PARENT_CELL) ++chained; }
    _snprintf_s(b, sizeof(b), _TRUNCATE, "cape rig '%s': %d rows x %d cols, mode %s%s%s, root %s, %d body bones copied, cells: %d chained / %d on moving bones / %d static, shortest link %.2f, front reach %.2f (%s), %d bones with non-unit bind scale",
                d.name.c_str(), d.rows, d.cols, d.mode == MODE_BODY ? "BODY (pins ride '" : "LOCAL (pins on the shoulder line)",
                d.mode == MODE_BODY ? d.names[d.anchor[0]].c_str() : "", d.mode == MODE_BODY ? "')" : "",
                d.root >= 0 ? "yes" : "no", (int)d.bodyBones.size(), chained, moving, d.n - chained - moving, d.minLink, d.frontMax,
                d.side == SIDE_WRAP ? "WRAP: both sides, no side push" : (d.side == SIDE_FRONT ? "FRONT panel: kept in front of the body" : "BACK cape"), d.nonUnitScale);
    return b;
}

}} // namespace leaf::caperig
