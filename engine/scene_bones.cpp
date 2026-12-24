// Разбор рига: где туловище, где конечности, габариты вершин каждой кости. Нужно для IK по конечности,
// контроллеров-лент, пирамидок внутри частей тела и плашек под стопами.
#include <algorithm>
#include <cctype>
#include <cmath>

#include "scene.h"

namespace eng {

namespace {

struct BoneShape {          // всё в пространстве модели в позе покоя
    bool has = false;       // есть вершины с весом > 0.5
    Vec3 axis{0, 1, 0}, u{1, 0, 0}, v{0, 0, 1};
    float amin = 0, amax = 0, umin = 0, umax = 0, vmin = 0, vmax = 0;
    Vec3 centroid, head, tail;
    float lowY = 0;         // самая низкая вершина самой кости и всех её потомков
    Vec3 subLo, subHi;      // габариты вершин поддерева
    bool hasSub = false;
};

struct RigInfo {
    size_t key = 0;
    std::vector<int> bones;
    std::vector<char> isBone, trunk, end, headBone, leg;
    std::vector<int> parent;               // ближайший предок-кость
    std::vector<std::vector<int>> kids;    // дочерние кости
    std::vector<Mat4> rest, restInv;
    std::vector<BoneShape> shape;
};

std::string squash(const std::string& s) {   // строчные буквы, без разделителей (кириллица остаётся)
    std::string r;
    for (size_t i = 0; i < s.size(); i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) { if (std::isalnum(c)) r += (char)std::tolower(c); continue; }
        if (c == 0xD0 && i + 1 < s.size()) {   // А..Я -> а..я
            unsigned char d = (unsigned char)s[i + 1];
            if (d >= 0x90 && d <= 0x9F) { r += (char)0xD0; r += (char)(d + 0x20); i++; continue; }
            if (d >= 0xA0 && d <= 0xAF) { r += (char)0xD1; r += (char)(d - 0x20); i++; continue; }
        }
        r += (char)c;
    }
    return r;
}

bool hasAny(const std::string& s, std::initializer_list<const char*> keys) {
    for (const char* k : keys) if (s.find(k) != std::string::npos) return true;
    return false;
}

// -1 по имени не понять, 1 правая, 2 левая
int sideFromName(const std::string& raw) {
    const std::string s = squash(raw);
    if (hasAny(s, {"right", "\xD0\xBF\xD1\x80\xD0\xB0\xD0\xB2"})) return 1;
    if (hasAny(s, {"left", "\xD0\xBB\xD0\xB5\xD0\xB2"})) return 2;
    std::string n = raw;
    const size_t colon = n.rfind(':');
    if (colon != std::string::npos) n = n.substr(colon + 1);
    const size_t L = n.size();
    if (L < 2) return -1;
    auto lc = [&](size_t i) { return (char)std::tolower((unsigned char)n[i]); };
    auto sep = [](char c) { return c == '.' || c == '_' || c == '-' || c == ' '; };
    for (int side = 1; side <= 2; side++) {
        const char ch = side == 1 ? 'r' : 'l';
        if (lc(L - 1) == ch && sep(n[L - 2])) return side;
        if (lc(0) == ch && sep(n[1])) return side;
        if (n[L - 1] == std::toupper((unsigned char)ch) && std::islower((unsigned char)n[L - 2])) return side;   // armR, legL
    }
    return -1;
}

Vec3 originOf(const Mat4& M) { return transformPoint(M, {0, 0, 0}); }

float dimOf(const Vec3& v, int i) { return i == 0 ? v.x : i == 1 ? v.y : v.z; }

void buildRig(const Model& m, const std::vector<int>& bones, RigInfo& R) {
    const int N = (int)m.nodes.size();
    R.bones = bones;
    R.isBone.assign((size_t)N, 0); R.trunk.assign((size_t)N, 0); R.end.assign((size_t)N, 0); R.headBone.assign((size_t)N, 0); R.leg.assign((size_t)N, 0);
    R.parent.assign((size_t)N, -1); R.kids.assign((size_t)N, {}); R.shape.assign((size_t)N, BoneShape());
    R.rest.assign((size_t)N, Mat4()); R.restInv.assign((size_t)N, Mat4());
    for (int n : bones) R.isBone[(size_t)n] = 1;
    std::vector<char> done((size_t)N, 0);
    for (int i = 0; i < N; i++) {
        std::vector<int> path;
        for (int k = i; k >= 0 && !done[(size_t)k] && (int)path.size() <= N; k = m.nodes[(size_t)k].parent) path.push_back(k);
        for (size_t j = path.size(); j-- > 0;) {
            const int k = path[j];
            const Node& nd = m.nodes[(size_t)k];
            const Mat4 loc = trs(nd.t, nd.r, nd.s);
            R.rest[(size_t)k] = nd.parent >= 0 ? R.rest[(size_t)nd.parent] * loc : loc;
            done[(size_t)k] = 1;
        }
    }
    for (int i = 0; i < N; i++) R.restInv[(size_t)i] = inverse(R.rest[(size_t)i]);
    for (int n : bones) {
        int p = m.nodes[(size_t)n].parent;
        for (int guard = 0; p >= 0 && !R.isBone[(size_t)p] && guard < N; guard++) p = m.nodes[(size_t)p].parent;
        R.parent[(size_t)n] = p;
        if (p >= 0) R.kids[(size_t)p].push_back(n);
    }

    // вершины, привязанные к кости с весом > 0.5 (без скина - меши под костью)
    std::vector<std::vector<Vec3>> pts((size_t)N);
    for (const MeshData& md : m.meshes) {
        if (md.skin < 0 || md.skin >= (int)m.skins.size() || md.modelSpace) continue;
        const Skin& sk = m.skins[(size_t)md.skin];
        std::vector<Mat4> toRest(sk.joints.size());
        for (size_t j = 0; j < sk.joints.size(); j++)
            if (sk.joints[j] >= 0 && sk.joints[j] < N && j < sk.invBind.size()) toRest[j] = R.rest[(size_t)sk.joints[j]] * sk.invBind[j];
        for (const Vertex& v : md.verts)
            for (int k = 0; k < 4; k++) {
                if (v.w[k] <= 0.5f || v.j[k] >= sk.joints.size()) continue;
                const int node = sk.joints[v.j[k]];
                if (node >= 0 && node < N) pts[(size_t)node].push_back(transformPoint(toRest[v.j[k]], {v.p[0], v.p[1], v.p[2]}));
            }
    }
    for (int i = 0; i < N; i++) {
        for (int mi : m.nodes[(size_t)i].meshes) {
            if (mi < 0 || mi >= (int)m.meshes.size() || m.meshes[(size_t)mi].skin >= 0) continue;
            int owner = i;
            for (int guard = 0; owner >= 0 && !R.isBone[(size_t)owner] && guard < N; guard++) owner = m.nodes[(size_t)owner].parent;
            if (owner < 0) continue;
            for (const Vertex& v : m.meshes[(size_t)mi].verts) pts[(size_t)owner].push_back(transformPoint(R.rest[(size_t)i], {v.p[0], v.p[1], v.p[2]}));
        }
    }

    // роли костей
    std::vector<int> subtree((size_t)N, 0);
    for (int n : bones) for (int k = n, g = 0; k >= 0 && g < N; k = R.parent[(size_t)k], g++) subtree[(size_t)k]++;
    for (int n : bones) {
        const std::string s = squash(m.nodes[(size_t)n].name);
        bool t = R.parent[(size_t)n] < 0;
        t |= hasAny(s, {"root", "pelvis", "hips", "torso", "spine", "chest", "waist", "abdomen", "clavicle", "collar", "armature", "body",
                        "\xD1\x82\xD0\xBE\xD1\x80\xD1\x81", "\xD1\x81\xD0\xBF\xD0\xB8\xD0\xBD", "\xD0\xB3\xD1\x80\xD1\x83\xD0\xB4", "\xD0\xBA\xD0\xBE\xD1\x80\xD0\xB5\xD0\xBD"});
        t |= s == "hip" || s == "cog" || s == "\xD1\x82\xD0\xB0\xD0\xB7";
        if (hasAny(s, {"shoulder", "\xD0\xBF\xD0\xBB\xD0\xB5\xD1\x87"}))
            for (int c : R.kids[(size_t)n]) t |= hasAny(squash(m.nodes[(size_t)c].name), {"arm", "\xD1\x80\xD1\x83\xD0\xBA", "\xD0\xBB\xD0\xBE\xD0\xBA"});   // ключица: ниже есть плечо/предплечье
        t |= bones.size() >= 8 && subtree[(size_t)n] * 2 > (int)bones.size();
        R.trunk[(size_t)n] = t;
        R.headBone[(size_t)n] = hasAny(s, {"head", "\xD0\xB3\xD0\xBE\xD0\xBB\xD0\xBE\xD0\xB2"}) && !hasAny(s, {"headtop", "headend"});
        R.end[(size_t)n] = hasAny(s, {"foot", "hand", "wrist", "ankle", "toe", "paw", "\xD1\x81\xD1\x82\xD0\xBE\xD0\xBF", "\xD1\x81\xD1\x82\xD1\x83\xD0\xBF", "\xD0\xBA\xD0\xB8\xD1\x81\xD1\x82", "\xD0\xBB\xD0\xB0\xD0\xB4\xD0\xBE\xD0\xBD"}) ||
                           (R.kids[(size_t)n].empty() && pts[(size_t)n].empty());
        R.leg[(size_t)n] = hasAny(s, {"leg", "foot", "shin", "thigh", "calf", "knee", "ankle", "toe", "\xD0\xBD\xD0\xBE\xD0\xB3", "\xD1\x81\xD1\x82\xD0\xBE\xD0\xBF", "\xD0\xB3\xD0\xBE\xD0\xBB\xD0\xB5\xD0\xBD", "\xD0\xB1\xD0\xB5\xD0\xB4\xD1\x80"});
    }

    // габариты и отрезок «голова - хвост» каждой кости
    for (int n : bones) {
        BoneShape& S = R.shape[(size_t)n];
        const std::vector<Vec3>& P = pts[(size_t)n];
        const Vec3 J = originOf(R.rest[(size_t)n]);
        const std::vector<int>& kids = R.kids[(size_t)n];
        const bool oneKid = kids.size() == 1;
        const Vec3 CJ = oneKid ? originOf(R.rest[(size_t)kids[0]]) : J;
        if (P.empty()) {
            S.head = J;
            if (oneKid) S.tail = CJ;
            else {
                const int p = R.parent[(size_t)n];
                const Vec3 d = p >= 0 ? J - originOf(R.rest[(size_t)p]) : Vec3(0, 1, 0);
                S.tail = J + d * 0.5f;
            }
            S.centroid = J;
            continue;
        }
        S.has = true;
        Vec3 lo = P[0], hi = P[0], sum(0, 0, 0);
        for (const Vec3& p : P) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
            sum = sum + p;
        }
        S.centroid = sum * (1.f / (float)P.size());
        const Vec3 c = (lo + hi) * 0.5f, sz = hi - lo;
        const float big = std::max(sz.x, std::max(sz.y, sz.z));
        const bool upright = R.trunk[(size_t)n] || R.headBone[(size_t)n];
        Vec3 axis(0, 1, 0);
        if (!upright) {
            if (oneKid && length(CJ - J) > 0.25f * big && length(CJ - J) > 1e-6f) axis = normalize(CJ - J);
            else {
                int a = 0;
                for (int i = 1; i < 3; i++) if (dimOf(sz, i) > dimOf(sz, a)) a = i;
                float second = 0;
                for (int i = 0; i < 3; i++) if (i != a) second = std::max(second, dimOf(sz, i));
                const Vec3 d = c - J;
                if (dimOf(sz, a) <= 1.15f * second && length(d) > 1e-6f) {
                    a = 0;
                    for (int i = 1; i < 3; i++) if (std::fabs(dimOf(d, i)) > std::fabs(dimOf(d, a))) a = i;
                }
                const float sign = dimOf(d, a) < -1e-6f ? -1.f : (dimOf(d, a) > 1e-6f ? 1.f : (a == 1 ? -1.f : 1.f));
                axis = a == 0 ? Vec3(sign, 0, 0) : a == 1 ? Vec3(0, sign, 0) : Vec3(0, 0, sign);
            }
        }
        S.axis = axis;
        const Vec3 ref = std::fabs(axis.x) < 0.9f ? Vec3(1, 0, 0) : Vec3(0, 0, 1);
        S.u = normalize(ref - axis * dot(ref, axis));
        S.v = cross(axis, S.u);
        S.amin = S.umin = S.vmin = 1e30f;
        S.amax = S.umax = S.vmax = -1e30f;
        for (const Vec3& p : P) {
            const float a = dot(p, S.axis), u = dot(p, S.u), v = dot(p, S.v);
            S.amin = std::min(S.amin, a); S.amax = std::max(S.amax, a);
            S.umin = std::min(S.umin, u); S.umax = std::max(S.umax, u);
            S.vmin = std::min(S.vmin, v); S.vmax = std::max(S.vmax, v);
        }
        const float cu = 0.5f * (S.umin + S.umax), cv = 0.5f * (S.vmin + S.vmax);
        auto onLine = [&](float a) { return S.axis * a + S.u * cu + S.v * cv; };
        if (R.trunk[(size_t)n]) { S.head = onLine(S.amin); S.tail = onLine(S.amax); continue; }
        const float len = std::max(1e-6f, S.amax - S.amin), half = 0.5f * std::max(1e-6f, std::min(S.umax - S.umin, S.vmax - S.vmin));
        const float aj = dot(J, S.axis);
        const bool inside = length(J - onLine(aj)) <= 0.6f * half && aj >= S.amin - 0.15f * len && aj <= S.amax + 0.15f * len;
        S.head = inside ? J : onLine(std::max(S.amin, std::min(aj, S.amax)));
        if (oneKid && length(CJ - S.head) > 0.3f * len) {
            const float ak = dot(CJ, S.axis);
            S.tail = length(CJ - onLine(ak)) <= half ? CJ : onLine(ak);
        } else {
            S.tail = onLine(std::fabs(S.amax - aj) >= std::fabs(S.amin - aj) ? S.amax : S.amin);
        }
    }
    // габариты поддерева (для плашки под стопой)
    for (int n : bones) {
        for (const Vec3& p : pts[(size_t)n]) {
            for (int k = n, g = 0; k >= 0 && g < N; k = R.parent[(size_t)k], g++) {
                BoneShape& S = R.shape[(size_t)k];
                if (!S.hasSub) { S.subLo = S.subHi = p; S.hasSub = true; }
                S.subLo = {std::min(S.subLo.x, p.x), std::min(S.subLo.y, p.y), std::min(S.subLo.z, p.z)};
                S.subHi = {std::max(S.subHi.x, p.x), std::max(S.subHi.y, p.y), std::max(S.subHi.z, p.z)};
                S.lowY = S.subLo.y;
            }
        }
    }
}

