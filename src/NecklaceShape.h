// NecklaceShape.h - the Okranite Prayer Beads necklace's home shape (2026-11-04). Author: PZA. Part of LEAF (GPLv3 or later).
// No Kenshi or Ogre code: shared by ChainRig (in game) and the LEAF Sandbox (Necklace=1).
//
// Why: a free two-pin chain hung only where the body colliders let it; in game (user clips 2026-11-04 20.46) it became a
// short high U, sank into the chest and hid its medallion, and flung about on stairs. Now every bead is pulled toward its
// spot on Kenshi's own V (ChainSim::SetTargets) and may not go behind it toward the chest; physics adds the swing.
//
// The shape: okranite_beads_m.mesh's front V (its bead centreline, both sides averaged, pin to pin through the bottom),
// resampled to 24 equal steps, in a CHEST FRAME built from four body bones so it follows the chest's lean and twist:
//   up    U = Spine2 -> Neck,  side S = R UpperArm -> L UpperArm (made square to U),  front F = S x U (+Z in the bind pose).
// Coordinates are (side, up, front) from the Neck bone, in bind-pose model units, for a spine (Spine2 -> Neck) of SPINE_LEN;
// a wearer's own spine length scales them (races, bodies). Bind pose: Spine2 (-0.045, 13.072, -0.823), Neck (-0.045,
// 16.121, -0.370), L UpperArm (1.790, 15.212, -0.554), R UpperArm (-1.880, 15.198, -0.552); V length 3.631.
#pragma once
#include "ChainSim.h"

namespace leaf
{
namespace necklace
{
    enum { N = 24 };                         // particles: 0 and N-1 are the pins at the sides of the neck
    static const float SPACING  = 0.1579f;   // link length for SPINE_LEN (= the V's length / (N - 1))
    static const float SPINE_LEN = 3.0825f;  // bind-pose Spine2 -> Neck
    // the medallion hangs from the V's bottom, between particles N/2-1 and N/2 (both at the bottom in the home shape)
    static const float HOME[N][3] = {
        { -0.8250f,  0.2229f, 0.4522f }, { -0.7585f,  0.1686f, 0.5847f }, { -0.6866f,  0.0997f, 0.7056f },
        { -0.6095f,  0.0159f, 0.8149f }, { -0.5258f, -0.0912f, 0.8939f }, { -0.4482f, -0.2130f, 0.9568f },
        { -0.3769f, -0.3305f, 1.0330f }, { -0.3120f, -0.4363f, 1.1298f }, { -0.2510f, -0.5404f, 1.2312f },
        { -0.1911f, -0.6563f, 1.3197f }, { -0.1328f, -0.7812f, 1.3967f }, { -0.0669f, -0.9038f, 1.4646f },
        {  0.0669f, -0.9038f, 1.4646f }, {  0.1328f, -0.7812f, 1.3967f }, {  0.1911f, -0.6563f, 1.3197f },
        {  0.2510f, -0.5404f, 1.2312f }, {  0.3120f, -0.4363f, 1.1298f }, {  0.3769f, -0.3305f, 1.0330f },
        {  0.4482f, -0.2130f, 0.9568f }, {  0.5258f, -0.0912f, 0.8939f }, {  0.6095f,  0.0159f, 0.8149f },
        {  0.6866f,  0.0997f, 0.7056f }, {  0.7585f,  0.1686f, 0.5847f }, {  0.8250f,  0.2229f, 0.4522f } };

