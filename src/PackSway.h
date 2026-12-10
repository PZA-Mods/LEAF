// PackSway.h - backpacks swing and bounce on a damped spring as ONE solid piece (LEAF 1.0, user decision 2026-11-14).
// Author: PZA. Part of LEAF (GPLv3 or later). No Kenshi, no Ogre: tests\test_packsway.cpp, tests\fuzz\fuzz_packsway.cpp.
//
// Why not cloth: a Kenshi backpack puts ~90% of its vertices on one bone (ChainRig "rigid accessory"); bending it like a
// cape would melt the box. Instead the plugin copies the pack (garment copy, method 1) and every frame replaces that ONE
// bone's skin matrix M (bind -> model) by M * S, where S tilts the pack about a pivot at its top (the straps) and lets it
// bob a little along its hang line. The straps' other bones are untouched, so the straps stay on the shoulders.
//
// The spring, in the pack's BIND space (so "out of the back" and "down the straps" are fixed directions):
//   a mass at the pack's centre C hangs from the pivot P; its offset x from rest obeys
//       x'' = -gain * a_pivot - (2 pi hz)^2 x - 2 damp (2 pi hz) x'
//   a_pivot = the pivot's acceleration (walking, stopping, turning, bumps), already in bind space. Gravity is in the rest
//   pose (the artist hung the pack), so it is not added again.
//   x across the hang line -> a tilt about P (capped at maxDeg; toward the body only intoDeg, the pack can't sink into the
//   back); x along the hang line -> a bob (capped at maxBob model units).
// Every cap counts when it fires (Counters); NaN / huge input resets the spring (counted) and S is the identity.
#pragma once
#include <math.h>