const RigInfo* rigOf(const Scene& sc, const Object& o) {
    if (o.type != ObjType::Model || o.model < 0 || o.model >= (int)sc.models.size() || !sc.models[(size_t)o.model].model) return nullptr;
    const Model& m = *sc.models[(size_t)o.model].model;
    size_t key = m.nodes.size() * 1000003u + m.meshes.size() * 7919u + 1u;
    for (const MeshData& md : m.meshes) key = key * 31u + md.verts.size();
    auto cached = std::static_pointer_cast<RigInfo>(m.rigCache);
    if (!cached || cached->key != key) {
        cached = std::make_shared<RigInfo>();
        cached->key = key;
        buildRig(m, sc.boneNodes(o), *cached);
        m.rigCache = cached;
    }
    return cached.get();
}

bool isBoneOf(const RigInfo* R, int n) { return R && n >= 0 && n < (int)R->isBone.size() && R->isBone[(size_t)n]; }

// матрица «поза покоя модели -> мир» для вершин кости
bool poseMat(const RigInfo& R, const Object& o, int n, Mat4& M) {
    if (!o.anim || n < 0 || n >= (int)o.anim->world.size()) return false;
    M = o.world * o.fit * o.anim->world[(size_t)n] * R.restInv[(size_t)n];
    return true;
}

}  // namespace

