#include "fracture.h"

#include <algorithm>
#include <cmath>

namespace eng {

namespace {
struct Rng {
    uint32_t s;
    explicit Rng(uint32_t seed) : s(seed * 2654435761u + 977u) { next(); next(); }
    float next() { s = s * 1664525u + 1013904223u; return (float)((s >> 8) & 0xFFFF) / 65535.f; }
    float range(float a, float b) { return a + (b - a) * next(); }
};

float triArea(const FracTri& t) { return 0.5f * length(cross(t.v[1].p - t.v[0].p, t.v[2].p - t.v[0].p)); }

FracVert mid(const FracVert& a, const FracVert& b) {
    FracVert m;
    m.p = (a.p + b.p) * 0.5f;
    Vec3 n = a.n + b.n;
    float l = length(n);
    m.n = l > 1e-6f ? n * (1.f / l) : a.n;
    for (int k = 0; k < 3; k++) m.c[k] = (a.c[k] + b.c[k]) * 0.5f;
    return m;
}
}  // namespace

std::vector<FracChunk> fractureTriangles(std::vector<FracTri> tris, const FractureOptions& o) {
    std::vector<FracChunk> out;
    // убираем вырожденные
    tris.erase(std::remove_if(tris.begin(), tris.end(), [](const FracTri& t) { return triArea(t) < 1e-9f; }), tris.end());
    if (tris.empty()) return out;
    const int N = std::max(1, std::min(400, o.pieces));
    Rng rng(o.seed);

    double total = 0;
    for (auto& t : tris) total += triArea(t);
    // размер ячейки ~ sqrt(площадь / число кусков); треугольники мельче половины ячейки
    const float cell = std::sqrt((float)total / (float)N);
    const float h = std::max(1e-4f, cell * 0.45f);
    for (int pass = 0; pass < 14 && (int)tris.size() < o.maxTris; pass++) {
        bool any = false;
        std::vector<FracTri> next;
        next.reserve(tris.size() * 2);
        for (const FracTri& t : tris) {
            if ((int)(tris.size() + next.size()) > o.maxTris * 2) { next.push_back(t); continue; }
            int li = 0;
            float bl = -1;
            for (int k = 0; k < 3; k++) {
                float l = length(t.v[(k + 1) % 3].p - t.v[k].p);
                if (l > bl) { bl = l; li = k; }
            }
            if (bl <= h) { next.push_back(t); continue; }
            any = true;
            const FracVert &p0 = t.v[li], &p1 = t.v[(li + 1) % 3], &p2 = t.v[(li + 2) % 3];
            FracVert m = mid(p0, p1);
            FracTri a, b;
            a.v[0] = p0; a.v[1] = m; a.v[2] = p2;
            b.v[0] = m; b.v[1] = p1; b.v[2] = p2;
            next.push_back(a); next.push_back(b);
        }
        tris.swap(next);
        if (!any) break;
    }

    // центры и площади треугольников
    const size_t T = tris.size();
    std::vector<Vec3> cen(T);
    std::vector<float> area(T), cum(T);
    float acc = 0;
    for (size_t i = 0; i < T; i++) {
        cen[i] = (tris[i].v[0].p + tris[i].v[1].p + tris[i].v[2].p) * (1.f / 3.f);
        area[i] = triArea(tris[i]);
        acc += area[i];
        cum[i] = acc;
    }
    auto samplePoint = [&]() {
        float r = rng.next() * acc;
        size_t i = (size_t)(std::lower_bound(cum.begin(), cum.end(), r) - cum.begin());
        if (i >= T) i = T - 1;
        float u = rng.next(), v = rng.next();
        if (u + v > 1.f) { u = 1.f - u; v = 1.f - v; }
        return tris[i].v[0].p * (1.f - u - v) + tris[i].v[1].p * u + tris[i].v[2].p * v;
    };
    float dmax = 1e-4f;
    if (o.hasImpact) for (size_t i = 0; i < T; i++) dmax = std::max(dmax, length(cen[i] - o.impact));

    // семена: лучший кандидат Митчелла; у точки удара семена плотнее
    std::vector<Vec3> seeds;
    std::vector<float> weight;
    auto bias = [&](const Vec3& p) {
        if (!o.hasImpact) return 1.f;
        float d = std::min(1.f, length(p - o.impact) / dmax);
        return 1.f + o.focus * 2.2f * (1.f - d);
    };
    for (int s = 0; s < N; s++) {
        Vec3 best;
        float bs = -1;
        const int cand = s == 0 ? 1 : 22;
        for (int c = 0; c < cand; c++) {
            Vec3 p = samplePoint();
            float md = 1e9f;
            for (auto& q : seeds) md = std::min(md, length(p - q));
            float score = (s == 0 ? 1.f : md) * bias(p);
            if (score > bs) { bs = score; best = p; }
        }
        seeds.push_back(best);
        weight.push_back(1.f + o.variety * (rng.next() - 0.5f) * 1.2f);
    }
    // первое семя ближе всего к удару: рядом с ним начинается разлом
    if (o.hasImpact) {
        size_t bi = 0;
        float bd = 1e9f;
        for (size_t i = 0; i < seeds.size(); i++) { float d = length(seeds[i] - o.impact); if (d < bd) { bd = d; bi = i; } }
        (void)bi;
    }

    // треугольник -> ближайшее семя (с весом)
    std::vector<int> owner(T, 0);
    for (size_t i = 0; i < T; i++) {
        float bd = 1e30f;
        for (int s = 0; s < N; s++) {
            float d = length(cen[i] - seeds[(size_t)s]) / weight[(size_t)s];
            if (d < bd) { bd = d; owner[i] = s; }
        }
    }
    std::vector<std::vector<size_t>> groups((size_t)N);
    for (size_t i = 0; i < T; i++) groups[(size_t)owner[i]].push_back(i);
    for (auto& g : groups) {
        if (g.empty()) continue;
        FracChunk ch;
        Vec3 c;
        float a = 0;
        for (size_t i : g) { c += cen[i] * area[i]; a += area[i]; }
        ch.center = c * (1.f / std::max(1e-12f, a));
        ch.area = a;
        for (size_t i : g)
            for (int k = 0; k < 3; k++) {
                FracVert v = tris[i].v[k];
                v.p = v.p - ch.center;
                ch.verts.push_back(v);
            }
        out.push_back(std::move(ch));
    }
    return out;
}

}  // namespace eng