namespace leaf { namespace pack {

struct Rig
{
    float P[3];     // pivot: the top of the pack (mean of its highest vertices), bind space, model units
    float C[3];     // centre of the pack's main-bone vertices, bind space
    float out[3];   // horizontal unit direction from the body's axis to the pack (behind = out of the back)
    int   bone;     // the main bone (skeleton handle)
    bool  ok;
    Rig() : bone(-1), ok(false) { for (int i = 0; i < 3; ++i) { P[i] = C[i] = out[i] = 0.0f; } }
};

struct Params
{
    float hz;       // spring frequency (Hz); low = lazy heavy pack, high = tight small pack
    float damp;     // damping ratio (0 = rings forever, 1 = no overshoot)
    float gain;     // x the pivot's acceleration (0 = off, 1 = physical)
    float maxDeg;   // largest tilt (degrees)
    float intoDeg;  // largest tilt toward the body (degrees)
    float maxBob;   // largest bob up / down (model units)
    Params() : hz(2.2f), damp(0.35f), gain(1.0f), maxDeg(12.0f), intoDeg(2.0f), maxBob(0.25f) {}
};

struct Counters
{
    long steps, resets, tiltCaps, intoCaps, bobCaps;
    float angleMax, angleSum; long angleN;
    Counters() : steps(0), resets(0), tiltCaps(0), intoCaps(0), bobCaps(0), angleMax(0.0f), angleSum(0.0f), angleN(0) {}
};

struct State
{
    float x[3], v[3];
    float angle;    // last tilt (degrees), for the log
    Counters n;
    State() : angle(0.0f) { Reset(); }
    void Reset() { for (int i = 0; i < 3; ++i) { x[i] = 0.0f; v[i] = 0.0f; } }
};

namespace detail {
inline bool Fin(float f) { return f == f && f < 1e30f && f > -1e30f; }
inline float Dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline float Len(const float* a) { return sqrtf(Dot(a, a)); }
// NaN / Inf -> lo (a broken setting turns the motion OFF, never the cap; fuzz_packsway 2026-11-14 found a NaN maxDeg)
inline float Clampf(float v, float lo, float hi) { return !(v >= lo) ? lo : (v > hi ? hi : v); }
}

// One frame. a: the pivot's acceleration in bind space (model units / s^2); dt seconds (0 = paused: nothing moves).
inline void Step(State& s, const Rig& r, const Params& p, const float a[3], float dt)
{
    using namespace detail;
    if (!r.ok || !(dt > 0.0f)) return;
    if (dt > 0.1f) dt = 0.1f;   // a hitch must not fling the pack: at most 0.1 s per frame
    bool bad = false;
    for (int i = 0; i < 3; ++i) if (!Fin(a[i]) || fabsf(a[i]) > 1e5f) bad = true;
    if (bad || !(p.hz > 0.0f) || !Fin(p.hz) || !Fin(p.damp) || !Fin(p.gain)) { s.Reset(); ++s.n.resets; return; }
    const float hz = p.hz > 20.0f ? 20.0f : p.hz;
    const float w = 6.2831853f * hz, k = w * w, c = 2.0f * (p.damp < 0.0f ? 0.0f : (p.damp > 4.0f ? 4.0f : p.damp)) * w;
    const float gain = p.gain < 0.0f ? 0.0f : (p.gain > 5.0f ? 5.0f : p.gain);
    // semi-implicit Euler in substeps of at most 1/240 s (stable to 20 Hz)
    int sub = (int)ceilf(dt * 240.0f); if (sub < 1) sub = 1; if (sub > 32) sub = 32;
    const float h = dt / sub;
    for (int q = 0; q < sub; ++q)
        for (int i = 0; i < 3; ++i)
        {
            s.v[i] += (-gain * a[i] - k * s.x[i] - c * s.v[i]) * h;
            s.x[i] += s.v[i] * h;
        }
    for (int i = 0; i < 3; ++i) if (!Fin(s.x[i]) || !Fin(s.v[i]) || fabsf(s.x[i]) > 1e3f) bad = true;
    if (bad) { s.Reset(); ++s.n.resets; return; }
    ++s.n.steps;
}

// The matrix S (3 rows x 4, row-major, translation in column 3) that moves the pack's bind-space vertices to their
// swung place; the plugin draws M * S. Applies the caps (and counts them); the spring keeps its own state.
inline void Matrix(State& s, const Rig& r, const Params& p, float S[12])
{
    using namespace detail;
    for (int i = 0; i < 12; ++i) S[i] = 0.0f;
    S[0] = S[5] = S[10] = 1.0f;
    s.angle = 0.0f;
    if (!r.ok) return;
    float r0[3] = { r.C[0] - r.P[0], r.C[1] - r.P[1], r.C[2] - r.P[2] };
    const float L = Len(r0);
    if (!(L > 1e-3f)) return;
    const float d0[3] = { r0[0] / L, r0[1] / L, r0[2] / L };   // down the hang line
    // split the offset: straight up / down (bob; along the slanted hang line it carried the pack into the back when the
    // wearer stopped, test_packsway 2026-11-14) and the rest, across the hang line (tilt)
    const float along = s.x[1];
    float xp[3] = { s.x[0], 0.0f, s.x[2] };
    { const float a2 = Dot(xp, d0); for (int i = 0; i < 3; ++i) xp[i] -= a2 * d0[i]; }
    // toward the body: the across part along -out may only reach tan(intoDeg) * L
    {
        float o[3] = { r.out[0], r.out[1], r.out[2] };
        const float od = Dot(o, d0); for (int i = 0; i < 3; ++i) o[i] -= od * d0[i];   // out, across the hang line
        const float ol = Len(o);
        if (ol > 1e-4f)
        {
            for (int i = 0; i < 3; ++i) o[i] /= ol;
            const float toward = -Dot(xp, o);   // > 0 = the pack's bottom swings into the back
            const float lim = tanf(Clampf(p.intoDeg, 0.0f, 45.0f) * 0.01745329f) * L;
            if (toward > lim) { for (int i = 0; i < 3; ++i) xp[i] += (toward - lim) * o[i]; ++s.n.intoCaps; }
        }
    }
    float xl = Len(xp);
    float ang = atanf(xl / L);
    const float maxA = Clampf(p.maxDeg, 0.0f, 45.0f) * 0.01745329f;
    if (ang > maxA) { ang = maxA; ++s.n.tiltCaps; }
    float bob = along;
    const float mb = Clampf(p.maxBob, 0.0f, 5.0f);
    if (bob > mb) { bob = mb; ++s.n.bobCaps; } else if (bob < -mb) { bob = -mb; ++s.n.bobCaps; }
    // rotation: axis = d0 x xp (turns the hang line toward the offset), angle ang (Rodrigues)
    float R[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
    if (xl > 1e-6f && ang > 1e-6f)
    {
        float ax[3] = { d0[1] * xp[2] - d0[2] * xp[1], d0[2] * xp[0] - d0[0] * xp[2], d0[0] * xp[1] - d0[1] * xp[0] };
        const float al = Len(ax);
        if (al > 1e-9f)
        {
            for (int i = 0; i < 3; ++i) ax[i] /= al;
            const float cs = cosf(ang), sn = sinf(ang), t = 1.0f - cs;
            const float x = ax[0], y = ax[1], z = ax[2];
            R[0] = t * x * x + cs;     R[1] = t * x * y - sn * z; R[2] = t * x * z + sn * y;
            R[3] = t * x * y + sn * z; R[4] = t * y * y + cs;     R[5] = t * y * z - sn * x;
            R[6] = t * x * z - sn * y; R[7] = t * y * z + sn * x; R[8] = t * z * z + cs;
        }
    }
    // S = T(P + bob up) * R * T(-P)
    for (int i = 0; i < 3; ++i)
    {
        for (int j = 0; j < 3; ++j) S[i * 4 + j] = R[i * 3 + j];
        S[i * 4 + 3] = r.P[i] + (i == 1 ? bob : 0.0f) - (R[i * 3 + 0] * r.P[0] + R[i * 3 + 1] * r.P[1] + R[i * 3 + 2] * r.P[2]);
    }
    s.angle = ang * 57.29578f;
    if (s.angle > s.n.angleMax) s.n.angleMax = s.angle;
    s.n.angleSum += s.angle; ++s.n.angleN;
}

// The pivot's world motion -> the spring, one frame (moved out of ChainRig's PackSwayImpl 2026-11-15 so the LEAF Sandbox's game
// mode runs the same code). M: the main bone's skin matrix (bind -> model), row-major, >= 12 floats, translation in column 3.
// node: the copy's host node, model -> world: position, orientation (w, x, y, z), uniform scale. clock: game seconds.
// Finite differences over the game clock, the acceleration smoothed over ~50 ms; a jump of > 30 units (x scale) between
// frames is a teleport / load / origin shift: the spring and the history reset (counted). dt <= 0 (paused): no step.
struct WorldTrack
{
    float pw[3], vw[3], aw[3]; double clock; int have; long teleports;   // clock: double (2026-12-10, see StepWorld)
    WorldTrack() : clock(0.0f), have(0), teleports(0) { for (int i = 0; i < 3; ++i) pw[i] = vw[i] = aw[i] = 0.0f; }
};
namespace detail {
inline void QRot(const float q[4], const float v[3], float o[3])
{   // o = q v q^-1 (q = w, x, y, z; unit), written exactly as Ogre::Quaternion::operator*(Vector3) so the float rounding matches
    // the plugin's former Ogre code (test_packsway StepWorld parity): v + 2 (w (u x v) + u x (u x v))
    const float u[3] = { q[1], q[2], q[3] };
    const float uv[3] = { u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0] };
    const float uuv[3] = { u[1] * uv[2] - u[2] * uv[1], u[2] * uv[0] - u[0] * uv[2], u[0] * uv[1] - u[1] * uv[0] };
    for (int i = 0; i < 3; ++i) o[i] = v[i] + 2.0f * (q[0] * uv[i] + uuv[i]);
}
}
inline void StepWorld(State& s, WorldTrack& w, const Rig& r, const Params& p, const float* M, const float nodeP[3], const float nodeQ[4], float nodeScale, double clock)
{
    using namespace detail;
    const float sc = nodeScale > 1e-4f ? nodeScale : 1.0f;
    const float pm[3] = { M[0] * r.P[0] + M[1] * r.P[1] + M[2] * r.P[2] + M[3], M[4] * r.P[0] + M[5] * r.P[1] + M[6] * r.P[2] + M[7], M[8] * r.P[0] + M[9] * r.P[1] + M[10] * r.P[2] + M[11] };
    float pr[3]; { const float ps[3] = { pm[0] * sc, pm[1] * sc, pm[2] * sc }; QRot(nodeQ, ps, pr); }
    const float pw[3] = { nodeP[0] + pr[0], nodeP[1] + pr[1], nodeP[2] + pr[2] };
    const float dt = (float)(clock - w.clock);
    if (!(dt > 0.0f)) return;
    w.clock = clock;
    // a teleport = more than 30 units plus 25 m/s of game time between two frames (PARA 2026-12-10, packs "stopped being updated"
    // with speed-ups: at 5x on a slow frame a running wearer moves 30+ units in ONE frame, every frame looked like a teleport, and the
    // spring was reset before it could ever step)
    { const float d[3] = { pw[0] - w.pw[0], pw[1] - w.pw[1], pw[2] - w.pw[2] }; if (w.have > 0 && Len(d) > (30.0f + 250.0f * (dt < 1.0f ? dt : 1.0f)) * sc) { ++w.teleports; w.have = 0; s.Reset(); } }
    float aw[3] = { 0, 0, 0 };
    if (w.have >= 1)
    {
        const float v[3] = { (pw[0] - w.pw[0]) / dt, (pw[1] - w.pw[1]) / dt, (pw[2] - w.pw[2]) / dt };
        if (w.have >= 2) for (int i = 0; i < 3; ++i) aw[i] = (v[i] - w.vw[i]) / dt;
        for (int i = 0; i < 3; ++i) w.vw[i] = v[i];
    }
    const float k = dt / 0.05f, kk = k > 1.0f ? 1.0f : k;
    for (int i = 0; i < 3; ++i) { w.aw[i] += (aw[i] - w.aw[i]) * kk; w.pw[i] = pw[i]; }
    if (w.have < 2) ++w.have;
    // world -> model (node) -> bind (M's rotation; its columns may carry a scale)
    float am[3]; { const float qi[4] = { nodeQ[0], -nodeQ[1], -nodeQ[2], -nodeQ[3] }; QRot(qi, w.aw, am); for (int i = 0; i < 3; ++i) am[i] /= sc; }
    float ab[3];
    for (int j = 0; j < 3; ++j)
    {
        const float cx = M[j], cy = M[4 + j], cz = M[8 + j], l2 = cx * cx + cy * cy + cz * cz;
        ab[j] = l2 > 1e-8f ? (cx * am[0] + cy * am[1] + cz * am[2]) / l2 : 0.0f;
    }
    if (w.have >= 2) Step(s, r, p, ab, dt);
}

// Builds the rig from the pack's bind-space vertices that follow the main bone (pos: xyz triples; count vertices).
// spineXZ: the body's vertical axis (x, z) in bind space, to tell which way is "out of the back".
inline bool BuildRig(const float* pos, int count, int bone, const float spineXZ[2], Rig& r)
{
    using namespace detail;
    r = Rig();
    if (!pos || count < 8 || bone < 0) return false;
    float lo = 1e30f, hi = -1e30f, c[3] = { 0, 0, 0 };
    int n = 0;
    for (int v = 0; v < count; ++v)
    {
        const float* q = pos + v * 3;
        if (!Fin(q[0]) || !Fin(q[1]) || !Fin(q[2])) continue;
        if (q[1] < lo) lo = q[1]; if (q[1] > hi) hi = q[1];
        c[0] += q[0]; c[1] += q[1]; c[2] += q[2]; ++n;
    }
    if (n < 8 || !(hi - lo > 0.2f)) return false;
    for (int i = 0; i < 3; ++i) r.C[i] = c[i] / n;
    // pivot: the mean of the top 15% (by height) - where the straps hold the pack
    const float cut = hi - 0.15f * (hi - lo);
    float p[3] = { 0, 0, 0 }; int m = 0;
    for (int v = 0; v < count; ++v)
    {
        const float* q = pos + v * 3;
        if (!Fin(q[0]) || !Fin(q[1]) || !Fin(q[2]) || q[1] < cut) continue;
        p[0] += q[0]; p[1] += q[1]; p[2] += q[2]; ++m;
    }
    if (m < 1) return false;
    for (int i = 0; i < 3; ++i) r.P[i] = p[i] / m;
    float o[3] = { r.C[0] - spineXZ[0], 0.0f, r.C[2] - spineXZ[1] };
    const float ol = Len(o);
    if (!(ol > 1e-3f)) return false;
    for (int i = 0; i < 3; ++i) r.out[i] = o[i] / ol;
    if (!(Len(r.C) < 1e4f) || !(r.P[1] > r.C[1])) return false;   // the pivot must sit above the centre
    r.bone = bone; r.ok = true;
    return true;
}

} }
