#include "scene.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "geometry.h"
#include "json.h"
#include "physics.h"
#include "ui.h"

namespace eng {

// ============================================================ утилиты
Vec3 Scene::eulerFromMat(const Mat4& m) {
    // R = Rz(c) * Ry(b) * Rx(a)
    float r20 = m.at(2, 0), r21 = m.at(2, 1), r22 = m.at(2, 2), r10 = m.at(1, 0), r00 = m.at(0, 0);
    float b = -std::asin(clampf(r20, -1.f, 1.f));
    float a, c;
    if (std::fabs(r20) < 0.99999f) {
        a = std::atan2(r21, r22);
        c = std::atan2(r10, r00);
    } else {  // кардан
        a = std::atan2(-m.at(1, 2), m.at(1, 1));
        c = 0;
    }
    return {a, b, c};
}

static Mat4 rotationOnly(const Mat4& w, Vec3* scaleOut) {
    Vec3 c0{w.m[0], w.m[1], w.m[2]}, c1{w.m[4], w.m[5], w.m[6]}, c2{w.m[8], w.m[9], w.m[10]};
    Vec3 s{length(c0), length(c1), length(c2)};
    if (dot(cross(c0, c1), c2) < 0) s.x = -s.x;
    Mat4 r;
    Vec3 n0 = s.x != 0 ? c0 * (1.f / s.x) : Vec3(1, 0, 0), n1 = s.y != 0 ? c1 * (1.f / s.y) : Vec3(0, 1, 0),
         n2 = s.z != 0 ? c2 * (1.f / s.z) : Vec3(0, 0, 1);
    r.m[0] = n0.x; r.m[1] = n0.y; r.m[2] = n0.z;
    r.m[4] = n1.x; r.m[5] = n1.y; r.m[6] = n1.z;
    r.m[8] = n2.x; r.m[9] = n2.y; r.m[10] = n2.z;
    if (scaleOut) *scaleOut = s;
    return r;
}

void decomposeTRS(const Mat4& w, Vec3& t, Vec3& r, Vec3& s) {
    t = {w.m[12], w.m[13], w.m[14]};
    Mat4 R = rotationOnly(w, &s);
    r = Scene::eulerFromMat(R);
}

// Смещение предмета относительно точки прицепления в кадре f: между двумя ключами прицепления
// к одному и тому же родителю смещение плавно переходит от первого ко второму (анимация предмета в руке).
Mat4 offsetAt(const Object& o, const ParentKey* pk, float f) {
    const ParentKey* nx = nullptr;
    for (auto& k : o.parents) if (k.frame > pk->frame && (!nx || k.frame < nx->frame)) nx = &k;
    if (!nx || nx->parent != pk->parent || nx->node != pk->node || f <= (float)pk->frame) return pk->offset;
    float t = clampf((f - (float)pk->frame) / (float)(nx->frame - pk->frame), 0.f, 1.f);
    Vec3 t0, s0, t1, s1;
    Quat q0, q1;
    decompose(pk->offset, t0, q0, s0);
    decompose(nx->offset, t1, q1, s1);
    return trs(t0 + (t1 - t0) * t, slerp(q0, q1, t), s0 + (s1 - s0) * t);
}

// анимирован ли предмет на родителе: СОСЕДНИЙ по времени ключ - с тем же родителем и костью
// (перехват «правая - левая - правая» анимацией смещения не считается)
static bool offsetAnimated(const Object& o, const ParentKey* pk) {
    const ParentKey *prev = nullptr, *next = nullptr;
    for (auto& k : o.parents) {
        if (k.frame < pk->frame && (!prev || k.frame > prev->frame)) prev = &k;
        if (k.frame > pk->frame && (!next || k.frame < next->frame)) next = &k;
    }
    auto same = [&](const ParentKey* k) { return k && k->parent == pk->parent && k->node == pk->node; };
    return same(prev) || same(next);
}

static void aimObject(Object& o, Vec3 pos, Vec3 zAxis) {
    Vec3 z = normalize(zAxis), up = std::fabs(z.y) > 0.99f ? Vec3(1, 0, 0) : Vec3(0, 1, 0);
    Vec3 x = normalize(cross(up, z)), y = cross(z, x);
    Mat4 R;
    R.m[0] = x.x; R.m[1] = x.y; R.m[2] = x.z;
    R.m[4] = y.x; R.m[5] = y.y; R.m[6] = y.z;
    R.m[8] = z.x; R.m[9] = z.y; R.m[10] = z.z;
    o.t = pos;
    o.r = Scene::eulerFromMat(R);
}

Object* Scene::find(int id) {
    for (auto& o : objects) if (o->id == id) return o.get();
    return nullptr;
}
const Object* Scene::find(int id) const {
    for (auto& o : objects) if (o->id == id) return o.get();
    return nullptr;
}
int Scene::indexOf(int id) const {
    for (size_t i = 0; i < objects.size(); i++) if (objects[i]->id == id) return (int)i;
    return -1;
}

std::string Scene::uniqueName(const std::string& base) const {
    auto exists = [&](const std::string& n) { for (auto& o : objects) if (o->name == n) return true; return false; };
    if (!exists(base)) return base;
    for (int i = 1; i < 10000; i++) {
        char b[16];
        std::snprintf(b, sizeof b, ".%03d", i);
        if (!exists(base + b)) return base + b;
    }
    return base;
}

// ============================================================ создание
Scene::Scene() { initDefault(); }

void Scene::clear() {
    live_.clear();
    objects.clear();
    models.clear();
    selected = -1;
    activeCamera = -1;
    nextId_ = 1;
    undo_.clear();
    redo_.clear();
    proj = ProjectSettings();
    render = RenderSettings();
    sounds.clear();
    reverb = ReverbSettings();
    masterVolume = 1.f;
    nextSoundId_ = 1;
    name = "Untitled";
    resetEffects();
    frame_ = 1.f;
    initDefault();
}

void Scene::initDefault() {
    int sun = addLight(LightKind::Sun);
    Object* s = find(sun);
    s->name = "Солнце";
    s->energy = 4.f;
    aimObject(*s, {4, 8, 4}, {0.45f, 0.8f, 0.4f});
    int cam = addCamera();
    Object* c = find(cam);
    Vec3 eye{3.4f, 1.9f, 5.2f}, target{0, 0.9f, 0};
    aimObject(*c, eye, eye - target);
    selected = -1;
    evaluate(1.f);
}

int Scene::addModel(std::unique_ptr<Model> m, const std::string& source, const std::string& nm) {
    if (!m) return -1;
    Object* o = new Object();
    o->id = nextId_++;
    o->type = ObjType::Model;
    o->name = uniqueName(nm.empty() ? "Модель" : nm);
    ModelEntry e;
    Vec3 size = m->bmax - m->bmin;
    float mx = std::max({size.x, size.y, size.z, 1e-4f});
    float sc = 2.0f / mx;
    Vec3 c = m->center();
    bool prim = source.rfind("prim:", 0) == 0;
    o->fit = prim ? Mat4() : trs(Vec3(-sc * c.x, -sc * m->bmin.y, -sc * c.z), Quat(), Vec3(sc, sc, sc));
    if (!m->clips.empty()) {
        ClipKey k;
        k.frame = proj.frameStart; k.clip = 0; k.loop = true;
        o->clipKeys.push_back(k);
    }
    e.model = std::move(m);
    e.source = source;
    models.push_back(std::move(e));
    o->model = (int)models.size() - 1;
    int nModel = 0;
    for (auto& ob : objects) if (ob->type == ObjType::Model) nModel++;
    o->t = {1.6f * nModel * (nModel % 2 ? 1 : -1) * 0.5f * ((nModel + 1) / 2), 0, 0};
    if (nModel == 0) o->t = {0, 0, 0};
    int id = o->id;
    objects.emplace_back(o);
    selected = id;
    evaluate(frame_);
    return id;
}

std::unique_ptr<Model> Scene::primitiveModel(const std::string& kindIn, std::string* titleOut) {
    std::string kind = kindIn.rfind("prim:", 0) == 0 ? kindIn.substr(5) : kindIn;
    auto m = std::make_unique<Model>();
    MeshData md;
    Color white(1, 1, 1, 1);
    std::string title = "Куб";
    if (kind == "tv" || kind == "screen") return makeVideoScreenModel(kind == "tv", titleOut);
    if (kind == "r6") { if (titleOut) *titleOut = "Персонаж R6"; return makeR6Model(); }
    if (kind.rfind("text:", 0) == 0 && kind.size() >= 12 && kind[11] == ':') {  // text:RRGGBB:строка
        uint32_t rgb = (uint32_t)std::strtoul(kind.substr(5, 6).c_str(), nullptr, 16);
        std::string txt = kind.substr(12);
        std::vector<uint8_t> px;
        int tw = 0, th = 0;
        if (!renderTextImage(txt, 2, rgb, px, tw, th)) { px.assign(16, 255); tw = th = 2; }
        float hgt = 0.5f, wid = hgt * (float)tw / (float)std::max(1, th);
        MeshData md;
        float X[4] = {-wid * 0.5f, wid * 0.5f, wid * 0.5f, -wid * 0.5f}, Y[4] = {hgt * 0.5f, hgt * 0.5f, -hgt * 0.5f, -hgt * 0.5f}, U[4] = {0, 1, 1, 0}, V[4] = {0, 0, 1, 1};
        for (int i = 0; i < 4; i++) {
            Vertex vx;
            std::memset(&vx, 0, sizeof vx);
            vx.p[0] = X[i]; vx.p[1] = Y[i]; vx.p[2] = 0.f;
            vx.n[2] = 1.f;
            vx.uv[0] = U[i]; vx.uv[1] = V[i];
            vx.c[0] = vx.c[1] = vx.c[2] = vx.c[3] = 255;
            vx.w[0] = 1.f;
            md.verts.push_back(vx);
        }
        md.indices = {0, 2, 1, 0, 3, 2};
        md.doubleSided = true;
        md.alphaMode = 2;
        md.roughness = 0.9f; md.metallic = 0.f;
        md.texture = 0; md.texEmissive = 0;
        md.emissive[0] = md.emissive[1] = md.emissive[2] = 0.9f;
        md.name = "text";
        Texture t;
        t.w = tw; t.h = th; t.rgba = std::move(px); t.srgb = true;
        m->textures.push_back(std::move(t));
        Node n; n.name = "Надпись"; n.meshes.push_back(0);
        m->nodes.push_back(n);
        m->meshes.push_back(std::move(md));
        m->name = "Надпись";
        m->finalize();
        if (titleOut) *titleOut = "Надпись";
        return m;
    }
    if (kind == "cube") addBox(md, {0, 0, 0}, {0.5f, 0.5f, 0.5f}, white, -1);
    else if (kind == "sphere") { addSphere(md, {0, 0, 0}, {0.5f, 0.5f, 0.5f}, white, -1, 40, 24); title = "Сфера"; }
    else if (kind == "plane") { addBox(md, {0, 0, 0}, {1.5f, 0.01f, 1.5f}, white, -1); title = "Плоскость"; }
    else if (kind == "cylinder") { addCylinder(md, {0, -0.5f, 0}, {0, 0.5f, 0}, 0.4f, 0.4f, white, -1, 40, true); title = "Цилиндр"; }
    else { addCylinder(md, {0, -0.5f, 0}, {0, 0.5f, 0}, 0.45f, 0.0f, white, -1, 40, true); title = "Конус"; }
    md.skin = -1;
    md.roughness = 0.5f;
    md.metallic = 0.f;
    Node n;
    n.name = title;
    n.meshes.push_back(0);
    m->nodes.push_back(n);
    m->meshes.push_back(std::move(md));
    m->name = title;
    m->finalize();
    if (titleOut) *titleOut = title;
    return m;
}

int Scene::addPrimitive(const std::string& kind) {
    std::string title;
    auto m = primitiveModel(kind, &title);
    float lift = kind == "plane" ? 0.01f : (kind == "r6" ? 0.f : 0.5f);
    int id = addModel(std::move(m), "prim:" + kind, title);
    Object* o = find(id);
    if (o) { o->t = {0, lift, 0}; o->matOverride = kind != "r6"; evaluate(frame_); }
    return id;
}

static std::string textSource(const std::string& text, uint32_t rgb) {
    char hx[8];
    std::snprintf(hx, sizeof hx, "%06X", rgb & 0xFFFFFFu);
    return std::string("prim:text:") + hx + ":" + text;
}

int Scene::addText(const std::string& text, uint32_t rgb) {
    std::string src = textSource(text, rgb), title;
    auto m = primitiveModel(src, &title);
    int id = addModel(std::move(m), src, title);
    Object* o = find(id);
    if (o) { o->t = {0, 0.6f, 0}; o->matOverride = false; evaluate(frame_); }
    return id;
}

bool Scene::isText(const Object& o) const {
    return o.type == ObjType::Model && o.model >= 0 && o.model < (int)models.size() && models[(size_t)o.model].source.rfind("prim:text:", 0) == 0;
}

uint32_t Scene::textColor(const Object& o) const {
    if (!isText(o)) return 0xFFFFFF;
    return (uint32_t)std::strtoul(models[(size_t)o.model].source.substr(10, 6).c_str(), nullptr, 16);
}

std::string Scene::textOf(const Object& o) const {
    if (!isText(o) || models[(size_t)o.model].source.size() < 17) return "";
    return models[(size_t)o.model].source.substr(17);
}

bool Scene::setText(int id, const std::string& text, uint32_t rgb) {
    Object* o = find(id);
    if (!o || !isText(*o)) return false;
    std::string src = textSource(text.empty() ? " " : text, rgb), title;
    auto m = primitiveModel(src, &title);
    ModelEntry& e = models[(size_t)o->model];
    if (e.model) e.model->release();
    for (auto& op : objects) if (op->model == o->model) op->anim.reset();  // аниматор держит указатель на старую модель
    e.model = std::move(m);
    e.source = src;
    evaluate(frame_);
    return true;
}

int Scene::addVideoScreen(bool tv) {
    std::string title;
    auto m = makeVideoScreenModel(tv, &title);
    int id = addModel(std::move(m), tv ? "prim:tv" : "prim:screen", title);
    Object* o = find(id);
    if (o) { o->t = {0, 0, 0}; o->video.start = (int)std::lround(frame_ < proj.frameStart ? proj.frameStart : frame_); evaluate(frame_); }
    return id;
}

bool Scene::setVideo(int id, const std::string& packPath, const std::string& label, std::string* err) {
    Object* o = find(id);
    if (!o || o->type != ObjType::Model) { if (err) *err = "объект не найден"; return false; }
    auto pk = std::make_unique<VideoPack>();
    if (!pk->open(packPath)) { if (err) *err = "не удалось открыть кадры видео"; return false; }
    packs_[packPath] = std::move(pk);
    o->video.path = packPath;
    o->video.label = label;
    o->videoSig = -2;
    evaluate(frame_);
    return true;
}

// Кадр видео по номеру кадра анимации. До начала экран выключен. Экранный эффект зависит от номера кадра, поэтому экспорт повторяет просмотр.
void Scene::updateVideos(float f) {
    for (auto& op : objects) {
        Object& o = *op;
        if (o.type != ObjType::Model || o.model < 0 || o.model >= (int)models.size()) continue;
        Model* m = models[(size_t)o.model].model.get();
        if (!m || m->textures.empty() || !m->textures[0].video) continue;
        MeshData* scr = nullptr;
        for (auto& md : m->meshes) if (md.texEmissive == 0) scr = &md;
        if (!scr) continue;
        VideoPack* pk = nullptr;
        if (!o.video.path.empty()) {
            auto it = packs_.find(o.video.path);
            if (it == packs_.end()) {
                auto p = std::make_unique<VideoPack>();
                if (!p->open(o.video.path)) p.reset();
                it = packs_.emplace(o.video.path, std::move(p)).first;
            }
            pk = it->second.get();
        }
        int idx = -1, tick = (int)std::floor(f);
        bool on = false;
        if (pk && pk->count() > 0 && f >= (float)o.video.start - 0.001f) {
            double t = (double)(f - (float)o.video.start) / std::max(1, proj.fps) * std::max(0.05f, o.video.speed);
            long long n = (long long)std::floor(t * pk->fps() + 1e-6);
            idx = o.video.loop ? (int)(n % pk->count()) : (int)std::min<long long>(n, pk->count() - 1);
            on = true;
        }
        const bool dyn = on && o.video.fx != VFX_NONE;
        long long sig = on ? ((long long)idx * 1000003LL + (long long)o.video.fx * 131 + (long long)std::lround(o.video.fxAmount * 100.f) * 7919 + (dyn ? (long long)tick * 16777259LL : 0)) : -1;
        scr->emissive[0] = scr->emissive[1] = scr->emissive[2] = on ? o.video.glow : 0.f;
        o.videoOn = on ? 1.f : 0.f;
        if (sig == o.videoSig) continue;
        o.videoSig = sig;
        Texture& t = m->textures[0];
        Image im;
        if (on && pk->frame(idx, im)) {
            applyScreenFx(im, o.video.fx, o.video.fxAmount, tick);
            averageColor(im, o.videoAvg);
            t.w = im.w; t.h = im.h; t.rgba = std::move(im.rgba);
        } else {
            t.w = 2; t.h = 2; t.rgba.assign(16, 0);
            for (int i = 3; i < 16; i += 4) t.rgba[(size_t)i] = 255;
            o.videoAvg[0] = o.videoAvg[1] = o.videoAvg[2] = 0.f;
            o.videoOn = 0.f;
        }
        t.update();
    }
}

// Камеры: угол обзора по ключам, слежение за объектом, тряска. Всё зависит только от кадра (можно листать шкалу в любую сторону).
float Scene::sampleScalarKeys(const std::vector<ScalarKey>& k, float f, float def) {
    if (k.empty()) return def;
    if (f <= (float)k.front().frame) return k.front().v;
    if (f >= (float)k.back().frame) return k.back().v;
    size_t i = 0;
    while (i + 1 < k.size() && (float)k[i + 1].frame <= f) i++;
    const ScalarKey &a = k[i], &b = k[std::min(i + 1, k.size() - 1)];
    float t = b.frame > a.frame ? (f - (float)a.frame) / (float)(b.frame - a.frame) : 1.f;
    t = easeCurve(a.ease, nullptr, t);
    return a.v + (b.v - a.v) * t;
}

const char* Scene::fxClipName(int k) {
    switch (k) {
        case FXC_MOTION_BLUR: return "Motion Blur";
        case FXC_DOF: return "Глубина резкости (DOF)";
        case FXC_SHAKE: return "Тряска камеры";
        case FXC_FLASH: return "Вспышка света";
        case FXC_BARS: return "Кинополосы";
        case FXC_STAINS: return "Пятна на объективе";
        case FXC_VIGNETTE: return "Виньетка";
        case FXC_GLOW: return "Свечение (Bloom)";
        case FXC_DESAT: return "Обесцвечивание";
        default: return "Затемнение";
    }
}
float Scene::fxClipDefaultStrength(int k) { return k == FXC_FLASH ? 1.f : k == FXC_SHAKE ? 0.6f : k == FXC_STAINS ? 0.7f : 1.f; }
int Scene::addFxClip(int kind, int start, int end) {
    FxClip c;
    c.id = render.fxClipNext++;
    c.kind = std::max(0, std::min(kind, (int)FXC_COUNT - 1));
    c.start = start; c.end = std::max(start, end);
    c.strength = fxClipDefaultStrength(c.kind);
    if (c.kind == FXC_FLASH) { c.fadeIn = 0; c.fadeOut = std::max(2, (c.end - c.start) / 2); }
    render.fxClips.push_back(c);
    return c.id;
}
FxClip* Scene::fxClipById(int id) { for (auto& c : render.fxClips) if (c.id == id) return &c; return nullptr; }
bool Scene::removeFxClip(int id) {
    for (size_t i = 0; i < render.fxClips.size(); i++) if (render.fxClips[i].id == id) { render.fxClips.erase(render.fxClips.begin() + (long)i); return true; }
    return false;
}
void Scene::evalFxClips(float f) {
    fxNow = FxNow();
    for (const FxClip& c : render.fxClips) {
        if (c.kind < 0 || c.kind >= FXC_COUNT) continue;
        float e = fxClipEnv(c, f);
        float& v = fxNow.v[c.kind];
        v = std::max(v, e);
    }
}

void Scene::evalCameras(float f) {
    for (auto& op : objects) {
        Object& o = *op;
        if (o.type != ObjType::Camera) continue;
        o.fovNow = clampf(sampleScalarKeys(o.fovKeys, f, o.fovDeg), 5.f, 150.f);
        o.lbNow = o.lbOn ? clampf(sampleScalarKeys(o.lbKeys, f, 1.f), 0.f, 1.f) : 0.f;
        Vec3 pos = transformPoint(o.world, {0, 0, 0});
        bool changed = false;
        Mat4 w = o.world;
        if (o.lookAtId >= 0 && o.lookAtId != o.id) {
            if (const Object* tg = find(o.lookAtId)) {
                Vec3 c = transformPoint(tg->world, {0, 0, 0});
                if (tg->type == ObjType::Model) c = c + Vec3(0, 0.9f * std::max(0.1f, tg->s.y), 0);  // не в пятки, а в центр тела
                if (length(c - pos) > 1e-3f) { w = inverse(lookAt(pos, c, {0, 1, 0})); changed = true; }
            }
        }
        const float shakeAmt = std::max(o.shake, fxNow.v[FXC_SHAKE]);   // FX-клип «Тряска камеры» добавляется к собственной тряске камеры
        if (shakeAmt > 0.001f) {
            float t = f / (float)std::max(1, proj.fps) * 7.f * std::max(0.1f, o.shakeSpeed);
            float a = shakeAmt * 0.035f;  // до ~2° при максимуме
            float yaw = a * (std::sin(t * 1.0f + 1.3f) * 0.6f + std::sin(t * 2.3f + 0.4f) * 0.3f + std::sin(t * 4.1f) * 0.1f);
            float pit = a * (std::sin(t * 1.2f + 2.1f) * 0.6f + std::sin(t * 2.7f + 1.1f) * 0.3f + std::sin(t * 3.7f + 0.2f) * 0.1f);
            float rol = a * 0.5f * std::sin(t * 0.9f + 0.7f);
            Mat4 rot = trs(Vec3(0, 0, 0), quatEuler(pit, yaw, rol), Vec3(1, 1, 1));
            w = w * rot;
            changed = true;
        }
        if (changed) o.world = w;
    }
}

std::string Object::texTargetPath(int target) const {
    if (texPendMesh == target) return texPendPath;
    if (hasTexPathKeys(target)) {
        for (const auto& p : texNowPath) if (p.first == target) return p.second;
        return std::string();
    }
    if (target < 0) return texOverride;
    const MeshMat* mm = meshMatFor(target);
    return mm ? mm->texPath : std::string();
}

namespace {
std::string& staticTexPath(Object& o, int target) {
    if (target < 0) return o.texOverride;
    for (auto& m : o.meshMat) if (m.mesh == target) return m.texPath;
    o.meshMat.push_back(MeshMat());
    o.meshMat.back().mesh = target;
    return o.meshMat.back().texPath;
}
void upsertTexKey(Object& o, int target, int frame, const std::string& path) {
    for (auto& k : o.texPathKeys) if (k.mesh == target && k.frame == frame) { k.path = path; return; }
    TexPathKey k; k.frame = frame; k.mesh = target; k.path = path;
    o.texPathKeys.push_back(k);
    std::stable_sort(o.texPathKeys.begin(), o.texPathKeys.end(), [](const TexPathKey& a, const TexPathKey& b) { return a.frame < b.frame; });
}
}  // namespace

void Scene::setTexture(int id, int target, const std::string& path, int frame) {
    Object* o = find(id);
    if (!o) return;
    if (o->hasTexPathKeys(target)) {   // ключи уже есть: показываем новую картинку, в ключ её запишет ромбик
        o->texPendMesh = target; o->texPendPath = path; o->texPendFrame = frame;
    } else staticTexPath(*o, target) = path;
}

void Scene::clearTexture(int id, int target) {
    Object* o = find(id);
    if (!o) return;
    o->texPathKeys.erase(std::remove_if(o->texPathKeys.begin(), o->texPathKeys.end(), [target](const TexPathKey& k) { return k.mesh == target; }), o->texPathKeys.end());
    o->texPendMesh = -2;
    staticTexPath(*o, target).clear();
    evalMaterialKeys(frame_);
}

bool Scene::texKeyAt(const Object& o, int target, int frame) const {
    for (const auto& k : o.texPathKeys) if (k.mesh == target && k.frame == frame) return true;
    return false;
}

bool Scene::toggleTexKey(int id, int target, int frame) {
    Object* o = find(id);
    if (!o) return false;
    const bool pending = o->texPendMesh == target && o->texPendFrame == frame;
    bool written = true;
    if (!pending && texKeyAt(*o, target, frame)) {
        const std::string shown = o->texTargetPath(target);
        o->texPathKeys.erase(std::remove_if(o->texPathKeys.begin(), o->texPathKeys.end(), [&](const TexPathKey& k) { return k.mesh == target && k.frame == frame; }), o->texPathKeys.end());
        if (!o->hasTexPathKeys(target)) staticTexPath(*o, target) = shown;   // ключей не осталось: картинка становится постоянной
        written = false;
    } else {
        upsertTexKey(*o, target, frame, o->texTargetPath(target));
    }
    o->texPendMesh = -2;
    evalMaterialKeys((float)frame);
    return written;
}

void Scene::evalMaterialKeys(float f) {
    for (auto& op : objects) {
        Object& o = *op;
        if (o.texPendMesh > -2 && !baking_ && (int)std::lround(f) != o.texPendFrame) o.texPendMesh = -2;
        o.texNowPath.clear();
        for (const TexPathKey& k : o.texPathKeys) {   // ступенчато: последний ключ не позже кадра; до первого - первый
            auto it = std::find_if(o.texNowPath.begin(), o.texNowPath.end(), [&](const std::pair<int, std::string>& p) { return p.first == k.mesh; });
            if (it == o.texNowPath.end()) o.texNowPath.push_back({k.mesh, k.path});
            else if ((float)k.frame <= f + 1e-3f) it->second = k.path;
        }
        if (o.bloodKeys.empty()) o.bloodNow = o.blood.progress;
        else {
            const auto& k = o.bloodKeys;
            if (f <= (float)k.front().frame) o.bloodNow = k.front().v;
            else if (f >= (float)k.back().frame) o.bloodNow = k.back().v;
            else {
                size_t i = 0;
                while (i + 1 < k.size() && (float)k[i + 1].frame <= f) i++;
                const ScalarKey &a = k[i], &b = k[std::min(i + 1, k.size() - 1)];
                float t = b.frame > a.frame ? (f - (float)a.frame) / (float)(b.frame - a.frame) : 1.f;
                t = easeCurve(a.ease, nullptr, t);
                o.bloodNow = a.v + (b.v - a.v) * t;
            }
        }
        o.bloodNow = std::max(0.f, std::min(1.f, o.bloodNow));
        if (!o.matKeys.empty()) {   // ключи материала: значения идут в обычные поля объекта
            const auto& k = o.matKeys;
            MatKey v = k.front();
            if (f >= (float)k.back().frame) v = k.back();
            else if (f > (float)k.front().frame) {
                size_t i = 0;
                while (i + 1 < k.size() && (float)k[i + 1].frame <= f) i++;
                const MatKey &a = k[i], &b = k[i + 1];
                float t = (f - (float)a.frame) / std::max(1.f, (float)(b.frame - a.frame));
                for (int c = 0; c < 3; c++) v.color[c] = a.color[c] + (b.color[c] - a.color[c]) * t;
                v.metallic = a.metallic + (b.metallic - a.metallic) * t;
                v.roughness = a.roughness + (b.roughness - a.roughness) * t;
                v.transp = a.transp + (b.transp - a.transp) * t;
            }
            o.matOverride = true;
            for (int c = 0; c < 3; c++) o.color[c] = v.color[c];
            o.metallic = v.metallic; o.roughness = v.roughness;
            if (v.transp > 0.5f) { o.glass = true; o.castShadow = false; o.glassAlpha = 0.8f * (1.f - v.transp / 100.f); }
            else { o.glass = false; o.castShadow = true; }
        }
        o.texNow = 0;
        int best = -1000000;
        for (const TexKey& k : o.texKeys) if ((float)k.frame <= f && k.frame >= best) { best = k.frame; o.texNow = k.slot; }
        if (o.texNow < 0 || o.texNow > (int)o.texSlots.size()) o.texNow = 0;
    }
}

int Scene::addGlass() {
    int id = addPrimitive("cube");
    Object* o = find(id);
    if (!o) return id;
    o->name = uniqueName("Стекло");
    o->glass = true;
    o->castShadow = false;
    o->matOverride = true;
    o->color[0] = 0.72f; o->color[1] = 0.9f; o->color[2] = 0.95f;
    o->roughness = 0.03f;
    o->s = Vec3(0.7f, 1.0f, 0.025f);
    o->t = Vec3(0, 1.0f, 0);
    evaluate(frame_);
    return id;
}

// Плоскость разбиваемого стекла: из объекта-цели или условная панель 1.4 × 1.4 м в точке эффекта.
bool Scene::glassPane(const Object& e, Vec3& c, Vec3& u, Vec3& v, Vec3& n, float& hu, float& hv) const {
    const Object* t = find(e.fxTarget);
    Vec3 ep = transformPoint(e.world, {0, 0, 0});
    Vec3 bl, bh;
    if (t && t->type == ObjType::Model && localBox(*t, bl, bh)) {
        Mat4 M = t->world * t->fit;
        Vec3 ax[3] = {normalize(transformDir(M, {1, 0, 0})), normalize(transformDir(M, {0, 1, 0})), normalize(transformDir(M, {0, 0, 1}))};
        Vec3 ext[3] = {(bh - bl) * 0.5f, Vec3(), Vec3()};
        Vec3 half = (bh - bl) * 0.5f, mid = (bh + bl) * 0.5f;
        float len[3] = {length(transformDir(M, {1, 0, 0})), length(transformDir(M, {0, 1, 0})), length(transformDir(M, {0, 0, 1}))};
        float h[3] = {half.x * len[0], half.y * len[1], half.z * len[2]};
        (void)ext;
        int thin = 0;
        for (int i = 1; i < 3; i++) if (h[i] < h[thin]) thin = i;
        int a = (thin + 1) % 3, b = (thin + 2) % 3;
        c = transformPoint(M, mid);
        n = ax[thin]; u = ax[a]; v = ax[b]; hu = h[a]; hv = h[b];
        return true;
    }
    c = ep;
    u = normalize(transformDir(e.world, {1, 0, 0}));
    v = normalize(transformDir(e.world, {0, 1, 0}));
    n = normalize(transformDir(e.world, {0, 0, 1}));
    hu = hv = 0.7f;
    return false;
}

void Scene::setWorld(int id, const Mat4& W) {
    Object* o = find(id);
    if (!o) return;
    Mat4 L = W;
    if (const ParentKey* pk = activeParent(*o, frame_))
        if (const Object* p = find(pk->parent)) {
            Mat4 V = W;
            // гизмо работает с видимым положением; инерция на кости добавится сама, поэтому здесь её снимаем
            if (!secOff_ && physWindow(o->sec.enabled, o->sec.start, o->sec.end, frame_)) {
                auto it = sec_.find(o->id);
                if (it != sec_.end() && !it->second.q.empty()) {
                    int i = (int)std::lround(frame_) - it->second.first;
                    i = std::max(0, std::min(i, (int)it->second.q.size() - 1));
                    const Quat& d = it->second.q[(size_t)i];
                    Vec3 P = transformPoint(W, {0, 0, 0});
                    V = translate(P) * fromQuat(Quat(-d.x, -d.y, -d.z, d.w)) * translate(-P) * W;
                }
            }
            L = inverse(attachFrom(*p, pk->node)) * V;
        }
    Vec3 t, r, s;
    decomposeTRS(L, t, r, s);
    setLocal(id, t, r, s);
}

int Scene::addLight(LightKind k) {
    Object* o = new Object();
    o->id = nextId_++;
    o->type = ObjType::Light;
    o->light = k;
    o->name = uniqueName(k == LightKind::Sun ? "Солнце" : (k == LightKind::Spot ? "Фонарик" : "Свет"));
    o->energy = k == LightKind::Sun ? 3.5f : (k == LightKind::Spot ? 120.f : 25.f);
    if (k == LightKind::Spot) { o->lradius = 14.f; o->t = Vec3(1.5f, 1.6f, 2.5f); o->r = Vec3(-0.55f, 0.f, 0.f); }
    o->t = k == LightKind::Sun ? Vec3(4, 8, 4) : Vec3(1.5f, 2.5f, 1.5f);
    int id = o->id;
    objects.emplace_back(o);
    selected = id;
    return id;
}

int Scene::addCamera() {
    Object* o = new Object();
    o->id = nextId_++;
    o->type = ObjType::Camera;
    o->name = uniqueName("Камера");
    o->t = {3.4f, 1.9f, 5.2f};
    int id = o->id;
    objects.emplace_back(o);
    if (activeCamera < 0) activeCamera = id;
    selected = id;
    return id;
}

int Scene::addEffect(FxKind k) {
    static const char* names[] = {"Огонь", "Дым", "Вспышка", "Взрыв", "Искры", "Кровь", "Разбитое стекло", "Разрушение", "Молния", "Ударная волна", "Аура", "Росчерк", "Портал", "Облако пыли"};
    Object* o = new Object();
    o->id = nextId_++;
    o->type = ObjType::Effect;
    o->fx = k;
    o->name = uniqueName(names[(int)k]);
    o->fxStart = (int)std::lround(frame_);
    {
        const bool shortFx = k == FxKind::Explosion || k == FxKind::Muzzle || k == FxKind::Blood || k == FxKind::Glass || k == FxKind::Break || k == FxKind::Lightning ||
                             k == FxKind::Shockwave || k == FxKind::Slash || k == FxKind::Dust;
        o->fxEnd = shortFx ? o->fxStart + (k == FxKind::Muzzle ? 24 : (k == FxKind::Slash ? 6 : 12)) : proj.frameEnd;
    }
    if (k == FxKind::Muzzle) o->fxRate = 4;
    if (k == FxKind::Lightning) { o->fxColor[0] = 0.55f; o->fxColor[1] = 0.7f; o->fxColor[2] = 1.f; o->fxPower = 1.f; }
    if (k == FxKind::Shockwave) { o->fxColor[0] = 1.f; o->fxColor[1] = 0.85f; o->fxColor[2] = 0.6f; o->fxPower = 1.f; }
    if (k == FxKind::Aura) { o->fxColor[0] = 0.55f; o->fxColor[1] = 0.35f; o->fxColor[2] = 1.f; }
    if (k == FxKind::Slash) { o->fxColor[0] = 0.8f; o->fxColor[1] = 0.9f; o->fxColor[2] = 1.f; }
    if (k == FxKind::Portal) { o->fxColor[0] = 0.4f; o->fxColor[1] = 0.8f; o->fxColor[2] = 1.f; }
    if (k == FxKind::Break) {  // по умолчанию ломает выбранную модель, иначе последнюю добавленную
        const Object* sel = find(selected);
        if (sel && sel->type == ObjType::Model && !sel->glass) o->fxTarget = sel->id;
        else for (auto& q : objects) if (q->type == ObjType::Model && !q->glass) o->fxTarget = q->id;
        o->fxPower = 1.f;
    }
    if (k == FxKind::Glass) {  // по умолчанию бьёт в последнее добавленное стекло
        for (auto& q : objects) if (q->glass) { o->fxTarget = q->id; }
        o->fxPower = 1.f;
    }
    o->t = {0, 0.2f, 0};
    if (k == FxKind::Muzzle || k == FxKind::Sparks || k == FxKind::Blood || k == FxKind::Glass || k == FxKind::Break || k == FxKind::Slash) o->t = {0, 1.f, 0};
    if (k == FxKind::Lightning || k == FxKind::Shockwave || k == FxKind::Dust || k == FxKind::Aura) o->t = {0, 0.02f, 0};
    if (k == FxKind::Portal) o->t = {0, 1.1f, 0};
    if (k == FxKind::Break) {
        if (const Object* g = find(o->fxTarget)) {  // точка удара - у середины предмета, сзади по оси Z
            Vec3 lo, hi;
            if (localBox(*g, lo, hi)) { Vec3 mid = transformPoint(g->world * g->fit, (lo + hi) * 0.5f); o->t = mid + Vec3(0, 0, 0.6f); o->r = Vec3(0, 3.14159265f, 0); }
        }
    }
    if (k == FxKind::Glass) {
        if (const Object* g = find(o->fxTarget)) { Vec3 gt, gr, gs; localTRS(*g, gt, gr, gs); o->t = gt + Vec3(0, 0, 0.5f); o->r = Vec3(0, 3.14159265f, 0); }
    }
    int id = o->id;
    objects.emplace_back(o);
    selected = id;
    evaluate(frame_);
    return id;
}

int Scene::duplicate(int id) {
    const Object* s = find(id);
    if (!s) return -1;
    Object* o = new Object();
    o->id = nextId_++;
    o->type = s->type; o->visible = s->visible; o->t = s->t + Vec3(0.5f, 0, 0.5f); o->r = s->r; o->s = s->s;
    o->hideMesh = s->hideMesh; o->meshXf = s->meshXf; o->keys = s->keys; o->parents = s->parents; o->clipKeys = s->clipKeys; o->visKeys = s->visKeys;
    o->model = s->model; o->fit = s->fit; o->matOverride = s->matOverride;
    o->video = s->video;
    o->blood = s->blood; o->bloodKeys = s->bloodKeys; o->texSlots = s->texSlots; o->texKeys = s->texKeys; o->swapTex = s->swapTex;
    if (s->type == ObjType::Model && s->model >= 0 && s->model < (int)models.size() && models[(size_t)s->model].source.rfind("prim:t", 0) == 0 || (s->model >= 0 && s->model < (int)models.size() && models[(size_t)s->model].source == "prim:screen")) {
        ModelEntry ne;  // у каждого экрана своя текстура кадра
        ne.source = models[(size_t)s->model].source;
        ne.model = primitiveModel(ne.source);
        models.push_back(std::move(ne));
        o->model = (int)models.size() - 1;
    }
    std::memcpy(o->color, s->color, sizeof o->color);
    o->metallic = s->metallic; o->roughness = s->roughness; o->emission = s->emission; o->castShadow = s->castShadow; o->glass = s->glass; o->glassAlpha = s->glassAlpha; o->fxTarget = s->fxTarget;
    o->light = s->light; std::memcpy(o->lcolor, s->lcolor, sizeof o->lcolor); o->energy = s->energy; o->lradius = s->lradius; o->lfall = s->lfall; o->spotAngle = s->spotAngle; o->spotSoft = s->spotSoft; o->beam = s->beam;
    o->fovDeg = s->fovDeg; o->fovKeys = s->fovKeys; o->lbOn = s->lbOn; o->lbFormat = s->lbFormat; o->lbPass = s->lbPass; o->lbKeys = s->lbKeys; o->lookAtId = s->lookAtId; o->shake = s->shake; o->shakeSpeed = s->shakeSpeed; o->fx = s->fx; o->fxStart = s->fxStart; o->fxEnd = s->fxEnd; o->fxScale = s->fxScale; o->fxRate = s->fxRate;
    o->fxVariant = s->fxVariant; o->fxPower = s->fxPower; o->fxPush = s->fxPush; o->fxCount = s->fxCount; o->fxFocus = s->fxFocus; o->fxBounce = s->fxBounce; o->fxFriction = s->fxFriction; std::memcpy(o->fxColor, s->fxColor, sizeof o->fxColor); o->phys = s->phys; o->rag = s->rag; o->sec = s->sec; o->cloth = s->cloth; o->boneTracks = s->boneTracks; o->ik = s->ik; o->matKeys = s->matKeys; o->meshMat = s->meshMat; o->texOverride = s->texOverride; o->gameClips = s->gameClips; o->gameClipNext = s->gameClipNext; o->texPathKeys = s->texPathKeys; o->texNowPath = s->texNowPath;
    o->name = uniqueName(s->name);
    for (auto& k : o->keys) k.t = k.t + Vec3(0.5f, 0, 0.5f);
    int nid = o->id;
    objects.emplace_back(o);
    selected = nid;
    evaluate(frame_);
    return nid;
}

void Scene::remove(int id) {
    int i = indexOf(id);
    if (i < 0) return;
    // предметы, которые сейчас висят на удаляемом, переходят в свободный режим там, где их видно
    std::vector<std::pair<int, Mat4>> freed;
    for (auto& o : objects) {
        if (o->id == id) continue;
        const ParentKey* pk = activeParent(*o, frame_);
        if (pk && pk->parent == id) freed.emplace_back(o->id, o->world);
    }
    const int cur = (int)std::lround(frame_);
    objects.erase(objects.begin() + i);
    for (auto& o : objects)
        for (auto& pk : o->parents) if (pk.parent == id) { pk.parent = -1; pk.node = -1; }
    for (auto& fr : freed)
        if (Object* o = find(fr.first)) {
            Vec3 t, r, sc;
            decomposeTRS(fr.second, t, r, sc);
            insertKeyRaw(*o, cur, t, r, sc);
        }
    if (selected == id) selected = -1;
    if (activeCamera == id) {
        activeCamera = -1;
        for (auto& o : objects) if (o->type == ObjType::Camera) { activeCamera = o->id; break; }
    }
    evaluate(frame_);
}

void Scene::rename(int id, const std::string& nm) {
    Object* o = find(id);
    if (o && !nm.empty()) o->name = nm;
}

// ============================================================ ключевые кадры
static void sortKeys(std::vector<TKey>& k) { std::sort(k.begin(), k.end(), [](const TKey& a, const TKey& b) { return a.frame < b.frame; }); }

// Поворот между ключами - сферическая интерполяция кватернионов по кратчайшему пути:
// модель не «прокручивается» на 360° при переходе через ±180° и нет карданова замка.
Quat Scene::evalLocalQ(const Object& o, float f, Vec3& t, Vec3& s) const {
    const auto& k = o.keys;
    auto qOf = [](const Vec3& r) { return quatEuler(r.x, r.y, r.z); };
    if (k.empty()) { t = o.t; s = o.s; return qOf(o.r); }
    size_t lo, hi;
    if (!o.keyWindow(k, f, lo, hi)) { lo = 0; hi = k.size(); }   // в клипе нет ключей положения: берётся вся дорожка
    if (f <= k[lo].frame) { t = k[lo].t; s = k[lo].s; return qOf(k[lo].r); }
    if (f >= k[hi - 1].frame) { t = k[hi - 1].t; s = k[hi - 1].s; return qOf(k[hi - 1].r); }
    size_t i = lo;
    while (i + 1 < hi && k[i + 1].frame <= f) i++;
    const TKey& a = k[i];
    const TKey& b = k[i + 1];
    float u = (f - a.frame) / std::max(1.f, (float)(b.frame - a.frame));
    u = easeCurve(a.ease, a.bz, u);
    t = lerp(a.t, b.t, u);
    s = lerp(a.s, b.s, u);
    return slerp(qOf(a.r), qOf(b.r), u);
}

void Scene::evalLocal(const Object& o, float f, Vec3& t, Vec3& r, Vec3& s) const {
    const auto& k = o.keys;
    Quat q = evalLocalQ(o, f, t, s);
    if (k.empty()) { r = o.r; return; }
    size_t lo, hi;
    if (!o.keyWindow(k, f, lo, hi)) { lo = 0; hi = k.size(); }
    if (f <= k[lo].frame) r = k[lo].r;
    else if (f >= k[hi - 1].frame) r = k[hi - 1].r;
    else r = eulerFromMat(fromQuat(q));  // для панели; на сцену идёт сам кватернион
}

void Scene::insertKeyRaw(Object& o, int frame, Vec3 t, Vec3 r, Vec3 s) {
    for (auto& k : o.keys) if (k.frame == frame) { k.t = t; k.r = r; k.s = s; return; }
    TKey k; k.frame = frame; k.t = t; k.r = r; k.s = s;
    o.keys.push_back(k);
    sortKeys(o.keys);
}

bool Scene::hasKeyAt(const Object& o, int frame) const {
    for (auto& k : o.keys) if (k.frame == frame) return true;
    return false;
}

static bool firstAttach(const Object& o, const ParentKey& k) {
    if (k.parent < 0) return false;
    for (const auto& q : o.parents) if (&q != &k && q.frame < k.frame && q.parent == k.parent && q.node == k.node) return false;
    return true;
}

bool Scene::hasAttachKeyAt(const Object& o, int frame) const {
    for (const auto& k : o.parents) if (k.frame == frame && firstAttach(o, k)) return true;
    return false;
}

bool Scene::hasAnyKeyAt(const Object& o, int frame, int bone, int mesh) const {
    auto at = [frame](const auto& v) { for (const auto& k : v) if (k.frame == frame) return true; return false; };
    if (mesh >= 0) { for (const auto& x : o.meshXf) if (x.mesh == mesh) return at(x.keys); return false; }
    if (bone >= 0) { for (const auto& t : o.boneTracks) if (t.node == bone && at(t.keys)) return true; return false; }
    if (at(o.keys) || at(o.parents)) return true;
    for (const auto& t : o.boneTracks) if (at(t.keys)) return true;
    for (const auto& x : o.meshXf) if (at(x.keys)) return true;
    return false;
}

bool Scene::deleteKeysAt(int id, int frame, int bone, int mesh, bool includeAttach) {
    Object* o = find(id);
    if (!o) return false;
    if (mesh >= 0) { const bool ok = deleteMeshKey(id, mesh, frame); if (ok) evaluate(frame_); return ok; }
    if (bone >= 0) return deleteBoneKey(id, bone, frame);
    bool changed = false;
    const size_t nk = o->keys.size();
    o->keys.erase(std::remove_if(o->keys.begin(), o->keys.end(), [frame](const TKey& k) { return k.frame == frame; }), o->keys.end());
    changed |= nk != o->keys.size();
    for (auto& t : o->boneTracks) {
        const size_t n = t.keys.size();
        t.keys.erase(std::remove_if(t.keys.begin(), t.keys.end(), [frame](const BoneKey& k) { return k.frame == frame; }), t.keys.end());
        changed |= n != t.keys.size();
    }
    o->boneTracks.erase(std::remove_if(o->boneTracks.begin(), o->boneTracks.end(), [](const BoneTrack& t) { return t.keys.empty(); }), o->boneTracks.end());
    std::vector<int> meshes;
    for (const auto& x : o->meshXf) meshes.push_back(x.mesh);
    for (int mi : meshes) changed |= deleteMeshKey(id, mi, frame);
    std::vector<ParentKey> keep;
    for (const auto& k : o->parents)
        if (k.frame != frame || (!includeAttach && firstAttach(*o, k))) keep.push_back(k);
    changed |= keep.size() != o->parents.size();
    o->parents.swap(keep);
    if (changed) evaluate(frame_);
    return changed;
}

const ParentKey* Scene::activeParent(const Object& o, float f) const {
    const ParentKey* a = nullptr;
    for (auto& pk : o.parents) if (pk.frame <= f && (!a || pk.frame >= a->frame)) a = &pk;
    return a && a->parent >= 0 && find(a->parent) ? a : nullptr;   // удалённый родитель = предмет свободен
}
bool Scene::isAttached(const Object& o, float f) const { return activeParent(o, f) != nullptr; }

void Scene::localTRS(const Object& o, Vec3& t, Vec3& r, Vec3& s) const {
    if (const ParentKey* pk = activeParent(o, frame_)) { decomposeTRS(offsetAt(o, pk, frame_), t, r, s); return; }
    evalLocal(o, frame_, t, r, s);
}

bool Scene::insertKey(int id, int frame) {
    Object* o = find(id);
    if (!o) return false;
    if (const ParentKey* pk = activeParent(*o, (float)frame)) {
        // предмет в руке: ключ хранит смещение относительно кости в этом кадре
        if (pk->frame == frame) return true;
        ParentKey nk = *pk;
        nk.frame = frame;
        nk.offset = offsetAt(*o, pk, (float)frame);
        o->parents.push_back(nk);
        std::sort(o->parents.begin(), o->parents.end(), [](const ParentKey& a, const ParentKey& b) { return a.frame < b.frame; });
        return true;
    }
    Vec3 t, r, s;
    evalLocal(*o, (float)frame, t, r, s);
    if (frame == (int)std::lround(frame_)) localTRS(*o, t, r, s);
    insertKeyRaw(*o, frame, t, r, s);
    return true;
}

bool Scene::deleteKey(int id, int frame) {
    Object* o = find(id);
    if (!o) return false;
    size_t n = o->keys.size();
    o->keys.erase(std::remove_if(o->keys.begin(), o->keys.end(), [&](const TKey& k) { return k.frame == frame; }), o->keys.end());
    size_t pn = o->parents.size();
    // ключ самого прицепления не стирается обычным удалением ключа (иначе предмет молча отвалится);
    // удаляются только ключи анимации смещения и отцепления в этом кадре
    {
        std::vector<ParentKey> keep;
        for (auto& k : o->parents) {
            bool first = k.parent >= 0;
            if (first) for (auto& q : o->parents) if (&q != &k && q.frame < k.frame && q.parent == k.parent && q.node == k.node) first = false;
            if (k.frame != frame || first) keep.push_back(k);
        }
        o->parents.swap(keep);
    }
    bool changed = n != o->keys.size() || pn != o->parents.size();
    if (changed) evaluate(frame_);
    return changed;
}

void Scene::setLocal(int id, Vec3 t, Vec3 r, Vec3 s) {
    Object* o = find(id);
    if (!o) return;
    int f = (int)std::lround(frame_);
    if (const ParentKey* pk = activeParent(*o, frame_)) {
        Mat4 off = trs(t, quatEuler(r.x, r.y, r.z), s);
        if (pk->frame != f && (autoKey || offsetAnimated(*o, pk))) {
            ParentKey nk = *pk;
            nk.frame = f;
            nk.offset = off;
            o->parents.push_back(nk);
            std::sort(o->parents.begin(), o->parents.end(), [](const ParentKey& a, const ParentKey& b) { return a.frame < b.frame; });
        } else {
            for (auto& k : o->parents) if (&k == pk) k.offset = off;
        }
    } else if (!o->keys.empty() || autoKey) {
        insertKeyRaw(*o, f, t, r, s);
    } else {
        o->t = t; o->r = r; o->s = s;
    }
    evaluate(frame_);
}

bool Scene::wouldCycle(int child, int parent) const {
    // можно ли дойти от parent вверх до child по любым ключам прицепления
    std::vector<int> stack{parent}, seen;
    while (!stack.empty()) {
        int x = stack.back(); stack.pop_back();
        if (x == child) return true;
        if (std::find(seen.begin(), seen.end(), x) != seen.end()) continue;
        seen.push_back(x);
        if (const Object* o = find(x)) for (auto& pk : o->parents) if (pk.parent >= 0) stack.push_back(pk.parent);
    }
    return false;
}

Mat4 Scene::attachFrom(const Object& p, int node) const {
    Mat4 W = p.world;
    if (node >= 0 && p.type == ObjType::Model && p.anim && node < (int)p.anim->world.size()) W = W * p.fit * p.anim->world[node];
    return W;
}

bool Scene::attachPointWorld(const Object& o, Vec3& p) const {
    const ParentKey* pk = activeParent(o, frame_);
    if (!pk) return false;
    const Object* par = find(pk->parent);
    if (!par) return false;
    p = transformPoint(attachFrom(*par, pk->node), {0, 0, 0});
    return true;
}

bool Scene::attach(int childId, int parentId, int node, int frame, bool snap, int activeFrom) {
    Object* c = find(childId);
    Object* p = find(parentId);
    if (!c || !p || childId == parentId || wouldCycle(childId, parentId)) return false;
    evaluate((float)frame);
    Mat4 W = c->world;
    const int from = activeFrom >= 0 && activeFrom < frame ? activeFrom : frame;
    // ключ «до прицепления» нужен, только если до него есть кадры (Child Of); при Parent на всю сцену он бы мешал после отцепления
    if (from > proj.frameStart && !isAttached(*c, (float)frame)) {
        Vec3 t, r, s;
        decomposeTRS(W, t, r, s);
        insertKeyRaw(*c, frame, t, r, s);  // до прицепления объект остаётся там, где был
    }
    ParentKey pk;
    pk.frame = frame; pk.parent = parentId; pk.node = (p->type == ObjType::Model) ? node : -1;
    Mat4 AF = attachFrom(*p, pk.node);
    if (snap) {  // в точку кости: позиция кости, поворот и размер остаются прежними
        Vec3 t, r, sc;
        decomposeTRS(W, t, r, sc);
        W = trs(transformPoint(AF, {0, 0, 0}), quatEuler(r.x, r.y, r.z), sc);
    }
    pk.offset = inverse(AF) * W;
    bool done = false;
    for (auto& k : c->parents) if (k.frame == frame) { k = pk; done = true; }
    if (!done) c->parents.push_back(pk);
    if (activeFrom >= 0 && activeFrom < frame) {
        // события прицепления между activeFrom и frame заменяются одним: предмет в руке с самого начала
        c->parents.erase(std::remove_if(c->parents.begin(), c->parents.end(), [&](const ParentKey& k) { return k.frame >= activeFrom && k.frame <= frame; }), c->parents.end());
        pk.frame = activeFrom;
        c->parents.push_back(pk);
    }
    std::sort(c->parents.begin(), c->parents.end(), [](const ParentKey& a, const ParentKey& b) { return a.frame < b.frame; });
    evaluate((float)frame);
    return true;
}

bool Scene::detach(int childId, int frame) {
    Object* c = find(childId);
    if (!c) return false;
    evaluate((float)frame);
    if (!isAttached(*c, (float)frame)) return false;
    Vec3 t, r, s;
    decomposeTRS(c->world, t, r, s);
    insertKeyRaw(*c, frame, t, r, s);  // после отцепления объект продолжает с того же места
    ParentKey pk;
    pk.frame = frame; pk.parent = -1;
    bool done = false;
    for (auto& k : c->parents) if (k.frame == frame) { k = pk; done = true; }
    if (!done) c->parents.push_back(pk);
    std::sort(c->parents.begin(), c->parents.end(), [](const ParentKey& a, const ParentKey& b) { return a.frame < b.frame; });
    evaluate((float)frame);
    return true;
}

// Ромб «ключ привязки»: есть ключ на кадре - убрать; нет - записать текущее состояние (в какой руке или свободен).
int Scene::toggleParentKey(int childId, int frame) {
    Object* c = find(childId);
    if (!c) return 0;
    evaluate((float)frame);
    for (size_t i = 0; i < c->parents.size(); i++)
        if (c->parents[i].frame == frame) {
            c->parents.erase(c->parents.begin() + (std::ptrdiff_t)i);
            evaluate((float)frame);
            return -1;
        }
    ParentKey nk;
    if (const ParentKey* pk = activeParent(*c, (float)frame)) {
        nk = *pk;
        nk.offset = offsetAt(*c, pk, (float)frame);
    } else {
        Vec3 t, r, s;
        decomposeTRS(c->world, t, r, s);
        insertKeyRaw(*c, frame, t, r, s);
    }
    nk.frame = frame;
    c->parents.push_back(nk);
    std::sort(c->parents.begin(), c->parents.end(), [](const ParentKey& a, const ParentKey& b) { return a.frame < b.frame; });
    evaluate((float)frame);
    return 1;
}

void Scene::setClip(int id, int frame, int clip, float speed, bool loop) {
    Object* o = find(id);
    if (!o) return;
    ClipKey k; k.frame = frame; k.clip = clip; k.speed = speed; k.loop = loop;
    bool done = false;
    for (auto& c : o->clipKeys) if (c.frame == frame) { c = k; done = true; }
    if (!done) o->clipKeys.push_back(k);
    std::sort(o->clipKeys.begin(), o->clipKeys.end(), [](const ClipKey& a, const ClipKey& b) { return a.frame < b.frame; });
    evaluate(frame_);
}

// ============================================================ вычисление кадра
void Scene::evalAnimation(Object& o, float f) {
    if (o.type != ObjType::Model || o.model < 0 || o.model >= (int)models.size() || !models[o.model].model) return;
    Model* m = models[o.model].model.get();
    if (!o.anim) { o.anim.reset(new Animator()); o.anim->setModel(m); }
    o.anim->deltas.clear();
    o.anim->ovrMat = nullptr;
    o.anim->ovrHas = nullptr;
    if (!ragOff_ && physWindow(o.rag.enabled, o.rag.start, o.rag.end, f)) {  // рэгдолл: кости ведёт физика
        auto it = rag_.find(o.id);
        if (it != rag_.end() && !it->second.mats.empty()) {
            int i = (int)std::lround(f) - it->second.first;
            i = std::max(0, std::min(i, (int)it->second.mats.size() - 1));
            o.anim->ovrMat = &it->second.mats[(size_t)i];
            o.anim->ovrHas = &it->second.has;
        }
    }
    for (const BoneTrack& tr : o.boneTracks) {
        BoneDelta d;
        d.node = tr.node;
        if (boneDeltaAt(o, tr.node, f, d.t, d.r)) o.anim->deltas.push_back(d);
    }
    if (o.clipKeys.empty() || m->clips.empty()) { o.anim->evaluate(-1, 0); return; }
    int fps = std::max(1, proj.fps);
    size_t i = 0;
    bool before = f < o.clipKeys.front().frame;
    for (size_t k = 0; k < o.clipKeys.size(); k++) if (o.clipKeys[k].frame <= f) i = k;
    const ClipKey& cur = o.clipKeys[i];
    auto timeOf = [&](const ClipKey& k, float ff) {
        if (k.clip < 0 || k.clip >= (int)m->clips.size()) return 0.f;
        float t = std::max(0.f, ff - k.frame) / fps * k.speed;
        float d = m->clips[k.clip].duration;
        if (d > 1e-6f) t = k.loop ? std::fmod(t, d) : std::min(t, d);
        return t;
    };
    float tc = before ? 0.f : timeOf(cur, f);
    int blendFrames = std::max(1, (int)std::lround(0.25f * fps));
    if (i > 0 && !before && f - cur.frame < blendFrames) {
        const ClipKey& prev = o.clipKeys[i - 1];
        o.anim->evaluate(prev.clip, timeOf(prev, f), cur.clip, tc, (f - cur.frame) / (float)blendFrames);
    } else {
        o.anim->evaluate(cur.clip, tc);
    }
}

Mat4 Scene::worldOf(Object& o, float f, std::vector<char>& state) {
    int idx = indexOf(o.id);
    if (idx >= 0) {
        if (state[idx] == 2) return o.world;
        state[idx] = 1;
    }
    Vec3 t, s;
    Quat lq = evalLocalQ(o, f, t, s);
    Mat4 W = trs(t, lq, s);
    bool attachedNow = false;
    if (const ParentKey* pk = activeParent(o, f)) {
        int pi = indexOf(pk->parent);
        if (pi >= 0 && state[pi] != 1) {
            Object& p = *objects[pi];
            worldOf(p, f, state);
            W = attachFrom(p, pk->node) * offsetAt(o, pk, f);
            attachedNow = true;
        }
    }
    if (attachedNow && !secOff_ && physWindow(o.sec.enabled, o.sec.start, o.sec.end, f)) {  // инерция предмета на кости
        auto it = sec_.find(o.id);
        if (it != sec_.end() && !it->second.q.empty()) {
            int i = (int)std::lround(f) - it->second.first;
            i = std::max(0, std::min(i, (int)it->second.q.size() - 1));
            const Quat& d = it->second.q[(size_t)i];
            if (std::fabs(d.w) < 0.999995f) {
                Vec3 P = transformPoint(W, {0, 0, 0});
                W = translate(P) * fromQuat(d) * translate(-P) * W;
            }
        }
    }
    if (!physOff_ && o.type == ObjType::Model && o.phys.kind == 0 && physWindow(o.phys.enabled, o.phys.start, o.phys.end, f)) {
        auto it = phys_.mats.find(o.id);
        if (it != phys_.mats.end() && !it->second.empty()) {
            int i = (int)std::lround(f) - o.phys.start;
            i = std::max(0, std::min(i, (int)it->second.size() - 1));
            W = it->second[i];
        }
    }
    o.world = W;
    if (idx >= 0) state[idx] = 2;
    return W;
}

void Scene::evalEnvironment(float f) {
    RenderSettings& r = render;
    r.todNow = r.tod;
    if (!r.todKeys.empty()) {
        std::vector<TodKey> k = r.todKeys;
        std::sort(k.begin(), k.end(), [](const TodKey& a, const TodKey& b) { return a.frame < b.frame; });
        if (f <= (float)k.front().frame) r.todNow = k.front().hours;
        else if (f >= (float)k.back().frame) r.todNow = k.back().hours;
        else
            for (size_t i = 0; i + 1 < k.size(); i++)
                if (f >= (float)k[i].frame && f <= (float)k[i + 1].frame) {
                    float span = (float)(k[i + 1].frame - k[i].frame);
                    float u = span > 0.f ? (f - (float)k[i].frame) / span : 0.f;
                    u = u * u * (3.f - 2.f * u);
                    float h0 = k[i].hours, h1 = k[i + 1].hours;
                    while (h1 < h0) h1 += 24.f;  // время идёт вперёд
                    r.todNow = h0 + (h1 - h0) * u;
                    break;
                }
        r.todNow = std::fmod(std::max(0.f, r.todNow), 24.f);
    }
    r.weatherNow = r.weather == 0 ? 0.f : r.weatherAmount;
    if (r.weather != 0 && !r.weatherKeys.empty()) {
        std::vector<WeatherKey> k = r.weatherKeys;
        std::sort(k.begin(), k.end(), [](const WeatherKey& a, const WeatherKey& b) { return a.frame < b.frame; });
        if (f <= (float)k.front().frame) r.weatherNow = k.front().amount;
        else if (f >= (float)k.back().frame) r.weatherNow = k.back().amount;
        else
            for (size_t i = 0; i + 1 < k.size(); i++)
                if (f >= (float)k[i].frame && f <= (float)k[i + 1].frame) {
                    float span = (float)(k[i + 1].frame - k[i].frame);
                    float u = span > 0.f ? (f - (float)k[i].frame) / span : 0.f;
                    r.weatherNow = k[i].amount + (k[i + 1].amount - k[i].amount) * u;
                    break;
                }
    }
}

void Scene::evaluate(float f) {
    if (!baking_) bakePhysics();
    frame_ = f;
    evalEnvironment(f);
    for (auto& o : objects) {
        o->visibleNow = o->visible;
        const VisKey* vk = nullptr;
        for (auto& k : o->visKeys) if (k.frame <= f && (!vk || k.frame >= vk->frame)) vk = &k;
        if (vk) o->visibleNow = vk->visible;
        evalAnimation(*o, f);
    }
    for (auto& o : objects) {   // IK поверх FK: цель в мировых координатах, поэтому мир объекта нужен до расчёта
        bool any = false;
        for (const IkChain& c : o->ik) any |= c.enabled;
        if (!any || o->type != ObjType::Model || !o->anim) continue;
        std::vector<char> st(objects.size(), 0);
        worldOf(*o, f, st);
        ikApply(*o, f);
    }
    std::vector<char> state(objects.size(), 0);
    for (auto& o : objects) worldOf(*o, f, state);
    for (auto& o : objects) if (o->type == ObjType::Model) updateMeshMatrices(*o, f);
    for (auto& o : objects)
        if (o->type == ObjType::Effect && (o->fx == FxKind::Glass || o->fx == FxKind::Break) && o->visibleNow && f >= (float)o->fxStart)
            if (Object* tg = find(o->fxTarget)) tg->visibleNow = false;
    if (!baking_) {
        for (auto& o : objects) {
            if (o->type != ObjType::Model) continue;
            if (physWindow(o->cloth.enabled, o->cloth.start, o->cloth.end, f) && !clothOff_) applyCloth(*o, f);
            else if (o->clothRt) {  // ткань выключена: возвращаем обычный меш (GL-объекты есть только у уже нарисованных)
                for (auto& m : o->clothRt->meshes) m.release();
                o->clothRt.reset();
            }
        }
    }
    evalMaterialKeys(f);
    evalFxClips(f);
    evalCameras(f);
    if (!baking_) updateVideos(f);
}

// ============================================================ эффекты
void Scene::resetEffects() {
    fx_.clear();
    for (auto& o : objects) std::memset(o->fxAcc, 0, sizeof o->fxAcc);
    simFrame_ = -1000000;
}

static uint32_t hash3(uint32_t a, uint32_t b, uint32_t c) {
    uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA6Bu ^ (c + 0x165667B1u) * 0xC2B2AE35u;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12;
    return h;
}

void Scene::stepEffects(int f) {
    float dt = 1.f / std::max(1, proj.fps) / 2.f;
    fx_.beginStep();
    for (int sub = 0; sub < 2; sub++) {
        for (auto& op : objects) {
            Object& o = *op;
            if (o.type != ObjType::Effect || !o.visibleNow || f < o.fxStart || f > o.fxEnd) continue;
            fx_.seed(hash3((uint32_t)o.id, (uint32_t)f, (uint32_t)sub));
            Vec3 pos = transformPoint(o.world, {0, 0, 0});
            Vec3 dir = normalize(transformDir(o.world, {0, 0, 1}));
            float sc = std::max(0.05f, o.fxScale);
            switch (o.fx) {
                case FxKind::Fire:
                    fx_.emitFire(pos, sc, dt, o.fxAcc);
                    fx_.emitSmoke(pos + Vec3(0, 0.45f * sc, 0), sc * 0.7f, dt * 0.6f, o.fxAcc);
                    fx_.emitSparks(pos + Vec3(0, 0.1f * sc, 0), {0, 1, 0}, sc * 0.25f, dt, o.fxAcc);
                    if (sub == 0) fx_.fireLight(pos, sc, (float)f / std::max(1, proj.fps));
                    break;
                case FxKind::Smoke: fx_.emitSmoke(pos, sc, dt, o.fxAcc); break;
                case FxKind::Sparks: fx_.emitSparks(pos, dir, sc, dt, o.fxAcc); break;
                case FxKind::Muzzle: {
                    bool shot = o.fxRate <= 0 ? f == o.fxStart : ((f - o.fxStart) % o.fxRate == 0);
                    if (sub == 0 && shot) fx_.muzzleFlash(pos, dir, sc, o.fxVariant, o.fxPower, 1.f / std::max(1, proj.fps));
                    break;
                }
                case FxKind::Explosion:
                    if (sub == 0 && f == o.fxStart) fx_.explosion(pos, sc, o.fxPower);
                    break;
                case FxKind::Glass:
                    if (sub == 0 && f == o.fxStart) {
                        Vec3 c, u, v, n;
                        float hu, hv;
                        glassPane(o, c, u, v, n, hu, hv);
                        Vec3 imp = pos;
                        if (find(o.fxTarget)) imp = pos - n * dot(pos - c, n);
                        fx_.glassBreak(c, u, v, n, hu, hv, imp, dir, o.fxPower, sc);
                    }
                    break;
                case FxKind::Break:
                    if (sub == 0 && f == o.fxStart) {
                        if (const Object* tg = find(o.fxTarget)) {
                            std::vector<FracTri> tris;
                            if (fractureSource(*tg, tris)) {
                                FractureOptions fo;
                                fo.pieces = o.fxCount; fo.hasImpact = true; fo.impact = pos; fo.focus = o.fxFocus;
                                fo.seed = hash3((uint32_t)o.id, (uint32_t)o.fxStart, 77u);
                                auto chunks = fractureTriangles(std::move(tris), fo);
                                fx_.spawnChunks(chunks, pos, dir, o.fxPower, o.fxBounce, o.fxFriction);
                                Vec3 lo, hi;
                                float dsz = 1.f;
                                if (localBox(*tg, lo, hi)) dsz = std::max(0.3f, length(hi - lo) * 0.5f * length(transformDir(tg->world * tg->fit, {1, 0, 0})));
                                fx_.dustBurst(pos, 0.5f * dsz, 0.8f + 0.4f * o.fxPower);
                                fx_.addImpactSparks(pos, dsz, o.fxPower);
                            }
                        }
                    }
                    break;
                case FxKind::Lightning: {
                    bool shot = o.fxRate <= 0 ? f == o.fxStart : ((f - o.fxStart) % o.fxRate == 0);
                    if (sub == 0 && shot) fx_.lightning(pos, dir, sc, o.fxPower, o.fxColor, o.fxVariant);
                    break;
                }
                case FxKind::Shockwave:
                    if (sub == 0 && f == o.fxStart) fx_.shockwave(pos, sc, o.fxPower, o.fxColor);
                    break;
                case FxKind::Aura: fx_.auraEmit(pos, sc, dt, o.fxAcc, o.fxVariant, o.fxColor); break;
                case FxKind::Portal: {
                    Vec3 ax = normalize(transformDir(o.world, {1, 0, 0})), ay = normalize(transformDir(o.world, {0, 1, 0}));
                    fx_.portalEmit(pos, ax, ay, sc, dt, o.fxAcc, o.fxColor);
                    break;
                }
                case FxKind::Slash: {
                    Vec3 ax = normalize(transformDir(o.world, {1, 0, 0})), ay = normalize(transformDir(o.world, {0, 1, 0})), az = dir;
                    Vec3 v = o.fxVariant == 0 ? az : (o.fxVariant == 1 ? ay : normalize(ay + az));
                    const float dur = 5.f;  // замах длится 5 кадров
                    float p0 = ((float)(f - o.fxStart) + 0.5f * (float)sub) / dur, p1 = ((float)(f - o.fxStart) + 0.5f * (float)(sub + 1)) / dur;
                    if (p0 < 1.f) fx_.slashStep(pos, ax, v, sc, -1.0f + 3.4f * std::min(1.f, p0), -1.0f + 3.4f * std::min(1.f, p1), o.fxColor);
                    break;
                }
                case FxKind::Dust:
                    if (sub == 0 && f == o.fxStart) fx_.dustBurst(pos, sc, o.fxPower);
                    break;
                case FxKind::Blood:
                    if (o.fxVariant == 0) { if (sub == 0 && f == o.fxStart) fx_.bloodBurst(pos, dir, sc, o.fxPower); }
                    else fx_.bloodFlow(pos, dir, sc, o.fxPower, dt, o.fxAcc);
                    break;
            }
        }
        fx_.update(dt, 0.f);
    }
}

void Scene::simulateTo(int frame) {
    int warm = 5 * std::max(1, proj.fps);
    bool anyFx = false;
    for (auto& o : objects) if (o->type == ObjType::Effect) { anyFx = true; if (o->fx == FxKind::Blood || o->fx == FxKind::Glass || o->fx == FxKind::Break) warm = 1 << 20; }  // пятна крови остаются навсегда
    if (!anyFx) { evaluate((float)frame); simFrame_ = frame; return; }
    if (frame == simFrame_) { evaluate((float)frame); return; }
    int begin;
    if (simFrame_ > -999999 && frame > simFrame_ && frame - simFrame_ <= warm) begin = simFrame_ + 1;
    else { resetEffects(); begin = std::max(frame - warm, proj.frameStart); }
    for (int f = begin; f <= frame; f++) { evaluate((float)f); stepEffects(f); }
    simFrame_ = frame;
}

// ============================================================ кости
std::vector<int> Scene::boneNodes(const Object& o) const {
    std::vector<int> out;
    if (o.type != ObjType::Model || o.model < 0 || o.model >= (int)models.size() || !models[o.model].model) return out;
    const Model& m = *models[o.model].model;
    std::vector<char> seen(m.nodes.size(), 0);
    // настоящие суставы: узлы скина без геометрии (меши вроде Player1Mtl2 костями не являются)
    for (const Skin& sk : m.skins)
        for (int j : sk.joints)
            if (j >= 0 && j < (int)seen.size() && !seen[j]) {
                seen[j] = 1;
                if (m.nodes[j].meshes.empty()) out.push_back(j);
            }
    if (out.empty() && m.skins.empty() && m.nodes.size() > 1) {  // жёсткий скелет без скина: пустые узлы-сочленения
        for (int i : m.order) if (m.nodes[i].meshes.empty()) out.push_back(i);
        if (out.empty()) for (int i : m.order) out.push_back(i);   // только детали-меши: крутим сами детали
    }
    return out;
}

int Scene::boneParent(const Object& o, int node) const {
    if (o.type != ObjType::Model || o.model < 0 || o.model >= (int)models.size() || !models[o.model].model) return -1;
    const Model& m = *models[o.model].model;
    if (node < 0 || node >= (int)m.nodes.size()) return -1;
    std::vector<char> isB(m.nodes.size(), 0);
    for (int n : boneNodes(o)) isB[n] = 1;
    int p = m.nodes[node].parent;
    for (int guard = 0; p >= 0 && !isB[p] && guard < 4096; guard++) p = m.nodes[p].parent;
    return p;
}

bool Scene::boneWorldPos(const Object& o, int node, Vec3& p) const {
    if (!o.anim || node < 0 || node >= (int)o.anim->world.size()) return false;
    p = transformPoint(o.world * o.fit * o.anim->world[node], {0, 0, 0});
    return true;
}

bool Scene::boneFromWorld(const Object& o, int node, const Quat& rw, const Vec3& worldMove, const Vec3& t0, const Quat& d0, Vec3& tOut, Quat& dOut) const {
    if (o.type != ObjType::Model || !o.anim || o.model < 0 || o.model >= (int)models.size() || !models[o.model].model) return false;
    const Model& m = *models[o.model].model;
    if (node < 0 || node >= (int)m.nodes.size() || node >= (int)o.anim->world.size()) return false;
    // мировая матрица родителя узла (у корня - матрица самого объекта)
    Mat4 pw = o.world * o.fit;
    int p = m.nodes[node].parent;
    if (p >= 0 && p < (int)o.anim->world.size()) pw = pw * o.anim->world[p];
    Vec3 pt, ps;
    Quat pq;
    decompose(pw, pt, pq, ps);
    pq = normalize(pq);
    Quat pc(-pq.x, -pq.y, -pq.z, pq.w);
    // поправка в пространстве родителя: d_new = conj(Pq) * Rw * Pq * d_old
    dOut = normalize(pc * rw * pq * d0);
    tOut = t0 + transformDir(inverse(pw), worldMove);
    return true;
}

int Scene::boneCount(const Object& o) const { return (int)boneNodes(o).size(); }

bool Scene::boneDeltaAt(const Object& o, int node, float f, Vec3& t, Quat& r) const {
    for (const BoneTrack& tr : o.boneTracks) {
        if (tr.node != node || tr.keys.empty()) continue;
        const auto& k = tr.keys;
        size_t lo, hi;
        if (!o.keyWindow(k, f, lo, hi)) return false;   // этот клип кость не двигает: поза покоя
        if (f <= k[lo].frame) { t = k[lo].t; r = k[lo].r; return true; }
        if (f >= k[hi - 1].frame) { t = k[hi - 1].t; r = k[hi - 1].r; return true; }
        size_t i = lo;
        while (i + 1 < hi && k[i + 1].frame <= f) i++;
        const BoneKey& a = k[i];
        const BoneKey& b = k[i + 1];
        float u = (f - a.frame) / std::max(1.f, (float)(b.frame - a.frame));
        u = easeCurve(a.ease, a.bz, u);
        t = lerp(a.t, b.t, u);
        r = slerp(a.r, b.r, u);
        return true;
    }
    return false;
}

bool Scene::boneHasKey(const Object& o, int node, int frame) const {
    for (const BoneTrack& tr : o.boneTracks)
        if (tr.node == node) for (const BoneKey& k : tr.keys) if (k.frame == frame) return true;
    return false;
}

bool Scene::setBoneKey(int id, int node, int frame, Vec3 t, Quat r) {
    Object* o = find(id);
    if (!o || o->type != ObjType::Model) return false;
    BoneTrack* tr = nullptr;
    for (auto& x : o->boneTracks) if (x.node == node) tr = &x;
    if (!tr) { o->boneTracks.push_back(BoneTrack()); tr = &o->boneTracks.back(); tr->node = node; }
    bool done = false;
    for (auto& k : tr->keys) if (k.frame == frame) { k.t = t; k.r = normalize(r); done = true; }
    if (!done) {
        BoneKey k; k.frame = frame; k.t = t; k.r = normalize(r);
        tr->keys.push_back(k);
        std::sort(tr->keys.begin(), tr->keys.end(), [](const BoneKey& a, const BoneKey& b) { return a.frame < b.frame; });
    }
    evaluate(frame_);
    return true;
}

bool Scene::deleteBoneKey(int id, int node, int frame) {
    Object* o = find(id);
    if (!o) return false;
    bool changed = false;
    for (auto& tr : o->boneTracks) {
        if (tr.node != node) continue;
        size_t n = tr.keys.size();
        tr.keys.erase(std::remove_if(tr.keys.begin(), tr.keys.end(), [&](const BoneKey& k) { return k.frame == frame; }), tr.keys.end());
        changed |= n != tr.keys.size();
    }
    o->boneTracks.erase(std::remove_if(o->boneTracks.begin(), o->boneTracks.end(), [](const BoneTrack& t) { return t.keys.empty(); }), o->boneTracks.end());
    if (changed) evaluate(frame_);
    return changed;
}

void Scene::clearBone(int id, int node) {
    Object* o = find(id);
    if (!o) return;
    o->boneTracks.erase(std::remove_if(o->boneTracks.begin(), o->boneTracks.end(), [&](const BoneTrack& t) { return t.node == node; }), o->boneTracks.end());
    evaluate(frame_);
}

// ============================================================ физика
static inline void hmix(uint64_t& h, uint32_t v) { h ^= v; h *= 1099511628211ull; }
static inline void hf(uint64_t& h, float f) { uint32_t u; std::memcpy(&u, &f, 4); hmix(h, u); }
static inline void hv(uint64_t& h, Vec3 v) { hf(h, v.x); hf(h, v.y); hf(h, v.z); }

uint64_t Scene::physSignature() const {
    uint64_t h = 1469598103934665603ull;
    hmix(h, (uint32_t)proj.fps); hmix(h, (uint32_t)proj.frameStart); hmix(h, (uint32_t)proj.frameEnd); hmix(h, render.floor ? 1u : 0u);
    std::vector<int> parentIds;
    for (const auto& op : objects) for (const auto& pk : op->parents) if (pk.parent >= 0) parentIds.push_back(pk.parent);
    for (const auto& op : objects) {
        const Object& o = *op;
        bool rel = o.type == ObjType::Model || (o.type == ObjType::Effect && o.fx == FxKind::Explosion) ||
                   std::find(parentIds.begin(), parentIds.end(), o.id) != parentIds.end();
        if (!rel) continue;
        hmix(h, (uint32_t)o.id); hmix(h, (uint32_t)o.model);
        hv(h, o.t); hv(h, o.r); hv(h, o.s);
        for (const auto& k : o.keys) { hmix(h, (uint32_t)k.frame); hv(h, k.t); hv(h, k.r); hv(h, k.s); hmix(h, (uint32_t)k.ease); if (k.ease == 3) for (int q = 0; q < 4; q++) hf(h, k.bz[q]); }
        for (const auto& k : o.parents) { hmix(h, (uint32_t)k.frame); hmix(h, (uint32_t)k.parent); hmix(h, (uint32_t)k.node); for (int q = 0; q < 16; q++) hf(h, k.offset.m[q]); }
        for (const auto& k : o.clipKeys) { hmix(h, (uint32_t)k.frame); hmix(h, (uint32_t)k.clip); hf(h, k.speed); }
        for (const auto& k : o.visKeys) { hmix(h, (uint32_t)k.frame); hmix(h, k.visible ? 1u : 0u); }
        for (const auto& tr : o.boneTracks) for (const auto& k : tr.keys) { hmix(h, (uint32_t)tr.node); hmix(h, (uint32_t)k.frame); hv(h, k.t); hf(h, k.r.x); hf(h, k.r.y); hf(h, k.r.z); hf(h, k.r.w); hmix(h, (uint32_t)k.ease); if (k.ease == 3) for (int q = 0; q < 4; q++) hf(h, k.bz[q]); }
        const PhysProps& p = o.phys;
        hmix(h, p.enabled ? 1u : 0u); hmix(h, (uint32_t)p.kind); hmix(h, (uint32_t)p.shape); hf(h, p.mass); hf(h, p.bounce); hf(h, p.friction);
        hmix(h, (uint32_t)p.start); hmix(h, (uint32_t)p.end); hmix(h, p.inherit ? 1u : 0u); hv(h, p.vel); hv(h, p.spin);
        const RagdollProps& rg = o.rag;
        hmix(h, rg.enabled ? 1u : 0u); hmix(h, (uint32_t)rg.start); hmix(h, (uint32_t)rg.end); hf(h, rg.mass); hf(h, rg.friction); hf(h, rg.bounce); hf(h, rg.limit); hf(h, rg.thick); hmix(h, rg.inherit ? 1u : 0u); hv(h, rg.push);
        const SecondaryProps& sc = o.sec;
        hmix(h, sc.enabled ? 1u : 0u); hmix(h, (uint32_t)sc.start); hmix(h, (uint32_t)sc.end); hf(h, sc.stiffness); hf(h, sc.damping); hf(h, sc.gravity); hf(h, sc.amount);
        const ClothProps& cl = o.cloth;
        hmix(h, cl.enabled ? 1u : 0u); hmix(h, (uint32_t)cl.start); hmix(h, (uint32_t)cl.end); hmix(h, (uint32_t)cl.pinSide); hf(h, cl.pin); hf(h, cl.stiffness); hf(h, cl.shape); hf(h, cl.damping); hf(h, cl.gravity); hf(h, cl.wind); hf(h, cl.windDir); hmix(h, cl.collide ? 1u : 0u); hf(h, cl.margin); for (int mi : cl.meshes) hmix(h, (uint32_t)mi + 7u);
        if (o.type == ObjType::Effect) { hmix(h, (uint32_t)o.fxStart); hf(h, o.fxPower); hf(h, o.fxScale); hmix(h, o.fxPush ? 1u : 0u); hmix(h, (uint32_t)o.fxTarget); }
    }
    return h;
}

bool Scene::physicsActive(const Object& o, float f) const {
    return o.type == ObjType::Model && o.phys.kind == 0 && physWindow(o.phys.enabled, o.phys.start, o.phys.end, f);
}

bool Scene::boxOfObject(const Object& o, Vec3& centerW, Quat& q, Vec3& half, Vec3& localC) const {
    if (o.model < 0 || o.model >= (int)models.size() || !models[o.model].model) return false;
    const Model& m = *models[o.model].model;
    Mat4 M = o.world * o.fit;
    Vec3 t, sc;
    decompose(M, t, q, sc);
    q = normalize(q);
    localC = (m.bmin + m.bmax) * 0.5f;
    centerW = transformPoint(M, localC);
    Vec3 ext = (m.bmax - m.bmin) * 0.5f;
    half = {std::max(0.02f, std::fabs(sc.x) * ext.x), std::max(0.02f, std::fabs(sc.y) * ext.y), std::max(0.02f, std::fabs(sc.z) * ext.z)};
    return true;
}

void Scene::bakePhysics() {
    if (baking_ || deferBake_) return;
    uint64_t sig = physSignature();
    if (phys_.valid && phys_.sig == sig) return;
    phys_.mats.clear();
    rag_.clear();
    sec_.clear();
    cloth_.clear();
    phys_.valid = true;
    phys_.sig = sig;
    phys_.first = 0;
    phys_.last = -1;
    bool anyRigid = false, anyRag = false, anySec = false, anyCloth = false;
    for (auto& op : objects) {
        const Object& o = *op;
        if (o.type != ObjType::Model || o.model < 0 || o.model >= (int)models.size() || !models[o.model].model) continue;
        if (o.phys.enabled && o.phys.kind == 0) anyRigid = true;
        if (o.rag.enabled) anyRag = true;
        if (o.sec.enabled) anySec = true;
        if (o.cloth.enabled) anyCloth = true;
    }
    if (!anyRigid && !anyRag && !anySec && !anyCloth) return;

    baking_ = true;
    float saved = frame_;
    physOff_ = ragOff_ = secOff_ = clothOff_ = true;
    if (anyRigid) bakeRigid();
    physOff_ = false;  // дальше всё считается поверх результата твёрдых тел
    if (anyRag) bakeRagdolls();
    ragOff_ = false;
    if (anySec) bakeSecondary();
    secOff_ = false;
    if (anyCloth) bakeCloth();
    clothOff_ = false;
    baking_ = false;
    evaluate(saved);
}

void Scene::bakeRigid() {
    std::vector<Object*> dyn, col, boom;
    for (auto& op : objects) {
        Object* o = op.get();
        if (o->type == ObjType::Model && o->phys.enabled && o->model >= 0 && o->model < (int)models.size() && models[o->model].model) (o->phys.kind == 0 ? dyn : col).push_back(o);
        else if (o->type == ObjType::Effect && o->fx == FxKind::Explosion && o->fxPush) boom.push_back(o);
    }
    if (dyn.empty()) return;

    int fps = std::max(1, proj.fps);
    int first = 1 << 30;
    for (Object* o : dyn) first = std::min(first, std::max(0, o->phys.start));
    int last = std::max(proj.frameEnd, first);
    last = std::min(last, first + std::max(60, std::min(6000, fps * 20)));   // не дольше 20 секунд: дальше тело всё равно лежит, а каждый кадр - полный evaluate
    phys_.first = first;
    phys_.last = last;

    struct Rec {
        Object* o;
        bool created = false;
        int body = -1;
        Mat4 W0, Tb0inv;
        Vec3 localC, half;
    };
    std::vector<Rec> recs;
    for (Object* o : dyn) { Rec r; r.o = o; recs.push_back(r); }

    PhysicsWorld w;
    w.setGravity({0, -9.81f, 0});
    w.setGroundY(0.f);
    w.setGroundEnabled(render.floor);
    int sub = std::max(1, (int)std::lround(120.0 / fps));
    float dtSub = 1.f / (float)fps / (float)sub;

    auto boxOf = [&](const Object& o, Vec3& centerW, Quat& q, Vec3& half, Vec3& localC) { boxOfObject(o, centerW, q, half, localC); };

    std::map<int, Mat4> prevW;
    for (int f = first - 1; f <= last; f++) {
        evaluate((float)f);
        if (f < first) { for (Rec& r : recs) prevW[r.o->id] = r.o->world; continue; }

        // тела появляются на своём стартовом кадре
        for (Rec& r : recs) {
            if (r.created || f < r.o->phys.start) continue;
            Vec3 c, half, lc;
            Quat q;
            boxOf(*r.o, c, q, half, lc);
            BodyDesc d;
            d.pos = c; d.rot = q;
            if (r.o->phys.shape == 1) { d.shape = ShapeType::Sphere; d.radius = std::max(0.02f, (half.x + half.y + half.z) / 3.f); }
            else { d.shape = ShapeType::Box; d.half = half; }
            d.mass = std::max(0.05f, r.o->phys.mass);
            d.friction = clampf(r.o->phys.friction, 0.f, 2.f);
            d.restitution = clampf(r.o->phys.bounce, 0.f, 0.98f);
            Vec3 v = r.o->phys.vel;
            if (r.o->phys.inherit && prevW.count(r.o->id)) {
                Vec3 cp = transformPoint(prevW[r.o->id] * r.o->fit, lc);
                Vec3 dv = (c - cp) * (float)fps;
                float sp = length(dv);
                if (sp > 40.f) dv = dv * (40.f / sp);
                v = v + dv;
            }
            d.vel = v;
            d.angVel = r.o->phys.spin;
            r.body = w.addBody(d);
            r.created = r.body >= 0;
            r.localC = lc; r.half = half;
            r.W0 = r.o->world;
            r.Tb0inv = inverse(translate(c) * fromQuat(q));
            phys_.mats[r.o->id];  // создаёт запись
        }

        // препятствия
        w.clearStaticBoxes();
        for (Object* o : col) {
            Vec3 c, half, lc;
            Quat q;
            boxOf(*o, c, q, half, lc);
            w.addStaticBox(c, q, half);
        }

        // взрывы толкают тела
        for (Object* e : boom) {
            if (f != e->fxStart || !e->visibleNow) continue;
            Vec3 c = transformPoint(e->world, {0, 0, 0});
            float pw = std::max(0.1f, e->fxPower), sc = std::max(0.1f, e->fxScale);
            float radius = (3.f + 5.f * pw) * sc, speed = 9.f * pw * std::sqrt(sc);
            for (Rec& r : recs) {
                if (!r.created) continue;
                const Body& b = w.bodies()[r.body];
                Vec3 dv = b.pos - c;
                float dist = length(dv);
                if (dist > radius) continue;
                float k = 1.f - dist / radius;
                Vec3 dir = normalize(dist > 1e-4f ? dv + Vec3(0, 0.35f * radius * 0.25f, 0) : Vec3(0, 1, 0));
                Vec3 side = normalize(cross(dir, Vec3(0.3f, 1, 0.2f)));
                float mass = b.invMass > 0 ? 1.f / b.invMass : 1.f;
                float size = b.shape == ShapeType::Sphere ? b.radius : length(b.half);
                w.applyImpulse(r.body, dir * (speed * k * k * mass), b.pos + side * (0.4f * size));
            }
        }

        // запись положения на начало кадра, затем шаг
        for (Rec& r : recs) {
            if (!r.created) continue;
            const Body& b = w.bodies()[r.body];
            Mat4 Tb = translate(b.pos) * fromQuat(b.rot);
            phys_.mats[r.o->id].push_back(Tb * r.Tb0inv * r.W0);
        }
        for (int k = 0; k < sub; k++) w.step(dtSub);
        for (Rec& r : recs) prevW[r.o->id] = r.o->world;
        // все тела уснули и новых не ожидается: дальше положение не меняется, остальные кадры не считаем (индекс в phys_.mats зажимается)
        bool allAsleep = true;
        for (Rec& r : recs) {
            if (!r.created) { if (f < r.o->phys.start) { allAsleep = false; break; } continue; }
            if (!w.bodies()[r.body].sleeping) { allAsleep = false; break; }
        }
        if (allAsleep && boom.empty() && f > first + 2) { phys_.last = f; break; }
    }
}

// ============================================================ выбор
bool Scene::localBox(const Object& o, Vec3& lo, Vec3& hi) const {
    if (o.type != ObjType::Model || o.model < 0 || o.model >= (int)models.size() || !models[o.model].model) return false;
    lo = models[o.model].model->bmin; hi = models[o.model].model->bmax;
    return true;
}

int Scene::pick(const Vec3& origin, const Vec3& dir, float* distOut) const {
    int best = -1;
    float bestT = 1e30f;
    for (auto& op : objects) {
        const Object& o = *op;
        Vec3 lo, hi;
        if (!o.visibleNow || !localBox(o, lo, hi)) continue;
        Mat4 inv = inverse(o.world * o.fit);
        Vec3 ro = transformPoint(inv, origin), rd = transformDir(inv, dir);
        float t0 = 0, t1 = 1e30f;
        bool ok = true;
        const float rr[3] = {ro.x, ro.y, ro.z}, dd[3] = {rd.x, rd.y, rd.z}, l[3] = {lo.x, lo.y, lo.z}, h[3] = {hi.x, hi.y, hi.z};
        for (int a = 0; a < 3 && ok; a++) {
            if (std::fabs(dd[a]) < 1e-9f) { if (rr[a] < l[a] || rr[a] > h[a]) ok = false; continue; }
            float ta = (l[a] - rr[a]) / dd[a], tb = (h[a] - rr[a]) / dd[a];
            if (ta > tb) std::swap(ta, tb);
            t0 = std::max(t0, ta); t1 = std::min(t1, tb);
            if (t0 > t1) ok = false;
        }
        if (ok && t0 < bestT) { bestT = t0; best = o.id; }
    }
    if (distOut) *distOut = bestT;
    return best;
}

// ============================================================ JSON
namespace {
struct Out {
    std::string s;
    void raw(const std::string& x) { s += x; }
    void num(double v) { char b[32]; std::snprintf(b, sizeof b, "%.7g", v); s += b; }
    void str(const std::string& x) {
        s += '"';
        for (char c : x) {
            if (c == '"' || c == '\\') { s += '\\'; s += c; }
            else if (c == '\n') s += "\\n";
            else if ((unsigned char)c < 0x20) s += ' ';
            else s += c;
        }
        s += '"';
    }
    void key(const char* k) { s += '"'; s += k; s += "\":"; }
    void vec(Vec3 v) { s += '['; num(v.x); s += ','; num(v.y); s += ','; num(v.z); s += ']'; }
    void arr3(const float* p) { vec({p[0], p[1], p[2]}); }
};
Vec3 jvec(const Json& j, Vec3 def = {}) {
    if (j.type != Json::Arr || j.size() < 3) return def;
    return {(float)j[0].number(), (float)j[1].number(), (float)j[2].number()};
}
void jarr3(const Json& j, float* out) {
    if (j.type != Json::Arr || j.size() < 3) return;
    for (int i = 0; i < 3; i++) out[i] = (float)j[i].number();
}
bool jbool(const Json& j, bool def) { return j.type == Json::Bool ? j.b : def; }
}  // namespace

std::string Scene::toJson() const {
    Out o;
    o.raw("{");
    o.key("name"); o.str(name); o.raw(",");
    o.key("nextId"); o.num(nextId_); o.raw(",");
    o.key("selected"); o.num(selected); o.raw(",");
    o.key("activeCamera"); o.num(activeCamera); o.raw(",");
    o.key("frame"); o.num(frame_); o.raw(",");
    o.key("autoKey"); o.raw(autoKey ? "true," : "false,");
    o.key("proj"); o.raw("{"); o.key("fps"); o.num(proj.fps); o.raw(","); o.key("start"); o.num(proj.frameStart); o.raw(","); o.key("end"); o.num(proj.frameEnd); o.raw(","); o.key("loop"); o.raw(proj.loop ? "true" : "false"); o.raw("},");
    const RenderSettings& r = render;
    o.key("render"); o.raw("{");
    o.key("exposure"); o.num(r.exposure); o.raw(","); o.key("contrast"); o.num(r.contrast); o.raw(","); o.key("saturation"); o.num(r.saturation); o.raw(",");
    o.key("ao"); o.raw(r.ao ? "true," : "false,"); o.key("aoStrength"); o.num(r.aoStrength); o.raw(",");
    o.key("bloom"); o.raw(r.bloom ? "true," : "false,"); o.key("bloomStrength"); o.num(r.bloomStrength); o.raw(",");
    o.key("shadows"); o.raw(r.shadows ? "true," : "false,"); o.key("shadowSoft"); o.num(r.shadowSoft); o.raw(","); o.key("contact"); o.raw(r.contactShadows ? "true," : "false,");
    o.key("skyBrightness"); o.num(r.skyBrightness); o.raw(","); o.key("todOn"); o.num(r.todOn ? 1 : 0); o.raw(","); o.key("tod"); o.num(r.tod); o.raw(",");
    o.key("weather"); o.num(r.weather); o.raw(","); o.key("weatherAmount"); o.num(r.weatherAmount); o.raw(","); o.key("weatherWind"); o.num(r.weatherWind); o.raw(",");
    o.key("todKeys"); o.raw("[");
    for (size_t i = 0; i < r.todKeys.size(); i++) { if (i) o.raw(","); o.num(r.todKeys[i].frame); o.raw(","); o.num(r.todKeys[i].hours); }
    o.raw("],"); o.key("weatherKeys"); o.raw("[");
    for (size_t i = 0; i < r.weatherKeys.size(); i++) { if (i) o.raw(","); o.num(r.weatherKeys[i].frame); o.raw(","); o.num(r.weatherKeys[i].amount); }
    o.raw("],");
    o.key("skyTop"); o.arr3(r.skyTop); o.raw(","); o.key("skyHorizon"); o.arr3(r.skyHorizon); o.raw(","); o.key("skyGround"); o.arr3(r.skyGround); o.raw(",");
    o.key("floor"); o.raw(r.floor ? "true," : "false,"); o.key("floorColor"); o.arr3(r.floorColor); o.raw(","); o.key("floorRoughness"); o.num(r.floorRoughness); o.raw(",");
    o.key("vignette"); o.raw(r.vignette ? "true," : "false,");
    o.key("rim"); o.num(r.rim); o.raw(","); o.key("specGain"); o.num(r.specGain); o.raw(",");
    o.key("dfog"); o.raw(r.dfog ? "true," : "false,"); o.key("dfogColor"); o.arr3(r.dfogColor); o.raw(","); o.key("dfogDensity"); o.num(r.dfogDensity); o.raw(","); o.key("dfogRange"); o.num(r.dfogRange); o.raw(",");
    o.key("exportW"); o.num(r.exportW); o.raw(","); o.key("exportH"); o.num(r.exportH); o.raw(",");
    o.key("mbView"); o.raw(r.mbView ? "true," : "false,"); o.key("dofView"); o.raw(r.dofView ? "true," : "false,");
    o.key("mbExport"); o.raw(r.mbExport ? "true," : "false,"); o.key("dofExport"); o.raw(r.dofExport ? "true," : "false,");
    o.key("mbShutter"); o.num(r.mbShutter); o.raw(","); o.key("mbStrength"); o.num(r.mbStrength); o.raw(",");
    if (!r.mbKeys.empty()) { o.key("mbKeys"); o.raw("["); for (size_t q = 0; q < r.mbKeys.size(); q++) { if (q) o.raw(","); o.raw("["); o.num(r.mbKeys[q].frame); o.raw(","); o.num(r.mbKeys[q].v); o.raw(","); o.num(r.mbKeys[q].ease); o.raw("]"); } o.raw("],"); } o.key("mbSamples"); o.num(r.mbSamples); o.raw(",");
    if (!r.fxClips.empty()) {
        o.key("fxClips"); o.raw("[");
        for (size_t q = 0; q < r.fxClips.size(); q++) {
            const FxClip& c = r.fxClips[q];
            if (q) o.raw(",");
            o.raw("["); o.num(c.id); o.raw(","); o.num(c.kind); o.raw(","); o.num(c.start); o.raw(","); o.num(c.end); o.raw(",");
            o.num(c.strength); o.raw(","); o.num(c.fadeIn); o.raw(","); o.num(c.fadeOut); o.raw(","); o.str(c.name); o.raw("]");
        }
        o.raw("],");
    }
    o.key("dofF"); o.num(r.dofFStop); o.raw(","); o.key("dofFocus"); o.num(r.dofFocus); o.raw(","); o.key("dofAuto"); o.raw(r.dofAuto ? "true," : "false,");
    o.key("dofTarget"); o.num(r.dofTarget); o.raw(","); o.key("dofBone"); o.num(r.dofBone); o.raw(","); o.key("dofSamples"); o.num(r.dofSamples); o.raw(",");
    o.key("vrShow"); o.raw(r.vrShow ? "true," : "false,"); o.key("vrPath"); o.str(r.vrPath); o.raw(","); o.key("vrLabel"); o.str(r.vrLabel); o.raw(",");
    o.key("vrOffset"); o.num(r.vrOffset); o.raw(","); o.key("vrOpacity"); o.num(r.vrOpacity); o.raw(","); o.key("vrMode"); o.num(r.vrMode); o.raw(","); o.key("vrFit"); o.raw(r.vrFit ? "true," : "false,");
    o.key("vrOffX"); o.num(r.vrOffX); o.raw(","); o.key("vrOffY"); o.num(r.vrOffY); o.raw(","); o.key("vrScale"); o.num(r.vrScale); o.raw(","); o.key("vrRot"); o.num(r.vrRot); o.raw(",");
    o.key("vrFlipX"); o.raw(r.vrFlipX ? "true," : "false,"); o.key("vrFlipY"); o.raw(r.vrFlipY ? "true," : "false,"); o.key("vrRot90"); o.num(r.vrRot90); o.raw(","); o.key("vrLocked"); o.raw(r.vrLocked ? "true," : "false,");
    o.key("stillSamples"); o.num(r.stillSamples); o.raw(","); o.key("videoSamples"); o.num(r.videoSamples); o.raw(","); o.key("videoBitrate"); o.num(r.videoBitrateMbps);
    o.raw("},");
    o.key("master"); o.num(masterVolume); o.raw(",");
    o.key("reverb"); o.raw("{"); o.key("on"); o.raw(reverb.on ? "true," : "false,"); o.key("dyn"); o.raw(reverb.dynamic ? "true," : "false,");
    o.key("room"); o.num(reverb.room); o.raw(","); o.key("decay"); o.num(reverb.decay); o.raw(","); o.key("damp"); o.num(reverb.damping); o.raw(",");
    o.key("wet"); o.num(reverb.wet); o.raw(","); o.key("pre"); o.num(reverb.predelay); o.raw(","); o.key("width"); o.num(reverb.width); o.raw("},");
    o.key("nextSound"); o.num(nextSoundId_); o.raw(",");
    o.key("sounds"); o.raw("[");
    for (size_t i = 0; i < sounds.size(); i++) {
        const SoundClip& c = sounds[i];
        if (i) o.raw(",");
        o.raw("{"); o.key("id"); o.num(c.id); o.raw(","); o.key("name"); o.str(c.name); o.raw(","); o.key("path"); o.str(c.path); o.raw(",");
        o.key("start"); o.num(c.start); o.raw(","); o.key("in"); o.num(c.trimIn); o.raw(","); o.key("out"); o.num(c.trimOut); o.raw(",");
        o.key("vol"); o.num(c.volume); o.raw(","); o.key("fi"); o.num(c.fadeIn); o.raw(","); o.key("fo"); o.num(c.fadeOut); o.raw(",");
        o.key("loop"); o.raw(c.loop ? "true," : "false,"); o.key("mute"); o.raw(c.mute ? "true," : "false,"); o.key("send"); o.num(c.send); o.raw(",");
        o.key("spatial"); o.raw(c.spatial ? "true," : "false,"); o.key("obj"); o.num(c.object); o.raw("}");
    }
    o.raw("],");
    o.key("objects"); o.raw("[");
    for (size_t i = 0; i < objects.size(); i++) {
        const Object& b = *objects[i];
        if (i) o.raw(",");
        o.raw("{");
        o.key("id"); o.num(b.id); o.raw(","); o.key("name"); o.str(b.name); o.raw(","); o.key("type"); o.num((int)b.type); o.raw(",");
        o.key("visible"); o.raw(b.visible ? "true," : "false,");
        o.key("t"); o.vec(b.t); o.raw(","); o.key("r"); o.vec(b.r); o.raw(","); o.key("s"); o.vec(b.s); o.raw(",");
        o.key("keys"); o.raw("[");
        for (size_t k = 0; k < b.keys.size(); k++) {
            const TKey& tk = b.keys[k];
            if (k) o.raw(",");
            o.raw("{"); o.key("f"); o.num(tk.frame); o.raw(","); o.key("t"); o.vec(tk.t); o.raw(","); o.key("r"); o.vec(tk.r); o.raw(","); o.key("s"); o.vec(tk.s); o.raw(","); o.key("e"); o.num(tk.ease);
            if (tk.ease == 3) { o.raw(","); o.key("bz"); o.raw("["); o.num(tk.bz[0]); o.raw(","); o.num(tk.bz[1]); o.raw(","); o.num(tk.bz[2]); o.raw(","); o.num(tk.bz[3]); o.raw("]"); }
            o.raw("}");
        }
        o.raw("],"); o.key("parents"); o.raw("[");
        for (size_t k = 0; k < b.parents.size(); k++) {
            const ParentKey& pk = b.parents[k];
            if (k) o.raw(",");
            o.raw("{"); o.key("f"); o.num(pk.frame); o.raw(","); o.key("p"); o.num(pk.parent); o.raw(","); o.key("n"); o.num(pk.node); o.raw(","); o.key("m"); o.raw("[");
            for (int q = 0; q < 16; q++) { if (q) o.raw(","); o.num(pk.offset.m[q]); }
            o.raw("]}");
        }
        o.raw("],"); o.key("clips"); o.raw("[");
        for (size_t k = 0; k < b.clipKeys.size(); k++) {
            const ClipKey& ck = b.clipKeys[k];
            if (k) o.raw(",");
            o.raw("{"); o.key("f"); o.num(ck.frame); o.raw(","); o.key("c"); o.num(ck.clip); o.raw(","); o.key("sp"); o.num(ck.speed); o.raw(","); o.key("l"); o.raw(ck.loop ? "true}" : "false}");
        }
        o.raw("],"); o.key("vis"); o.raw("[");
        for (size_t k = 0; k < b.visKeys.size(); k++) {
            if (k) o.raw(",");
            o.raw("{"); o.key("f"); o.num(b.visKeys[k].frame); o.raw(","); o.key("v"); o.raw(b.visKeys[k].visible ? "true}" : "false}");
        }
        o.raw("],");
        o.key("model"); o.num(b.model); o.raw(",");
        o.key("fit"); o.raw("[");
        for (int q = 0; q < 16; q++) { if (q) o.raw(","); o.num(b.fit.m[q]); }
        o.raw("],");
        o.key("matOverride"); o.raw(b.matOverride ? "true," : "false,"); o.key("color"); o.arr3(b.color); o.raw(",");
        o.key("metallic"); o.num(b.metallic); o.raw(","); o.key("roughness"); o.num(b.roughness); o.raw(","); o.key("emission"); o.num(b.emission); o.raw(",");
        if (!b.meshXf.empty()) {   // движение отдельных мешей: ключи [кадр,tx,ty,tz,rx,ry,rz,sx,sy,sz,ease] и физика меша
            o.key("meshXf"); o.raw("[");
            for (size_t q = 0; q < b.meshXf.size(); q++) {
                const MeshXf& x = b.meshXf[q];
                if (q) o.raw(",");
                o.raw("{"); o.key("m"); o.num(x.mesh); o.raw(","); o.key("bk"); o.num(x.bakedFrom); o.raw(",");
                o.key("ph"); o.raw("["); o.num(x.phys.enabled ? 1 : 0); o.raw(","); o.num(x.phys.start); o.raw(","); o.num(x.phys.shape); o.raw(","); o.num(x.phys.bounce); o.raw(","); o.num(x.phys.friction); o.raw(",");
                o.num(x.phys.inherit ? 1 : 0); o.raw(","); o.num(x.phys.collide ? 1 : 0); o.raw(","); o.num(x.phys.vel.x); o.raw(","); o.num(x.phys.vel.y); o.raw(","); o.num(x.phys.vel.z); o.raw("],");
                o.key("k"); o.raw("[");
                for (size_t i = 0; i < x.keys.size(); i++) {
                    const TKey& k = x.keys[i];
                    if (i) o.raw(",");
                    o.num(k.frame); o.raw(","); o.num(k.t.x); o.raw(","); o.num(k.t.y); o.raw(","); o.num(k.t.z); o.raw(","); o.num(k.r.x); o.raw(","); o.num(k.r.y); o.raw(","); o.num(k.r.z); o.raw(",");
                    o.num(k.s.x); o.raw(","); o.num(k.s.y); o.raw(","); o.num(k.s.z); o.raw(","); o.num(k.ease);
                }
                o.raw("]}");
            }
            o.raw("],");
        }
        if (!b.hideMesh.empty()) { o.key("hideMesh"); o.raw("["); for (size_t q = 0; q < b.hideMesh.size(); q++) { if (q) o.raw(","); o.raw(std::to_string(b.hideMesh[q])); } o.raw("],"); }
        o.key("castShadow"); o.raw(b.castShadow ? "true," : "false,"); o.key("glass"); o.raw(b.glass ? "true," : "false,"); o.key("glassAlpha"); o.num(b.glassAlpha); o.raw(","); o.key("normalMul"); o.num(b.normalMul); o.raw(","); o.key("fxTarget"); o.num(b.fxTarget); o.raw(",");
        if (!b.video.path.empty() || b.video.fx != 1 || b.video.start != 1) {
            const VideoSettings& v = b.video;
            o.key("video"); o.raw("{"); o.key("path"); o.str(v.path); o.raw(","); o.key("label"); o.str(v.label); o.raw(",");
            o.key("start"); o.num(v.start); o.raw(","); o.key("loop"); o.raw(v.loop ? "true," : "false,"); o.key("speed"); o.num(v.speed); o.raw(",");
            o.key("fx"); o.num(v.fx); o.raw(","); o.key("fxAmount"); o.num(v.fxAmount); o.raw(","); o.key("glow"); o.num(v.glow); o.raw(",");
            o.key("spill"); o.raw(v.spill ? "true," : "false,");
            o.key("audio"); o.raw(v.audio ? "true," : "false,"); o.key("aVol"); o.num(v.audioVol); o.raw(","); o.key("aSend"); o.num(v.audioSend); o.raw(","); o.key("aSpatial"); o.raw(v.audioSpatial ? "true" : "false"); o.raw("},");
        }
        if (b.type == ObjType::Model && (b.blood.progress > 0.f || !b.bloodKeys.empty() || !b.blood.maskPath.empty() || !b.texSlots.empty() || !b.texKeys.empty() || b.swapTex >= 0 || b.blood.target != -1)) {
            const BloodSettings& bl = b.blood;
            o.key("blood"); o.raw("{"); o.key("p"); o.num(bl.progress); o.raw(",");
            o.key("color"); o.raw("["); o.num(bl.color[0]); o.raw(","); o.num(bl.color[1]); o.raw(","); o.num(bl.color[2]); o.raw("],");
            o.key("scale"); o.num(bl.scale); o.raw(","); o.key("seed"); o.num(bl.seed); o.raw(","); o.key("ox"); o.num(bl.ox); o.raw(","); o.key("oy"); o.num(bl.oy); o.raw(",");
            o.key("dry"); o.num(bl.dry); o.raw(","); o.key("gloss"); o.num(bl.gloss); o.raw(","); o.key("mask"); o.str(bl.maskPath); o.raw(","); o.key("target"); o.num(bl.target); o.raw(",");
            o.key("keys"); o.raw("[");
            for (size_t i = 0; i < b.bloodKeys.size(); i++) { if (i) o.raw(","); o.num(b.bloodKeys[i].frame); o.raw(","); o.num(b.bloodKeys[i].v); o.raw(","); o.num(b.bloodKeys[i].ease); }
            o.raw("],"); o.key("swapTex"); o.num(b.swapTex); o.raw(","); o.key("slots"); o.raw("[");
            for (size_t i = 0; i < b.texSlots.size(); i++) { if (i) o.raw(","); o.str(b.texSlots[i]); }
            o.raw("],"); o.key("texKeys"); o.raw("[");
            for (size_t i = 0; i < b.texKeys.size(); i++) { if (i) o.raw(","); o.num(b.texKeys[i].frame); o.raw(","); o.num(b.texKeys[i].slot); }
            o.raw("]},");
        }
        o.key("light"); o.num((int)b.light); o.raw(","); o.key("lcolor"); o.arr3(b.lcolor); o.raw(","); o.key("energy"); o.num(b.energy); o.raw(","); o.key("lradius"); o.num(b.lradius); o.raw(","); o.key("lfall"); o.num(b.lfall); o.raw(","); o.key("spotAngle"); o.num(b.spotAngle); o.raw(","); o.key("spotSoft"); o.num(b.spotSoft); o.raw(","); o.key("beam"); o.num(b.beam); o.raw(",");
        o.key("fov"); o.num(b.fovDeg); o.raw(",");
        if (b.type == ObjType::Camera && (!b.fovKeys.empty() || b.lookAtId >= 0 || b.shake > 0.f)) {
            o.key("cam"); o.raw("{"); o.key("look"); o.num(b.lookAtId); o.raw(","); o.key("shake"); o.num(b.shake); o.raw(","); o.key("shakeSpeed"); o.num(b.shakeSpeed); o.raw(",");
            o.key("fovKeys"); o.raw("[");
            for (size_t i = 0; i < b.fovKeys.size(); i++) { if (i) o.raw(","); o.num(b.fovKeys[i].frame); o.raw(","); o.num(b.fovKeys[i].v); o.raw(","); o.num(b.fovKeys[i].ease); }
            o.raw("]},");
        }
        if (b.type == ObjType::Camera && (b.lbOn || !b.lbKeys.empty())) {
            o.key("lb"); o.raw("["); o.num(b.lbOn ? 1 : 0); o.raw(","); o.num(b.lbFormat); o.raw(","); o.num(b.lbPass);
            for (auto& k : b.lbKeys) { o.raw(","); o.num(k.frame); o.raw(","); o.num(k.v); o.raw(","); o.num(k.ease); }
            o.raw("],");
        }
        o.key("fx"); o.num((int)b.fx); o.raw(","); o.key("fxStart"); o.num(b.fxStart); o.raw(","); o.key("fxEnd"); o.num(b.fxEnd); o.raw(",");
        o.key("fxScale"); o.num(b.fxScale); o.raw(","); o.key("fxRate"); o.num(b.fxRate); o.raw(",");
        o.key("fxVar"); o.num(b.fxVariant); o.raw(","); o.key("fxPower"); o.num(b.fxPower); o.raw(","); o.key("fxPush"); o.raw(b.fxPush ? "true," : "false,");
        if (b.type == ObjType::Effect) {
            o.key("fxb"); o.raw("{"); o.key("count"); o.num(b.fxCount); o.raw(","); o.key("focus"); o.num(b.fxFocus); o.raw(","); o.key("bounce"); o.num(b.fxBounce); o.raw(",");
            o.key("fric"); o.num(b.fxFriction); o.raw(","); o.key("color"); o.vec(Vec3(b.fxColor[0], b.fxColor[1], b.fxColor[2])); o.raw("},");
        }
        o.key("phys"); o.raw("{"); o.key("on"); o.raw(b.phys.enabled ? "true," : "false,"); o.key("kind"); o.num(b.phys.kind); o.raw(",");
        o.key("shape"); o.num(b.phys.shape); o.raw(","); o.key("mass"); o.num(b.phys.mass); o.raw(","); o.key("bounce"); o.num(b.phys.bounce); o.raw(",");
        o.key("fric"); o.num(b.phys.friction); o.raw(","); o.key("start"); o.num(b.phys.start); o.raw(","); o.key("end"); o.num(b.phys.end); o.raw(","); o.key("inherit"); o.raw(b.phys.inherit ? "true," : "false,");
        o.key("vel"); o.vec(b.phys.vel); o.raw(","); o.key("spin"); o.vec(b.phys.spin); o.raw("},");
        o.key("rag"); o.raw("{"); o.key("on"); o.raw(b.rag.enabled ? "true," : "false,"); o.key("start"); o.num(b.rag.start); o.raw(","); o.key("end"); o.num(b.rag.end); o.raw(",");
        o.key("mass"); o.num(b.rag.mass); o.raw(","); o.key("fric"); o.num(b.rag.friction); o.raw(","); o.key("bounce"); o.num(b.rag.bounce); o.raw(",");
        o.key("limit"); o.num(b.rag.limit); o.raw(","); o.key("thick"); o.num(b.rag.thick); o.raw(","); o.key("inherit"); o.raw(b.rag.inherit ? "true," : "false,");
        o.key("push"); o.vec(b.rag.push); o.raw("},");
        o.key("sec"); o.raw("{"); o.key("on"); o.raw(b.sec.enabled ? "true," : "false,"); o.key("start"); o.num(b.sec.start); o.raw(","); o.key("end"); o.num(b.sec.end); o.raw(","); o.key("stiff"); o.num(b.sec.stiffness); o.raw(",");
        o.key("damp"); o.num(b.sec.damping); o.raw(","); o.key("grav"); o.num(b.sec.gravity); o.raw(","); o.key("amount"); o.num(b.sec.amount); o.raw("},");
        o.key("cloth"); o.raw("{"); o.key("on"); o.raw(b.cloth.enabled ? "true," : "false,"); o.key("start"); o.num(b.cloth.start); o.raw(","); o.key("end"); o.num(b.cloth.end); o.raw(","); o.key("pinSide"); o.num(b.cloth.pinSide); o.raw(",");
        o.key("pin"); o.num(b.cloth.pin); o.raw(","); o.key("stiff"); o.num(b.cloth.stiffness); o.raw(","); o.key("shape"); o.num(b.cloth.shape); o.raw(",");
        o.key("damp"); o.num(b.cloth.damping); o.raw(","); o.key("grav"); o.num(b.cloth.gravity); o.raw(","); o.key("wind"); o.num(b.cloth.wind); o.raw(",");
        o.key("windDir"); o.num(b.cloth.windDir); o.raw(","); o.key("collide"); o.raw(b.cloth.collide ? "true," : "false,"); o.key("margin"); o.num(b.cloth.margin); o.raw(","); o.key("parts"); o.raw("["); for (size_t q = 0; q < b.cloth.meshes.size(); q++) { if (q) o.raw(","); o.num(b.cloth.meshes[q]); } o.raw("]},");
        o.key("bones"); o.raw("[");
        for (size_t k = 0; k < b.boneTracks.size(); k++) {
            const BoneTrack& tr = b.boneTracks[k];
            if (k) o.raw(",");
            o.raw("{"); o.key("n"); o.num(tr.node); o.raw(","); o.key("k"); o.raw("[");
            for (size_t q = 0; q < tr.keys.size(); q++) {
                const BoneKey& bk = tr.keys[q];
                if (q) o.raw(",");
                o.raw("{"); o.key("f"); o.num(bk.frame); o.raw(","); o.key("t"); o.vec(bk.t); o.raw(","); o.key("q"); o.raw("[");
                o.num(bk.r.x); o.raw(","); o.num(bk.r.y); o.raw(","); o.num(bk.r.z); o.raw(","); o.num(bk.r.w); o.raw("],"); o.key("e"); o.num(bk.ease);
                if (bk.ease == 3) { o.raw(","); o.key("bz"); o.raw("["); o.num(bk.bz[0]); o.raw(","); o.num(bk.bz[1]); o.raw(","); o.num(bk.bz[2]); o.raw(","); o.num(bk.bz[3]); o.raw("]"); }
                o.raw("}");
            }
            o.raw("]}");
        }
        o.raw("]");
        if (!b.matKeys.empty()) {
            o.raw(","); o.key("matKeys"); o.raw("[");
            for (size_t k = 0; k < b.matKeys.size(); k++) {
                const MatKey& mk = b.matKeys[k];
                if (k) o.raw(",");
                o.raw("{"); o.key("f"); o.num(mk.frame); o.raw(","); o.key("c"); o.vec(Vec3(mk.color[0], mk.color[1], mk.color[2])); o.raw(",");
                o.key("m"); o.num(mk.metallic); o.raw(","); o.key("r"); o.num(mk.roughness); o.raw(","); o.key("t"); o.num(mk.transp); o.raw("}");
            }
            o.raw("]");
        }
        if (!b.meshMat.empty()) {
            o.raw(","); o.key("meshMat"); o.raw("[");
            for (size_t k = 0; k < b.meshMat.size(); k++) {
                const MeshMat& mm = b.meshMat[k];
                if (k) o.raw(",");
                o.raw("{"); o.key("i"); o.num(mm.mesh); o.raw(","); o.key("on"); o.raw(mm.tint ? "true," : "false,");
                o.key("c"); o.vec(Vec3(mm.color[0], mm.color[1], mm.color[2])); o.raw(",");
                o.key("m"); o.num(mm.metallic); o.raw(","); o.key("r"); o.num(mm.roughness); o.raw(","); o.key("t"); o.num(mm.transp); o.raw(",");
                o.key("tex"); o.str(mm.texPath); o.raw("}");
            }
            o.raw("]");
        }
        if (!b.texOverride.empty()) { o.raw(","); o.key("texOverride"); o.str(b.texOverride); }
        if (!b.gameClips.empty()) {
            o.raw(","); o.key("gameClips"); o.raw("[");
            for (size_t k = 0; k < b.gameClips.size(); k++) {
                const GameClip& gc = b.gameClips[k];
                if (k) o.raw(",");
                o.raw("{"); o.key("id"); o.num(gc.id); o.raw(","); o.key("n"); o.str(gc.name); o.raw(","); o.key("s"); o.num(gc.start); o.raw(","); o.key("e"); o.num(gc.end); o.raw("}");
            }
            o.raw("]");
        }
        if (!b.texPathKeys.empty()) {
            o.raw(","); o.key("texPathKeys"); o.raw("[");
            for (size_t k = 0; k < b.texPathKeys.size(); k++) {
                const TexPathKey& tk = b.texPathKeys[k];
                if (k) o.raw(",");
                o.raw("{"); o.key("f"); o.num(tk.frame); o.raw(","); o.key("m"); o.num(tk.mesh); o.raw(","); o.key("p"); o.str(tk.path); o.raw("}");
            }
            o.raw("]");
        }
        if (!b.ik.empty()) {
            o.raw(","); o.key("ik"); o.raw("[");
            for (size_t k = 0; k < b.ik.size(); k++) {
                const IkChain& c = b.ik[k];
                if (k) o.raw(",");
                o.raw("{"); o.key("on"); o.raw(c.enabled ? "true," : "false,"); o.key("kind"); o.num(c.kind); o.raw(",");
                o.key("r"); o.num(c.root); o.raw(","); o.key("m"); o.num(c.mid); o.raw(","); o.key("t"); o.num(c.tip); o.raw(",");
                o.key("tg"); o.vec(c.target); o.raw(","); o.key("pl"); o.vec(c.pole); o.raw(","); o.key("w"); o.num(c.weight); o.raw(","); o.key("k"); o.raw("[");
                for (size_t q = 0; q < c.keys.size(); q++) {
                    if (q) o.raw(",");
                    o.raw("{"); o.key("f"); o.num(c.keys[q].frame); o.raw(","); o.key("tg"); o.vec(c.keys[q].target); o.raw(","); o.key("pl"); o.vec(c.keys[q].pole); o.raw("}");
                }
                o.raw("]}");
            }
            o.raw("]");
        }
        o.raw("}");
    }
    o.raw("]}");
    return o.s;
}

bool Scene::applyScene(const Json& j, std::string* err) {
    if (j.type != Json::Obj) { if (err) *err = "не сцена"; return false; }
    std::vector<std::unique_ptr<Object>> newObjs;
    for (size_t i = 0; i < j["objects"].size(); i++) {
        const Json& b = j["objects"][i];
        std::unique_ptr<Object> o(new Object());
        o->id = b["id"].integer(0);
        o->name = b["name"].string();
        o->type = (ObjType)clampf((float)b["type"].integer(0), 0, 3);
        o->visible = jbool(b["visible"], true);
        o->t = jvec(b["t"]); o->r = jvec(b["r"]); o->s = jvec(b["s"], {1, 1, 1});
        for (size_t k = 0; k < b["keys"].size(); k++) {
            const Json& e = b["keys"][k];
            TKey tk; tk.frame = e["f"].integer(1); tk.t = jvec(e["t"]); tk.r = jvec(e["r"]); tk.s = jvec(e["s"], {1, 1, 1}); tk.ease = e["e"].integer(1);
            if (e["bz"].size() == 4) for (int q = 0; q < 4; q++) tk.bz[q] = (float)e["bz"][(size_t)q].number();
            o->keys.push_back(tk);
        }
        sortKeys(o->keys);
        for (size_t k = 0; k < b["parents"].size(); k++) {
            const Json& e = b["parents"][k];
            ParentKey pk; pk.frame = e["f"].integer(1); pk.parent = e["p"].integer(-1); pk.node = e["n"].integer(-1);
            if (e["m"].size() == 16) for (int q = 0; q < 16; q++) pk.offset.m[q] = (float)e["m"][q].number();
            o->parents.push_back(pk);
        }
        for (size_t k = 0; k < b["clips"].size(); k++) {
            const Json& e = b["clips"][k];
            ClipKey ck; ck.frame = e["f"].integer(1); ck.clip = e["c"].integer(-1); ck.speed = (float)e["sp"].number(1); ck.loop = jbool(e["l"], true);
            o->clipKeys.push_back(ck);
        }
        for (size_t k = 0; k < b["vis"].size(); k++) {
            VisKey vk; vk.frame = b["vis"][k]["f"].integer(1); vk.visible = jbool(b["vis"][k]["v"], true);
            o->visKeys.push_back(vk);
        }
        o->model = b["model"].integer(-1);
        if (b["fit"].size() == 16) for (int q = 0; q < 16; q++) o->fit.m[q] = (float)b["fit"][q].number();
        o->matOverride = jbool(b["matOverride"], false);
        jarr3(b["color"], o->color);
        o->metallic = (float)b["metallic"].number(0); o->roughness = (float)b["roughness"].number(0.5); o->emission = (float)b["emission"].number(0);
        o->castShadow = jbool(b["castShadow"], true);
        for (size_t q = 0; q < b["hideMesh"].size(); q++) o->hideMesh.push_back((int)b["hideMesh"][q].number());
        for (size_t q = 0; q < b["meshXf"].size(); q++) {
            const auto& xj = b["meshXf"][q];
            MeshXf x;
            x.mesh = xj["m"].integer(0); x.bakedFrom = xj["bk"].integer(0);
            const auto& pj = xj["ph"];
            if (pj.size() >= 10) {
                x.phys.enabled = pj[0].integer(0) != 0; x.phys.start = pj[1].integer(1); x.phys.shape = pj[2].integer(0);
                x.phys.bounce = (float)pj[3].number(0.3); x.phys.friction = (float)pj[4].number(0.6);
                x.phys.inherit = pj[5].integer(1) != 0; x.phys.collide = pj[6].integer(1) != 0;
                x.phys.vel = Vec3((float)pj[7].number(0), (float)pj[8].number(0), (float)pj[9].number(0));
            }
            const auto& kj = xj["k"];
            for (size_t i = 0; i + 10 < kj.size(); i += 11) {
                TKey k;
                k.frame = kj[i].integer(1);
                k.t = Vec3((float)kj[i + 1].number(0), (float)kj[i + 2].number(0), (float)kj[i + 3].number(0));
                k.r = Vec3((float)kj[i + 4].number(0), (float)kj[i + 5].number(0), (float)kj[i + 6].number(0));
                k.s = Vec3((float)kj[i + 7].number(1), (float)kj[i + 8].number(1), (float)kj[i + 9].number(1));
                k.ease = kj[i + 10].integer(1);
                x.keys.push_back(k);
            }
            o->meshXf.push_back(x);
        }
        o->normalMul = (float)b["normalMul"].number(1.0);
        {
            const Json& vj = b["video"];
            if (vj["path"].type == Json::Str) o->video.path = vj["path"].string();
            if (vj["label"].type == Json::Str) o->video.label = vj["label"].string();
            o->video.start = vj["start"].integer(1); o->video.loop = jbool(vj["loop"], true); o->video.speed = (float)vj["speed"].number(1);
            o->video.fx = std::max(0, std::min((int)VFX_COUNT - 1, vj["fx"].integer(1))); o->video.fxAmount = (float)vj["fxAmount"].number(0.7);
            o->video.glow = (float)vj["glow"].number(1.6); o->video.spill = jbool(vj["spill"], true);
            o->video.audio = jbool(vj["audio"], true); o->video.audioVol = (float)vj["aVol"].number(1); o->video.audioSend = (float)vj["aSend"].number(0.3); o->video.audioSpatial = jbool(vj["aSpatial"], true);
        }
        {
            const Json& bj = b["blood"];
            BloodSettings& bl = o->blood;
            bl.progress = (float)bj["p"].number(0); jarr3(bj["color"], bl.color);
            bl.scale = (float)bj["scale"].number(3); bl.seed = (float)bj["seed"].number(1); bl.ox = (float)bj["ox"].number(0.5); bl.oy = (float)bj["oy"].number(0.5);
            bl.dry = (float)bj["dry"].number(0.1); bl.gloss = (float)bj["gloss"].number(0.85); bl.target = bj["target"].integer(-1);
            if (bj["mask"].type == Json::Str) bl.maskPath = bj["mask"].string();
            for (size_t i = 0; i + 2 < bj["keys"].size(); i += 3) { ScalarKey k; k.frame = bj["keys"][i].integer(1); k.v = (float)bj["keys"][i + 1].number(0); k.ease = bj["keys"][i + 2].integer(1); o->bloodKeys.push_back(k); }
            std::sort(o->bloodKeys.begin(), o->bloodKeys.end(), [](const ScalarKey& a, const ScalarKey& c) { return a.frame < c.frame; });
            o->swapTex = bj["swapTex"].integer(-1);
            for (size_t i = 0; i < bj["slots"].size(); i++) if (bj["slots"][i].type == Json::Str) o->texSlots.push_back(bj["slots"][i].string());
            for (size_t i = 0; i + 1 < bj["texKeys"].size(); i += 2) { TexKey k; k.frame = bj["texKeys"][i].integer(1); k.slot = bj["texKeys"][i + 1].integer(0); o->texKeys.push_back(k); }
        }
        o->glass = jbool(b["glass"], false); o->glassAlpha = (float)b["glassAlpha"].number(0.16); o->fxTarget = b["fxTarget"].integer(-1);
        o->light = (LightKind)b["light"].integer(1);
        jarr3(b["lcolor"], o->lcolor);
        o->energy = (float)b["energy"].number(20); o->lradius = (float)b["lradius"].number(8); o->lfall = (float)b["lfall"].number(2);
        o->spotAngle = (float)b["spotAngle"].number(30); o->spotSoft = (float)b["spotSoft"].number(0.3); o->beam = (float)b["beam"].number(0.25);
        o->fovDeg = (float)b["fov"].number(40);
        {
            const Json& cj = b["cam"];
            o->lookAtId = cj["look"].integer(-1); o->shake = (float)cj["shake"].number(0); o->shakeSpeed = (float)cj["shakeSpeed"].number(1);
            for (size_t i = 0; i + 2 < cj["fovKeys"].size(); i += 3) { ScalarKey k; k.frame = cj["fovKeys"][i].integer(1); k.v = (float)cj["fovKeys"][i + 1].number(40); k.ease = cj["fovKeys"][i + 2].integer(1); o->fovKeys.push_back(k); }
            std::sort(o->fovKeys.begin(), o->fovKeys.end(), [](const ScalarKey& a, const ScalarKey& c) { return a.frame < c.frame; });
        }
        {
            const Json& lj = b["lb"];
            if (lj.size() >= 3) {
                o->lbOn = lj[0].integer(0) != 0; o->lbFormat = std::max(0, std::min(2, lj[1].integer(0))); o->lbPass = clampf((float)lj[2].number(0.85), 0.5f, 1.f);
                for (size_t i = 3; i + 2 < lj.size(); i += 3) { ScalarKey k; k.frame = lj[i].integer(1); k.v = (float)lj[i + 1].number(1); k.ease = lj[i + 2].integer(1); o->lbKeys.push_back(k); }
                std::sort(o->lbKeys.begin(), o->lbKeys.end(), [](const ScalarKey& a, const ScalarKey& c) { return a.frame < c.frame; });
            }
        }
        o->fx = (FxKind)clampf((float)b["fx"].integer(0), 0, (float)(kFxKinds - 1));
        o->fxVariant = b["fxVar"].integer(0); o->fxPower = (float)b["fxPower"].number(1); o->fxPush = jbool(b["fxPush"], true);
        {
            const Json& fj = b["fxb"];
            o->fxCount = std::max(2, std::min(400, fj["count"].integer(24))); o->fxFocus = (float)fj["focus"].number(0.7); o->fxBounce = (float)fj["bounce"].number(0.25); o->fxFriction = (float)fj["fric"].number(0.6);
            if (fj["color"].size() >= 3) { Vec3 c = jvec(fj["color"]); o->fxColor[0] = c.x; o->fxColor[1] = c.y; o->fxColor[2] = c.z; }
        }
        {
            const Json& pj = b["phys"];
            o->phys.enabled = jbool(pj["on"], false); o->phys.kind = pj["kind"].integer(0); o->phys.shape = pj["shape"].integer(0);
            o->phys.mass = (float)pj["mass"].number(1); o->phys.bounce = (float)pj["bounce"].number(0.3); o->phys.friction = (float)pj["fric"].number(0.6);
            o->phys.start = pj["start"].integer(1); o->phys.end = pj["end"].integer(0); o->phys.inherit = jbool(pj["inherit"], true);
            o->phys.vel = jvec(pj["vel"]); o->phys.spin = jvec(pj["spin"]);
        }
        {
            const Json& rj = b["rag"];
            o->rag.enabled = jbool(rj["on"], false); o->rag.start = rj["start"].integer(1); o->rag.end = rj["end"].integer(0); o->rag.mass = (float)rj["mass"].number(60);
            o->rag.friction = (float)rj["fric"].number(0.8); o->rag.bounce = (float)rj["bounce"].number(0.05); o->rag.limit = (float)rj["limit"].number(70);
            o->rag.thick = (float)rj["thick"].number(1); o->rag.inherit = jbool(rj["inherit"], true); o->rag.push = jvec(rj["push"]);
            const Json& sj = b["sec"];
            o->sec.enabled = jbool(sj["on"], false); o->sec.start = sj["start"].integer(0); o->sec.end = sj["end"].integer(0); o->sec.stiffness = (float)sj["stiff"].number(40); o->sec.damping = (float)sj["damp"].number(5);
            o->sec.gravity = (float)sj["grav"].number(0.5); o->sec.amount = (float)sj["amount"].number(1);
            const Json& cj = b["cloth"];
            o->cloth.enabled = jbool(cj["on"], false); o->cloth.start = cj["start"].integer(0); o->cloth.end = cj["end"].integer(0); o->cloth.pinSide = cj["pinSide"].integer(0); o->cloth.pin = (float)cj["pin"].number(0.12);
            o->cloth.stiffness = (float)cj["stiff"].number(0.8); o->cloth.shape = (float)cj["shape"].number(0.12); o->cloth.damping = (float)cj["damp"].number(0.03);
            o->cloth.meshes.clear(); for (size_t q = 0; q < cj["parts"].size(); q++) o->cloth.meshes.push_back(cj["parts"][q].integer(0));
            o->cloth.gravity = (float)cj["grav"].number(1); o->cloth.wind = (float)cj["wind"].number(0); o->cloth.windDir = (float)cj["windDir"].number(0); o->cloth.collide = jbool(cj["collide"], true); o->cloth.margin = (float)cj["margin"].number(0.008);
            for (size_t k = 0; k < b["bones"].size(); k++) {
                const Json& e = b["bones"][k];
                BoneTrack tr; tr.node = e["n"].integer(-1);
                for (size_t q = 0; q < e["k"].size(); q++) {
                    const Json& kk = e["k"][q];
                    BoneKey bk; bk.frame = kk["f"].integer(1); bk.t = jvec(kk["t"]); bk.ease = kk["e"].integer(1);
                    if (kk["bz"].size() == 4) for (int q = 0; q < 4; q++) bk.bz[q] = (float)kk["bz"][(size_t)q].number();
                    if (kk["q"].size() == 4) bk.r = normalize(Quat((float)kk["q"][0].number(), (float)kk["q"][1].number(), (float)kk["q"][2].number(), (float)kk["q"][3].number()));
                    tr.keys.push_back(bk);
                }
                if (tr.node >= 0 && !tr.keys.empty()) o->boneTracks.push_back(tr);
            }
            for (size_t k = 0; k < b["matKeys"].size(); k++) {
                const Json& e = b["matKeys"][k];
                MatKey mk;
                mk.frame = e["f"].integer(1);
                Vec3 c = jvec(e["c"], {1, 1, 1});
                mk.color[0] = c.x; mk.color[1] = c.y; mk.color[2] = c.z;
                mk.metallic = (float)e["m"].number(0); mk.roughness = (float)e["r"].number(0.5); mk.transp = (float)e["t"].number(0);
                o->matKeys.push_back(mk);
            }
            for (size_t k = 0; k < b["meshMat"].size(); k++) {
                const Json& e = b["meshMat"][k];
                MeshMat mm;
                mm.mesh = e["i"].integer(0); mm.tint = jbool(e["on"], false);
                Vec3 c = jvec(e["c"], {1, 1, 1});
                mm.color[0] = c.x; mm.color[1] = c.y; mm.color[2] = c.z;
                mm.metallic = (float)e["m"].number(0); mm.roughness = (float)e["r"].number(0.5); mm.transp = (float)e["t"].number(0);
                mm.texPath = e["tex"].str;
                o->meshMat.push_back(mm);
            }
            o->texOverride = b["texOverride"].str;
            o->gameClips.clear(); o->gameClipNext = 1;
            for (size_t k = 0; k < b["gameClips"].size(); k++) {
                const Json& e = b["gameClips"][k];
                GameClip gc; gc.id = e["id"].integer(1); gc.name = e["n"].str; gc.start = e["s"].integer(1); gc.end = e["e"].integer(1);
                o->gameClipNext = std::max(o->gameClipNext, gc.id + 1);
                o->gameClips.push_back(gc);
            }
            o->texPathKeys.clear();
            for (size_t k = 0; k < b["texPathKeys"].size(); k++) {
                const Json& e = b["texPathKeys"][k];
                TexPathKey tk; tk.frame = e["f"].integer(1); tk.mesh = e["m"].integer(-1); tk.path = e["p"].str;
                o->texPathKeys.push_back(tk);
            }
            for (size_t k = 0; k < b["ik"].size(); k++) {
                const Json& e = b["ik"][k];
                IkChain c;
                c.enabled = jbool(e["on"], false); c.kind = e["kind"].integer(0); c.root = e["r"].integer(-1); c.mid = e["m"].integer(-1); c.tip = e["t"].integer(-1);
                c.target = jvec(e["tg"]); c.pole = jvec(e["pl"]); c.weight = (float)e["w"].number(1);
                for (size_t q = 0; q < e["k"].size(); q++) {
                    IkKey ik; ik.frame = e["k"][q]["f"].integer(1); ik.target = jvec(e["k"][q]["tg"]); ik.pole = jvec(e["k"][q]["pl"]);
                    c.keys.push_back(ik);
                }
                if (c.root >= 0) o->ik.push_back(c);
            }
        }
        o->fxStart = b["fxStart"].integer(1); o->fxEnd = b["fxEnd"].integer(120); o->fxScale = (float)b["fxScale"].number(1); o->fxRate = b["fxRate"].integer(0);
        if (o->type == ObjType::Model && (o->model < 0 || o->model >= (int)models.size())) continue;  // модель потеряна
        newObjs.push_back(std::move(o));
    }
    objects = std::move(newObjs);
    for (auto& o : objects)   // ссылки на отсутствующего родителя (или на себя) превращаются в «отцеплен»
        for (auto& pk : o->parents)
            if (pk.parent >= 0 && (pk.parent == o->id || !find(pk.parent))) { pk.parent = -1; pk.node = -1; }
    name = j["name"].string().empty() ? name : j["name"].string();
    nextId_ = std::max(nextId_, j["nextId"].integer(1));
    for (auto& o : objects) nextId_ = std::max(nextId_, o->id + 1);
    selected = find(j["selected"].integer(-1)) ? j["selected"].integer(-1) : -1;
    activeCamera = find(j["activeCamera"].integer(-1)) ? j["activeCamera"].integer(-1) : -1;
    if (activeCamera < 0) for (auto& o : objects) if (o->type == ObjType::Camera) { activeCamera = o->id; break; }
    autoKey = jbool(j["autoKey"], false);
    const Json& p = j["proj"];
    proj.fps = std::max(1, p["fps"].integer(24)); proj.frameStart = p["start"].integer(1); proj.frameEnd = std::max(proj.frameStart, p["end"].integer(120)); proj.loop = jbool(p["loop"], true);
    const Json& r = j["render"];
    RenderSettings d;
    render = d;
    render.exposure = (float)r["exposure"].number(d.exposure); render.contrast = (float)r["contrast"].number(d.contrast); render.saturation = (float)r["saturation"].number(d.saturation);
    render.ao = jbool(r["ao"], d.ao); render.aoStrength = (float)r["aoStrength"].number(d.aoStrength);
    render.bloom = jbool(r["bloom"], d.bloom); render.bloomStrength = (float)r["bloomStrength"].number(d.bloomStrength);
    render.shadows = jbool(r["shadows"], d.shadows); render.shadowSoft = (float)r["shadowSoft"].number(d.shadowSoft); render.contactShadows = jbool(r["contact"], d.contactShadows);
    render.skyBrightness = (float)r["skyBrightness"].number(d.skyBrightness);
    render.todOn = r["todOn"].number(0) != 0; render.tod = (float)r["tod"].number(12);
    render.weather = std::max(0, std::min(5, r["weather"].integer(0))); render.weatherAmount = (float)r["weatherAmount"].number(0.7); render.weatherWind = (float)r["weatherWind"].number(3);
    render.todKeys.clear(); render.weatherKeys.clear();
    for (size_t i = 0; i + 1 < r["todKeys"].size(); i += 2) { TodKey k; k.frame = r["todKeys"][i].integer(1); k.hours = (float)r["todKeys"][i + 1].number(12); render.todKeys.push_back(k); }
    for (size_t i = 0; i + 1 < r["weatherKeys"].size(); i += 2) { WeatherKey k; k.frame = r["weatherKeys"][i].integer(1); k.amount = (float)r["weatherKeys"][i + 1].number(1); render.weatherKeys.push_back(k); }
    jarr3(r["skyTop"], render.skyTop); jarr3(r["skyHorizon"], render.skyHorizon); jarr3(r["skyGround"], render.skyGround);
    render.floor = jbool(r["floor"], d.floor); jarr3(r["floorColor"], render.floorColor); render.floorRoughness = (float)r["floorRoughness"].number(d.floorRoughness);
    render.vignette = jbool(r["vignette"], d.vignette);
    render.rim = (float)r["rim"].number(d.rim); render.specGain = (float)r["specGain"].number(d.specGain);
    render.dfog = jbool(r["dfog"], d.dfog); jarr3(r["dfogColor"], render.dfogColor);
    render.dfogDensity = (float)r["dfogDensity"].number(d.dfogDensity); render.dfogRange = (float)r["dfogRange"].number(d.dfogRange);
    render.exportW = r["exportW"].integer(d.exportW); render.exportH = r["exportH"].integer(d.exportH);
    render.stillSamples = r["stillSamples"].integer(d.stillSamples); render.videoSamples = r["videoSamples"].integer(d.videoSamples);
    render.videoBitrateMbps = r["videoBitrate"].integer(d.videoBitrateMbps);
    render.mbView = jbool(r["mbView"], d.mbView); render.dofView = jbool(r["dofView"], d.dofView);
    render.mbExport = jbool(r["mbExport"], d.mbExport); render.dofExport = jbool(r["dofExport"], d.dofExport);
    render.mbShutter = (float)r["mbShutter"].number(d.mbShutter); render.mbStrength = (float)r["mbStrength"].number(d.mbStrength);
    render.fxClips.clear(); render.fxClipNext = 1;
    for (size_t q = 0; q < r["fxClips"].size(); q++) {
        const auto& cj = r["fxClips"][q];
        FxClip c; c.id = (int)cj[(size_t)0].number(0); c.kind = (int)cj[(size_t)1].number(0);
        c.start = (int)cj[(size_t)2].number(1); c.end = (int)cj[(size_t)3].number(24);
        c.strength = (float)cj[(size_t)4].number(1); c.fadeIn = (int)cj[(size_t)5].number(0); c.fadeOut = (int)cj[(size_t)6].number(0);
        c.name = cj[(size_t)7].string();
        if (c.id <= 0) c.id = render.fxClipNext;
        c.kind = std::max(0, std::min(c.kind, (int)FXC_COUNT - 1));
        render.fxClipNext = std::max(render.fxClipNext, c.id + 1);
        render.fxClips.push_back(c);
    }
    render.mbKeys.clear();
    for (size_t q = 0; q < r["mbKeys"].size(); q++) { const auto& kj = r["mbKeys"][q]; ScalarKey k; k.frame = (int)kj[(size_t)0].number(1); k.v = (float)kj[(size_t)1].number(0); k.ease = (int)kj[(size_t)2].number(1); render.mbKeys.push_back(k); }
    render.mbSamples = std::max(4, std::min(16, r["mbSamples"].integer(d.mbSamples)));
    render.dofFStop = (float)r["dofF"].number(d.dofFStop); render.dofFocus = (float)r["dofFocus"].number(d.dofFocus);
    render.dofAuto = jbool(r["dofAuto"], d.dofAuto); render.dofTarget = r["dofTarget"].integer(-1); render.dofBone = r["dofBone"].integer(-1);
    render.dofSamples = std::max(6, std::min(16, r["dofSamples"].integer(d.dofSamples)));
    render.vrShow = jbool(r["vrShow"], d.vrShow);
    if (r["vrPath"].type == Json::Str) render.vrPath = r["vrPath"].string();
    if (r["vrLabel"].type == Json::Str) render.vrLabel = r["vrLabel"].string();
    render.vrOffset = (float)r["vrOffset"].number(0); render.vrOpacity = (float)r["vrOpacity"].number(d.vrOpacity);
    render.vrMode = std::max(0, std::min(1, r["vrMode"].integer(0))); render.vrFit = jbool(r["vrFit"], d.vrFit);
    render.vrOffX = (float)r["vrOffX"].number(0); render.vrOffY = (float)r["vrOffY"].number(0);
    render.vrScale = std::max(0.05f, std::min(20.f, (float)r["vrScale"].number(1)));
    render.vrRot = (float)r["vrRot"].number(0);
    render.vrFlipX = jbool(r["vrFlipX"], false); render.vrFlipY = jbool(r["vrFlipY"], false);
    render.vrRot90 = ((r["vrRot90"].integer(0) % 4) + 4) % 4; render.vrLocked = jbool(r["vrLocked"], false);
    masterVolume = (float)j["master"].number(1);
    {
        const Json& rv = j["reverb"];
        ReverbSettings d;
        reverb.on = jbool(rv["on"], d.on); reverb.dynamic = jbool(rv["dyn"], d.dynamic);
        reverb.room = (float)rv["room"].number(d.room); reverb.decay = (float)rv["decay"].number(d.decay); reverb.damping = (float)rv["damp"].number(d.damping);
        reverb.wet = (float)rv["wet"].number(d.wet); reverb.predelay = (float)rv["pre"].number(d.predelay); reverb.width = (float)rv["width"].number(d.width);
        sounds.clear();
        const Json& sj = j["sounds"];
        for (size_t i = 0; i < sj.size(); i++) {
            const Json& e = sj[i];
            SoundClip c;
            c.id = e["id"].integer(0);
            if (e["name"].type == Json::Str) c.name = e["name"].string();
            if (e["path"].type == Json::Str) c.path = e["path"].string();
            c.start = e["start"].integer(1); c.trimIn = (float)e["in"].number(0); c.trimOut = (float)e["out"].number(0);
            c.volume = (float)e["vol"].number(1); c.fadeIn = (float)e["fi"].number(0); c.fadeOut = (float)e["fo"].number(0);
            c.loop = jbool(e["loop"], false); c.mute = jbool(e["mute"], false); c.send = (float)e["send"].number(0.3);
            c.spatial = jbool(e["spatial"], false); c.object = e["obj"].integer(-1);
            if (c.id <= 0) c.id = nextSoundId_++;
            sounds.push_back(c);
        }
        int mx = 0;
        for (auto& c : sounds) mx = std::max(mx, c.id);
        nextSoundId_ = std::max(j["nextSound"].integer(1), mx + 1);
    }
    frame_ = (float)j["frame"].number(proj.frameStart);
    resetEffects();
    evaluate(frame_);
    return true;
}

bool Scene::fromJson(const std::string& text, std::string* err) {
    Json j;
    JsonParser p(text.data(), text.size());
    if (!p.parse(j)) { if (err) *err = "повреждённый JSON"; return false; }
    return applyScene(j, err);
}

std::string Scene::saveProject() const {
    Out o;
    o.raw("{\"format\":\"prismlab\",\"version\":1,\"models\":[");
    for (size_t i = 0; i < models.size(); i++) {
        if (i) o.raw(",");
        o.raw("{\"source\":"); o.str(models[i].source); o.raw("}");
    }
    o.raw("],\"scene\":");
    o.raw(toJson());
    o.raw("}");
    return o.s;
}

bool Scene::loadProject(const std::string& text, std::string* err) {
    Json j;
    JsonParser p(text.data(), text.size());
    if (!p.parse(j) || j["format"].string() != "prismlab") { if (err) *err = "это не проект PrismLab"; return false; }
    models.clear();
    for (size_t i = 0; i < j["models"].size(); i++) {
        ModelEntry e;
        e.source = j["models"][i]["source"].string();
        if (e.source.rfind("prim:", 0) == 0) e.model = primitiveModel(e.source);
        else if (modelLoader) e.model = modelLoader(e.source);
        if (!e.model) { e.model.reset(new Model()); e.model->name = "(не найдена)"; }
        models.push_back(std::move(e));
    }
    undo_.clear(); redo_.clear();
    nextId_ = 1;
    return applyScene(j["scene"], err);
}

// История не растёт бесконечно: не больше kUndoSteps шагов и не больше kUndoBytes памяти (но 10 последних шагов остаются всегда).
void Scene::trimHistory(std::vector<std::string>& h) {
    const size_t kUndoSteps = 40, kKeep = 10, kUndoBytes = 64u * 1024u * 1024u;
    size_t bytes = 0;
    for (const std::string& s : h) bytes += s.size();
    size_t drop = 0;
    while (h.size() - drop > kUndoSteps || (h.size() - drop > kKeep && bytes > kUndoBytes)) bytes -= h[drop++].size();
    if (drop) h.erase(h.begin(), h.begin() + (std::ptrdiff_t)drop);
}

void Scene::pushUndo() {
    undo_.push_back(toJson());
    trimHistory(undo_);
    redo_.clear();
}

bool Scene::undo() {
    if (undo_.empty()) return false;
    std::string s = std::move(undo_.back());
    undo_.pop_back();
    std::string cur = toJson();
    const float f = frame_;
    if (!fromJson(s)) return false;   // повреждённый снимок выбрасывается, сцена не меняется
    redo_.push_back(std::move(cur));
    trimHistory(redo_);
    evaluate(f);
    return true;
}

bool Scene::redo() {
    if (redo_.empty()) return false;
    std::string s = std::move(redo_.back());
    redo_.pop_back();
    std::string cur = toJson();
    const float f = frame_;
    if (!fromJson(s)) return false;
    undo_.push_back(std::move(cur));
    trimHistory(undo_);
    evaluate(f);
    return true;
}

}  // namespace eng
