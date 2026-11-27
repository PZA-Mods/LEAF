// VertexLayout.h - does a mesh supply every vertex input its shader asks for? (F77). Author: PZA. Part of LEAF (GPLv3 or later).
//
// Direct3D 11 draws a mesh only if every input in the bound vertex shader's input signature has a matching element in the
// mesh's vertex declaration. A missing one makes Ogre's D3D11 render system read a leftover value, so the draw works in
// some sessions and throws "Unable to find a bound vertex for a slot" every frame in others (findings F77: the test cape
// had no BINORMAL; 3 of 13 launches broke, 0 of 12 with the binormal mesh).
//
// This file checks it before LEAF creates the entity, against the shader the game will really compile: the caller reads
// the program definition (.program) and the shader source (.hlsl) through Ogre's resource system, so a mod that replaces
// skin.hlsl is checked by its own inputs (deep plan 2026-11-01, risk "shader mods change the skin shader's inputs").
// No Ogre or Kenshi types: plain data and text, unit-tested and fuzzed offline (tests\fuzz, "layout").
#pragma once
#include <string>
#include <vector>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include "MeshFile.h"

namespace leaf
{
    // Ogre's VertexElementSemantic values (OgreHardwareVertexBuffer.h) - the numbers stored in .mesh files
    enum { VES_POSITION = 1, VES_BLEND_WEIGHTS = 2, VES_BLEND_INDICES = 3, VES_NORMAL = 4, VES_DIFFUSE = 5,
           VES_SPECULAR = 6, VES_TEXTURE_COORDINATES = 7, VES_BINORMAL = 8, VES_TANGENT = 9 };

    struct ShaderInput { std::string hlsl; int semantic; int index; };   // semantic -1 = a system value (SV_*), not from the mesh

    struct ProgramDef { std::string source, entry; std::vector<std::string> defines; std::string language; };

    namespace layout_detail
    {
        static const size_t kMaxText = 4u * 1024u * 1024u;   // shader / program text larger than this is refused

        struct IfLevel { bool parentOn, taken, on; };   // one open #if while reading a parameter list

        inline std::string Trim(const std::string& s)
        {
            size_t a = 0, b = s.size();
            while (a < b && isspace((unsigned char)s[a])) ++a;
            while (b > a && isspace((unsigned char)s[b - 1])) --b;
            return s.substr(a, b - a);
        }
        inline std::string Upper(std::string s) { for (size_t i = 0; i < s.size(); ++i) s[i] = (char)toupper((unsigned char)s[i]); return s; }

        // remove // and /* */ comments, keep line breaks (the preprocessor works per line)
        inline std::string StripComments(const std::string& in)
        {
            std::string o; o.reserve(in.size());
            for (size_t i = 0; i < in.size(); ++i)
            {
                if (in[i] == '/' && i + 1 < in.size() && in[i + 1] == '/') { while (i < in.size() && in[i] != '\n') ++i; if (i < in.size()) o += '\n'; continue; }
                if (in[i] == '/' && i + 1 < in.size() && in[i + 1] == '*')
                {
                    i += 2; while (i + 1 < in.size() && !(in[i] == '*' && in[i + 1] == '/')) { if (in[i] == '\n') o += '\n'; ++i; }
                    ++i; continue;
                }
                o += in[i];
            }
            return o;
        }

        inline bool IsDefined(const std::vector<std::string>& defs, const std::string& name)
        {
            for (size_t i = 0; i < defs.size(); ++i) if (defs[i] == name) return true;
            return false;
        }

        // one term of an #if: defined(X), defined X, !defined(X), a number, a bare name (true if defined)
        inline bool EvalTerm(std::string t, const std::vector<std::string>& defs, bool& ok)
        {
            t = Trim(t);
            bool neg = false;
            while (!t.empty() && t[0] == '!') { neg = !neg; t = Trim(t.substr(1)); }
            while (t.size() >= 2 && t[0] == '(' && t[t.size() - 1] == ')') t = Trim(t.substr(1, t.size() - 2));
            bool v;
            if (t.compare(0, 7, "defined") == 0)
            {
                std::string n = Trim(t.substr(7));
                if (!n.empty() && n[0] == '(') { const size_t c = n.find(')'); if (c == std::string::npos) { ok = false; return false; } n = Trim(n.substr(1, c - 1)); }
                v = IsDefined(defs, n);
            }
            else if (!t.empty() && isdigit((unsigned char)t[0])) v = atoi(t.c_str()) != 0;
            else if (!t.empty()) { for (size_t i = 0; i < t.size(); ++i) if (!(isalnum((unsigned char)t[i]) || t[i] == '_')) { ok = false; return false; } v = IsDefined(defs, t); }
            else { ok = false; return false; }
            return neg ? !v : v;
        }
        // a || b || c, each of which may be d && e (no nested parentheses across operators)
        inline bool EvalIf(const std::string& expr, const std::vector<std::string>& defs, bool& ok)
        {
            bool any = false; size_t p = 0;
            for (;;)
            {
                const size_t o = expr.find("||", p);
                const std::string orPart = expr.substr(p, o == std::string::npos ? std::string::npos : o - p);
                bool all = true; size_t q = 0;
                for (;;)
                {
                    const size_t a = orPart.find("&&", q);
                    if (!EvalTerm(orPart.substr(q, a == std::string::npos ? std::string::npos : a - q), defs, ok)) all = false;
                    if (a == std::string::npos) break;
                    q = a + 2;
                }
                if (all) any = true;
                if (o == std::string::npos) break;
                p = o + 2;
            }
            return any;
        }

