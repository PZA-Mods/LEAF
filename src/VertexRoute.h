// VertexRoute.h - LEAF's vertex route (F93/F94, prototype 2026-11-04): make Kenshi's GPU skinning draw a shape LEAF chose,
// by writing rest-pose vertices. Author: PZA. Part of LEAF (GPLv3 or later). No Kenshi or Ogre code: tested by tests\test_vertexroute.cpp.
//
// Kenshi's skin shader (data\materials\deferred\skin.hlsl): 3 weights per vertex, position = sum(w * M_b * rest) / sum(w)
// (the homogeneous divide), normal = sum(w * M_b(3x3) * restNormal). So for a wanted model-space point T, the rest point is
// A^-1 (T - t) with A = the vertex's weight-normalised blend of its 3 heaviest bone matrices (t its translation). Normals:
// recomputed from the wanted triangles, shared across seam copies (Kenshi meshes split vertices at UV seams: per-copy
// normals look striped), then the same inverse. Vertices that don't move keep their own rest data exactly.
#pragma once
#include <math.h>
#include <vector>
#include <map>

namespace leaf
{
    struct VrM34 { float m[3][4]; };   // rows of an affine bone matrix (Ogre Matrix4 rows 0-2): x' = m[0][0]x + m[0][1]y + m[0][2]z + m[0][3]

    struct VrMesh
    {
        size_t n;                                  // vertices
        std::vector<float> rest, restN;            // xyz per vertex (rest pose, model space)
        std::vector<unsigned int> idx;             // triangles
        std::vector<int> b;                        // 3 bone indices per vertex (-1 = unused)
        std::vector<float> w;                      // 3 weights per vertex (normalised, heaviest first)
        std::vector<int> weld;                     // seam copies -> one representative
        int maxBone;                               // highest bone index used
        VrMesh() : n(0), maxBone(-1) {}
    };

    // per-vertex weights from (vertex, bone, weight) triples: keep the 3 heaviest (what Kenshi's shader reads), normalise
    inline void VrSetWeights(VrMesh& m, const std::vector<unsigned int>& vert, const std::vector<int>& bone, const std::vector<float>& weight)
    {
        m.b.assign(m.n * 3, -1); m.w.assign(m.n * 3, 0.0f); m.maxBone = -1;
        for (size_t k = 0; k < vert.size(); ++k)
        {
            const unsigned int v = vert[k]; if (v >= m.n || weight[k] <= 0.0f || bone[k] < 0) continue;
            int* B = &m.b[v * 3]; float* W = &m.w[v * 3];
            int slot = -1;
            for (int i = 0; i < 3; ++i) if (B[i] < 0 || weight[k] > W[i]) { slot = i; break; }
            if (slot < 0) continue;
            for (int i = 2; i > slot; --i) { B[i] = B[i - 1]; W[i] = W[i - 1]; }
            B[slot] = bone[k]; W[slot] = weight[k];
            if (bone[k] > m.maxBone) m.maxBone = bone[k];
        }
        for (size_t v = 0; v < m.n; ++v)
        {
            float s = 0; for (int i = 0; i < 3; ++i) if (m.b[v * 3 + i] >= 0) s += m.w[v * 3 + i];
            if (s > 0) for (int i = 0; i < 3; ++i) m.w[v * 3 + i] /= s;
        }
    }

