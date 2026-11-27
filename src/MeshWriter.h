// MeshWriter.h - writes Ogre binary .mesh files (MeshSerializer_v1.100, the format of Kenshi's own meshes).
// Author: PZA. Part of LEAF (GPLv3 or later). Header-only, no Ogre or Kenshi dependency, C++03 (VS2010 v100).
//
// Why: the auto-cloth route builds a rig from a worn garment and loads it like the test cape, so LEAF has to write
// .mesh files at run time (cache). The same writer serves any generated mesh (capes, flags, auto-cloth rigs).
//
// Format facts it relies on (checked against vanilla files and OgreXMLConverter 1.10, findings F98):
// - little-endian; strings end with '\n'; every chunk = u16 id + u32 length INCLUDING its own 6-byte header;
// - mesh chunk order: [shared geometry] submeshes [skeleton link] [mesh bone weights] [LOD] bounds name-table [rest];
// - submesh: material, shared flag, u32 index count, 32-bit flag, indices, [geometry], [texture aliases], operation,
//   bone weights (one 0x4100 chunk per weight, sorted by vertex);
// - the name table (0xA000) is always written, even empty; bounds = min, max, radius.
// Kenshi's skin shader declares BINORMAL0 (F77): a skinned mesh without tangents AND binormals is refused unless
// MeshWriteOptions::requireTangentFrame is false. ComputeTangentFrame() fills both from positions/normals/uvs.
//
// Use:
//   leaf::MeshOut m; m.skeleton = "leaf_cape.skeleton";
//   leaf::MeshOutSub s; s.material = "LEAF/Cape"; s.geo.positions = ...; s.geo.normals = ...; s.geo.uvs.push_back(uv);
//   s.indices = ...; s.weights = ...; leaf::ComputeTangentFrame(s.geo, s.indices);
//   m.subs.push_back(s);  std::string err;  leaf::WriteMeshFile(m, "cache/x.mesh", err);
// MeshOutFromFile() loads any v1.100 / v1.8 / v1.40 mesh into the same struct (every element, LOD and edge-list
// chunks kept as raw bytes), so read -> edit -> write keeps what LEAF doesn't touch. Clear lodChunk / tailChunks
// after changing a mesh's topology: they index the old vertices.
#pragma once
#include <vector>
#include <string>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <algorithm>
#include "MeshFile.h"   // MeshVertexBoneWeight

namespace leaf
{
    // Ogre vertex element semantics and types (OgreHardwareVertexBuffer.h numbering)
    enum MeshSemantic { MS_POSITION = 1, MS_BLEND_WEIGHTS = 2, MS_BLEND_INDICES = 3, MS_NORMAL = 4, MS_DIFFUSE = 5,
                        MS_SPECULAR = 6, MS_TEXCOORD = 7, MS_BINORMAL = 8, MS_TANGENT = 9 };
    enum MeshElemType { MT_FLOAT1 = 0, MT_FLOAT2 = 1, MT_FLOAT3 = 2, MT_FLOAT4 = 3, MT_COLOUR = 4, MT_SHORT1 = 5,
                        MT_SHORT2 = 6, MT_SHORT3 = 7, MT_SHORT4 = 8, MT_UBYTE4 = 9, MT_COLOUR_ARGB = 10, MT_COLOUR_ABGR = 11 };
    enum MeshLayout
    {
        ML_SINGLE = 0,   // one buffer: position normal tangent binormal diffuse specular uv0..n (OgreXMLConverter 1.10's
                         // order for one <vertexbuffer>; leaf_testcape.mesh, which draws in game, has this layout)
        ML_SPLIT = 1,    // buffer 0: position normal; buffer 1: the rest in the same order (Kenshi's vanilla gear)
        ML_CUSTOM = 2    // MeshOutGeometry::decl exactly as given (used by MeshOutFromFile to keep a file's layout)
    };
    enum { MESH_OT_TRIANGLE_LIST = 4 };

    inline unsigned int MeshElemTypeSize(unsigned short t)
    {
        switch (t)
        {
        case MT_FLOAT1: return 4; case MT_FLOAT2: return 8; case MT_FLOAT3: return 12; case MT_FLOAT4: return 16;
        case MT_COLOUR: case MT_COLOUR_ARGB: case MT_COLOUR_ABGR: case MT_UBYTE4: return 4;
        case MT_SHORT1: return 2; case MT_SHORT2: return 4; case MT_SHORT3: return 6; case MT_SHORT4: return 8;
        default: return 0;
        }
    }
    // D3D packed colour (MT_COLOUR_ARGB, what Kenshi's files use): channels 0..1, truncated like Ogre's
    // ColourValue::getAsARGB (so 0.5 -> 127, as OgreXMLConverter writes it)
    inline unsigned int PackColourARGB(float r, float g, float b, float a)
    {
        float c[4] = { a, r, g, b }; unsigned int v = 0;
        for (int i = 0; i < 4; ++i) { float x = c[i] < 0 ? 0 : (c[i] > 1 ? 1 : c[i]); v = (v << 8) | (unsigned int)(unsigned char)(x * 255.0f); }
        return v;
    }

    struct MeshOutElement { unsigned short source, type, semantic, offset, index; };
    // An element the named arrays don't cover (kept raw: vertexCount x MeshElemTypeSize(type) bytes)
    struct MeshOutRaw { unsigned short semantic, index, type; std::vector<unsigned char> bytes; };

    struct MeshOutGeometry
    {
        unsigned int vertexCount;            // 0 = positions.size() / 3
        std::vector<float> positions;        // xyz (required)
        std::vector<float> normals;          // xyz
        std::vector<float> tangents;         // tangentDim floats per vertex (3, or 4 with handedness in w)
        int tangentDim;
        std::vector<float> binormals;        // xyz
        std::vector<std::vector<float> > uvs;   // texture coordinate sets; uvDims[i] floats per vertex (default 2)
        std::vector<int> uvDims;
        std::vector<unsigned int> colours;   // diffuse, packed (colourType, default MT_COLOUR_ARGB)
        std::vector<unsigned int> speculars;
        unsigned short colourType;
        std::vector<MeshOutRaw> extra;
        int layout;                          // MeshLayout
        std::vector<MeshOutElement> decl;    // ML_CUSTOM only
        std::vector<unsigned short> strides; // optional vertex size per source (0 = packed); for byte-exact rewrites
        MeshOutGeometry() : vertexCount(0), tangentDim(3), colourType(MT_COLOUR_ARGB), layout(ML_SINGLE) {}
        unsigned int Count() const { return vertexCount ? vertexCount : (unsigned int)(positions.size() / 3); }
        int UvDim(size_t set) const { return set < uvDims.size() && uvDims[set] ? uvDims[set] : 2; }
    };