        // HLSL semantic -> Ogre semantic + index ("TANGENT0" -> VES_TANGENT, 0; "TEXCOORD1" -> VES_TEXTURE_COORDINATES, 1)
        inline bool MapSemantic(const std::string& s0, int& sem, int& idx)
        {
            std::string s = Upper(Trim(s0));
            size_t d = s.size(); while (d > 0 && isdigit((unsigned char)s[d - 1])) --d;
            idx = d < s.size() ? atoi(s.c_str() + d) : 0;
            const std::string b = s.substr(0, d);
            if (b.compare(0, 3, "SV_") == 0 && b != "SV_POSITION") { sem = -1; return true; }   // system values: not mesh data
            if (b == "POSITION" || b == "SV_POSITION") sem = VES_POSITION;
            else if (b == "NORMAL") sem = VES_NORMAL;
            else if (b == "TEXCOORD") sem = VES_TEXTURE_COORDINATES;
            else if (b == "TANGENT") sem = VES_TANGENT;
            else if (b == "BINORMAL") sem = VES_BINORMAL;
            else if (b == "BLENDINDICES") sem = VES_BLEND_INDICES;
            else if (b == "BLENDWEIGHT") sem = VES_BLEND_WEIGHTS;
            else if (b == "COLOR") { sem = idx == 0 ? VES_DIFFUSE : VES_SPECULAR; idx = 0; }
            else return false;
            return idx >= 0 && idx < 16;
        }
    }

    inline const char* SemanticName(int sem)
    {
        switch (sem)
        {
        case VES_POSITION: return "POSITION"; case VES_BLEND_WEIGHTS: return "BLENDWEIGHT"; case VES_BLEND_INDICES: return "BLENDINDICES";
        case VES_NORMAL: return "NORMAL"; case VES_DIFFUSE: return "COLOR0"; case VES_SPECULAR: return "COLOR1";
        case VES_TEXTURE_COORDINATES: return "TEXCOORD"; case VES_BINORMAL: return "BINORMAL"; case VES_TANGENT: return "TANGENT";
        default: return "?";
        }
    }

