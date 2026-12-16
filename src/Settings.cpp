// Settings.cpp - LEAF.ini loading + ModConfigMenu (MCM) page. Author: PZA
//
// Settings live in LEAF.ini next to LEAF.dll (created with defaults on first run). Edit the file,
// then press Shift+O in game (the LEAF window re-reads it); changes apply live (see the hotkeys in LEAF.cpp).
//
// The ModConfigMenu (MCM) page is OFF by default since 2026-10-30: MCM rewrote LEAF.ini from its
// own saved values at every launch (F14), which undid hand edits. To build the page anyway, copy
// ModConfigMenu.h from MCM's 'sdk' folder (Steam Workshop 3813761584) into src/ and build with
// /p:LEAFMcm=1 (the .vcxproj then defines LEAF_WITH_MCM). That header is not in this repo.
#include <Windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string>
#include <Debug.h>
#include "CapeMath.h"
#include "Settings.h"
#ifdef LEAF_WITH_MCM
#include "ModConfigMenu.h"   // MCM SDK header: NOT in the repo, copy it in to enable the MCM page
#endif

namespace leaf
{
    Settings g_settings;

    static char s_iniPath[MAX_PATH] = { 0 };
    static const char* const SEC = "LEAF";

    // Tools only (LEAF Sandbox game mode, tests): read another ini. LoadSettings may write migrated keys into it, so a tool passes
    // a COPY, never the installed mods\LEAF\LEAF.ini. The plugin never calls this.
    void SetIniPathForTools(const char* path) { if (path && path[0]) strncpy_s(s_iniPath, sizeof(s_iniPath), path, _TRUNCATE); }

