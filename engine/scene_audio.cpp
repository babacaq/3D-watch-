// Звук в сцене: дорожки, звук телевизоров, динамическая реверберация.
#include <algorithm>
#include <cmath>

#include "scene.h"

namespace eng {

SoundClip* Scene::findSound(int id) {
    for (auto& s : sounds) if (s.id == id) return &s;
    return nullptr;
}
const SoundClip* Scene::findSound(int id) const {
    for (auto& s : sounds) if (s.id == id) return &s;
    return nullptr;
}

int Scene::addSound(const std::string& path, const std::string& name) {
    SoundClip c;
    c.id = nextSoundId_++;
    c.path = path;
    c.name = name.empty() ? "Звук" : name;
    c.start = std::max(proj.frameStart, std::min(proj.frameEnd, (int)std::lround(frame_)));
    sounds.push_back(c);
    return c.id;
}

void Scene::removeSound(int id) {
    sounds.erase(std::remove_if(sounds.begin(), sounds.end(), [&](const SoundClip& s) { return s.id == id; }), sounds.end());
}

double Scene::fileSeconds(const SoundClip& c) const {
    auto d = loadAudio(c.path);
    return d ? d->seconds() : 0.0;
}

double Scene::soundSeconds(const SoundClip& c) const {
    double d = fileSeconds(c);
    double out = c.trimOut > 0.f ? std::min<double>(c.trimOut, d) : d;
    double period = std::max(0.0, out - c.trimIn);
    if (c.loop && period > 0.0) return std::max(period, frameSeconds((float)proj.frameEnd + 1.f) - frameSeconds((float)c.start));
    return period;
}

int Scene::splitSound(int id, int frame) {
    int idx = -1;
    for (size_t i = 0; i < sounds.size(); i++) if (sounds[i].id == id) idx = (int)i;
    if (idx < 0 || sounds[(size_t)idx].loop) return -1;
    SoundClip a = sounds[(size_t)idx];
    double cut = frameSeconds((float)frame) - frameSeconds((float)a.start);
    double len = soundSeconds(a);
    if (cut < 0.02 || cut > len - 0.02) return -1;
    SoundClip b = a;
    b.id = nextSoundId_++;
    b.start = frame;
    b.trimIn = a.trimIn + (float)cut;
    b.fadeIn = 0.f;
    a.trimOut = a.trimIn + (float)cut;
    a.fadeOut = 0.f;
    sounds[(size_t)idx] = a;
    sounds.insert(sounds.begin() + idx + 1, b);
    return b.id;
}

bool Scene::hasAudio() const {
    if (!sounds.empty()) return true;
    for (auto& op : objects) if (op->type == ObjType::Model && op->video.audio && !op->video.path.empty()) return true;
    return false;
}

// Комната вокруг сцены: габариты видимых моделей, камеры и источников звука + запас. Время затухания по формуле Сэбина (RT60 = 0.161 V / A).
void Scene::roomEstimate(float& rt60, float& size) const {
    Vec3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
    auto add = [&](const Vec3& p) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    };
    for (auto& op : objects) {
        const Object& o = *op;
        if (!o.visibleNow) continue;
        if (o.type == ObjType::Camera) { add(transformPoint(o.world, {0, 0, 0})); continue; }
        Vec3 bl, bh;
        if (!localBox(o, bl, bh)) continue;
        Mat4 W = o.world * o.fit;
        Vec3 a{1e9f, 1e9f, 1e9f}, b{-1e9f, -1e9f, -1e9f};
        for (int i = 0; i < 8; i++) {
            Vec3 p = transformPoint(W, {(i & 1) ? bh.x : bl.x, (i & 2) ? bh.y : bl.y, (i & 4) ? bh.z : bl.z});
            a = {std::min(a.x, p.x), std::min(a.y, p.y), std::min(a.z, p.z)};
            b = {std::max(b.x, p.x), std::max(b.y, p.y), std::max(b.z, p.z)};
        }
        if (std::max(b.x - a.x, b.z - a.z) > 30.f) continue;  // огромные площадки не считаем стенами комнаты
        add(a); add(b);
    }
    if (lo.x > hi.x) { lo = {-2, 0, -2}; hi = {2, 2, 2}; }
    float ex = hi.x - lo.x, ey = hi.y - std::min(0.f, lo.y), ez = hi.z - lo.z;
    float X = 1.5f * ex + 2.f, Z = 1.5f * ez + 2.f, Y = std::max(2.6f, 1.3f * ey + 0.8f);
    float V = X * Y * Z, S = 2.f * (X * Y + Y * Z + X * Z);
    rt60 = std::max(0.3f, std::min(5.f, 0.161f * V / (0.35f * S)));
    size = std::max(0.5f, std::min(2.4f, std::cbrt(V) / 7.f));
}