    struct MeshOutSub
    {
        std::string material;
        bool useShared;
        MeshOutGeometry geo;                     // ignored when useShared
        std::vector<unsigned int> indices;
        int index32;                             // -1 auto (32-bit only when needed), 0, 1
        unsigned short operation;                // MESH_OT_TRIANGLE_LIST
        std::vector<MeshVertexBoneWeight> weights;   // max 4 per vertex (Kenshi's shader reads the 3 heaviest)
        std::vector<std::pair<std::string, std::string> > textureAliases;
        std::vector<std::vector<unsigned char> > rawChunks;   // other submesh chunks, whole (header included)
        MeshOutSub() : useShared(false), index32(-1), operation(MESH_OT_TRIANGLE_LIST) {}
    };

    struct MeshOut
    {
        std::string version;                     // default "[MeshSerializer_v1.100]"
        std::string skeleton;                    // skeleton link ("" = none)
        int skeletallyAnimated;                  // -1 = (skeleton non-empty)
        bool hasShared; MeshOutGeometry shared; std::vector<MeshVertexBoneWeight> sharedWeights;
        std::vector<MeshOutSub> subs;
        bool autoBounds; float boundsPad;        // auto: AABB of all vertices, padded by boundsPad x extent (0 = what OgreXMLConverter writes)
        float boundsMin[3], boundsMax[3], radius;
        std::vector<std::pair<unsigned short, std::string> > subNames;
        std::vector<unsigned char> lodChunk;     // raw 0x8000 chunk (kept by MeshOutFromFile)
        std::vector<std::vector<unsigned char> > tailChunks;   // raw chunks after the name table (edge lists, poses...)
        MeshOut() : skeletallyAnimated(-1), hasShared(false), autoBounds(true), boundsPad(0), radius(0)
        { for (int i = 0; i < 3; ++i) boundsMin[i] = boundsMax[i] = 0; }
    };

    struct MeshWriteOptions
    {
        bool requireTangentFrame;   // F77: refuse a skinned submesh without tangents + binormals
        int maxWeightsPerVertex;    // Ogre keeps 4
        MeshWriteOptions() : requireTangentFrame(true), maxWeightsPerVertex(4) {}
    };

    namespace meshwriter_detail
    {
        enum
        {
            C_HEADER = 0x1000, C_MESH = 0x3000, C_SUBMESH = 0x4000, C_SUBMESH_OPERATION = 0x4010,
            C_SUBMESH_BONE_ASSIGNMENT = 0x4100, C_SUBMESH_TEXTURE_ALIAS = 0x4200, C_GEOMETRY = 0x5000,
            C_DECL = 0x5100, C_ELEM = 0x5110, C_VBUF = 0x5200, C_VBUF_DATA = 0x5210, C_SKELETON_LINK = 0x6000,
            C_MESH_BONE_ASSIGNMENT = 0x7000, C_LOD = 0x8000, C_BOUNDS = 0x9000, C_NAME_TABLE = 0xA000, C_NAME_ELEM = 0xA100
        };
        const unsigned int kMaxVerts = 2000000, kMaxIndices = 6000000;   // MeshFile.h refuses more

        struct Out
        {
            std::vector<unsigned char>& b; std::vector<size_t> open;
            explicit Out(std::vector<unsigned char>& buf) : b(buf) {}
            void Bytes(const void* p, size_t n) { if (n) { const unsigned char* c = (const unsigned char*)p; b.insert(b.end(), c, c + n); } }
            void U16(unsigned short v) { Bytes(&v, 2); }
            void U32(unsigned int v) { Bytes(&v, 4); }
            void F32(float v) { Bytes(&v, 4); }
            void Bool(bool v) { unsigned char c = v ? 1 : 0; Bytes(&c, 1); }
            void Str(const std::string& s) { Bytes(s.data(), s.size()); b.push_back('\n'); }
            void Begin(unsigned short id) { open.push_back(b.size()); U16(id); U32(0); }
            void End() { size_t s = open.back(); open.pop_back(); unsigned int len = (unsigned int)(b.size() - s); memcpy(&b[s + 2], &len, 4); }
        private:
            Out& operator=(const Out&);
        };

        inline bool Fin(float v) { return v == v && v < 3.0e38f && v > -3.0e38f; }
        inline bool BadName(const std::string& s) { return s.size() > 1000 || s.find('\n') != std::string::npos || s.find('\0') != std::string::npos; }

        // one element of the layout plus where its data lives
        struct Slot { MeshOutElement e; const unsigned char* data; unsigned int size; };

        inline bool AddSlot(std::vector<Slot>& v, unsigned short sem, unsigned short idx, unsigned short type, const void* data)
        {
            Slot s; s.e.source = 0; s.e.offset = 0; s.e.semantic = sem; s.e.index = idx; s.e.type = type;
            s.data = (const unsigned char*)data; s.size = MeshElemTypeSize(type); v.push_back(s); return true;
        }

        inline unsigned short FloatType(int dim) { return (unsigned short)(MT_FLOAT1 + dim - 1); }

        // the data a (semantic, index, type) element reads from; NULL + err if absent or the wrong shape
        inline const unsigned char* FindData(const MeshOutGeometry& g, unsigned short sem, unsigned short idx, unsigned short type, std::string& err)
        {
            const unsigned int n = g.Count();
            const unsigned int sz = MeshElemTypeSize(type);
            if (!sz) { err = "unsupported vertex element type"; return NULL; }
            for (size_t i = 0; i < g.extra.size(); ++i)
                if (g.extra[i].semantic == sem && g.extra[i].index == idx)
                {
                    if (g.extra[i].type != type || g.extra[i].bytes.size() != (size_t)n * sz) { err = "raw element size mismatch"; return NULL; }
                    return n ? &g.extra[i].bytes[0] : (const unsigned char*)"";
                }
            const std::vector<float>* f = NULL; int dim = 0; const std::vector<unsigned int>* u = NULL;
            if (sem == MS_POSITION && idx == 0) { f = &g.positions; dim = 3; }
            else if (sem == MS_NORMAL && idx == 0) { f = &g.normals; dim = 3; }
            else if (sem == MS_TANGENT && idx == 0) { f = &g.tangents; dim = g.tangentDim; }
            else if (sem == MS_BINORMAL && idx == 0) { f = &g.binormals; dim = 3; }
            else if (sem == MS_TEXCOORD && idx < g.uvs.size()) { f = &g.uvs[idx]; dim = g.UvDim(idx); }
            else if (sem == MS_DIFFUSE && idx == 0) u = &g.colours;
            else if (sem == MS_SPECULAR && idx == 0) u = &g.speculars;
            if (f)
            {
                if (dim < 1 || dim > 4 || type != FloatType(dim)) { err = "element type does not match its data"; return NULL; }
                if (f->size() != (size_t)n * dim) { err = "vertex array size does not match the vertex count"; return NULL; }
                return n ? (const unsigned char*)&(*f)[0] : (const unsigned char*)"";
            }
            if (u)
            {
                if (sz != 4 || type <= MT_FLOAT4 || (type >= MT_SHORT1 && type <= MT_SHORT4)) { err = "colour element type must be 4 bytes"; return NULL; }
                if (u->size() != n) { err = "colour array size does not match the vertex count"; return NULL; }
                return n ? (const unsigned char*)&(*u)[0] : (const unsigned char*)"";
            }
            err = "no data for a declared vertex element"; return NULL;
        }

