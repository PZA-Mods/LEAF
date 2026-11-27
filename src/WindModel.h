// WindModel.h - LEAF's wind: Kenshi's real wind direction plus gentle gusts of our own. Author: PZA. Part of LEAF (GPLv3 or later).
// User decision (brief, 2026-11-04): "Real direction + our own gentle gusts". Kenshi's wind has no gusts at all
// (research 2026-11-02: it steps every few game hours), so gusts are an art choice: small, slow, never a gale.
// Pure maths, no Kenshi or Ogre code: tested offline by tests\test_wind.cpp.
#pragma once
#include <math.h>

namespace leaf
{
    struct WindState
    {
        float dirX, dirZ;     // smoothed ground direction (unit vector, world space)
        bool  haveDir;        // a direction has been set at least once
        WindState() : dirX(1.0f), dirZ(0.0f), haveDir(false) {}
    };

    // Ease the smoothed direction toward Kenshi's direction (tx, tz) over about `seconds`; the first call snaps.
    // Returns false (and leaves the state alone) when the target isn't a usable ground direction.
    inline bool WindTurnToward(WindState& s, float tx, float tz, float dt, float seconds)
    {
        const float len = sqrtf(tx * tx + tz * tz);
        if (!(len > 0.2f && len < 10.0f)) return false;  // NaN, zero or junk: keep what we have
        tx /= len; tz /= len;
        if (!s.haveDir) { s.dirX = tx; s.dirZ = tz; s.haveDir = true; return true; }
        if (s.dirX * tx + s.dirZ * tz < -0.98f)
        {   // (nearly) opposite: a straight blend cancels itself every frame and never turns (offline test, 2026-11-04);
            // aim a little to the side so the direction swings round
            tx -= s.dirZ * 0.3f; tz += s.dirX * 0.3f;
            const float l2 = sqrtf(tx * tx + tz * tz); tx /= l2; tz /= l2;
        }
        float k = seconds > 0.01f ? dt / seconds : 1.0f;
        if (k < 0.0f) k = 0.0f; if (k > 1.0f) k = 1.0f;
        float x = s.dirX + (tx - s.dirX) * k, z = s.dirZ + (tz - s.dirZ) * k;
        float l = sqrtf(x * x + z * z);
        if (l < 1e-4f) { x = tx; z = tz; l = 1.0f; }       // exactly opposite: jump rather than pass through zero
        s.dirX = x / l; s.dirZ = z / l;
        return true;
    }

    // Gentle gust factor around 1: amount 0.15 = +-15 %, two slow incommensurate waves so it never repeats exactly.
    inline float WindGust(float t, float amount)
    {
        if (amount < 0.0f) amount = 0.0f; if (amount > 0.5f) amount = 0.5f;
        const float n = 0.6f * sinf(t * 0.83f) + 0.4f * sinf(t * 0.29f + 1.7f);   // -1..1
        return 1.0f + amount * n;
    }

    // Small direction wobble (radians) that goes with the gusts: at most `maxRad`.
    inline float WindWobble(float t, float maxRad) { return maxRad * sinf(t * 0.21f + 0.4f) * sinf(t * 0.53f); }

    // Final push direction: the smoothed direction turned by the wobble.
    inline void WindPushDir(const WindState& s, float wobbleRad, float& x, float& z)
    {
        const float c = cosf(wobbleRad), sn = sinf(wobbleRad);
        x = s.dirX * c - s.dirZ * sn;
        z = s.dirX * sn + s.dirZ * c;
    }

    // ------------------------------------------------------------------ apparent wind (1.0 item 1, 2026-11-04)
    // air velocity = world wind - wearer velocity; push = airDrag x air (per attachment). Units: world units and seconds
    // (Kenshi's wind speed is already units/s, research 2026-11-02 point 3). Everything below is frame-rate independent.

    inline bool WindFinite(float v) { return v == v && v < 3e38f && v > -3e38f; }

    // One wind value per simulation step, shared by every wearer (the camera region's wind, F86).
    struct SharedWind
    {
        float dirX, dirZ;   // unit ground direction (after wobble)
        float speed;        // units/s (Kenshi's), >= 0
        float gust;         // factor around 1
        float stamp;        // the clock value it was built for
        bool  valid;
        SharedWind() : dirX(1.0f), dirZ(0.0f), speed(0.0f), gust(1.0f), stamp(-1.0f), valid(false) {}
    };
    // Builds the shared value once per step: a second call with the same clock leaves it alone (returns false).
    // Junk input (NaN, negative or absurd speed, zero direction) gives a calm, valid wind rather than garbage.
    inline bool SharedWindSet(SharedWind& w, float clock, float dirX, float dirZ, float speed, float gust)
    {
        if (w.valid && w.stamp == clock) return false;
        const float l = sqrtf(dirX * dirX + dirZ * dirZ);
        if (WindFinite(l) && l > 1e-3f) { w.dirX = dirX / l; w.dirZ = dirZ / l; }
        w.speed = (WindFinite(speed) && speed > 0.0f) ? (speed < 2000.0f ? speed : 2000.0f) : 0.0f;
        w.gust  = (WindFinite(gust) && gust > 0.0f) ? (gust < 3.0f ? gust : 3.0f) : 1.0f;
        w.stamp = clock; w.valid = true;
        return true;
    }

