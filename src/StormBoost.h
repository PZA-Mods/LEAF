// StormBoost.h - extra wind during Kenshi's sand and dust storms (author PZA, GPLv3 or later).
//
// Why (user, 2026-11-08, in a Border Zone sand stream): Kenshi draws a storm, but its wind number for 'Sand stream' at
// strength 0.97 is 5.4 m/s (12 mph, a gentle breeze), so LEAF's honest response (cape hems 4-21 deg, beads 15-28 deg)
// reads as "not a lot of reaction". StormBoost=1 multiplies the wind while the weather is a storm, scaled by the
// weather's own strength (0..1), and fades in and out so a weather change never snaps the cloth. Calm weather is untouched.
// Not the Wind preset: High (x1.6) makes EVERY weather windier; this only acts in storms. Pure maths: tests/test_wind.cpp.
#pragma once
#include <math.h>

namespace leaf
{
namespace storm
{
    inline char Low(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; }
    inline bool Has(const char* s, const char* w)
    {
        if (!s || !w || !*w) return false;
        for (const char* p = s; *p; ++p)
        {
            const char* a = p; const char* b = w;
            while (*a && *b && Low(*a) == *b) { ++a; ++b; }
            if (!*b) return true;
        }
        return false;
    }
    // Kenshi's weather names seen in logs: 'Sand stream', 'Sand stream ambient', 'Desert-dust-swirls'; Kenshi also has
    // dust storms. "ambient" variants are the lighter layer: half the boost. Rain, gas and acid are not wind storms.
    inline bool IsStorm(const char* name, bool* ambient)
    {
        if (ambient) *ambient = Has(name, "ambient");
        // 2026-11-13 (user in the Great Desert: "it seems to barely react to wind, my poncho"; log: 'great desert streamers
        // SMALL' at strength 1.00, 7 m/s, was judged "not a storm" and the boost switched OFF): the desert's sand streamers count
        return Has(name, "sand") || Has(name, "dust") || Has(name, "storm") || Has(name, "gale") || Has(name, "streamer");
    }
    // the factor to aim at: 1 = no change. maxFactor is StormBoostPct / 100, clamped 1..5.
    inline float Target(bool on, const char* name, float strength, float maxFactor)
    {
        bool amb = false;
        if (!on || !IsStorm(name, &amb)) return 1.0f;
        float s = strength;
        if (!(s >= 0.0f)) s = 0.0f;          // also NaN
        if (s > 1.0f) s = 1.0f;
        float k = maxFactor;
        if (!(k >= 1.0f)) k = 1.0f;
        if (k > 5.0f) k = 5.0f;
        return 1.0f + (k - 1.0f) * s * (amb ? 0.5f : 1.0f);
    }
    // move cur toward target with time constant tau (seconds): a weather change fades in over a few seconds
    inline float Approach(float cur, float target, float dt, float tau)
    {
        if (!(cur >= 1.0f && cur <= 5.0f)) cur = 1.0f;   // junk or NaN: start from no boost
        if (!(target >= 1.0f && target <= 5.0f)) target = 1.0f;
        if (!(dt > 0.0f) || dt > 10.0f) return cur;
        if (!(tau > 0.01f)) return target;
        const float a = 1.0f - expf(-dt / tau);
        return cur + (target - cur) * a;
    }
}
}
