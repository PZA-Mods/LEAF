// ClothRecorder.h - the LEAF "flight recorder" for the bone route of auto-cloth (2026-11-15). Author: PZA. GPLv3 or later.
//
// Records, per rigged garment copy, every acb::Driver::Step call's INPUTS (dt, the copy's scene frame, the wind push, the
// tuning, the body's skin matrices after pack sway) and OUTPUTS (cloth bone positions in model space, solver counters) into a
// ring buffer; a dump writes the last N seconds to a .lrec file on a background thread (never file I/O on the game thread).
// The LEAF Sandbox replays a .lrec through the same Driver (ReplayFile=) and reports the first frame where its outputs differ
// from the game's: the sandbox <-> game parity test.
//
// File: Header, then frameCount frames of frameBytes each: FrameHead, nb x 12 floats (body skin matrices, rows 0-2), nc x 3
// floats (cloth bone positions, model space). Little-endian, fixed-size fields, no pointers.
#pragma once
#include <string.h>
#include <stdio.h>
#include <string>
#include <vector>
#include "AutoClothBones.h"

namespace leaf { namespace rec {

enum { MAGIC = 0x4345524C /* "LREC" */, VERSION = 1, TUNING_N = 32 };

struct Header
{
    unsigned int magic, version;
    int nb, nc;                    // body bones, cloth bones
    unsigned int frameBytes, frameCount;
    float hangLen;                 // the rig's longest grid column at rest (model units): the guard's yardstick
    float tuning[TUNING_N]; int tuningN;
    char garment[96], who[64], rigStem[96], bodySkel[64], reason[64];
    char recorded[32];             // local time of the dump, "YYYY-MM-DD HH:MM:SS"
    unsigned int fromAttach;       // 1 = frame 0 is the copy's first frame (the driver started from rest): an exact replay is possible
    unsigned int reserved[7];
};

struct FrameHead
{
    float clock, dt;               // game clock (s) and the dt the driver got (0 = paused)
    float p[3], q[4], s;           // the copy's scene frame (acb::Xf)
    float wind[3];                 // wind push handed to the driver (scene units / s^2)
    unsigned int steps, paused, pushes, tether, lift, hold, nonFinite, resets;   // cumulative driver counters after the step
    int result;                    // Pose's result: 0 written, else refused / fault
    unsigned int flags;            // bit 0: pack sway applied to the body this frame
};

inline unsigned int FrameBytes(int nb, int nc) { return (unsigned int)(sizeof(FrameHead) + (size_t)nb * 12 * sizeof(float) + (size_t)nc * 3 * sizeof(float)); }

// ---- tuning <-> floats (field by field: the plugin (v100) and the sandbox (v143) need not share a struct layout)
inline int TuningToArray(const acb::Tuning& t, float* a)
{
    int n = 0;
    a[n++] = t.gravity; a[n++] = t.drag; a[n++] = t.bend; a[n++] = t.inertia; a[n++] = t.shear; a[n++] = t.damp; a[n++] = t.hold; a[n++] = t.maxTwist;
    a[n++] = (float)t.holdMode; a[n++] = t.relDrag; a[n++] = t.airDrag; a[n++] = t.flutter; a[n++] = t.flutterHz; a[n++] = t.flutterGain;
    a[n++] = t.pushSoak; a[n++] = t.liftMargin; a[n++] = t.particleRadius; a[n++] = t.maxStretch; a[n++] = t.resetDistance;
    a[n++] = t.chainDrag; a[n++] = t.chainRadius; a[n++] = t.chainMaxDeg; a[n++] = t.colliders ? 1.0f : 0.0f; a[n++] = t.ground ? 1.0f : 0.0f;
    a[n++] = t.windFacing;   // 25th (2026-11-15); older recordings have 24 and keep the default
    a[n++] = t.maxLiftDeg;   // 26th
    a[n++] = t.bagColliders ? 1.0f : 0.0f;   // 27th
    a[n++] = t.seamSlack;    // 28th (2026-11-15)
    a[n++] = t.chainHold;    // 29th (2026-11-16, headwear tails)
    a[n++] = t.chainFlutter; // 30th (2026-11-22, strip flutter)
    return n;
}
inline bool ArrayToTuning(const float* a, int n, acb::Tuning& t)
{
    if (n < 24) return false;
    int k = 0;
    t.gravity = a[k++]; t.drag = a[k++]; t.bend = a[k++]; t.inertia = a[k++]; t.shear = a[k++]; t.damp = a[k++]; t.hold = a[k++]; t.maxTwist = a[k++];
    t.holdMode = (int)a[k++]; t.relDrag = a[k++]; t.airDrag = a[k++]; t.flutter = a[k++]; t.flutterHz = a[k++]; t.flutterGain = a[k++];
    t.pushSoak = a[k++]; t.liftMargin = a[k++]; t.particleRadius = a[k++]; t.maxStretch = a[k++]; t.resetDistance = a[k++];
    t.chainDrag = a[k++]; t.chainRadius = a[k++]; t.chainMaxDeg = a[k++]; t.colliders = a[k++] != 0.0f; t.ground = a[k++] != 0.0f;
    if (n > k) t.windFacing = a[k++];
    if (n > k) t.maxLiftDeg = a[k++];
    if (n > k) t.bagColliders = a[k++] != 0.0f;
    t.seamSlack = n > k ? a[k++] : 0.0f;   // a recording from before the seam links: the game had none
    t.chainHold = n > k ? a[k++] : 0.0f;   // older recordings: no strip shape hold
    t.chainFlutter = n > k ? a[k++] : 0.0f;   // older recordings: strips did not flutter
    return true;
}

// the rig's longest grid column at rest (row 0 -> last row), model units
inline float HangLength(const autorig::Result& R)
{
    float best = 0.0f;
    for (size_t g = 0; g < R.grids.size(); ++g)
    {
        const autorig::Grid& G = R.grids[g];
        for (int c = 0; c < G.cols; ++c)
        {
            const int t = G.bone[c], b = G.bone[(G.rows - 1) * G.cols + c];
            if (t < 0 || b < 0 || t >= (int)R.bones.size() || b >= (int)R.bones.size()) continue;
            const float d = Len(R.bones[b].pos - R.bones[t].pos); if (d > best) best = d;
        }
    }
    return best;
}

// ---- ring buffer of whole frames (fixed capacity, oldest overwritten)
struct Ring
{
    std::vector<unsigned char> buf; unsigned int frameBytes; int cap, head, count;
    Ring() : frameBytes(0), cap(0), head(0), count(0) {}
    void Init(unsigned int fb, int frames) { frameBytes = fb; cap = frames > 1 ? frames : 1; buf.assign((size_t)fb * cap, 0); head = 0; count = 0; }
    unsigned char* Next() { unsigned char* p = &buf[(size_t)head * frameBytes]; head = (head + 1) % cap; if (count < cap) ++count; return p; }
    void Snapshot(std::vector<unsigned char>& out) const
    {   // oldest first
        out.resize((size_t)count * frameBytes);
        const int first = (head - count + cap) % cap;
        for (int i = 0; i < count; ++i) memcpy(&out[(size_t)i * frameBytes], &buf[(size_t)((first + i) % cap) * frameBytes], frameBytes);
    }
};

// ---- write one frame (plugin side, after Driver::Step)
inline void PackFrame(unsigned char* dst, int nb, int nc, float clock, float dt, const acb::Xf& x, const V3& wind, const acb::Counters& n, int result, bool sway,
                      const autorig::M34* body, const std::vector<V3>& clothModel)
{
    FrameHead h; memset(&h, 0, sizeof(h));
    h.clock = clock; h.dt = dt; h.p[0] = x.p.x; h.p[1] = x.p.y; h.p[2] = x.p.z; h.q[0] = x.q.w; h.q[1] = x.q.x; h.q[2] = x.q.y; h.q[3] = x.q.z; h.s = x.s;
    h.wind[0] = wind.x; h.wind[1] = wind.y; h.wind[2] = wind.z;
    h.steps = (unsigned int)n.steps; h.paused = (unsigned int)n.paused; h.pushes = (unsigned int)n.capPushes; h.tether = (unsigned int)n.tetherClamps;
    h.lift = (unsigned int)n.liftClamps; h.hold = (unsigned int)n.holdSteps; h.nonFinite = (unsigned int)n.nonFinite; h.resets = (unsigned int)(n.resetsJump + n.resetsNaN);
    h.result = result; h.flags = sway ? 1u : 0u;
    memcpy(dst, &h, sizeof(h));
    float* f = (float*)(dst + sizeof(h));
    for (int b = 0; b < nb; ++b) for (int i = 0; i < 3; ++i) for (int j = 0; j < 4; ++j) *f++ = body[b].m[i][j];
    for (int c = 0; c < nc; ++c) { const V3 p = c < (int)clothModel.size() ? clothModel[c] : V3(0, 0, 0); *f++ = p.x; *f++ = p.y; *f++ = p.z; }
}

// ---- read a .lrec (sandbox side)
struct Recording
{
    Header h; std::vector<unsigned char> frames;
    const FrameHead& Head(int i) const { return *(const FrameHead*)&frames[(size_t)i * h.frameBytes]; }
    const float* Body(int i) const { return (const float*)(&frames[(size_t)i * h.frameBytes] + sizeof(FrameHead)); }
    const float* Cloth(int i) const { return Body(i) + (size_t)h.nb * 12; }
};
inline bool Load(const std::string& path, Recording& r, std::string& err)
{
    FILE* f = NULL;
    if (fopen_s(&f, path.c_str(), "rb") != 0 || !f) { err = "cannot open " + path; return false; }
    const bool okH = fread(&r.h, sizeof(r.h), 1, f) == 1;
    if (!okH || r.h.magic != MAGIC || r.h.version != VERSION || r.h.nb <= 0 || r.h.nb > 256 || r.h.nc < 0 || r.h.nc > 1024 || r.h.frameBytes != FrameBytes(r.h.nb, r.h.nc) || r.h.frameCount > 1000000)
    { fclose(f); err = "not a LEAF recording (or another version)"; return false; }
    r.frames.resize((size_t)r.h.frameBytes * r.h.frameCount);
    const bool okF = r.frames.empty() || fread(&r.frames[0], r.frames.size(), 1, f) == 1;
    fclose(f);
    if (!okF) { err = "truncated recording"; return false; }
    return true;
}
inline void BodyMatrix(const float* body, int b, autorig::M34& m) { const float* s = body + (size_t)b * 12; for (int i = 0; i < 3; ++i) for (int j = 0; j < 4; ++j) m.m[i][j] = s[i * 4 + j]; }

} }
