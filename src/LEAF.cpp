// LEAF.cpp - Loose Ends Attachment Framework (RE_Kenshi / KenshiLib plugin). Author: PZA
//
// Milestone 2: ChainRig.cpp simulates and draws a bead chain on Radiant bead wearers.
// Milestone 1 (this file): every ~2 s of real time, log the names of all
// characters whose BELT slot holds "Okranite Prayer Beads"
// (stringID "4-OkranitePrayerBeads.mod") to RE_Kenshi_log.txt.
// No gameplay changes, no rendering, no physics.
//
// TODO(a) Holy Nation relation bonus  -> src/FactionBonus_TODO.h
// TODO(b) Pendulum medallion on bone  -> src/Medallion_TODO.h
//
// KenshiLib APIs used (KenshiLib/Include/...):
//   Debug.h                 void DebugLog(const char*); void ErrorLog(const char*);
//   core/Functions.h        intptr_t KenshiLib::GetRealAddress(T memberFn);
//                           HookStatus KenshiLib::AddHook(void* target, void* detour, void** original);
//   kenshi/GameWorld.h      void GameWorld::_NV_mainLoop_GPUSensitiveStuff(float time);   (hook target, as Direct Control)
//                           const ogre_unordered_set<Character*>::type& GameWorld::getCharacterUpdateList() const;
//                           bool GameWorld::isLoadingFromASaveGame();
//                           bool GameWorld::isPaused() const;
//   kenshi/Character.h      virtual Inventory* Character::getInventory() const;
//   kenshi/Inventory.h      InventorySection* Inventory::getSectionOfType(AttachSlot type);
//                           Item* InventorySection::getItem() const;
//                           Item* InventorySection::getItemAt(int x, int y);
//   kenshi/RootObjectBase.h virtual GameData* RootObjectBase::getGameData() const;
//                           std::string displayName; // 0x18   (read raw, see KenshiAbi.h)
//   kenshi/GameData.h       std::string name; // 0x28, std::string stringID; // 0x58 (read raw)
//   kenshi/Enums.h          enum AttachSlot { ..., ATTACH_BELT, ... };
//
// RE_Kenshi calls the exported C++ function "?startPlugin@@YAXXZ"
// (= void startPlugin()) for every DLL listed in a mod's RE_Kenshi.json "Plugins".

// OgrePrerequisites first: the KenshiLib headers start with OgreMemoryAllocatorConfig.h,
// which (circularly) needs Prerequisites' allocator typedefs; old MSVC parsing tolerates
// the other order, a stricter parser does not.
#include <ogre/OgrePrerequisites.h>
#include <Debug.h>
#include <core/Functions.h>
#include <kenshi/GameWorld.h>
#include <kenshi/RootObjectBase.h>
#include <kenshi/Character.h>
#include <kenshi/Appearance.h>
#include <kenshi/Inventory.h>
#include <kenshi/Item.h>
#include <kenshi/Enums.h>

#include <Windows.h>
#include <stdio.h>
#include <string.h>

#include "KenshiAbi.h"
#include "BeadsConfig.h"
#include "FactionBonus_TODO.h"
#include "Medallion_TODO.h"
#include "ChainRig.h"
#include "Settings.h"
#include "LeafWindow.h"
#include "Strings.h"
#include "FaultLog.h"

namespace
{
    // ------------------------------------------------------------------ state
    typedef void (*MainLoopFn)(GameWorld* thisptr, float time);
    MainLoopFn          s_mainLoopOrig     = NULL;

    unsigned long long  s_lastScanMs       = 0;
    int                 s_lastWearerCount  = -1;     // -1 = nothing logged yet
    bool                s_loggedFirstFrame = false;
    unsigned int        s_faultCount       = 0;

    const unsigned int  MAX_CHARS = 4096;
    Character*          s_chars[MAX_CHARS];          // per-scan snapshot (not kept between scans)

