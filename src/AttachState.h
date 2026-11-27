// AttachState.h - per character: simulate, freeze, hide, reset or destroy LEAF's attachments this frame.
// Author: PZA. Part of LEAF (GPLv3 or later). 1.0 item 5 (audit 2026-11-01): the unhappy paths.
// Pure logic, no Kenshi or Ogre code: tests\test_attachstate.cpp (one check per rule, each with its falsifier) and
// tests\fuzz\fuzz_attachstate.cpp. The plugin fills AttachIn from Kenshi each frame and obeys AttachOut.
//
// It encodes what ChainRig.cpp already does (2026-11-04, ec7c057) plus the audit's missing cases:
//   EXISTING  save load -> destroy (Rig_OnLoading / ClothOnLoading); appearance deactivate -> destroy copies (F46 hook);
//             down / ragdoll / in bed or prison -> copies removed, back 3 s after getting up (CopyFrame, SafeIsDownOrRagdoll);
//             paused / speed <= 0 -> no step; speed capped at 10x; anchor jump > 3 m -> snap to rest (ChainSim resetDistance);
//             cape lying frame from the torso tilt (> 45 deg on, < 35 off); indoor ground = min(terrain, feet);
//             runaway guard for copies (copy counts; stays in ChainRig).
//   NEW       dead (same as down, but copies never come back); carried / carrying (copies off: the carrier's pose bends the
//             body); on a machine / workbench (copies off; needs a signal); indoors -> no world wind; ragdoll -> no
//             apparent wind from the body (it flies, the air doesn't); teleport from the motion tracker -> reset;
//             outfit change -> reset; resume after > 1 s frozen / hidden (squad switch, LOD) -> reset; LOD tiers;
//             reset storm guard (> 6 teleport / outfit resets in 10 s -> frozen for 30 s, logged); high speed (> 4x)
//             -> logged as its own rule (the solvers' own dt caps apply; ChainRig's 10x cap kept).
#pragma once

namespace leaf
{
namespace attach
{
    enum Action { ACT_SIMULATE = 0, ACT_FREEZE, ACT_HIDE, ACT_RESET, ACT_DESTROY };
    inline const char* ActionName(int a)
    {
        switch (a) { case ACT_SIMULATE: return "simulate"; case ACT_FREEZE: return "freeze"; case ACT_HIDE: return "hide";
                     case ACT_RESET: return "reset"; case ACT_DESTROY: return "destroy"; default: return "?"; }
    }
    // rule ids (the counters array is indexed by them; the plugin logs a rule the first times it fires)
    enum Rule
    {
        R_NONE = 0, R_LOADING, R_DEACTIVATED, R_LOD_NONE, R_LOD_FROZEN, R_PAUSED, R_STORM, R_TELEPORT, R_OUTFIT, R_RESUME,
        R_DEAD, R_DOWN, R_RAGDOLL, R_CARRIED, R_CARRYING, R_BED, R_MACHINE, R_INDOORS, R_HIGHSPEED, R_LYING, R_COUNT
    };
    inline const char* RuleName(int r)
    {
        static const char* n[R_COUNT] = { "normal", "save loading", "appearance rebuilt", "LOD: none", "LOD: frozen", "paused",
            "reset storm", "teleport", "outfit change", "resume after freeze", "dead", "down (KO)", "ragdoll", "carried",
            "carrying someone", "in bed / prison", "on a machine", "indoors", "high game speed", "lying" };
        return (r >= 0 && r < R_COUNT) ? n[r] : "?";
    }

    struct AttachIn
    {
        bool  saveLoading;      // Rig_OnLoading this frame
        bool  deactivated;      // AppearanceBase::deactivate hook fired for this character since the last frame
        int   lodTier;          // lod::Tier (0 none, 1 frozen, 2.. simulated)
        bool  paused;
        float gameSpeed;        // GameWorld::getFrameSpeedMultiplier
        bool  dead, down, ragdoll, carried, carrying, inBed, onMachine, indoors;
        bool  teleported;       // MotionUpdate returned MOTION_TELEPORT, or the anchor jumped past resetDistance
        bool  outfitChanged;    // worn-gear signature changed
        float torsoTiltDeg;     // pelvis -> neck angle from up; < 0 = unknown
        AttachIn() : saveLoading(false), deactivated(false), lodTier(4), paused(false), gameSpeed(1.0f), dead(false), down(false),
                     ragdoll(false), carried(false), carrying(false), inBed(false), onMachine(false), indoors(false),
                     teleported(false), outfitChanged(false), torsoTiltDeg(-1.0f) {}
    };

