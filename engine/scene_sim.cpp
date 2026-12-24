// Симуляции сцены: рэгдолл по костям, инерция предметов на костях (оружие, сумка), ткань и пружины вершин.
// Всё считается заранее (bake) для кадров проекта и затем только проигрывается, поэтому перемотка таймлайна мгновенна
// и результат детерминирован. OpenGL здесь не используется.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>

#include "log.h"
#include "physics.h"
#include "scene.h"

namespace eng {

namespace {

Quat rotFromTo(Vec3 a, Vec3 b) {
    a = normalize(a);
    b = normalize(b);
    float d = dot(a, b);
    if (d > 0.999999f) return Quat();
    if (d < -0.999999f) {
        Vec3 ax = std::fabs(a.x) < 0.9f ? Vec3(1, 0, 0) : Vec3(0, 0, 1);
        return quatAxisAngle(cross(a, ax), kPi);
    }
    Vec3 c = cross(a, b);
    return normalize(Quat(c.x, c.y, c.z, 1.f + d));
}

inline Vec3 rotateV(const Quat& q, const Vec3& v) {
    Vec3 u(q.x, q.y, q.z);
    Vec3 t = cross(u, v) * 2.f;
    return v + t * q.w + cross(u, t);
}

inline bool fin3(const Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// ---- сварка вершин меша по положению (швы UV не должны рвать ткань) ----
struct Weld {
    std::vector<int> vmap;  // вершина -> частица
    std::vector<Vec3> rest;  // положение частицы в пространстве узла меша
    std::vector<std::pair<int, int>> edges, bends;
    int count() const { return (int)rest.size(); }
};

void buildWeld(const MeshData& md, Weld& w) {
    struct K {
        int x, y, z;
        bool operator==(const K& o) const { return x == o.x && y == o.y && z == o.z; }
    };
    struct KH {
        size_t operator()(const K& k) const { return (size_t)((uint32_t)k.x * 73856093u) ^ (size_t)((uint32_t)k.y * 19349663u) ^ (size_t)((uint32_t)k.z * 83492791u); }
    };
    std::unordered_map<K, int, KH> map;
    w.vmap.assign(md.verts.size(), 0);
    w.rest.clear();
    for (size_t i = 0; i < md.verts.size(); i++) {
        const Vertex& v = md.verts[i];
        K k{(int)std::lround(v.p[0] * 2000.f), (int)std::lround(v.p[1] * 2000.f), (int)std::lround(v.p[2] * 2000.f)};
        auto it = map.find(k);
        if (it == map.end()) {
            it = map.emplace(k, (int)w.rest.size()).first;
            w.rest.push_back({v.p[0], v.p[1], v.p[2]});
        }
        w.vmap[i] = it->second;
    }
    std::vector<uint64_t> es;
    std::unordered_map<uint64_t, std::vector<int>> opp;
    auto key = [](int a, int b) { if (a > b) std::swap(a, b); return ((uint64_t)(uint32_t)a << 32) | (uint32_t)b; };
    for (size_t t = 0; t + 2 < md.indices.size(); t += 3) {
        int p[3];
        bool ok = true;
        for (int k = 0; k < 3; k++) {
            uint32_t vi = md.indices[t + k];
            if (vi >= md.verts.size()) { ok = false; break; }
            p[k] = w.vmap[vi];
        }
        if (!ok || p[0] == p[1] || p[1] == p[2] || p[0] == p[2]) continue;
        for (int k = 0; k < 3; k++) {
            int a = p[k], b = p[(k + 1) % 3], c = p[(k + 2) % 3];
            uint64_t kk = key(a, b);
            es.push_back(kk);
            auto& v = opp[kk];
            if (std::find(v.begin(), v.end(), c) == v.end()) v.push_back(c);
        }
    }
    std::sort(es.begin(), es.end());
    es.erase(std::unique(es.begin(), es.end()), es.end());
    w.edges.clear();
    w.bends.clear();
    for (uint64_t k : es) w.edges.push_back({(int)(k >> 32), (int)(k & 0xffffffffu)});
    for (auto& kv : opp)
        if (kv.second.size() == 2) {
            int a = kv.second[0], b = kv.second[1];
            if (a != b) w.bends.push_back({std::min(a, b), std::max(a, b)});
        }
    std::sort(w.bends.begin(), w.bends.end());
    w.bends.erase(std::unique(w.bends.begin(), w.bends.end()), w.bends.end());
}

Vec3 skinPoint(const Vertex& v, const std::vector<Mat4>& jm) {
    Vec3 p(v.p[0], v.p[1], v.p[2]), acc;
    float ws = 0.f;
    for (int k = 0; k < 4; k++) {
        if (v.w[k] <= 0.f || v.j[k] >= jm.size()) continue;
        acc = acc + transformPoint(jm[v.j[k]], p) * v.w[k];
        ws += v.w[k];
    }
    return ws > 1e-6f ? acc * (1.f / ws) : p;
}

constexpr int kMaxClothParticles = 6000;
constexpr size_t kMaxClothBytes = 96u * 1024u * 1024u;

}  // namespace

// ============================================================ ткань: поддержка
std::vector<int> Scene::clothCandidates(const Object& o) const {
    std::vector<int> out;
    if (o.type != ObjType::Model || o.model < 0 || o.model >= (int)models.size() || !models[o.model].model) return out;
    const Model& m = *models[o.model].model;
    for (size_t mi = 0; mi < m.meshes.size(); mi++) {
        const MeshData& md = m.meshes[mi];
        if (md.verts.empty() || md.indices.size() < 3) continue;
        if (md.skin >= (int)m.skins.size()) continue;
        out.push_back((int)mi);
    }
    return out;
}

bool Scene::clothMeshOn(const Object& o, int mesh) const {
    if (o.type != ObjType::Model || o.model < 0 || o.model >= (int)models.size() || !models[o.model].model) return false;
    const Model& m = *models[o.model].model;
    if (mesh < 0 || mesh >= (int)m.meshes.size() || m.meshes[mesh].verts.empty()) return false;
    if (o.cloth.meshes.empty()) return m.meshes[mesh].skin < 0;  // по умолчанию: все части без скелета
    return std::find(o.cloth.meshes.begin(), o.cloth.meshes.end(), mesh) != o.cloth.meshes.end();
}

bool Scene::clothSupported(const Object& o, std::string* why) const {
    if (o.type != ObjType::Model || o.model < 0 || o.model >= (int)models.size() || !models[o.model].model) {
        if (why) *why = "Ткань работает только для моделей";
        return false;
    }
    const Model& m = *models[o.model].model;
    int total = 0, meshes = 0;
    for (size_t mi = 0; mi < m.meshes.size(); mi++) {
        if (!clothMeshOn(o, (int)mi)) continue;
        Weld w;
        buildWeld(m.meshes[mi], w);
        total += w.count();
        meshes++;
    }
    if (meshes == 0) {
        if (why) *why = o.cloth.meshes.empty() ? "Выберите части модели, которые должны быть тканью (кнопка «Выбрать части»)" : "Выбранные части не найдены в модели";
        return false;
    }
    if (total > kMaxClothParticles) {
        if (why) *why = "Слишком много вершин для ткани (" + std::to_string(total) + ", максимум " + std::to_string(kMaxClothParticles) + "). Выберите меньше частей";
        return false;
    }
    return true;
}

void Scene::releaseGL() {
    for (auto& o : objects) {
        if (!o->clothRt) continue;
        for (auto& m : o->clothRt->meshes) m.release();
        o->clothRt.reset();
    }
}

// Расстояние между двумя отрезками (для проверки, пересекаются ли тела рэгдолла в исходной позе)
static float segSegDist(Vec3 p1, Vec3 q1, Vec3 p2, Vec3 q2) {
    Vec3 d1 = q1 - p1, d2 = q2 - p2, r = p1 - p2;
    float a = dot(d1, d1), e = dot(d2, d2), f = dot(d2, r);
    float sN, tN;
    if (a < 1e-9f && e < 1e-9f) return length(r);
    if (a < 1e-9f) { sN = 0; tN = clampf(f / e, 0.f, 1.f); }
    else {
        float c = dot(d1, r);
        if (e < 1e-9f) { tN = 0; sN = clampf(-c / a, 0.f, 1.f); }
        else {
            float b = dot(d1, d2), den = a * e - b * b;
            sN = den > 1e-9f ? clampf((b * f - c * e) / den, 0.f, 1.f) : 0.f;
            tN = (b * sN + f) / e;
            if (tN < 0.f) { tN = 0.f; sN = clampf(-c / a, 0.f, 1.f); }
            else if (tN > 1.f) { tN = 1.f; sN = clampf((b - c) / a, 0.f, 1.f); }
        }
    }
    return length((p1 + d1 * sN) - (p2 + d2 * tN));
}

// ============================================================ рэгдолл
void Scene::bakeRagdolls() {
    const int fps = std::max(1, proj.fps);
    for (auto& op : objects) {
        Object& o = *op;
        if (o.type != ObjType::Model || !o.rag.enabled || o.model < 0 || o.model >= (int)models.size() || !models[o.model].model) continue;
        const Model& m = *models[o.model].model;
        std::vector<int> bones = boneNodes(o);
        if (bones.size() < 2) continue;
        const int nb = (int)bones.size();
        std::vector<int> idxOf(m.nodes.size(), -1);
        for (int i = 0; i < nb; i++) idxOf[bones[i]] = i;
        std::vector<int> par(nb, -1);
        std::vector<std::vector<int>> kids(nb);
        for (int i = 0; i < nb; i++) {
            int p = boneParent(o, bones[i]);
            if (p >= 0 && idxOf[p] >= 0) { par[i] = idxOf[p]; kids[idxOf[p]].push_back(i); }
        }
        // размер поддерева: основную цепочку (позвоночник) выбираем по самой «тяжёлой» ветке
        std::vector<int> sub(nb, 1);
        for (int pass = 0; pass < nb; pass++) {
            bool ch = false;
            for (int i = 0; i < nb; i++) {
                int s = 1;
                for (int c : kids[i]) s += sub[c];
                if (s != sub[i]) { sub[i] = s; ch = true; }
            }
            if (!ch) break;
        }

        const int S = std::max(0, o.rag.start);
        int last = std::max(proj.frameEnd, S);
        last = std::min(last, S + 6000);

        // исходные позы: кадр S-1 (скорости) и кадр S
        evaluate((float)(S - 1));
        std::vector<Vec3> Jprev(nb);
        for (int i = 0; i < nb; i++) boneWorldPos(o, bones[i], Jprev[i]);
        evaluate((float)S);
        std::vector<Mat4> W0(nb);
        std::vector<Vec3> J(nb);
        for (int i = 0; i < nb; i++) {
            if (!o.anim || bones[i] >= (int)o.anim->world.size()) { W0[i] = Mat4(); J[i] = Vec3(); continue; }
            W0[i] = o.world * o.fit * o.anim->world[bones[i]];
            J[i] = transformPoint(W0[i], {0, 0, 0});
        }

        // тела: по одному на кость, вдоль отрезка сустав - следующий сустав
        struct Seg { Vec3 c; Quat q; float L = 0.05f, r = 0.03f; int body = -1; Vec3 dir{0, 1, 0}; };
        std::vector<Seg> seg(nb);
        float sumL = 0;
        for (int i = 0; i < nb; i++) {
            int main = -1;
            for (int c : kids[i]) if (main < 0 || sub[c] > sub[main]) main = c;
            Vec3 dir;
            float L;
            if (main >= 0) {
                dir = J[main] - J[i];
                L = length(dir);
            } else if (par[i] >= 0) {
                dir = J[i] - J[par[i]];
                L = 0.5f * length(dir);
            } else { dir = Vec3(0, 1, 0); L = 0.1f; }
            if (length(dir) < 1e-5f) dir = (par[i] >= 0 && length(J[i] - J[par[i]]) > 1e-5f) ? J[i] - J[par[i]] : Vec3(0, 1, 0);
            dir = normalize(dir);
            L = std::max(L, 0.06f);
            seg[i].dir = dir;
            seg[i].L = L;
            seg[i].c = J[i] + dir * (L * 0.5f);
            seg[i].q = rotFromTo(Vec3(0, 1, 0), dir);
            seg[i].r = clampf(L * 0.2f * o.rag.thick, 0.025f, 0.14f * std::max(0.3f, o.rag.thick));
            sumL += L;
        }

        // Тела не должны начинать внутри пола: иначе пол вышвыривает весь рэгдолл вверх.
        // Нижний конец тела (стопа, кончик ноги) подрезаем так, чтобы он касался пола, а не уходил под него.
        if (render.floor)
            for (int i = 0; i < nb; i++) {
                Vec3 A = seg[i].c - seg[i].dir * (seg[i].L * 0.5f), B = seg[i].c + seg[i].dir * (seg[i].L * 0.5f);
                bool lowA = A.y < B.y;
                Vec3 lo = lowA ? A : B, hi = lowA ? B : A;
                const float floorY = 0.004f;
                if (lo.y - seg[i].r * 0.5f < floorY) {
                    float span = hi.y - lo.y;
                    float need = floorY + seg[i].r * 0.5f - lo.y;           // сколько поднять нижний конец
                    float keep = span > 1e-4f ? clampf(1.f - need / span, 0.f, 1.f) : 0.f;
                    Vec3 nlo = hi + (lo - hi) * keep;                       // новый нижний конец
                    float nL = length(hi - nlo);
                    if (nL < 0.05f) { nlo = hi + normalize(lo - hi) * 0.05f; nL = 0.05f; if (nlo.y - seg[i].r * 0.5f < floorY) { float up = floorY + seg[i].r * 0.5f - nlo.y; nlo.y += up; hi.y += up; } }
                    Vec3 dd = normalize(hi - nlo);
                    seg[i].L = nL; seg[i].c = (hi + nlo) * 0.5f; seg[i].dir = dd; seg[i].q = rotFromTo(Vec3(0, 1, 0), dd);
                }
            }
        PhysicsWorld w;
        w.setGravity({0, -9.81f, 0});
        w.setGroundY(0.f);
        w.setGroundEnabled(render.floor);
        const float limit = clampf(o.rag.limit, 10.f, 170.f) * kPi / 180.f;
        for (int i = 0; i < nb; i++) {
            BodyDesc d;
            d.shape = ShapeType::Box;
            d.half = {seg[i].r, seg[i].L * 0.5f, seg[i].r};
            d.pos = seg[i].c;
            d.rot = seg[i].q;
            d.mass = std::max(0.2f, o.rag.mass * seg[i].L / std::max(1e-3f, sumL));
            d.friction = clampf(o.rag.friction, 0.f, 2.f);
            d.restitution = clampf(o.rag.bounce, 0.f, 0.9f);
            Vec3 v = o.rag.push;
            if (o.rag.inherit) {
                Vec3 dv = (J[i] - Jprev[i]) * (float)fps;
                float sp = length(dv);
                if (sp > 30.f) dv = dv * (30.f / sp);
                if (fin3(dv)) v = v + dv;
            }
            d.vel = v;
            seg[i].body = w.addBody(d);
        }
        for (int i = 0; i < nb; i++) {
            if (seg[i].body < 0) continue;
            if (par[i] >= 0 && seg[par[i]].body >= 0) {
                w.addBallJoint(seg[i].body, seg[par[i]].body, J[i], limit);
                w.ignorePair(seg[i].body, seg[par[i]].body);
                if (par[par[i]] >= 0 && seg[par[par[i]]].body >= 0) w.ignorePair(seg[i].body, seg[par[par[i]]].body);
            }
            if (par[i] >= 0)
                for (int sib : kids[par[i]])
                    if (sib != i && seg[sib].body >= 0) w.ignorePair(seg[i].body, seg[sib].body);
        }
        // тела, которые в исходной позе уже касаются друг друга (рука у туловища, нога у таза), не сталкиваем между собой
        for (int i = 0; i < nb; i++)
            for (int j = i + 1; j < nb; j++) {
                if (seg[i].body < 0 || seg[j].body < 0) continue;
                Vec3 a0 = seg[i].c - seg[i].dir * (seg[i].L * 0.5f), a1 = seg[i].c + seg[i].dir * (seg[i].L * 0.5f);
                Vec3 b0 = seg[j].c - seg[j].dir * (seg[j].L * 0.5f), b1 = seg[j].c + seg[j].dir * (seg[j].L * 0.5f);
                if (segSegDist(a0, a1, b0, b1) < (seg[i].r + seg[j].r) * 1.6f) w.ignorePair(seg[i].body, seg[j].body);
            }
        std::vector<Mat4> Tinv(nb);
        for (int i = 0; i < nb; i++) Tinv[i] = inverse(translate(seg[i].c) * fromQuat(seg[i].q));

        // препятствия: неподвижные предметы сцены
        std::vector<Object*> col;
        for (auto& oq : objects)
            if (oq.get() != &o && oq->type == ObjType::Model && oq->phys.enabled && oq->phys.kind == 1 && oq->model >= 0 && oq->model < (int)models.size() && models[oq->model].model)
                col.push_back(oq.get());

        RagBake rb;
        rb.first = S;
        rb.last = last;
        rb.has.assign(m.nodes.size(), 0);
        for (int i = 0; i < nb; i++) rb.has[bones[i]] = 1;
        int subSteps = std::max(1, (int)std::lround(120.0 / fps));
        float dtSub = 1.f / (float)fps / (float)subSteps;
        for (int f = S; f <= last; f++) {
            evaluate((float)f);
            w.clearStaticBoxes();
            for (Object* c : col) {
                Vec3 cc, half, lc;
                Quat q;
                if (boxOfObject(*c, cc, q, half, lc)) w.addStaticBox(cc, q, half);
            }
            Mat4 Minv = inverse(o.world * o.fit);
            std::vector<Mat4> mats(m.nodes.size());
            for (int i = 0; i < nb; i++) {
                if (seg[i].body < 0) continue;
                const Body& b = w.bodies()[(size_t)seg[i].body];
                Mat4 Wn = translate(b.pos) * fromQuat(b.rot) * Tinv[i] * W0[i];
                mats[bones[i]] = Minv * Wn;
            }
            rb.mats.push_back(std::move(mats));
            for (int k = 0; k < subSteps; k++) w.step(dtSub);
        }
        rag_[o.id] = std::move(rb);
    }
}

// ============================================================ инерция предметов на костях
void Scene::bakeSecondary() {
    const int a = proj.frameStart;
    const int b = std::min(proj.frameEnd, a + 6000);
    const int N = b - a + 1;
    const int fps = std::max(1, proj.fps);
    for (auto& op : objects) {
        Object& o = *op;
        if (o.type != ObjType::Model || !o.sec.enabled || o.model < 0 || o.model >= (int)models.size() || !models[o.model].model || o.parents.empty()) continue;
        const Model& m = *models[o.model].model;
        Vec3 center = m.center();
        std::vector<Vec3> P((size_t)N), U((size_t)N);
        std::vector<char> att((size_t)N, 0);
        float Lsum = 0;
        int Lcount = 0;
        for (int i = 0; i < N; i++) {
            evaluate((float)(a + i));
            att[i] = (activeParent(o, (float)(a + i)) != nullptr && physWindow(true, o.sec.start, o.sec.end, (float)(a + i))) ? 1 : 0;
            Vec3 pv = transformPoint(o.world, {0, 0, 0});
            Vec3 cw = transformPoint(o.world * o.fit, center);
            Vec3 d = cw - pv;
            float len = length(d);
            P[i] = pv;
            U[i] = len > 0.03f ? d * (1.f / len) : normalize(transformDir(o.world, {0, 1, 0}));
            if (att[i] && len > 0.03f) { Lsum += len; Lcount++; }
        }
        float L = Lcount ? Lsum / Lcount : 0.3f;
        L = std::max(L, 0.12f);
        SecBake sb;
        sb.first = a;
        sb.q.assign((size_t)N, Quat());
        const SecondaryProps& sp = o.sec;
        const float k = clampf(sp.stiffness, 1.f, 400.f), damp = clampf(sp.damping, 0.f, 60.f);
        const float sag = clampf(sp.gravity, 0.f, 3.f) * 0.08f * L;
        int subSteps = std::max(2, (int)std::lround(240.0 / fps));
        float dt = 1.f / (float)fps / (float)subSteps;
        Vec3 c, v;
        for (int i = 0; i < N; i++) {
            if (!att[i]) { c = P[i] + U[i] * L; v = Vec3(); continue; }
            if (i == 0 || !att[i - 1]) { c = P[i] + U[i] * L - Vec3(0, sag, 0); v = Vec3(); }
            Vec3 dirNow = normalize(c - P[i]);
            Quat q = rotFromTo(U[i], dirNow);
            if (sp.amount != 1.f) q = normalize(slerp(Quat(), q, sp.amount));
            sb.q[i] = q;
            if (i + 1 < N && att[i + 1]) {
                for (int s = 1; s <= subSteps; s++) {
                    float al = (float)s / subSteps;
                    Vec3 Pa = lerp(P[i], P[i + 1], al);
                    Vec3 Ua = normalize(lerp(U[i], U[i + 1], al));
                    Vec3 target = Pa + Ua * L - Vec3(0, sag, 0);
                    Vec3 acc = (target - c) * k - v * damp;
                    v = v + acc * dt;
                    c = c + v * dt;
                    Vec3 r = c - Pa;
                    float rl = length(r);
                    if (rl > 1e-6f) c = Pa + r * (L / rl);   // рычаг не растягивается
                    if (!fin3(c)) { c = Pa + Ua * L; v = Vec3(); }
                }
            }
        }
        sec_[o.id] = std::move(sb);
    }
}

// ============================================================ ткань и пружины вершин
void Scene::bakeCloth() {
    const int a = proj.frameStart;
    const int fps = std::max(1, proj.fps);
    for (auto& op : objects) {
        Object& o = *op;
        std::string why;
        if (o.type != ObjType::Model || !o.cloth.enabled || !clothSupported(o, &why)) continue;
        const Model& m = *models[o.model].model;
        const ClothProps& cp = o.cloth;

        struct Sim {
            int mesh = 0, node = 0, skin = -1;
            std::vector<int> rep;  // частица -> одна из вершин (для скелетной ткани)
            Weld w;
            std::vector<char> pinned;
            std::vector<Vec3> x, xp, goalCur, goalNext;
            Mat4 Mcur, Mnext;
            std::vector<float> restLen, bendLen;
        };
        std::vector<Sim> sims;
        int totalP = 0;
        for (int ni : m.order)
            for (int mi : m.nodes[ni].meshes) {
                const MeshData& md = m.meshes[mi];
                if (!clothMeshOn(o, mi)) continue;
                Sim s;
                s.mesh = mi;
                s.node = ni;
                s.skin = md.skin;
                buildWeld(md, s.w);
                s.rep.assign((size_t)s.w.count(), -1);
                for (size_t vi = 0; vi < md.verts.size(); vi++) if (s.rep[(size_t)s.w.vmap[vi]] < 0) s.rep[(size_t)s.w.vmap[vi]] = (int)vi;
                totalP += s.w.count();
                sims.push_back(std::move(s));
            }
        if (sims.empty()) continue;
        int N = std::min(proj.frameEnd - a + 1, 6000);
        size_t maxFrames = kMaxClothBytes / (sizeof(Vec3) * (size_t)std::max(1, totalP));
        if ((size_t)N > maxFrames) N = (int)std::max<size_t>(2, maxFrames);

        ClothBake cb;
        cb.first = a;
        cb.last = a + N - 1;
        auto meshMat = [&](const Sim& s) {
            if (s.skin >= 0) return o.world * o.fit;  // скелетный меш: вершины считаются в пространстве модели
            return o.world * o.fit * (o.anim && s.node < (int)o.anim->world.size() ? o.anim->world[s.node] : Mat4());
        };
        auto goalOf = [&](const Sim& s, const Mat4& M, int p) {
            if (s.skin >= 0 && o.anim && s.skin < (int)o.anim->jointMat.size()) {
                const Vertex& v = m.meshes[(size_t)s.mesh].verts[(size_t)s.rep[(size_t)p]];
                return transformPoint(M, skinPoint(v, o.anim->jointMat[(size_t)s.skin]));
            }
            return transformPoint(M, s.w.rest[(size_t)p]);
        };

        evaluate((float)a);
        for (Sim& s : sims) {
            s.Mcur = meshMat(s);
            int P = s.w.count();
            s.goalCur.resize((size_t)P);
            for (int i = 0; i < P; i++) s.goalCur[i] = goalOf(s, s.Mcur, i);
            s.x = s.goalCur;
            s.xp = s.goalCur;
            s.goalNext = s.goalCur;
            s.Mnext = s.Mcur;
            // закреплённая часть: по высоте в мире на первом кадре
            float ymin = 1e30f, ymax = -1e30f;
            for (const Vec3& g : s.goalCur) { ymin = std::min(ymin, g.y); ymax = std::max(ymax, g.y); }
            float span = std::max(1e-4f, ymax - ymin);
            s.pinned.assign((size_t)P, 0);
            if (cp.pin > 0.f) {
                int cnt = 0;
                for (int i = 0; i < P; i++) {
                    bool pin = cp.pinSide == 0 ? s.goalCur[i].y >= ymax - cp.pin * span - 1e-5f : s.goalCur[i].y <= ymin + cp.pin * span + 1e-5f;
                    s.pinned[i] = pin ? 1 : 0;
                    cnt += pin ? 1 : 0;
                }
                if (cnt == 0) for (int i = 0; i < P; i++) if (std::fabs(s.goalCur[i].y - (cp.pinSide == 0 ? ymax : ymin)) < 1e-5f) s.pinned[i] = 1;
            }
        }
        // ---- капсулы тела по костям: ткань не должна проходить сквозь персонажа ----
        struct Cap { int j = -1; float r = 0.f; Vec3 a0, b0, a1, b1; };
        std::vector<Cap> caps;
        auto capsFromPose = [&](bool next) {
            for (Cap& c : caps) {
                Vec3 pj, pp;
                int par = boneParent(o, c.j);
                if (!boneWorldPos(o, c.j, pj) || !boneWorldPos(o, par, pp)) continue;
                if (next) { c.a1 = pp; c.b1 = pj; } else { c.a0 = pp; c.b0 = pj; c.a1 = pp; c.b1 = pj; }
            }
        };
        if (cp.collide) {
            std::vector<int> bn = boneNodes(o);
            for (int j : bn) {
                int par = boneParent(o, j);
                if (par < 0) continue;
                Vec3 pj, pp;
                if (!boneWorldPos(o, j, pj) || !boneWorldPos(o, par, pp) || length(pj - pp) < 0.02f) continue;
                Cap c; c.j = j; caps.push_back(c);
            }
            capsFromPose(false);
            // радиус: по вершинам частей тела (не ткани) в позе первого кадра, берётся «нижняя» треть расстояний,
            // чтобы облегающая одежда не раздувалась, а свободная не проваливалась
            std::vector<std::vector<float>> ds(caps.size());
            Mat4 base = o.world * o.fit;
            std::vector<char> isCloth(m.meshes.size(), 0);
            for (const Sim& s : sims) isCloth[(size_t)s.mesh] = 1;
            for (size_t mi = 0; mi < m.meshes.size() && !caps.empty(); mi++) {
                const MeshData& md = m.meshes[mi];
                if (isCloth[mi] || md.verts.empty() || md.alphaMode == 2) continue;
                bool skinned = md.skin >= 0 && o.anim && md.skin < (int)o.anim->jointMat.size();
                Mat4 M = base;
                if (!skinned && o.anim)
                    for (size_t ni = 0; ni < m.nodes.size() && ni < o.anim->world.size(); ni++)
                        if (std::find(m.nodes[ni].meshes.begin(), m.nodes[ni].meshes.end(), (int)mi) != m.nodes[ni].meshes.end()) { M = base * o.anim->world[ni]; break; }
                size_t stride = std::max<size_t>(1, md.verts.size() / 4000);
                for (size_t vi = 0; vi < md.verts.size(); vi += stride) {
                    const Vertex& v = md.verts[vi];
                    Vec3 lp = skinned ? skinPoint(v, o.anim->jointMat[(size_t)md.skin]) : Vec3(v.p[0], v.p[1], v.p[2]);
                    Vec3 wp = transformPoint(M, lp);
                    float bd = 1e30f; int bi = -1;
                    for (size_t ci = 0; ci < caps.size(); ci++) {
                        Vec3 ab = caps[ci].b0 - caps[ci].a0;
                        float L2 = dot(ab, ab);
                        float t = L2 > 1e-10f ? clampf(dot(wp - caps[ci].a0, ab) / L2, 0.f, 1.f) : 0.f;
                        float d = length(wp - (caps[ci].a0 + ab * t));
                        if (d < bd) { bd = d; bi = (int)ci; }
                    }
                    if (bi >= 0 && bd < 0.6f) ds[(size_t)bi].push_back(bd);
                }
            }
            std::vector<Cap> kept;
            for (size_t ci = 0; ci < caps.size(); ci++) {
                if (ds[ci].size() < 3) continue;
                size_t q = ds[ci].size() * 3 / 10;
                std::nth_element(ds[ci].begin(), ds[ci].begin() + (long)q, ds[ci].end());
                Cap c = caps[ci];
                c.r = std::max(0.015f, ds[ci][q]);
                kept.push_back(c);
            }
            caps.swap(kept);
        }
        const float capMargin = std::max(0.f, cp.margin);
        std::vector<ClothMeshBake> mbs(sims.size());
        for (size_t si = 0; si < sims.size(); si++) {
            mbs[si].mesh = sims[si].mesh;
            mbs[si].particles = sims[si].w.count();
            mbs[si].vmap = sims[si].w.vmap;
            mbs[si].pos.reserve((size_t)N * (size_t)mbs[si].particles);
        }

        const int subSteps = std::max(2, (int)std::lround(120.0 / fps));
        const float dt = 1.f / (float)fps / (float)subSteps;
        const float damp = clampf(cp.damping, 0.f, 0.6f);
        // Против «желе»: связи почти жёсткие, а раскачка относительно тела гасится почти критически
        // (скорость частицы считается относительно движения её исходного положения).
        const float stretch = 0.8f + 0.2f * clampf(cp.stiffness, 0.f, 1.f);
        const float bendK = 0.25f + 0.65f * clampf(cp.stiffness, 0.f, 1.f);
        const float shapeK = clampf(cp.shape, 0.f, 1.f) * 0.25f * dt * 120.f;
        const float dampRel = clampf(damp + 1.7f * std::sqrt(shapeK), 0.f, 0.75f);
        const float wr = cp.windDir * kPi / 180.f;
        const Vec3 windDir(std::cos(wr), 0.f, std::sin(wr));
        const int iters = totalP > 6000 ? 3 : (totalP > 2500 ? 5 : 8);

        for (int i = 0; i < N; i++) {
            const int f = a + i;
            // запись кадра: положения частиц в пространстве узла меша
            for (size_t si = 0; si < sims.size(); si++) {
                Sim& s = sims[si];
                Mat4 inv = inverse(s.Mcur);
                for (int p = 0; p < s.w.count(); p++) mbs[si].pos.push_back(transformPoint(inv, s.x[p]));
            }
            if (i + 1 >= N) break;
            evaluate((float)(f + 1));
            if (!caps.empty()) capsFromPose(true);
            for (Sim& s : sims) {
                s.Mnext = meshMat(s);
                for (int p = 0; p < s.w.count(); p++) s.goalNext[p] = goalOf(s, s.Mnext, p);
            }
            for (int sub = 1; sub <= subSteps; sub++) {
                float al = (float)sub / subSteps;
                float time = ((float)f + al) / (float)fps;
                for (Sim& s : sims) {
                    const int P = s.w.count();
                    // интегрирование Верле
                    for (int p = 0; p < P; p++) {
                        Vec3 goal = lerp(s.goalCur[p], s.goalNext[p], al);
                        if (s.pinned[p]) { s.xp[p] = s.x[p]; s.x[p] = goal; continue; }
                        Vec3 acc(0, -9.81f * cp.gravity, 0);
                        if (cp.wind != 0.f) {
                            float ph = std::sin(time * 1.9f + s.x[p].x * 0.9f + s.x[p].z * 0.7f) * 0.5f + 0.5f;
                            acc = acc + windDir * (cp.wind * (0.55f + 0.9f * ph) * 2.2f);
                        }
                        Vec3 gv = (s.goalNext[p] - s.goalCur[p]) * (1.f / (float)subSteps);  // смещение «исходного» положения за подшаг
                        Vec3 vel = gv + ((s.x[p] - s.xp[p]) - gv) * (1.f - dampRel);
                        s.xp[p] = s.x[p];
                        s.x[p] = s.x[p] + vel + acc * (dt * dt);
                        s.x[p] = s.x[p] + (goal - s.x[p]) * shapeK;  // пружина к исходной форме
                    }
                    // связи: длины берутся из «гладкой» формы на текущем кадре, поэтому масштаб и вращение объекта не рвут ткань
                    auto solve = [&](int ea, int eb, float k) {
                        Vec3 ga = lerp(s.goalCur[ea], s.goalNext[ea], al), gb = lerp(s.goalCur[eb], s.goalNext[eb], al);
                        float rl = length(ga - gb);
                        Vec3 d = s.x[eb] - s.x[ea];
                        float len = length(d);
                        if (len < 1e-7f || rl < 1e-7f) return;
                        float wa = s.pinned[ea] ? 0.f : 1.f, wb = s.pinned[eb] ? 0.f : 1.f;
                        float ws = wa + wb;
                        if (ws <= 0.f) return;
                        Vec3 corr = d * ((len - rl) / len * k / ws);
                        s.x[ea] = s.x[ea] + corr * wa;
                        s.x[eb] = s.x[eb] - corr * wb;
                    };
                    for (int it = 0; it < iters; it++) {
                        const float sk = it == iters - 1 ? 1.f : stretch;  // последний проход жёсткий: ткань не тянется как резина
                        for (auto& e : s.w.edges) solve(e.first, e.second, sk);
                        for (auto& e : s.w.bends) solve(e.first, e.second, bendK);
                        for (int p = 0; p < P; p++)
                            if (s.pinned[p]) s.x[p] = lerp(s.goalCur[p], s.goalNext[p], al);
                    }
                    // тело: частицы выталкиваются из капсул костей
                    if (!caps.empty()) {
                        for (const Cap& c : caps) {
                            Vec3 A = lerp(c.a0, c.a1, al), B = lerp(c.b0, c.b1, al);
                            Vec3 ab = B - A, mid = (A + B) * 0.5f;
                            float L2 = dot(ab, ab);
                            float R = c.r + capMargin;
                            float reach = length(ab) * 0.5f + R;
                            float reach2 = reach * reach;
                            for (int p = 0; p < P; p++) {
                                if (s.pinned[p]) continue;
                                Vec3 d0 = s.x[p] - mid;
                                if (dot(d0, d0) > reach2) continue;
                                float t = L2 > 1e-10f ? clampf(dot(s.x[p] - A, ab) / L2, 0.f, 1.f) : 0.f;
                                Vec3 cp2 = A + ab * t;
                                Vec3 d = s.x[p] - cp2;
                                float dl = length(d);
                                if (dl < R && dl > 1e-6f) s.x[p] = cp2 + d * (R / dl);
                            }
                        }
                    }
                    // пол
                    if (render.floor)
                        for (int p = 0; p < P; p++) {
                            if (s.x[p].y < 0.006f) {
                                s.x[p].y = 0.006f;
                                s.xp[p].x = s.x[p].x + (s.xp[p].x - s.x[p].x) * 0.6f;
                                s.xp[p].z = s.x[p].z + (s.xp[p].z - s.x[p].z) * 0.6f;
                            }
                            if (!fin3(s.x[p])) { s.x[p] = lerp(s.goalCur[p], s.goalNext[p], al); s.xp[p] = s.x[p]; }
                        }
                }
            }
            for (Sim& s : sims) { s.goalCur = s.goalNext; s.Mcur = s.Mnext; }
        }
        // если кадров вышло меньше (лимит памяти), последний кадр держится до конца
        for (size_t si = 0; si < sims.size(); si++) mbs[si].pos.shrink_to_fit();
        cb.meshes = std::move(mbs);
        cb.last = a + (int)(cb.meshes.empty() || cb.meshes[0].particles == 0 ? 0 : cb.meshes[0].pos.size() / (size_t)cb.meshes[0].particles) - 1;
        cloth_[o.id] = std::move(cb);
    }
}

void Scene::applyCloth(Object& o, float f) {
    auto it = cloth_.find(o.id);
    if (it == cloth_.end() || it->second.meshes.empty() || o.model < 0 || o.model >= (int)models.size() || !models[o.model].model) return;
    const Model& m = *models[o.model].model;
    const ClothBake& cb = it->second;
    if (!o.clothRt) o.clothRt.reset(new ClothRt());
    ClothRt& rt = *o.clothRt;
    if (rt.meshes.size() != m.meshes.size()) {
        for (auto& mm : rt.meshes) mm.release();
        rt.meshes.clear();
        rt.meshes.resize(m.meshes.size());
    }
    // части, с которых ткань сняли, возвращаются к обычному мешу
    for (size_t mi = 0; mi < rt.meshes.size(); mi++) {
        if (rt.meshes[mi].verts.empty()) continue;
        bool still = false;
        for (const ClothMeshBake& mb : cb.meshes) if ((size_t)mb.mesh == mi) still = true;
        if (!still) { rt.meshes[mi].release(); rt.meshes[mi] = MeshData(); if (mi < rt.restPn.size()) rt.restPn[mi].clear(); }
    }
    int frame = std::max(cb.first, std::min((int)std::lround(f), cb.last)) - cb.first;
    for (const ClothMeshBake& mb : cb.meshes) {
        if (mb.mesh < 0 || mb.mesh >= (int)m.meshes.size()) continue;
        MeshData& dst = rt.meshes[(size_t)mb.mesh];
        const MeshData& src = m.meshes[(size_t)mb.mesh];
        if (dst.verts.size() != src.verts.size()) {
            dst.release();
            dst = src;
            dst.vao = dst.vbo = dst.ibo = 0;  // копия без GL-объектов: их заведёт рендерер
            dst.dynamic = true;
            if (src.skin >= 0) { dst.skin = -1; dst.modelSpace = true; }  // скелетный меш теперь рисуется как есть, вершины уже в пространстве модели
        }
        size_t base = (size_t)frame * (size_t)mb.particles;
        if (base + (size_t)mb.particles > mb.pos.size()) continue;
        for (size_t v = 0; v < dst.verts.size(); v++) {
            const Vec3& p = mb.pos[base + (size_t)mb.vmap[v]];
            dst.verts[v].p[0] = p.x; dst.verts[v].p[1] = p.y; dst.verts[v].p[2] = p.z;
        }
        // Нормали: считаем сглаженные нормали частиц в исходной и в текущей форме и поворачиваем исходные нормали вершин на разницу.
        // Так жёсткие рёбра и характер материала сохраняются (полное сглаживание давало «стеклянный» блеск на волосах).
        auto particleNormals = [&](const std::vector<Vertex>& vs, std::vector<Vec3>& out) {
            out.assign((size_t)mb.particles, Vec3());
            for (size_t t = 0; t + 2 < dst.indices.size(); t += 3) {
                uint32_t i0 = dst.indices[t], i1 = dst.indices[t + 1], i2 = dst.indices[t + 2];
                if (i0 >= vs.size() || i1 >= vs.size() || i2 >= vs.size()) continue;
                Vec3 p0(vs[i0].p[0], vs[i0].p[1], vs[i0].p[2]);
                Vec3 p1(vs[i1].p[0], vs[i1].p[1], vs[i1].p[2]);
                Vec3 p2(vs[i2].p[0], vs[i2].p[1], vs[i2].p[2]);
                Vec3 n = cross(p1 - p0, p2 - p0);
                out[(size_t)mb.vmap[i0]] += n;
                out[(size_t)mb.vmap[i1]] += n;
                out[(size_t)mb.vmap[i2]] += n;
            }
            for (Vec3& n : out) { float l = length(n); n = l > 1e-12f ? n * (1.f / l) : Vec3(); }
        };
        if (rt.restPn.size() != rt.meshes.size()) rt.restPn.assign(rt.meshes.size(), {});
        std::vector<Vec3>& rest = rt.restPn[(size_t)mb.mesh];
        if (rest.size() != (size_t)mb.particles) particleNormals(src.verts, rest);
        std::vector<Vec3> now;
        particleNormals(dst.verts, now);
        for (size_t v = 0; v < dst.verts.size(); v++) {
            size_t pi = (size_t)mb.vmap[v];
            Vec3 a = rest[pi], b = now[pi];
            Vec3 n0(src.verts[v].n[0], src.verts[v].n[1], src.verts[v].n[2]);
            Vec3 r = n0;
            float la = length(a), lb = length(b);
            if (la > 0.5f && lb > 0.5f) {
                Vec3 ax = cross(a, b);
                float s2 = dot(ax, ax), c = dot(a, b);
                if (s2 > 1e-10f) r = n0 * c + cross(ax, n0) + ax * (dot(ax, n0) * (1.f - c) / s2);
                else if (c < 0.f) r = n0 * -1.f;
            } else if (lb > 0.5f) r = b;
            float l = length(r);
            if (l > 1e-8f) { dst.verts[v].n[0] = r.x / l; dst.verts[v].n[1] = r.y / l; dst.verts[v].n[2] = r.z / l; }
        }
        dst.stale = true;
    }
    rt.dirty = true;
}


// ============================================================ точное место на модели
bool Scene::raycastModels(const Vec3& ro, const Vec3& rd0, int objId, SurfaceHit& out) const {
    Vec3 rd = normalize(rd0);
    float bestT = 1e30f;
    const Object* bestO = nullptr;
    Vec3 bestN;
    float bestU = 0.f, bestV = 0.f;
    int bestMesh = -1;
    for (auto& op : objects) {
        const Object& o = *op;
        if (o.type != ObjType::Model || !o.visibleNow || o.model < 0 || o.model >= (int)models.size() || !models[o.model].model) continue;
        if (objId >= 0 && o.id != objId) continue;
        // быстрая проверка по габаритной коробке
        {
            Vec3 lo, hi;
            if (localBox(o, lo, hi)) {
                Mat4 inv = inverse(o.world * o.fit);
                Vec3 a = transformPoint(inv, ro), d = transformDir(inv, rd);
                float t0 = 0, t1 = 1e30f;
                bool ok = true;
                const float rr[3] = {a.x, a.y, a.z}, dd[3] = {d.x, d.y, d.z}, l[3] = {lo.x, lo.y, lo.z}, h[3] = {hi.x, hi.y, hi.z};
                for (int k = 0; k < 3 && ok; k++) {
                    if (std::fabs(dd[k]) < 1e-9f) { if (rr[k] < l[k] || rr[k] > h[k]) ok = false; continue; }
                    float ta = (l[k] - rr[k]) / dd[k], tb = (h[k] - rr[k]) / dd[k];
                    if (ta > tb) std::swap(ta, tb);
                    t0 = std::max(t0, ta); t1 = std::min(t1, tb);
                    if (t0 > t1) ok = false;
                }
                if (!ok) continue;
            }
        }
        const Model& m = *models[o.model].model;
        for (size_t mi = 0; mi < m.meshes.size(); mi++) {
            const MeshData& md = m.meshes[mi];
            if (md.verts.empty() || md.indices.size() < 3) continue;
            if (o.meshHidden((int)mi)) continue;   // скрытый глазком меш выбрать нельзя
            if (md.alphaMode == 2) continue;  // стекло и прозрачное не считаем телом
            const bool skinned = md.skin >= 0 && o.anim && md.skin < (int)o.anim->jointMat.size();
            Mat4 M = o.world * o.fit;
            if (!skinned && o.anim) {
                // меш привязан к узлу - ищем узел через mesh-индекс
                for (size_t ni = 0; ni < m.nodes.size() && ni < o.anim->world.size(); ni++)
                    if (std::find(m.nodes[ni].meshes.begin(), m.nodes[ni].meshes.end(), (int)mi) != m.nodes[ni].meshes.end()) { M = M * o.anim->world[ni]; break; }
            }
            if (mi < o.meshM.size()) M = o.meshM[mi] * M;   // смещение меша по ключам / физике
            std::vector<Vec3> wp(md.verts.size());
            for (size_t vi = 0; vi < md.verts.size(); vi++) {
                const Vertex& v = md.verts[vi];
                Vec3 lp = skinned ? skinPoint(v, o.anim->jointMat[(size_t)md.skin]) : Vec3(v.p[0], v.p[1], v.p[2]);
                wp[vi] = transformPoint(M, lp);
            }
            for (size_t i = 0; i + 2 < md.indices.size(); i += 3) {
                uint32_t ia = md.indices[i], ib = md.indices[i + 1], ic = md.indices[i + 2];
                if (ia >= wp.size() || ib >= wp.size() || ic >= wp.size()) continue;
                const Vec3 &a = wp[ia], &b = wp[ib], &c = wp[ic];
                Vec3 e1 = b - a, e2 = c - a, pv = cross(rd, e2);
                float det = dot(e1, pv);
                if (std::fabs(det) < 1e-12f) continue;
                float inv = 1.f / det;
                Vec3 tv = ro - a;
                float u = dot(tv, pv) * inv;
                if (u < 0.f || u > 1.f) continue;
                Vec3 qv = cross(tv, e1);
                float v = dot(rd, qv) * inv;
                if (v < 0.f || u + v > 1.f) continue;
                float t = dot(e2, qv) * inv;
                if (t > 1e-4f && t < bestT) {
                    bestT = t; bestO = &o; bestMesh = (int)mi;
                    Vec3 n = normalize(cross(e1, e2));
                    if (dot(n, rd) > 0.f) n = n * -1.f;  // нормаль смотрит на камеру (наружу)
                    bestN = n;
                    const Vertex &va = md.verts[ia], &vb = md.verts[ib], &vc = md.verts[ic];   // UV точки попадания по барицентрике
                    bestU = va.uv[0] * (1.f - u - v) + vb.uv[0] * u + vc.uv[0] * v;
                    bestV = va.uv[1] * (1.f - u - v) + vb.uv[1] * u + vc.uv[1] * v;
                }
            }
        }
    }
    if (!bestO) return false;
    out.obj = bestO->id;
    out.mesh = bestMesh;
    out.p = ro + rd * bestT;
    out.n = bestN;
    out.u = bestU; out.v = bestV; out.hasUV = true;
    out.dist = bestT;
    out.node = -1;
    float bd = 1e30f;
    for (int j : boneNodes(*bestO)) {
        Vec3 pj;
        if (!boneWorldPos(*bestO, j, pj)) continue;
        Vec3 pp;
        int par = boneParent(*bestO, j);
        float d;
        if (par >= 0 && boneWorldPos(*bestO, par, pp)) {  // расстояние до звена кости (от родителя до сустава)
            Vec3 ab = pj - pp;
            float L2 = dot(ab, ab);
            float tt = L2 > 1e-10f ? clampf(dot(out.p - pp, ab) / L2, 0.f, 1.f) : 0.f;
            d = length(out.p - (pp + ab * tt));
        } else d = length(out.p - pj);
        if (d < bd) { bd = d; out.node = j; }
    }
    return true;
}

bool Scene::placeEffectOnSurface(int effectId, const SurfaceHit& h, bool followBone) {
    Object* e = find(effectId);
    Object* tgt = find(h.obj);
    if (!e || e->type != ObjType::Effect || !tgt) return false;
    e->parents.clear();
    e->keys.clear();
    Vec3 n = normalize(h.n);
    {
        Vec3 z = n, up = std::fabs(z.y) > 0.99f ? Vec3(1, 0, 0) : Vec3(0, 1, 0);
        Vec3 x = normalize(cross(up, z)), y = cross(z, x);
        Mat4 R;
        R.m[0] = x.x; R.m[1] = x.y; R.m[2] = x.z;
        R.m[4] = y.x; R.m[5] = y.y; R.m[6] = y.z;
        R.m[8] = z.x; R.m[9] = z.y; R.m[10] = z.z;
        e->t = h.p + n * 0.004f;
        e->r = Scene::eulerFromMat(R);
    }
    if (followBone) {
        int f = (int)std::lround(frame_);
        attach(effectId, h.obj, h.node, f, false, proj.frameStart);
    }
    evaluate(frame_);
    return true;
}


// ============================================================ разрушение
bool Scene::fractureSource(const Object& o, std::vector<FracTri>& out) const {
    if (o.type != ObjType::Model || o.model < 0 || o.model >= (int)models.size() || !models[(size_t)o.model].model) return false;
    const Model& m = *models[(size_t)o.model].model;
    for (size_t mi = 0; mi < m.meshes.size(); mi++) {
        const MeshData& md = m.meshes[mi];
        if (md.verts.empty() || md.indices.size() < 3 || md.alphaMode == 2) continue;
        const bool skinned = md.skin >= 0 && o.anim && md.skin < (int)o.anim->jointMat.size();
        Mat4 M = o.world * o.fit;
        if (!skinned && o.anim) {
            for (size_t ni = 0; ni < m.nodes.size() && ni < o.anim->world.size(); ni++)
                if (std::find(m.nodes[ni].meshes.begin(), m.nodes[ni].meshes.end(), (int)mi) != m.nodes[ni].meshes.end()) { M = M * o.anim->world[ni]; break; }
        }
        const Texture* tex = md.texture >= 0 && md.texture < (int)m.textures.size() && !m.textures[(size_t)md.texture].rgba.empty() ? &m.textures[(size_t)md.texture] : nullptr;
        std::vector<FracVert> fv(md.verts.size());
        for (size_t vi = 0; vi < md.verts.size(); vi++) {
            const Vertex& v = md.verts[vi];
            Vec3 lp = skinned ? skinPoint(v, o.anim->jointMat[(size_t)md.skin]) : Vec3(v.p[0], v.p[1], v.p[2]);
            fv[vi].p = transformPoint(M, lp);
            Vec3 n = transformDir(M, Vec3(v.n[0], v.n[1], v.n[2]));
            float nl = length(n);
            fv[vi].n = nl > 1e-6f ? n * (1.f / nl) : Vec3(0, 1, 0);
            float c[3] = {v.c[0] / 255.f, v.c[1] / 255.f, v.c[2] / 255.f};
            if (tex) {
                float u = v.uv[0] - std::floor(v.uv[0]), w = v.uv[1] - std::floor(v.uv[1]);
                int px = std::min(tex->w - 1, (int)(u * (float)tex->w)), py = std::min(tex->h - 1, (int)(w * (float)tex->h));
                const uint8_t* t = &tex->rgba[((size_t)py * (size_t)tex->w + (size_t)px) * 4];
                for (int k = 0; k < 3; k++) { float x = t[k] / 255.f; if (tex->srgb) x = x * x * (0.35f + 0.65f * x); c[k] *= x; }  // sRGB -> линейный (приближение)
            }
            if (o.matOverride) for (int k = 0; k < 3; k++) c[k] = o.color[k];
            else if (!tex && c[0] > 0.999f && c[1] > 0.999f && c[2] > 0.999f) for (int k = 0; k < 3; k++) c[k] = 0.72f;
            for (int k = 0; k < 3; k++) fv[vi].c[k] = c[k];
        }
        for (size_t i = 0; i + 2 < md.indices.size(); i += 3) {
            uint32_t a = md.indices[i], b = md.indices[i + 1], c = md.indices[i + 2];
            if (a >= fv.size() || b >= fv.size() || c >= fv.size()) continue;
            FracTri t;
            t.v[0] = fv[a]; t.v[1] = fv[b]; t.v[2] = fv[c];
            out.push_back(t);
        }
    }
    return !out.empty();
}

bool Scene::findImpactFrame(int objId, int& frame, Vec3* where, Vec3* dir, float* speed) {
    Object* tg = find(objId);
    if (!tg || tg->type != ObjType::Model) return false;
    const float keep = frame_;
    const bool keepBaking = baking_;
    baking_ = true;
    const int f0 = proj.frameStart, f1 = proj.frameEnd, n = f1 - f0 + 1;
    if (n < 3) { baking_ = keepBaking; return false; }
    const float fps = (float)std::max(1, proj.fps);
    struct Track { int id; std::vector<Vec3> p; float rad = 0.3f; Vec3 c; };
    std::vector<Track> tr;
    for (auto& op : objects) {
        if (op->type != ObjType::Model || op->glass) continue;
        Vec3 lo, hi;
        if (!localBox(*op, lo, hi)) continue;
        Track t; t.id = op->id; t.c = (lo + hi) * 0.5f;
        tr.push_back(std::move(t));
    }
    std::vector<Vec3> tmin((size_t)n), tmax((size_t)n);
    for (int i = 0; i < n; i++) {
        evaluate((float)(f0 + i));
        for (auto& t : tr) {
            Object* o = find(t.id);
            Mat4 M = o->world * o->fit;
            t.p.push_back(transformPoint(M, t.c));
            if (i == 0) { Vec3 lo, hi; localBox(*o, lo, hi); t.rad = std::max(0.05f, length(hi - lo) * 0.5f * length(transformDir(M, Vec3(1, 0, 0)))); }
        }
        Vec3 lo, hi;
        localBox(*tg, lo, hi);
        Mat4 M = tg->world * tg->fit;
        Vec3 mn(1e9f, 1e9f, 1e9f), mx(-1e9f, -1e9f, -1e9f);
        for (int c = 0; c < 8; c++) {
            Vec3 q = transformPoint(M, Vec3(c & 1 ? hi.x : lo.x, c & 2 ? hi.y : lo.y, c & 4 ? hi.z : lo.z));
            mn = Vec3(std::min(mn.x, q.x), std::min(mn.y, q.y), std::min(mn.z, q.z));
            mx = Vec3(std::max(mx.x, q.x), std::max(mx.y, q.y), std::max(mx.z, q.z));
        }
        tmin[(size_t)i] = mn; tmax[(size_t)i] = mx;
    }
    bool found = false;
    int bestI = 0;
    Vec3 bw, bd;
    float bs = 0;
    for (auto& t : tr) {
        for (int i = 2; i < n && (!found || i < bestI); i++) {
            Vec3 v0 = (t.p[(size_t)i - 1] - t.p[(size_t)i - 2]) * fps, v1 = (t.p[(size_t)i] - t.p[(size_t)i - 1]) * fps;
            float s0 = length(v0), s1 = length(v1);
            if (s0 < 1.5f) continue;
            if (!(s1 < 0.55f * s0 || dot(v0, v1) < 0.f)) continue;
            if (t.id != objId) {  // другой предмет бьёт по цели: должен быть рядом с её габаритами
                Vec3 q = t.p[(size_t)i];
                Vec3 mn = tmin[(size_t)i], mx = tmax[(size_t)i];
                Vec3 cl(std::max(mn.x, std::min(mx.x, q.x)), std::max(mn.y, std::min(mx.y, q.y)), std::max(mn.z, std::min(mx.z, q.z)));
                if (length(q - cl) > t.rad + 0.35f) continue;
            }
            found = true; bestI = i; bw = t.p[(size_t)i]; bd = normalize(v0); bs = s0;
            if (t.id != objId) {  // точка удара на поверхности цели: ближайшая к ударяющему
                Vec3 mn = tmin[(size_t)i], mx = tmax[(size_t)i];
                bw = Vec3(std::max(mn.x, std::min(mx.x, bw.x)), std::max(mn.y, std::min(mx.y, bw.y)), std::max(mn.z, std::min(mx.z, bw.z)));
            }
            break;
        }
    }
    baking_ = keepBaking;
    evaluate(keep);
    if (!found) return false;
    frame = f0 + bestI;
    if (where) *where = bw;
    if (dir) *dir = bd;
    if (speed) *speed = bs;
    return true;
}


// ============================================================ отдельные меши: ключи и упрощённая физика
int Scene::modelMeshCount(const Object& o) const {
    if (o.type != ObjType::Model || o.model < 0 || o.model >= (int)models.size() || !models[o.model].model) return 0;
    return (int)models[o.model].model->meshes.size();
}

// мировые вершины меша (выборка не больше ~600 точек) в текущей позе анимации, без смещения меша
static bool meshSamples(const Scene& sc, const Object& o, int mi, std::vector<Vec3>& out) {
    if (o.type != ObjType::Model || o.model < 0 || o.model >= (int)sc.models.size() || !sc.models[o.model].model || !o.anim) return false;
    const Model& m = *sc.models[o.model].model;
    if (mi < 0 || mi >= (int)m.meshes.size()) return false;
    const MeshData& md = m.meshes[(size_t)mi];
    if (md.verts.empty()) return false;
    const bool skinned = md.skin >= 0 && md.skin < (int)o.anim->jointMat.size();
    Mat4 M = o.world * o.fit;
    if (!skinned) {
        for (size_t ni = 0; ni < m.nodes.size() && ni < o.anim->world.size(); ni++)
            if (std::find(m.nodes[ni].meshes.begin(), m.nodes[ni].meshes.end(), mi) != m.nodes[ni].meshes.end()) { if (!md.modelSpace) M = M * o.anim->world[ni]; break; }
    }
    size_t step = std::max<size_t>(1, md.verts.size() / 600);
    for (size_t vi = 0; vi < md.verts.size(); vi += step) {
        const Vertex& v = md.verts[vi];
        Vec3 lp = skinned ? skinPoint(v, o.anim->jointMat[(size_t)md.skin]) : Vec3(v.p[0], v.p[1], v.p[2]);
        out.push_back(transformPoint(M, lp));
    }
    return !out.empty();
}

bool Scene::meshBounds(const Object& o, int mi, Vec3& lo, Vec3& hi) const {
    std::vector<Vec3> pts;
    if (!meshSamples(*this, o, mi, pts)) return false;
    lo = hi = pts[0];
    for (auto& p : pts) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    return true;
}

bool Scene::meshPivot(const Object& o, int mi, Vec3& out) const {
    Vec3 lo, hi;
    if (!meshBounds(o, mi, lo, hi)) return false;
    out = (lo + hi) * 0.5f;
    return true;
}

std::unique_ptr<Model> Scene::bakeMeshModel(const Object& o, int mi, Vec3& center) const {
    if (o.type != ObjType::Model || o.model < 0 || o.model >= (int)models.size() || !models[(size_t)o.model].model || !o.anim) return nullptr;
    const Model& m = *models[(size_t)o.model].model;
    if (mi < 0 || mi >= (int)m.meshes.size()) return nullptr;
    const MeshData& md = m.meshes[(size_t)mi];
    if (md.verts.empty() || md.indices.empty()) return nullptr;
    const bool skinned = md.skin >= 0 && md.skin < (int)o.anim->jointMat.size();
    Mat4 M = o.world * o.fit;
    if (!skinned) {
        for (size_t ni = 0; ni < m.nodes.size() && ni < o.anim->world.size(); ni++)
            if (std::find(m.nodes[ni].meshes.begin(), m.nodes[ni].meshes.end(), mi) != m.nodes[ni].meshes.end()) { if (!md.modelSpace) M = M * o.anim->world[ni]; break; }
    }
    if ((size_t)mi < o.meshM.size()) M = o.meshM[(size_t)mi] * M;   // смещение меша ключами или физикой
    Mat4 inv = inverse(M);
    auto nm = std::make_unique<Model>();
    nm->name = md.name.empty() ? o.name : md.name;
    MeshData out;
    out.indices = md.indices;
    out.verts = md.verts;
    out.skin = -1;   // старый скиннинг отключён: меш больше не зависит от костей
    out.shininess = md.shininess; out.doubleSided = md.doubleSided; out.alphaMode = md.alphaMode; out.alphaCutoff = md.alphaCutoff;
    out.metallic = md.metallic; out.roughness = md.roughness; out.normalScale = md.normalScale;
    std::memcpy(out.emissive, md.emissive, sizeof out.emissive);
    out.name = md.name;
    Vec3 lo(1e30f, 1e30f, 1e30f), hi(-1e30f, -1e30f, -1e30f);
    std::vector<Vec3> wp(md.verts.size());
    for (size_t i = 0; i < md.verts.size(); i++) {
        const Vertex& v = md.verts[i];
        Vec3 p(v.p[0], v.p[1], v.p[2]), n(v.n[0], v.n[1], v.n[2]);
        if (skinned) {
            const auto& jm = o.anim->jointMat[(size_t)md.skin];
            p = skinPoint(v, jm);
            Vec3 acc;
            float ws = 0.f;
            for (int k = 0; k < 4; k++) {
                if (v.w[k] <= 0.f || v.j[k] >= jm.size()) continue;
                acc = acc + transformDir(jm[v.j[k]], n) * v.w[k];
                ws += v.w[k];
            }
            if (ws > 1e-6f) n = acc * (1.f / ws);
        }
        Vec3 q = transformPoint(M, p);
        wp[i] = q;
        Vec3 nn(inv.m[0] * n.x + inv.m[1] * n.y + inv.m[2] * n.z, inv.m[4] * n.x + inv.m[5] * n.y + inv.m[6] * n.z, inv.m[8] * n.x + inv.m[9] * n.y + inv.m[10] * n.z);
        nn = normalize(nn);
        out.verts[i].n[0] = nn.x; out.verts[i].n[1] = nn.y; out.verts[i].n[2] = nn.z;
        for (int k = 0; k < 4; k++) { out.verts[i].j[k] = 0; out.verts[i].w[k] = 0.f; }
        lo = {std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z)};
        hi = {std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z)};
    }
    center = (lo + hi) * 0.5f;
    for (size_t i = 0; i < wp.size(); i++) {
        Vec3 q = wp[i] - center;
        out.verts[i].p[0] = q.x; out.verts[i].p[1] = q.y; out.verts[i].p[2] = q.z;
    }
    // текстуры: берём только те, что нужны мешу
    std::vector<int> remap(m.textures.size(), -1);
    auto take = [&](int& idx) {
        if (idx < 0 || idx >= (int)m.textures.size()) { idx = -1; return; }
        const Texture& t = m.textures[(size_t)idx];
        if (t.video || t.rgba.empty()) { idx = -1; return; }
        if (remap[(size_t)idx] < 0) {
            Texture c;
            c.w = t.w; c.h = t.h; c.rgba = t.rgba; c.srgb = t.srgb;
            nm->textures.push_back(std::move(c));
            remap[(size_t)idx] = (int)nm->textures.size() - 1;
        }
        idx = remap[(size_t)idx];
    };
    out.texture = md.texture; out.texMR = md.texMR; out.texNormal = md.texNormal; out.texEmissive = md.texEmissive; out.texOcclusion = md.texOcclusion;
    take(out.texture); take(out.texMR); take(out.texNormal); take(out.texEmissive); take(out.texOcclusion);
    nm->meshes.push_back(std::move(out));
    Node nd;
    nd.name = nm->name.empty() ? "Mesh" : nm->name;
    nd.parent = -1;
    nd.meshes.push_back(0);
    nm->nodes.push_back(nd);
    nm->finalize();
    return nm;
}

