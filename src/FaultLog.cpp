// FaultLog.cpp - see FaultLog.h (author PZA, GPLv3 or later).
#include "FaultLog.h"
#include <signal.h>

namespace leaf
{
    __declspec(thread) const char* t_faultStage = 0;
    __declspec(thread) int         t_faultDetail = -1;

    namespace
    {
        __declspec(thread) int t_inHandler = 0;

        typedef PVOID (NTAPI *PcToHeaderFn)(PVOID pc, PVOID* base);
        typedef void (__cdecl *SigFn)(int);

        PVOID          s_veh = 0;
        PcToHeaderFn   s_pcToHeader = 0;
        DWORD64        s_ownLo = 0, s_ownHi = 0;
        wchar_t        s_path[MAX_PATH * 2] = { 0 };
        volatile LONG  s_enabled = 1;
        volatile LONG  s_lock = 0;
        long           s_max = 20;
        volatile LONG  s_logged = 0, s_repeats = 0, s_dropped = 0, s_aborts = 0, s_ignored = 0;
        const char* volatile s_lastStage = "(none)";
        volatile unsigned long s_lastCode = 0;
        SigFn          s_prevAbort = 0;
        bool           s_abortOn = false;

        const int DEDUP = 64;
        DWORD64 s_seenPc[DEDUP];
        int     s_seenN = 0;

        // ---- a tiny formatter on a stack buffer (no CRT, no heap)
        struct Out
        {
            char d[4096]; int n;
            Out() : n(0) { d[0] = 0; }
            void C(char c) { if (n < (int)sizeof(d) - 1) { d[n++] = c; d[n] = 0; } }
            void S(const char* s) { if (!s) s = "(null)"; for (int i = 0; s[i] && i < 200; ++i) C(s[i]); }
            void U(unsigned long long v, int minDigits = 1)
            { char t[24]; int k = 0; do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v && k < 24); while (k < minDigits && k < 24) t[k++] = '0'; while (k) C(t[--k]); }
            void I(long long v) { if (v < 0) { C('-'); U((unsigned long long)(-v)); } else U((unsigned long long)v); }
            void H(unsigned long long v, int digits = 16)
            { static const char* hx = "0123456789ABCDEF"; C('0'); C('x'); for (int i = digits - 1; i >= 0; --i) C(hx[(v >> (i * 4)) & 0xF]); }
            void W(const wchar_t* w) { for (int i = 0; w[i] && i < 120; ++i) C(w[i] < 128 && w[i] >= 32 ? (char)w[i] : '?'); }
        };

        bool Lock()
        {
            for (int i = 0; i < 4000; ++i)
            {
                if (InterlockedCompareExchange(&s_lock, 1, 0) == 0) return true;
                if (i > 50) Sleep(0);
            }
            return false;   // another thread is stuck writing: skip rather than hang this one
        }
        void Unlock() { InterlockedExchange(&s_lock, 0); }

        void Append(const Out& o)
        {
            HANDLE f = CreateFileW(s_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
            if (f == INVALID_HANDLE_VALUE) return;
            DWORD w = 0; WriteFile(f, o.d, (DWORD)o.n, &w, 0);
            CloseHandle(f);
        }

        bool Ours(DWORD64 pc) { return pc >= s_ownLo && pc < s_ownHi; }

        // ---- module names, cached OUTSIDE the handler. GetModuleFileNameW takes the loader lock; called from inside a
        // fault it could wait on a thread that waits on us (a hang caused by a logger that must only watch).
        // Two buffers: the refresh (main thread, every 2 s when the module count changed) fills the idle one, then flips.
        struct ModName { DWORD64 base; char name[48]; };
        const int MAXMODS = 512;
        ModName       s_mods[2][MAXMODS];
        volatile LONG s_modN[2] = { 0, 0 };
        volatile LONG s_modCur = 0;
        DWORD         s_modCount = 0;   // module count at the last refresh (main thread only)

        void Refresh()
        {
            typedef BOOL (WINAPI *EnumFn)(HANDLE, HMODULE*, DWORD, LPDWORD);
            static EnumFn en = (EnumFn)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "K32EnumProcessModules");
            if (!en) return;
            HMODULE mods[MAXMODS]; DWORD bytes = 0;
            if (!en(GetCurrentProcess(), mods, sizeof(mods), &bytes)) return;
            DWORD n = bytes / sizeof(HMODULE); if (n > (DWORD)MAXMODS) n = MAXMODS;
            if (n == s_modCount && s_modN[s_modCur] > 0) return;   // nothing loaded or unloaded since
            const LONG idle = 1 - s_modCur;
            int k = 0;
            for (DWORD i = 0; i < n; ++i)
            {
                wchar_t full[MAX_PATH]; const DWORD len = GetModuleFileNameW(mods[i], full, MAX_PATH);
                if (!len || len >= MAX_PATH) continue;
                const wchar_t* f = full; for (const wchar_t* p = full; *p; ++p) if (*p == L'\\' || *p == L'/') f = p + 1;
                ModName& m = s_mods[idle][k++];
                m.base = (DWORD64)mods[i];
                int j = 0; for (; f[j] && j < (int)sizeof(m.name) - 1; ++j) m.name[j] = (f[j] < 128 && f[j] >= 32) ? (char)f[j] : '?';
                m.name[j] = 0;
            }
            InterlockedExchange(&s_modN[idle], k);
            InterlockedExchange(&s_modCur, idle);
            s_modCount = n;
        }

