// HeadTails.h - headwear tails (hachigane / bandana / turban tails, a side flap): which vertices of a head-slot item hang free
// below the skull, and which of those form a tail that may swing. ONE copy, used by the plugin's scan (ChainRig.cpp: does this
// hat get a rig at all), the rig generator (AutoRig.h Loosen, LooseParams::headTails) and the offline tests.
// Author: PZA. Part of LEAF (GPLv3 or later).
//
// 2026-11-16, the user (LEAF Test Squad in Meitou): "the hachigane on these test characters does nothing". Head / hat slots were
// skipped on purpose (ClothIgnoresSlot); the vanilla tails are part of the band's own mesh piece and weighted to the head bone,
// so neither the dangler rule (separate pieces) nor the looseness rule (distance to the body) finds them.
//
// The rule, all distances in units of the skull (s = half the Head -> HeadNub length / 1.08, 1 on the vanilla male):
//   share(v)  0 above the skull's centre; 0 within 0.25 of the neck capsule's surface (masks, hoods and wraps that hug the neck);
//             else ramps 0 -> 1 from 0.35 to 1.15 beyond the skull sphere (radius = half the Head -> HeadNub length).
//   a tail    a connected group (triangles, welded by position) of >= 12 vertices with share > 0.05 that
//             - hangs at least 0.9 tall,                      (a brim or a rim is short)
//             - covers at most 45 deg around the head,        (neck curtains, hoods, chin straps wrap round)
//             - sits at least 65 deg away from the face,      (masks and face plates hang in front)
//             - reaches share >= 0.9 at its tip.              (it really hangs free)
// Measured on all 32 vanilla head-slot items, both sexes (tests\test_headtails.cpp, 2026-11-16): tails found on the
// Hachigane (2 back tails), Side-Angle Hachigane (the side flap; 2 pieces on the female), Bandana (2 knot tails; 1 on the female)
// and Turban (female only, 1 tail); none on the masks, face plates, hoods, zukins, helmets, hats and goggles. Known limit: on the
// smaller female skull one Bandana tail and the Turban's second tail join the knot behind the head (too wide, kept still);
// grouping at share > 0.25 would split them but also swings the female Armoured Hood's back curtain. Heavy items never move
// (the caller's armour-class check).
#pragma once
#include <cmath>
#include <vector>
#include <map>
#include <algorithm>

