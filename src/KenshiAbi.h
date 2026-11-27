// KenshiAbi.h - toolset-independent access to Kenshi data. Author: PZA. Part of LEAF (GPLv3 or later).
//
// WHY THIS FILE EXISTS
// --------------------
// kenshi_x64.exe and KenshiLib are built with MSVC 2010 (toolset v100). In that
// ABI a std::string is 0x28 bytes on x64. Proof from KenshiLib's own headers:
//     KenshiLib/Include/kenshi/GameData.h  (GameDataHeader)
//         std::string name;   // 0x0 Member
//         std::string author; // 0x28 Member
//     KenshiLib/Include/kenshi/RootObjectBase.h
//         std::string displayName; // 0x18 Member
//         GameData* data;          // 0x40 Member
// With v143 (VS2022) std::string is only 0x20 bytes, so when this plugin is
// compiled with v143:
//   * any header member that comes AFTER a std::string / std::vector / std::map
//     member is at the WRONG offset if you access it as obj->member;
//   * any KenshiLib/game function that takes or returns std::string (or other
//     std containers) BY VALUE OR REFERENCE must not be called
//     (e.g. RootObjectBase::getName(), Character::getBoneWorldPosition(const std::string&),
//      FactionManager::getFactionByName(const std::string&), DebugLog(const std::string&)).
// Pointer / bool / float / int functions are fine (that is what BetterPhysics,
// a working v14x-built plugin, restricts itself to).
//
// So this plugin reads strings and post-string members by RAW OFFSET (offsets
// copied from the "// 0xNN Member" comments in the KenshiLib headers). This
// works identically under v100 and v143.
#pragma once

#include <stddef.h>
#include <string.h>

namespace leaf
{
    // ---- Offsets (from KenshiLib headers, Kenshi 1.0.65 x64) -------------------
    // RootObjectBase.h : std::string displayName; // 0x18 Member
    static const size_t OFF_RootObjectBase_displayName = 0x18;
    // RootObjectBase.h : GameData* data; // 0x40 Member
    static const size_t OFF_RootObjectBase_data        = 0x40;
    // GameData.h (class GameData) : std::string name; // 0x28 Member
    static const size_t OFF_GameData_name              = 0x28;
    // GameData.h (class GameData) : std::string stringID; // 0x58 Member
    static const size_t OFF_GameData_stringID          = 0x58;
    // GameWorld.h : FactionManager* factionMgr; // 0x4A8 Member   (TODO a)
    static const size_t OFF_GameWorld_factionMgr       = 0x4A8;
    // Faction.h : FactionRelations* relations; // 0x78 Member     (TODO a)
    static const size_t OFF_Faction_relations          = 0x78;

    template <typename T>
    inline T ReadAt(const void* base, size_t offset)
    {
        return *reinterpret_cast<const T*>(reinterpret_cast<const char*>(base) + offset);
    }

    // ---- VS2010 x64 std::string<char> layout -----------------------------------
    // Total size 0x28 is CONFIRMED by the header offsets above.
    // The internal order below is from the VS2010 <xstring> _String_val:
    //     union { char _Buf[16]; char* _Ptr; } _Bx;  // +0x00
    //     size_t _Mysize;                             // +0x10
    //     size_t _Myres;                              // +0x18  (capacity)
    //     allocator _Alval;                           // +0x20  (empty, padded)
    // Inline buffer is used while _Myres < 16.
    // UNVERIFIED IN-GAME: if names come out empty / as garbage in the log, this
    // order is wrong (the alternative is allocator-first: +0x08 buf, +0x18 size,
    // +0x20 res). ReadKenshiString() sanity-checks and returns false rather than
    // reading wild memory.
    static const size_t KSTR_OFF_BUF  = 0x00;
    static const size_t KSTR_OFF_SIZE = 0x10;
    static const size_t KSTR_OFF_RES  = 0x18;
    static const size_t KSTR_INLINE_CAP = 15;   // _BUF_SIZE(16) - 1
    static const size_t KSTR_MAX_SANE   = 4096; // names/IDs are short

#if defined(_MSC_VER) && (_MSC_VER == 1600)
}
#include <string>
namespace leaf
{
    // When built with the real v100 toolset we can check the size claim at compile time.
    static_assert(sizeof(std::string) == 0x28, "Unexpected VS2010 std::string size");
#endif

    // Copies the Kenshi (VS2010) std::string located at 'strAddr' into 'out'
    // (always NUL-terminated, truncated to outCap-1). Returns false if the
    // object does not look like a valid string. May fault on a bad pointer:
    // call it inside the plugin's __try guard.
    inline bool ReadKenshiString(const void* strAddr, char* out, size_t outCap)
    {
        if (!out || outCap == 0) return false;
        out[0] = '\0';
        if (!strAddr) return false;

        const size_t size = ReadAt<size_t>(strAddr, KSTR_OFF_SIZE);
        const size_t res  = ReadAt<size_t>(strAddr, KSTR_OFF_RES);
        if (res < KSTR_INLINE_CAP || size > res || size > KSTR_MAX_SANE)
            return false;

        const char* chars;
        if (res <= KSTR_INLINE_CAP)
            chars = reinterpret_cast<const char*>(strAddr) + KSTR_OFF_BUF;     // small-string buffer
        else
            chars = ReadAt<const char*>(strAddr, KSTR_OFF_BUF);                 // heap pointer
        if (!chars) return false;

        size_t n = size < (outCap - 1) ? size : (outCap - 1);
        memcpy(out, chars, n);
        out[n] = '\0';
        return true;
    }

    inline bool ReadKenshiStringMember(const void* obj, size_t offset, char* out, size_t outCap)
    {
        if (!obj) { if (out && outCap) out[0] = '\0'; return false; }
        return ReadKenshiString(reinterpret_cast<const char*>(obj) + offset, out, outCap);
    }
}