    // The SAME spots in the bind pose (model space) with the bone weights of okranite_beads_m.mesh around each one
    // (2026-11-05, user clip 08.51: the V hung in mid-air in front of Doctor Chung's chest; a frame built only from
    // Spine2 -> Neck tips the whole V forward with the head, while Kenshi's own necklace follows the chest). LEAF places
    // spot i at sum_k W[i][k] x skin(SKIN_BONES[k], BIND[i]) - Ogre's own skinning - so the rest shape bends with the
    // chest and shoulders exactly like Kenshi's necklace. Generated offline from the mesh and the male skeleton (nearest
    // mesh vertex to every spot: 0.038 units or less).
    static const char* const SKIN_BONES[4] = { "Bip01 Spine2", "Bip01 L Clavicle", "Bip01 Neck", "Bip01 R Clavicle" };
    static const float BIND[N][3] = {
        { -0.8693f, 16.2752f, 0.1106f },
        { -0.8027f, 16.2021f, 0.2336f },
        { -0.7306f, 16.1162f, 0.3431f },
        { -0.6534f, 16.0172f, 0.4388f },
        { -0.5696f, 15.8997f, 0.5012f },
        { -0.4920f, 15.7700f, 0.5455f },
        { -0.4206f, 15.6426f, 0.6035f },
        { -0.3556f, 15.5237f, 0.6837f },
        { -0.2945f, 15.4058f, 0.7687f },
        { -0.2345f, 15.2782f, 0.8392f },
        { -0.1761f, 15.1433f, 0.8970f },
        { -0.1101f, 15.0121f, 0.9461f },
        { 0.0237f, 15.0121f, 0.9460f },
        { 0.0896f, 15.1434f, 0.8967f },
        { 0.1478f, 15.2782f, 0.8388f },
        { 0.2076f, 15.4059f, 0.7682f },
        { 0.2685f, 15.5238f, 0.6831f },
        { 0.3333f, 15.6427f, 0.6028f },
        { 0.4046f, 15.7701f, 0.5446f },
        { 0.4821f, 15.8999f, 0.5002f },
        { 0.5658f, 16.0174f, 0.4377f },
        { 0.6428f, 16.1164f, 0.3418f },
        { 0.7146f, 16.2023f, 0.2322f },
        { 0.7810f, 16.2755f, 0.1090f } };
    static const float W[N][4] = {   // Spine2, L Clavicle, Neck, R Clavicle
        { 0.100f, 0.000f, 0.471f, 0.428f },
        { 0.154f, 0.000f, 0.442f, 0.404f },
        { 0.257f, 0.000f, 0.291f, 0.452f },
        { 0.284f, 0.000f, 0.274f, 0.441f },
        { 0.289f, 0.000f, 0.288f, 0.422f },
        { 0.465f, 0.000f, 0.051f, 0.484f },
        { 0.480f, 0.000f, 0.062f, 0.458f },
        { 0.536f, 0.000f, 0.105f, 0.359f },
        { 0.655f, 0.000f, 0.053f, 0.292f },
        { 0.773f, 0.000f, 0.000f, 0.226f },
        { 0.774f, 0.000f, 0.000f, 0.226f },
        { 0.774f, 0.017f, 0.000f, 0.209f },
        { 0.774f, 0.165f, 0.000f, 0.062f },
        { 0.774f, 0.182f, 0.000f, 0.044f },
        { 0.772f, 0.189f, 0.001f, 0.038f },
        { 0.699f, 0.262f, 0.039f, 0.000f },
        { 0.514f, 0.398f, 0.088f, 0.000f },
        { 0.469f, 0.477f, 0.055f, 0.000f },
        { 0.432f, 0.496f, 0.072f, 0.000f },
        { 0.326f, 0.453f, 0.221f, 0.000f },
        { 0.286f, 0.456f, 0.258f, 0.000f },
        { 0.297f, 0.474f, 0.229f, 0.000f },
        { 0.161f, 0.404f, 0.435f, 0.000f },
        { 0.105f, 0.421f, 0.474f, 0.000f } };

    struct Frame { V3 origin, S, U, F; float scale; bool ok; };

