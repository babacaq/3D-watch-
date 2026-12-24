// IK / FK: аналитический двухзвенный IK (ноги, руки) с полюсом и Aim (Look-At) для одной кости.
// Решение работает поверх FK: цепочка получает поправки поворота (BoneDelta), поэтому клипы и FK-ключи не трогаются.
#include <algorithm>
#include <cmath>

#include "scene.h"

namespace eng {

namespace {

struct IkSol {
    bool ok = false;
    Quat d[2];       // поправки в пространстве родителя: [0] корень (бедро/плечо), [1] середина (колено/локоть); для aim только [0]
    int node[2] = {-1, -1};
    int n = 0;
};

Vec3 posOf(const Animator& a, int n) { return transformPoint(a.world[(size_t)n], {0, 0, 0}); }

Quat parentRot(const Animator& a, const Model& m, int n) {
    int p = m.nodes[(size_t)n].parent;
    return p >= 0 ? quatOfMat(a.world[(size_t)p]) : Quat();
}

Quat weighted(const Quat& q, float w) {
    if (w >= 0.9999f) return q;
    return slerp(Quat(), q, std::max(0.f, w));
}

// T, P - цель и полюс в пространстве модели.
IkSol solve(const IkChain& c, const IkLimb& L, const Animator& a, const Model& m, Vec3 T, Vec3 P) {
    IkSol out;
    const int N = (int)a.world.size();
    auto valid = [&](int n) { return n >= 0 && n < N; };
    if (c.kind == 1) {
        if (!valid(c.root)) return out;
        Vec3 A = posOf(a, c.root);
        // ось прицеливания - направление кости к первому дочернему узлу, иначе от родителя, иначе вверх по Y
        Vec3 axis(0, 1, 0);
        bool got = false;
        for (int i = 0; i < N && !got; i++)
            if (m.nodes[(size_t)i].parent == c.root) {
                Vec3 v = posOf(a, i) - A;
                if (length(v) > 1e-6f) { axis = v; got = true; }
            }
        if (!got) {
            int p = m.nodes[(size_t)c.root].parent;
            if (p >= 0) { Vec3 v = A - posOf(a, p); if (length(v) > 1e-6f) axis = v; }
        }
        Vec3 dv = T - A;
        if (length(dv) < 1e-6f) return out;
        Quat Rw = weighted(quatFromTo(axis, dv), c.weight);
        Quat Pr = parentRot(a, m, c.root);
        out.d[0] = normalize(quatConj(Pr) * Rw * Pr);
        out.node[0] = c.root;
        out.n = 1;
        out.ok = true;
        return out;
    }
    if (!L.ok || !valid(L.root) || !valid(L.endNode)) return out;
    if (L.mid < 0) {   // одна кость: поворачиваем так, чтобы конец конечности смотрел на цель
        Vec3 A = posOf(a, L.root), C = transformPoint(a.world[(size_t)L.endNode], L.endLocal);
        if (length(C - A) < 1e-6f || length(T - A) < 1e-6f) return out;
        Quat Rw = weighted(quatFromTo(C - A, T - A), c.weight);
        Quat Pr = parentRot(a, m, L.root);
        out.d[0] = normalize(quatConj(Pr) * Rw * Pr);
        out.node[0] = L.root;
        out.n = 1;
        out.ok = true;
        return out;
    }
    if (!valid(L.mid)) return out;
    Vec3 A = posOf(a, L.root), B = posOf(a, L.mid), C = transformPoint(a.world[(size_t)L.endNode], L.endLocal);
    float l1 = length(B - A), l2 = length(C - B);
    if (l1 < 1e-6f || l2 < 1e-6f) return out;
    Vec3 dvec = T - A;
    float d = length(dvec);
    if (d < 1e-6f) return out;
    Vec3 dir = dvec * (1.f / d);
    float dmax = l1 + l2 - 1e-4f * (l1 + l2), dmin = std::fabs(l1 - l2) + 1e-4f * (l1 + l2);
    float dc = std::max(dmin, std::min(d, dmax));
    float aa = (l1 * l1 - l2 * l2 + dc * dc) / (2.f * dc);
    float h = std::sqrt(std::max(0.f, l1 * l1 - aa * aa));
    Vec3 pv = P - A;
    Vec3 pp = pv - dir * dot(pv, dir);
    if (length(pp) < 1e-5f) { Vec3 bv = B - A; pp = bv - dir * dot(bv, dir); }
    if (length(pp) < 1e-5f) pp = std::fabs(dir.z) < 0.9f ? cross(dir, Vec3(0, 0, 1)) : cross(dir, Vec3(1, 0, 0));
    Vec3 hd = normalize(pp);
    Vec3 B2 = A + dir * aa + hd * h;
    Vec3 C2 = A + dir * dc;
    Quat R1 = weighted(quatFromTo(B - A, B2 - A), c.weight);
    Vec3 B2w = A + quatRotate(R1, B - A);              // середина после поворота корня (при весе < 1 цель частичная)
    Vec3 v2 = quatRotate(R1, C - B);
    Quat R2 = weighted(quatFromTo(v2, C2 - B2), c.weight);
    (void)B2w;
    Quat P1 = parentRot(a, m, L.root);
    out.d[0] = normalize(quatConj(P1) * R1 * P1);
    Quat P2 = parentRot(a, m, L.mid);              // старая мировая ориентация родителя середины
    Quat P2n = R1 * P2;                            // после поворота корня
    out.d[1] = normalize(quatConj(P2n) * R2 * R1 * P2);
    out.node[0] = L.root; out.node[1] = L.mid;
    out.n = 2;
    out.ok = true;
    return out;
}

void writeKey(Scene& sc, Object& o, int node, int frame, const Vec3& t, const Quat& r) {
    bool has = false;
    for (auto& tr : o.boneTracks) if (tr.node == node && !tr.keys.empty()) has = true;
    if (!has && frame > sc.proj.frameStart) sc.setBoneKey(o.id, node, sc.proj.frameStart, Vec3(), Quat());
    sc.setBoneKey(o.id, node, frame, t, r);
}

}  // namespace

int Scene::ikIndex(const Object& o, int node) const {
    for (size_t i = 0; i < o.ik.size(); i++) {
        const IkChain& c = o.ik[i];
        if ((c.kind == 0 && c.tip == node) || (c.kind == 1 && c.root == node)) return (int)i;
    }
    return -1;
}

void Scene::ikTargetsAt(const IkChain& c, float f, Vec3& target, Vec3& pole) const {
    if (c.keys.empty()) { target = c.target; pole = c.pole; return; }
    const auto& k = c.keys;
    size_t lo = 0, hi = k.size();
    // внутри именованного клипа берутся только его ключи (клип ищется по владельцу цепочки)
    for (const auto& op : objects) {
        const Object& o = *op;
        if (o.gameClips.empty()) continue;
        bool mine = false;
        for (const IkChain& q : o.ik) if (&q == &c) mine = true;
        if (mine) { if (!o.keyWindow(k, f, lo, hi)) { lo = 0; hi = k.size(); } break; }
    }
    if (f <= k[lo].frame) { target = k[lo].target; pole = k[lo].pole; return; }
    if (f >= k[hi - 1].frame) { target = k[hi - 1].target; pole = k[hi - 1].pole; return; }
    size_t i = lo;
    while (i + 1 < hi && k[i + 1].frame <= f) i++;
    float u = (f - k[i].frame) / std::max(1.f, (float)(k[i + 1].frame - k[i].frame));
    target = lerp(k[i].target, k[i + 1].target, u);
    pole = lerp(k[i].pole, k[i + 1].pole, u);
}

void Scene::ikApply(Object& o, float f) {
    if (o.type != ObjType::Model || !o.anim || o.model < 0 || o.model >= (int)models.size() || !models[(size_t)o.model].model) return;
    const Model& m = *models[(size_t)o.model].model;
    Mat4 inv = inverse(o.world * o.fit);
    for (const IkChain& c : o.ik) {
        if (!c.enabled || c.weight <= 0.f) continue;
        Vec3 T, P;
        ikTargetsAt(c, f, T, P);
        const IkLimb L = c.kind == 0 ? ikLimb(o, c.tip) : IkLimb();
        IkSol s = solve(c, L, *o.anim, m, transformPoint(inv, T), transformPoint(inv, P));
        if (!s.ok) continue;
        for (int i = 0; i < s.n; i++) {
            BoneDelta d;
            d.node = s.node[i];
            d.r = s.d[i];
            o.anim->deltas.push_back(d);
        }
        o.anim->reevaluate();   // следующая цепочка видит уже исправленную позу
    }
}

bool Scene::ikEnable(int id, int node, int kind) {
    Object* o = find(id);
    if (!o || o->type != ObjType::Model || !o->anim) return false;
    int idx = ikIndex(*o, node);
    IkChain c;
    if (idx >= 0) c = o->ik[(size_t)idx];
    c.kind = kind;
    IkLimb L;
    if (kind == 0) {
        L = ikLimb(*o, node);   // только кости конечности: таз и торс не двигаются
        if (!L.ok) return false;
        c.tip = node;
        c.root = L.root;
        c.mid = L.mid;
    } else {
        c.root = node; c.mid = c.tip = -1;
    }
    c.enabled = false;
    if (idx >= 0) o->ik[(size_t)idx] = c; else { o->ik.push_back(c); idx = (int)o->ik.size() - 1; }
    evaluate(frame_);   // чистый FK без этой цепочки
    IkChain& cc = o->ik[(size_t)idx];
    const Animator& a = *o->anim;
    Mat4 M = o->world * o->fit;
    const Model& m = *models[(size_t)o->model].model;
    if (kind == 0) {
        Vec3 A = posOf(a, L.root), C = transformPoint(a.world[(size_t)L.endNode], L.endLocal);
        Vec3 B = L.mid >= 0 ? posOf(a, L.mid) : (A + C) * 0.5f;
        Vec3 dir = normalize(C - A);
        Vec3 bend = (B - A) - dir * dot(B - A, dir);
        if (length(bend) < 1e-4f) bend = std::fabs(dir.z) < 0.9f ? cross(dir, Vec3(0, 0, 1)) : cross(dir, Vec3(1, 0, 0));
        bend = normalize(bend);
        float len = length(B - A) + length(C - B);
        cc.target = transformPoint(M, C);
        cc.pole = transformPoint(M, B + bend * (0.5f * len));
    } else {
        Vec3 A = posOf(a, cc.root);
        Vec3 axis(0, 1, 0);
        bool got = false;
        for (size_t i = 0; i < m.nodes.size() && !got; i++)
            if (m.nodes[i].parent == cc.root) { Vec3 v = posOf(a, (int)i) - A; if (length(v) > 1e-6f) { axis = v; got = true; } }
        if (!got) { int p = m.nodes[(size_t)cc.root].parent; if (p >= 0) { Vec3 v = A - posOf(a, p); if (length(v) > 1e-6f) axis = v; } }
        float L = std::max(0.5f, length(axis));
        cc.target = transformPoint(M, A + normalize(axis) * L);
        cc.pole = cc.target;
    }
    cc.keys.clear();
    cc.enabled = true;
    evaluate(frame_);
    return true;
}

bool Scene::ikDisable(int id, int chain, int frame) {
    Object* o = find(id);
    if (!o || chain < 0 || chain >= (int)o->ik.size() || !o->anim) return false;
    IkChain& c = o->ik[(size_t)chain];
    if (!c.enabled) return true;
    // решение цепочки считаем от чистого FK (без неё), затем записываем итоговые повороты в ключи кадра
    c.enabled = false;
    evaluate(frame_);
    c.enabled = true;   // решатель ждёт включённую цепочку только в ikApply; solve() флаг не читает
    const Model& m = *models[(size_t)o->model].model;
    Mat4 inv = inverse(o->world * o->fit);
    Vec3 T, P;
    ikTargetsAt(c, (float)frame, T, P);
    const IkLimb L = c.kind == 0 ? ikLimb(*o, c.tip) : IkLimb();
    IkSol s = solve(c, L, *o->anim, m, transformPoint(inv, T), transformPoint(inv, P));
    c.enabled = false;
    if (s.ok) {
        for (int i = 0; i < s.n; i++) {
            Vec3 t;
            Quat r;
            if (!boneDeltaAt(*o, s.node[i], (float)frame, t, r)) { t = Vec3(); r = Quat(); }
            writeKey(*this, *o, s.node[i], frame, t, normalize(s.d[i] * r));
        }
    }
    evaluate(frame_);
    return true;
}

bool Scene::ikSetTarget(int id, int chain, const Vec3& target, const Vec3* pole, int frame) {
    Object* o = find(id);
    if (!o || chain < 0 || chain >= (int)o->ik.size()) return false;
    IkChain& c = o->ik[(size_t)chain];
    if (c.keys.empty()) {
        c.target = target;
        if (pole) c.pole = *pole;
    } else {
        Vec3 T, P;
        ikTargetsAt(c, (float)frame, T, P);
        bool done = false;
        for (IkKey& k : c.keys) if (k.frame == frame) { k.target = target; if (pole) k.pole = *pole; done = true; }
        if (!done) {
            IkKey k; k.frame = frame; k.target = target; k.pole = pole ? *pole : P;
            c.keys.push_back(k);
            std::sort(c.keys.begin(), c.keys.end(), [](const IkKey& x, const IkKey& y) { return x.frame < y.frame; });
        }
    }
    evaluate(frame_);
    return true;
}

bool Scene::ikKeyAt(const Object& o, int chain, int frame) const {
    if (chain < 0 || chain >= (int)o.ik.size()) return false;
    for (const IkKey& k : o.ik[(size_t)chain].keys) if (k.frame == frame) return true;
    return false;
}

bool Scene::ikSetKey(int id, int chain, int frame) {
    Object* o = find(id);
    if (!o || chain < 0 || chain >= (int)o->ik.size()) return false;
    IkChain& c = o->ik[(size_t)chain];
    Vec3 T, P;
    ikTargetsAt(c, (float)frame, T, P);   // то, что показано на экране на этом кадре
    bool done = false;
    for (IkKey& k : c.keys) if (k.frame == frame) { k.target = T; k.pole = P; done = true; }
    if (!done) {
        IkKey k; k.frame = frame; k.target = T; k.pole = P;
        c.keys.push_back(k);
        std::sort(c.keys.begin(), c.keys.end(), [](const IkKey& x, const IkKey& y) { return x.frame < y.frame; });
    }
    evaluate(frame_);
    return true;
}

bool Scene::ikDeleteKey(int id, int chain, int frame) {
    Object* o = find(id);
    if (!o || chain < 0 || chain >= (int)o->ik.size()) return false;
    IkChain& c = o->ik[(size_t)chain];
    size_t n = c.keys.size();
    c.keys.erase(std::remove_if(c.keys.begin(), c.keys.end(), [&](const IkKey& k) { return k.frame == frame; }), c.keys.end());
    if (n != c.keys.size()) evaluate(frame_);
    return n != c.keys.size();
}

}  // namespace eng