        inline bool BuildLayout(const MeshOutGeometry& g, std::vector<Slot>& slots, std::string& err)
        {
            slots.clear();
            const unsigned int n = g.Count();
            if (g.layout == ML_CUSTOM)
            {
                if (g.decl.empty()) { err = "custom layout with an empty declaration"; return false; }
                for (size_t i = 0; i < g.decl.size(); ++i)
                {
                    Slot s; s.e = g.decl[i]; s.size = MeshElemTypeSize(s.e.type);
                    s.data = FindData(g, s.e.semantic, s.e.index, s.e.type, err);
                    if (!s.data) return false;
                    slots.push_back(s);
                }
            }
            else
            {
                if (g.layout != ML_SINGLE && g.layout != ML_SPLIT) { err = "unknown layout"; return false; }
                if (g.tangentDim != 3 && g.tangentDim != 4) { err = "tangentDim must be 3 or 4"; return false; }
                // XML importer order: position normal tangent binormal diffuse specular texcoords, then raw extras
                AddSlot(slots, MS_POSITION, 0, MT_FLOAT3, 0);
                if (!g.normals.empty()) AddSlot(slots, MS_NORMAL, 0, MT_FLOAT3, 0);
                if (!g.tangents.empty()) AddSlot(slots, MS_TANGENT, 0, FloatType(g.tangentDim), 0);
                if (!g.binormals.empty()) AddSlot(slots, MS_BINORMAL, 0, MT_FLOAT3, 0);
                if (!g.colours.empty()) AddSlot(slots, MS_DIFFUSE, 0, g.colourType, 0);
                if (!g.speculars.empty()) AddSlot(slots, MS_SPECULAR, 0, g.colourType, 0);
                for (size_t t = 0; t < g.uvs.size(); ++t)
                {
                    const int d = g.UvDim(t);
                    if (d < 1 || d > 4) { err = "uv dimension must be 1..4"; return false; }
                    AddSlot(slots, MS_TEXCOORD, (unsigned short)t, FloatType(d), 0);
                }
                for (size_t i = 0; i < g.extra.size(); ++i) AddSlot(slots, g.extra[i].semantic, g.extra[i].index, g.extra[i].type, 0);
                unsigned short off[2] = { 0, 0 };
                for (size_t i = 0; i < slots.size(); ++i)
                {
                    Slot& s = slots[i];
                    s.data = FindData(g, s.e.semantic, s.e.index, s.e.type, err);
                    if (!s.data) return false;
                    const unsigned short src = (g.layout == ML_SPLIT && s.e.semantic != MS_POSITION && s.e.semantic != MS_NORMAL) ? 1 : 0;
                    s.e.source = src; s.e.offset = off[src]; off[src] = (unsigned short)(off[src] + s.size);
                }
            }
            // every element must fit its buffer's vertex and no two may overlap or repeat
            for (size_t i = 0; i < slots.size(); ++i)
            {
                if (slots[i].e.source > 64) { err = "vertex buffer source out of range"; return false; }
                if ((unsigned)slots[i].e.offset + slots[i].size > 65535) { err = "vertex too large"; return false; }
                for (size_t j = 0; j < i; ++j)
                {
                    if (slots[j].e.semantic == slots[i].e.semantic && slots[j].e.index == slots[i].e.index) { err = "vertex element declared twice"; return false; }
                    if (slots[j].e.source == slots[i].e.source && slots[j].e.offset < slots[i].e.offset + slots[i].size &&
                        slots[i].e.offset < slots[j].e.offset + slots[j].size) { err = "vertex elements overlap"; return false; }
                }
            }
            bool havePos = false;
            for (size_t i = 0; i < slots.size(); ++i) if (slots[i].e.semantic == MS_POSITION && slots[i].e.index == 0 && slots[i].e.type == MT_FLOAT3) havePos = true;
            if (!havePos || n == 0) { err = "geometry needs float3 positions"; return false; }
            if (n > kMaxVerts) { err = "too many vertices"; return false; }
            // finite floats only (a NaN position poisons Ogre's bounds and the skin)
            for (size_t i = 0; i < slots.size(); ++i)
                if (slots[i].e.type <= MT_FLOAT4)
                {
                    const float* f = (const float*)slots[i].data; const size_t k = (size_t)n * (slots[i].size / 4);
                    for (size_t j = 0; j < k; ++j) if (!Fin(f[j])) { err = "non-finite vertex value"; return false; }
                }
            return true;
        }