    // The wearer's velocity, from successive ABSOLUTE positions (Character::getPosition, not the floating-origin scene
    // node; a scene-space jump would look like a teleport and is handled as one).
    struct MotionLimits
    {
        float tau;            // s: exponential smoothing time (frame-rate independent)
        float maxSpeed;       // units/s: faster readings are clamped to this (20 m/s; Kenshi's fastest runners are far below)
        float teleportDist;   // units in one update: further = teleport / origin shift / load: forget the history
        float teleportSpeed;  // units/s implied by one update: faster = teleport (catches short hops at 144 fps)
        MotionLimits() : tau(0.25f), maxSpeed(200.0f), teleportDist(100.0f), teleportSpeed(800.0f) {}
    };
    enum MotionResult { MOTION_OK = 0, MOTION_FIRST, MOTION_TELEPORT, MOTION_CLAMPED, MOTION_REJECTED };
    struct MotionTrack
    {
        float px, py, pz, vx, vy, vz;
        bool  have;
        int   teleports, clamps, rejects;   // rule counters: the plugin logs them
        MotionTrack() : px(0), py(0), pz(0), vx(0), vy(0), vz(0), have(false), teleports(0), clamps(0), rejects(0) {}
        void Forget() { have = false; vx = vy = vz = 0.0f; }
    };
    inline int MotionUpdate(MotionTrack& m, const MotionLimits& L, float x, float y, float z, float dt)
    {
        if (!(WindFinite(x) && WindFinite(y) && WindFinite(z)) || !(dt > 0.0f && dt < 10.0f)) { ++m.rejects; return MOTION_REJECTED; }
        if (!m.have) { m.px = x; m.py = y; m.pz = z; m.vx = m.vy = m.vz = 0.0f; m.have = true; return MOTION_FIRST; }
        const float dx = x - m.px, dy = y - m.py, dz = z - m.pz;
        const float d = sqrtf(dx * dx + dy * dy + dz * dz);
        m.px = x; m.py = y; m.pz = z;
        if (!(d <= L.teleportDist) || !(d <= L.teleportSpeed * dt))
        {   // teleport, origin shift, save load: the old velocity means nothing now
            m.vx = m.vy = m.vz = 0.0f; ++m.teleports; return MOTION_TELEPORT;
        }
        float rx = dx / dt, ry = dy / dt, rz = dz / dt;
        int res = MOTION_OK;
        const float rs = d / dt;
        if (rs > L.maxSpeed) { const float k = L.maxSpeed / rs; rx *= k; ry *= k; rz *= k; ++m.clamps; res = MOTION_CLAMPED; }
        const float a = L.tau > 1e-4f ? 1.0f - expf(-dt / L.tau) : 1.0f;
        m.vx += (rx - m.vx) * a; m.vy += (ry - m.vy) * a; m.vz += (rz - m.vz) * a;
        if (!(WindFinite(m.vx) && WindFinite(m.vy) && WindFinite(m.vz))) { m.vx = m.vy = m.vz = 0.0f; }
        return res;
    }

    // Per attachment. airDrag: 1/s (how strongly the piece follows the air); bodyShare: 0..1 share of the wearer's
    // velocity in the air (1 = beads; 0 for a cloth whose solver already carries the body's motion, e.g. GridCloth's
    // inertia/runUp, or it would trail twice); windGain: multiplier on the world wind part (keeps the old tuning).
    struct AirParams
    {
        float airDrag, bodyShare, windGain, maxAirSpeed, maxAccel;
        AirParams() : airDrag(0.3f), bodyShare(1.0f), windGain(1.0f), maxAirSpeed(250.0f), maxAccel(300.0f) {}
    };
    // The wind gain that reproduces LEAF's old wind push exactly when the wearer stands still: the old push was
    // windSpeed x windScale x gust x 0.6 x unitsPerMetre x worldPerModel (ChainRig, before apparent wind).
    inline float WindGainForLegacy(float windScale, float unitsPerMetre, float worldPerModel, float airDrag)
    {
        if (!(airDrag > 1e-4f) || !WindFinite(airDrag)) return 0.0f;
        const float g = windScale * 0.6f * unitsPerMetre * worldPerModel / airDrag;
        return WindFinite(g) && g > 0.0f ? g : 0.0f;
    }
    // Air velocity at the wearer (units/s), horizontal only: the wearer's vertical motion is mostly animation bob, and
    // falls / ragdolls are AttachState's business. Clamped to maxAirSpeed.
    inline void ApparentAir(const SharedWind& w, const MotionTrack& m, const AirParams& p, float& ax, float& az)
    {
        const float wg = WindFinite(p.windGain) && p.windGain > 0.0f ? p.windGain : 0.0f;
        float bs = WindFinite(p.bodyShare) ? p.bodyShare : 0.0f; if (bs < 0.0f) bs = 0.0f; if (bs > 1.0f) bs = 1.0f;
        const float ws = w.valid ? w.speed * w.gust * wg : 0.0f;
        ax = w.dirX * ws - (m.have ? m.vx * bs : 0.0f);
        az = w.dirZ * ws - (m.have ? m.vz * bs : 0.0f);
        if (!(WindFinite(ax) && WindFinite(az))) { ax = az = 0.0f; return; }
        const float s = sqrtf(ax * ax + az * az);
        if (s > p.maxAirSpeed && s > 0.0f) { const float k = p.maxAirSpeed / s; ax *= k; az *= k; }
    }
    // The push (units/s^2) for ChainSim / GridCloth SetExternalAccel: airDrag x air, clamped to maxAccel.
    inline void ApparentAccel(const SharedWind& w, const MotionTrack& m, const AirParams& p, float& gx, float& gz)
    {
        float ax, az; ApparentAir(w, m, p, ax, az);
        const float d = WindFinite(p.airDrag) && p.airDrag > 0.0f ? p.airDrag : 0.0f;
        gx = ax * d; gz = az * d;
        const float s = sqrtf(gx * gx + gz * gz);
        if (!(s <= p.maxAccel)) { if (s > 0.0f && WindFinite(s)) { const float k = p.maxAccel / s; gx *= k; gz *= k; } else { gx = gz = 0.0f; } }
    }
}
