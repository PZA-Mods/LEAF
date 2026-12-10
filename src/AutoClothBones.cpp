// AutoClothBones.cpp - the BONE route of auto-cloth in game (LEAF 1.0 item 8). Author: PZA. Part of LEAF (GPLv3 or later).
//
// AutoClothRoute=bones (LEAF.ini; needs ClothCopy=1 and ClothCopyMethod=1). The flow, per garment and body skeleton:
//   Gate (main thread, first wear): read the worn .mesh, the skeleton it links, the body .skeleton and .mesh through Ogre's
//     resource system (ChainRig's SafeReadResourceBytes) -> a job for LEAF's worker thread (acb::RunJob: generate or cache
//     hit, write the rig + drive data into <LEAF>\cache\autorig). Generation takes 40-250 ms per garment (tests), so it never
//     runs on the game's frame; the copy waits (the original stays visible) until the rig is ready.
//   Frame (main thread): finished jobs are logged (every rule line), the cache folder is (re)registered as the Ogre resource
//     location of group LEAFAutoRig, and the rig's mesh is checked to be findable.
//   CreateCopy (ChainRig): the copy is made from the rigged mesh; Attach checks the copy's skeleton is the rig's (body bones
//     with the body's handles + the cloth bones by name), copies the worn item's shader custom parameters (F75), makes the
//     driver. Pose (every frame): body skin matrices from the body entity (+0x278, like method 1), cloth matrices from the
//     driver (GridCloth + shape hold / ChainSim, scene space), written into the copy's +0x278; ChainRig then invalidates
//     +0x30C and calls _updateAnimation (F49, F58). Destruction, the deactivate hook (F46) and the 3-frame graveyard (F48)
//     are the garment copies' own.
// Caps: AutoRigMaxRigs jobs per session, 2 jobs in flight, a runaway guard (12 jobs in 10 s = route off for the session),
// AutoRigMaxCopies rigged copies at once, AutoRigCacheMB on the folder. Every rule logs.
#include "AutoClothPlugin.h"
#include "PackLink.h"   // PackMesh: backpacks re-linked to the body skeleton (2026-11-14)
#if defined(_MSC_VER) && (_MSC_VER == 1600)
#include <Windows.h>
#include <process.h>
#include <stdio.h>
#include <string.h>
#include <map>
#include <deque>
#include <ogre/OgrePrerequisites.h>
#include <ogre/OgreEntity.h>
#include <ogre/OgreSubEntity.h>
#include <ogre/OgreOldSkeletonInstance.h>
#include <ogre/OgreOldBone.h>
#include <ogre/OgreResourceGroupManager.h>
#include <ogre/OgreException.h>
#include "Settings.h"
#include "AutoClothBones.h"
#include "AutoClothGame.h"   // JobParams / GameTuning: shared with the LEAF Sandbox's game mode
#include "ClothRecorder.h"   // the cloth flight recorder (ClothRecord=1), replayed by the LEAF Sandbox (ReplayFile=)
#include <ctype.h>

namespace leaf { namespace acbp {

namespace
{
    const char* const GROUP = "LEAFAutoRig";
    ReadFn s_read = NULL; LogFn s_log = NULL, s_err = NULL;
    void Log(const char* fmt, ...)
    {
        char b[900]; va_list a; va_start(a, fmt); _vsnprintf_s(b, sizeof(b), _TRUNCATE, fmt, a); va_end(a);
        char o[960]; _snprintf_s(o, sizeof(o), _TRUNCATE, "auto-cloth bones: %s", b);
        if (s_log) s_log(o);
    }
    void Err(const char* fmt, ...)
    {
        char b[900]; va_list a; va_start(a, fmt); _vsnprintf_s(b, sizeof(b), _TRUNCATE, fmt, a); va_end(a);
        char o[960]; _snprintf_s(o, sizeof(o), _TRUNCATE, "auto-cloth bones: %s", b);
        if (s_err) s_err(o); else if (s_log) s_log(o);
    }

    enum { ST_RUNNING = 0, ST_READY = 1, ST_NONE = 2, ST_WAITING = 3 };
    struct Entry
    {
        int state; std::string id, garment, why, meshRes, stem;
        autorig::Result drive; autorig::Skeleton body;
        acb::Job* job;          // ST_WAITING: built, not started yet
        int copies; bool told;
        // PARA's report (2026-12-10, garments "not recognised ... does not reset itself"): a TRANSIENT refusal (a file not
        // readable yet, the session's rig count, the runaway pause, no worker) used to be final for the session. Now it is
        // tried again after 30 s, at most 3 times (retryAt 0 = a final answer: the rig job's own verdict, a skeleton mismatch).
        unsigned long long retryAt; int tries;
        Entry() : state(ST_WAITING), job(NULL), copies(0), told(false), retryAt(0), tries(0) {}
    };
    std::map<std::string, Entry*> s_entries;
    std::map<std::string, std::vector<unsigned char> > s_fileMemo;   // body skeletons / meshes (one per race), read once
    float s_dt = 0.0f;
    int s_started = 0, s_inFlight = 0, s_live = 0;
    bool s_halted = false, s_regOnce = false, s_groupInit = false;
    unsigned long long s_pauseUntil = 0; int s_pauses = 0;   // runaway guard: a 60 s pause; the 3rd trip halts the session
    unsigned long long s_burstStart = 0; int s_burstCount = 0;
    bool Halted()
    {
        if (s_halted) return true;
        if (!s_pauseUntil) return false;
        if (GetTickCount64() < s_pauseUntil) return true;
        s_pauseUntil = 0;
        return false;
    }
    void Transient(struct Entry& e, const char* why);
    std::string s_dir;

    // ---- the worker thread (one): jobs in, outcomes out
    struct Done { Entry* e; acb::Job* j; acb::Outcome* o; unsigned long code; };
    CRITICAL_SECTION s_cs; bool s_csInit = false;
    HANDLE s_wake = NULL, s_thread = NULL;
    std::deque<std::pair<Entry*, acb::Job*> > s_todo;
    std::vector<Done> s_done;

    void RunOneCpp(const acb::Job& j, acb::Outcome& o)
    {
        try { rigcache::WinFs fs; acb::RunJob(j, fs, o); }
        catch (std::exception& e) { o.state = -1; o.why = std::string("exception: ") + e.what(); }
        catch (...) { o.state = -1; o.why = "unknown exception"; }
    }
    unsigned long RunOne(const acb::Job* j, acb::Outcome* o)
    {
        __try { RunOneCpp(*j, *o); return 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return GetExceptionCode(); }
    }
    unsigned __stdcall Worker(void*)
    {
        for (;;)
        {
            WaitForSingleObject(s_wake, INFINITE);
            for (;;)
            {
                std::pair<Entry*, acb::Job*> w((Entry*)0, (acb::Job*)0);
                EnterCriticalSection(&s_cs);
                if (!s_todo.empty()) { w = s_todo.front(); s_todo.pop_front(); }
                LeaveCriticalSection(&s_cs);
                if (!w.first) break;
                acb::Outcome* o = new acb::Outcome();
                const unsigned long code = RunOne(w.second, o);
                Done d; d.e = w.first; d.j = w.second; d.o = o; d.code = code;
                EnterCriticalSection(&s_cs); s_done.push_back(d); LeaveCriticalSection(&s_cs);
            }
        }
    }
    bool EnsureWorker()
    {
        if (s_thread) return true;
        if (!s_csInit) { InitializeCriticalSection(&s_cs); s_csInit = true; }
        if (!s_wake) s_wake = CreateEventA(NULL, FALSE, FALSE, NULL);
        if (!s_wake) return false;
        s_thread = (HANDLE)_beginthreadex(NULL, 0, &Worker, NULL, 0, NULL);
        if (!s_thread) return false;
        SetThreadPriority(s_thread, THREAD_PRIORITY_BELOW_NORMAL);
        Log("worker thread started (rigs are generated off the game's frame)");
        return true;
    }

