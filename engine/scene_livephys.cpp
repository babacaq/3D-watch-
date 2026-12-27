// Физика отдельного меша «вживую»: один шаг за кадр отрисовки, только во время Play.
// Столкновения - только коробки (AABB); треугольники мешей не перебираются.
#include <algorithm>
#include <cmath>

#include "scene.h"

namespace eng {

void meshBodyStep(MeshBody& b, const MeshPhys& p, float h) {
    if (b.rest || h <= 0.f) return;
    const float bnc = clampf(p.bounce, 0.f, 0.95f), fr = clampf(p.friction, 0.f, 2.f);
    const float prevBottom = b.pos.y - b.half.y;
    b.vel.y -= 9.81f * h;
    b.pos = b.pos + b.vel * h;
    b.rot = b.rot + b.spin * h;
    bool ground = false;
    auto land = [&]() {
        if (b.vel.y < 0.f) b.vel.y = std::fabs(b.vel.y) * bnc < 0.4f ? 0.f : -b.vel.y * bnc;
        const float k = std::max(0.f, 1.f - fr * 4.f * h);
        b.vel.x *= k; b.vel.z *= k;
        ground = true;
    };
    for (const auto& bx : b.obst) {
        const Vec3 lo = bx.first - b.half, hi = bx.second + b.half;
        if (b.pos.x <= lo.x || b.pos.x >= hi.x || b.pos.z <= lo.z || b.pos.z >= hi.z) continue;
        // быстрое падение сквозь тонкую крышку: был выше, стал ниже - встаёт на неё
        if (b.vel.y < 0.f && prevBottom >= bx.second.y - 1e-4f && b.pos.y - b.half.y < bx.second.y) { b.pos.y = hi.y; land(); continue; }
        if (b.pos.y <= lo.y || b.pos.y >= hi.y) continue;
        const float d[6] = {b.pos.x - lo.x, hi.x - b.pos.x, b.pos.y - lo.y, hi.y - b.pos.y, b.pos.z - lo.z, hi.z - b.pos.z};
        int a = 0;
        for (int i = 1; i < 6; i++) if (d[i] < d[a]) a = i;
        if (a == 3) { b.pos.y = hi.y; land(); }
        else if (a == 2) { b.pos.y = lo.y; if (b.vel.y > 0.f) b.vel.y = -b.vel.y * bnc; }
        else if (a == 0) { b.pos.x = lo.x; if (b.vel.x > 0.f) b.vel.x = -b.vel.x * bnc; }
        else if (a == 1) { b.pos.x = hi.x; if (b.vel.x < 0.f) b.vel.x = -b.vel.x * bnc; }
        else if (a == 4) { b.pos.z = lo.z; if (b.vel.z > 0.f) b.vel.z = -b.vel.z * bnc; }
        else { b.pos.z = hi.z; if (b.vel.z < 0.f) b.vel.z = -b.vel.z * bnc; }
    }
    if (b.pos.y - b.half.y < 0.f) { b.pos.y = b.half.y; land(); }   // пол Y = 0
    if (p.shape == 1 && ground) { const float r = std::max(0.02f, b.half.y); b.spin = {b.vel.z / r, 0.f, -b.vel.x / r}; }
    else if (ground) b.spin = b.spin * std::max(0.f, 1.f - 6.f * h);
    if (ground && length(b.vel) < 0.04f) { b.vel = Vec3(); b.spin = Vec3(); b.rest = true; }
}

// коробки других видимых объектов; те, внутри которых меш уже находится, пропускаются (иначе его вытолкнуло бы рывком)
std::vector<std::pair<Vec3, Vec3>> Scene::meshObstacles(int objId, const Vec3& pos, const Vec3& half) const {
    std::vector<std::pair<Vec3, Vec3>> out;
    for (const auto& op : objects) {
        const Object& q = *op;
        if (q.id == objId || q.type != ObjType::Model || !q.visibleNow) continue;
        Vec3 lo, hi;
        if (!localBox(q, lo, hi)) continue;
        const Mat4 M = q.world * q.fit;
        Vec3 a(1e30f, 1e30f, 1e30f), b(-1e30f, -1e30f, -1e30f);
        for (int i = 0; i < 8; i++) {
            const Vec3 w = transformPoint(M, {(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z});
            a = {std::min(a.x, w.x), std::min(a.y, w.y), std::min(a.z, w.z)};
            b = {std::max(b.x, w.x), std::max(b.y, w.y), std::max(b.z, w.z)};
        }
        const float e = 0.01f;
        if (pos.x + half.x > a.x + e && pos.x - half.x < b.x - e && pos.y + half.y > a.y + e && pos.y - half.y < b.y - e && pos.z + half.z > a.z + e && pos.z - half.z < b.z - e) continue;
        out.push_back({a, b});
    }
    return out;
}

const MeshBody* Scene::meshBodyOf(int objId, int mi) const {
    for (const MeshBody& b : live_) if (b.obj == objId && b.mesh == mi) return &b;
    return nullptr;
}

static void boxOf(const Vec3& lo, const Vec3& hi, Vec3& c, Vec3& half) {
    c = (lo + hi) * 0.5f;
    half = (hi - lo) * 0.5f;
    half = {std::max(half.x, kMeshMinHalf), std::max(half.y, kMeshMinHalf), std::max(half.z, kMeshMinHalf)};
}

void Scene::initMeshBody(int objId, int mi) {
    resetMeshBody(objId, mi);
    Object* o = find(objId);
    Vec3 lo, hi;
    if (!o || !meshBounds(*o, mi, lo, hi)) return;
    MeshBody b;
    b.obj = objId; b.mesh = mi;
    boxOf(lo, hi, b.pos, b.half);
    live_.push_back(b);
}

void Scene::resetMeshBody(int objId, int mi) {
    const size_t n = live_.size();
    live_.erase(std::remove_if(live_.begin(), live_.end(), [&](const MeshBody& b) { return b.obj == objId && b.mesh == mi; }), live_.end());
    if (n != live_.size())
        if (Object* o = find(objId)) updateMeshMatrices(*o, frame_);
}

void Scene::resetLivePhysics() {
    if (live_.empty()) return;
    live_.clear();
    for (auto& o : objects) if (!o->meshXf.empty()) updateMeshMatrices(*o, frame_);
}

void Scene::stepLivePhysics(float frame, float dt) {
    dt = std::min(dt, 0.033f);
    // мёртвые тела: объект удалён, физика выключена или запечена
    for (size_t i = live_.size(); i-- > 0;) {
        Object* o = find(live_[i].obj);
        const MeshXf* x = o ? meshXfOf(*o, live_[i].mesh) : nullptr;
        if (!x || !x->phys.enabled || x->bakedFrom > 0) {
            live_.erase(live_.begin() + (long)i);
            if (o) updateMeshMatrices(*o, frame_);
        } else if (frame < live_[i].lastFrame - 1.01f) {   // перемотали назад: меш возвращается
            live_[i].released = false; live_[i].rest = false; live_[i].hasPrev = false; live_[i].lastFrame = -1e9f;
            updateMeshMatrices(*o, frame_);
        }
    }
    if (dt <= 0.f) return;
    for (auto& op : objects) {
        Object& o = *op;
        if (o.type != ObjType::Model) continue;
        bool moved = false;
        for (const MeshXf& x : o.meshXf) {
            if (!x.phys.enabled || x.bakedFrom > 0) continue;
            MeshBody* b = nullptr;
            for (MeshBody& q : live_) if (q.obj == o.id && q.mesh == x.mesh) b = &q;
            if (!b) { MeshBody nb; nb.obj = o.id; nb.mesh = x.mesh; live_.push_back(nb); b = &live_.back(); }
            b->lastFrame = frame;
            const int start = std::max(proj.frameStart, x.phys.start);
            const TKey k = meshPoseAt(&x, frame);
            if (frame < (float)start) {   // ещё на анимации: запоминаем движение, чтобы подхватить скорость
                if (b->released) { b->released = false; b->rest = false; moved = true; }
                Vec3 c;
                if (meshPivot(o, x.mesh, c)) { b->prev = c + k.t; b->prevDt = dt; b->hasPrev = true; }
                continue;
            }
            if (!b->released) {
                Vec3 lo, hi;
                if (!meshBounds(o, x.mesh, lo, hi)) continue;
                Vec3 c, half;
                boxOf(lo, hi, c, half);
                b->pos = c + k.t;
                b->scale = k.s;
                b->half = {half.x * std::fabs(k.s.x), half.y * std::fabs(k.s.y), half.z * std::fabs(k.s.z)};
                if (x.phys.shape == 1) { const float r = std::max(b->half.x, std::max(b->half.y, b->half.z)) * 0.8f; b->half = {r, r, r}; }
                b->half = {std::max(b->half.x, kMeshMinHalf), std::max(b->half.y, kMeshMinHalf), std::max(b->half.z, kMeshMinHalf)};
                b->vel = x.phys.vel;
                if (x.phys.inherit && b->hasPrev && b->prevDt > 1e-4f) {
                    Vec3 v = (b->pos - b->prev) * (1.f / b->prevDt);
                    if (length(v) < 40.f) b->vel = b->vel + v;
                }
                b->rot = k.r; b->spin = Vec3(); b->rest = false; b->released = true; b->startFrame = start;
                b->obst = x.phys.collide ? meshObstacles(o.id, b->pos, b->half) : std::vector<std::pair<Vec3, Vec3>>();
            }
            meshBodyStep(*b, x.phys, dt);
            moved = true;
        }
        if (moved) updateMeshMatrices(o, frame_);
    }
}

}  // namespace eng
