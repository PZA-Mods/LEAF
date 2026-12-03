// LeafJson.h - LEAF's leaf.json reader (LEAF 1.0 item 3, the data API). Author: PZA. Part of LEAF (GPLv3 or later).
//
// Three layers, all pure C++03 (VS2010 v100, VS2022, g++), header-only, no Kenshi / Ogre code:
//   leaf::json   a small STRICT JSON parser (RFC 8259) with hard caps: file size, nesting depth, string length, items
//                per array / object, total values, number length. Every error names its line and column. Accepted
//                extras: a UTF-8 byte-order mark at the start (Windows editors write one). Rejected on purpose, each with
//                its own message: comments, trailing commas, single quotes, duplicate keys, leading zeros, NaN/Infinity,
//                numbers outside double range, raw control characters in strings, bad UTF-8 (overlong, surrogates,
//                > U+10FFFF), lone \u surrogates, \u0000, UTF-16 files, text after the value.
//   leaf::data   the leaf.json schema ("leaf": 1) on top: per item rules (match by mesh file name and/or item string
//                id), which rig source to use, tuning (preset, stiffness, looseness, wind drag, max swing, pins,
//                colliders, layer), per-rig tuning, JSON-defined chain attachments, the auto-cloth opt-out, credits.
//                Unknown keys are WARNINGS (keys starting with '_' are comments and are ignored silently); a bad value
//                drops that one item with an error (the other items still load); out-of-range numbers are clamped with
//                a warning. A JSON syntax error or a missing / newer "leaf" version rejects the whole file.
//   leaf::data::Decide   the rig-source precedence as a pure function with its log line:
//                FCS record (stub) > leaf.json > Rig Convention bones > auto-cloth > none; an opt-out wins over auto-cloth.
// Public spec: docs/LEAF-modder-spec.md. Tests: tests/test_leafjson.cpp, tests/fuzz/fuzz_leafjson.cpp.
#pragma once
#include <string>
#include <vector>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <math.h>
#include <stdlib.h>

namespace leaf { namespace json {

enum Type { T_NULL, T_BOOL, T_NUM, T_STR, T_ARR, T_OBJ };

struct Limits
{
    size_t maxBytes;      // whole file
    int maxDepth;         // nested arrays / objects
    size_t maxString;     // decoded bytes per string (keys too)
    int maxItems;         // entries per array or object
    int maxNodes;         // values in the whole file
    int maxNumberChars;   // characters in one number literal
    Limits() : maxBytes(256 * 1024), maxDepth(24), maxString(1024), maxItems(1024), maxNodes(32768), maxNumberChars(40) {}
};

struct Node
{
    Type type; bool b; double num;
    std::string str;      // T_STR value
    std::string key;      // key when this node is an object member
    int first, next, count;   // first child, next sibling (-1 = none), number of children
    int line, col;
    Node() : type(T_NULL), b(false), num(0), first(-1), next(-1), count(0), line(0), col(0) {}
};

struct Doc
{
    std::vector<Node> nodes; int root;
    bool ok; std::string error; int errLine, errCol;
    Doc() : root(-1), ok(false), errLine(0), errCol(0) {}
    const Node& operator[](int i) const { return nodes[i]; }
    int Find(int obj, const char* key) const   // member of an object, -1 if missing
    {
        if (obj < 0 || nodes[obj].type != T_OBJ) return -1;
        for (int k = nodes[obj].first; k >= 0; k = nodes[k].next) if (nodes[k].key == key) return k;
        return -1;
    }
};

namespace detail {

inline void Fmt(std::string& out, const char* f, ...)
{
    char b[320]; va_list a; va_start(a, f);
#ifdef _MSC_VER
    _vsnprintf_s(b, sizeof(b), _TRUNCATE, f, a);
#else
    vsnprintf(b, sizeof(b), f, a);
#endif
    va_end(a); out = b;
}

struct Parser
{
    const unsigned char* s; size_t n, i; int line, col; const Limits& L; Doc& d; bool failed;
    Parser(const unsigned char* s_, size_t n_, const Limits& l, Doc& d_) : s(s_), n(n_), i(0), line(1), col(1), L(l), d(d_), failed(false) {}

