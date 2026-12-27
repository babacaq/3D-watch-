#include "rbxm_scene.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <map>
#include <set>

#include "r6.h"

namespace eng {

namespace {

Quat conj(const Quat& q) { return Quat(-q.x, -q.y, -q.z, q.w); }
Vec3 rot(const Quat& q, const Vec3& v) { return transformDir(fromQuat(q), v); }
Quat rotationOf(const Mat4& m) {
    Vec3 t, s;
    Quat q;
    decompose(m, t, q, s);
    return normalize(q);
}
Vec3 positionOf(const Mat4& m) { return Vec3(m.m[12], m.m[13], m.m[14]); }

std::string simple(const std::string& s) {
    std::string o;
    for (char c : s)
        if (c != ' ' && c != '_' && c != '-' && c != '.') o += (char)std::tolower((unsigned char)c);
    return o;
}

// Разбор скелета модели для перевода в понятия Roblox.
struct Rig {
    const Model* m = nullptr;
    std::vector<int> bones;                 // родители раньше детей
    std::map<int, int> boneUp;              // ближайшая кость-предок или -1
    std::vector<Quat> restQ;                // мировой поворот узла в покое
    std::vector<Vec3> restP, restS;         // положение и масштаб узла в покое
    int hrp = -1;                           // узел HumanoidRootPart, если есть
    bool r6 = false, r15 = false;
    Quat face;                              // поворот пространства модели в пространство Roblox (лицо вдоль -Z)
    float stud = kR6Stud;                   // метров модели в одном стаде

