// RigWriter.h - turns an auto-rig (AutoRig.h) into the two files LEAF loads: the rigged .mesh and its .skeleton.
// Author: PZA. Part of LEAF (GPLv3 or later). Header-only, no Ogre or Kenshi dependency, C++03 (VS2010 v100).
//
// The rigged .mesh is the garment's own file, read with MeshOutFromFile (every vertex element, LOD and edge list kept),
// with only three things changed:
//   - every submesh's bone weights = the rig's (Result::wb / ww: body bones keep their handles, cloth bone k is handle
//     bodyBones + k); vertices the rig didn't touch keep their own 3 heaviest weights;
//   - the skeleton link = the new skeleton's resource name;
//   - the bounds grow by `boundsPad` x the extent on every side (Ogre culls a skinned entity by its mesh bounds: a hem
//     swinging out of the original box would vanish at the screen edge).
// The .skeleton is the body skeleton (bones in handle order) plus one bone per cloth bone, parented to the body bone the
// cloth bone follows, its bind pose = the rig's bind frame expressed in that parent's space. Body animations are dropped
// by default (`keepAnims`): LEAF poses the copy from the body's bone matrices (method 1), and Kenshi's character
// skeleton carries hundreds of animations (MBs per cached rig).
//
// Before returning, both buffers are parsed back (MeshFile.h, SkeletonFile.h) and compared with the rig: vertex count,
// positions unchanged, the weights per vertex, every cloth bone's derived bind position and rotation. Any difference over
// the tolerance refuses the rig (a wrong file never reaches the cache). The numbers come back in RigWriteStats for the
// log ("a rule that never logs is a failed test").
//
// Not handled yet (refused with a reason): meshes with shared geometry, garments whose vertex count differs from the
// file's (the caller built the Garment from another file).
#pragma once
#include <string>
#include <vector>
#include <math.h>
#include <stdio.h>
#include "AutoRig.h"
#include "MeshWriter.h"
#include "SkeletonWriter.h"
#include "MeshFile.h"
#include "SkeletonFile.h"