        // module file name of pc (just the file part) and its base; never takes the loader lock
        void Module(DWORD64 pc, Out& o, DWORD64& base)
        {
            PVOID b = 0;
            if (s_pcToHeader) s_pcToHeader((PVOID)pc, &b);
            base = (DWORD64)b;
            if (!b) { o.S("?"); return; }
            const LONG cur = s_modCur; const LONG n = s_modN[cur];
            for (LONG i = 0; i < n && i < MAXMODS; ++i) if (s_mods[cur][i].base == base) { o.S(s_mods[cur][i].name); return; }
            o.S("module@"); o.H(base);   // loaded after the last refresh: base only
        }

        // walk the faulting thread's stack from its context (x64 unwind data); returns the frame count
        int WalkInner(CONTEXT* c, DWORD64* pcs, int max)
        {
            int n = 0;
            while (n < max)
            {
                const DWORD64 pc = c->Rip;
                if (!pc) break;
                pcs[n++] = pc;
                DWORD64 base = 0;
                PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(pc, &base, 0);
                if (fn)
                {
                    PVOID hd = 0; DWORD64 est = 0;
                    RtlVirtualUnwind(0 /* UNW_FLAG_NHANDLER */, base, pc, fn, c, &hd, &est, 0);
                }
                else
                {   // a leaf function: the return address is on top of the stack
                    if (!c->Rsp) break;
                    c->Rip = *(const DWORD64*)c->Rsp;
                    c->Rsp += 8;
                }
                if (c->Rip == pc) break;
            }
            return n;
        }
        int Walk(CONTEXT* c, DWORD64* pcs, int max)
        {
            int n = 0;
            __try { n = WalkInner(c, pcs, max); }
            __except (EXCEPTION_EXECUTE_HANDLER) { /* a broken stack: keep what we have */ }
            return n;
        }

        bool HardFault(DWORD code)
        {
            switch (code)
            {
            case EXCEPTION_ACCESS_VIOLATION: case EXCEPTION_ILLEGAL_INSTRUCTION: case EXCEPTION_PRIV_INSTRUCTION:
            case EXCEPTION_INT_DIVIDE_BY_ZERO: case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: case EXCEPTION_IN_PAGE_ERROR:
            case EXCEPTION_DATATYPE_MISALIGNMENT:
                return true;
            default:
                return false;   // C++ throws, breakpoints, debug prints, and STACK_OVERFLOW (no stack left to log with)
            }
        }

        const char* CodeName(DWORD code)
        {
            switch (code)
            {
            case EXCEPTION_ACCESS_VIOLATION: return "access violation";
            case EXCEPTION_ILLEGAL_INSTRUCTION: return "illegal instruction";
            case EXCEPTION_PRIV_INSTRUCTION: return "privileged instruction";
            case EXCEPTION_INT_DIVIDE_BY_ZERO: return "integer divide by zero";
            case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "array bounds exceeded";
            case EXCEPTION_IN_PAGE_ERROR: return "in-page error";
            case EXCEPTION_DATATYPE_MISALIGNMENT: return "misaligned data";
            case 0xABAB0001: return "abort()";
            default: return "fault";
            }
        }