int Scene::separateMesh(int id, int mi, bool keepOriginal, const std::string& source) {
    Object* o = find(id);
    if (!o) return -1;
    Vec3 c;
    std::unique_ptr<Model> nm = bakeMeshModel(*o, mi, c);
    if (!nm) return -1;
    std::string label = nm->name.empty() ? o->name : nm->name;
    const bool oglass = o->glass, omat = o->matOverride, ocast = o->castShadow;
    float col[3] = {o->color[0], o->color[1], o->color[2]};
    float met = o->metallic, rough = o->roughness, emis = o->emission, ga = o->glassAlpha;
    int nid = addModel(std::move(nm), source, label);
    Object* n = find(nid);
    if (!n) return -1;
    o = find(id);
    n->fit = Mat4();                       // вершины уже в мировых единицах: без нормализации размера
    n->t = c; n->r = Vec3(0, 0, 0); n->s = Vec3(1, 1, 1);
    n->keys.clear(); n->clipKeys.clear();
    n->glass = oglass; n->matOverride = omat; n->castShadow = ocast;
    std::memcpy(n->color, col, sizeof col);
    n->metallic = met; n->roughness = rough; n->emission = emis; n->glassAlpha = ga;
    if (!keepOriginal && o && std::find(o->hideMesh.begin(), o->hideMesh.end(), mi) == o->hideMesh.end()) o->hideMesh.push_back(mi);
    selected = nid;
    evaluate(frame_);
    return nid;
}

