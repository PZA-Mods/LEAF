// RigConvention.h - finds LEAF Rig Convention rigs in a skeleton's bone names (LEAF 1.0 item 3, data API core).
// Author: PZA. Licence: GPLv3 or later.
//
// The convention (design doc, "LEAF Rig Convention"):
//   LEAF_cloth_<name>_r<row>_c<col>   a cloth grid; row 0 is pinned. Optional LEAF_cloth_<name>_root.
//   LEAF_chain_<name>_01 .. _NN       a chain (ponytail, braid, tassel, strap), numbered from 01 without gaps.
// <name>: 1..MAX_NAME-1 characters from [A-Za-z0-9_-]; it may itself contain underscores (parsed from the end).
//
// Pure code: no Kenshi, Ogre or STL types, so the fuzzer and the plugin compile the same header (VS2010).
// Every rig is checked whole: a cloth grid must have every cell r0..R-1 x c0..C-1 exactly once, with R and C inside
// GridCloth's limits; a chain must run 01..N without gaps or repeats. A broken rig is rejected with a reason (the
// caller logs it: "a rule that never logs is a failed test"); good rigs next to it are still accepted.
// DiscoverRigs (below) adds the parent check (CheckParents: loops, out-of-range parents, cells / links hanging from the
// wrong bone of their own rig) and reports each rig's anchor bone and parenting style. Spec: docs/LEAF-modder-spec.md.
#pragma once
#include <string.h>

