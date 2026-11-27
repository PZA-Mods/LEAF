// FaultLog.h - LEAF's crash-stage log (author PZA, GPLv3 or later).
//
// When a hard fault (access violation, illegal instruction, divide by zero, ...) happens on any thread
// while LEAF is on the stack or inside a labelled stage, one entry goes to LEAF-faults.log next to
// LEAF.dll: time, thread, LEAF's stage label, the fault address and a stack as module + RVA.
// An abort() (Ogre's animation-thread abort, F34) is logged the same way.
//
// It only WATCHES: the handler always returns EXCEPTION_CONTINUE_SEARCH, so LEAF's own __try guards,
// Kenshi and RE_Kenshi's crash report behave exactly as before. Entries are "first chance": a fault
// that a guard catches is logged too (that is useful: it is a fault LEAF is hiding).
// Idea from the Project Cars study (F124); written from scratch.
//
// Safety inside the handler: no heap, no CRT printf, no Ogre/Kenshi calls; stack buffers, Win32 file
// calls, module names from a cache filled outside the handler (never the loader lock), a re-entry
// guard per thread and __try around the stack walk. Caps: FaultLogMax entries per
// session, the same fault address logged once (later repeats only counted), file rotated past 512 KB.
#pragma once
#include <windows.h>

namespace leaf
{
    // The label LEAF puts on the thread while it does risky work (a string literal; never freed).
    extern __declspec(thread) const char* t_faultStage;
    extern __declspec(thread) int         t_faultDetail;   // e.g. the rig index, -1 = none

    // Scope label. Not usable inside a function that has __try (C2712): use FaultStageEnter / Leave there.
    class FaultStage
    {
        const char* m_prev; int m_prevDetail;
        FaultStage(const FaultStage&); FaultStage& operator=(const FaultStage&);
    public:
        explicit FaultStage(const char* stage, int detail = -1) : m_prev(t_faultStage), m_prevDetail(t_faultDetail)
        { t_faultStage = stage; t_faultDetail = detail; }
        ~FaultStage() { t_faultStage = m_prev; t_faultDetail = m_prevDetail; }
    };
    inline const char* FaultStageEnter(const char* stage) { const char* p = t_faultStage; t_faultStage = stage; return p; }
    inline void        FaultStageLeave(const char* prev)  { t_faultStage = prev; }

    struct FaultLogCounts
    {
        long logged;     // entries written this session
        long repeats;    // same fault address again (counted, not written)
        long dropped;    // past the cap
        long aborts;     // abort() calls seen
        long ignored;    // hard faults with no LEAF frame and no label (not ours; not written)
        const char* lastStage;   // label of the newest LEAF entry (literal or "(none)")
        unsigned long lastCode;
    };

    // own: the module whose frames count as "LEAF" (LEAF.dll; the test passes its exe).
    // logPath: full path of the log. maxEntries: per session (1..1000). header: first line of the session.
    // catchAbort: also log abort() (chains to the previous SIGABRT handler afterwards).
    bool FaultLog_Install(HMODULE own, const wchar_t* logPath, int maxEntries, const char* header, bool catchAbort);
    void FaultLog_Remove();                 // tests only; LEAF keeps it for the whole session
    void FaultLog_RefreshModules();         // main thread, now and then: module names for the stacks (cheap when nothing changed)
    void FaultLog_SetEnabled(bool on);      // FaultLog=0 in LEAF.ini stops new entries (live)
    FaultLogCounts FaultLog_Counts();
    const wchar_t* FaultLog_Path();
}

// One label per scope: LEAF_STAGE("cape step") or LEAF_STAGE2("rig update", i).
#define LEAF_STAGE_CAT2(a, b) a##b
#define LEAF_STAGE_CAT(a, b) LEAF_STAGE_CAT2(a, b)
#define LEAF_STAGE(s)       ::leaf::FaultStage LEAF_STAGE_CAT(leafStage_, __LINE__)(s)
#define LEAF_STAGE2(s, d)   ::leaf::FaultStage LEAF_STAGE_CAT(leafStage_, __LINE__)(s, (int)(d))
