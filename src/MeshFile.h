// MeshFile.h - reads Ogre binary .mesh files (MeshSerializer v1.30 / v1.40 / v1.41 / v1.8 / v1.10 / v1.100) from memory.
// Author: PZA. Part of LEAF (GPLv3 or later).
//
// LEAF's runtime auto-cloth needs a CPU copy of any worn mesh: positions, normals, UVs, faces and
// bone weights. Kenshi only keeps vertex positions of sub-entity 0 (findings F33), and the GPU
// buffers can't be read back safely, so LEAF opens the .mesh file through Ogre's resource system
// and parses it here. No Ogre or Kenshi types: plain data, safe to unit-test offline.
//
// It walks the file chunk by chunk ID, the way Ogre's own MeshSerializer does, and never trusts a CONTAINER length
// (mesh, submesh, geometry, LOD): Kenshi's older v1.8 / v1.41 meshes, about half the install, carry wrong ones, and
// the old length-walking version of this reader missed the skeleton link on 134 vanilla meshes (35 worn armour pieces)
// and dropped later submeshes on 17 (findings F98, F99). Everything LEAF reads comes before the LOD chunk in every
// file Ogre writes, so the walk stops at the LOD / edge list / pose / animation / extremes chunks, as Ogre would skip
// them for LEAF's purposes. Fixed-size fields are bounds-checked; counts are capped.
#pragma once
#include <vector>
#include <string>
#include <string.h>

namespace leaf
{
    struct MeshVertexBoneWeight { unsigned int vertex; unsigned short bone; float weight; };

    struct MeshSubData
    {
        std::string material;
        bool sharedVertices;
        unsigned int vertexCount;
        unsigned short operation;         // Ogre RenderOperation type (4 = triangle list, the only one accepted)
        std::vector<float> positions;     // xyz per vertex (bind pose, model space)
        std::vector<float> normals;       // xyz per vertex (empty if none)
        std::vector<float> uvs;           // uv per vertex (first set; empty if none)
        std::vector<unsigned int> indices;   // triangle list
        std::vector<MeshVertexBoneWeight> weights;
        std::vector<unsigned short> elemSemantic, elemIndex;   // the vertex declaration (Ogre semantic numbers), for the F77 layout check
        MeshSubData() : sharedVertices(false), vertexCount(0), operation(4) {}
    };

    struct MeshFileData
    {
        std::string version, skeleton;
        bool skeletallyAnimated;
        std::vector<MeshSubData> subs;
        std::string error;                // non-empty if the parse failed
        unsigned int meshBoneAssignments; // bone weights on the shared geometry (chunk 0x7000)
        unsigned short stopChunk;         // the chunk ID the walk stopped at (0 = end of file); for logs
        MeshFileData() : skeletallyAnimated(false), meshBoneAssignments(0), stopChunk(0) {}
        unsigned int TotalVerts() const { unsigned int n = 0; for (size_t i = 0; i < subs.size(); ++i) n += subs[i].vertexCount; return n; }
        unsigned int TotalTris() const { unsigned int n = 0; for (size_t i = 0; i < subs.size(); ++i) n += (unsigned)subs[i].indices.size() / 3; return n; }
        size_t TotalWeights() const { size_t n = 0; for (size_t i = 0; i < subs.size(); ++i) n += subs[i].weights.size(); return n; }
    };

    namespace meshfile_detail
    {
        enum
        {
            M_HEADER = 0x1000, M_MESH = 0x3000, M_SUBMESH = 0x4000, M_SUBMESH_OPERATION = 0x4010, M_SUBMESH_BONE_ASSIGNMENT = 0x4100,
            M_SUBMESH_TEXTURE_ALIAS = 0x4200,
            M_GEOMETRY = 0x5000, M_GEOMETRY_VERTEX_DECLARATION = 0x5100, M_GEOMETRY_VERTEX_ELEMENT = 0x5110,
            M_GEOMETRY_VERTEX_BUFFER = 0x5200, M_GEOMETRY_VERTEX_BUFFER_DATA = 0x5210, M_MESH_SKELETON_LINK = 0x6000,
            M_MESH_BONE_ASSIGNMENT = 0x7000, M_MESH_LOD = 0x8000, M_MESH_BOUNDS = 0x9000, M_SUBMESH_NAME_TABLE = 0xA000,
            M_SUBMESH_NAME_TABLE_ELEMENT = 0xA100, M_EDGE_LISTS = 0xB000, M_POSES = 0xC000, M_ANIMATIONS = 0xD000,
            M_TABLE_EXTREMES = 0xE000
        };
        enum { SEM_POSITION = 1, SEM_NORMAL = 4, SEM_UV = 7 };
        enum { VET_FLOAT2 = 1, VET_FLOAT3 = 2 };
        enum { kMaxVerts = 2000000, kMaxIndices = 6000000, kMaxSubs = 4096, kMaxElements = 64, kMaxBuffers = 16 };

