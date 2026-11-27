// BeadsConfig.h - tunables for LEAF. Author: PZA. Part of LEAF (GPLv3 or later).
#pragma once

namespace leaf
{
    // How the beads are recognised. An item matches if EITHER its GameData
    // stringID equals BEADS_STRING_ID OR its GameData name equals BEADS_NAME.
    // (stringID is what the FCS shows as the item's "String ID".)
    static const char* const BEADS_STRING_ID = "4-OkranitePrayerBeads.mod";
    static const char* const BEADS_NAME      = "Okranite Prayer Beads";

    // Real-time interval between scans/log lines (milliseconds).
    static const unsigned long long SCAN_INTERVAL_MS = 2000ULL;

    // Upper bound on how many wearer names go into one log line.
    static const unsigned int MAX_NAMES_PER_LINE = 32;

    // Log prefix (shows up in RE_Kenshi_log.txt).
    static const char* const LOG_PREFIX = "[LEAF] ";
}
