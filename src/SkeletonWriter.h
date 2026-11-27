// SkeletonWriter.h - writes Ogre binary .skeleton files (Serializer_v1.80, the version of Kenshi's own skeletons).
// Author: PZA. Part of LEAF (GPLv3 or later). Header-only, no Ogre or Kenshi dependency, C++03 (VS2010 v100).
//
// Same data types as SkeletonFile.h (SkelBone, SkelAnim, quaternions as w, x, y, z; bones indexed by handle).
// Format facts (checked against Kenshi's skeletons and OgreXMLConverter 1.10, findings F98):
// - header 0x1000 + version string; v1.80 then a blend-mode chunk (u16, 0 = average); v1.10 has none;
// - one 0x2000 chunk per bone: name, u16 handle, position xyz, rotation xyzw, [scale xyz only if not 1,1,1];
//   its length field leaves the NAME out (Ogre's calcBoneSize quirk, the "unreliable lengths" SkeletonFile.h works
//   around). Ogre's reader decides whether a scale follows from that length, so the writer copies the quirk exactly;
// - one 0x3000 chunk per non-root bone (u16 child, u16 parent), in handle order;
// - 0x4000 animation: name, length, [0x4010 base info], 0x4100 tracks (u16 bone) each with 0x4110 keys
//   (time, rotation xyzw, translation xyz, [scale if not 1,1,1]); animation and track lengths include their children;
// - 0x5000 animation links: skeleton name, scale.
//
// Use:  leaf::SkeletonOut s; s.bones = ...; std::string err; leaf::WriteSkeletonFile(s, "cache/x.skeleton", err);
#pragma once
#include <vector>
#include <string>
#include <string.h>
#include <stdio.h>
#include "SkeletonFile.h"
#include "MeshWriter.h"   // WriteFileAtomic

namespace leaf
{
    struct SkelLink { std::string skeleton; float scale; SkelLink() : scale(1) {} };

    struct SkeletonOut
    {
        std::string version;               // default "[Serializer_v1.80]"; "[Serializer_v1.10]" writes no blend mode
        unsigned short blendMode;          // 0 = ANIMBLEND_AVERAGE (Kenshi), 1 = cumulative
        std::vector<SkelBone> bones;       // bones[i] has handle i; parent -1 = root
        std::vector<SkelAnim> anims;
        std::vector<SkelLink> links;
        SkeletonOut() : blendMode(0) {}
    };

    namespace skelwriter_detail
    {
        enum { HEADER = 0x1000, BLENDMODE = 0x1010, BONE = 0x2000, BONE_PARENT = 0x3000, ANIMATION = 0x4000,
               TRACK = 0x4100, KEYFRAME = 0x4110, LINK = 0x5000 };
        const size_t kMaxBones = 65535, kMaxKeys = 4000000;

        inline bool UnitScale(const float* s) { return s[0] == 1.0f && s[1] == 1.0f && s[2] == 1.0f; }
        inline bool Fin(float v) { return v == v && v < 3.0e38f && v > -3.0e38f; }
        inline bool FinN(const float* v, int n) { for (int i = 0; i < n; ++i) if (!Fin(v[i])) return false; return true; }
        inline bool BadName(const std::string& s) { return s.empty() || s.size() > 1000 || s.find('\n') != std::string::npos || s.find('\0') != std::string::npos; }
        // quaternion w, x, y, z -> Ogre's x, y, z, w
        inline void Quat(meshwriter_detail::Out& o, const float* q) { o.F32(q[1]); o.F32(q[2]); o.F32(q[3]); o.F32(q[0]); }
    }

