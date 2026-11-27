// SkeletonFile.h - reads an Ogre binary .skeleton file (bones, hierarchy, bind pose, animations).
// Header-only, no dependencies. Author: PZA. Licence: GPLv3 or later (see LICENSE).
//
// Kenshi's skeletons (Serializer_v1.80) look like they have unreliable chunk lengths: Ogre's bone length leaves the bone
// name out (findings F98). So this parser reads field by field and decides whether an optional scale follows from the
// bone / keyframe length the way Ogre does, peeking at the next chunk id only for unexpected lengths.
#pragma once
#include <string>
#include <vector>
#include <string.h>

namespace leaf
{
    struct SkelBone
    {
        std::string name;
        int parent;                 // index into bones, -1 = root
        float pos[3], rot[4], scale[3];   // bind pose, relative to the parent; rot = (w, x, y, z)
        SkelBone() : parent(-1) { pos[0] = pos[1] = pos[2] = 0; rot[0] = 1; rot[1] = rot[2] = rot[3] = 0; scale[0] = scale[1] = scale[2] = 1; }
    };
    struct SkelKey { float time; float rot[4]; float trans[3]; float scale[3]; };   // rot = (w, x, y, z)
    struct SkelTrack { int bone; std::vector<SkelKey> keys; };
    struct SkelAnim { std::string name; float length; std::vector<SkelTrack> tracks; };

    struct SkeletonFileData
    {
        std::string version, error;
        std::vector<SkelBone> bones;      // indexed by bone handle
        std::vector<SkelAnim> anims;
        int FindBone(const char* n) const { for (size_t i = 0; i < bones.size(); ++i) if (bones[i].name == n) return (int)i; return -1; }
        int FindAnim(const char* n) const { for (size_t i = 0; i < anims.size(); ++i) if (anims[i].name == n) return (int)i; return -1; }
    };

    namespace skelfile_detail
    {
        enum { HEADER = 0x1000, BLENDMODE = 0x1010, BONE = 0x2000, BONE_PARENT = 0x3000, ANIMATION = 0x4000,
               ANIM_BASEINFO = 0x4010, TRACK = 0x4100, KEYFRAME = 0x4110, LINK = 0x5000 };
        struct Reader
        {
            const unsigned char* d; size_t n, p; bool bad;
            Reader(const unsigned char* data, size_t size) : d(data), n(size), p(0), bad(false) {}
            bool Has(size_t k) { if (p + k > n) bad = true; return !bad; }
            unsigned short U16() { if (!Has(2)) return 0; unsigned short v; memcpy(&v, d + p, 2); p += 2; return v; }
            unsigned int U32() { if (!Has(4)) return 0; unsigned int v; memcpy(&v, d + p, 4); p += 4; return v; }
            float F() { if (!Has(4)) return 0; float v; memcpy(&v, d + p, 4); p += 4; return v; }
            std::string Str() { size_t e = p; while (e < n && d[e] != '\n') ++e; if (e >= n) { bad = true; return std::string(); }
                                std::string s((const char*)d + p, e - p); p = e + 1; return s; }
            bool NextIsChunk()
            {
                if (p + 2 > n) return true;
                unsigned short id; memcpy(&id, d + p, 2);
                return id == BLENDMODE || id == BONE || id == BONE_PARENT || id == ANIMATION || id == ANIM_BASEINFO ||
                       id == TRACK || id == KEYFRAME || id == LINK;
            }
        };
    }

    // Ogre stores quaternions as x, y, z, w; this returns them as w, x, y, z.
    inline bool ParseSkeletonFile(const unsigned char* data, size_t size, SkeletonFileData& out)
    {
        using namespace skelfile_detail;
        Reader r(data, size);
        out = SkeletonFileData();
        if (r.U16() != HEADER) { out.error = "not an Ogre skeleton"; return false; }
        out.version = r.Str();
        SkelTrack* track = NULL;
        while (!r.bad && r.p + 6 <= r.n)
        {
            // Lengths: Ogre's bone length leaves the name out (36 = no scale, 48 = scale) and a keyframe is 38 / 50; Ogre's
            // own reader decides "scale follows" from them, and so does this one. Only for any other length does it fall
            // back to peeking at the next chunk id (a scale float can look like a chunk id: fuzz_meshwriter, F98).
            const unsigned short id = r.U16(); const unsigned int len = r.U32();
            if (id == BLENDMODE) r.U16();
            else if (id == BONE)
            {
                SkelBone b; b.name = r.Str();
                const unsigned short h = r.U16();
                for (int i = 0; i < 3; ++i) b.pos[i] = r.F();
                float q[4]; for (int i = 0; i < 4; ++i) q[i] = r.F();
                b.rot[0] = q[3]; b.rot[1] = q[0]; b.rot[2] = q[1]; b.rot[3] = q[2];
                if (len == 48 || (len != 36 && !r.NextIsChunk())) for (int i = 0; i < 3; ++i) b.scale[i] = r.F();
                if (h >= out.bones.size()) out.bones.resize(h + 1);
                const int keepParent = out.bones[h].parent;
                out.bones[h] = b; out.bones[h].parent = keepParent;
            }
            else if (id == BONE_PARENT)
            {
                const unsigned short c = r.U16(), par = r.U16();
                if (c >= out.bones.size()) out.bones.resize(c + 1);
                out.bones[c].parent = par;
            }
            else if (id == ANIMATION)
            {
                SkelAnim a; a.name = r.Str(); a.length = r.F();
                out.anims.push_back(a); track = NULL;
            }
            else if (id == ANIM_BASEINFO) { r.Str(); r.F(); }
            else if (id == TRACK)
            {
                if (out.anims.empty()) { out.error = "track outside an animation"; return false; }
                SkelTrack t; t.bone = r.U16();
                out.anims.back().tracks.push_back(t); track = &out.anims.back().tracks.back();
            }
            else if (id == KEYFRAME)
            {
                if (!track) { out.error = "keyframe outside a track"; return false; }
                SkelKey k; k.time = r.F();
                float q[4]; for (int i = 0; i < 4; ++i) q[i] = r.F();
                k.rot[0] = q[3]; k.rot[1] = q[0]; k.rot[2] = q[1]; k.rot[3] = q[2];
                for (int i = 0; i < 3; ++i) k.trans[i] = r.F();
                k.scale[0] = k.scale[1] = k.scale[2] = 1;
                if (len == 50 || (len != 38 && !r.NextIsChunk())) for (int i = 0; i < 3; ++i) k.scale[i] = r.F();
                track->keys.push_back(k);
            }
            else if (id == LINK) { r.Str(); r.F(); }
            else { out.error = "unknown chunk"; return false; }
        }
        if (r.bad) { out.error = "truncated file"; return false; }
        // indices the users of this data rely on (fuzz test sandbox/tests/fuzz_files.cpp, review row E9)
        for (size_t i = 0; i < out.bones.size(); ++i)
            if (out.bones[i].parent >= (int)out.bones.size()) { out.error = "bone parent out of range"; return false; }
        for (size_t a = 0; a < out.anims.size(); ++a)
            for (size_t k = 0; k < out.anims[a].tracks.size(); ++k)
                if (out.anims[a].tracks[k].bone < 0 || out.anims[a].tracks[k].bone >= (int)out.bones.size()) { out.error = "animation track on a bone out of range"; return false; }
        return !out.bones.empty();
    }
}