bool Scene::isTrunkBone(const Object& o, int node) const {
    const RigInfo* R = rigOf(*this, o);
    return isBoneOf(R, node) && R->trunk[(size_t)node];
}

bool Scene::boneHasVerts(const Object& o, int node) const {
    const RigInfo* R = rigOf(*this, o);
    return isBoneOf(R, node) && R->shape[(size_t)node].has;
}

IkLimb Scene::ikLimb(const Object& o, int node) const {
    IkLimb L;
    const RigInfo* R = rigOf(*this, o);
    if (!isBoneOf(R, node) || R->trunk[(size_t)node]) return L;
    auto limb = [&](int n) { return n >= 0 && !R->trunk[(size_t)n]; };
    auto virtualEnd = [&](int n) { L.endNode = n; L.endLocal = transformPoint(R->restInv[(size_t)n], R->shape[(size_t)n].tail); };
    auto jointEnd = [&](int n) { L.endNode = n; L.endLocal = Vec3(); };
    const int p = R->parent[(size_t)node];
    const int g = p >= 0 ? R->parent[(size_t)p] : -1;
    L.ok = true;
    if (limb(p) && limb(g)) { L.root = g; L.mid = p; jointEnd(node); return L; }       // бедро - голень - стопа
    if (limb(p) && R->end[(size_t)node]) { L.root = p; jointEnd(node); return L; }     // одна кость до стопы/кисти
    if (limb(p)) { L.root = p; L.mid = node; virtualEnd(node); return L; }             // выбрана нижняя кость конечности
    for (int c : R->kids[(size_t)node]) {                                              // выбрана верхняя кость
        if (!limb(c) || R->end[(size_t)c]) continue;
        L.root = node; L.mid = c; virtualEnd(c);
        return L;
    }
    L.root = node;                                                                     // конечность из одной кости (R6)
    if (R->kids[(size_t)node].size() == 1 && R->end[(size_t)R->kids[(size_t)node][0]]) jointEnd(R->kids[(size_t)node][0]);
    else virtualEnd(node);
    return L;
}