    // seam copies: same rest position (0.002 units) and original normals within 60 degrees share one normal
    inline void VrBuildWeld(VrMesh& m)
    {
        m.weld.resize(m.n);
        std::map<long long, std::vector<int> > cell;
        for (size_t v = 0; v < m.n; ++v)
        {
            const float* p = &m.rest[v * 3];
            const long long k = ((long long)floorf(p[0] * 1000.0f + 0.5f) * 73856093LL) ^ ((long long)floorf(p[1] * 1000.0f + 0.5f) * 19349663LL) ^ ((long long)floorf(p[2] * 1000.0f + 0.5f) * 83492791LL);
            std::vector<int>& c = cell[k];
            int to = (int)v;
            for (size_t i = 0; i < c.size(); ++i)
            {
                const float* q = &m.rest[c[i] * 3]; const float* a = &m.restN[c[i] * 3]; const float* bN = &m.restN[v * 3];
                const float dx = q[0] - p[0], dy = q[1] - p[1], dz = q[2] - p[2];
                if (dx * dx + dy * dy + dz * dz < 0.002f * 0.002f && a[0] * bN[0] + a[1] * bN[1] + a[2] * bN[2] > 0.5f) { to = m.weld[c[i]]; break; }
            }
            m.weld[v] = to; c.push_back((int)v);
        }
    }

    inline bool VrBlend(const VrMesh& m, size_t v, const VrM34* bones, int nb, VrM34& a)
    {
        for (int i = 0; i < 3; ++i) for (int j = 0; j < 4; ++j) a.m[i][j] = 0.0f;
        bool any = false;
        for (int k = 0; k < 3; ++k)
        {
            const int bi = m.b[v * 3 + k]; const float w = m.w[v * 3 + k];
            if (bi < 0 || bi >= nb || w <= 0.0f) continue;
            any = true;
            for (int i = 0; i < 3; ++i) for (int j = 0; j < 4; ++j) a.m[i][j] += w * bones[bi].m[i][j];
        }
        return any;   // weights are pre-normalised: the GPU's divide by their sum is already applied
    }
    inline void VrApply(const VrM34& a, const float* p, float* o)
    {
        for (int i = 0; i < 3; ++i) o[i] = a.m[i][0] * p[0] + a.m[i][1] * p[1] + a.m[i][2] * p[2] + a.m[i][3];
    }
    inline void VrApplyDir(const VrM34& a, const float* p, float* o)
    {
        for (int i = 0; i < 3; ++i) o[i] = a.m[i][0] * p[0] + a.m[i][1] * p[1] + a.m[i][2] * p[2];
    }
    inline bool VrSolve(const VrM34& a, const float* y, float* x)   // the 3x3 part: a * x = y
    {
        const float (*m)[4] = a.m;
        const float c00 = m[1][1] * m[2][2] - m[1][2] * m[2][1], c01 = m[1][0] * m[2][2] - m[1][2] * m[2][0], c02 = m[1][0] * m[2][1] - m[1][1] * m[2][0];
        const float det = m[0][0] * c00 - m[0][1] * c01 + m[0][2] * c02;
        if (!(fabsf(det) > 1e-8f)) return false;
        const float id = 1.0f / det;
        x[0] = (y[0] * c00 - m[0][1] * (y[1] * m[2][2] - m[1][2] * y[2]) + m[0][2] * (y[1] * m[2][1] - m[1][1] * y[2])) * id;
        x[1] = (m[0][0] * (y[1] * m[2][2] - m[1][2] * y[2]) - y[0] * c01 + m[0][2] * (m[1][0] * y[2] - y[1] * m[2][0])) * id;
        x[2] = (m[0][0] * (m[1][1] * y[2] - y[1] * m[2][1]) - m[0][1] * (m[1][0] * y[2] - y[1] * m[2][0]) + y[0] * c02) * id;
        return true;
    }

    // CPU skin of the rest pose, exactly as Kenshi's GPU does it (3 weights)
    inline void VrSkin(const VrMesh& m, const VrM34* bones, int nb, std::vector<float>& out)
    {
        out.resize(m.n * 3);
        for (size_t v = 0; v < m.n; ++v)
        {
            VrM34 a;
            if (VrBlend(m, v, bones, nb, a)) VrApply(a, &m.rest[v * 3], &out[v * 3]);
            else { out[v * 3] = m.rest[v * 3]; out[v * 3 + 1] = m.rest[v * 3 + 1]; out[v * 3 + 2] = m.rest[v * 3 + 2]; }
        }
    }

    struct VrStats { size_t moved, degenerate; float maxErr; VrStats() : moved(0), degenerate(0), maxErr(0) {} };