    // The vertex inputs of `entry` in HLSL source `src`, with the given preprocessor defines. Only the parameter list is
    // read; #if / #ifdef / #ifndef / #elif / #else / #endif inside it are honoured. `out` parameters are skipped.
    inline bool ParseShaderInputs(const std::string& src0, const std::string& entry, const std::vector<std::string>& defines,
                                  std::vector<ShaderInput>& out, std::string& err)
    {
        using namespace layout_detail;
        out.clear();
        if (src0.size() > kMaxText) { err = "shader source too large"; return false; }
        if (entry.empty() || entry.size() > 128) { err = "bad entry point name"; return false; }
        const std::string src = StripComments(src0);
        // the entry point's definition: the name followed by '(' and preceded by a type, not a call inside another function
        size_t at = 0, open = std::string::npos;
        while ((at = src.find(entry, at)) != std::string::npos)
        {
            const bool startOk = at == 0 || !(isalnum((unsigned char)src[at - 1]) || src[at - 1] == '_');
            size_t q = at + entry.size(); while (q < src.size() && isspace((unsigned char)src[q])) ++q;
            if (startOk && q < src.size() && src[q] == '(')
            {
                size_t b = at; while (b > 0 && (src[b - 1] == ' ' || src[b - 1] == '\t')) --b;   // "void main_vs(" : a type word before it
                if (b > 0 && (isalnum((unsigned char)src[b - 1]) || src[b - 1] == '_')) { open = q; break; }
            }
            at += entry.size();
        }
        if (open == std::string::npos) { err = "entry point '" + entry + "' not found"; return false; }
        int depth = 0; size_t close = std::string::npos;
        for (size_t i = open; i < src.size(); ++i)
        {
            if (src[i] == '(') ++depth;
            else if (src[i] == ')') { if (--depth == 0) { close = i; break; } }
        }
        if (close == std::string::npos) { err = "unterminated parameter list"; return false; }
        const std::string params = src.substr(open + 1, close - open - 1);
        // preprocessor over the lines of the parameter list; active text collected in `act`
        std::string act;
        std::vector<layout_detail::IfLevel> st;
        bool on = true; size_t ls = 0;
        while (ls <= params.size())
        {
            size_t le = params.find('\n', ls); if (le == std::string::npos) le = params.size();
            const std::string line = Trim(params.substr(ls, le - ls));
            if (!line.empty() && line[0] == '#')
            {
                std::string d = Trim(line.substr(1));
                size_t sp = 0; while (sp < d.size() && (isalnum((unsigned char)d[sp]) || d[sp] == '_')) ++sp;
                const std::string kw = d.substr(0, sp), rest = Trim(d.substr(sp));
                bool ok = true;
                if (kw == "ifdef" || kw == "ifndef" || kw == "if")
                {
                    if (st.size() >= 32) { err = "#if nesting too deep"; return false; }
                    bool v = kw == "if" ? EvalIf(rest, defines, ok) : IsDefined(defines, rest);
                    if (kw == "ifndef") v = !v;
                    layout_detail::IfLevel l; l.parentOn = on; l.taken = v; l.on = on && v; st.push_back(l); on = l.on;
                }
                else if (kw == "elif")
                {
                    if (st.empty()) { err = "#elif without #if"; return false; }
                    const bool v = !st.back().taken && EvalIf(rest, defines, ok);
                    st.back().on = st.back().parentOn && v; if (v) st.back().taken = true; on = st.back().on;
                }
                else if (kw == "else")
                {
                    if (st.empty()) { err = "#else without #if"; return false; }
                    st.back().on = st.back().parentOn && !st.back().taken; st.back().taken = true; on = st.back().on;
                }
                else if (kw == "endif")
                {
                    if (st.empty()) { err = "#endif without #if"; return false; }
                    on = st.back().parentOn; st.pop_back();
                }
                if (!ok) { err = "unsupported #" + kw + " expression: " + rest; return false; }
            }
            else if (on) { act += params.substr(ls, le - ls); act += '\n'; }
            if (le == params.size()) break;
            ls = le + 1;
        }
        if (!st.empty()) { err = "#if without #endif"; return false; }
        // parameters
        size_t p = 0;
        while (p <= act.size())
        {
            size_t c = act.find(',', p); if (c == std::string::npos) c = act.size();
            std::string prm = Trim(act.substr(p, c - p));
            p = c + 1;
            if (prm.empty()) { if (c == act.size()) break; continue; }
            // leading qualifiers
            bool isOut = false, uniform = false;
            for (;;)
            {
                size_t w = 0; while (w < prm.size() && (isalnum((unsigned char)prm[w]) || prm[w] == '_')) ++w;
                const std::string word = prm.substr(0, w);
                if (word == "out") { isOut = true; prm = Trim(prm.substr(w)); }
                else if (word == "uniform") { uniform = true; prm = Trim(prm.substr(w)); }
                else if (word == "in" || word == "inout" || word == "const" || word == "nointerpolation" || word == "linear" || word == "noperspective" || word == "centroid")
                    prm = Trim(prm.substr(w));
                else break;
            }
            const size_t colon = prm.rfind(':');
            if (isOut || uniform || colon == std::string::npos) { if (c == act.size()) break; continue; }
            const std::string sem = Trim(prm.substr(colon + 1));
            if (sem.find('(') != std::string::npos) { if (c == act.size()) break; continue; }   // register(...) and the like
            ShaderInput si; si.hlsl = sem;
            if (!MapSemantic(sem, si.semantic, si.index)) { err = "unknown vertex input semantic " + sem; return false; }
            out.push_back(si);
            if (out.size() > 64) { err = "too many vertex inputs"; return false; }
            if (c == act.size()) break;
        }
        if (out.empty()) { err = "no vertex inputs found in '" + entry + "'"; return false; }
        return true;
    }