    // ---------------------------------------------------------------- logging
    void LogLine(const char* msg)
    {
        char buf[1200];
        _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%s%s", leaf::LOG_PREFIX, msg);
        DebugLog(buf);                       // const char* overload: ABI-safe under any toolset
    }

    void LogError(const char* msg)
    {
        char buf[1200];
        _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%s%s", leaf::LOG_PREFIX, msg);
        ErrorLog(buf);
    }

    // Appends 'src' to 'dst' (capacity 'cap') without overflowing.
    void AppendStr(char* dst, size_t cap, const char* src)
    {
        size_t len = strlen(dst);
        if (len + 1 >= cap) return;
        strncat_s(dst, cap, src, _TRUNCATE);
    }

    // ------------------------------------------------------- item / name logic
    // NOTE: these may touch invalid memory if the game hands us a half-built
    // object; they are only ever called through the SEH guards below.

    bool ItemIsBeads(Item* item)
    {
        if (!item) return false;
        GameData* gd = item->getGameData();          // virtual, pointer return: ABI-safe
        if (!gd) return false;

        char buf[256];
        if (leaf::ReadKenshiStringMember(gd, leaf::OFF_GameData_stringID, buf, sizeof(buf))
            && strcmp(buf, leaf::BEADS_STRING_ID) == 0)
            return true;
        if (leaf::ReadKenshiStringMember(gd, leaf::OFF_GameData_name, buf, sizeof(buf))
            && strcmp(buf, leaf::BEADS_NAME) == 0)
            return true;
        return false;
    }

    bool CharacterWearsBeads(Character* c)
    {
        Inventory* inv = c->getInventory();
        if (!inv) return false;                      // animals / special objects
        InventorySection* belt = inv->getSectionOfType(ATTACH_BELT);
        if (!belt) return false;
        Item* item = belt->getItem();
        if (!item) item = belt->getItemAt(0, 0);     // fallback; equip slots are 1-item grids
        return ItemIsBeads(item);
    }

    void GetCharacterName(Character* c, char* out, size_t cap)
    {
        const RootObjectBase* rob = c;               // Character : RootObject : RootObjectBase (offset 0)
        if (leaf::ReadKenshiStringMember(rob, leaf::OFF_RootObjectBase_displayName, out, cap) && out[0])
            return;
        // Fallback: the character's GameData template name.
        GameData* gd = c->getGameData();
        if (gd && leaf::ReadKenshiStringMember(gd, leaf::OFF_GameData_name, out, cap) && out[0])
            return;
        _snprintf_s(out, cap, _TRUNCATE, "<unnamed %p>", (void*)c);
    }

    // ------------------------------------------------------------- SEH guards
    // Functions containing __try must not hold C++ objects with destructors.

    // Returns 1 = wearing, 0 = not wearing, -1 = access fault.
    int SafeCheckCharacter(Character* c, char* nameOut, size_t nameCap)
    {
        __try
        {
            if (!CharacterWearsBeads(c)) return 0;
            GetCharacterName(c, nameOut, nameCap);
            return 1;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return -1;
        }
    }

    unsigned int CollectCharacters(GameWorld* world, Character** out, unsigned int cap)
    {
        typedef ogre_unordered_set<Character*>::type CharSet;
        const CharSet& chars = world->getCharacterUpdateList();
        unsigned int n = 0;
        for (CharSet::const_iterator it = chars.begin(); it != chars.end() && n < cap; ++it)
        {
            if (*it) out[n++] = *it;
        }
        return n;
    }

    // Returns number collected, or -1 on access fault.
    int SafeCollectCharacters(GameWorld* world, Character** out, unsigned int cap)
    {
        __try
        {
            return (int)CollectCharacters(world, out, cap);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return -1;
        }
    }