    std::string CacheDir()
    {
        if (!s_dir.empty()) return s_dir;
        std::string ini = IniPath();
        const size_t sl = ini.find_last_of("\\/");
        s_dir = (sl == std::string::npos ? std::string() : ini.substr(0, sl + 1)) + "cache\\autorig";
        return s_dir;
    }

    void Transient(Entry& e, const char* why)
    {   // a refusal that may pass later: try again in 30 s (3 tries)
        e.state = ST_NONE; e.why = why;
        e.retryAt = e.tries < 3 ? GetTickCount64() + 30000ULL : 0ULL;
    }
    bool StartJob(Entry& e)
    {
        if (!e.job) { e.state = ST_NONE; e.why = "no job"; return false; }
        if (s_inFlight >= 2) return false;   // waits; Gate tries again next frame
        if (s_started >= g_settings.autoRigMaxRigs)
        {
            Transient(e, "AutoRigMaxRigs reached for this session");
            Log("'%s': not rigged - %d rigs made this session (AutoRigMaxRigs=%d; rigs read from the cache don't count)%s", e.garment.c_str(), s_started, g_settings.autoRigMaxRigs, e.retryAt ? " - asks again in 30 s" : "");
            delete e.job; e.job = NULL; return false;
        }
        const unsigned long long now = GetTickCount64();
        if (now - s_burstStart > 10000) { s_burstStart = now; s_burstCount = 0; }
        if (++s_burstCount > 12)
        {
            // PARA 2026-12-10: a squad loading at once (cache reads included) tripped this and switched the route off for the whole
            // session. Now: a 60 s pause (cache reads are refunded in Collect); only the 3rd trip halts the session.
            ++s_pauses; s_burstCount = 0; s_burstStart = now;
            if (s_pauses >= 3) { s_halted = true; Err("RUNAWAY GUARD: more than 12 new rigs in 10 s for the 3rd time - the bone route is OFF for the rest of the session (garments keep plain copies)"); }
            else { s_pauseUntil = now + 60000ULL; Err("RUNAWAY GUARD: more than 12 new rigs in 10 s - the bone route pauses 60 s (trip %d of 3)", s_pauses); }
            Transient(e, "runaway guard"); delete e.job; e.job = NULL; return false;
        }
        if (!EnsureWorker()) { Transient(e, "worker thread not started"); Err("worker thread could not be started - route off for '%s'", e.garment.c_str()); delete e.job; e.job = NULL; return false; }
        ++s_started; ++s_inFlight;
        e.state = ST_RUNNING;
        EnterCriticalSection(&s_cs); s_todo.push_back(std::make_pair(&e, e.job)); LeaveCriticalSection(&s_cs);
        e.job = NULL;   // the worker owns it now (returned in Done)
        SetEvent(s_wake);
        return true;
    }