        // bytes per element of an Ogre 1.10 VertexElementType (0 = unknown type)
        inline unsigned int TypeSize(unsigned short t)
        {
            static const unsigned char s[28] = { 4, 8, 12, 16, 4, 2, 4, 6, 8, 4, 4, 4, 8, 16, 24, 32, 2, 4, 6, 8, 4, 8, 12, 16, 4, 8, 12, 16 };
            return t < 28 ? s[t] : 0;
        }

        struct Reader
        {
            const unsigned char* d; size_t n, p; bool bad;
            Reader(const unsigned char* data, size_t size) : d(data), n(size), p(0), bad(false) {}
            bool Has(size_t k) { if (k > n || p > n - k) { bad = true; return false; } return true; }
            unsigned short U16() { unsigned short v = 0; if (Has(2)) { memcpy(&v, d + p, 2); p += 2; } return v; }
            unsigned int U32() { unsigned int v = 0; if (Has(4)) { memcpy(&v, d + p, 4); p += 4; } return v; }
            float F32() { float v = 0; if (Has(4)) { memcpy(&v, d + p, 4); p += 4; } return v; }
            bool Bool() { if (!Has(1)) return false; return d[p++] != 0; }
            std::string Str()
            {
                size_t e = p;
                while (e < n && d[e] != '\n' && e - p < 1024) ++e;
                if (e >= n || d[e] != '\n') { bad = true; return std::string(); }
                std::string s((const char*)d + p, e - p); p = e + 1; return s;
            }
            // ID of the chunk starting at p (0 if fewer than 6 bytes are left); Ogre decides what comes next by ID alone
            unsigned short Peek() const { if (p > n || n - p < 6) return 0; unsigned short v; memcpy(&v, d + p, 2); return v; }
            void SkipHeader() { if (Has(6)) p += 6; }
        };

        struct Element { unsigned short source, type, semantic, offset, index; };
        struct Geometry
        {
            unsigned int count;
            std::vector<Element> elements;
            std::vector<unsigned short> bufBind, bufSize;
            std::vector<size_t> bufOffset;   // offset of each buffer's data in the file
            Geometry() : count(0) {}
        };

        // r.p just after the 0x5000 chunk header. Reads the declaration and buffer chunks that follow by ID (Ogre's rule);
        // never reads at or past `end` (the file size, or less in tests).
        inline bool ReadGeometry(Reader& r, size_t end, Geometry& g)
        {
            // Start clean: a second geometry chunk must never keep the first one's buffer list with a new vertex
            // count (fuzz bug M1, 2026-11-01: it read count x vertex size bytes past the end of the file).
            g = Geometry();
            if (end < r.n) r.n = end;
            g.count = r.U32();
            if (g.count > kMaxVerts) return false;
            while (!r.bad)
            {
                const unsigned short id = r.Peek();
                if (id == M_GEOMETRY_VERTEX_DECLARATION)
                {
                    r.SkipHeader();
                    while (!r.bad && r.Peek() == M_GEOMETRY_VERTEX_ELEMENT)
                    {
                        r.SkipHeader();
                        Element e; e.source = r.U16(); e.type = r.U16(); e.semantic = r.U16(); e.offset = r.U16(); e.index = r.U16();
                        if (g.elements.size() >= kMaxElements) return false;
                        g.elements.push_back(e);
                    }
                }
                else if (id == M_GEOMETRY_VERTEX_BUFFER)
                {
                    r.SkipHeader();
                    const unsigned short bind = r.U16(), vsize = r.U16();
                    if (r.bad || r.Peek() != M_GEOMETRY_VERTEX_BUFFER_DATA) return false;
                    r.SkipHeader();
                    if (g.bufBind.size() >= kMaxBuffers) return false;
                    for (size_t b = 0; b < g.bufBind.size(); ++b) if (g.bufBind[b] == bind) return false;   // bound twice
                    // Ogre refuses a buffer whose vertex size is not the declaration's size for that source
                    unsigned int declSize = 0;
                    for (size_t i = 0; i < g.elements.size(); ++i)
                        if (g.elements[i].source == bind) { const unsigned int t = TypeSize(g.elements[i].type); if (!t) return false; declSize += t; }
                    if (declSize != vsize) return false;
                    if (!r.Has((size_t)vsize * g.count)) return false;
                    g.bufBind.push_back(bind); g.bufSize.push_back(vsize); g.bufOffset.push_back(r.p);
                    r.p += (size_t)vsize * g.count;
                }
                else break;
            }
            return !r.bad;
        }