bool Scene::ikHasPole(const Object& o, const IkChain& c) const { return c.kind == 0 && ikLimb(o, c.tip).mid >= 0; }

int Scene::boneSide(const Object& o, int node) const {
    const RigInfo* R = rigOf(*this, o);
    if (!isBoneOf(R, node)) return 0;
    const Model& m = *models[(size_t)o.model].model;
    const int byName = sideFromName(m.nodes[(size_t)node].name);
    if (byName > 0) return byName;
    if (R->trunk[(size_t)node] || R->headBone[(size_t)node]) return 0;
    const float x = transformPoint(o.fit, R->shape[(size_t)node].centroid).x;
    return x < -0.05f ? 1 : (x > 0.05f ? 2 : 0);
}

bool Scene::boneSegment(const Object& o, int node, Vec3& headW, Vec3& tailW) const {
    const RigInfo* R = rigOf(*this, o);
    Mat4 M;
    if (!isBoneOf(R, node) || !poseMat(*R, o, node, M)) return false;
    const BoneShape& S = R->shape[(size_t)node];
    if (!S.has && (R->trunk[(size_t)node] || R->kids[(size_t)node].size() != 1)) return false;   // технический узел без вершин
    headW = transformPoint(M, S.head);
    tailW = transformPoint(M, S.tail);
    return true;
}

