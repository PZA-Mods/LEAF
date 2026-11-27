// AutoClothVertex.cpp - the vertex route's cloth, per worn garment buffer (see AutoClothVertex.h). Author: PZA.
// Part of LEAF (GPLv3 or later). No Kenshi or Ogre code: compiled into the plugin and into the LEAF Sandbox.
#include "AutoClothVertex.h"
#include "MeshFile.h"
#include "SkeletonFile.h"
#include <map>
#include <deque>
#include <memory>
#include <stdio.h>
#include <string.h>
#include <math.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

namespace leaf { namespace acv {

namespace
{
    double NowMs()
    {
#ifdef _WIN32
        LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c);
        return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
#else
        timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
#endif
    }
    void Say(const Host& h, const char* s) { if (h.log) h.log(s); }
    void SayErr(const Host& h, const char* s) { if (h.err) h.err(s); else if (h.log) h.log(s); }

    struct GarmentData { bool ok; std::vector<std::vector<float> > loose; autorig::LooseResult R; std::string why; GarmentData() : ok(false) {} };

    // caches (caps: a long session with many outfits must not grow without bound, F52)
    const size_t MAX_BODIES = 16, MAX_GARMENTS = 96;
    std::map<std::string, std::shared_ptr<BodyData> > s_bodies;
    std::map<std::string, std::shared_ptr<GarmentData> > s_garments;
    std::deque<unsigned long long> s_buildTimes;   // runaway guard
    unsigned long long s_guardLogged = 0, s_nextSummary = 0;
    Totals s_tot;
    Totals s_last;   // at the last summary (the line shows the last 10 s)
}

struct BodyData
{
    bool ok; std::string why, skeleton;
    vcloth::Skeleton sk; std::vector<V3> bodyPos; vcloth::Body body; double ms;
    BodyData() : ok(false), ms(0) {}
};

namespace
{
    std::shared_ptr<BodyData> LoadBody(const Host& h, const Config& c, const std::string& bodyMesh, const std::string& fallbackSkeleton)
    {
        std::map<std::string, std::shared_ptr<BodyData> >::iterator it = s_bodies.find(bodyMesh);
        if (it != s_bodies.end()) return it->second;
        const double t0 = NowMs();
        std::shared_ptr<BodyData> b(new BodyData());
        std::vector<unsigned char> bytes;
        MeshFileData bm;
        std::string skel = fallbackSkeleton;
        if (!bodyMesh.empty() && h.read && h.read(bodyMesh, bytes) == 1 && !bytes.empty() && ParseMeshFile(&bytes[0], bytes.size(), bm))
        {
            if (!bm.skeleton.empty()) skel = bm.skeleton;
            for (size_t s = 0; s < bm.subs.size(); ++s)
                for (unsigned int v = 0; v < bm.subs[s].vertexCount && (size_t)(v + 1) * 3 <= bm.subs[s].positions.size(); ++v)
                    b->bodyPos.push_back(V3(bm.subs[s].positions[v * 3], bm.subs[s].positions[v * 3 + 1], bm.subs[s].positions[v * 3 + 2]));
        }
        b->skeleton = skel;
        bytes.clear();
        SkeletonFileData sd;
        if (skel.empty() || !h.read || h.read(skel, bytes) != 1 || bytes.empty() || !ParseSkeletonFile(&bytes[0], bytes.size(), sd) || sd.bones.empty())
            b->why = "skeleton '" + skel + "' not readable";
        else
        {
            autorig::SkeletonFrom(sd, b->sk);
            vcloth::BuildBody(b->sk, b->bodyPos, c.loose.legRadius, b->body);
            b->ok = !b->body.caps.empty() || !b->sk.name.empty();
        }
        b->ms = NowMs() - t0;
        char line[400];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "vertex cloth: body '%s' %s: skeleton '%s' (%u bones), %u body vertices, %u colliders (%d radii fitted to the body), %.1f ms%s%s",
                    bodyMesh.c_str(), b->ok ? "ready" : "NOT usable", skel.c_str(), (unsigned)b->sk.name.size(), (unsigned)b->bodyPos.size(), (unsigned)b->body.caps.size(), b->body.fitted, b->ms,
                    b->why.empty() ? "" : " - ", b->why.c_str());
        if (b->ok) Say(h, line); else SayErr(h, line);
        if (s_bodies.size() < MAX_BODIES) s_bodies[bodyMesh] = b;
        return b;
    }

