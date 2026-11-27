// PackLink.h - a worn mesh re-written to name a skeleton (pack sway, 2026-11-14). Author: PZA. Part of LEAF (GPLv3 or later).
// Header-only, no Ogre / Kenshi. Offline test: tests\test_packsway.cpp (section "relink").
//
// Why: Kenshi's backpacks (backpack_med_m.mesh, backpack_small_m.mesh ...) link NO skeleton; worn, they borrow the body's
// skeleton instance. A LEAF copy made from such a mesh has no skeleton of its own ("has no skeleton - not copied", D466
// play test 2026-11-14 20:15: every pack copy was thrown away at once, no pack swung). The fix: the same mesh with ONE
// change, a skeleton link to the body's skeleton, written into LEAF's cache; a copy made from it gets its own instance
// of the body skeleton (like Assassin2.mesh, which links male_skeleton.skeleton), and the method-1 copy drives it.
// Everything else is kept as read (MeshOutFromFile keeps every element, the LOD and the tail chunks; bounds as in the file).
#pragma once
#include <string>
#include <vector>
#include <ctype.h>
#include <stdio.h>
#include "MeshWriter.h"

namespace leaf { namespace packlink {

// FNV-1a 64 of the bytes: the cache file name changes when the mod's mesh changes
inline unsigned long long Hash(const unsigned char* d, size_t n)
{
    unsigned long long h = 1469598103934665603ULL;
    for (size_t i = 0; i < n; ++i) { h ^= d[i]; h *= 1099511628211ULL; }
    return h;
}

// The cache resource name: pack_<mesh stem, letters / digits / _ only>_<skeleton stem>_<hash>.mesh
inline std::string CacheName(const std::string& mesh, const std::string& skel, unsigned long long h)
{
    std::string a, b;
    for (size_t i = 0; i < mesh.size() && mesh[i] != '.' && a.size() < 40; ++i) { const char c = mesh[i]; a += (isalnum((unsigned char)c) || c == '_') ? c : '_'; }
    for (size_t i = 0; i < skel.size() && skel[i] != '.' && b.size() < 24; ++i) { const char c = skel[i]; b += (isalnum((unsigned char)c) || c == '_') ? c : '_'; }
    char hx[20]; _snprintf_s(hx, sizeof(hx), _TRUNCATE, "%016llx", h);
    return "pack_" + a + "_" + b + "_" + hx + ".mesh";
}

// mesh bytes -> the same mesh linking `skel`. Refuses: unreadable mesh, a mesh that already links a skeleton (nothing to
// do), no bone weights at all (nothing could follow a bone), a bad skeleton name.
inline bool Relink(const unsigned char* d, size_t n, const std::string& skel, std::vector<unsigned char>& out, std::string& err)
{
    out.clear();
    if (!d || n < 16) { err = "mesh bytes missing"; return false; }
    if (skel.empty() || skel.size() > 200 || skel.find('\n') != std::string::npos) { err = "bad skeleton name"; return false; }
    MeshOut m;
    if (!MeshOutFromFile(d, n, m, err)) { err = "mesh unreadable: " + err; return false; }
    if (!m.skeleton.empty()) { err = "already links " + m.skeleton; return false; }
    size_t w = m.sharedWeights.size();
    for (size_t s = 0; s < m.subs.size(); ++s) w += m.subs[s].weights.size();
    if (w == 0) { err = "no bone weights"; return false; }
    m.skeleton = skel;
    m.skeletallyAnimated = -1;
    MeshWriteOptions opt; opt.requireTangentFrame = false;   // keep Kenshi's own layout exactly (it already draws it)
    if (!WriteMeshToBuffer(m, out, err, opt)) { err = "write: " + err; out.clear(); return false; }
    return true;
}

} }