void Scene::buildMix(MixState& st, const AudioListener& l) const {
    st.src.clear();
    st.master = masterVolume;
    ReverbParams rp;
    rp.on = reverb.on;
    if (reverb.dynamic) roomEstimate(rp.rt60, rp.size);
    else { rp.rt60 = std::max(0.2f, reverb.decay); rp.size = 0.4f + std::max(0.f, std::min(1.f, reverb.room)) * 1.8f; }
    rp.damping = reverb.damping; rp.wet = reverb.wet; rp.predelay = reverb.predelay; rp.width = reverb.width;
    st.rv = rp;
    Vec3 r = l.right;
    float rl = std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z);
    if (rl > 1e-5f) r = {r.x / rl, r.y / rl, r.z / rl}; else r = {1, 0, 0};
    // положение -> панорама, ослабление с расстоянием, расстояние
    auto place = [&](const Vec3& pos, float& pan, float& gain, float& dist) {
        Vec3 d{pos.x - l.pos.x, pos.y - l.pos.y, pos.z - l.pos.z};
        dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        pan = dist > 1e-3f ? std::max(-1.f, std::min(1.f, (d.x * r.x + d.y * r.y + d.z * r.z) / dist)) * 0.9f : 0.f;
        gain = 1.f / (1.f + 0.25f * std::max(0.f, dist - 1.f));
    };
    // чем дальше источник, тем больше в нём отражённого звука (динамический режим)
    auto sendFor = [&](float base, float dist) {
        if (!reverb.dynamic) return base;
        return std::max(0.f, std::min(1.f, base * (0.5f + 0.12f * dist)));
    };
    const double endScene = frameSeconds((float)proj.frameEnd + 1.f);
    for (const SoundClip& c : sounds) {
        if (c.mute) continue;
        auto data = loadAudio(c.path);
        if (!data) continue;
        double d = data->seconds();
        double out = c.trimOut > 0.f ? std::min<double>(c.trimOut, d) : d;
        double period = out - c.trimIn;
        if (period <= 0.0) continue;
        MixSource m;
        m.id = c.id; m.data = data;
        m.start = frameSeconds((float)c.start);
        m.in = c.trimIn; m.period = period;
        m.end = m.start + soundSeconds(c);
        m.volume = c.volume; m.fadeIn = c.fadeIn; m.fadeOut = c.fadeOut; m.loop = c.loop;
        float dist = 2.f;
        if (c.spatial) {
            if (const Object* o = find(c.object)) place(transformPoint(o->world, {0, 0, 0}), m.pan, m.gain3d, dist);
        }
        m.send = sendFor(c.send, dist);
        st.src.push_back(m);
    }
    for (auto& op : objects) {
        const Object& o = *op;
        if (o.type != ObjType::Model || !o.video.audio || o.video.path.empty() || !o.visibleNow) continue;
        auto data = loadAudio(o.video.path + ".wav");
        if (!data) continue;
        MixSource m;
        m.id = -o.id; m.data = data;
        m.start = frameSeconds((float)o.video.start);
        m.period = data->seconds();
        m.rate = std::max(0.05f, o.video.speed);
        m.loop = o.video.loop;
        m.end = o.video.loop ? endScene : m.start + m.period / m.rate;
        m.volume = o.video.audioVol;
        float dist = 2.f;
        if (o.video.audioSpatial) place(transformPoint(o.world, {0, 0.5f, 0}), m.pan, m.gain3d, dist);
        m.send = sendFor(o.video.audioSend, dist);
        st.src.push_back(m);
    }
}

}  // namespace eng
