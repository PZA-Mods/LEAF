// SlotDedupe.h - one worn mesh belongs to one equipment slot. Author: PZA. Part of LEAF (GPLv3 or later).
// LEAF finds the mesh of each slot by scanning the slot's record for a known mesh pointer. An EMPTY slot's record holds
// none, so the scan runs on into the neighbouring record and returns that slot's mesh (log 2026-11-13: "shirt=
// backpack_small_m.mesh" beside "backpack_attach=backpack_small_m.mesh" on Lord Yi after a cape came off; the backpack
// then counted as body armour and the poncho ballooned). A mesh found for two slots stays with the slot whose record
// holds it nearest its start; on a tie the earlier slot keeps it. Pure logic: tests/test_slotdedupe.cpp.
#pragma once

namespace leaf
{
namespace slots
{
    // ent[i] = which mesh slot i found, off[i] = how far into the slot's record. keep[i] out. Returns the number dropped.
    inline int Dedupe(const int* ent, const int* off, int n, bool* keep)
    {
        int dropped = 0;
        for (int i = 0; i < n; ++i) keep[i] = true;
        for (int i = 0; i < n; ++i)
            for (int j = i + 1; j < n; ++j)
                if (keep[i] && keep[j] && ent[i] == ent[j]) { if (off[j] < off[i]) keep[i] = false; else keep[j] = false; ++dropped; }
        return dropped;
    }
}
}