        // copy one float2/float3 element into out (dim floats per vertex)
        inline bool Extract(const Reader& r, const Geometry& g, unsigned short semantic, int dim, std::vector<float>& out)
        {
            for (size_t i = 0; i < g.elements.size(); ++i)
            {
                const Element& e = g.elements[i];
                if (e.semantic != semantic || e.index != 0) continue;
                if ((dim == 3 && e.type != VET_FLOAT3) || (dim == 2 && e.type != VET_FLOAT2)) return false;
                for (size_t b = 0; b < g.bufBind.size(); ++b)
                {
                    if (g.bufBind[b] != e.source) continue;
                    if (e.offset + dim * 4 > g.bufSize[b]) return false;
                    // last line of defence: the whole buffer must lie inside the file
                    if (g.bufOffset[b] > r.n || (size_t)g.count * g.bufSize[b] > r.n - g.bufOffset[b]) return false;
                    out.resize((size_t)g.count * dim);
                    for (unsigned int v = 0; v < g.count; ++v)
                        memcpy(&out[(size_t)v * dim], r.d + g.bufOffset[b] + (size_t)v * g.bufSize[b] + e.offset, dim * 4);
                    return true;
                }
                return false;
            }
            return true;   // element absent: leave out empty
        }

        inline bool FillVerts(const Reader& r, const Geometry& g, MeshSubData& s, std::string& err)
        {
            s.vertexCount = g.count;
            s.elemSemantic.clear(); s.elemIndex.clear();
            for (size_t i = 0; i < g.elements.size() && i < 32; ++i) { s.elemSemantic.push_back(g.elements[i].semantic); s.elemIndex.push_back(g.elements[i].index); }
            if (!Extract(r, g, SEM_POSITION, 3, s.positions) || s.positions.empty()) { err = "no float3 positions"; return false; }
            if (!Extract(r, g, SEM_NORMAL, 3, s.normals)) s.normals.clear();
            if (!Extract(r, g, SEM_UV, 2, s.uvs)) s.uvs.clear();
            return true;
        }

        inline bool KnownVersion(const std::string& v)
        {
            // v1.20 and older store geometry in a different layout; Kenshi ships v1.8, v1.41 and v1.100 (F98)
            return v == "[MeshSerializer_v1.100]" || v == "[MeshSerializer_v1.10]" || v == "[MeshSerializer_v1.8]" ||
                   v == "[MeshSerializer_v1.41]" || v == "[MeshSerializer_v1.40]" || v == "[MeshSerializer_v1.30]";
        }
    }