    std::shared_ptr<GarmentData> LoadGarment(const Host& h, const Config& c, const std::string& mesh, const std::string& bodyMesh, const BodyData& body, MeshFileData* keep)
    {
        const std::string key = mesh + "|" + bodyMesh;
        std::map<std::string, std::shared_ptr<GarmentData> >::iterator it = s_garments.find(key);
        if (it != s_garments.end()) return it->second;
        std::shared_ptr<GarmentData> gd(new GarmentData());
        std::vector<unsigned char> bytes;
        MeshFileData md;
        if (!h.read || h.read(mesh, bytes) != 1 || bytes.empty() || !ParseMeshFile(&bytes[0], bytes.size(), md)) gd->why = "garment file not readable";
        else
        {
            vcloth::LoosenGarment(md, body.sk, c.loose.bodyDist ? body.bodyPos : std::vector<V3>(), c.loose, gd->loose, gd->R);
            gd->ok = true;
            if (keep) *keep = md;
        }
        if (s_garments.size() < MAX_GARMENTS) s_garments[key] = gd;
        return gd;
    }

    // P = W * B^-1 from one bone; false when that bone's matrices can't give it
    bool ModelToWorld(const VrM34& B, const VrM34& W, VrM34& P)
    {
        VrM34 bi; if (!vcloth::Invert(B, bi)) return false;
        P = vcloth::Mul(W, bi);
        for (int i = 0; i < 3; ++i) for (int j = 0; j < 4; ++j) if (!(P.m[i][j] == P.m[i][j]) || fabsf(P.m[i][j]) > 1e9f) return false;
        return true;
    }
}

Cloth::Cloth() : m_lastT(0), m_acc(0), m_haveT(false), m_mismatchLogged(false), m_scaleLogged(false), m_scale(1.0f)
{
    m_who[0] = 0;
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 4; ++j) m_toSim.m[i][j] = i == j ? 1.0f : 0.0f;
}

const vcloth::Body* Cloth::GetBody() const { return m_body && m_body->ok ? &m_body->body : NULL; }

bool Cloth::Build(const Host& h, const Config& c, const char* who, const char* meshName, const char* bodyMesh, int sub, const VrMesh& m, unsigned long long nowMs)
{
    _snprintf_s(m_who, sizeof(m_who), _TRUNCATE, "%s", who ? who : "?");
    char line[600];
    // runaway guard (F52): a per-frame rebuild loop must not turn into a mesh parse + net build every frame
    while (!s_buildTimes.empty() && nowMs - s_buildTimes.front() > 60000ULL) s_buildTimes.pop_front();
    if ((int)s_buildTimes.size() >= c.maxBuildsPerMinute)
    {
        ++s_tot.guardTrips;
        if (nowMs - s_guardLogged > 60000ULL || s_guardLogged == 0)
        {
            s_guardLogged = nowMs ? nowMs : 1;
            _snprintf_s(line, sizeof(line), _TRUNCATE, "vertex cloth: RUNAWAY GUARD - %u garment builds in the last minute (cap %d): '%s' not built (%lld refused so far)",
                        (unsigned)s_buildTimes.size(), c.maxBuildsPerMinute, m_who, s_tot.guardTrips);
            SayErr(h, line);
        }
        return false;
    }
    s_buildTimes.push_back(nowMs);
    const double t0 = NowMs();
    ++s_tot.builds;
    std::shared_ptr<BodyData> body = LoadBody(h, c, bodyMesh ? bodyMesh : "", "");
    if (!body->ok)
    {
        ++s_tot.buildRefused;
        _snprintf_s(line, sizeof(line), _TRUNCATE, "vertex cloth '%s': no usable body for '%s' (%s) - this buffer keeps Kenshi's own shape", m_who, bodyMesh ? bodyMesh : "", body->why.c_str());
        SayErr(h, line); return false;
    }
    m_body = body;
    std::shared_ptr<GarmentData> gd = LoadGarment(h, c, meshName ? meshName : "", bodyMesh ? bodyMesh : "", *body, NULL);
    if (!gd->ok || sub < 0 || sub >= (int)gd->loose.size() || gd->loose[sub].size() != m.n)
    {
        ++s_tot.buildRefused;
        _snprintf_s(line, sizeof(line), _TRUNCATE, "vertex cloth '%s': '%s' submesh %d: %s - off", m_who, meshName ? meshName : "", sub,
                    !gd->ok ? gd->why.c_str() : "the file's submesh does not match the buffer");
        SayErr(h, line); return false;
    }
    std::string why;
    const int parts = m_sim.Build(m, gd->loose[sub], c.sim, why);
    const double ms = NowMs() - t0;
    if (ms > s_tot.buildMsMax) s_tot.buildMsMax = ms;
    const autorig::LooseResult& R = gd->R;
    _snprintf_s(line, sizeof(line), _TRUNCATE,
                "vertex cloth '%s': '%s' submesh %d: %u vertices, %u loose (%d unweighted left out; %u skinned per frame, %u triangles re-shaded), %d particles, %d edges, cell %.2f%s; garment rules: %d strips, %d sheets, rigid item %s, legwear %s, footwear %s; %.1f ms%s%s",
                m_who, meshName ? meshName : "", sub, (unsigned)m.n, (unsigned)m_sim.Active().size(), m_sim.Unweighted(), (unsigned)m_sim.Skinned(), (unsigned)m_sim.Triangles(), parts < 0 ? 0 : parts,
                m_sim.Ok() ? m_sim.Net().Edges() : 0, m_sim.Used().net.cell, m_sim.Count().cellGrown ? " (grown to fit the particle cap)" : "",
                R.danglers, R.sheets, R.rigidItem ? "yes" : "no", R.legwear ? "yes" : "no", R.footwear ? "yes" : "no", ms,
                why.empty() ? "" : " - REFUSED: ", why.c_str());
    if (parts < 0) { ++s_tot.buildRefused; SayErr(h, line); return false; }
    Say(h, line);
    if (parts == 0) return false;   // nothing loose: the buffer keeps Kenshi's shape
    m_haveT = false; m_acc = 0;
    return true;
}