namespace leaf { namespace rig {

enum { MAX_NAME = 48, MAX_ROWS = 14, MAX_COLS = 12,     // = GridCloth::MAX_ROWS / MAX_COLS
       MAX_CHAIN = 32,                                  // = ChainSim::MAX_PARTICLES
       MAX_RIGS = 8, MAX_REASONS = 8, MAX_INDEX = 99 };

// parenting (filled by DiscoverRigs; ScanBones leaves PARENT_UNCHECKED): FLAT = every rig bone hangs from a bone outside
// the rig (or the cloth root); CHAINED = each bone hangs from the one before it (link k-1, or the cell above in the same
// column); MIXED = some of each. anchor = the first bone outside the rig above row 0 / link 01 (-1: none, or unchecked).
enum { PARENT_UNCHECKED = 0, PARENT_FLAT = 1, PARENT_CHAINED = 2, PARENT_MIXED = 3 };
struct ClothRig { char name[MAX_NAME]; int rows, cols; int bone[MAX_ROWS][MAX_COLS]; int root; int anchor, parenting; };
struct ChainRig { char name[MAX_NAME]; int n; int bone[MAX_CHAIN]; int anchor, parenting; };

struct Scan
{
    ClothRig cloth[MAX_RIGS]; int nCloth;
    ChainRig chain[MAX_RIGS]; int nChain;
    int conventionBones;   // bones whose name starts with LEAF_cloth_ / LEAF_chain_
    int malformed;         // of those, names that don't parse
    int rejectedRigs;      // rigs dropped as a whole (incomplete, too big, duplicates, too many rigs)
    char reason[MAX_REASONS][112]; int nReasons;
};

namespace detail {

inline bool NameChar(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; }

// parses 1-3 decimal digits in s[0..len); -1 if not exactly that
inline int Digits(const char* s, int len)
{
    if (len < 1 || len > 3) return -1;
    int v = 0;
    for (int i = 0; i < len; ++i) { if (s[i] < '0' || s[i] > '9') return -1; v = v * 10 + (s[i] - '0'); }
    return v;
}

inline bool CopyName(char* dst, const char* s, int len)
{
    if (len < 1 || len >= MAX_NAME) return false;
    for (int i = 0; i < len; ++i) if (!NameChar(s[i])) return false;
    memcpy(dst, s, len); dst[len] = 0;
    return true;
}

// "<name>_r<R>_c<C>" or "<name>_root" (the part after "LEAF_cloth_"); kind: 1 cell, 2 root, 0 malformed
inline int ParseCloth(const char* s, char* name, int& r, int& c)
{
    int len = (int)strlen(s);
    if (len > 5 && strcmp(s + len - 5, "_root") == 0) return CopyName(name, s, len - 5) ? 2 : 0;
    int pc = -1; for (int i = len - 1; i >= 0; --i) if (s[i] == '_') { pc = i; break; }
    if (pc < 0 || pc + 1 >= len || s[pc + 1] != 'c') return 0;
    c = Digits(s + pc + 2, len - pc - 2); if (c < 0) return 0;
    int pr = -1; for (int i = pc - 1; i >= 0; --i) if (s[i] == '_') { pr = i; break; }
    if (pr < 0 || s[pr + 1] != 'r') return 0;
    r = Digits(s + pr + 2, pc - pr - 2); if (r < 0) return 0;
    return CopyName(name, s, pr) ? 1 : 0;
}

// "<name>_<NN>" (the part after "LEAF_chain_"); false if malformed
inline bool ParseChain(const char* s, char* name, int& k)
{
    int len = (int)strlen(s);
    int p = -1; for (int i = len - 1; i >= 0; --i) if (s[i] == '_') { p = i; break; }
    if (p < 0) return false;
    k = Digits(s + p + 1, len - p - 1); if (k < 0) return false;
    return CopyName(name, s, p);
}

inline void Reason(Scan& out, const char* kind, const char* name, const char* why)
{
    ++out.rejectedRigs;
    if (out.nReasons >= MAX_REASONS) return;
    char* d = out.reason[out.nReasons++];
    int n = 0; const char* parts[5] = { kind, " '", name, "': ", why };
    for (int p = 0; p < 5; ++p) for (const char* q = parts[p]; *q && n < 111; ++q) d[n++] = *q;
    d[n] = 0;
}

// working state for one candidate rig (names seen so far)
struct Pending { char name[MAX_NAME]; bool cloth; int maxR, maxC, root; bool bad; char why[64];
                 int cell[MAX_ROWS][MAX_COLS]; int link[MAX_CHAIN + 1]; };

inline void SetBad(Pending& p, const char* why) { if (!p.bad) { p.bad = true; strncpy(p.why, why, 63); p.why[63] = 0; } }

} // namespace detail

// names: the skeleton's bone names in bone-index order (null entries are skipped); count: number of bones
inline void ScanBones(const char* const* names, int count, Scan& out)
{
    using namespace detail;
    memset(&out, 0, sizeof(out));
    static const int MAXP = MAX_RIGS * 2;
    Pending pend[MAXP]; int np = 0; bool overflow = false;
    for (int b = 0; b < count; ++b)
    {
        const char* nm = names ? names[b] : 0;
        if (!nm) continue;
        bool cloth = strncmp(nm, "LEAF_cloth_", 11) == 0, chain = strncmp(nm, "LEAF_chain_", 11) == 0;
        if (!cloth && !chain) continue;
        ++out.conventionBones;
        char name[MAX_NAME]; int r = -1, c = -1, k = -1, kind = 0;
        if (cloth) kind = ParseCloth(nm + 11, name, r, c);
        else kind = ParseChain(nm + 11, name, k) ? 3 : 0;
        if (!kind) { ++out.malformed; continue; }
        int i = 0; for (; i < np; ++i) if (pend[i].cloth == cloth && strcmp(pend[i].name, name) == 0) break;
        if (i == np)
        {
            if (np == MAXP) { overflow = true; continue; }
            Pending& p = pend[np++]; memset(&p, 0, sizeof(p)); strcpy(p.name, name); p.cloth = cloth; p.root = -1;
            for (int y = 0; y < MAX_ROWS; ++y) for (int x = 0; x < MAX_COLS; ++x) p.cell[y][x] = -1;
            for (int j = 0; j <= MAX_CHAIN; ++j) p.link[j] = -1;
        }
        Pending& p = pend[i];
        if (kind == 2) { if (p.root >= 0) SetBad(p, "two root bones"); else p.root = b; }
        else if (kind == 1)
        {
            if (r >= MAX_ROWS || c >= MAX_COLS) { SetBad(p, "grid larger than 14 rows x 12 columns"); continue; }
            if (p.cell[r][c] >= 0) { SetBad(p, "a grid cell named twice"); continue; }
            p.cell[r][c] = b; if (r > p.maxR) p.maxR = r; if (c > p.maxC) p.maxC = c;
        }
        else
        {
            if (k < 1 || k > MAX_CHAIN) { SetBad(p, "chain numbers must run 01..32"); continue; }
            if (p.link[k] >= 0) { SetBad(p, "a chain link named twice"); continue; }
            p.link[k] = b; if (k > p.maxR) p.maxR = k;
        }
    }
    if (overflow) Reason(out, "skeleton", "*", "more than 16 rig names; the rest are ignored");
    for (int i = 0; i < np; ++i)
    {
        Pending& p = pend[i];
        if (!p.bad && p.cloth)
        {
            int R = p.maxR + 1, C = p.maxC + 1;
            if (R < 2 || C < 2) SetBad(p, "a cloth grid needs at least 2 rows and 2 columns");
            for (int y = 0; y < R && !p.bad; ++y) for (int x = 0; x < C; ++x) if (p.cell[y][x] < 0) { SetBad(p, "grid has a missing cell"); break; }
        }
        if (!p.bad && !p.cloth)
        {
            if (p.maxR < 2) SetBad(p, "a chain needs at least 2 links");
            for (int k = 1; k <= p.maxR && !p.bad; ++k) if (p.link[k] < 0) SetBad(p, "chain has a gap in its numbers");
        }
        if (p.bad) { Reason(out, p.cloth ? "cloth" : "chain", p.name, p.why); continue; }
        if (p.cloth)
        {
            if (out.nCloth >= MAX_RIGS) { Reason(out, "cloth", p.name, "more than 8 cloth rigs on one skeleton"); continue; }
            ClothRig& g = out.cloth[out.nCloth++];
            strcpy(g.name, p.name); g.rows = p.maxR + 1; g.cols = p.maxC + 1; g.root = p.root; g.anchor = -1; g.parenting = PARENT_UNCHECKED;
            for (int y = 0; y < MAX_ROWS; ++y) for (int x = 0; x < MAX_COLS; ++x) g.bone[y][x] = (y < g.rows && x < g.cols) ? p.cell[y][x] : -1;
        }
        else
        {
            if (out.nChain >= MAX_RIGS) { Reason(out, "chain", p.name, "more than 8 chains on one skeleton"); continue; }
            ChainRig& h = out.chain[out.nChain++];
            strcpy(h.name, p.name); h.n = p.maxR; h.anchor = -1; h.parenting = PARENT_UNCHECKED;
            for (int k = 0; k < MAX_CHAIN; ++k) h.bone[k] = (k < h.n) ? p.link[k + 1] : -1;
        }
    }
}

namespace detail {

inline bool CellOf(const ClothRig& g, int b, int& r, int& c)
{
    for (int y = 0; y < g.rows; ++y) for (int x = 0; x < g.cols; ++x) if (g.bone[y][x] == b) { r = y; c = x; return true; }
    return false;
}
inline int LinkOf(const ChainRig& h, int b) { for (int k = 0; k < h.n; ++k) if (h.bone[k] == b) return k; return -1; }
// true if walking up from b reaches the skeleton root in at most count steps (no loop, every index in range)
inline bool ParentsSane(const int* parents, int count, int b)
{
    for (int steps = 0; steps <= count; ++steps)
    {
        if (b < 0) return true;
        const int p = parents[b];
        if (p < -1 || p >= count || p == b) return false;
        b = p;
    }
    return false;
}

} // namespace detail

// Checks the parents of every rig ScanBones found (parents[b] = parent bone index of bone b, -1 for a skeleton root)
// and drops rigs that a driver can't pose, each with a reason:
//   - a parent index out of range, a bone that is its own parent, a parent loop;
//   - a cloth cell hanging from a cell of its own grid that is not the cell directly above it (same column);
//     a row-0 cell hanging from any cell of its grid; the root hanging from one of its own cells;
//   - a chain link hanging from a link of its own chain other than the link before it.
// A rig may hang from a bone of ANOTHER rig (a tassel on a cape hem). Fills anchor and parenting for the rigs it keeps.
inline void CheckParents(const int* parents, int count, Scan& out)
{
    using namespace detail;
    if (!parents) return;
    int keep = 0;
    for (int i = 0; i < out.nCloth; ++i)
    {
        ClothRig& g = out.cloth[i];
        const char* why = 0; int flat = 0, chained = 0;
        if (g.root >= 0)
        {
            int pr, pc; const int rp = parents[g.root];
            if (rp >= 0 && rp < count && CellOf(g, rp, pr, pc)) why = "the root hangs from one of its own cells";
            else if (!ParentsSane(parents, count, g.root)) why = "a parent index is out of range or loops";
        }
        for (int y = 0; y < g.rows && !why; ++y) for (int x = 0; x < g.cols && !why; ++x)
        {
            const int b = g.bone[y][x];
            if (b < 0 || b >= count || !ParentsSane(parents, count, b)) { why = "a parent index is out of range or loops"; break; }
            int pr, pc; const int p = parents[b];
            if (p >= 0 && CellOf(g, p, pr, pc))
            {
                if (pr == y - 1 && pc == x) ++chained;
                else why = y == 0 ? "a row-0 (pinned) cell hangs from a cell of its own grid"
                                  : "a cell hangs from a cell of its grid other than the one directly above it";
            }
            else ++flat;
        }
        if (why) { Reason(out, "cloth", g.name, why); continue; }
        g.parenting = chained == 0 ? PARENT_FLAT : (chained == (g.rows - 1) * g.cols ? PARENT_CHAINED : PARENT_MIXED);
        g.anchor = parents[g.bone[0][0]];
        if (keep != i) out.cloth[keep] = g;
        ++keep;
    }
    out.nCloth = keep; keep = 0;
    for (int i = 0; i < out.nChain; ++i)
    {
        ChainRig& h = out.chain[i];
        const char* why = 0; int chained = 0;
        for (int k = 0; k < h.n && !why; ++k)
        {
            const int b = h.bone[k];
            if (b < 0 || b >= count || !ParentsSane(parents, count, b)) { why = "a parent index is out of range or loops"; break; }
            const int pk = parents[b] >= 0 ? LinkOf(h, parents[b]) : -1;
            if (pk < 0) continue;
            if (pk == k - 1) ++chained;
            else why = k == 0 ? "link 01 (pinned) hangs from a link of its own chain" : "a link hangs from a link of its chain other than the one before it";
        }
        if (why) { Reason(out, "chain", h.name, why); continue; }
        h.parenting = chained == 0 ? PARENT_FLAT : (chained == h.n - 1 ? PARENT_CHAINED : PARENT_MIXED);
        h.anchor = parents[h.bone[0]];
        if (keep != i) out.chain[keep] = h;
        ++keep;
    }
    out.nChain = keep;
}

// Generic discovery: every LEAF rig on a skeleton, validated by name (ScanBones) and, when parents is not null, by
// parenting (CheckParents). This is what the plugin calls for any worn mesh's skeleton.
inline void DiscoverRigs(const char* const* names, const int* parents, int count, Scan& out)
{
    ScanBones(names, count, out);
    CheckParents(parents, count, out);
}

// The plugin's pick: the cloth rig named 'name' if there is one (null / "" = any), and among those the first whose size
// is rows x cols (0 = any size). Returns the index into scan.cloth, or -1.
inline int FindCloth(const Scan& s, const char* name, int rows, int cols)
{
    for (int i = 0; i < s.nCloth; ++i)
    {
        const ClothRig& g = s.cloth[i];
        if (name && *name && strcmp(g.name, name) != 0) continue;
        if ((rows && g.rows != rows) || (cols && g.cols != cols)) continue;
        return i;
    }
    return -1;
}
inline int FindChain(const Scan& s, const char* name)
{
    for (int i = 0; i < s.nChain; ++i) if (!name || !*name || strcmp(s.chain[i].name, name) == 0) return i;
    return -1;
}

}} // namespace leaf::rig
