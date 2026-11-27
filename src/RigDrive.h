// RigDrive.h - the drive data of an auto-rig, as text (LEAF 1.0 item 8, bone route). Author: PZA. Part of LEAF (GPLv3 or later).
//
// The rig cache (RigCache.h) keeps a rig's .mesh + .skeleton for Ogre. Driving the rig's cloth bones in game needs more than
// those two files hold: each cloth bone's bind frame, the body weights it follows at rest (attach weights), its looseness,
// and which grid / chain it belongs to. That is the "drive data" of an autorig::Result. It is written next to the rig as
//   <stem>.drive.leafrig.txt
// (ends in ".leafrig.txt", so the cache's invalidation and size cap treat it as one of the rig's files, and its name starts
// with "<stem>." so a just-stored rig keeps it). Written BEFORE RigCache::Store (which writes the manifest last), so a
// manifest never vouches for a rig without drive data. A missing or bad drive file on a hit = regenerate (logged).
//
// Format: line based, "key value ...", floats as %.9g (exact float round trip). Every value is checked on load
// (ValidateDrive): indices in range, each cloth bone in exactly one grid / chain, finite numbers, unit bind frames, every
// bone with a positive attach weight, the Rig Convention names, and the bind pose through autorig::ClothMatrices gives
// identity matrices. Fuzzed: tests\fuzz\fuzz_rigdrive.cpp.
//
// No Kenshi or Ogre code.
#pragma once
#include <string>
#include <vector>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "AutoRig.h"

namespace leaf { namespace rigdrive {

enum { DRIVE_FORMAT = 1, MAX_BODY_BONES = 1024, MAX_CLOTH_BONES = rig::MAX_RIGS * rig::MAX_ROWS * rig::MAX_COLS + rig::MAX_RIGS * rig::MAX_CHAIN,
       MAX_LINE = 4096, MAX_TEXT = 4 * 1024 * 1024 };

inline std::string Header() { char b[80]; _snprintf_s(b, sizeof(b), _TRUNCATE, "LEAF auto-rig drive %d, generator %d", (int)DRIVE_FORMAT, (int)autorig::VERSION); return b; }

namespace detail
{
    inline void F(std::string& s, float v) { char b[32]; _snprintf_s(b, sizeof(b), _TRUNCATE, " %.9g", (double)v); s += b; }
    inline void I(std::string& s, int v) { char b[16]; _snprintf_s(b, sizeof(b), _TRUNCATE, " %d", v); s += b; }
    inline void V(std::string& s, const V3& v) { F(s, v.x); F(s, v.y); F(s, v.z); }
    inline bool NameOk(const std::string& n) { if (n.empty() || n.size() > 63) return false; for (size_t i = 0; i < n.size(); ++i) { const char c = n[i]; if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false; } return true; }