    // ------------------------------------------------------------------- scan
    void ScanAndLog(GameWorld* world)
    {
        int count = SafeCollectCharacters(world, s_chars, MAX_CHARS);
        if (count < 0)
        {
            if (s_faultCount++ < 5) LogError("fault while reading the character update list (scan skipped)");
            return;
        }

        char line[1024];
        line[0] = '\0';
        int wearers = 0;
        int faults  = 0;

        for (int i = 0; i < count; ++i)
        {
            char name[128];
            name[0] = '\0';
            int r = SafeCheckCharacter(s_chars[i], name, sizeof(name));
            if (r < 0) { ++faults; continue; }
            if (r == 0) continue;

            if ((unsigned int)wearers < leaf::MAX_NAMES_PER_LINE)
            {
                if (wearers > 0) AppendStr(line, sizeof(line), ", ");
                AppendStr(line, sizeof(line), name);
            }
            ++wearers;

            leaf::FactionBonus_OnWearerSeen(world, s_chars[i]);   // TODO(a) - no-op for now
            leaf::Medallion_OnWearerSeen(world, s_chars[i]);      // TODO(b) - no-op for now
        }
        leaf::FactionBonus_EndScan(world);                         // TODO(a) - no-op for now

        if (faults > 0 && s_faultCount < 5)
        {
            ++s_faultCount;
            char fb[160];
            _snprintf_s(fb, sizeof(fb), _TRUNCATE,
                        "skipped %d character(s) that faulted while being read (offsets may be wrong for this game version)",
                        faults);
            LogError(fb);
        }

        char msg[1200];
        if (wearers > 0)
        {
            _snprintf_s(msg, sizeof(msg), _TRUNCATE, "%d of %d character(s) wearing the beads: %s%s",
                        wearers, count, line,
                        ((unsigned int)wearers > leaf::MAX_NAMES_PER_LINE) ? ", ..." : "");
            LogLine(msg);
        }
        else if (s_lastWearerCount != 0)
        {
            // Log "nobody" once when the state changes, to avoid spamming the log.
            _snprintf_s(msg, sizeof(msg), _TRUNCATE,
                        "nobody is wearing the beads (%d character(s) checked)", count);
            LogLine(msg);
        }
        s_lastWearerCount = wearers;
    }

    // -------------------------------------------------------------- the hook
    LARGE_INTEGER s_qpcFreq, s_qpcLast;
    bool s_qpcInit = false;

    // Real seconds since the previous frame (0 on the first call).
    float RealDt()
    {
        LARGE_INTEGER now; QueryPerformanceCounter(&now);
        if (!s_qpcInit) { QueryPerformanceFrequency(&s_qpcFreq); s_qpcLast = now; s_qpcInit = true; return 0.0f; }
        float dt = (float)((double)(now.QuadPart - s_qpcLast.QuadPart) / (double)s_qpcFreq.QuadPart);
        s_qpcLast = now;
        return dt;
    }