    // Find program `name` in Ogre .program / .material script text. Follows `unified` (first HLSL delegate) and inheritance
    // (`vertex_program A hlsl : B`). Returns false if not found here (the caller may try other files).
    inline bool FindProgramDef(const std::string& text0, const std::string& name, ProgramDef& out, std::string& err, int depth = 0)
    {
        using namespace layout_detail;
        if (depth > 6) { err = "program inheritance too deep"; return false; }
        if (text0.size() > kMaxText) { err = "program script too large"; return false; }
        const std::string text = StripComments(text0);
        size_t at = 0;
        while ((at = text.find("vertex_program", at)) != std::string::npos)
        {
            const size_t lineEnd = text.find('{', at);
            if (lineEnd == std::string::npos) break;
            // header: vertex_program <name> <language> [: <parent>]
            std::string head = Trim(text.substr(at + 14, lineEnd - at - 14));
            std::string parent; const size_t colon = head.find(':');
            if (colon != std::string::npos) { parent = Trim(head.substr(colon + 1)); head = Trim(head.substr(0, colon)); }
            const size_t sp = head.find_first_of(" \t\r\n");
            const std::string n = sp == std::string::npos ? head : head.substr(0, sp);
            const std::string lang = sp == std::string::npos ? std::string() : Trim(head.substr(sp));
            // the block body (matching braces)
            int dep = 0; size_t endB = std::string::npos;
            for (size_t i = lineEnd; i < text.size(); ++i) { if (text[i] == '{') ++dep; else if (text[i] == '}' && --dep == 0) { endB = i; break; } }
            if (endB == std::string::npos) { err = "unterminated program block"; return false; }
            if (n != name) { at = endB; continue; }
            const std::string body = text.substr(lineEnd + 1, endB - lineEnd - 1);
            if (!parent.empty() && !FindProgramDef(text0, parent, out, err, depth + 1)) return false;
            out.language = lang.empty() ? out.language : lang;
            size_t ls = 0;
            while (ls < body.size())
            {
                size_t le = body.find('\n', ls); if (le == std::string::npos) le = body.size();
                const std::string line = Trim(body.substr(ls, le - ls)); ls = le + 1;
                if (line.empty() || line[0] == '{' || line[0] == '}') continue;
                size_t w = line.find_first_of(" \t"); const std::string key = line.substr(0, w), val = w == std::string::npos ? std::string() : Trim(line.substr(w));
                if (key == "default_params") break;   // its block holds params, not program keys
                if (key == "source") out.source = val;
                else if (key == "entry_point") out.entry = val;
                else if (key == "preprocessor_defines")
                {
                    out.defines.clear(); size_t p = 0;
                    while (p <= val.size())
                    {
                        size_t c = val.find_first_of(",; \t", p); if (c == std::string::npos) c = val.size();
                        std::string d = Trim(val.substr(p, c - p)); const size_t eq = d.find('='); if (eq != std::string::npos) d = d.substr(0, eq);
                        if (!d.empty() && out.defines.size() < 64) out.defines.push_back(d);
                        p = c + 1;
                    }
                }
                else if (key == "delegate" && lang == "unified")
                {
                    ProgramDef dd; std::string e2;
                    if (FindProgramDef(text0, val, dd, e2, depth + 1) && (dd.language == "hlsl"))
                    { out = dd; return true; }
                }
            }
            if (lang == "unified") { err = "unified program '" + name + "' has no HLSL delegate here"; return false; }
            return true;
        }
        err = "vertex program '" + name + "' not found";
        return false;
    }

    // Does submesh `s` supply every input? Blend indices / weights come from bone assignments (Ogre builds those buffers
    // when the mesh loads), so they count as present when the submesh (or the mesh) has bone weights.
    struct LayoutReport { bool ok; std::string have, need, missing; };
    inline LayoutReport CheckLayout(const MeshSubData& s, bool meshHasBoneWeights, const std::vector<ShaderInput>& inputs)
    {
        LayoutReport r; r.ok = true;
        const bool bones = meshHasBoneWeights || !s.weights.empty();
        char b[48];
        for (size_t i = 0; i < s.elemSemantic.size(); ++i)
        {
            const int sem = s.elemSemantic[i];
            if (sem == VES_TEXTURE_COORDINATES || s.elemIndex[i] != 0) _snprintf_s(b, sizeof(b), _TRUNCATE, "%s%s%d", r.have.empty() ? "" : " ", SemanticName(sem), (int)s.elemIndex[i]);
            else _snprintf_s(b, sizeof(b), _TRUNCATE, "%s%s", r.have.empty() ? "" : " ", SemanticName(sem));
            r.have += b;
        }
        if (bones) r.have += r.have.empty() ? "(bone weights)" : " (bone weights)";
        for (size_t k = 0; k < inputs.size(); ++k)
        {
            const ShaderInput& in = inputs[k];
            if (in.semantic < 0) continue;
            r.need += (r.need.empty() ? "" : " ") + in.hlsl;
            bool found = false;
            if (in.semantic == VES_BLEND_INDICES || in.semantic == VES_BLEND_WEIGHTS) found = bones;
            for (size_t i = 0; i < s.elemSemantic.size() && !found; ++i)
                if (s.elemSemantic[i] == in.semantic && s.elemIndex[i] == in.index) found = true;
            if (!found) { r.ok = false; r.missing += (r.missing.empty() ? "" : " ") + in.hlsl; }
        }
        return r;
    }
}
