// RadiantHide.h - the Radiant beads fallback: which of Kenshi's own chain pieces LEAF hides. Author: PZA. Part of LEAF (GPLv3 or later).
// User decision (votes 2026-11-02): "Radiant fallback = real chain hidden by LEAF". The item ships the real physics chain
// (okranite_chain3b.phs: actors with the models okr_chain_upper.mesh, okr_chain_lower.mesh, okr_chain_medallion.mesh,
// the medallion actor also carries the "Light of Okran" light), so without LEAF the player sees Kenshi's PhysX chain.
// With LEAF drawing that wearer's beads, the three chain ENTITIES are hidden (exported MovableObject::setVisible, F40);
// never their scene nodes (the light hangs on the medallion's node and must stay on).
// Pure logic: tests\test_safety.cpp, tests\fuzz\fuzz_safety.cpp.
#pragma once
#include <math.h>

namespace leaf
{
namespace radiant
{
    static const char* const FALLBACK_MESHES[3] = { "okr_chain_upper.mesh", "okr_chain_lower.mesh", "okr_chain_medallion.mesh" };

    inline char Lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; }
    // Case-insensitive match on the file name only: Kenshi may report "okr_chain_upper.mesh" or a path such as the .phs's
    // own "KWap\mods\OkraniteRadiantBeads\okr_chain_upper.mesh" (either slash). NULL / empty / over-long = no match.
    inline bool IsFallbackChainMesh(const char* name)
    {
        if (!name) return false;
        const char* base = name; int len = 0;
        for (const char* p = name; *p; ++p) { if (*p == '\\' || *p == '/') base = p + 1; if (++len > 1024) return false; }
        for (int k = 0; k < 3; ++k)
        {
            const char* a = base; const char* b = FALLBACK_MESHES[k];
            while (*a && *b && Lower(*a) == *b) { ++a; ++b; }
            if (!*a && !*b) return true;
        }
        return false;
    }

    struct Piece
    {
        float x, y, z;           // entity's world position (same space as the wearers)
        const char* mesh;        // its mesh name
        bool onCharacterNode;    // attached to a character's own scene node (worn meshes, LEAF copies): never touched
        const void* owner;       // the wearer it was hidden for at the last scan (Wearer::key), NULL = none (sticky rule)
    };
    struct Wearer
    {
        float x, y, z;           // the bead hang point NOW (or the pelvis)
        bool leafDrawn;          // LEAF draws this wearer's beads NOW (rig alive, visuals created, LOD tier >= frozen)
        const void* key;         // identity (compared only, never dereferenced); NULL = no sticky hold for this wearer
    };
    inline bool Fin3(float x, float y, float z) { return x == x && y == y && z == z && fabsf(x) < 1e30f && fabsf(y) < 1e30f && fabsf(z) < 1e30f; }

    // hide[i]: piece i is one of the fallback chain meshes, not on a character node, and the NEAREST Radiant wearer within
    // maxDist is one whose beads LEAF draws. A wearer LEAF doesn't draw (LOD none, LEAF off, rig failed) keeps Kenshi's
    // chain, even when a LEAF-drawn wearer stands close by but further away. Returns the number hidden.
    inline int DecideHide(const Piece* pc, int n, const Wearer* w, int m, float maxDist, bool* hide)
    {
        int hidden = 0;
        if (!(maxDist > 0.0f) || !(maxDist < 1e30f)) maxDist = 0.0f;
        const float md2 = maxDist * maxDist;
        for (int i = 0; i < n; ++i)
        {
            hide[i] = false;
            if (pc[i].onCharacterNode || !IsFallbackChainMesh(pc[i].mesh) || !Fin3(pc[i].x, pc[i].y, pc[i].z)) continue;
            int best = -1; float bd = 0.0f;
            for (int j = 0; j < m; ++j)
            {
                if (!Fin3(w[j].x, w[j].y, w[j].z)) continue;
                const float dx = pc[i].x - w[j].x, dy = pc[i].y - w[j].y, dz = pc[i].z - w[j].z;
                const float d2 = dx * dx + dy * dy + dz * dz;
                if (!(d2 <= md2)) continue;
                if (best < 0 || d2 < bd) { best = j; bd = d2; }
            }
            if (best >= 0 && w[best].leafDrawn) { hide[i] = true; ++hidden; }
        }
        return hidden;
    }

    // The sticky rule (2026-11-09, user screenshot at 5x, deck test BD1: two bead strands lying on the ground behind the
    // squad). Kenshi's own PhysX chain falls behind a fast-moving wearer; once it was more than maxDist from every wearer the
    // rule above showed it again, lying on the ground. Now a piece hidden for a wearer STAYS hidden while that same wearer
    // (same key) is still LEAF-drawn and within stickyMax, even when no wearer is within maxDist. The nearest rule still
    // decides first: a piece close to a wearer LEAF doesn't draw is shown as before. A dropped item ends its wearer's rig
    // (no key any more), so a Radiant item lying on the ground shows. ownerOut[i] = the key it is now held for (NULL = none);
    // sticky[i] = held only by this rule (it logs when it fires). Returns the number hidden.
    inline int DecideHideSticky(const Piece* pc, int n, const Wearer* w, int m, float maxDist, float stickyMax,
                                bool* hide, const void** ownerOut, bool* sticky)
    {
        int hidden = DecideHide(pc, n, w, m, maxDist, hide);
        if (!(maxDist > 0.0f) || !(maxDist < 1e30f)) maxDist = 0.0f;
        if (!(stickyMax > 0.0f) || !(stickyMax < 1e30f)) stickyMax = 0.0f;
        const float md2 = maxDist * maxDist, sm2 = stickyMax * stickyMax;
        for (int i = 0; i < n; ++i)
        {
            ownerOut[i] = 0; sticky[i] = false;
            if (pc[i].onCharacterNode || !IsFallbackChainMesh(pc[i].mesh) || !Fin3(pc[i].x, pc[i].y, pc[i].z)) continue;
            int best = -1; float bd = 0.0f; bool anyNear = false;
            for (int j = 0; j < m; ++j)
            {
                if (!Fin3(w[j].x, w[j].y, w[j].z)) continue;
                const float dx = pc[i].x - w[j].x, dy = pc[i].y - w[j].y, dz = pc[i].z - w[j].z;
                const float d2 = dx * dx + dy * dy + dz * dz;
                if (d2 <= md2) { anyNear = true; if (best < 0 || d2 < bd) { best = j; bd = d2; } }
            }
            if (hide[i]) { ownerOut[i] = best >= 0 ? w[best].key : 0; continue; }
            if (anyNear || !pc[i].owner) continue;            // the nearest rule kept it (a wearer LEAF doesn't draw is close)
            for (int j = 0; j < m; ++j)
            {
                if (w[j].key != pc[i].owner || !w[j].leafDrawn || !Fin3(w[j].x, w[j].y, w[j].z)) continue;
                const float dx = pc[i].x - w[j].x, dy = pc[i].y - w[j].y, dz = pc[i].z - w[j].z;
                if (!(dx * dx + dy * dy + dz * dz <= sm2)) break;
                hide[i] = true; sticky[i] = true; ownerOut[i] = pc[i].owner; ++hidden;
                break;
            }
        }
        return hidden;
    }
}
}