    // Checks what Ogre would refuse or mis-read: names, parents (in range, no cycles), finite values, track bones.
    inline bool CheckSkeleton(const SkeletonOut& s, std::string& err)
    {
        using namespace skelwriter_detail;
        if (s.bones.empty()) { err = "skeleton has no bones"; return false; }
        if (s.bones.size() > kMaxBones) { err = "too many bones"; return false; }
        for (size_t i = 0; i < s.bones.size(); ++i)
        {
            const SkelBone& b = s.bones[i];
            if (BadName(b.name)) { err = "bad bone name"; return false; }
            for (size_t j = 0; j < i; ++j) if (s.bones[j].name == b.name) { err = "duplicate bone name " + b.name; return false; }
            if (b.parent < -1 || b.parent >= (int)s.bones.size() || b.parent == (int)i) { err = "bone parent out of range: " + b.name; return false; }
            if (!FinN(b.pos, 3) || !FinN(b.rot, 4) || !FinN(b.scale, 3)) { err = "non-finite bind pose: " + b.name; return false; }
            // Ogre normalises bind rotations on load: a zero quaternion becomes NaN
            if (b.rot[0] * b.rot[0] + b.rot[1] * b.rot[1] + b.rot[2] * b.rot[2] + b.rot[3] * b.rot[3] < 1e-6f) { err = "zero bind rotation: " + b.name; return false; }
            // walk up: a cycle never reaches a root
            int p = b.parent; size_t steps = 0;
            while (p >= 0 && steps <= s.bones.size()) { p = s.bones[p].parent; ++steps; }
            if (p >= 0) { err = "bone hierarchy has a cycle at " + b.name; return false; }
        }
        size_t keys = 0;
        for (size_t a = 0; a < s.anims.size(); ++a)
        {
            const SkelAnim& an = s.anims[a];
            if (BadName(an.name)) { err = "bad animation name"; return false; }
            for (size_t j = 0; j < a; ++j) if (s.anims[j].name == an.name) { err = "duplicate animation name " + an.name; return false; }
            if (!Fin(an.length) || an.length < 0) { err = "bad animation length: " + an.name; return false; }
            for (size_t t = 0; t < an.tracks.size(); ++t)
            {
                const SkelTrack& tr = an.tracks[t];
                if (tr.bone < 0 || tr.bone >= (int)s.bones.size()) { err = "animation track on a bone out of range: " + an.name; return false; }
                for (size_t j = 0; j < t; ++j) if (an.tracks[j].bone == tr.bone) { err = "two tracks for one bone: " + an.name; return false; }
                keys += tr.keys.size();
                for (size_t k = 0; k < tr.keys.size(); ++k)
                {
                    const SkelKey& kf = tr.keys[k];
                    if (!Fin(kf.time) || !FinN(kf.rot, 4) || !FinN(kf.trans, 3) || !FinN(kf.scale, 3)) { err = "non-finite keyframe: " + an.name; return false; }
                    if (k && kf.time < tr.keys[k - 1].time) { err = "keyframes out of time order: " + an.name; return false; }
                }
            }
        }
        if (keys > kMaxKeys) { err = "too many keyframes"; return false; }
        for (size_t i = 0; i < s.links.size(); ++i)
            if (BadName(s.links[i].skeleton) || !Fin(s.links[i].scale)) { err = "bad animation link"; return false; }
        return true;
    }