    // a tokeniser over one line (no allocation per number; strtod / strtol on a NUL-terminated copy)
    struct Tok
    {
        const char* p; bool bad;
        explicit Tok(const char* s) : p(s), bad(false) {}
        void Skip() { while (*p == ' ' || *p == '\t') ++p; }
        bool Word(std::string& out) { Skip(); const char* s = p; while (*p && *p != ' ' && *p != '\t') ++p; out.assign(s, p); if (out.empty()) bad = true; return !bad; }
        int Int() { Skip(); char* e = 0; const long v = strtol(p, &e, 10); if (e == p || v < -1000000L || v > 1000000L) { bad = true; return 0; } p = e; return (int)v; }
        float Flt() { Skip(); char* e = 0; const double v = strtod(p, &e); if (e == p || !(v == v) || v > 1e18 || v < -1e18) { bad = true; return 0; } p = e; return (float)v; }
        V3 Vec() { V3 r; r.x = Flt(); r.y = Flt(); r.z = Flt(); return r; }
        bool End() { Skip(); return *p == 0; }
    };
    inline bool Unit(const V3& v) { const float l = Len(v); return l > 0.999f && l < 1.001f; }
}

// the drive part of a rig, as text (deterministic: the same rig always gives the same bytes)
inline std::string SaveDrive(const autorig::Result& R)
{
    using namespace detail;
    std::string s = Header() + "\n";
    s += "name " + R.name + "\n";
    s += "body_bones"; I(s, R.bodyBones); s += "\n";
    s += "counts"; I(s, (int)R.bones.size()); I(s, (int)R.grids.size()); I(s, (int)R.chains.size()); s += "\n";
    for (size_t i = 0; i < R.bones.size(); ++i)
    {
        const autorig::Bone& b = R.bones[i];
        s += "bone"; I(s, (int)i); I(s, b.parent); V(s, b.pos); V(s, b.X); V(s, b.Y); V(s, b.Z);
        F(s, b.rot.w); F(s, b.rot.x); F(s, b.rot.y); F(s, b.rot.z);
        for (int k = 0; k < autorig::MAX_W; ++k) I(s, b.attachB[k]);
        for (int k = 0; k < autorig::MAX_W; ++k) F(s, b.attachW[k]);
        I(s, b.grid); I(s, b.row); I(s, b.col); I(s, b.chain); I(s, b.link); I(s, b.verts); F(s, b.loose);
        s += " " + b.name + "\n";
    }
    for (size_t i = 0; i < R.grids.size(); ++i)
    {
        const autorig::Grid& g = R.grids[i];
        s += "grid"; I(s, (int)i); I(s, g.rows); I(s, g.cols); V(s, g.out); F(s, g.a0); F(s, g.a1); I(s, g.verts);
        for (size_t k = 0; k < g.bone.size(); ++k) I(s, g.bone[k]);
        s += " " + g.name + "\n";
    }
    for (size_t i = 0; i < R.chains.size(); ++i)
    {
        const autorig::Chain& c = R.chains[i];
        s += "chain"; I(s, (int)i); I(s, (int)c.bone.size()); I(s, c.piece); I(s, c.verts); F(s, c.length);
        for (size_t k = 0; k < c.bone.size(); ++k) I(s, c.bone[k]);
        s += " " + c.name + "\n";
    }
    for (size_t i = 0; i < R.bagCaps.size(); ++i)   // packs only (2026-11-15); garments without a bag write nothing new
    {
        const autorig::BagCap& b = R.bagCaps[i];
        s += "bagcap"; I(s, (int)i); I(s, b.bone); V(s, b.a); V(s, b.b); F(s, b.r); s += "\n";
    }
    s += "end\n";
    return s;
}

// every check the driver relies on; err names the first problem
inline bool ValidateDrive(const autorig::Result& R, std::string& err)
{
    using namespace detail;
    const int nb = R.bodyBones, nc = (int)R.bones.size();
    if (nb <= 0 || nb > MAX_BODY_BONES) { err = "body bone count out of range"; return false; }
    if (nc <= 0 || nc > MAX_CLOTH_BONES) { err = "cloth bone count out of range"; return false; }
    if (R.grids.size() > (size_t)rig::MAX_RIGS || R.chains.size() > (size_t)rig::MAX_RIGS) { err = "too many grids / chains"; return false; }
    if (R.grids.empty() && R.chains.empty()) { err = "no grid and no chain"; return false; }
    std::vector<int> owner(nc, 0);
    for (int i = 0; i < nc; ++i)
    {
        const autorig::Bone& b = R.bones[i];
        if (!NameOk(b.name)) { err = "bad bone name"; return false; }
        if (b.parent < 0 || b.parent >= nb) { err = "bone parent out of range"; return false; }
        if (!autorig::Fin(b.pos) || !Unit(b.X) || !Unit(b.Y) || !Unit(b.Z)) { err = "bone bind frame not finite / not unit"; return false; }
        if (fabsf(Dot(b.X, b.Y)) > 1e-3f || fabsf(Dot(b.Y, b.Z)) > 1e-3f || fabsf(Dot(b.X, b.Z)) > 1e-3f) { err = "bone bind frame not orthogonal"; return false; }
        float ws = 0;
        for (int k = 0; k < autorig::MAX_W; ++k)
        {
            if (b.attachB[k] < -1 || b.attachB[k] >= nb) { err = "attach bone out of range"; return false; }
            if (!autorig::Fin(b.attachW[k]) || b.attachW[k] < 0.0f || b.attachW[k] > 1.001f) { err = "attach weight out of range"; return false; }
            if (b.attachB[k] >= 0) ws += b.attachW[k];
        }
        if (!(ws > 0.01f)) { err = "a cloth bone with no attach weight"; return false; }
        if (!autorig::Fin(b.loose) || b.loose < 0.0f || b.loose > 1.001f) { err = "looseness out of range"; return false; }
        if ((b.grid < 0) == (b.chain < 0)) { err = "a bone must be in exactly one grid or chain"; return false; }
    }
    for (size_t gi = 0; gi < R.grids.size(); ++gi)
    {
        const autorig::Grid& g = R.grids[gi];
        if (!NameOk(g.name) || g.rows < 2 || g.rows > rig::MAX_ROWS || g.cols < 2 || g.cols > rig::MAX_COLS || (int)g.bone.size() != g.rows * g.cols)
        { err = "bad grid shape / name"; return false; }
        if (!autorig::Fin(g.out) || !Unit(g.out)) { err = "grid outward direction not unit"; return false; }
        for (int k = 0; k < (int)g.bone.size(); ++k)
        {
            const int b = g.bone[k];
            if (b < 0 || b >= nc || owner[b]) { err = "grid bone out of range / used twice"; return false; }
            owner[b] = 1;
            const autorig::Bone& bb = R.bones[b];
            if (bb.grid != (int)gi || bb.row != k / g.cols || bb.col != k % g.cols) { err = "grid bone row / column mismatch"; return false; }
        }
    }
    for (size_t ci = 0; ci < R.chains.size(); ++ci)
    {
        const autorig::Chain& c = R.chains[ci];
        if (!NameOk(c.name) || c.bone.size() < 2 || c.bone.size() > (size_t)rig::MAX_CHAIN || !autorig::Fin(c.length) || !(c.length > 0) || c.length > 1e4f)
        { err = "bad chain shape / name"; return false; }
        for (int k = 0; k < (int)c.bone.size(); ++k)
        {
            const int b = c.bone[k];
            if (b < 0 || b >= nc || owner[b]) { err = "chain bone out of range / used twice"; return false; }
            owner[b] = 1;
            if (R.bones[b].chain != (int)ci || R.bones[b].link != k) { err = "chain bone link mismatch"; return false; }
        }
    }
    for (int i = 0; i < nc; ++i) if (!owner[i]) { err = "a cloth bone in no grid / chain"; return false; }
    {   // the names, through the plugin's own convention parser
        std::vector<const char*> names(nc); for (int i = 0; i < nc; ++i) names[i] = R.bones[i].name.c_str();
        rig::Scan* sc = new rig::Scan; rig::ScanBones(&names[0], nc, *sc);
        const bool ok = sc->nCloth == (int)R.grids.size() && sc->nChain == (int)R.chains.size() && sc->rejectedRigs == 0 && sc->malformed == 0;
        delete sc;
        if (!ok) { err = "bone names do not match the Rig Convention"; return false; }
    }
    {   // bind pose: the frames rebuilt from the bind positions must be the bind frames (identity skin matrices)
        std::vector<autorig::M34> mats(nb, autorig::M34::Identity());
        std::vector<V3> bp(nc); for (int i = 0; i < nc; ++i) bp[i] = R.bones[i].pos;
        autorig::ClothMatrices(R, bp, mats);
        for (int i = 0; i < nc; ++i)
            for (int r = 0; r < 3; ++r) for (int c = 0; c < 4; ++c)
            {
                const float want = (r == c) ? 1.0f : 0.0f, got = mats[nb + i].m[r][c];
                const float tol = c == 3 ? 1e-3f : 1e-4f;
                if (!(fabsf(got - want) <= tol)) { err = "bind pose is not identity through ClothMatrices"; return false; }
            }
    }
    return true;
}

// text -> drive data (only the fields the driver uses are filled; weights stay empty); false + err on anything odd
inline bool LoadDrive(const char* text, size_t size, autorig::Result& R, std::string& err)
{
    using namespace detail;
    R = autorig::Result();
    if (!text || size == 0 || size > MAX_TEXT) { err = "empty or oversized drive file"; return false; }
    const std::string all(text, size);
    if (all.find('\0') != std::string::npos) { err = "NUL byte in the drive file"; return false; }
    size_t at = 0; int lineNo = 0; bool header = false, haveName = false, haveBody = false, haveCounts = false, ended = false;
    int nBones = -1, nGrids = -1, nChains = -1;
    std::vector<char> gotBone, gotGrid, gotChain;
    while (at < all.size() && !ended)
    {
        size_t e = all.find('\n', at); if (e == std::string::npos) e = all.size();
        std::string line = all.substr(at, e - at); at = e + 1; ++lineNo;
        if (!line.empty() && line[line.size() - 1] == '\r') line.erase(line.size() - 1);
        if (line.size() > MAX_LINE) { err = "line too long"; return false; }
        if (!header) { if (line != Header()) { err = "not a drive file of this version"; return false; } header = true; continue; }
        if (line.empty()) continue;
        Tok t(line.c_str()); std::string key; t.Word(key);
        if (key == "end") { ended = true; break; }
        if (key == "name") { if (!t.Word(R.name) || !t.End() || !NameOk(R.name)) { err = "bad name line"; return false; } haveName = true; continue; }
        if (key == "body_bones") { R.bodyBones = t.Int(); if (t.bad || !t.End() || R.bodyBones <= 0 || R.bodyBones > MAX_BODY_BONES) { err = "bad body_bones line"; return false; } haveBody = true; continue; }
        if (key == "counts")
        {
            if (haveCounts) { err = "counts given twice"; return false; }
            nBones = t.Int(); nGrids = t.Int(); nChains = t.Int();
            if (t.bad || !t.End() || nBones <= 0 || nBones > MAX_CLOTH_BONES || nGrids < 0 || nGrids > rig::MAX_RIGS || nChains < 0 || nChains > rig::MAX_RIGS) { err = "bad counts line"; return false; }
            R.bones.assign(nBones, autorig::Bone()); R.grids.assign(nGrids, autorig::Grid()); R.chains.assign(nChains, autorig::Chain());
            gotBone.assign(nBones, 0); gotGrid.assign(nGrids, 0); gotChain.assign(nChains, 0);
            haveCounts = true; continue;
        }
        if (!haveCounts) { err = "data before the counts line"; return false; }
        if (key == "bone")
        {
            const int i = t.Int(); if (t.bad || i < 0 || i >= nBones || gotBone[i]) { err = "bad bone index"; return false; }
            autorig::Bone& b = R.bones[i];
            b.parent = t.Int(); b.pos = t.Vec(); b.X = t.Vec(); b.Y = t.Vec(); b.Z = t.Vec();
            b.rot.w = t.Flt(); b.rot.x = t.Flt(); b.rot.y = t.Flt(); b.rot.z = t.Flt();
            for (int k = 0; k < autorig::MAX_W; ++k) b.attachB[k] = t.Int();
            for (int k = 0; k < autorig::MAX_W; ++k) b.attachW[k] = t.Flt();
            b.grid = t.Int(); b.row = t.Int(); b.col = t.Int(); b.chain = t.Int(); b.link = t.Int(); b.verts = t.Int(); b.loose = t.Flt();
            t.Word(b.name);
            if (t.bad || !t.End()) { err = "bad bone line"; return false; }
            gotBone[i] = 1; continue;
        }
        if (key == "grid")
        {
            const int i = t.Int(); if (t.bad || i < 0 || i >= nGrids || gotGrid[i]) { err = "bad grid index"; return false; }
            autorig::Grid& g = R.grids[i];
            g.rows = t.Int(); g.cols = t.Int(); g.out = t.Vec(); g.a0 = t.Flt(); g.a1 = t.Flt(); g.verts = t.Int();
            if (t.bad || g.rows < 2 || g.rows > rig::MAX_ROWS || g.cols < 2 || g.cols > rig::MAX_COLS) { err = "bad grid shape"; return false; }
            g.bone.resize(g.rows * g.cols);
            for (size_t k = 0; k < g.bone.size(); ++k) g.bone[k] = t.Int();
            t.Word(g.name);
            if (t.bad || !t.End()) { err = "bad grid line"; return false; }
            gotGrid[i] = 1; continue;
        }
        if (key == "chain")
        {
            const int i = t.Int(); if (t.bad || i < 0 || i >= nChains || gotChain[i]) { err = "bad chain index"; return false; }
            autorig::Chain& c = R.chains[i];
            const int n = t.Int(); c.piece = t.Int(); c.verts = t.Int(); c.length = t.Flt();
            if (t.bad || n < 2 || n > rig::MAX_CHAIN) { err = "bad chain length"; return false; }
            c.bone.resize(n);
            for (int k = 0; k < n; ++k) c.bone[k] = t.Int();
            t.Word(c.name);
            if (t.bad || !t.End()) { err = "bad chain line"; return false; }
            gotChain[i] = 1; continue;
        }
        if (key == "bagcap")
        {   // a pack's bag collider (2026-11-15): in order, at most MAX_BAG_CAPS, on a body bone, finite, a sane radius
            autorig::BagCap b; const int i = t.Int(); b.bone = t.Int(); b.a = t.Vec(); b.b = t.Vec(); b.r = t.Flt();
            if (t.bad || !t.End() || i != (int)R.bagCaps.size() || i >= autorig::MAX_BAG_CAPS || !haveBody || b.bone < 0 || b.bone >= R.bodyBones ||
                !autorig::Fin(b.a) || !autorig::Fin(b.b) || !autorig::Fin(b.r) || !(b.r > 0.0f) || b.r > 20.0f) { err = "bad bagcap line"; return false; }
            R.bagCaps.push_back(b); continue;
        }
        err = "unknown line '" + key.substr(0, 24) + "'"; return false;
    }
    if (!header || !haveName || !haveBody || !haveCounts || !ended) { err = "drive file incomplete"; return false; }
    for (int i = 0; i < nBones; ++i) if (!gotBone[i]) { err = "a bone line is missing"; return false; }
    for (int i = 0; i < nGrids; ++i) if (!gotGrid[i]) { err = "a grid line is missing"; return false; }
    for (int i = 0; i < nChains; ++i) if (!gotChain[i]) { err = "a chain line is missing"; return false; }
    if (!ValidateDrive(R, err)) return false;
    R.ok = true;
    return true;
}

}} // namespace leaf::rigdrive