    struct AttachOut
    {
        int   action;           // Action
        int   rule;             // the rule that decided the action (R_NONE = normal)
        bool  lying;            // take the attachment frame from the bones, not the upright character node
        bool  copiesAllowed;    // garment copies may exist this frame
        bool  worldWind;        // world wind applies (false indoors)
        float bodyShare;        // multiplier on AirParams::bodyShare (0 = ignore the wearer's velocity)
        float speed;            // game speed to simulate with (capped)
        bool  groundFeet;       // ground = min(terrain, feet) (always on today; indoors it matters)
    };

    struct Params
    {
        float copyWait;         // s after getting up before copies come back (ChainRig: 3 s)
        float resumeReset;      // s frozen / hidden after which a resume resets (stale chain)
        int   stormResets;      // more than this many resets ...
        float stormWindow;      // ... in this many seconds ...
        float stormFreeze;      // ... freezes the character this long
        float maxSpeed;         // game-speed cap (ChainRig: 10)
        float highSpeed;        // above this, copies stay but the log notes it
        float lyingOn, lyingOff;// torso tilt hysteresis (deg)
        float bedSettle;        // s simulated after getting into a bed, then frozen (2026-11-06: beads jittered, the cape stood up)
        Params() : copyWait(3.0f), resumeReset(1.0f), stormResets(6), stormWindow(10.0f), stormFreeze(30.0f), maxSpeed(10.0f),
                   highSpeed(4.0f), lyingOn(45.0f), lyingOff(35.0f), bedSettle(1.5f) {}
    };

    struct State
    {
        float upAt;             // copies allowed from this time on
        bool  everDead;
        bool  lying;
        bool  wasActive;        // simulated last frame
        float inactiveSince;    // when it stopped simulating (freeze / hide)
        float stormStart; int stormCount; float stormUntil;
        float bedSince;         // when this bed stay began (< 0 = not in bed)
        long  fired[R_COUNT];
        State() : upAt(-1e9f), everDead(false), lying(false), wasActive(false), inactiveSince(0.0f), stormStart(-1e9f), stormCount(0), stormUntil(-1e9f), bedSince(-1.0f)
        { for (int i = 0; i < R_COUNT; ++i) fired[i] = 0; }
    };

    inline bool Fin(float v) { return v == v && v < 3e38f && v > -3e38f; }