    // target = wanted model-space positions (xyz per vertex), skinned = VrSkin of the rest pose (to tell which vertices moved).
    // Writes the rest-pose positions and normals Kenshi should get. Vertices within `still` of their skinned place keep
    // their own rest data (exact Kenshi look). Returns stats; maxErr = the worst re-skin error of the written positions.
    inline VrStats VrWriteBack(const VrMesh& m, const VrM34* bones, int nb, const std::vector<float>& target, const std::vector<float>& skinned,
                               std::vector<float>& outRest, std::vector<float>& outRestN, float still = 1e-3f)
    {
        VrStats st;
        outRest = m.rest; outRestN = m.restN;
        std::vector<unsigned char> mv(m.n, 0);
        for (size_t v = 0; v < m.n; ++v)
        {
            const float dx = target[v * 3] - skinned[v * 3], dy = target[v * 3 + 1] - skinned[v * 3 + 1], dz = target[v * 3 + 2] - skinned[v * 3 + 2];
            if (dx * dx + dy * dy + dz * dz > still * still) { mv[v] = 1; ++st.moved; }
        }
        if (!st.moved) return st;
        // welded normals of the wanted shape, only where something moved
        std::vector<float> tn(m.n * 3, 0.0f);
        for (size_t t = 0; t + 2 < m.idx.size(); t += 3)
        {
            const unsigned int a = m.idx[t], b = m.idx[t + 1], c = m.idx[t + 2];
            if (a >= m.n || b >= m.n || c >= m.n || !(mv[a] | mv[b] | mv[c])) continue;
            const float* A = &target[a * 3]; const float* B = &target[b * 3]; const float* C = &target[c * 3];
            const float ux = B[0] - A[0], uy = B[1] - A[1], uz = B[2] - A[2], vx = C[0] - A[0], vy = C[1] - A[1], vz = C[2] - A[2];
            const float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
            const int wa = m.weld[a], wb = m.weld[b], wc = m.weld[c];
            tn[wa * 3] += nx; tn[wa * 3 + 1] += ny; tn[wa * 3 + 2] += nz;
            tn[wb * 3] += nx; tn[wb * 3 + 1] += ny; tn[wb * 3 + 2] += nz;
            tn[wc * 3] += nx; tn[wc * 3 + 1] += ny; tn[wc * 3 + 2] += nz;
        }
        for (size_t v = 0; v < m.n; ++v)
        {
            if (!mv[v]) continue;
            VrM34 a;
            if (!VrBlend(m, v, bones, nb, a)) continue;
            const float y[3] = { target[v * 3] - a.m[0][3], target[v * 3 + 1] - a.m[1][3], target[v * 3 + 2] - a.m[2][3] };
            float x[3];
            if (!VrSolve(a, y, x)) { ++st.degenerate; continue; }
            outRest[v * 3] = x[0]; outRest[v * 3 + 1] = x[1]; outRest[v * 3 + 2] = x[2];
            float back[3]; VrApply(a, x, back);
            const float e = sqrtf((back[0] - target[v * 3]) * (back[0] - target[v * 3]) + (back[1] - target[v * 3 + 1]) * (back[1] - target[v * 3 + 1]) + (back[2] - target[v * 3 + 2]) * (back[2] - target[v * 3 + 2]));
            if (e > st.maxErr) st.maxErr = e;
            const float* n = &tn[m.weld[v] * 3];
            const float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (l > 1e-12f)
            {
                const float want[3] = { n[0] / l, n[1] / l, n[2] / l };
                float rn[3];
                if (VrSolve(a, want, rn)) { const float rl = sqrtf(rn[0] * rn[0] + rn[1] * rn[1] + rn[2] * rn[2]); if (rl > 1e-12f) { outRestN[v * 3] = rn[0] / rl; outRestN[v * 3 + 1] = rn[1] / rl; outRestN[v * 3 + 2] = rn[2] / rl; } }
            }
        }
        return st;
    }
}