namespace leaf { namespace rigwrite {

struct Options
{
    bool keepAnims;        // copy the body skeleton's animations into the rig skeleton
    float boundsPad;       // grow the mesh bounds by this x extent on every side
    float posTol, rotTol;  // self-check tolerances: units, 1 - |dot(q, q')|
    Options() : keepAnims(false), boundsPad(0.25f), posTol(1e-3f), rotTol(1e-5f) {}
};

struct RigWriteStats
{
    unsigned meshBytes, skelBytes, vertices, weights, bodyBones, clothBones;
    float maxPosDiff;      // re-read garment positions vs the original file
    int tangentFrames;     // submeshes whose tangents + binormals were computed (the file had none; F77, 2026-11-21)
    float maxWeightDiff;   // re-read weights vs the rig
    float maxBonePos;      // re-read cloth bone bind positions vs the rig
    float maxBoneRot;      // 1 - |dot| of the bind rotations
    RigWriteStats() : meshBytes(0), skelBytes(0), vertices(0), weights(0), bodyBones(0), clothBones(0), maxPosDiff(0), tangentFrames(0), maxWeightDiff(0), maxBonePos(0), maxBoneRot(0) {}
};

namespace detail
{
    inline autorig::Quat Conj(const autorig::Quat& q) { return autorig::Quat(q.w, -q.x, -q.y, -q.z); }
    inline autorig::Quat Norm(const autorig::Quat& q) { const float l = sqrtf(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z); return l > 0 ? autorig::Quat(q.w / l, q.x / l, q.y / l, q.z / l) : autorig::Quat(); }
    inline std::string Fmt(const char* f, double a, double b = 0) { char buf[200]; _snprintf_s(buf, sizeof(buf), _TRUNCATE, f, a, b); return buf; }
    // derived bind scale per bone (Ogre inherits scale: derived = parent * local), for the local position of a child
    inline void DerivedScale(const SkeletonFileData& sd, std::vector<V3>& sc)
    {
        const size_t n = sd.bones.size(); sc.assign(n, V3(1, 1, 1)); std::vector<char> done(n, 0);
        for (size_t pass = 0; pass <= n; ++pass)
        {
            bool any = false;
            for (size_t i = 0; i < n; ++i)
            {
                if (done[i]) continue;
                const int p = sd.bones[i].parent;
                if (p >= 0 && (p >= (int)n || !done[p])) continue;
                const V3 ps = p >= 0 ? sc[p] : V3(1, 1, 1);
                sc[i] = V3(ps.x * sd.bones[i].scale[0], ps.y * sd.bones[i].scale[1], ps.z * sd.bones[i].scale[2]);
                done[i] = 1; any = true;
            }
            if (!any) break;
        }
    }
}

// meshBytes: the garment's own .mesh file (the one the Garment was built from, MeshFile order).
// body: the body skeleton the rig was generated against (bodyBones bones). skelLink: the resource name the rigged mesh
// links to (e.g. "<stem>.skeleton"). Returns false + err when the rig can't be written or fails its self-check.
inline bool BuildRigFiles(const autorig::Result& R, const autorig::Garment& g, const unsigned char* meshBytes, size_t meshSize,
                          const SkeletonFileData& body, const std::string& skelLink,
                          std::vector<unsigned char>& meshOut, std::vector<unsigned char>& skelOut, std::string& err,
                          RigWriteStats* statsOut = 0, const Options& opt = Options())
{
    using namespace autorig;
    RigWriteStats st;
    meshOut.clear(); skelOut.clear(); err.clear();
    if (!R.ok) { err = "the rig was not generated (" + R.error + ")"; return false; }
    if (R.bodyBones != (int)body.bones.size()) { err = detail::Fmt("the rig was made for %.0f body bones, the skeleton has %.0f", R.bodyBones, (double)body.bones.size()); return false; }
    const size_t N = g.N();
    if (R.wb.size() != N * MAX_W || R.ww.size() != N * MAX_W) { err = "the rig's weights do not match the garment"; return false; }
    const int total = R.bodyBones + (int)R.bones.size();
    if (total > 65535) { err = "too many bones"; return false; }

    // ---- the mesh
    MeshOut m;
    if (!meshBytes || !MeshOutFromFile(meshBytes, meshSize, m, err)) { err = "garment mesh: " + err; return false; }
    if (m.hasShared) { err = "garment mesh uses shared geometry (not supported yet)"; return false; }
    size_t fileVerts = 0;
    for (size_t s = 0; s < m.subs.size(); ++s) fileVerts += m.subs[s].geo.vertexCount;
    if (fileVerts != N) { err = detail::Fmt("garment has %.0f vertices, its mesh file %.0f", (double)N, (double)fileVerts); return false; }
    size_t at = 0;
    for (size_t s = 0; s < m.subs.size(); ++s)
    {   // F77: Kenshi's skin shader declares BINORMAL0, so the writer refuses a skinned submesh without tangents AND binormals. A
        // garment exported without them (longcoat_captain_03_medic_m, mod garments; the sweep 2026-11-20) gets both computed from its
        // normals and uv set 0, in Kenshi's own split layout (position + normal, then the rest). No normals or no uvs: the writer's
        // refusal stands (nothing to build a frame from).
        MeshOutGeometry& g = m.subs[s].geo;
        if (!m.subs[s].useShared && (g.tangents.empty() || g.binormals.empty()) && !g.normals.empty() && !g.uvs.empty())
        {
            MeshOutGeometry t = g;
            for (size_t e = t.extra.size(); e-- > 0; ) if (t.extra[e].semantic == MS_TANGENT || t.extra[e].semantic == MS_BINORMAL) t.extra.erase(t.extra.begin() + e);
            if (ComputeTangentFrame(t, m.subs[s].indices, 4)) { t.layout = ML_SPLIT; t.decl.clear(); t.strides.clear(); g = t; ++st.tangentFrames; }
        }
    }
    for (size_t s = 0; s < m.subs.size(); ++s)
    {
        MeshOutSub& sub = m.subs[s];
        sub.weights.clear();
        for (unsigned v = 0; v < sub.geo.vertexCount; ++v, ++at)
            for (int k = 0; k < MAX_W; ++k)
            {
                const int b = R.wb[at * MAX_W + k]; const float w = R.ww[at * MAX_W + k];
                if (b < 0 || !(w > 0)) continue;
                if (b >= total) { err = detail::Fmt("vertex %.0f weighted to bone %.0f past the rig skeleton", (double)at, b); return false; }
                MeshVertexBoneWeight bw; bw.vertex = v; bw.bone = (unsigned short)b; bw.weight = w;
                sub.weights.push_back(bw);
            }
        st.weights += (unsigned)sub.weights.size();
    }
    m.skeleton = skelLink;
    m.skeletallyAnimated = -1;
    {   // bounds: the file's own box (or the vertices'), grown
        float mn[3], mx[3], rad = 0;
        if (m.autoBounds) ComputeMeshBounds(m, mn, mx, rad, 0); else for (int i = 0; i < 3; ++i) { mn[i] = m.boundsMin[i]; mx[i] = m.boundsMax[i]; }
        float r2 = 0;
        for (int i = 0; i < 3; ++i)
        {
            const float e = (mx[i] - mn[i]) * opt.boundsPad; mn[i] -= e; mx[i] += e;
            const float a = (std::max)(fabsf(mn[i]), fabsf(mx[i])); r2 += a * a;
        }
        m.autoBounds = false;
        for (int i = 0; i < 3; ++i) { m.boundsMin[i] = mn[i]; m.boundsMax[i] = mx[i]; }
        m.radius = (std::max)(m.radius, sqrtf(r2));
    }
    if (!WriteMeshToBuffer(m, meshOut, err)) { err = "mesh writer: " + err; return false; }

    // ---- the skeleton
    SkeletonOut so = SkeletonOutFrom(body);
    if (!opt.keepAnims) so.anims.clear();
    Skeleton ks; SkeletonFrom(body, ks);
    std::vector<V3> dsc; detail::DerivedScale(body, dsc);
    for (size_t c = 0; c < R.bones.size(); ++c)
    {
        const Bone& cb = R.bones[c];
        if (cb.parent < 0 || cb.parent >= R.bodyBones) { err = "cloth bone " + cb.name + " has no body parent"; return false; }
        const V3 pp = ks.pos[cb.parent]; const Quat pr = detail::Norm(ks.rot[cb.parent]); const V3 ps = dsc[cb.parent];
        if (!(fabsf(ps.x) > 1e-6f && fabsf(ps.y) > 1e-6f && fabsf(ps.z) > 1e-6f)) { err = "cloth bone parent has zero scale: " + cb.name; return false; }
        const V3 lp = QRot(detail::Conj(pr), cb.pos - pp);
        const Quat lr = detail::Norm(QMul(detail::Conj(pr), detail::Norm(cb.rot)));
        SkelBone nb; nb.name = cb.name; nb.parent = cb.parent;
        nb.pos[0] = lp.x / ps.x; nb.pos[1] = lp.y / ps.y; nb.pos[2] = lp.z / ps.z;
        nb.rot[0] = lr.w; nb.rot[1] = lr.x; nb.rot[2] = lr.y; nb.rot[3] = lr.z;
        so.bones.push_back(nb);
    }
    if (!WriteSkeletonToBuffer(so, skelOut, err)) { err = "skeleton writer: " + err; meshOut.clear(); return false; }

    // ---- self-check: read both back
    {
        MeshFileData md;
        if (!ParseMeshFile(&meshOut[0], meshOut.size(), md)) { err = "self-check: the written mesh does not parse (" + md.error + ")"; meshOut.clear(); skelOut.clear(); return false; }
        if (md.TotalVerts() != N || md.skeleton != skelLink) { err = "self-check: the written mesh has the wrong vertex count or skeleton link"; meshOut.clear(); skelOut.clear(); return false; }
        size_t v0 = 0;
        for (size_t s = 0; s < md.subs.size(); ++s)
        {
            const MeshSubData& sd = md.subs[s];
            for (unsigned v = 0; v < sd.vertexCount; ++v)
                for (int i = 0; i < 3; ++i)
                {
                    const float o = i == 0 ? g.pos[v0 + v].x : (i == 1 ? g.pos[v0 + v].y : g.pos[v0 + v].z);
                    st.maxPosDiff = (std::max)(st.maxPosDiff, fabsf(sd.positions[v * 3 + i] - o));
                }
            std::vector<float> got((size_t)sd.vertexCount * total, 0.0f);   // dense per submesh: fine for <= a few 100 bones
            if ((size_t)sd.vertexCount * total > 64u * 1024 * 1024) { err = "self-check: too large"; meshOut.clear(); skelOut.clear(); return false; }
            for (size_t k = 0; k < sd.weights.size(); ++k) { const MeshVertexBoneWeight& w = sd.weights[k]; if (w.vertex < sd.vertexCount && w.bone < total) got[(size_t)w.vertex * total + w.bone] += w.weight; }
            for (unsigned v = 0; v < sd.vertexCount; ++v)
                for (int k = 0; k < MAX_W; ++k)
                {
                    const int b = R.wb[(v0 + v) * MAX_W + k]; const float w = R.ww[(v0 + v) * MAX_W + k];
                    if (b < 0 || !(w > 0)) continue;
                    float& gw = got[(size_t)v * total + b]; st.maxWeightDiff = (std::max)(st.maxWeightDiff, fabsf(gw - w)); gw = 0;
                }
            for (size_t k = 0; k < got.size(); ++k) st.maxWeightDiff = (std::max)(st.maxWeightDiff, fabsf(got[k]));   // weights the rig didn't have
            v0 += sd.vertexCount;
        }
        SkeletonFileData back;
        if (!ParseSkeletonFile(&skelOut[0], skelOut.size(), back) || (int)back.bones.size() != total) { err = "self-check: the written skeleton does not parse back with every bone"; meshOut.clear(); skelOut.clear(); return false; }
        Skeleton kb; SkeletonFrom(back, kb);
        for (int b = 0; b < R.bodyBones; ++b) st.maxBonePos = (std::max)(st.maxBonePos, Len(kb.pos[b] - ks.pos[b]));
        for (size_t c = 0; c < R.bones.size(); ++c)
        {
            const int h = R.bodyBones + (int)c;
            if (kb.name[h] != R.bones[c].name) { err = "self-check: cloth bone name changed: " + R.bones[c].name; meshOut.clear(); skelOut.clear(); return false; }
            st.maxBonePos = (std::max)(st.maxBonePos, Len(kb.pos[h] - R.bones[c].pos));
            const Quat a = detail::Norm(kb.rot[h]), q = detail::Norm(R.bones[c].rot);
            const float d = fabsf(a.w * q.w + a.x * q.x + a.y * q.y + a.z * q.z);
            st.maxBoneRot = (std::max)(st.maxBoneRot, 1.0f - (d > 1 ? 1 : d));
        }
    }
    st.meshBytes = (unsigned)meshOut.size(); st.skelBytes = (unsigned)skelOut.size(); st.vertices = (unsigned)N;
    st.bodyBones = (unsigned)R.bodyBones; st.clothBones = (unsigned)R.bones.size();
    if (statsOut) *statsOut = st;
    if (st.maxPosDiff > 0 || st.maxWeightDiff > 1e-5f || st.maxBonePos > opt.posTol || st.maxBoneRot > opt.rotTol)
    {
        char b[300]; _snprintf_s(b, sizeof(b), _TRUNCATE, "self-check failed: positions %.6f, weights %.6f, bone bind position %.6f, rotation %.2e", st.maxPosDiff, st.maxWeightDiff, st.maxBonePos, st.maxBoneRot);
        err = b; meshOut.clear(); skelOut.clear(); return false;
    }
    return true;
}

// The context RigCache's writer callback needs (set with Cache::SetWriter(&WriteForCache, &ctx)).
struct CacheContext
{
    const unsigned char* meshBytes; size_t meshSize;
    const SkeletonFileData* body;
    Options opt;
    RigWriteStats last;
    CacheContext() : meshBytes(0), meshSize(0), body(0) {}
};

inline bool WriteForCache(const autorig::Result& R, const autorig::Garment& g, const std::string& skelLink,
                          std::vector<unsigned char>& mesh, std::vector<unsigned char>& skel, std::string& err, void* user)
{
    CacheContext* c = (CacheContext*)user;
    if (!c || !c->body) { err = "rig writer: no garment mesh / body skeleton given"; return false; }
    return BuildRigFiles(R, g, c->meshBytes, c->meshSize, *c->body, skelLink, mesh, skel, err, &c->last, c->opt);
}

}} // namespace leaf::rigwrite
