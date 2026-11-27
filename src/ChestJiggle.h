// ChestJiggle.h - a damped spring on the female skeleton's "L Boob" / "R Boob" bones (scouting prototype, 2026-11-15).
// Author: PZA. Part of LEAF (GPLv3 or later). No Kenshi, no Ogre: sandbox key ChestJiggle=1.
//
// Facts this rests on (survey 2026-11-15, kenshi-engine-findings F152):
//   - female_skeleton.skeleton has bones 28 "L Boob" and 29 "R Boob", both children of "Bip01 Spine2";
//   - human_female.mesh weights 1,477 of its 16,614 vertices to them (1,034 over 50%), and 31 of 93 vanilla female
//     armour meshes do too, so moving the bones moves the skin AND those armours with no new mesh;
//   - all 166 female animations carry tracks for both bones and NONE of them moves (0.0 deg, 0 translation): the bones
//     are free for LEAF to drive.
//
// The model: each bone's rest point B hangs off Spine2. A mass at B lags behind B's motion:
//     x'' = -gain * a_B - (2 pi hz)^2 x - 2 damp (2 pi hz) x'      (x, a_B in Spine2's local frame, model units)
// x is the bone's offset from its animated place. It is capped per axis (up/down maxUp, sideways and in/out maxSide;
// into the ribcage maxIn) and every cap counts. NaN or a huge input resets the spring (counted).
#pragma once
#include <math.h>