int Cloth::Frame(const Host& h, const Config& c, const VrMesh& m, double simTime, unsigned long long nowMs, const VrM34* bones, const VrM34* worlds, int nb,
                 float windX, float windZ, float windAccel, bool haveGround, float groundY, std::vector<float>& outRest, std::vector<float>& outRestN)
{
    if (nowMs >= s_nextSummary) { if (s_nextSummary) LogSummary(h); s_nextSummary = nowMs + 10000ULL; }
    if (!m_sim.Ok()) return -1;
    const vcloth::Body* body = GetBody();
    if (!body || !bones || !worlds || nb <= 0) { ++s_tot.offs; return -1; }
    ++s_tot.frames;
    // the step: LEAF's game-speed clock (stops while paused, faster at Kenshi's speed-ups)
    float dt = 1.0f / 60.0f;
    if (m_haveT) { const double d = simTime - m_lastT; dt = d > 0 && d < 1e6 ? (float)d : 0.0f; }
    m_lastT = simTime; m_haveT = true;
    if (c.hz > 0.0f && dt > 0.0f)
    {   // VertexClothHz: gather time until a full step is due (frame-rate independent: the solver takes the whole span)
        m_acc += dt;
        if (m_acc < 1.0f / c.hz) { ++s_tot.throttled; return 0; }
        dt = m_acc; m_acc = 0;
    }
    const double t0 = NowMs();
    // model -> world from the copy's own matrices (world = P x bone): P from one bone, checked against another
    int k0 = -1; VrM34 P;
    for (int i = 0; i < nb && k0 < 0; ++i) if (ModelToWorld(bones[i], worlds[i], P)) k0 = i;
    if (k0 < 0) { ++s_tot.badInput; return 0; }
    for (int i = nb - 1; i > k0; --i)
    {
        VrM34 P2; if (!ModelToWorld(bones[i], worlds[i], P2)) continue;
        float d = 0; for (int r = 0; r < 3; ++r) for (int q = 0; q < 4; ++q) { const float e = fabsf(P2.m[r][q] - P.m[r][q]); if (e > d) d = e; }
        if (d > 0.05f)
        {
            ++s_tot.mismatch;
            if (!m_mismatchLogged)
            {
                m_mismatchLogged = true;
                char line[300]; _snprintf_s(line, sizeof(line), _TRUNCATE, "vertex cloth '%s': model->world differs by %.3f between bones %d and %d (world != parent x bone?) - using bone %d", m_who, d, k0, i, k0);
                SayErr(h, line);
            }
        }
        break;
    }
    // the simulation space: P without its scale (model distances, world axes: gravity is -Y, walking carries the cloth)
    const float sc = sqrtf(P.m[0][0] * P.m[0][0] + P.m[1][0] * P.m[1][0] + P.m[2][0] * P.m[2][0]);
    if (!(sc > 1e-4f && sc < 1e4f)) { ++s_tot.badInput; return 0; }
    m_scale = sc;
    VrM34 S = P; for (int r = 0; r < 3; ++r) for (int q = 0; q < 3; ++q) S.m[r][q] /= sc;
    m_toSim = S;
    if (!m_scaleLogged && fabsf(sc - 1.0f) > 0.05f)
    {
        m_scaleLogged = true;
        char line[200]; _snprintf_s(line, sizeof(line), _TRUNCATE, "vertex cloth '%s': the character node is scaled %.3f - simulated at model scale (inertia scaled by 1/%.3f)", m_who, sc, sc);
        Say(h, line);
    }
    // ground: the lower of the given height and the feet (the model origin; indoors the terrain can be ABOVE the floor)
    float gW = groundY; if (!(gW == gW) || gW > S.m[1][3]) gW = S.m[1][3];
    const float gSim = haveGround ? (gW - S.m[1][3]) / sc + S.m[1][3] : -1e9f;
    const float wl = sqrtf(windX * windX + windZ * windZ);
    V3 wind(0, 0, 0);
    if (wl > 1e-4f && windAccel == windAccel && fabsf(windAccel) < 1e5f) wind = V3(windX / wl * windAccel, 0, windZ / wl * windAccel);
    const vcloth::Counters before = m_sim.Count();
    vcloth::Stats st;
    const int r = m_sim.Frame(m, dt, bones, nb, S, *body, wind, gSim, outRest, outRestN, st);
    const vcloth::Counters& after = m_sim.Count();
    s_tot.teleports += after.teleports - before.teleports; s_tot.hitches += after.hitches - before.hitches; s_tot.paused += after.paused - before.paused;
    s_tot.badInput += after.badInput - before.badInput; s_tot.badOutput += after.badOutput - before.badOutput; s_tot.degenerate += after.degenerate - before.degenerate;
    if (r < 0) { ++s_tot.offs; return -1; }
    const double ms = NowMs() - t0;
    if (r > 0)
    {
        ++s_tot.steps; ++s_tot.writes;
        s_tot.msSum += ms; if (ms > s_tot.msMax) s_tot.msMax = ms;
        if (st.maxErr > s_tot.errMax) s_tot.errMax = st.maxErr;
        s_tot.moved += (long long)st.moved; s_tot.active += (long long)st.active;
    }
    return r;
}