    inline AttachOut Step(State& s, const Params& p, const AttachIn& in, float now)
    {
        AttachOut o;
        o.action = ACT_SIMULATE; o.rule = R_NONE; o.lying = false; o.copiesAllowed = true; o.worldWind = true; o.bodyShare = 1.0f;
        o.speed = 1.0f; o.groundFeet = true;
        if (!Fin(now)) now = 0.0f;
        float sp = Fin(in.gameSpeed) ? in.gameSpeed : 0.0f;
        if (sp > p.maxSpeed) sp = p.maxSpeed;
        o.speed = sp > 0.0f ? sp : 0.0f;

        // lying: torso tilt with hysteresis, forced by bed / ragdoll / down / dead (state kept even while frozen)
        if (Fin(in.torsoTiltDeg) && in.torsoTiltDeg >= 0.0f) s.lying = s.lying ? in.torsoTiltDeg > p.lyingOff : in.torsoTiltDeg > p.lyingOn;
        const bool lyingForced = in.inBed || in.ragdoll || in.down || in.dead;
        o.lying = s.lying || lyingForced;

        // death is remembered even on a destroy frame (fuzz S4: a death arriving with the appearance rebuild it causes)
        if (in.dead) s.everDead = true;
        // ---- whole-scene events: destroy
        if (in.saveLoading) { o.action = ACT_DESTROY; o.rule = R_LOADING; o.copiesAllowed = false; s.wasActive = false; s.inactiveSince = now; s.upAt = now + p.copyWait; ++s.fired[R_LOADING]; return o; }
        if (in.deactivated) { o.action = ACT_DESTROY; o.rule = R_DEACTIVATED; o.copiesAllowed = false; s.wasActive = false; s.inactiveSince = now; s.upAt = now + p.copyWait; ++s.fired[R_DEACTIVATED]; return o; }

        // ---- copies: off while down / ragdoll / carried / carrying / bed / machine / dead, back copyWait s later
        int copyRule = R_NONE;
        if (in.dead) copyRule = R_DEAD;
        else if (in.ragdoll) copyRule = R_RAGDOLL;
        else if (in.down) copyRule = R_DOWN;
        else if (in.inBed) copyRule = R_BED;
        else if (in.carried) copyRule = R_CARRIED;
        else if (in.carrying) copyRule = R_CARRYING;
        else if (in.onMachine) copyRule = R_MACHINE;
        if (copyRule != R_NONE) { s.upAt = now + p.copyWait; ++s.fired[copyRule]; }
        o.copiesAllowed = !s.everDead && copyRule == R_NONE && now >= s.upAt;

        // ---- air
        if (in.indoors) { o.worldWind = false; ++s.fired[R_INDOORS]; }
        if (in.ragdoll || in.carried) o.bodyShare = 0.0f;   // flung / carried bodies: the air isn't the body's speed

        // ---- LOD and pause: not simulated
        // ---- bed: settle for bedSettle s (the beads and cape drape as the body lies down), then freeze until up again; getting
        // up resumes with a reset (resumeReset), so nothing is left in the lying shape
        if (in.inBed) { if (s.bedSince < 0.0f || s.bedSince > now) s.bedSince = now; } else s.bedSince = -1.0f;
        int stop = R_NONE, stopAct = ACT_SIMULATE;
        if (in.lodTier <= 0) { stop = R_LOD_NONE; stopAct = ACT_HIDE; }
        else if (in.lodTier == 1) { stop = R_LOD_FROZEN; stopAct = ACT_FREEZE; }
        else if (in.paused || !(o.speed > 0.0f)) { stop = R_PAUSED; stopAct = ACT_FREEZE; }
        else if (now < s.stormUntil) { stop = R_STORM; stopAct = ACT_FREEZE; }
        else if (in.inBed && now - s.bedSince >= p.bedSettle) { stop = R_BED; stopAct = ACT_FREEZE; }
        if (stop != R_NONE)
        {
            o.action = stopAct; o.rule = stop; ++s.fired[stop];
            if (stopAct == ACT_HIDE) o.copiesAllowed = false;
            // the settle counts simulated time only: a stay that began (or went on) while LOD / pause / storm stopped the
            // chain settles once it moves again (clip 2026-11-08 11.10: Beep lay down while LOD-frozen, the 1.5 s ran out
            // unseen and the cape froze in the standing shape)
            if (in.inBed && stop != R_BED) s.bedSince = now;
            if (s.wasActive && stop != R_PAUSED) s.inactiveSince = now;   // a pause doesn't make the chain stale
            if (stop != R_PAUSED) s.wasActive = false;
            return o;
        }

        // ---- resets (teleport, outfit change, resume after a long freeze), with the storm guard
        int resetRule = R_NONE;
        if (in.teleported) resetRule = R_TELEPORT;
        else if (in.outfitChanged) resetRule = R_OUTFIT;
        else if (!s.wasActive && now - s.inactiveSince > p.resumeReset) resetRule = R_RESUME;
        s.wasActive = true;
        if (resetRule != R_NONE)
        {
            if (resetRule != R_RESUME)
            {   // a resume after a freeze is expected; repeated teleports / outfit flips are the storm signature
                if (now - s.stormStart > p.stormWindow || now < s.stormStart) { s.stormStart = now; s.stormCount = 0; }
                if (++s.stormCount > p.stormResets)
                {
                    s.stormUntil = now + p.stormFreeze; s.stormCount = 0; s.stormStart = now;
                    o.action = ACT_FREEZE; o.rule = R_STORM; ++s.fired[R_STORM]; s.wasActive = false; s.inactiveSince = now;
                    return o;
                }
            }
            o.action = ACT_RESET; o.rule = resetRule; ++s.fired[resetRule];
            return o;
        }
        if (o.speed > p.highSpeed) { ++s.fired[R_HIGHSPEED]; o.rule = R_HIGHSPEED; }
        else if (copyRule != R_NONE) o.rule = copyRule;
        else if (o.lying) { o.rule = R_LYING; ++s.fired[R_LYING]; }
        return o;
    }
}
}