namespace leaf { namespace chest {

struct Params
{
    float hz;       // spring frequency; soft tissue about 2.5-4 Hz
    float damp;     // damping ratio
    float gain;     // x the bone's acceleration (0 = off)
    float maxUp;    // largest up / down offset (model units; 10 units = 1 m)
    float maxSide;  // largest sideways / outward offset
    float maxIn;    // largest offset into the ribcage
    // per-axis share of the push (user clip 21.43, 2026-11-15: "still looks funky": at a run the chest slid sideways as one
    // block and slammed into its into-the-ribcage cap 800-1,000 times / 5 s). Real motion is mostly up / down.
    float sideGain; // sideways (0..2)
    float inGain;   // front / back (0..2)
    // defaults = the "soft" preset (2026-11-16: damped >= 0.28 so it never resonates with a running body's bob into its limits)
    Params() : hz(3.4f), damp(0.32f), gain(1.0f), maxUp(0.50f), maxSide(0.25f), maxIn(0.15f), sideGain(0.15f), inGain(0.20f) {}   // sandbox tests\chest_axis.ini (loose, run 10 m/s): side RMS 2.8 -> 1.3 cm, up 2.2 -> 2.1
};

struct Counters
{
    long steps, resets, upCaps, sideCaps, inCaps;
    float offMax, offSum; long offN;
    Counters() : steps(0), resets(0), upCaps(0), sideCaps(0), inCaps(0), offMax(0), offSum(0), offN(0) {}
};

struct Side
{
    float x[3], v[3];
    float prevP[3], prevV[3]; int seen;   // B's last world position / velocity (for its acceleration)
    // fixed slices (2026-11-15, user: "a bit off in Slow Motion frames"): the motion is measured over at least SLICE seconds of
    // game time, not per frame (tiny slow-motion frames made the measured acceleration noisy); frames in between extrapolate
    float acc; float lastOff[3], prevOff[3];
    Side() { Reset(); }
    void Reset() { for (int i = 0; i < 3; ++i) { x[i] = v[i] = prevP[i] = prevV[i] = lastOff[i] = prevOff[i] = 0; } seen = 0; acc = 0; }
};
static const float SLICE = 1.0f / 120.0f;

namespace detail {
inline bool Fin(float f) { return f == f && f < 1e30f && f > -1e30f; }
inline float Cl(float v, float lo, float hi) { return !(v >= lo) ? lo : (v > hi ? hi : v); }
// soft cap: m * tanh(x / m): eases into the limit instead of stopping dead, never reaches it (2026-11-15)
inline float Soft(float x, float m) { if (!(m > 1e-6f)) return 0.0f; const float t = x / m; return m * (t > 9.0f ? 1.0f : (t < -9.0f ? -1.0f : tanhf(t))); }
}

// One frame for one side. pW: B's world position now; Rinv: world -> Spine2 local (row-major 3x3, the transpose of
// Spine2's world rotation); upL: Spine2-local axis that points up the body; inL: Spine2-local axis into the ribcage.
// Writes the capped offset (Spine2 local) into off[3].
inline void Step(Side& s, Counters& n, const Params& p, const float pW[3], const float Rinv[9],
                 const float upL[3], const float inL[3], float dt, float off[3])
{
    using namespace detail;
    off[0] = off[1] = off[2] = 0;
    if (!(dt > 0)) return;
    if (dt > 0.1f) dt = 0.1f;
    // a NaN / huge position is never stored (fuzz_chest 2026-11-15: on the first frame it slipped into prevP)
    for (int i = 0; i < 3; ++i) if (!Fin(pW[i]) || fabsf(pW[i]) > 1e9f) { s.Reset(); ++n.resets; return; }
    s.acc += dt;
    if (s.acc < SLICE && s.seen)
    {   // between slices: blend the last two slices' offsets (at most one slice behind; a blend of two capped offsets stays
        // inside the caps, which an extrapolation would not)
        const float f = s.acc / SLICE;
        for (int i = 0; i < 3; ++i) { off[i] = s.prevOff[i] + (s.lastOff[i] - s.prevOff[i]) * f; if (!Fin(off[i])) off[i] = s.lastOff[i]; }
        return;
    }
    dt = s.acc > 0.1f ? 0.1f : s.acc; s.acc = 0;
    float vW[3], aW[3];
    for (int i = 0; i < 3; ++i) { vW[i] = s.seen ? (pW[i] - s.prevP[i]) / dt : 0; aW[i] = s.seen > 1 ? (vW[i] - s.prevV[i]) / dt : 0; }
    for (int i = 0; i < 3; ++i) { s.prevP[i] = pW[i]; s.prevV[i] = vW[i]; }
    if (s.seen < 2) ++s.seen;
    float a[3];
    for (int r = 0; r < 3; ++r) a[r] = Rinv[r * 3] * aW[0] + Rinv[r * 3 + 1] * aW[1] + Rinv[r * 3 + 2] * aW[2];
    bool bad = !(p.hz > 0) || !Fin(p.hz) || !Fin(p.damp) || !Fin(p.gain);
    for (int i = 0; i < 3; ++i) if (!Fin(a[i]) || fabsf(a[i]) > 1e5f) bad = true;
    {   // the axes must be finite and about unit length (fuzz_chest 2026-11-15: NaN axes gave a NaN offset)
        const float lu = upL[0] * upL[0] + upL[1] * upL[1] + upL[2] * upL[2], li = inL[0] * inL[0] + inL[1] * inL[1] + inL[2] * inL[2];
        if (!(lu > 0.25f && lu < 4.0f) || !(li > 0.25f && li < 4.0f)) bad = true;
    }
    if (bad) { s.Reset(); ++n.resets; return; }
    {   // per-axis share of the push: up full, sideways and front / back less (NaN gains = 1)
        const float gs = Fin(p.sideGain) ? Cl(p.sideGain, 0.0f, 2.0f) : 1.0f, gi = Fin(p.inGain) ? Cl(p.inGain, 0.0f, 2.0f) : 1.0f;
        const float il = sqrtf(inL[0] * inL[0] + inL[1] * inL[1] + inL[2] * inL[2]), ul = sqrtf(upL[0] * upL[0] + upL[1] * upL[1] + upL[2] * upL[2]);
        const float au = (a[0] * upL[0] + a[1] * upL[1] + a[2] * upL[2]) / (ul * ul), ai = (a[0] * inL[0] + a[1] * inL[1] + a[2] * inL[2]) / (il * il);
        float sd[3]; for (int i = 0; i < 3; ++i) sd[i] = a[i] - au * upL[i] - ai * inL[i];
        for (int i = 0; i < 3; ++i) a[i] = au * upL[i] + gi * ai * inL[i] + gs * sd[i];
    }
    const float w = 6.2831853f * Cl(p.hz, 0.1f, 20.0f), k = w * w, c = 2.0f * Cl(p.damp, 0.0f, 4.0f) * w, g = Cl(p.gain, 0.0f, 5.0f);
    int sub = (int)ceilf(dt * 240.0f); if (sub < 1) sub = 1; if (sub > 32) sub = 32;
    const float h = dt / sub;
    for (int q = 0; q < sub; ++q)
        for (int i = 0; i < 3; ++i) { s.v[i] += (-g * a[i] - k * s.x[i] - c * s.v[i]) * h; s.x[i] += s.v[i] * h; }
    for (int i = 0; i < 3; ++i) if (!Fin(s.x[i]) || !Fin(s.v[i]) || fabsf(s.x[i]) > 1e3f) bad = true;
    if (bad) { s.Reset(); ++n.resets; return; }
    ++n.steps;
    // caps: split x into up, in, and the rest (sideways)
    const float u = s.x[0] * upL[0] + s.x[1] * upL[1] + s.x[2] * upL[2];
    const float iv = s.x[0] * inL[0] + s.x[1] * inL[1] + s.x[2] * inL[2];
    float side[3]; for (int i = 0; i < 3; ++i) side[i] = s.x[i] - u * upL[i] - iv * inL[i];
    const float mu = Cl(p.maxUp, 0, 2), ms = Cl(p.maxSide, 0, 2), mi = Cl(p.maxIn, 0, 2);
    // soft caps (tanh): the counters still count where a hard cap would have clipped
    if (u > mu || u < -mu) ++n.upCaps;
    if (iv > mi) ++n.inCaps; else if (iv < -ms) ++n.sideCaps;
    const float uc = Soft(u, mu);
    const float ic = iv >= 0 ? Soft(iv, mi) : Soft(iv, ms);
    const float sl = sqrtf(side[0] * side[0] + side[1] * side[1] + side[2] * side[2]);
    if (sl > ms) ++n.sideCaps;
    const float sc = sl > 1e-9f ? Soft(sl, ms) / sl : 0.0f;
    for (int i = 0; i < 3; ++i) off[i] = uc * upL[i] + ic * inL[i] + side[i] * sc;
    for (int i = 0; i < 3; ++i) { s.prevOff[i] = s.lastOff[i]; s.lastOff[i] = off[i]; }
    const float ol = sqrtf(off[0] * off[0] + off[1] * off[1] + off[2] * off[2]);
    if (ol > n.offMax) n.offMax = ol; n.offSum += ol; ++n.offN;
}

}} // namespace leaf::chest