MeshXf* Scene::meshXfOf(Object& o, int mi, bool create) {
    for (auto& x : o.meshXf) if (x.mesh == mi) return &x;
    if (!create) return nullptr;
    o.meshXf.push_back(MeshXf());
    o.meshXf.back().mesh = mi;
    return &o.meshXf.back();
}
const MeshXf* Scene::meshXfOf(const Object& o, int mi) const {
    for (auto& x : o.meshXf) if (x.mesh == mi) return &x;
    return nullptr;
}

// ключи делятся на «ручные» (кадр < bakedFrom, смещение от анимации) и «запечённые» (кадр >= bakedFrom, абсолютный центр меша в мире)
static TKey sampleKeys(const std::vector<TKey>& K, float f) {
    TKey id;
    id.frame = (int)f;
    if (K.empty()) return id;
    if (f <= (float)K.front().frame) return K.front();
    if (f >= (float)K.back().frame) return K.back();
    for (size_t i = 0; i + 1 < K.size(); i++) {
        if (f >= (float)K[i].frame && f <= (float)K[i + 1].frame) {
            const TKey &a = K[i], &b = K[i + 1];
            float t = (f - (float)a.frame) / std::max(1.f, (float)(b.frame - a.frame));
            t = easeCurve(a.ease, a.bz, t);
            TKey r;
            r.frame = (int)f;
            r.t = a.t + (b.t - a.t) * t; r.r = a.r + (b.r - a.r) * t; r.s = a.s + (b.s - a.s) * t;
            return r;
        }
    }
    return K.back();
}

