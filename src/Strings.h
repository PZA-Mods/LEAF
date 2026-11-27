// Strings.h - LEAF's user-visible text in the player's language (English, Russian, Chinese, Japanese).
// Author: PZA. Licence: GPLv3 or later.
//
// Every string the player sees goes through T(id). The English text is compiled in (src\StringList.h); the other
// languages are UTF-8 files next to the DLL: lang\ru.txt, lang\zh.txt, lang\ja.txt ("key = text"). The language
// follows Kenshi's own (settings.cfg "language=ru_RU", read once at start), overridden by LEAF.ini
// Language=auto|en|ru|zh|ja. A text missing from the file falls back to English and is logged once.
// Log lines stay English. Changing the language needs a game restart (the window builds its captions once).
#pragma once

namespace leaf
{
    enum StrId
    {
#define LEAF_STR(id, key, font, width, english) id,
#include "StringList.h"
#undef LEAF_STR
        S_COUNT
    };

    void Strings_Init();                 // once, after LoadSettings (reads LEAF.ini Language and Kenshi's settings.cfg)
    const char* T(StrId id);             // UTF-8 text in the current language; never NULL
    // T(id) with {1}..{3} replaced by a1..a3 (NULL = empty); out is always terminated, cut on a UTF-8 boundary
    const char* TF(char* out, int n, StrId id, const char* a1, const char* a2 = 0, const char* a3 = 0,
                   const char* a4 = 0, const char* a5 = 0);
    const char* Strings_Lang();          // "en", "ru", "zh" or "ja": the language in use
    bool Strings_Latin();                // true when the language in use is written in ASCII (English)
}