    bool isBone(int n) const { return boneUp.count(n) > 0; }
    // поворот оси сустава Motor6D (C0.Rotation) для кости
    Quat joint(int node) const {
        if (!r6) return Quat();
        const std::string n = simple(m->nodes[(size_t)node].name);
        RbxCF c;
        auto set = [&](float a, float b, float d, float e, float f, float g, float h, float i, float j) {
            const float v[9] = {a, b, d, e, f, g, h, i, j};
            std::copy(v, v + 9, c.r);
        };
        if (n == "torso" || n == "head") set(-1, 0, 0, 0, 0, 1, 0, 1, 0);
        else if (n == "rightarm" || n == "rightleg") set(0, 0, 1, 0, 1, 0, -1, 0, 0);
        else if (n == "leftarm" || n == "leftleg") set(0, 0, -1, 0, 1, 0, 1, 0, 0);
        return rbxQuat(c);
    }
};

bool readRig(const Scene& sc, const Object& o, Rig& r) {
    if (o.model < 0 || o.model >= (int)sc.models.size() || !sc.models[(size_t)o.model].model) return false;
    const Model& m = *sc.models[(size_t)o.model].model;
    r.m = &m;
    const int N = (int)m.nodes.size();
    r.restQ.assign((size_t)N, Quat());
    r.restP.assign((size_t)N, Vec3());
    r.restS.assign((size_t)N, Vec3(1, 1, 1));
    std::vector<char> done((size_t)N, 0);
    std::function<void(int, int)> go = [&](int i, int depth) {
        if (done[(size_t)i] || depth > N) return;
        const Node& nd = m.nodes[(size_t)i];
        const int p = nd.parent;
        if (p >= 0 && p < N) {
            go(p, depth + 1);
            const Vec3 ps = r.restS[(size_t)p];
            r.restQ[(size_t)i] = normalize(r.restQ[(size_t)p] * nd.r);
            r.restP[(size_t)i] = r.restP[(size_t)p] + rot(r.restQ[(size_t)p], Vec3(nd.t.x * ps.x, nd.t.y * ps.y, nd.t.z * ps.z));
            r.restS[(size_t)i] = Vec3(ps.x * nd.s.x, ps.y * nd.s.y, ps.z * nd.s.z);
        } else {
            r.restQ[(size_t)i] = normalize(nd.r);
            r.restP[(size_t)i] = nd.t;
            r.restS[(size_t)i] = nd.s;
        }
        done[(size_t)i] = 1;
    };
    for (int i = 0; i < N; i++) go(i, 0);

    std::set<int> set;
    for (int n : sc.boneNodes(o)) if (n >= 0 && n < N) set.insert(n);
    for (int i = 0; i < N; i++)
        if (simple(m.nodes[(size_t)i].name) == "humanoidrootpart") { r.hrp = i; break; }
    if (r.hrp >= 0) set.erase(r.hrp);
    const std::vector<int>& order = m.order;
    for (int k = 0; k < (int)(order.size() == (size_t)N ? N : 0); k++)
        if (set.count(order[(size_t)k])) r.bones.push_back(order[(size_t)k]);
    if (r.bones.empty()) r.bones.assign(set.begin(), set.end());
    for (int b : r.bones) {
        int p = m.nodes[(size_t)b].parent, g = 0;
        while (p >= 0 && p < N && !set.count(p) && g++ < N) p = m.nodes[(size_t)p].parent;
        r.boneUp[b] = p >= 0 && p < N && set.count(p) ? p : -1;
    }
    bool torso = false, upper = false, left = false;
    float leftX = 0;
    for (int b : r.bones) {
        const std::string n = simple(m.nodes[(size_t)b].name);
        if (n == "torso") torso = true;
        if (n == "uppertorso" || n == "lowertorso") upper = true;
        if (n == "leftarm" || n == "leftupperarm") { left = true; leftX = r.restP[(size_t)b].x; }
    }
    r.r6 = torso && !upper;
    r.r15 = upper;
    // свои персонажи смотрят вдоль +Z (левая рука на +X), Roblox - вдоль -Z
    r.face = !left || leftX > 0 ? Quat(0, 1, 0, 0) : Quat();
    const float h = m.bmax.y - m.bmin.y;
    r.stud = h > 1e-3f ? h / 5.f : kR6Stud;
    return !r.bones.empty();
}

float zeroSmall(float v) { return std::fabs(v) < 1e-5f ? 0.f : v; }

}  // namespace

bool exportRbxAnimation(Scene& sc, int objId, int f0, int f1, int fps, bool loop, std::vector<uint8_t>& out, int* frames, std::string& err) {
    Object* o = sc.find(objId);
    Rig rig;
    if (!o || o->type != ObjType::Model || !readRig(sc, *o, rig) || rig.bones.size() < 2) { err = "Выберите персонажа со скелетом"; return false; }
    if (f1 < f0) std::swap(f0, f1);
    f1 = std::min(f1, f0 + kRbxMaxFrames - 1);
    fps = std::max(1, fps);
    const float keep = sc.frame();
    const Model& m = *rig.m;

    RbxDoc doc;
    const int seq = doc.add("KeyframeSequence", o->name, -1);
    doc.inst[(size_t)seq].props["Loop"] = RbxValue::boolean(loop);
    doc.inst[(size_t)seq].props["Priority"] = RbxValue::token(2);   // Action

    Mat4 obj0;
    for (int f = f0; f <= f1; f++) {
        sc.evaluate((float)f);
        o = sc.find(objId);
        if (!o || !o->anim || o->anim->world.size() < m.nodes.size()) { sc.evaluate(keep); err = "Нет позы скелета"; return false; }
        const std::vector<Mat4>& W = o->anim->world;
        const Mat4 objW = o->world * o->fit;
        if (f == f0) obj0 = objW;
        const Mat4 M = inverse(obj0) * objW;      // перемещение всего персонажа с первого кадра
        const Quat Mr = rotationOf(M);
        const int kf = doc.add("Keyframe", "Keyframe", seq);
        doc.inst[(size_t)kf].props["Time"] = RbxValue::number((float)(f - f0) / (float)fps);
        auto addPose = [&](const std::string& name, int parent, const RbxCF& cf, float weight) {
            const int p = doc.add("Pose", name, parent);
            RbxInst& in = doc.inst[(size_t)p];
            in.props["CFrame"] = RbxValue::cframe(cf);
            in.props["Weight"] = RbxValue::number(weight);
            in.props["EasingStyle"] = RbxValue::token(0);
            in.props["EasingDirection"] = RbxValue::token(0);
            return p;
        };
        const int rootPose = addPose("HumanoidRootPart", kf, RbxCF(), 0.f);
        std::map<int, int> poseOf;
        for (int b : rig.bones) {
            const int up = rig.boneUp[b];
            const Vec3 pb = positionOf(W[(size_t)b]);
            const Quat qb = rotationOf(W[(size_t)b]);
            Quat D;
            Vec3 delta;
            if (up < 0) {
                D = normalize(Mr * qb * conj(rig.restQ[(size_t)b]));
                delta = transformPoint(M, pb) - rig.restP[(size_t)b];
            } else {
                const Quat Dp = normalize(rotationOf(W[(size_t)up]) * conj(rig.restQ[(size_t)up]));
                D = normalize(conj(Dp) * qb * conj(rig.restQ[(size_t)b]));
                delta = rot(conj(Dp), pb - positionOf(W[(size_t)up])) - (rig.restP[(size_t)b] - rig.restP[(size_t)up]);
            }
            const Quat Dr = rig.face * D * conj(rig.face);
            const Vec3 dr = rot(rig.face, delta) * (1.f / rig.stud);
            const Quat J = rig.joint(b);
            Vec3 p = rot(conj(J), dr);
            p = Vec3(zeroSmall(p.x), zeroSmall(p.y), zeroSmall(p.z));
            RbxCF cf = rbxCF(p, normalize(conj(J) * Dr * J));
            for (float& x : cf.r) x = zeroSmall(x);
            auto it = poseOf.find(up);
            poseOf[b] = addPose(m.nodes[(size_t)b].name, up < 0 || it == poseOf.end() ? rootPose : it->second, cf, 1.f);
        }
    }
    sc.evaluate(keep);
    if (frames) *frames = f1 - f0 + 1;
    out = writeRbxm(doc);
    return true;
}

// ---------------------------------------------------------------- модель / сцена
namespace {

struct Cloud {
    std::vector<Vec3> pts;             // вершины в мире
    std::map<uint32_t, float> area;    // цвет -> площадь
    bool glass = false;
    void paint(float r, float g, float b, float a) {
        auto q = [](float v) { return (uint32_t)(clampf(v, 0.f, 1.f) * 255.f + 0.5f); };
        area[(q(r) << 16) | (q(g) << 8) | q(b)] += a;
    }
    Vec3 color() const {
        uint32_t best = 0xcccccc;
        float most = -1;
        for (const auto& c : area)
            if (c.second > most) { most = c.second; best = c.first; }
        return Vec3(((best >> 16) & 255) / 255.f, ((best >> 8) & 255) / 255.f, (best & 255) / 255.f);
    }
};

// Коробка по точкам в осях q; возвращает CFrame и размер в стадах.
RbxCF boxOf(const std::vector<Vec3>& pts, const Quat& q, Vec3& size) {
    const Quat inv = conj(q);
    Vec3 lo(1e30f, 1e30f, 1e30f), hi(-1e30f, -1e30f, -1e30f);
    for (const Vec3& p : pts) {
        const Vec3 l = rot(inv, p);
        lo = Vec3(std::min(lo.x, l.x), std::min(lo.y, l.y), std::min(lo.z, l.z));
        hi = Vec3(std::max(hi.x, l.x), std::max(hi.y, l.y), std::max(hi.z, l.z));
    }
    size = (hi - lo) * (1.f / kR6Stud);
    size = Vec3(std::max(0.05f, size.x), std::max(0.05f, size.y), std::max(0.05f, size.z));
    return rbxCF(rot(q, (lo + hi) * 0.5f) * (1.f / kR6Stud), q);
}

int addPart(RbxDoc& doc, const std::string& name, int parent, const RbxCF& cf, const Vec3& size, const Vec3& color, bool anchored, float transparency) {
    const int i = doc.add("Part", name, parent);
    RbxInst& p = doc.inst[(size_t)i];
    p.props["CFrame"] = RbxValue::cframe(cf);
    p.props["size"] = RbxValue::vec(size);
    p.props["Color3uint8"] = RbxValue::color8(color);
    p.props["Anchored"] = RbxValue::boolean(anchored);
    p.props["Transparency"] = RbxValue::number(transparency);
    p.props["TopSurface"] = RbxValue::token(0);
    p.props["BottomSurface"] = RbxValue::token(0);
    p.props["shape"] = RbxValue::token(1);
    return i;
}

Mat4 matOf(const RbxCF& c) {
    Mat4 m;
    for (int row = 0; row < 3; row++)
        for (int col = 0; col < 3; col++) m.at(row, col) = c.r[row * 3 + col];
    m.m[12] = c.p.x; m.m[13] = c.p.y; m.m[14] = c.p.z;
    return m;
}
RbxCF cfOf(const Mat4& m) { return rbxCF(positionOf(m), rotationOf(m)); }

// Motor6D, сохраняющий текущее взаимное положение частей; сустав в точке pivot (стады), ось J в осях второй части.
void addMotor(RbxDoc& doc, const std::string& name, int p0, int p1, const Vec3& pivot, const Quat& J) {
    const Mat4 a = matOf(doc.inst[(size_t)p0].props["CFrame"].cf), b = matOf(doc.inst[(size_t)p1].props["CFrame"].cf);
    const Mat4 world = matOf(rbxCF(pivot, normalize(rotationOf(b) * J)));
    const int i = doc.add("Motor6D", name, p0);
    RbxInst& m = doc.inst[(size_t)i];
    m.props["Part0"] = RbxValue::ref(p0);
    m.props["Part1"] = RbxValue::ref(p1);
    m.props["C0"] = RbxValue::cframe(cfOf(inverse(a) * world));
    m.props["C1"] = RbxValue::cframe(cfOf(inverse(b) * world));
}

std::string motorName(const std::string& bone) {
    const std::string n = simple(bone);
    if (n == "torso") return "RootJoint";
    if (n == "head") return "Neck";
    if (n == "leftarm") return "Left Shoulder";
    if (n == "rightarm") return "Right Shoulder";
    if (n == "leftleg") return "Left Hip";
    if (n == "rightleg") return "Right Hip";
    return bone;
}

struct ObjOut {
    int id = 0;
    int main = -1;                    // часть, к которой крепятся прицепленные без кости и свои части
    std::map<int, int> boneParts;     // узел кости -> часть
};

}  // namespace

bool exportRbxScene(Scene& sc, int frame, std::vector<uint8_t>& out, int* partsOut, std::string& err) {
    const float keep = sc.frame();
    sc.evaluate((float)frame);
    RbxDoc doc;
    const int root = doc.add("Model", sc.name.empty() ? "PrismLab" : sc.name, -1);
    std::map<int, ObjOut> made;
    int total = 0;
    for (auto& op : sc.objects) {
        Object& o = *op;
        if (o.type != ObjType::Model || !o.visibleNow || o.model < 0 || o.model >= (int)sc.models.size() || !sc.models[(size_t)o.model].model) continue;
        const Model& m = *sc.models[(size_t)o.model].model;
        if (!o.anim || o.anim->world.size() < m.nodes.size()) continue;
        Rig rig;
        const bool isRig = readRig(sc, o, rig) && sc.boneCount(o) >= 2;
        const Mat4 objW = o.world * o.fit;
        std::map<int, Cloud> bone;                        // по кости
        std::map<std::pair<int, int>, Cloud> rigid;       // по (узел, меш)
        for (size_t ni = 0; ni < m.nodes.size(); ni++)
            for (int mi : m.nodes[ni].meshes) {
                if (mi < 0 || mi >= (int)m.meshes.size() || o.meshHidden(mi)) continue;
                const MeshData& md = m.meshes[(size_t)mi];
                const bool skinned = md.skin >= 0 && md.skin < (int)o.anim->jointMat.size() && md.skin < (int)m.skins.size();
                const Mat4 meshW = ((size_t)mi < o.meshM.size() ? o.meshM[(size_t)mi] : Mat4()) * objW;
                const Mat4 toWorld = skinned || md.modelSpace ? meshW : meshW * o.anim->world[ni];
                std::vector<Vec3> world(md.verts.size());
                for (size_t v = 0; v < md.verts.size(); v++) {
                    const Vertex& vx = md.verts[v];
                    const Vec3 p = skinned ? skinVertex(vx, o.anim->jointMat[(size_t)md.skin]) : Vec3(vx.p[0], vx.p[1], vx.p[2]);
                    world[v] = transformPoint(toWorld, p);
                }
                // цвет: замена материала, иначе цвет вершин и средний цвет текстуры
                const MeshMat* mm = o.meshMatFor(mi);
                const bool slot = mm && mm->tint;
                Vec3 tex(1, 1, 1);
                if (md.texture >= 0 && md.texture < (int)m.textures.size() && !m.textures[(size_t)md.texture].rgba.empty()) {
                    const std::vector<uint8_t>& px = m.textures[(size_t)md.texture].rgba;
                    const size_t step = std::max<size_t>(1, px.size() / 4 / 4096) * 4;
                    double r = 0, g = 0, b = 0, n = 0;
                    for (size_t k = 0; k + 3 < px.size(); k += step) { r += px[k]; g += px[k + 1]; b += px[k + 2]; n += 255; }
                    if (n > 0) tex = Vec3((float)(r / n), (float)(g / n), (float)(b / n));
                }
                for (size_t k = 0; k + 2 < md.indices.size(); k += 3) {
                    const uint32_t ia = md.indices[k], ib = md.indices[k + 1], ic = md.indices[k + 2];
                    if (ia >= md.verts.size() || ib >= md.verts.size() || ic >= md.verts.size()) continue;
                    Cloud* cl = nullptr;
                    if (isRig && skinned) {
                        const Vertex& va = md.verts[ia];
                        int best = 0;
                        for (int q = 1; q < 4; q++) if (va.w[q] > va.w[best]) best = q;
                        const Skin& sk = m.skins[(size_t)md.skin];
                        int node = va.j[best] < sk.joints.size() ? sk.joints[va.j[best]] : -1;
                        int g = 0;
                        while (node >= 0 && !rig.isBone(node) && g++ < (int)m.nodes.size()) node = m.nodes[(size_t)node].parent;
                        if (node < 0) node = rig.bones[0];
                        cl = &bone[node];
                    } else cl = &rigid[std::make_pair((int)ni, mi)];
                    const float area = length(cross(world[ib] - world[ia], world[ic] - world[ia])) * 0.5f;
                    for (uint32_t v : {ia, ib, ic}) {
                        const Vertex& vx = md.verts[v];
                        cl->pts.push_back(world[v]);
                        Vec3 c = slot ? Vec3(mm->color[0], mm->color[1], mm->color[2])
                               : o.matOverride ? Vec3(o.color[0], o.color[1], o.color[2])
                               : Vec3(vx.c[0] / 255.f, vx.c[1] / 255.f, vx.c[2] / 255.f);
                        cl->paint(c.x * tex.x, c.y * tex.y, c.z * tex.z, area / 3.f);
                    }
                    cl->glass = o.glass;
                }
            }
        if (bone.empty() && rigid.empty()) continue;
        ObjOut made1;
        made1.id = o.id;
        const int group = isRig || bone.size() + rigid.size() > 1 ? doc.add("Model", o.name, root) : root;
        const bool attached = sc.activeParent(o, (float)frame) != nullptr;
        const Quat objQ = rotationOf(objW);
        if (isRig && !bone.empty()) {
            const Quat face = rig.face;
            std::map<int, Vec3> pivot;
            for (auto& bc : bone) {
                const Quat D = normalize(rotationOf(o.anim->world[(size_t)bc.first]) * conj(rig.restQ[(size_t)bc.first]));
                Vec3 size;
                const RbxCF cf = boxOf(bc.second.pts, normalize(objQ * D * conj(face)), size);
                made1.boneParts[bc.first] = addPart(doc, m.nodes[(size_t)bc.first].name, group, cf, size, bc.second.color(), false, bc.second.glass ? 0.6f : 0.f);
                total++;
            }
            // корень гуманоида: невидимая часть в центре торса
            int torso = -1;
            for (const auto& bp : made1.boneParts) {
                const std::string n = simple(m.nodes[(size_t)bp.first].name);
                if (n == "torso" || n == "lowertorso") torso = bp.first;
            }
            if (torso < 0) torso = made1.boneParts.begin()->first;
            const RbxCF tcf = doc.inst[(size_t)made1.boneParts[torso]].props["CFrame"].cf;
            const int hrp = addPart(doc, "HumanoidRootPart", group, tcf, rig.r15 ? Vec3(2, 2, 1) : Vec3(2, 2, 1), Vec3(0.64f, 0.63f, 0.65f), !attached, 1.f);
            total++;
            made1.main = hrp;
            const int hum = doc.add("Humanoid", "Humanoid", group);
            doc.inst[(size_t)hum].props["RigType"] = RbxValue::token(rig.r15 ? 1 : 0);
            doc.inst[(size_t)group].props["PrimaryPart"] = RbxValue::ref(hrp);
            for (const auto& bp : made1.boneParts) {
                const int b = bp.first;
                int up = rig.boneUp.count(b) ? rig.boneUp[b] : -1;
                int g = 0;
                while (up >= 0 && !made1.boneParts.count(up) && g++ < (int)m.nodes.size()) up = rig.boneUp.count(up) ? rig.boneUp[up] : -1;
                const int p0 = up >= 0 ? made1.boneParts[up] : (b == torso ? hrp : made1.boneParts[torso]);
                const Vec3 piv = positionOf(objW * o.anim->world[(size_t)b]) * (1.f / kR6Stud);
                addMotor(doc, motorName(m.nodes[(size_t)b].name), p0, bp.second, piv, rig.joint(b));
            }
        }
        for (auto& rc : rigid) {
            const int ni = rc.first.first, mi = rc.first.second;
            const Mat4 meshW = ((size_t)mi < o.meshM.size() ? o.meshM[(size_t)mi] : Mat4()) * objW;
            const Quat q = rotationOf(m.meshes[(size_t)mi].modelSpace ? meshW : meshW * o.anim->world[(size_t)ni]);
            Vec3 size;
            const RbxCF cf = boxOf(rc.second.pts, q, size);
            std::string nm = o.name;
            if (rigid.size() > 1 || !bone.empty()) {
                const std::string& a = m.nodes[(size_t)ni].name;
                const std::string& b = m.meshes[(size_t)mi].name;
                nm = !a.empty() ? a : !b.empty() ? b : o.name + " " + std::to_string(total + 1);
            }
            const bool anchored = !attached && made1.main < 0;
            const int p = addPart(doc, nm, group, cf, size, rc.second.color(), anchored, rc.second.glass ? 0.6f : 0.f);
            total++;
            if (made1.main < 0) {
                made1.main = p;
                if (group != root) doc.inst[(size_t)group].props["PrimaryPart"] = RbxValue::ref(p);
            } else addMotor(doc, nm, made1.main, p, cf.p, Quat());
        }
        made[o.id] = made1;
        if (total > 5000) { sc.evaluate(keep); err = "слишком много частей для одного файла"; return false; }
    }
    // прицепленные объекты - через Motor6D к части кости или к главной части родителя
    for (const auto& kv : made) {
        const Object* o = sc.find(kv.first);
        const ParentKey* pk = o ? sc.activeParent(*o, (float)frame) : nullptr;
        if (!pk) continue;
        auto parent = made.find(pk->parent);
        if (parent == made.end() || parent->second.main < 0 || kv.second.main < 0) {
            doc.inst[(size_t)kv.second.main].props["Anchored"] = RbxValue::boolean(true);  // родителя в файле нет
            continue;
        }
        auto bp = parent->second.boneParts.find(pk->node);
        const int p0 = bp != parent->second.boneParts.end() ? bp->second : parent->second.main;
        const Vec3 at = doc.inst[(size_t)kv.second.main].props["CFrame"].cf.p;
        addMotor(doc, o->name, p0, kv.second.main, at, Quat());
    }
    sc.evaluate(keep);
    if (total == 0) { err = "в сцене нет видимых объектов"; return false; }
    if (partsOut) *partsOut = total;
    out = writeRbxm(doc);
    return true;
}

// ---------------------------------------------------------------- импорт анимации
int applyRbxAnimation(Scene& sc, int objId, const RbxDoc& doc, int seqInst, int startFrame, std::string& err) {
    Object* o = sc.find(objId);
    Rig rig;
    if (!o || o->type != ObjType::Model || !readRig(sc, *o, rig)) { err = "выберите персонажа со скелетом"; return 0; }
    if (seqInst < 0 || seqInst >= (int)doc.inst.size() || doc.inst[(size_t)seqInst].cls != "KeyframeSequence") { err = "в файле нет анимации"; return 0; }
    const Model& m = *rig.m;
    std::map<std::string, int> byName;
    for (int b : rig.bones) byName.emplace(simple(m.nodes[(size_t)b].name), b);
    const auto kids = doc.children();
    std::vector<std::pair<float, int>> keys;
    for (int k : kids[(size_t)seqInst])
        if (doc.inst[(size_t)k].cls == "Keyframe") {
            const RbxValue* t = doc.inst[(size_t)k].get("Time");
            keys.push_back({t ? std::max(0.f, (float)t->n) : 0.f, k});
        }
    if (keys.empty()) { err = "в анимации нет ключевых кадров"; return 0; }
    std::stable_sort(keys.begin(), keys.end(), [](const std::pair<float, int>& a, const std::pair<float, int>& b) { return a.first < b.first; });

    const int fps = std::max(1, sc.proj.fps);
    std::map<int, std::map<int, BoneKey>> got;   // кость -> кадр -> ключ
    std::set<int> framesUsed;
    int last = startFrame;
    for (const auto& kf : keys) {
        const int frame = startFrame + (int)std::lround(std::min(kf.first, 600.f) * fps);
        if (frame > 3000) break;
        std::vector<int> todo = kids[(size_t)kf.second];
        size_t guard = 0;
        while (!todo.empty() && guard++ <= doc.inst.size()) {
            const int pi = todo.back();
            todo.pop_back();
            const RbxInst& pose = doc.inst[(size_t)pi];
            if (pose.cls != "Pose") continue;
            todo.insert(todo.end(), kids[(size_t)pi].begin(), kids[(size_t)pi].end());
            const RbxValue* w = pose.get("Weight");
            if (w && w->n <= 0.0001) continue;
            auto it = byName.find(simple(pose.name()));
            if (it == byName.end()) continue;
            const int b = it->second;
            const RbxValue* cf = pose.get("CFrame");
            const Quat qT = cf ? rbxQuat(cf->cf) : Quat();
            const Vec3 pT = cf ? cf->cf.p : Vec3();
            const Quat J = rig.joint(b);
            const Quat Dr = J * qT * conj(J);
            const Quat D = normalize(conj(rig.face) * Dr * rig.face);
            const Vec3 dM = rot(conj(rig.face), rot(J, pT)) * rig.stud;
            const int p = m.nodes[(size_t)b].parent;
            const Quat Wp = p >= 0 ? rig.restQ[(size_t)p] : Quat();
            const Vec3 Sp = p >= 0 ? rig.restS[(size_t)p] : Vec3(1, 1, 1);
            const Vec3 dl = rot(conj(Wp), dM);
            BoneKey k;
            k.frame = frame;
            k.r = normalize(conj(Wp) * D * Wp);
            k.t = Vec3(std::fabs(Sp.x) > 1e-6f ? zeroSmall(dl.x / Sp.x) : 0.f, std::fabs(Sp.y) > 1e-6f ? zeroSmall(dl.y / Sp.y) : 0.f,
                       std::fabs(Sp.z) > 1e-6f ? zeroSmall(dl.z / Sp.z) : 0.f);
            const RbxValue* es = pose.get("EasingStyle");
            const int style = es ? (int)es->n : 0;
            k.ease = style == 0 ? 0 : style == 1 ? 2 : 1;
            got[b][frame] = k;
            framesUsed.insert(frame);
            last = std::max(last, frame);
        }
    }
    if (got.empty()) { err = "кости персонажа не совпадают по именам с анимацией"; return 0; }
    for (auto& g : got) {
        BoneTrack* tr = nullptr;
        for (auto& x : o->boneTracks) if (x.node == g.first) tr = &x;
        if (!tr) { o->boneTracks.push_back(BoneTrack()); tr = &o->boneTracks.back(); tr->node = g.first; }
        tr->keys.erase(std::remove_if(tr->keys.begin(), tr->keys.end(), [&](const BoneKey& k) { return k.frame >= startFrame && k.frame <= last; }), tr->keys.end());
        for (const auto& k : g.second) tr->keys.push_back(k.second);
        std::sort(tr->keys.begin(), tr->keys.end(), [](const BoneKey& a, const BoneKey& b) { return a.frame < b.frame; });
    }
    // IK перекрыл бы перенесённые повороты: цепочки с этими костями выключаются (их ключи остаются)
    for (IkChain& c : o->ik)
        if (got.count(c.root) || got.count(c.mid) || got.count(c.tip)) c.enabled = false;
    if (last > sc.proj.frameEnd) sc.proj.frameEnd = std::min(last, 3000);
    sc.evaluate(sc.frame());
    return (int)framesUsed.size();
}

}  // namespace eng