TKey Scene::meshPoseAt(const MeshXf* x, float f) {
    if (!x || x->keys.empty()) { TKey id; id.frame = (int)f; return id; }
    if (x->bakedFrom <= 0) return sampleKeys(x->keys, f);
    std::vector<TKey> manual;
    for (auto& k : x->keys) if (k.frame < x->bakedFrom) manual.push_back(k);
    return sampleKeys(manual, f);   // для запечённого участка (f >= bakedFrom) абсолютную позу берёт updateMeshMatrices
}

TKey Scene::meshOffsetAt(const Object& o, const MeshXf& x, float f) const {
    if (x.bakedFrom > 0 && f >= (float)x.bakedFrom) {
        std::vector<TKey> baked;
        for (const auto& q : x.keys) if (q.frame >= x.bakedFrom) baked.push_back(q);
        TKey k = sampleKeys(baked, f);
        Vec3 pw;
        if (meshPivot(o, x.mesh, pw)) k.t = k.t - pw;
        return k;
    }
    return const_cast<Scene*>(this)->meshPoseAt(&x, f);
}

void Scene::updateMeshMatrices(Object& o, float f) {
    if (o.meshXf.empty()) { if (!o.meshM.empty()) o.meshM.clear(); return; }
    int n = modelMeshCount(o);
    if (n <= 0) { o.meshM.clear(); return; }
    o.meshM.assign((size_t)n, Mat4());
    for (auto& x : o.meshXf) {
        if (x.mesh < 0 || x.mesh >= n || x.keys.empty()) continue;
        Vec3 pw;
        if (!meshPivot(o, x.mesh, pw)) continue;
        TKey k;
        if (x.bakedFrom > 0 && f >= (float)x.bakedFrom) {
            std::vector<TKey> baked;
            for (auto& q : x.keys) if (q.frame >= x.bakedFrom) baked.push_back(q);
            k = sampleKeys(baked, f);
            k.t = k.t - pw;   // абсолютный центр -> смещение от текущего центра меша по анимации
        } else k = meshPoseAt(&x, f);
        o.meshM[(size_t)x.mesh] = translate(k.t) * translate(pw) * eulerMat(k.r) * scaleM(k.s) * translate(pw * -1.f);
    }
}

