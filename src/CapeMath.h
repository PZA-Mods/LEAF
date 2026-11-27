// CapeMath.h - small pure helpers for the test cape (no Ogre, no Kenshi), shared by ChainRig.cpp, Settings.cpp and
// tests/fuzz/fuzz_capemath.cpp. Author: PZA. Licence: GPLv3 or later.
#pragma once
#include <math.h>
#include <stdlib.h>

namespace leaf
{
    namespace capemath
    {
        inline bool Finite(float v) { return v == v && v < 3e38f && v > -3e38f; }

        // A weapon mesh's bounding box (Mesh::getBounds, model units) is believable: finite, min <= max on every axis,
        // within 100 units of the origin, and not a point (sum of sides > 0.5).
        inline bool BoxSane(const float* mn, const float* mx)
        {
            if (!mn || !mx) return false;
            float sum = 0;
            for (int k = 0; k < 3; ++k)
            {
                if (!Finite(mn[k]) || !Finite(mx[k]) || !(mx[k] >= mn[k])) return false;
                if (mx[k] - mn[k] > 100.0f || fabsf(mn[k]) > 100.0f || fabsf(mx[k]) > 100.0f) return false;
                sum += mx[k] - mn[k];
            }
            return sum > 0.5f;
        }

        // The capsule that stands in for a weapon: along the box's longest side (axis index), through its centre, half the
        // longest side long, radius = half the middle side clamped to [0.4, 2.0] model units.
        struct BoxCapsule { int axis; float centre[3]; float half; float radius; };
        inline BoxCapsule CapsuleFromBox(const float* mn, const float* mx)
        {
            BoxCapsule c; float ext[3]; int lo = 0, hi = 0;
            for (int k = 0; k < 3; ++k) { ext[k] = mx[k] - mn[k]; if (ext[k] > ext[hi]) hi = k; if (ext[k] < ext[lo]) lo = k; }
            const int mid = (hi == lo) ? (hi + 1) % 3 : 3 - hi - lo;
            for (int k = 0; k < 3; ++k) c.centre[k] = 0.5f * (mn[k] + mx[k]);
            c.axis = hi;
            c.half = 0.5f * ext[hi];
            float r = 0.5f * ext[mid];
            if (!(r >= 0.4f)) r = 0.4f; if (r > 2.0f) r = 2.0f;
            c.radius = r;
            return c;
        }

        // CapeCompare=1.8,3.5: up to 4 values in [0, 6], separated by anything that isn't part of a number; anything else
        // skipped. Returns the count.
        inline int ParseCompareList(const char* v, float* out, int maxOut)
        {
            int n = 0;
            if (!v || !out) return 0;
            for (const char* p = v; *p && n < maxOut; )
            {
                char* end = NULL; const double f = strtod(p, &end);
                if (end == p) { ++p; continue; }
                if (f >= 0.0 && f <= 6.0) out[n++] = (float)f;
                p = end;
            }
            return n;
        }
    }
}