    inline bool WriteSkeletonToBuffer(const SkeletonOut& s, std::vector<unsigned char>& buf, std::string& err)
    {
        using namespace skelwriter_detail;
        buf.clear(); err.clear();
        if (!CheckSkeleton(s, err)) return false;
        const std::string ver = s.version.empty() ? std::string("[Serializer_v1.80]") : s.version;
        if (ver.find("Serializer_v1.") == std::string::npos || ver.find('\n') != std::string::npos) { err = "bad version string"; return false; }
        const bool v110 = ver.find("v1.10]") != std::string::npos;
        meshwriter_detail::Out o(buf);
        o.U16(HEADER); o.Str(ver);
        if (!v110) { o.Begin(BLENDMODE); o.U16(s.blendMode); o.End(); }
        for (size_t i = 0; i < s.bones.size(); ++i)
        {
            const SkelBone& b = s.bones[i];
            const bool scaled = !UnitScale(b.scale);
            const size_t start = buf.size();
            o.U16(BONE); o.U32(0);
            o.Str(b.name); o.U16((unsigned short)i);
            for (int k = 0; k < 3; ++k) o.F32(b.pos[k]);
            Quat(o, b.rot);
            if (scaled) for (int k = 0; k < 3; ++k) o.F32(b.scale[k]);
            const unsigned int len = 6 + 2 + 12 + 16 + (scaled ? 12 : 0);   // Ogre's length: the name is NOT counted
            memcpy(&buf[start + 2], &len, 4);
        }
        for (size_t i = 0; i < s.bones.size(); ++i)
            if (s.bones[i].parent >= 0) { o.Begin(BONE_PARENT); o.U16((unsigned short)i); o.U16((unsigned short)s.bones[i].parent); o.End(); }
        for (size_t a = 0; a < s.anims.size(); ++a)
        {
            const SkelAnim& an = s.anims[a];
            o.Begin(ANIMATION);
            o.Str(an.name); o.F32(an.length);
            for (size_t t = 0; t < an.tracks.size(); ++t)
            {
                const SkelTrack& tr = an.tracks[t];
                o.Begin(TRACK);
                o.U16((unsigned short)tr.bone);
                for (size_t k = 0; k < tr.keys.size(); ++k)
                {
                    const SkelKey& kf = tr.keys[k];
                    o.Begin(KEYFRAME);
                    o.F32(kf.time); Quat(o, kf.rot);
                    for (int c = 0; c < 3; ++c) o.F32(kf.trans[c]);
                    if (!UnitScale(kf.scale)) for (int c = 0; c < 3; ++c) o.F32(kf.scale[c]);
                    o.End();
                }
                o.End();
            }
            o.End();
        }
        for (size_t i = 0; i < s.links.size(); ++i) { o.Begin(LINK); o.Str(s.links[i].skeleton); o.F32(s.links[i].scale); o.End(); }
        return true;
    }

    inline bool WriteSkeletonFile(const SkeletonOut& s, const char* path, std::string& err)
    {
        std::vector<unsigned char> buf;
        return WriteSkeletonToBuffer(s, buf, err) && WriteFileAtomic(path, buf, err);
    }

    // A SkeletonFile.h parse into a SkeletonOut (that parser keeps no blend mode or links: average, none).
    inline SkeletonOut SkeletonOutFrom(const SkeletonFileData& f)
    {
        SkeletonOut s; s.version = f.version; s.bones = f.bones; s.anims = f.anims; return s;
    }

    // Any .skeleton into a SkeletonOut, blend mode and animation links included (read -> edit -> write).
    inline bool SkeletonOutFromFile(const unsigned char* data, size_t size, SkeletonOut& s, std::string& err)
    {
        using namespace skelfile_detail;
        s = SkeletonOut(); err.clear();
        SkeletonFileData f;
        if (!ParseSkeletonFile(data, size, f)) { err = f.error.empty() ? "unreadable skeleton" : f.error; return false; }
        s = SkeletonOutFrom(f);
        // second pass, field by field like SkeletonFile.h, for the two things it skips
        Reader r(data, size);
        r.U16(); r.Str();
        while (!r.bad && r.p + 6 <= r.n)
        {
            const unsigned short id = r.U16(); const unsigned int len = r.U32();
            if (id == BLENDMODE) s.blendMode = r.U16();
            else if (id == BONE) { r.Str(); r.U16(); for (int i = 0; i < 7; ++i) r.F(); if (len == 48 || (len != 36 && !r.NextIsChunk())) for (int i = 0; i < 3; ++i) r.F(); }
            else if (id == BONE_PARENT) { r.U16(); r.U16(); }
            else if (id == ANIMATION) { r.Str(); r.F(); }
            else if (id == ANIM_BASEINFO) { err = "animation base info is not supported by the writer"; return false; }
            else if (id == TRACK) r.U16();
            else if (id == KEYFRAME) { for (int i = 0; i < 8; ++i) r.F(); if (len == 50 || (len != 38 && !r.NextIsChunk())) for (int i = 0; i < 3; ++i) r.F(); }
            else if (id == LINK) { SkelLink l; l.skeleton = r.Str(); l.scale = r.F(); s.links.push_back(l); }
            else { err = "unknown chunk"; return false; }
        }
        if (r.bad) { err = "truncated file"; return false; }
        return true;
    }
}