    // ------------------------------------------------------------- test hotkeys
    // <HotkeyModifier>+<key> (default Shift, exactly: no Ctrl, since Ctrl is Kenshi's camera rotate and Direct Control's camera),
    // only while Kenshi is the foreground window and no text box has the keyboard. Each one writes LEAF.ini (so the
    // file stays the one source of truth), reloads it (the same live path the MCM used) and logs.
    // Keys (letters with no Kenshi or Direct Control binding, checked 2026-10-31; changeable in LEAF.ini): HotkeyReload=O (the LEAF window),
    // HotkeyClothCopy=N; 0 disables one. (HotkeyCopyMethod=U was removed 2026-12-10.)
    static void ShowMsgInner(GameWorld* world, const char* text)
    {
        const std::string s(text);
        world->showPlayerAMessage(s, false);
    }
    static void ShowMsg(GameWorld* world, const char* text)
    {
        __try { ShowMsgInner(world, text); }
        __except (EXCEPTION_EXECUTE_HANDLER) { LogLine("hotkeys: showPlayerAMessage faulted - set HotkeyMessages=0"); }
    }
    static bool KeyDown(int vk) { return vk && (GetAsyncKeyState(vk) & 0x8000) != 0; }
    static bool KenshiInFront()
    {
        DWORD pid = 0; HWND w = GetForegroundWindow();
        if (!w) return false;
        GetWindowThreadProcessId(w, &pid);
        return pid == GetCurrentProcessId();
    }
    // Fresh-press latch (2026-11-13, user: "shift gets stuck and starts opening all the menus ... I had to click every letter
    // related to our hotkeys before one of them finally unlocked it"; log 5638 s: Shift+O and Shift+R fired in the same
    // millisecond, then Shift+R 17 more times in 16 s with no R typed). Windows was reporting the LETTERS as held, so every
    // Shift press completed the combination. A hotkey now starts only on a fresh press of its letter while the modifiers
    // match, and lasts while both stay held. A letter reported held for 4 s without that is logged once (stuck = true).
    struct PzaKeyLatch
    {
        bool prev, on, warned; unsigned long long since;
        PzaKeyLatch() : prev(false), on(false), warned(false), since(0) {}
        bool tick(bool keyDown, bool mods, bool* stuck)
        {
            if (stuck) *stuck = false;
            const unsigned long long now = GetTickCount64();
            if (!keyDown) { on = false; warned = false; }
            else if (!prev) { since = now; on = mods; }
            else if (!mods) on = false;
            else if (!on && !warned && now - since > 4000) { warned = true; if (stuck) *stuck = true; }
            prev = keyDown;
            return on;
        }
    };
    static void HotkeyTick(GameWorld* world)
    {
        static bool wasDown[3] = { false, false, false };
        static PzaKeyLatch latch[3];
        const leaf::Settings& s = leaf::g_settings;
        const int keys[3] = { s.keyReload, s.keyMethod, s.keyCopy };
        const bool mods = KenshiInFront() && KeyDown(VK_CONTROL) == (s.keyModCtrl != 0) && KeyDown(VK_SHIFT) == (s.keyModShift != 0)
                          && KeyDown(VK_MENU) == (s.keyModAlt != 0);
        for (int i = 0; i < 3; ++i)
        {
            bool stuck = false;
            const bool down = latch[i].tick(KeyDown(keys[i]), mods, &stuck);
            if (stuck) { char sb[220]; _snprintf_s(sb, sizeof(sb), _TRUNCATE, "hotkeys: key %d (code 0x%02X): its key has been reported held for 4 s with no fresh press - a stuck key or another program holds it; press and release that key once to free it", i, keys[i]); LogLine(sb); }
            if (!down || wasDown[i]) { wasDown[i] = down; continue; }
            wasDown[i] = true;
            char focus[96];
            if (leaf::Window_KeyboardBusy(focus, sizeof(focus)))
            {   // typing a capital letter into a Kenshi text box: not a hotkey (logged, so a wrongly blocked key is visible)
                char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "hotkeys: ignored, a text box has the keyboard (widget '%s')", focus);
                LogLine(b);
                continue;
            }
            if (i == 0 && leaf::Window_Toggle()) continue;   // L opens/closes the LEAF window; falls back to a reload
            // i == 1: the copy-method hotkey is gone (2026-12-10, keyMethod = 0 never fires)
            if (i == 2) leaf::SetIniInt("ClothCopy", leaf::g_settings.clothCopy ? 0 : 1);
            leaf::LoadSettings();
            leaf::Window_Refresh();
            static const char* const what[3] = { "LEAF.ini reloaded", "copy method switched", "cloth copies toggled" };
            char b[200];
            _snprintf_s(b, sizeof(b), _TRUNCATE, "LEAF: %s - copies %s, method %d, wobble %s (settings generation %u)", what[i],
                        leaf::g_settings.clothCopy ? "ON" : "off", leaf::g_settings.clothCopyMethod,
                        leaf::g_settings.clothWobble ? "on" : "off", leaf::g_settings.generation);
            LogLine(b + 6);   // LogLine adds the [LEAF] prefix
            if (leaf::g_settings.hotkeyMessages)
            {   // the player sees it in their language (src\StringList.h); the log line above stays English
                static const leaf::StrId whatT[3] = { leaf::S_MSG_RELOADED, leaf::S_MSG_METHOD, leaf::S_MSG_COPIES };
                char num[16], gen[16], m[600];
                _snprintf_s(num, sizeof(num), _TRUNCATE, "%d", leaf::g_settings.clothCopyMethod);
                _snprintf_s(gen, sizeof(gen), _TRUNCATE, "%u", leaf::g_settings.generation);
                leaf::TF(m, sizeof(m), leaf::S_MSG_HOTKEY, leaf::T(whatT[i]), leaf::T(leaf::g_settings.clothCopy ? leaf::S_WORD_ON : leaf::S_WORD_OFF),
                         num, leaf::T(leaf::g_settings.clothWobble ? leaf::S_WORD_ON : leaf::S_WORD_OFF), gen);
                ShowMsg(world, m);
            }
        }
    }

    // The fault log (FaultLog.h) writes LEAF-faults.log from inside the exception handler; this line puts a
    // short note into Kenshi's log as well, from the main thread, when there are new entries.
    static void FaultLogReport()
    {
        leaf::FaultLog_RefreshModules();   // module names for future entries (only re-read when the module count changed)
        static long s_seen = 0, s_rep = 0, s_drop = 0, s_ab = 0;
        const leaf::FaultLogCounts c = leaf::FaultLog_Counts();
        if (c.logged == s_seen && c.repeats == s_rep && c.dropped == s_drop && c.aborts == s_ab) return;
        char b[400];
        _snprintf_s(b, sizeof(b), _TRUNCATE, "fault log: %ld new entr%s (first chance: a guarded fault counts too), %ld repeats, %ld over the cap, %ld abort calls; last stage '%s', code 0x%08lX - see LEAF-faults.log next to LEAF.dll",
                    c.logged - s_seen, c.logged - s_seen == 1 ? "y" : "ies", c.repeats - s_rep, c.dropped - s_drop, c.aborts - s_ab, c.lastStage, c.lastCode);
        LogLine(b);
        s_seen = c.logged; s_rep = c.repeats; s_drop = c.dropped; s_ab = c.aborts;
    }

    static void InstallFaultLog()
    {
        if (!leaf::g_settings.faultLog) { LogLine("fault log off (FaultLog=0)"); return; }
        HMODULE self = NULL;
        wchar_t path[MAX_PATH * 2];
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)&InstallFaultLog, &self) || !self)
        { LogError("fault log: could not find LEAF.dll's own module - off"); return; }
        DWORD n = GetModuleFileNameW(self, path, MAX_PATH);
        if (!n || n >= MAX_PATH) { LogError("fault log: LEAF.dll path too long - off"); return; }
        wchar_t* slash = wcsrchr(path, L'\\');
        if (!slash) { LogError("fault log: odd LEAF.dll path - off"); return; }
        lstrcpyW(slash + 1, L"LEAF-faults.log");
        if (!leaf::FaultLog_Install(self, path, leaf::g_settings.faultLogMax, "LEAF v1.0.0-beta.8.2", leaf::g_settings.faultLogAbort))
        { LogError("fault log: could not install the exception handler - off"); return; }
        char b[200];
        _snprintf_s(b, sizeof(b), _TRUNCATE, "fault log on: LEAF-faults.log next to LEAF.dll (max %d entries this session, abort() %s)",
                    leaf::g_settings.faultLogMax, leaf::g_settings.faultLogAbort ? "logged too" : "not logged");
        LogLine(b);
    }

    void OnFrame(GameWorld* world, float time)
    {
        if (!world) return;
        LEAF_STAGE("main loop");
        leaf::FaultLog_SetEnabled(leaf::g_settings.faultLog);
        float realDt = RealDt();
        if (world->isLoadingFromASaveGame()) { LEAF_STAGE("save loading"); leaf::Window_Hide(); leaf::Rig_OnLoading(); return; }
        { LEAF_STAGE("hotkeys"); HotkeyTick(world); }
        { LEAF_STAGE("LEAF window"); leaf::Window_Tick(); }
        leaf::Rig_FrameUpdate(world, realDt);
        {   // side-by-side cape test (CapeCompare): show who got which value
            char cm[200];
            if (leaf::Rig_TakeCompareMessage(cm, sizeof(cm))) ShowMsg(world, cm);
        }

        if (!s_loggedFirstFrame)
        {
            s_loggedFirstFrame = true;
            LogLine("first game frame seen - scanning every 2 s");
        }

        if (!world->isPaused())
            leaf::Medallion_FrameUpdate(world, time);             // TODO(b) - no-op for now

        unsigned long long now = GetTickCount64();
        if (now - s_lastScanMs < leaf::SCAN_INTERVAL_MS) return;
        s_lastScanMs = now;
        FaultLogReport();

        LEAF_STAGE("2 s wearer scan");
        ScanAndLog(world);
    }

    void MainLoopHook(GameWorld* thisptr, float time)
    {
        s_mainLoopOrig(thisptr, time);   // let the game update first
        OnFrame(thisptr, time);
    }
}

