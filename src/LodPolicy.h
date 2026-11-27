// LodPolicy.h - who gets LEAF physics this frame, and how often. Author: PZA. Part of LEAF (GPLv3 or later).
// 1.0 item 5 (audit 2026-11-01): bead + cape LOD. User vote 2026-11-02: cloth for the nearest ~6 characters.
// Pure logic, no Kenshi or Ogre code: tested by tests\test_lod.cpp and fuzzed by tests\fuzz\fuzz_lod.cpp.
//
// Tiers, best first: FULL (every frame), HZ30 (every 2nd frame), HZ15 (every 4th), FROZEN (drawn at its last / rest
// pose, not simulated), NONE (LEAF draws nothing; for the Radiant beads this is where Kenshi's own chain shows again).
// Rules, in order (each one counts when it fires, so the plugin can log it):
//   1. no LEAF attachment, or a non-finite / negative distance            -> NONE
//   2. distance tier with a hysteresis band (+-hyst around each boundary, relative to the previous tier)
//   3. off screen -> at most FROZEN (Kenshi poses skeletons only for visible entities, F32: simulating against a
//      stale skeleton is wasted work and drifts)
//   4. a rate downgrade (full -> 30 -> 15 Hz) waits minHold seconds after the last change; freezing / hiding is immediate
//   5. hard caps, never overridden by rule 4: the best-scored maxSimulated (and the frame-budget governor's cap) keep a
//      simulated tier, the rest are FROZEN; then the total particle count is capped (the rest FROZEN). Score = distance,
//      x squadBonus for the player's squad, x incumbentBonus for a character simulated last frame (no rank swapping).
#pragma once
#include <math.h>

namespace leaf
{
namespace lod
{
    enum Tier { TIER_NONE = 0, TIER_FROZEN = 1, TIER_HZ15 = 2, TIER_HZ30 = 3, TIER_FULL = 4 };
    inline bool Simulated(int t) { return t >= TIER_HZ15; }
    inline const char* TierName(int t)
    {
        switch (t) { case TIER_FULL: return "full"; case TIER_HZ30: return "30 Hz"; case TIER_HZ15: return "15 Hz";
                     case TIER_FROZEN: return "frozen"; default: return "none"; }
    }

    struct Params
    {
        int   maxSimulated;    // user vote: ~6
        int   maxParticles;    // hard cap on simulated particles in total (beads 10, a 6x7 cape 42, a garment rig more)
        float fullDist, hz30Dist, hz15Dist, drawDist;   // world units (10 per metre): 25 m, 50 m, 90 m, 150 m
        float hyst;            // 0..0.5: band around each boundary (0.12 = 12 %)
        float minHold;         // s before a downgrade
        float squadBonus;      // score multiplier for the player's squad (< 1 = preferred)
        float incumbentBonus;  // score multiplier for characters simulated last frame (< 1 = sticky)
        float budgetMs;        // LEAF's frame-time budget (ms of LEAF work per frame); <= 0 = no governor
        Params() : maxSimulated(6), maxParticles(600), fullDist(250.0f), hz30Dist(500.0f), hz15Dist(900.0f), drawDist(1500.0f),
                   hyst(0.12f), minHold(0.5f), squadBonus(0.75f), incumbentBonus(0.85f), budgetMs(2.0f) {}
    };

    struct CharIn
    {
        unsigned int id;     // stable per character (pointer bits or hand id), 0 allowed
        float dist;          // to the camera, world units (absolute positions: GameWorld::getCameraPos vs getPosition)
        bool  onScreen;      // Frustum / Ogre's visibility of the body entity this frame
        bool  playerSquad;
        bool  hasLeaf;       // wears something LEAF draws
        int   particles;     // cost if simulated
    };

    struct Counters
    {
        long noLeaf, badDist, offscreen, held, capCount, capParticles, capBudget, overflow, budgetDown, budgetUp;
        Counters() : noLeaf(0), badDist(0), offscreen(0), held(0), capCount(0), capParticles(0), capBudget(0), overflow(0), budgetDown(0), budgetUp(0) {}
    };