bool Scene::boneController(const Object& o, int node, std::vector<Vec3>& a, std::vector<Vec3>& b) const {
    a.clear(); b.clear();
    const RigInfo* R = rigOf(*this, o);
    Mat4 M;
    if (!isBoneOf(R, node) || !poseMat(*R, o, node, M)) return false;
    const BoneShape& S = R->shape[(size_t)node];
    if (!S.has) return false;
    const float cu = 0.5f * (S.umin + S.umax), cv = 0.5f * (S.vmin + S.vmax);
    const float hu = 0.52f * (S.umax - S.umin), hv = 0.52f * (S.vmax - S.vmin);   // на 4% наружу от меша
    const float len = S.amax - S.amin;
    auto at = [&](float s, float du, float dv) { return transformPoint(M, S.axis * s + S.u * (cu + du) + S.v * (cv + dv)); };
    if (R->headBone[(size_t)node]) {   // нимб над макушкой
        const float rad = std::max(hu, hv) * 0.8f, s = S.amax + 0.16f * len;
        for (int i = 0; i < 20; i++) {
            const float t = 6.2831853f * (float)i / 20.f;
            a.push_back(at(s, std::cos(t) * rad, std::sin(t) * rad));
            b.push_back(at(s + 0.07f * len, std::cos(t) * rad, std::sin(t) * rad));
        }
        return true;
    }
    const float mid = 0.5f * (S.amin + S.amax), h = std::min(0.07f * len, 0.35f * std::min(hu, hv));
    const float ch = 0.3f * std::min(hu, hv);
    const float pu[8] = {-hu + ch, hu - ch, hu, hu, hu - ch, -hu + ch, -hu, -hu};
    const float pv[8] = {-hv, -hv, -hv + ch, hv - ch, hv, hv, hv - ch, -hv + ch};
    for (int i = 0; i < 8; i++) { a.push_back(at(mid - h, pu[i], pv[i])); b.push_back(at(mid + h, pu[i], pv[i])); }
    return true;
}