    const char* IniPath()
    {
        if (!s_iniPath[0])
        {
            HMODULE self = NULL;
            GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCSTR)&IniPath, &self);
            char dll[MAX_PATH] = { 0 };
            GetModuleFileNameA(self, dll, MAX_PATH);
            char* slash = strrchr(dll, '\\');
            if (slash) slash[1] = '\0';
            _snprintf_s(s_iniPath, sizeof(s_iniPath), _TRUNCATE, "%sLEAF.ini", dll);
        }
        return s_iniPath;
    }

    static int Pct(float v) { return (int)floorf(v * 100.0f + 0.5f); }

    static float ReadFloat(const char* key, float def, float lo, float hi)
    {
        char buf[64], defs[32];
        _snprintf_s(defs, sizeof(defs), _TRUNCATE, "%.3f", def);
        GetPrivateProfileStringA(SEC, key, defs, buf, sizeof(buf), IniPath());
        float v = (float)atof(buf);
        if (!(v >= lo)) v = lo;          // also catches NaN
        if (v > hi) v = hi;
        return v;
    }

    static bool ReadBool(const char* key, bool def)
    {
        return GetPrivateProfileIntA(SEC, key, def ? 1 : 0, IniPath()) != 0;
    }

    static int ReadInt(const char* key, int def, int lo, int hi)
    {
        int v = (int)GetPrivateProfileIntA(SEC, key, def, IniPath());
        if (v < lo) v = lo; if (v > hi) v = hi;
        return v;
    }

    // MCM's decimal slider only moves in fixed 0.125 steps, so the sliders are whole-number
    // percent keys (1% = 0.01). An older ini with only the decimal key is migrated once.
    static float ReadPercent(const char* key, const char* oldKey, float def, float lo, float hi)
    {
        const int missing = -100000;
        int pct = GetPrivateProfileIntA(SEC, key, missing, IniPath());
        if (pct == missing)
        {
            float v = ReadFloat(oldKey, def, lo, hi);
            pct = (int)floorf(v * 100.0f + 0.5f);
            char b[16]; _snprintf_s(b, sizeof(b), _TRUNCATE, "%d", pct);
            WritePrivateProfileStringA(SEC, key, b, IniPath());
        }
        float v = pct / 100.0f;
        if (!(v >= lo)) v = lo;
        if (v > hi) v = hi;
        return v;
    }

    static void WriteDefaultsIfMissing()
    {
        if (GetFileAttributesA(IniPath()) != INVALID_FILE_ATTRIBUTES) return;
        Settings d;
        char b[32];
        WritePrivateProfileStringA(SEC, "Enabled", "1", IniPath());
        _snprintf_s(b, sizeof(b), _TRUNCATE, "%d", Pct(d.drag));         WritePrivateProfileStringA(SEC, "SwingDampingPct", b, IniPath());
        _snprintf_s(b, sizeof(b), _TRUNCATE, "%d", Pct(d.windScale));    WritePrivateProfileStringA(SEC, "WindPct", b, IniPath());
        _snprintf_s(b, sizeof(b), _TRUNCATE, "%d", Pct(d.gravityScale)); WritePrivateProfileStringA(SEC, "WeightPct", b, IniPath());
        WritePrivateProfileStringA(SEC, "LegCollision", "1", IniPath());
        WritePrivateProfileStringA(SEC, "GroundCollision", "1", IniPath());
        _snprintf_s(b, sizeof(b), _TRUNCATE, "%d", Pct(d.thighRadius));  WritePrivateProfileStringA(SEC, "LegThicknessPct", b, IniPath());
        WritePrivateProfileStringA(SEC, "DebugLog", "0", IniPath());
        WritePrivateProfileStringA(SEC, "ClothCopy", "1", IniPath());           // auto-cloth on by default (user 2026-11-17, beta)
        WritePrivateProfileStringA(SEC, "AutoClothRoute", "bones", IniPath()); // bones = the bone route of auto-cloth (needs ClothCopy=1); off = none
    }

    static int ReadKey(const char* key, int def)
    {
        // a letter or digit ("L"), or 0 / Off to disable
        char buf[16], defs[4] = { (char)def, 0, 0, 0 };
        GetPrivateProfileStringA(SEC, key, defs, buf, sizeof(buf), IniPath());
        if (_stricmp(buf, "Off") == 0 || buf[1]) return 0;   // one character only
        char c = buf[0];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        return ((c >= 'A' && c <= 'Z') || (c >= '1' && c <= '9')) ? c : 0;
    }

    // "Shift", "Ctrl+Shift", "Alt", ... : which modifiers must be held (exactly) with the hotkey letters
    static void ReadModifier(const char* key, const char* def, int& ctrl, int& shift, int& alt)
    {
        char buf[48];
        GetPrivateProfileStringA(SEC, key, def, buf, sizeof(buf), IniPath());
        for (char* c = buf; *c; ++c) if (*c >= 'a' && *c <= 'z') *c = (char)(*c - 'a' + 'A');
        ctrl  = strstr(buf, "CTRL") != NULL || strstr(buf, "CONTROL") != NULL;
        shift = strstr(buf, "SHIFT") != NULL;
        alt   = strstr(buf, "ALT") != NULL;
        if (!ctrl && !shift && !alt) shift = 1;   // a bare letter would fire while typing: never allow that
    }

    // Liveliness (design doc: one master value moves settle drag, wind response and weight together).
    // Level 3 "Normal" is exactly the values tuned in game on 2026-10-25 (35 / 80 / 85).
    struct LiveRow { float drag, wind, weight; };
    static const LiveRow LIVE[6] = {
        { 0.35f, 0.80f, 0.85f },   // 0: custom (unused; raw keys)
        { 0.55f, 0.40f, 1.00f },   // 1 Calm
        { 0.45f, 0.60f, 0.92f },   // 2 Gentle
        { 0.35f, 0.80f, 0.85f },   // 3 Normal
        { 0.25f, 1.10f, 0.78f },   // 4 Lively
        { 0.15f, 1.50f, 0.70f },   // 5 Dramatic
    };
    static const float WIND_FACTOR[4] = { 0.0f, 0.5f, 1.0f, 1.6f };

    const char* LivelinessName(int level)
    {
        static const char* const n[6] = { "Custom", "Calm", "Gentle", "Normal", "Lively", "Dramatic" };
        return (level >= 0 && level <= 5) ? n[level] : "?";
    }
    const char* WindName(int preset)
    {
        static const char* const n[4] = { "Off", "Low", "Normal", "High" };
        return (preset >= 0 && preset <= 3) ? n[preset] : "?";
    }

    void SetIniInt(const char* key, int value)
    {
        char b[16]; _snprintf_s(b, sizeof(b), _TRUNCATE, "%d", value);
        WritePrivateProfileStringA(SEC, key, b, IniPath());
    }

    void __cdecl LoadSettings()
    {
        WriteDefaultsIfMissing();
        Settings d;   // defaults
        g_settings.enabled         = ReadBool ("Enabled", d.enabled);
        g_settings.drag            = ReadPercent("SwingDampingPct", "Drag", d.drag, 0.0f, 0.9f);
        g_settings.windScale       = ReadPercent("WindPct", "WindStrength", d.windScale, 0.0f, 2.0f);
        g_settings.windSource      = (int)GetPrivateProfileIntA(SEC, "WindSource", d.windSource, IniPath()) ? 1 : 0;
        g_settings.windGusts       = ReadFloat("WindGusts", d.windGusts, 0.0f, 0.5f);
        g_settings.gravityScale    = ReadPercent("WeightPct", "GravityScale", d.gravityScale, 0.5f, 2.0f);
        g_settings.legCollision    = ReadBool ("LegCollision", d.legCollision);
        g_settings.groundCollision = ReadBool ("GroundCollision", d.groundCollision);
        g_settings.thighRadius     = ReadPercent("LegThicknessPct", "ThighRadius", d.thighRadius, 0.3f, 1.2f);
        g_settings.debugLog        = ReadBool ("DebugLog", d.debugLog);
        g_settings.testFlap        = ReadBool ("TestFlap", d.testFlap);
        g_settings.vertexWaveTest  = ReadBool ("VertexWaveTest", d.vertexWaveTest);
        g_settings.testCape        = ReadBool ("TestCape", d.testCape);
        g_settings.layoutCheck     = ReadBool ("LayoutCheck", d.layoutCheck);
        g_settings.capeMaterial    = (int)GetPrivateProfileIntA(SEC, "CapeMaterial", d.capeMaterial, IniPath());
        if (g_settings.capeMaterial < 0 || g_settings.capeMaterial > 2) g_settings.capeMaterial = 0;
        g_settings.capeDrag        = ReadFloat("CapeDrag", d.capeDrag, 0.0f, 0.3f);
        g_settings.capeInertia     = ReadFloat("CapeInertia", d.capeInertia, 0.0f, 1.0f);
        g_settings.capeBend        = ReadFloat("CapeBend", d.capeBend, 0.0f, 1.0f);
        g_settings.capeShear       = ReadFloat("CapeShear", d.capeShear, -1.0f, 1.0f);
        g_settings.capeDamp        = ReadFloat("CapeDamp", d.capeDamp, 0.0f, 1.0f);
        g_settings.capeMaxTwist    = ReadFloat("CapeMaxTwist", d.capeMaxTwist, 0.0f, 180.0f);
        g_settings.capeFlutter     = ReadFloat("CapeFlutter", d.capeFlutter, 0.0f, 1.0f);
        g_settings.capeFlutterHz   = ReadFloat("CapeFlutterHz", d.capeFlutterHz, 0.5f, 8.0f);
        g_settings.capeFlutterGain = ReadFloat("CapeFlutterGain", d.capeFlutterGain, 0.0f, 8.0f);
        g_settings.stripFlutter    = ReadFloat("StripFlutter", d.stripFlutter, 0.0f, 2.0f);   // 2026-11-22
        g_settings.clothRecord        = ReadInt("ClothRecord", d.clothRecord, 0, 1);
        g_settings.clothRecordSeconds = ReadInt("ClothRecordSeconds", d.clothRecordSeconds, 5, 60);
        g_settings.clothRecordEvery   = ReadInt("ClothRecordEvery", d.clothRecordEvery, 0, 600);
        g_settings.clothRecordMax     = ReadInt("ClothRecordMax", d.clothRecordMax, 1, 32);
        g_settings.capeGravity     = ReadFloat("CapeGravity", d.capeGravity, 0.2f, 3.0f);
        g_settings.capeLimits      = ReadBool ("CapeLimits", d.capeLimits);
        g_settings.capeBack        = ReadFloat("CapeBack", d.capeBack, 0.0f, 4.0f);
        g_settings.capePackBack    = ReadFloat("CapePackBack", d.capePackBack, 0.0f, 4.0f);
        g_settings.capeOverArmour  = ReadFloat("CapeOverArmour", d.capeOverArmour, 0.0f, 2.0f);
        g_settings.capePack        = ReadBool ("CapePack", d.capePack);
        g_settings.capeOverMargin  = ReadFloat("CapeOverMargin", d.capeOverMargin, 0.0f, 1.0f);
        g_settings.capeOverTop     = ReadFloat("CapeOverTop", d.capeOverTop, 0.0f, 1.0f);
        g_settings.capeYoke        = ReadFloat("CapeYoke", d.capeYoke, 0.0f, 2.0f);
        g_settings.capeYokeMin     = ReadFloat("CapeYokeMin", d.capeYokeMin, 0.0f, 2.0f);
        g_settings.capeHoldWind    = ReadFloat("CapeHoldWind", d.capeHoldWind, 0.0f, 10000.0f);
        g_settings.capeOverMax     = ReadFloat("CapeOverMax", d.capeOverMax, 0.0f, 4.0f);
        g_settings.capeYokeMax     = ReadFloat("CapeYokeMax", d.capeYokeMax, 0.0f, 2.0f);
        g_settings.capeWornMaterial = ReadBool ("CapeWornMaterial", d.capeWornMaterial);
        g_settings.capeChildNode   = ReadBool ("CapeChildNode", d.capeChildNode);
        g_settings.capeSkipAnim    = ReadBool ("CapeSkipAnim", d.capeSkipAnim);
        g_settings.capeInvalidate  = ReadBool ("CapeInvalidate", d.capeInvalidate);
        g_settings.capeWeapons     = ReadBool ("CapeWeapons", d.capeWeapons);
        g_settings.capeWeaponGuess = ReadBool ("CapeWeaponGuess", d.capeWeaponGuess);   // F85: guessed capsule when the weapon box isn't read (off)
        g_settings.capeWeaponLen   = ReadFloat("CapeWeaponLen", d.capeWeaponLen, 1.0f, 30.0f);
        g_settings.capeWeaponRad   = ReadFloat("CapeWeaponRad", d.capeWeaponRad, 0.2f, 4.0f);
        g_settings.capeWind        = ReadFloat("CapeWind", d.capeWind, 0.0f, 6.0f);
        g_settings.capeHeal        = ReadBool ("CapeHeal", d.capeHeal);
        {   // rigged capes (2026-11-06): file names only (no path parts: Ogre finds them in the mod folders), new rigs only
            struct S { static void Read(const char* key, const char* def, char* out, size_t n)
            {
                char v[128] = { 0 };
                GetPrivateProfileStringA(SEC, key, def, v, sizeof(v), IniPath());
                for (char* c = v; *c; ++c) if (*c == '\\' ||*c == '/' || *c == ':' || (unsigned char)*c < 32) { strcpy_s(v, def); break; }
                strncpy_s(out, n, v, _TRUNCATE);
            } };
            S::Read("CapeYokeArmour", d.capeYokeArmour, g_settings.capeYokeArmour, sizeof(g_settings.capeYokeArmour));
            S::Read("TestCapeMesh", d.testCapeMesh, g_settings.testCapeMesh, sizeof(g_settings.testCapeMesh));
            if (!g_settings.testCapeMesh[0]) strcpy_s(g_settings.testCapeMesh, d.testCapeMesh);
            S::Read("TestCapeRig", "", g_settings.testCapeRig, sizeof(g_settings.testCapeRig));
            S::Read("CapeDiffuse", "", g_settings.capeDiffuse, sizeof(g_settings.capeDiffuse));
            S::Read("CapeNormal", "", g_settings.capeNormal, sizeof(g_settings.capeNormal));
            S::Read("CapeColor", "", g_settings.capeColor, sizeof(g_settings.capeColor));
            g_settings.capeHold = ReadFloat("CapeHold", d.capeHold, -1.0f, 1.0f);
            g_settings.strandMass     = ReadFloat("CapeStrandMass", d.strandMass, 1.0f, 10.0f);
            g_settings.strandAirDrag  = ReadFloat("CapeStrandAirDrag", d.strandAirDrag, 0.0f, 20.0f);
            g_settings.strandGravity  = ReadFloat("CapeStrandGravity", d.strandGravity, 0.0f, 3.0f);
            g_settings.strandMaxBend  = ReadFloat("CapeStrandMaxBend", d.strandMaxBend, 5.0f, 180.0f);
            g_settings.strandRootBend = ReadFloat("CapeStrandRootBend", d.strandRootBend, 5.0f, 180.0f);
            g_settings.strandStretch  = ReadFloat("CapeStrandStretch", d.strandStretch, 0.0f, 0.5f);
            g_settings.strandDamp     = ReadFloat("CapeStrandDamp", d.strandDamp, 0.0f, 0.95f);
            g_settings.strandHang     = ReadFloat("CapeStrandHang", d.strandHang, 0.0f, 1.0f);
            g_settings.capeFrontHold  = ReadFloat("CapeFrontHold", d.capeFrontHold, 0.0f, 1.0f);
            g_settings.capeFrontLeash = ReadFloat("CapeFrontLeash", d.capeFrontLeash, -1.0f, 20.0f);
            g_settings.capeBackLeash  = ReadFloat("CapeBackLeash", d.capeBackLeash, -1.0f, 20.0f);
            g_settings.strandHold     = ReadFloat("CapeStrandHold", d.strandHold, 0.0f, 1.0f);
            g_settings.strandHoldBody = ReadFloat("CapeStrandHoldBody", d.strandHoldBody, 0.0f, 1.0f);
        }
        {   // CapeCompare: up to 4 CapeWind values, comma separated; each cape wearer takes the next one (side-by-side test)
            char v[128] = { 0 };
            GetPrivateProfileStringA(SEC, "CapeCompare", "", v, sizeof(v), IniPath());
            g_settings.capeCompareN = leaf::capemath::ParseCompareList(v, g_settings.capeCompare, 4);
        }
        g_settings.showColliders   = ReadBool ("ShowColliders", d.showColliders);
        g_settings.hullProbe       = ReadBool ("HullProbe", d.hullProbe);
        g_settings.hullFit         = ReadBool ("HullFit", d.hullFit);
        g_settings.clothScan       = ReadBool ("ClothScan", d.clothScan);
        g_settings.clothCopy       = ReadBool ("ClothCopy", d.clothCopy);
        g_settings.clothCopyBeside = ReadBool ("ClothCopyBeside", d.clothCopyBeside);
        g_settings.clothWobble     = ReadBool ("ClothWobble", d.clothWobble);
        g_settings.clothWobbleMode = (int)GetPrivateProfileIntA(SEC, "ClothWobbleMode", d.clothWobbleMode, IniPath()) == 2 ? 2 : 1;
        g_settings.vertexClothSim  = ReadBool ("VertexClothSim", d.vertexClothSim);
        g_settings.vertexClothHz   = ReadFloat("VertexClothHz", d.vertexClothHz, 0.0f, 240.0f);
        g_settings.vertexClothWind = ReadFloat("VertexClothWind", d.vertexClothWind, 0.0f, 5.0f);
        {   // AutoClothRoute=bones (or 1): the bone route of auto-cloth; anything else = off
            char v[32] = { 0 };
            GetPrivateProfileStringA(SEC, "AutoClothRoute", "bones", v, sizeof(v), IniPath());   // default on (user 2026-11-17)
            g_settings.autoClothRoute = (_stricmp(v, "bones") == 0 || _stricmp(v, "1") == 0) ? 1 : 0;
        }
        g_settings.autoRigFrom     = ReadFloat("AutoRigFrom", d.autoRigFrom, -20.0f, 20.0f);
        g_settings.autoRigCell     = ReadFloat("AutoRigCell", d.autoRigCell, 0.5f, 10.0f);
        g_settings.autoRigHold     = ReadFloat("AutoRigHold", d.autoRigHold, -1.0f, 1.0f);
        g_settings.autoRigWind     = ReadFloat("AutoRigWind", d.autoRigWind, 0.0f, 6.0f);
        // the bone route's own feel (src/AutoClothTuning.h, the user's sandbox Dustcoat); until 2026-11-14 it borrowed CapeGravity / CapeDrag
        g_settings.autoRigWeight   = ReadFloat("AutoRigWeight", d.autoRigWeight, 0.2f, 3.0f);
        g_settings.autoRigDrag     = ReadFloat("AutoRigDrag", d.autoRigDrag, 0.0f, 0.3f);
        g_settings.autoRigStretch  = ReadFloat("AutoRigStretch", d.autoRigStretch, 1.0f, 1.5f);
        g_settings.autoRigHoldMode = GetPrivateProfileIntA(SEC, "AutoRigHoldMode", d.autoRigHoldMode, IniPath()) == 1 ? 1 : 0;
        g_settings.autoClothClass  = ReadBool ("AutoClothClass", d.autoClothClass);
        // pack sway (src/PackSway.h): backpacks swing and bounce as one solid piece; needs ClothCopy=1 + ClothCopyMethod=1
        g_settings.packSway        = ReadBool ("PackSway", d.packSway);
        g_settings.packSwayPct     = ReadFloat("PackSwayPct", d.packSwayPct, 0.0f, 300.0f);
        g_settings.packSwayHz      = ReadFloat("PackSwayHz", d.packSwayHz, 0.5f, 8.0f);
        g_settings.packSwayDamp    = ReadFloat("PackSwayDamp", d.packSwayDamp, 0.05f, 2.0f);
        g_settings.packSwayMaxDeg  = ReadFloat("PackSwayMaxDeg", d.packSwayMaxDeg, 0.0f, 30.0f);
        g_settings.packSwayBob     = ReadFloat("PackSwayBob", d.packSwayBob, 0.0f, 1.0f);
        // chest spring (src/ChestJiggle.h): female L/R Boob bones bounce; nearest characters only
        g_settings.chestSpring     = ReadBool ("ChestSpring", d.chestSpring);
        g_settings.chestByArmour   = ReadBool ("ChestByArmour", d.chestByArmour);
        g_settings.chestPct        = ReadFloat("ChestSpringPct", d.chestPct, 0.0f, 300.0f);
        g_settings.chestHz         = ReadFloat("ChestSpringHz", d.chestHz, 0.5f, 10.0f);
        g_settings.chestDamp       = ReadFloat("ChestSpringDamp", d.chestDamp, 0.02f, 2.0f);
        g_settings.chestMaxUp      = ReadFloat("ChestSpringMaxUp", d.chestMaxUp, 0.0f, 1.0f);
        g_settings.chestMaxSide    = ReadFloat("ChestSpringMaxSide", d.chestMaxSide, 0.0f, 1.0f);
        g_settings.chestMaxIn      = ReadFloat("ChestSpringMaxIn", d.chestMaxIn, 0.0f, 1.0f);
        g_settings.packStraps      = ReadBool ("PackStraps", d.packStraps);
        g_settings.headTails       = ReadBool ("HeadTails", d.headTails);
        g_settings.clothOverPacks  = ReadBool ("ClothOverPacks", d.clothOverPacks);
        g_settings.clothOverWeapons = ReadBool ("ClothOverWeapons", d.clothOverWeapons);
        {
            int v = GetPrivateProfileIntA(SEC, "AutoRigMaxRigs", d.autoRigMaxRigs, IniPath()); g_settings.autoRigMaxRigs = v < 0 ? 0 : (v > 256 ? 256 : v);
            v = GetPrivateProfileIntA(SEC, "AutoRigMaxCopies", d.autoRigMaxCopies, IniPath()); g_settings.autoRigMaxCopies = v < 0 ? 0 : (v > 64 ? 64 : v);
            v = GetPrivateProfileIntA(SEC, "AutoRigCacheMB", d.autoRigCacheMB, IniPath()); g_settings.autoRigCacheMB = v < 4 ? 4 : (v > 1024 ? 1024 : v);
        }
        g_settings.apparentWind    = ReadBool ("ApparentWind", d.apparentWind);
        g_settings.beadAirDrag     = ReadFloat("BeadAirDrag", d.beadAirDrag, 0.0f, 3.0f);
        g_settings.stateRules      = ReadBool ("StateRules", d.stateRules);
        g_settings.lod             = ReadBool ("Lod", d.lod);
        g_settings.lodUncap        = ReadBool ("LodUncap", d.lodUncap);
        {
            int v = GetPrivateProfileIntA(SEC, "ClothMaxChars", d.clothMaxChars, IniPath()); g_settings.clothMaxChars = v < 1 ? 1 : (v > 64 ? 64 : v);
            v = GetPrivateProfileIntA(SEC, "LodMaxChars", d.lodMaxChars, IniPath()); g_settings.lodMaxChars = v < 1 ? 1 : (v > 64 ? 64 : v);
        }
        g_settings.lodFullM        = ReadFloat("LodFullM", d.lodFullM, 1.0f, 2000.0f);
        g_settings.lod30M          = ReadFloat("Lod30M", d.lod30M, g_settings.lodFullM, 2000.0f);
        g_settings.lod15M          = ReadFloat("Lod15M", d.lod15M, g_settings.lod30M, 2000.0f);
        g_settings.lodDrawM        = ReadFloat("LodDrawM", d.lodDrawM, g_settings.lod15M, 5000.0f);
        g_settings.lodBudgetMs     = ReadFloat("LodBudgetMs", d.lodBudgetMs, 0.0f, 50.0f);
        g_settings.clothSpeedCap   = ReadFloat("ClothSpeedCap", d.clothSpeedCap, 0.0f, 10.0f);
        g_settings.radiantHide     = ReadBool ("RadiantHide", d.radiantHide);
        g_settings.prayerBeads     = ReadBool ("PrayerBeads", d.prayerBeads);
        g_settings.prayerHideWorn  = ReadBool ("PrayerHideWorn", d.prayerHideWorn);
        g_settings.prayerHold      = ReadFloat("PrayerHold", d.prayerHold, 0.0f, 60.0f);
        g_settings.prayerLift      = ReadFloat("PrayerLift", d.prayerLift, 0.0f, 2.0f);
        g_settings.prayerWind      = ReadFloat("PrayerWind", d.prayerWind, 0.0f, 1.0f);
        g_settings.inertia         = ReadBool("Inertia", d.inertia);
        g_settings.inertiaTime     = ReadFloat("InertiaTime", d.inertiaTime, 0.0f, 1.0f);
        g_settings.postPose        = ReadBool("PostPose", d.postPose);
        g_settings.stormBoost      = ReadBool("StormBoost", d.stormBoost);
        { int v = GetPrivateProfileIntA(SEC, "StormBoostPct", d.stormBoostPct, IniPath()); g_settings.stormBoostPct = v < 100 ? 100 : (v > 500 ? 500 : v); }
        g_settings.faultLog        = ReadBool("FaultLog", d.faultLog);
        { int v = GetPrivateProfileIntA(SEC, "FaultLogMax", d.faultLogMax, IniPath()); g_settings.faultLogMax = v < 1 ? 1 : (v > 1000 ? 1000 : v); }
        g_settings.faultLogAbort   = ReadBool("FaultLogAbort", d.faultLogAbort);
        g_settings.prayerModel     = (int)(ReadFloat("PrayerModel", (float)d.prayerModel, 1.0f, 2.0f) + 0.5f);
        g_settings.prayerFreq      = ReadFloat("PrayerFreq", d.prayerFreq, 0.2f, 10.0f);
        g_settings.prayerDamp      = ReadFloat("PrayerDamp", d.prayerDamp, 0.0f, 2.0f);
        g_settings.prayerInertia   = ReadFloat("PrayerInertia", d.prayerInertia, 0.0f, 1.0f);
        g_settings.prayerCarry     = ReadFloat("PrayerCarry", d.prayerCarry, 0.0f, 1.0f);
        g_settings.prayerHang      = ReadFloat("PrayerHang", d.prayerHang, 0.0f, 2.0f);
        g_settings.prayerSoftMid   = ReadFloat("PrayerSoftMid", d.prayerSoftMid, 0.0f, 0.95f);
        g_settings.prayerSwingMax  = ReadFloat("PrayerSwingMax", d.prayerSwingMax, 0.6f, 6.0f);
        g_settings.prayerGap       = ReadFloat("PrayerGap", d.prayerGap, 0.0f, 1.0f);
        g_settings.devFakeMismatch = ReadBool ("DevFakeBuildMismatch", d.devFakeMismatch);
        g_settings.clothCopyShare  = false;   // crashed (F44); the old key is ignored
        {
            // method 1 (LEAF's own skeleton + skin match) for every player since 2026-12-10 (the user: settled long ago; pack sway and
            // the cloth copies need it; method 0 was an experiment). Any other value is written back to 1, logged once per load.
            // DevCopyMethod=0|2 (not in any shipped ini) is the developer's way to try another one.
            int m = GetPrivateProfileIntA(SEC, "ClothCopyMethod", d.clothCopyMethod, IniPath());
            const int dev = GetPrivateProfileIntA(SEC, "DevCopyMethod", -1, IniPath());
            if (dev >= 0 && dev <= 2) m = dev;
            else if (m != 1)
            {
                char wb[200]; _snprintf_s(wb, sizeof(wb), _TRUNCATE, "[LEAF] settings: ClothCopyMethod=%d in LEAF.ini is not offered to players any more - set back to 1 (own skeleton; pack sway and cloth copies need it)", m);
                DebugLog(wb);
                WritePrivateProfileStringA(SEC, "ClothCopyMethod", "1", IniPath());
                m = 1;
            }
            g_settings.clothCopyMethod = m < 0 ? 0 : (m > 2 ? 2 : m);
        }
        g_settings.clothLoose      = ReadPercent("ClothLoosePct", "ClothLooseOld", d.clothLoose, 0.3f, 3.0f);
        // dev-only: no MCM toggle (a hide test followed by an Options open crashed the game, F41), and a
        // new key so an old saved "HideTest=1" can't start it at boot
        g_settings.hideTest        = ReadBool ("DevHideTest", d.hideTest);
        g_settings.meshFileProbe   = ReadBool ("MeshFileProbe", d.meshFileProbe);
        {
            int bl = GetPrivateProfileIntA(SEC, "BeadLayer", d.beadLayer, IniPath());
            g_settings.beadLayer = bl < 0 ? 0 : (bl > 3 ? 3 : bl);
        }
        g_settings.hullPercentile  = ReadPercent("HullPercentile", "HullPercentileOld", d.hullPercentile, 0.5f, 0.9f);
        g_settings.showHullPoints  = ReadBool ("ShowHullPoints", d.showHullPoints);
        g_settings.keyReload       = ReadKey  ("HotkeyReload", d.keyReload);
        g_settings.keyMethod       = 0;   // the copy-method hotkey is gone (2026-12-10; HotkeyCopyMethod is ignored)
        g_settings.keyCopy         = ReadKey  ("HotkeyClothCopy", d.keyCopy);
        ReadModifier("HotkeyModifier", "Shift", g_settings.keyModCtrl, g_settings.keyModShift, g_settings.keyModAlt);
        g_settings.hotkeyMessages  = ReadBool ("HotkeyMessages", d.hotkeyMessages);
        g_settings.fixAnimCacheRace = ReadBool("FixAnimCacheRace", d.fixAnimCacheRace);
        {
            // Liveliness: a missing key means an ini from before 2026-10-30. Keep hand-tuned raw values
            // (Custom) unless they are exactly the Normal row, then start at Normal.
            const int missing = -1000;
            int lv = GetPrivateProfileIntA(SEC, "Liveliness", missing, IniPath());
            if (lv == missing)
            {
                const bool normal = Pct(g_settings.drag) == Pct(LIVE[3].drag) && Pct(g_settings.windScale) == Pct(LIVE[3].wind)
                                 && Pct(g_settings.gravityScale) == Pct(LIVE[3].weight);
                lv = normal ? 3 : 0;
                SetIniInt("Liveliness", lv);
            }
            g_settings.liveliness = lv < 0 ? 0 : (lv > 5 ? 5 : lv);
            int wp = GetPrivateProfileIntA(SEC, "Wind", 2, IniPath());
            g_settings.windPreset = wp < 0 ? 0 : (wp > 3 ? 3 : wp);
            if (g_settings.liveliness > 0)
            {
                const LiveRow& row = LIVE[g_settings.liveliness];
                g_settings.drag = row.drag; g_settings.windScale = row.wind; g_settings.gravityScale = row.weight;
            }
            g_settings.windScale *= WIND_FACTOR[g_settings.windPreset];
            // cloth follows Liveliness too: weight and damping relative to Normal (custom raw values: 1)
            g_settings.liveWeight = g_settings.liveliness > 0 ? LIVE[g_settings.liveliness].weight / LIVE[3].weight : 1.0f;
            g_settings.liveDrag   = g_settings.liveliness > 0 ? LIVE[g_settings.liveliness].drag / LIVE[3].drag : 1.0f;
        }
        ++g_settings.generation;

        char msg[256];
        _snprintf_s(msg, sizeof(msg), _TRUNCATE,
                    "[LEAF] settings: enabled=%d liveliness=%s wind=%s -> drag=%.3f wind=%.3f gravity=%.3f legs=%d ground=%d thigh=%.3f",
                    (int)g_settings.enabled, LivelinessName(g_settings.liveliness), WindName(g_settings.windPreset),
                    g_settings.drag, g_settings.windScale, g_settings.gravityScale,
                    (int)g_settings.legCollision, (int)g_settings.groundCollision, g_settings.thighRadius);
        DebugLog(msg);
        // the whole [LEAF] section as the game sees it (the MCM rewrites LEAF.ini at launch and on every change, so the
        // file on disk is not proof of what ran; assumption review 2026-10-30)
        {
            char all[8192];
            const DWORD len = GetPrivateProfileSectionA(SEC, all, sizeof(all), IniPath());
            std::string line("[LEAF] settings (generation ");
            char g[16]; _snprintf_s(g, sizeof(g), _TRUNCATE, "%u", g_settings.generation); line += g; line += "):";
            for (DWORD i = 0; i < len && all[i]; )
            {
                const char* kv = all + i;
                line += " "; line += kv;
                i += (DWORD)strlen(kv) + 1;
                if (line.size() > 450) { DebugLog(line.c_str()); line = "[LEAF] settings (cont.):"; }
            }
            DebugLog(line.c_str());
        }
    }
}