    enum { MAX_CHARS = 64 };

    struct Policy
    {
        struct Slot { unsigned int id; int tier; float since; };
        Slot  st[MAX_CHARS]; int n;
        int   budgetCap;              // governor's current cap on simulated characters
        float ms, lastAdjust; bool haveMs;
        Counters c;
        Policy() : n(0), budgetCap(-1), ms(0.0f), lastAdjust(-1e9f), haveMs(false) {}
    };

    inline bool Fin(float v) { return v == v && v < 3e38f && v > -3e38f; }

    // distance tier, with the band around each boundary depending on which side the character was on
    inline int DistTier(float d, int prev, const Params& p)
    {
        float h = Fin(p.hyst) ? p.hyst : 0.0f; if (h < 0.0f) h = 0.0f; if (h > 0.5f) h = 0.5f;
        const float b[4] = { p.fullDist, p.hz30Dist, p.hz15Dist, p.drawDist };   // boundary below tier FULL, HZ30, HZ15, FROZEN
        const int  better[4] = { TIER_FULL, TIER_HZ30, TIER_HZ15, TIER_FROZEN };
        for (int k = 0; k < 4; ++k)
        {
            const float edge = (prev >= better[k]) ? b[k] * (1.0f + h) : b[k] * (1.0f - h);
            if (d <= edge) return better[k];
        }
        return TIER_NONE;
    }

    inline int FindSlot(const Policy& P, unsigned int id)
    {
        for (int i = 0; i < P.n; ++i) if (P.st[i].id == id) return i;
        return -1;
    }

    // Frame-time feedback: feed LEAF's own measured ms per frame. Over budget (smoothed over ~1 s) -> one fewer simulated
    // character every 2 s (never below 1); under half the budget -> one more, up to maxSimulated.
    inline void BudgetFeed(Policy& P, const Params& p, float leafMs, float now, float dt)
    {
        if (P.budgetCap < 0 || P.budgetCap > p.maxSimulated) P.budgetCap = p.maxSimulated;
        if (!Fin(leafMs) || leafMs < 0.0f || !(dt > 0.0f) || !Fin(now)) return;
        // the meter always runs (2026-11-07: with LodBudgetMs=0 the log said 0.00 ms and the stress test went blind)
        if (!P.haveMs) { P.ms = leafMs; P.haveMs = true; }
        else { const float a = 1.0f - expf(-(dt < 1.0f ? dt : 1.0f) / 1.0f); P.ms += (leafMs - P.ms) * a; }
        // no governor: nobody held back, also when it is switched off live (Shift+O) after it had lowered the cap
        if (!(p.budgetMs > 0.0f)) { P.budgetCap = p.maxSimulated; return; }
        if (now - P.lastAdjust < 2.0f && now >= P.lastAdjust) return;
        if (P.ms > p.budgetMs && P.budgetCap > 1) { --P.budgetCap; P.lastAdjust = now; ++P.c.budgetDown; }
        else if (P.ms < 0.5f * p.budgetMs && P.budgetCap < p.maxSimulated) { ++P.budgetCap; P.lastAdjust = now; ++P.c.budgetUp; }
    }

