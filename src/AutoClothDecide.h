// AutoClothDecide.h - the mesh-only part of ChainRig's per-item cloth decision (rigid accessory / pack sway rig), moved out of
// ChainRig.cpp AnalyseCloth on 2026-11-15 so the LEAF Sandbox's game mode and the offline sweep decide with the SAME code as
// the plugin. No Ogre, no Kenshi. Author: PZA. Part of LEAF (GPLv3 or later).
//
// Rigid accessories (backpacks, bags, carried hats) are weighted to one or two bones, or put almost every vertex on one bone
// (backpacks: 92-93% on the spine, straps on a few others). Cloaks, capes and coats top out near 70% (measured offline
// 2026-10-25). A rigid accessory in the backpack slot swings as one piece (PackSway.h) instead.
#pragma once
#include <algorithm>
#include <map>
#include <set>
#include <vector>
#include "MeshFile.h"
#include "PackSway.h"

namespace leaf { namespace decide {

static const float RIGID_SHARE = 0.85f;   // = ChainRig.h CLOTH_RIGID_SHARE

struct Dominance
{
    int bonesUsed;      // bones with a weight > 0.05 on any vertex
    int topBone;        // the bone most vertices follow most (-1 none)
    float topShare;     // its share of the weighted vertices (1 when none are weighted)
    bool rigid;         // bonesUsed <= 2 or topShare >= RIGID_SHARE
    Dominance() : bonesUsed(0), topBone(-1), topShare(1.0f), rigid(false) {}
};

inline Dominance DominanceOf(const MeshFileData& m)
{
    Dominance d;
    std::set<unsigned short> bonesUsed;
    std::map<unsigned short, unsigned int> domCount;
    unsigned int domTotal = 0;
    for (size_t si = 0; si < m.subs.size(); ++si)
    {
        const MeshSubData& s = m.subs[si];
        std::vector<float> bestW(s.vertexCount, 0.0f);
        std::vector<int> bestB(s.vertexCount, -1);
        for (size_t i = 0; i < s.weights.size(); ++i)
        {
            const MeshVertexBoneWeight& bw = s.weights[i];
            if (bw.weight > 0.05f) bonesUsed.insert(bw.bone);
            if (bw.vertex < s.vertexCount && bw.weight > bestW[bw.vertex]) { bestW[bw.vertex] = bw.weight; bestB[bw.vertex] = bw.bone; }
        }
        for (unsigned int v = 0; v < s.vertexCount; ++v)
            if (bestB[v] >= 0) { ++domCount[(unsigned short)bestB[v]]; ++domTotal; }
    }
    unsigned int topDom = 0;
    for (std::map<unsigned short, unsigned int>::const_iterator di = domCount.begin(); di != domCount.end(); ++di)
        if (di->second > topDom) { topDom = di->second; d.topBone = di->first; }
    d.topShare = domTotal ? (float)topDom / domTotal : 1.0f;
    d.bonesUsed = (int)bonesUsed.size();
    d.rigid = bonesUsed.size() <= 2 || d.topShare >= RIGID_SHARE;
    return d;
}

// The pack sway rig from the main bone's bind-space vertices. spineXZ: Bip01 Spine2's bind position (x, z). count: vertices used.
inline bool PackRigOf(const MeshFileData& m, int topBone, const float spineXZ[2], pack::Rig& rig, int* count = 0)
{
    std::vector<float> pp;
    for (size_t si = 0; si < m.subs.size(); ++si)
    {
        const MeshSubData& s = m.subs[si];
        std::vector<float> bw(s.vertexCount, 0.0f); std::vector<int> bb(s.vertexCount, -1);
        for (size_t i = 0; i < s.weights.size(); ++i) { const MeshVertexBoneWeight& w = s.weights[i]; if (w.vertex < s.vertexCount && w.weight > bw[w.vertex]) { bw[w.vertex] = w.weight; bb[w.vertex] = w.bone; } }
        for (unsigned int v = 0; v < s.vertexCount; ++v)
            if (bb[v] == topBone && v * 3 + 2 < s.positions.size()) { pp.push_back(s.positions[v * 3]); pp.push_back(s.positions[v * 3 + 1]); pp.push_back(s.positions[v * 3 + 2]); }
    }
    if (count) *count = (int)(pp.size() / 3);
    return !pp.empty() && pack::BuildRig(&pp[0], (int)(pp.size() / 3), topBone, spineXZ, rig);
}

// A worn pack as colliders for OTHER cloth (2026-11-17, the user: cloth rides over backpacks, on by default; both games): the bag
// as one or two upright capsules inside the box of its main-bone vertices (3rd..97th percentile per axis, so straps and tassels
// that stick out don't widen it), radius 0.4 x its depth, side by side along its wide side - the shape AutoRig gives a pack's
// tassels (AutoRig.h "pack bag collider"). Only vertices behind the back count (z < spineZ - 0.3, Bip01 Spine2's bind z): the
// straps share the bag's bone and wrap forward over the shoulders, which made the bag twice as deep (test_autoclothbones 5b,
// 2026-11-17). Bind (model) space, carried by the main bone. Returns the count (0..2).
struct PackCap { int bone; float a[3], b[3], r; PackCap() : bone(-1), r(0) { for (int i = 0; i < 3; ++i) a[i] = b[i] = 0.0f; } };
inline int PackBagCaps(const MeshFileData& m, int topBone, float spineZ, PackCap out[2])
{
    std::vector<float> xs, ys, zs;
    for (size_t si = 0; si < m.subs.size(); ++si)
    {
        const MeshSubData& s = m.subs[si];
        std::vector<float> bw(s.vertexCount, 0.0f); std::vector<int> bb(s.vertexCount, -1);
        for (size_t i = 0; i < s.weights.size(); ++i) { const MeshVertexBoneWeight& w = s.weights[i]; if (w.vertex < s.vertexCount && w.weight > bw[w.vertex]) { bw[w.vertex] = w.weight; bb[w.vertex] = w.bone; } }
        for (unsigned int v = 0; v < s.vertexCount; ++v)
            if (bb[v] == topBone && v * 3 + 2 < s.positions.size())
            {
                const float x = s.positions[v * 3], y = s.positions[v * 3 + 1], z = s.positions[v * 3 + 2];
                if (x == x && y == y && z == z && x > -1e4f && x < 1e4f && y > -1e4f && y < 1e4f && z > -1e4f && z < 1e4f && z < spineZ - 0.3f) { xs.push_back(x); ys.push_back(y); zs.push_back(z); }
            }
    }
    if (topBone < 0 || xs.size() < 12) return 0;
    std::sort(xs.begin(), xs.end()); std::sort(ys.begin(), ys.end()); std::sort(zs.begin(), zs.end());
    const size_t n = xs.size(), i0 = n * 3 / 100, i1 = n - 1 - n * 3 / 100;
    const float lo[3] = { xs[i0], ys[i0], zs[i0] }, hi[3] = { xs[i1], ys[i1], zs[i1] };
    const float c[3] = { (lo[0] + hi[0]) * 0.5f, (lo[1] + hi[1]) * 0.5f, (lo[2] + hi[2]) * 0.5f }, d[3] = { hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2] };
    const bool alongX = d[0] >= d[2];                                // the wide side
    const float thin = alongX ? d[2] : d[0], wide = alongX ? d[0] : d[2];
    const float r = 0.4f * thin;                                     // 0.8 x the half depth
    if (!(r > 0.05f && r < 5.0f)) return 0;
    const float y0 = lo[1] + r, y1 = hi[1] - r;
    const float off = wide * 0.5f - r > 0.0f ? wide * 0.5f - r : 0.0f;
    int k = 0;
    for (int sgn = -1; sgn <= 1 && k < 2; sgn += 2)
    {
        PackCap& p = out[k];
        p.bone = topBone; p.r = r;
        const float sx = alongX ? off * sgn : 0.0f, sz = alongX ? 0.0f : off * sgn;
        p.a[0] = c[0] + sx; p.a[1] = y0 < y1 ? y0 : c[1]; p.a[2] = c[2] + sz;
        p.b[0] = c[0] + sx; p.b[1] = y0 < y1 ? y1 : c[1]; p.b[2] = c[2] + sz;
        ++k;
        if (off <= 0.0f) break;   // a narrow bag: one capsule
    }
    return k;
}

} }
