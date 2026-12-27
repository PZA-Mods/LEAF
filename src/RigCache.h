// RigCache.h - LEAF's auto-rig cache (LEAF 1.0 item 8). Author: PZA. Part of LEAF (GPLv3 or later).
//
// The auto-rig generator (AutoRig.h) turns a worn garment into a cloth rig; LEAF writes that rig as a .mesh + .skeleton
// pair and loads it like the C1 test cape. Generating takes a few milliseconds, writing and loading more, so each rig is
// kept on disk and reused.
//
//   folder   <Kenshi>\mods\LEAF\cache\autorig\            (inside LEAF's own mod: removing LEAF removes the cache)
//   files    <garment>_<key>.mesh, .skeleton, .leafrig.txt (the manifest: what made it, for the log and for people)
//   key      64-bit FNV-1a over: the garment .mesh file's BYTES + AutoRig VERSION + every generator setting.
//            A mod update that changes the mesh, a new LEAF that changes the generator, or a changed setting gives a new
//            key, so a stale rig can never be loaded. (Content hash, not size + time stamp: Workshop updates can keep the
//            size, and copies keep the time stamp; hashing a ~1 MB mesh costs about a millisecond.)
//   hit      the manifest, the .mesh and the .skeleton all exist and the manifest's first line matches this version.
//   invalidation  storing a key for a garment removes that garment's entries with other keys (old versions).
//   size cap Trim() deletes the oldest cache files (by last write) until the folder is under the cap (default 64 MB).
//   logging  every lookup, store, invalidation and eviction calls the log callback once ("a rule that never logs is a
//            failed test").
//
// File writing: SetWriter() gives the cache a function that turns a rig into the .mesh + .skeleton bytes (the real one is
// rigwrite::WriteForCache, src/RigWriter.h, which self-checks both files). Store() writes the skeleton, then the mesh, then
// the manifest LAST, all through the Fs (WinFs writes each file to .tmp and renames): the manifest is what makes a hit,
// so a crash or a failed write never leaves something that looks like a finished rig. Without a writer, Store() refuses
// and writes nothing (the rig stays in memory, autorig::Result).
//
// No Kenshi or Ogre code: the file system is an interface (MemFs for tests\test_autorig.cpp, WinFs for the plugin).
#pragma once
#include <string>
#include <vector>
#include <map>
#include <algorithm>
#include <stdio.h>
#include <string.h>
#include "AutoRig.h"
#ifdef _WIN32
#include <windows.h>
#endif

namespace leaf { namespace rigcache {

enum { CACHE_FORMAT = 1 };

inline bool ReadWholeFile(const std::string& path, std::vector<unsigned char>& out)
{
    out.clear();
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END); const long n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n <= 0 || n > 256L * 1024 * 1024) { fclose(f); return false; }
    out.resize((size_t)n);
    const size_t got = fread(&out[0], 1, (size_t)n, f);
    fclose(f);
    return got == (size_t)n;
}

// ---- the key
inline unsigned long long Fnv(const void* data, size_t n, unsigned long long h = 1469598103934665603ULL)
{
    const unsigned char* p = (const unsigned char*)data;
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ULL; }
    return h;
}
inline unsigned long long FnvF(float v, unsigned long long h) { return Fnv(&v, sizeof(v), h); }
inline unsigned long long FnvI(int v, unsigned long long h) { return Fnv(&v, sizeof(v), h); }