const Totals& GetTotals() { return s_tot; }

void ResetAll()
{
    s_bodies.clear(); s_garments.clear(); s_buildTimes.clear();
    s_guardLogged = 0; s_nextSummary = 0; s_tot.Clear(); s_last.Clear();
}

void LogSummary(const Host& h)
{
    const Totals& t = s_tot; const Totals& l = s_last;
    const long long steps = t.steps - l.steps;
    char line[700];
    _snprintf_s(line, sizeof(line), _TRUNCATE,
                "vertex cloth (last 10 s): %lld frames, %lld cloth steps written, %lld throttled (VertexClothHz), %lld off; %.0f%% of loose vertices moved; re-skin error max %.5f units; maths %.3f ms mean / %.3f max per buffer (build max %.1f ms); rules: %ld teleport resets, %ld hitch resets, %ld paused, %ld bad input, %ld bad output, %ld degenerate, %ld model->world mismatches; builds %lld (%lld refused, %lld runaway-guard trips)",
                t.frames - l.frames, steps, t.throttled - l.throttled, t.offs - l.offs,
                (t.active - l.active) > 0 ? 100.0 * (double)(t.moved - l.moved) / (double)(t.active - l.active) : 0.0,
                t.errMax, steps > 0 ? (t.msSum - l.msSum) / steps : 0.0, t.msMax, t.buildMsMax,
                t.teleports - l.teleports, t.hitches - l.hitches, t.paused - l.paused, t.badInput - l.badInput, t.badOutput - l.badOutput, t.degenerate - l.degenerate, t.mismatch - l.mismatch,
                t.builds, t.buildRefused, t.guardTrips);
    Say(h, line);
    s_last = s_tot;
    s_tot.msMax = 0; s_tot.errMax = 0;   // maxima per window
}

}} // namespace leaf::acv