    // The chest frame from this frame's bone positions (any one space: world or model). scale = this spine / SPINE_LEN.
    // ok = false when the bones are degenerate (then the caller keeps last frame's targets).
    inline Frame MakeFrame(const V3& spine2, const V3& neck, const V3& lUpperArm, const V3& rUpperArm)
    {
        Frame f; f.origin = neck; f.ok = false; f.scale = 1.0f;
        const V3 up = neck - spine2; const float ul = Len(up);
        V3 side = lUpperArm - rUpperArm;
        if (!(ul > 1e-4f) || !(Len(side) > 1e-4f) || !Chain::Finite(up) || !Chain::Finite(side)) { f.S = V3(1, 0, 0); f.U = V3(0, 1, 0); f.F = V3(0, 0, 1); return f; }
        f.U = up * (1.0f / ul);
        side = side - f.U * Dot(side, f.U);
        if (!(Len(side) > 1e-4f)) { f.S = V3(1, 0, 0); f.F = V3(0, 0, 1); return f; }
        f.S = side * (1.0f / Len(side));
        f.F = V3(f.S.y * f.U.z - f.S.z * f.U.y, f.S.z * f.U.x - f.S.x * f.U.z, f.S.x * f.U.y - f.S.y * f.U.x);   // S x U = front
        f.scale = ul / SPINE_LEN;
        if (!(f.scale > 0.2f && f.scale < 5.0f)) f.scale = f.scale < 0.2f ? 0.2f : 5.0f;
        f.ok = true;
        return f;
    }
    // Home spot i on the BARE body (Kenshi's own V lies on the skin)
    inline V3 HomeBare(const Frame& f, int i)
    {
        const float* h = HOME[i < 0 ? 0 : (i >= N ? N - 1 : i)];
        return f.origin + (f.S * h[0] + f.U * h[1] + f.F * h[2]) * f.scale;
    }
    // "Outward" at spot i: away from the spine (the Neck along U), the body's surface normal near the V. The lift and the
    // never-into-the-body rule both use it.
    inline V3 Out(const Frame& f, int i)
    {
        const V3 v = HomeBare(f, i) - f.origin;
        const V3 r = v - f.U * Dot(v, f.U);
        return Norm(r, f.F);
    }
    // the length of the home V through the given spots, per link (the chain's spacing that fits it)
    inline float SpacingFor(const V3* t)
    {
        float L = 0.0f; for (int i = 1; i < N; ++i) L += Len(t[i] - t[i - 1]);
        return L / (float)(N - 1);
    }
    // The spring model (2026-11-05, PrayerModel=2; user clips 16.44: the chain shook at a run at 1x). Run test 17:24 measured
    // no frame lag (the body and Spine2 move 0.000 between LEAF's read and the draw), while the chain's "never behind the home
    // spot" clamp fired ~30 times a frame on top of its link fixes: projections fighting each other. Here every bead is a
    // particle on a damped spring to its home spot (freqHz, damping ratio zeta), carried with the chest first (CarryFrames,
    // same math as Chain), kept out of the chest SOFTLY (half the overlap per substep), never further than maxOff from
    // home, and lightly averaged with its neighbours (offsets only, so the beads stay a string). No link constraints and
    // no hard projection, so nothing can flip from frame to frame. Pins (0 and N-1) sit on their home spots.
    struct Spring
    {
        V3 p[N], prev[N]; bool valid; long softPushes, resets;
        Spring() : valid(false), softPushes(0), resets(0) { for (int i = 0; i < N; ++i) { p[i] = V3(0, 0, 0); prev[i] = V3(0, 0, 0); } }
        void Reset(const V3* t) { for (int i = 0; i < N; ++i) { p[i] = t[i]; prev[i] = t[i]; } valid = true; }
        bool Carry(const V3& o0, const V3& s0, const V3& u0, const V3& f0, const V3& o1, const V3& s1, const V3& u1, const V3& f1, float share)
        {
            if (!valid || !(share > 0.0f)) return false;
            if (share > 1.0f) share = 1.0f;
            if (!Chain::Finite(o0) || !Chain::Finite(s0) || !Chain::Finite(u0) || !Chain::Finite(f0) ||
                !Chain::Finite(o1) || !Chain::Finite(s1) || !Chain::Finite(u1) || !Chain::Finite(f1)) return false;
            for (int i = 0; i < N; ++i)
            {
                V3* ps[2] = { &p[i], &prev[i] };
                for (int k = 0; k < 2; ++k)
                {
                    const V3 d = *ps[k] - o0;
                    const V3 glued = o1 + s1 * Dot(d, s0) + u1 * Dot(d, u0) + f1 * Dot(d, f0);
                    *ps[k] += (glued - *ps[k]) * share;
                }
            }
            return true;
        }
        // t: home spots (world), n: outward normals, dt: simulated seconds, ext: extra acceleration (wind), maxOff and
        // resetDist in world units. Returns false on a reset (first frame, junk, teleport).
        // Hang (2026-11-06, user clips 18.03 / 18.04: "they seem pinned to the chest"): the springs had no gravity and a 0.6
        // unit swing cap, so a forward-leaning runner's necklace stayed flat on the shirt. hangAccel = gravity MINUS the
        // gravity the home shape already hangs under (G * (chest up - world up): zero when upright, pulls the V away from
        // the chest when the chest pitches forward). softMid (0..0.95) lowers the stiffness toward the middle of the V
        // (the pins stay stiff); maxOffMid = the swing cap at the middle. All zero = the 2026-11-05 behaviour exactly.
        struct Hang { V3 accel; float softMid; float maxOffMid; Hang() : accel(0, 0, 0), softMid(0), maxOffMid(0) {} };
        bool Step(const V3* t, const V3* n, float dt, float freqHz, float zeta, const V3& ext, float maxOff, float resetDist)
        { return Step(t, n, dt, freqHz, zeta, ext, maxOff, resetDist, Hang()); }
        bool Step(const V3* t, const V3* n, float dt, float freqHz, float zeta, const V3& ext, float maxOff, float resetDist, const Hang& hang)
        {
            for (int i = 0; i < N; ++i) if (!Chain::Finite(t[i]) || !Chain::Finite(n[i])) return false;   // keep last frame
            bool bad = !valid;
            for (int i = 0; i < N && !bad; ++i) if (!Chain::Finite(p[i]) || !Chain::Finite(prev[i]) || !(Len(p[i] - t[i]) <= resetDist)) bad = true;
            if (bad) { if (valid) ++resets; Reset(t); return false; }
            if (!(dt > 0.0f)) return true;
            if (dt > 0.25f) dt = 0.25f;
            if (!(freqHz > 0.05f)) freqHz = 0.05f; if (freqHz > 20.0f) freqHz = 20.0f;
            if (!(zeta >= 0.0f)) zeta = 0.0f; if (zeta > 4.0f) zeta = 4.0f;
            const float w = 6.2831853f * freqHz, k = w * w;
            const V3 e = Chain::Finite(ext) ? ext : V3(0, 0, 0);
            const V3 ha = Chain::Finite(hang.accel) ? hang.accel : V3(0, 0, 0);
            float soft = hang.softMid; if (!(soft >= 0.0f)) soft = 0.0f; if (soft > 0.95f) soft = 0.95f;
            float offMid = hang.maxOffMid; if (!(offMid >= maxOff)) offMid = maxOff; if (offMid > 50.0f * (maxOff > 0.01f ? maxOff : 0.01f)) offMid = 50.0f * (maxOff > 0.01f ? maxOff : 0.01f);
            float ki[N], ci[N], offI[N], hw[N];
            for (int i = 0; i < N; ++i)
            {
                const float edge = fabsf(2.0f * (float)i / (float)(N - 1) - 1.0f);   // 1 at the pins, 0 at the middle
                ki[i] = k * (1.0f - soft * (1.0f - edge));
                ci[i] = 2.0f * zeta * sqrtf(ki[i]);   // same damping RATIO at every bead
                offI[i] = maxOff + (offMid - maxOff) * (1.0f - edge);
                hw[i] = 1.0f - edge;
            }
            int sub = (int)ceilf(dt * 240.0f); if (sub < 1) sub = 1; if (sub > 64) sub = 64;
            const float h = dt / (float)sub;
            p[0] = prev[0] = t[0]; p[N - 1] = prev[N - 1] = t[N - 1];
            for (int s = 0; s < sub; ++s)
                for (int i = 1; i < N - 1; ++i)
                {   // semi-implicit Euler on a velocity kept as (p - prev) / h
                    V3 v = (p[i] - prev[i]) * (1.0f / h);
                    v = (v + ((t[i] - p[i]) * ki[i] + e + ha * hw[i]) * h) * (1.0f / (1.0f + ci[i] * h));   // implicit damping: stable at any setting
                    prev[i] = p[i];
                    p[i] += v * h;
                    const float d = Dot(p[i] - t[i], n[i]);
                    if (d < 0.0f) { p[i] -= n[i] * (d * 0.5f); ++softPushes; }   // soft: out of the chest over a few substeps
                    const V3 off = p[i] - t[i]; const float L = Len(off);
                    if (L > offI[i] && L > 0.0f) { const V3 q = t[i] + off * (offI[i] / L); prev[i] += q - p[i]; p[i] = q; }
                }
            // neighbours: offsets pulled a little toward their neighbours' (both p and prev: the velocity is kept)
            V3 off[N];
            for (int i = 0; i < N; ++i) off[i] = p[i] - t[i];
            // audit B2 (user vote 2026-11-07): the share is per SECOND, not per frame: 0.3 at 60 fps exactly as before,
            // the same pull per second at 13, 30 or 144 fps (1 - 0.7^(dt*60)); dt is already capped at 0.25 s above
            const float share = 1.0f - powf(0.7f, dt * 60.0f);
            for (int i = 1; i < N - 1; ++i)
            {
                const V3 d = (off[i - 1] + off[i + 1]) * 0.5f - off[i];
                p[i] += d * share; prev[i] += d * share;
            }
            return true;
        }
    };

    // Home spot i lifted 'lift' (world units) outward: over whatever is worn on the chest (user clip 2026-11-04 21.36: under
    // a dust coat the V on the skin was hidden inside the coat)
    inline V3 Home(const Frame& f, int i, float lift = 0.0f)
    {
        return HomeBare(f, i) + Out(f, i) * (lift > 0.0f && lift < 1e3f ? lift : 0.0f);
    }
}
}