        inline bool WriteGeometry(Out& o, const MeshOutGeometry& g, std::string& err)
        {
            std::vector<Slot> slots;
            if (!BuildLayout(g, slots, err)) return false;
            const unsigned int n = g.Count();
            o.Begin(C_GEOMETRY);
            o.U32(n);
            o.Begin(C_DECL);
            for (size_t i = 0; i < slots.size(); ++i)
            {
                o.Begin(C_ELEM);
                o.U16(slots[i].e.source); o.U16(slots[i].e.type); o.U16(slots[i].e.semantic); o.U16(slots[i].e.offset); o.U16(slots[i].e.index);
                o.End();
            }
            o.End();
            // buffers in source order (Ogre writes its binding map, sorted by index)
            unsigned short maxSrc = 0;
            for (size_t i = 0; i < slots.size(); ++i) maxSrc = (std::max)(maxSrc, slots[i].e.source);
            for (unsigned short src = 0; src <= maxSrc; ++src)
            {
                unsigned int vsize = 0, packed = 0; bool used = false;
                for (size_t i = 0; i < slots.size(); ++i)
                    if (slots[i].e.source == src) { used = true; packed += slots[i].size; vsize = (std::max)(vsize, (unsigned)slots[i].e.offset + slots[i].size); }
                if (!used) continue;
                if (src < g.strides.size() && g.strides[src])
                {
                    if (g.strides[src] < vsize) { err = "stride smaller than its elements"; return false; }
                    vsize = g.strides[src];
                }
                // Ogre (Kenshi's OgreMain too) refuses a buffer whose vertex size is not the sum of its elements' sizes
                // ("Buffer vertex size does not agree with vertex declaration"): no padded strides, no gaps (F99)
                if (vsize != packed) { err = "vertex buffer padded or with gaps (Ogre refuses it)"; return false; }
                o.Begin(C_VBUF);
                o.U16(src); o.U16((unsigned short)vsize);
                o.Begin(C_VBUF_DATA);
                const size_t base = o.b.size();
                o.b.resize(base + (size_t)vsize * n, 0);
                for (size_t i = 0; i < slots.size(); ++i)
                {
                    if (slots[i].e.source != src) continue;
                    const unsigned int sz = slots[i].size, off = slots[i].e.offset;
                    for (unsigned int v = 0; v < n; ++v) memcpy(&o.b[base + (size_t)v * vsize + off], slots[i].data + (size_t)v * sz, sz);
                }
                o.End(); o.End();
            }
            o.End();
            return true;
        }

        inline bool CheckWeights(const std::vector<MeshVertexBoneWeight>& w, unsigned int n, int maxPer, std::string& err)
        {
            std::vector<unsigned char> per(n, 0);
            for (size_t i = 0; i < w.size(); ++i)
            {
                if (w[i].vertex >= n) { err = "bone weight on a vertex out of range"; return false; }
                if (!Fin(w[i].weight)) { err = "non-finite bone weight"; return false; }
                if (++per[w[i].vertex] > maxPer) { err = "more bone weights on one vertex than allowed (Ogre keeps 4)"; return false; }
            }
            return true;
        }
        struct ByVertex { bool operator()(const MeshVertexBoneWeight& a, const MeshVertexBoneWeight& b) const { return a.vertex < b.vertex; } };
        inline void WriteWeights(Out& o, std::vector<MeshVertexBoneWeight> w, unsigned short chunk)
        {
            std::stable_sort(w.begin(), w.end(), ByVertex());   // Ogre keeps them in a multimap by vertex
            for (size_t i = 0; i < w.size(); ++i) { o.Begin(chunk); o.U32(w[i].vertex); o.U16(w[i].bone); o.F32(w[i].weight); o.End(); }
        }
        inline bool RawChunkOk(const std::vector<unsigned char>& c)
        {
            if (c.size() < 6) return false;
            unsigned int len; memcpy(&len, &c[2], 4); return len == c.size();
        }
        // float math on purpose: the same rounding as Ogre's own bounds code
        inline void Grow(float* mn, float* mx, float& r2, const std::vector<float>& p)
        {
            for (size_t i = 0; i + 2 < p.size(); i += 3)
            {
                for (int k = 0; k < 3; ++k) { mn[k] = (std::min)(mn[k], p[i + k]); mx[k] = (std::max)(mx[k], p[i + k]); }
                const float d = p[i] * p[i] + p[i + 1] * p[i + 1] + p[i + 2] * p[i + 2];
                if (d > r2) r2 = d;
            }
        }
    }

    // Bounds the way OgreXMLConverter 1.10 computes them: AABB of every position (no padding: pad = 0), radius = the
    // farthest vertex from the origin. pad > 0 grows the box by pad x its extent per side (e.g. for swinging cloth).
    inline void ComputeMeshBounds(const MeshOut& m, float* mn, float* mx, float& radius, float pad)
    {
        mn[0] = mn[1] = mn[2] = 3.0e38f; mx[0] = mx[1] = mx[2] = -3.0e38f; float r2 = 0;
        if (m.hasShared) meshwriter_detail::Grow(mn, mx, r2, m.shared.positions);
        for (size_t s = 0; s < m.subs.size(); ++s) if (!m.subs[s].useShared) meshwriter_detail::Grow(mn, mx, r2, m.subs[s].geo.positions);
        if (mn[0] > mx[0]) { for (int k = 0; k < 3; ++k) mn[k] = mx[k] = 0; }
        for (int k = 0; k < 3; ++k) { const float e = (mx[k] - mn[k]) * pad; mn[k] -= e; mx[k] += e; }
        radius = sqrtf(r2);
    }