void Scene::setMeshPose(int objId, int mi, int frame, const TKey& pose) {
    Object* o = find(objId);
    if (!o || mi < 0 || mi >= modelMeshCount(*o)) return;
    MeshXf* x = meshXfOf(*o, mi, true);
    if (x->bakedFrom > 0 && frame >= x->bakedFrom) { x->keys.erase(std::remove_if(x->keys.begin(), x->keys.end(), [&](const TKey& k) { return k.frame >= x->bakedFrom; }), x->keys.end()); x->bakedFrom = 0; }   // ручная правка поверх запекания сбрасывает его
    if (x->keys.empty() && frame > proj.frameStart) {   // первый ключ: до него меш стоит в покое
        TKey rest;
        rest.frame = proj.frameStart;
        x->keys.push_back(rest);
    }
    TKey k = pose;
    k.frame = frame;
    bool done = false;
    for (auto& e : x->keys) if (e.frame == frame) { k.ease = e.ease; std::copy(e.bz, e.bz + 4, k.bz); e = k; done = true; break; }
    if (!done) {
        x->keys.push_back(k);
        std::sort(x->keys.begin(), x->keys.end(), [](const TKey& a, const TKey& b) { return a.frame < b.frame; });
    }
    updateMeshMatrices(*o, (float)frame_);
}

