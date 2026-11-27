// AutoClothVertex.h - the vertex route's cloth, per worn garment buffer (auto-cloth step 2, 2026-11-04). Author: PZA.
// Part of LEAF (GPLv3 or later).
//
// The controller around VertexCloth.h's Sim: reads the garment, body and skeleton files (through the host's resource
// reader), works out the looseness of the whole garment, builds one Sim per submesh buffer, turns the copy's matrices
// into the simulation space every frame, throttles to VertexClothHz, guards (caps, runaway build guard, teleports,
// hitches, bad input) and logs (every rule counts; one summary line every 10 s).
// No Kenshi or Ogre types: the plugin (ChainRig.cpp, ClothWobbleMode=2) and the LEAF Sandbox (VertexCloth=1) both
// compile AutoClothVertex.cpp, so the sandbox runs exactly the plugin's code path.
#pragma once
#include <vector>
#include <string>
#include <memory>
#include "VertexRoute.h"
#include "VertexCloth.h"

namespace leaf { namespace acv {

typedef int  (*ReadFn)(const std::string& name, std::vector<unsigned char>& out);   // 1 = read, else failed
typedef void (*LogFn)(const char* line);

struct Host
{
    ReadFn read;   // a resource (mesh / skeleton) by file name
    LogFn  log;    // normal log line
    LogFn  err;    // error log line
    Host() : read(0), log(0), err(0) {}
};

struct Config
{
    autorig::LooseParams loose;   // the sandbox's defaults: gap 0.3, from the hips, leg 0.62, danglers on, body distance on
    vcloth::Params sim;           // ClothNet = the user-tuned Dustcoat; caps
    float hz;                     // 0 = every frame, else simulate + write at most this often (VertexClothHz)
    int   maxBuildsPerMinute;     // runaway guard (F52): more garment builds than this in 60 s = no more until it calms
    Config() : hz(0.0f), maxBuildsPerMinute(24) {}
};

struct BodyData;   // a body mesh's skeleton, bind positions and colliders (cached by name)

class Cloth
{
public:
    Cloth();
    // Once per buffer. meshName: the worn .mesh file (not LEAF's clone); bodyMesh: the body's .mesh; sub: the submesh;
    // m: its rest data (VertexRoute.h, from the buffer). false = nothing to simulate here or off (logged).
    bool Build(const Host& h, const Config& c, const char* who, const char* meshName, const char* bodyMesh, int sub, const VrMesh& m, unsigned long long nowMs);
    // Every frame. simTime: LEAF's game-speed clock (seconds, stops while paused); bones / worlds: the copy's skin and
    // world matrices (Entity +0x278 / +0x270), nb of each; wind: ground direction (world) and acceleration (model
    // units / s^2); groundY: world height of the terrain (the lower of it and the feet is used; haveGround false = none).
    // Returns 1 = outRest / outRestN hold a new shape (write the Active() vertices), 0 = keep the last write, -1 = off.
    int Frame(const Host& h, const Config& c, const VrMesh& m, double simTime, unsigned long long nowMs, const VrM34* bones, const VrM34* worlds, int nb,
              float windX, float windZ, float windAccel, bool haveGround, float groundY, std::vector<float>& outRest, std::vector<float>& outRestN);
    const std::vector<int>& Active() const { return m_sim.Active(); }
    const vcloth::Sim& GetSim() const { return m_sim; }
    const vcloth::Body* GetBody() const;
    // the last frame's model -> simulation transform and uniform scale (for tests)
    const VrM34& ToSim() const { return m_toSim; }
    float Scale() const { return m_scale; }
private:
    vcloth::Sim m_sim;
    std::shared_ptr<BodyData> m_body;   // the body this cloth collides with (shared with the cache)
    double m_lastT; float m_acc; bool m_haveT, m_mismatchLogged, m_scaleLogged;
    VrM34 m_toSim; float m_scale;
    char m_who[64];
};

// Totals of every Cloth (the 10 s summary line); tests read them.
struct Totals
{
    long long frames, steps, writes, throttled, offs, builds, buildRefused, guardTrips;
    double msSum, msMax, buildMsMax;
    float errMax;
    long long moved, active;
    long teleports, hitches, paused, badInput, badOutput, degenerate, mismatch;
    Totals() { Clear(); }
    void Clear() { frames = steps = writes = throttled = offs = builds = buildRefused = guardTrips = 0; msSum = msMax = buildMsMax = 0; errMax = 0; moved = active = 0; teleports = hitches = paused = badInput = badOutput = degenerate = mismatch = 0; }
};
const Totals& GetTotals();
void ResetAll();   // forget cached bodies / garments and totals (sandbox: between cases)
// logs the summary line now (also done by Frame every 10 s)
void LogSummary(const Host& h);

}} // namespace leaf::acv
