#include "r6.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

#include "geometry.h"
#include "scene.h"

namespace eng {

namespace {

Vec3 rotv(const Quat& q, const Vec3& v) {
    Vec3 u(q.x, q.y, q.z);
    Vec3 t = cross(u, v) * 2.f;
    return v + t * q.w + cross(u, t);
}
Quat conj(const Quat& q) { return Quat(-q.x, -q.y, -q.z, q.w); }

// Поворот кратчайшим путём от a к b (оба единичные).
Quat arc(Vec3 a, Vec3 b) {
    float d = dot(a, b);
    if (d > 0.999999f) return Quat();
    if (d < -0.999999f) {
        Vec3 ax = std::fabs(a.z) < 0.9f ? Vec3(0, 0, 1) : Vec3(1, 0, 0);
        ax = normalize(cross(a, ax));
        return Quat(ax.x, ax.y, ax.z, 0.f);
    }
    Vec3 c = cross(a, b);
    return normalize(Quat(c.x, c.y, c.z, 1.f + d));
}

// Кватернион по правой ортонормированной тройке (столбцы X, Y, Z).
Quat fromBasis(const Vec3& X, const Vec3& Y, const Vec3& Z) {
    float m00 = X.x, m10 = X.y, m20 = X.z, m01 = Y.x, m11 = Y.y, m21 = Y.z, m02 = Z.x, m12 = Z.y, m22 = Z.z;
    float tr = m00 + m11 + m22;
    Quat q;
    if (tr > 0.f) {
        float s = std::sqrt(tr + 1.f) * 2.f;
        q = Quat((m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, 0.25f * s);
    } else if (m00 > m11 && m00 > m22) {
        float s = std::sqrt(1.f + m00 - m11 - m22) * 2.f;
        q = Quat(0.25f * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s);
    } else if (m11 > m22) {
        float s = std::sqrt(1.f + m11 - m00 - m22) * 2.f;
        q = Quat((m01 + m10) / s, 0.25f * s, (m12 + m21) / s, (m02 - m20) / s);
    } else {
        float s = std::sqrt(1.f + m22 - m00 - m11) * 2.f;
        q = Quat((m02 + m20) / s, (m12 + m21) / s, 0.25f * s, (m10 - m01) / s);
    }
    return normalize(q);
}

// Точка MediaPipe (x вправо в кадре, y вниз, z к камере со знаком минус) -> система персонажа (x влево от персонажа, y вверх, z вперёд).
Vec3 rig(const PoseLandmark& p) { return Vec3(p.x, -p.y, -p.z); }

bool seen(const PoseLandmark& p) { return p.vis >= 0.25f; }

Vec3 limbDir(const PoseLandmark& a, const PoseLandmark& b, const PoseLandmark& c) {
    Vec3 u = normalize(rig(b) - rig(a)), v = normalize(rig(c) - rig(b));
    return normalize(u + v);
}

std::string simple(const std::string& s) {
    std::string o;
    for (char c : s) if (c != ' ' && c != '_' && c != '-' && c != '.') o += (char)std::tolower((unsigned char)c);
    return o;
}

template <class T>
void wr(std::ofstream& f, T v) { f.write(reinterpret_cast<const char*>(&v), sizeof(T)); }
template <class T>
bool rd(std::ifstream& f, T& v) { f.read(reinterpret_cast<char*>(&v), sizeof(T)); return (bool)f; }

}  // namespace

bool retargetPoseToR6(const PoseLandmark lm[kPoseLandmarks], R6Pose& out) {
    out = R6Pose();
    const bool sh = seen(lm[P_SH_L]) && seen(lm[P_SH_R]), hp = seen(lm[P_HIP_L]) && seen(lm[P_HIP_R]);
    if (!sh || !hp) return false;  // без плеч и таза положение тела не определить
    Vec3 shL = rig(lm[P_SH_L]), shR = rig(lm[P_SH_R]), hpL = rig(lm[P_HIP_L]), hpR = rig(lm[P_HIP_R]);
    Vec3 X = normalize((shL - shR) + (hpL - hpR));
    Vec3 up = (shL + shR) * 0.5f - (hpL + hpR) * 0.5f;
    if (length(up) < 1e-4f) return false;
    Vec3 Z = cross(X, normalize(up));
    if (length(Z) < 1e-4f) return false;
    Z = normalize(Z);
    Vec3 Y = cross(Z, X);
    Quat Rt = fromBasis(X, Y, Z);

    // поворот корня только вокруг вертикали: куда смотрит грудь
    float yaw = std::atan2(Z.x, Z.z);
    out.root = quatAxisAngle(Vec3(0, 1, 0), yaw);
    out.torso = normalize(conj(out.root) * Rt);
    out.ok[0] = out.ok[1] = true;

    // голова: уши задают поворот вокруг шеи, нос - куда смотрит лицо
    if (seen(lm[P_EAR_L]) && seen(lm[P_EAR_R]) && seen(lm[P_NOSE])) {
        Vec3 hx = normalize(rig(lm[P_EAR_L]) - rig(lm[P_EAR_R]));
        Vec3 mid = (rig(lm[P_EAR_L]) + rig(lm[P_EAR_R])) * 0.5f;
        Vec3 f = rig(lm[P_NOSE]) - mid;
        f = f - hx * dot(f, hx);
        if (length(f) > 1e-4f) {
            Vec3 hz = normalize(f), hy = cross(hz, hx);
            out.head = normalize(conj(Rt) * fromBasis(hx, hy, hz));
            out.ok[2] = true;
        }
    }

    auto limb = [&](int a, int b, int c, Quat& q, int slot) {
        if (!seen(lm[a]) || !seen(lm[b]) || !seen(lm[c])) return;
        Vec3 d = limbDir(lm[a], lm[b], lm[c]);
        if (length(d) < 1e-4f) return;
        q = arc(Vec3(0, -1, 0), normalize(rotv(conj(Rt), d)));  // в покое рука/нога смотрит вниз
        out.ok[slot] = true;
    };
    limb(P_SH_L, P_EL_L, P_WR_L, out.armL, 3);
    limb(P_SH_R, P_EL_R, P_WR_R, out.armR, 4);
    limb(P_HIP_L, P_KN_L, P_AN_L, out.legL, 5);
    limb(P_HIP_R, P_KN_R, P_AN_R, out.legR, 6);

    // высота таза над самой нижней ногой, пересчитанная на длину ног персонажа: приседания и наклоны
    if (out.ok[5] && out.ok[6]) {
        auto len = [&](int a, int b, int c) { return length(rig(lm[b]) - rig(lm[a])) + length(rig(lm[c]) - rig(lm[b])); };
        float personLeg = 0.5f * (len(P_HIP_L, P_KN_L, P_AN_L) + len(P_HIP_R, P_KN_R, P_AN_R));
        if (personLeg > 0.2f) {
            float hipY = (hpL.y + hpR.y) * 0.5f;
            float lowest = std::min(rig(lm[P_AN_L]).y, rig(lm[P_AN_R]).y);
            float rigLeg = 2.f * kR6Stud;
            float h = (hipY - lowest) / personLeg * rigLeg;
            out.rootY = std::max(-0.6f * rigLeg, std::min(0.25f * rigLeg, h - rigLeg));
        }
    }
    return true;
}

bool writePoseFile(const std::string& path, const PoseClip& c) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write("PPSE", 4);
    wr<uint32_t>(f, 1); wr<uint32_t>(f, (uint32_t)c.frames.size()); wr<uint32_t>(f, (uint32_t)(c.fps * 1000.f));
    for (const PoseFrame& fr : c.frames) {
        wr<uint32_t>(f, fr.valid ? 1u : 0u);
        for (int i = 0; i < kPoseLandmarks; i++) { wr<float>(f, fr.lm[i].x); wr<float>(f, fr.lm[i].y); wr<float>(f, fr.lm[i].z); wr<float>(f, fr.lm[i].vis); }
    }
    return (bool)f;
}

bool loadPoseFile(const std::string& path, PoseClip& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    char mg[4];
    f.read(mg, 4);
    uint32_t ver = 0, n = 0, fpsm = 0;
    if (!f || std::memcmp(mg, "PPSE", 4) != 0 || !rd(f, ver) || !rd(f, n) || !rd(f, fpsm) || ver != 1 || n == 0 || n > 100000) return false;
    out = PoseClip();
    out.fps = std::max(1.f, fpsm / 1000.f);
    out.frames.resize(n);
    for (uint32_t k = 0; k < n; k++) {
        uint32_t v = 0;
        if (!rd(f, v)) return false;
        out.frames[k].valid = v != 0;
        for (int i = 0; i < kPoseLandmarks; i++) {
            PoseLandmark& p = out.frames[k].lm[i];
            if (!rd(f, p.x) || !rd(f, p.y) || !rd(f, p.z) || !rd(f, p.vis)) return false;
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) { p = PoseLandmark(); }
        }
    }
    return true;
}