bool Scene::deleteMeshKey(int objId, int mi, int frame) {
    Object* o = find(objId);
    if (!o) return false;
    MeshXf* x = meshXfOf(*o, mi, false);
    if (!x) return false;
    for (size_t i = 0; i < x->keys.size(); i++)
        if (x->keys[i].frame == frame) {
            x->keys.erase(x->keys.begin() + (long)i);
            if (x->bakedFrom > 0 && (x->keys.empty() || x->keys.back().frame < x->bakedFrom)) x->bakedFrom = 0;
            if (x->keys.size() == 1 && x->keys[0].frame == proj.frameStart && x->keys[0].t.x == 0 && x->keys[0].t.y == 0 && x->keys[0].t.z == 0) x->keys.clear();
            updateMeshMatrices(*o, (float)frame_);
            return true;
        }
    return false;
}

void Scene::clearMeshBake(int objId, int mi) {
    Object* o = find(objId);
    if (!o) return;
    MeshXf* x = meshXfOf(*o, mi, false);
    if (!x || x->bakedFrom <= 0) return;
    const int b = x->bakedFrom;
    x->keys.erase(std::remove_if(x->keys.begin(), x->keys.end(), [b](const TKey& k) { return k.frame >= b; }), x->keys.end());
    x->bakedFrom = 0;
    updateMeshMatrices(*o, (float)frame_);
}