        void Stamp(Out& o)
        {
            SYSTEMTIME t; GetLocalTime(&t);
            o.U(t.wYear, 4); o.C('-'); o.U(t.wMonth, 2); o.C('-'); o.U(t.wDay, 2); o.C(' ');
            o.U(t.wHour, 2); o.C(':'); o.U(t.wMinute, 2); o.C(':'); o.U(t.wSecond, 2); o.C('.'); o.U(t.wMilliseconds, 3);
        }

        // decide and write one entry; pcs[0] is the fault address
        void Record(DWORD code, const DWORD64* pcs, int n, const ULONG_PTR* info, int infoN, DWORD64 rsp)
        {
            const char* stage = t_faultStage;
            bool ours = stage != 0;
            for (int i = 0; i < n && !ours; ++i) ours = Ours(pcs[i]);
            if (!ours) { InterlockedIncrement(&s_ignored); return; }
            if (!Lock()) { InterlockedIncrement(&s_dropped); return; }
            const DWORD64 key = n > 0 ? pcs[0] : 0;
            bool repeat = false;
            for (int i = 0; i < s_seenN; ++i) if (s_seenPc[i] == key) { repeat = true; break; }
            if (repeat) { InterlockedIncrement(&s_repeats); Unlock(); return; }
            if (s_logged >= s_max) { InterlockedIncrement(&s_dropped); Unlock(); return; }
            if (s_seenN < DEDUP) s_seenPc[s_seenN++] = key;
            InterlockedIncrement(&s_logged);
            s_lastStage = stage ? stage : "(none)";
            s_lastCode = code;

            Out o;
            Stamp(o); o.S(" thread="); o.U(GetCurrentThreadId());
            o.S(" stage="); o.S(stage ? stage : "(none)");
            if (stage && t_faultDetail >= 0) { o.S(" #"); o.I(t_faultDetail); }
            o.S("\r\n  "); o.S(CodeName(code)); o.S(" (code "); o.H(code, 8); o.S(")");
            if (code == EXCEPTION_ACCESS_VIOLATION && infoN >= 2)
            { o.S(info[0] == 0 ? " reading " : info[0] == 1 ? " writing " : " executing "); o.H(info[1]); }
            o.S(" rsp="); o.H(rsp); o.S("\r\n");
            for (int i = 0; i < n; ++i)
            {
                DWORD64 base = 0;
                o.S("  "); o.U((unsigned)i, 2); o.C(' ');
                Module(pcs[i], o, base);
                if (base) { o.S("+"); o.H(pcs[i] - base, 8); } else { o.C(' '); o.H(pcs[i]); }
                if (Ours(pcs[i])) o.S("  <- LEAF");
                o.S("\r\n");
            }
            Append(o);
            Unlock();
        }

        LONG CALLBACK Handler(EXCEPTION_POINTERS* ep)
        {
            if (!ep || !ep->ExceptionRecord || !ep->ContextRecord) return EXCEPTION_CONTINUE_SEARCH;
            const DWORD code = ep->ExceptionRecord->ExceptionCode;
            if (!HardFault(code) || !s_enabled || t_inHandler) return EXCEPTION_CONTINUE_SEARCH;
            t_inHandler = 1;
            __try
            {
                CONTEXT c = *ep->ContextRecord;
                const DWORD64 rsp = c.Rsp;
                DWORD64 pcs[32];
                const int n = Walk(&c, pcs, 32);
                const int infoN = (int)ep->ExceptionRecord->NumberParameters;
                Record(code, pcs, n, ep->ExceptionRecord->ExceptionInformation, infoN > 15 ? 15 : infoN, rsp);
            }
            __except (EXCEPTION_EXECUTE_HANDLER) {}
            t_inHandler = 0;
            return EXCEPTION_CONTINUE_SEARCH;   // never changes what happens next
        }

