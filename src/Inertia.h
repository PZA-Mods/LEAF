// Inertia.h - hide LEAF's snaps: when a solver jumps (reset, teleport guard, model switch), keep drawing where the points
// were and fade that offset out over ~0.2 s. Author: PZA. Part of LEAF (GPLv3 or later).
// Idea: inertialization (David Bollo, "Inertialization: High-Performance Animation Transitions in Gears of War", GDC 2018):
// at a discontinuity store offset = old - new per point and add offset x fall(t) until it reaches zero. Our own code.
// Pure logic, no Kenshi or Ogre code: tests\fuzz\fuzz_chainsim.cpp (I1-I5).
//
// Points are given in the WEARER's frame (model space, relative to the hang point), so a teleport or a turn of the body
// never becomes an offset: only the solver's own jump is faded. Guards: point count capped (MAXP), any non-finite input
// drops the blend (counted), an offset larger than maxOff is not blended (counted: a real change, e.g. another garment),
// and a reset storm (more than 3 blends in 1 s) is drawn raw (counted), so a solver that keeps snapping is never hidden.
#pragma once
#include "ChainSim.h"

namespace leaf
{
namespace blend
{
    static const int MAXP = 64;

    // 1 at tau 0, 0 at tau 1, flat at both ends (no kink when it starts or ends)
    inline float Fall(float tau)
    {
        if (!(tau > 0.0f)) return 1.0f;
        if (tau >= 1.0f) return 0.0f;
        const float a = 1.0f - tau;
        return a * a * a * (1.0f + 3.0f * tau);
    }

    struct Inertia
    {
        V3 last[MAXP], off[MAXP];
        int n; bool haveLast, active; float t;
        long started, skippedBig, skippedBad, skippedStorm, finished;
        float clock, startAt[3]; int startI;
        float biggest;   // largest offset blended (same units as the points), for the log
        Inertia() : n(0), haveLast(false), active(false), t(0.0f), started(0), skippedBig(0), skippedBad(0), skippedStorm(0), finished(0), biggest(0.0f),
                    clock(0.0f), startI(0)
        { startAt[0] = startAt[1] = startAt[2] = -1e9f; for (int i = 0; i < MAXP; ++i) { last[i] = V3(0, 0, 0); off[i] = V3(0, 0, 0); } }

        // the wearer was hidden / destroyed: the next frame has nothing to blend from
        void Forget() { haveLast = false; active = false; }

        // rel: this frame's points (wearer frame), changed in place. snapped: a solver jumped since the last call.
        // dt: seconds since the last call (0 while paused: the offset holds). dur: fade time. maxOff: biggest offset blended.
        // Returns true when a new blend started this call.
        bool Apply(V3* rel, int count, bool snapped, float dt, float dur, float maxOff)
        {
            if (count <= 0 || count > MAXP) { Forget(); return false; }
            for (int i = 0; i < count; ++i) if (!Chain::Finite(rel[i])) { ++skippedBad; Forget(); return false; }
            if (!(dt >= 0.0f) || dt > 1.0f) dt = 0.0f;
            if (!(dur > 0.0f)) dur = 0.0f;
            bool began = false;
            if (snapped && haveLast && count == n && dur > 0.0f)
            {   // chain onto what was DRAWN last frame (an active blend included): no visible jump this frame
                float big = 0.0f;
                for (int i = 0; i < count; ++i) { const V3 d = last[i] - rel[i]; const float l = Len(d); if (l > big) big = l; }
                if (!(big > 1e-6f)) {}   // nothing moved: leave a running fade alone, and it is no storm
                else if (!(big <= maxOff)) { ++skippedBig; active = false; }
                else if (clock - startAt[startI] < 1.0f) { ++skippedStorm; active = false; }   // the 3rd-last blend was < 1 s ago
                else
                {
                    for (int i = 0; i < count; ++i) off[i] = last[i] - rel[i];
                    active = true; t = 0.0f; ++started; began = true;
                    startAt[startI] = clock; startI = (startI + 1) % 3;
                    if (big > biggest) biggest = big;
                }
            }
            if (active)
            {
                const float w = dur > 0.0f ? Fall(t / dur) : 0.0f;
                if (w <= 0.0f) { active = false; ++finished; }
                else for (int i = 0; i < count; ++i) rel[i] += off[i] * w;
                t += dt;
            }
            clock += dt;
            for (int i = 0; i < count; ++i) last[i] = rel[i];
            n = count; haveLast = true;
            return began;
        }
    };
}
}