    // Parse a whole .mesh file held in memory. Returns false (and sets out.error) on anything unexpected.
    inline bool ParseMeshFile(const unsigned char* data, size_t size, MeshFileData& out)
    {
        using namespace meshfile_detail;
        Reader r(data, size);
        if (r.U16() != M_HEADER) { out.error = "not an Ogre mesh"; return false; }
        out.version = r.Str();
        if (r.bad || out.version.find("MeshSerializer_v1.") == std::string::npos)
        { out.error = "no Ogre 1.x version string after the header (a newer Ogre's format?)"; return false; }
        if (!KnownVersion(out.version)) { out.error = "unsupported serializer version " + out.version; return false; }
        if (r.Peek() != M_MESH) { out.error = "no mesh chunk"; return false; }
        r.SkipHeader();
        out.skeletallyAnimated = r.Bool();
        Geometry shared; bool haveShared = false;
        std::vector<bool> subUsesShared;
        while (!r.bad)
        {
            const size_t start = r.p;
            const unsigned short id = r.Peek();
            if (id == M_SUBMESH)
            {
                r.SkipHeader();
                if (out.subs.size() >= kMaxSubs) { out.error = "too many submeshes"; return false; }
                out.subs.push_back(MeshSubData());
                MeshSubData& s = out.subs.back();
                s.material = r.Str();
                s.sharedVertices = r.Bool();
                unsigned int n = r.U32(); bool i32 = r.Bool();
                if (n > kMaxIndices || !r.Has((size_t)n * (i32 ? 4 : 2))) { out.error = "bad index count"; return false; }
                s.indices.resize(n);
                for (unsigned int i = 0; i < n; ++i) s.indices[i] = i32 ? r.U32() : r.U16();
                Geometry g; bool haveGeo = false;
                while (!r.bad)
                {
                    const unsigned short c2 = r.Peek();
                    if (c2 == M_GEOMETRY && haveGeo) { out.error = "submesh has two geometry chunks"; return false; }
                    if (c2 == M_GEOMETRY)
                    {
                        if (s.sharedVertices) { out.error = "submesh uses shared vertices but has its own geometry"; return false; }
                        r.SkipHeader();
                        if (!ReadGeometry(r, size, g)) { out.error = "bad submesh geometry"; return false; }
                        haveGeo = true;
                    }
                    else if (c2 == M_SUBMESH_BONE_ASSIGNMENT)
                    {
                        r.SkipHeader();
                        MeshVertexBoneWeight w; w.vertex = r.U32(); w.bone = r.U16(); w.weight = r.F32();
                        s.weights.push_back(w);
                    }
                    else if (c2 == M_SUBMESH_OPERATION) { r.SkipHeader(); s.operation = r.U16(); }
                    else if (c2 == M_SUBMESH_TEXTURE_ALIAS) { r.SkipHeader(); r.Str(); r.Str(); }
                    else break;
                }
                if (r.bad) break;
                if (!s.sharedVertices && !haveGeo) { out.error = "submesh without geometry"; return false; }
                if (s.operation != 4) { out.error = "submesh is not a triangle list"; return false; }
                if (haveGeo && !FillVerts(r, g, s, out.error)) return false;
                subUsesShared.push_back(!haveGeo);
            }
            else if (id == M_GEOMETRY)
            {
                if (haveShared) { out.error = "two shared geometry chunks"; return false; }
                r.SkipHeader();
                if (!ReadGeometry(r, size, shared)) { out.error = "bad shared geometry"; return false; }
                haveShared = true;
            }
            else if (id == M_MESH_SKELETON_LINK) { r.SkipHeader(); out.skeleton = r.Str(); }
            else if (id == M_MESH_BONE_ASSIGNMENT) { r.SkipHeader(); r.U32(); r.U16(); r.F32(); ++out.meshBoneAssignments; }
            else if (id == M_MESH_BOUNDS) { r.SkipHeader(); if (r.Has(28)) r.p += 28; }
            else if (id == M_SUBMESH_NAME_TABLE)
            {
                r.SkipHeader();
                while (!r.bad && r.Peek() == M_SUBMESH_NAME_TABLE_ELEMENT) { r.SkipHeader(); r.U16(); r.Str(); }
            }
            else
            {
                // LOD, edge lists, poses, animations, extremes (Ogre writes them after everything read here; the v1.8 LOD
                // length is wrong, F98), an unknown chunk (Ogre's reader stops there too), or the end of the file
                out.stopChunk = id;
                break;
            }
            if (r.p == start) { out.error = "no progress"; return false; }   // can't happen; guards the loop
        }
        if (r.bad) { out.error = "truncated file"; return false; }
        // submeshes on shared geometry get a copy of it (rare in Kenshi's gear)
        for (size_t i = 0; i < out.subs.size(); ++i)
            if (subUsesShared[i])
            {
                if (!haveShared) { out.error = "submesh uses missing shared geometry"; return false; }
                if (!FillVerts(r, shared, out.subs[i], out.error)) return false;
            }
        // Everything the plugin indexes arrays with must be in range: a corrupt file with an out-of-range triangle index
        // or bone-weight vertex would read outside the vertex arrays (fuzz test sandbox/tests/fuzz_files.cpp, review row E9:
        // 4,597 of 40,308 damaged files were accepted with such indices before this check).
        for (size_t i = 0; i < out.subs.size(); ++i)
        {
            const MeshSubData& s = out.subs[i];
            if (s.indices.size() % 3) { out.error = "index count not a multiple of 3"; return false; }
            for (size_t k = 0; k < s.indices.size(); ++k)
                if (s.indices[k] >= s.vertexCount) { out.error = "triangle index out of range"; return false; }
            for (size_t k = 0; k < s.weights.size(); ++k)
                if (s.weights[k].vertex >= s.vertexCount) { out.error = "bone weight on a vertex out of range"; return false; }
        }
        if (out.subs.empty()) { if (out.error.empty()) out.error = "no submeshes"; return false; }
        return true;
    }
}