namespace leaf { namespace headtail {

const float SKULL_MARGIN   = 0.35f;   // beyond the skull sphere before anything moves (skull units)
const float SKULL_RAMP     = 0.80f;   // then free over this distance
const float NECK_CLEAR     = 0.25f;   // vertices this close to the neck capsule never move
const float NECK_RADIUS    = 0.65f;   // the neck capsule (Neck -> Head), as the rig's BindCapsules
const int   TAIL_MIN_VERTS = 12;
const float TAIL_MIN_H     = 0.90f;   // skull units
const float TAIL_MAX_SPAN  = 45.0f;   // degrees around the head
const float TAIL_MIN_FRONT = 65.0f;   // degrees from the face (0 = straight in front)
const float TAIL_MIN_TIP   = 0.90f;   // share at the tail's freest vertex
const int   MAX_TAILS      = 4;       // per item

struct Skull
{
    float c[3], r, s;           // sphere centre, radius, skull unit
    float head[3], neck[3];     // bind positions (model space)
    bool ok;
    Skull() : r(0), s(1), ok(false) { for (int i = 0; i < 3; ++i) { c[i] = head[i] = neck[i] = 0; } }
};

// head, neck: bind positions of Bip01 Head / Bip01 Neck; nub: Bip01 HeadNub, or NULL (then 1.66 x the neck length above the head)
inline Skull SkullFrom(const float head[3], const float* nub, const float neck[3])
{
    Skull k;
    float n[3];
    if (nub) { n[0] = nub[0]; n[1] = nub[1]; n[2] = nub[2]; }
    else
    {
        const float dx = head[0] - neck[0], dy = head[1] - neck[1], dz = head[2] - neck[2];
        const float l = std::sqrt(dx * dx + dy * dy + dz * dz) * 1.66f;
        n[0] = head[0]; n[1] = head[1] + l; n[2] = head[2];
    }
    const float ax = n[0] - head[0], ay = n[1] - head[1], az = n[2] - head[2];
    const float L = std::sqrt(ax * ax + ay * ay + az * az);
    for (int i = 0; i < 3; ++i) { k.c[i] = 0.5f * (head[i] + n[i]); k.head[i] = head[i]; k.neck[i] = neck[i]; }
    k.r = 0.5f * L; k.s = k.r / 1.08f;
    k.ok = L > 0.5f && L < 20.0f && k.c[1] == k.c[1];
    return k;
}

inline float SegDist(const float* p, const float* a, const float* b)
{
    const float ab[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
    const float l2 = ab[0] * ab[0] + ab[1] * ab[1] + ab[2] * ab[2];
    float t = l2 > 1e-8f ? ((p[0] - a[0]) * ab[0] + (p[1] - a[1]) * ab[1] + (p[2] - a[2]) * ab[2]) / l2 : 0.0f;
    t = t < 0 ? 0 : (t > 1 ? 1 : t);
    const float d[3] = { p[0] - (a[0] + ab[0] * t), p[1] - (a[1] + ab[1] * t), p[2] - (a[2] + ab[2] * t) };
    return std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
}

// 0 rigid .. 1 free
inline float Share(const Skull& k, const float* p)
{
    if (!k.ok || !(p[1] < k.c[1])) return 0.0f;
    if (SegDist(p, k.neck, k.head) - NECK_RADIUS * k.s < NECK_CLEAR * k.s) return 0.0f;
    const float d[3] = { p[0] - k.c[0], p[1] - k.c[1], p[2] - k.c[2] };
    float t = (std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) - (k.r + SKULL_MARGIN * k.s)) / (SKULL_RAMP * k.s);
    return t < 0 ? 0.0f : (t > 1 ? 1.0f : (t == t ? t : 0.0f));
}

struct Tail { std::vector<int> verts; float top, bottom, span, front, tip; };
struct Found
{
    std::vector<float> share;       // per vertex (0 for vertices not in an accepted tail)
    std::vector<Tail> tails;        // accepted
    int candidates, rejectShort, rejectWrap, rejectFront, rejectTip;
    Found() : candidates(0), rejectShort(0), rejectWrap(0), rejectFront(0), rejectTip(0) {}
};

namespace detail
{
    inline int Root(std::vector<int>& rep, int a) { while (rep[a] != a) { rep[a] = rep[rep[a]]; a = rep[a]; } return a; }
    inline long long PosKey(const float* p)
    {
        const long long x = (long long)std::floor(p[0] * 1000.0f + 0.5f), y = (long long)std::floor(p[1] * 1000.0f + 0.5f), z = (long long)std::floor(p[2] * 1000.0f + 0.5f);
        return (x * 73856093LL) ^ (y * 19349663LL) ^ (z * 83492791LL);
    }
    inline float AngleDeg(float x, float z) { float a = std::atan2(x, z) * 57.2957795f; if (a < 0) a += 360.0f; return a; }
}

// pos: n vertices x 3 floats (stride in floats, >= 3); tri: nTri x 3 indices into them (may be NULL: no grouping, nothing found)
inline void FindTails(const Skull& k, const float* pos, size_t n, size_t stride, const unsigned int* tri, size_t nTri, Found& F)
{
    using namespace detail;
    F = Found();
    F.share.assign(n, 0.0f);
    if (!k.ok || !n || !tri) return;
    std::vector<float> sh(n, 0.0f);
    std::vector<int> rep(n);
    for (size_t v = 0; v < n; ++v) { rep[v] = (int)v; sh[v] = Share(k, pos + v * stride); }
    {   // weld the free vertices that share a position (UV / normal seams), then join them along triangles
        std::map<long long, int> at;
        for (size_t v = 0; v < n; ++v)
        {
            if (!(sh[v] > 0.05f)) continue;
            const long long key = PosKey(pos + v * stride);
            std::map<long long, int>::iterator it = at.find(key);
            if (it == at.end()) at[key] = (int)v; else rep[Root(rep, (int)v)] = Root(rep, it->second);
        }
        for (size_t t = 0; t < nTri; ++t)
        {
            int first = -1;
            for (int j = 0; j < 3; ++j)
            {
                const unsigned int v = tri[t * 3 + j];
                if (v >= n || !(sh[v] > 0.05f)) continue;
                if (first < 0) first = (int)v; else rep[Root(rep, (int)v)] = Root(rep, first);
            }
        }
    }
    std::map<int, std::vector<int> > groups;
    for (size_t v = 0; v < n; ++v) if (sh[v] > 0.05f) groups[Root(rep, (int)v)].push_back((int)v);
    for (std::map<int, std::vector<int> >::iterator it = groups.begin(); it != groups.end(); ++it)
    {
        const std::vector<int>& vs = it->second;
        if ((int)vs.size() < TAIL_MIN_VERTS) continue;
        ++F.candidates;
        Tail T; T.verts = vs; T.top = -1e9f; T.bottom = 1e9f; T.tip = 0;
        std::vector<float> ang; ang.reserve(vs.size());
        double cx = 0, cz = 0;
        for (size_t i = 0; i < vs.size(); ++i)
        {
            const float* p = pos + vs[i] * stride;
            if (p[1] > T.top) T.top = p[1];
            if (p[1] < T.bottom) T.bottom = p[1];
            if (sh[vs[i]] > T.tip) T.tip = sh[vs[i]];
            ang.push_back(AngleDeg(p[0] - k.head[0], p[2] - k.head[2]));
            cx += p[0] - k.head[0]; cz += p[2] - k.head[2];
        }
        std::sort(ang.begin(), ang.end());
        float gap = 0;
        for (size_t i = 0; i < ang.size(); ++i) { float g = (i + 1 < ang.size() ? ang[i + 1] : ang[0] + 360.0f) - ang[i]; if (g > gap) gap = g; }
        T.span = 360.0f - gap;
        float f = AngleDeg((float)cx, (float)cz); if (f > 180.0f) f = 360.0f - f;
        T.front = f;
        if (T.top - T.bottom < TAIL_MIN_H * k.s) { ++F.rejectShort; continue; }
        if (T.span > TAIL_MAX_SPAN) { ++F.rejectWrap; continue; }
        if (T.front < TAIL_MIN_FRONT) { ++F.rejectFront; continue; }
        if (T.tip < TAIL_MIN_TIP) { ++F.rejectTip; continue; }
        if ((int)F.tails.size() >= MAX_TAILS) continue;
        for (size_t i = 0; i < vs.size(); ++i) F.share[vs[i]] = sh[vs[i]];
        F.tails.push_back(T);
    }
}

// the skull as the tails' collider: a capsule along Head -> HeadNub inside the sphere, carried by the head bone (bind space)
inline void SkullCapsule(const Skull& k, float a[3], float b[3], float& r)
{
    const float ax[3] = { k.c[0] - k.head[0], k.c[1] - k.head[1], k.c[2] - k.head[2] };   // half the head axis
    for (int i = 0; i < 3; ++i) { a[i] = k.c[i] - 0.4f * ax[i]; b[i] = k.c[i] + 0.4f * ax[i]; }
    r = 0.9f * k.r;
}

} } // namespace leaf::headtail