// every field by hand (struct padding must never reach the hash)
inline unsigned long long HashParams(const autorig::Params& p)
{
    unsigned long long h = FnvI(autorig::VERSION, 1469598103934665603ULL);
    h = FnvF(p.loose.gap, h); h = FnvF(p.loose.fromY, h); h = FnvF(p.loose.legRadius, h); h = FnvI(p.loose.dangle ? 1 : 0, h); h = FnvI(p.loose.bodyDist ? 1 : 0, h);
    h = FnvF(p.cell, h); h = FnvF(p.minLoose, h); h = FnvF(p.spanMaxDeg, h); if (p.fullClothRow > 0.0f) h = FnvF(p.fullClothRow, h);   // (2026-11-15) only when on: old keys unchanged when off h = FnvF(p.gapDeg, h);
    h = FnvI(p.maxRows, h); h = FnvI(p.maxCols, h); h = FnvI(p.maxGrids, h); h = FnvI(p.maxChains, h); h = FnvI(p.maxChainLinks, h);
    h = FnvI(p.boneLimit, h); h = FnvI(p.maxWeights, h); h = FnvF(p.minWeight, h); h = FnvI(p.minGridVerts, h); h = FnvI(p.maxTries, h);
    // 2026-11-14: rules that change which vertices are loose must change the key, or an old rig stays a cache hit
    h = FnvF(p.loose.legMargin, h); h = FnvI(p.loose.legwearStrips ? 1 : 0, h);
    if (p.loose.packStraps) h = FnvI(0x9AC5, h);   // 2026-11-15, pack tassels; only when on, so garment keys stay as they were
    if (p.loose.packStraps) h = FnvI(0xBA6D, h);   // 2026-11-15, pack bag colliders in the drive data: pack rigs regenerate once
    if (p.loose.headTails) h = FnvI(0x4EAD, h);    // 2026-11-16, headwear tails (+ skull collider); only when on
    if (p.loose.stripsOnly) h = FnvI(0x57A1, h);   // 2026-11-21, armour: strips only; only when on
    if (p.loose.bodysuitStill) h = FnvI(0xB0D5, h); // 2026-11-21, bodysuits keep still (on by default: every key changes once, so no old skin-suit rig stays a hit)
    if (p.loose.sheetBelow != 3.0f) h = FnvF(p.loose.sheetBelow, FnvI(0x5EE7, h));   // 2026-11-15, draped-sheet reach (default now 2.5: every key changes once, so no old cloak rig stays a hit)
    if (p.loose.forceSheet) h = FnvI(0xC10A, h);   // 2026-11-24, leaf.json "cloak": true whole-garment draped sheet; only when on
    if (p.loose.forceSheet) h = FnvI(0xA2A5, h);   // 2026-11-30, a cloak sheet leaves arm-skinned vertices on their arm: cloak rigs regenerate once
    if (p.loose.forceSheet) h = FnvI(0xBAC4, h);   // 2026-12-20, a cloak sheet frees arm-skinned vertices behind the arm (the back panel): cloak rigs regenerate once
    if (p.loose.sheetOffAxis > 0.0f) h = FnvF(p.loose.sheetOffAxis, FnvI(0x5EAA, h));   // 2026-11-29, a draped sheet hangs off the body's axis (default 1.0: every key changes once, so no old coat-as-sheet rig, the Sleeveless Dustcoat F, stays a hit)
    if (p.loose.pinMode != 0) h = FnvF(p.loose.pinRamp, FnvF(p.loose.pinGap, FnvI(p.loose.pinMode, FnvI(0x91A0, h))));   // auto-rig v2 geodesic pinning; only when on
    if (p.wrapGrids) h = FnvI(0x3A99, h);   // auto-rig v2 cylindrical wrap grids; only when on
    return h;
}

struct Key
{
    unsigned long long meshHash, settingsHash, value;
    std::string garment;   // sanitised garment name (no underscores: "<garment>_" is an unambiguous file prefix)
    std::string hex;       // value as 16 hex digits
    std::string stem;      // <garment>_<hex>
    Key() : meshHash(0), settingsHash(0), value(0) {}
};

// garmentFile: the .mesh file name (any path; only the base name is used). The body mesh and skeleton are vanilla files
// LEAF doesn't key on; a mod that replaces them changes every garment's looseness only slightly. TODO(1.0): add the body
// mesh + skeleton bytes once LEAF reads them per race (each race its own cache entries).
inline Key MakeKey(const void* meshBytes, size_t meshSize, const autorig::Params& p, const std::string& garmentFile)
{
    Key k;
    k.meshHash = Fnv(meshBytes, meshSize);
    k.settingsHash = HashParams(p);
    k.value = Fnv(&k.settingsHash, sizeof(k.settingsHash), Fnv(&k.meshHash, sizeof(k.meshHash)));
    std::string base = garmentFile;
    const size_t sl = base.find_last_of("\\/"); if (sl != std::string::npos) base = base.substr(sl + 1);
    const size_t dot = base.find_last_of('.'); if (dot != std::string::npos) base = base.substr(0, dot);
    k.garment = autorig::SanitiseName(base);
    static const char* hx = "0123456789abcdef";
    for (int i = 15; i >= 0; --i) k.hex += hx[(k.value >> (i * 4)) & 15];
    k.stem = k.garment + "_" + k.hex;
    return k;
}

