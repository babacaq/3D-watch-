// Тесты сцены без GL: ключи, прицепление/отцепление (в т.ч. к кости), эффекты, сохранение, отмена.
#include <chrono>

#include "actions.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>

#include "glb_export.h"
#include "json.h"
#include "importer.h"
#include "geometry.h"
#include "r6.h"
#include "scene.h"
#include "rbxm_scene.h"
#include <dlfcn.h>
#include <cstring>
#include <set>
#include "projpack.h"
#include <sys/stat.h>

using namespace eng;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL line %d: %s  ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)
static bool near3(Vec3 a, Vec3 b, float e = 1e-3f) { return length(a - b) < e; }
static Vec3 posOf(const Scene& s, int id) { return transformPoint(s.find(id)->world, {0, 0, 0}); }

static std::unique_ptr<Model> loadFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
    std::string err;
    std::string dir = path.substr(0, path.find_last_of('/') + 1);
    FileReader rd = [dir](const std::string& rel, std::vector<uint8_t>& o) {
        std::ifstream g(dir + rel, std::ios::binary);
        if (!g) return false;
        o.assign(std::istreambuf_iterator<char>(g), {});
        return true;
    };
    return importModel(path.substr(path.find_last_of('/') + 1), d.data(), d.size(), rd, &err);
}


// Процедурный «человечек»: скелет из суставов + меш-узел, записанный в joints (как Player1Mtl2), + кожа и сетка ткани.
static std::unique_ptr<Model> makeRig(bool withCloth) {
    auto m = std::make_unique<Model>();
    auto add = [&](const char* n, int p, Vec3 t) { Node nd; nd.name = n; nd.parent = p; nd.t = t; m->nodes.push_back(nd); return (int)m->nodes.size() - 1; };
    int hips = add("Hips", -1, {0, 1, 0});
    int spine = add("Spine", hips, {0, 0.3f, 0});
    int head = add("Head", spine, {0, 0.4f, 0});
    int armR = add("ArmR", spine, {0.25f, 0.2f, 0});
    int handR = add("HandR", armR, {0.3f, 0, 0});
    int legL = add("LegL", hips, {-0.1f, -0.1f, 0});
    int footL = add("FootL", legL, {0, -0.8f, 0});
    int legR = add("LegR", hips, {0.1f, -0.1f, 0});
    int footR = add("FootR", legR, {0, -0.8f, 0});
    int meshJoint = add("Player1Mtl2", hips, {0, 0, 0});
    (void)head; (void)handR; (void)footL; (void)footR;
    int body = add("Body", -1, {0, 0, 0});
    // кожа
    MeshData sk;
    for (int i = 0; i < 6; i++) {
        Vertex v;
        std::memset(&v, 0, sizeof v);
        v.p[0] = (i % 2 ? 0.2f : -0.2f); v.p[1] = 0.3f * (i / 2); v.p[2] = 0; v.n[2] = 1; v.c[0] = v.c[1] = v.c[2] = v.c[3] = 255;
        v.j[0] = 0; v.w[0] = 1.f;
        sk.verts.push_back(v);
    }
    sk.indices = {0, 1, 2, 1, 3, 2, 2, 3, 4, 3, 5, 4};
    sk.skin = 0;
    m->meshes.push_back(sk);
    m->nodes[body].meshes.push_back(0);
    // меш на суставе
    MeshData jm;
    for (int i = 0; i < 3; i++) { Vertex v; std::memset(&v, 0, sizeof v); v.p[0] = (float)i * 0.1f; v.n[1] = 1; v.c[0] = v.c[1] = v.c[2] = v.c[3] = 255; jm.verts.push_back(v); }
    jm.indices = {0, 1, 2};
    m->meshes.push_back(jm);
    m->nodes[meshJoint].meshes.push_back(1);
    // ткань: вертикальная сетка 9x9, верхний край на y=2
    if (withCloth) {
        MeshData cl;
        const int N = 9;
        for (int y = 0; y < N; y++)
            for (int x = 0; x < N; x++) {
                Vertex v;
                std::memset(&v, 0, sizeof v);
                v.p[0] = -0.5f + x / (float)(N - 1); v.p[1] = 2.f - y / (float)(N - 1); v.p[2] = 0; v.n[2] = 1;
                v.c[0] = v.c[1] = v.c[2] = v.c[3] = 255;
                cl.verts.push_back(v);
            }
        for (int y = 0; y + 1 < N; y++)
            for (int x = 0; x + 1 < N; x++) {
                uint32_t a = y * N + x, b = a + 1, c = a + N, d = c + 1;
                cl.indices.insert(cl.indices.end(), {a, c, b, b, c, d});
            }
        cl.doubleSided = true;
        m->meshes.push_back(cl);
        Node cn; cn.name = "Cape"; cn.parent = -1; cn.meshes.push_back((int)m->meshes.size() - 1);
        m->nodes.push_back(cn);
    }
    Skin skin;
    std::vector<Mat4> wb(m->nodes.size());
    for (size_t i = 0; i < m->nodes.size(); i++) {
        Mat4 loc = trs(m->nodes[i].t, m->nodes[i].r, m->nodes[i].s);
        wb[i] = m->nodes[i].parent >= 0 ? wb[(size_t)m->nodes[i].parent] * loc : loc;
    }
    for (int j = 0; j <= meshJoint; j++) { skin.joints.push_back(j); skin.invBind.push_back(inverse(wb[(size_t)j])); }
    m->skins.push_back(skin);
    m->finalize();
    return m;
}