    // ---- Ogre: the cache folder as a resource location (re-added for every new rig: Ogre indexes a folder when it is added)
    int RegisterCpp(const std::string& dir, const std::string& mesh, std::string& msg)
    {
        try
        {
            Ogre::ResourceGroupManager& rgm = Ogre::ResourceGroupManager::getSingleton();
            const std::string grp(GROUP), type("FileSystem");
            if (s_regOnce) rgm.removeResourceLocation(dir, grp);
            rgm.addResourceLocation(dir, type, grp, false, true);
            s_regOnce = true;
            if (!s_groupInit) { rgm.initialiseResourceGroup(grp); s_groupInit = true; }
            return rgm.resourceExists(grp, mesh) ? 1 : 2;
        }
        catch (Ogre::Exception& e) { msg = e.getDescription(); return 0; }
        catch (std::exception& e) { msg = e.what(); return 0; }
    }
    int Register(const std::string& dir, const std::string& mesh, std::string& msg)
    {
        __try { return RegisterCpp(dir, mesh, msg); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    void Collect()
    {
        if (!s_csInit) return;
        std::vector<Done> done;
        EnterCriticalSection(&s_cs); done.swap(s_done); LeaveCriticalSection(&s_cs);
        for (size_t i = 0; i < done.size(); ++i)
        {
            Entry& e = *done[i].e; acb::Outcome& o = *done[i].o;
            --s_inFlight;
            if (!done[i].code && o.fromCache)
            {   // a rig read from the cache is cheap: it doesn't count toward AutoRigMaxRigs or the runaway guard (PARA 2026-12-10)
                if (s_started > 0) --s_started;
                if (s_burstCount > 0) --s_burstCount;
            }
            for (size_t k = 0; k < o.log.size() && k < 60; ++k) Log("'%s': %s", e.garment.c_str(), o.log[k].c_str());
            if (done[i].code) { e.state = ST_NONE; e.why = "FAULT in the rig job"; Err("'%s': FAULT 0x%08lX in the rig job - plain copy", e.garment.c_str(), done[i].code); }
            else if (o.state != 1) { e.state = ST_NONE; e.why = o.why; Log("'%s': no rig (%s) - %s", e.garment.c_str(), o.why.c_str(), o.state == 0 ? "the garment keeps its own weights" : "plain copy"); }
            else
            {
                e.drive = o.drive; e.body = o.body; e.meshRes = o.meshRes; e.stem = o.key.stem;
                std::string msg;
                const int r = Register(CacheDir(), e.meshRes, msg);
                if (r == 1)
                {
                    e.state = ST_READY;
                    Log("'%s': rig %s READY (%s; %d cloth bones in %d grids + %d chains, %d body bones; job %.1f ms on the worker: parse %.1f, generate %.1f, write %.1f; %s found in resource group %s)",
                        e.garment.c_str(), e.stem.c_str(), o.fromCache ? "cache HIT" : "generated", (int)e.drive.bones.size(), (int)e.drive.grids.size(), (int)e.drive.chains.size(), e.drive.bodyBones,
                        o.msTotal, o.msParse, o.msGen, o.msWrite, e.meshRes.c_str(), GROUP);
                }
                else { e.state = ST_NONE; e.why = "resource location"; Err("'%s': rig written but %s (%s) - plain copy", e.garment.c_str(), r == 2 ? "Ogre does not find it after registering the folder" : (r < 0 ? "FAULT registering the folder" : "Ogre refused the folder"), msg.c_str()); }
            }
            delete done[i].o; delete done[i].j;
        }
    }

    // ---- names (SEH-safe readers)
    typedef const std::string& (*MeshStrFn)(const void*);
    MeshStrFn s_skelName = NULL;
    bool NamesCpp(Ogre::Entity* src, Ogre::Entity* body, Ogre::OldSkeletonInstance* bodySk, std::string* mesh, std::string* link, std::string* skel, std::string* bodyMesh)
    {
        if (!bodySk || ((mesh || link) && !src)) return false;
        if (mesh) *mesh = src->getMesh()->getName();
        if (skel) *skel = bodySk->getName();
        if (link)
        {
            if (!s_skelName) { HMODULE og = GetModuleHandleA("OgreMain_x64.dll"); if (og) s_skelName = (MeshStrFn)GetProcAddress(og, "?getSkeletonName@Mesh@Ogre@@QEBAAEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@XZ"); }
            *link = s_skelName ? s_skelName(src->getMesh().get()) : std::string();
        }
        if (bodyMesh) *bodyMesh = body ? body->getMesh()->getName() : std::string();
        return true;
    }
    int Names(Ogre::Entity* src, Ogre::Entity* body, Ogre::OldSkeletonInstance* bodySk, std::string* mesh, std::string* link, std::string* skel, std::string* bodyMesh)
    {
        __try { return NamesCpp(src, body, bodySk, mesh, link, skel, bodyMesh) ? 1 : 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }
    bool ReadMemo(const std::string& name, std::vector<unsigned char>& out)
    {
        std::map<std::string, std::vector<unsigned char> >::iterator it = s_fileMemo.find(name);
        if (it != s_fileMemo.end()) { out = it->second; return !out.empty(); }
        std::vector<unsigned char> b;
        if (s_read && s_fileMemo.size() < 64 && s_read(name, b) == 1)   // 16 -> 64 (2026-12-10: one body skeleton + mesh per race; modded races ran past 16 and their garments were never rigged) s_fileMemo[name] = b; else b.clear();
        out = b;
        return !out.empty();
    }

    // ---- cloth flight recorder: dumps are written by one background thread (no file I/O on the game thread)
    struct RecJob { std::string path; std::vector<unsigned char> bytes; };
    CRITICAL_SECTION s_recCs; HANDLE s_recEvent = NULL, s_recThread = NULL; std::vector<RecJob*> s_recQueue; bool s_recInit = false;
    long s_recWritten = 0, s_recFailed = 0, s_recDropped = 0; int s_recActive = 0;
    DWORD WINAPI RecWriter(LPVOID)
    {
        for (;;)
        {
            WaitForSingleObject(s_recEvent, INFINITE);
            for (;;)
            {
                RecJob* j = NULL;
                EnterCriticalSection(&s_recCs); if (!s_recQueue.empty()) { j = s_recQueue.front(); s_recQueue.erase(s_recQueue.begin()); } LeaveCriticalSection(&s_recCs);
                if (!j) break;
                FILE* f = NULL; bool ok = false;
                if (fopen_s(&f, j->path.c_str(), "wb") == 0 && f) { ok = j->bytes.empty() || fwrite(&j->bytes[0], j->bytes.size(), 1, f) == 1; fclose(f); }
                InterlockedIncrement(ok ? &s_recWritten : &s_recFailed);
                delete j;
            }
        }
    }
    std::string RecDir()
    {
        std::string ini = IniPath(); const size_t sl = ini.find_last_of("\\/");
        return (sl == std::string::npos ? std::string() : ini.substr(0, sl + 1)) + "records";
    }
    void RecQueue(RecJob* j)
    {
        if (!s_recInit)
        {
            InitializeCriticalSection(&s_recCs); s_recEvent = CreateEventA(NULL, FALSE, FALSE, NULL);
            s_recThread = s_recEvent ? CreateThread(NULL, 0, RecWriter, NULL, 0, NULL) : NULL; s_recInit = true;
        }
        if (!s_recThread) { delete j; ++s_recDropped; return; }
        EnterCriticalSection(&s_recCs);
        if (s_recQueue.size() >= 16) { LeaveCriticalSection(&s_recCs); delete j; ++s_recDropped; return; }   // cap: never pile up memory
        s_recQueue.push_back(j);
        LeaveCriticalSection(&s_recCs);
        SetEvent(s_recEvent);
    }

    // ---- per-copy state
    struct CopyState
    {
        Entry* e; acb::Driver d; char who[64]; char mesh[96];
        std::vector<autorig::M34> body, out;
        unsigned long long nextLog; long frames, writes, refused; int faults;
        float lastSwing;   // the last 5 s's swing max (model units), -1 before the first report: the window's "Moving now"
        int swayBone; float sway[12]; long swayFrames, swayBad;   // a rigged pack's sway for this frame (Pose), -1 = none
        // flight recorder (ClothRecord=1) + the 5 s inputs line (2026-11-15, parity plan)
        bool rec; rec::Ring ring; float hangLen; acb::Tuning lastT; unsigned long long attachTick, lastDump, nextPeriodic; long dumps, framesSinceDump;
        double inDtSum, inSpeedSum, inWindSum; float inDtMin, inDtMax, inSpeedMax, inWindMax, inScale; long inN, inPaused; V3 lastP; bool haveP;
        long lastPushes, lastSteps;
        float extraBind[acb::MAX_EXTRA_CAPS * 8], extraScene[acb::MAX_EXTRA_CAPS * 7]; int nExtraBind, nExtraScene;   // SetExtra (2026-11-17)
        CopyState() : nExtraBind(0), nExtraScene(0), e(NULL), nextLog(0), frames(0), writes(0), refused(0), faults(0), lastSwing(-1.0f), swayBone(-1), swayFrames(0), swayBad(0),
                      rec(false), hangLen(0), attachTick(0), lastDump(0), nextPeriodic(0), dumps(0), framesSinceDump(0),
                      inDtSum(0), inSpeedSum(0), inWindSum(0), inDtMin(1e9f), inDtMax(0), inSpeedMax(0), inWindMax(0), inScale(1), inN(0), inPaused(0), haveP(false),
                      lastPushes(0), lastSteps(0)
        { who[0] = 0; mesh[0] = 0; for (int i = 0; i < 12; ++i) sway[i] = (i % 5 == 0) ? 1.0f : 0.0f; }
    };

    // dump the ring (the last ClothRecordSeconds) to records\<time>_<who>_<garment>_<reason>.lrec; logs once per dump
    void RecDump(CopyState& s, const char* reason)
    {
        if (!s.rec || !s.ring.count) return;
        RecJob* j = new RecJob();
        rec::Header h; memset(&h, 0, sizeof(h));
        h.magic = rec::MAGIC; h.version = rec::VERSION; h.nb = s.d.BodyBones(); h.nc = s.d.ClothBones(); h.frameBytes = s.ring.frameBytes; h.frameCount = (unsigned int)s.ring.count;
        h.hangLen = s.hangLen; h.tuningN = rec::TuningToArray(s.lastT, h.tuning);
        h.fromAttach = (s.dumps == 0 && s.frames == (long)s.ring.count) ? 1u : 0u;   // the ring never wrapped: it starts at the copy's first frame
        strncpy_s(h.garment, sizeof(h.garment), s.mesh, _TRUNCATE); strncpy_s(h.who, sizeof(h.who), s.who, _TRUNCATE);
        if (s.e) { strncpy_s(h.rigStem, sizeof(h.rigStem), s.e->stem.c_str(), _TRUNCATE); const size_t bar = s.e->id.find('|'); if (bar != std::string::npos) strncpy_s(h.bodySkel, sizeof(h.bodySkel), s.e->id.substr(bar + 1).c_str(), _TRUNCATE); }
        strncpy_s(h.reason, sizeof(h.reason), reason, _TRUNCATE);
        SYSTEMTIME st; GetLocalTime(&st);
        _snprintf_s(h.recorded, sizeof(h.recorded), _TRUNCATE, "%04d-%02d-%02d %02d:%02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        std::vector<unsigned char> frames; s.ring.Snapshot(frames);
        j->bytes.resize(sizeof(h) + frames.size()); memcpy(&j->bytes[0], &h, sizeof(h)); if (!frames.empty()) memcpy(&j->bytes[sizeof(h)], &frames[0], frames.size());
        std::string who(s.who), mesh(s.mesh), rs(reason);
        for (size_t i = 0; i < who.size(); ++i) if (!isalnum((unsigned char)who[i])) who[i] = '_';
        for (size_t i = 0; i < rs.size(); ++i) if (!isalnum((unsigned char)rs[i])) rs[i] = '_';
        const size_t dot = mesh.find_last_of('.'); if (dot != std::string::npos) mesh = mesh.substr(0, dot);
        for (size_t i = 0; i < mesh.size(); ++i) if (!isalnum((unsigned char)mesh[i])) mesh[i] = '_';
        const std::string dir = RecDir(); CreateDirectoryA(dir.c_str(), NULL);
        char name[256]; _snprintf_s(name, sizeof(name), _TRUNCATE, "%04d%02d%02d-%02d%02d%02d_%s_%s_%s.lrec", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, who.substr(0, 24).c_str(), mesh.substr(0, 40).c_str(), rs.substr(0, 20).c_str());
        j->path = dir + "\\" + name;
        ++s.dumps; s.lastDump = GetTickCount64(); s.framesSinceDump = 0;
        Log("'%s' %s: cloth recording dumped (%s): %u frames (%.1f s), %u KB -> records\\%s (written %ld, failed %ld, dropped %ld so far)",
            s.who, s.mesh, reason, h.frameCount, h.frameCount / 60.0, (unsigned)(j->bytes.size() / 1024), name, s_recWritten, s_recFailed, s_recDropped);
        RecQueue(j);
    }

    // F75: the worn item's per-object shader values (water line 1, blood 2 / 3, Visceral Blood 9, terrain 10), so the copy
    // draws exactly like the item. Missing ones are left unset (Ogre throws ItemIdentityException for an unset index).
    typedef const Ogre::Vector4& (*GetCustomFn)(const Ogre::Renderable*, size_t);
    typedef void (*SetCustomFn)(Ogre::Renderable*, size_t, const Ogre::Vector4&);
    int CustomCpp(Ogre::Entity* src, Ogre::Entity* copy, GetCustomFn get, SetCustomFn set)
    {
        static const size_t idx[5] = { 1, 2, 3, 9, 10 };
        int n = 0;
        const unsigned int ns = src->getNumSubEntities(), nc = copy->getNumSubEntities();
        for (unsigned int i = 0; i < ns && i < nc; ++i)
            for (int k = 0; k < 5; ++k)
            {
                try { const Ogre::Vector4 v = get(static_cast<const Ogre::Renderable*>(src->getSubEntity(i)), idx[k]); set(static_cast<Ogre::Renderable*>(copy->getSubEntity(i)), idx[k], v); ++n; }
                catch (Ogre::Exception&) {}
            }
        return n;
    }
    int CopyCustom(Ogre::Entity* src, Ogre::Entity* copy)
    {
        static GetCustomFn get = NULL; static SetCustomFn set = NULL;
        if (!get || !set)
        {
            HMODULE og = GetModuleHandleA("OgreMain_x64.dll");
            if (og) { get = (GetCustomFn)GetProcAddress(og, "?getCustomParameter@Renderable@Ogre@@QEBAAEBVVector4@2@_K@Z"); set = (SetCustomFn)GetProcAddress(og, "?setCustomParameter@Renderable@Ogre@@QEAAX_KAEBVVector4@2@@Z"); }
        }
        if (!get || !set) return -1;
        __try { return CustomCpp(src, copy, get, set); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -2; }
    }

    bool SkelNamesCpp(Ogre::OldSkeletonInstance* sk, std::vector<std::string>& out)
    {
        out.clear();
        const unsigned short n = sk->getNumBones();
        for (unsigned short i = 0; i < n; ++i) out.push_back(sk->getBone(i)->getName());
        return true;
    }
    int SkelNames(Ogre::OldSkeletonInstance* sk, std::vector<std::string>& out)
    {
        if (!sk) return 0;
        __try { return SkelNamesCpp(sk, out) ? 1 : 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    // a general 3x4 (rotation / scale + translation) inverse; false when singular
    bool InvertM34(const autorig::M34& m, autorig::M34& o)
    {
        const float a = m.m[0][0], b = m.m[0][1], c = m.m[0][2], d = m.m[1][0], e = m.m[1][1], f = m.m[1][2], g = m.m[2][0], h = m.m[2][1], k = m.m[2][2];
        const float A = e * k - f * h, B = -(d * k - f * g), C = d * h - e * g;
        const float det = a * A + b * B + c * C;
        if (!(fabsf(det) > 1e-12f) || det != det) return false;
        const float id = 1.0f / det;
        o.m[0][0] = A * id; o.m[0][1] = -(b * k - c * h) * id; o.m[0][2] = (b * f - c * e) * id;
        o.m[1][0] = B * id; o.m[1][1] = (a * k - c * g) * id;  o.m[1][2] = -(a * f - c * d) * id;
        o.m[2][0] = C * id; o.m[2][1] = -(a * h - b * g) * id; o.m[2][2] = (a * e - b * d) * id;
        for (int r = 0; r < 3; ++r) o.m[r][3] = -(o.m[r][0] * m.m[0][3] + o.m[r][1] * m.m[1][3] + o.m[r][2] * m.m[2][3]);
        return true;
    }

    // the raw part (F49 / method 1 offsets: +0x278 bone matrices, +0x280 count; OgreMain build guarded by ChainRig)
    int PoseRaw(CopyState& s, const unsigned char* be, unsigned char* ce, const acb::Xf& x, const V3& wind, const acb::Tuning& t)
    {
        const unsigned short nbBody = *(const unsigned short*)(be + 0x280), nbCopy = *(const unsigned short*)(ce + 0x280);
        const float* src = *(const float* const*)(be + 0x278);
        float* dst = *(float* const*)(ce + 0x278);
        const int nb = s.d.BodyBones(), nc = s.d.ClothBones();
        if (!src || !dst || nbBody != nb || nbCopy != nb + nc) return 1;
        for (int b = 0; b < nb; ++b) acb::FromOgre(src + 16 * b, s.body[b]);
        const bool sway = s.swayBone >= 0 && s.swayBone < nb;
        if (sway)
        {   // a rigged pack: its main bone becomes M * S before the cloth step, so the tassels' link 01 rides the swinging bag
            const autorig::M34 M = s.body[s.swayBone]; autorig::M34 O;
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 4; ++j)
                    O.m[i][j] = M.m[i][0] * s.sway[j] + M.m[i][1] * s.sway[4 + j] + M.m[i][2] * s.sway[8 + j] + (j == 3 ? M.m[i][3] : 0.0f);
            if (acb::FinM(O)) s.body[s.swayBone] = O; else ++s.swayBad;
        }
        {   // extra colliders (SetExtra): a pack's bag on its bone as given; a weapon from scene space onto bone 0 with THIS frame's
            // pose (the driver poses it back with the same matrix, so it lands where it was given)
            acb::ExtraCap ec[acb::MAX_EXTRA_CAPS]; int ne = 0;
            for (int i = 0; i < s.nExtraBind && ne < acb::MAX_EXTRA_CAPS; ++i)
            {
                const float* f = s.extraBind + 8 * i; acb::ExtraCap& e = ec[ne];
                e.bone = (int)f[0]; e.a = V3(f[1], f[2], f[3]); e.b = V3(f[4], f[5], f[6]); e.r = f[7]; ++ne;
            }
            autorig::M34 inv;
            if (s.nExtraScene > 0 && nb > 0 && InvertM34(s.body[0], inv))
                for (int i = 0; i < s.nExtraScene && ne < acb::MAX_EXTRA_CAPS; ++i)
                {
                    const float* f = s.extraScene + 7 * i; acb::ExtraCap& e = ec[ne];
                    e.bone = 0; e.a = inv.Pt(x.From(V3(f[0], f[1], f[2]))); e.b = inv.Pt(x.From(V3(f[3], f[4], f[5]))); e.r = x.s > 0.0f ? f[6] / x.s : f[6]; ++ne;
                }
            s.d.SetExtraCaps(ec, ne);
        }
        if (!s.d.Step(&s.body[0], nb, x, s_dt, wind, t, &s.out[0], nb + nc)) return 2;
        memcpy(dst, src, (size_t)nb * 64);   // the body bones: exactly what the body draws (method 1)
        if (sway) acb::ToOgre(s.body[s.swayBone], dst + 16 * s.swayBone);   // ... except the pack's swung main bone
        for (int c = 0; c < nc; ++c) acb::ToOgre(s.out[nb + c], dst + 16 * (nb + c));
        return 0;
    }
    int SafePoseRaw(CopyState& s, const unsigned char* be, unsigned char* ce, const acb::Xf& x, const V3& wind, const acb::Tuning& t)
    {
        __try { return PoseRaw(s, be, ce, x, wind, t); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }
} // namespace

void SetHost(ReadFn read, LogFn log, LogFn err) { s_read = read; s_log = log; s_err = err; }

void Frame(float dt)
{
    s_dt = dt > 0.0f ? (dt > 0.1f ? 0.1f : dt) : 0.0f;
    Collect();
}

int Gate(Ogre::Entity* src, Ogre::Entity* body, Ogre::OldSkeletonInstance* bodySk, const char* who, int kind, bool forceSheet, int pinMode, bool wrap)
{
    if (!g_settings.autoClothRoute || g_settings.clothCopyMethod != 1 || Halted()) return 0;
    std::string mesh, skel;
    if (Names(src, NULL, bodySk, &mesh, NULL, &skel, NULL) != 1) return 0;
    const std::string id = mesh + "|" + skel;
    std::map<std::string, Entry*>::iterator it = s_entries.find(id);
    Entry* e = it == s_entries.end() ? NULL : it->second;
    const bool retry = e && e->state == ST_NONE && e->retryAt && GetTickCount64() >= e->retryAt;
    if (retry)
    {   // a transient refusal 30 s ago (Transient): build the job again
        ++e->tries; e->retryAt = 0;
        Log("'%s' (%s): asking for a rig again (last time: %s; try %d of 3)", mesh.c_str(), who, e->why.c_str(), e->tries);
    }
    if (!e || retry)
    {
        if (!e)
        {
            if (s_entries.size() >= 256) return 0;
            e = new Entry(); e->id = id; e->garment = mesh;
            s_entries[id] = e;
        }
        std::string link, bodyMesh;
        Names(src, body, bodySk, NULL, &link, NULL, &bodyMesh);
        const double t0 = acb::NowMs();
        acb::Job* j = new acb::Job();
        j->garmentFile = mesh; j->garmentSkelName = link; j->bodySkelName = skel;
        acb::JobParams(g_settings, kind, j->P, forceSheet);   // AutoClothGame.h: the same recipe the sandbox's game mode uses
        // leaf.json "pin" / "wrap" (auto-rig v2, 2026-12-01; RigCache keys them only when set, so other garments' rigs stay as they were)
        if (pinMode >= 1 && pinMode <= 3) j->P.loose.pinMode = pinMode;
        if (wrap) j->P.wrapGrids = true;
        j->cacheDir = CacheDir(); j->cacheCap = (unsigned long long)g_settings.autoRigCacheMB * 1024ULL * 1024ULL;
        const int rm = s_read ? s_read(mesh, j->mesh) : -1;
        if (!link.empty() && _stricmp(link.c_str(), skel.c_str()) != 0 && s_read) s_read(link, j->garmentSkel);
        const bool rs = ReadMemo(skel, j->bodySkel);
        if (!bodyMesh.empty()) ReadMemo(bodyMesh, j->bodyMesh);
        const double ms = acb::NowMs() - t0;
        if (rm != 1 || !rs)
        {
            Transient(*e, rm != 1 ? "garment file not readable" : "body skeleton not readable");
            Log("'%s' (%s): no rig - %s%s", mesh.c_str(), who, e->why.c_str(), e->retryAt ? " (asks again in 30 s)" : "");
            delete j;
        }
        else
        {
            e->job = j; e->state = ST_WAITING;
            Log("'%s' (%s, body skeleton %s, links %s, body mesh %s): first wear - files read in %.1f ms on the game's thread (mesh %u bytes, garment skeleton %u, body skeleton %u, body mesh %u); rig job queued",
                mesh.c_str(), who, skel.c_str(), link.empty() ? "-" : link.c_str(), bodyMesh.empty() ? "-" : bodyMesh.c_str(), ms,
                (unsigned)j->mesh.size(), (unsigned)j->garmentSkel.size(), (unsigned)j->bodySkel.size(), (unsigned)j->bodyMesh.size());
        }
    }
    if (e->state == ST_WAITING) { StartJob(*e); return e->state == ST_NONE ? 0 : 2; }
    if (e->state == ST_RUNNING) return 2;
    if (e->state == ST_READY)
    {
        if (s_live >= g_settings.autoRigMaxCopies)
        {
            if (!e->told) { e->told = true; Log("'%s' (%s): %d rigged copies alive (AutoRigMaxCopies=%d) - plain copy for now", mesh.c_str(), who, s_live, g_settings.autoRigMaxCopies); }
            return 0;
        }
        return 1;
    }
    return 0;
}

std::string RigMesh(Ogre::Entity* src, Ogre::OldSkeletonInstance* bodySk)
{
    if (!g_settings.autoClothRoute || g_settings.clothCopyMethod != 1 || Halted() || s_live >= g_settings.autoRigMaxCopies) return std::string();
    std::string mesh, skel;
    if (Names(src, NULL, bodySk, &mesh, NULL, &skel, NULL) != 1) return std::string();
    std::map<std::string, Entry*>::iterator it = s_entries.find(mesh + "|" + skel);
    return (it != s_entries.end() && it->second->state == ST_READY) ? it->second->meshRes : std::string();
}

void* Attach(Ogre::Entity* src, Ogre::OldSkeletonInstance* bodySk, Ogre::Entity* copy, Ogre::OldSkeletonInstance* copySk, const char* who)
{
    std::string mesh, skel;
    if (Names(src, NULL, bodySk, &mesh, NULL, &skel, NULL) != 1) return NULL;
    std::map<std::string, Entry*>::iterator it = s_entries.find(mesh + "|" + skel);
    if (it == s_entries.end() || it->second->state != ST_READY) return NULL;
    Entry& e = *it->second;
    std::vector<std::string> cn, bn; std::string err;
    const int rc = SkelNames(copySk, cn), rb = SkelNames(bodySk, bn);
    bool ok = rc == 1 && rb == 1 && acb::CheckSkeletonNames(cn, e.drive, err);
    if (ok && (int)bn.size() != e.drive.bodyBones) { ok = false; err = acb::Fmt("the body skeleton has %.0f bones, the rig was made for %.0f", (double)bn.size(), e.drive.bodyBones); }
    for (int i = 0; ok && i < e.drive.bodyBones; ++i) if (cn[i] != bn[i]) { ok = false; err = "body bone " + bn[i] + " has another handle in the copy's skeleton"; }
    CopyState* s = NULL;
    if (ok)
    {
        s = new CopyState();
        if (!s->d.Init(e.drive, &e.body, g_settings.thighRadius, err)) { ok = false; delete s; s = NULL; }
    }
    if (!ok)
    {
        e.state = ST_NONE; e.why = "skeleton check";   // never retried this session (no rebuild loop)
        Err("'%s' (%s): rig %s NOT used - %s%s - no copy for this outfit, Kenshi draws the garment as usual", mesh.c_str(), who, e.stem.c_str(), rc != 1 || rb != 1 ? "FAULT reading skeleton names" : "", err.c_str());
        return NULL;
    }
    s->e = &e;
    strncpy_s(s->who, sizeof(s->who), who ? who : "?", _TRUNCATE);
    strncpy_s(s->mesh, sizeof(s->mesh), mesh.c_str(), _TRUNCATE);
    s->body.resize(e.drive.bodyBones); s->out.resize(e.drive.bodyBones + e.drive.bones.size());
    s->attachTick = GetTickCount64(); s->hangLen = rec::HangLength(e.drive);
    if (g_settings.clothRecord && s_recActive < g_settings.clothRecordMax && (!e.drive.grids.empty() || !e.drive.chains.empty()))   // packs (chains only) too, 2026-11-15
    {
        s->rec = true; ++s_recActive;
        s->ring.Init(rec::FrameBytes(e.drive.bodyBones, (int)e.drive.bones.size()), g_settings.clothRecordSeconds * 60);
        s->nextPeriodic = g_settings.clothRecordEvery > 0 ? s->attachTick + (unsigned long long)g_settings.clothRecordEvery * 1000ULL : 0;
        Log("'%s' %s: cloth recorder ON (%d s ring, %u bytes a frame, %u KB; dumps: guard trips%s; %d of %d copies recorded)", who, mesh.c_str(), g_settings.clothRecordSeconds,
            s->ring.frameBytes, (unsigned)(s->ring.buf.size() / 1024), g_settings.clothRecordEvery > 0 ? acb::Fmt(" + every %.0f s", (double)g_settings.clothRecordEvery).c_str() : "", s_recActive, g_settings.clothRecordMax);
    }
    const int cp = CopyCustom(src, copy);
    ++s_live; ++e.copies;
    Log("route '%s' %s: BONES - rig %s, %d cloth bones (%d grids, %d chains), skeleton checked (%d body + %d cloth bones, body handles equal), %d collider capsules, shader custom parameters copied from the worn item: %d%s; %d rigged copies alive",
        who, mesh.c_str(), e.stem.c_str(), (int)e.drive.bones.size(), (int)e.drive.grids.size(), (int)e.drive.chains.size(), e.drive.bodyBones, (int)e.drive.bones.size(),
        s->d.Colliders(), cp < 0 ? 0 : cp, cp == -1 ? " (setCustomParameter not exported)" : (cp == -2 ? " (FAULT)" : ""), s_live);
    return s;
}

int Pose(void* state, Ogre::Entity* body, Ogre::Entity* copy, const float* pos3, const float* quat4, float scale, const float* wind3, const char* who, int armourClass, int armourMaterial,
         int swayBone, const float* swayS, int kind, bool cloakSheet)
{
    const bool pack = kind == acb::KIND_PACK;
    CopyState* s = (CopyState*)state;
    if (!s || !body || !copy || s->faults > 3) return -1;
    acb::Xf x; x.p = V3(pos3[0], pos3[1], pos3[2]); x.q = autorig::Quat(quat4[0], quat4[1], quat4[2], quat4[3]); x.s = scale;
    const V3 wind(wind3[0], wind3[1], wind3[2]);
    // the bone route's own feel (AutoClothTuning.h: the user's sandbox Dustcoat) x Liveliness x the armour class; one recipe,
    // shared with the LEAF Sandbox's game mode (AutoClothGame.h)
    acb::ClassFeel cf;
    const acb::Tuning t = acb::GameTuning(g_settings, armourClass, armourMaterial, kind, &cf, cloakSheet);
    s->swayBone = -1;
    if (swayBone >= 0 && swayS)
    {
        bool ok = true;
        for (int i = 0; i < 12; ++i) { if (!(swayS[i] == swayS[i] && fabsf(swayS[i]) < 1e6f)) ok = false; s->sway[i] = swayS[i]; }
        if (ok) { s->swayBone = swayBone; ++s->swayFrames; } else ++s->swayBad;
    }
    const int r = SafePoseRaw(*s, (const unsigned char*)body, (unsigned char*)copy, x, wind, t);
    ++s->frames;
    s->lastT = t;
    {   // the driver's inputs, summarised every 5 s (parity: what the sandbox has to reproduce)
        ++s->inN; s->inScale = scale;
        if (s_dt <= 0.0f) ++s->inPaused;
        else
        {
            s->inDtSum += s_dt; if (s_dt < s->inDtMin) s->inDtMin = s_dt; if (s_dt > s->inDtMax) s->inDtMax = s_dt;
            if (s->haveP) { const float sp = Len(x.p - s->lastP) / s_dt; if (sp == sp && sp < 1e6f) { s->inSpeedSum += sp; if (sp > s->inSpeedMax) s->inSpeedMax = sp; } }
        }
        s->lastP = x.p; s->haveP = true;
        const float wm = Len(wind); if (wm == wm) { s->inWindSum += wm; if (wm > s->inWindMax) s->inWindMax = wm; }
    }
    if (s->rec)
    {
        rec::PackFrame(s->ring.Next(), s->d.BodyBones(), s->d.ClothBones(), (float)((GetTickCount64() - s->attachTick) / 1000.0), s_dt, x, wind, s->d.n, r, s->swayBone >= 0, &s->body[0], s->d.BonesModel());
        ++s->framesSinceDump;
        if (s->nextPeriodic && GetTickCount64() >= s->nextPeriodic)
        {
            RecDump(*s, "periodic");
            s->nextPeriodic = GetTickCount64() + (unsigned long long)g_settings.clothRecordEvery * 1000ULL;
        }
    }
    if (r == 0) ++s->writes;
    else
    {
        ++s->refused;
        if (r < 0) ++s->faults;
        if (s->refused <= 5) Err("'%s' %s: pose %s - %s", who, s->mesh, r < 0 ? "FAULT" : (r == 1 ? "matrix counts do not match the rig" : "driver refused the body matrices"),
                                 s->faults > 3 ? "route off for this copy (original matrices kept)" : "this frame keeps the last matrices");
    }
    const unsigned long long now = GetTickCount64();
    if (now >= s->nextLog)
    {
        const bool first = s->nextLog == 0;
        s->nextLog = now + 5000;
        if (first)
            Log("'%s' %s: feel for armour class %s (class %d, material %d): gravity %.1f (x%.2f weight, x%.2f class, Liveliness x%.2f), drag %.3f (%.0f%% against the body) + air %.4f, stretch %.2f, hold %.2f (mode %d), strip swing cap %.0f deg%s",
                who, s->mesh, cf.name, armourClass, armourMaterial, t.gravity, g_settings.autoRigWeight, cf.weightMul, g_settings.liveWeight, t.drag, t.relDrag * 100.0f, t.airDrag, t.maxStretch, t.hold, t.holdMode, t.chainMaxDeg,
                pack ? (s->swayBone >= 0 ? "; pack: the tassels hang from the swinging bag" : "; pack: NO sway this frame (the tassels hang from the still bag)") : "");
        else
        {
            const acb::Counters& n = s->d.n;
            Log("'%s' %s (5 s): %ld frames written / %ld refused; solver steps %ld, paused %ld; swing max %.2f model units; resets jump %ld / NaN %ld; capsule pushes %ld, shape-hold steps %ld, ground hits %ld, tether clamps %ld, strip swing caps %ld, body-relative drag substeps %ld, flutter substeps %ld (wind-driven %ld); non-finite %ld, rest fallbacks %ld; pack sway frames %ld (bad %ld); drive %.3f ms mean / %.3f max",
                who, s->mesh, s->writes, s->refused, n.steps, n.paused, n.swingMax, n.resetsJump, n.resetsNaN, n.capPushes, n.holdSteps, n.groundHits, n.tetherClamps, n.chainCaps, n.dragFrameSteps, n.flutterSteps, n.windFlutterSteps,
                n.nonFinite, n.restFallback, s->swayFrames, s->swayBad, n.frames ? n.msSum / n.frames : 0.0, n.msMax);
            {   // 2026-11-15: which body capsule pushes the cloth (MakeBodyCaps order; a capsule a race lacks shifts the rest), and the lift limit
                static const char* const capName[] = { "chest", "neck", "hips", "belly", "L thigh", "R thigh", "L calf", "R calf", "L upper arm", "R upper arm", "L forearm", "R forearm" };
                std::string pb; char t1[48];
                for (int k = 0; k < 12 && k < acb::MAX_BODY_CAPS; ++k) { _snprintf_s(t1, sizeof(t1), _TRUNCATE, "%s%s %ld", k ? ", " : "", capName[k], n.pushByCap[k]); pb += t1; }
                Log("'%s' %s (5 s): pushes by body part: %s | lift limit holds %ld, lift cap holds %ld, tassel links inside the bag %ld (bag colliders %d) | seam links %ld pairs, %ld pulls, worst stretch x%.2f", who, s->mesh, pb.c_str(), n.liftClamps, n.liftCapHolds, n.bagInside, (int)s->d.Rig().bagCaps.size(), n.seamPairs, n.seamPulls, n.seamStretchMax);
                s->d.n.bagInside = 0; s->d.n.seamPulls = 0; s->d.n.seamStretchMax = 0;
                for (int k = 0; k < acb::MAX_BODY_CAPS; ++k) s->d.n.pushByCap[k] = 0;
            }
            {   // 2026-11-15 (parity): the inputs the driver got in this window, and the guard trip (it logs even with the recorder off)
                const long steps = n.steps - s->lastSteps, pushes = n.capPushes - s->lastPushes, moving = s->inN - s->inPaused;
                const double pps = steps > 0 ? (double)pushes / steps : 0.0;
                Log("'%s' %s (5 s): inputs: dt mean %.4f min %.4f max %.4f s, paused %ld of %ld frames; copy node speed mean %.1f max %.1f units/s, scale %.3f; wind push mean %.1f max %.1f; pushes per solver step %.1f (%ld / %ld); hang length %.2f",
                    who, s->mesh, moving > 0 ? s->inDtSum / moving : 0.0, s->inDtMin < 1e8f ? s->inDtMin : 0.0f, s->inDtMax, s->inPaused, s->inN, moving > 1 ? s->inSpeedSum / (moving - 1) : 0.0, s->inSpeedMax, s->inScale,
                    s->inN ? s->inWindSum / s->inN : 0.0, s->inWindMax, pps, pushes, steps, s->hangLen);
                const bool tripSwing = s->hangLen > 0.0f && n.swingMax > 1.3f * s->hangLen, tripPush = pps > 60.0;
                if (tripSwing || tripPush)
                {
                    Log("'%s' %s: cloth GUARD TRIP (5 s): %s%s%s", who, s->mesh, tripSwing ? acb::Fmt("swing %.2f > 1.3 x hang %.2f", n.swingMax, s->hangLen).c_str() : "", tripSwing && tripPush ? "; " : "",
                        tripPush ? acb::Fmt("%.1f pushes per solver step", pps).c_str() : "");
                    if (s->rec && (s->lastDump == 0 || GetTickCount64() - s->lastDump > 60000ULL)) RecDump(*s, tripSwing ? "guard swing" : "guard pushes");
                }
                s->lastSteps = n.steps; s->lastPushes = n.capPushes;
                s->inN = 0; s->inPaused = 0; s->inDtSum = 0; s->inDtMin = 1e9f; s->inDtMax = 0; s->inSpeedSum = 0; s->inSpeedMax = 0; s->inWindSum = 0; s->inWindMax = 0;
            }
            s->d.n.chainCaps = 0; s->swayFrames = 0; s->swayBad = 0;
            s->lastSwing = s->d.n.swingMax;
            s->d.n.swingMax = 0; s->d.n.msMax = 0;
        }
    }
    return r == 0 ? 0 : -1;
}

void SetExtra(void* state, const float* bind, int nBind, const float* scene, int nScene)
{
    CopyState* s = (CopyState*)state;
    if (!s) return;
    s->nExtraBind = 0; s->nExtraScene = 0;
    for (int i = 0; bind && i < nBind && s->nExtraBind < acb::MAX_EXTRA_CAPS; ++i) { memcpy(s->extraBind + 8 * s->nExtraBind, bind + 8 * i, 8 * sizeof(float)); ++s->nExtraBind; }
    for (int i = 0; scene && i < nScene && s->nExtraBind + s->nExtraScene < acb::MAX_EXTRA_CAPS; ++i) { memcpy(s->extraScene + 7 * s->nExtraScene, scene + 7 * i, 7 * sizeof(float)); ++s->nExtraScene; }
}

void Release(void* state, const char* who)
{
    CopyState* s = (CopyState*)state;
    if (!s) return;
    if (s_live > 0) --s_live;
    if (s->e && s->e->copies > 0) --s->e->copies;
    if (s->rec)
    {
        if (g_settings.clothRecordEvery > 0 && s->framesSinceDump > 0) RecDump(*s, "release");
        if (s_recActive > 0) --s_recActive;
    }
    Log("'%s' %s: rigged copy released after %ld frames (%d rigged copies alive)", who ? who : s->who, s->mesh, s->frames, s_live);
    delete s;
}

bool WillRetry(Ogre::Entity* src, Ogre::OldSkeletonInstance* bodySk)
{
    std::string mesh, skel;
    if (Names(src, NULL, bodySk, &mesh, NULL, &skel, NULL) != 1) return false;
    std::map<std::string, Entry*>::iterator it = s_entries.find(mesh + "|" + skel);
    return it != s_entries.end() && it->second->state == ST_NONE && it->second->retryAt != 0;
}

bool Current(bool rigged, const char* mesh, Ogre::OldSkeletonInstance* bodySk)
{
    const bool on = g_settings.autoClothRoute && g_settings.clothCopyMethod == 1 && !Halted();
    if (rigged) return on;
    if (!on || !mesh || s_live >= g_settings.autoRigMaxCopies) return true;
    std::string skel;
    if (Names(NULL, NULL, bodySk, NULL, NULL, &skel, NULL) != 1) return true;
    std::map<std::string, Entry*>::iterator it = s_entries.find(std::string(mesh) + "|" + skel);
    if (it != s_entries.end() && it->second->state == ST_NONE && it->second->retryAt && GetTickCount64() >= it->second->retryAt) return false;   // its rig is due to be asked again (PARA 2026-12-10)
    return !(it != s_entries.end() && it->second->state == ST_READY);   // a plain copy whose rig just became ready: rebuild once
}

void Refuse(Ogre::Entity* src, Ogre::OldSkeletonInstance* bodySk, const char* why)
{
    std::string mesh, skel;
    if (Names(src, NULL, bodySk, &mesh, NULL, &skel, NULL) != 1) return;
    std::map<std::string, Entry*>::iterator it = s_entries.find(mesh + "|" + skel);
    if (it == s_entries.end()) return;
    it->second->state = ST_NONE; it->second->why = why ? why : "refused";
    Err("'%s': rig %s NOT used - %s (the garment keeps a plain copy this session)", mesh.c_str(), it->second->stem.c_str(), it->second->why.c_str());
}

std::string Note(Ogre::Entity* src, Ogre::OldSkeletonInstance* bodySk)
{
    if (!g_settings.autoClothRoute) return "AutoClothRoute off";
    if (g_settings.clothCopyMethod != 1) return "bone route needs ClothCopyMethod=1";
    if (s_halted) return "bone route halted by the runaway guard";
    if (Halted()) return "bone route paused 60 s by the runaway guard";
    std::string mesh, skel;
    if (Names(src, NULL, bodySk, &mesh, NULL, &skel, NULL) != 1) return "names unreadable";
    std::map<std::string, Entry*>::iterator it = s_entries.find(mesh + "|" + skel);
    if (it == s_entries.end()) return "no rig requested";
    const Entry& e = *it->second;
    if (e.state == ST_READY) return s_live >= g_settings.autoRigMaxCopies ? "rig ready, AutoRigMaxCopies reached" : "rig ready";
    if (e.state == ST_RUNNING || e.state == ST_WAITING) return "rig being made";
    return "no rig: " + e.why;
}

float LastSwing(void* state) { const CopyState* s = (const CopyState*)state; return s ? s->lastSwing : -1.0f; }

// PackSway (PackLink.h): a worn mesh that links no skeleton (Kenshi's backpacks) re-written to link the body's skeleton,
// stored in the cache folder and registered like a rig. Main thread, once per mesh + skeleton per session (a failure is
// remembered and not retried). Returns the resource name, or "" (why in the log).
std::string PackMesh(Ogre::Entity* src, Ogre::OldSkeletonInstance* bodySk, const char* who)
{
    static std::map<std::string, std::string> s_packs;   // mesh|skeleton -> resource name ("" = failed)
    if (!src || !bodySk) return std::string();
    const std::string mesh = src->getMesh()->getName(), skel = bodySk->getName();
    const std::string key = mesh + "|" + skel;
    std::map<std::string, std::string>::iterator it = s_packs.find(key);
    if (it != s_packs.end()) return it->second;
    std::string& res = s_packs[key];
    if (s_packs.size() > 64) { Log("pack '%s': %s not re-linked - 64 pack meshes this session", who, mesh.c_str()); return res; }
    std::vector<unsigned char> bytes, out; std::string err;
    if (!s_read || s_read(mesh, bytes) != 1 || bytes.empty()) { Err("pack '%s': %s unreadable - the pack follows the body", who, mesh.c_str()); return res; }
    if (!packlink::Relink(&bytes[0], bytes.size(), skel, out, err)) { Log("pack '%s': %s not re-linked (%s) - the pack follows the body", who, mesh.c_str(), err.c_str()); return res; }
    const std::string name = packlink::CacheName(mesh, skel, packlink::Hash(&bytes[0], bytes.size()));
    const std::string dir = CacheDir(), path = dir + "\\" + name;
    { const std::string up = dir.substr(0, dir.find_last_of('\\')); CreateDirectoryA(up.c_str(), NULL); CreateDirectoryA(dir.c_str(), NULL); }
    if (GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES && !WriteFileAtomic(path.c_str(), out, err))
    { Err("pack '%s': cannot write %s (%s) - the pack follows the body", who, path.c_str(), err.c_str()); return res; }
    std::string msg;
    const int r = Register(dir, name, msg);
    if (r != 1) { Err("pack '%s': %s written but %s (%s) - the pack follows the body", who, name.c_str(), r == 2 ? "Ogre does not find it" : (r < 0 ? "FAULT registering the folder" : "Ogre refused the folder"), msg.c_str()); return res; }
    res = name;
    Log("pack '%s': %s re-linked to %s as %s (%u bytes; nothing else changed)", who, mesh.c_str(), skel.c_str(), name.c_str(), (unsigned)out.size());
    return res;
}

}} // namespace leaf::acbp

#else  // not VS2010: Kenshi's std::string layout does not match, the route is compiled out (like ChainRig.cpp)
namespace leaf { namespace acbp {
void SetHost(ReadFn, LogFn, LogFn) {}
void Frame(float) {}
int  Gate(Ogre::Entity*, Ogre::Entity*, Ogre::OldSkeletonInstance*, const char*, int, bool, int, bool) { return 0; }
std::string RigMesh(Ogre::Entity*, Ogre::OldSkeletonInstance*) { return std::string(); }
void* Attach(Ogre::Entity*, Ogre::OldSkeletonInstance*, Ogre::Entity*, Ogre::OldSkeletonInstance*, const char*) { return 0; }
int  Pose(void*, Ogre::Entity*, Ogre::Entity*, const float*, const float*, float, const float*, const char*, int, int, int, const float*, int, bool) { return -1; }
void Release(void*, const char*) {}
void SetExtra(void*, const float*, int, const float*, int) {}
bool Current(bool, const char*, Ogre::OldSkeletonInstance*) { return true; }
bool WillRetry(Ogre::Entity*, Ogre::OldSkeletonInstance*) { return false; }
void Refuse(Ogre::Entity*, Ogre::OldSkeletonInstance*, const char*) {}
std::string Note(Ogre::Entity*, Ogre::OldSkeletonInstance*) { return "bone route compiled out (not a v100 build)"; }
std::string PackMesh(Ogre::Entity*, Ogre::OldSkeletonInstance*, const char*) { return std::string(); }
float LastSwing(void*) { return -1.0f; }
}}
#endif