        void __cdecl AbortHandler(int sig)
        {
            InterlockedIncrement(&s_aborts);
            if (s_enabled && !t_inHandler)
            {
                t_inHandler = 1;
                __try
                {
                    // RtlCaptureStackBackTrace stops inside the CRT's abort/raise; the unwinder the fault path
                    // uses gets through (frame 0 is this handler, dropped)
                    CONTEXT c;
                    RtlCaptureContext(&c);
                    DWORD64 all[33];
                    int n = Walk(&c, all, 33) - 1;
                    if (n < 0) n = 0;
                    DWORD64 pcs[32];
                    for (int i = 0; i < n; ++i) pcs[i] = all[i + 1];
                    // an abort is logged even with no LEAF frame on the stack when LEAF had a label up;
                    // without either it is "not ours" like any other fault
                    Record(0xABAB0001, pcs, n, 0, 0, 0);
                }
                __except (EXCEPTION_EXECUTE_HANDLER) {}
                t_inHandler = 0;
            }
            // hand over to whoever handled SIGABRT before LEAF (the CRT reset ours to SIG_DFL already)
            if (s_prevAbort && s_prevAbort != SIG_DFL && s_prevAbort != SIG_IGN && s_prevAbort != SIG_ERR) s_prevAbort(sig);
        }
    }

    bool FaultLog_Install(HMODULE own, const wchar_t* logPath, int maxEntries, const char* header, bool catchAbort)
    {
        if (s_veh || !own || !logPath || !logPath[0]) return false;
        const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)own;
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
        const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)((const char*)own + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
        s_ownLo = (DWORD64)own;
        s_ownHi = s_ownLo + nt->OptionalHeader.SizeOfImage;

        s_pcToHeader = (PcToHeaderFn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlPcToFileHeader");
        lstrcpynW(s_path, logPath, (int)(sizeof(s_path) / sizeof(s_path[0])));
        s_max = maxEntries < 1 ? 1 : maxEntries > 1000 ? 1000 : maxEntries;

        WIN32_FILE_ATTRIBUTE_DATA fa;
        if (GetFileAttributesExW(s_path, GetFileExInfoStandard, &fa) && (fa.nFileSizeHigh || fa.nFileSizeLow > 512u * 1024u))
        {   // keep one older file, never grow without bound
            wchar_t old[MAX_PATH * 2];
            lstrcpynW(old, s_path, MAX_PATH * 2 - 8);
            lstrcatW(old, L".old");
            MoveFileExW(s_path, old, MOVEFILE_REPLACE_EXISTING);
        }
        Out o;
        o.S("\r\n=== "); o.S(header ? header : "LEAF fault log"); o.S(" | session "); Stamp(o);
        o.S(" | pid "); o.U(GetCurrentProcessId()); o.S(" | first-chance hard faults with LEAF on the stack or a LEAF stage label;");
        o.S(" a fault a guard catches is logged too, so an entry is NOT proof of a crash ===\r\n");
        Append(o);

        Refresh();   // module names before the first fault can need them
        s_veh = AddVectoredExceptionHandler(1, &Handler);
        if (s_veh && catchAbort)
        {
            s_prevAbort = signal(SIGABRT, &AbortHandler);
            s_abortOn = (s_prevAbort != SIG_ERR);
        }
        return s_veh != 0;
    }

    void FaultLog_Remove()
    {
        if (s_abortOn) { signal(SIGABRT, s_prevAbort == SIG_ERR ? SIG_DFL : s_prevAbort); s_abortOn = false; }
        if (s_veh) { RemoveVectoredExceptionHandler(s_veh); s_veh = 0; }
        s_seenN = 0; s_logged = s_repeats = s_dropped = s_aborts = s_ignored = 0; s_lastStage = "(none)"; s_lastCode = 0;
    }

    void FaultLog_RefreshModules() { if (s_veh) Refresh(); }

    void FaultLog_SetEnabled(bool on) { InterlockedExchange(&s_enabled, on ? 1 : 0); }

    FaultLogCounts FaultLog_Counts()
    {
        FaultLogCounts c;
        c.logged = s_logged; c.repeats = s_repeats; c.dropped = s_dropped; c.aborts = s_aborts; c.ignored = s_ignored;
        c.lastStage = s_lastStage; c.lastCode = s_lastCode;
        return c;
    }

    const wchar_t* FaultLog_Path() { return s_path; }
}
