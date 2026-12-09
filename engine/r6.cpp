#include "r6.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>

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

PoseClip PoseSet::clip(int t) const {
    PoseClip c;
    c.fps = fps;
    if (t >= 0 && t < count()) c.frames = tracks[(size_t)t];
    return c;
}

std::string PoseSet::describe(int t) const {
    if (t < 0 || t >= count()) return "";
    const auto& fr = tracks[(size_t)t];
    int n = 0;
    double sx = 0, sh = 0;
    for (const PoseFrame& f : fr) if (f.valid) { n++; sx += f.cx; sh += f.h; }
    if (!n) return "Человек " + std::to_string(t + 1) + ": не виден";
    sx /= n; sh /= n;
    const char* where = sx < 0.38 ? "слева" : (sx > 0.62 ? "справа" : "по центру");
    const char* size = sh > 0.6 ? "крупно" : (sh > 0.3 ? "средний план" : "далеко");
    return "Человек " + std::to_string(t + 1) + ": " + where + ", " + size + ", виден в " + std::to_string((int)std::lround(100.0 * n / (double)fr.size())) + "% кадров";
}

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
    out.chest = fromBasis(X, Y, Z);

    // поворот вокруг вертикали: куда смотрит грудь
    float yaw = std::atan2(Z.x, Z.z);
    out.yaw = quatAxisAngle(Vec3(0, 1, 0), yaw);
    out.ok[0] = out.ok[1] = true;

    // голова: уши задают поворот вокруг шеи, нос - куда смотрит лицо
    if (seen(lm[P_EAR_L]) && seen(lm[P_EAR_R]) && seen(lm[P_NOSE])) {
        Vec3 hx = normalize(rig(lm[P_EAR_L]) - rig(lm[P_EAR_R]));
        Vec3 mid = (rig(lm[P_EAR_L]) + rig(lm[P_EAR_R])) * 0.5f;
        Vec3 f = rig(lm[P_NOSE]) - mid;
        f = f - hx * dot(f, hx);
        if (length(f) > 1e-4f) {
            Vec3 hz = normalize(f), hy = cross(hz, hx);
            out.head = fromBasis(hx, hy, hz);
            out.ok[2] = true;
        }
    }

    // Рука и нога у модели жёсткие: берётся среднее направление «плечо→локоть→запястье» (бедро→колено→щиколотка).
    auto limb = [&](int a, int b, int c, int slot) {
        if (!seen(lm[a]) || !seen(lm[b]) || !seen(lm[c])) return;
        Vec3 d = limbDir(lm[a], lm[b], lm[c]);
        if (length(d) < 1e-4f) return;
        out.limb[slot - 3] = normalize(d);
        out.ok[slot] = true;
    };
    limb(P_SH_L, P_EL_L, P_WR_L, 3);
    limb(P_SH_R, P_EL_R, P_WR_R, 4);
    limb(P_HIP_L, P_KN_L, P_AN_L, 5);
    limb(P_HIP_R, P_KN_R, P_AN_R, 6);

    // высота таза над самой нижней ногой в долях длины ноги: приседания (положительное - выше, чем в покое)
    if (out.ok[5] && out.ok[6]) {
        auto len = [&](int a, int b, int c) { return length(rig(lm[b]) - rig(lm[a])) + length(rig(lm[c]) - rig(lm[b])); };
        float personLeg = 0.5f * (len(P_HIP_L, P_KN_L, P_AN_L) + len(P_HIP_R, P_KN_R, P_AN_R));
        if (personLeg > 0.2f) {
            float hipY = (hpL.y + hpR.y) * 0.5f;
            float lowest = std::min(rig(lm[P_AN_L]).y, rig(lm[P_AN_R]).y);
            out.rootY = std::max(-0.6f, std::min(0.25f, (hipY - lowest) / personLeg - 1.f));
        }
    }
    return true;
}

namespace {
const char kMagic2[4] = {'P', 'P', 'S', '2'};
}