    inline bool WriteMeshToBuffer(const MeshOut& m, std::vector<unsigned char>& buf, std::string& err, const MeshWriteOptions& opt = MeshWriteOptions())
    {
        using namespace meshwriter_detail;
        buf.clear(); err.clear();
        if (m.subs.empty()) { err = "mesh has no submeshes"; return false; }
        if (m.subs.size() > 65535) { err = "too many submeshes"; return false; }
        if (BadName(m.skeleton)) { err = "bad skeleton name"; return false; }
        const std::string ver = m.version.empty() ? std::string("[MeshSerializer_v1.100]") : m.version;
        if (BadName(ver) || ver.find("MeshSerializer_v1.") == std::string::npos) { err = "bad version string"; return false; }
        const bool skinnedMesh = !m.skeleton.empty();
        Out o(buf);
        o.U16(C_HEADER); o.Str(ver);
        o.Begin(C_MESH);
        o.Bool(m.skeletallyAnimated < 0 ? skinnedMesh : m.skeletallyAnimated != 0);
        if (m.hasShared)
        {
            if (!WriteGeometry(o, m.shared, err)) { err = "shared geometry: " + err; return false; }
            if (!CheckWeights(m.sharedWeights, m.shared.Count(), opt.maxWeightsPerVertex, err)) return false;
        }
        for (size_t si = 0; si < m.subs.size(); ++si)
        {
            const MeshOutSub& s = m.subs[si];
            char tag[32]; sprintf(tag, "submesh %u: ", (unsigned)si);
            if (BadName(s.material)) { err = tag + std::string("bad material name"); return false; }
            if (s.useShared && !m.hasShared) { err = tag + std::string("uses missing shared geometry"); return false; }
            const MeshOutGeometry& g = s.useShared ? m.shared : s.geo;
            const unsigned int n = g.Count();
            if (s.indices.size() > kMaxIndices) { err = tag + std::string("too many indices"); return false; }
            if (s.operation == MESH_OT_TRIANGLE_LIST && s.indices.size() % 3) { err = tag + std::string("index count not a multiple of 3"); return false; }
            unsigned int maxIdx = 0;
            for (size_t i = 0; i < s.indices.size(); ++i) maxIdx = (std::max)(maxIdx, s.indices[i]);
            if (!s.indices.empty() && maxIdx >= n) { err = tag + std::string("triangle index out of range"); return false; }
            const bool i32 = s.index32 < 0 ? maxIdx > 65535 : s.index32 != 0;
            if (!i32 && maxIdx > 65535) { err = tag + std::string("16-bit indices requested but an index is > 65535"); return false; }
            const std::vector<MeshVertexBoneWeight>& w = s.useShared ? m.sharedWeights : s.weights;
            if (opt.requireTangentFrame && (skinnedMesh || !w.empty()) && (g.tangents.empty() || g.binormals.empty()))
            { err = tag + std::string("skinned geometry needs tangents AND binormals (F77; ComputeTangentFrame)"); return false; }
            if (!CheckWeights(s.weights, n, opt.maxWeightsPerVertex, err)) { err = tag + err; return false; }
            o.Begin(C_SUBMESH);
            o.Str(s.material);
            o.Bool(s.useShared);
            o.U32((unsigned int)s.indices.size());
            o.Bool(i32);
            if (i32) { if (!s.indices.empty()) o.Bytes(&s.indices[0], s.indices.size() * 4); }
            else for (size_t i = 0; i < s.indices.size(); ++i) o.U16((unsigned short)s.indices[i]);
            if (!s.useShared && !WriteGeometry(o, s.geo, err)) { err = tag + err; return false; }
            for (size_t i = 0; i < s.textureAliases.size(); ++i)
            {
                if (BadName(s.textureAliases[i].first) || BadName(s.textureAliases[i].second)) { err = tag + std::string("bad texture alias"); return false; }
                o.Begin(C_SUBMESH_TEXTURE_ALIAS); o.Str(s.textureAliases[i].first); o.Str(s.textureAliases[i].second); o.End();
            }
            o.Begin(C_SUBMESH_OPERATION); o.U16(s.operation); o.End();
            WriteWeights(o, s.weights, C_SUBMESH_BONE_ASSIGNMENT);
            for (size_t i = 0; i < s.rawChunks.size(); ++i)
            {
                if (!RawChunkOk(s.rawChunks[i])) { err = tag + std::string("bad raw chunk"); return false; }
                o.Bytes(&s.rawChunks[i][0], s.rawChunks[i].size());
            }
            o.End();
        }
        if (skinnedMesh) { o.Begin(C_SKELETON_LINK); o.Str(m.skeleton); o.End(); }
        if (m.hasShared) WriteWeights(o, m.sharedWeights, C_MESH_BONE_ASSIGNMENT);
        if (!m.lodChunk.empty())
        {
            if (!RawChunkOk(m.lodChunk)) { err = "bad LOD chunk"; return false; }
            o.Bytes(&m.lodChunk[0], m.lodChunk.size());
        }
        float mn[3], mx[3], rad;
        if (m.autoBounds) ComputeMeshBounds(m, mn, mx, rad, m.boundsPad);
        else { for (int k = 0; k < 3; ++k) { mn[k] = m.boundsMin[k]; mx[k] = m.boundsMax[k]; } rad = m.radius; }
        for (int k = 0; k < 3; ++k) if (!Fin(mn[k]) || !Fin(mx[k])) { err = "non-finite bounds"; return false; }
        if (!Fin(rad)) { err = "non-finite bounds"; return false; }
        o.Begin(C_BOUNDS);
        for (int k = 0; k < 3; ++k) o.F32(mn[k]);
        for (int k = 0; k < 3; ++k) o.F32(mx[k]);
        o.F32(rad);
        o.End();
        o.Begin(C_NAME_TABLE);
        for (size_t i = 0; i < m.subNames.size(); ++i)
        {
            if (BadName(m.subNames[i].second) || m.subNames[i].first >= m.subs.size()) { err = "bad submesh name"; return false; }
            o.Begin(C_NAME_ELEM); o.U16(m.subNames[i].first); o.Str(m.subNames[i].second); o.End();
        }
        o.End();
        for (size_t i = 0; i < m.tailChunks.size(); ++i)
        {
            if (!RawChunkOk(m.tailChunks[i])) { err = "bad raw chunk"; return false; }
            o.Bytes(&m.tailChunks[i][0], m.tailChunks[i].size());
        }
        o.End();
        return true;
    }

#ifdef _WIN32
    namespace meshwriter_detail { extern "C" __declspec(dllimport) int __stdcall MoveFileExA(const char*, const char*, unsigned long); }
#endif
    // Writes buf to path through path + ".tmp" and a rename, so a reader (Ogre, another thread) never sees half a file.
    inline bool WriteFileAtomic(const char* path, const std::vector<unsigned char>& buf, std::string& err)
    {
        const std::string tmp = std::string(path) + ".tmp";
        FILE* f = fopen(tmp.c_str(), "wb");
        if (!f) { err = "cannot create " + tmp; return false; }
        const size_t w = buf.empty() ? 0 : fwrite(&buf[0], 1, buf.size(), f);
        const bool ok = fclose(f) == 0 && w == buf.size();
        if (!ok) { remove(tmp.c_str()); err = "cannot write " + tmp; return false; }
#ifdef _WIN32
        if (!meshwriter_detail::MoveFileExA(tmp.c_str(), path, 1 /*MOVEFILE_REPLACE_EXISTING*/)) { remove(tmp.c_str()); err = std::string("cannot replace ") + path; return false; }
#else
        if (rename(tmp.c_str(), path) != 0) { remove(tmp.c_str()); err = std::string("cannot replace ") + path; return false; }
#endif
        return true;
    }

    inline bool WriteMeshFile(const MeshOut& m, const char* path, std::string& err, const MeshWriteOptions& opt = MeshWriteOptions())
    {
        std::vector<unsigned char> buf;
        return WriteMeshToBuffer(m, buf, err, opt) && WriteFileAtomic(path, buf, err);
    }

    // ---------------------------------------------------------------------------------------------------------------
    // Helpers for generated meshes

    // Keeps the maxPer heaviest weights of each vertex (Kenshi's shader reads 3, Ogre keeps 4) and renormalises to 1.
    inline void LimitBoneWeights(std::vector<MeshVertexBoneWeight>& w, unsigned int vertexCount, int maxPer, bool renormalise)
    {
        std::vector<std::vector<MeshVertexBoneWeight> > per(vertexCount);
        for (size_t i = 0; i < w.size(); ++i) if (w[i].vertex < vertexCount && w[i].weight > 0) per[w[i].vertex].push_back(w[i]);
        w.clear();
        for (unsigned int v = 0; v < vertexCount; ++v)
        {
            std::vector<MeshVertexBoneWeight>& p = per[v];
            for (size_t a = 1; a < p.size(); ++a)   // insertion sort, heaviest first, stable
                for (size_t b = a; b > 0 && p[b].weight > p[b - 1].weight; --b) std::swap(p[b], p[b - 1]);
            if ((int)p.size() > maxPer) p.resize(maxPer);
            float sum = 0; for (size_t a = 0; a < p.size(); ++a) sum += p[a].weight;
            for (size_t a = 0; a < p.size(); ++a) { if (renormalise && sum > 0) p[a].weight /= sum; w.push_back(p[a]); }
        }
    }