    // out[i] = the tier for in[i]. now: seconds (game or real, monotonic).
    inline void Decide(Policy& P, const Params& p, const CharIn* in, int n, float now, int* out)
    {
        if (n < 0) n = 0;
        if (P.budgetCap < 0 || P.budgetCap > p.maxSimulated) P.budgetCap = p.maxSimulated;
        int cap = p.maxSimulated < P.budgetCap ? p.maxSimulated : P.budgetCap;
        if (cap < 0) cap = 0;
        static const int LIM = MAX_CHARS;
        int prevT[LIM]; float prevSince[LIM]; float score[LIM]; int order[LIM]; int m = 0;
        for (int i = 0; i < n; ++i)
        {
            if (i >= LIM) { out[i] = TIER_NONE; ++P.c.overflow; continue; }
            const int s = FindSlot(P, in[i].id);
            prevT[i] = s >= 0 ? P.st[s].tier : TIER_NONE;
            prevSince[i] = s >= 0 ? P.st[s].since : now;
            const float d = in[i].dist;
            int t;
            if (!in[i].hasLeaf) { t = TIER_NONE; ++P.c.noLeaf; }
            else if (!Fin(d) || d < 0.0f) { t = TIER_NONE; ++P.c.badDist; }
            else
            {
                t = DistTier(d, prevT[i], p);
                if (!in[i].onScreen && t > TIER_FROZEN) { t = TIER_FROZEN; ++P.c.offscreen; }
                // rule 4: a rate downgrade waits (between the simulated tiers only; stopping to FROZEN / NONE is decided by the
                // hysteresis band alone, off screen by rule 3, both immediate: fuzz L5 found a held tier simulating at 145 m)
                if (in[i].onScreen && t < prevT[i] && Simulated(t) && Fin(now) && now - prevSince[i] < p.minHold && now >= prevSince[i])
                { t = prevT[i]; ++P.c.held; }
            }
            out[i] = t;
            if (Simulated(t))
            {
                float sc = d;
                if (in[i].playerSquad) sc *= (Fin(p.squadBonus) && p.squadBonus > 0.0f ? p.squadBonus : 1.0f);
                if (Simulated(prevT[i])) sc *= (Fin(p.incumbentBonus) && p.incumbentBonus > 0.0f ? p.incumbentBonus : 1.0f);
                score[i] = sc; order[m++] = i;
            }
        }
        // rank the simulated candidates by score (insertion sort, m <= 64; ties broken by input order = stable)
        for (int a = 1; a < m; ++a)
        {
            const int v = order[a]; int b = a - 1;
            while (b >= 0 && score[order[b]] > score[v]) { order[b + 1] = order[b]; --b; }
            order[b + 1] = v;
        }
        long parts = 0;
        for (int r = 0; r < m; ++r)
        {
            const int i = order[r];
            if (r >= cap)
            {
                out[i] = TIER_FROZEN;
                if (r >= p.maxSimulated) ++P.c.capCount; else ++P.c.capBudget;
                continue;
            }
            const int pc = in[i].particles > 0 ? in[i].particles : 0;
            if (parts + pc > (long)(p.maxParticles > 0 ? p.maxParticles : 0)) { out[i] = TIER_FROZEN; ++P.c.capParticles; continue; }
            parts += pc;
        }
        // remember (characters not seen this frame are forgotten)
        Policy::Slot ns[MAX_CHARS]; int nn = 0;
        for (int i = 0; i < n && i < LIM; ++i)
        {
            bool dup = false;
            for (int k = 0; k < nn; ++k) if (ns[k].id == in[i].id) { dup = true; break; }
            if (dup) continue;
            ns[nn].id = in[i].id; ns[nn].tier = out[i];
            ns[nn].since = (out[i] != prevT[i]) ? now : prevSince[i];
            ++nn;
        }
        for (int k = 0; k < nn; ++k) P.st[k] = ns[k];
        P.n = nn;
    }

    // Whether a character in tier t steps on this frame; staggered by id so the 30 / 15 Hz characters spread out.
    inline bool ShouldStep(int t, unsigned int frame, unsigned int id)
    {
        switch (t)
        {
        case TIER_FULL: return true;
        case TIER_HZ30: return ((frame + id) & 1u) == 0;
        case TIER_HZ15: return ((frame + id) & 3u) == 0;
        default: return false;
        }
    }
    // dt to hand the solver at a reduced rate: the time since its last step (capped at 0.25 s, the solvers' own cap).
    struct RateAcc
    {
        float acc;
        RateAcc() : acc(0.0f) {}
        float Take(bool step, float dt)
        {
            if (Fin(dt) && dt > 0.0f) acc += dt;
            if (acc > 0.25f) acc = 0.25f;
            if (!step) return 0.0f;
            const float r = acc; acc = 0.0f; return r;
        }
        void Reset() { acc = 0.0f; }
    };
}
}
