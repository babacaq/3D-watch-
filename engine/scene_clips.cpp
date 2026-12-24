// Именованные игровые клипы (Idle, Run, Attack...) на дорожке персонажа. Ключи внутри блока принадлежат его клипу;
// при экспорте в GLB каждый блок уходит отдельной анимацией, начинающейся с 0 с.
#include <algorithm>
#include <cmath>

#include "scene.h"

namespace eng {

namespace {

constexpr int kMaxFrame = 20000;

template <class K>
void sortUnique(std::vector<K>& v) {
    std::stable_sort(v.begin(), v.end(), [](const K& a, const K& b) { return a.frame < b.frame; });
    std::vector<K> out;
    out.reserve(v.size());
    for (auto& k : v) { if (!out.empty() && out.back().frame == k.frame) out.back() = k; else out.push_back(k); }
    v.swap(out);
}

// все дорожки ключей объекта; strict - дорожки движения (их «чужие» ключи на месте назначения удаляются),
// остальные (прицепление, видимость) - события, их не стираем
template <class Fn>
void forEachTrack(Object& o, Fn fn) {
    fn(o.keys, true);
    for (auto& t : o.boneTracks) fn(t.keys, true);
    for (auto& c : o.ik) fn(c.keys, true);
    for (auto& m : o.meshXf) fn(m.keys, true);
    fn(o.matKeys, true);
    fn(o.texPathKeys, false);
    fn(o.texKeys, true);
    fn(o.clipKeys, true);
    fn(o.bloodKeys, true);
    fn(o.fovKeys, true);
    fn(o.lbKeys, true);
    fn(o.parents, false);
    fn(o.visKeys, false);
}

// Переносит (и растягивает) всё, что лежит в [s, e], в [ns, ne]
void remapRange(Object& o, int s, int e, int ns, int ne) {
    const double k = e > s ? (double)(ne - ns) / (double)(e - s) : 1.0;
    forEachTrack(o, [&](auto& v, bool strict) {
        using K = typename std::decay<decltype(v)>::type::value_type;
        std::vector<K> moved, rest;
        for (auto& key : v) {
            if (key.frame >= s && key.frame <= e) { K c = key; c.frame = ns + (int)std::lround((key.frame - s) * k); moved.push_back(c); }
            else rest.push_back(key);
        }
        if (moved.empty()) return;
        if (strict) rest.erase(std::remove_if(rest.begin(), rest.end(), [&](const K& x) { return x.frame >= ns && x.frame <= ne; }), rest.end());
        rest.insert(rest.end(), moved.begin(), moved.end());
        std::stable_sort(rest.begin(), rest.end(), [](const K& a, const K& b) { return a.frame < b.frame; });
        if (strict) sortUnique(rest);
        v.swap(rest);
    });
    for (auto& m : o.meshXf) if (m.bakedFrom >= s && m.bakedFrom <= e) m.bakedFrom = ns + (int)std::lround((m.bakedFrom - s) * k);
}

template <class K>
bool hasFrame(const std::vector<K>& v, int f) {
    for (const auto& k : v) if (k.frame == f) return true;
    return false;
}

GameClip* clipById(Object& o, int clip) {
    for (auto& c : o.gameClips) if (c.id == clip) return &c;
    return nullptr;
}

void sortClips(Object& o) {
    std::stable_sort(o.gameClips.begin(), o.gameClips.end(), [](const GameClip& a, const GameClip& b) { return a.start < b.start; });
}

}  // namespace

bool Scene::isCharacter(const Object& o) const { return o.type == ObjType::Model && boneCount(o) > 0; }

bool Scene::keySpan(const Object& o, int& s, int& e) const {
    s = 1 << 30; e = -(1 << 30);
    auto add = [&](int f) { s = std::min(s, f); e = std::max(e, f); };
    for (const auto& k : o.keys) add(k.frame);
    for (const auto& t : o.boneTracks) for (const auto& k : t.keys) add(k.frame);
    for (const auto& c : o.ik) for (const auto& k : c.keys) add(k.frame);
    for (const auto& m : o.meshXf) for (const auto& k : m.keys) add(k.frame);
    for (const auto& k : o.matKeys) add(k.frame);
    for (const auto& k : o.texPathKeys) add(k.frame);
    return s <= e;
}

std::string Scene::uniqueClipName(const Object& o, const std::string& want, int skipId) const {
    auto taken = [&](const std::string& n) {
        for (const auto& c : o.gameClips) if (c.id != skipId && c.name == n) return true;
        return false;
    };
    if (want.empty()) {
        for (int i = 1;; i++) { const std::string n = "Clip_" + std::to_string(i); if (!taken(n)) return n; }
    }
    if (!taken(want)) return want;
    for (int i = 2;; i++) { const std::string n = want + "_" + std::to_string(i); if (!taken(n)) return n; }
}

// ключи на обоих краях клипа: соседние клипы перестают влиять на его позы
void Scene::sealClip(Object& o, const GameClip& c) {
    for (const int f : {c.start, c.end}) {
        for (auto& tr : o.boneTracks) {
            if (hasFrame(tr.keys, f)) continue;
            BoneKey k; k.frame = f;
            if (!boneDeltaAt(o, tr.node, (float)f, k.t, k.r)) { k.t = Vec3(); k.r = Quat(); }
            tr.keys.push_back(k);
            sortUnique(tr.keys);
        }
        if (!o.keys.empty() && !hasFrame(o.keys, f)) {
            Vec3 t, r, s;
            evalLocal(o, (float)f, t, r, s);
            insertKeyRaw(o, f, t, r, s);
        }
        for (auto& ch : o.ik) {
            if (ch.keys.empty() || hasFrame(ch.keys, f)) continue;
            IkKey k; k.frame = f;
            ikTargetsAt(ch, (float)f, k.target, k.pole);
            ch.keys.push_back(k);
            sortUnique(ch.keys);
        }
    }
}

int Scene::addGameClip(int id, int cursor, const std::string& name) {
    Object* o = find(id);
    if (!o) return -1;
    const int fps = std::max(1, proj.fps), len = 2 * fps, gap = std::max(1, fps / 4);
    int s = 0, e = 0;
    if (o->gameClips.empty() && keySpan(*o, s, e)) {   // то, что уже есть на дорожке, становится первым клипом
        GameClip c; c.id = o->gameClipNext++; c.name = uniqueClipName(*o, ""); c.start = s; c.end = e > s ? e : s + fps;
        o->gameClips.push_back(c);
        sealClip(*o, c);
    }
    int start = std::max(proj.frameStart, cursor);
    if (!o->gameClips.empty()) {
        int last = 0;
        for (const auto& c : o->gameClips) last = std::max(last, c.end);
        start = last + 1 + gap;
    }
    const int end = start + len;
    if (end > kMaxFrame) return -1;
    // поза под курсором переносится в начало нового клипа
    std::vector<BoneKey> pose(o->boneTracks.size());
    for (size_t i = 0; i < o->boneTracks.size(); i++)
        if (!boneDeltaAt(*o, o->boneTracks[i].node, (float)cursor, pose[i].t, pose[i].r)) { pose[i].t = Vec3(); pose[i].r = Quat(); }
    Vec3 t, r, sc;
    evalLocal(*o, (float)cursor, t, r, sc);
    std::vector<IkKey> ikPose(o->ik.size());
    for (size_t i = 0; i < o->ik.size(); i++) ikTargetsAt(o->ik[i], (float)cursor, ikPose[i].target, ikPose[i].pole);
    proj.frameEnd = std::max(proj.frameEnd, end);
    GameClip c; c.id = o->gameClipNext++; c.name = uniqueClipName(*o, name); c.start = start; c.end = end;
    o->gameClips.push_back(c);
    sortClips(*o);
    for (const int f : {start, end}) {
        for (size_t i = 0; i < o->boneTracks.size(); i++) {
            BoneKey k = pose[i]; k.frame = f;
            o->boneTracks[i].keys.push_back(k);
            sortUnique(o->boneTracks[i].keys);
        }
        insertKeyRaw(*o, f, t, r, sc);
        for (size_t i = 0; i < o->ik.size(); i++) {
            if (o->ik[i].keys.empty()) continue;
            IkKey k = ikPose[i]; k.frame = f;
            o->ik[i].keys.push_back(k);
            sortUnique(o->ik[i].keys);
        }
    }
    evaluate(frame_);
    return c.id;
}

bool Scene::renameGameClip(int id, int clip, const std::string& name) {
    Object* o = find(id);
    GameClip* c = o ? clipById(*o, clip) : nullptr;
    if (!c || name.empty()) return false;
    c->name = uniqueClipName(*o, name, clip);
    return true;
}

int Scene::nameSingleClip(int id, const std::string& name) {
    Object* o = find(id);
    int s = 0, e = 0;
    if (!o || !o->gameClips.empty() || !keySpan(*o, s, e)) return -1;
    GameClip c; c.id = o->gameClipNext++; c.name = uniqueClipName(*o, name); c.start = s; c.end = e > s ? e : s + std::max(1, proj.fps);
    o->gameClips.push_back(c);
    sealClip(*o, c);
    evaluate(frame_);
    return c.id;
}

bool Scene::moveGameClip(int id, int clip, int newStart) {
    Object* o = find(id);
    GameClip* c = o ? clipById(*o, clip) : nullptr;
    if (!c) return false;
    const int len = c->end - c->start, lo = std::min(proj.frameStart, c->start);
    auto free = [&](int s) {
        if (s < lo || s + len > kMaxFrame) return false;
        for (const auto& q : o->gameClips) if (q.id != clip && s <= q.end && s + len >= q.start) return false;
        return true;
    };
    // ближайшее к пальцу свободное место: блоки не накладываются, но перепрыгивать через соседей можно
    std::vector<int> cand{std::max(lo, std::min(newStart, kMaxFrame - len))};
    for (const auto& q : o->gameClips) if (q.id != clip) { cand.push_back(q.start - len - 1); cand.push_back(q.end + 1); }
    int best = c->start, bd = 1 << 30;
    for (int s : cand) if (free(s) && std::abs(s - newStart) < bd) { bd = std::abs(s - newStart); best = s; }
    if (best == c->start) return false;
    const int s0 = c->start, e0 = c->end;
    c->start = best; c->end = best + len;
    remapRange(*o, s0, e0, best, best + len);
    proj.frameEnd = std::max(proj.frameEnd, best + len);
    sortClips(*o);
    evaluate(frame_);
    return true;
}

bool Scene::retimeGameClip(int id, int clip, int ns, int ne) {
    Object* o = find(id);
    GameClip* c = o ? clipById(*o, clip) : nullptr;
    if (!c) return false;
    int lo = std::min(proj.frameStart, c->start), hi = kMaxFrame;
    for (const auto& q : o->gameClips) {
        if (q.id == clip) continue;
        if (q.end < c->start) lo = std::max(lo, q.end + 1);
        if (q.start > c->end) hi = std::min(hi, q.start - 1);
    }
    ns = std::max(lo, std::min(ns, hi - 1));
    ne = std::min(hi, std::max(ne, ns + 1));
    if (ns == c->start && ne == c->end) return false;
    const int s0 = c->start, e0 = c->end;
    c->start = ns; c->end = ne;
    remapRange(*o, s0, e0, ns, ne);
    proj.frameEnd = std::max(proj.frameEnd, ne);
    evaluate(frame_);
    return true;
}

bool Scene::removeGameClip(int id, int clip) {
    Object* o = find(id);
    GameClip* c = o ? clipById(*o, clip) : nullptr;
    if (!c) return false;
    const int s = c->start, e = c->end;
    forEachTrack(*o, [&](auto& v, bool strict) {
        if (!strict) return;
        using K = typename std::decay<decltype(v)>::type::value_type;
        v.erase(std::remove_if(v.begin(), v.end(), [&](const K& k) { return k.frame >= s && k.frame <= e; }), v.end());
    });
    o->boneTracks.erase(std::remove_if(o->boneTracks.begin(), o->boneTracks.end(), [](const BoneTrack& t) { return t.keys.empty(); }), o->boneTracks.end());
    o->gameClips.erase(std::remove_if(o->gameClips.begin(), o->gameClips.end(), [clip](const GameClip& q) { return q.id == clip; }), o->gameClips.end());
    evaluate(frame_);
    return true;
}

int Scene::duplicateGameClip(int id, int clip) {
    Object* o = find(id);
    GameClip* src = o ? clipById(*o, clip) : nullptr;
    if (!src) return -1;
    const int s = src->start, e = src->end, gap = std::max(1, std::max(1, proj.fps) / 4);
    int last = 0;
    for (const auto& c : o->gameClips) last = std::max(last, c.end);
    const int ns = last + 1 + gap, ne = ns + (e - s);
    if (ne > kMaxFrame) return -1;
    GameClip c; c.id = o->gameClipNext++; c.name = uniqueClipName(*o, src->name); c.start = ns; c.end = ne;
    forEachTrack(*o, [&](auto& v, bool strict) {
        if (!strict) return;
        using K = typename std::decay<decltype(v)>::type::value_type;
        std::vector<K> add;
        for (const auto& k : v) if (k.frame >= s && k.frame <= e) { K q = k; q.frame = ns + (k.frame - s); add.push_back(q); }
        v.insert(v.end(), add.begin(), add.end());
        sortUnique(v);
    });
    o->gameClips.push_back(c);
    proj.frameEnd = std::max(proj.frameEnd, ne);
    sortClips(*o);
    evaluate(frame_);
    return c.id;
}

ObjKeys Scene::snapshotKeys(int id) const {
    ObjKeys k;
    const Object* o = find(id);
    if (!o) return k;
    k.valid = true;
    k.keys = o->keys; k.boneTracks = o->boneTracks; k.ik = o->ik; k.meshXf = o->meshXf; k.matKeys = o->matKeys;
    k.texPathKeys = o->texPathKeys; k.texKeys = o->texKeys; k.clipKeys = o->clipKeys; k.bloodKeys = o->bloodKeys;
    k.fovKeys = o->fovKeys; k.lbKeys = o->lbKeys; k.parents = o->parents; k.visKeys = o->visKeys;
    k.gameClips = o->gameClips; k.frameEnd = proj.frameEnd;
    return k;
}

void Scene::restoreKeys(int id, const ObjKeys& k) {
    Object* o = find(id);
    if (!o || !k.valid) return;
    o->keys = k.keys; o->boneTracks = k.boneTracks; o->ik = k.ik; o->meshXf = k.meshXf; o->matKeys = k.matKeys;
    o->texPathKeys = k.texPathKeys; o->texKeys = k.texKeys; o->clipKeys = k.clipKeys; o->bloodKeys = k.bloodKeys;
    o->fovKeys = k.fovKeys; o->lbKeys = k.lbKeys; o->parents = k.parents; o->visKeys = k.visKeys;
    o->gameClips = k.gameClips; proj.frameEnd = k.frameEnd;
}

}  // namespace eng