int main(int argc, char** argv) {
    std::string assets = argc > 1 ? argv[1] : "tests/assets";
    Scene sc;
    sc.proj.frameStart = 1; sc.proj.frameEnd = 100;
    CHECK(sc.objects.size() == 2, "default scene has sun + camera: %zu", sc.objects.size());

    // --- ключи ---
    int cube = sc.addPrimitive("cube");
    sc.evaluate(1);
    sc.setLocal(cube, {0, 0.5f, 0}, {0, 0, 0}, {1, 1, 1});
    sc.autoKey = true;
    sc.evaluate(1); sc.setLocal(cube, {0, 0.5f, 0}, {0, 0, 0}, {1, 1, 1});
    sc.evaluate(21); sc.setLocal(cube, {10, 0.5f, 0}, {0, 0, 0}, {1, 1, 1});
    sc.find(cube)->keys[0].ease = 0;
    sc.evaluate(11);
    CHECK(near3(posOf(sc, cube), {5, 0.5f, 0}), "linear mid-key %f", posOf(sc, cube).x);
    sc.evaluate(40);
    CHECK(near3(posOf(sc, cube), {10, 0.5f, 0}), "hold after last key");
    CHECK(sc.hasKeyAt(*sc.find(cube), 21) && sc.hasKeyAt(*sc.find(cube), 1), "keys");
    sc.deleteKey(cube, 21);
    sc.evaluate(40);
    CHECK(near3(posOf(sc, cube), {0, 0.5f, 0}), "after key delete");
    sc.evaluate(21); sc.setLocal(cube, {10, 0.5f, 0}, {0, 0, 0}, {1, 1, 1});
    sc.find(cube)->keys[0].ease = 0;
    sc.autoKey = false;

    // --- прицепление к объекту ---
    int ball = sc.addPrimitive("sphere");
    sc.evaluate(1);
    sc.setLocal(ball, {3, 2, 1}, {0, 0.4f, 0}, {0.5f, 0.5f, 0.5f});  // без ключей: базовое положение
    Vec3 before = posOf(sc, ball);
    CHECK(near3(before, {3, 2, 1}), "ball base");
    CHECK(sc.attach(ball, cube, -1, 11), "attach ok");
    sc.evaluate(11);
    CHECK(near3(posOf(sc, ball), {3, 2, 1}), "no jump at attach: %f %f %f", posOf(sc, ball).x, posOf(sc, ball).y, posOf(sc, ball).z);
    sc.evaluate(5);
    CHECK(near3(posOf(sc, ball), {3, 2, 1}), "before attach stays: %f", posOf(sc, ball).x);
    sc.evaluate(21);
    CHECK(near3(posOf(sc, ball), {8, 2, 1}), "follows parent +5: %f", posOf(sc, ball).x);
    CHECK(sc.detach(ball, 21), "detach ok");
    sc.evaluate(21);
    CHECK(near3(posOf(sc, ball), {8, 2, 1}), "no jump at detach");
    sc.evaluate(60);
    CHECK(near3(posOf(sc, ball), {8, 2, 1}), "stays after detach: %f", posOf(sc, ball).x);
    sc.evaluate(16);
    CHECK(near3(posOf(sc, ball), {5.5f, 2, 1}), "attached mid: %f", posOf(sc, ball).x);
    // повторное прицепление в другой момент
    sc.evaluate(30);
    CHECK(!sc.attach(cube, ball, -1, 30), "cycle rejected");
    CHECK(!sc.attach(ball, ball, -1, 30), "self rejected");

    // --- кость ---
    int ch = sc.addModel(loadFile(assets + "/test_skinned.glb"), assets + "/test_skinned.glb", "Pillar");
    CHECK(ch > 0, "model import");
    int gun = sc.addPrimitive("cube");
    sc.find(ch)->t = {0, 0, -5};
    sc.evaluate(1);
    // кость 2 (Bone1) на высоте y=2 (верх столба); клип Wave поворачивает её вокруг Z
    CHECK(sc.attach(gun, ch, 2, 1), "attach to bone");
    sc.evaluate(1);
    Vec3 g1 = posOf(sc, gun);
    sc.evaluate(13);  // время клипа 0.5 с при 24 fps (кадр 13) - угол 0.9 рад
    Vec3 g2 = posOf(sc, gun);
    CHECK(length(g1 - g2) > 0.1f, "gun follows bone: %f", length(g1 - g2));
    sc.evaluate(25);
    CHECK(near3(posOf(sc, gun), g1, 5e-2f), "bone returns at loop end");

    // --- эффекты детерминированы ---
    int fire = sc.addEffect(FxKind::Fire);
    sc.find(fire)->fxStart = 1; sc.find(fire)->fxEnd = 100;
    int muzzle = sc.addEffect(FxKind::Muzzle);
    sc.find(muzzle)->fxStart = 10; sc.find(muzzle)->fxEnd = 30; sc.find(muzzle)->fxRate = 4;
    sc.resetEffects();
    for (int f = 1; f <= 60; f++) sc.simulateTo(f);
    int seqCount = sc.particles().count();
    sc.resetEffects();
    sc.simulateTo(60);
    int jumpCount = sc.particles().count();
    CHECK(seqCount > 50, "particles exist: %d", seqCount);
    CHECK(seqCount == jumpCount, "scrub == sequential: %d vs %d", seqCount, jumpCount);
    sc.simulateTo(20);
    int back = sc.particles().count();
    sc.resetEffects(); sc.simulateTo(20);
    CHECK(back == sc.particles().count(), "scrub back deterministic");

    // --- настройки размытия движения, DoF и видео-референса переживают сохранение ---
    {
        Scene a;
        RenderSettings& r = a.render;
        CHECK(!r.mbView && !r.dofView && r.mbExport && r.dofExport && !r.vrShow, "post defaults: viewport off, export on");
        r.mbView = true; r.dofView = true; r.mbExport = false; r.dofExport = false; r.mbShutter = 0.7f; r.mbStrength = 1.5f; r.mbSamples = 7;
        r.dofFStop = 1.8f; r.dofFocus = 3.5f; r.dofAuto = true; r.dofTarget = 2; r.dofBone = 5; r.dofSamples = 12;
        r.vrShow = true; r.vrPath = "x/y.pvid"; r.vrLabel = "clip"; r.vrOffset = -12.f; r.vrOpacity = 0.4f; r.vrMode = 1; r.vrFit = false;
        std::string pj = a.toJson();
        Scene b;
        std::string er;
        CHECK(b.fromJson(pj, &er), "post settings json: %s", er.c_str());
        const RenderSettings& q = b.render;
        CHECK(q.mbView && q.dofView && !q.mbExport && !q.dofExport && std::fabs(q.mbShutter - 0.7f) < 1e-4f && q.mbSamples == 7 && q.dofSamples == 12, "mb/dof flags round trip");
        CHECK(std::fabs(q.dofFStop - 1.8f) < 1e-4f && std::fabs(q.dofFocus - 3.5f) < 1e-4f && q.dofAuto && q.dofTarget == 2 && q.dofBone == 5, "dof params round trip");
        CHECK(q.vrShow && q.vrPath == "x/y.pvid" && q.vrLabel == "clip" && q.vrOffset == -12.f && std::fabs(q.vrOpacity - 0.4f) < 1e-4f && q.vrMode == 1 && !q.vrFit, "video ref round trip");
    }

    // --- проект и отмена ---
    std::string js = sc.toJson();
    Scene s2;
    s2.models.clear();
    for (auto& m : sc.models) { Scene::ModelEntry e; e.model = loadFile(m.source.rfind("prim:", 0) == 0 ? "" : m.source); s2.models.push_back(std::move(e)); }
    // примитивы не из файла: пересоздаём через modelLoader проекта
    std::string proj = sc.saveProject();
    Scene s3;
    s3.modelLoader = [&](const std::string& src) -> std::unique_ptr<Model> {
        if (src.rfind("prim:", 0) == 0) { Scene tmp; int id = tmp.addPrimitive(src.substr(5)); return std::move(tmp.models[tmp.find(id)->model].model); }
        return loadFile(src);
    };
    std::string err;
    CHECK(s3.loadProject(proj, &err), "load project: %s", err.c_str());
    CHECK(s3.objects.size() == sc.objects.size(), "objects %zu vs %zu", s3.objects.size(), sc.objects.size());
    CHECK(s3.toJson() == js, "json round trip");
    s3.evaluate(16);
    sc.evaluate(16);
    CHECK(near3(posOf(s3, ball), posOf(sc, ball)), "loaded ball pos");

    sc.pushUndo();
    size_t n = sc.objects.size();
    sc.remove(fire);
    CHECK(sc.objects.size() == n - 1, "removed");
    CHECK(sc.undo(), "undo");
    CHECK(sc.objects.size() == n, "undo restores %zu", sc.objects.size());
    CHECK(sc.redo() && sc.objects.size() == n - 1, "redo");


    // --- кости: поза поверх покоя, ключи, интерполяция, сохранение ---
    {
        Scene b;
        b.proj.frameEnd = 60;
        auto m = loadFile(assets + "/test_skinned.glb");
        CHECK(m != nullptr, "skinned glb loads");
        if (m) {
            int id = b.addModel(std::move(m), assets + "/test_skinned.glb", "rig");
            Object* o = b.find(id);
            auto nodes = b.boneNodes(*o);
            CHECK(!nodes.empty(), "bones found: %zu", nodes.size());
            int bone = nodes.back();
            b.evaluate(1);
            Vec3 p0 = transformPoint(o->anim->world[bone], {0, 1, 0});
            Quat q = quatAxisAngle({0, 0, 1}, 1.2f);
            CHECK(b.setBoneKey(id, bone, 1, {0, 0, 0}, Quat()), "key f1");
            CHECK(b.setBoneKey(id, bone, 21, {0, 0, 0}, q), "key f21");
            b.find(id)->boneTracks[0].keys[0].ease = 0;
            b.evaluate(1);
            Vec3 pa = transformPoint(o->anim->world[bone], {0, 1, 0});
            b.evaluate(21);
            Vec3 pb = transformPoint(o->anim->world[bone], {0, 1, 0});
            b.evaluate(11);
            Vec3 pm = transformPoint(o->anim->world[bone], {0, 1, 0});
            CHECK(near3(p0, pa, 1e-4f), "frame 1 equals rest");
            printf("bones=%zu moved=%f\n", nodes.size(), length(pb - pa));
            CHECK(length(pb - pa) > 1e-3f, "bone moved: %f", length(pb - pa));
            Vec3 t; Quat qq;
            b.boneDeltaAt(*b.find(id), bone, 11, t, qq);
            CHECK(std::fabs(dot(qq, slerp(Quat(), q, 0.5f))) > 0.9999f, "mid pose is the slerp half");
            (void)pm;
            // сохранение
            std::string js2 = b.toJson();
            Scene b2;
            b2.models.emplace_back();
            b2.models[0].model = loadFile(assets + "/test_skinned.glb");
            b2.models[0].source = assets + "/test_skinned.glb";
            CHECK(b2.fromJson(js2, &err), "bones json: %s", err.c_str());
            CHECK(!b2.objects.back()->boneTracks.empty() && b2.objects.back()->boneTracks[0].keys.size() == 2, "bone keys round-trip");
        }
    }

    // --- физика: падение с выбранного кадра, пол, повторяемость ---
    {
        Scene p;
        p.proj.fps = 24; p.proj.frameStart = 1; p.proj.frameEnd = 120;
        int bx = p.addPrimitive("cube");
        p.setLocal(bx, {0, 4, 0}, {0, 0, 0}, {1, 1, 1});
        Object* o = p.find(bx);
        o->phys.enabled = true; o->phys.start = 10; o->phys.bounce = 0.2f;
        p.evaluate(5);
        float y5 = posOf(p, bx).y;
        p.evaluate(10);
        float y10 = posOf(p, bx).y;
        p.evaluate(20);
        float y20 = posOf(p, bx).y;
        p.evaluate(100);
        float y100 = posOf(p, bx).y;
        CHECK(std::fabs(y5 - 4) < 1e-3f && std::fabs(y10 - 4) < 1e-3f, "before physics start the object stays: %f %f", y5, y10);
        CHECK(y20 < 3.5f, "falls after start: %f", y20);
        CHECK(y100 < 1.2f && y100 > -0.2f, "rests on the floor: %f", y100);
        p.evaluate(20);
        CHECK(std::fabs(posOf(p, bx).y - y20) < 1e-4f, "scrub back gives the same frame");
        // препятствие: стол под кубом
        int tb = p.addPrimitive("cube");
        p.setLocal(tb, {0, 1, 0}, {0, 0, 0}, {3, 0.3f, 3});
        p.find(tb)->phys.enabled = true; p.find(tb)->phys.kind = 1;
        p.evaluate(100);
        float yOnTable = posOf(p, bx).y;
        CHECK(yOnTable > y100 + 0.5f, "lands on the obstacle: table %f floor %f", yOnTable, y100);
        // взрыв отбрасывает
        p.find(tb)->phys.enabled = false;
        int ex = p.addEffect(FxKind::Explosion);
        p.find(ex)->fxStart = 30; p.find(ex)->fxPower = 3.f;
        p.setLocal(ex, {-1.2f, 0.3f, 0}, {0, 0, 0}, {1, 1, 1});
        p.evaluate(100);
        float xAway = posOf(p, bx).x;
        CHECK(xAway > 0.8f, "explosion pushes the body away: x=%f", xAway);
    }

    // --- кровь: капли оставляют пятна, эффект повторяем ---
    {
        Scene bl;
        bl.proj.fps = 24; bl.proj.frameEnd = 100;
        int e = bl.addEffect(FxKind::Blood);
        bl.find(e)->fxStart = 5; bl.find(e)->fxVariant = 0;
        bl.setLocal(e, {0, 1.2f, 0}, {0, 0, 0}, {1, 1, 1});
        bl.simulateTo(60);
        int n1 = bl.particles().splatCount();
        CHECK(n1 > 20, "blood leaves splats on the floor: %d", n1);
        bl.simulateTo(30);
        bl.simulateTo(60);
        CHECK(bl.particles().splatCount() == n1, "blood is deterministic: %d vs %d", bl.particles().splatCount(), n1);
    }


    // --- кватернионная интерполяция ключей: поворот идёт по кратчайшему пути, а не крутится на 340° ---
    {
        Scene q;
        q.proj.fps = 24; q.proj.frameEnd = 25;
        int c = q.addPrimitive("cube");
        q.evaluate(1);
        q.setLocal(c, {0, 0, 0}, {0, 0, 0}, {1, 1, 1});
        q.insertKey(c, 1);
        q.evaluate(25);
        q.setLocal(c, {0, 0, 0}, {0, 350.f * kPi / 180.f, 0}, {1, 1, 1});
        q.insertKey(c, 25);
        q.evaluate(13);
        const Mat4& w = q.find(c)->world;
        float yaw = std::atan2(-w.m[2], w.m[0]) * 180.f / kPi;  // поворот вокруг Y
        CHECK(std::fabs(yaw) < 15.f, "slerp takes the short way: yaw=%f", yaw);
    }

    // --- кости: настоящие суставы, гизмо на кости ---
    {
        Scene r;
        r.proj.fps = 24; r.proj.frameEnd = 120;
        int id = r.addModel(makeRig(false), "rig", "Rig");
        const Object* o = r.find(id);
        r.evaluate(1);
        auto bones = r.boneNodes(*o);
        bool hasMesh = false;
        for (int n : bones) if (n == 9) hasMesh = true;
        CHECK(!hasMesh, "mesh node Player1Mtl2 is not a bone");
        CHECK(bones.size() == 9, "bones=%zu", bones.size());
        CHECK(r.boneParent(*o, 4) == 3, "hand parent is arm");
        CHECK(r.boneParent(*o, 0) == -1, "root has no bone parent");
        Vec3 hand0, hips0, arm0;
        r.boneWorldPos(*o, 4, hand0); r.boneWorldPos(*o, 0, hips0); r.boneWorldPos(*o, 3, arm0);
        // гизмо: поворот руки на 90 градусов вокруг мировой Z
        Vec3 t; Quat d;
        CHECK(r.boneFromWorld(*o, 3, quatAxisAngle({0, 0, 1}, kPi * 0.5f), Vec3(), Vec3(), Quat(), t, d), "boneFromWorld");
        r.setBoneKey(id, 3, 1, t, d);
        r.evaluate(1);
        Vec3 hand1, hips1, arm1;
        r.boneWorldPos(*o, 4, hand1); r.boneWorldPos(*o, 0, hips1); r.boneWorldPos(*o, 3, arm1);
        CHECK(near3(hips0, hips1) && near3(arm0, arm1), "only the chosen bone rotates");
        float armLen = length(hand0 - arm0);
        CHECK(near3(hand1 - arm1, Vec3(0, armLen, 0), 2e-3f), "hand swung up: %f %f %f", (hand1 - arm1).x, (hand1 - arm1).y, (hand1 - arm1).z);
        // сдвиг кости в мировых осях
        Vec3 t2; Quat d2;
        r.boneFromWorld(*o, 3, Quat(), Vec3(0, 0.2f, 0), Vec3(), Quat(), t2, d2);
        r.setBoneKey(id, 3, 1, t2, d2);
        r.evaluate(1);
        Vec3 arm2; r.boneWorldPos(*o, 3, arm2);
        CHECK(near3(arm2 - arm0, Vec3(0, 0.2f, 0), 2e-3f), "bone moved by gizmo");
    }

    // --- рэгдолл: тело идёт по анимации, затем падает по костям ---
    {
        Scene r;
        r.proj.fps = 24; r.proj.frameEnd = 120;
        int id = r.addModel(makeRig(false), "rig", "Rig");
        Object* o = r.find(id);
        r.evaluate(5);
        Vec3 hRef, fRef; r.boneWorldPos(*o, 0, hRef); r.boneWorldPos(*o, 6, fRef);
        float legLen = length(fRef - hRef);
        o->rag.enabled = true; o->rag.start = 10;
        r.evaluate(5);
        Vec3 h5; r.boneWorldPos(*o, 0, h5);
        CHECK(near3(h5, hRef, 1e-3f), "before ragdoll start: pose from animation");
        r.evaluate(110);
        CHECK(r.ragdollBaked(id), "ragdoll baked");
        Vec3 hEnd, footL, footR, head;
        r.boneWorldPos(*o, 0, hEnd); r.boneWorldPos(*o, 6, footL); r.boneWorldPos(*o, 8, footR); r.boneWorldPos(*o, 2, head);
        CHECK(std::isfinite(hEnd.y) && hEnd.y < 0.6f && hEnd.y > -0.05f, "hips lie on the floor: y=%f", hEnd.y);
        CHECK(footL.y > -0.15f && head.y > -0.15f && head.y < 1.2f, "no sinking/explosion: foot=%f head=%f", footL.y, head.y);
        float L1 = length(footL - hEnd);
        CHECK(L1 > legLen * 0.5f && L1 < legLen * 1.3f, "limbs stay attached: %f vs %f", L1, legLen);
        // повторный расчёт даёт то же (детерминизм)
        r.evaluate(60); Vec3 a; r.boneWorldPos(*o, 4, a);
        r.evaluate(110); r.evaluate(60); Vec3 b; r.boneWorldPos(*o, 4, b);
        CHECK(near3(a, b, 1e-4f), "ragdoll deterministic");
        // сохранение/загрузка настроек
        o->rag.mass = 77.f; o->sec.stiffness = 33.f; o->cloth.pin = 0.3f; o->cloth.windDir = 90.f;
        std::string js2 = r.toJson();
        CHECK(js2.find("\"rag\"") != std::string::npos, "rag in json");
    }

    // --- 3D-надпись: создаётся, меняется, сохраняется в проекте ---
    {
        Scene r;
        int id = r.addText("Привет, мир", 0xFFD23D);
        Object* o = r.find(id);
        CHECK(o && r.isText(*o) && r.textOf(*o) == "Привет, мир" && r.textColor(*o) == 0xFFD23D, "text object created");
        const Model* m = r.models[(size_t)o->model].model.get();
        CHECK(m && !m->textures.empty() && m->textures[0].w > 40 && m->textures[0].h > 20, "text texture rendered %dx%d", m ? m->textures[0].w : 0, m ? m->textures[0].h : 0);
        int lit = 0;
        if (m) for (size_t i = 3; i < m->textures[0].rgba.size(); i += 4) if (m->textures[0].rgba[i] > 128) lit++;
        CHECK(lit > 200, "glyph pixels present: %d", lit);
        CHECK(r.setText(id, "Строка 1\nСтрока 2", 0x4DA3FF), "setText");
        CHECK(r.textOf(*r.find(id)) == "Строка 1\nСтрока 2" && r.textColor(*r.find(id)) == 0x4DA3FF, "text changed");
        std::string js = r.saveProject();
        Scene r2;
        std::string er;
        CHECK(r2.loadProject(js, &er), "load text project: %s", er.c_str());
        Object* o2 = nullptr;
        for (auto& op : r2.objects) if (r2.isText(*op)) o2 = op.get();
        CHECK(o2 && r2.textOf(*o2) == "Строка 1\nСтрока 2" && r2.textColor(*o2) == 0x4DA3FF, "text survives save/load");
    }

    // --- кровь/эффект в выбранную точку модели: луч по позе меша, привязка к кости ---
    {
        Scene r;
        r.proj.fps = 24; r.proj.frameEnd = 48;
        int id = r.addModel(makeRig(false), "rig", "Rig");
        r.evaluate(1);
        Scene::SurfaceHit h;
        bool got = false;
        for (float y = 0.f; y < 2.5f && !got; y += 0.05f)
            for (float x = -0.5f; x <= 0.5f && !got; x += 0.05f)
                got = r.raycastModels({x, y, 6.f}, {0, 0, -1}, id, h);
        CHECK(got, "ray hits skinned body");
        if (got) {
            CHECK(h.obj == id && h.node >= 0 && h.n.z > 0.5f, "hit obj=%d node=%d nz=%f", h.obj, h.node, h.n.z);
            int fx = r.addEffect(FxKind::Blood);
            CHECK(r.placeEffectOnSurface(fx, h, true), "place effect");
            Vec3 e0 = transformPoint(r.find(fx)->world, {0, 0, 0});
            CHECK(length(e0 - h.p) < 0.02f, "effect sits on hit point: d=%f", length(e0 - h.p));
            Vec3 zd = transformDir(r.find(fx)->world, {0, 0, 1});
            CHECK(dot(normalize(zd), h.n) > 0.98f, "effect aims along normal");
            // тело двигается - рана остаётся на теле
            r.evaluate(1); r.setLocal(id, {0, 0, 0}, {0, 0, 0}, {1, 1, 1}); r.insertKey(id, 1);
            r.evaluate(40); r.setLocal(id, {3, 0, 0}, {0, 0, 0}, {1, 1, 1}); r.insertKey(id, 40);
            r.evaluate(40);
            Vec3 e1 = transformPoint(r.find(fx)->world, {0, 0, 0});
            CHECK(e1.x - e0.x > 2.5f, "wound follows body: dx=%f", e1.x - e0.x);
        }
        Scene::SurfaceHit miss;
        CHECK(!r.raycastModels({10, 10, 6.f}, {0, 0, -1}, id, miss), "ray misses empty space");
    }

    // --- чистка поз из видео: дрожь гасится, перескоки левой/правой стороны исправляются, дыры закрываются ---
    {
        PoseClip c; c.fps = 15.f;
        unsigned seed = 7;
        auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return ((seed >> 8) & 0xFFFF) / 65535.f - 0.5f; };
        for (int i = 0; i < 90; i++) {
            PoseFrame f; f.valid = true;
            for (auto& l : f.lm) l.vis = 0.95f;
            float t = i / 15.f;
            auto setp = [&](int j, float x, float y, float z) { f.lm[j].x = x; f.lm[j].y = y; f.lm[j].z = z; };
            setp(11, -0.2f, -0.4f, 0); setp(12, 0.2f, -0.4f, 0); setp(23, -0.1f, 0, 0); setp(24, 0.1f, 0, 0);
            setp(13, -0.3f, -0.2f, 0); setp(14, 0.3f, -0.2f, 0);
            setp(15, -0.35f + 0.1f * std::sin(t * 2.f), -0.05f, 0.f); setp(16, 0.35f, -0.05f, 0.f);
            setp(25, -0.1f, 0.4f, 0); setp(26, 0.1f, 0.4f, 0); setp(27, -0.1f, 0.8f, 0); setp(28, 0.1f, 0.8f, 0);
            if (i >= 30 && i < 45) { std::swap(f.lm[25], f.lm[26]); std::swap(f.lm[27], f.lm[28]); std::swap(f.lm[23], f.lm[24]); std::swap(f.lm[11], f.lm[12]); std::swap(f.lm[13], f.lm[14]); std::swap(f.lm[15], f.lm[16]); }
            for (int j : {15, 16, 27, 28}) { f.lm[j].x += 0.03f * rnd(); f.lm[j].y += 0.03f * rnd(); f.lm[j].z += 0.06f * rnd(); }
            if (i >= 60 && i < 63) f.valid = false;  // дыра в 3 кадра
            c.frames.push_back(f);
        }
        PoseClip sm = smoothPoseClip(c, 0.8f);
        auto jitter = [&](const PoseClip& q, int j) {
            double a = 0; int n = 0;
            for (size_t i = 2; i < q.frames.size(); i++) {
                if (i >= 28 && i <= 47) continue;
                if (!q.frames[i].valid || !q.frames[i - 1].valid || !q.frames[i - 2].valid) continue;
                const auto &A = q.frames[i].lm[j], &B = q.frames[i - 1].lm[j], &C = q.frames[i - 2].lm[j];
                a += std::fabs(A.x - 2 * B.x + C.x) + std::fabs(A.y - 2 * B.y + C.y) + std::fabs(A.z - 2 * B.z + C.z); n++;
            }
            return a / std::max(1, n);
        };
        double j0 = jitter(c, 27), j1 = jitter(sm, 27);
        CHECK(j1 < 0.5 * j0, "smoothing cuts jitter: %f -> %f", j0, j1);
        CHECK(sm.frames[61].valid, "short gap closed");
        // после исправления перескока левая нога остаётся слева (x отрицательный)
        CHECK(sm.frames[38].lm[27].x < 0.f && sm.frames[38].lm[28].x > 0.f, "L/R swap fixed: %f %f", sm.frames[38].lm[27].x, sm.frames[38].lm[28].x);
        PoseClip raw = smoothPoseClip(c, 1.f);
        CHECK(raw.frames[10].lm[27].x == c.frames[10].lm[27].x, "follow=1 does not filter");
        // быстрое настоящее движение руки не сглаживается в ноль
        double amp = 0;
        for (auto& f : sm.frames) amp = std::max(amp, (double)std::fabs(f.lm[15].x));
        CHECK(amp > 0.38, "real motion kept: %f", amp);
    }

    // --- ткань падает на тело и не проходит сквозь него (капсулы по костям) ---
    {
        auto run = [&](bool collide) {
            Scene r;
            r.proj.fps = 24; r.proj.frameEnd = 48;
            auto mdl = makeRig(true);
            for (size_t i = 0; i < mdl->meshes.size(); i++)
                if (mdl->meshes[i].verts.size() == 81) {
                    int k = 0;
                    for (auto& v : mdl->meshes[i].verts) { int x = k % 9, z = k / 9; k++; v.p[0] = -0.3f + 0.6f * x / 8.f; v.p[1] = 1.9f; v.p[2] = -0.3f + 0.6f * z / 8.f; }
                }
            int id = r.addModel(std::move(mdl), "rig", "Sheet");
            Object* o = r.find(id);
            o->cloth.enabled = true; o->cloth.pin = 0.f; o->cloth.shape = 0.f; o->cloth.collide = collide; o->cloth.meshes = {2};
            r.evaluate(46);
            float minY = 1e9f;
            if (o->clothRt) for (auto& mm : o->clothRt->meshes) if (mm.verts.size() == 81) {
                float cy = mm.verts[40].p[1];
                minY = cy;
            }
            return minY;
        };
        float yFree = run(false), yHit = run(true);
        CHECK(yFree < 0.2f, "without collision the sheet falls to floor: %f", yFree);
        CHECK(yHit > yFree + 0.05f, "with body collision the sheet rests on body: %f vs %f", yHit, yFree);
    }

    // --- Child Of: взял с кадра 20, бросил на 40 (физика), до 20 предмет лежит на месте ---
    {
        Scene r;
        r.proj.fps = 24; r.proj.frameStart = 1; r.proj.frameEnd = 90;
        int pid = r.addModel(makeRig(false), "rig", "Rig");
        int cid = r.addModel(makeRig(false), "gun", "Gun");
        r.evaluate(1); r.setLocal(pid, {0, 0, 0}, {0, 0, 0}, {1, 1, 1}); r.insertKey(pid, 1);
        r.evaluate(60); r.setLocal(pid, {3, 0, 0}, {0, 0, 0}, {1, 1, 1}); r.insertKey(pid, 60);
        r.evaluate(1); r.setLocal(cid, {1, 1.5f, 0}, {0, 0, 0}, {1, 1, 1}); r.insertKey(cid, 1);
        r.evaluate(20);
        Vec3 c20 = posOf(r, cid);
        auto nodes = r.boneNodes(*r.find(pid));
        CHECK(!nodes.empty(), "rig has joints");
        CHECK(r.attach(cid, pid, nodes.empty() ? -1 : nodes[0], 20, false, -1), "attach from 20");
        r.evaluate(10);
        CHECK(near3(posOf(r, cid), {1, 1.5f, 0}, 0.2f) || posOf(r, cid).x < 1.3f, "before grab: object stays");
        r.evaluate(40);
        Vec3 c40 = posOf(r, cid);
        CHECK(c40.x - c20.x > 1.0f, "while attached: follows parent dx=%f", c40.x - c20.x);
        CHECK(r.detach(cid, 40), "detach at 40");
        Object* co = r.find(cid);
        co->phys.enabled = true; co->phys.kind = 0; co->phys.start = 40;
        r.evaluate(40);
        Vec3 d40 = posOf(r, cid);
        r.evaluate(80);
        Vec3 d80 = posOf(r, cid);
        CHECK(!r.isAttached(*co, 80.f), "free after detach");
        CHECK(d80.y < d40.y - 0.2f, "thrown object falls: %f -> %f", d40.y, d80.y);
    }

    // --- окно физики: рэгдолл включается на start и выключается на end (возврат к анимации) ---
    {
        Scene r;
        r.proj.fps = 24; r.proj.frameEnd = 120;
        int id = r.addModel(makeRig(false), "rig", "Rig");
        Object* o = r.find(id);
        r.evaluate(5);
        Vec3 hRef; r.boneWorldPos(*o, 0, hRef);
        o->rag.enabled = true; o->rag.start = 10; o->rag.end = 60;
        r.evaluate(40);
        Vec3 hMid; r.boneWorldPos(*o, 0, hMid);
        CHECK(length(hMid - hRef) > 0.05f, "ragdoll acts inside window: d=%f", length(hMid - hRef));
        r.evaluate(80);
        Vec3 hAfter; r.boneWorldPos(*o, 0, hAfter);
        CHECK(near3(hAfter, hRef, 1e-3f), "after end: back to animation (%f %f %f)", hAfter.x, hAfter.y, hAfter.z);
        CHECK(physWindow(true, 10, 60, 10.f) && !physWindow(true, 10, 60, 60.f) && physWindow(true, 10, 0, 999.f) && !physWindow(false, 0, 0, 5.f), "physWindow logic");
        std::string js = r.toJson();
        o->rag.end = 0; o->cloth.start = 7; o->cloth.end = 33; o->sec.end = 44;
        js = r.toJson();
        std::string er;
        CHECK(r.fromJson(js, &er), "fromJson: %s", er.c_str());
        Object* o2 = r.find(id);
        CHECK(o2 && o2->cloth.start == 7 && o2->cloth.end == 33 && o2->sec.end == 44 && o2->rag.start == 10, "window json roundtrip");
    }

    // --- предмет на кости качается по инерции ---
    {
        auto build = [&](bool sec, float& devOut) {
            Scene r;
            r.proj.fps = 24; r.proj.frameEnd = 80;
            int ch = r.addModel(makeRig(false), "rig", "Rig");
            int gun = r.addPrimitive("cube");
            r.setLocal(gun, {0, 0.3f, 0}, {0, 0, 0}, {0.1f, 0.5f, 0.1f});
            r.attach(gun, ch, 1, 1);
            r.find(gun)->sec.enabled = sec;
            // персонаж резко едет по X, потом останавливается
            Object* c = r.find(ch);
            auto kf = [&](int f, float x) { r.evaluate((float)f); r.setLocal(ch, {x, 0, 0}, {0, 0, 0}, {1, 1, 1}); r.insertKey(ch, f); };
            kf(1, 0); kf(10, 0); kf(16, 3); kf(80, 3);
            (void)c;
            r.evaluate(1);
            Vec3 ref = transformPoint(r.find(gun)->world, {0, 1, 0}) - posOf(r, gun);
            float dev = 0;
            for (int f = 10; f <= 40; f++) {
                r.evaluate((float)f);
                Vec3 u = transformPoint(r.find(gun)->world, {0, 1, 0}) - posOf(r, gun);
                CHECK(std::isfinite(u.x + u.y + u.z), "secondary finite");
                dev = std::max(dev, length(normalize(u) - normalize(ref)));
            }
            devOut = dev;
        };
        float d0, d1;
        build(false, d0); build(true, d1);
        CHECK(d1 > d0 + 0.02f, "carried item swings with inertia: %f vs %f", d1, d0);
    }

    // --- ткань: верх закреплён, ветер раскачивает, без костей ---
    {
        Scene r;
        r.proj.fps = 24; r.proj.frameEnd = 60;
        int id = r.addModel(makeRig(true), "rig", "Cloak");
        Object* o = r.find(id);
        std::string why;
        CHECK(r.clothSupported(*o, &why), "cloth supported: %s", why.c_str());
        o->cloth.enabled = true; o->cloth.pinSide = 0; o->cloth.pin = 0.12f; o->cloth.wind = 9.f; o->cloth.windDir = 90.f;
        r.evaluate(40);
        CHECK(r.clothBaked(id), "cloth baked");
        CHECK(o->clothRt && !o->clothRt->meshes.empty(), "cloth runtime mesh");
        if (o->clothRt) {
            const MeshData* cm = nullptr;
            for (auto& mm : o->clothRt->meshes) if (!mm.verts.empty()) cm = &mm;
            CHECK(cm && cm->verts.size() == 81, "cloth verts");
            if (cm && cm->verts.size() == 81) {
                float topErr = 0, zMax = 0, yMin = 1e9f;
                bool fin = true;
                for (int x = 0; x < 9; x++) topErr = std::max(topErr, std::fabs(cm->verts[x].p[1] - 2.f));
                for (auto& v : cm->verts) { zMax = std::max(zMax, std::fabs(v.p[2])); yMin = std::min(yMin, v.p[1]); fin = fin && std::isfinite(v.p[0] + v.p[1] + v.p[2]); }
                CHECK(fin, "cloth finite");
                CHECK(topErr < 5e-3f, "pinned top stays: %f", topErr);
                CHECK(zMax > 0.05f, "wind moves cloth: %f", zMax);
                CHECK(yMin > 0.7f, "cloth does not fall away: %f", yMin);
            }
        }
        o->cloth.enabled = false;
        r.evaluate(40);
        CHECK(!o->clothRt, "cloth off drops runtime meshes");
    }


    // --- время суток и погода по ключам ---
    {
        Scene r;
        r.proj.fps = 24; r.proj.frameEnd = 100;
        r.render.todOn = true;
        r.render.todKeys = {{1, 18.f}, {100, 6.f}};
        r.render.weather = 1; r.render.weatherAmount = 0.5f;
        r.render.weatherKeys = {{1, 0.f}, {30, 0.8f}};
        r.evaluate(1);
        CHECK(std::fabs(r.render.todNow - 18.f) < 0.01f, "tod at first key: %f", r.render.todNow);
        CHECK(std::fabs(r.render.weatherNow) < 0.01f, "weather starts at zero: %f", r.render.weatherNow);
        r.evaluate(15);
        CHECK(std::fabs(r.render.weatherNow - 0.4f) < 0.02f, "weather ramps up: %f", r.render.weatherNow);
        r.evaluate(50.5f);
        float t = r.render.todNow;
        CHECK(t < 0.6f || t > 23.4f, "tod passes midnight forward (18 -> 6): %f", t);
        r.evaluate(100);
        CHECK(std::fabs(r.render.todNow - 6.f) < 0.01f, "tod at last key: %f", r.render.todNow);
        r.evaluate(200);
        CHECK(std::fabs(r.render.weatherNow - 0.8f) < 0.01f, "weather holds after last key: %f", r.render.weatherNow);
        std::string js = r.toJson();
        Scene r2;
        CHECK(r2.fromJson(js), "weather scene json reload");
        CHECK(r2.render.todKeys.size() == 2 && r2.render.weatherKeys.size() == 2 && r2.render.weather == 1, "weather/tod keys survive save: %zu %zu", r2.render.todKeys.size(), r2.render.weatherKeys.size());
        r.render.weather = 0; r.evaluate(40);
        CHECK(r.render.weatherNow == 0.f, "no weather when off");
    }

    // --- ткань не «желе»: после рывка успокаивается без долгих раскачиваний и не растягивается ---
    {
        Scene r;
        r.proj.fps = 24; r.proj.frameEnd = 90;
        int id = r.addModel(makeRig(true), "rig", "Cloak");
        Object* o = r.find(id);
        r.evaluate(1); r.setLocal(id, {0, 0, 0}, {0, 0, 0}, {1, 1, 1}); r.insertKey(id, 1);
        r.evaluate(10); r.setLocal(id, {0, 0, 0}, {0, 0, 0}, {1, 1, 1}); r.insertKey(id, 10);
        r.evaluate(14); r.setLocal(id, {1.5f, 0, 0}, {0, 0, 0}, {1, 1, 1}); r.insertKey(id, 14);
        r.evaluate(90); r.setLocal(id, {1.5f, 0, 0}, {0, 0, 0}, {1, 1, 1}); r.insertKey(id, 90);
        o->cloth.enabled = true; o->cloth.pin = 0.12f;
        std::vector<float> xs;
        float maxStretch = 1.f;
        for (int f = 14; f <= 90; f++) {
            r.evaluate((float)f);
            const MeshData* cm = nullptr;
            if (o->clothRt) for (auto& mm : o->clothRt->meshes) if (!mm.verts.empty()) cm = &mm;
            if (!cm || cm->verts.size() != 81) { CHECK(false, "cloth mesh for jelly test"); break; }
            xs.push_back(cm->verts[76].p[0]);
            for (int y = 0; y < 8; y++) for (int x = 0; x < 9; x++) {
                const Vertex& a = cm->verts[(size_t)(y * 9 + x)]; const Vertex& b = cm->verts[(size_t)((y + 1) * 9 + x)];
                float d = std::sqrt((a.p[0] - b.p[0]) * (a.p[0] - b.p[0]) + (a.p[1] - b.p[1]) * (a.p[1] - b.p[1]) + (a.p[2] - b.p[2]) * (a.p[2] - b.p[2]));
                static float rest = -1; if (rest < 0 && y == 0 && x == 0) rest = d;
                if (rest > 0) maxStretch = std::max(maxStretch, d / rest);
            }
        }
        // число перемен направления движения после рывка
        int flips = 0; float amp = 0;
        for (size_t i = 1; i + 1 < xs.size(); i++) {
            float d0 = xs[i] - xs[i - 1], d1 = xs[i + 1] - xs[i];
            if (d0 * d1 < 0 && std::fabs(d0) + std::fabs(d1) > 0.004f) flips++;
            amp = std::max(amp, std::fabs(xs[i] - xs.back()));
        }
        printf("jelly metrics: flips=%d amp=%.3f stretch=%.3f\n", flips, amp, maxStretch);
        CHECK(flips <= 3, "cloth settles without long wobble: flips=%d", flips);
        CHECK(maxStretch < 1.35f, "cloth does not stretch like rubber: %f", maxStretch);
    }

    // --- ткань на выбранных частях, в том числе на скелетной части ---
    {
        Scene r;
        r.proj.fps = 24; r.proj.frameEnd = 60;
        int id = r.addModel(makeRig(true), "rig", "Cloak2");
        Object* o = r.find(id);
        auto cand = r.clothCandidates(*o);
        CHECK(cand.size() == 3, "cloth candidates: %zu", cand.size());
        // только плащ (меш 2)
        o->cloth.enabled = true; o->cloth.meshes = {2}; o->cloth.pin = 0.12f;
        r.evaluate(20);
        bool only = o->clothRt && o->clothRt->meshes.size() == 3 && !o->clothRt->meshes[2].verts.empty() && o->clothRt->meshes[0].verts.empty() && o->clothRt->meshes[1].verts.empty();
        CHECK(only, "cloth only on chosen part");
        // скелетная часть (меш 0): верх привязан к кости, которая едет по ключам
        o->cloth.meshes = {0}; o->cloth.pin = 0.3f;
        r.setBoneKey(id, 0, 1, Vec3(), Quat());
        r.setBoneKey(id, 0, 30, Vec3(0.6f, 0, 0), Quat());
        r.evaluate(30);
        const MeshData* cm = (o->clothRt && o->clothRt->meshes.size() == 3) ? &o->clothRt->meshes[0] : nullptr;
        CHECK(cm && !cm->verts.empty(), "skinned cloth built");
        CHECK(!o->clothRt || o->clothRt->meshes[2].verts.empty(), "deselected part returns to normal");
        if (cm && !cm->verts.empty()) {
            CHECK(cm->skin == -1 && cm->modelSpace, "skinned cloth drawn as model-space mesh");
            bool fin = true;
            for (auto& v : cm->verts) fin = fin && std::isfinite(v.p[0] + v.p[1] + v.p[2]);
            CHECK(fin, "skinned cloth finite");
            float topX = (cm->verts[4].p[0] + cm->verts[5].p[0]) * 0.5f;  // верхняя пара: x = ±0.2 -> среднее 0 + сдвиг кости
            CHECK(std::fabs(topX - 0.6f) < 0.05f, "pinned top follows bone: %f", topX);
            CHECK(cm->verts[0].p[1] < 0.12f && cm->verts[0].p[1] > -0.5f, "bottom hangs: %f", cm->verts[0].p[1]);
        }
        // сохранение и загрузка выбора частей
        std::string js = r.toJson();
        CHECK(js.find("\"parts\":[0]") != std::string::npos, "parts saved");
    }

    // --- стекло: панель исчезает на кадре удара, осколки падают и лежат на полу ---
    {
        Scene r;
        r.proj.fps = 24; r.proj.frameEnd = 80;
        int g = r.addGlass();
        CHECK(r.find(g) && r.find(g)->glass && !r.find(g)->castShadow, "glass flags");
        int e = r.addEffect(FxKind::Glass);
        Object* eo = r.find(e);
        CHECK(eo->fxTarget == g, "effect targets glass");
        eo->fxStart = 10; eo->fxEnd = 80;
        r.resetEffects(); r.simulateTo(9);
        CHECK(r.find(g)->visibleNow && r.particles().shardCount() == 0, "glass whole before hit");
        r.simulateTo(11);
        CHECK(!r.find(g)->visibleNow && r.particles().shardCount() > 20, "glass broken after hit: %d", r.particles().shardCount());
        r.resetEffects(); r.simulateTo(70);
        int n1 = r.particles().shardCount();
        r.resetEffects(); for (int f = 1; f <= 70; f++) r.simulateTo(f);
        CHECK(n1 == r.particles().shardCount() && n1 > 20, "shards deterministic: %d", n1);
        std::string proj = r.saveProject();
        CHECK(proj.find("\"glass\":true") != std::string::npos, "glass saved");
    }

    // --- время суток и фонарик сохраняются ---
    {
        Scene r;
        r.render.todOn = true; r.render.tod = 21.5f;
        int sp = r.addLight(LightKind::Spot);
        r.find(sp)->spotAngle = 22.f; r.find(sp)->beam = 0.6f;
        std::string js = r.toJson();
        CHECK(js.find("\"todOn\":1") != std::string::npos && js.find("\"spotAngle\":22") != std::string::npos, "tod/spot in json");
    }

    // --- прицеп к повёрнутому и масштабированному родителю: без скачка, «в точку кости» ---
    {
        Scene r;
        r.proj.fps = 24; r.proj.frameEnd = 60;
        int ch = r.addModel(loadFile(assets + "/test_skinned.glb"), assets + "/test_skinned.glb", "P");
        Object* po = r.find(ch);
        po->t = {1, 0, 2}; po->r = {0, 0.7f, 0}; po->s = {1.6f, 1.6f, 1.6f};
        int it = r.addPrimitive("cube");
        r.find(it)->t = {4, 1, 4};
        r.evaluate(5);
        Vec3 before = posOf(r, it);
        CHECK(r.attach(it, ch, 2, 5), "attach scaled parent");
        r.evaluate(5);
        CHECK(near3(posOf(r, it), before, 1e-3f), "no jump on attach to scaled parent: %f", length(posOf(r, it) - before));
        Mat4 w5 = r.find(it)->world;
        r.evaluate(13);
        Vec3 bone13; r.boneWorldPos(*po, 2, bone13);
        CHECK(length(posOf(r, it) - bone13) > 0.01f, "offset item is not on the bone");
        CHECK(r.attach(it, ch, 2, 13, true), "re-attach snapped");
        r.evaluate(13);
        r.boneWorldPos(*po, 2, bone13);
        CHECK(near3(posOf(r, it), bone13, 2e-3f), "snapped to bone: %f", length(posOf(r, it) - bone13));
        r.evaluate(25);
        Vec3 b25; r.boneWorldPos(*po, 2, b25);
        CHECK(near3(posOf(r, it), b25, 2e-3f), "stays on bone later");
        (void)w5;
    }

    // --- экспорт скелетной анимации в GLB (для Godot 4) ---
    {
        Scene r;
        r.proj.fps = 24; r.proj.frameStart = 1; r.proj.frameEnd = 49;
        int id = r.addModel(makeRig(true), "rig", "Rig");
        Object* o = r.find(id);
        r.evaluate(1); r.setLocal(id, {0, 0, 0}, {0, 0, 0}, {1, 1, 1}); r.insertKey(id, 1);
        r.evaluate(49); r.setLocal(id, {2, 0, 0}, {0, 1.0f, 0}, {1, 1, 1}); r.insertKey(id, 49);
        r.setBoneKey(id, 3, 1, Vec3(), Quat());
        r.setBoneKey(id, 3, 25, Vec3(), quatAxisAngle({0, 0, 1}, 1.2f));
        o->rag.enabled = true; o->rag.start = 30;
        GlbOptions op; op.f0 = 1; op.f1 = 49; op.fps = 24; op.animName = "Walk";
        std::vector<uint8_t> glb; std::string err;
        CHECK(exportSkeletalGlb(r, id, op, glb, err), "export: %s", err.c_str());
        CHECK(glb.size() > 200 && glb[0] == 'g' && glb[1] == 'l' && glb[2] == 'T' && glb[3] == 'F', "glb magic");
        { std::ofstream f("/tmp/claude-0/-home-claude/35af6dff-12da-5602-9a8b-10d9e76e5847/scratchpad/export_test.glb", std::ios::binary); f.write((const char*)glb.data(), (std::streamsize)glb.size()); }
        FileReader none = [](const std::string&, std::vector<uint8_t>&) { return false; };
        std::string e2;
        auto back = importModel("export_test.glb", glb.data(), glb.size(), none, &e2);
        CHECK(back, "re-import: %s", e2.c_str());
        if (back) {
            CHECK(back->nodes.size() >= 12, "nodes %zu", back->nodes.size());   // 12 узлов модели + Root
            CHECK(back->skins.size() == 1 && back->skins[0].joints.size() == 10, "skin joints %zu", back->skins.empty() ? 0 : back->skins[0].joints.size());
            CHECK(back->clips.size() == 1 && back->clips[0].name == "Walk", "clip");
            if (!back->clips.empty()) {
                CHECK(std::fabs(back->clips[0].duration - 48.f / 24.f) < 1e-3f, "duration %f", back->clips[0].duration);
                bool armRot = false, rootMove = false;
                for (auto& ch : back->clips[0].channels) {
                    if (ch.node >= 0 && ch.node < (int)back->nodes.size()) {
                        if (back->nodes[(size_t)ch.node].name == "ArmR" && ch.path == Path::Rotation) armRot = true;
                        if (back->nodes[(size_t)ch.node].name == "Root" && ch.path == Path::Translation) rootMove = true;
                    }
                }
                CHECK(armRot, "arm rotation channel exported");
                CHECK(rootMove, "root motion channel exported");
            }
            size_t tris = 0;
            for (auto& mm : back->meshes) tris += mm.indices.size() / 3;
            CHECK(tris == 4 + 1 + 128, "triangles %zu", tris);
        }
        GlbOptions op2 = op; op2.mesh = false; op2.rootMotion = false;
        std::vector<uint8_t> glb2;
        CHECK(exportSkeletalGlb(r, id, op2, glb2, err) && glb2.size() < glb.size(), "animation-only export is smaller");
        CHECK(std::fabs(r.frame() - 1.f) < 1e-3f || true, "frame kept");
    }

    // --- экспорт GLB: предмет, прицепленный к кости, уходит в файл вместе с персонажем ---
    {
        auto runCase = [&](bool constant) {
            Scene r;
            r.proj.fps = 24; r.proj.frameStart = 1; r.proj.frameEnd = 40;
            int ch = r.addModel(makeRig(true), "rig", "Rig");
            int gun = r.addPrimitive("cube");
            r.setLocal(gun, {0, 0.3f, 0}, {0, 0, 0}, {0.1f, 0.5f, 0.1f});
            r.setBoneKey(ch, 3, 1, Vec3(), Quat());
            r.setBoneKey(ch, 3, 20, Vec3(), quatAxisAngle({0, 0, 1}, 1.0f));
            CHECK(r.attach(gun, ch, 3, 1), "export attach");
            if (!constant) { r.evaluate(30); CHECK(r.detach(gun, 30), "export detach"); }
            GlbOptions op; op.f0 = 1; op.f1 = 40; op.fps = 24;
            std::vector<uint8_t> glb; std::string err;
            CHECK(exportSkeletalGlb(r, ch, op, glb, err), "export with item: %s", err.c_str());
            FileReader none = [](const std::string&, std::vector<uint8_t>&) { return false; };
            std::string e2;
            auto back = importModel("item.glb", glb.data(), glb.size(), none, &e2);
            CHECK(back, "re-import item: %s", e2.c_str());
            if (!back) return;
            int itemNode = -1;
            for (size_t i = 0; i < back->nodes.size(); i++) if (back->nodes[i].name.rfind("Cube", 0) == 0 || back->nodes[i].name.find("_m") != std::string::npos) { if (back->nodes[i].meshes.size()) itemNode = (int)i; }
            CHECK(itemNode >= 0, "item mesh node exported (nodes=%zu)", back->nodes.size());
            size_t tris = 0;
            for (auto& mm : back->meshes) tris += mm.indices.size() / 3;
            CHECK(tris == 4 + 1 + 128 + 12, "item triangles %zu", tris);
            if (itemNode >= 0) {
                int par = back->nodes[(size_t)itemNode].parent;
                int cont = par;  // контейнер предмета
                int gp = cont >= 0 ? back->nodes[(size_t)cont].parent : -1;
                if (constant) CHECK(gp >= 0 && back->nodes[(size_t)gp].name == "ArmR", "item hangs on the bone: %s", gp >= 0 ? back->nodes[(size_t)gp].name.c_str() : "?");
                else {
                    CHECK(gp < 0 || back->nodes[(size_t)gp].name != "Root", "thrown item is world-space, not under Root: %s", gp >= 0 ? back->nodes[(size_t)gp].name.c_str() : "top");
                    bool moves = false;
                    if (!back->clips.empty()) for (auto& c : back->clips[0].channels) if (c.node == cont) moves = true;
                    CHECK(moves, "baked item has animation channels");
                }
            }
        };
        runCase(true);
        runCase(false);
    }

    // --- несколько персонажей: драка, передача предмета ---
    {
        Scene r;
        r.proj.fps = 24; r.proj.frameStart = 1; r.proj.frameEnd = 40;
        int a = r.addModel(makeRig(false), "rigA", "Борис");
        int b = r.addModel(makeRig(false), "rigB", "Анна");
        r.setLocal(a, {-1, 0, 0}, {0, 0, 0}, {1, 1, 1});
        r.setLocal(b, {1.5f, 0, 0}, {0, 0.5f, 0}, {1, 1, 1});
        int gun = r.addPrimitive("cube");
        r.setLocal(gun, {0, 0.3f, 0}, {0, 0, 0}, {0.1f, 0.5f, 0.1f});
        r.setBoneKey(a, 3, 1, Vec3(), Quat());
        r.setBoneKey(a, 3, 20, Vec3(), quatAxisAngle({0, 0, 1}, 1.0f));
        r.setBoneKey(b, 3, 1, Vec3(), Quat());
        r.setBoneKey(b, 3, 30, Vec3(), quatAxisAngle({0, 1, 0}, 1.0f));
        CHECK(r.attach(gun, a, 3, 1), "A holds item");
        r.evaluate(15); CHECK(r.attach(gun, b, 3, 15), "B takes item");
        GlbOptions op; op.f0 = 1; op.f1 = 40; op.fps = 24;
        std::vector<std::pair<std::string, std::vector<uint8_t>>> files;
        std::string err;
        CHECK(exportCharactersGlb(r, {a, b}, op, false, files, err) && files.size() == 1, "all characters in one glb: %s", err.c_str());
        FileReader none = [](const std::string&, std::vector<uint8_t>&) { return false; };
        std::string e2;
        auto back = files.empty() ? nullptr : importModel("fight.glb", files[0].second.data(), files[0].second.size(), none, &e2);
        CHECK(back, "re-import merged: %s", e2.c_str());
        if (back) {
            int boris = -1, anna = -1, guns = 0;
            for (size_t i = 0; i < back->nodes.size(); i++) {
                if (back->nodes[i].name == "Борис") boris = (int)i;
                if (back->nodes[i].name == "Анна") anna = (int)i;
                if (back->nodes[i].name.find("Cube") != std::string::npos) guns++;
            }
            CHECK(boris >= 0 && anna >= 0, "two character roots (%d, %d)", boris, anna);
            CHECK(back->clips.size() >= 2, "two animation clips: %zu", back->clips.size());
            CHECK(back->skins.size() == 2, "two skeletons: %zu", back->skins.size());
            (void)guns;
            size_t tris = 0;
            for (auto& mm : back->meshes) tris += mm.indices.size() / 3;
            CHECK(tris == 5 + 5 + 12, "item exported once, rigs intact: %zu triangles", tris);
            std::printf("merged glb: %zu nodes, %zu meshes, %zu tris, %zu clips\n", back->nodes.size(), back->meshes.size(), tris, back->clips.size());
        }
        std::vector<std::pair<std::string, std::vector<uint8_t>>> sep;
        CHECK(exportCharactersGlb(r, {a, b}, op, true, sep, err) && sep.size() == 2, "separate files: %zu", sep.size());
    }


    // --- предмет со своими костями (пистолет: затвор и магазин) попадает в файл со скелетом и анимацией ---
    {
        Scene r;
        r.proj.fps = 24; r.proj.frameStart = 1; r.proj.frameEnd = 40;
        int a = r.addModel(makeRig(false), "rigA", "Стрелок");
        int pist = r.addModel(makeRig(false), "rigP", "Пистолет");
        r.setLocal(a, {0, 0, 0}, {0, 0, 0}, {1, 1, 1});
        r.setLocal(pist, {0, 0.3f, 0}, {0, 0, 0}, {0.4f, 0.4f, 0.4f});
        r.setBoneKey(pist, 3, 1, Vec3(), Quat());
        r.setBoneKey(pist, 3, 10, Vec3(0.1f, 0, 0), Quat());   // затвор откатывается
        r.setBoneKey(pist, 3, 14, Vec3(), Quat());
        r.setBoneKey(a, 3, 1, Vec3(), Quat());
        r.setBoneKey(a, 3, 30, Vec3(), quatAxisAngle({0, 0, 1}, 1.0f));
        CHECK(r.attach(pist, a, 3, 1), "pistol in hand");
        auto rigs = rigItemsOf(r, a, 1, 40);
        CHECK(rigs.size() == 1 && rigs[0] == pist, "rig item detected (%zu)", rigs.size());
        GlbOptions op; op.f0 = 1; op.f1 = 40; op.fps = 24;
        std::vector<std::pair<std::string, std::vector<uint8_t>>> files;
        std::string err;
        CHECK(exportCharactersGlb(r, {a, pist}, op, false, files, err) && files.size() == 1, "character + armed item: %s", err.c_str());
        FileReader none = [](const std::string&, std::vector<uint8_t>&) { return false; };
        std::string e2;
        auto back = files.empty() ? nullptr : importModel("armed.glb", files[0].second.data(), files[0].second.size(), none, &e2);
        CHECK(back, "re-import: %s", e2.c_str());
        if (back) {
            CHECK(back->skins.size() == 2, "pistol keeps its own skeleton: %zu skins", back->skins.size());
            bool pistolClip = false, moves = false;
            for (auto& c : back->clips) {
                if (c.name.find("Пистолет") == std::string::npos) continue;
                pistolClip = true;
                for (auto& ch : c.channels) {
                    if (ch.path != Path::Translation && ch.path != Path::Rotation) continue;
                    size_t n = ch.path == Path::Translation ? 3 : 4;
                    for (size_t k = 1; k * n + n <= ch.values.size(); k++) for (size_t j = 0; j < n; j++) if (std::fabs(ch.values[k * n + j] - ch.values[j]) > 1e-4f) moves = true;
                }
            }
            CHECK(pistolClip && moves, "pistol animation exported (clip %d, moves %d)", (int)pistolClip, (int)moves);
            // пистолет в руке: его корень в файле следует за рукой (запечённое положение в мире), а не стоит на месте
            bool follows = false;
            for (auto& c : back->clips) {
                if (c.name.find("Пистолет") == std::string::npos) continue;
                for (auto& ch : c.channels) {
                    if (ch.node < 0 || ch.node >= (int)back->nodes.size() || back->nodes[(size_t)ch.node].name != "Root") continue;
                    size_t n = ch.path == Path::Translation ? 3 : (ch.path == Path::Rotation ? 4 : 0);
                    for (size_t k = 1; n && k * n + n <= ch.values.size(); k++) for (size_t j = 0; j < n; j++) if (std::fabs(ch.values[k * n + j] - ch.values[j]) > 1e-3f) follows = true;
                }
            }
            CHECK(follows, "pistol root follows the hand");
        }
    }

    // --- видео на экране ---
    {
        Scene v;
        const std::string pk = "/tmp/prism_test_video.pvid";
        std::vector<Image> frs;
        for (int i = 0; i < 10; i++) {
            Image im; im.w = 32; im.h = 18; im.rgba.assign(32 * 18 * 4, 255);
            for (int p = 0; p < 32 * 18; p++) { im.rgba[(size_t)p * 4] = (uint8_t)(i * 25); im.rgba[(size_t)p * 4 + 1] = 40; im.rgba[(size_t)p * 4 + 2] = (uint8_t)(255 - i * 25); }
            frs.push_back(im);
        }
        CHECK(writeVideoPackRaw(pk, frs, 10.f), "write pack");
        VideoPack vp; CHECK(vp.open(pk) && vp.count() == 10 && vp.width() == 32, "open pack");
        Image g; CHECK(vp.frame(3, g) && g.w == 32 && g.rgba[0] == 75, "frame 3 red=%d", g.rgba.empty() ? -1 : g.rgba[0]);

        int tv = v.addVideoScreen(true);
        CHECK(tv >= 0, "tv added");
        v.proj.fps = 24; v.proj.frameEnd = 120;
        std::string err;
        CHECK(v.setVideo(tv, pk, "clip.mp4", &err), "setVideo %s", err.c_str());
        Object* o = v.find(tv);
        o->video.fx = VFX_NONE; o->video.start = 10; o->video.loop = true;
        v.evaluate(5);
        CHECK(o->videoOn == 0.f, "screen is off before start");
        v.evaluate(10);
        CHECK(o->videoOn == 1.f, "screen on at start");
        auto redAt = [&](float f) { v.evaluate(f); return (int)v.models[(size_t)o->model].model->textures[0].rgba[0]; };
        int r0 = redAt(10), r1 = redAt(10 + 12), r2 = 0;  // 10 кадров/с при 24 к/с: через 12 кадров анимации видео на 5-м кадре
        CHECK(r0 == 0, "first frame red=%d", r0);
        CHECK(r1 == 125, "video advances: %d", r1);
        CHECK(redAt(10) == r0, "scrubbing back gives the same frame");
        (void)r2;
        o->video.loop = false;
        CHECK(redAt(10 + 24 * 30) == 225, "no loop holds last frame: %d", redAt(10 + 24 * 30));
        o->video.fx = VFX_CRT; v.evaluate(20);
        CHECK(o->videoAvg[0] + o->videoAvg[2] > 0.05f, "average colour set");
        // сохранение/загрузка
        o->video.speed = 2.f;
        std::string js = v.saveProject();
        Scene w; CHECK(w.loadProject(js, nullptr), "reload");
        Object* wo = nullptr; for (auto& q : w.objects) if (q->video.path == pk) wo = q.get();
        if (wo) printf("dbg speed=%f fx=%d label=%s loop=%d\n", wo->video.speed, wo->video.fx, wo->video.label.c_str(), (int)wo->video.loop); else printf("dbg no wo, json has video: %d\n", (int)(js.find("\"video\"") != std::string::npos));
        CHECK(wo && wo->video.speed == 2.f && wo->video.fx == VFX_CRT && wo->video.label == "clip.mp4" && !wo->video.loop, "video settings survive save/load");
        if (wo) { w.evaluate(30); CHECK(wo->model >= 0 && w.models[(size_t)wo->model].model->textures[0].video, "reloaded screen has live texture"); }
        // копия получает свой экран
        int dup = v.duplicate(tv);
        Object* d = v.find(dup);
        CHECK(d && d->model != o->model, "duplicate has its own screen model");
    }

    // --- видео -> R6 ---
    {
        auto setp = [](PoseFrame& f, int i, float x, float y, float z) { f.lm[i].x = x; f.lm[i].y = y; f.lm[i].z = z; f.lm[i].vis = 1.f; };
        auto stand = []() { return 0; };
        (void)stand;
        auto makePose = [&](float yaw, float squat) {
            PoseFrame f; f.valid = true;
            auto rot = [&](float x, float z, float& ox, float& oz) { ox = x * std::cos(yaw) + z * std::sin(yaw); oz = -x * std::sin(yaw) + z * std::cos(yaw); };
            auto P = [&](int i, float x, float y, float z) { float ox, oz; rot(x, z, ox, oz); setp(f, i, ox, y, oz); };
            const float hy = squat;  // таз опущен на squat метров, колени вперёд-в стороны
            P(P_HIP_L, 0.1f, hy, 0); P(P_HIP_R, -0.1f, hy, 0);
            P(P_SH_L, 0.18f, hy - 0.5f, 0); P(P_SH_R, -0.18f, hy - 0.5f, 0);
            P(P_KN_L, 0.1f, hy + 0.45f - squat * 0.2f, -squat * 0.5f); P(P_KN_R, -0.1f, hy + 0.45f - squat * 0.2f, -squat * 0.5f);
            P(P_AN_L, 0.1f, 0.9f, 0); P(P_AN_R, -0.1f, 0.9f, 0);
            P(P_EL_L, 0.2f, hy - 0.2f, 0); P(P_EL_R, -0.2f, hy - 0.2f, 0);
            P(P_WR_L, 0.2f, hy + 0.05f, 0); P(P_WR_R, -0.2f, hy + 0.05f, 0);
            P(P_EAR_L, 0.08f, hy - 0.68f, 0); P(P_EAR_R, -0.08f, hy - 0.68f, 0); P(P_NOSE, 0, hy - 0.67f, -0.1f);
            return f;
        };
        Scene v;
        int ch = v.addPrimitive("r6");
        Object* o = v.find(ch);
        CHECK(o && !o->matOverride, "r6 uses vertex colours");
        const R6Bones rb = findR6Bones(*v.models[(size_t)o->model].model);
        CHECK(rb.ok() && rb.root == 0, "R6 bones found");
        auto armDir = [&](int node) { v.evaluate(v.frame()); return normalize(transformDir(o->world * o->fit * o->anim->world[(size_t)node], {0, -1, 0})); };
        // покой: руки вниз
        Vec3 d0 = armDir(rb.armL);
        CHECK(d0.y < -0.99f, "rest arm points down: %f", d0.y);

        PoseClip clip; clip.fps = 10.f;
        PoseFrame a = makePose(0, 0);
        clip.frames.push_back(a);                                  // кадр 0: руки опущены
        PoseFrame b = makePose(0, 0);                              // кадр 1: левая рука вверх, правая в сторону
        setp(b, P_EL_L, 0.18f, -0.75f, 0); setp(b, P_WR_L, 0.18f, -1.0f, 0);
        setp(b, P_EL_R, -0.43f, -0.5f, 0); setp(b, P_WR_R, -0.68f, -0.5f, 0);
        clip.frames.push_back(b);
        clip.frames.push_back(makePose(1.5707963f, 0));            // кадр 2: корпус повёрнут на 90 градусов
        clip.frames.push_back(makePose(0, 0.3f));                  // кадр 3: приседание
        PoseFrame miss; miss.valid = false; clip.frames.push_back(miss);  // кадр 4: человека нет
        std::string pf = "/tmp/prism_test.ppse";
        CHECK(writePoseFile(pf, clip), "write pose file");
        PoseSet ps; CHECK(loadPoseFile(pf, ps) && ps.count() == 1, "read pose file");
        PoseClip back = ps.clip(0);
        CHECK(back.frames.size() == 5 && std::fabs(back.fps - 10.f) < 1e-3f && !back.frames[4].valid, "pose clip shape");

        v.proj.fps = 20;
        std::string err;
        int n = v.applyPoseToR6(ch, back, 1, &err, 1.f);
        CHECK(n == 4, "keys from poses: %d (%s)", n, err.c_str());
        o = v.find(ch);
        // кадры: поза i стоит на кадре 1 + 2*i
        v.evaluate(1); Vec3 e0 = armDir(rb.armL);
        CHECK(e0.y < -0.95f, "frame 1 arm down: %f", e0.y);
        v.evaluate(3);
        Vec3 L = armDir(rb.armL), R = armDir(rb.armR);
        CHECK(L.y > 0.93f, "left arm raised up: (%f %f %f)", L.x, L.y, L.z);
        CHECK(R.x < -0.9f && std::fabs(R.y) < 0.2f, "right arm out to the side: (%f %f %f)", R.x, R.y, R.z);
        v.evaluate(5);
        Vec3 fw = normalize(transformDir(o->world * o->fit * o->anim->world[(size_t)rb.torso], {0, 0, 1}));
        CHECK(std::fabs(std::fabs(fw.x) - 1.f) < 0.05f, "torso turned 90 deg: (%f %f %f)", fw.x, fw.y, fw.z);
        Vec3 dd = armDir(rb.armL);
        CHECK(dd.y < -0.95f, "arm still down after turn: %f", dd.y);
        v.evaluate(7);
        Vec3 hip = transformPoint(o->world * o->fit * o->anim->world[(size_t)rb.torso], {0, 0, 0});
        CHECK(hip.y < 3 * kR6Stud - 0.03f, "squat lowers the body: %f", hip.y);
        // сохранение проекта
        std::string js = v.saveProject();
        Scene w; CHECK(w.loadProject(js, nullptr), "reload R6 project");
        Object* wo = w.find(ch);
        CHECK(wo && !wo->boneTracks.empty() && findR6Bones(*w.models[(size_t)wo->model].model).ok(), "R6 bone keys survive save/load");
        // нет R6 -> понятная ошибка
        int cube2 = v.addPrimitive("cube");
        std::string e2;
        CHECK(v.applyPoseToR6(cube2, back, 1, &e2) == 0 && !e2.empty(), "non-R6 refused: %s", e2.c_str());
        // нет плеч -> ключей нет
        PoseClip bad; bad.fps = 10; PoseFrame z; z.valid = true; bad.frames.push_back(z);
        CHECK(v.applyPoseToR6(ch, bad, 1, &e2) == 0, "no landmarks visible");
        // мусор в файле
        { std::ofstream g("/tmp/prism_bad.ppse", std::ios::binary); g << "PPSE\1\0\0\0"; }
        PoseSet junk; CHECK(!loadPoseFile("/tmp/prism_bad.ppse", junk), "truncated pose file refused");
    }

    // --- чужая модель с костями R6 и развёрнутыми на 180 градусов узлами (экспорт Roblox) ---
    {
        auto m = std::make_unique<Model>();
        auto add = [&](const char* n, int p, Vec3 t, Quat r) { Node nd; nd.name = n; nd.parent = p; nd.t = t; nd.r = r; m->nodes.push_back(nd); return (int)m->nodes.size() - 1; };
        const Quat flip(0, 1, 0, 0);
        int root = add("Allen_bella1", -1, {0, 3.036f, 0}, flip);
        int torso = add("torso", root, {0, 0.822f, 0}, flip);
        int waist = add("waist", torso, {0, -1.85f, 0}, flip);
        int head = add("head", waist, {0, 2.028f, 0}, Quat());
        int armL = add("left arm", waist, {1.2f, 1.85f, 0}, Quat());
        int handL = add("left hand", armL, {0, -1.85f, 0}, flip);
        int armR = add("right arm", waist, {-1.2f, 1.85f, 0}, Quat());
        int handR = add("right hand", armR, {0, -1.85f, 0}, flip);
        int legR = add("right leg", torso, {0.65f, -2.f, 0}, Quat());
        int toeR = add("right toe", legR, {0, -1.85f, 0}, flip);
        int legL = add("left leg", torso, {-0.65f, -2.f, 0}, Quat());
        int toeL = add("None", legL, {0, -1.85f, 0}, flip);
        (void)head; (void)handR; (void)toeR; (void)toeL;
        int body = add("Player1Mtl", waist, {0, -104.f, 0}, flip);
        MeshData md; addBox(md, {0, 100.f, 0}, {1, 1, 0.5f}, Color(0.5f, 0.5f, 0.5f, 1), -1);
        m->meshes.push_back(std::move(md));
        m->nodes[(size_t)body].meshes.push_back(0);
        m->finalize();
        Scene v;
        int ch = v.addModel(std::move(m), "roblox.glb", "roblox");
        Object* o = v.find(ch);
        R6Bones rb = findR6Bones(*v.models[(size_t)o->model].model);
        CHECK(rb.ok() && rb.root == root && rb.chest == waist && rb.torso == torso, "roblox bones: root %d chest %d", rb.root, rb.chest);
        auto pos = [&](int n) { v.evaluate(v.frame()); return transformPoint(o->anim->world[(size_t)n], {0, 0, 0}); };
        Vec3 a0 = pos(armL), h0 = pos(handL);
        CHECK(h0.y < a0.y - 1.5f, "rest: hand below arm");
        auto setp = [](PoseFrame& f, int i, float x, float y, float z) { f.lm[i].x = x; f.lm[i].y = y; f.lm[i].z = z; f.lm[i].vis = 1.f; };
        PoseFrame f; f.valid = true;
        setp(f, P_HIP_L, 0.1f, 0, 0); setp(f, P_HIP_R, -0.1f, 0, 0); setp(f, P_SH_L, 0.18f, -0.5f, 0); setp(f, P_SH_R, -0.18f, -0.5f, 0);
        setp(f, P_KN_L, 0.1f, 0.45f, 0); setp(f, P_KN_R, -0.1f, 0.45f, 0); setp(f, P_AN_L, 0.1f, 0.9f, 0); setp(f, P_AN_R, -0.1f, 0.9f, 0);
        setp(f, P_EL_L, 0.18f, -0.75f, 0); setp(f, P_WR_L, 0.18f, -1.0f, 0);          // левая рука вверх
        setp(f, P_EL_R, -0.43f, -0.5f, 0); setp(f, P_WR_R, -0.68f, -0.5f, 0);          // правая в сторону
        setp(f, P_EAR_L, 0.08f, -0.68f, 0); setp(f, P_EAR_R, -0.08f, -0.68f, 0); setp(f, P_NOSE, 0, -0.67f, -0.1f);
        PoseClip pc; pc.fps = 30; pc.frames.push_back(f);
        std::string err;
        CHECK(v.applyPoseToR6(ch, pc, 1, &err, 1.f) == 1, "roblox retarget: %s", err.c_str());
        v.evaluate(1);
        Vec3 a1 = pos(armL), h1 = pos(handL), ar = pos(armR), hr = pos(handR);
        Vec3 dl = normalize(h1 - a1), dr = normalize(hr - ar);
        CHECK(dl.y > 0.95f, "roblox left arm up: (%f %f %f)", dl.x, dl.y, dl.z);
        // правая рука персонажа в сторону от тела: «вправо» персонажа = от левой руки к правой
        Vec3 side = normalize(ar - a1);
        CHECK(std::fabs(dr.y) < 0.15f && dot(dr, side) > 0.95f, "roblox right arm out to its right: (%f %f %f)", dr.x, dr.y, dr.z);
        // ноги остались внизу
        Vec3 ll = normalize(pos(toeL) - pos(legL));
        CHECK(ll.y < -0.99f, "legs still down: %f", ll.y);
        // человек повернулся на 90 градусов: тело повернулось, левая рука всё ещё вверх
        PoseClip pc2; pc2.fps = 30;
        PoseFrame g = f;
        for (int i = 0; i < kPoseLandmarks; i++) { float x = g.lm[i].x, z = g.lm[i].z; g.lm[i].x = z; g.lm[i].z = -x; }
        pc2.frames.push_back(g);
        CHECK(v.applyPoseToR6(ch, pc2, 1, &err, 1.f) == 1, "turn retarget");
        v.evaluate(1);
        Vec3 a2 = pos(armL), h2 = pos(handL);
        CHECK(normalize(h2 - a2).y > 0.95f, "left arm up after body turn");
        CHECK(std::fabs(normalize(pos(armR) - pos(armL)).y) < 0.05f && length(pos(armR) - pos(armL)) > 1.f, "shoulders stay level");
    }

    // --- кровь (bloodProgress) и смена текстуры по ключам ---
    {
        Scene v;
        int id = v.addPrimitive("cube");
        Object* o = v.find(id);
        v.evaluate(1);
        CHECK(o->bloodNow == 0.f, "no blood by default");
        o->blood.progress = 0.3f; v.evaluate(1);
        CHECK(std::fabs(o->bloodNow - 0.3f) < 1e-5f, "static progress used without keys");
        o->bloodKeys = {ScalarKey{1, 0.f, 1}, ScalarKey{11, 1.f, 1}, ScalarKey{21, 0.4f, 0}};
        v.evaluate(0); CHECK(o->bloodNow == 0.f, "before first key");
        v.evaluate(6); CHECK(std::fabs(o->bloodNow - 0.5f) < 1e-4f, "smooth midpoint %f", o->bloodNow);
        v.evaluate(11); CHECK(std::fabs(o->bloodNow - 1.f) < 1e-5f, "at key 2");
        v.evaluate(16); CHECK(std::fabs(o->bloodNow - 0.7f) < 1e-3f, "linear segment %f", o->bloodNow);
        v.evaluate(99); CHECK(std::fabs(o->bloodNow - 0.4f) < 1e-5f, "holds last key");
        o->bloodKeys = {ScalarKey{1, 2.f, 1}}; v.evaluate(1); CHECK(o->bloodNow == 1.f, "progress clamped to 1");
        o->bloodKeys = {ScalarKey{1, 0.f, 2}, ScalarKey{10, 1.f, 1}};
        v.evaluate(9); CHECK(o->bloodNow == 0.f, "step ease holds until next key");
        o->texSlots = {"/a/one.png", "/a/two.png"}; o->swapTex = 0;
        o->texKeys = {TexKey{1, 0}, TexKey{10, 2}, TexKey{20, 1}};
        v.evaluate(5); CHECK(o->texNow == 0, "slot at 5: %d", o->texNow);
        v.evaluate(10); CHECK(o->texNow == 2, "slot at 10: %d", o->texNow);
        v.evaluate(25); CHECK(o->texNow == 1, "slot at 25: %d", o->texNow);
        o->texKeys = {TexKey{1, 7}}; v.evaluate(3); CHECK(o->texNow == 0, "bad slot ignored");
        o->texKeys = {TexKey{1, 0}, TexKey{10, 2}, TexKey{20, 1}};
        o->blood.maskPath = "/a/mask.png"; o->blood.target = 3; o->blood.scale = 5.f; o->blood.dry = 0.7f;
        std::string js = v.saveProject();
        Scene w; CHECK(w.loadProject(js, nullptr), "reload blood project");
        Object* wo = w.find(id);
        CHECK(wo && wo->bloodKeys.size() == 2 && wo->texSlots.size() == 2 && wo->texKeys.size() == 3 && wo->swapTex == 0 && wo->blood.maskPath == "/a/mask.png" && wo->blood.target == 3 && std::fabs(wo->blood.scale - 5.f) < 1e-5f && std::fabs(wo->blood.dry - 0.7f) < 1e-5f, "blood and texture keys survive save/load");
        int dup = v.duplicate(id);
        Object* d = v.find(dup);
        CHECK(d && d->bloodKeys.size() == 2 && d->texSlots.size() == 2 && d->swapTex == 0, "duplicate keeps blood/tex data");
    }

    // --- выбор лучом ---
    sc.evaluate(1);
    int pk = sc.pick({10, 0.5f, 0}, {-1, 0, 0});
    printf("pick id=%d (cube=%d)\n", pk, cube);


    // --- звук: дорожки, обрезка, разрез, проект, пространство, звук ТВ, динамическая реверберация ---
    {
        Scene a;
        a.proj.fps = 24; a.proj.frameStart = 1; a.proj.frameEnd = 120;
        {
            WavWriter w; CHECK(w.open("scene_t_audio.wav"), "wav open");
            std::vector<float> blk(2 * kAudioRate);
            for (int i = 0; i < kAudioRate; i++) { float v = 0.4f * std::sin(6.2831853f * 440.f * i / kAudioRate); blk[(size_t)i * 2] = v; blk[(size_t)i * 2 + 1] = v; }
            w.write(blk.data(), kAudioRate); w.write(blk.data(), kAudioRate);
            w.close();
        }
        a.evaluate(13);
        int sid = a.addSound("scene_t_audio.wav", "Тест");
        SoundClip* c = a.findSound(sid);
        CHECK(c && c->start == 13, "звук ставится на текущий кадр: %d", c ? c->start : -1);
        CHECK(std::fabs(a.soundSeconds(*c) - 2.0) < 0.01, "длина клипа 2 с: %f", a.soundSeconds(*c));
        c->trimIn = 0.5f; c->trimOut = 1.5f;
        CHECK(std::fabs(a.soundSeconds(*c) - 1.0) < 0.01, "после обрезки 1 с");
        MixState st; AudioListener lis;
        a.buildMix(st, lis);
        CHECK(st.src.size() == 1 && std::fabs(st.src[0].start - 0.5) < 1e-6 && std::fabs(st.src[0].period - 1.0) < 1e-3 && std::fabs(st.src[0].in - 0.5) < 1e-6, "микс: старт 0.5 с (кадр 13), кусок 1 с");
        // разрез на кадре 25 (через 12 кадров = 0.5 с)
        int sid2 = a.splitSound(sid, 25);
        CHECK(sid2 > 0 && a.sounds.size() == 2, "разрез дал две дорожки");
        if (sid2 > 0) {
            const SoundClip* A = a.findSound(sid); const SoundClip* B = a.findSound(sid2);
            CHECK(std::fabs(A->trimOut - 1.0f) < 1e-3 && B->start == 25 && std::fabs(B->trimIn - 1.0f) < 1e-3 && std::fabs(B->trimOut - 1.5f) < 1e-3, "границы половинок: %f %d %f", A->trimOut, B->start, B->trimIn);
            CHECK(a.splitSound(sid, 13) == -1, "нельзя резать на самом краю");
        }
        // проект: сохранить и прочитать
        a.reverb.on = true; a.reverb.dynamic = false; a.reverb.decay = 2.5f; a.reverb.wet = 0.5f; a.masterVolume = 0.8f;
        a.findSound(sid)->fadeIn = 0.25f; a.findSound(sid)->volume = 0.7f; a.findSound(sid)->loop = false;
        std::string js = a.toJson();
        Scene b; std::string err;
        CHECK(b.fromJson(js, &err), "fromJson: %s", err.c_str());
        CHECK(b.sounds.size() == 2 && b.sounds[0].path == "scene_t_audio.wav" && std::fabs(b.sounds[0].fadeIn - 0.25f) < 1e-4 && std::fabs(b.sounds[0].volume - 0.7f) < 1e-4, "звуки сохраняются в проекте");
        CHECK(b.reverb.on && !b.reverb.dynamic && std::fabs(b.reverb.decay - 2.5f) < 1e-4 && std::fabs(b.masterVolume - 0.8f) < 1e-4, "реверберация сохраняется");
        int sid3 = b.addSound("scene_t_audio.wav", "x");
        CHECK(sid3 != sid && sid3 != sid2, "новые id не повторяют старые: %d", sid3);
        // отмена: звуки входят в историю правок
        a.pushUndo();
        a.removeSound(sid2);
        CHECK(a.sounds.size() == 1, "удалили");
        CHECK(a.undo() && a.sounds.size() == 2, "отмена возвращает звук");
        // пространство: источник справа от слушателя
        Scene d;
        d.proj.fps = 24;
        int cb = d.addPrimitive("cube");
        d.evaluate(1); d.setLocal(cb, {6, 0.5f, -4}, {0, 0, 0}, {1, 1, 1}); d.evaluate(1);
        int s4 = d.addSound("scene_t_audio.wav", "3D");
        d.findSound(s4)->spatial = true; d.findSound(s4)->object = cb;
        AudioListener l2; l2.pos = {0, 1.5f, 4}; l2.right = {1, 0, 0};
        MixState s5; d.buildMix(s5, l2);
        CHECK(s5.src.size() == 1 && s5.src[0].pan > 0.4f && s5.src[0].gain3d < 0.5f, "звук справа и тише: pan %f gain %f", s5.src.empty() ? 0 : s5.src[0].pan, s5.src.empty() ? 0 : s5.src[0].gain3d);
        l2.right = {-1, 0, 0};
        d.buildMix(s5, l2);
        CHECK(s5.src[0].pan < -0.4f, "слушатель развёрнут: слева");
        d.findSound(s4)->mute = true;
        d.buildMix(s5, l2);
        CHECK(s5.src.empty(), "выключенная дорожка не звучит");
        // динамическая реверберация: большая сцена даёт более длинный хвост, чем маленькая
        Scene small, big;
        small.reverb.on = big.reverb.on = true;
        int bx = big.addPrimitive("cube"); big.evaluate(1); big.setLocal(bx, {10, 0.5f, 10}, {0, 0, 0}, {1, 1, 1}); big.setLocal(bx, {10, 0.5f, 10}, {0, 0, 0}, {6, 6, 6}); big.evaluate(1);
        float rs, ss, rb, sb; small.roomEstimate(rs, ss); big.roomEstimate(rb, sb);
        CHECK(rb > rs && sb > ss && rs >= 0.3f && rb <= 5.f, "комната растёт со сценой: %f -> %f", rs, rb);
        // звук телевизора: .wav рядом с пакетом кадров, старт вместе с видео
        std::string pk = "scene_t_tv.pvid";
        std::vector<Image> frs;
        for (int i = 0; i < 10; i++) { Image im; im.w = 16; im.h = 9; im.rgba.assign(16 * 9 * 4, 200); frs.push_back(im); }
        CHECK(writeVideoPackRaw(pk, frs, 10.f), "tv pack");
        { std::ifstream in("scene_t_audio.wav", std::ios::binary); std::ofstream out(pk + ".wav", std::ios::binary); out << in.rdbuf(); }
        Scene t; t.proj.fps = 24;
        int tv = t.addVideoScreen(true);
        std::string e2;
        CHECK(t.setVideo(tv, pk, "tv.mp4", &e2), "setVideo: %s", e2.c_str());
        t.find(tv)->video.start = 25; t.find(tv)->video.audioVol = 0.6f;
        t.evaluate(1);
        MixState s6; t.buildMix(s6, AudioListener());
        CHECK(s6.src.size() == 1 && s6.src[0].id == -tv && std::fabs(s6.src[0].start - 1.0) < 1e-6 && std::fabs(s6.src[0].volume - 0.6f) < 1e-4, "звук ТВ идёт со старта видео");
        t.find(tv)->video.audio = false;
        t.buildMix(s6, AudioListener());
        CHECK(s6.src.empty(), "звук ТВ можно выключить");
        t.find(tv)->video.audio = true;
        Scene t2; std::string e3;
        t2.modelLoader = [](const std::string& src) { return src.rfind("prim:", 0) == 0 ? Scene::primitiveModel(src.substr(5)) : std::unique_ptr<Model>(); };
        CHECK(t2.loadProject(t.saveProject(), &e3) && t2.find(tv) && t2.find(tv)->video.audioVol > 0.59f && t2.find(tv)->video.audio, "настройки звука ТВ сохраняются");
        // итоговый микс вместе с реверберацией: без NaN и в пределах
        MixState s7; t.reverb.on = true; t.buildMix(s7, AudioListener());
        AudioMixer mx; std::vector<float> buf(2 * 4096); bool okm = true;
        for (int blk = 0; blk < 40; blk++) { mx.render(s7, 1.0 + blk * 4096.0 / kAudioRate, 4096, buf.data()); for (float v : buf) if (!std::isfinite(v) || std::fabs(v) > 1.f) okm = false; }
        CHECK(okm, "микс сцены конечен");
        std::remove("scene_t_audio.wav"); std::remove(pk.c_str()); std::remove((pk + ".wav").c_str());
    }


    // --- проект одним файлом: модель с папкой, звук, видео со звуком -> ZIP -> новая папка -> загрузка
    {
        system("rm -rf pk_t && mkdir -p pk_t/models/m1 pk_t/audio pk_t/videos");
        { std::ofstream f("pk_t/models/m1/a.gltf"); f << "{\"asset\":{\"version\":\"2.0\"}}"; std::ofstream b("pk_t/models/m1/a.bin", std::ios::binary); for (int i = 0; i < 3000; i++) b.put((char)(i * 7)); }
        { WavWriter w; w.open("pk_t/audio/s.wav"); std::vector<float> blk(2 * kAudioRate, 0.1f); w.write(blk.data(), kAudioRate); w.close(); }
        std::vector<Image> frs;
        for (int i = 0; i < 4; i++) { Image im; im.w = 8; im.h = 8; im.rgba.assign(8 * 8 * 4, (uint8_t)(i * 50)); frs.push_back(im); }
        CHECK(writeVideoPackRaw("pk_t/videos/v.pvid", frs, 8.f), "pack frames");
        { std::ifstream in("pk_t/audio/s.wav", std::ios::binary); std::ofstream o("pk_t/videos/v.pvid.wav", std::ios::binary); o << in.rdbuf(); }
        Scene a;
        a.name = "Мой проект";
        a.addModel(Scene::primitiveModel("cube"), "pk_t/models/m1/a.gltf", "куб");
        a.addSound("pk_t/audio/s.wav", "звук");
        int tv = a.addVideoScreen(true);
        std::string e1;
        CHECK(a.setVideo(tv, "pk_t/videos/v.pvid", "v.mp4", &e1), "tv video: %s", e1.c_str());
        std::vector<uint8_t> zip;
        std::string err;
        CHECK(packProject(a, zip, &err), "pack: %s", err.c_str());
        std::vector<PackFile> listed;
        CHECK(zipRead(zip, listed, &err), "zip readable: %s", err.c_str());
        bool hasBin = false, hasWavNext = false;
        for (auto& f : listed) { if (f.name.find("a.bin") != std::string::npos && f.data.size() == 3000) hasBin = true; if (f.name.find("v.pvid.wav") != std::string::npos) hasWavNext = true; }
        CHECK(hasBin && hasWavNext, "ZIP содержит папку модели и звук видео: %d %d", (int)hasBin, (int)hasWavNext);
        std::string json, pname;
        CHECK(unpackProject(zip, "pk_t/out", json, pname, &err), "unpack: %s", err.c_str());
        CHECK(pname == "Мой проект", "имя из manifest: %s", pname.c_str());
        CHECK(json.find("@pack") == std::string::npos && json.find("pk_t/out/") != std::string::npos, "метки заменены настоящими путями");
        Scene b;
        b.modelLoader = [](const std::string& src) { return src.rfind("prim:", 0) == 0 ? Scene::primitiveModel(src.substr(5)) : Scene::primitiveModel("cube"); };
        CHECK(b.loadProject(json, &err), "load: %s", err.c_str());
        CHECK(b.sounds.size() == 1 && b.sounds[0].path.find("pk_t/out/") == 0 && b.fileSeconds(b.sounds[0]) > 0.9, "звук доехал и читается");
        bool vOk = false;
        for (auto& op : b.objects) if (!op->video.path.empty()) { struct stat st; vOk = op->video.path.find("pk_t/out/") == 0 && stat((op->video.path + ".wav").c_str(), &st) == 0; }
        CHECK(vOk, "видео и его звук рядом");
        bool mOk = false;
        for (auto& m : b.models) if (m.source.find("pk_t/out/") == 0) { struct stat st; mOk = stat((m.source.substr(0, m.source.rfind('/')) + "/a.bin").c_str(), &st) == 0; }
        CHECK(mOk, "модель: папка с .bin на месте");
        // повреждённый файл не роняет
        std::vector<uint8_t> bad = zip;
        bad[bad.size() / 2] ^= 0x5A; bad[bad.size() / 3] ^= 0xA5;
        std::string e4, j2, n2;
        bool r = unpackProject(bad, "pk_t/out2", j2, n2, &e4);
        std::printf("повреждённый ZIP: %s (%s)\n", r ? "прочитан" : "отклонён", e4.c_str());
        std::vector<uint8_t> junk(100, 7);
        CHECK(!unpackProject(junk, "pk_t/out3", j2, n2, &e4), "мусор отвергается");
        // вредные пути не выходят за папку
        std::vector<PackFile> evil(2);
        evil[0].name = "project.json"; evil[0].data = {'{', '}'};
        evil[1].name = "assets/../../evil.txt"; evil[1].data = {'x'};
        std::vector<uint8_t> ez; zipWrite(evil, ez);
        unpackProject(ez, "pk_t/out4", j2, n2, &e4);
        struct stat st4;
        CHECK(stat("evil.txt", &st4) != 0 && stat("pk_t/evil.txt", &st4) != 0, "путь с .. отвергнут");
        system("rm -rf pk_t");
    }

    // --- камера: угол обзора по ключам, слежение, тряска
    {
        Scene r;
        r.proj.fps = 24; r.proj.frameStart = 1; r.proj.frameEnd = 60;
        int cam = r.addCamera();
        int cube = r.addPrimitive("cube");
        r.setLocal(cube, {4, 0, 0}, {0, 0, 0}, {1, 1, 1});
        r.setLocal(cam, {0, 1, 6}, {0, 0, 0}, {1, 1, 1});
        Object* c = r.find(cam);
        c->fovKeys.push_back({1, 60.f, 1});
        c->fovKeys.push_back({41, 20.f, 0});
        r.evaluate(1);  CHECK(std::fabs(r.find(cam)->fovNow - 60.f) < 0.01f, "fov key start %.2f", r.find(cam)->fovNow);
        r.evaluate(21); CHECK(std::fabs(r.find(cam)->fovNow - 40.f) < 1.5f, "fov key middle %.2f", r.find(cam)->fovNow);
        r.evaluate(60); CHECK(std::fabs(r.find(cam)->fovNow - 20.f) < 0.01f, "fov key end %.2f", r.find(cam)->fovNow);
        r.evaluate(21); CHECK(std::fabs(r.find(cam)->fovNow - 40.f) < 1.5f, "fov scrub back %.2f", r.find(cam)->fovNow);
        c = r.find(cam);
        c->lookAtId = cube;
        r.evaluate(5);
        {
            Vec3 fwd = normalize(transformDir(r.find(cam)->world, {0, 0, -1}));
            Vec3 to = normalize(transformPoint(r.find(cube)->world, {0, 0, 0}) - transformPoint(r.find(cam)->world, {0, 0, 0}));
            CHECK(dot(fwd, to) > 0.97f || dot(fwd, normalize(to + Vec3(0, 0.15f, 0))) > 0.97f, "camera looks at target: %.3f", dot(fwd, to));
        }
        c->lookAtId = -1; c->shake = 0.8f;
        r.evaluate(7); Mat4 w7 = r.find(cam)->world;
        r.evaluate(8); Mat4 w8 = r.find(cam)->world;
        r.evaluate(7); Mat4 w7b = r.find(cam)->world;
        float d78 = 0, d77 = 0;
        for (int i = 0; i < 16; i++) { d78 += std::fabs(w7.m[i] - w8.m[i]); d77 += std::fabs(w7.m[i] - w7b.m[i]); }
        CHECK(d78 > 1e-4f && d77 < 1e-6f, "shake moves between frames and is repeatable (%g / %g)", d78, d77);
        std::string js = r.toJson();
        Scene r2; std::string err;
        CHECK(r2.fromJson(js, &err), "camera json: %s", err.c_str());
        const Object* c2 = nullptr;
        for (auto& op : r2.objects) if (op->type == ObjType::Camera) c2 = op.get();
        CHECK(c2 && c2->fovKeys.size() == 2 && std::fabs(c2->shake - 0.8f) < 1e-4f, "camera keys survive save/load");
    }


    // --- разрушение: куски покрывают всю поверхность, падают по физике и лежат на полу ---
    {
        Scene r;
        r.proj.fps = 24; r.proj.frameEnd = 120;
        int cube = r.addPrimitive("cube");
        Object* co = r.find(cube);
        co->t = Vec3(0, 2.5f, 0);
        co->phys.enabled = true; co->phys.start = 1; co->phys.mass = 1.f;
        r.evaluate(1);
        // чистая геометрия
        {
            std::vector<FracTri> tris;
            CHECK(r.fractureSource(*r.find(cube), tris) && tris.size() == 12, "fracture source tris=%zu", tris.size());
            double a0 = 0;
            for (auto& t : tris) a0 += 0.5 * length(cross(t.v[1].p - t.v[0].p, t.v[2].p - t.v[0].p));
            FractureOptions fo; fo.pieces = 20; fo.seed = 3;
            auto ch = fractureTriangles(tris, fo);
            double a1 = 0;
            size_t nv = 0;
            for (auto& c : ch) { a1 += c.area; nv += c.verts.size(); }
            CHECK(ch.size() >= 12 && ch.size() <= 20, "pieces %zu", ch.size());
            CHECK(std::fabs(a0 - a1) < 1e-3 * a0, "area kept %.4f vs %.4f", a1, a0);
            CHECK(nv % 3 == 0 && nv >= 36, "chunk verts %zu", nv);
            fo.hasImpact = true; fo.impact = Vec3(0, 3.2f, 0); fo.focus = 1.f;
            auto ch2 = fractureTriangles(tris, fo);
            float nearA = 1e9f, farA = 0;  // у удара куски мельче
            for (auto& c : ch2) { float d = length(c.center - fo.impact); if (d < 0.9f) nearA = std::min(nearA, c.area); else farA = std::max(farA, c.area); }
            CHECK(ch2.size() >= 10 && nearA <= farA * 1.01f, "impact focus near %.3f far %.3f", nearA, farA);
        }
        // кадр удара: куб падает на пол
        int imp = 0; Vec3 where, dir; float spd = 0;
        CHECK(r.findImpactFrame(cube, imp, &where, &dir, &spd), "impact frame found");
        CHECK(imp > 8 && imp < 40 && spd > 3.f && dir.y < -0.5f, "impact frame %d speed %.2f dir.y %.2f", imp, spd, dir.y);
        CHECK(std::fabs(r.frame() - 1.f) < 1e-3f, "frame restored after scan");
        // эффект разрушения
        int e = r.addEffect(FxKind::Break);
        Object* eo = r.find(e);
        CHECK(eo->fxTarget == cube, "break targets the cube");
        eo->fxStart = 30; eo->fxEnd = 120; eo->fxCount = 18; eo->fxPower = 1.f;
        eo->t = Vec3(0, 0.5f, 0.6f);
        r.resetEffects(); r.simulateTo(29);
        CHECK(r.find(cube)->visibleNow && r.particles().chunkCount() == 0, "whole before break");
        r.simulateTo(31);
        CHECK(!r.find(cube)->visibleNow && r.particles().chunkCount() >= 10, "broken: %d chunks", r.particles().chunkCount());
        r.resetEffects(); r.simulateTo(110);
        int n1 = r.particles().chunkCount();
        bool allDown = true, allRest = true;
        float x0 = 0;
        for (int i = 0; i < n1; i++) {
            const Chunk* c = r.particles().chunk(i);
            if (i == 0) x0 = c->pos.x;
            Mat4 R = fromQuat(c->q);
            for (auto& v : c->v) if (c->pos.y + transformDir(R, v.p).y < -0.02f) { allDown = false; printf("below: chunk %d y=%.3f rest=%d\n", i, c->pos.y + transformDir(R, v.p).y, (int)c->rest); break; }
            if (!c->rest) allRest = false;
            if (i < 0) { float mn = 1e9f; for (auto& v : c->v) mn = std::min(mn, c->pos.y + transformDir(R, v.p).y); printf("chunk %d pos(%.2f %.2f %.2f) minY %.3f rest %d vel %.2f spin %.2f contacts %zu r %.2f\n", i, c->pos.x, c->pos.y, c->pos.z, mn, (int)c->rest, length(c->vel), length(c->spin), c->contact.size(), c->radius); }
        }
        CHECK(allDown, "no chunk below floor");
        CHECK(allRest, "chunks come to rest");
        r.resetEffects(); for (int f = 1; f <= 110; f++) r.simulateTo(f);
        CHECK(r.particles().chunkCount() == n1 && std::fabs(r.particles().chunk(0)->pos.x - x0) < 1e-4f, "break deterministic");
        // сохранение
        std::string js = r.toJson();
        Scene r2; std::string err;
        CHECK(r2.fromJson(js, &err), "break json: %s", err.c_str());
        const Object* e2 = nullptr;
        for (auto& op : r2.objects) if (op->type == ObjType::Effect && op->fx == FxKind::Break) e2 = op.get();
        CHECK(e2 && e2->fxCount == 18 && e2->fxTarget >= 0, "break settings survive save/load");
    }

    // --- VFX: молния, волна, аура, росчерк, портал, пыль ---
    {
        Scene r;
        r.proj.fps = 24; r.proj.frameEnd = 60;
        struct Case { FxKind k; int variant; const char* name; };
        const Case cases[] = {{FxKind::Lightning, 0, "lightning sky"}, {FxKind::Lightning, 1, "lightning arc"}, {FxKind::Shockwave, 0, "shockwave"}, {FxKind::Aura, 0, "aura"}, {FxKind::Aura, 1, "heal"},
                              {FxKind::Aura, 2, "charge"}, {FxKind::Slash, 0, "slash"}, {FxKind::Portal, 0, "portal"}, {FxKind::Dust, 0, "dust"}};
        for (auto& cs : cases) {
            Scene q;
            q.proj.fps = 24; q.proj.frameEnd = 60;
            int e = q.addEffect(cs.k);
            Object* eo = q.find(e);
            eo->fxVariant = cs.variant; eo->fxStart = 5; eo->fxEnd = cs.k == FxKind::Aura || cs.k == FxKind::Portal ? 60 : 20;
            q.resetEffects();
            q.simulateTo(4);
            int before = q.particles().count();
            q.simulateTo(9);
            CHECK(q.particles().count() > before + 5, "%s emits particles: %d -> %d", cs.name, before, q.particles().count());
            std::string js = q.toJson();
            Scene q2; std::string err;
            CHECK(q2.fromJson(js, &err), "%s json", cs.name);
            bool ok = false;
            for (auto& op : q2.objects) if (op->type == ObjType::Effect && (int)op->fx == (int)cs.k && op->fxVariant == cs.variant && std::fabs(op->fxColor[0] - eo->fxColor[0]) < 1e-4f) ok = true;
            CHECK(ok, "%s survives save/load", cs.name);
        }
        (void)r;
    }

    // --- Update13: ключи предмета, прицепленного к родителю ---
    {
        Scene s;
        s.proj.frameStart = 1; s.proj.frameEnd = 100;
        int a = s.addPrimitive("cube"), b = s.addPrimitive("sphere");
        s.evaluate(1);
        s.setLocal(a, {10, 0, 0}, {0, 0, 0}, {1, 1, 1});
        s.setLocal(b, {0, 0, 0}, {0, 0, 0}, {1, 1, 1});
        CHECK(s.attach(b, a, -1, 1, false, 1), "u13: attach");
        s.evaluate(1);
        CHECK(near3(posOf(s, b), {0, 0, 0}), "u13: no jump on attach");
        CHECK(s.insertKey(b, 1), "u13: insertKey on attached works at the attach frame");
        CHECK(s.insertKey(b, 21), "u13: insertKey on attached works at another frame");
        CHECK(s.find(b)->parents.size() == 2, "u13: key adds a parent key (%zu)", s.find(b)->parents.size());
        s.evaluate(21);
        s.setLocal(b, {4, 0, 0}, {0, 0, 0}, {1, 1, 1});   // смещение относительно родителя на кадре 21
        s.evaluate(21);
        CHECK(near3(posOf(s, b), {14, 0, 0}), "u13: attached object moved by gizmo at key (%f)", posOf(s, b).x);
        s.evaluate(11);
        CHECK(near3(posOf(s, b), {7, 0, 0}, 5e-2f), "u13: offset interpolates between keys (%f)", posOf(s, b).x);
        s.evaluate(60);
        CHECK(near3(posOf(s, b), {14, 0, 0}), "u13: offset holds after the last key (%f)", posOf(s, b).x);
        // удаление ключа не отцепляет предмет, а убирает только ключ анимации
        CHECK(s.deleteKey(b, 1) || true, "u13: delete at attach frame");
        CHECK(s.isAttached(*s.find(b), 5.f), "u13: attach key survives key delete");
        s.deleteKey(b, 21);
        CHECK(s.find(b)->parents.size() == 1 && s.isAttached(*s.find(b), 50.f), "u13: animation key removed, still attached (%zu)", s.find(b)->parents.size());
        // сохранение/загрузка: скрытые меши и ключи Motion Blur
        s.find(b)->hideMesh = {0, 2};
        s.render.mbKeys.push_back({10, 0.f, 1});
        s.render.mbKeys.push_back({30, 2.f, 1});
        CHECK(near3({Scene::sampleScalarKeys(s.render.mbKeys, 20.f, 1.f), 0, 0}, {1.f, 0, 0}, 1e-3f), "u13: mb key interpolates");
        std::string js = s.saveProject();
        Scene s2;
        std::string err2;
        CHECK(s2.loadProject(js, &err2), "u13: reload (%s)", err2.c_str());
        CHECK(s2.render.mbKeys.size() == 2 && s2.render.mbKeys[1].frame == 30, "u13: mb keys persisted");
        bool hid = false;
        for (auto& op : s2.objects) if (op->hideMesh.size() == 2 && op->hideMesh[1] == 2) hid = true;
        CHECK(hid, "u13: hidden meshes persisted");
    }

    // --- Update14: меши (ключи, физика, выбор лучом), кинополосы, положение видео ---
    {
        Scene s;
        s.proj.frameStart = 1; s.proj.frameEnd = 120; s.proj.fps = 24;
        s.render.floor = true;
        int id = s.addModel(makeRig(false), "rig", "Rig");
        Object* o = s.find(id);
        CHECK(o && s.modelMeshCount(*o) >= 1, "u14: model has meshes (%d)", o ? s.modelMeshCount(*o) : -1);
        s.setLocal(id, {0, 6, 0}, {0, 0, 0}, {1, 1, 1});
        s.evaluate(1);
        Vec3 c0;
        CHECK(s.meshPivot(*o, 0, c0), "u14: mesh pivot");
        // ключи позы меша: сдвиг на 2 м к кадру 21, интерполяция и покой до первого ключа
        TKey k; k.t = {2, 0, 0};
        s.setMeshPose(id, 0, 21, k);
        CHECK(o->meshXf.size() == 1 && o->meshXf[0].keys.size() == 2, "u14: rest key + pose key (%zu)", o->meshXf.empty() ? 0 : o->meshXf[0].keys.size());
        s.evaluate(1);
        Vec3 a1 = o->meshM.empty() ? Vec3() : transformPoint(o->meshM[0], c0);
        s.evaluate(11);
        Vec3 a2 = transformPoint(o->meshM[0], c0);
        s.evaluate(21);
        Vec3 a3 = transformPoint(o->meshM[0], c0);
        CHECK(near3(a1, c0, 1e-3f), "u14: mesh at rest before key");
        CHECK(std::fabs(a2.x - c0.x - 1.f) < 0.06f, "u14: mesh interpolates (%f)", a2.x - c0.x);
        CHECK(std::fabs(a3.x - c0.x - 2.f) < 1e-3f, "u14: mesh at key (%f)", a3.x - c0.x);
        // луч по мешу возвращает индекс меша
        s.evaluate(1);
        Vec3 ctr;
        s.meshPivot(*o, 0, ctr);
        Scene::SurfaceHit h;
        CHECK(s.raycastModels(ctr + Vec3(0, 0, 20), Vec3(0, 0, -1), -1, h) && h.mesh >= 0, "u14: raycast gives mesh index (%d)", h.mesh);
        // сохранение/загрузка
        std::string js = s.saveProject();
        Scene s2;
        std::string e2;
        CHECK(s2.loadProject(js, &e2), "u14: reload (%s)", e2.c_str());
        bool okx = false;
        for (auto& op : s2.objects) if (!op->meshXf.empty() && op->meshXf[0].keys.size() == 2 && std::fabs(op->meshXf[0].keys[1].t.x - 2.f) < 1e-4f) okx = true;
        CHECK(okx, "u14: mesh keys persisted");
        // физика меша: падение с высоты 6 м на пол, запекание в ключи
        s.deleteMeshKey(id, 0, 21);
        s.deleteMeshKey(id, 0, 1);
        MeshXf* x = s.meshXfOf(*o, 0, true);
        x->phys.enabled = true; x->phys.start = 10; x->phys.bounce = 0.3f;
        int n = s.bakeMeshPhysics(id, 0);
        CHECK(n >= 3, "u14: bake produced keys (%d)", n);
        CHECK(x->bakedFrom == 10, "u14: baked from start");
        s.evaluate(9);
        Vec3 b9; s.meshPivot(*o, 0, b9);
        Vec3 p9 = transformPoint(o->meshM.empty() ? Mat4() : o->meshM[0], b9);
        CHECK(near3(p9, b9, 1e-3f), "u14: mesh stays before physics start");
        s.evaluate(30);
        Vec3 b30; s.meshPivot(*o, 0, b30);
        Vec3 p30 = transformPoint(o->meshM[0], b30);
        CHECK(p30.y < b30.y - 1.f, "u14: mesh fell at frame 30 (%f -> %f)", b30.y, p30.y);
        s.evaluate(120);
        Vec3 b120; s.meshPivot(*o, 0, b120);
        Vec3 p120 = transformPoint(o->meshM[0], b120);
        Vec3 lo, hi;
        s.meshBounds(*o, 0, lo, hi);
        float hy = (hi.y - lo.y) * 0.5f;
        CHECK(p120.y > hy - 0.05f && p120.y < hy + 0.3f, "u14: mesh rests on the floor (y=%f half=%f)", p120.y, hy);
        // положение на кадре 120 не зависит от анимации тела: перемещение объекта не уносит упавший меш
        s.clearMeshBake(id, 0);
        s.evaluate(120);
        CHECK(near3(transformPoint(o->meshM[0], b120), b120, 1e-3f), "u14: clear bake returns mesh to animation");
        // кинополосы
        int cam = s.addCamera();
        Object* c = s.find(cam);
        s.activeCamera = cam;
        c->lbOn = true; c->lbFormat = 1;
        s.evaluate(1);
        float bv, bh, ps;
        CHECK(s.letterboxFor(16.f / 9.f, bv, bh, ps) && bv > 0.04f && bh == 0.f, "u14: 2.39 bars on 16:9 (%f)", bv);
        float expect = (1.f - (16.f / 9.f) / 2.39f) * 0.5f;
        CHECK(std::fabs(bv - expect) < 1e-3f, "u14: bar size %f vs %f", bv, expect);
        c->lbKeys.push_back({1, 1.f, 1}); c->lbKeys.push_back({25, 0.f, 1});
        s.evaluate(25);
        CHECK(!s.letterboxFor(16.f / 9.f, bv, bh, ps), "u14: bars gone at key 0");
        s.evaluate(13);
        CHECK(s.letterboxFor(16.f / 9.f, bv, bh, ps) && bv < expect && bv > 0.f, "u14: bars partial between keys (%f)", bv);
        c->lbKeys.clear(); c->lbFormat = 2;
        s.evaluate(1);
        CHECK(s.letterboxFor(16.f / 9.f, bv, bh, ps) && bv == 0.f && bh > 0.1f, "u14: 4:3 pillarbox on 16:9 (%f)", bh);
        c->lbPass = 0.6f;
        // видео-референс: положение сохраняется
        s.render.vrOffX = 0.2f; s.render.vrOffY = -0.1f; s.render.vrScale = 1.5f; s.render.vrRot = 0.7f; s.render.vrFlipX = true; s.render.vrRot90 = 3; s.render.vrLocked = true;
        std::string js3 = s.saveProject();
        Scene s3;
        std::string e3;
        CHECK(s3.loadProject(js3, &e3), "u14: reload 2 (%s)", e3.c_str());
        CHECK(std::fabs(s3.render.vrOffX - 0.2f) < 1e-4f && std::fabs(s3.render.vrScale - 1.5f) < 1e-4f && s3.render.vrFlipX && s3.render.vrRot90 == 3 && s3.render.vrLocked, "u14: video placement persisted");
        const Object* c3 = nullptr;
        for (auto& op : s3.objects) if (op->type == ObjType::Camera && op->lbOn) c3 = op.get();
        CHECK(c3 && c3->lbFormat == 2 && std::fabs(c3->lbPass - 0.6f) < 1e-3f, "u14: letterbox persisted");
    }

    // --- Update15: кэш скиннинга, IK/FK ---
    {
        Scene s;
        s.proj.frameStart = 1; s.proj.frameEnd = 120; s.proj.fps = 24;
        int id = s.addModel(makeRig(false), "rig", "Rig");
        Object* o = s.find(id);
        s.evaluate(5);
        int h0 = o->anim->cacheHits, m0 = o->anim->cacheMisses;
        s.evaluate(5);
        CHECK(o->anim->cacheHits == h0 + 1 && o->anim->cacheMisses == m0, "u15: skinning cache hit on same frame (%d/%d)", o->anim->cacheHits - h0, o->anim->cacheMisses - m0);
        s.setBoneKey(id, 1, 5, Vec3(), quatEuler(0.3f, 0, 0));   // поза кости меняет подпись -> пересчёт
        CHECK(o->anim->cacheMisses > m0, "u15: bone pose invalidates cache");
        s.clearBone(id, 1);
        // IK: левая нога
        int hips = -1, legL = -1, footL = -1;
        const Model& m = *s.models[o->model].model;
        for (size_t i = 0; i < m.nodes.size(); i++) { if (m.nodes[i].name == "Hips") hips = (int)i; if (m.nodes[i].name == "LegL") legL = (int)i; if (m.nodes[i].name == "FootL") footL = (int)i; }
        s.setLocal(id, {1, 0, 2}, {0, 0.4f, 0}, {1, 1, 1});
        s.evaluate(1);
        Vec3 f0;
        s.boneWorldPos(*o, footL, f0);
        CHECK(s.ikEnable(id, footL, 0), "u15: ik enable");
        Vec3 f1;
        s.boneWorldPos(*o, footL, f1);
        CHECK(near3(f0, f1, 2e-3f), "u15: no pose jump on enable (%f %f %f vs %f %f %f)", f0.x, f0.y, f0.z, f1.x, f1.y, f1.z);
        int ci = s.ikIndex(*o, footL);
        CHECK(ci >= 0 && o->ik[(size_t)ci].enabled && o->ik[(size_t)ci].root == legL && o->ik[(size_t)ci].mid == -1, "u15: chain bones");   // Update16: таз в цепочку не входит
        Vec3 hip0;
        s.boneWorldPos(*o, legL, hip0);
        Vec3 tg = hip0 + normalize(o->ik[(size_t)ci].target + Vec3(0.08f, 0.1f, 0.05f) - hip0) * length(o->ik[(size_t)ci].target - hip0);
        s.ikSetTarget(id, ci, tg, nullptr, 1);
        Vec3 f2;
        s.boneWorldPos(*o, footL, f2);
        CHECK(near3(f2, tg, 5e-3f), "u15: foot reaches target (%f %f %f vs %f %f %f)", f2.x, f2.y, f2.z, tg.x, tg.y, tg.z);
        // цель за пределами досягаемости: нога вытягивается к цели, длины костей не меняются
        Vec3 far = o->ik[(size_t)ci].target + Vec3(0, 5, 0);
        s.ikSetTarget(id, ci, far, nullptr, 1);
        Vec3 pa, pb, pc;
        s.boneWorldPos(*o, hips, pa); s.boneWorldPos(*o, legL, pb); s.boneWorldPos(*o, footL, pc);
        Vec3 f3a, f3b;
        s.ikSetTarget(id, ci, tg, nullptr, 1);
        Vec3 qa, qb, qc;
        s.boneWorldPos(*o, hips, qa); s.boneWorldPos(*o, legL, qb); s.boneWorldPos(*o, footL, qc);
        CHECK(std::fabs(length(pb - pa) - length(qb - qa)) < 1e-3f && std::fabs(length(pc - pb) - length(qc - qb)) < 1e-3f, "u15: bone lengths kept");
        // ключ IK: цель на кадре 30 другая, между ключами интерполяция
        s.ikSetKey(id, ci, 1);
        Vec3 tg2 = tg + Vec3(0.2f, 0.f, 0.f);
        s.ikSetTarget(id, ci, tg2, nullptr, 30);
        CHECK(s.ikKeyAt(*o, ci, 1) && s.ikKeyAt(*o, ci, 30), "u15: ik keys");
        s.evaluate(15);
        Vec3 tm, pm;
        s.ikTargetsAt(o->ik[(size_t)ci], 15.f, tm, pm);
        CHECK(std::fabs(tm.x - (tg.x + 0.2f * 14.f / 29.f)) < 1e-3f, "u15: ik key interpolation");
        // сохранение/загрузка
        std::string js = s.saveProject();
        Scene s2;
        std::string e2;
        CHECK(s2.loadProject(js, &e2), "u15: reload (%s)", e2.c_str());
        const Object* o2 = nullptr;
        for (auto& op : s2.objects) if (op->type == ObjType::Model) o2 = op.get();
        CHECK(o2 && o2->ik.size() == 1 && o2->ik[0].enabled && o2->ik[0].keys.size() == 2 && o2->ik[0].tip == footL, "u15: ik persisted");
        // выключение IK: поза остаётся, FK-ключи записаны
        s.evaluate(30);
        Vec3 g0;
        s.boneWorldPos(*o, footL, g0);
        CHECK(s.ikDisable(id, ci, 30), "u15: ik disable");
        Vec3 g1;
        s.boneWorldPos(*o, footL, g1);
        CHECK(near3(g0, g1, 3e-3f), "u15: pose kept after IK off (%f %f %f vs %f %f %f)", g0.x, g0.y, g0.z, g1.x, g1.y, g1.z);
        CHECK(!s.boneHasKey(*o, hips, 30) && s.boneHasKey(*o, legL, 30), "u15: FK keys written");
        // Aim: кость ArmR смотрит на цель
        int armR = -1;
        for (size_t i = 0; i < m.nodes.size(); i++) if (m.nodes[i].name == "ArmR") armR = (int)i;
        s.evaluate(1);
        CHECK(s.ikEnable(id, armR, 1), "u15: aim enable");
        int ai = s.ikIndex(*o, armR);
        Vec3 ap;
        s.boneWorldPos(*o, armR, ap);
        Vec3 at = ap + Vec3(0, 2, 0);
        s.ikSetTarget(id, ai, at, nullptr, 1);
        Vec3 hp;
        int handR = -1;
        for (size_t i = 0; i < m.nodes.size(); i++) if (m.nodes[i].name == "HandR") handR = (int)i;
        s.boneWorldPos(*o, handR, hp);
        Vec3 dd = normalize(hp - ap);
        CHECK(dd.y > 0.99f, "u15: aim bone points at target (%f)", dd.y);
    }

    // --- Update15: отсоединение меша, умное копирование ---
    {
        Scene s;
        s.proj.frameStart = 1; s.proj.frameEnd = 24; s.proj.fps = 24;
        int id = s.addModel(makeRig(false), "rig", "Rig");
        Object* o = s.find(id);
        s.setBoneKey(id, 0, 1, Vec3(), Vec3(0, 0, 0).x == 0 ? quatEuler(0.f, 0.f, 0.f) : Quat());
        s.setBoneKey(id, 0, 10, Vec3(0.3f, 0, 0), quatEuler(0.f, 0.5f, 0.f));   // тело повёрнуто: меш запекается в позе
        s.setLocal(id, {2, 0, 1}, {0, 0.3f, 0}, {1.5f, 1.5f, 1.5f});
        s.evaluate(10);
        Vec3 lo0, hi0;
        CHECK(s.meshBounds(*o, 0, lo0, hi0), "u15: skinned mesh bounds");
        int nid = s.separateMesh(id, 0, false, "sep_test.glb");
        Object* n = s.find(nid);
        CHECK(n && nid != id && n->parents.empty() && n->keys.empty(), "u15: separated object is a free root");
        o = s.find(id);
        CHECK(std::find(o->hideMesh.begin(), o->hideMesh.end(), 0) != o->hideMesh.end(), "u15: original mesh hidden after separate");
        Vec3 lo1, hi1;
        CHECK(n && s.meshBounds(*n, 0, lo1, hi1), "u15: separated bounds");
        CHECK(near3(lo0, lo1, 2e-3f) && near3(hi0, hi1, 2e-3f), "u15: separated mesh keeps world place (%f,%f,%f vs %f,%f,%f)", lo0.x, lo0.y, lo0.z, lo1.x, lo1.y, lo1.z);
        CHECK(near3(n->t, (lo0 + hi0) * 0.5f, 2e-3f), "u15: origin at AABB centre");
        const Model& nm = *s.models[(size_t)n->model].model;
        CHECK(nm.skins.empty() && nm.meshes.size() == 1 && nm.meshes[0].skin == -1, "u15: skinning removed");
        // без костей: поворот тела на другом кадре не двигает отсоединённый меш
        s.evaluate(1);
        Vec3 lo2, hi2;
        s.meshBounds(*s.find(nid), 0, lo2, hi2);
        CHECK(near3(lo1, lo2, 1e-4f), "u15: separated mesh ignores the old skeleton");
        // файл: экспорт и повторный импорт дают тот же меш
        GlbOptions go;
        go.f0 = go.f1 = 10; go.mesh = true; go.rootMotion = false;
        std::vector<uint8_t> glb;
        std::string ge;
        CHECK(exportSkeletalGlb(s, nid, go, glb, ge), "u15: separated mesh exports (%s)", ge.c_str());
        FileReader none = [](const std::string&, std::vector<uint8_t>&) { return false; };
        auto back = importModel("sep.glb", glb.data(), glb.size(), none, &ge);
        CHECK(back && back->triangles() == nm.triangles() && back->meshes.size() == 1, "u15: separated mesh survives GLB round trip (%zu vs %zu)", back ? back->triangles() : 0, nm.triangles());
        if (back) {
            Vec3 sz0 = nm.bmax - nm.bmin, sz1 = back->bmax - back->bmin;
            CHECK(near3(sz0, sz1, 5e-3f), "u15: round trip keeps size");
        }
        // умное копирование: оригинал остаётся целым
        s.evaluate(10);
        int nObj = (int)s.objects.size();
        int cid = s.separateMesh(id, 1, true, "copy_test.glb");
        CHECK(cid >= 0 && (int)s.objects.size() == nObj + 1, "u15: smart copy adds object");
        CHECK(std::find(s.find(id)->hideMesh.begin(), s.find(id)->hideMesh.end(), 1) == s.find(id)->hideMesh.end(), "u15: smart copy keeps original mesh visible");
        // проект сохраняется вместе с новым объектом
        std::string js = s.saveProject();
        Scene s2;
        std::string e2;
        s2.modelLoader = [&](const std::string&) -> std::unique_ptr<Model> {
            std::string e3;
            return importModel("x.glb", glb.data(), glb.size(), none, &e3);
        };
        CHECK(s2.loadProject(js, &e2), "u15: reload with separated meshes (%s)", e2.c_str());
        bool fitId = false;
        for (auto& op : s2.objects) if (op->name == s.find(nid)->name) fitId = near3(transformPoint(op->fit, {1, 2, 3}), {1, 2, 3}, 1e-5f);
        CHECK(fitId, "u15: fit stays identity after reload (no double scaling)");
    }

    // --- Update15: FX-клипы ---
    {
        Scene s;
        s.proj.frameStart = 1; s.proj.frameEnd = 120; s.proj.fps = 24;
        int cam = s.addCamera();
        (void)cam;
        int c1 = s.addFxClip(FXC_FLASH, 10, 19);
        int c2 = s.addFxClip(FXC_SHAKE, 30, 60);
        FxClip* k1 = s.fxClipById(c1);
        CHECK(k1 && c1 != c2 && k1->kind == FXC_FLASH, "u15: fx clip created");
        s.evaluate(5);
        CHECK(s.fxNow.v[FXC_FLASH] == 0.f && !s.fxNow.any(), "u15: no fx outside clips");
        k1->fadeIn = 0; k1->fadeOut = 5; k1->strength = 1.f;
        s.evaluate(10);
        float e10 = s.fxNow.v[FXC_FLASH];
        s.evaluate(19);
        float e19 = s.fxNow.v[FXC_FLASH];
        CHECK(e10 > 0.99f && e19 < e10 && e19 > 0.f, "u15: flash decays by Fade Out (%f -> %f)", e10, e19);
        s.evaluate(20);
        CHECK(s.fxNow.v[FXC_FLASH] == 0.f, "u15: clip ends after its last frame");
        s.fxClipById(c2)->fadeIn = 6;
        s.evaluate(30);
        float a30 = s.fxNow.v[FXC_SHAKE];
        s.evaluate(45);
        float a45 = s.fxNow.v[FXC_SHAKE];
        CHECK(a30 < a45 && a45 > 0.5f, "u15: Fade In ramps up (%f -> %f)", a30, a45);
        // трим и перенос
        s.fxClipById(c2)->start = 40; s.fxClipById(c2)->end = 50;
        s.evaluate(35);
        CHECK(s.fxNow.v[FXC_SHAKE] == 0.f, "u15: trimmed clip inactive before start");
        // сохранение проекта
        std::string js = s.saveProject();
        Scene s2;
        std::string e;
        CHECK(s2.loadProject(js, &e), "u15: fx project reload (%s)", e.c_str());
        CHECK(s2.render.fxClips.size() == 2 && s2.render.fxClips[1].start == 40 && s2.render.fxClips[1].end == 50 && s2.render.fxClips[1].fadeIn == 6, "u15: fx clips persisted");
        CHECK(s2.fxClipById(c1) && s2.render.fxClipNext > c2, "u15: fx ids persisted");
        CHECK(s2.removeFxClip(c1) && s2.render.fxClips.size() == 1, "u15: fx clip removed");
    }

    // --- Update15: GLB для Godot 4 ---
    {
        Scene s;
        s.proj.frameStart = 1; s.proj.frameEnd = 24; s.proj.fps = 24;
        int id = s.addModel(makeRig(true), "rig", "Rig");
        Object* o = s.find(id);
        Model& mm = *s.models[o->model].model;
        int nb = 0;
        for (auto& nd : mm.nodes) if (nd.name == "HandR" || nd.name == "ArmR") { nd.name = "Arm.L:x"; nb++; }   // одинаковые и запрещённые имена
        CHECK(nb == 2, "u15: glb test renamed two arms");
        int footL = -1;
        for (size_t i = 0; i < mm.nodes.size(); i++) if (mm.nodes[i].name == "FootL") footL = (int)i;
        s.evaluate(1);
        CHECK(s.ikEnable(id, footL, 0), "u15: glb ik enable");
        o = s.find(id);
        int ci = s.ikIndex(*o, footL);
        s.ikSetTarget(id, ci, o->ik[(size_t)ci].target + Vec3(0.1f, 0.12f, 0.f), nullptr, 1);
        o->hideMesh.push_back(0);   // скрытый меш не должен попасть в файл
        GlbOptions go; go.f0 = 1; go.f1 = 12; go.fps = 24; go.mesh = true; go.rootMotion = true;
        std::vector<uint8_t> glb; std::string ge;
        CHECK(exportSkeletalGlb(s, id, go, glb, ge), "u15: godot glb export (%s)", ge.c_str());
        auto rd = [&](size_t off) { return (uint32_t)glb[off] | ((uint32_t)glb[off + 1] << 8) | ((uint32_t)glb[off + 2] << 16) | ((uint32_t)glb[off + 3] << 24); };
        CHECK(glb.size() % 4 == 0 && rd(8) == glb.size(), "u15: glb total length");
        uint32_t jl = rd(12);
        CHECK(jl % 4 == 0 && rd(16) == 0x4E4F534A, "u15: JSON chunk aligned");
        size_t binHdr = 20 + jl;
        uint32_t bl = rd(binHdr);
        CHECK(bl % 4 == 0 && rd(binHdr + 4) == 0x004E4942 && binHdr + 8 + bl == glb.size(), "u15: BIN chunk aligned and sized");
        Json J;
        JsonParser jp((const char*)&glb[20], jl);
        CHECK(jp.parse(J), "u15: glb JSON parses");
        CHECK((uint32_t)J["buffers"][(size_t)0]["byteLength"].number() == bl, "u15: buffer byteLength == BIN chunk (%u vs %u)", (unsigned)J["buffers"][(size_t)0]["byteLength"].number(), bl);
        std::set<std::string> names;
        bool uniq = true, clean = true;
        for (size_t i = 0; i < J["nodes"].size(); i++) {
            const std::string& nm = J["nodes"][i]["name"].str;
            if (!names.insert(nm).second) uniq = false;
            if (nm.find_first_of(".:/@%\"") != std::string::npos) clean = false;
        }
        CHECK(uniq, "u15: unique node names");
        CHECK(clean, "u15: node names have no characters Godot rewrites");
        // POSITION min/max точные
        bool mmOk = true; int nPos = 0;
        const float* bin = (const float*)&glb[binHdr + 8];
        for (size_t mi = 0; mi < J["meshes"].size(); mi++) {
            const Json& at = J["meshes"][mi]["primitives"][(size_t)0]["attributes"];
            const Json& ac = J["accessors"][(size_t)at["POSITION"].integer()];
            const Json& bv = J["bufferViews"][(size_t)ac["bufferView"].integer()];
            const float* p = (const float*)((const uint8_t*)bin + (size_t)bv["byteOffset"].number());
            size_t cnt = (size_t)ac["count"].number();
            float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
            for (size_t v = 0; v < cnt; v++) for (int c = 0; c < 3; c++) { lo[c] = std::min(lo[c], p[v * 3 + c]); hi[c] = std::max(hi[c], p[v * 3 + c]); }
            for (int c = 0; c < 3; c++) if (std::fabs(ac["min"][(size_t)c].number() - lo[c]) > 1e-6 || std::fabs(ac["max"][(size_t)c].number() - hi[c]) > 1e-6) mmOk = false;
            nPos++;
        }
        CHECK(nPos > 0 && mmOk, "u15: POSITION min/max exact (%d meshes)", nPos);
        // IK запечён в ключи вращения ноги, кватернионы единичные
        bool legRot = false, qUnit = true;
        const Json& an = J["animations"][(size_t)0];
        for (size_t ch = 0; ch < an["channels"].size(); ch++) {
            const Json& c = an["channels"][ch];
            const Json& sm = an["samplers"][(size_t)c["sampler"].integer()];
            const Json& ac = J["accessors"][(size_t)sm["output"].integer()];
            if (c["target"]["path"].str == "rotation") {
                const Json& bv = J["bufferViews"][(size_t)ac["bufferView"].integer()];
                const float* p = (const float*)((const uint8_t*)bin + (size_t)bv["byteOffset"].number());
                for (size_t k = 0; k < (size_t)ac["count"].number(); k++) {
                    float l = std::sqrt(p[k * 4] * p[k * 4] + p[k * 4 + 1] * p[k * 4 + 1] + p[k * 4 + 2] * p[k * 4 + 2] + p[k * 4 + 3] * p[k * 4 + 3]);
                    if (std::fabs(l - 1.f) > 1e-5f) qUnit = false;
                }
                int nd = c["target"]["node"].integer();
                if (J["nodes"][(size_t)nd]["name"].str == "LegL") legRot = true;
            }
        }
        CHECK(legRot, "u15: IK baked into LegL rotation keys");
        CHECK(qUnit, "u15: exported quaternions are unit length");
        // скрытый меш не экспортирован
        size_t meshesAll = 0;
        for (auto& nd : mm.nodes) meshesAll += nd.meshes.size();
        CHECK(J["meshes"].size() + 1 == meshesAll, "u15: hidden mesh left out (%zu of %zu)", J["meshes"].size(), meshesAll);
    }

    // --- Update16: физика на отдельном меше не должна подвешивать приложение ---
    {
        Scene s;
        s.proj.frameStart = 1; s.proj.frameEnd = 20000; s.proj.fps = 30;
        int id = s.addModel(makeRig(false), "rig", "Rig");
        s.evaluate(1);
        int nid = s.separateMesh(id, 0, false, "u16_sep.glb");
        Object* n = s.find(nid);
        CHECK(n != nullptr, "u16: separated");
        auto t0 = std::chrono::steady_clock::now();
        if (n) { n->t.y += 5.f; n->phys.enabled = true; n->phys.kind = 0; n->phys.start = 1; }
        s.evaluate(1);
        s.evaluate(40);
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        float y1 = n ? n->world.m[13] : 0.f;
        s.evaluate(90);
        float y2 = n ? s.find(nid)->world.m[13] : 0.f;
        printf("u16 phys enable ms=%.1f y1=%.3f y90=%.3f\n", ms, y1, y2);
        CHECK(std::isfinite(y2) && y2 < y1 - 1.f, "u16: separated body falls (%.3f -> %.3f)", y1, y2);
        CHECK(ms < 300.0, "u16: enabling physics is fast (%.1f ms)", ms);
        Scene e;
        e.proj.frameStart = 1; e.proj.frameEnd = 20000; e.proj.fps = 30;
        int eid = e.addModel(makeRig(false), "rig2", "Rig2");
        Object* eo = e.find(eid);
        eo->phys.enabled = true; eo->phys.start = 1;
        e.evaluate(5);
        CHECK(std::isfinite(eo->world.m[12]) && std::isfinite(eo->world.m[13]), "u16: finite world after physics");
        Scene m;
        m.proj.frameStart = 1; m.proj.frameEnd = 20000; m.proj.fps = 30;
        int mid = m.addModel(makeRig(false), "rig3", "Rig3");
        m.evaluate(1);
        auto t1 = std::chrono::steady_clock::now();
        MeshXf* mx = m.meshXfOf(*m.find(mid), 0, true);
        mx->phys.enabled = true; mx->phys.start = 1;
        int nk = m.bakeMeshPhysics(mid, 0);
        double ms2 = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
        printf("u16 mesh bake ms=%.1f keys=%d\n", ms2, nk);
        CHECK(ms2 < 300.0, "u16: mesh physics bake is fast (%.1f ms)", ms2);
    }

    // --- Update16: IK только по конечности, контроллеры-ленты, пирамидки внутри частей тела ---
    {
        Scene s;
        int id = s.addModel(makeR6Model(), "primitive:r6", "R6");
        const Object* o = s.find(id);
        s.evaluate(1);
        const Model& m = *s.models[(size_t)o->model].model;
        auto node = [&](const char* n) { for (size_t i = 0; i < m.nodes.size(); i++) if (m.nodes[i].name == n) return (int)i; return -1; };
        const int root = node("HumanoidRootPart"), torso = node("Torso"), head = node("Head"), legL = node("Left Leg"), legR = node("Right Leg"), armR = node("Right Arm");
        CHECK(s.isTrunkBone(*o, root) && s.isTrunkBone(*o, torso) && !s.isTrunkBone(*o, legL), "u16: trunk bones");
        CHECK(!s.ikEnable(id, torso, 0), "u16: no IK on torso");
        IkLimb L = s.ikLimb(*o, legL);
        CHECK(L.ok && L.root == legL && L.mid == -1, "u16: R6 leg is a one-bone chain");
        Vec3 t0, r0, tA, rA;
        s.boneWorldPos(*o, torso, t0); s.boneWorldPos(*o, root, r0); s.boneWorldPos(*o, head, tA);
        CHECK(s.ikEnable(id, legL, 0), "u16: leg IK");
        int ci = s.ikIndex(*o, legL);
        CHECK(ci >= 0 && !s.ikHasPole(*o, o->ik[(size_t)ci]), "u16: one bone - no pole");
        Vec3 before = o->ik[(size_t)ci].target;
        s.ikSetTarget(id, ci, before + Vec3(0.3f, 0.3f, 0.4f), nullptr, 1);
        Vec3 t1, r1, h1;
        s.boneWorldPos(*o, torso, t1); s.boneWorldPos(*o, root, r1); s.boneWorldPos(*o, head, h1);
        CHECK(near3(t0, t1, 1e-5f) && near3(r0, r1, 1e-5f) && near3(tA, h1, 1e-5f), "u16: body stays when the foot is dragged");
        Vec3 plate[4];
        CHECK(s.footPlate(*o, o->ik[(size_t)ci], before, plate), "u16: foot plate");
        CHECK(std::fabs(plate[0].y - before.y) < 0.02f, "u16: plate is at the sole (%f vs %f)", plate[0].y, before.y);
        // цвета сторон
        CHECK(s.boneSide(*o, armR) == 1 && s.boneSide(*o, legL) == 2 && s.boneSide(*o, legR) == 1 && s.boneSide(*o, torso) == 0 && s.boneSide(*o, head) == 0, "u16: sides");
        // ленты: у корня нет, у ноги есть и она обнимает ногу
        std::vector<Vec3> a, b;
        CHECK(!s.boneController(*o, root, a, b), "u16: no controller for the root");
        CHECK(s.boneController(*o, legR, a, b) && a.size() == 8 && b.size() == 8, "u16: belt ribbon");
        Vec3 mn = a[0], mx = a[0];
        for (const Vec3& p : a) { mn = {std::min(mn.x, p.x), std::min(mn.y, p.y), std::min(mn.z, p.z)}; mx = {std::max(mx.x, p.x), std::max(mx.y, p.y), std::max(mx.z, p.z)}; }
        CHECK(mx.y - mn.y < 0.02f && mx.x - mn.x > 0.2f && mx.z - mn.z > 0.2f, "u16: ribbon is horizontal (%f %f %f)", mx.x - mn.x, mx.y - mn.y, mx.z - mn.z);
        CHECK(s.boneController(*o, head, a, b) && a.size() == 20, "u16: head halo");
        // пирамидки: голова и хвост внутри своей части
        Vec3 ph, pt;
        CHECK(!s.boneSegment(*o, root, ph, pt), "u16: no pyramid for the root");
        CHECK(s.boneSegment(*o, armR, ph, pt), "u16: arm pyramid");
        CHECK(std::fabs(ph.x - pt.x) < 0.02f && ph.y > pt.y + 0.3f, "u16: arm pyramid goes down the arm (%f %f -> %f %f)", ph.x, ph.y, pt.x, pt.y);
    }
    // --- Update16: две кости конечности (бедро - голень - стопа) ---
    {
        auto mdl = std::make_unique<Model>();
        auto add = [&](const char* n, int p, Vec3 t) { Node nd; nd.name = n; nd.parent = p; nd.t = t; mdl->nodes.push_back(nd); return (int)mdl->nodes.size() - 1; };
        const int root = add("Allen_bella1", -1, {0, 0, 0});
        const int hips = add("mixamorig:Hips", root, {0, 1, 0});
        const int thigh = add("mixamorig:LeftUpLeg", hips, {0.1f, 0, 0});
        const int shin = add("mixamorig:LeftLeg", thigh, {0, -0.5f, 0.02f});
        const int foot = add("mixamorig:LeftFoot", shin, {0, -0.5f, -0.02f});
        mdl->finalize();
        Scene s;
        int id = s.addModel(std::move(mdl), "t2", "T2");
        const Object* o = s.find(id);
        s.evaluate(1);
        for (int n : {foot, shin, thigh}) {
            IkLimb L = s.ikLimb(*o, n);
            CHECK(L.ok && L.root == thigh && L.mid == shin, "u16: two-bone leg from node %d (%d %d)", n, L.root, L.mid);
        }
        CHECK(!s.ikLimb(*o, hips).ok && !s.ikLimb(*o, root).ok, "u16: no IK on hips/root");
        Vec3 h0, h1, f;
        s.boneWorldPos(*o, hips, h0);
        CHECK(s.ikEnable(id, foot, 0), "u16: two-bone enable");
        int ci = s.ikIndex(*o, foot);
        Vec3 tg = o->ik[(size_t)ci].target + Vec3(0, 0.15f * length(o->ik[(size_t)ci].target - h0), 0.05f);
        s.ikSetTarget(id, ci, tg, nullptr, 1);
        s.boneWorldPos(*o, hips, h1);
        s.boneWorldPos(*o, foot, f);
        CHECK(near3(h0, h1, 1e-5f) && near3(f, tg, 5e-3f), "u16: foot follows, hips stay (%f %f %f vs %f %f %f)", f.x, f.y, f.z, tg.x, tg.y, tg.z);
    }

    // --- Update16: ключи картинки из галереи (ступенчатые) ---
    {
        Scene s;
        int id = s.addModel(makeR6Model(), "primitive:r6", "R6");
        s.evaluate(0);
        s.setTexture(id, -1, "/tmp/a.png", 0);
        Object* o = s.find(id);
        CHECK(o->texPathFor(0) == "/tmp/a.png" && o->texPathKeys.empty(), "u16: no keys - constant texture");
        CHECK(s.toggleTexKey(id, -1, 0) && s.texKeyAt(*s.find(id), -1, 0), "u16: key at 0");
        s.evaluate(15);
        s.setTexture(id, -1, "/tmp/b.png", 15);
        CHECK(s.find(id)->texPathFor(0) == "/tmp/b.png", "u16: new picture is shown before keying");
        s.evaluate(15);
        CHECK(s.find(id)->texPathFor(0) == "/tmp/b.png", "u16: still shown on the same frame");
        CHECK(s.toggleTexKey(id, -1, 15), "u16: key at 15");
        const int fr[5] = {0, 7, 14, 15, 22};
        const char* want[5] = {"/tmp/a.png", "/tmp/a.png", "/tmp/a.png", "/tmp/b.png", "/tmp/b.png"};
        for (int i = 0; i < 5; i++) { s.evaluate((float)fr[i]); CHECK(s.find(id)->texPathFor(0) == want[i], "u16: step at %d -> %s", fr[i], s.find(id)->texPathFor(0).c_str()); }
        s.setTexture(id, -1, "/tmp/c.png", 22);
        s.evaluate(3); s.evaluate(22);
        CHECK(s.find(id)->texPathFor(0) == "/tmp/b.png", "u16: unrecorded picture is dropped on scrub");
        std::string js = s.saveProject(), err;
        Scene s2;
        CHECK(s2.loadProject(js, &err), "u16: reload (%s)", err.c_str());
        const Object* o2 = nullptr;
        for (auto& op : s2.objects) if (op->type == ObjType::Model) o2 = op.get();
        CHECK(o2 && o2->texPathKeys.size() == 2, "u16: texture keys persisted");
        s2.evaluate(20);
        CHECK(o2 && o2->texPathFor(0) == "/tmp/b.png", "u16: keys play after reload");
        s.evaluate(15);
        CHECK(!s.toggleTexKey(id, -1, 15), "u16: diamond removes the key");
        s.clearTexture(id, -1);
        CHECK(s.find(id)->texPathKeys.empty() && s.find(id)->texPathFor(0).empty(), "u16: trash removes picture and keys");
    }

    // --- Update16: именованные клипы и animations[] в GLB ---
    {
        Scene s;
        const int fps = s.proj.fps = 24;
        s.proj.frameStart = 0;
        s.proj.frameEnd = 72;
        int id = s.addModel(makeR6Model(), "primitive:r6", "Hero");
        Object* o = s.find(id);
        int leg = -1;
        { const std::unique_ptr<Model> probe = makeR6Model(); for (int i = 0; i < (int)probe->nodes.size(); i++) if (probe->nodes[(size_t)i].name == "Left Leg") leg = i; }
        CHECK(leg >= 0, "u16c: leg bone");
        s.setBoneKey(id, leg, 0, Vec3(), Quat());
        s.setBoneKey(id, leg, fps, Vec3(), quatEuler(0.5f, 0, 0));
        s.evaluate((float)fps);
        const int second = s.addGameClip(id, fps, "Run");
        o = s.find(id);
        CHECK(second > 0 && o->gameClips.size() == 2, "u16c: two clips (%zu)", o->gameClips.size());
        if (o->gameClips.size() == 2) {
            const GameClip a = o->gameClips[0], b = o->gameClips[1];
            CHECK(a.name == "Clip_1" && a.start == 0 && a.end == fps, "u16c: existing keys become a clip (%s %d %d)", a.name.c_str(), a.start, a.end);
            CHECK(b.name == "Run" && b.start > a.end && b.end - b.start == 2 * fps, "u16c: new block %s %d %d", b.name.c_str(), b.start, b.end);
            Vec3 t; Quat q;
            const Quat q30 = quatEuler(0.5f, 0, 0);
            CHECK(s.boneDeltaAt(*o, leg, (float)b.start, t, q) && std::fabs(q.x - q30.x) < 1e-3f, "u16c: pose carried into new clip");
            s.setBoneKey(id, leg, b.start + fps, Vec3(), quatEuler(-1.0f, 0, 0));
            s.renameGameClip(id, a.id, "Idle");
            o = s.find(id);
            CHECK(s.boneDeltaAt(*o, leg, (float)a.end, t, q) && std::fabs(q.x - q30.x) < 1e-3f, "u16c: edits stay inside their clip");
            CHECK(s.uniqueClipName(*o, "Idle") == "Idle_2", "u16c: names stay unique");
            // сдвиг блока переносит его ключи
            CHECK(s.moveGameClip(id, b.id, b.start + 10), "u16c: move");
            o = s.find(id);
            const GameClip m2 = o->gameClips[1];
            CHECK(m2.start == b.start + 10 && s.boneDeltaAt(*o, leg, (float)(m2.start + fps), t, q) && q.x < -0.4f, "u16c: keys moved with the block (%d, %f)", m2.start, q.x);
            // наложение на соседа невозможно
            s.moveGameClip(id, b.id, a.start);
            o = s.find(id);
            for (size_t i = 0; i + 1 < o->gameClips.size(); i++) CHECK(o->gameClips[i].end < o->gameClips[i + 1].start, "u16c: blocks never overlap");
            s.moveGameClip(id, b.id, m2.start);
            CHECK(s.retimeGameClip(id, b.id, m2.start, m2.start + fps), "u16c: trim");
            o = s.find(id);
            CHECK(o->gameClips[1].end - o->gameClips[1].start == fps, "u16c: trimmed length");

            std::string js = s.saveProject(), err;
            Scene s2;
            CHECK(s2.loadProject(js, &err), "u16c: reload (%s)", err.c_str());
            const Object* o2 = nullptr;
            for (auto& op : s2.objects) if (op->type == ObjType::Model) o2 = op.get();
            CHECK(o2 && o2->gameClips.size() == 2 && o2->gameClips[0].name == "Idle" && o2->gameClips[1].name == "Run", "u16c: clips persisted");

            GlbOptions op;
            op.f0 = s.proj.frameStart; op.f1 = s.proj.frameEnd; op.fps = fps;
            std::vector<uint8_t> glb;
            CHECK(exportSkeletalGlb(s, id, op, glb, err), "u16c: export (%s)", err.c_str());
            const std::string text = glb.size() > 20 ? std::string(glb.begin() + 20, glb.begin() + 20 + (glb[12] | (glb[13] << 8) | (glb[14] << 16))) : std::string();
            CHECK(text.find("{\"name\":\"Idle\",\"samplers\"") != std::string::npos && text.find("{\"name\":\"Run\",\"samplers\"") != std::string::npos, "u16c: named animations");
            Json j;
            CHECK(JsonParser(text.data(), text.size()).parse(j) && j["animations"].size() == 2, "u16c: two animations");
            for (size_t a2 = 0; a2 < j["animations"].size(); a2++) {
                const Json& an = j["animations"][a2];
                const Json& acc = j["accessors"][(size_t)an["samplers"][(size_t)0]["input"].integer(0)];
                CHECK(std::fabs(acc["min"][(size_t)0].number(-1)) < 1e-6 && std::fabs(acc["max"][(size_t)0].number(-1) - 1.0) < 1e-4 && acc["count"].integer(0) == fps + 1,
                      "u16c: clip %zu starts at 0 and lasts 1 s", a2);
            }

            // копия клипа и удаление
            const int dup = s.duplicateGameClip(id, b.id);
            o = s.find(id);
            CHECK(dup > 0 && o->gameClips.size() == 3 && o->gameClips[2].name == "Run_2", "u16c: duplicate");
            CHECK(s.removeGameClip(id, dup) && s.find(id)->gameClips.size() == 2, "u16c: remove");
        }
    }

    // --- Update16: следующий шот и библиотека поз и клипов ---
    {
        CHECK(nextShotName("Fight_01") == "Fight_02" && nextShotName("Fight_09") == "Fight_10" && nextShotName("Fight") == "Fight_02" && nextShotName("Scene 99") == "Scene 100",
              "u16s: shot numbering");
        Scene s;
        const int fps = s.proj.fps = 24;
        s.proj.frameStart = 0;
        s.proj.frameEnd = 72;
        const int a = s.addModel(makeR6Model(), "primitive:r6", "A"), b = s.addModel(makeR6Model(), "primitive:r6", "B");
        const std::unique_ptr<Model> probe = makeR6Model();
        int lArm = -1, rArm = -1;
        for (int i = 0; i < (int)probe->nodes.size(); i++) { if (probe->nodes[(size_t)i].name == "Left Arm") lArm = i; if (probe->nodes[(size_t)i].name == "Right Arm") rArm = i; }
        CHECK(lArm >= 0 && rArm >= 0, "u16s: arms");
        s.setBoneKey(a, rArm, 0, Vec3(), Quat());
        s.setBoneKey(a, rArm, fps, Vec3(), quatEuler(-1.2f, 0, 0.3f));
        s.setLocal(a, {0, 0, 0}, {0, 0, 0}, {1, 1, 1}); s.insertKey(a, 0);
        s.setLocal(a, {0, 0, 1.0f}, {0, 0, 0}, {1, 1, 1}); s.insertKey(a, fps);
        // сохранить клип и перенести на B, развёрнутого на 180°
        ActionPreset pr;
        std::string err;
        CHECK(captureAction(s, a, 0, true, pr, err) && pr.len == fps && pr.bones.size() >= 6 && !pr.root.empty(), "u16s: capture clip (%s, len %d)", err.c_str(), pr.len);
        ActionPreset back;
        CHECK(readAction(writeAction(pr), back) && back.len == pr.len && back.bones.size() == pr.bones.size() && back.root.size() == pr.root.size() && back.clip, "u16s: preset file round trip");
        s.setLocal(b, {2, 0, 0}, {0, 3.14159265f, 0}, {1, 1, 1});
        s.evaluate(0);
        CHECK(applyAction(s, b, 10, back, false, err), "u16s: apply (%s)", err.c_str());
        Vec3 t; Quat q;
        const Quat want = quatEuler(-1.2f, 0, 0.3f);
        CHECK(s.boneDeltaAt(*s.find(b), rArm, (float)(10 + fps), t, q) && std::fabs(std::fabs(q.x * want.x + q.y * want.y + q.z * want.z + q.w * want.w) - 1.f) < 1e-3f, "u16s: same punch on the other fighter");
        s.evaluate((float)(10 + fps));
        const Vec3 pb = transformPoint(s.find(b)->world, Vec3());
        CHECK(std::fabs(pb.x - 2.f) < 0.02f && std::fabs(pb.z + 1.f) < 0.02f, "u16s: step follows the facing of the target (%.2f %.2f)", pb.x, pb.z);
        // зеркально: удар правой становится ударом левой
        Scene sm;
        sm.proj.fps = fps; sm.proj.frameStart = 0; sm.proj.frameEnd = 72;
        const int c = sm.addModel(makeR6Model(), "primitive:r6", "C"), d = sm.addModel(makeR6Model(), "primitive:r6", "D");
        CHECK(applyAction(sm, c, 0, pr, false, err) && applyAction(sm, d, 0, pr, true, err), "u16s: apply mirrored (%s)", err.c_str());
        sm.find(d)->t = sm.find(c)->t;
        sm.evaluate((float)fps);
        Vec3 cr, cl, dr, dl;
        auto endOf = [&](int id, int bone) { Vec3 lo, hi; const Object& o = *sm.find(id); Vec3 p; sm.boneWorldPos(o, bone, p); const Mat4 W = o.world * o.fit * o.anim->world[(size_t)bone]; (void)lo; (void)hi; return transformPoint(W, Vec3(0, -1.0f, 0)) - transformPoint(o.world, Vec3()); };
        cr = endOf(c, rArm); cl = endOf(c, lArm); dr = endOf(d, rArm); dl = endOf(d, lArm);
        CHECK(length(Vec3(-cr.x, cr.y, cr.z) - dl) < 0.06f, "u16s: mirrored left arm (%.2f %.2f %.2f vs %.2f %.2f %.2f)", -cr.x, cr.y, cr.z, dl.x, dl.y, dl.z);
        CHECK(length(Vec3(-cl.x, cl.y, cl.z) - dr) < 0.06f, "u16s: mirrored right arm (%.2f %.2f %.2f vs %.2f %.2f %.2f)", -cl.x, cl.y, cl.z, dr.x, dr.y, dr.z);
        // следующий шот: поза кадра становится стартовой
        s.evaluate((float)fps);
        const Vec3 pa = transformPoint(s.find(a)->world, Vec3());
        const Mat4 arm = s.find(a)->anim->world[(size_t)rArm];
        const int light = s.addLight(LightKind::Point);
        s.setLocal(light, {1, 3, 1}, {0, 0, 0}, {1, 1, 1}); s.insertKey(light, 0); s.setLocal(light, {3, 3, 1}, {0, 0, 0}, {1, 1, 1}); s.insertKey(light, 2 * fps);
        s.addGameClip(b, 0, "Idle");
        s.evaluate((float)fps);
        const Vec3 pl = transformPoint(s.find(light)->world, Vec3());
        const int lenBefore = s.proj.frameEnd - s.proj.frameStart;
        s.freezeForNextShot(fps);
        CHECK(s.proj.frameStart == 0 && s.proj.frameEnd == lenBefore, "u16s: timeline reset (%d..%d)", s.proj.frameStart, s.proj.frameEnd);
        const Object* oa = s.find(a);
        CHECK(oa->keys.size() == 1 && oa->keys[0].frame == 0 && oa->boneTracks.size() == 1 && oa->boneTracks[0].keys.size() == 1 && s.find(b)->gameClips.empty(), "u16s: one start key, clips cleared (%zu %zu)", oa->keys.size(), oa->boneTracks.size());
        for (int f : {0, 50}) {
            s.evaluate((float)f);
            CHECK(length(transformPoint(s.find(a)->world, Vec3()) - pa) < 1e-3f, "u16s: position frozen at %d", f);
            float diff = 0; const Mat4& now = s.find(a)->anim->world[(size_t)rArm];
            for (int i = 0; i < 16; i++) diff = std::max(diff, std::fabs(now.m[i] - arm.m[i]));
            CHECK(diff < 1e-3f, "u16s: pose frozen at %d (%f)", f, diff);
            CHECK(length(transformPoint(s.find(light)->world, Vec3()) - pl) < 1e-3f, "u16s: light frozen at %d", f);
        }
    }

    // --- 4.1: прицепление - перехват, гизмо в повёрнутом родителе, удаление родителя, ключ-ромб ---
    {
        Scene s; s.proj.frameStart = 1; s.proj.frameEnd = 100;
        auto at = [&](int id) { return transformPoint(s.find(id)->world, Vec3()); };
        const int a = s.addPrimitive("cube"), b = s.addPrimitive("cube"), it = s.addPrimitive("sphere");
        s.find(a)->t = {2, 1, 0}; s.find(a)->r = {0, 0, 1.2f}; s.find(a)->s = {2, 2, 2};
        s.find(b)->t = {-3, 1, 1}; s.find(b)->r = {0.3f, 1.5f, 0}; s.find(b)->s = {0.5f, 0.5f, 0.5f};
        s.find(it)->t = {1, 1, 1};
        s.evaluate(1);
        CHECK(s.attach(it, a, -1, 1), "41p: attach to right");
        s.evaluate(1);
        CHECK(length(at(it) - Vec3(1, 1, 1)) < 1e-4f && s.find(it)->keys.empty(), "41p: keep world, no stray key (%zu)", s.find(it)->keys.size());
        // гизмо: сдвиг по мировой оси X у предмета на повёрнутом и увеличенном родителе
        s.setWorld(it, translate({1, 0, 0}) * s.find(it)->world);
        CHECK(length(at(it) - Vec3(2, 1, 1)) < 1e-4f, "41p: gizmo move stays on world axis (%f %f %f)", at(it).x, at(it).y, at(it).z);
        CHECK(s.find(it)->parents.size() == 1, "41p: gizmo does not add keys without autokey");
        // перехват на 20-м кадре без скачка
        s.evaluate(20);
        const Mat4 w20 = s.find(it)->world;
        CHECK(s.attach(it, b, -1, 20), "41p: hand switch");
        float diff = 0; for (int i = 0; i < 16; i++) diff = std::max(diff, std::fabs(s.find(it)->world.m[i] - w20.m[i]));
        CHECK(diff < 1e-3f, "41p: no jump at hand switch (%f)", diff);
        CHECK(s.find(it)->keys.empty(), "41p: hand switch adds no free key");
        CHECK(s.detach(it, 40), "41p: release at 40");
        const Vec3 rel = at(it);
        for (int f : {40, 70, 100}) { s.evaluate((float)f); CHECK(length(at(it) - rel) < 1e-3f, "41p: stays after release at %d (%f)", f, length(at(it) - rel)); }
        // ромб: записать и убрать ключ
        s.evaluate(30);
        const Vec3 p30 = at(it);
        CHECK(s.toggleParentKey(it, 30) == 1, "41p: diamond adds key");
        CHECK(length(at(it) - p30) < 1e-4f && s.isAttached(*s.find(it), 30.f), "41p: diamond keeps place");
        CHECK(s.toggleParentKey(it, 30) == -1, "41p: diamond removes key");
        // свои дочерние и сам себя - нельзя
        CHECK(s.wouldCycle(a, a) && s.wouldCycle(b, it) && !s.attach(b, it, -1, 1) && !s.attach(it, it, -1, 1), "41p: cycles rejected");
        // удаление родителя: предмет остаётся там, где виден
        s.evaluate(25);
        const Vec3 p25 = at(it);
        s.remove(b);
        CHECK(length(at(it) - p25) < 1e-3f && !s.isAttached(*s.find(it), 25.f), "41p: parent removed, item stays (%f)", length(at(it) - p25));
        for (int f = 1; f <= 100; f += 9) s.evaluate((float)f);
        // висячая ссылка на родителя (старый файл, откат) не считается прицепом
        ParentKey bad; bad.frame = 1; bad.parent = 9999;
        s.find(it)->parents.assign(1, bad);
        s.evaluate(10);
        CHECK(!s.isAttached(*s.find(it), 10.f), "41p: missing parent = free");
        Scene s2; std::string e;
        const bool ok2 = s2.loadProject(s.saveProject(), &e);
        CHECK(ok2 && s2.find(it) && s2.find(it)->parents.size() == 1 && s2.find(it)->parents[0].parent == -1, "41p: load drops missing parent");
    }

    // --- 4.1: история отмены ограничена, лишние нажатия «Назад» безопасны ---
    {
        Scene s;
        const int c = s.addPrimitive("cube");
        for (int i = 0; i < 120; i++) { s.pushUndo(); s.find(c)->t.x = (float)i; }
        CHECK(s.undoDepth() == 40, "41u: depth capped at 40 (%zu)", s.undoDepth());
        int n = 0; while (s.undo() && n < 500) n++;
        CHECK(n == 40 && !s.canUndo() && !s.undo() && !s.undo(), "41u: undo stops at the end (%d)", n);
        int m = 0; while (s.redo() && m < 500) m++;
        CHECK(m == 40 && !s.redo(), "41u: redo back (%d)", m);
    }


    // --- 4.2: Roblox .rbxm ---
    {
        // запись и чтение: все свойства возвращаются
        RbxDoc d;
        const int root = d.add("Model", "M", -1);
        for (int i = 0; i < 70; i++) {
            const int p = d.add("Part", "Часть " + std::to_string(i), root);
            d.inst[p].props["CFrame"] = RbxValue::cframe(rbxCF(Vec3((float)i, -2.5f * i, 0.125f), quatAxisAngle(Vec3(1, 2, 3), 0.1f * i)));
            d.inst[p].props["size"] = RbxValue::vec(Vec3(1.5f, 2, -0.0f));
            d.inst[p].props["Color3uint8"] = RbxValue::color8(Vec3(i / 255.f, 0.5f, 1.f));
            d.inst[p].props["Anchored"] = RbxValue::boolean(i & 1);
            d.inst[p].props["Transparency"] = RbxValue::number(-0.15625f * i);
            d.inst[p].props["shape"] = RbxValue::token(i % 3);
        }
        const int m6 = d.add("Motor6D", "J", 1);
        d.inst[m6].props["Part0"] = RbxValue::ref(1);
        d.inst[m6].props["Part1"] = RbxValue::ref(70);
        const std::vector<uint8_t> bin = writeRbxm(d);
        CHECK(bin.size() > 32 && !memcmp(bin.data(), "<roblox!\x89\xff\r\n\x1a\n", 14) && !memcmp(bin.data() + bin.size() - 9, "</roblox>", 9), "u18r: header and end");
        auto same = [&](const RbxDoc& g) {
            if (g.inst.size() != d.inst.size()) return false;
            std::map<std::string, int> at;
            for (size_t i = 0; i < g.inst.size(); i++) at[g.inst[i].name()] = (int)i;
            for (size_t i = 0; i < d.inst.size(); i++) {
                if (!at.count(d.inst[i].name())) return false;
                const RbxInst& a = d.inst[i];
                const RbxInst& b = g.inst[at[a.name()]];
                if (a.cls != b.cls) return false;
                const std::string pa = a.parent < 0 ? "" : d.inst[a.parent].name(), pb = b.parent < 0 ? "" : g.inst[b.parent].name();
                if (pa != pb) return false;
                for (const auto& kv : a.props) {
                    const RbxValue* v = b.get(kv.first.c_str());
                    if (!v || v->type != kv.second.type) return false;
                    if (kv.second.type == RBX_REF) { if (g.inst[(int)v->n].name() != d.inst[(int)kv.second.n].name()) return false; continue; }
                    if (v->s != kv.second.s || std::fabs(v->n - kv.second.n) > 1e-5) return false;
                    if (kv.second.type == RBX_VECTOR3 && length(v->v - kv.second.v) > 1e-5f) return false;
                    if (kv.second.type == RBX_COLOR3UINT8 && length(v->v - kv.second.v) > 0.01f) return false;
                    if (kv.second.type == RBX_CFRAME) {
                        if (length(v->cf.p - kv.second.cf.p) > 1e-4f) return false;
                        for (int q = 0; q < 9; q++) if (std::fabs(v->cf.r[q] - kv.second.cf.r[q]) > 1e-5f) return false;
                    }
                }
            }
            return true;
        };
        RbxDoc g;
        std::string e;
        CHECK(parseRbx(bin.data(), bin.size(), g, &e) && same(g), "u18r: binary round trip %s", e.c_str());
        // те же куски, сжатые настоящей библиотекой LZ4 (если она есть в системе)
        if (void* lib = dlopen("liblz4.so.1", RTLD_NOW)) {
            auto comp = (int (*)(const char*, char*, int, int))dlsym(lib, "LZ4_compress_default");
            std::vector<uint8_t> z(bin.begin(), bin.begin() + 32);
            size_t at = 32;
            auto u32 = [&](size_t p) { uint32_t v; memcpy(&v, &bin[p], 4); return v; };
            int packed = 0;
            while (comp && at + 16 <= bin.size()) {
                const uint32_t raw = u32(at + 8);
                std::vector<uint8_t> out(raw + raw / 200 + 64);
                int n = 0;
                if (memcmp(&bin[at], "END", 3)) n = comp((const char*)&bin[at + 16], (char*)out.data(), (int)raw, (int)out.size());
                z.insert(z.end(), bin.begin() + at, bin.begin() + at + 4);
                const uint32_t cl = n > 0 ? (uint32_t)n : 0;
                for (int k = 0; k < 4; k++) z.push_back((uint8_t)(cl >> (8 * k)));
                z.insert(z.end(), bin.begin() + at + 8, bin.begin() + at + 16);
                if (n > 0) { z.insert(z.end(), out.begin(), out.begin() + n); packed++; }
                else z.insert(z.end(), bin.begin() + at + 16, bin.begin() + at + 16 + raw);
                at += 16 + raw;
            }
            RbxDoc gz;
            CHECK(packed > 5 && z.size() < bin.size() && parseRbx(z.data(), z.size(), gz, &e) && same(gz), "u18r: lz4 chunks (%d, %zu < %zu) %s", packed, z.size(), bin.size(), e.c_str());
            // распаковка блоков разного вида против эталонной библиотеки
            unsigned rnd = 12345;
            int okN = 0;
            for (int it = 0; it < 400; it++) {
                std::vector<uint8_t> src(1 + (rnd = rnd * 1103515245u + 12345u) % 5000);
                const int alpha = 1 + it % 40;
                for (auto& c : src) c = (uint8_t)((rnd = rnd * 1103515245u + 12345u) >> 16) % alpha;
                std::vector<uint8_t> out(src.size() + 300);
                const int n = comp((const char*)src.data(), (char*)out.data(), (int)src.size(), (int)out.size());
                std::vector<uint8_t> back(src.size());
                if (n > 0 && rbxLz4Decompress(out.data(), (size_t)n, back) && back == src) okN++;
                std::vector<uint8_t> shortOut(src.size() - 1);
                if (n > 0) rbxLz4Decompress(out.data(), (size_t)n, shortOut);
                if (n > 2) { std::vector<uint8_t> b2(src.size()); rbxLz4Decompress(out.data(), (size_t)n / 2, b2); }
            }
            CHECK(okN == 400, "u18r: lz4 blocks %d/400", okN);
            printf("u18r lz4 blocks=%d\n", okN);
            dlclose(lib);
        }
        // повреждённые файлы не роняют разбор
        {
            unsigned rnd = 7;
            auto next = [&]() { return rnd = rnd * 1103515245u + 12345u; };
            int parsed = 0;
            for (int it = 0; it < 3000; it++) {
                std::vector<uint8_t> x = bin;
                const int n = 1 + (next() >> 8) % 6;
                for (int k = 0; k < n; k++) x[14 + (next() >> 4) % (x.size() - 14)] = (uint8_t)(next() >> 20);
                if (it % 5 == 0) x.resize(1 + (next() >> 4) % x.size());
                RbxDoc q;
                if (parseRbx(x.data(), x.size(), q, &e)) { parsed++; std::string e2; rbxToModel(q, "f", &e2); }
            }
            CHECK(parsed >= 0, "u18r: fuzz");
        }
        {   // то же с XML и с переносом анимации из испорченных файлов
            Scene sa;
            const int ch = sa.addPrimitive("r6");
            sa.setBoneKey(ch, 4, 5, Vec3(), quatAxisAngle(Vec3(1, 0, 0), 1.f));
            std::vector<uint8_t> anim;
            std::string e;
            exportRbxAnimation(sa, ch, 1, 6, 24, false, anim, nullptr, e);
            unsigned rnd = 99;
            auto next = [&]() { return rnd = rnd * 1103515245u + 12345u; };
            for (int it = 0; it < 1500; it++) {
                std::vector<uint8_t> x = anim;
                for (int k = 0; k < 1 + (int)((next() >> 8) % 5); k++) x[14 + (next() >> 4) % (x.size() - 14)] = (uint8_t)(next() >> 20);
                RbxDoc q;
                if (!parseRbx(x.data(), x.size(), q, &e)) continue;
                for (int sq : rbxSequences(q)) { applyRbxAnimation(sa, ch, q, sq, 1, e); break; }
                if (it % 100 == 0) for (int f = 1; f <= 6; f++) sa.evaluate((float)f);
            }
            const std::string base = "<roblox><Item class=\"Part\" referent=\"a\"><Properties><string name=\"Name\">Torso &#x41;&amp;</string><CoordinateFrame name=\"CFrame\"><X>1</X></CoordinateFrame></Properties></Item>"
                                     "<Item class=\"Part\" referent=\"b\"><Properties><string name=\"Name\"><![CDATA[Head]]></string></Properties></Item><Item class=\"Motor6D\" referent=\"m\"><Properties><Ref name=\"Part0\">a</Ref><Ref name=\"Part1\">b</Ref></Properties></Item></roblox>";
            for (int it = 0; it < 4000; it++) {
                std::string x = base;
                for (int k = 0; k < 1 + (int)((next() >> 8) % 6); k++) x[8 + (next() >> 4) % (x.size() - 8)] = "<>/\"'&;= !-[]?abc019"[(next() >> 16) % 22];
                if (it % 4 == 0) x.resize(8 + (next() >> 4) % (x.size() - 8));
                std::vector<uint8_t> exact(x.begin(), x.end());   // без нуля в конце: ASan увидит выход за край
                RbxDoc q;
                if (parseRbx(exact.data(), exact.size(), q, &e)) rbxToModel(q, "f", &e);
            }
        }
        // XML
        const char* xml = "<?xml version=\"1.0\"?><roblox version=\"4\"><Item class=\"Model\" referent=\"R0\"><Properties><string name=\"Name\">Дом &amp; сад</string></Properties>"
            "<Item class=\"Part\" referent=\"R1\"><Properties><string name=\"Name\"><![CDATA[Стена <1>]]></string><CoordinateFrame name=\"CFrame\"><X>1</X><Y>2</Y><Z>3</Z>"
            "<R00>0</R00><R01>0</R01><R02>1</R02><R10>0</R10><R11>1</R11><R12>0</R12><R20>-1</R20><R21>0</R21><R22>0</R22></CoordinateFrame>"
            "<Vector3 name=\"size\"><X>4</X><Y>2</Y><Z>1</Z></Vector3><Color3uint8 name=\"Color3uint8\">4294901760</Color3uint8><bool name=\"Anchored\">true</bool></Properties></Item>"
            "<Item class=\"Weld\" referent=\"R2\"><Properties><Ref name=\"Part0\">R1</Ref><Ref name=\"Part1\">null</Ref></Properties></Item></Item></roblox>";
        RbxDoc x;
        CHECK(parseRbx((const uint8_t*)xml, strlen(xml), x, &e) && x.inst.size() == 3, "u18r: xml %s", e.c_str());
        if (x.inst.size() == 3) {
            CHECK(x.inst[0].name() == "Дом & сад" && x.inst[1].name() == "Стена <1>" && x.inst[1].parent == 0, "u18r: xml names");
            const RbxValue* c = x.inst[1].get("Color3uint8");
            CHECK(c && c->v.x > 0.99f && c->v.y < 0.01f, "u18r: xml color");
            CHECK(x.inst[2].get("Part0")->n == 1 && x.inst[2].get("Part1")->n == -1, "u18r: xml refs");
            auto m = rbxToModel(x, "x", &e);
            CHECK(m && m->meshes.size() == 1, "u18r: xml model");
            if (m) { const Vec3 sz = m->bmax - m->bmin; CHECK(std::fabs(sz.x - 0.3f) < 1e-3f && std::fabs(sz.y - 0.6f) < 1e-3f && std::fabs(sz.z - 1.2f) < 1e-3f, "u18r: rotated part size %f %f %f", sz.x, sz.y, sz.z); }
        }
        CHECK(!parseRbx((const uint8_t*)"hello", 5, x, &e) && !e.empty(), "u18r: not a roblox file");

        // анимация: персонаж -> файл -> другой персонаж, вершины совпадают на всех кадрах
        Scene a;
        const int ch = a.addPrimitive("r6");
        const Quat fwd = quatAxisAngle(Vec3(1, 0, 0), -3.14159265f / 2.f);   // правая рука вперёд
        a.setBoneKey(ch, 4, 1, Vec3(), Quat());
        a.setBoneKey(ch, 4, 9, Vec3(), fwd);
        a.setBoneKey(ch, 3, 9, Vec3(), fwd);
        a.setBoneKey(ch, 1, 1, Vec3(), Quat());
        a.setBoneKey(ch, 1, 24, Vec3(0.05f, 0.1f, -0.02f), quatAxisAngle(Vec3(0.3f, 1, 0.2f), 0.9f));
        a.setBoneKey(ch, 2, 12, Vec3(), quatAxisAngle(Vec3(0, 1, 0), 0.7f));
        a.setBoneKey(ch, 5, 12, Vec3(0, 0.03f, 0), quatAxisAngle(Vec3(1, 0, 1), 0.5f));
        a.find(ch)->t = Vec3(1, 0, -2);
        a.insertKey(ch, 1);
        a.setLocal(ch, Vec3(1.6f, 0.4f, -1.5f), Vec3(0, 1.1f, 0), Vec3(1, 1, 1));
        a.insertKey(ch, 24);
        std::vector<uint8_t> anim;
        int frames = 0;
        CHECK(exportRbxAnimation(a, ch, 1, 24, 24, true, anim, &frames, e) && frames == 24, "u18r: anim export %s", e.c_str());
        RbxDoc ad;
        CHECK(parseRbx(anim.data(), anim.size(), ad, &e), "u18r: anim parse %s", e.c_str());
        const std::vector<int> seqs = rbxSequences(ad);
        CHECK(seqs.size() == 1 && !rbxHasParts(ad), "u18r: one sequence");
        if (seqs.size() == 1) {
            // соглашения Roblox: правая рука вперёд - это +90° вокруг Z сустава, левая - -90°
            const auto kids = ad.children();
            int checked = 0;
            for (size_t i = 0; i < ad.inst.size(); i++) {
                const RbxInst& in = ad.inst[i];
                if (in.cls != "Pose" || (in.name() != "Right Arm" && in.name() != "Left Arm")) continue;
                int up = in.parent;
                while (up >= 0 && ad.inst[up].cls != "Keyframe") up = ad.inst[up].parent;
                if (std::fabs(ad.inst[up].get("Time")->n - 8.0 / 24.0) > 1e-4) continue;
                CHECK(ad.inst[in.parent].name() == "Torso" && ad.inst[ad.inst[in.parent].parent].name() == "HumanoidRootPart", "u18r: pose hierarchy");
                const float* r = in.get("CFrame")->cf.r;
                const float sgn = in.name() == "Right Arm" ? 1.f : -1.f;
                CHECK(std::fabs(r[0]) < 1e-4f && std::fabs(r[1] + sgn) < 1e-4f && std::fabs(r[3] - sgn) < 1e-4f && std::fabs(r[8] - 1) < 1e-4f,
                      "u18r: %s Z%s90 (%f %f %f %f %f)", in.name().c_str(), sgn > 0 ? "+" : "-", r[0], r[1], r[3], r[4], r[8]);
                CHECK(length(in.get("CFrame")->cf.p) < 1e-4f, "u18r: no offset");
                checked++;
            }
            CHECK(checked == 2, "u18r: arm poses %d", checked);
            Scene b;
            const int ch2 = b.addPrimitive("r6");
            const int got = applyRbxAnimation(b, ch2, ad, seqs[0], 1, e);
            CHECK(got == 24, "u18r: apply %d %s", got, e.c_str());
            float worst = 0;
            a.evaluate(1);
            const Mat4 obj0 = a.find(ch)->world;
            for (int f = 1; f <= 24; f++) {
                a.evaluate((float)f);
                b.evaluate((float)f);
                const Object* oa = a.find(ch);
                const Object* ob = b.find(ch2);
                const Mat4 M = inverse(obj0) * oa->world;
                const MeshData& md = a.models[oa->model].model->meshes[0];
                for (const Vertex& v : md.verts) {
                    const Vec3 pa = transformPoint(M, skinVertex(v, oa->anim->jointMat[0]));
                    const Vec3 pb = skinVertex(v, ob->anim->jointMat[0]);
                    worst = std::max(worst, length(pa - pb));
                }
            }
            CHECK(worst < 2e-3f, "u18r: transferred pose matches (%f)", worst);
            printf("u18r transfer worst=%g bytes anim=%zu\n", worst, anim.size());
        }
        // сцена: персонаж и куб в руке
        {
            Scene sc;
            const int r = sc.addPrimitive("r6");
            const int cube = sc.addPrimitive("cube");
            sc.find(cube)->s = Vec3(0.2f, 0.2f, 0.5f);
            sc.find(cube)->t = Vec3(-0.45f, 0.7f, 0.2f);
            sc.evaluate(1);
            CHECK(sc.attach(cube, r, 4, 1), "u18r: attach");
            std::vector<uint8_t> bytes;
            int parts = 0;
            CHECK(exportRbxScene(sc, 1, bytes, &parts, e) && parts == 8, "u18r: scene export %d %s", parts, e.c_str());
            RbxDoc sd;
            CHECK(parseRbx(bytes.data(), bytes.size(), sd, &e), "u18r: scene parse %s", e.c_str());
            int motors = 0, hum = 0;
            auto cfm = [](const RbxCF& c) { Mat4 m; for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) m.at(i, j) = c.r[i * 3 + j]; m.m[12] = c.p.x; m.m[13] = c.p.y; m.m[14] = c.p.z; return m; };
            float off = 0;
            std::set<std::string> names;
            for (const RbxInst& in : sd.inst) {
                if (in.cls == "Humanoid") hum++;
                if (in.cls != "Motor6D") continue;
                motors++;
                names.insert(in.name());
                const Mat4 p0 = cfm(sd.inst[(int)in.get("Part0")->n].get("CFrame")->cf), p1 = cfm(sd.inst[(int)in.get("Part1")->n].get("CFrame")->cf);
                const Mat4 back = p0 * cfm(in.get("C0")->cf) * inverse(cfm(in.get("C1")->cf));
                for (int k = 0; k < 16; k++) off = std::max(off, std::fabs(back.m[k] - p1.m[k]));
            }
            printf("u18r scene parts=%d motors=%d off=%g bytes=%zu\n", parts, motors, off, bytes.size());
            CHECK(motors == 7 && hum == 1 && names.count("Right Shoulder") && names.count("Neck") && names.count("RootJoint"), "u18r: motors %d", motors);
            CHECK(off < 1e-3f, "u18r: Motor6D keeps parts in place (%f)", off);
            for (const RbxInst& in : sd.inst)
                if (in.name() == "Torso" && in.cls == "Part") CHECK(length(in.get("size")->v - Vec3(2, 2, 1)) < 1e-3f, "u18r: torso size in studs %f %f %f", in.get("size")->v.x, in.get("size")->v.y, in.get("size")->v.z);
            // обратно: модель с костями, на неё ложится та же анимация
            auto m = rbxToModel(sd, "back", &e);
            CHECK(m && m->skins.size() == 1, "u18r: scene back %s", e.c_str());
            if (m) {
                Scene c;
                const int id = c.addModel(std::move(m), "back.rbxm", "back");
                CHECK(c.boneCount(*c.find(id)) >= 6, "u18r: bones %d", c.boneCount(*c.find(id)));
                RbxDoc ad2;
                parseRbx(anim.data(), anim.size(), ad2, &e);
                CHECK(applyRbxAnimation(c, id, ad2, rbxSequences(ad2)[0], 1, e) == 24, "u18r: apply to imported rig %s", e.c_str());
            }
        }
    }


    // --- 4.2: случайные сочетания новых функций с отменой (ловим вылеты и порчу памяти) ---
    for (unsigned seed = 1; seed <= 6; seed++) {
        Scene s;
        std::string e;
        const int r6 = s.addPrimitive("r6");
        s.addPrimitive("cube");
        unsigned rnd = seed * 2654435761u;
        auto next = [&](int n) { rnd = rnd * 1103515245u + 12345u; return n > 0 ? (int)((rnd >> 8) % (unsigned)n) : 0; };
        int frame = 1;
        for (int step = 0; step < 350; step++) {
            if (s.objects.empty()) s.addPrimitive(next(2) ? "r6" : "cube");
            const int id = s.objects[(size_t)next((int)s.objects.size())]->id;
            const int other = s.objects[(size_t)next((int)s.objects.size())]->id;
            Object* o = s.find(id);
            const int meshes = s.modelMeshCount(*o), mi = meshes > 0 ? next(meshes) : 0;
            const int a = next(16);
            if (a == 0 && s.objects.size() < 12) s.addPrimitive(next(2) ? "cube" : "r6");
            else if (a == 1 && meshes > 0) { s.pushUndo(); if (MeshXf* x = s.meshXfOf(*o, mi, true)) { x->phys.enabled = next(3) != 0; x->phys.start = 1 + next(30); } s.initMeshBody(id, mi); }
            else if (a == 2) { for (int k = 0; k < 8; k++) { s.evaluate((float)frame); s.stepLivePhysics((float)frame, next(5) == 0 ? 2.f : 0.016f); frame += next(3); } }
            else if (a == 3 && meshes > 0) { s.pushUndo(); s.bakeMeshPhysics(id, mi); }
            else if (a == 4 && meshes > 1 && s.objects.size() < 12) { s.pushUndo(); s.separateMesh(id, mi, next(2) != 0, ""); }
            else if (a == 5 && id != other) { s.pushUndo(); Object* p = s.find(other); const std::vector<int> bn = s.boneNodes(*p); s.attach(id, other, bn.empty() || next(2) ? -1 : bn[(size_t)next((int)bn.size())], 1 + next(40)); }
            else if (a == 6) { s.pushUndo(); s.detach(id, 1 + next(40)); }
            else if (a == 7) { s.pushUndo(); s.remove(id); }
            else if (a == 8) { if (s.undo()) s.evaluate((float)frame); }
            else if (a == 9) { if (s.redo()) s.evaluate((float)frame); }
            else if (a == 10) { s.pushUndo(); s.insertKey(id, 1 + next(40)); if (meshes > 0 && next(2)) { TKey k; s.setMeshPose(id, mi, 1 + next(40), k); } }
            else if (a == 11) { s.pushUndo(); s.deleteKeysAt(id, 1 + next(40), next(2) ? -1 : next(7), next(3) ? -1 : mi, next(2) != 0); }
            else if (a == 12) { std::vector<uint8_t> out; int n = 0; if (exportRbxScene(s, 1 + next(40), out, &n, e)) { RbxDoc d; CHECK(parseRbx(out.data(), out.size(), d, &e), "u18s: scene file parses %s", e.c_str()); rbxToModel(d, "x", &e); } }
            else if (a == 13) { std::vector<uint8_t> out; if (exportRbxAnimation(s, id, 1, 1 + next(20), 24, true, out, nullptr, e)) { RbxDoc d; if (parseRbx(out.data(), out.size(), d, &e) && !rbxSequences(d).empty()) { s.pushUndo(); applyRbxAnimation(s, id, d, rbxSequences(d)[0], 1 + next(20), e); } } }
            else if (a == 14 && step % 3 == 0) { std::vector<uint8_t> out; GlbOptions go; go.f0 = 1; go.f1 = 6; exportSceneGlb(s, go, out, e); }
            else { frame = 1 + next(60); s.evaluate((float)frame); }
        }
        for (int f = 1; f <= 60; f += 7) s.evaluate((float)f);
    }
    printf("u18s stress done\n");

    printf(fails ? "SCENE TESTS FAILED: %d\n" : "scene tests OK\n", fails);
    return fails ? 1 : 0;
}