R6Bones findR6Bones(const Model& m) {
    R6Bones b;
    for (size_t i = 0; i < m.nodes.size(); i++) {
        std::string n = simple(m.nodes[i].name);
        int id = (int)i;
        if (n == "humanoidrootpart" || n == "root") { if (b.root < 0) b.root = id; }
        else if (n == "torso" || n == "uppertorso") { if (b.torso < 0) b.torso = id; }
        else if (n == "head") b.head = id;
        else if (n == "leftarm" || n == "armleft" || n == "arml") b.armL = id;
        else if (n == "rightarm" || n == "armright" || n == "armr") b.armR = id;
        else if (n == "leftleg" || n == "legleft" || n == "legl") b.legL = id;
        else if (n == "rightleg" || n == "legright" || n == "legr") b.legR = id;
    }
    return b;
}

std::unique_ptr<Model> makeR6Model() {
    auto m = std::make_unique<Model>();
    m->name = "Персонаж R6";
    const float s = kR6Stud;
    auto add = [&](const char* n, int p, Vec3 t) { Node nd; nd.name = n; nd.parent = p; nd.t = t; m->nodes.push_back(nd); return (int)m->nodes.size() - 1; };
    // стад = 0.3 м; суставы как у Roblox R6: плечо на 0.5 стада ниже верха торса, бедро на краю торса
    int root = add("HumanoidRootPart", -1, {0, 0, 0});
    int torso = add("Torso", root, {0, 3 * s, 0});
    int head = add("Head", torso, {0, 1 * s, 0});
    int armL = add("Left Arm", torso, {1 * s, 0.5f * s, 0});
    int armR = add("Right Arm", torso, {-1 * s, 0.5f * s, 0});
    int legL = add("Left Leg", torso, {1 * s, -1 * s, 0});
    int legR = add("Right Leg", torso, {-1 * s, -1 * s, 0});
    (void)root;
    int body = add("R6 Body", -1, {0, 0, 0});

    const Color skin(0.96f, 0.80f, 0.19f, 1), shirt(0.05f, 0.41f, 0.67f, 1), pants(0.16f, 0.60f, 0.30f, 1), dark(0.05f, 0.05f, 0.06f, 1);
    MeshData md;
    addBox(md, {0, 3 * s, 0}, {1 * s, 1 * s, 0.5f * s}, shirt, torso);
    addBox(md, {0, 4.5f * s, 0}, {0.5f * s, 0.5f * s, 0.5f * s}, skin, head);
    addBox(md, {-0.2f * s, 4.55f * s, 0.505f * s}, {0.07f * s, 0.07f * s, 0.01f * s}, dark, head);
    addBox(md, {0.2f * s, 4.55f * s, 0.505f * s}, {0.07f * s, 0.07f * s, 0.01f * s}, dark, head);
    addBox(md, {0, 4.3f * s, 0.505f * s}, {0.16f * s, 0.025f * s, 0.01f * s}, dark, head);
    addBox(md, {1.5f * s, 3 * s, 0}, {0.5f * s, 1 * s, 0.5f * s}, skin, armL);
    addBox(md, {-1.5f * s, 3 * s, 0}, {0.5f * s, 1 * s, 0.5f * s}, skin, armR);
    addBox(md, {0.5f * s, 1 * s, 0}, {0.5f * s, 1 * s, 0.5f * s}, pants, legL);
    addBox(md, {-0.5f * s, 1 * s, 0}, {0.5f * s, 1 * s, 0.5f * s}, pants, legR);
    md.skin = 0;
    md.roughness = 0.55f;
    md.metallic = 0.f;
    md.name = "r6";
    m->meshes.push_back(std::move(md));
    m->nodes[(size_t)body].meshes.push_back(0);

    Skin sk;
    std::vector<Mat4> wb(m->nodes.size());
    for (size_t i = 0; i < m->nodes.size(); i++) {
        Mat4 loc = trs(m->nodes[i].t, m->nodes[i].r, m->nodes[i].s);
        wb[i] = m->nodes[i].parent >= 0 ? wb[(size_t)m->nodes[i].parent] * loc : loc;
    }
    for (int j = 0; j <= legR; j++) { sk.joints.push_back(j); sk.invBind.push_back(inverse(wb[(size_t)j])); }
    m->skins.push_back(sk);
    m->finalize();
    return m;
}