    bool Fail(const char* msg, ...)
    {
        if (failed) return false;
        failed = true;
        char b[256]; va_list a; va_start(a, msg);
#ifdef _MSC_VER
        _vsnprintf_s(b, sizeof(b), _TRUNCATE, msg, a);
#else
        vsnprintf(b, sizeof(b), msg, a);
#endif
        va_end(a);
        d.errLine = line; d.errCol = col;
        Fmt(d.error, "line %d, column %d: %s", line, col, b);
        return false;
    }
    bool Eof() const { return i >= n; }
    void Adv()   // one byte; columns count characters (UTF-8 continuation bytes don't move the column)
    {
        if (i >= n) return;
        const unsigned char c = s[i++];
        if (c == '\n') { ++line; col = 1; } else if ((c & 0xC0) != 0x80) ++col;
    }
    bool What(const char* expected)   // error for the byte at i
    {
        if (Eof()) return Fail("unexpected end of file, expected %s (is the file cut short?)", expected);
        const unsigned char c = s[i];
        if (c == '/') return Fail("comments are not allowed in JSON (use a key starting with '_' as a comment)");
        if (c == '\'') return Fail("strings need double quotes, not single quotes");
        if (c >= 0x20 && c < 0x7F) return Fail("unexpected '%c', expected %s", (char)c, expected);
        return Fail("unexpected byte 0x%02X, expected %s", (unsigned)c, expected);
    }
    bool Ws()
    {
        while (!Eof()) { const unsigned char c = s[i]; if (c == ' ' || c == '\t' || c == '\n' || c == '\r') Adv(); else break; }
        return true;
    }
    int NewNode(Type t)
    {
        if ((int)d.nodes.size() >= L.maxNodes) { Fail("more than %d values in the file", L.maxNodes); return -1; }
        Node nd; nd.type = t; nd.line = line; nd.col = col; d.nodes.push_back(nd);
        return (int)d.nodes.size() - 1;
    }
    static int Hex(unsigned char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
    bool Hex4(unsigned& v)
    {
        v = 0;
        for (int k = 0; k < 4; ++k)
        {
            if (Eof()) return Fail("unexpected end of file inside a \\u escape");
            const int h = Hex(s[i]); if (h < 0) return Fail("a \\u escape needs 4 hex digits");
            v = v * 16 + (unsigned)h; Adv();
        }
        return true;
    }
    static void Put(std::string& o, unsigned cp)
    {
        if (cp < 0x80) o += (char)cp;
        else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
        else { o += (char)(0xF0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 0x3F)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
    }
    bool String(std::string& o)   // at the opening quote
    {
        o.clear(); Adv();
        for (;;)
        {
            if (o.size() > L.maxString) return Fail("string longer than %u bytes", (unsigned)L.maxString);
            if (Eof()) return Fail("unexpected end of file inside a string (missing closing \")");
            const unsigned char c = s[i];
            if (c == '"') { Adv(); break; }
            if (c < 0x20) return Fail(c == '\n' ? "line break inside a string (missing closing \"? or write \\n)" : "control character 0x%02X inside a string (write it as an escape)", (unsigned)c);
            if (c == '\\')
            {
                Adv(); if (Eof()) return Fail("unexpected end of file after '\\'");
                const unsigned char e = s[i];
                switch (e)
                {
                case '"': o += '"'; Adv(); break;   case '\\': o += '\\'; Adv(); break; case '/': o += '/'; Adv(); break;
                case 'b': o += '\b'; Adv(); break;  case 'f': o += '\f'; Adv(); break;  case 'n': o += '\n'; Adv(); break;
                case 'r': o += '\r'; Adv(); break;  case 't': o += '\t'; Adv(); break;
                case 'u':
                {
                    Adv(); unsigned v; if (!Hex4(v)) return false;
                    if (v >= 0xDC00 && v <= 0xDFFF) return Fail("lone low surrogate \\u%04X", v);
                    if (v >= 0xD800 && v <= 0xDBFF)
                    {
                        if (i + 1 >= n || s[i] != '\\' || s[i + 1] != 'u') return Fail("high surrogate \\u%04X without its low half", v);
                        Adv(); Adv(); unsigned lo; if (!Hex4(lo)) return false;
                        if (lo < 0xDC00 || lo > 0xDFFF) return Fail("high surrogate \\u%04X followed by \\u%04X (not a low surrogate)", v, lo);
                        v = 0x10000 + ((v - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    if (v == 0) return Fail("\\u0000 is not allowed");
                    Put(o, v); break;
                }
                default: return (e >= 0x20 && e < 0x7F) ? Fail("unknown escape '\\%c'", (int)e) : Fail("unknown escape byte 0x%02X", (unsigned)e);
                }
                continue;
            }
            if (c < 0x80) { o += (char)c; Adv(); continue; }
            // UTF-8: validate the whole sequence
            int len = 0; unsigned char lo2 = 0x80, hi2 = 0xBF;
            if (c >= 0xC2 && c <= 0xDF) len = 2;
            else if (c >= 0xE0 && c <= 0xEF) { len = 3; if (c == 0xE0) lo2 = 0xA0; if (c == 0xED) hi2 = 0x9F; }
            else if (c >= 0xF0 && c <= 0xF4) { len = 4; if (c == 0xF0) lo2 = 0x90; if (c == 0xF4) hi2 = 0x8F; }
            else return Fail("invalid UTF-8 byte 0x%02X (save the file as UTF-8)", (unsigned)c);
            if (i + len > n) return Fail("UTF-8 character cut off by the end of the file");
            for (int k = 1; k < len; ++k)
            {
                const unsigned char cc = s[i + k];
                const unsigned char lo = k == 1 ? lo2 : 0x80, hi = k == 1 ? hi2 : 0xBF;
                if (cc < lo || cc > hi) return Fail("invalid UTF-8 sequence starting with 0x%02X (save the file as UTF-8)", (unsigned)c);
            }
            for (int k = 0; k < len; ++k) { o += (char)s[i]; Adv(); }
        }
        if (o.size() > L.maxString) return Fail("string longer than %u bytes", (unsigned)L.maxString);
        return true;
    }
    // Grammar checked here byte by byte; the value comes from the CRT's strtod on a canonical copy "<digits>e<exp>"
    // (no decimal point, so the C locale's decimal separator can't change the result; correctly rounded).
    bool Number(double& v)
    {
        const size_t start = i;
        bool neg = false;
        if (s[i] == '-') { neg = true; Adv(); }
        if (Eof() || s[i] < '0' || s[i] > '9') return What("a digit");
        enum { MAXD = 60 };
        char buf[MAXD + 24]; int nb = 0; long e10 = 0;   // significant digits (no leading zeros), value = buf x 10^e10
        if (s[i] == '0')
        {
            Adv();
            if (!Eof() && s[i] >= '0' && s[i] <= '9') return Fail("numbers can't have leading zeros");
        }
        else
            while (!Eof() && s[i] >= '0' && s[i] <= '9') { if (nb < MAXD) buf[nb++] = (char)s[i]; else ++e10; Adv(); }
        if (!Eof() && s[i] == '.')
        {
            Adv();
            if (Eof() || s[i] < '0' || s[i] > '9') return Fail("a decimal point needs digits after it");
            while (!Eof() && s[i] >= '0' && s[i] <= '9')
            {
                if (nb == 0 && s[i] == '0') --e10;                    // 0.005: leading zeros only shift
                else if (nb < MAXD) { buf[nb++] = (char)s[i]; --e10; }
                Adv();
            }
        }
        if (!Eof() && (s[i] == 'e' || s[i] == 'E'))
        {
            Adv(); bool en = false;
            if (!Eof() && (s[i] == '+' || s[i] == '-')) { en = s[i] == '-'; Adv(); }
            if (Eof() || s[i] < '0' || s[i] > '9') return Fail("an exponent needs digits");
            long ex = 0;
            while (!Eof() && s[i] >= '0' && s[i] <= '9') { if (ex < 100000) ex = ex * 10 + (s[i] - '0'); Adv(); }
            e10 += en ? -ex : ex;
        }
        if ((int)(i - start) > L.maxNumberChars) return Fail("number longer than %d characters", L.maxNumberChars);
        if (!Eof() && ((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z') || s[i] == '.')) return What("',' or the end of the value after a number");
        while (nb > 0 && buf[nb - 1] == '0') { --nb; ++e10; }    // trailing zeros of the digits
        if (nb == 0) { v = neg ? -0.0 : 0.0; return true; }
        if (nb + e10 > 310) return Fail("number is too large");      // >= 10^310
        if (nb + e10 < -330) { v = neg ? -0.0 : 0.0; return true; }  // < 10^-330: underflows to 0
#ifdef _MSC_VER
        _snprintf_s(buf + nb, 24, _TRUNCATE, "e%ld", e10);
#else
        snprintf(buf + nb, 24, "e%ld", e10);
#endif
        const double r = strtod(buf, 0);
        if (!(r == r) || r > 1.7976931348623157e308) return Fail("number is too large");
        v = neg ? -r : r;
        return true;
    }
    bool Word(const char* w)
    {
        const size_t len = strlen(w);
        if (n - i < len || memcmp(s + i, w, len) != 0) return false;
        for (size_t k = 0; k < len; ++k) Adv();
        return true;
    }
    int Value(int depth)
    {
        Ws();
        if (Eof()) { What("a value"); return -1; }
        const unsigned char c = s[i];
        if (c == '{' || c == '[')
        {
            if (depth >= L.maxDepth) { Fail("nested deeper than %d levels", L.maxDepth); return -1; }
            const bool obj = c == '{';
            const int me = NewNode(obj ? T_OBJ : T_ARR); if (me < 0) return -1;
            Adv(); Ws();
            if (!Eof() && s[i] == (obj ? '}' : ']')) { Adv(); return me; }
            int prev = -1;
            for (;;)
            {
                std::string key;
                if (obj)
                {
                    Ws();
                    if (Eof() || s[i] != '"') { What("a key in double quotes"); return -1; }
                    const int kl = line, kc = col;
                    if (!String(key)) return -1;
                    for (int k = d.nodes[me].first; k >= 0; k = d.nodes[k].next)
                        if (d.nodes[k].key == key) { line = kl; col = kc; Fail("duplicate key \"%s\"", key.c_str()); return -1; }
                    Ws();
                    if (Eof() || s[i] != ':') { What("':' after the key"); return -1; }
                    Adv();
                }
                if (d.nodes[me].count >= L.maxItems) { Fail("more than %d entries in one %s", L.maxItems, obj ? "object" : "array"); return -1; }
                const int ch = Value(depth + 1); if (ch < 0) return -1;
                if (obj) d.nodes[ch].key = key;
                if (prev < 0) d.nodes[me].first = ch; else d.nodes[prev].next = ch;
                prev = ch; ++d.nodes[me].count;
                Ws();
                if (Eof()) { What(obj ? "',' or '}'" : "',' or ']'"); return -1; }
                if (s[i] == ',')
                {
                    Adv(); Ws();
                    if (!Eof() && (s[i] == '}' || s[i] == ']')) { Fail("trailing comma before '%c'", (char)s[i]); return -1; }
                    continue;
                }
                if (s[i] == (obj ? '}' : ']')) { Adv(); return me; }
                What(obj ? "',' or '}'" : "',' or ']'"); return -1;
            }
        }
        if (c == '"') { const int me = NewNode(T_STR); if (me < 0) return -1; std::string v; if (!String(v)) return -1; d.nodes[me].str = v; return me; }
        if (c == '-' || (c >= '0' && c <= '9')) { const int me = NewNode(T_NUM); if (me < 0) return -1; double v; if (!Number(v)) return -1; d.nodes[me].num = v; return me; }
        if (c == 't' || c == 'f' || c == 'n')
        {
            const int me = NewNode(c == 'n' ? T_NULL : T_BOOL); if (me < 0) return -1;
            if (Word("true")) { d.nodes[me].b = true; return me; }
            if (Word("false")) return me;
            if (Word("null")) return me;
        }
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) { Fail("unknown word (JSON has only true, false and null, all lowercase; no NaN or Infinity; strings need double quotes)"); return -1; }
        What("a value");
        return -1;
    }
};

} // namespace detail

// Parses data[0..len). On failure doc.ok is false and doc.error says where and why ("line 3, column 7: ...").
inline bool Parse(const char* data, size_t len, Doc& doc, const Limits& lim = Limits())
{
    doc = Doc();
    if (len > lim.maxBytes) { detail::Fmt(doc.error, "file is %u bytes, larger than the %u byte limit", (unsigned)len, (unsigned)lim.maxBytes); return false; }
    const unsigned char* s = (const unsigned char*)data; size_t n = data ? len : 0;
    if (n >= 2 && ((s[0] == 0xFF && s[1] == 0xFE) || (s[0] == 0xFE && s[1] == 0xFF))) { doc.errLine = 1; doc.errCol = 1; doc.error = "line 1, column 1: the file is UTF-16; save it as UTF-8"; return false; }
    if (n >= 3 && s[0] == 0xEF && s[1] == 0xBB && s[2] == 0xBF) { s += 3; n -= 3; }
    detail::Parser p(s, n, lim, doc);
    p.Ws();
    if (p.Eof()) { doc.errLine = p.line; doc.errCol = p.col; doc.error = "the file is empty"; return false; }
    doc.root = p.Value(0);
    if (doc.root >= 0) { p.Ws(); if (!p.Eof()) p.Fail("text after the end of the JSON value (one file holds one object)"); }
    doc.ok = !p.failed && doc.root >= 0;
    if (!doc.ok) { doc.root = -1; doc.nodes.clear(); }
    return doc.ok;
}

}} // namespace leaf::json

// =====================================================================================================================
namespace leaf { namespace data {

enum { MAX_CHAINS = 8, CHAIN_PREFIX_MAX = 47 };
enum { SCHEMA = 1, MAX_ITEMS = 512, MAX_CREDITS = 32, MAX_ATTACH = 8, MAX_RIG_TUNING = 16, MAX_PINS = 64,
       MAX_MESSAGES = 64, PIN_ROWS = 14, PIN_COLS = 12, PIN_LINKS = 32, ATTACH_LINKS = 32 };

enum Use { USE_DEFAULT, USE_BONES, USE_ATTACH, USE_AUTOCLOTH, USE_NONE };
inline const char* UseName(Use u) { static const char* n[] = { "default", "bones", "attach", "autocloth", "none" }; return n[u]; }

enum { H_PRESET = 1, H_STIFF = 2, H_LOOSE = 4, H_DRAG = 8, H_SWING = 16, H_COLL = 32, H_LAYER = 64, H_PINS = 128, H_GRAVITY = 256 };

struct Pins
{
    std::vector<int> rows, cellR, cellC, links;   // cloth rows, single cloth cells (row, col), chain links (1-based)
};

struct Tuning
{
    unsigned has;                 // H_* flags: which fields the file set
    std::string preset;           // "default" | "cape" | "heavy_cloak" | "light_cloth" | "bead_strand" | "hair" | "tail" | "cable"
    float stiffness, looseness;   // 0..1
    float windDrag;               // 0..4 (air drag; beads ~0.05, cloth ~1)
    float maxSwingDeg;            // 0..180
    float gravity;                // 0..4 (multiplier)
    bool colliders;               // body collision on / off
    int layer;                    // 0 skin, 1 belt, 2 over, 3 outermost
    Pins pins;
    Tuning() : has(0), stiffness(0.5f), looseness(0.5f), windDrag(1.0f), maxSwingDeg(90.0f), gravity(1.0f), colliders(true), layer(2) {}
};

// later fields win: b's set fields overwrite a's
inline void Overlay(Tuning& a, const Tuning& b)
{
    if (b.has & H_PRESET) a.preset = b.preset;
    if (b.has & H_STIFF) a.stiffness = b.stiffness;
    if (b.has & H_LOOSE) a.looseness = b.looseness;
    if (b.has & H_DRAG) a.windDrag = b.windDrag;
    if (b.has & H_SWING) a.maxSwingDeg = b.maxSwingDeg;
    if (b.has & H_GRAVITY) a.gravity = b.gravity;
    if (b.has & H_COLL) a.colliders = b.colliders;
    if (b.has & H_LAYER) a.layer = b.layer;
    if (b.has & H_PINS) a.pins = b.pins;
    a.has |= b.has;
}

struct RigTuning { std::string rig; Tuning t; };   // rig = Rig Convention <name>, or "*" for every rig of the item

struct Attach                                   // a chain LEAF builds itself (no bones in the mesh needed)
{
    std::string name, bone, piece;              // rig name, body bone it hangs from, optional piece mesh file
    float offset[3];                            // hang point in that bone's space (model units)
    int links; float length;                    // 2..32 links, total length (model units)
    Tuning t;
    Attach() : links(0), length(0) { offset[0] = offset[1] = offset[2] = 0; }
};

// "spread" (2026-11-28, PZA's Valkyrie Harness): a hand rig's grids turned open by the wearer's speed (CapeRig.h MakeSpread,
// CapeStep.h SpreadUpdate): folded below from_speed, fully open at full_speed and above (m/s), eased over ease seconds; while
// open the grid's shape hold moves toward hold. rigs: per grid name, the direction its long axis points when open (model space:
// +x the wearer's left, +y up, +z front).
struct SpreadDir { std::string rig; float dir[3]; SpreadDir() { dir[0] = dir[1] = dir[2] = 0; } };
struct SpreadRule
{
    bool on; float fromMps, fullMps, easeS, hold;
    std::vector<SpreadDir> rigs;
    SpreadRule() : on(false), fromMps(3.5f), fullMps(6.0f), easeS(0.4f), hold(0.5f) {}
    const float* DirFor(const char* rig) const { if (!rig) return 0; for (size_t i = 0; i < rigs.size(); ++i) if (rigs[i].rig == rig) return rigs[i].dir; return 0; }
};

// "flight" (2026-11-29, PZA's Valkyrie Harness + WASD and Controller Support's flight; CapeRig.h FlightSpread, CapeStep.h
// FlightUpdate): while the wearer flies, the spreading grids hover fully open with a beat, sweep to "cruise" and tuck to "dive"
// (their own directions per grid; a grid not named keeps the open pose). Needs "spread" (the open pose and the grids that move).
struct FlightRule
{
    bool on; float easeS, hoverHz, hoverDeg, cruiseHz, cruiseDeg, fadeFromMps, fadeToMps;
    std::vector<SpreadDir> cruise, dive;
    FlightRule() : on(false), easeS(0.3f), hoverHz(4.0f), hoverDeg(25.0f), cruiseHz(2.0f), cruiseDeg(8.0f), fadeFromMps(10.0f), fadeToMps(20.0f) {}
    static const float* Find(const std::vector<SpreadDir>& v, const char* rig) { if (!rig) return 0; for (size_t i = 0; i < v.size(); ++i) if (v[i].rig == rig) return v[i].dir; return 0; }
    const float* CruiseFor(const char* rig) const { return Find(cruise, rig); }
    const float* DiveFor(const char* rig) const { return Find(dive, rig); }
};

struct ItemRule
{
    std::string mesh, item;                     // mesh file name (lower-case, no folder) and/or item string id
    std::string rigMesh;                        // "rig_mesh": the cloth rig LEAF draws INSTEAD of the worn mesh (lower-case file
                                                // name); the worn mesh stays body-skinned, so Kenshi and portraits draw it right (F125)
    Use use;
    int autocloth;                              // -1 not set, 0 opted out, 1 allowed, 2 "force" (the whitelist, 2026-11-21: past the
                                                // armour-class rule and the 10% looseness gate; LEAF.ini's auto-cloth switch still applies)
    std::string feel;                           // optional "cloth" | "light" | "medium" | "heavy": overrides FCS armour class tuning
    bool cloak;                                 // optional true: whole-garment draped cloak sheet mode (AutoRig forceSheet + cape-level hem flutter)
    std::string pin;                            // optional "auto" | "top" | "rigid": Auto-Rig v2 geodesic attachment pinning
    bool wrap;                                  // optional true: seamless cylindrical wrapped grid for 360-deg skirts/ponchos
    Tuning tuning;                              // for every rig of the item
    std::vector<RigTuning> rigs;                // per rig name (or "*")
    std::vector<Attach> attach;
    std::vector<std::string> chains;            // "chains" (2026-11-27, Meitou only): lower-case bone-name prefixes of the BODY mesh's own
                                                // chains (Meitou's Sway_ convention) LEAF drives; at most MAX_CHAINS, each 1..47 characters
    SpreadRule spread;                          // optional "spread" (hand rigs)
    FlightRule flight;                          // optional "flight" (hand rigs with a spread; 2026-11-29)
    int line;
    ItemRule() : use(USE_DEFAULT), autocloth(-1), cloak(false), wrap(false), line(0) {}
};

// "chains": the index of the first prefix that a body bone's name starts with (case ignored, like Meitou's Sway_), or -1.
inline int ChainOf(const ItemRule* r, const char* bone)
{
    if (!r || !bone) return -1;
    for (size_t i = 0; i < r->chains.size(); ++i)
    {
        const std::string& p = r->chains[i];
        size_t j = 0;
        for (; j < p.size(); ++j)
        {
            char c = bone[j];
            if (!c) break;
            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
            if (c != p[j]) break;
        }
        if (!p.empty() && j == p.size()) return (int)i;
    }
    return -1;
}

// Optional "pin" mode -> AutoRig PinMode (0 legacy, 1 auto, 2 top, 3 rigid).
inline int PinModeOf(const ItemRule* r)
{
    if (!r || r->pin.empty()) return 0;
    if (r->pin == "auto") return 1;
    if (r->pin == "top") return 2;
    if (r->pin == "rigid") return 3;
    return 0;
}

// Optional "feel" override -> armour class index (0 cloth, 1 light, 2 medium, 3 heavy), or -1 if unset / unknown.
inline int FeelClassOf(const ItemRule* r)
{
    if (!r || r->feel.empty()) return -1;
    if (r->feel == "cloth") return 0;
    if (r->feel == "light") return 1;
    if (r->feel == "medium") return 2;
    if (r->feel == "heavy") return 3;
    return -1;
}

struct Credit { std::string name, role; };

struct File
{
    bool ok; std::string error;                 // ok = false: nothing from this file is used
    std::string label;                          // where it came from (for log lines)
    int version;
    std::string mod;                            // display name
    std::vector<Credit> credits;
    std::vector<ItemRule> items;
    std::vector<std::string> warnings, errors;  // errors: items dropped
    int droppedItems;
    File() : ok(false), version(0), droppedItems(0) {}
};

namespace detail {

using json::Doc; using json::Node;

inline std::string Lower(const std::string& s) { std::string o(s); for (size_t i = 0; i < o.size(); ++i) if (o[i] >= 'A' && o[i] <= 'Z') o[i] = (char)(o[i] - 'A' + 'a'); return o; }
inline std::string BaseName(const std::string& s) { size_t p = s.find_last_of("/\\"); return p == std::string::npos ? s : s.substr(p + 1); }
inline std::string MeshKey(const char* m) { return m ? Lower(BaseName(m)) : std::string(); }

struct Ctx
{
    const Doc& d; File& f;
    Ctx(const Doc& d_, File& f_) : d(d_), f(f_) {}
    void Msg(std::vector<std::string>& to, int node, const char* fmt, ...)
    {
        if ((int)to.size() >= MAX_MESSAGES) { if ((int)to.size() == MAX_MESSAGES) to.push_back("(more messages not shown)"); return; }
        char b[300]; va_list a; va_start(a, fmt);
#ifdef _MSC_VER
        _vsnprintf_s(b, sizeof(b), _TRUNCATE, fmt, a);
#else
        vsnprintf(b, sizeof(b), fmt, a);
#endif
        va_end(a);
        std::string s; json::detail::Fmt(s, "%s line %d: %s", f.label.c_str(), node >= 0 ? d[node].line : 0, b);
        to.push_back(s);
    }
    // keys outside 'known' (and not starting with '_') are warnings
    void Unknown(int obj, const char* const* known, const char* where)
    {
        for (int k = d[obj].first; k >= 0; k = d[k].next)
        {
            const std::string& key = d[k].key;
            if (!key.empty() && key[0] == '_') continue;
            bool ok = false; for (int j = 0; known[j]; ++j) if (key == known[j]) { ok = true; break; }
            if (!ok) Msg(f.warnings, k, "unknown key \"%s\" in %s (ignored; check the spelling)", key.c_str(), where);
        }
    }
    bool Num(int node, const char* key, float lo, float hi, float& out, std::string& err)
    {
        if (d[node].type != json::T_NUM) { json::detail::Fmt(err, "\"%s\" must be a number", key); return false; }
        double v = d[node].num;
        if (v < lo || v > hi) { Msg(f.warnings, node, "\"%s\" = %g is outside %g..%g; clamped", key, v, (double)lo, (double)hi); v = v < lo ? lo : hi; }
        out = (float)v; return true;
    }
    bool Int(int node, const char* key, int lo, int hi, int& out, std::string& err)
    {
        if (d[node].type != json::T_NUM || d[node].num != floor(d[node].num)) { json::detail::Fmt(err, "\"%s\" must be a whole number", key); return false; }
        const double v = d[node].num;
        if (v < lo || v > hi) { json::detail::Fmt(err, "\"%s\" = %g must be %d..%d", key, v, lo, hi); return false; }
        out = (int)v; return true;
    }
    bool Str(int node, const char* key, std::string& out, std::string& err, bool nonEmpty = true)
    {
        if (d[node].type != json::T_STR) { json::detail::Fmt(err, "\"%s\" must be a string", key); return false; }
        if (nonEmpty && d[node].str.empty()) { json::detail::Fmt(err, "\"%s\" must not be empty", key); return false; }
        out = d[node].str; return true;
    }
    bool IntList(int node, const char* key, int lo, int hi, std::vector<int>& out, std::string& err)
    {
        if (d[node].type != json::T_ARR) { json::detail::Fmt(err, "\"%s\" must be an array of whole numbers", key); return false; }
        if (d[node].count > MAX_PINS) { json::detail::Fmt(err, "\"%s\" has more than %d entries", key, (int)MAX_PINS); return false; }
        out.clear();
        for (int k = d[node].first; k >= 0; k = d[k].next) { int v; if (!Int(k, key, lo, hi, v, err)) return false; out.push_back(v); }
        return true;
    }
    bool Pins(int node, Tuning& t, std::string& err)
    {
        if (d[node].type != json::T_OBJ) { err = "\"pins\" must be an object like {\"rows\": [0]}"; return false; }
        static const char* const known[] = { "rows", "cells", "links", 0 };
        Unknown(node, known, "\"pins\"");
        data::Pins p; int k;
        if ((k = d.Find(node, "rows")) >= 0 && !IntList(k, "rows", 0, PIN_ROWS - 1, p.rows, err)) return false;
        if ((k = d.Find(node, "links")) >= 0 && !IntList(k, "links", 1, PIN_LINKS, p.links, err)) return false;
        if ((k = d.Find(node, "cells")) >= 0)
        {
            if (d[k].type != json::T_ARR || d[k].count > MAX_PINS) { json::detail::Fmt(err, "\"cells\" must be an array of up to %d [row, column] pairs", (int)MAX_PINS); return false; }
            for (int c = d[k].first; c >= 0; c = d[c].next)
            {
                if (d[c].type != json::T_ARR || d[c].count != 2) { err = "each entry of \"cells\" must be [row, column]"; return false; }
                int r, cc; const int a = d[c].first;
                if (!Int(a, "cells row", 0, PIN_ROWS - 1, r, err) || !Int(d[a].next, "cells column", 0, PIN_COLS - 1, cc, err)) return false;
                p.cellR.push_back(r); p.cellC.push_back(cc);
            }
        }
        if (p.rows.empty() && p.cellR.empty() && p.links.empty()) Msg(f.warnings, node, "\"pins\" pins nothing; LEAF keeps its default pins (row 0 / link 1)");
        else { t.pins = p; t.has |= H_PINS; }
        return true;
    }
    bool Tune(int obj, Tuning& t, std::string& err)   // reads the tuning keys present in obj (any object that may hold them)
    {
        int k;
        if ((k = d.Find(obj, "preset")) >= 0)
        {
            std::string p; if (!Str(k, "preset", p, err)) return false;
            static const char* const presets[] = { "default", "cape", "heavy_cloak", "light_cloth", "bead_strand", "hair", "tail", "cable", 0 };
            bool ok = false; for (int j = 0; presets[j]; ++j) if (p == presets[j]) ok = true;
            if (!ok) Msg(f.warnings, k, "unknown preset \"%s\" (known: default, cape, heavy_cloak, light_cloth, bead_strand, hair, tail, cable); ignored", p.c_str());
            else { t.preset = p; t.has |= H_PRESET; }
        }
        if ((k = d.Find(obj, "stiffness")) >= 0) { if (!Num(k, "stiffness", 0, 1, t.stiffness, err)) return false; t.has |= H_STIFF; }
        if ((k = d.Find(obj, "looseness")) >= 0) { if (!Num(k, "looseness", 0, 1, t.looseness, err)) return false; t.has |= H_LOOSE; }
        if ((k = d.Find(obj, "wind_drag")) >= 0) { if (!Num(k, "wind_drag", 0, 4, t.windDrag, err)) return false; t.has |= H_DRAG; }
        if ((k = d.Find(obj, "max_swing")) >= 0) { if (!Num(k, "max_swing", 0, 180, t.maxSwingDeg, err)) return false; t.has |= H_SWING; }
        if ((k = d.Find(obj, "gravity")) >= 0) { if (!Num(k, "gravity", 0, 4, t.gravity, err)) return false; t.has |= H_GRAVITY; }
        if ((k = d.Find(obj, "colliders")) >= 0)
        {
            if (d[k].type != json::T_BOOL) { err = "\"colliders\" must be true or false"; return false; }
            t.colliders = d[k].b; t.has |= H_COLL;
        }
        if ((k = d.Find(obj, "layer")) >= 0)
        {
            std::string l; if (!Str(k, "layer", l, err)) return false;
            static const char* const layers[] = { "skin", "belt", "over", "outermost", 0 };
            int li = -1; for (int j = 0; layers[j]; ++j) if (l == layers[j]) li = j;
            if (li < 0) { json::detail::Fmt(err, "\"layer\" \"%s\" must be skin, belt, over or outermost", l.c_str()); return false; }
            t.layer = li; t.has |= H_LAYER;
        }
        if ((k = d.Find(obj, "pins")) >= 0 && !Pins(k, t, err)) return false;
        return true;
    }
    bool RigName(const std::string& s)
    {
        if (s == "*") return true;
        if (s.empty() || s.size() >= 48) return false;
        for (size_t i = 0; i < s.size(); ++i) { const char c = s[i]; if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false; }
        return true;
    }
    // "spread" (2026-11-29, Gemini review): a bad spread is a warning and the spread is ignored; the item and its other keys
    // stay (the C# reader does the same). The cloth just hangs as it did before the key existed.
    bool SpreadBlock(int k, ItemRule& it, std::string& err)
    {
        if (d[k].type != json::T_OBJ) { err = "\"spread\" must be an object: {\"rigs\": {\"<grid>\": [x, y, z]}, \"from_speed\", \"full_speed\", \"ease\", \"hold\"}"; return false; }
        static const char* const sk[] = { "rigs", "from_speed", "full_speed", "ease", "hold", 0 };
        Unknown(k, sk, "\"spread\"");
        SpreadRule& sr = it.spread; int q;
        if ((q = d.Find(k, "from_speed")) >= 0 && !Num(q, "from_speed", 0.0f, 30.0f, sr.fromMps, err)) return false;
        if ((q = d.Find(k, "full_speed")) >= 0 && !Num(q, "full_speed", 0.0f, 30.0f, sr.fullMps, err)) return false;
        if ((q = d.Find(k, "ease")) >= 0 && !Num(q, "ease", 0.02f, 10.0f, sr.easeS, err)) return false;
        if ((q = d.Find(k, "hold")) >= 0 && !Num(q, "hold", 0.0f, 1.0f, sr.hold, err)) return false;
        if (sr.fullMps < sr.fromMps + 0.05f) { Msg(f.warnings, k, "\"spread\": full_speed %.2f must be above from_speed %.2f; full_speed set to from_speed + 0.5", sr.fullMps, sr.fromMps); sr.fullMps = sr.fromMps + 0.5f; }
        if ((q = d.Find(k, "rigs")) < 0 || d[q].type != json::T_OBJ) { err = "\"spread\" needs \"rigs\": {\"<grid name>\": [x, y, z]}"; return false; }
        if (d[q].count > MAX_RIG_TUNING) { json::detail::Fmt(err, "\"spread\".\"rigs\" has more than %d entries", (int)MAX_RIG_TUNING); return false; }
        for (int r = d[q].first; r >= 0; r = d[r].next)
        {
            if (!d[r].key.empty() && d[r].key[0] == '_') continue;
            if (d[r].key == "*" || !RigName(d[r].key)) { json::detail::Fmt(err, "spread rig name \"%s\" must be 1..47 characters from A-Z a-z 0-9 _ -", d[r].key.c_str()); return false; }
            if (d[r].type != json::T_ARR || d[r].count != 3) { json::detail::Fmt(err, "\"spread\".\"rigs\".\"%s\" must be [x, y, z]", d[r].key.c_str()); return false; }
            SpreadDir sd; sd.rig = d[r].key;
            int j = 0; for (int e = d[r].first; e >= 0; e = d[e].next, ++j) if (!Num(e, "spread direction", -1.0f, 1.0f, sd.dir[j], err)) return false;
            if (sd.dir[0] * sd.dir[0] + sd.dir[1] * sd.dir[1] + sd.dir[2] * sd.dir[2] < 1e-4f) { json::detail::Fmt(err, "\"spread\".\"rigs\".\"%s\" is a zero direction", d[r].key.c_str()); return false; }
            for (size_t m = 0; m < sr.rigs.size(); ++m) if (sr.rigs[m].rig == sd.rig) { json::detail::Fmt(err, "\"spread\".\"rigs\" names \"%s\" twice", sd.rig.c_str()); return false; }
            sr.rigs.push_back(sd);
        }
        if (sr.rigs.empty()) { err = "\"spread\".\"rigs\" is empty"; return false; }
        sr.on = true;
        if (it.rigMesh.empty() && it.use != USE_BONES) Msg(f.warnings, k, "\"spread\" turns a hand rig's grids: it needs \"rig_mesh\" or \"use\": \"bones\"");
        return true;
    }

    // a {"<grid>": [x, y, z]} object of directions (as "spread"."rigs"); empty is allowed here
    bool DirsBlock(int q, const char* where, std::vector<SpreadDir>& out, std::string& err)
    {
        if (d[q].type != json::T_OBJ) { json::detail::Fmt(err, "%s must be {\"<grid name>\": [x, y, z]}", where); return false; }
        if (d[q].count > MAX_RIG_TUNING) { json::detail::Fmt(err, "%s has more than %d entries", where, (int)MAX_RIG_TUNING); return false; }
        for (int r = d[q].first; r >= 0; r = d[r].next)
        {
            if (!d[r].key.empty() && d[r].key[0] == '_') continue;
            if (d[r].key == "*" || !RigName(d[r].key)) { json::detail::Fmt(err, "%s: rig name \"%s\" must be 1..47 characters from A-Z a-z 0-9 _ -", where, d[r].key.c_str()); return false; }
            if (d[r].type != json::T_ARR || d[r].count != 3) { json::detail::Fmt(err, "%s.\"%s\" must be [x, y, z]", where, d[r].key.c_str()); return false; }
            SpreadDir sd; sd.rig = d[r].key;
            int j = 0; for (int e = d[r].first; e >= 0; e = d[e].next, ++j) if (!Num(e, "flight direction", -1.0f, 1.0f, sd.dir[j], err)) return false;
            if (sd.dir[0] * sd.dir[0] + sd.dir[1] * sd.dir[1] + sd.dir[2] * sd.dir[2] < 1e-4f) { json::detail::Fmt(err, "%s.\"%s\" is a zero direction", where, d[r].key.c_str()); return false; }
            for (size_t m = 0; m < out.size(); ++m) if (out[m].rig == sd.rig) { json::detail::Fmt(err, "%s names \"%s\" twice", where, sd.rig.c_str()); return false; }
            out.push_back(sd);
        }
        return true;
    }
    // "flight" (2026-11-29): like "spread", a bad block is a warning and is ignored; the item keeps its other keys
    bool FlightBlock(int k, ItemRule& it, std::string& err)
    {
        if (d[k].type != json::T_OBJ) { err = "\"flight\" must be an object: {\"ease\", \"hover\": {...}, \"cruise\": {...}, \"dive\": {...}}"; return false; }
        static const char* const fk[] = { "ease", "hover", "cruise", "dive", 0 };
        Unknown(k, fk, "\"flight\"");
        FlightRule& fr = it.flight; int q, p;
        if ((q = d.Find(k, "ease")) >= 0 && !Num(q, "ease", 0.02f, 10.0f, fr.easeS, err)) return false;
        if ((q = d.Find(k, "hover")) >= 0)
        {
            if (d[q].type != json::T_OBJ) { err = "\"flight\".\"hover\" must be an object: {\"flap_hz\", \"flap_deg\"}"; return false; }
            static const char* const hk[] = { "flap_hz", "flap_deg", 0 }; Unknown(q, hk, "\"flight\".\"hover\"");
            if ((p = d.Find(q, "flap_hz")) >= 0 && !Num(p, "flap_hz", 0.0f, 6.0f, fr.hoverHz, err)) return false;
            if ((p = d.Find(q, "flap_deg")) >= 0 && !Num(p, "flap_deg", 0.0f, 45.0f, fr.hoverDeg, err)) return false;
        }
        if ((q = d.Find(k, "cruise")) >= 0)
        {
            if (d[q].type != json::T_OBJ) { err = "\"flight\".\"cruise\" must be an object: {\"rigs\", \"flap_hz\", \"flap_deg\", \"fade_from\", \"fade_to\"}"; return false; }
            static const char* const ck[] = { "rigs", "flap_hz", "flap_deg", "fade_from", "fade_to", 0 }; Unknown(q, ck, "\"flight\".\"cruise\"");
            if ((p = d.Find(q, "flap_hz")) >= 0 && !Num(p, "flap_hz", 0.0f, 6.0f, fr.cruiseHz, err)) return false;
            if ((p = d.Find(q, "flap_deg")) >= 0 && !Num(p, "flap_deg", 0.0f, 45.0f, fr.cruiseDeg, err)) return false;
            if ((p = d.Find(q, "fade_from")) >= 0 && !Num(p, "fade_from", 0.0f, 100.0f, fr.fadeFromMps, err)) return false;
            if ((p = d.Find(q, "fade_to")) >= 0 && !Num(p, "fade_to", 0.0f, 100.0f, fr.fadeToMps, err)) return false;
            if (fr.fadeToMps < fr.fadeFromMps + 0.1f) { Msg(f.warnings, q, "\"flight\".\"cruise\": fade_to %.1f must be above fade_from %.1f; fade_to set to fade_from + 5", fr.fadeToMps, fr.fadeFromMps); fr.fadeToMps = fr.fadeFromMps + 5.0f; }
            if ((p = d.Find(q, "rigs")) >= 0 && !DirsBlock(p, "\"flight\".\"cruise\".\"rigs\"", fr.cruise, err)) return false;
        }
        if ((q = d.Find(k, "dive")) >= 0)
        {
            if (d[q].type != json::T_OBJ) { err = "\"flight\".\"dive\" must be an object: {\"rigs\"}"; return false; }
            static const char* const dk[] = { "rigs", 0 }; Unknown(q, dk, "\"flight\".\"dive\"");
            if ((p = d.Find(q, "rigs")) >= 0 && !DirsBlock(p, "\"flight\".\"dive\".\"rigs\"", fr.dive, err)) return false;
        }
        fr.on = true;
        return true;
    }

    bool Item(int obj, ItemRule& it, std::string& err)
    {
        if (d[obj].type != json::T_OBJ) { err = "each entry of \"items\" must be an object"; return false; }
        it.line = d[obj].line;
        static const char* const known[] = { "mesh", "item", "rig_mesh", "use", "autocloth", "feel", "cloak", "pin", "wrap", "rigs", "attach", "chains", "spread", "flight",
                                             "preset", "stiffness", "looseness", "wind_drag", "max_swing", "gravity", "colliders", "layer", "pins", 0 };
        Unknown(obj, known, "an item");
        int k;
        if ((k = d.Find(obj, "mesh")) >= 0)
        {
            std::string m; if (!Str(k, "mesh", m, err)) return false;
            if (m.find_first_of("/\\") != std::string::npos) Msg(f.warnings, k, "\"mesh\" \"%s\": the folder is ignored, LEAF matches the file name only", m.c_str());
            it.mesh = Lower(BaseName(m));
            if (it.mesh.empty()) { err = "\"mesh\" has no file name"; return false; }
            if (it.mesh.size() < 5 || it.mesh.compare(it.mesh.size() - 5, 5, ".mesh") != 0) Msg(f.warnings, k, "\"mesh\" \"%s\" does not end in .mesh", m.c_str());
        }
        if ((k = d.Find(obj, "item")) >= 0 && !Str(k, "item", it.item, err)) return false;
        if (it.mesh.empty() && it.item.empty()) { err = "an item needs \"mesh\" (file name) or \"item\" (string id), or both"; return false; }
        if ((k = d.Find(obj, "rig_mesh")) >= 0)
        {
            std::string m; if (!Str(k, "rig_mesh", m, err)) return false;
            if (m.find_first_of("/\\") != std::string::npos) Msg(f.warnings, k, "\"rig_mesh\" \"%s\": the folder is ignored, LEAF loads the file by name", m.c_str());
            it.rigMesh = Lower(BaseName(m));
            if (it.rigMesh.size() < 6 || it.rigMesh.compare(it.rigMesh.size() - 5, 5, ".mesh") != 0) { json::detail::Fmt(err, "\"rig_mesh\" \"%s\" must be a .mesh file name", m.c_str()); return false; }
            if (it.rigMesh == it.mesh) { err = "\"rig_mesh\" must differ from \"mesh\" (the worn mesh stays body-skinned; the rig is a separate file)"; return false; }
        }
        if ((k = d.Find(obj, "use")) >= 0)
        {
            std::string u; if (!Str(k, "use", u, err)) return false;
            static const char* const uses[] = { "default", "bones", "attach", "autocloth", "none", 0 };
            int ui = -1; for (int j = 0; uses[j]; ++j) if (u == uses[j]) ui = j;
            if (ui < 0) { json::detail::Fmt(err, "\"use\" \"%s\" must be default, bones, attach, autocloth or none", u.c_str()); return false; }
            it.use = (Use)ui;
        }
        if ((k = d.Find(obj, "autocloth")) >= 0)
        {
            if (d[k].type == json::T_STR && d[k].str == "force") it.autocloth = 2;
            else if (d[k].type != json::T_BOOL) { err = "\"autocloth\" must be true, false or \"force\""; return false; }
            else it.autocloth = d[k].b ? 1 : 0;
        }
        if (it.use == USE_AUTOCLOTH && it.autocloth == 0) { err = "\"use\": \"autocloth\" contradicts \"autocloth\": false"; return false; }
        if (it.autocloth == 2 && (it.use == USE_NONE || it.use == USE_BONES || it.use == USE_ATTACH))
        { json::detail::Fmt(err, "\"autocloth\": \"force\" contradicts \"use\": \"%s\"", UseName(it.use)); return false; }
        if ((k = d.Find(obj, "feel")) >= 0)
        {
            std::string fl; if (!Str(k, "feel", fl, err)) return false;
            fl = Lower(fl);
            static const char* const feels[] = { "cloth", "light", "medium", "heavy", 0 };
            bool ok = false; for (int j = 0; feels[j]; ++j) if (fl == feels[j]) ok = true;
            if (!ok) Msg(f.warnings, k, "unknown feel \"%s\" (known: cloth, light, medium, heavy); ignored", fl.c_str());
            else it.feel = fl;
        }
        if ((k = d.Find(obj, "cloak")) >= 0)
        {
            if (d[k].type != json::T_BOOL) { err = "\"cloak\" must be true or false"; return false; }
            it.cloak = d[k].b;
        }
        if ((k = d.Find(obj, "chains")) >= 0)
        {
            if (d[k].type != json::T_ARR) { err = "\"chains\" must be an array of bone-name prefixes, e.g. [\"Sway_Tail\"]"; return false; }
            if (d[k].count == 0) { err = "\"chains\" is empty (leave it out to let Meitou swing the body's chains)"; return false; }
            if (d[k].count > MAX_CHAINS) { json::detail::Fmt(err, "\"chains\" has more than %d prefixes", (int)MAX_CHAINS); return false; }
            for (int e = d[k].first; e >= 0; e = d[e].next)
            {
                std::string p; if (!Str(e, "chains", p, err)) return false;
                if (p == "*" || !RigName(p)) { json::detail::Fmt(err, "chain prefix \"%s\" must be 1..%d characters from A-Z a-z 0-9 _ -", p.c_str(), (int)CHAIN_PREFIX_MAX); return false; }
                p = Lower(p);
                for (size_t j = 0; j < it.chains.size(); ++j) if (it.chains[j] == p) { json::detail::Fmt(err, "chain prefix \"%s\" is listed twice (case is ignored)", p.c_str()); return false; }
                it.chains.push_back(p);
            }
            if (it.mesh.empty()) { err = "\"chains\" needs \"mesh\": the BODY mesh whose own chain bones LEAF drives"; return false; }
        }
        if ((k = d.Find(obj, "pin")) >= 0)
        {
            std::string pm; if (!Str(k, "pin", pm, err)) return false;
            pm = Lower(pm);
            static const char* const pins[] = { "auto", "top", "rigid", 0 };
            bool ok = false; for (int j = 0; pins[j]; ++j) if (pm == pins[j]) ok = true;
            if (!ok) Msg(f.warnings, k, "unknown pin \"%s\" (known: auto, top, rigid); ignored", pm.c_str());
            else it.pin = pm;
        }
        if ((k = d.Find(obj, "wrap")) >= 0)
        {
            if (d[k].type != json::T_BOOL) { err = "\"wrap\" must be true or false"; return false; }
            it.wrap = d[k].b;
        }
        if (!Tune(obj, it.tuning, err)) return false;
        if ((k = d.Find(obj, "rigs")) >= 0)
        {
            if (d[k].type != json::T_OBJ) { err = "\"rigs\" must be an object: {\"<rig name>\": {tuning}}"; return false; }
            if (d[k].count > MAX_RIG_TUNING) { json::detail::Fmt(err, "\"rigs\" has more than %d entries", (int)MAX_RIG_TUNING); return false; }
            for (int r = d[k].first; r >= 0; r = d[r].next)
            {
                if (!d[r].key.empty() && d[r].key[0] == '_') continue;
                if (!RigName(d[r].key)) { json::detail::Fmt(err, "rig name \"%s\" must be \"*\" or 1..47 characters from A-Z a-z 0-9 _ -", d[r].key.c_str()); return false; }
                if (d[r].type != json::T_OBJ) { json::detail::Fmt(err, "\"rigs\".\"%s\" must be an object", d[r].key.c_str()); return false; }
                static const char* const tk[] = { "preset", "stiffness", "looseness", "wind_drag", "max_swing", "gravity", "colliders", "layer", "pins", 0 };
                Unknown(r, tk, "a rig's tuning");
                RigTuning rt; rt.rig = d[r].key;
                if (!Tune(r, rt.t, err)) return false;
                it.rigs.push_back(rt);
            }
        }
        if ((k = d.Find(obj, "spread")) >= 0)
        {
            std::string se;
            if (!SpreadBlock(k, it, se)) { Msg(f.warnings, k, "%s; the spread is ignored (the item keeps its other keys)", se.c_str()); it.spread = SpreadRule(); }
        }
        if ((k = d.Find(obj, "flight")) >= 0)
        {
            std::string fe;
            if (!FlightBlock(k, it, fe)) { Msg(f.warnings, k, "%s; the flight is ignored (the item keeps its other keys)", fe.c_str()); it.flight = FlightRule(); }
            else if (!it.spread.on) { Msg(f.warnings, k, "\"flight\" moves the grids \"spread\" names; without a \"spread\" it is ignored"); it.flight = FlightRule(); }
        }
        if ((k = d.Find(obj, "attach")) >= 0)
        {
            if (d[k].type != json::T_ARR) { err = "\"attach\" must be an array"; return false; }
            if (d[k].count > MAX_ATTACH) { json::detail::Fmt(err, "\"attach\" has more than %d entries", (int)MAX_ATTACH); return false; }
            for (int a = d[k].first; a >= 0; a = d[a].next)
            {
                if (d[a].type != json::T_OBJ) { err = "each entry of \"attach\" must be an object"; return false; }
                static const char* const ak[] = { "type", "name", "bone", "offset", "links", "length", "piece",
                                                  "preset", "stiffness", "looseness", "wind_drag", "max_swing", "gravity", "colliders", "layer", "pins", 0 };
                Unknown(a, ak, "an attachment");
                Attach at; int q;
                std::string type = "chain";
                if ((q = d.Find(a, "type")) >= 0 && !Str(q, "type", type, err)) return false;
                if (type != "chain") { json::detail::Fmt(err, "attachment type \"%s\": leaf.json version 1 has \"chain\" only (cloth comes from bones or auto-cloth)", type.c_str()); return false; }
                if ((q = d.Find(a, "name")) < 0) { err = "an attachment needs \"name\""; return false; }
                if (!Str(q, "name", at.name, err)) return false;
                if (at.name == "*" || !RigName(at.name)) { json::detail::Fmt(err, "attachment name \"%s\" must be 1..47 characters from A-Z a-z 0-9 _ -", at.name.c_str()); return false; }
                for (size_t j = 0; j < it.attach.size(); ++j) if (it.attach[j].name == at.name) { json::detail::Fmt(err, "two attachments named \"%s\"", at.name.c_str()); return false; }
                if ((q = d.Find(a, "bone")) < 0) { err = "an attachment needs \"bone\" (the body bone it hangs from, e.g. \"Bip01 Pelvis\")"; return false; }
                if (!Str(q, "bone", at.bone, err)) return false;
                if ((q = d.Find(a, "links")) < 0) { err = "an attachment needs \"links\" (2..32)"; return false; }
                if (!Int(q, "links", 2, ATTACH_LINKS, at.links, err)) return false;
                if ((q = d.Find(a, "length")) < 0) { err = "an attachment needs \"length\""; return false; }
                if (!Num(q, "length", 0.01f, 100.0f, at.length, err)) return false;
                if ((q = d.Find(a, "piece")) >= 0) { if (!Str(q, "piece", at.piece, err)) return false; at.piece = Lower(BaseName(at.piece)); }
                if ((q = d.Find(a, "offset")) >= 0)
                {
                    if (d[q].type != json::T_ARR || d[q].count != 3) { err = "\"offset\" must be [x, y, z]"; return false; }
                    int j = 0; for (int e = d[q].first; e >= 0; e = d[e].next, ++j) if (!Num(e, "offset", -100.0f, 100.0f, at.offset[j], err)) return false;
                }
                if (!Tune(a, at.t, err)) return false;
                it.attach.push_back(at);
            }
        }
        if (!it.chains.empty() && (!it.rigMesh.empty() || !it.attach.empty() || it.use != USE_DEFAULT || it.autocloth == 2))
        { err = "\"chains\" is about a body mesh's own bones: it does not go with \"rig_mesh\", \"attach\", \"use\" or \"autocloth\": \"force\""; return false; }
        if (it.use == USE_ATTACH && it.attach.empty()) { err = "\"use\": \"attach\" needs an \"attach\" list"; return false; }
        if (!it.rigMesh.empty() && it.use != USE_DEFAULT && it.use != USE_BONES) { err = "\"rig_mesh\" goes with \"use\": \"bones\" (or no \"use\"): the rig's Rig Convention bones are what LEAF simulates"; return false; }
        if (!it.rigMesh.empty() && it.mesh.empty()) { err = "\"rig_mesh\" needs \"mesh\": LEAF hides that worn mesh and draws the rig in its place"; return false; }
        if (!it.attach.empty() && it.use != USE_DEFAULT && it.use != USE_ATTACH)
            Msg(f.warnings, obj, "\"attach\" is ignored because \"use\" is \"%s\"", UseName(it.use));
        return true;
    }
};

} // namespace detail

// Reads one leaf.json. label: where it came from ("mods/MyCape/leaf.json"), used in every message.
// Returns out.ok; out.error (whole file rejected), out.errors (items dropped) and out.warnings are for the log.
inline bool LoadLeafJson(const char* data, size_t len, const char* label, File& out, const json::Limits& lim = json::Limits())
{
    out = File(); out.label = label ? label : "leaf.json";
    json::Doc d;
    if (!json::Parse(data, len, d, lim)) { json::detail::Fmt(out.error, "%s: %s", out.label.c_str(), d.error.c_str()); return false; }
    const int root = d.root;
    if (d[root].type != json::T_OBJ) { json::detail::Fmt(out.error, "%s: the file must hold one object { ... }", out.label.c_str()); return false; }
    detail::Ctx c(d, out);
    const int v = d.Find(root, "leaf");
    if (v < 0) { json::detail::Fmt(out.error, "%s: missing \"leaf\": 1 (the schema version) - not a LEAF file?", out.label.c_str()); return false; }
    if (d[v].type != json::T_NUM || d[v].num != floor(d[v].num) || d[v].num < 1) { json::detail::Fmt(out.error, "%s line %d: \"leaf\" must be a whole number >= 1", out.label.c_str(), d[v].line); return false; }
    if (d[v].num > SCHEMA) { json::detail::Fmt(out.error, "%s: written for leaf.json version %g, this LEAF reads version %d - update LEAF", out.label.c_str(), d[v].num, (int)SCHEMA); return false; }
    out.version = (int)d[v].num;
    static const char* const known[] = { "leaf", "mod", "credits", "items", 0 };
    c.Unknown(root, known, "the top level");
    int k; std::string err;
    if ((k = d.Find(root, "mod")) >= 0 && !c.Str(k, "mod", out.mod, err)) { c.Msg(out.warnings, k, "%s; ignored", err.c_str()); out.mod.clear(); }
    if ((k = d.Find(root, "credits")) >= 0)
    {
        if (d[k].type != json::T_ARR) c.Msg(out.warnings, k, "\"credits\" must be an array; ignored");
        else
            for (int e = d[k].first; e >= 0; e = d[e].next)
            {
                if ((int)out.credits.size() >= MAX_CREDITS) { c.Msg(out.warnings, e, "more than %d credits; the rest are ignored", (int)MAX_CREDITS); break; }
                Credit cr;
                if (d[e].type == json::T_STR) cr.name = d[e].str;
                else if (d[e].type == json::T_OBJ)
                {
                    static const char* const ck[] = { "name", "role", 0 };
                    c.Unknown(e, ck, "a credit");
                    int q;
                    if ((q = d.Find(e, "name")) >= 0 && d[q].type == json::T_STR) cr.name = d[q].str;
                    if ((q = d.Find(e, "role")) >= 0 && d[q].type == json::T_STR) cr.role = d[q].str;
                }
                if (cr.name.empty()) { c.Msg(out.warnings, e, "a credit needs a name (a string, or {\"name\": ..., \"role\": ...}); ignored"); continue; }
                out.credits.push_back(cr);
            }
    }
    if ((k = d.Find(root, "items")) >= 0)
    {
        if (d[k].type != json::T_ARR) { json::detail::Fmt(out.error, "%s line %d: \"items\" must be an array", out.label.c_str(), d[k].line); return false; }
        for (int e = d[k].first; e >= 0; e = d[e].next)
        {
            if ((int)out.items.size() >= MAX_ITEMS) { c.Msg(out.errors, e, "more than %d items; the rest are ignored", (int)MAX_ITEMS); ++out.droppedItems; continue; }
            ItemRule it; err.clear();
            if (!c.Item(e, it, err)) { c.Msg(out.errors, e, "item dropped: %s", err.c_str()); ++out.droppedItems; continue; }
            for (size_t j = 0; j < out.items.size(); ++j)
                if (out.items[j].mesh == it.mesh && out.items[j].item == it.item)
                    c.Msg(out.warnings, e, "this item matches the same mesh / item id as the one on line %d; the first one wins", out.items[j].line);
            out.items.push_back(it);
        }
    }
    else c.Msg(out.warnings, root, "no \"items\": this file changes nothing");
    out.ok = true;
    return true;
}

// The rule for one worn item. files: every loaded leaf.json in load order; the LAST file with a match wins (like
// Kenshi's own "last mod wins"); inside one file the most specific rule wins (mesh + item id > item id > mesh), then
// the first. meshFile may have a folder and any case; itemSid may be null. Returns null if nothing matches.
inline const ItemRule* FindRule(const std::vector<File>& files, const char* meshFile, const char* itemSid, int* fileIndex = 0)
{
    const std::string m = detail::MeshKey(meshFile);
    const std::string id = itemSid ? itemSid : "";
    for (int fi = (int)files.size() - 1; fi >= 0; --fi)
    {
        const File& f = files[fi];
        if (!f.ok) continue;
        const ItemRule* best = 0; int bestScore = 0;
        for (size_t i = 0; i < f.items.size(); ++i)
        {
            const ItemRule& r = f.items[i];
            if (!r.mesh.empty() && (m.empty() || r.mesh != m)) continue;
            if (!r.item.empty() && (id.empty() || r.item != id)) continue;
            const int score = (r.mesh.empty() ? 0 : 1) + (r.item.empty() ? 0 : 2);
            if (score > bestScore) { best = &r; bestScore = score; }
        }
        if (best) { if (fileIndex) *fileIndex = fi; return best; }
    }
    if (fileIndex) *fileIndex = -1;
    return 0;
}

// What a rule says about AUTO-CLOTH for one worn mesh (2026-11-21, the whitelist; the user: "A way to whitelist assets, built
// in?"). The plugin, the LEAF Sandbox's game route and LEAF on Meitou all ask this one function:
//   AC_RULE_NONE   no rule, or the rule is about something else (a rig_mesh hand rig is handled before auto-cloth): the normal rules
//   AC_RULE_OFF    "use": "none", "autocloth": false, or "use": "bones" / "attach" (another source, never falls through): no auto-cloth
//   AC_RULE_ASK    "use": "autocloth" or "autocloth": true: auto-cloth if the garment suits it (the normal rules decide)
//   AC_RULE_FORCE  "autocloth": "force": auto-cloth past the armour-class rule and the 10% looseness gate (LEAF.ini still decides
//                  whether auto-cloth runs at all; a rigid accessory stays rigid)
enum AutoClothRule { AC_RULE_NONE = 0, AC_RULE_OFF = 1, AC_RULE_ASK = 2, AC_RULE_FORCE = 3 };
inline AutoClothRule AutoClothRuleOf(const ItemRule* r)
{
    if (!r || !r->rigMesh.empty()) return AC_RULE_NONE;
    if (r->use == USE_NONE || r->autocloth == 0 || r->use == USE_BONES || r->use == USE_ATTACH || (r->use == USE_DEFAULT && !r->attach.empty())) return AC_RULE_OFF;
    if (r->autocloth == 2) return AC_RULE_FORCE;
    if (r->use == USE_AUTOCLOTH || r->autocloth == 1) return AC_RULE_ASK;
    return AC_RULE_NONE;
}
inline const char* AutoClothRuleName(AutoClothRule a) { static const char* n[] = { "none", "off", "ask", "force" }; return n[a]; }

// Tuning for one rig of the rule: item-level keys, then "rigs"."*", then "rigs"."<rigName>".
inline Tuning RigTuningFor(const ItemRule& r, const char* rigName)
{
    Tuning t; Overlay(t, r.tuning);
    for (size_t i = 0; i < r.rigs.size(); ++i) if (r.rigs[i].rig == "*") Overlay(t, r.rigs[i].t);
    if (rigName) for (size_t i = 0; i < r.rigs.size(); ++i) if (r.rigs[i].rig == rigName) Overlay(t, r.rigs[i].t);
    return t;
}

// ---- precedence -----------------------------------------------------------------------------------------------------
enum Source { SRC_NONE, SRC_FCS, SRC_JSON, SRC_BONES, SRC_AUTOCLOTH };
inline const char* SourceName(Source s) { static const char* n[] = { "none", "FCS record", "leaf.json attachments", "Rig Convention bones", "auto-cloth" }; return n[s]; }

// FCS (Forgotten Construction Set) item records: a stretch goal. The plugin fills this once it reads LEAF fields from
// item records; until then 'present' stays false and FCS never wins.
struct FcsHint { bool present; FcsHint() : present(false) {} };

struct Inputs
{
    const char* item;            // item string id or name (log only; may be null)
    const char* mesh;            // worn mesh file (log only; may be null)
    FcsHint fcs;
    const ItemRule* rule;        // FindRule(...), or null
    const char* ruleFrom;        // label of the file the rule came from (log only)
    int boneRigs;                // valid Rig Convention rigs on the mesh's skeleton (rig::DiscoverRigs: nCloth + nChain)
    bool autoClothOn;            // LEAF.ini: auto-cloth for any garment (opt-in beta in 1.0)
    bool autoClothEligible;      // the garment can be auto-rigged (mesh readable, has loose cloth, fits the limits)
    Inputs() : item(0), mesh(0), rule(0), ruleFrom(0), boneRigs(0), autoClothOn(false), autoClothEligible(false) {}
};

struct Decision
{
    Source src;
    const char* why;             // short reason (static string)
    char log[320];               // the full log line, without the "[LEAF]" prefix
};

// FCS > leaf.json > Rig Convention bones > auto-cloth > none. A leaf.json "use" picks a source outright ("none" switches
// LEAF off for the item, "bones" / "autocloth" never fall through to another source); "autocloth": false (opt-out)
// wins over auto-cloth. Auto-cloth also needs the player's LEAF.ini switch: a mod can ask for it, never force it.
inline Decision Decide(const Inputs& in)
{
    Decision d; d.src = SRC_NONE; d.why = "no rig, no leaf.json rule, auto-cloth not used";
    const ItemRule* r = in.rule;
    const bool autoOk = in.autoClothOn && in.autoClothEligible;
    const char* autoWhy = !in.autoClothOn ? "auto-cloth is off in LEAF.ini" : "the garment is not suitable for auto-cloth";
    if (in.fcs.present) { d.src = SRC_FCS; d.why = "the item record has LEAF fields"; }
    else if (r && r->use == USE_NONE) d.why = "leaf.json says \"use\": \"none\"";
    else if (r && (r->use == USE_ATTACH || (r->use == USE_DEFAULT && !r->attach.empty()))) { d.src = SRC_JSON; d.why = "leaf.json defines attachments"; }
    else if (r && r->use == USE_BONES)
    {
        if (in.boneRigs > 0) { d.src = SRC_BONES; d.why = "leaf.json says \"use\": \"bones\""; }
        else d.why = "leaf.json says \"use\": \"bones\" but the skeleton has no valid LEAF rig";
    }
    else if (r && (r->use == USE_AUTOCLOTH || r->autocloth == 2))
    {
        if (autoOk || (in.autoClothOn && r->autocloth == 2)) { d.src = SRC_AUTOCLOTH; d.why = r->autocloth == 2 ? "leaf.json says \"autocloth\": \"force\"" : "leaf.json says \"use\": \"autocloth\""; }
        else d.why = in.autoClothOn ? "leaf.json asks for auto-cloth, but the garment is not suitable" : "leaf.json asks for auto-cloth, but auto-cloth is off in LEAF.ini";
    }
    else if (in.boneRigs > 0) { d.src = SRC_BONES; d.why = "the skeleton has LEAF Rig Convention bones"; }
    else if (r && r->autocloth == 0) d.why = "leaf.json opts this item out of auto-cloth";
    else if (autoOk) { d.src = SRC_AUTOCLOTH; d.why = "no rig found; auto-cloth is on"; }
    else if (in.autoClothOn || r) d.why = autoWhy;
    std::string s;
    json::detail::Fmt(s, "rig source for '%s' (%s): %s - %s; bone rigs %d, leaf.json %s%s, auto-cloth %s",
                      in.item ? in.item : "?", in.mesh ? in.mesh : "?", SourceName(d.src), d.why, in.boneRigs,
                      r ? "rule from " : "none", r ? (in.ruleFrom ? in.ruleFrom : "?") : "",
                      in.autoClothOn ? (in.autoClothEligible ? "on/eligible" : "on/not eligible") : "off");
    const size_t ln = s.size() < sizeof(d.log) - 1 ? s.size() : sizeof(d.log) - 1;
    memcpy(d.log, s.c_str(), ln); d.log[ln] = 0;
    return d;
}

}} // namespace leaf::data