// ---- the file system
struct Entry { std::string name; unsigned long long size, time; };   // name = file name inside the folder
struct Fs
{
    virtual ~Fs() {}
    virtual bool Exists(const std::string& path) = 0;
    virtual bool Read(const std::string& path, std::vector<unsigned char>& out) = 0;
    virtual bool Write(const std::string& path, const void* data, size_t n) = 0;
    virtual bool Remove(const std::string& path) = 0;
    virtual bool MakeDirs(const std::string& dir) = 0;
    virtual void List(const std::string& dir, std::vector<Entry>& out) = 0;
};

// in memory, for the offline tests; Tick() advances its clock (file times)
struct MemFs : Fs
{
    struct File { std::vector<unsigned char> data; unsigned long long time; };
    std::map<std::string, File> files; unsigned long long now;
    MemFs() : now(1) {}
    void Tick() { ++now; }
    bool Exists(const std::string& p) { return files.count(p) > 0; }
    bool Read(const std::string& p, std::vector<unsigned char>& o) { std::map<std::string, File>::iterator it = files.find(p); if (it == files.end()) return false; o = it->second.data; return true; }
    bool Write(const std::string& p, const void* d, size_t n) { File f; f.data.assign((const unsigned char*)d, (const unsigned char*)d + n); f.time = now; files[p] = f; return true; }
    bool Remove(const std::string& p) { return files.erase(p) > 0; }
    bool MakeDirs(const std::string&) { return true; }
    void List(const std::string& dir, std::vector<Entry>& out)
    {
        out.clear(); const std::string pre = dir + "\\";
        for (std::map<std::string, File>::iterator it = files.begin(); it != files.end(); ++it)
            if (it->first.compare(0, pre.size(), pre) == 0 && it->first.find('\\', pre.size()) == std::string::npos)
            { Entry e; e.name = it->first.substr(pre.size()); e.size = it->second.data.size(); e.time = it->second.time; out.push_back(e); }
    }
};