#ifdef LEAF_WITH_MCM
// MCM entry point: undecorated name, called once when the Options window is first created.
extern "C" __declspec(dllexport) void MCM_Describe(MCM_Api* api)
{
    using namespace leaf;
    Settings d;
    api->beginMod(api, "LEAF", "LEAF Physics", IniPath(), &LoadSettings);
    if (api->version >= 2)
        api->info(api, "Loose Ends Attachment Framework: swinging beads, pendants, capes and tassels for mods that use it.");

    api->section(api, "General");
    api->toggle(api, SEC, "Enabled", "Enabled", "Turns all LEAF physics on or off", 1, 0);

    api->section(api, "Motion");
    // Whole-number percent sliders: MCM's decimal slider only moves in 0.125 steps.
    api->integer(api, SEC, "SwingDampingPct", "Swing damping %",
                 "How quickly swinging dies down. Low = swings longer, high = settles fast. Doesn't change how it hangs",
                 Pct(d.drag), 0, 90, 0);
    api->integer(api, SEC, "WindPct", "Wind strength %",
                 "How much the game's wind pushes attachments. 0 = no wind, 100 = normal", Pct(d.windScale), 0, 200, 0);
    api->toggle(api, SEC, "StormBoost", "Storm wind",
                "Extra wind in sand and dust storms, growing with the storm's strength (Kenshi's storms report only a light breeze). Calm weather is not changed", d.stormBoost ? 1 : 0, 0);
    api->integer(api, SEC, "StormBoostPct", "Storm wind strength %",
                 "Storm wind: the wind at a full-strength storm, in percent of the game's wind. 250 = two and a half times", d.stormBoostPct, 100, 500, 0);
    api->integer(api, SEC, "WeightPct", "Weight %", "Gravity: higher = heavier, faster swing. 100 = normal",
                 Pct(d.gravityScale), 50, 200, 0);

    api->section(api, "Collision");
    api->toggle(api, SEC, "LegCollision", "Collide with body",
                "Beads and cloth push off the body: torso, hips, legs, arms and backpack, sized by race and armour", 1, 0);
    api->integer(api, SEC, "LegThicknessPct", "Leg thickness", "Size of the leg collision shapes (hundredths of a unit)",
                 Pct(d.thighRadius), 30, 120, 0);
    api->toggle(api, SEC, "HullFit", "Fit collision to worn gear (experimental)",
                "Sizes the body shapes from the armour meshes actually worn (skirts, coats) instead of a weight guess. Refits on gear change", d.hullFit ? 1 : 0, 0);
    api->integer(api, SEC, "BeadLayer", "Bead layer",
                 "What the beads rest on: 0 skin, 1 belt (pants and shirt, under body armour), 2 over body armour, 3 outermost (over backpack too)",
                 d.beadLayer, 0, 3, 0);
    api->toggle(api, SEC, "GroundCollision", "Collide with ground", "Attachments never sink into the terrain", 1, 0);

    api->section(api, "Debug");
    api->toggle(api, SEC, "DebugLog", "Extra log lines", "Writes more detail to RE_Kenshi_log.txt", 0, 0);
    api->toggle(api, SEC, "ShowColliders", "Show collision shapes",
                "Developer view: draws the body collision capsules as spheres at their ends", 0, 0);
    api->toggle(api, SEC, "ShowHullPoints", "Show fitted armour points",
                "Developer view: dots on a sample of the worn armour's vertices used by 'Fit collision to worn gear'", 0, 0);
    api->integer(api, SEC, "HullPercentile", "Gear fit size %",
                 "Fit collision to worn gear: which share of the armour surface fits inside the shapes. Lower = slimmer", Pct(d.hullPercentile), 50, 90, 0);
    api->toggle(api, SEC, "ClothScan", "Show loose cloth parts",
                "Developer view (auto-cloth step 2): dots on the parts of your squad's worn gear that hang away from the body (tails, hems, capes)", 0, 0);
    api->integer(api, SEC, "ClothLoosePct", "Loose-part distance",
                 "Show loose cloth parts: how far beyond the bare body counts as loose, below the hips (hundredths of a unit; 1.6x that above the hips)",
                 Pct(d.clothLoose), 30, 300, 0);
    api->toggle(api, SEC, "ClothCopy", "Swap loose gear for LEAF copies",
                "Developer test (auto-cloth steps 3+4): LEAF hides each worn item that has loose parts and draws its own copy in its place. Nothing moves yet: the copy should look exactly like the original", 0, 0);
    api->toggle(api, SEC, "ClothCopyBeside", "Show LEAF copies beside the original",
                "Developer view for 'Swap loose gear for LEAF copies': the copy walks next to the character instead of replacing the item, so both can be compared", 0, 0);
    api->toggle(api, SEC, "ClothWobble", "Cloth wobble test (hem waves)",
                "Developer test for 'Swap loose gear for LEAF copies': LEAF's copy gets its own mesh and the part below the hips waves back and forth. Proves LEAF can move a garment's vertices in game. Applies to copies made after turning it on (change outfit or toggle the swap)", 0, 0);
    api->integer(api, SEC, "ClothCopyMethod", "LEAF copy method",
                 "Developer test for 'Swap loose gear for LEAF copies': 1 = LEAF's own skeleton with the body's proportions (default), 0 = share the body's skeleton (disturbs weapons), 2 = own skeleton, matched by maths (older)",
                 d.clothCopyMethod, 0, 2, 0);
    api->toggle(api, SEC, "TestFlap", "Cloth test flap",
                "Developer test: hangs a waving test panel on the back of bead wearers. Re-equip the beads after changing", 0, 0);
}
#endif // LEAF_WITH_MCM
