// Инструменты постановки: «Следующий шот» (заморозка позы в нулевой кадр) и библиотека поз и клипов.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <sstream>

#include "actions.h"
#include "animator.h"

namespace eng {

void decomposeTRS(const Mat4& w, Vec3& t, Vec3& r, Vec3& s);      // scene.cpp
Mat4 offsetAt(const Object& o, const ParentKey* pk, float f);    // scene.cpp

namespace {

const Model* modelOf(const Scene& sc, const Object& o) {
    if (o.type != ObjType::Model || o.model < 0 || o.model >= (int)sc.models.size()) return nullptr;
    return sc.models[(size_t)o.model].model.get();
}

bool nearZero(const Vec3& v) { return std::fabs(v.x) < 1e-4f && std::fabs(v.y) < 1e-4f && std::fabs(v.z) < 1e-4f; }
bool identity(const Quat& q) { return std::fabs(q.w) > 0.99999f; }

// поправки костей, которые дают ровно ту позу, что сейчас на экране (с IK, рэгдоллом и анимацией из файла)
void evaluatedDeltas(const Object& o, const Model& m, std::vector<Vec3>& t, std::vector<Quat>& r) {
    const size_t n = m.nodes.size();
    t.assign(n, Vec3());
    r.assign(n, Quat());
    if (!o.anim || o.anim->world.size() != n) return;
    const auto& W = o.anim->world;
    for (size_t i = 0; i < n; i++) {
        const int p = m.nodes[i].parent;
        const Mat4 local = p >= 0 ? inverse(W[(size_t)p]) * W[i] : W[i];
        Vec3 lt, ls;
        Quat lq;
        decompose(local, lt, lq, ls);
        t[i] = lt - m.nodes[i].t;
        r[i] = normalize(lq * quatConj(m.nodes[i].r));
    }
}

// позиция цели и полюса IK, соответствующие текущей FK-позе (та же геометрия, что при включении IK)
bool ikFromPose(const Scene& sc, const Object& o, const IkChain& c, Vec3& target, Vec3& pole) {
    const Model* m = modelOf(sc, o);
    if (!m || !o.anim || c.tip < 0 || c.kind != 0) return false;
    const IkLimb L = sc.ikLimb(o, c.tip);
    if (!L.ok) return false;
    const auto& W = o.anim->world;
    auto pos = [&](int i) { return transformPoint(W[(size_t)i], Vec3()); };
    const Mat4 M = o.world * o.fit;
    Vec3 A = pos(L.root), C = transformPoint(W[(size_t)L.endNode], L.endLocal);
    Vec3 B = L.mid >= 0 ? pos(L.mid) : (A + C) * 0.5f;
    Vec3 dir = normalize(C - A);
    Vec3 bend = (B - A) - dir * dot(B - A, dir);
    if (length(bend) < 1e-4f) bend = std::fabs(dir.z) < 0.9f ? cross(dir, Vec3(0, 0, 1)) : cross(dir, Vec3(1, 0, 0));
    bend = normalize(bend);
    target = transformPoint(M, C);
    pole = transformPoint(M, B + bend * (0.5f * (length(B - A) + length(C - B))));
    return true;
}

template <class K>
void eraseRange(std::vector<K>& v, int a, int b) {
    v.erase(std::remove_if(v.begin(), v.end(), [&](const K& k) { return k.frame >= a && k.frame <= b; }), v.end());
}
template <class K>
void upsert(std::vector<K>& v, const K& key) {
    for (auto& k : v) if (k.frame == key.frame) { k = key; return; }
    v.push_back(key);
    std::stable_sort(v.begin(), v.end(), [](const K& a, const K& b) { return a.frame < b.frame; });
}

BoneTrack& trackOf(Object& o, int node) {
    for (auto& t : o.boneTracks) if (t.node == node) return t;
    o.boneTracks.push_back(BoneTrack());
    o.boneTracks.back().node = node;
    return o.boneTracks.back();
}

int findBone(const Model& m, const std::string& name) {
    for (size_t i = 0; i < m.nodes.size(); i++) if (m.nodes[i].name == name) return (int)i;
    auto bare = [](const std::string& s) { const size_t p = s.find_last_of(':'); return p == std::string::npos ? s : s.substr(p + 1); };
    const std::string b = bare(name);   // «mixamorig:LeftArm» и «LeftArm» - одна кость
    for (size_t i = 0; i < m.nodes.size(); i++) if (bare(m.nodes[i].name) == b) return (int)i;
    return -1;
}

std::string swapSide(const std::string& n) {
    static const char* pairs[][2] = {{"Left", "Right"}, {"left", "right"}, {"LEFT", "RIGHT"}};
    for (const auto& p : pairs) {
        for (int d = 0; d < 2; d++) {
            const std::string a = p[d], b = p[1 - d];
            const size_t at = n.find(a);
            if (at != std::string::npos) return n.substr(0, at) + b + n.substr(at + a.size());
        }
    }
    static const char* ends[][2] = {{"_L", "_R"}, {".L", ".R"}, {"_l", "_r"}, {".l", ".r"}, {"-L", "-R"}};
    for (const auto& p : ends)
        for (int d = 0; d < 2; d++) {
            const std::string a = p[d], b = p[1 - d];
            if (n.size() > a.size() && n.compare(n.size() - a.size(), a.size(), a) == 0) return n.substr(0, n.size() - a.size()) + b;
        }
    static const char* starts[][2] = {{"L_", "R_"}, {"l_", "r_"}, {"L.", "R."}};
    for (const auto& p : starts)
        for (int d = 0; d < 2; d++) {
            const std::string a = p[d], b = p[1 - d];
            if (n.size() > a.size() && n.compare(0, a.size(), a) == 0) return b + n.substr(a.size());
        }
    return n;
}

// значение дорожки пресета на кадре f
ActionKey sampleAction(const std::vector<ActionKey>& k, float f) {
    ActionKey out;
    if (k.empty()) return out;
    if (f <= (float)k.front().frame) return k.front();
    if (f >= (float)k.back().frame) return k.back();
    size_t i = 0;
    while (i + 1 < k.size() && (float)k[i + 1].frame <= f) i++;
    const ActionKey &a = k[i], &b = k[i + 1];
    float u = (f - a.frame) / std::max(1.f, (float)(b.frame - a.frame));
    u = easeCurve(a.ease, a.bz, u);
    out = a;
    out.t = lerp(a.t, b.t, u);
    out.r = slerp(a.r, b.r, u);
    return out;
}

Quat mirrorQuat(const Quat& q) { return Quat(q.x, -q.y, -q.z, q.w); }   // отражение относительно плоскости X = 0

}  // namespace

std::string nextShotName(const std::string& name) {
    size_t i = name.size();
    while (i > 0 && name[i - 1] >= '0' && name[i - 1] <= '9') i--;
    if (i == name.size()) return name + "_02";
    std::string digits = name.substr(i);
    if (digits.size() > 9) digits = digits.substr(digits.size() - 9);
    std::string num = std::to_string(std::strtoll(digits.c_str(), nullptr, 10) + 1);
    while (num.size() < digits.size()) num = "0" + num;
    return name.substr(0, name.size() - digits.size()) + num;
}

// ---------------------------------------------------------------- захват
bool captureAction(Scene& sc, int objId, int frame, bool clip, ActionPreset& out, std::string& err) {
    Object* o = sc.find(objId);
    const Model* m = o ? modelOf(sc, *o) : nullptr;
    const std::vector<int> bones = o ? sc.boneNodes(*o) : std::vector<int>();
    if (!m || bones.empty()) { err = "Выберите персонажа со скелетом"; return false; }
    out = ActionPreset();
    out.clip = clip;
    out.fps = std::max(1, sc.proj.fps);
    const float back = sc.frame();
    std::vector<Vec3> t;
    std::vector<Quat> r;
    if (!clip) {
        sc.evaluate((float)frame);
        evaluatedDeltas(*sc.find(objId), *m, t, r);
        for (int n : bones) {
            ActionBone b;
            b.name = m->nodes[(size_t)n].name;
            ActionKey k;
            k.t = t[(size_t)n]; k.r = r[(size_t)n];
            b.keys.push_back(k);
            out.bones.push_back(b);
        }
        sc.evaluate(back);
        return true;
    }
    int s = 0, e = 0;
    if (const GameClip* c = o->clipAt((float)frame)) { s = c->start; e = c->end; }
    else if (!o->gameClips.empty()) { err = "Поставьте белую линию внутрь нужного синего клипа"; return false; }
    else if (!sc.keySpan(*o, s, e) || e <= s) {
        if (o->clipKeys.empty()) { err = "У персонажа пока нет анимации: сначала поставьте ключи"; return false; }
        s = sc.proj.frameStart; e = sc.proj.frameEnd;
    }
    e = std::min(e, s + 3000);
    out.len = e - s;
    bool bake = !o->clipKeys.empty() || o->rag.enabled;
    for (const auto& c : o->ik) bake |= c.enabled;
    if (bake) {   // IK, рэгдолл или анимация из файла: записываем позу каждого кадра
        std::map<int, std::vector<ActionKey>> trk;
        for (int f = s; f <= e; f++) {
            sc.evaluate((float)f);
            evaluatedDeltas(*sc.find(objId), *m, t, r);
            for (int n : bones) {
                ActionKey k;
                k.frame = f - s; k.t = t[(size_t)n]; k.r = r[(size_t)n]; k.ease = 0;
                trk[n].push_back(k);
            }
        }
        o = sc.find(objId);
        for (int n : bones) {
            std::vector<ActionKey>& v = trk[n];
            bool moves = false;
            for (const auto& k : v) if (!nearZero(k.t - v.front().t) || std::fabs(dot(Vec3(k.r.x, k.r.y, k.r.z) - Vec3(v.front().r.x, v.front().r.y, v.front().r.z), Vec3(1, 1, 1))) > 1e-4f) { moves = true; break; }
            if (!moves) v.resize(1);
            out.bones.push_back({m->nodes[(size_t)n].name, v});
        }
    } else {
        for (int n : bones) {
            ActionBone b;
            b.name = m->nodes[(size_t)n].name;
            for (const BoneTrack& tr : o->boneTracks) {
                if (tr.node != n) continue;
                for (const BoneKey& k : tr.keys) {
                    if (k.frame < s || k.frame > e) continue;
                    ActionKey a;
                    a.frame = k.frame - s; a.t = k.t; a.r = k.r; a.ease = k.ease;
                    std::copy(k.bz, k.bz + 4, a.bz);
                    b.keys.push_back(a);
                }
                if (b.keys.empty()) break;
                for (const int f : {s, e}) {   // края клипа должны быть зафиксированы ключами
                    Vec3 bt;
                    Quat br;
                    bool has = false;
                    for (const auto& q : b.keys) has |= q.frame == f - s;
                    if (!has && sc.boneDeltaAt(*o, n, (float)f, bt, br)) { ActionKey a; a.frame = f - s; a.t = bt; a.r = br; upsert(b.keys, a); }
                }
            }
            if (b.keys.empty()) b.keys.push_back(ActionKey());   // кость в этом клипе в позе покоя
            out.bones.push_back(b);
        }
    }
    // перемещение самого персонажа: относительно первого кадра, в его собственных осях
    if (!o->keys.empty() && !sc.activeParent(*o, (float)s)) {
        Vec3 t0, s0;
        const Quat q0 = sc.localPoseQ(*o, (float)s, t0, s0);
        std::set<int> frames{s, e};
        for (const TKey& k : o->keys) if (k.frame >= s && k.frame <= e) frames.insert(k.frame);
        bool moves = false;
        for (int f : frames) {
            Vec3 tf, sf;
            const Quat q = sc.localPoseQ(*o, (float)f, tf, sf);
            ActionKey k;
            k.frame = f - s;
            k.t = transformDir(fromQuat(quatConj(q0)), tf - t0);
            k.r = normalize(quatConj(q0) * q);
            for (const TKey& src : o->keys) if (src.frame == f) { k.ease = src.ease; std::copy(src.bz, src.bz + 4, k.bz); }
            if (!nearZero(k.t) || !identity(k.r)) moves = true;
            out.root.push_back(k);
        }
        if (!moves) out.root.clear();
    }
    sc.evaluate(back);
    return true;
}

// ---------------------------------------------------------------- зеркало
ActionPreset mirrorAction(const Model& m, const ActionPreset& src) {
    ActionPreset out = src;
    out.bones.clear();
    const size_t n = m.nodes.size();
    // мировые (в осях модели) повороты позы покоя
    std::vector<Quat> rest(n);
    std::vector<int> order(m.order.begin(), m.order.end());
    for (int i : order) {
        const int p = m.nodes[(size_t)i].parent;
        rest[(size_t)i] = p >= 0 ? normalize(rest[(size_t)p] * m.nodes[(size_t)i].r) : m.nodes[(size_t)i].r;
    }
    std::vector<const ActionBone*> of(n, nullptr);
    std::vector<int> twin(n);
    for (size_t i = 0; i < n; i++) {
        const std::string sw = swapSide(m.nodes[i].name);
        int j = (int)i;
        if (sw != m.nodes[i].name) for (size_t q = 0; q < n; q++) if (m.nodes[q].name == sw) { j = (int)q; break; }
        twin[i] = j;
    }
    std::set<int> frames;
    for (const ActionBone& b : src.bones) {
        const int i = findBone(m, b.name);
        if (i < 0) continue;
        of[(size_t)i] = &b;
        for (const auto& k : b.keys) frames.insert(k.frame);
    }
    std::map<int, std::vector<ActionKey>> res;
    for (int f : frames) {
        // поза источника
        std::vector<Quat> world(n), delta(n);
        std::vector<Vec3> tm(n);        // смещение кости в осях модели
        for (int i : order) {
            const int p = m.nodes[(size_t)i].parent;
            Quat local = m.nodes[(size_t)i].r;
            if (of[(size_t)i]) {
                const ActionKey k = sampleAction(of[(size_t)i]->keys, (float)f);
                local = normalize(k.r * local);
                tm[(size_t)i] = p >= 0 ? transformDir(fromQuat(rest[(size_t)p]), k.t) : k.t;
            }
            world[(size_t)i] = p >= 0 ? normalize(world[(size_t)p] * local) : local;
            delta[(size_t)i] = normalize(world[(size_t)i] * quatConj(rest[(size_t)i]));   // поворот относительно покоя
        }
        // отражённая поза: кость j получает отражённое движение своей пары
        std::vector<Quat> mw(n);
        for (int j : order) {
            const int i = twin[(size_t)j], p = m.nodes[(size_t)j].parent;
            const bool moved = of[(size_t)i] != nullptr;
            const Quat target = moved ? normalize(mirrorQuat(delta[(size_t)i]) * rest[(size_t)j])
                                      : (p >= 0 ? normalize(mw[(size_t)p] * m.nodes[(size_t)j].r) : m.nodes[(size_t)j].r);
            mw[(size_t)j] = target;
            if (!moved) continue;
            const Quat local = p >= 0 ? normalize(quatConj(mw[(size_t)p]) * target) : target;
            ActionKey k = sampleAction(of[(size_t)i]->keys, (float)f);
            k.frame = f;
            k.r = normalize(local * quatConj(m.nodes[(size_t)j].r));
            const Vec3 v(-tm[(size_t)i].x, tm[(size_t)i].y, tm[(size_t)i].z);
            k.t = p >= 0 ? transformDir(fromQuat(quatConj(rest[(size_t)p])), v) : v;
            res[j].push_back(k);
        }
    }
    for (auto& kv : res) out.bones.push_back({m.nodes[(size_t)kv.first].name, kv.second});
    for (ActionKey& k : out.root) { k.t.x = -k.t.x; k.r = mirrorQuat(k.r); }
    return out;
}

// ---------------------------------------------------------------- применение
bool applyAction(Scene& sc, int objId, int frame, const ActionPreset& preset, bool mirror, std::string& err) {
    Object* o = sc.find(objId);
    const Model* m = o ? modelOf(sc, *o) : nullptr;
    if (!m || sc.boneNodes(*o).empty()) { err = "Выберите персонажа со скелетом"; return false; }
    const ActionPreset a = mirror ? mirrorAction(*m, preset) : preset;
    std::vector<std::pair<int, const ActionBone*>> map;
    for (const ActionBone& b : a.bones) { const int i = findBone(*m, b.name); if (i >= 0 && !b.keys.empty()) map.push_back({i, &b}); }
    if (map.empty()) { err = "Скелет не совпадает: в пресете другие имена костей"; return false; }
    const float back = sc.frame();
    const int fps = std::max(1, sc.proj.fps), f0 = std::max(sc.proj.frameStart, frame);
    const double ratio = (double)fps / std::max(1, a.fps);
    auto at = [&](int rel) { return f0 + (int)std::lround(rel * ratio); };
    const int f1 = a.clip ? at(a.len) : f0;
    if (f1 > 20000) { err = "Не хватает места на шкале"; return false; }

    // куда класть клип, если на дорожке уже есть именованные клипы
    if (a.clip && !o->gameClips.empty()) {
        int inside = -1, limit = 20000, last = 0;
        bool hits = false;
        for (const auto& c : o->gameClips) {
            if (f0 >= c.start && f0 <= c.end) inside = c.id;
            if (c.start > f0) { limit = std::min(limit, c.start - 1); hits |= c.start <= f1; }
            last = std::max(last, c.end);
        }
        if (inside >= 0) {
            for (auto& c : o->gameClips) if (c.id == inside) c.end = std::max(c.end, std::min(f1, limit));
        } else if (!hits) {
            GameClip c; c.id = o->gameClipNext++; c.name = sc.uniqueClipName(*o, a.name); c.start = f0; c.end = std::max(f1, f0 + 1);
            o->gameClips.push_back(c);
            std::stable_sort(o->gameClips.begin(), o->gameClips.end(), [](const GameClip& x, const GameClip& y) { return x.start < y.start; });
        } else { err = "Клип не помещается перед следующим блоком: поставьте белую линию после него"; return false; }
    }

    Vec3 rt, rs;
    const Quat rq = sc.localPoseQ(*o, (float)f0, rt, rs);
    std::set<int> used{f0};
    for (const auto& pr : map) {
        BoneTrack& tr = trackOf(*o, pr.first);
        const bool fresh = tr.keys.empty();
        if (a.clip) eraseRange(tr.keys, f0, f1);
        if (fresh && f0 > sc.proj.frameStart) { BoneKey z; z.frame = sc.proj.frameStart; tr.keys.push_back(z); }   // поза не «протекает» назад
        for (const ActionKey& k : pr.second->keys) {
            BoneKey bk;
            bk.frame = a.clip ? at(k.frame) : f0; bk.t = k.t; bk.r = normalize(k.r); bk.ease = k.ease;
            std::copy(k.bz, k.bz + 4, bk.bz);
            upsert(tr.keys, bk);
            used.insert(bk.frame);
            if (!a.clip) break;
        }
    }
    if (a.clip && !a.root.empty() && !sc.activeParent(*o, (float)f0)) {
        const bool fresh = o->keys.empty();
        eraseRange(o->keys, f0, f1);
        auto put = [&](int f, const Vec3& t, const Quat& q, int ease, const float* bz) {
            TKey k;
            k.frame = f; k.t = t; k.s = rs; k.ease = ease;
            k.r = Scene::eulerFromMat(fromQuat(q));
            if (bz) std::copy(bz, bz + 4, k.bz);
            upsert(o->keys, k);
        };
        if (fresh && f0 > sc.proj.frameStart) put(sc.proj.frameStart, rt, rq, 1, nullptr);
        for (const ActionKey& k : a.root) put(at(k.frame), rt + transformDir(fromQuat(rq), k.t), normalize(rq * k.r), k.ease, k.bz);
    }
    sc.proj.frameEnd = std::max(sc.proj.frameEnd, f1);
    // включённый IK должен вести конечности туда же, куда их ставит пресет
    std::vector<size_t> on;
    for (size_t i = 0; i < o->ik.size(); i++) if (o->ik[i].enabled && o->ik[i].kind == 0) on.push_back(i);
    if (!on.empty()) {
        std::map<size_t, std::vector<IkKey>> fresh;
        for (size_t i : on) o->ik[i].enabled = false;
        for (int f : used) {
            sc.evaluate((float)f);
            o = sc.find(objId);
            for (size_t i : on) {
                IkKey k;
                k.frame = f;
                if (ikFromPose(sc, *o, o->ik[i], k.target, k.pole)) fresh[i].push_back(k);
            }
        }
        for (size_t i : on) {
            IkChain& c = o->ik[i];
            c.enabled = true;
            if (c.keys.empty() && f0 > sc.proj.frameStart) { IkKey z; z.frame = sc.proj.frameStart; z.target = c.target; z.pole = c.pole; c.keys.push_back(z); }
            eraseRange(c.keys, f0, f1);
            for (const IkKey& k : fresh[i]) upsert(c.keys, k);
        }
    }
    sc.evaluate(back);
    return true;
}

// ---------------------------------------------------------------- файл пресета
std::string writeAction(const ActionPreset& a) {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << "prismaction 1\nname " << a.name << "\ntype " << (a.clip ? "clip" : "pose") << "\nfps " << a.fps << "\nlen " << a.len << "\n";
    auto keys = [&](const std::vector<ActionKey>& v) {
        for (const ActionKey& k : v)
            s << "k " << k.frame << ' ' << k.t.x << ' ' << k.t.y << ' ' << k.t.z << ' ' << k.r.x << ' ' << k.r.y << ' ' << k.r.z << ' ' << k.r.w << ' ' << k.ease << ' '
              << k.bz[0] << ' ' << k.bz[1] << ' ' << k.bz[2] << ' ' << k.bz[3] << "\n";
    };
    for (const ActionBone& b : a.bones) { s << "bone " << b.name << "\n"; keys(b.keys); }
    if (!a.root.empty()) { s << "root\n"; keys(a.root); }
    return s.str();
}

bool readAction(const std::string& text, ActionPreset& out) {
    out = ActionPreset();
    std::istringstream s(text);
    std::string line;
    if (!std::getline(s, line) || line.rfind("prismaction", 0) != 0) return false;
    std::vector<ActionKey>* cur = nullptr;
    while (std::getline(s, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("name ", 0) == 0) out.name = line.substr(5);
        else if (line.rfind("type ", 0) == 0) out.clip = line.substr(5) == "clip";
        else if (line.rfind("fps ", 0) == 0) out.fps = std::max(1, std::atoi(line.c_str() + 4));
        else if (line.rfind("len ", 0) == 0) out.len = std::max(0, std::atoi(line.c_str() + 4));
        else if (line.rfind("bone ", 0) == 0) { out.bones.push_back({line.substr(5), {}}); cur = &out.bones.back().keys; }
        else if (line == "root") cur = &out.root;
        else if (line.rfind("k ", 0) == 0 && cur) {
            std::istringstream l(line.substr(2));
            l.imbue(std::locale::classic());
            ActionKey k;
            l >> k.frame >> k.t.x >> k.t.y >> k.t.z >> k.r.x >> k.r.y >> k.r.z >> k.r.w >> k.ease >> k.bz[0] >> k.bz[1] >> k.bz[2] >> k.bz[3];
            if (!l.fail()) cur->push_back(k);
        }
    }
    return !out.bones.empty();
}

// ---------------------------------------------------------------- следующий шот
void Scene::freezeForNextShot(int frame) {
    const float f = (float)frame;
    evaluate(f);
    const int len = std::max(1, proj.frameEnd - proj.frameStart);
    // сначала всё измеряем на исходной сцене, потом меняем
    struct Snap {
        Vec3 t, r, s;
        bool attached = false;
        ParentKey parent;
        std::vector<std::pair<int, BoneKey>> bones;
        std::vector<std::pair<int, TKey>> meshes;
        std::vector<IkKey> ik;
        std::vector<TexPathKey> tex;
    };
    std::vector<Snap> snaps(objects.size());
    for (size_t i = 0; i < objects.size(); i++) {
        Object& o = *objects[i];
        Snap& sn = snaps[i];
        if (const ParentKey* pk = activeParent(o, f)) {
            sn.attached = true;
            sn.parent = *pk;
            sn.parent.offset = offsetAt(o, pk, f);
            sn.parent.frame = 0;
            decomposeTRS(sn.parent.offset, sn.t, sn.r, sn.s);
        } else if (physWindow(o.phys.enabled, o.phys.start, o.phys.end, f) && o.phys.kind == 0) {
            decomposeTRS(o.world, sn.t, sn.r, sn.s);   // падающее тело: берём то место, где оно сейчас
        } else evalLocal(o, f, sn.t, sn.r, sn.s);
        if (const Model* m = modelOf(*this, o)) {
            std::vector<Vec3> t;
            std::vector<Quat> r;
            evaluatedDeltas(o, *m, t, r);
            std::set<int> nodes;
            for (int n : boneNodes(o)) nodes.insert(n);
            for (const BoneTrack& tr : o.boneTracks) nodes.insert(tr.node);
            if (!o.clipKeys.empty()) for (size_t n = 0; n < m->nodes.size(); n++) nodes.insert((int)n);
            for (int n : nodes) {
                if (n < 0 || n >= (int)t.size()) continue;
                if (nearZero(t[(size_t)n]) && identity(r[(size_t)n])) continue;
                BoneKey k;
                k.frame = 0; k.t = t[(size_t)n]; k.r = r[(size_t)n];
                sn.bones.push_back({n, k});
            }
            for (const MeshXf& x : o.meshXf) {
                if (x.keys.empty()) continue;
                TKey k = meshOffsetAt(o, x, f);
                k.frame = 0;
                sn.meshes.push_back({x.mesh, k});
            }
        }
        for (const IkChain& c : o.ik) {
            IkKey k;
            k.frame = 0;
            ikTargetsAt(c, f, k.target, k.pole);
            sn.ik.push_back(k);
        }
        std::set<int> targets;
        for (const TexPathKey& k : o.texPathKeys) targets.insert(k.mesh);
        for (int mi : targets) sn.tex.push_back({0, mi, o.texTargetPath(mi)});
    }
    // время мира
    if (!render.todKeys.empty()) { render.tod = render.todNow; render.todKeys.clear(); }
    if (!render.weatherKeys.empty()) { if (render.weather != 0) render.weatherAmount = render.weatherNow; render.weatherKeys.clear(); }
    auto shiftWindow = [&](bool& enabled, int& start, int& end) {
        if (!enabled) return;
        if (end > 0 && end <= frame) { enabled = false; return; }
        start = std::max(0, start - frame);
        if (end > 0) end -= frame;
    };
    for (size_t i = 0; i < objects.size(); i++) {
        Object& o = *objects[i];
        Snap& sn = snaps[i];
        const bool animated = !o.keys.empty() || !o.boneTracks.empty() || !o.clipKeys.empty() || o.phys.enabled || o.type == ObjType::Camera ||
                              (o.type == ObjType::Model && boneCount(o) > 0);
        o.t = sn.t; o.r = sn.r; o.s = sn.s;
        o.keys.clear();
        o.parents.clear();
        if (sn.attached) o.parents.push_back(sn.parent);
        else if (animated && o.type != ObjType::Effect) insertKeyRaw(o, 0, sn.t, sn.r, sn.s);
        o.boneTracks.clear();
        for (const auto& b : sn.bones) { BoneTrack tr; tr.node = b.first; tr.keys.push_back(b.second); o.boneTracks.push_back(tr); }
        o.clipKeys.clear();
        for (auto& x : o.meshXf) {
            x.keys.clear();
            x.bakedFrom = 0;
            for (const auto& mk : sn.meshes) if (mk.first == x.mesh) x.keys.push_back(mk.second);
            if (x.phys.enabled) x.phys.start = std::max(0, x.phys.start - frame);
        }
        for (size_t c = 0; c < o.ik.size() && c < sn.ik.size(); c++) {
            o.ik[c].target = sn.ik[c].target; o.ik[c].pole = sn.ik[c].pole;
            o.ik[c].keys.clear();
            if (o.ik[c].enabled) o.ik[c].keys.push_back(sn.ik[c]);
        }
        o.matKeys.clear();                       // значения уже лежат в самих полях материала
        o.texPathKeys = sn.tex;
        if (!o.texKeys.empty()) o.texKeys = {TexKey{0, o.texNow}};
        if (!o.visKeys.empty()) {
            const VisKey* vk = nullptr;
            for (auto& k : o.visKeys) if (k.frame <= f && (!vk || k.frame >= vk->frame)) vk = &k;
            if (vk) o.visible = vk->visible;
            o.visKeys.clear();
        }
        if (!o.bloodKeys.empty()) { o.blood.progress = o.bloodNow; o.bloodKeys.clear(); }
        if (!o.fovKeys.empty()) { o.fovDeg = o.fovNow; o.fovKeys.clear(); }
        if (!o.lbKeys.empty()) { const float v = o.lbNow; o.lbKeys = {ScalarKey{0, v, 1}}; }
        o.gameClips.clear();
        o.gameClipNext = 1;
        shiftWindow(o.phys.enabled, o.phys.start, o.phys.end);
        shiftWindow(o.rag.enabled, o.rag.start, o.rag.end);
        shiftWindow(o.sec.enabled, o.sec.start, o.sec.end);
        shiftWindow(o.cloth.enabled, o.cloth.start, o.cloth.end);
        if (!o.video.path.empty()) o.video.start -= frame;
        if (o.type == ObjType::Effect) {
            const bool breaks = o.fx == FxKind::Glass || o.fx == FxKind::Break;
            const bool once = breaks || o.fx == FxKind::Explosion || o.fx == FxKind::Shockwave;
            if (breaks && o.fxStart < frame && o.visible) {   // уже разбитое остаётся разбитым
                if (Object* tg = find(o.fxTarget)) { tg->visible = false; tg->visKeys.clear(); }
                o.visible = false;
            } else if (o.fxEnd < frame || (once && o.fxStart < frame)) o.visible = false;   // отыгравший эффект не повторяется
            o.fxStart = std::max(0, o.fxStart - frame);
            o.fxEnd = std::max(o.fxStart, o.fxEnd - frame);
        }
    }
    // клипы на шкале: эффекты камеры и звуки прошлого шота убираются, зацикленный фон остаётся
    render.fxClips.clear();
    sounds.erase(std::remove_if(sounds.begin(), sounds.end(), [](const SoundClip& c) { return !c.loop; }), sounds.end());
    for (auto& c : sounds) c.start = 0;
    proj.frameStart = 0;
    proj.frameEnd = len;
    undo_.clear();
    redo_.clear();
    resetEffects();
    evaluate(0.f);
}

}  // namespace eng