    // Fills geo.tangents (xyzw, w = handedness) and geo.binormals (= cross(n, t) * w) from positions, normals and uv
    // set 0 (per-triangle UV derivatives, averaged per vertex, Gram-Schmidt against the normal). Degenerate UVs fall
    // back to any vector perpendicular to the normal. Returns false if normals or uvs are missing.
    inline bool ComputeTangentFrame(MeshOutGeometry& g, const std::vector<unsigned int>& tri, int tangentDim = 4)
    {
        const unsigned int n = g.Count();
        if (g.normals.size() != (size_t)n * 3 || g.uvs.empty() || g.UvDim(0) < 2 || g.uvs[0].size() != (size_t)n * g.UvDim(0)) return false;
        const int ud = g.UvDim(0);
        std::vector<double> t(n * 3, 0.0), b(n * 3, 0.0);
        for (size_t i = 0; i + 2 < tri.size(); i += 3)
        {
            const unsigned int a = tri[i], c = tri[i + 1], d = tri[i + 2];
            if (a >= n || c >= n || d >= n) continue;
            const float* p0 = &g.positions[a * 3]; const float* p1 = &g.positions[c * 3]; const float* p2 = &g.positions[d * 3];
            const float* w0 = &g.uvs[0][a * ud]; const float* w1 = &g.uvs[0][c * ud]; const float* w2 = &g.uvs[0][d * ud];
            const double e1[3] = { p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2] }, e2[3] = { p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2] };
            const double s1 = w1[0] - w0[0], t1 = w1[1] - w0[1], s2 = w2[0] - w0[0], t2 = w2[1] - w0[1];
            const double det = s1 * t2 - s2 * t1;
            if (fabs(det) < 1e-12) continue;
            const double r = 1.0 / det;
            for (int k = 0; k < 3; ++k)
            {
                const double tv = (e1[k] * t2 - e2[k] * t1) * r, bv = (e2[k] * s1 - e1[k] * s2) * r;
                t[a * 3 + k] += tv; t[c * 3 + k] += tv; t[d * 3 + k] += tv;
                b[a * 3 + k] += bv; b[c * 3 + k] += bv; b[d * 3 + k] += bv;
            }
        }
        g.tangentDim = tangentDim == 3 ? 3 : 4;
        g.tangents.assign((size_t)n * g.tangentDim, 0.0f); g.binormals.assign((size_t)n * 3, 0.0f);
        for (unsigned int v = 0; v < n; ++v)
        {
            double nv[3] = { g.normals[v * 3], g.normals[v * 3 + 1], g.normals[v * 3 + 2] };
            double nl = sqrt(nv[0] * nv[0] + nv[1] * nv[1] + nv[2] * nv[2]);
            if (nl < 1e-12) { nv[0] = 0; nv[1] = 1; nv[2] = 0; nl = 1; }
            for (int k = 0; k < 3; ++k) nv[k] /= nl;
            double tv[3] = { t[v * 3], t[v * 3 + 1], t[v * 3 + 2] };
            const double dn = tv[0] * nv[0] + tv[1] * nv[1] + tv[2] * nv[2];
            for (int k = 0; k < 3; ++k) tv[k] -= nv[k] * dn;
            double tl = sqrt(tv[0] * tv[0] + tv[1] * tv[1] + tv[2] * tv[2]);
            if (tl < 1e-9)
            {   // any perpendicular: cross(n, axis least aligned with n)
                const double ax[3] = { fabs(nv[0]) < 0.9 ? 1.0 : 0.0, fabs(nv[0]) < 0.9 ? 0.0 : 1.0, 0.0 };
                tv[0] = nv[1] * ax[2] - nv[2] * ax[1]; tv[1] = nv[2] * ax[0] - nv[0] * ax[2]; tv[2] = nv[0] * ax[1] - nv[1] * ax[0];
                tl = sqrt(tv[0] * tv[0] + tv[1] * tv[1] + tv[2] * tv[2]);
            }
            for (int k = 0; k < 3; ++k) tv[k] /= tl;
            const double cb[3] = { nv[1] * tv[2] - nv[2] * tv[1], nv[2] * tv[0] - nv[0] * tv[2], nv[0] * tv[1] - nv[1] * tv[0] };
            const double hand = (cb[0] * b[v * 3] + cb[1] * b[v * 3 + 1] + cb[2] * b[v * 3 + 2]) < 0 ? -1.0 : 1.0;
            for (int k = 0; k < 3; ++k) { g.tangents[v * g.tangentDim + k] = (float)tv[k]; g.binormals[v * 3 + k] = (float)(cb[k] * hand); }
            if (g.tangentDim == 4) g.tangents[v * 4 + 3] = (float)hand;
        }
        return true;
    }

    // ---------------------------------------------------------------------------------------------------------------
    // Loader: any .mesh into a MeshOut (layout kept as ML_CUSTOM with strides), for read -> edit -> write.
    // It walks chunks by id like Ogre's own reader and ignores container lengths: Kenshi's older v1.8 meshes (about
    // half the install) carry wrong submesh / geometry / mesh lengths (F98). Leaf chunks have fixed sizes.
    namespace meshwriter_detail
    {
        struct In
        {
            const unsigned char* d; size_t n, p; bool bad;
            In(const unsigned char* data, size_t size) : d(data), n(size), p(0), bad(false) {}
            bool Has(size_t k) { if (k > n || p > n - k) { bad = true; return false; } return true; }
            unsigned short U16() { unsigned short v = 0; if (Has(2)) { memcpy(&v, d + p, 2); p += 2; } return v; }
            unsigned int U32() { unsigned int v = 0; if (Has(4)) { memcpy(&v, d + p, 4); p += 4; } return v; }
            float F32() { float v = 0; if (Has(4)) { memcpy(&v, d + p, 4); p += 4; } return v; }
            bool Bool() { if (!Has(1)) return false; return d[p++] != 0; }
            std::string Str()
            {
                size_t e = p; while (e < n && d[e] != '\n' && e - p < 1024) ++e;
                if (e >= n || d[e] != '\n') { bad = true; return std::string(); }
                std::string s((const char*)d + p, e - p); p = e + 1; return s;
            }
            // id / declared length of the chunk at p (0 if fewer than 6 bytes are left)
            unsigned short Peek() const { if (p + 6 > n) return 0; unsigned short v; memcpy(&v, d + p, 2); return v; }
            unsigned int PeekLen() const { if (p + 6 > n) return 0; unsigned int v; memcpy(&v, d + p + 2, 4); return v; }
            void SkipHeader() { p += 6; }
        };
        inline bool MeshLevelId(unsigned short id)
        {
            return id == C_SUBMESH || id == C_GEOMETRY || id == C_SKELETON_LINK || id == C_MESH_BONE_ASSIGNMENT || id == C_LOD ||
                   id == C_BOUNDS || id == C_NAME_TABLE || id == 0xB000 || id == 0xC000 || id == 0xD000 || id == 0xE000;
        }

        // true if the bytes from q to the end are a clean run of the chunks Ogre writes after a LOD chunk (bounds, name
        // table with printable names, raw chunks whose length lands exactly) - used to find where a raw chunk ends.
        // (A skeleton link is not allowed here: Ogre writes it before the LOD, and the bytes of a LOD strategy name
        // once looked like one, 2026-11-04.)
        inline bool TailParses(const unsigned char* d, size_t n, size_t q)
        {
            int guard = 0;
            while (q < n && ++guard < 100000)
            {
                if (q + 6 > n) return false;
                unsigned short id; unsigned int len; memcpy(&id, d + q, 2); memcpy(&len, d + q + 2, 4);
                if (id == C_BOUNDS) { if (len != 34) return false; q += 34; }
                else if (id == C_NAME_TABLE)
                {
                    q += 6;
                    while (q + 8 <= n)
                    {
                        unsigned short e; memcpy(&e, d + q, 2); if (e != C_NAME_ELEM) break;
                        q += 8; while (q < n && d[q] != '\n') { if (d[q] < 0x20) return false; ++q; }
                        if (q >= n) return false; ++q;
                    }
                }
                else if (id == C_LOD || id == 0xB000 || id == 0xC000 || id == 0xD000 || id == 0xE000)
                { if (len < 6 || len > n - q) return false; q += len; }
                else return false;
            }
            return q == n;
        }

        // r.p just after the 0x5000 header
        inline bool LoadGeometry(In& r, MeshOutGeometry& g, std::string& err)
        {
            g = MeshOutGeometry();
            g.layout = ML_CUSTOM;
            const unsigned int n = r.U32();
            if (n > kMaxVerts) { err = "too many vertices"; return false; }
            g.vertexCount = n;
            std::vector<unsigned short> bind, size; std::vector<size_t> off;
            while (!r.bad)
            {
                const unsigned short id = r.Peek();
                if (id == C_DECL)
                {
                    r.SkipHeader();
                    while (!r.bad && r.Peek() == C_ELEM)
                    {
                        r.SkipHeader();
                        MeshOutElement e; e.source = r.U16(); e.type = r.U16(); e.semantic = r.U16(); e.offset = r.U16(); e.index = r.U16();
                        if (g.decl.size() >= 64) { err = "too many vertex elements"; return false; }
                        g.decl.push_back(e);
                    }
                }
                else if (id == C_VBUF)
                {
                    r.SkipHeader();
                    const unsigned short b = r.U16(), vs = r.U16();
                    if (r.Peek() != C_VBUF_DATA) { err = "vertex buffer without data"; return false; }
                    r.SkipHeader();
                    if (!r.Has((size_t)vs * n)) { err = "truncated vertex buffer"; return false; }
                    for (size_t i = 0; i < bind.size(); ++i) if (bind[i] == b) { err = "vertex buffer bound twice"; return false; }
                    bind.push_back(b); size.push_back(vs); off.push_back(r.p);
                    r.p += (size_t)vs * n;
                }
                else break;
            }
            if (r.bad) { err = "truncated geometry"; return false; }
            for (size_t i = 0; i < g.decl.size(); ++i)
            {
                const MeshOutElement& e = g.decl[i];
                const unsigned int sz = MeshElemTypeSize(e.type);
                if (!sz) { err = "unsupported vertex element type"; return false; }
                size_t b = 0; while (b < bind.size() && bind[b] != e.source) ++b;
                if (b == bind.size() || (unsigned)e.offset + sz > size[b]) { err = "vertex element outside its buffer"; return false; }
                for (size_t j = 0; j < i; ++j)
                    if (g.decl[j].semantic == e.semantic && g.decl[j].index == e.index) { err = "vertex element declared twice"; return false; }
                std::vector<unsigned char> bytes((size_t)n * sz);
                for (unsigned int v = 0; v < n; ++v) memcpy(&bytes[(size_t)v * sz], r.d + off[b] + (size_t)v * size[b] + e.offset, sz);
                std::vector<float>* f = NULL; int dim = 0; std::vector<unsigned int>* u = NULL;
                const bool isFloat = e.type <= MT_FLOAT4; const int fd = e.type + 1;
                if (e.semantic == MS_POSITION && e.index == 0 && e.type == MT_FLOAT3) { f = &g.positions; dim = 3; }
                else if (e.semantic == MS_NORMAL && e.index == 0 && e.type == MT_FLOAT3) { f = &g.normals; dim = 3; }
                else if (e.semantic == MS_TANGENT && e.index == 0 && (e.type == MT_FLOAT3 || e.type == MT_FLOAT4)) { f = &g.tangents; dim = fd; g.tangentDim = fd; }
                else if (e.semantic == MS_BINORMAL && e.index == 0 && e.type == MT_FLOAT3) { f = &g.binormals; dim = 3; }
                else if (e.semantic == MS_TEXCOORD && isFloat && e.index < 8)
                {
                    if (g.uvs.size() <= e.index) { g.uvs.resize(e.index + 1); g.uvDims.resize(e.index + 1, 0); }
                    f = &g.uvs[e.index]; dim = fd; g.uvDims[e.index] = fd;
                }
                else if ((e.semantic == MS_DIFFUSE || e.semantic == MS_SPECULAR) && e.index == 0 && sz == 4 && !isFloat &&
                         !(e.type >= MT_SHORT1 && e.type <= MT_SHORT4) &&
                         ((e.semantic == MS_DIFFUSE ? g.speculars : g.colours).empty() || g.colourType == e.type))
                { u = e.semantic == MS_DIFFUSE ? &g.colours : &g.speculars; g.colourType = e.type; }
                if (f) { f->resize((size_t)n * dim); if (n) memcpy(&(*f)[0], &bytes[0], bytes.size()); }
                else if (u) { u->resize(n); if (n) memcpy(&(*u)[0], &bytes[0], bytes.size()); }
                else { MeshOutRaw raw; raw.semantic = e.semantic; raw.index = e.index; raw.type = e.type; raw.bytes.swap(bytes); g.extra.push_back(raw); }
            }
            // named uv sets must be dense (0..k); a set missing in the middle can't be expressed
            for (size_t t = 0; t < g.uvs.size(); ++t) if (g.uvs[t].empty() && n) { err = "texture coordinate sets with a gap"; return false; }
            unsigned short maxSrc = 0; for (size_t i = 0; i < bind.size(); ++i) maxSrc = (std::max)(maxSrc, bind[i]);
            g.strides.assign(bind.empty() ? 0 : maxSrc + 1, 0);
            for (size_t i = 0; i < bind.size(); ++i) g.strides[bind[i]] = size[i];
            return true;
        }
    }

    inline bool MeshOutFromFile(const unsigned char* data, size_t size, MeshOut& m, std::string& err)
    {
        using namespace meshwriter_detail;
        m = MeshOut(); err.clear();
        In r(data, size);
        if (r.U16() != C_HEADER) { err = "not an Ogre mesh"; return false; }
        m.version = r.Str();
        if (r.bad || m.version.find("MeshSerializer_v1.") == std::string::npos) { err = "unknown version"; return false; }
        if (r.Peek() != C_MESH) { err = "no mesh chunk"; return false; }
        r.SkipHeader();
        m.skeletallyAnimated = r.Bool() ? 1 : 0;
        bool afterNames = false, sawBounds = false;
        while (!r.bad && r.p < size)
        {
            const unsigned short id = r.Peek();
            if (!id) { err = "trailing bytes after the last chunk"; return false; }
            if (id == C_SUBMESH)
            {
                r.SkipHeader();
                if (m.subs.size() >= 65535) { err = "too many submeshes"; return false; }
                MeshOutSub s;
                s.material = r.Str();
                s.useShared = r.Bool();
                const unsigned int ni = r.U32(); const bool i32 = r.Bool();
                s.index32 = i32 ? 1 : 0;
                if (ni > kMaxIndices || !r.Has((size_t)ni * (i32 ? 4 : 2))) { err = "bad index count"; return false; }
                s.indices.resize(ni);
                if (ni)
                {
                    if (i32) { memcpy(&s.indices[0], r.d + r.p, (size_t)ni * 4); r.p += (size_t)ni * 4; }
                    else for (unsigned int i = 0; i < ni; ++i) s.indices[i] = r.U16();
                }
                bool haveGeo = false;
                while (!r.bad)
                {
                    const unsigned short c2 = r.Peek();
                    if (c2 == C_GEOMETRY)
                    {
                        r.SkipHeader();
                        if (haveGeo) { err = "submesh has two geometry chunks"; return false; }
                        if (!LoadGeometry(r, s.geo, err)) return false;
                        haveGeo = true;
                    }
                    else if (c2 == C_SUBMESH_OPERATION) { r.SkipHeader(); s.operation = r.U16(); }
                    else if (c2 == C_SUBMESH_BONE_ASSIGNMENT) { r.SkipHeader(); MeshVertexBoneWeight w; w.vertex = r.U32(); w.bone = r.U16(); w.weight = r.F32(); s.weights.push_back(w); }
                    else if (c2 == C_SUBMESH_TEXTURE_ALIAS) { r.SkipHeader(); std::string a = r.Str(); std::string t = r.Str(); s.textureAliases.push_back(std::make_pair(a, t)); }
                    else break;
                }
                if (s.useShared == haveGeo) { err = "submesh geometry flag does not match its chunks"; return false; }
                m.subs.push_back(s);
            }
            else if (id == C_GEOMETRY)
            {
                r.SkipHeader();
                if (m.hasShared) { err = "two shared geometry chunks"; return false; }
                if (!LoadGeometry(r, m.shared, err)) { err = "shared geometry: " + err; return false; }
                m.hasShared = true;
            }
            else if (id == C_SKELETON_LINK) { r.SkipHeader(); m.skeleton = r.Str(); }
            else if (id == C_MESH_BONE_ASSIGNMENT) { r.SkipHeader(); MeshVertexBoneWeight w; w.vertex = r.U32(); w.bone = r.U16(); w.weight = r.F32(); m.sharedWeights.push_back(w); }
            else if (id == C_BOUNDS)
            {
                r.SkipHeader(); m.autoBounds = false; sawBounds = true;
                for (int k = 0; k < 3; ++k) m.boundsMin[k] = r.F32();
                for (int k = 0; k < 3; ++k) m.boundsMax[k] = r.F32();
                m.radius = r.F32();
            }
            else if (id == C_NAME_TABLE)
            {
                r.SkipHeader();
                while (!r.bad && r.Peek() == C_NAME_ELEM) { r.SkipHeader(); const unsigned short i = r.U16(); m.subNames.push_back(std::make_pair(i, r.Str())); }
                afterNames = true;
            }
            else if (MeshLevelId(id))
            {   // LOD, edge lists, poses, animations, extremes: kept raw. Their end is the declared length when the rest of
                // the file parses from there; v1.8 LOD chunks count only their own fields (F98), so otherwise the end is
                // the first later offset from which the rest of the file parses. The copy gets the true length.
                const size_t start = r.p, len = r.PeekLen();
                size_t stop = 0;
                if (len >= 6 && len <= size - start && TailParses(data, size, start + len)) stop = start + len;
                for (size_t q = start + 6; !stop && q <= size; ++q) if (TailParses(data, size, q)) stop = q;
                if (!stop) { err = "cannot find the end of a raw chunk"; return false; }
                r.p = stop;
                std::vector<unsigned char> c(data + start, data + stop);
                const unsigned int realLen = (unsigned int)(stop - start); memcpy(&c[2], &realLen, 4);
                if (id == C_LOD && !afterNames && m.lodChunk.empty()) m.lodChunk.swap(c); else m.tailChunks.push_back(c);
            }
            else { err = "unknown mesh chunk"; return false; }
        }
        if (r.bad) { err = "truncated file"; return false; }
        if (m.subs.empty()) { err = "no submeshes"; return false; }
        for (size_t i = 0; i < m.subNames.size(); ++i) if (m.subNames[i].first >= m.subs.size()) { err = "submesh name for a missing submesh"; return false; }
        if (!sawBounds) m.autoBounds = true;
        return true;
    }
}