int Scene::applyPoseToR6(int id, const PoseClip& clip, int startFrame, std::string* err, float follow) {
    follow = std::max(0.1f, std::min(1.f, follow));
    Object* o = find(id);
    if (!o || o->type != ObjType::Model || o->model < 0 || o->model >= (int)models.size() || !models[(size_t)o->model].model) {
        if (err) *err = "Выберите персонажа R6";
        return 0;
    }
    const R6Bones b = findR6Bones(*models[(size_t)o->model].model);
    if (!b.ok()) {
        if (err) *err = "У модели нет костей R6 (Torso, Head, Left/Right Arm, Left/Right Leg)";
        return 0;
    }
    if (clip.frames.empty()) { if (err) *err = "В видео не нашлось поз"; return 0; }
    const int ids[7] = {b.root, b.torso, b.head, b.armL, b.armR, b.legL, b.legR};
    std::vector<BoneTrack> tr(7);
    for (int k = 0; k < 7; k++) tr[(size_t)k].node = ids[k];
    Quat prev[7];
    bool have[7] = {false, false, false, false, false, false, false};
    float prevY = 0.f;
    const float ratio = (float)std::max(1, proj.fps) / std::max(1.f, clip.fps);
    int keyed = 0, last = startFrame;
    for (size_t i = 0; i < clip.frames.size(); i++) {
        const PoseFrame& fr = clip.frames[i];
        if (!fr.valid) continue;
        R6Pose p;
        if (!retargetPoseToR6(fr.lm, p)) continue;
        int frame = startFrame + (int)std::lround((float)i * ratio);
        const Quat now[7] = {p.root, p.torso, p.head, p.armL, p.armR, p.legL, p.legR};
        for (int k = 0; k < 7; k++) {
            Quat q = have[k] ? prev[k] : Quat();
            if (p.ok[k]) q = have[k] ? slerp(prev[k], now[k], follow) : now[k];  // лёгкое сглаживание дрожания точек
            else if (!have[k]) continue;
            prev[k] = q; have[k] = true;
            if (ids[k] < 0) continue;
            BoneKey bk;
            bk.frame = frame; bk.r = normalize(q); bk.ease = 0;
            if (k == 0) { prevY = prevY * (1.f - follow) + p.rootY * follow; bk.t = Vec3(0, prevY, 0); }
            tr[(size_t)k].keys.push_back(bk);
        }
        keyed++;
        last = frame;
    }
    if (!keyed) { if (err) *err = "Человек в видео не найден: нужны плечи и таз в кадре"; return 0; }
    // старые ключи этих костей заменяются
    o->boneTracks.erase(std::remove_if(o->boneTracks.begin(), o->boneTracks.end(), [&](const BoneTrack& t) {
        for (int k = 0; k < 7; k++) if (ids[k] >= 0 && t.node == ids[k]) return true;
        return false;
    }), o->boneTracks.end());
    for (auto& t : tr) if (t.node >= 0 && !t.keys.empty()) o->boneTracks.push_back(std::move(t));
    if (last > proj.frameEnd) proj.frameEnd = last;
    evaluate(frame_);
    return keyed;
}

}  // namespace eng
