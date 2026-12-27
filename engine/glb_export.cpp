#include "glb_export.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <functional>
#include <fstream>
#include <iterator>
#include <map>
#include <set>

#include "json.h"
#include "image.h"
#include "png_writer.h"

namespace eng {
namespace {

std::string num(double v) {
    if (!std::isfinite(v)) v = 0;
    char b[40];
    std::snprintf(b, sizeof b, "%.9g", v);
    return b;
}

std::string esc(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o;
}

// Имя узла для Godot: без . : / @ % " и управляющих символов (Godot их заменяет сам и ломает привязки), не пустое.
std::string cleanName(const std::string& n) {
    std::string o;
    for (unsigned char c : n) o += (c < 0x20 || c == '.' || c == ':' || c == '/' || c == '@' || c == '%' || c == '"' || c == '\\') ? '_' : (char)c;
    while (!o.empty() && o.back() == ' ') o.pop_back();
    return o.empty() ? std::string("node") : o;
}
// Чистка ключей: -0 -> 0, шум около 1 у масштаба -> ровно 1, единичный кватернион (без ошибки округления)
float cleanF(float v) { return (!std::isfinite(v) || std::fabs(v) < 1e-9f) ? 0.f : v; }
Vec3 cleanT(const Vec3& v) { return {cleanF(v.x), cleanF(v.y), cleanF(v.z)}; }
Vec3 cleanS(const Vec3& v) {
    auto f = [](float x) { x = cleanF(x); return std::fabs(x - 1.f) < 1e-5f ? 1.f : x; };
    return {f(v.x), f(v.y), f(v.z)};
}
Quat cleanQ(const Quat& q) {
    float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (!(l > 1e-12f) || !std::isfinite(l)) return Quat(0, 0, 0, 1);
    return Quat(cleanF(q.x / l), cleanF(q.y / l), cleanF(q.z / l), cleanF(q.w / l));
}

std::string vec3s(const Vec3& v) { return "[" + num(v.x) + "," + num(v.y) + "," + num(v.z) + "]"; }
std::string quats(const Quat& q) { return "[" + num(q.x) + "," + num(q.y) + "," + num(q.z) + "," + num(q.w) + "]"; }

struct Writer {
    std::vector<uint8_t> bin;
    std::string views, accs;
    int nViews = 0, nAccs = 0;