bool Scene::footPlate(const Object& o, const IkChain& c, const Vec3& target, Vec3 out[4]) const {
    const RigInfo* R = rigOf(*this, o);
    if (!R || c.kind != 0) return false;
    const IkLimb L = ikLimb(o, c.tip);
    if (!L.ok || L.endNode < 0) return false;
    const bool leg = R->leg[(size_t)L.root] || (L.mid >= 0 && R->leg[(size_t)L.mid]) || R->leg[(size_t)L.endNode];
    if (!leg) return false;
    const BoneShape& S = R->shape[(size_t)L.endNode];
    const BoneShape& src = S.hasSub ? S : R->shape[(size_t)L.root];
    if (!src.hasSub) return false;
    const Mat4 W = o.world * o.fit;
    const Vec3 up = transformDir(W, {0, 1, 0});
    const float scale = std::max(1e-6f, length(up));
    const float endY = transformPoint(R->rest[(size_t)L.endNode], L.endLocal).y;
    const float drop = std::max(0.f, endY - src.lowY) * scale;
    const float hx = 0.62f * (src.subHi.x - src.subLo.x) * scale, hz = 0.7f * (src.subHi.z - src.subLo.z) * scale;
    Vec3 right = transformDir(W, {1, 0, 0});
    right.y = 0;
    right = length(right) > 1e-6f ? normalize(right) : Vec3(1, 0, 0);
    const Vec3 fwd = cross(right, Vec3(0, 1, 0));
    const Vec3 ct = target - Vec3(0, drop, 0);
    out[0] = ct - right * hx - fwd * hz; out[1] = ct + right * hx - fwd * hz;
    out[2] = ct + right * hx + fwd * hz; out[3] = ct - right * hx + fwd * hz;
    return true;
}

}  // namespace eng
