// Проверка рэгдолла на модели пользователя (путь в переменной USER_CHAR; без неё тест пропускается).
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include "importer.h"
#include "scene.h"
using namespace eng;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL line %d: %s  ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main() {
    const char* path = std::getenv("USER_CHAR");
    if (!path) { printf("ragdoll_user_test skipped (no USER_CHAR)\n"); return 0; }
    std::ifstream f(path, std::ios::binary);
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
    std::string err;
    FileReader rd = [](const std::string&, std::vector<uint8_t>&) { return false; };
    auto model = importModel("user_char.gltf", d.data(), d.size(), rd, &err);
    if (!model) { printf("import failed: %s\n", err.c_str()); return 1; }
    Scene sc;
    sc.proj.fps = 24; sc.proj.frameEnd = 120;
    int id = sc.addModel(std::move(model), path, "Allen");
    Object* o = sc.find(id);
    sc.evaluate(1);
    std::vector<int> bones = sc.boneNodes(*o);
    printf("bones: %zu\n", bones.size());
    const Model& m = *sc.models[o->model].model;
    std::vector<Vec3> p0(bones.size());
    for (size_t i = 0; i < bones.size(); i++) { sc.boneWorldPos(*o, bones[i], p0[i]); printf("  %-12s (%.2f %.2f %.2f) parent=%d\n", m.nodes[bones[i]].name.c_str(), p0[i].x, p0[i].y, p0[i].z, sc.boneParent(*o, bones[i])); }
    o->rag.enabled = true; o->rag.start = 10;
    for (int fr : {9, 10, 12, 14, 17, 20, 40, 70, 120}) {
        sc.evaluate((float)fr);
        float miny = 1e9f, maxy = -1e9f, maxStretch = 0;
        for (size_t i = 0; i < bones.size(); i++) {
            Vec3 p; sc.boneWorldPos(*o, bones[i], p);
            miny = std::min(miny, p.y); maxy = std::max(maxy, p.y);
            int par = sc.boneParent(*o, bones[i]);
            if (par >= 0) {
                size_t pi = 0; while (bones[pi] != par) pi++;
                Vec3 pp; sc.boneWorldPos(*o, par, pp);
                float L0 = length(p0[i] - p0[pi]), L1 = length(p - pp);
                maxStretch = std::max(maxStretch, std::fabs(L1 - L0) / std::max(0.05f, L0));
                CHECK(std::isfinite(L1), "nan");
            }
        }
        if (std::getenv("VERBOSE")) { for (size_t i = 0; i < bones.size(); i++) { Vec3 q; sc.boneWorldPos(*o, bones[i], q); printf("    %-11s %.2f %.2f %.2f\n", m.nodes[bones[i]].name.c_str(), q.x, q.y, q.z); } }
        printf("frame %3d: y range %.2f..%.2f  max bone-length change %.0f%%\n", fr, miny, maxy, maxStretch * 100);
        if (fr >= 10) CHECK(maxStretch < 0.25f, "bones stretch at frame %d: %.2f", fr, maxStretch);
        if (fr == 120) CHECK(miny > -0.12f && maxy < 1.4f, "final pose on floor: %.2f %.2f", miny, maxy);
    }
    printf(fails ? "FAILED %d\n" : "ragdoll user test OK\n", fails);
    return fails ? 1 : 0;
}