typedef void (*DeactivateFn)(AppearanceBase*);
static DeactivateFn s_deactOrig = NULL;
bool g_deactHooked = false;
static void DeactivateHook(AppearanceBase* self)
{
    const char* prev = leaf::FaultStageEnter("appearance deactivate hook");
    __try { leaf::Cloth_OnDeactivate(self); }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
    leaf::FaultStageLeave(prev);
    s_deactOrig(self);
}

// Exported entry point called by RE_Kenshi (GetProcAddress "?startPlugin@@YAXXZ").
// Must stay a plain C++ (NOT extern "C") function with exactly this signature.
__declspec(dllexport) void startPlugin()
{
    // Refuse to install twice if two copies of the mod are enabled.
    // One LEAF per game process. The name includes the process id: a session-wide name made a
    // leftover (crashed or hung) Kenshi process block LEAF in the next game (2026-10-25).
    char mtxName[64];
    _snprintf_s(mtxName, sizeof(mtxName), _TRUNCATE, "Local\\LEAF_SingleInstance_%lu", GetCurrentProcessId());
    HANDLE mtx = CreateMutexA(NULL, FALSE, mtxName);
    if (mtx && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        LogError("another copy of LEAF is already loaded - this copy is disabled");
        CloseHandle(mtx);
        return;
    }

    LogLine("v1.0.0-beta.8.2 - Loose Ends Attachment Framework loading");   // keep in step with LEAF_VER_STR in LEAF.rc
    leaf::LoadSettings();
    InstallFaultLog();                 // first, so everything after it is covered (F124)
    leaf::Strings_Init();              // the player's language (Kenshi's settings.cfg, LEAF.ini Language=) and lang\<code>.txt
    leaf::Rig_Init();
    leaf::Rig_InstallAnimCacheFix();   // F56 (Ogre animation-cache race), before any worker thread animates

    intptr_t target = KenshiLib::GetRealAddress(&GameWorld::_NV_mainLoop_GPUSensitiveStuff);
    if (!target)
    {
        LogError("could not resolve GameWorld::mainLoop_GPUSensitiveStuff - plugin inactive");
        return;
    }

    if (KenshiLib::AddHook((void*)target, (void*)&MainLoopHook, (void**)&s_mainLoopOrig) != KenshiLib::SUCCESS)
    {
        LogError("mainLoop hook FAILED - plugin inactive");
        return;
    }
    LogLine("mainLoop hook installed");

    // remove LEAF's garment copies before Kenshi rebuilds a character's appearance (F46)
    intptr_t deact = KenshiLib::GetRealAddress(&AppearanceBase::_NV_deactivate);
    if (deact && KenshiLib::AddHook((void*)deact, (void*)&DeactivateHook, (void**)&s_deactOrig) == KenshiLib::SUCCESS)
    { LogLine("appearance deactivate hook installed"); g_deactHooked = true; }
    else
        LogError("appearance deactivate hook FAILED - garment copies stay off");
}