// Упрощённая физика меша: коробка/шар падает с кадра start под тяжестью, отскакивает от пола и статичных препятствий.
// Результат пишется в ключи меша (запекание), поэтому играет и экспортируется как обычная анимация.
int Scene::bakeMeshPhysics(int objId, int mi) {
    Object* o = find(objId);
    if (!o || mi < 0 || mi >= modelMeshCount(*o)) return 0;
    MeshXf* x0 = meshXfOf(*o, mi, false);
    if (!x0 || !x0->phys.enabled) return 0;
    const MeshPhys P = x0->phys;
    const int fps = std::max(1, proj.fps);
    const int start = std::max(proj.frameStart, P.start);
    // защита от «вечного» расчёта: не дальше 20 секунд после старта, даже если диапазон проекта до 20000 кадров
    const int end = std::min(std::max(start + 1, proj.frameEnd), start + std::max(30, fps * 20));
    const float keepFrame = frame_;
    clearMeshBake(objId, mi);
    x0 = meshXfOf(*o, mi, false);
    x0->keys.erase(std::remove_if(x0->keys.begin(), x0->keys.end(), [start](const TKey& k) { return k.frame >= start; }), x0->keys.end());
    const bool wasBaking = baking_;
    baking_ = true;
    auto naturalAt = [&](int fr, Vec3& c, Vec3& half) {
        evaluate((float)fr);
        Vec3 lo, hi;
        if (!meshBounds(*o, mi, lo, hi)) return false;
        c = (lo + hi) * 0.5f; half = (hi - lo) * 0.5f;
        return true;
    };
    Vec3 cA, hA, cB, hB;
    bool ok = naturalAt(start, cB, hB);
    const int prev = std::max(proj.frameStart, start - 1);
    if (ok && !naturalAt(prev, cA, hA)) cA = cB;
    if (!ok) { baking_ = wasBaking; evaluate(keepFrame); return 0; }
    const TKey p0 = meshPoseAt(meshXfOf(*o, mi, false), (float)start), pPrev = meshPoseAt(meshXfOf(*o, mi, false), (float)prev);
    Vec3 pos = cB + p0.t;
    Vec3 vel = P.inherit && start > prev ? ((cB + p0.t) - (cA + pPrev.t)) * (float)fps : Vec3();
    vel = vel + P.vel;
    Vec3 half(hB.x * p0.s.x, hB.y * p0.s.y, hB.z * p0.s.z);
    if (P.shape == 1) { float r = std::max(half.x, std::max(half.y, half.z)) * 0.8f; half = {r, r, r}; }
    Vec3 rot = p0.r;
    std::vector<std::pair<Vec3, Vec3>> obst;   // статичные препятствия: мировые коробки объектов с физикой «препятствие»
    if (P.collide)
        for (auto& op : objects) {
            const Object& q = *op;
            if (q.id == o->id || !q.phys.enabled || q.phys.kind != 1 || !q.visibleNow) continue;
            Vec3 lo, hi;
            if (!localBox(q, lo, hi)) continue;
            Mat4 M = q.world * q.fit;
            Vec3 a(1e30f, 1e30f, 1e30f), b(-1e30f, -1e30f, -1e30f);
            for (int i = 0; i < 8; i++) {
                Vec3 w = transformPoint(M, {(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z});
                a = {std::min(a.x, w.x), std::min(a.y, w.y), std::min(a.z, w.z)};
                b = {std::max(b.x, w.x), std::max(b.y, w.y), std::max(b.z, w.z)};
            }
            obst.push_back({a, b});
        }
    const float bnc = clampf(P.bounce, 0.f, 0.95f), fr = clampf(P.friction, 0.f, 2.f);
    struct Smp { int f; Vec3 pos, rot; };
    std::vector<Smp> dense;
    const int sub = 4;
    const float h = 1.f / (float)fps / (float)sub;
    bool rest = false;
    Vec3 spin(0, 0, 0);
    for (int f = start; f <= end; f++) {
        if (rest && !dense.empty() && dense.back().f < f - 1) break;   // тело лежит: остальные кадры не нужны, берём последний
        if (f > start && !rest) {
            for (int s = 0; s < sub; s++) {
                vel.y -= 9.81f * h;
                pos = pos + vel * h;
                rot = rot + spin * h;
                bool ground = false;
                auto land = [&]() { if (vel.y < 0.f) vel.y = std::fabs(vel.y) * bnc < 0.4f ? 0.f : -vel.y * bnc; float k = std::max(0.f, 1.f - fr * 4.f * h); vel.x *= k; vel.z *= k; ground = true; };
                if (render.floor && pos.y - half.y < 0.f) { pos.y = half.y; land(); }
                for (auto& bx : obst) {
                    Vec3 lo = bx.first - half, hi = bx.second + half;
                    if (pos.x <= lo.x || pos.x >= hi.x || pos.y <= lo.y || pos.y >= hi.y || pos.z <= lo.z || pos.z >= hi.z) continue;
                    float d[6] = {pos.x - lo.x, hi.x - pos.x, pos.y - lo.y, hi.y - pos.y, pos.z - lo.z, hi.z - pos.z};
                    int a = 0;
                    for (int i = 1; i < 6; i++) if (d[i] < d[a]) a = i;
                    if (a == 3) { pos.y = hi.y; land(); }
                    else if (a == 2) { pos.y = lo.y; if (vel.y > 0.f) vel.y = -vel.y * bnc; }
                    else if (a == 0) { pos.x = lo.x; if (vel.x > 0.f) vel.x = -vel.x * bnc; }
                    else if (a == 1) { pos.x = hi.x; if (vel.x < 0.f) vel.x = -vel.x * bnc; }
                    else if (a == 4) { pos.z = lo.z; if (vel.z > 0.f) vel.z = -vel.z * bnc; }
                    else { pos.z = hi.z; if (vel.z < 0.f) vel.z = -vel.z * bnc; }
                }
                if (P.shape == 1 && ground) { float r = std::max(0.02f, half.y); spin = {vel.z / r, 0.f, -vel.x / r}; }
                else if (ground) spin = spin * std::max(0.f, 1.f - 6.f * h);
                if (ground && length(vel) < 0.04f) { vel = Vec3(); spin = Vec3(); rest = true; break; }
            }
        }
        dense.push_back({f, pos, rot});
        if (rest) break;   // последний кадр движения записан - дальше поза не меняется
    }
    // прореживание: оставляем кадры, без которых линейная интерполяция уходит дальше 3 мм
    std::vector<size_t> keep;
    keep.push_back(0);
    size_t anchor = 0;
    for (size_t i = 1; i < dense.size(); i++) {
        bool bad = false;
        if (i - anchor > 240) bad = true;   // окно ограничено: прореживание остаётся линейным по времени
        for (size_t j = anchor + 1; j < i && !bad; j++) {
            float t = (float)(dense[j].f - dense[anchor].f) / (float)std::max(1, dense[i].f - dense[anchor].f);
            Vec3 lin = dense[anchor].pos + (dense[i].pos - dense[anchor].pos) * t;
            Vec3 lr = dense[anchor].rot + (dense[i].rot - dense[anchor].rot) * t;
            if (length(lin - dense[j].pos) > 0.003f || length(lr - dense[j].rot) > 0.01f) bad = true;
        }
        if (bad) { keep.push_back(i - 1); anchor = i - 1; i--; }
    }
    if (keep.back() != dense.size() - 1) keep.push_back(dense.size() - 1);
    x0 = meshXfOf(*o, mi, false);
    if (x0->keys.empty() && start > proj.frameStart) { TKey rest0; rest0.frame = std::max(proj.frameStart, start - 1); x0->keys.push_back(rest0); }
    for (size_t idx : keep) {
        TKey k;
        k.frame = dense[idx].f; k.t = dense[idx].pos; k.r = dense[idx].rot; k.s = p0.s; k.ease = 0;
        x0->keys.push_back(k);
    }
    std::sort(x0->keys.begin(), x0->keys.end(), [](const TKey& a, const TKey& b) { return a.frame < b.frame; });
    x0->bakedFrom = start;
    baking_ = wasBaking;
    evaluate(keepFrame);
    return (int)keep.size();
}


// Полосы активной камеры: cинематографическое окно нужной пропорции внутри кадра outAspect, масштабированное степенью lbNow.
bool Scene::letterboxFor(float outAspect, float& barV, float& barH, float& pass) const {
    barV = barH = 0.f; pass = 1.f;
    const Object* c = find(activeCamera);
    if (!c || c->type != ObjType::Camera || outAspect <= 0.01f) return false;
    const float own = c->lbOn ? c->lbNow : 0.f, clip = fxNow.v[FXC_BARS];   // FX-клип «Кинополосы» работает и без включённых полос камеры
    const float deg = std::max(own, clip);
    if (deg <= 0.001f) return false;
    const float ar = letterboxAspect(own >= clip ? c->lbFormat : 1);
    if (outAspect > ar) barH = (1.f - ar / outAspect) * 0.5f * deg;    // кадр шире окна: полосы по бокам
    else barV = (1.f - outAspect / ar) * 0.5f * deg;                   // кадр уже окна: полосы сверху и снизу
    pass = own >= clip ? clampf(c->lbPass, 0.5f, 1.f) : 1.f;
    return barV > 1e-4f || barH > 1e-4f;
}

}  // namespace eng