#ifdef _WIN32
// the real one (ANSI paths: Kenshi's install path is ASCII; a non-ASCII user folder is not involved - the cache lives
// under the game folder)
struct WinFs : Fs
{
    bool Exists(const std::string& p) { const DWORD a = GetFileAttributesA(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
    bool Read(const std::string& p, std::vector<unsigned char>& o) { return ReadWholeFile(p, o); }
    bool Write(const std::string& p, const void* d, size_t n)
    {   // write to .tmp, then rename: a crash mid-write never leaves a half file that looks like a hit
        const std::string tmp = p + ".tmp";
        FILE* f = fopen(tmp.c_str(), "wb"); if (!f) return false;
        const bool ok = fwrite(d, 1, n, f) == n; fclose(f);
        if (!ok) { DeleteFileA(tmp.c_str()); return false; }
        return MoveFileExA(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
    }
    bool Remove(const std::string& p) { return DeleteFileA(p.c_str()) != 0; }
    bool MakeDirs(const std::string& dir)
    {
        for (size_t i = 0; i <= dir.size(); ++i)
            if (i == dir.size() || dir[i] == '\\' || dir[i] == '/')
            {
                const std::string part = dir.substr(0, i);
                if (part.empty() || (part.size() == 2 && part[1] == ':')) continue;
                CreateDirectoryA(part.c_str(), NULL);
            }
        const DWORD a = GetFileAttributesA(dir.c_str());
        return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
    }
    void List(const std::string& dir, std::vector<Entry>& out)
    {
        out.clear();
        WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return;
        do
        {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            Entry e; e.name = fd.cFileName; e.size = ((unsigned long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
            e.time = ((unsigned long long)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
            out.push_back(e);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
};
#endif

// builds the rig's .mesh and .skeleton bytes (the mesh links to skelLink); returns false + err on failure. The real one is
// rigwrite::WriteForCache (src/RigWriter.h): the garment's own file with the rig's weights, the body skeleton + cloth bones.
typedef bool (*WriteRigFn)(const autorig::Result& rig, const autorig::Garment& garment, const std::string& skelLink,
                           std::vector<unsigned char>& mesh, std::vector<unsigned char>& skel, std::string& err, void* user);
typedef void (*LogFn)(const char* line, void* user);

class Cache
{
public:
    // dir: e.g. <Kenshi>\mods\LEAF\cache\autorig (no trailing slash); capBytes: the folder's size cap
    Cache(Fs* fs, const std::string& dir, unsigned long long capBytes = 64ULL * 1024 * 1024, LogFn log = 0, void* logUser = 0)
        : m_fs(fs), m_dir(dir), m_cap(capBytes), m_log(log), m_logUser(logUser), m_write(0), m_writeUser(0) {}
    void SetWriter(WriteRigFn fn, void* user) { m_write = fn; m_writeUser = user; }

    std::string ManifestPath(const Key& k) const { return m_dir + "\\" + k.stem + ".leafrig.txt"; }
    std::string MeshPath(const Key& k) const { return m_dir + "\\" + k.stem + ".mesh"; }
    std::string SkeletonPath(const Key& k) const { return m_dir + "\\" + k.stem + ".skeleton"; }
    static std::string SkeletonLink(const Key& k) { return k.stem + ".skeleton"; }   // resource name the rigged mesh links to
    const std::string& LastMessage() const { return m_msg; }

    bool Lookup(const Key& k)
    {
        if (!m_fs) return Say(false, "auto-rig cache: no file system");
        std::vector<unsigned char> man;
        if (!m_fs->Read(ManifestPath(k), man)) return Say(false, "auto-rig cache: miss " + k.stem);
        const std::string first = FirstLine(man);
        if (first != Header()) return Say(false, "auto-rig cache: " + k.stem + " was made by another version (" + first + "): miss");
        if (!m_fs->Exists(MeshPath(k)) || !m_fs->Exists(SkeletonPath(k))) return Say(false, "auto-rig cache: " + k.stem + " has a manifest but no rig files: miss");
        return Say(true, "auto-rig cache: hit " + k.stem);
    }

    // builds the rig files through the writer, writes skeleton -> mesh -> manifest; then invalidates the garment's older
    // entries and trims to the cap. On any failure nothing that could look like a hit is left behind.
    bool Store(const Key& k, const autorig::Result& rig, const autorig::Garment* garment = 0)
    {
        if (!m_fs) return Say(false, "auto-rig cache: no file system");
        if (!m_write || !garment) return Say(false, "auto-rig cache: " + k.stem + " not stored: no rig writer set (the rig stays in memory)");
        std::vector<unsigned char> mesh, skel; std::string err;
        if (!m_write(rig, *garment, SkeletonLink(k), mesh, skel, err, m_writeUser)) return Say(false, "auto-rig cache: " + k.stem + " not stored: " + err);
        if (mesh.empty() || skel.empty()) return Say(false, "auto-rig cache: " + k.stem + " not stored: the writer returned an empty file");
        if (!m_fs->MakeDirs(m_dir)) return Say(false, "auto-rig cache: cannot create " + m_dir);
        m_fs->Remove(ManifestPath(k));   // an old manifest must not vouch for files being replaced
        const std::string man = Manifest(k, rig);
        if (!m_fs->Write(SkeletonPath(k), &skel[0], skel.size()) || !m_fs->Write(MeshPath(k), &mesh[0], mesh.size()) ||
            !m_fs->Write(ManifestPath(k), man.data(), man.size()))
        {
            m_fs->Remove(ManifestPath(k)); m_fs->Remove(MeshPath(k)); m_fs->Remove(SkeletonPath(k));
            return Say(false, "auto-rig cache: " + k.stem + " not stored: cannot write into " + m_dir);
        }
        Invalidate(k);
        Trim(k.stem);
        char b[96]; sprintf(b, " (mesh %u bytes, skeleton %u bytes)", (unsigned)mesh.size(), (unsigned)skel.size());
        return Say(true, "auto-rig cache: stored " + k.stem + b);
    }

    // removes this garment's entries with any other key; returns the number of files removed
    int Invalidate(const Key& k)
    {
        if (!m_fs) return 0;
        std::vector<Entry> es; m_fs->List(m_dir, es);
        const std::string pre = k.garment + "_";
        int n = 0;
        for (size_t i = 0; i < es.size(); ++i)
        {
            const std::string& nm = es[i].name;
            if (nm.compare(0, pre.size(), pre) != 0 || nm.compare(0, k.stem.size(), k.stem) == 0 || !Ours(nm)) continue;
            if (m_fs->Remove(m_dir + "\\" + nm)) ++n;
        }
        if (n) { char b[64]; sprintf(b, "%d", n); Say(true, "auto-rig cache: " + k.garment + ": removed " + b + " files of older versions"); }
        return n;
    }

    // deletes the oldest cache files until the folder is under the cap (never keepStem's); returns the number removed
    int Trim(const std::string& keepStem = std::string())
    {
        if (!m_fs) return 0;
        std::vector<Entry> es; m_fs->List(m_dir, es);
        std::vector<Entry> ours; unsigned long long total = 0;
        for (size_t i = 0; i < es.size(); ++i) if (Ours(es[i].name)) { total += es[i].size; if (keepStem.empty() || es[i].name.compare(0, keepStem.size() + 1, keepStem + ".") != 0) ours.push_back(es[i]); }   // the rig just stored is never evicted
        std::sort(ours.begin(), ours.end(), Older);
        int n = 0;
        for (size_t i = 0; i < ours.size() && total > m_cap; ++i)
            if (m_fs->Remove(m_dir + "\\" + ours[i].name)) { total -= ours[i].size; ++n; }
        if (n) { char b[96]; sprintf(b, "%d files evicted (cap %llu bytes)", n, m_cap); Say(true, std::string("auto-rig cache: ") + b); }
        return n;
    }

    static std::string Header() { char b[64]; sprintf(b, "LEAF auto-rig cache %d, generator %d", (int)CACHE_FORMAT, (int)autorig::VERSION); return b; }

private:
    static bool Older(const Entry& a, const Entry& b) { return a.time < b.time || (a.time == b.time && a.name < b.name); }
    static bool EndsWith(const std::string& s, const char* e) { const size_t n = strlen(e); return s.size() >= n && s.compare(s.size() - n, n, e) == 0; }
    static bool Ours(const std::string& nm) { return EndsWith(nm, ".mesh") || EndsWith(nm, ".skeleton") || EndsWith(nm, ".leafrig.txt"); }
    static std::string FirstLine(const std::vector<unsigned char>& d) { std::string s; for (size_t i = 0; i < d.size() && d[i] != '\n' && d[i] != '\r'; ++i) s += (char)d[i]; return s; }
    bool Say(bool v, const std::string& msg) { m_msg = msg; if (m_log) m_log(msg.c_str(), m_logUser); return v; }
    static std::string Manifest(const Key& k, const autorig::Result& r)
    {
        std::string s = Header() + "\n";
        char b[512];
        sprintf(b, "garment %s\nkey %s\nmesh_fnv64 %016llx\nsettings_fnv64 %016llx\n", k.garment.c_str(), k.hex.c_str(), k.meshHash, k.settingsHash); s += b;
        sprintf(b, "body_bones %d\ncloth_bones %d\ngrids %d\nchains %d\ncell %.3f\nmax_bones_per_submesh %d\nmax_weights_per_vertex %d\nbind_error %.7f\nrigged_vertices %d of %d\n",
                r.bodyBones, (int)r.bones.size(), (int)r.grids.size(), (int)r.chains.size(), r.rep.cellUsed, r.rep.maxSubBones, r.rep.maxWeightsPerVertex, r.rep.bindError, r.rep.riggedVerts, r.rep.vertices); s += b;
        for (size_t i = 0; i < r.grids.size(); ++i) { sprintf(b, "grid %s %d x %d\n", r.grids[i].name.c_str(), r.grids[i].rows, r.grids[i].cols); s += b; }
        for (size_t i = 0; i < r.chains.size(); ++i) { sprintf(b, "chain %s %d\n", r.chains[i].name.c_str(), (int)r.chains[i].bone.size()); s += b; }
        for (size_t i = 0; i < r.log.size(); ++i) s += "log " + r.log[i] + "\n";
        return s;
    }

    Fs* m_fs; std::string m_dir; unsigned long long m_cap; LogFn m_log; void* m_logUser; WriteRigFn m_write; void* m_writeUser; std::string m_msg;
};

}} // namespace leaf::rigcache