bool writePoseFile(const std::string& path, const PoseSet& set) {
    if (set.tracks.empty() || set.tracks[0].empty()) return false;
    const size_t n = set.tracks[0].size();
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(kMagic2, 4);
    wr<uint32_t>(f, 2); wr<uint32_t>(f, (uint32_t)n); wr<uint32_t>(f, (uint32_t)(set.fps * 1000.f)); wr<uint32_t>(f, (uint32_t)set.tracks.size());
    for (size_t k = 0; k < n; k++) {
        for (const auto& tr : set.tracks) {
            PoseFrame fr;
            if (k < tr.size()) fr = tr[k];
            wr<uint32_t>(f, fr.valid ? 1u : 0u);
            wr<float>(f, fr.cx); wr<float>(f, fr.cy); wr<float>(f, fr.h);
            for (int i = 0; i < kPoseLandmarks; i++) { wr<float>(f, fr.lm[i].x); wr<float>(f, fr.lm[i].y); wr<float>(f, fr.lm[i].z); wr<float>(f, fr.lm[i].vis); }
        }
    }
    return (bool)f;
}

bool writePoseFile(const std::string& path, const PoseClip& c) {
    PoseSet s;
    s.fps = c.fps;
    s.tracks.push_back(c.frames);
    return writePoseFile(path, s);
}

bool loadPoseFile(const std::string& path, PoseSet& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    char mg[4];
    f.read(mg, 4);
    if (!f) return false;
    const bool v2 = std::memcmp(mg, "PPS2", 4) == 0, v1 = std::memcmp(mg, "PPSE", 4) == 0;
    if (!v1 && !v2) return false;
    uint32_t ver = 0, n = 0, fpsm = 0, nt = 1;
    if (!rd(f, ver) || !rd(f, n) || !rd(f, fpsm) || ver != (v2 ? 2u : 1u) || n == 0 || n > 100000) return false;
    if (v2 && (!rd(f, nt) || nt == 0 || nt > 8)) return false;
    out = PoseSet();
    out.fps = std::max(1.f, fpsm / 1000.f);
    out.tracks.assign(nt, std::vector<PoseFrame>(n));
    for (uint32_t k = 0; k < n; k++) {
        for (uint32_t t = 0; t < nt; t++) {
            PoseFrame& fr = out.tracks[t][k];
            uint32_t v = 0;
            if (!rd(f, v)) return false;
            fr.valid = v != 0;
            if (v2 && (!rd(f, fr.cx) || !rd(f, fr.cy) || !rd(f, fr.h))) return false;
            for (int i = 0; i < kPoseLandmarks; i++) {
                PoseLandmark& p = fr.lm[i];
                if (!rd(f, p.x) || !rd(f, p.y) || !rd(f, p.z) || !rd(f, p.vis)) return false;
                if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) || !std::isfinite(p.vis)) p = PoseLandmark();
            }
            if (!std::isfinite(fr.cx) || !std::isfinite(fr.cy) || !std::isfinite(fr.h)) { fr.cx = fr.cy = 0.5f; fr.h = 0; }
        }
    }
    return true;
}