    int view(const void* d, size_t n, int target = 0) {
        while (bin.size() % 4) bin.push_back(0);
        size_t off = bin.size();
        const uint8_t* p = (const uint8_t*)d;
        bin.insert(bin.end(), p, p + n);
        if (nViews) views += ",";
        views += "{\"buffer\":0,\"byteOffset\":" + std::to_string(off) + ",\"byteLength\":" + std::to_string(n);
        if (target) views += ",\"target\":" + std::to_string(target);
        views += "}";
        return nViews++;
    }
    int acc(int bv, int comp, size_t count, const char* type, bool norm = false, const std::string& mn = "", const std::string& mx = "") {
        if (nAccs) accs += ",";
        accs += "{\"bufferView\":" + std::to_string(bv) + ",\"componentType\":" + std::to_string(comp) + ",\"count\":" + std::to_string(count) +
                ",\"type\":\"" + type + "\"";
        if (norm) accs += ",\"normalized\":true";
        if (!mn.empty()) accs += ",\"min\":" + mn + ",\"max\":" + mx;
        accs += "}";
        return nAccs++;
    }
};

constexpr int kFloat = 5126, kUByte = 5121, kUInt = 5125;

}  // namespace

bool exportSkeletalGlb(Scene& sc, int objectId, const GlbOptions& opt, std::vector<uint8_t>& out, std::string& err) {
    Object* o = sc.find(objectId);
    if (!o || o->type != ObjType::Model || o->model < 0 || o->model >= (int)sc.models.size() || !sc.models[o->model].model) {
        err = "Выберите модель со скелетом";
        return false;
    }
    const Model& m = *sc.models[o->model].model;
    const int N = (int)m.nodes.size();
    if (N == 0) { err = "В модели нет узлов"; return false; }
    int f0 = std::min(opt.f0, opt.f1), f1 = std::max(opt.f0, opt.f1);
    f1 = std::min(f1, f0 + 6000);
    // какие кадры запекаются: либо диапазон проекта одним клипом, либо каждый именованный блок отдельно
    struct Seg { std::string name; int off, len; };
    std::vector<int> frames;
    std::vector<Seg> segs;
    const std::vector<GameClip>& clips = opt.clipsFrom ? *opt.clipsFrom : o->gameClips;
    if (opt.gameClips && !clips.empty()) {
        std::vector<std::string> usedNames;
        for (const GameClip& gc : clips) {
            std::string nm = opt.clipPrefix + gc.name;
            for (char& ch : nm) if (ch == '/' || ch == ':' || ch == ',' || ch == '[' || (unsigned char)ch < 32) ch = '_';
            std::string uq = nm;
            for (int i = 2; std::find(usedNames.begin(), usedNames.end(), uq) != usedNames.end(); i++) uq = nm + "_" + std::to_string(i);
            usedNames.push_back(uq);
            Seg sg{uq, (int)frames.size(), 0};
            for (int f = gc.start; f <= gc.end && (int)frames.size() < 12000; f++) frames.push_back(f);
            sg.len = (int)frames.size() - sg.off;
            if (sg.len > 0) segs.push_back(sg);
        }
    } else {
        for (int f = f0; f <= f1; f++) frames.push_back(f);
        segs.push_back({opt.animName.empty() ? std::string("PrismLab") : opt.animName, 0, (int)frames.size()});
    }
    const int F = (int)frames.size();
    if (F == 0) { err = "Пустой диапазон кадров"; return false; }
    const int fps = std::max(1, opt.fps);
    if ((long long)N * F > 3000000LL) { err = "Слишком много данных: сократите диапазон кадров"; return false; }

    // ---- запекание поз ----
    const float keepFrame = sc.frame();
    // предметы, прицепленные к этой модели (оружие, сумка): уходят в файл вместе с ней
    struct ItemBake {
        int id = -1;
        std::vector<Mat4> rel;  // положение предмета относительно модели по кадрам
        std::vector<Mat4> world;  // положение предмета в сцене по кадрам (для брошенных и переданных предметов)
        std::vector<int> act;     // кость, к которой предмет прицеплен в этом кадре (-1 - не прицеплен к этой модели)
        bool constBone = true;  // всё время прицеплен к одной кости с неизменным смещением
        bool constRoot = true;  // всё время прицеплен к объекту целиком с неизменным смещением
        int node = -2;
        Mat4 off;
    };
    std::vector<ItemBake> items;
    if (opt.mesh) {
        for (auto& op : sc.objects) {
            const Object* it = op.get();
            if (it->id == objectId || it->type != ObjType::Model || it->model < 0 || it->model >= (int)sc.models.size() || !sc.models[it->model].model) continue;
            if (!it->visible && it->visKeys.empty()) continue;   // скрытые объекты в файл не попадают
            bool att = false;
            for (auto& pk : it->parents) if (pk.parent == objectId && pk.frame <= (segs.size() > 1 ? frames.back() : f1)) att = true;
            if (att && opt.onlyItems && std::find(opt.onlyItems->begin(), opt.onlyItems->end(), it->id) == opt.onlyItems->end()) att = false;
            if (att) { ItemBake b; b.id = it->id; b.rel.resize((size_t)F); b.world.resize((size_t)F); b.act.assign((size_t)F, -1); items.push_back(std::move(b)); }
        }
    }
    std::vector<std::vector<Vec3>> T(N, std::vector<Vec3>((size_t)F)), S(N, std::vector<Vec3>((size_t)F));
    std::vector<std::vector<Quat>> R(N, std::vector<Quat>((size_t)F));
    std::vector<Vec3> rT((size_t)F), rS((size_t)F);
    std::vector<Quat> rR((size_t)F);
    // меши, которые двигаются сами (ключи меша или запечённая физика): для них отдельные узлы с анимацией
    struct MeshAnim { int mi = 0, node = -1; bool skinned = false; std::vector<Vec3> t, s; std::vector<Quat> r; bool moves = false; std::vector<Vertex> baked; Vec3 pivot0; Mat4 root0; };
    std::vector<MeshAnim> manim;
    if (opt.mesh)
        for (const MeshXf& x : o->meshXf) {
            if (x.keys.empty() || x.mesh < 0 || x.mesh >= (int)m.meshes.size() || o->meshHidden(x.mesh)) continue;
            MeshAnim a;
            a.mi = x.mesh;
            for (int ni = 0; ni < N && a.node < 0; ni++)
                for (int q : m.nodes[(size_t)ni].meshes) if (q == x.mesh) { a.node = ni; break; }
            if (a.node < 0) continue;
            const MeshData& md = m.meshes[(size_t)x.mesh];
            a.skinned = md.skin >= 0 && md.skin < (int)m.skins.size();
            a.t.resize((size_t)F); a.s.resize((size_t)F); a.r.resize((size_t)F);
            manim.push_back(std::move(a));
        }
    for (int k = 0; k < F; k++) {
        sc.evaluate((float)frames[(size_t)k]);
        o = sc.find(objectId);
        if (!o || !o->anim || (int)o->anim->world.size() < N) { sc.evaluate(keepFrame); err = "Нет позы скелета"; return false; }
        const auto& W = o->anim->world;
        for (int i = 0; i < N; i++) {
            Mat4 loc = W[(size_t)i];
            int p = m.nodes[(size_t)i].parent;
            if (p >= 0 && p < N) loc = inverse(W[(size_t)p]) * W[(size_t)i];
            Vec3 t, s;
            Quat q;
            decompose(loc, t, q, s);
            if (k > 0 && dot(q, R[i][(size_t)k - 1]) < 0) q = Quat(-q.x, -q.y, -q.z, -q.w);  // без «прокрутки» на стыках
            T[i][(size_t)k] = t; R[i][(size_t)k] = q; S[i][(size_t)k] = s;
        }
        {
            const Mat4 invRoot = inverse(o->world * o->fit);
            for (ItemBake& b : items) {
                const Object* it = sc.find(b.id);
                if (!it) { b.constBone = false; b.rel[(size_t)k] = Mat4(); continue; }
                b.rel[(size_t)k] = invRoot * it->world;
                b.world[(size_t)k] = it->world;
                const ParentKey* pk = sc.activeParent(*it, (float)frames[(size_t)k]);
                if (pk && pk->parent == objectId) b.act[(size_t)k] = pk->node;
                if (!pk || pk->parent != objectId || pk->node < 0) b.constBone = false;
                else if (k == 0 || b.node == -2) { b.node = pk->node; b.off = pk->offset; }
                else if (pk->node != b.node) b.constBone = false;
                else { float d = 0; for (int c = 0; c < 16; c++) d += std::fabs(pk->offset.m[c] - b.off.m[c]); if (d > 1e-4f) b.constBone = false; }
                if (k > 0 && (!pk || pk->parent != objectId)) b.constBone = false;
                if (!pk || pk->parent != objectId || pk->node >= 0) b.constRoot = false;
                else if (k > 0) { float d = 0; for (int c = 0; c < 16; c++) d += std::fabs(b.rel[(size_t)k].m[c] - b.rel[0].m[c]); if (d > 1e-4f) b.constRoot = false; }
            }
        }
        for (MeshAnim& a : manim) {
            const Mat4 rootW = o->world * o->fit;
            const Mat4 mm = (size_t)a.mi < o->meshM.size() ? o->meshM[(size_t)a.mi] : Mat4();
            Mat4 L;
            if (a.skinned) {   // часть тела, уехавшая сама: жёсткая копия в позе первого кадра
                Vec3 pw;
                sc.meshPivot(*o, a.mi, pw);
                if (k == 0) {
                    a.pivot0 = pw;
                    a.root0 = rootW;
                    const MeshData& md = m.meshes[(size_t)a.mi];
                    a.baked = md.verts;
                    if (md.skin < (int)o->anim->jointMat.size())
                        for (Vertex& v : a.baked) {
                            Vertex tip = v;
                            for (int c = 0; c < 3; c++) tip.p[c] += v.n[c] * 0.01f;
                            const Vec3 p0 = skinVertex(v, o->anim->jointMat[(size_t)md.skin]);
                            const Vec3 n0 = normalize(skinVertex(tip, o->anim->jointMat[(size_t)md.skin]) - p0);
                            v.p[0] = p0.x; v.p[1] = p0.y; v.p[2] = p0.z;
                            v.n[0] = n0.x; v.n[1] = n0.y; v.n[2] = n0.z;
                        }
                }
                L = inverse(rootW) * mm * translate(pw - a.pivot0) * a.root0;
            } else {
                const Mat4 A = rootW * W[(size_t)a.node];
                L = inverse(A) * mm * A;
            }
            decompose(L, a.t[(size_t)k], a.r[(size_t)k], a.s[(size_t)k]);
            if (k > 0 && dot(a.r[(size_t)k], a.r[(size_t)k - 1]) < 0) { Quat& q = a.r[(size_t)k]; q = Quat(-q.x, -q.y, -q.z, -q.w); }
            for (int c = 0; c < 16; c++) if (std::fabs(L.m[c] - Mat4().m[c]) > 1e-4f) a.moves = true;
        }
        if (opt.rootMotion) {
            Vec3 t, s;
            Quat q;
            decompose(o->world * o->fit, t, q, s);
            if (k > 0 && dot(q, rR[(size_t)k - 1]) < 0) q = Quat(-q.x, -q.y, -q.z, -q.w);
            rT[(size_t)k] = t; rR[(size_t)k] = q; rS[(size_t)k] = s;
        }
    }
    sc.evaluate(keepFrame);

    Writer w;
    std::string jMeshes, jMaterials, jTextures, jImages, jSkins, jNodes, jAnims;
    int nMeshes = 0, nMaterials = 0;

    // ---- геометрия: текстуры, материалы, меши, скины ----
    struct Attach { int node, mesh, skin; int src = -1; };
    int nTex = 0;
    std::map<std::string, int> embedded;   // путь -> номер текстуры glTF
    auto embedImage = [&](const std::string& path) -> int {
        auto it = embedded.find(path);
        if (it != embedded.end()) return it->second;
        int idx = -1;
        std::ifstream f(path, std::ios::binary);
        std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        Image im;
        std::vector<uint8_t> png;
        if (!data.empty() && decodeImage(data.data(), data.size(), im) && im.w > 0 && im.h > 0) {
            downscaleToMax(im, 2048);
            if (encodePNG(im.rgba.data(), im.w, im.h, png, false) && !png.empty()) {
                int bv = w.view(png.data(), png.size());
                if (jImages.size()) jImages += ",";
                jImages += "{\"bufferView\":" + std::to_string(bv) + ",\"mimeType\":\"image/png\"}";
                if (jTextures.size()) jTextures += ",";
                jTextures += "{\"sampler\":0,\"source\":" + std::to_string(nTex) + "}";
                idx = nTex++;
            }
        }
        embedded[path] = idx;
        return idx;
    };
    auto addGeometry = [&](const Model& mm, bool withSkin, std::vector<Attach>& attach, const Object* owner) {
    const int texBase = nTex;
    const int texCount = (int)mm.textures.size();
    if (opt.mesh) {
        for (size_t i = 0; i < mm.textures.size(); i++) {
            const Texture& t = mm.textures[i];
            std::vector<uint8_t> png;
            if (!(t.w > 0 && t.h > 0 && t.rgba.size() >= (size_t)t.w * t.h * 4 && encodePNG(t.rgba.data(), t.w, t.h, png, false))) png.clear();
            if (jImages.size()) jImages += ",";
            if (png.size()) {
                int bv = w.view(png.data(), png.size());
                jImages += "{\"bufferView\":" + std::to_string(bv) + ",\"mimeType\":\"image/png\"}";
            } else {
                static const uint8_t px[4] = {255, 255, 255, 255};
                std::vector<uint8_t> one;
                encodePNG(px, 1, 1, one, false);
                int bv = w.view(one.data(), one.size());
                jImages += "{\"bufferView\":" + std::to_string(bv) + ",\"mimeType\":\"image/png\"}";
            }
            if (jTextures.size()) jTextures += ",";
            jTextures += "{\"sampler\":0,\"source\":" + std::to_string(texBase + (int)i) + "}";
            nTex++;
        }
    }
    auto texRef = [&](int idx) { return idx >= 0 && idx < texCount; };
    auto ti = [&](int idx) { return std::to_string(texBase + idx); };

    if (opt.mesh) {
        for (int ni = 0; ni < (int)mm.nodes.size(); ni++)
            for (int mi : mm.nodes[(size_t)ni].meshes) {
                if (mi < 0 || mi >= (int)mm.meshes.size()) continue;
                const MeshData& md = mm.meshes[(size_t)mi];
                if (md.verts.empty() || md.indices.empty()) continue;
                if (owner && owner->meshHidden(mi)) continue;   // скрытый (например, отсоединённый) меш в файл не попадает
                const std::vector<Vertex>* verts = &md.verts;
                bool rigidCopy = false;
                if (withSkin)
                    for (const MeshAnim& a : manim) if (a.mi == mi && a.moves && a.skinned) { verts = &a.baked; rigidCopy = true; }
                const size_t V = md.verts.size();
                std::vector<float> pos(V * 3), nrm(V * 3), uv(V * 2), wt(V * 4);
                std::vector<uint8_t> col(V * 4), jn(V * 4);
                bool hasCol = false;
                Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
                for (size_t v = 0; v < V; v++) {
                    const Vertex& x = (*verts)[v];
                    for (int c = 0; c < 3; c++) { pos[v * 3 + c] = x.p[c]; nrm[v * 3 + c] = x.n[c]; }
                    uv[v * 2] = x.uv[0]; uv[v * 2 + 1] = x.uv[1];
                    for (int c = 0; c < 4; c++) { col[v * 4 + c] = x.c[c]; jn[v * 4 + c] = x.j[c]; wt[v * 4 + c] = x.w[c]; if (x.c[c] != 255) hasCol = true; }
                    lo = {std::min(lo.x, x.p[0]), std::min(lo.y, x.p[1]), std::min(lo.z, x.p[2])};
                    hi = {std::max(hi.x, x.p[0]), std::max(hi.y, x.p[1]), std::max(hi.z, x.p[2])};
                }
                const bool skinned = withSkin && !rigidCopy && md.skin >= 0 && md.skin < (int)mm.skins.size();
                std::string attrs = "\"POSITION\":" + std::to_string(w.acc(w.view(pos.data(), pos.size() * 4, 34962), kFloat, V, "VEC3", false,
                                                                           vec3s(lo), vec3s(hi)));
                attrs += ",\"NORMAL\":" + std::to_string(w.acc(w.view(nrm.data(), nrm.size() * 4, 34962), kFloat, V, "VEC3"));
                attrs += ",\"TEXCOORD_0\":" + std::to_string(w.acc(w.view(uv.data(), uv.size() * 4, 34962), kFloat, V, "VEC2"));
                if (hasCol) attrs += ",\"COLOR_0\":" + std::to_string(w.acc(w.view(col.data(), col.size(), 34962), kUByte, V, "VEC4", true));
                if (skinned) {
                    attrs += ",\"JOINTS_0\":" + std::to_string(w.acc(w.view(jn.data(), jn.size(), 34962), kUByte, V, "VEC4"));
                    attrs += ",\"WEIGHTS_0\":" + std::to_string(w.acc(w.view(wt.data(), wt.size() * 4, 34962), kFloat, V, "VEC4"));
                }
                int idxAcc = w.acc(w.view(md.indices.data(), md.indices.size() * 4, 34963), kUInt, md.indices.size(), "SCALAR");

                // материал
                std::string mat = "{\"name\":\"" + esc(md.name.empty() ? "mat" + std::to_string(mi) : md.name) + "\",\"pbrMetallicRoughness\":{";
                const MeshMat* mmx = owner ? owner->meshMatFor(mi) : nullptr;
                const bool slotTint = mmx && mmx->tint && !(owner && owner->glass);
                const bool slotAlpha = slotTint && mmx->transp > 0.5f;
                const float aF = slotAlpha ? 0.8f * (1.f - mmx->transp / 100.f) : 1.f;
                mat += "\"baseColorFactor\":[" + (slotTint ? num(mmx->color[0]) + "," + num(mmx->color[1]) + "," + num(mmx->color[2]) : std::string("1,1,1")) + "," + num(aF) +
                       "],\"metallicFactor\":" + num(slotTint ? mmx->metallic : md.metallic) + ",\"roughnessFactor\":" + num(slotTint ? mmx->roughness : md.roughness);
                // картинка из галереи вместо текстуры (для слота или для всего объекта) встраивается в файл
                int overTex = -1;
                if (owner) {
                    const std::string tp = owner->texPathFor(mi);
                    if (!tp.empty() && opt.mesh) overTex = embedImage(tp);
                }
                if (overTex >= 0) mat += ",\"baseColorTexture\":{\"index\":" + std::to_string(overTex) + "}";
                else if (texRef(md.texture)) mat += ",\"baseColorTexture\":{\"index\":" + ti(md.texture) + "}";
                if (texRef(md.texMR)) mat += ",\"metallicRoughnessTexture\":{\"index\":" + ti(md.texMR) + "}";
                mat += "}";
                if (texRef(md.texNormal)) mat += ",\"normalTexture\":{\"index\":" + ti(md.texNormal) + ",\"scale\":" + num(md.normalScale) + "}";
                if (texRef(md.texOcclusion)) mat += ",\"occlusionTexture\":{\"index\":" + ti(md.texOcclusion) + "}";
                if (texRef(md.texEmissive) || md.emissive[0] + md.emissive[1] + md.emissive[2] > 0)
                    mat += ",\"emissiveFactor\":[" + num(texRef(md.texEmissive) ? 1.0 : md.emissive[0]) + "," + num(texRef(md.texEmissive) ? 1.0 : md.emissive[1]) + "," +
                           num(texRef(md.texEmissive) ? 1.0 : md.emissive[2]) + "]";
                if (texRef(md.texEmissive)) mat += ",\"emissiveTexture\":{\"index\":" + ti(md.texEmissive) + "}";
                mat += std::string(",\"alphaMode\":\"") + (slotAlpha || md.alphaMode == 2 ? "BLEND" : md.alphaMode == 1 ? "MASK" : "OPAQUE") + "\"";
                if (md.alphaMode == 1 && !slotAlpha) mat += ",\"alphaCutoff\":" + num(md.alphaCutoff);
                if (md.doubleSided) mat += ",\"doubleSided\":true";
                mat += "}";
                if (jMaterials.size()) jMaterials += ",";
                jMaterials += mat;
                int matIdx = nMaterials++;

                if (jMeshes.size()) jMeshes += ",";
                jMeshes += "{\"name\":\"" + esc(md.name.empty() ? "mesh" + std::to_string(mi) : md.name) + "\",\"primitives\":[{\"attributes\":{" + attrs + "},\"indices\":" +
                           std::to_string(idxAcc) + ",\"material\":" + std::to_string(matIdx) + ",\"mode\":4}]}";
                attach.push_back({ni, nMeshes++, skinned ? md.skin : -1, mi});
            }
        // скины
        if (withSkin) for (size_t si = 0; si < mm.skins.size(); si++) {
            const Skin& sk = mm.skins[si];
            std::vector<float> ib(sk.joints.size() * 16);
            for (size_t j = 0; j < sk.joints.size(); j++) {
                Mat4 b = j < sk.invBind.size() ? sk.invBind[j] : Mat4();
                std::memcpy(&ib[j * 16], b.m, sizeof b.m);
            }
            std::string js;
            for (size_t j = 0; j < sk.joints.size(); j++) js += (j ? "," : "") + std::to_string(std::max(0, std::min(N - 1, sk.joints[j])));
            if (jSkins.size()) jSkins += ",";
            jSkins += "{\"inverseBindMatrices\":" + std::to_string(w.acc(w.view(ib.data(), ib.size() * 4), kFloat, sk.joints.size(), "MAT4")) + ",\"joints\":[" + js + "]}";
        }
    }
    };
    std::vector<Attach> attach;  // (узел модели, glTF-меш, скин)
    addGeometry(m, true, attach, o);

    // ---- узлы ----
    // имена узлов и костей уникальны во всём файле (Godot склеивает одинаковые и теряет привязки костей)
    std::set<std::string> usedNames;
    auto uname = [&](const std::string& base) {
        std::string b = cleanName(base), c = b;
        for (int n = 1; !usedNames.insert(c).second; n++) c = b + "_" + std::to_string(n);
        return c;
    };
    std::vector<std::string> nodeName((size_t)N);
    for (int i = 0; i < N; i++) nodeName[(size_t)i] = uname(m.nodes[(size_t)i].name.empty() ? "node" + std::to_string(i) : m.nodes[(size_t)i].name);
    const std::string rootName = opt.rootMotion ? uname("Root") : std::string();
    const int rootIdx = opt.rootMotion ? N : -1;
    std::vector<std::vector<int>> kids((size_t)N + (opt.rootMotion ? 1 : 0));
    std::vector<int> topNodes;
    for (int i = 0; i < N; i++) {
        int p = m.nodes[(size_t)i].parent;
        if (p >= 0 && p < N) kids[(size_t)p].push_back(i);
        else if (opt.rootMotion) kids[(size_t)N].push_back(i);
        else topNodes.push_back(i);
    }
    // меши: первый меш узла - на самом узле, остальные - дочерними узлами
    struct Extra { int mesh, skin; int parent; };
    std::vector<int> nodeMesh((size_t)N, -1), nodeSkin((size_t)N, -1);
    std::vector<std::string> extraNodes;
    int nextIdx = N + (opt.rootMotion ? 1 : 0);
    struct MeshNode { int idx; size_t ai; };
    std::vector<MeshNode> meshNodes;
    for (const Attach& a : attach) {
        size_t ai = manim.size();
        for (size_t q = 0; q < manim.size(); q++) if (manim[q].mi == a.src && manim[q].moves) ai = q;
        if (ai < manim.size()) {   // свой узел: его положение, поворот и масштаб анимируются
            const int idx = nextIdx++;
            const MeshAnim& an = manim[ai];
            std::string e = "{\"name\":\"" + esc(uname(nodeName[(size_t)a.node] + "_part" + std::to_string(a.src))) + "\",\"mesh\":" + std::to_string(a.mesh);
            if (a.skin >= 0) e += ",\"skin\":" + std::to_string(a.skin);
            e += ",\"translation\":" + vec3s(cleanT(an.t[0])) + ",\"rotation\":" + quats(cleanQ(an.r[0])) + ",\"scale\":" + vec3s(cleanS(an.s[0])) + "}";
            extraNodes.push_back(e);
            if (!an.skinned) kids[(size_t)a.node].push_back(idx);
            else if (opt.rootMotion) kids[(size_t)N].push_back(idx);
            else topNodes.push_back(idx);
            meshNodes.push_back({idx, ai});
            continue;
        }
        if (nodeMesh[(size_t)a.node] < 0 && (nodeSkin[(size_t)a.node] < 0 || nodeSkin[(size_t)a.node] == a.skin)) {
            nodeMesh[(size_t)a.node] = a.mesh;
            nodeSkin[(size_t)a.node] = a.skin;
        } else {
            int idx = nextIdx++;
            std::string e = "{\"name\":\"" + esc(uname(nodeName[(size_t)a.node] + "_m" + std::to_string(a.mesh))) + "\",\"mesh\":" + std::to_string(a.mesh);
            if (a.skin >= 0) e += ",\"skin\":" + std::to_string(a.skin);
            e += "}";
            extraNodes.push_back(e);
            kids[(size_t)a.node].push_back(idx);
        }
    }
    // ---- прицепленные предметы ----
    std::vector<int> worldItems;
    struct ItemOut { int cont; size_t bi; };
    std::vector<ItemOut> itemOut;
    for (size_t bi = 0; bi < items.size(); bi++) {
        const ItemBake& b = items[bi];
        const Object* it = sc.find(b.id);
        if (!it) continue;
        const Model& im = *sc.models[it->model].model;
        std::vector<Attach> ia;
        const int meshBefore = nMeshes;
        addGeometry(im, false, ia, it);
        if (nMeshes == meshBefore) continue;
        // мировые матрицы узлов предмета в покое
        const int IN = (int)im.nodes.size();
        std::vector<Mat4> rest((size_t)IN);
        std::vector<char> done((size_t)IN, 0);
        std::function<void(int, int)> calc = [&](int i, int depth) {
            if (done[(size_t)i] || depth > IN) return;
            const Node& nd = im.nodes[(size_t)i];
            Mat4 L = trs(nd.t, normalize(nd.r), nd.s);
            if (nd.parent >= 0 && nd.parent < IN) { calc(nd.parent, depth + 1); L = rest[(size_t)nd.parent] * L; }
            rest[(size_t)i] = L;
            done[(size_t)i] = 1;
        };
        for (int i = 0; i < IN; i++) calc(i, 0);
        const int cont = nextIdx++;
        std::string kidsIdx;
        for (const Attach& a : ia) {
            const int idx = nextIdx++;
            Vec3 t, sv;
            Quat q;
            decompose(it->fit * rest[(size_t)a.node], t, q, sv);
            extraNodes.push_back("{\"name\":\"" + esc(uname(it->name + "_m" + std::to_string(a.mesh))) + "\",\"mesh\":" + std::to_string(a.mesh) + ",\"translation\":" + vec3s(cleanT(t)) +
                                 ",\"rotation\":" + quats(cleanQ(q)) + ",\"scale\":" + vec3s(cleanS(sv)) + "}");
            kidsIdx += (kidsIdx.empty() ? "" : ",") + std::to_string(idx);
        }
        Vec3 bt, bs;
        Quat bq;
        const bool onRoot = !b.constBone && b.constRoot && opt.rootMotion;   // прицеплен к объекту целиком: ребёнок Root со своим смещением
        const bool worldBake = !b.constBone && !b.constRoot && opt.rootMotion;  // брошен, поднят или передан: в мировых координатах рядом с Root, а не вслед за персонажем
        decompose(b.constBone ? b.off : (worldBake ? b.world[0] : b.rel[0]), bt, bq, bs);
        // подсказка для Godot: когда и к какой кости предмет был в руке (BoneAttachment3D / RemoteTransform3D)
        std::string extras;
        {
            std::string ev;
            for (const Seg& sg : segs) {   // времена считаются от начала своего клипа
                int cur = -1, st = 0;
                for (int k = 0; k <= sg.len; k++) {
                    int a = k < sg.len ? b.act[(size_t)(sg.off + k)] : -1;
                    if (k == sg.len || a != cur) {
                        if (cur >= 0) {
                            if (!ev.empty()) ev += ",";
                            ev += "{\"bone\":\"" + esc(nodeName[(size_t)std::min(cur, N - 1)]) + "\",\"from\":" + num((double)st / fps) + ",\"to\":" + num((double)k / fps);
                            if (segs.size() > 1) ev += ",\"clip\":\"" + esc(sg.name) + "\"";
                            ev += "}";
                        }
                        cur = a; st = k;
                    }
                }
            }
            extras = ",\"extras\":{\"prismlab_item\":true,\"world_baked\":" + std::string(worldBake ? "true" : "false") + ",\"held\":[" + ev + "]}";
        }
        extraNodes.insert(extraNodes.begin() + (long)(cont - (N + (opt.rootMotion ? 1 : 0))),
                          "{\"name\":\"" + esc(uname(it->name)) + "\",\"children\":[" + kidsIdx + "],\"translation\":" + vec3s(cleanT(bt)) + ",\"rotation\":" + quats(cleanQ(bq)) + ",\"scale\":" + vec3s(cleanS(bs)) + extras + "}");
        if (onRoot) kids[(size_t)N].push_back(cont);
        else if (b.constBone && b.node >= 0 && b.node < N) kids[(size_t)b.node].push_back(cont);
        else if (worldBake) worldItems.push_back(cont);
        else if (opt.rootMotion) kids[(size_t)N].push_back(cont);
        else topNodes.push_back(cont);
        itemOut.push_back({cont, bi});
    }
    auto childList = [&](const std::vector<int>& k) {
        std::string s;
        for (size_t i = 0; i < k.size(); i++) s += (i ? "," : "") + std::to_string(k[i]);
        return s;
    };
    for (int i = 0; i < N; i++) {
        const Node& nd = m.nodes[(size_t)i];
        std::string e = "{\"name\":\"" + esc(nodeName[(size_t)i]) + "\"";
        if (!kids[(size_t)i].empty()) e += ",\"children\":[" + childList(kids[(size_t)i]) + "]";
        if (nodeMesh[(size_t)i] >= 0) e += ",\"mesh\":" + std::to_string(nodeMesh[(size_t)i]);
        if (nodeSkin[(size_t)i] >= 0) e += ",\"skin\":" + std::to_string(nodeSkin[(size_t)i]);
        e += ",\"translation\":" + vec3s(cleanT(nd.t)) + ",\"rotation\":" + quats(cleanQ(nd.r)) + ",\"scale\":" + vec3s(cleanS(nd.s)) + "}";
        if (jNodes.size()) jNodes += ",";
        jNodes += e;
    }
    if (opt.rootMotion) {
        jNodes += ",{\"name\":\"" + esc(rootName) + "\"";
        if (!kids[(size_t)N].empty()) jNodes += ",\"children\":[" + childList(kids[(size_t)N]) + "]";
        jNodes += ",\"translation\":" + vec3s(cleanT(rT[0])) + ",\"rotation\":" + quats(cleanQ(rR[0])) + ",\"scale\":" + vec3s(cleanS(rS[0])) + "}";
    }
    for (auto& e : extraNodes) jNodes += "," + e;

    // ---- анимация ----
    for (const Seg& sg : segs) {
        const int off = sg.off, L = sg.len;
        std::vector<float> times((size_t)L);
        for (int k = 0; k < L; k++) times[(size_t)k] = (float)k / (float)fps;
        int timeAcc = w.acc(w.view(times.data(), times.size() * 4), kFloat, (size_t)L, "SCALAR", false, "[" + num(times.front()) + "]", "[" + num(times.back()) + "]");
        std::string samplers, channels;
        int nS = 0;
        auto addChan = [&](int node, const char* path, const std::vector<float>& data, const char* type) {
            int out = w.acc(w.view(data.data(), data.size() * 4), kFloat, (size_t)L, type);
            if (nS) { samplers += ","; channels += ","; }
            samplers += "{\"input\":" + std::to_string(timeAcc) + ",\"output\":" + std::to_string(out) + ",\"interpolation\":\"LINEAR\"}";
            channels += "{\"sampler\":" + std::to_string(nS) + ",\"target\":{\"node\":" + std::to_string(node) + ",\"path\":\"" + path + "\"}}";
            nS++;
        };
        auto genChans = [&](int node, const Vec3& bt, const Quat& bq, const Vec3& bs, const std::vector<Vec3>& t, const std::vector<Quat>& q, const std::vector<Vec3>& s, bool force) {
            bool vt = force, vq = force, vs = force;
            for (int k = 0; k < F; k++) {
                if (length(t[(size_t)k] - bt) > 1e-5f) vt = true;
                if (std::fabs(dot(q[(size_t)k], bq)) < 1.f - 1e-7f) vq = true;
                if (length(s[(size_t)k] - bs) > 1e-5f) vs = true;
            }
            if (vt) { std::vector<float> d; for (int k = 0; k < L; k++) { const Vec3& x0 = t[(size_t)(off + k)]; Vec3 x = cleanT(x0); d.push_back(x.x); d.push_back(x.y); d.push_back(x.z); } addChan(node, "translation", d, "VEC3"); }
            if (vq) {   // единичные кватернионы; знак выбирается так, чтобы соседние ключи не «переворачивались»
                std::vector<float> d; Quat prev(0, 0, 0, 1);
                for (int k = 0; k < L; k++) {
                    Quat x = cleanQ(q[(size_t)(off + k)]);
                    if (k > 0 && dot(x, prev) < 0) x = Quat(-x.x, -x.y, -x.z, -x.w);
                    prev = x;
                    d.push_back(cleanF(x.x)); d.push_back(cleanF(x.y)); d.push_back(cleanF(x.z)); d.push_back(cleanF(x.w));
                }
                addChan(node, "rotation", d, "VEC4");
            }
            if (vs) { std::vector<float> d; for (int k = 0; k < L; k++) { const Vec3& x0 = s[(size_t)(off + k)]; Vec3 x = cleanS(x0); d.push_back(x.x); d.push_back(x.y); d.push_back(x.z); } addChan(node, "scale", d, "VEC3"); }
        };
        for (int i = 0; i < N; i++) {
            const Node& nd = m.nodes[(size_t)i];
            genChans(i, nd.t, normalize(nd.r), nd.s, T[(size_t)i], R[(size_t)i], S[(size_t)i], false);
        }
        if (opt.rootMotion) genChans(rootIdx, rT[0], rR[0], rS[0], rT, rR, rS, false);
        for (const ItemOut& io : itemOut) {
            const ItemBake& b = items[io.bi];
            if (b.constBone || (b.constRoot && opt.rootMotion)) continue;  // прицеплен к кости или объекту: двигается вместе с ним
            std::vector<Vec3> it((size_t)F), is((size_t)F);
            std::vector<Quat> iq((size_t)F);
            const bool worldBake = opt.rootMotion;
            for (int k = 0; k < F; k++) {
                decompose(worldBake ? b.world[(size_t)k] : b.rel[(size_t)k], it[(size_t)k], iq[(size_t)k], is[(size_t)k]);
                if (k > 0 && dot(iq[(size_t)k], iq[(size_t)k - 1]) < 0) iq[(size_t)k] = Quat(-iq[(size_t)k].x, -iq[(size_t)k].y, -iq[(size_t)k].z, -iq[(size_t)k].w);
            }
            genChans(io.cont, it[0], iq[0], is[0], it, iq, is, true);
        }
        for (const MeshNode& mn : meshNodes) {
            const MeshAnim& an = manim[mn.ai];
            genChans(mn.idx, an.t[0], an.r[0], an.s[0], an.t, an.r, an.s, true);
        }
        if (nS == 0) {  // нечего анимировать: всё равно пишем один канал, чтобы клип существовал
            std::vector<float> d;
            for (int k = 0; k < L; k++) { const Vec3& x = T[0][(size_t)(off + k)]; d.push_back(x.x); d.push_back(x.y); d.push_back(x.z); }
            addChan(0, "translation", d, "VEC3");
        }
        if (!jAnims.empty()) jAnims += ",";
        jAnims += "{\"name\":\"" + esc(sg.name) + "\",\"samplers\":[" + samplers + "],\"channels\":[" + channels + "]}";
    }

    // ---- сборка JSON ----
    std::string top;
    if (opt.rootMotion) { top = std::to_string(N); for (int wi : worldItems) top += "," + std::to_string(wi); }
    else top = childList(topNodes);
    while (w.bin.size() % 4) w.bin.push_back(0);   // длина буфера в JSON совпадает с BIN-блоком и кратна 4
    std::string j = "{\"asset\":{\"version\":\"2.0\",\"generator\":\"PrismLab\"},\"scene\":0,\"scenes\":[{\"name\":\"" + esc(sc.name) + "\",\"nodes\":[" + top + "]}],\"nodes\":[" + jNodes + "]";
    if (!jMeshes.empty()) j += ",\"meshes\":[" + jMeshes + "]";
    if (!jSkins.empty()) j += ",\"skins\":[" + jSkins + "]";
    if (!jMaterials.empty()) j += ",\"materials\":[" + jMaterials + "]";
    if (!jTextures.empty()) j += ",\"textures\":[" + jTextures + "],\"images\":[" + jImages + "],\"samplers\":[{\"magFilter\":9729,\"minFilter\":9987,\"wrapS\":10497,\"wrapT\":10497}]";
    j += ",\"animations\":[" + jAnims + "],\"accessors\":[" + w.accs + "],\"bufferViews\":[" + w.views + "],\"buffers\":[{\"byteLength\":" + std::to_string(w.bin.size()) + "}]}";

    // ---- контейнер GLB ----
    std::string js = j;
    while (js.size() % 4) js += ' ';
    while (w.bin.size() % 4) w.bin.push_back(0);
    uint32_t total = 12 + 8 + (uint32_t)js.size() + 8 + (uint32_t)w.bin.size();
    out.clear();
    out.reserve(total);
    auto u32 = [&](uint32_t v) { for (int b = 0; b < 4; b++) out.push_back((uint8_t)(v >> (8 * b))); };
    u32(0x46546C67); u32(2); u32(total);
    u32((uint32_t)js.size()); u32(0x4E4F534A);
    out.insert(out.end(), js.begin(), js.end());
    u32((uint32_t)w.bin.size()); u32(0x004E4942);
    out.insert(out.end(), w.bin.begin(), w.bin.end());
    return true;
}

// ============================================================ несколько персонажей
namespace {

void dumpJson(const Json& j, std::string& o) {
    switch (j.type) {
        case Json::Null: o += "null"; break;
        case Json::Bool: o += j.b ? "true" : "false"; break;
        case Json::Num: o += num(j.num); break;
        case Json::Str: o += "\"" + esc(j.str) + "\""; break;
        case Json::Arr:
            o += "[";
            for (size_t i = 0; i < j.arr.size(); i++) { if (i) o += ","; dumpJson(j.arr[i], o); }
            o += "]";
            break;
        case Json::Obj:
            o += "{";
            for (size_t i = 0; i < j.obj.size(); i++) { if (i) o += ","; o += "\"" + esc(j.obj[i].first) + "\":"; dumpJson(j.obj[i].second, o); }
            o += "}";
            break;
    }
}

Json* member(Json& o, const char* k) {
    for (auto& p : o.obj) if (p.first == k) return &p.second;
    return nullptr;
}
void setMember(Json& o, const char* k, Json v) {
    if (Json* m = member(o, k)) { *m = std::move(v); return; }
    o.type = Json::Obj;
    o.obj.emplace_back(k, std::move(v));
}
Json numJ(double d) { Json j; j.type = Json::Num; j.num = d; return j; }
void addTo(Json& j, const char* k, int d) {
    if (Json* m = member(j, k)) if (m->type == Json::Num) m->num += d;
}

bool readGlb(const std::vector<uint8_t>& g, Json& js, std::vector<uint8_t>& bin) {
    if (g.size() < 20 || std::memcmp(g.data(), "glTF", 4) != 0) return false;
    auto rd = [&](size_t o) { return (uint32_t)g[o] | ((uint32_t)g[o + 1] << 8) | ((uint32_t)g[o + 2] << 16) | ((uint32_t)g[o + 3] << 24); };
    size_t off = 12;
    bool gotJson = false;
    while (off + 8 <= g.size()) {
        uint32_t len = rd(off), type = rd(off + 4);
        off += 8;
        if (off + len > g.size()) return false;
        if (type == 0x4E4F534A) {
            JsonParser p((const char*)&g[off], len);
            if (!p.parse(js)) return false;
            gotJson = true;
        } else if (type == 0x004E4942 && bin.empty()) bin.assign(g.begin() + (long)off, g.begin() + (long)(off + len));
        off += len;
    }
    return gotJson;
}

}  // namespace

bool mergeGlbs(const std::vector<std::vector<uint8_t>>& parts, const std::vector<std::string>& names, std::vector<uint8_t>& out, std::string& err, const std::vector<bool>* keepClipNames) {
    if (parts.empty()) { err = "Нечего склеивать"; return false; }
    Json R;
    R.type = Json::Obj;
    Json asset; asset.type = Json::Obj;
    { Json v; v.type = Json::Str; v.str = "2.0"; setMember(asset, "version", v); Json g; g.type = Json::Str; g.str = "PrismLab"; setMember(asset, "generator", g); }
    setMember(R, "asset", asset);
    const char* arrays[] = {"nodes", "meshes", "skins", "materials", "textures", "images", "samplers", "animations", "accessors", "bufferViews"};
    for (const char* a : arrays) { Json e; e.type = Json::Arr; setMember(R, a, e); }
    std::vector<uint8_t> bin;
    Json sceneNodes; sceneNodes.type = Json::Arr;
    for (size_t pi = 0; pi < parts.size(); pi++) {
        Json J;
        std::vector<uint8_t> B;
        if (!readGlb(parts[pi], J, B)) { err = "Не удалось собрать части сцены"; return false; }
        auto cnt = [&](const char* k) { return (int)(member(R, k) ? member(R, k)->arr.size() : 0); };
        const int nodeBase = cnt("nodes"), meshBase = cnt("meshes"), skinBase = cnt("skins"), matBase = cnt("materials"), texBase = cnt("textures"),
                  imgBase = cnt("images"), smpBase = cnt("samplers"), accBase = cnt("accessors"), viewBase = cnt("bufferViews");
        while (bin.size() % 4) bin.push_back(0);
        const int binBase = (int)bin.size();
        bin.insert(bin.end(), B.begin(), B.end());
        auto sub = [&](const char* k) -> Json* { return member(J, k); };
        if (Json* v = sub("bufferViews")) for (Json& e : v->arr) { addTo(e, "byteOffset", binBase); if (!e.has("byteOffset")) setMember(e, "byteOffset", numJ(binBase)); addTo(e, "buffer", 0); }
        if (Json* v = sub("accessors")) for (Json& e : v->arr) addTo(e, "bufferView", viewBase);
        if (Json* v = sub("images")) for (Json& e : v->arr) addTo(e, "bufferView", viewBase);
        if (Json* v = sub("textures")) for (Json& e : v->arr) { addTo(e, "sampler", smpBase); addTo(e, "source", imgBase); }
        if (Json* v = sub("materials")) for (Json& e : v->arr) {
            if (Json* pb = member(e, "pbrMetallicRoughness")) {
                if (Json* t = member(*pb, "baseColorTexture")) addTo(*t, "index", texBase);
                if (Json* t = member(*pb, "metallicRoughnessTexture")) addTo(*t, "index", texBase);
            }
            for (const char* k : {"normalTexture", "occlusionTexture", "emissiveTexture"}) if (Json* t = member(e, k)) addTo(*t, "index", texBase);
        }
        if (Json* v = sub("meshes")) for (Json& e : v->arr) if (Json* pr = member(e, "primitives")) for (Json& p : pr->arr) {
            if (Json* at = member(p, "attributes")) for (auto& kv : at->obj) if (kv.second.type == Json::Num) kv.second.num += accBase;
            addTo(p, "indices", accBase);
            addTo(p, "material", matBase);
        }
        if (Json* v = sub("skins")) for (Json& e : v->arr) {
            addTo(e, "inverseBindMatrices", accBase);
            addTo(e, "skeleton", nodeBase);
            if (Json* jn = member(e, "joints")) for (Json& x : jn->arr) x.num += nodeBase;
        }
        if (Json* v = sub("nodes")) for (Json& e : v->arr) {
            addTo(e, "mesh", meshBase);
            addTo(e, "skin", skinBase);
            if (Json* ch = member(e, "children")) for (Json& x : ch->arr) x.num += nodeBase;
        }
        std::string anim = pi < names.size() ? names[pi] : "";
        const bool keepNames = keepClipNames && pi < keepClipNames->size() && (*keepClipNames)[pi];   // именованные клипы не переименовываются
        if (Json* v = sub("animations")) for (Json& e : v->arr) {
            if (Json* sm = member(e, "samplers")) for (Json& x : sm->arr) { addTo(x, "input", accBase); addTo(x, "output", accBase); }
            if (Json* chn = member(e, "channels")) for (Json& x : chn->arr) if (Json* tg = member(x, "target")) addTo(*tg, "node", nodeBase);
            if (!anim.empty() && !keepNames) { Json nm; nm.type = Json::Str; nm.str = anim; setMember(e, "name", nm); }
        }
        // контейнер персонажа: у каждого свой корень с именем, чтобы одинаковые имена костей не путались
        Json roots; roots.type = Json::Arr;
        if (Json* sc = sub("scenes")) if (!sc->arr.empty()) if (Json* sn = member(sc->arr[0], "nodes")) for (Json& x : sn->arr) roots.arr.push_back(numJ(x.num + nodeBase));
        auto append = [&](const char* k) {
            Json* dst = member(R, k);
            if (Json* src = sub(k)) for (Json& e : src->arr) dst->arr.push_back(std::move(e));
        };
        append("nodes"); append("meshes"); append("skins"); append("materials"); append("textures"); append("images"); append("samplers");
        append("animations"); append("accessors"); append("bufferViews");
        Json cont; cont.type = Json::Obj;
        { Json nm; nm.type = Json::Str; nm.str = anim.empty() ? "Character" + std::to_string(pi + 1) : anim; setMember(cont, "name", nm); }
        setMember(cont, "children", roots);
        member(R, "nodes")->arr.push_back(cont);
        sceneNodes.arr.push_back(numJ((double)member(R, "nodes")->arr.size() - 1));
    }
    // анимации с одинаковым именем (клип персонажа и его предмета) склеиваются в одну
    if (Json* anims = member(R, "animations")) {
        std::vector<Json> uniq;
        for (Json& e : anims->arr) {
            const Json* en = member(e, "name");
            Json* into = nullptr;
            for (Json& u : uniq) { const Json* un = member(u, "name"); if (en && un && un->str == en->str) { into = &u; break; } }
            if (!into) { uniq.push_back(std::move(e)); continue; }
            Json* sm = member(*into, "samplers");
            Json* chn = member(*into, "channels");
            if (!sm || !chn) continue;
            const double base = (double)sm->arr.size();
            if (Json* src = member(e, "samplers")) for (Json& x : src->arr) sm->arr.push_back(std::move(x));
            if (Json* src = member(e, "channels")) for (Json& x : src->arr) { if (Json* si = member(x, "sampler")) si->num += base; chn->arr.push_back(std::move(x)); }
        }
        anims->arr = std::move(uniq);
    }
    Json scn; scn.type = Json::Obj;
    { Json nm; nm.type = Json::Str; nm.str = "PrismLab"; setMember(scn, "name", nm); }
    setMember(scn, "nodes", sceneNodes);
    Json scenes; scenes.type = Json::Arr; scenes.arr.push_back(scn);
    setMember(R, "scenes", scenes);
    setMember(R, "scene", numJ(0));
    Json bufs; bufs.type = Json::Arr;
    { Json b; b.type = Json::Obj; setMember(b, "byteLength", numJ((double)bin.size())); bufs.arr.push_back(b); }
    setMember(R, "buffers", bufs);
    for (const char* a : arrays) if (Json* m = member(R, a)) if (m->arr.empty()) {
        for (size_t i = 0; i < R.obj.size(); i++) if (R.obj[i].first == a) { R.obj.erase(R.obj.begin() + (long)i); break; }
    }
    std::string js;
    dumpJson(R, js);
    while (js.size() % 4) js += ' ';
    while (bin.size() % 4) bin.push_back(0);
    uint32_t total = 12 + 8 + (uint32_t)js.size() + 8 + (uint32_t)bin.size();
    out.clear();
    out.reserve(total);
    auto u32 = [&](uint32_t v) { for (int b = 0; b < 4; b++) out.push_back((uint8_t)(v >> (8 * b))); };
    u32(0x46546C67); u32(2); u32(total);
    u32((uint32_t)js.size()); u32(0x4E4F534A);
    out.insert(out.end(), js.begin(), js.end());
    u32((uint32_t)bin.size()); u32(0x004E4942);
    out.insert(out.end(), bin.begin(), bin.end());
    return true;
}

std::vector<int> rigItemsOf(Scene& sc, int charId, int f0, int f1) {
    std::vector<int> out;
    if (f1 < f0) std::swap(f0, f1);
    for (auto& op : sc.objects) {
        const Object* it = op.get();
        if (it->type != ObjType::Model || it->id == charId || sc.boneCount(*it) < 2) continue;
        for (int f = f0; f <= f1; f++) {
            const ParentKey* pk = sc.activeParent(*it, (float)f);
            if (pk && pk->parent == charId) { out.push_back(it->id); break; }
        }
    }
    return out;
}

bool exportCharactersGlb(Scene& sc, const std::vector<int>& chars, const GlbOptions& opt, bool separate, std::vector<std::pair<std::string, std::vector<uint8_t>>>& files, std::string& err) {
    files.clear();
    if (chars.empty()) { err = "В сцене нет персонажей со скелетом"; return false; }
    int f0 = std::min(opt.f0, opt.f1), f1 = std::max(opt.f0, opt.f1);
    if (opt.gameClips) for (int id : chars) if (const Object* c = sc.find(id)) for (const GameClip& gc : c->gameClips) { f0 = std::min(f0, gc.start); f1 = std::max(f1, gc.end); }
    // у каждого предмета один владелец: тот, у кого он был прицеплен больше всего кадров
    std::map<int, std::vector<int>> owned;  // персонаж -> предметы
    if (opt.mesh) {
        for (auto& op : sc.objects) {
            const Object* it = op.get();
            if (it->type != ObjType::Model || std::find(chars.begin(), chars.end(), it->id) != chars.end()) continue;
            std::map<int, int> frames;
            for (int f = f0; f <= f1; f++) {
                const ParentKey* pk = sc.activeParent(*it, (float)f);
                if (pk && std::find(chars.begin(), chars.end(), pk->parent) != chars.end()) frames[pk->parent]++;
            }
            int best = -1, bc = 0;
            for (auto& kv : frames) if (kv.second > bc) { bc = kv.second; best = kv.first; }
            if (best >= 0) owned[best].push_back(it->id);
        }
    }
    std::vector<std::vector<uint8_t>> parts;
    std::vector<std::string> names;
    std::vector<bool> keep;
    std::map<std::string, int> used;
    // кто из персонажей режется на клипы: сам или, для предмета со скелетом, по клипам того, кто его держит
    std::map<int, int> clipOwner;
    int owners = 0;
    for (int id : chars) if (const Object* o = sc.find(id)) if (opt.gameClips && !o->gameClips.empty()) { clipOwner[id] = id; owners++; }
    for (int id : chars) {
        const Object* o = sc.find(id);
        if (!o || clipOwner.count(id)) continue;
        for (const auto& pk : o->parents) if (clipOwner.count(pk.parent) && clipOwner[pk.parent] == pk.parent) { clipOwner[id] = pk.parent; break; }
    }
    std::map<int, std::string> ownerName;
    for (int id : chars) {
        const Object* o = sc.find(id);
        if (!o) continue;
        GlbOptions op = opt;
        std::string nm = o->name.empty() ? "Character" : o->name;
        for (char& ch : nm) if (!(std::isalnum((unsigned char)ch) || ch == '_' || ch == '-' || (unsigned char)ch >= 0x80)) ch = '_';
        int n = ++used[nm];
        if (n > 1) nm += "_" + std::to_string(n);
        op.animName = nm;
        ownerName[id] = nm;
        const int own = clipOwner.count(id) ? clipOwner[id] : -1;
        if (own >= 0) {
            const Object* ow = sc.find(own);
            if (own != id && ow) op.clipsFrom = &ow->gameClips;
            // приставка только если клипы есть у нескольких персонажей: иначе имена остаются точно как заданы
            if (owners > 1 && !separate && ow) {
                std::string on = ownerName.count(own) ? ownerName[own] : ow->name;
                for (char& ch : on) if (!(std::isalnum((unsigned char)ch) || ch == '_' || ch == '-' || (unsigned char)ch >= 0x80)) ch = '_';
                op.clipPrefix = on + "_";
            }
        }
        static thread_local std::vector<int> only;
        only = owned[id];
        op.onlyItems = &only;
        std::vector<uint8_t> glb;
        if (!exportSkeletalGlb(sc, id, op, glb, err)) { err = "«" + nm + "»: " + err; return false; }
        parts.push_back(std::move(glb));
        names.push_back(nm);
        keep.push_back(own >= 0);
    }
    if (parts.empty()) { err = "В сцене нет персонажей со скелетом"; return false; }
    if (separate || parts.size() == 1) {
        for (size_t i = 0; i < parts.size(); i++) files.emplace_back(names[i], std::move(parts[i]));
        return true;
    }
    std::vector<uint8_t> all;
    if (!mergeGlbs(parts, names, all, err, &keep)) return false;
    files.emplace_back("Scene", std::move(all));
    return true;
}

// Вся сцена: каждый видимый объект (со скелетом и без), прицепленные - дочерними узлами хозяина, одна анимация "Scene".
bool exportSceneGlb(Scene& sc, const GlbOptions& opt, std::vector<uint8_t>& out, std::string& err) {
    const int f1 = std::max(opt.f0, opt.f1);
    std::vector<int> cand;
    for (auto& op : sc.objects) {
        const Object* o = op.get();
        if (o->type != ObjType::Model || o->model < 0 || o->model >= (int)sc.models.size() || !sc.models[o->model].model) continue;
        if (!o->visible && o->visKeys.empty()) continue;
        cand.push_back(o->id);
    }
    if (cand.empty()) { err = "В сцене нет видимых объектов"; return false; }
    auto canBeItem = [&](int id) {
        const Object* o = sc.find(id);
        return o && sc.boneCount(*o) < 2 && o->meshXf.empty();
    };
    auto parentsIn = [&](int id, const std::vector<int>& set) {
        const Object* o = sc.find(id);
        if (o) for (const auto& pk : o->parents)
            if (pk.frame <= f1 && std::find(set.begin(), set.end(), pk.parent) != set.end()) return pk.parent;
        return -1;
    };
    std::vector<int> roots, rest;
    for (int id : cand) (canBeItem(id) && parentsIn(id, cand) >= 0 ? rest : roots).push_back(id);
    std::map<int, std::vector<int>> owned;
    for (int id : rest) {
        const int p = parentsIn(id, roots);
        if (p >= 0) owned[p].push_back(id);
        else roots.push_back(id);   // висит на другом прицепленном предмете: своим узлом в мировых координатах
    }
    std::vector<std::vector<uint8_t>> parts;
    std::vector<std::string> names;
    std::map<std::string, int> used;
    for (int id : roots) {
        const Object* o = sc.find(id);
        if (!o) continue;
        std::string nm = o->name.empty() ? "Object" : o->name;
        for (char& ch : nm) if (!(std::isalnum((unsigned char)ch) || ch == '_' || ch == '-' || (unsigned char)ch >= 0x80)) ch = '_';
        const int n = ++used[nm];
        if (n > 1) nm += "_" + std::to_string(n);
        GlbOptions op = opt;
        op.animName = "Scene";
        op.gameClips = false;
        op.rootMotion = true;
        op.mesh = true;
        const std::vector<int> only = owned[id];
        op.onlyItems = &only;
        std::vector<uint8_t> glb;
        if (!exportSkeletalGlb(sc, id, op, glb, err)) { err = "«" + nm + "»: " + err; return false; }
        parts.push_back(std::move(glb));
        names.push_back(nm);
    }
    if (parts.empty()) { err = "В сцене нет видимых объектов"; return false; }
    if (parts.size() == 1) { out = std::move(parts[0]); return true; }
    const std::vector<bool> keep(parts.size(), true);   // все анимации называются "Scene" и склеиваются в одну
    return mergeGlbs(parts, names, out, err, &keep);
}

}  // namespace eng