R6Bones findR6Bones(const Model& m) {
    R6Bones b;
    int waist = -1;
    for (size_t i = 0; i < m.nodes.size(); i++) {
        std::string n = simple(m.nodes[i].name);
        int id = (int)i;
        if (n == "torso" || n == "uppertorso" || n == "hips" || n == "pelvis") { if (b.torso < 0) b.torso = id; }
        else if (n == "waist" || n == "chest" || n == "spine") { if (waist < 0) waist = id; }
        else if (n == "head") b.head = id;
        else if (n == "leftarm" || n == "armleft" || n == "arml") b.armL = id;
        else if (n == "rightarm" || n == "armright" || n == "armr") b.armR = id;
        else if (n == "leftleg" || n == "legleft" || n == "legl") b.legL = id;
        else if (n == "rightleg" || n == "legright" || n == "legr") b.legR = id;
    }
    b.chest = waist >= 0 ? waist : b.torso;
    // корень: самый верхний узел над торсом (HumanoidRootPart у R6 или имя модели у экспорта Roblox)
    int top = b.torso;
    for (int guard = 0; top >= 0 && m.nodes[(size_t)top].parent >= 0 && guard < 64; guard++) top = m.nodes[(size_t)top].parent;
    b.root = top;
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



namespace {

// Модель с позой покоя: мировые повороты и положения узлов без анимации.
struct RigRest {
    std::vector<Quat> local, world;
    std::vector<Vec3> pos, scale;
};

RigRest restOf(const Model& m) {
    const size_t n = m.nodes.size();
    RigRest r;
    r.local.resize(n); r.world.resize(n); r.pos.resize(n); r.scale.resize(n);
    std::vector<char> done(n, 0);
    std::function<void(size_t)> go = [&](size_t i) {
        if (done[i]) return;
        done[i] = 1;
        const Node& nd = m.nodes[i];
        r.local[i] = nd.r;
        if (nd.parent >= 0 && (size_t)nd.parent < n) {
            size_t p = (size_t)nd.parent;
            go(p);
            r.world[i] = r.world[p] * nd.r;
            Vec3 ps = r.scale[p];
            r.pos[i] = r.pos[p] + rotv(r.world[p], Vec3(nd.t.x * ps.x, nd.t.y * ps.y, nd.t.z * ps.z));
            r.scale[i] = Vec3(ps.x * nd.s.x, ps.y * nd.s.y, ps.z * nd.s.z);
        } else {
            r.world[i] = nd.r; r.pos[i] = nd.t; r.scale[i] = nd.s;
        }
    };
    for (size_t i = 0; i < n; i++) go(i);
    return r;
}

}  // namespace

namespace {
struct OneEuro {
    bool have = false;
    float x = 0.f, dx = 0.f;
    static float alpha(float cutoff, float dt) { float tau = 1.f / (6.2831853f * cutoff); return 1.f / (1.f + tau / dt); }
    float filter(float v, float dt, float minCut, float beta) {
        if (!have) { have = true; x = v; dx = 0.f; return x; }
        float rawD = (v - x) / dt;
        dx += alpha(1.f, dt) * (rawD - dx);
        float cut = minCut + beta * std::fabs(dx);
        x += alpha(cut, dt) * (v - x);
        return x;
    }
};
}  // namespace

PoseClip smoothPoseClip(const PoseClip& in, float follow) {
    PoseClip out = in;
    const size_t n = out.frames.size();
    if (n == 0) return out;
    const float dt = 1.f / std::max(1.f, in.fps);
    follow = std::max(0.f, std::min(1.f, follow));

    // 1) левая и правая стороны не должны «перескакивать» от кадра к кадру
    static const int armsL[] = {11, 13, 15, 17, 19, 21}, armsR[] = {12, 14, 16, 18, 20, 22};
    static const int legsL[] = {23, 25, 27, 29, 31}, legsR[] = {24, 26, 28, 30, 32};
    static const int faceL[] = {1, 2, 3, 7, 9}, faceR[] = {4, 5, 6, 8, 10};
    struct Grp { const int* a; const int* b; int n; };
    const Grp groups[3] = {{armsL, armsR, 6}, {legsL, legsR, 5}, {faceL, faceR, 5}};
    const PoseFrame* prev = nullptr;
    for (size_t i = 0; i < n; i++) {
        PoseFrame& f = out.frames[i];
        if (!f.valid) continue;
        if (prev) {
            auto cost = [&](const Grp& g, bool swapped) {
                float c = 0.f, w = 0.f;
                for (int k = 0; k < g.n; k++) {
                    const PoseLandmark &pa = prev->lm[g.a[k]], &pb = prev->lm[g.b[k]];
                    const PoseLandmark &ca = f.lm[swapped ? g.b[k] : g.a[k]], &cb = f.lm[swapped ? g.a[k] : g.b[k]];
                    float va = std::min(pa.vis, ca.vis), vb = std::min(pb.vis, cb.vis);
                    if (va > 0.3f) { c += va * length(Vec3(ca.x - pa.x, ca.y - pa.y, ca.z - pa.z)); w += va; }
                    if (vb > 0.3f) { c += vb * length(Vec3(cb.x - pb.x, cb.y - pb.y, cb.z - pb.z)); w += vb; }
                }
                return w > 0.5f ? c / w : -1.f;
            };
            // сначала всё тело целиком (человек развернулся спиной - модель путает стороны сразу везде), затем отдельные группы
            float cn = 0.f, cs = 0.f;
            int cnt = 0;
            for (int gi = 0; gi < 2; gi++) {
                float a = cost(groups[gi], false), b = cost(groups[gi], true);
                if (a < 0.f || b < 0.f) continue;
                cn += a; cs += b; cnt++;
            }
            auto swapGroup = [&](const Grp& g) { for (int k = 0; k < g.n; k++) std::swap(f.lm[g.a[k]], f.lm[g.b[k]]); };
            if (cnt == 2 && cn > 0.12f && cs < 0.55f * cn) { swapGroup(groups[0]); swapGroup(groups[1]); swapGroup(groups[2]); }
            else for (int gi = 0; gi < 3; gi++) {
                float a = cost(groups[gi], false), b = cost(groups[gi], true);
                if (a > 0.12f && b >= 0.f && b < 0.5f * a) swapGroup(groups[gi]);
            }
        }
        prev = &f;
    }

    // 2) короткие дыры (человек потерян на 1-6 кадров) закрываются линейно
    {
        long lastValid = -1;
        for (size_t i = 0; i < n; i++) {
            if (!out.frames[i].valid) continue;
            if (lastValid >= 0 && (long)i - lastValid > 1 && (long)i - lastValid <= 7) {
                const PoseFrame &A = out.frames[(size_t)lastValid], &B = out.frames[i];
                for (long k = lastValid + 1; k < (long)i; k++) {
                    float t = (float)(k - lastValid) / (float)((long)i - lastValid);
                    PoseFrame& f = out.frames[(size_t)k];
                    for (int j = 0; j < kPoseLandmarks; j++) {
                        f.lm[j].x = A.lm[j].x + (B.lm[j].x - A.lm[j].x) * t;
                        f.lm[j].y = A.lm[j].y + (B.lm[j].y - A.lm[j].y) * t;
                        f.lm[j].z = A.lm[j].z + (B.lm[j].z - A.lm[j].z) * t;
                        f.lm[j].vis = std::min(A.lm[j].vis, B.lm[j].vis);
                    }
                    f.cx = A.cx + (B.cx - A.cx) * t; f.cy = A.cy + (B.cy - A.cy) * t; f.h = A.h + (B.h - A.h) * t;
                    f.valid = true;
                }
            }
            lastValid = (long)i;
        }
    }

    // 3) выбросы и дрожь
    if (follow >= 0.999f) return out;
    const float minCut = 0.4f + 4.0f * follow * follow * follow;
    const float beta = 0.9f;
    const float jump = 12.f * dt;  // быстрее 12 м/с точка двигаться не может
    OneEuro fl[kPoseLandmarks][3];
    PoseLandmark last[kPoseLandmarks];
    bool haveLast[kPoseLandmarks] = {false};
    for (size_t i = 0; i < n; i++) {
        PoseFrame& f = out.frames[i];
        if (!f.valid) { for (auto& a : fl) for (auto& e : a) e.have = false; for (bool& h : haveLast) h = false; continue; }
        for (int j = 0; j < kPoseLandmarks; j++) {
            PoseLandmark& l = f.lm[j];
            if (haveLast[j]) {
                float d = length(Vec3(l.x - last[j].x, l.y - last[j].y, l.z - last[j].z));
                if (l.vis < 0.25f || (d > jump && l.vis < 0.9f)) {  // неуверенная или невозможная точка: держим прежнюю
                    l.x = last[j].x; l.y = last[j].y; l.z = last[j].z;
                }
            }
            l.x = fl[j][0].filter(l.x, dt, minCut, beta);
            l.y = fl[j][1].filter(l.y, dt, minCut, beta);
            l.z = fl[j][2].filter(l.z, dt, minCut * 0.6f, beta * 0.7f);  // глубина у MediaPipe шумнее всего
            last[j] = l; haveLast[j] = true;
        }
    }
    return out;
}

int Scene::applyPoseToR6(int id, const PoseClip& clip, int startFrame, std::string* err, float follow) {
    follow = std::max(0.1f, std::min(1.f, follow));
    Object* o = find(id);
    if (!o || o->type != ObjType::Model || o->model < 0 || o->model >= (int)models.size() || !models[(size_t)o->model].model) {
        if (err) *err = "Выберите персонажа R6";
        return 0;
    }
    const Model& mdl = *models[(size_t)o->model].model;
    const R6Bones b = findR6Bones(mdl);
    if (!b.ok()) {
        if (err) *err = "У модели нет костей R6 (Torso, Head, Left/Right Arm, Left/Right Leg)";
        return 0;
    }
    if (clip.frames.empty()) { if (err) *err = "В видео не нашлось поз"; return 0; }
    const PoseClip smoothed = smoothPoseClip(clip, follow);

    const RigRest rest = restOf(mdl);
    const size_t N = mdl.nodes.size();
    auto isMeshOnly = [&](int i) { return !mdl.nodes[(size_t)i].meshes.empty(); };

    // оси персонажа из позы покоя: влево (левая рука минус правая), вверх (от ног к голове), вперёд = влево x вверх
    Vec3 Lx = rest.pos[(size_t)b.armL] - rest.pos[(size_t)b.armR];
    Vec3 legMid = (rest.pos[(size_t)b.legL] + rest.pos[(size_t)b.legR]) * 0.5f;
    Vec3 Uy = rest.pos[(size_t)b.head] - legMid;
    if (length(Lx) < 1e-6f || length(Uy) < 1e-6f) { if (err) *err = "Не удалось определить оси персонажа по позе покоя"; return 0; }
    Lx = normalize(Lx);
    Uy = Uy - Lx * dot(Uy, Lx);
    if (length(Uy) < 1e-6f) { if (err) *err = "Не удалось определить оси персонажа по позе покоя"; return 0; }
    Uy = normalize(Uy);
    const Vec3 Fz = normalize(cross(Lx, Uy));
    const Quat qB = fromBasis(Lx, Uy, Fz);

    // направление покоя конечностей в мире: к дочернему узлу (кисть, носок), иначе вниз
    const int limbNode[4] = {b.armL, b.armR, b.legL, b.legR};
    Vec3 restDir[4];
    float legLen = 0.f;
    for (int k = 0; k < 4; k++) {
        const int ln = limbNode[k];
        restDir[k] = Uy * -1.f;
        float best = 0.f;
        for (size_t c = 0; c < N; c++) {
            if (mdl.nodes[c].parent != ln || isMeshOnly((int)c)) continue;
            Vec3 d = rest.pos[c] - rest.pos[(size_t)ln];
            if (length(d) > best) { best = length(d); restDir[k] = normalize(d); }
        }
    }
    {  // длина ноги: от сустава до земли (самый нижний узел без меша)
        float ground = 1e9f;
        for (size_t i = 0; i < N; i++) if (!isMeshOnly((int)i)) ground = std::min(ground, dot(rest.pos[i], Uy));
        legLen = std::max(0.05f, dot(rest.pos[(size_t)b.legL], Uy) - ground);
    }

    // мировая анимированная ориентация узла при уже заданных поправках
    std::vector<Quat> delta(N);
    std::function<Quat(int)> animWorld = [&](int i) -> Quat {
        const Node& nd = mdl.nodes[(size_t)i];
        Quat l = delta[(size_t)i] * nd.r;
        if (nd.parent >= 0) return animWorld(nd.parent) * l;
        return l;
    };
    auto parentAnim = [&](int i) { int p = mdl.nodes[(size_t)i].parent; return p >= 0 ? animWorld(p) : Quat(); };
    auto parentRest = [&](int i) { int p = mdl.nodes[(size_t)i].parent; return p >= 0 ? rest.world[(size_t)p] : Quat(); };

    std::vector<BoneTrack> tr;
    auto trackFor = [&](int node) -> BoneTrack& {
        for (auto& t : tr) if (t.node == node) return t;
        BoneTrack t; t.node = node; tr.push_back(t);
        return tr.back();
    };
    std::vector<Quat> prev(N);
    std::vector<char> have(N, 0);
    float prevY = 0.f;
    const float ratio = (float)std::max(1, proj.fps) / std::max(1.f, clip.fps);
    int keyed = 0, last = startFrame;
    for (size_t i = 0; i < smoothed.frames.size(); i++) {
        const PoseFrame& fr = smoothed.frames[i];
        if (!fr.valid) continue;
        R6Pose p;
        if (!retargetPoseToR6(fr.lm, p)) continue;
        const int frame = startFrame + (int)std::lround((float)i * ratio);
        for (auto& d : delta) d = Quat();
        auto world = [&](const Quat& q) { return normalize(qB * q * conj(qB)); };
        std::vector<int> touched;
        // поправка, чтобы мировая ориентация кости стала D * (покой)
        auto orient = [&](int node, const Quat& D) {
            delta[(size_t)node] = normalize(conj(parentAnim(node)) * D * parentRest(node));
            touched.push_back(node);
        };
        if (b.root != b.chest && p.ok[0]) orient(b.root, world(p.yaw));
        if (p.ok[1]) orient(b.chest, world(p.chest));
        if (p.ok[2]) orient(b.head, world(p.head));
        const int ok4[4] = {p.ok[3], p.ok[4], p.ok[5], p.ok[6]};
        for (int k = 0; k < 4; k++) {
            if (!ok4[k]) continue;
            const int ln = limbNode[k];
            Vec3 dirW = normalize(rotv(qB, p.limb[k]));
            Vec3 v = rotv(conj(parentRest(ln)), restDir[k]);                  // направление покоя в системе родителя
            Vec3 want = rotv(conj(parentAnim(ln)), dirW);                      // нужное направление в системе родителя
            delta[(size_t)ln] = arc(normalize(v), normalize(want));
            touched.push_back(ln);
        }
        // таз: подъём/приседание относительно покоя, в долях длины ноги, вдоль оси «вверх» модели
        float y = 0.f;
        if (p.ok[5] && p.ok[6]) y = p.rootY * legLen;
        prevY = prevY * (1.f - follow) + y * follow;
        for (int node : touched) {
            Quat q = delta[(size_t)node];
            if (have[(size_t)node]) {
                float cosA = std::fabs(q.x * prev[(size_t)node].x + q.y * prev[(size_t)node].y + q.z * prev[(size_t)node].z + q.w * prev[(size_t)node].w);
                float ang = 2.f * std::acos(std::min(1.f, cosA));
                float f = std::min(1.f, follow * (0.45f + ang * 2.5f));  // мелкая дрожь сглаживается сильнее, резкое движение проходит
                q = slerp(prev[(size_t)node], q, f);
            }
            prev[(size_t)node] = q; have[(size_t)node] = 1;
            BoneKey bk;
            bk.frame = frame; bk.r = normalize(q); bk.ease = 0;
            trackFor(node).keys.push_back(bk);
        }
        {
            // подъём корня: в системе родителя корня (у корня родителя нет, это мир модели)
            BoneKey bk;
            bk.frame = frame; bk.ease = 0;
            bk.r = have[(size_t)b.root] ? prev[(size_t)b.root] : Quat();
            Vec3 up = rotv(conj(parentRest(b.root)), Uy);
            bk.t = up * prevY;
            // ключ корня общий: поворот уже записан выше только если корень был «touched», иначе добавляем здесь
            BoneTrack& rt = trackFor(b.root);
            if (!rt.keys.empty() && rt.keys.back().frame == frame) rt.keys.back().t = bk.t;
            else rt.keys.push_back(bk);
        }
        keyed++;
        last = frame;
    }
    if (!keyed) { if (err) *err = "Человек в видео не найден: нужны плечи и таз в кадре"; return 0; }
    // старые ключи этих костей заменяются
    o->boneTracks.erase(std::remove_if(o->boneTracks.begin(), o->boneTracks.end(), [&](const BoneTrack& t) {
        for (const auto& n : tr) if (n.node == t.node) return true;
        return false;
    }), o->boneTracks.end());
    for (auto& t : tr) if (!t.keys.empty()) o->boneTracks.push_back(std::move(t));
    if (last > proj.frameEnd) proj.frameEnd = last;
    evaluate(frame_);
    return keyed;
}

}  // namespace eng
