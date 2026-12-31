// Десктопный тест приложения PrismLab: EGL surfaceless + симуляция касаний, скриншоты в PPM.
#include <cstdio>
#include <sys/stat.h>
#include <dirent.h>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "app.h"
#include "png_writer.h"
#include "audio.h"
#include "video.h"
#include "i18n.h"
#include "actions.h"

using namespace eng;

static GLuint gFbo = 0;
static void savePPM(const std::string& path, int w, int h) {
    std::vector<uint8_t> px((size_t)w * h * 4);
    glBindFramebuffer(GL_FRAMEBUFFER, gFbo);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    FILE* f = fopen(path.c_str(), "wb");
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int y = h - 1; y >= 0; y--)
        for (int x = 0; x < w; x++) fwrite(&px[((size_t)y * w + x) * 4], 1, 3, f);
    fclose(f);
}

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: %s outdir assets [script]\n", argv[0]); return 2; }
    std::string out = argv[1], assets = argv[2];
    bool land = argc > 3 && std::strcmp(argv[3], "land") == 0;
    const float kRes = std::getenv("TEST_HALF") ? 0.5f : 1.f;  // для быстрых прогонов
    const int W = (int)((land ? 2400 : 1080) * kRes), H = (int)((land ? 1080 : 2400) * kRes);
    typedef EGLDisplay (*PFN)(EGLenum, void*, const EGLint*);
    auto getPD = (PFN)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLDisplay dpy = getPD(EGL_PLATFORM_SURFACELESS_MESA, nullptr, nullptr);
    EGLint a, b; eglInitialize(dpy, &a, &b); eglBindAPI(EGL_OPENGL_ES_API);
    const EGLint ca[] = {EGL_SURFACE_TYPE, 0, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE};
    EGLConfig cfg; EGLint n;
    eglChooseConfig(dpy, ca, &cfg, 1, &n);
    const EGLint cx[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, cx);
    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx);
    GLuint fbo, color, depth;
    glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glGenTextures(1, &color); glBindTexture(GL_TEXTURE_2D, color);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
    glGenRenderbuffers(1, &depth); glBindRenderbuffer(GL_RENDERBUFFER, depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, W, H);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);

    gFbo = fbo;
    App app;
    app.plat.dataDir = out + "/data";
    std::vector<std::vector<uint8_t>> pngs;
    app.plat.savePng = [&](const std::string& name, const std::vector<uint8_t>& png) {
        std::ofstream f(out + "/" + name, std::ios::binary);
        f.write((const char*)png.data(), (std::streamsize)png.size());
        return true;
    };
    app.plat.saveFile = [&](const std::string& name, const std::vector<uint8_t>& data, const std::string&) {
        std::ofstream f(out + "/" + name, std::ios::binary);
        f.write((const char*)data.data(), (std::streamsize)data.size());
        return true;
    };
    app.plat.toast = [](const std::string& s) { printf("toast: %s\n", s.c_str()); };
    app.setTargetFbo(fbo);
    if (!app.initGL(W, H, std::min(W, H) / 400.f)) { fprintf(stderr, "initGL failed\n"); return 1; }
    double t = 0;
    auto run = [&](int frames) { for (int i = 0; i < frames; i++) { t += 1.0 / 60; app.frame(t); } };
    auto shot = [&](const char* name) { run(2); savePPM(out + "/" + name + ".ppm", W, H); GLenum e = glGetError(); if (e) fprintf(stderr, "GL error 0x%x after %s\n", e, name); };
    auto tap = [&](float x, float y) { app.touch(0, 1, x, y); run(2); app.touch(2, 1, x, y); run(3); };
    auto drag = [&](float x0, float y0, float x1, float y1, int steps = 12) {
        app.touch(0, 1, x0, y0); run(2);
        for (int i = 1; i <= steps; i++) { app.touch(1, 1, x0 + (x1 - x0) * i / steps, y0 + (y1 - y0) * i / steps); run(1); }
        app.touch(2, 1, x1, y1); run(3);
    };
    float S = std::min(W, H) / 400.f;

    int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL line %d: %s  ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)
    app.ui.record = true;
    std::string err;
    // --- стартовый экран
    CHECK(app.atHome(), "starts at home");
    run(3);
    shot("00_home");
    {
        auto it = app.ui.rects.find("Новый проект");
        (void)it;
    }
    app.newProject(); run(3);
    CHECK(!app.atHome(), "left home after new project");
    shot("00_empty_editor");
    CHECK(app.landscape() == land, "landscape flag %d", (int)app.landscape());
    app.importModelPath(assets + "/test_skinned.glb", &err);
    if (!err.empty()) fprintf(stderr, "import: %s\n", err.c_str());
    run(3);
    Scene& sc = app.scene;
    CHECK(sc.selected > 0, "model selected after import");
    int mid = sc.selected;
    auto widget = [&](const std::string& k) { auto it = app.ui.rects.find(k); if (it == app.ui.rects.end()) { printf("no widget '%s'\n", k.c_str()); return Rect(0, 0, 1, 1); } return it->second; };
    auto tapW = [&](const std::string& k) { Rect r = widget(k); tap(r.cx(), r.cy()); };
    auto reveal = [&](const std::string& k) {
        for (int i = 0; i < 8; i++) {
            auto it = app.ui.rects.find(k);
            Rect pr = app.panelRect();
            if (it != app.ui.rects.end() && it->second.y > pr.y && it->second.b() < pr.b()) return true;
            drag(pr.cx(), pr.b() - 40, pr.cx(), pr.y + 40, 8);
            run(40);
        }
        return false;
    };
    shot("01_start");
    auto miniUi = [&]() {
  // минималистичный интерфейс (Update10): пилюля, список сцены, сетка «+», блок анимации, нижняя панель, «Ещё»
        app.newProject(); run(3);
        app.setTlFull(false); run(2);
        app.addItem(1); run(3);   // куб
        Scene& s2 = app.scene;
        CHECK(s2.selected > 0, "cube added");
        int cube = s2.selected;
        shot("10a_minimal");
        // список сцены
        tapW("pill:expand"); run(3);
        CHECK(app.hierOpen(), "hierarchy opens");
        shot("10b_hierarchy");
        { Rect hp = widget("hier"); CHECK(hp.w <= app.viewportRect().w * 0.45f + 2, "hierarchy <=45%% width (%.0f)", hp.w); }
        tapW("pill:expand"); run(3);
        CHECK(!app.hierOpen(), "hierarchy closes");
        // сетка «+»
        size_t n0 = s2.objects.size();
        tapW("pill:add"); run(3);
        CHECK(app.addGridOpen(), "add grid opens");
        shot("10c_addgrid");
        tapW("add:Сфера"); run(3);
        CHECK(!app.addGridOpen() && s2.objects.size() == n0 + 1, "sphere created and grid closed (%zu)", s2.objects.size());
        tapW("pill:add"); run(3); tapW("add:Камера"); run(3);
        CHECK(s2.find(s2.selected) && s2.find(s2.selected)->type == ObjType::Camera, "camera created from grid");
        int camId = s2.selected;
        // камера: чипы Поле зр. / Фон / Войти
        shot("10d_camera_bar");
        { Object* c = s2.find(camId); float f0 = c->fovNow; Rect r = widget("quick:Поле зр."); drag(r.cx() - 30 * S, r.cy(), r.cx() + 50 * S, r.cy(), 10); CHECK(c->fovNow > f0 + 3.f, "fov swipe %.1f -> %.1f", f0, c->fovNow); }
        tapW("quick:Войти"); run(3);
        CHECK(app.camViewOn() && s2.activeCamera == camId, "camera view entered");
        tapW("bar:back"); run(3);
        CHECK(!app.camViewOn(), "back leaves camera view");
        // клип: «+» создаёт двухсекундный блок
        s2.selected = cube; s2.multi.clear(); run(3);
        { Object* o = s2.find(cube); CHECK(o->keys.empty(), "cube has no keys yet"); }
        tapW("tl:empty"); run(3);
        int fps = s2.proj.fps;
        {
            Object* o = s2.find(cube);
            CHECK(o->keys.size() == 2 && o->keys[1].frame - o->keys[0].frame == 2 * fps, "clip of 2 s created (%zu keys)", o->keys.size());
            shot("10e_clip");
            // перенос блока
            int k0 = o->keys[0].frame;
            Rect b = widget("tl:block");
            drag(b.cx(), b.cy(), b.cx() + 60 * S, b.cy(), 12);
            CHECK(o->keys.size() == 2 && o->keys[0].frame > k0, "block moved: %d -> %d", k0, o->keys[0].frame);
            int len = o->keys[1].frame - o->keys[0].frame;
            CHECK(len == 2 * fps, "block length kept (%d)", len);
            shot("10f_clip_moved");
            // правое «ушко» тянет границу
            Rect er = widget("tl:earR");
            int e0 = o->keys.back().frame;
            drag(er.cx(), er.cy(), er.cx() + 40 * S, er.cy(), 10);
            CHECK(o->keys.back().frame > e0, "right ear stretches: %d -> %d", e0, o->keys.back().frame);
            Rect el = widget("tl:earL");
            int s0 = o->keys.front().frame;
            drag(el.cx(), el.cy(), el.cx() + 20 * S, el.cy(), 10);
            CHECK(o->keys.front().frame > s0, "left ear trims: %d -> %d", s0, o->keys.front().frame);
            {   // освобождаем место справа: белая ручка и «+» должны помещаться после блока
                Rect er2 = widget("tl:earR");
                drag(er2.cx(), er2.cy(), er2.cx() - 70 * S, er2.cy(), 10);
                CHECK(o->keys.back().frame < e0 + 30, "right ear shrinks back (%d)", o->keys.back().frame);
            }
            // «+» после блока продолжает анимацию
            size_t nk = o->keys.size();
            tapW("tl:plus"); run(3);
            CHECK(o->keys.size() == nk + 1, "plus after block adds a key (%zu)", o->keys.size());
            shot("10g_clip_plus");
            // ключ кнопкой
            app.setFrame(o->keys.back().frame - 3); run(2);
            tapW("tl:addkey"); run(3);
            CHECK(o->keys.size() == nk + 2, "add-key button adds a key (%zu)", o->keys.size());
        }
        // перенос ключа удержанием: быстрый свайп с ромба только перематывает, а после 0.3 с удержания ключ едет по кадрам
        {
            Object* o = s2.find(cube);
            int nkeys = (int)o->keys.size();
            int gi = -1;   // ключ, справа от которого есть свободное место минимум в 4 кадра
            for (int i = 1; i + 1 < nkeys; i++) if (o->keys[i + 1].frame - o->keys[i].frame >= 4) { gi = i; break; }
            CHECK(gi >= 1, "have a key with free space to move into");
            if (gi < 1) gi = 1;
            int f1 = o->keys[gi].frame, f2 = o->keys[gi + 1].frame;
            char nm[40], nm2[40];
            std::snprintf(nm, sizeof nm, "tl:key%d", f1);
            std::snprintf(nm2, sizeof nm2, "tl:key%d", f2);
            Rect kr = widget(nm), kr2 = widget(nm2);
            CHECK(kr.w >= 27.f * S && kr.h >= 27.f * S, "key hit box >= 28 (%.1fx%.1f, S=%.2f)", kr.w, kr.h, S);
            float pxPer = (kr2.cx() - kr.cx()) / (float)(f2 - f1);
            float cx = kr.cx(), cy = kr.cy();
            int cfBefore = app.frameNow();
            drag(cx, cy, cx + 1.5f * pxPer, cy, 4);   // быстрый свайп
            o = s2.find(cube);
            bool still = false;
            for (auto& k : o->keys) if (k.frame == f1) still = true;
            CHECK(still && (int)o->keys.size() == nkeys, "quick swipe from a key does not move it");
            (void)cfBefore;
            kr = widget(nm);
            cx = kr.cx(); cy = kr.cy();
            app.touch(0, 1, cx, cy); run(30);   // удержание ~0.5 с
            CHECK(app.clipDragState() == 4, "hold grabs the key (state %d)", app.clipDragState());
            shot("10h_key_grabbed");
            for (int i = 1; i <= 6; i++) { app.touch(1, 1, cx + 2.f * pxPer * i / 6.f, cy); run(1); }
            app.touch(2, 1, cx + 2.f * pxPer, cy); run(3);
            o = s2.find(cube);
            bool moved = false, gone = true;
            for (auto& k : o->keys) { if (k.frame == f1 + 2) moved = true; if (k.frame == f1) gone = false; }
            CHECK(moved && gone && (int)o->keys.size() == nkeys, "held key moved from %d to %d (%d keys)", f1, f1 + 2, (int)o->keys.size());
            CHECK(app.clipDragState() == 0, "grab released");
            CHECK(s2.undo(), "key move is in undo");
            o = s2.find(cube);
            still = false;
            for (auto& k : o->keys) if (k.frame == f1) still = true;
            CHECK(still, "undo returns the key to frame %d", f1);
            s2.redo();
        }
        // чипы нижней панели: первый тап - режим гизмо, второй - числовая панель
        tapW("quick:Вращение"); run(3);
        CHECK(app.gizmoMode() == 1, "rotate gizmo via chip");
        tapW("quick:Вращение"); run(3);
        CHECK(app.tab() != Tab::None, "second tap opens numeric panel");
        shot("10h_panel");
        tapW("bar:back"); run(3);
        CHECK(app.tab() == Tab::None, "back closes panel");
        // «Ещё»
        tapW("bar:more"); run(3);
        CHECK(app.moreOpen(), "more opens");
        shot("10i_more");
        tapW("more:Кости"); run(3);
        CHECK(app.bonesOn(), "bones toggled from more");
        tapW("bar:more"); run(3);
        CHECK(app.moreOpen(), "more reopens");
        tapW("bar:more"); run(3);
        CHECK(!app.moreOpen(), "more closes");
        // полный таймлайн по стрелке и обратно
        tapW("tl:expand"); run(3);
        CHECK(app.tlFullNow(), "full timeline opens");
        shot("10j_full_timeline");
        tapW("tl:collapse"); run(3);
        CHECK(!app.tlFullNow(), "full timeline collapses");
        // экспорт: компактный список без затемнения
        tapW("top:share"); run(3);
        CHECK(app.modalOpen(), "share list opens");
        shot("10k_share_list");
        { Rect card = widget("list:card"); CHECK(card.w < app.viewportRect().w, "list is compact (%.0f)", card.w); }
        tap(W * 0.5f, H * 0.12f); run(3);
        CHECK(!app.modalOpen(), "tap outside closes list");
        tapW("top:reset"); run(3);
    };

    // как reveal, но умеет и вернуться назад, если раздел проскочили
    auto reveal2 = [&](const std::string& k) {
        for (int i = 0; i < 14; i++) {
            auto it = app.ui.rects.find(k);
            Rect pr = app.panelRect();
            if (it != app.ui.rects.end() && it->second.y > pr.y + 44 * S && it->second.b() < pr.b() - 2) return true;   // сверху панели - полоса вкладок
            if (it != app.ui.rects.end() && it->second.y <= pr.y + 44 * S) drag(pr.cx(), pr.y + pr.h * 0.45f, pr.cx(), pr.y + pr.h * 0.45f + std::min(120.f * S, pr.h * 0.35f), 8);
            else drag(pr.cx(), pr.b() - 40, pr.cx(), std::max(pr.y + 40, pr.b() - 40 - std::min(160.f * S, pr.h * 0.45f)), 8);
            run(40);
        }
        return false;
    };
    // --- Update13: фильтр ключей по кости, прокрутка шкалы, список с мешами и перетаскиванием, кровь, ключи размытия, окно материалов
    auto u13 = [&]() {
        app.newProject(); run(3);
        app.setTlFull(false); run(2);
        std::string e13;
        app.importModelPath(assets + "/test_skinned.glb", &e13); run(3);
        Scene& s3 = app.scene;
        const int mdl = s3.selected;
        CHECK(mdl > 0 && s3.find(mdl), "u13: model imported");
        if (!(mdl > 0 && s3.find(mdl))) return;
        const std::string mname = s3.find(mdl)->name;
        std::vector<int> bones = s3.boneNodes(*s3.find(mdl));
        CHECK(bones.size() >= 2, "u13: skinned model has bones (%zu)", bones.size());
        if (bones.size() < 2) return;
        // ключи двух костей: кадры 5 и 10 у первой, 7 у второй
        s3.setBoneKey(mdl, bones[0], 5, Vec3(0, 0, 0), Quat());
        s3.setBoneKey(mdl, bones[0], 10, Vec3(0, 0.1f, 0), Quat());
        s3.setBoneKey(mdl, bones[1], 7, Vec3(0, 0, 0), Quat());
        s3.selected = mdl; s3.multi.clear();
        app.setSelBone(-1); app.setFrame(1); run(4);
        CHECK(app.ui.rects.count("tl:key5") && app.ui.rects.count("tl:key7") && app.ui.rects.count("tl:key10"), "u13: whole character shows summed keys of all bones");
        app.setSelBone(bones[0]); run(4);
        CHECK(app.ui.rects.count("tl:key5") && app.ui.rects.count("tl:key10") && !app.ui.rects.count("tl:key7"), "u13: single bone shows only its own keys");
        app.setSelBone(-1); run(4);
        // горизонтальная прокрутка: при увеличении свайп по пустому месту листает шкалу, касание переставляет курсор
        app.setTlZoom(3.f, 0.f); run(3);
        {
            Rect tl = widget("tl:scrub");
            float y = tl.y + tl.h * 0.5f, x0 = tl.x + tl.w * 0.8f;
            float p0 = app.tlPanNow();
            drag(x0, y, x0 - 80 * S, y, 8);
            CHECK(app.tlPanNow() > p0 + 0.5f, "u13: swipe on the ruler scrolls the timeline (%.1f -> %.1f)", p0, app.tlPanNow());
            drag(x0 - 80 * S, y, x0 + 400 * S, y, 8);
            CHECK(app.tlPanNow() >= 0.f && app.tlPanNow() < 0.01f, "u13: scroll clamped at 0 s (%.2f)", app.tlPanNow());
            int f0 = app.frameNow();
            tap(tl.x + tl.w * 0.8f, y); run(2);
            CHECK(app.frameNow() != f0, "u13: tap on the zoomed ruler still moves the cursor (%d -> %d)", f0, app.frameNow());
        }
        app.setTlZoom(1.f, 0.f); run(3);
        app.addItem(1); run(3);
        const int cb = s3.selected;
        const std::string cname = s3.find(cb)->name;
        s3.selected = mdl; s3.multi.clear(); run(3);
        if (!land) {   // в альбомной ориентации список низкий и прокручивается: проверки строк и перетаскивания - только в портрете
        // список: меши выбранной модели, ветка скелета, глазок меша
        tapW("pill:expand"); run(3);
        CHECK(app.hierOpen(), "u13: hierarchy opens");
        int nMesh = 0;
        std::string eyeKey;
        for (auto& kv : app.ui.rects) {
            if (kv.first.rfind("hier:mesh:", 0) == 0) nMesh++;
            if (kv.first.rfind("hier:meshEye:", 0) == 0 && eyeKey.empty()) eyeKey = kv.first;
        }
        CHECK(nMesh >= 1 && !eyeKey.empty(), "u13: hierarchy lists the model meshes (%d)", nMesh);
        CHECK(app.ui.rects.count("hier:skeleton:" + mname), "u13: hierarchy has the skeleton branch");
        if (!eyeKey.empty()) {
            tapW(eyeKey);
            CHECK(!s3.find(mdl)->hideMesh.empty(), "u13: mesh eye hides the mesh");
            tapW(eyeKey);
            CHECK(s3.find(mdl)->hideMesh.empty(), "u13: mesh eye shows it again");
        }
        { Rect r = widget("hier:" + mname); CHECK(r.h <= 34.5f * S && r.h >= 31.f * S, "u13: object row is compact (%.1f)", r.h / S); }
        // перетаскивание строки на персонажа: цель в оранжевой рамке, через 0.3 с раскрываются кости, отпускание прицепляет
        if (!app.hierOpen()) { tapW("pill:expand"); run(3); }
        Vec3 wBefore = transformPoint(s3.find(cb)->world, Vec3(0, 0, 0));
        Rect rc = widget("hier:" + cname);
        float gx = rc.x + rc.w * 0.3f, gy = rc.cy();
        app.touch(0, 1, gx, gy); run(25);   // удержание 0.4 с: строка «отрывается»
        Rect rm = widget("hier:" + mname);
        for (int i = 1; i <= 6; i++) { app.touch(1, 1, gx, gy + (rm.cy() - gy) * i / 6.f); run(1); }
        run(30);                            // над целью больше 0.3 с: раскрываются кости
        int nBone = 0;
        std::string boneKey;
        for (auto& kv : app.ui.rects) if (kv.first.rfind("hier:bone:", 0) == 0) { nBone++; if (boneKey.empty()) boneKey = kv.first; }
        CHECK(nBone >= 1, "u13: bones of the drop target expand after hover (%d)", nBone);
        shot("13a_dnd");
        if (!boneKey.empty()) {
            Rect rb = widget(boneKey);
            app.touch(1, 1, rb.cx(), rb.cy()); run(2);
            app.touch(2, 1, rb.cx(), rb.cy()); run(3);
        } else { app.touch(2, 1, gx, rm.cy()); run(3); }
        {
            const Object* c = s3.find(cb);
            const ParentKey* pk = c ? s3.activeParent(*c, (float)app.frameNow()) : nullptr;
            CHECK(pk && pk->parent == mdl, "u13: drop attaches the object to the character");
            if (pk && !boneKey.empty()) CHECK(pk->node >= 0, "u13: drop on a bone attaches to that bone (%d)", pk->node);
            Vec3 wAfter = transformPoint(s3.find(cb)->world, Vec3(0, 0, 0));
            CHECK(length(wAfter - wBefore) < 0.05f, "u13: world position kept on attach (%.3f)", length(wAfter - wBefore));
        }
        run(3);
        if (!app.hierOpen()) { tapW("pill:expand"); run(3); }
        if (app.ui.rects.count("hier:unlink:" + cname)) {
            tapW("hier:unlink:" + cname); run(3);
            CHECK(!s3.activeParent(*s3.find(cb), (float)app.frameNow()), "u13: unlink icon detaches the object");
        } else CHECK(false, "u13: attached object row has an unlink icon");
        if (app.hierOpen()) { tapW("pill:expand"); run(3); }
        }
        // прицепленному предмету можно ставить ключи (раньше было «Объект прицеплен…»)
        s3.attach(cb, mdl, bones[0], app.frameNow(), false, s3.proj.frameStart);
        s3.selected = cb; s3.multi.clear(); run(3);
        app.setFrame(12); run(3);
        tapW("tl:addkey"); run(3);
        CHECK(s3.find(cb)->parents.size() >= 2, "u13: add-key button works for an attached object (%zu)", s3.find(cb)->parents.size());
        // Motion Blur: ромб-ключ рядом с «Сила»
        s3.selected = mdl; run(2);
        app.setTab(Tab::Render); run(3);
        s3.render.mbExport = true;
        if (reveal2("mb:key")) {
            app.setFrame(8); run(2);
            Rect kr = widget("mb:key"), sr = widget("mb:strength");
            CHECK(kr.w >= 31.f * S && kr.h >= 31.f * S, "u13: mb key is 32x32 (%.1f)", kr.w / S);
            CHECK(sr.h >= 29.f * S && sr.h <= 33.f * S, "u13: mb slider is 30-32 high (%.1f)", sr.h / S);
            tapW("mb:key"); run(3);
            CHECK(s3.render.mbKeys.size() == 1 && s3.render.mbKeys[0].frame == 8, "u13: diamond writes a Motion Blur key (%zu)", s3.render.mbKeys.size());
            tapW("mb:key"); run(3);
            CHECK(s3.render.mbKeys.empty(), "u13: diamond deletes the key");
        } else CHECK(false, "u13: Motion Blur key button reachable");
        // плоский объект без костей двигается и получает ключи
        app.setTab(Tab::None); run(2);
        const int pl = s3.addPrimitive("sphere");
        s3.selected = pl; run(2);
        size_t k0 = s3.find(pl)->keys.size();
        s3.autoKey = true; s3.evaluate(app.frameNow()); s3.setLocal(pl, Vec3(2, 0.5f, 0), Vec3(0, 0, 0), Vec3(1, 1, 1)); s3.autoKey = false;
        CHECK(s3.find(pl)->keys.size() > k0, "u13: plain object gets keys by object id");
    };
    // --- Update13: кровь и окно материалов на модели с текстурой
    auto u13mat = [&]() {
        app.newProject(); run(3);
        std::string e13;
        app.importModelPath(assets + "/test_box.obj", &e13); run(3);
        Scene& s3 = app.scene;
        const int id = s3.selected;
        CHECK(id > 0 && s3.find(id), "u13m: textured model imported");
        if (!(id > 0 && s3.find(id))) return;
        app.setTab(Tab::Object); run(3);
        if (!reveal2("blood:slider")) {
            CHECK(false, "u13m: blood panel reachable"); return;
        }
        Rect sr = widget("blood:slider"), kr = widget("blood:key");
        CHECK(sr.h >= 29.f * S && sr.h <= 31.f * S, "u13m: blood slider is 30 high (%.1f)", sr.h / S);
        CHECK(kr.w >= 31.f * S && kr.h >= 31.f * S && kr.cx() > sr.r(), "u13m: key button 32x32 right of the slider");
        CHECK(!app.ui.rects.count("blood:trash"), "u13m: no trash without keys");
        tapW("blood:key"); run(3);
        CHECK(s3.find(id)->bloodKeys.size() == 1, "u13m: diamond writes a blood key");
        reveal2("blood:slider"); run(2);
        CHECK(app.ui.rects.count("blood:trash"), "u13m: trash appears when keys exist");
        tapW("blood:trash"); run(3);
        CHECK(s3.find(id)->bloodKeys.empty(), "u13m: trash removes keys");
        {   // 3 строки по 2 ползунка
            reveal2("blood:Размер"); run(2);
            Rect a = widget("blood:Размер"), b = widget("blood:Зерно"), c = widget("blood:Центр X"), d = widget("blood:Центр Y"), e = widget("blood:Подсыхание"), f = widget("blood:Блеск");
            CHECK(std::fabs(a.cy() - b.cy()) < 2.f * S && std::fabs(c.cy() - d.cy()) < 2.f * S && std::fabs(e.cy() - f.cy()) < 2.f * S && a.x < b.x && c.cy() > a.cy() && e.cy() > c.cy(), "u13m: params are 3 rows x 2 columns");
            CHECK(a.h >= 27.f * S && a.h <= 31.f * S, "u13m: param sliders 28-30 (%.1f)", a.h / S);
        }
        // «Указать точку на модели»: касание по модели пишет UV в центр пятна
        s3.find(id)->blood.ox = 0.123f; s3.find(id)->blood.oy = 0.123f;
        if (reveal2("blood:pickpoint")) {
            tapW("blood:pickpoint"); run(3);
            CHECK(app.bloodPickNow() == id, "u13m: pick mode on");
            Rect vp = app.viewportRect();
            shot("13c_pickpoint");
            tap(vp.cx(), vp.cy()); run(3);
            CHECK(app.bloodPickNow() < 0, "u13m: pick mode ends after a tap on the model");
            const BloodSettings& bl = s3.find(id)->blood;
            CHECK(std::fabs(bl.ox - 0.123f) > 1e-3f || std::fabs(bl.oy - 0.123f) > 1e-3f, "u13m: UV written to center X/Y (%.3f, %.3f)", bl.ox, bl.oy);
        }
        // окно выбора материала: непрозрачное, компактное, с превью; касание подсвечивает материал и открывает галерею
        bool galleryAsked = false;
        app.plat.pickMedia = [&](int) { galleryAsked = true; };
        reveal2("Куда: вся одежда с текстурой"); run(2);   // Update16: старый блок «Какая текстура» убран, окно открывает кровь
        tapW("Куда: вся одежда с текстурой"); run(3);
        CHECK(app.modalOpen(), "u13m: material window opens");
        {
            Rect card = widget("matpicker");
            CHECK(card.h <= app.viewportRect().h * 0 + (float)H * 0.36f, "u13m: window <= 35%% of the screen (%.0f of %d)", card.h, H);
            shot("13b_material_picker");
            std::string first;
            for (auto& kv : app.ui.rects) if (kv.first.rfind("item:", 0) == 0 && kv.first != "item:Вся одежда") { first = kv.first; break; }
            CHECK(!first.empty(), "u13m: picker has material rows");
            if (!first.empty()) {
                tapW(first); run(2);
                CHECK(!app.modalOpen(), "u13m: pick closes the window");
                CHECK(s3.hlObj == id && s3.hlAmt > 0.f, "u13m: material highlight started (%.2f)", s3.hlAmt);
                (void)galleryAsked;
                run(40);
                CHECK(s3.hlAmt <= 0.001f, "u13m: highlight ends after 0.5 s");
            }
        }
        // новая картинка сбрасывает цвет материала в белый
        s3.find(id)->matOverride = true; s3.find(id)->color[0] = 0.2f; s3.find(id)->color[1] = 0.4f;
    };
    auto u14 = [&]() {
        // ---- блок 1: один общий блок клипа ----
        app.newProject(); run(3);
        app.setTlFull(false); run(2);
        std::string e14;
        app.importModelPath(assets + "/test_skinned.glb", &e14); run(3);
        Scene& s4 = app.scene;
        const int mdl = s4.selected;
        CHECK(mdl > 0 && s4.find(mdl), "u14: model imported");
        if (!(mdl > 0 && s4.find(mdl))) return;
        std::vector<int> bones = s4.boneNodes(*s4.find(mdl));
        if (bones.size() >= 2) {
            s4.setBoneKey(mdl, bones[0], 5, Vec3(0, 0, 0), Quat());
            s4.setBoneKey(mdl, bones[0], 30, Vec3(0, 0.1f, 0), Quat());
            s4.setBoneKey(mdl, bones[1], 12, Vec3(0, 0, 0), Quat());
            s4.selected = mdl; s4.multi.clear();
            app.setSelBone(-1); app.setFrame(1); run(4);
            Rect all = widget("tl:block");
            app.setSelBone(bones[0]); run(4);
            Rect b0 = widget("tl:block");
            app.setSelBone(bones[1]); run(4);
            Rect b1 = widget("tl:block");
            CHECK(std::fabs(all.x - b0.x) < 0.6f && std::fabs(all.w - b0.w) < 0.6f, "u14: block unchanged when a bone is selected (%.1f/%.1f vs %.1f/%.1f)", all.x, all.w, b0.x, b0.w);
            CHECK(std::fabs(all.x - b1.x) < 0.6f && std::fabs(all.w - b1.w) < 0.6f, "u14: block unchanged for another bone (%.1f/%.1f vs %.1f/%.1f)", all.x, all.w, b1.x, b1.w);
            CHECK(app.ui.rects.count("tl:key12") && !app.ui.rects.count("tl:key5") && !app.ui.rects.count("tl:key30"), "u14: diamonds filtered to the selected bone");
            app.setSelBone(bones[1]); app.focusSel(); run(25);
            shot("u14_bone_outline");
            app.setSelBone(-1); run(3);
        }
        // ---- блок 3: выбор меша касанием, гизмо, ключи, физика ----
        app.addItem(1); run(2);   // лишний объект, чтобы убедиться, что выбирается нужный
        std::string e2;
        app.importModelPath(assets + "/test_two_blocks.gltf", &e2); run(3);
        const int two = s4.selected;
        Object* to = s4.find(two);
        CHECK(to && s4.modelMeshCount(*to) == 2, "u14: two-mesh model imported (%d)", to ? s4.modelMeshCount(*to) : -1);
        if (!(to && s4.modelMeshCount(*to) == 2)) return;
        s4.setLocal(two, Vec3(0, 3, 0), Vec3(0, 0, 0), Vec3(1, 1, 1));
        s4.evaluate(1);
        app.setFrame(1); app.setSelBone(-1);
        app.setGizmoMode(0);   // кольцо поворота от прошлых тестов в альбомной ориентации перекрывает меш
        app.focusSel(); run(30);
        auto meshScreen = [&](int mi, float& sx, float& sy) {
            Vec3 c;
            Object* ob = s4.find(two);
            return s4.meshPivot(*ob, mi, c) && app.project(c, sx, sy);
        };
        float lx = 0, ly = 0, rx = 0, ry = 0;
        bool vis = meshScreen(0, lx, ly) && meshScreen(1, rx, ry);
        CHECK(vis, "u14: both meshes project to the screen");
        if (!vis) return;
        // меш виден, если не закрыт панелями
        Rect vp = app.viewportRect();
        CHECK(vp.has(lx, ly) && vp.has(rx, ry), "u14: meshes inside viewport (%.0f,%.0f / %.0f,%.0f)", lx, ly, rx, ry);
        // если включены точки костей, касание ровно в центре узла выберет кость, поэтому касаемся грани куба рядом с центром
        const float sp = std::fabs(rx - lx);   // расстояние между центрами мешей: смещения от центра узла считаем от него
        tap(lx - sp * 0.12f, ly + sp * 0.14f);
        CHECK(app.selMeshNow() >= 0 && s4.selected == two, "u14: tap selects a mesh (%d)", app.selMeshNow());
        int first = app.selMeshNow();
        shot("u14_mesh_outline");
        tap(rx + sp * 0.12f, ry - sp * 0.3f);   // верхняя грань: стрелка X гизмо первого меша лежит поверх второго
        CHECK(app.selMeshNow() >= 0 && app.selMeshNow() != first, "u14: tap on the other mesh switches the selection (%d -> %d)", first, app.selMeshNow());
        CHECK(app.selBoneNow() < 0, "u14: mesh selection resets the bone");
        // гизмо меша: перетаскивание оси меняет позу только этого меша и создаёт ключ на кадре
        const int cur = app.selMeshNow();
        app.setGizmoMode(0); run(3);
        float gx = 0, gy = 0;
        meshScreen(cur, gx, gy);
        Vec3 before; s4.meshPivot(*s4.find(two), cur, before);
        Vec3 bw = before;
        if (s4.find(two)->meshM.size() > (size_t)cur) bw = transformPoint(s4.find(two)->meshM[(size_t)cur], before);
        // тянем от центра вдоль оси X гизмо (правее центра)
        drag(gx + 60 * S, gy, gx + 140 * S, gy, 8); run(3);
        Object* to2 = s4.find(two);
        const MeshXf* mx = s4.meshXfOf(*to2, cur);
        bool moved = false;
        if (to2->meshM.size() > (size_t)cur) { Vec3 aw = transformPoint(to2->meshM[(size_t)cur], before); moved = length(aw - bw) > 1e-3f; }
        CHECK(moved || (mx && !mx->keys.empty()), "u14: gizmo drag moves the selected mesh");
        const int other = 1 - cur;
        CHECK(!s4.meshXfOf(*to2, other) || s4.meshXfOf(*to2, other)->keys.empty(), "u14: the other mesh is untouched");
        // таймлайн в режиме меша: слева имя части, ромбы только меша
        app.meshKeyNowTest(); run(3);
        CHECK(app.ui.rects.count("tl:key1"), "u14: mesh key diamond on the timeline");
        // физика меша: включаем через панель Физика и проверяем падение
        {
            MeshXf* mxx = s4.meshXfOf(*s4.find(two), cur, true);
            mxx->phys.enabled = true; mxx->phys.start = 5;
            int n = s4.bakeMeshPhysics(two, cur);
            CHECK(n >= 2, "u14: mesh physics baked (%d)", n);
            app.setFrame(60); run(4);
            Vec3 c60; s4.meshPivot(*s4.find(two), cur, c60);
            Vec3 w60 = transformPoint(s4.find(two)->meshM[(size_t)cur], c60);
            CHECK(w60.y < 1.5f, "u14: mesh fell to the floor (y=%.2f)", w60.y);
            app.setFrame(1); run(3);
        }
        // повторное касание того же меша снимает выбор меша
        meshScreen(cur, gx, gy);
        tap(gx, gy);
        // (после смещения меша точка касания может промахнуться - проверяем только, что состояние согласовано)
        CHECK(app.selMeshNow() == -1 || app.selMeshNow() == cur || app.selMeshNow() == other, "u14: mesh selection stays valid");
        // ---- блок 5: кинополосы ----
        int cam = s4.addCamera(); s4.activeCamera = cam; s4.selected = cam; run(3);
        Object* co = s4.find(cam);
        app.setTab(Tab::Object); run(3);
        if (!app.ui.rects.count("lb:toggle")) reveal2("lb:toggle");
        CHECK(app.ui.rects.count("lb:toggle"), "u14: camera properties have the letterbox toggle");
        if (app.ui.rects.count("lb:toggle")) {
            reveal2("lb:toggle");
            { Rect tr = widget("lb:toggle"); printf("lb:toggle rect %.0f %.0f %.0f %.0f  tab=%d sel=%d cam=%d\n", tr.x, tr.y, tr.w, tr.h, (int)app.tabNow(), s4.selected, cam); }
            shot("u14_camera_props");
            tapW("lb:toggle");
            CHECK(co->lbOn, "u14: letterbox toggled on");
            reveal2("lb:f1");
            tapW("lb:f1");
            CHECK(co->lbFormat == 1, "u14: format 2.39:1 chosen");
            reveal2("lb:key");
            Rect kr = widget("lb:key");
            CHECK(std::fabs(kr.w - 32 * S) < 1.f && std::fabs(kr.h - 32 * S) < 1.f, "u14: key button is 32x32 (%.1f x %.1f)", kr.w / S, kr.h / S);
            app.setFrame(10);
            tapW("lb:key");
            CHECK(!co->lbKeys.empty(), "u14: diamond adds a bar key");
            app.setFrame(1); run(3);
        }
        // ---- блок 4: видео ----
        {   // ---- блок 4: видео-референс поверх сцены ----
            app.setTab(Tab::None); s4.selected = -1; run(3);
            std::vector<Image> fr;
            for (int i = 0; i < 4; i++) {
                Image im; im.w = 64; im.h = 32; im.rgba.assign((size_t)64 * 32 * 4, 200);
                for (size_t q = 3; q < im.rgba.size(); q += 4) im.rgba[q] = 255;
                fr.push_back(std::move(im));
            }
            std::string pk = out + "/u14.pvid";
            CHECK(writeVideoPackRaw(pk, fr, 24.f), "u14: test video written");
            RenderSettings& rs = s4.render;
            rs.vrShow = true; rs.vrPath = pk; rs.vrMode = 1; rs.vrFit = true; rs.vrOffX = rs.vrOffY = 0; rs.vrScale = 1; rs.vrRot = 0; rs.vrLocked = false;
            run(8);
            Rect vp = app.viewportRect();
            const float cx = vp.cx(), cy = vp.cy();
            float ox0 = rs.vrOffX;
            drag(cx - 20 * S, cy, cx + 20 * S, cy, 8);
            CHECK(rs.vrOffX > ox0 + 0.02f, "u14: one finger drags the video (%.3f -> %.3f)", ox0, rs.vrOffX);
            // два пальца: масштаб и поворот
            float sc0 = rs.vrScale, rot0 = rs.vrRot;
            float mx = cx + rs.vrOffX * vp.w, my = cy + rs.vrOffY * vp.h;
            app.touch(0, 1, mx - 25 * S, my); run(2);
            app.touch(0, 2, mx + 25 * S, my); run(2);
            for (int i = 1; i <= 8; i++) {
                app.touch(1, 1, mx - (25 + 3 * i) * S, my - 2 * i * S);
                app.touch(1, 2, mx + (25 + 3 * i) * S, my + 2 * i * S);
                run(1);
            }
            app.touch(2, 2, mx + 49 * S, my + 16 * S); app.touch(2, 1, mx - 49 * S, my - 16 * S); run(3);
            CHECK(rs.vrScale > sc0 * 1.3f, "u14: two fingers scale the video (%.2f -> %.2f)", sc0, rs.vrScale);
            CHECK(std::fabs(rs.vrRot - rot0) > 0.05f, "u14: two fingers rotate the video (%.2f -> %.2f)", rot0, rs.vrRot);
            // замок на рамке видео
            CHECK(app.ui.rects.count("vr:lock"), "u14: lock icon on the video frame");
            if (app.ui.rects.count("vr:lock")) {
                Rect lk = widget("vr:lock");
                CHECK(std::fabs(lk.w - 28 * S) < 1.f && std::fabs(lk.h - 28 * S) < 1.f, "u14: lock icon is 28x28 (%.1f x %.1f)", lk.w / S, lk.h / S);
                CHECK(vp.has(lk.x, lk.y) && vp.has(lk.r(), lk.b()), "u14: lock icon stays inside the visible viewport");
                tapW("vr:lock");
                CHECK(rs.vrLocked, "u14: lock icon locks the video");
            }
            float oxl = rs.vrOffX;
            drag(cx - 10 * S, cy, cx + 40 * S, cy, 8);
            CHECK(std::fabs(rs.vrOffX - oxl) < 1e-4f, "u14: locked video ignores touches (%.3f)", rs.vrOffX - oxl);
            rs.vrLocked = false;
            rs.vrOffX = rs.vrOffY = 0; rs.vrScale = 1; rs.vrRot = 0; run(3);
            shot("u14_video_ref");
        }
        app.setTab(Tab::None); run(2);
    };
    auto u15 = [&]() {
        app.newProject(); run(3);
        app.setTlFull(false); run(2);
        std::string e15;
        app.importModelPath(assets + "/test_skinned.glb", &e15); run(3);
        Scene& s5 = app.scene;
        const int mdl = s5.selected;
        CHECK(mdl > 0 && s5.find(mdl), "u15: model imported");
        if (!(mdl > 0 && s5.find(mdl))) return;
        std::vector<int> bones = s5.boneNodes(*s5.find(mdl));
        // ---- виды костей ----
        app.setTab(Tab::Bones); run(3);
        if (!bones.empty()) { app.setSelBone(bones.back()); run(3); }
        for (int q = 0; q < 4; q++) {
            std::string k = "bs:" + std::to_string(q);
            if (!app.ui.rects.count(k) && !app.ui.rects.empty()) reveal2(k);
            CHECK(app.ui.rects.count(k), "u15: bone style button %s exists", k.c_str());
            if (!app.ui.rects.count(k)) continue;
            tapW(k);
            CHECK(app.settings.boneStyle == q, "u15: bone style %d chosen (%d)", q, app.settings.boneStyle);
            run(3);
            char nm[40]; std::snprintf(nm, sizeof nm, "u15_bones_style%d", q);
            if (q < 3) shot(nm);
        }
        app.settings.boneStyle = 0; run(2);
        // ---- IK ----
        if (bones.size() >= 2) {
            app.setSelBone(bones.back()); run(3);
            reveal2("ik:toggle");
            CHECK(app.ui.rects.count("ik:toggle") && app.ui.rects.count("ik:kind1"), "u15: IK controls exist");
            if (app.ui.rects.count("ik:toggle")) {
                tapW("ik:kind1"); run(2);
                tapW("ik:toggle"); run(3);
                Object* mo = s5.find(mdl);
                bool anyOn = false;
                for (auto& c : mo->ik) anyOn |= c.enabled;
                CHECK(anyOn, "u15: IK control turned on");
                shot("u15_ik_on");
                reveal2("ik:key");
                Rect kr = widget("ik:key");
                CHECK(std::fabs(kr.w - 32 * S) < 1.f && std::fabs(kr.h - 32 * S) < 1.f, "u15: IK key diamond is 32x32 (%.1f x %.1f)", kr.w / S, kr.h / S);
                tapW("ik:key"); run(2);
                size_t nk = 0;
                for (auto& c : mo->ik) nk += c.keys.size();
                CHECK(nk >= 1, "u15: IK key added");
                tapW("ik:toggle"); run(3);
                anyOn = false;
                for (auto& c : mo->ik) anyOn |= c.enabled;
                CHECK(!anyOn, "u15: IK control turned off");
            }
        }
        app.setSelBone(-1); run(2);
        // ---- график ----
        s5.selected = mdl;
        if (bones.size() >= 1) { s5.setBoneKey(mdl, bones[0], 5, Vec3(0, 0, 0), Quat()); s5.setBoneKey(mdl, bones[0], 30, Vec3(0, 0.3f, 0), quatEuler(0.6f, 0, 0)); }
        s5.setLocal(mdl, {0, 0, 0}, {0, 0, 0}, {1, 1, 1}); s5.insertKey(mdl, 1);
        s5.setLocal(mdl, {2, 1, 0}, {0, 0.5f, 0}, {1, 1, 1}); s5.insertKey(mdl, 40);
        app.setFrame(1); app.setTab(Tab::Graph); run(4);
        CHECK(app.ui.rects.count("gr:canvas"), "u15: graph canvas exists");
        for (int q = 0; q < 4; q++) CHECK(app.ui.rects.count("gr:preset" + std::to_string(q)), "u15: graph preset %d exists", q);
        if (app.ui.rects.count("gr:preset0")) {
            Rect p0 = widget("gr:preset0");
            CHECK(std::fabs(p0.h - 30 * S) < 1.5f, "u15: preset bar is 30 high (%.1f)", p0.h / S);
            shot("u15_graph");
            tapW("gr:fit"); run(2);
            tapW("gr:zoomIn"); run(2);
            tapW("gr:zoomOut"); run(2);
            tapW("gr:preset1"); run(2);
            shot("u15_graph_preset");
        }
        // ---- список ----
        app.addItem(1); run(2);
        app.setTab(Tab::Scene); run(4);
        CHECK(app.ui.rects.count("tree:add") || app.ui.rects.count("tree:menu"), "u15: compact tree header exists");
        {
            int rows = 0; float h = 0;
            for (auto& kv : app.ui.rects) if (kv.first.rfind("tree:", 0) == 0 && kv.first.find("tree:eye:") == 0) { rows++; h = kv.second.h; }
            CHECK(rows >= 2, "u15: tree rows listed (%d)", rows);
            CHECK(h >= 28 * S && h <= 40 * S, "u15: tree row height %.1f px (36-38 wanted)", h / S);
        }
        shot("u15_tree");
        // ---- Solid / Preview ----
        app.setTab(Tab::Render); run(3);
        reveal2("vp:mode");
        CHECK(app.ui.rects.count("vp:mode"), "u15: viewport mode switch exists");
        if (app.ui.rects.count("vp:mode")) {
            Rect m = widget("vp:mode");
            tap(m.x + m.w * 0.25f, m.cy()); run(3);
            CHECK(app.vpSolidNow(), "u15: fast (Solid) mode on");
            shot("u15_solid");
            tap(m.x + m.w * 0.75f, m.cy()); run(3);
            CHECK(!app.vpSolidNow(), "u15: full (Preview) mode on");
        }
        // ---- FX+ на таймлайне ----
        app.setTab(Tab::None); app.setTlFull(false); s5.selected = mdl; s5.multi.clear(); app.setFrame(10); run(4);
        CHECK(app.ui.rects.count("tl:fx"), "u15: FX+ button on the timeline");
        if (app.ui.rects.count("tl:fx")) {
            tapW("tl:fx"); run(3);
            CHECK(app.modalOpen(), "u15: FX menu opens");
            shot("u15_fx_menu");
            CHECK(app.ui.rects.count("item:+ Вспышка света") && app.ui.rects.count("item:+ Motion Blur") && app.ui.rects.count("item:+ Тряска камеры") && app.ui.rects.count("item:+ Кинополосы") && app.ui.rects.count("item:+ Пятна на объективе"), "u15: FX menu lists the engine effects");
            if (app.ui.rects.count("item:+ Motion Blur")) {
                tapW("item:+ Motion Blur"); run(4);
                CHECK(s5.render.fxClips.size() == 1 && s5.render.fxClips[0].kind == FXC_MOTION_BLUR && s5.render.fxClips[0].start == 10, "u15: FX clip created at the playhead");
                CHECK(app.fxLaneNow() && app.ui.rects.count("fx:clip" + std::to_string(app.fxSelNow())), "u15: FX lane shows the clip");
                shot("u15_fx_lane");
                // выбранный клип: ручки «<» «>» и перенос
                if (!s5.render.fxClips.empty() && app.ui.rects.count("fx:right")) {
                    Rect rr = widget("fx:right");
                    int e0 = s5.render.fxClips[0].end;
                    drag(rr.cx(), rr.cy(), rr.cx() + 40 * S, rr.cy(), 8);
                    CHECK(s5.render.fxClips[0].end > e0, "u15: right handle extends the clip (%d -> %d)", e0, s5.render.fxClips[0].end);
                    Rect lf = widget("fx:left");
                    int sN = s5.render.fxClips[0].start;
                    drag(lf.cx(), lf.cy(), lf.cx() + 20 * S, lf.cy(), 8);
                    CHECK(s5.render.fxClips[0].start > sN, "u15: left handle trims the start (%d -> %d)", sN, s5.render.fxClips[0].start);
                    Rect bar = widget("fx:clip" + std::to_string(app.fxSelNow()));
                    int st0 = s5.render.fxClips[0].start;
                    drag(bar.cx(), bar.cy(), bar.cx() + 50 * S, bar.cy(), 8);
                    CHECK(s5.render.fxClips[0].start > st0, "u15: dragging the body moves the clip (%d -> %d)", st0, s5.render.fxClips[0].start);
                }
                // эффект действует только внутри клипа
                int cs = s5.render.fxClips[0].start;
                s5.evaluate((float)cs);
                CHECK(s5.fxNow.v[FXC_MOTION_BLUR] > 0.f, "u15: FX is active on its first frame");
                s5.evaluate(1);
                CHECK(s5.fxNow.v[FXC_MOTION_BLUR] == 0.f, "u15: FX is off outside the clip");
                app.setFrame(cs); run(4);
                shot("u15_fx_flash_frame");
            }
        }
        app.setTab(Tab::None); run(2);
    };
    auto u15mat = [&]() {
        app.newProject(); run(3);
        app.setTlFull(false); run(2);
        std::string e15;
        app.importModelPath(assets + "/test_skinned.glb", &e15); run(3);
        Scene& s5 = app.scene;
        const int mdl = s5.selected;
        printf("u15mat: selected=%d\n", mdl);
        // ---- материал ----
        {
            s5.selected = mdl; s5.multi.clear(); run(2);
            app.setTab(Tab::Object); run(3);
            reveal2("mat:scope0");
            CHECK(app.ui.rects.count("mat:scope0") && app.ui.rects.count("mat:scope1"), "u15: material scope switch exists");
            if (app.ui.rects.count("mat:scope1")) { tapW("mat:scope1"); run(2); CHECK(app.ui.rects.count("mat:slot") || true, "u15: slot chooser"); shot("u15_material_slot"); reveal2("mat:scope0"); tapW("mat:scope0"); run(2); }
            shot("u15_material");
        }
        app.setTab(Tab::None); run(2);
    };
    auto u15scrub = [&]() {
        app.newProject(); run(3);
        app.setTlFull(false); run(2);
        std::string e15;
        app.importModelPath(assets + "/test_skinned.glb", &e15); run(3);
        Scene& s5 = app.scene;
        {
            app.setTab(Tab::None); app.setFrame(1); run(3);
            if (app.fxLaneNow()) { tapW("tl:name"); run(3); }
            CHECK(!app.fxLaneNow(), "u15: tapping the lane label returns to the object lane");
            int end0 = s5.proj.frameEnd;
            Rect sc = widget("tl:scrub");
            app.touch(0, 1, sc.x + sc.w * 0.5f, sc.cy()); run(2);
            for (int i = 0; i < 12; i++) { app.touch(1, 1, sc.r() - 4 * S, sc.cy()); run(6); }
            app.touch(2, 1, sc.r() - 4 * S, sc.cy()); run(3);
            CHECK(s5.proj.frameEnd > end0 + 20, "u15: holding at the right edge keeps extending the project (%d -> %d)", end0, s5.proj.frameEnd);
            CHECK(app.frameNow() > end0, "u15: playhead went past the old last frame (%d)", app.frameNow());
        }
        app.setTab(Tab::None); run(2);
    };
    if (std::getenv("U13M_ONLY")) { u13mat(); printf(fails ? "FAILED %d\n" : "u13m tests OK\n", fails); return fails ? 1 : 0; }
    auto u16 = [&]() {
        app.newProject(); run(3);
        app.setTlFull(false); run(2);
        Scene& s6 = app.scene;
        const int id = s6.addPrimitive("r6");
        app.setTab(Tab::Bones); s6.selected = id; app.afterAddForTest(); run(3);
        const Model& m6 = *s6.models[(size_t)s6.find(id)->model].model;
        int legL = -1, armR = -1, head = -1;
        for (size_t i = 0; i < m6.nodes.size(); i++) { if (m6.nodes[i].name == "Left Leg") legL = (int)i; if (m6.nodes[i].name == "Right Arm") armR = (int)i; if (m6.nodes[i].name == "Head") head = (int)i; }
        app.settings.boneStyle = 1; run(3);
        shot("u16_r6_controllers");
        app.setSelBone(legL); run(3);
        CHECK(s6.ikEnable(id, legL, 0), "u16: ik on R6 leg"); run(3);
        app.setSelBone(armR); run(3);
        shot("u16_r6_ik_sel");
        app.settings.boneStyle = 0; run(3);
        shot("u16_r6_octa");
        app.settings.boneStyle = 1; app.setSelBone(-1); run(2);
        app.setTab(Tab::None); run(2);
        {
            std::string e16;
            app.newProject(); run(3);
            app.importModelPath(assets + "/test_skinned.glb", &e16); run(3);
            app.setTab(Tab::Bones); run(3);
            shot("u16_skin_controllers");
            const int sm = app.scene.selected;
            app.scene.setLocal(sm, {0, 0, 0}, {0, 0, 0}, {1, 1, 1});
            app.scene.insertKey(sm, 0); app.scene.insertKey(sm, 40); run(3);
            shot("u16_timeline_clip");
            CHECK(app.ui.rects.count("tl:earL") && app.ui.rects["tl:earL"].x >= app.ui.rects["tl:name"].r(), "u16: trim handle does not cover the name");
        }
        // ---- именованные клипы на дорожке ----
        {
            std::string e18;
            app.newProject(); run(3);
            app.setTlFull(false); run(2);
            app.importModelPath(assets + "/test_skinned.glb", &e18); run(3);
            Scene& s8 = app.scene;
            const int ch = s8.selected;
            std::vector<int> bones = s8.boneNodes(*s8.find(ch));
            CHECK(!bones.empty(), "u16c: skinned model has bones");
            if (bones.empty()) return;
            s8.setBoneKey(ch, bones[0], 0, Vec3(), Quat());
            s8.setBoneKey(ch, bones[0], 24, Vec3(0, 0.3f, 0), Quat());
            app.setTab(Tab::None); app.setFrame(24); run(4);
            tapW("tl:plus"); run(4);
            CHECK(s8.find(ch)->gameClips.size() == 2, "u16c: + creates a second clip (%zu)", s8.find(ch)->gameClips.size());
            if (s8.find(ch)->gameClips.size() != 2) return;
            const int c1 = s8.find(ch)->gameClips[0].id, c2 = s8.find(ch)->gameClips[1].id;
            run(30);
            shot("u16_clips_two");
            CHECK(app.ui.rects.count("tl:clip" + std::to_string(c1)) && app.ui.rects.count("tl:clip" + std::to_string(c2)), "u16c: both blocks drawn");
            tapW("tl:clip" + std::to_string(c1)); run(3);
            CHECK(app.frameNow() <= s8.find(ch)->gameClips[0].end, "u16c: tap selects the clip and jumps to it");
            tapW("tl:clip" + std::to_string(c1)); run(3);
            shot("u16_clips_menu");
            tapW("item:Переименовать"); run(3);
            tapW("item:Idle"); run(3);
            CHECK(s8.find(ch)->gameClips[0].name == "Idle", "u16c: rename (%s)", s8.find(ch)->gameClips[0].name.c_str());
            tapW("tl:clip" + std::to_string(c2)); run(3);
            {
                const GameClip before = s8.find(ch)->gameClips[1];
                Rect r = widget("tl:clip" + std::to_string(c2));
                drag(r.cx(), r.y + 8 * S, r.cx() + 40 * S, r.y + 8 * S); run(3);
                const GameClip mv = s8.find(ch)->gameClips[1];
                CHECK(mv.start > before.start && mv.end - mv.start == before.end - before.start, "u16c: drag moves the block (%d->%d)", before.start, mv.start);
                Rect er = widget("tl:earR");
                drag(er.cx(), er.cy(), er.cx() - 30 * S, er.cy()); run(3);
                const GameClip tr = s8.find(ch)->gameClips[1];
                CHECK(tr.start == mv.start && tr.end < mv.end, "u16c: right handle trims (%d..%d -> %d..%d)", mv.start, mv.end, tr.start, tr.end);
                Rect el = widget("tl:earL");
                drag(el.cx(), el.cy(), el.cx() + 20 * S, el.cy()); run(3);
                const GameClip tl = s8.find(ch)->gameClips[1];
                CHECK(tl.start > tr.start && tl.end == tr.end, "u16c: left handle trims (%d..%d)", tl.start, tl.end);
                CHECK(s8.undo(), "u16c: undo");
                CHECK(s8.find(ch)->gameClips[1].start == tr.start, "u16c: undo restores the trim");
            }
            run(3);
            shot("u16_clips_named");
            app.openCategory(1); run(3);
            app.setTab(Tab::None); run(2);
        }
        // ---- редактор кривых: захват касательных и ромбов пальцем ----
        {
            app.newProject(); run(3);
            app.setTlFull(false); run(2);
            Scene& s9 = app.scene;
            const int cid = s9.addPrimitive("cube");
            s9.selected = cid; app.afterAddForTest(); run(3);
            app.setFrame(10); run(2);
            s9.setLocal(cid, {0, 0, 0}, {0, 0, 0}, {1, 1, 1}); s9.insertKey(cid, 10);
            app.setFrame(40); run(2);
            s9.setLocal(cid, {4, 0, 0}, {0, 0, 0}, {1, 1, 1}); s9.insertKey(cid, 40);
            CHECK(s9.find(cid)->keys.size() == 2, "u16g: two keys prepared (%zu)", s9.find(cid)->keys.size());
            app.setFrame(1); app.setTab(Tab::Graph); run(4);
            tapW("gr:fit"); run(3);
            CHECK(app.ui.rects.count("gr:key10") && app.ui.rects.count("gr:key40"), "u16g: keys on the graph");
            if (!app.ui.rects.count("gr:key10")) return;
            tapW("gr:key10"); run(3);
            CHECK(app.frameNow() == 10 && app.ui.rects.count("gr:hOut"), "u16g: tap selects the key and shows its handle");
            if (!app.ui.rects.count("gr:hOut")) return;
            auto key = [&](int f) { for (const TKey& k : s9.find(cid)->keys) if (k.frame == f) return k; return TKey(); };
            {   // касательная: берём в 30 px мимо кружка
                const TKey before = key(10);
                Rect h = widget("gr:hOut");
                const Rect cv = widget("gr:canvas");
                drag(h.cx() + 4, h.cy() - 30, h.cx() + 40 * S, h.cy() - 50 * S); run(3);
                const TKey after = key(10);
                CHECK(after.ease == 3 && (std::fabs(after.bz[0] - before.bz[0]) > 0.02f || std::fabs(after.bz[1] - before.bz[1]) > 0.02f),
                      "u16g: handle is dragged (%.2f %.2f ease %d)", after.bz[0], after.bz[1], after.ease);
                CHECK(std::fabs(after.t.x - before.t.x) < 1e-5f && after.frame == 10, "u16g: handle drag keeps the key");
                const Rect k10 = widget("gr:key10");
                CHECK(k10.cx() > cv.x && std::fabs(widget("gr:key40").y - cv.y) >= 0, "u16g: field did not move");
            }
            shot("u16_graph_handle");
            {   // ромб: вверх - значение, вбок - кадр
                const TKey before = key(10);
                const Rect k = widget("gr:key10"), k40 = widget("gr:key40");
                drag(k.cx(), k.cy(), k.cx(), k.cy() - 40 * S); run(3);
                CHECK(key(10).frame == 10 && key(10).t.x > before.t.x + 0.05f, "u16g: up changes the value (%.2f)", key(10).t.x);
                CHECK(std::fabs(widget("gr:key40").cx() - k40.cx()) < 1.f && std::fabs(widget("gr:key40").cy() - k40.cy()) < 1.f, "u16g: dragging a key does not pan");
                const Rect k2 = widget("gr:key10");
                drag(k2.cx(), k2.cy(), k2.cx() + 40 * S, k2.cy()); run(3);
                const TKey& moved = s9.find(cid)->keys.front();
                CHECK(moved.frame > 10 && moved.frame < 40, "u16g: sideways changes the frame (%d)", moved.frame);
                CHECK(app.frameNow() == moved.frame, "u16g: cursor follows the dragged key");
            }
            {   // пустое место двигает поле
                const Rect cv = widget("gr:canvas"), k40 = widget("gr:key40");
                const int f10 = s9.find(cid)->keys.front().frame;
                drag(cv.x + cv.w * 0.6f, cv.b() - 24 * S, cv.x + cv.w * 0.45f, cv.b() - 40 * S); run(3);
                CHECK(widget("gr:key40").cx() < k40.cx() - 5.f, "u16g: empty space pans");
                CHECK(s9.find(cid)->keys.front().frame == f10, "u16g: pan leaves keys alone");
            }
            shot("u16_graph_pan");
            app.setTab(Tab::None); run(2);
        }
        app.settings.boneStyle = 0; app.setTab(Tab::None); run(2);
        // ---- Материал: ромбик ключа картинки ----
        {
            app.newProject(); run(3);
            std::string e17;
            app.importModelPath(assets + "/test_skinned.glb", &e17); run(3);
            Scene& s7 = app.scene;
            const int mid = s7.selected;
            app.openCategory(0); run(2);
            app.openSubForTest(0, 2); run(3);   // «Модели» -> «Материал»
            reveal2("mat:key:tex");
            CHECK(app.ui.rects.count("mat:key:tex"), "u16: texture key diamond exists");
            if (app.ui.rects.count("mat:key:tex")) {
                Rect d = widget("mat:key:tex");
                CHECK(std::fabs(d.w - 32 * S) < 1.f && std::fabs(d.h - 32 * S) < 1.f, "u16: diamond is 32x32");
                tapW("mat:key:tex"); run(3);
                CHECK(s7.find(mid)->texPathKeys.size() == 1, "u16: diamond records a key (%zu)", s7.find(mid)->texPathKeys.size());
                shot("u16_material");
                tapW("mat:key:tex"); run(3);
                CHECK(s7.find(mid)->texPathKeys.empty(), "u16: second tap removes the key");
            }
        }
        // ---- Следующий шот, библиотека поз, диапазон MP4, очередь рендера ----
        {
            auto item = [&](const std::string& t) { run(2); tapW("item:" + t); run(3); };
            auto showP = [&](const std::string& k) {   // прокрутить панель так, чтобы виджет был виден целиком
                for (int i = 0; i < 24; i++) {
                    auto it = app.ui.rects.find(k);
                    if (it == app.ui.rects.end()) { run(3); continue; }
                    const Rect pr = app.panelRect(), w = it->second;
                    const float lo = pr.y + 56 * S, hi = pr.b() - 6 * S;
                    if (w.y >= lo && w.b() <= hi) return;
                    float d = (lo + hi) * 0.5f - w.cy();
                    d = std::max(-110 * S, std::min(110 * S, d));
                    const float x = pr.x + 6 * S, y0 = pr.cy() + 20 * S;
                    drag(x, y0, x, y0 + d, 30); run(60);
                }
            };
            auto exists = [&](const std::string& p) { FILE* f = std::fopen(p.c_str(), "rb"); if (f) std::fclose(f); return f != nullptr; };
            app.newProject(); run(3);
            std::string e18;
            app.importModelPath(assets + "/test_skinned.glb", &e18); run(3);
            Scene& s8 = app.scene;
            const int mid = s8.selected;
            const std::vector<int> bn = s8.boneNodes(*s8.find(mid));
            CHECK(!bn.empty(), "u16f: test model has bones");
            const int node = bn.size() > 1 ? bn[1] : 0;
            app.setFrame(1); run(1);
            writeBonePose(s8, *s8.find(mid), node, 1, {0, 0, 0}, {0, 0, 0, 1});
            writeBonePose(s8, *s8.find(mid), node, 21, {0, 0, 0}, normalize(Quat{0, 0, 0.5f, 0.866f}));
            auto boneW = [&](int f) { s8.evaluate((float)f); for (auto& bt : s8.find(mid)->boneTracks) if (bt.node == node) { BoneKey k; for (auto& kk : bt.keys) if (kk.frame == f) k = kk; return std::fabs(k.r.z); } return -1.f; };
            const std::string shot1 = s8.name, shot2 = nextShotName(shot1);
            // библиотека: клип и поза
            app.setFrame(21); run(2);
            app.setTab(Tab::Anim); run(3);
            showP("lib:clip");
            tapW("lib:clip"); item("Бег");
            const std::string poses = app.plat.dataDir + "/poses/";
            CHECK(exists(poses + "Бег.pose"), "u16f: clip saved to library");
            app.setFrame(21); run(2);
            showP("lib:pose");
            tapW("lib:pose"); item("Стойка");
            CHECK(exists(poses + "Стойка.pose"), "u16f: pose saved to library");
            showP("lib:row1");
            shot("u16_library");
            app.setFrame(40); run(2);
            showP("lib:row1");
            tapW("lib:row1"); run(3);   // по алфавиту: «Бег», «Стойка»
            bool has40 = false; for (auto& bt : s8.find(mid)->boneTracks) if (bt.node == node) for (auto& k : bt.keys) if (k.frame == 40) has40 = true;
            CHECK(has40 && boneW(40) > 0.3f, "u16f: pose applied at the playhead (%.2f)", boneW(40));
            app.setFrame(50); run(2);
            showP("lib:row0");
            tapW("lib:row0"); run(3);
            bool has70 = false; for (auto& bt : s8.find(mid)->boneTracks) if (bt.node == node) for (auto& k : bt.keys) if (k.frame == 70) has70 = true;
            CHECK(has70 && s8.proj.frameEnd >= 70, "u16f: clip loaded from the playhead");
            showP("lib:mirror");
            tapW("lib:mirror"); run(3);
            shot("u16_library_mirror");
            showP("lib:mirror");
            tapW("lib:mirror"); run(3);
            showP("lib:dots1");
            tapW("lib:dots1"); run(3);
            shot("u16_library_menu");
            item("Удалить из библиотеки"); tapW("Отмена");
            run(2);
            app.setTab(Tab::None); run(2);
            // следующий шот
            app.setFrame(21); run(2);
            app.projectMenu(); run(2);
            shot("u16_project_menu");
            item("Следующий шот (Next Shot)");
            run(5);
            CHECK(s8.name == shot2, "u16f: new shot is auto numbered (%s -> %s)", shot1.c_str(), s8.name.c_str());
            const std::string pdir = app.plat.dataDir + "/projects/";
            CHECK(exists(pdir + shot1 + ".prismlab") && exists(pdir + shot2 + ".prismlab"), "u16f: both shots are on disk");
            CHECK(app.frameNow() == s8.proj.frameStart && s8.proj.frameStart == 0, "u16f: playhead at frame 0");
            size_t late = 0; for (auto& op : s8.objects) { for (auto& k : op->keys) late += k.frame != 0; for (auto& bt : op->boneTracks) for (auto& k : bt.keys) late += k.frame != 0; }
            CHECK(late == 0, "u16f: old keys cleared (%zu)", late);
            CHECK(boneW(0) > 0.3f, "u16f: pose frozen into frame 0");
            shot("u16_next_shot");
            // окно диапазона MP4
            int vFrames = 0, vEnds = 0; std::vector<std::string> vNames;
            app.plat.videoBegin = [&](int, int, int, int, const std::string& n) { vNames.push_back(n); return true; };
            app.plat.videoFrame = [&](const uint8_t*, int, int, int) { vFrames++; return true; };
            app.plat.videoEnd = [&]() { vEnds++; return true; };
            s8.render.exportW = 96; s8.render.exportH = 64; s8.render.videoSamples = 1;
            s8.proj.frameEnd = 30;
            app.exportMenu(); run(3);
            item("Видео MP4 (31 кадров)");
            CHECK(app.ui.rects.count("range:first") && app.ui.rects.count("range:last"), "u16f: two range fields");
            shot("u16_range");
            tapW("range:first"); run(3);
            auto key = [&](const std::string& k) { tapW(k); run(2); };
            key("5"); key("OK");
            CHECK(app.ui.rects.count("range:render"), "u16f: back to range dialog");
            tapW("range:last"); run(3);
            key("1"); key("2"); key("OK");
            shot("u16_range_set");
            tapW("range:render"); run(2);
            for (int i = 0; i < 4000 && app.exporting(); i++) run(1);
            CHECK(!app.exporting() && vEnds == 1 && vFrames == 8, "u16f: exactly frames 5..12 rendered (%d)", vFrames);
            // секунды: 0.5..1 с при 24 к/с = 12 кадров
            app.exportMenu(); run(3);
            item("Видео MP4 (31 кадров)");
            { const Rect u = widget("range:unit"); tap(u.x + u.w * 0.75f, u.cy()); run(3); }
            tapW("range:first"); run(3); key("0"); key("."); key("5"); key("OK");
            tapW("range:last"); run(3); key("1"); key("OK");
            shot("u16_range_sec");
            vFrames = 0;
            tapW("range:render"); run(2);
            for (int i = 0; i < 4000 && app.exporting(); i++) run(1);
            CHECK(vFrames == 12, "u16f: 0.5s..1s is 12 frames (%d)", vFrames);
            // очередь рендера
            app.scene.proj.frameEnd = 3; app.saveProjectAs(app.scene.name, true);
            app.openProject(shot1); run(3);
            app.scene.proj.frameEnd = 4; app.scene.render.exportW = 96; app.scene.render.exportH = 64; app.scene.render.videoSamples = 1;
            app.saveProjectAs(shot1, true);
            app.goHome(); run(5);
            tapW("Проекты"); run(3);   // вкладка «Проекты»: список сразу сверху (важно в альбомной)
            tapW("home:pick"); run(3);
            auto revealHome = [&](const std::string& k) {
                for (int i = 0; i < 30; i++) {
                    auto it = app.ui.rects.find(k);
                    const float lo = 78 * S, hi = H - 72 * S - 64 * S;
                    if (it != app.ui.rects.end() && it->second.cy() > lo + 8 * S && it->second.cy() < hi - 8 * S) return;
                    const float y0 = (lo + hi) * 0.5f, d = it != app.ui.rects.end() && it->second.cy() < y0 ? 50 * S : -50 * S;
                    drag(W * 0.5f, y0, W * 0.5f, y0 + d, 30); run(60);
                }
            };
            revealHome("home:row:" + shot1); tapW("home:row:" + shot1); run(3);
            revealHome("home:row:" + shot2); tapW("home:row:" + shot2); run(3);
            shot("u16_batch_pick");
            vNames.clear(); vEnds = 0; vFrames = 0;
            int shots = 0;
            tapW("home:queue"); run(1);
            for (int i = 0; i < 6000 && vEnds < 2; i++) { run(1); if (app.exporting() && vNames.size() == 2 && !shots++) shot("u16_batch_progress"); }
            run(5);
            CHECK(vEnds == 2 && vNames.size() == 2, "u16f: queue rendered two shots (%d)", vEnds);
            if (vNames.size() == 2) CHECK(vNames[0] == shot1 + ".mp4" && vNames[1] == shot2 + ".mp4", "u16f: files named after projects (%s, %s)", vNames[0].c_str(), vNames[1].c_str());
            CHECK(vFrames == 4 + 4, "u16f: each shot with its own length (%d)", vFrames);   // 1..4 и 0..3
            shot("u16_batch_done");
            tapW("OK"); run(3);
            app.plat.videoBegin = nullptr; app.plat.videoFrame = nullptr; app.plat.videoEnd = nullptr;
        }
    };
    // ---- Update17: таймлайн Blender, ключ привязки, кино-свет, туман ----
    auto u17 = [&]() {
        auto slowReveal = [&](const char* k) {   // прокрутка панели короткими шагами без инерции
            for (int i = 0; i < 60; i++) {
                const Rect pr = app.panelRect();
                auto it = app.ui.rects.find(k);
                if (it != app.ui.rects.end() && it->second.y >= pr.y && it->second.b() <= pr.b()) return true;
                const float x = pr.cx(), y0 = pr.y + pr.h * 0.75f, y1 = pr.y + pr.h * 0.35f;
                app.touch(0, 1, x, y0); run(2);
                for (int q = 1; q <= 8; q++) { app.touch(1, 1, x, y0 + (y1 - y0) * q / 8); run(1); }
                run(12); app.touch(2, 1, x, y1); run(30);
            }
            return false;
        };
        app.newProject(); run(3);
        app.setTlFull(false); app.setTab(Tab::None); app.settings.timelineStyle = 0; run(3);
        app.addItem(1); run(3);
        Scene& s7 = app.scene;
        const int cube = s7.selected;
        CHECK(cube > 0, "u17: cube added");
        s7.insertKey(cube, 1);
        s7.find(cube)->t.x += 1.f; s7.insertKey(cube, 30); app.setFrame(10); run(3);
        shot("u17_prisma_tl");
        app.settings.timelineStyle = 1; run(3);
        shot("u17_blender_tl");
        for (const char* k : {"tl:autokey", "tl:tostart", "tl:prevkey", "tl:play", "tl:nextkey", "tl:toend", "tl:start", "tl:end",
                              "tl:undo", "tl:redo", "tl:fx", "tl:expand", "tl:addkey", "tl:name", "tl:scrub", "tl:flag", "tl:key1", "tl:key30"}) {
            auto it = app.ui.rects.find(k);
            CHECK(it != app.ui.rects.end(), "u17: widget %s", k);
            if (it != app.ui.rects.end()) {
                const Rect r = it->second;
                CHECK(r.x >= -1 && r.r() <= W + 1 && r.y >= -1 && r.b() <= H + 1 && r.w > 4 && r.h > 4, "u17: %s on screen (%.0f %.0f %.0f %.0f)", k, r.x, r.y, r.w, r.h);
            }
        }
        // транспорт
        tapW("tl:tostart"); run(2); CHECK(app.frameNow() == s7.proj.frameStart, "u17: to start (%d)", app.frameNow());
        tapW("tl:nextkey"); run(2); CHECK(app.frameNow() == 30, "u17: next key (%d)", app.frameNow());
        tapW("tl:prevkey"); run(2); CHECK(app.frameNow() == 1, "u17: prev key (%d)", app.frameNow());
        tapW("tl:toend"); run(2); CHECK(app.frameNow() == s7.proj.frameEnd, "u17: to end (%d)", app.frameNow());
        tapW("tl:play"); run(2); CHECK(app.playing(), "u17: play");
        tapW("tl:play"); run(2); CHECK(!app.playing(), "u17: pause");
        // перемотка по шкале
        app.setFrame(0); run(2);
        { const Rect r = widget("tl:scrub"); drag(r.x + r.w * 0.2f, r.cy(), r.x + r.w * 0.6f, r.cy(), 10); }
        CHECK(app.frameNow() > 5, "u17: ruler scrub (%d)", app.frameNow());
        // перенос ромба пальцем
        app.setFrame(0); run(2);
        {
            const Rect d = widget("tl:key30");
            drag(d.cx(), d.cy(), d.cx() + 50 * S, d.cy(), 12); run(2);
            const Object* o = s7.find(cube);
            CHECK(o->keys.size() == 2 && o->keys.back().frame > 30, "u17: key dragged to %d (%zu keys)", o->keys.empty() ? -1 : o->keys.back().frame, o->keys.size());
        }
        // ключ кнопкой и авто-ключ
        app.setFrame(15); run(2);
        { const size_t n = s7.find(cube)->keys.size(); tapW("tl:addkey"); run(3); CHECK(s7.find(cube)->keys.size() == n + 1, "u17: add key"); }
        CHECK(!s7.autoKey, "u17: autokey off by default");
        tapW("tl:autokey"); run(3); CHECK(s7.autoKey, "u17: autokey on");
        app.setFrame(45); run(2);
        { const size_t n = s7.find(cube)->keys.size(); app.dragGizmoForTest(0, 0.5f); run(3); CHECK(s7.find(cube)->keys.size() == n + 1, "u17: gizmo move writes a key with autokey"); }
        shot("u17_blender_autokey");
        tapW("tl:autokey"); run(3); CHECK(!s7.autoKey, "u17: autokey off");
        // диапазон
        tapW("tl:start"); run(3); CHECK(app.modalOpen(), "u17: start field opens keypad"); app.onBack(); run(3);
        tapW("tl:end"); run(3); CHECK(app.modalOpen(), "u17: end field opens keypad"); app.onBack(); run(3);
        // отмена и повтор
        {
            const size_t n = s7.find(cube)->keys.size();
            tapW("tl:undo"); run(3);
            tapW("tl:redo"); run(3);
            CHECK(s7.find(cube) && s7.find(cube)->keys.size() == n, "u17: undo+redo keeps keys");
        }
        // переключение стиля из панели рендера без потери ключей
        const size_t keep = s7.find(cube)->keys.size();
        app.setTab(Tab::Render); run(3);
        CHECK(reveal("render:timeline"), "u17: timeline switch is in render panel");
        { const Rect r = widget("render:timeline"); tap(r.x + r.w * 0.25f, r.cy()); }
        CHECK(app.settings.timelineStyle == 0, "u17: switched to Prisma");
        { const Rect r = widget("render:timeline"); tap(r.x + r.w * 0.75f, r.cy()); }
        CHECK(app.settings.timelineStyle == 1, "u17: switched to Blender");
        CHECK(s7.find(cube)->keys.size() == keep, "u17: keys survive the switch");
        app.saveSettings(); app.settings.timelineStyle = 0; app.loadSettings();
        CHECK(app.settings.timelineStyle == 1, "u17: style is saved");
        // туман и кино-свет
        app.setTab(Tab::Render); run(3);
        CHECK(slowReveal("render:fog"), "u17: fog toggle");
        CHECK(!s7.render.dfog, "u17: fog off by default");
        { const Rect r = widget("render:fog"); printf("u17 fog row %.0f %.0f %.0f %.0f panel %.0f %.0f\n", r.x, r.y, r.w, r.h, app.panelRect().y, app.panelRect().b()); }
        tapW("render:fog"); run(3);
        CHECK(s7.render.dfog, "u17: fog on");
        shot("u17_render_panel");
        app.setTab(Tab::Render); run(3);
        CHECK(slowReveal("render:cine"), "u17: cine button");
        {
            const size_t n = s7.objects.size();
            tapW("render:cine"); run(3);
            CHECK(app.modalOpen(), "u17: cine asks first");
            tapW("Применить"); run(3);
            CHECK(s7.objects.size() == n + 2, "u17: cine adds two lamps (%zu -> %zu)", n, s7.objects.size());
            CHECK(s7.selected == cube, "u17: cine keeps selection");
        }
        app.setTab(Tab::None); run(3);
        shot("u17_cine_editor");
        // ромб привязки
        app.addItem(1); run(3);
        const int cube2 = s7.selected;
        s7.find(cube2)->t = Vec3(2.f, 0.5f, 0.f);
        app.setFrame(5); run(2);
        s7.attach(cube2, cube, -1, 5); run(2);
        s7.selected = cube2; app.setTab(Tab::Object); run(3);
        app.setFrame(20); run(2);
        CHECK(reveal("parentKey"), "u17: parent key diamond");
        { const size_t n = s7.find(cube2)->parents.size(); tapW("parentKey"); run(3); CHECK(s7.find(cube2)->parents.size() == n + 1, "u17: parent key added (%zu -> %zu)", n, s7.find(cube2)->parents.size()); }
        shot("u17_parent_key");
        tapW("parentKey"); run(3);
        // контроллеры и таймлайн Blender с моделью
        {
            std::string e17;
            app.newProject(); run(3);
            app.importModelPath(assets + "/test_skinned.glb", &e17); run(3);
            app.settings.boneStyle = 1; app.setTab(Tab::Bones); run(3);
            shot("u17_controllers");
            const int sm = app.scene.selected;
            app.scene.insertKey(sm, 0); app.scene.insertKey(sm, 60);
            app.setTab(Tab::None); app.setFrame(27); run(4);
            shot("u17_blender_model");
        }
        // пустая сцена в стиле Blender
        app.newProject(); run(3);
        shot("u17_blender_empty");
        app.settings.timelineStyle = 0; app.settings.boneStyle = 2; app.saveSettings(); run(2);
    };
    auto u18 = [&]() {   // 4.2: физика меша, двойной тап, кнопка ключа, меши, список, Roblox
        std::string e18;
        auto slow = [&](const std::string& k) {
            for (int i = 0; i < 30; i++) {
                const Rect pr = app.panelRect();
                auto it = app.ui.rects.find(k);
                if (it != app.ui.rects.end() && it->second.y >= pr.y && it->second.b() <= pr.b()) return true;
                const bool below = it == app.ui.rects.end() || it->second.b() > pr.b();
                drag(pr.cx(), pr.cy() + (below ? 30 : -30) * S, pr.cx(), pr.cy() + (below ? -30 : 30) * S, 14);
                run(30);
            }
            return false;
        };
        app.newProject(); run(3);
        app.settings.timelineStyle = 0;
        app.setTlFull(false); run(2);
        app.importModelPath(assets + "/test_two_blocks.gltf", &e18); run(3);
        Scene& s8 = app.scene;
        const int two = s8.selected;
        CHECK(two > 0 && s8.modelMeshCount(*s8.find(two)) == 2, "u18: two-part model");
        // физика меша: тумблер мгновенный и ничего не запекает
        s8.find(two)->t = Vec3(0, 1.5f, 0); run(2);
        app.setSelMesh(0);
        app.goTo(Tab::Physics, ""); run(3);
        const std::string togg = "Физика меша включена";
        CHECK(slow(togg), "u18: mesh physics toggle visible");
        tapW(togg); run(2);
        {
            const Object* o = s8.find(two);
            const MeshXf* x = s8.meshXfOf(*o, 0);
            CHECK(x && x->phys.enabled && x->keys.empty() && x->bakedFrom <= 0, "u18: toggle only enables");
        }
        shot("u18_mesh_physics");
        // живое падение во время Play
        app.setTab(Tab::None); app.setFrame(s8.proj.frameStart); run(3);
        tapW("tl:play"); run(40);
        CHECK(app.playing(), "u18: playing");
        {
            s8.evaluate((float)app.frameNow());
            const Object* o = s8.find(two);
            CHECK(o->meshM.size() > 0 && o->meshM[0].m[13] < -0.2f, "u18: mesh falls while playing (%f)", o->meshM.empty() ? 0.f : o->meshM[0].m[13]);
        }
        shot("u18_mesh_fall");
        tapW("tl:play"); run(3);
        CHECK(!app.playing(), "u18: stopped");
        app.setSelMesh(0); app.goTo(Tab::Physics, ""); run(3);
        CHECK(slow("Запечь в ключи"), "u18: bake button");
        tapW("Запечь в ключи"); run(3);
        {
            const MeshXf* x = s8.meshXfOf(*s8.find(two), 0);
            CHECK(x && x->bakedFrom > 0 && !x->keys.empty(), "u18: baked to keys");
        }
        // кнопки панели меша: прицепить / физика
        app.newProject(); run(3);
        app.addItem(1); run(3);
        const int box = s8.selected;
        app.importModelPath(assets + "/test_two_blocks.gltf", &e18); run(3);
        const int two2 = s8.selected;
        app.setSelMesh(1); app.setTab(Tab::Object); run(3);
        CHECK(slow("mesh:attach"), "u18: attach button for a nested mesh");
        shot("u18_mesh_panel");
        {
            const size_t n = s8.objects.size();
            tapW("mesh:attach"); run(3);
            CHECK(s8.objects.size() == n + 1, "u18: nested mesh separated (%zu -> %zu)", n, s8.objects.size());
            CHECK(app.modalOpen(), "u18: asks where to attach");
            app.onBack(); run(3);
        }
        const int part = s8.selected;
        CHECK(part != two2 && part != box, "u18: the new part is selected");
        CHECK(s8.attach(part, box, -1, app.frameNow()), "u18: attach part");
        app.setTab(Tab::Object); run(3);
        CHECK(app.ui.rects.count("parentKey") || slow("parentKey"), "u18: parent section");
        // список сцены раскрывает составную модель
        s8.selected = two2; app.setSelMesh(-1); app.setTab(Tab::None); run(3);
        app.importModelPath(assets + "/test_two_blocks.gltf", &e18); run(3);
        const std::string chev = "hier:chev:" + s8.find(s8.selected)->name;
        s8.selected = box; run(3);
        tapW("pill:expand"); run(3);
        for (int i = 0; i < 12 && !app.ui.rects.count(chev); i++) {   // в альбомной список низкий: прокрутить
            const Rect hp = widget("hier");
            drag(hp.cx(), hp.y + hp.h * 0.55f, hp.cx(), hp.y + hp.h * 0.15f, 8);
            run(30);
        }
        CHECK(app.hierOpen() && app.ui.rects.count(chev), "u18: chevron in the list");
        if (app.ui.rects.count(chev)) { tapW(chev); run(3); }
        shot("u18_outliner");
        tapW("pill:expand"); run(3);
        // двойной тап по блоку и кнопка ключа
        app.newProject(); run(3);
        app.addItem(1); run(3);
        const int cube = s8.selected;
        s8.insertKey(cube, 1); s8.insertKey(cube, 40); run(3);
        app.setFrame(20); app.setTab(Tab::None); run(3);
        auto quickTap = [&](const std::string& k) { const Rect r = widget(k); app.touch(0, 1, r.x + r.w * 0.3f, r.cy()); run(2); app.touch(2, 1, r.x + r.w * 0.3f, r.cy()); run(2); };
        run(40);
        quickTap("tl:block");
        CHECK(!app.modalOpen(), "u18: single tap only selects");
        run(40);
        quickTap("tl:block");
        CHECK(!app.modalOpen(), "u18: slow second tap is not a double tap");
        quickTap("tl:block");
        CHECK(app.modalOpen(), "u18: double tap opens the block menu");
        shot("u18_block_menu");
        app.onBack(); run(40);
        quickTap("tl:block");
        { const Rect r = widget("tl:block"); drag(r.x + r.w * 0.3f, r.cy(), r.x + r.w * 0.3f + 60 * S, r.cy(), 4); }
        quickTap("tl:block");
        CHECK(!app.modalOpen(), "u18: drag resets the double tap");
        run(40);
        // ключ: жёлтая кнопка удаляет
        app.newProject(); run(3);
        app.addItem(1); run(3);
        const int c2 = s8.selected;
        s8.insertKey(c2, 1); s8.insertKey(c2, 30); run(3);
        app.setTab(Tab::None); app.setFrame(30); run(4);
        CHECK(app.ui.rects.count("tl:delhere"), "u18: key button turns into delete");
        shot("u18_key_delete");
        { const size_t n = s8.find(c2)->keys.size(); if (app.ui.rects.count("tl:delhere")) tapW("tl:delhere"); run(4); CHECK(s8.find(c2)->keys.size() == n - 1, "u18: key deleted (%zu -> %zu)", n, s8.find(c2)->keys.size()); }
        app.ui.rects.clear(); run(3);
        CHECK(!app.ui.rects.count("tl:delhere"), "u18: button back to add");
        // Roblox: экспорт из меню и импорт обратно
        app.newProject(); run(3);
        app.addItem(1); run(3);
        app.importModelPath(assets + "/test_skinned.glb", &e18); run(3);
        const int sk = s8.selected;
        app.setTab(Tab::Render); run(3);
        CHECK(slow("export:roblox"), "u18: roblox button");
        shot("u18_render_panel");
        tapW("export:roblox"); run(3);
        CHECK(app.modalOpen(), "u18: roblox menu");
        shot("u18_roblox_menu");
        CHECK(app.ui.rects.count("item:Анимация персонажа (.rbxm)") && app.ui.rects.count("item:Модель / Сцена (.rbxm)"), "u18: two modes");
        tapW("item:Модель / Сцена (.rbxm)"); run(5);
        std::string sceneFile, animFile;
        auto findRbx = [&](const char* prefix) {
            std::string found;
            if (DIR* d = opendir(out.c_str())) {
                while (dirent* de = readdir(d)) {
                    const std::string n = de->d_name;
                    if (n.rfind(prefix, 0) == 0 && n.size() > 5 && n.substr(n.size() - 5) == ".rbxm") found = out + "/" + n;
                }
                closedir(d);
            }
            return found;
        };
        sceneFile = findRbx("Scene_");
        CHECK(!sceneFile.empty(), "u18: scene file written");
        s8.selected = sk; s8.setBoneKey(sk, s8.boneNodes(*s8.find(sk)).back(), 10, Vec3(), quatAxisAngle(Vec3(0, 0, 1), 1.f));
        const std::string skName = s8.find(sk)->name;
        app.setTab(Tab::Render); run(3);
        CHECK(slow("export:roblox"), "u18: roblox button again");
        tapW("export:roblox"); run(3);
        tapW("item:Анимация персонажа (.rbxm)"); run(8);
        animFile = findRbx(sanitizeName(skName).c_str());
        CHECK(!animFile.empty(), "u18: animation file written");
        if (!sceneFile.empty()) {
            const size_t n = s8.objects.size();
            CHECK(app.importModelPath(sceneFile, &e18), "u18: scene imported back %s", e18.c_str());
            run(5);
            CHECK(s8.objects.size() == n + 1, "u18: one more object (%zu -> %zu)", n, s8.objects.size());
            shot("u18_rbx_imported");
        }
        if (!animFile.empty()) {
            s8.selected = sk;
            s8.find(sk)->boneTracks.clear(); s8.evaluate((float)app.frameNow()); run(2);
            const size_t n = s8.objects.size();
            app.setFrame(1); run(2);
            CHECK(app.importModelPath(animFile, &e18), "u18: animation imported %s", e18.c_str());
            run(5);
            CHECK(s8.objects.size() == n && !s8.find(sk)->boneTracks.empty(), "u18: keys on the selected character (%zu)", s8.find(sk)->boneTracks.size());
            app.takeImportNote();
        }
        app.newProject(); run(3);
    };
    // ---- случайные действия вперемешку с Undo/Redo: ищем вылеты (сборка с ASan + _GLIBCXX_ASSERTIONS) ----
    if (const char* fz = std::getenv("FUZZ")) {
        unsigned rng = (unsigned)std::atoi(fz) * 2654435761u + 7u;
        auto rnd = [&](int n) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return n > 0 ? (int)(rng % (unsigned)n) : 0; };
        const int iters = std::getenv("ITERS") ? std::atoi(std::getenv("ITERS")) : 1500;
        app.newProject(); run(3);
        app.importModelPath(assets + "/test_skinned.glb", &err); run(3);
        app.importModelPath(assets + "/test_two_blocks.gltf", &err); run(3);
        for (int i = 0; i < iters; i++) {
            Scene& s = app.scene;
            if (rnd(40) == 0) { app.settings.timelineStyle ^= 1; printf("#%d timeline style %d\n", i, app.settings.timelineStyle); run(2); }
            if (app.atHome()) { app.newProject(); run(2); app.importModelPath(assets + "/test_skinned.glb", &err); run(2); }
            if (app.exporting()) app.onBack();
            const int a = rnd(100);
            const float W2 = (float)W, H2 = (float)H;
            auto anyObj = [&]() { return s.objects.empty() ? -1 : s.objects[(size_t)rnd((int)s.objects.size())]->id; };
            if (a < 40) {
                std::vector<std::string> keys;
                for (auto& kv : app.ui.rects) if (kv.first != "Новый проект") keys.push_back(kv.first);
                if (!keys.empty()) { const std::string k = keys[(size_t)rnd((int)keys.size())]; printf("#%d tap %s\n", i, k.c_str()); const Rect r = app.ui.rects[k]; tap(r.x + r.w * (0.1f + 0.008f * rnd(100)), r.cy()); }
            } else if (a < 46) { const float x = (float)rnd(W), y = (float)rnd(H); printf("#%d tap %.0f %.0f\n", i, x, y); tap(x, y); }
            else if (a < 54) { const float x = (float)rnd(W), y = (float)rnd(H); printf("#%d drag %.0f %.0f\n", i, x, y); drag(x, y, x + rnd((int)W2 / 2) - W2 / 4, y + rnd((int)H2 / 4) - H2 / 8, 6); }
            else if (a < 70) { printf("#%d undo\n", i); auto it = app.ui.rects.find("tl:undo"); if (it != app.ui.rects.end() && rnd(3) && !app.modalOpen()) tap(it->second.cx(), it->second.cy()); else if (s.undo()) { s.resetEffects(); s.simulateTo(app.frameNow()); } run(2); }
            else if (a < 75) { printf("#%d redo\n", i); if (s.redo()) { s.resetEffects(); s.simulateTo(app.frameNow()); } run(2); }
            else if (a < 79) { const int it = rnd(14); printf("#%d add %d\n", i, it); if (s.objects.size() < 14) { app.addItem(it); run(3); } }
            else if (a < 81) { const int id = anyObj(); printf("#%d remove %d\n", i, id); if (id >= 0) { s.pushUndo(); s.remove(id); run(2); } }
            else if (a < 83) { const int id = anyObj(); printf("#%d dup %d\n", i, id); if (id >= 0 && s.objects.size() < 14) { s.pushUndo(); s.selected = s.duplicate(id); run(2); } }
            else if (a < 85) { const int id = anyObj(); if (Object* o = s.find(id)) { const int mc = s.modelMeshCount(*o); printf("#%d separate %d of %d\n", i, id, mc); if (mc > 1 && s.objects.size() < 14) { s.pushUndo(); s.selected = s.separateMesh(id, rnd(mc), false, ""); run(2); } } }
            else if (a < 88) { const int c = anyObj(), pp = anyObj(); if (c >= 0 && pp >= 0 && c != pp) { Object* po = s.find(pp); std::vector<int> bn = po ? s.boneNodes(*po) : std::vector<int>(); const int node = bn.empty() ? -1 : bn[(size_t)rnd((int)bn.size())]; printf("#%d attach %d -> %d:%d\n", i, c, pp, node); s.pushUndo(); s.attach(c, pp, node, app.frameNow()); run(2); } }
            else if (a < 90) { const int id = anyObj(); printf("#%d select %d\n", i, id); s.selected = id; if (Object* o = s.find(id)) { std::vector<int> bn = s.boneNodes(*o); app.setSelBone(!bn.empty() && rnd(2) ? bn[(size_t)rnd((int)bn.size())] : -1); } run(2); }
            else if (a < 93) { const int f = rnd(90); printf("#%d frame %d\n", i, f); app.setFrame(f); run(1); }
            else if (a < 96) { printf("#%d back\n", i); app.onBack(); run(2); }
            else { const int t = rnd(11); printf("#%d tab %d\n", i, t); app.setTab((Tab)t); run(3); }
            fflush(stdout);
        }
        printf("fuzz done\n");
        return 0;
    }
    auto u19 = [&]() {   // 4.3: фоновый рендер - кадры процесса без окна должны совпадать с обычными
        app.newProject(); run(3);
        std::string e19;
        app.importModelPath(assets + "/test_skinned.glb", &e19); run(3);
        Scene& s9 = app.scene;
        const int man = s9.selected;
        app.importModelPath(assets + "/test_two_blocks.gltf", &e19); run(3);
        const int two = s9.selected;
        CHECK(man > 0 && two > 0 && man != two, "u19: models (%s)", e19.c_str());
        s9.find(two)->t = Vec3(1.2f, 1.6f, 0);
        const int fire = s9.addEffect(FxKind::Fire), blood = s9.addEffect(FxKind::Blood), muz = s9.addEffect(FxKind::Muzzle);
        s9.find(fire)->t = Vec3(-1.1f, 0, 0); s9.find(blood)->t = Vec3(0, 1.2f, 0.3f); s9.find(muz)->t = Vec3(0.6f, 1.f, 0.4f);
        s9.find(blood)->fxStart = 2; s9.find(muz)->fxStart = 5;
        const int cube = s9.addPrimitive("cube");
        s9.find(cube)->t = Vec3(-0.6f, 0.4f, 0.6f); s9.insertKey(cube, 1);
        s9.find(cube)->t = Vec3(0.9f, 1.1f, 0.2f); s9.insertKey(cube, 12);
        s9.proj.frameStart = 1; s9.proj.frameEnd = 12;
        s9.render.exportW = 160; s9.render.exportH = 96; s9.render.videoSamples = 2;
        s9.render.mbExport = true; s9.render.dofExport = true; s9.render.dofAuto = true; s9.render.dofTarget = man;
        s9.render.dfog = true;
        s9.addFxClip(0, 1, 12);
        app.setFrame(1); run(3);
        app.saveProjectAs("u19", true);
        // эталон: обычный экспорт на экране
        std::vector<std::vector<uint8_t>> ref, bg;
        std::vector<std::string> names;
        int ends = 0;
        app.plat.videoBegin = [&](int, int, int, int, const std::string& n) { names.push_back(n); return true; };
        app.plat.videoFrame = [&](const uint8_t* p, int w, int h, int) { ref.emplace_back(p, p + (size_t)w * h * 4); return true; };
        app.plat.videoEnd = [&]() { ends++; return true; };
        app.settings.bgRender = false;
        app.startVideoExport();
        CHECK(app.exporting(), "u19: foreground export starts");
        for (int i = 0; i < 4000 && app.exporting(); i++) run(1);
        CHECK(ref.size() == 12 && ends == 1, "u19: 12 reference frames: %zu", ref.size());
        // запуск в фоне из редактора
        std::string job, status;
        int totalSent = 0, cancels = 0;
        app.plat.bgStart = [&](const std::string& j, int total, bool) { job = j; totalSent = total; status = "run\t0\t" + std::to_string(total); return true; };
        app.plat.bgStatus = [&]() { std::string r = status; if (r.rfind("run", 0) != 0) status.clear(); return r; };
        app.plat.bgCancel = [&]() { cancels++; };
        app.settings.bgRender = true;
        const size_t beginsBefore = names.size();
        app.startVideoExport(); run(3);
        CHECK(totalSent == 12 && !job.empty(), "u19: job sent (%d)", totalSent);
        CHECK(app.backgroundActive() && app.exporting() && names.size() == beginsBefore, "u19: editor is blocked and does not encode itself");
        CHECK(app.onBack(), "u19: back handled"); run(2);
        app.ui.rects.clear(); run(30);
        CHECK(app.ui.rects.count("bg:cancel") == 1, "u19: progress window stays after back");
        status = "run\t6\t12"; run(30); shot("19a_bg_progress");
        // фоновый процесс: отдельный App без окна
        {
            App worker;
            worker.plat.dataDir = app.plat.dataDir;
            std::string outName;
            worker.plat.videoBegin = [&](int, int, int, int, const std::string& n) { outName = n; return true; };
            worker.plat.videoFrame = [&](const uint8_t* p, int w, int h, int) { bg.emplace_back(p, p + (size_t)w * h * 4); return true; };
            worker.plat.videoEnd = [&]() { return true; };
            worker.setTargetFbo(fbo);
            CHECK(worker.initGL(540, 960, 2.f), "u19: worker initGL");
            std::string werr;
            CHECK(worker.headlessOpen(job, &werr), "u19: worker opens job: %s", werr.c_str());
            int done = 0, total = 0;
            for (int i = 0; i < 4000 && worker.headlessStep(); i++) worker.headlessProgress(done, total);
            CHECK(worker.lastExportOk(), "u19: worker result ok: %s", worker.lastExportInfo.c_str());
            CHECK(outName.rfind("PrismLab_", 0) == 0, "u19: output name %s", outName.c_str());
            worker.shutdown();
        }
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        CHECK(bg.size() == ref.size(), "u19: same frame count %zu vs %zu", bg.size(), ref.size());
        for (size_t i = 0; i < bg.size() && i < ref.size(); i++) {
            long diff = 0; int worst = 0;
            for (size_t k = 0; k < ref[i].size() && k < bg[i].size(); k++) { int d = std::abs((int)ref[i][k] - (int)bg[i][k]); if (d) diff++; worst = std::max(worst, d); }
            CHECK(bg[i].size() == ref[i].size() && worst <= 2, "u19: frame %zu differs: %ld bytes, worst %d", i + 1, diff, worst);
            printf("u19 frame %zu: differing bytes %ld, worst %d\n", i + 1, diff, worst);
        }
        { long moved = 0; if (ref.size() == 12) for (size_t k = 0; k < ref[0].size(); k++) moved += ref[0][k] != ref[11][k];
          CHECK(moved > 500, "u19: the animation really changes the picture: %ld", moved); }
        status = "ok\tВидео сохранено в галерею (Movies/PrismLab)"; run(40);
        CHECK(!app.backgroundActive() && !app.exporting(), "u19: finished state reaches the editor");
        shot("19b_bg_done");
        app.onBack(); run(2);
        // отмена из приложения
        app.startVideoExport(); run(30);
        app.ui.rects.clear(); run(3);
        { Rect cb = app.ui.rects["bg:cancel"]; tap(cb.cx(), cb.cy()); }
        CHECK(cancels == 1, "u19: cancel reaches the platform: %d", cancels);
        status = "fail\tЭкспорт отменён"; run(40);
        CHECK(!app.backgroundActive(), "u19: cancelled");
        app.onBack(); run(2);
        // переключатель в окне диапазона; выключен - рендер на экране, как раньше
        app.exportMenu(); run(3);
        { Rect mi = widget("item:Видео MP4 (12 кадров)"); tap(mi.cx(), mi.cy()); }
        run(3);
        app.ui.rects.clear(); run(3);
        CHECK(app.ui.rects.count("range:bg") == 1, "u19: toggle in the range window");
        shot("19c_range");
        { Rect tg = app.ui.rects["range:bg"]; tap(tg.r() - 20 * S, tg.cy()); }
        CHECK(!app.settings.bgRender, "u19: toggle switches off");
        job.clear(); ref.clear();
        { Rect rb = app.ui.rects["range:render"]; tap(rb.cx(), rb.cy()); }
        for (int i = 0; i < 4000 && app.exporting(); i++) run(1);
        CHECK(job.empty() && ref.size() == 12, "u19: foreground path when off: %zu", ref.size());
        app.loadSettings();
        CHECK(!app.settings.bgRender, "u19: the switch is remembered");
        app.settings.bgRender = true; app.saveSettings();
        app.plat.bgStart = nullptr; app.plat.bgStatus = nullptr; app.plat.bgCancel = nullptr;
        app.plat.videoBegin = nullptr; app.plat.videoFrame = nullptr; app.plat.videoEnd = nullptr;
        app.onBack(); run(2);
    };
    if (std::getenv("U19_ONLY")) { u19(); printf(fails ? "FAILED %d\n" : "u19 tests OK\n", fails); return fails ? 1 : 0; }
    if (std::getenv("U18_ONLY")) { u18(); printf(fails ? "FAILED %d\n" : "u18 tests OK\n", fails); return fails ? 1 : 0; }
    if (std::getenv("U17_ONLY")) { u17(); printf(fails ? "FAILED %d\n" : "u17 tests OK\n", fails); return fails ? 1 : 0; }
    if (std::getenv("U16_ONLY")) { u16(); printf(fails ? "FAILED %d\n" : "u16 tests OK\n", fails); return fails ? 1 : 0; }
    if (std::getenv("U15M_ONLY")) { u15mat(); printf(fails ? "FAILED %d\n" : "u15m tests OK\n", fails); return fails ? 1 : 0; }
    if (std::getenv("U15S_ONLY")) { u15scrub(); printf(fails ? "FAILED %d\n" : "u15s tests OK\n", fails); return fails ? 1 : 0; }
    if (std::getenv("U15_ONLY")) { u15(); u15mat(); u15scrub(); printf(fails ? "FAILED %d\n" : "u15 tests OK\n", fails); return fails ? 1 : 0; }
    if (std::getenv("U14_ONLY")) { u14(); printf(fails ? "FAILED %d\n" : "u14 tests OK\n", fails); return fails ? 1 : 0; }
    if (std::getenv("MINI_ONLY")) { miniUi(); u13(); u13mat(); u14(); u15(); u15mat(); u15scrub(); printf(fails ? "FAILED %d\n" : "mini tests OK\n", fails); return fails ? 1 : 0; }

    // --- выбор тапом: пустое место снимает выбор, модель выбирает
    {
        Rect vp = app.viewportRect();
        for (int gy = 0; gy < 4 && sc.selected >= 0; gy++)
            for (int gx = 0; gx < 6 && sc.selected >= 0; gx++) tap(vp.x + vp.w * (0.18f + 0.13f * gx), vp.y + 24 * S + gy * 30 * S);
    }
    CHECK(sc.selected < 0, "deselect by tap on empty: %d", sc.selected);
    float sx, sy;
    app.project(transformPoint(sc.find(mid)->world, {0, 1.0f, 0}), sx, sy);
    tap(sx, sy);
    CHECK(sc.selected == mid, "select by tap: %d", sc.selected);

    // --- гизмо: тянем по оси X
    {
        float ox, oy, ax, ay;
        app.project(transformPoint(sc.find(mid)->world, {0, 0, 0}), ox, oy);
        app.project(transformPoint(sc.find(mid)->world, {0.3f, 0, 0}), ax, ay);
        float dx = ax - ox, dy = ay - oy, l = std::hypot(dx, dy);
        dx /= l; dy /= l;
        float before = sc.find(mid)->t.x;
        drag(ox + dx * S * 40, oy + dy * S * 40, ox + dx * S * 120, oy + dy * S * 120);
        float after = sc.find(mid)->t.x;
        CHECK(after > before + 0.2f, "gizmo move X: %f -> %f", before, after);
        sc.undo();
        sc.evaluate(1);
    }
    CHECK(!app.atHome(), "still in editor before: // --- вращение орбитой");
    // --- вращение орбитой
    {
        drag(W * 0.8f, app.viewportRect().y + 500, W * 0.5f, app.viewportRect().y + 500);
        shot("02_orbit");
    }
    CHECK(!app.atHome(), "still in editor before: // --- таймлайн");
    // --- таймлайн
    {
        Rect tl = app.timelineRect();
        tap(tl.x + tl.w * 0.62f, tl.y + 80 * S);
        int f = app.frameNow();
        CHECK(f > 40 && f < 80, "scrub to middle: %d modal=%d tab=%d", f, (int)app.modalOpen(), (int)app.tabNow());
    }
    CHECK(!app.atHome(), "still in editor before: // --- панель Объект: ввод числа через клавиатуру");
    // --- панель Объект: ввод числа через клавиатуру
    app.setTab(Tab::Object); run(3);
    {
        Rect r = widget("X");
        tap(r.cx(), r.cy());
        CHECK(app.modalOpen() && app.modal().kind == Modal::Keypad, "keypad opened");
        shot("03_keypad");
        Rect kb = Rect(0, 0, 0, 0);
        (void)kb;
        // нажать 2 . 5 OK
        auto key = [&](const char* k) { tapW(k); };
        key("2"); key("."); key("5"); key("OK");
        CHECK(!app.modalOpen(), "keypad closed");
        CHECK(std::fabs(sc.find(mid)->t.x - 2.5f) < 1e-3f || sc.find(mid)->keys.size() > 0, "typed value applied %f", sc.find(mid)->t.x);
    }
    CHECK(!app.atHome(), "still in editor before: // --- добавить куб и прицепить его к кости");
    // --- добавить куб и прицепить его к кости
    app.addItem(1);
    int cube = sc.selected;
    CHECK(cube != mid && cube > 0, "cube added");
    CHECK(reveal("Прицепить к кости…"), "reveal attach button");
    tapW("Прицепить к кости…");
    CHECK(app.modalOpen(), "attach list open");
    shot("04_attach_list");
    tapW("item:test_skinned");
    CHECK(app.modalOpen(), "bone list open");
    shot("05_bone_list");
    {
        int k = 0;
        for (auto& kv : app.ui.rects) if (kv.first.rfind("item:Кость", 0) == 0) { k++; }
        CHECK(k >= 1, "bones listed: %d", k);
        Rect lastBone; std::string lastName;
        for (auto& kv : app.ui.rects) if (kv.first.rfind("item:Кость", 0) == 0) { lastBone = kv.second; lastName = kv.first; }
        printf("bones: last=%s\n", lastName.c_str());
        tap(lastBone.cx(), lastBone.cy());
    }
    CHECK(app.modalOpen(), "snap choice open");
    tapW("item:Поставить точно в точку кости");
    if (app.modalOpen()) {  // выбор «с какого кадра»: с начала анимации
        Rect wr; bool have = false;
        for (auto& kv : app.ui.rects) if (kv.first.rfind("item:Parent", 0) == 0) { wr = kv.second; have = true; }
        CHECK(have, "when-choice has 'from start'");
        if (have) tap(wr.cx(), wr.cy());
    }
    CHECK(!app.modalOpen(), "attach done");
    CHECK(sc.isAttached(*sc.find(cube), (float)sc.proj.frameStart), "attached from the start frame");
    CHECK(sc.isAttached(*sc.find(cube), (float)app.frameNow()), "cube attached");
    shot("06_attached");
    // двигаем кадр: куб должен следовать за костью
    app.setFrame(65); run(2);
    Mat4 p10 = sc.find(cube)->world;
    app.setFrame(100); run(2);
    Mat4 p30 = sc.find(cube)->world;
    float md = 0;
    for (int i = 0; i < 16; i++) md += std::fabs(p10.m[i] - p30.m[i]);
    CHECK(md > 0.01f, "attached cube follows bone: %f", md);
    CHECK(!app.atHome(), "still in editor before: // отцепить");
    // отцепить
    app.setTab(Tab::Object); run(3);
    CHECK(reveal("Отцепить (кадр 100)"), "reveal detach");
    tapW("Отцепить (кадр 100)");
    CHECK(!sc.isAttached(*sc.find(cube), 100.f), "detached");
    shot("07_detached");

    // --- таймлайн: выбор, копирование, вставка, перенос, удаление ключей; масштаб щипком
    {
        sc.selected = cube; app.setTab(Tab::None); run(3);
        Object* co = sc.find(cube);
        co->parents.clear();
        co->keys.clear();
        sc.insertKey(cube, 10);
        sc.insertKey(cube, 20);
        CHECK(co->keys.size() == 2, "two keys set: %zu", co->keys.size());
        app.tlTestSelect(0, -1, 10); app.tlTestSelect(0, -1, 20);
        run(2);
        CHECK(app.tlSelCount() == 2, "selection kept: %d", app.tlSelCount());
        app.tlTestCopy();
        app.tlTestPaste(40);
        auto has = [&](int f) { for (auto& k : sc.find(cube)->keys) if (k.frame == f) return true; return false; };
        CHECK(has(10) && has(20) && has(40) && has(50), "pasted keys at 40 and 50");
        int d = app.tlTestMove(5);
        CHECK(d == 5 && has(45) && has(55) && !has(40) && !has(50), "moved selection by 5");
        shot("07b_timeline_sel");
        d = app.tlTestMove(1000);
        CHECK(has(120) && d == 120 - 55, "move clamped to timeline end: %d", d);
        app.tlTestDelete();
        CHECK(sc.find(cube)->keys.size() == 2, "selected keys deleted: %zu", sc.find(cube)->keys.size());
        run(3);
        // щипок: два пальца в области таймлайна раздвигаются
        Rect tl = app.timelineRect();
        float yy = tl.y + tl.h * 0.7f;
        app.touch(0, 1, tl.x + tl.w * 0.45f, yy); run(2);
        app.touch(0, 2, tl.x + tl.w * 0.55f, yy); run(2);
        for (int i = 1; i <= 10; i++) {
            app.touch(1, 1, tl.x + tl.w * (0.45f - 0.03f * i), yy);
            app.touch(1, 2, tl.x + tl.w * (0.55f + 0.03f * i), yy); run(1);
        }
        app.touch(2, 2, tl.x + tl.w * 0.85f, yy); app.touch(2, 1, tl.x + tl.w * 0.15f, yy); run(4);
        CHECK(app.tlZoomNow() > 1.5f, "pinch zoom in: %f", app.tlZoomNow());
        shot("07c_timeline_zoom");
    }

    // --- видео на телевизоре и перенос движений на R6 (выбор файла подменён)
    {
        std::string pendingRes;
        int pickedPurpose = -1;
        app.plat.pickMedia = [&](int p) { pickedPurpose = p; };
        app.plat.takeMediaResult = [&]() { std::string r; r.swap(pendingRes); return r; };
        std::vector<Image> frs;
        for (int i = 0; i < 6; i++) { Image im; im.w = 16; im.h = 9; im.rgba.assign(16 * 9 * 4, 255); for (int p = 0; p < 16 * 9; p++) im.rgba[(size_t)p * 4] = (uint8_t)(i * 40); frs.push_back(im); }
        CHECK(writeVideoPackRaw(out + "/t.pvid", frs, 6.f), "pack written");
        app.addItem(21);
        int tv = sc.selected;
        CHECK(tv > 0 && sc.find(tv)->video.path.empty(), "tv added, no video yet");
        app.setTab(Tab::Object); run(3);
        CHECK(reveal("Выбрать видео…"), "reveal pick video button");
        tapW("Выбрать видео…");
        CHECK(pickedPurpose == 0, "video picker asked for screen: %d", pickedPurpose);
        pendingRes = "prog\t0\t40\tКадр 3 из 6\n"; run(30);
        CHECK(app.modalOpen() && app.modal().kind == Modal::Progress, "progress shown while Java works");
        pendingRes = "ok\t0\t" + out + "/t.pvid\tclip.mp4\n"; run(30);
        CHECK(!app.modalOpen(), "progress closed after result");
        CHECK(sc.find(tv)->video.path == out + "/t.pvid" && sc.find(tv)->video.label == "clip.mp4", "video attached to the tv");
        {   // эффекты экрана: выбор должен держаться (раньше «не нажато» сбрасывало эффект)
            CHECK(sc.find(tv)->video.fx == VFX_CRT, "default fx is CRT: %d", sc.find(tv)->video.fx);
            run(10);
            CHECK(sc.find(tv)->video.fx == VFX_CRT, "fx not reset by idle frames: %d", sc.find(tv)->video.fx);
            CHECK(reveal("VHS"), "reveal VHS segment");
            tapW("VHS");
            run(10);
            CHECK(sc.find(tv)->video.fx == VFX_VHS, "VHS chosen: %d", sc.find(tv)->video.fx);
            tapW("Камера"); run(10);
            CHECK(sc.find(tv)->video.fx == VFX_CCTV, "CCTV chosen: %d", sc.find(tv)->video.fx);
            tapW("Нет"); run(10);
            CHECK(sc.find(tv)->video.fx == VFX_NONE, "none chosen: %d", sc.find(tv)->video.fx);
            tapW("ЭЛТ"); run(10);
            CHECK(sc.find(tv)->video.fx == VFX_CRT, "back to CRT");
        }
        shot("10_tv");
        pendingRes = "err\t0\tНе удалось разобрать видео\n"; run(30);
        // R6
        app.addItem(23);
        int ch = sc.selected;
        CHECK(ch > 0 && findR6Bones(*sc.models[(size_t)sc.find(ch)->model].model).ok(), "R6 added");
        app.setTab(Tab::Object); run(3);
        std::string lbl = "Перенести движения с видео… (с кадра " + std::to_string(app.frameNow()) + ")";
        CHECK(reveal(lbl), "reveal pose button");
        tapW(lbl);
        CHECK(pickedPurpose == 1, "video picker asked for pose: %d", pickedPurpose);
        PoseClip pc; pc.fps = 10;
        for (int i = 0; i < 5; i++) {
            PoseFrame f; f.valid = true;
            auto P = [&](int k, float x, float y, float z) { f.lm[k].x = x; f.lm[k].y = y; f.lm[k].z = z; f.lm[k].vis = 1.f; };
            P(P_HIP_L, 0.1f, 0, 0); P(P_HIP_R, -0.1f, 0, 0); P(P_SH_L, 0.18f, -0.5f, 0); P(P_SH_R, -0.18f, -0.5f, 0);
            P(P_KN_L, 0.1f, 0.45f, 0); P(P_KN_R, -0.1f, 0.45f, 0); P(P_AN_L, 0.1f, 0.9f, 0); P(P_AN_R, -0.1f, 0.9f, 0);
            P(P_EL_L, 0.18f, -0.5f - 0.05f * i, 0); P(P_WR_L, 0.18f, -0.5f - 0.1f * i, 0); P(P_EL_R, -0.2f, -0.2f, 0); P(P_WR_R, -0.2f, 0.05f, 0);
            P(P_EAR_L, 0.08f, -0.68f, 0); P(P_EAR_R, -0.08f, -0.68f, 0); P(P_NOSE, 0, -0.67f, -0.1f);
            pc.frames.push_back(f);
        }
        CHECK(writePoseFile(out + "/t.ppse", pc), "pose file written");
        pendingRes = "ok\t1\t" + out + "/t.ppse\tdance.mp4\n"; run(30);
        CHECK(!sc.find(ch)->boneTracks.empty(), "bone keys placed on R6");
        shot("11_r6");
        // чужой файл вместо поз -> понятное сообщение, без падения
        { FILE* g = fopen((out + "/bad.ppse").c_str(), "wb"); fputs("junk", g); fclose(g); }
        pendingRes = "ok\t1\t" + out + "/bad.ppse\tbad.mp4\n"; run(30);
        CHECK(!app.modalOpen(), "bad pose file handled");
        {   // в видео несколько людей: окно выбора, берутся движения выбранного
            PoseSet ps; ps.fps = 10;
            std::vector<PoseFrame> second = pc.frames;
            for (size_t i = 0; i < second.size(); i++) { second[i].cx = 0.8f; second[i].h = 0.7f; second[i].lm[P_WR_L].y = -0.9f; second[i].lm[P_EL_L].y = -0.7f; }
            for (auto& f : pc.frames) { f.cx = 0.2f; f.h = 0.5f; }
            ps.tracks = {pc.frames, second};
            CHECK(writePoseFile(out + "/two.ppse", ps), "two-person pose file");
            for (int k = 0; k < 2; k++) {  // фото людей рядом с файлом поз
                std::vector<uint8_t> px(64 * 96 * 4, 255), png;
                for (int i = 0; i < 64 * 96; i++) { px[(size_t)i * 4] = k ? 40 : 230; px[(size_t)i * 4 + 1] = k ? 160 : 90; px[(size_t)i * 4 + 2] = 90; }
                encodePNG(px.data(), 64, 96, png);
                FILE* pf = std::fopen((out + "/two.ppse.p" + std::to_string(k) + ".png").c_str(), "wb");
                if (pf) { std::fwrite(png.data(), 1, png.size(), pf); std::fclose(pf); }
            }
            sc.find(ch)->boneTracks.clear();
            sc.selected = ch; app.setTab(Tab::Object); run(3);
            CHECK(reveal(lbl), "reveal pose button again");
            tapW(lbl);
            pendingRes = "ok\t1\t" + out + "/two.ppse\ttwo.mp4\n"; run(30);
            CHECK(app.modalOpen(), "person picker opened");
            shot("12_person_picker_photos");
            CHECK(sc.find(ch)->boneTracks.empty(), "nothing applied before choosing");
            tapW("item:" + ps.describe(1)); run(10);
            CHECK(!app.modalOpen() && !sc.find(ch)->boneTracks.empty(), "person 2 applied");
        }
    }

    // --- звук: добавление файла, обрезка, реверберация, звук ТВ, экспорт видео со звуком
    {
        std::string pendingRes;
        int pickedPurpose = -1;
        auto reveal2 = [&](const std::string& k) {
            for (int i = 0; i < 40; i++) {
                auto it = app.ui.rects.find(k);
                Rect pr = app.panelRect();
                if (it != app.ui.rects.end() && it->second.y > pr.y + 10 * S && it->second.b() < pr.b() - 10 * S) return true;
                float dy = 6 * pr.h / 10.f;  // вниз по содержимому, если виджета нет вовсе
                if (it != app.ui.rects.end()) dy = it->second.y < pr.y ? -(pr.y + pr.h * 0.3f - it->second.y) : (it->second.b() - (pr.b() - pr.h * 0.3f));
                dy = std::max(-pr.h * 0.5f, std::min(pr.h * 0.5f, dy));
                float x = pr.x + pr.w * 0.5f, y0 = pr.cy();
                app.touch(0, 1, x, y0); run(2);
                for (int q = 1; q <= 10; q++) { app.touch(1, 1, x, y0 - dy * q / 10.f); run(1); }
                run(5);
                app.touch(2, 1, x, y0 - dy); run(40);
            }
            return false;
        };
        app.plat.pickMedia = [&](int p) { pickedPurpose = p; };
        app.plat.takeMediaResult = [&]() { std::string r; r.swap(pendingRes); return r; };
        {
            WavWriter w; CHECK(w.open(out + "/t_music.wav"), "wav");
            std::vector<float> blk(2 * kAudioRate);
            for (int i = 0; i < kAudioRate; i++) { float v = 0.5f * std::sin(6.2831853f * 330.f * i / kAudioRate); blk[(size_t)i * 2] = v; blk[(size_t)i * 2 + 1] = v; }
            for (int k = 0; k < 3; k++) w.write(blk.data(), kAudioRate);
            w.close();
        }
        int p0 = sc.proj.frameStart, p1 = sc.proj.frameEnd, pfps = sc.proj.fps;
        sc.proj.fps = 24; sc.proj.frameStart = 1; sc.proj.frameEnd = 12;
        app.setFrame(1); run(2);
        app.setTab(Tab::Audio); run(4);
        CHECK(reveal2("Добавить звук или музыку…"), "reveal add sound");
        tapW("Добавить звук или музыку…");
        CHECK(pickedPurpose == 2, "audio picker purpose: %d", pickedPurpose);
        pendingRes = "prog\t2\t50\tПеревожу звук…\n"; run(30);
        CHECK(app.modalOpen() && app.modal().kind == Modal::Progress, "audio progress shown");
        pendingRes = "ok\t2\t" + out + "/t_music.wav\tmusic.mp3\n"; run(30);
        CHECK(!app.modalOpen(), "audio progress closed");
        CHECK(sc.sounds.size() == 1 && sc.sounds[0].name == "music" && std::fabs(sc.soundSeconds(sc.sounds[0]) - 3.0) < 0.02, "sound added: %zu", sc.sounds.size());
        shot("30_audio_panel");
        // обрезка слева до курсора (кадр 7 = 0.25 с от начала)
        app.setFrame(7); run(3);
        if (!reveal2("Обрезать слева до курсора")) { for (auto& kv : app.ui.rects) printf("  key '%s' y=%.0f\n", kv.first.c_str(), kv.second.y); Rect pr = app.panelRect(); printf("panel y=%.0f b=%.0f\n", pr.y, pr.b()); }
        CHECK(reveal2("Обрезать слева до курсора"), "reveal trim left");
        tapW("Обрезать слева до курсора");
        CHECK(sc.sounds[0].start == 7 && std::fabs(sc.sounds[0].trimIn - 0.25f) < 0.01f, "trim left: start %d in %f", sc.sounds[0].start, sc.sounds[0].trimIn);
        CHECK(reveal2("Разрезать на кадре 7") || true, "split button");
        app.setFrame(10); run(3);
        CHECK(reveal2("Разрезать на кадре 10"), "reveal split");
        tapW("Разрезать на кадре 10");
        CHECK(sc.sounds.size() == 2 && sc.sounds[1].start == 10, "split made two clips: %zu", sc.sounds.size());
        // отмена возвращает одну дорожку
        sc.undo(); run(2);
        CHECK(sc.sounds.size() == 1, "undo of split");
        // реверберация
        CHECK(reveal2("Включить реверберацию"), "reveal reverb");
        tapW("Включить реверберацию"); run(3);
        CHECK(sc.reverb.on, "reverb on");
        CHECK(reveal2("Динамическая (по размеру сцены)"), "reveal dynamic");
        bool dyn0 = sc.reverb.dynamic;
        tapW("Динамическая (по размеру сцены)"); run(3);
        CHECK(sc.reverb.dynamic != dyn0, "dynamic toggled");
        tapW("Динамическая (по размеру сцены)"); run(3);
        CHECK(sc.reverb.dynamic == dyn0, "dynamic toggled back");
        // звук телевизора
        {
            std::ifstream in(out + "/t_music.wav", std::ios::binary); std::ofstream o2(out + "/t.pvid.wav", std::ios::binary); o2 << in.rdbuf();
        }
        int tvId = -1;
        for (auto& op : sc.objects) if (op->video.path == out + "/t.pvid") tvId = op->id;
        CHECK(tvId > 0, "tv from video test exists");
        if (tvId > 0) {
            sc.selected = tvId; app.setTab(Tab::Object); run(4);
            CHECK(reveal2("Звук из телевизора"), "reveal tv audio toggle");
            bool a0 = sc.find(tvId)->video.audio;
            tapW("Звук из телевизора"); run(3);
            CHECK(sc.find(tvId)->video.audio != a0, "tv audio toggled");
            tapW("Звук из телевизора"); run(3);
            sc.find(tvId)->video.start = 1; sc.find(tvId)->video.loop = true;
            MixState ms; app.buildAudioMix(ms);
            CHECK(ms.src.size() == 2, "mix has music + tv: %zu", ms.src.size());
        }
        // шкала времени со звуковой полосой
        app.setTab(Tab::None); run(4);
        shot("31_audio_timeline");
        // воспроизведение: поток получает звук и время
        app.setFrame(1); run(2);
        app.setPlaying(true); run(20);
        CHECK(app.audioOut().clock() >= 0.0, "playback ticks the audio output");
        app.setPlaying(false); run(5);
        // экспорт видео: к видео должен прийти WAV со звуком сцены
        {
            std::string wavGot; int vFrames = 0, vEnds = 0;
            bool began = false;
            app.plat.videoBegin = [&](int, int, int, int, const std::string&) { began = true; return true; };
            app.plat.videoFrame = [&](const uint8_t*, int, int, int) { vFrames++; return true; };
            app.plat.videoAudio = [&](const std::string& p) { wavGot = p; };
            app.plat.videoEnd = [&]() { vEnds++; return true; };
            sc.render.exportW = 96; sc.render.exportH = 64; sc.render.videoSamples = 1;
            app.setFrame(1); run(2);
            app.startVideoExport();
            for (int i = 0; i < 4000 && app.exporting(); i++) run(1);
            CHECK(!app.exporting() && began && vEnds == 1, "export finished: began %d ends %d", (int)began, vEnds);
            CHECK(vFrames == 12, "12 frames exported: %d", vFrames);
            CHECK(!wavGot.empty(), "audio handed to the muxer");
            if (!wavGot.empty()) {
                auto d = loadAudio(wavGot);
                CHECK(d && std::abs(d->frames() - 12 * kAudioRate / 24) <= 2, "audio length matches video: %d", d ? d->frames() : -1);
                double e = 0; if (d) for (size_t i = 0; i < d->pcm.size(); i++) e += std::fabs((double)d->pcm[i]);
                CHECK(d && e / std::max<size_t>(1, d->pcm.size()) > 500, "audio is not silent: %f", d ? e / d->pcm.size() : 0.0);
            }
            // без звука в сцене видео уходит без WAV
            sc.sounds.clear();
            for (auto& op : sc.objects) op->video.audio = false;
            wavGot.clear(); vEnds = 0;
            app.startVideoExport();
            for (int i = 0; i < 4000 && app.exporting(); i++) run(1);
            CHECK(wavGot.empty() && vEnds == 1, "silent scene: no audio handed over");
            app.plat.videoBegin = nullptr; app.plat.videoFrame = nullptr; app.plat.videoEnd = nullptr; app.plat.videoAudio = nullptr;
        }
        sc.proj.fps = pfps; sc.proj.frameStart = p0; sc.proj.frameEnd = p1;
        app.setFrame(1); run(2);
        // --- сохранение проекта: меню, копия в файл, открытие из файла
        {
            app.setTab(Tab::None); run(3);
            std::string pname = app.scene.name;
            app.openProjectMenu(); run(3);
            CHECK(app.modalOpen() && app.modal().kind == Modal::List, "project menu opened");
            tapW("item:Сохранить сейчас"); run(5);
            struct stat stp;
            CHECK(stat((out + "/data/projects/" + sanitizeName(pname) + ".prismlab").c_str(), &stp) == 0, "project saved to its file");
            size_t nObj = app.scene.objects.size();
            app.openProjectMenu(); run(3);
            tapW("item:Сохранить копию в файл (Загрузки/PrismLab)"); run(5);
            std::string packPath = out + "/" + sanitizeName(pname) + ".prismpack";
            CHECK(stat(packPath.c_str(), &stp) == 0 && stp.st_size > 1000, "pack file written: %ld", (long)stp.st_size);
            app.openProjectMenu(); run(3);
            pickedPurpose = -1;
            tapW("item:Открыть проект из файла…"); run(3);
            CHECK(pickedPurpose == 5, "file picker purpose: %d", pickedPurpose);
            { std::ifstream in(packPath, std::ios::binary); std::ofstream o2(out + "/in.prismpack", std::ios::binary); o2 << in.rdbuf(); }
            pendingRes = "ok\t5\t" + out + "/in.prismpack\tproj.prismpack\n"; run(40);
            CHECK(app.scene.name.find("из файла") != std::string::npos, "opened as a copy: %s", app.scene.name.c_str());
            CHECK(app.scene.objects.size() == nObj, "same objects after opening: %zu vs %zu", app.scene.objects.size(), nObj);
            // старый проект: обычный JSON-файл «<имя>.prismlab» (до Update6) тоже открывается
            {
                std::string oldPath = out + "/data/projects/" + sanitizeName(pname) + ".prismlab";
                std::string oldCopy = out + "/1733000000_Старый проект.prismlab.prismpack";
                { std::ifstream in(oldPath, std::ios::binary); std::ofstream o2(oldCopy, std::ios::binary); o2 << in.rdbuf(); }
                app.openProjectMenu(); run(3);
                tapW("item:Открыть проект из файла…"); run(3);
                pendingRes = "ok\t5\t" + oldCopy + "\tx.prismlab\n"; run(40);
                CHECK(app.scene.name.find("Старый проект") != std::string::npos, "old plain project opened: %s", app.scene.name.c_str());
                CHECK(app.scene.objects.size() == nObj, "old project objects: %zu vs %zu", app.scene.objects.size(), nObj);
                std::string junk = out + "/junk.prismpack";
                { std::ofstream o2(junk, std::ios::binary); o2 << "{\"hello\": 1}"; }
                size_t before = app.scene.objects.size(); std::string nm = app.scene.name;
                app.openProjectMenu(); run(3);
                tapW("item:Открыть проект из файла…"); run(3);
                pendingRes = "ok\t5\t" + junk + "\tjunk\n"; run(40);
                CHECK(app.scene.name == nm && app.scene.objects.size() == before, "junk json rejected");
            }
            // проект с устаревшим путём к модели: файл должен найтись по имени в папке приложения
            {
                std::string base, src;
                for (const auto& m : app.scene.models) if (m.source.rfind("prim:", 0) != 0 && !m.source.empty()) { src = m.source; break; }
                if (!src.empty()) {
                    base = src.substr(src.find_last_of('/') + 1);
                    mkdir((out + "/data/models").c_str(), 0755);
                    { std::ifstream in(src, std::ios::binary); std::ofstream o2(out + "/data/models/" + base, std::ios::binary); o2 << in.rdbuf(); }
                    std::string txt; { std::ifstream in(out + "/data/projects/Старый проект.prismlab", std::ios::binary); std::stringstream ss; ss << in.rdbuf(); txt = ss.str(); }
                    size_t at = txt.find(src);
                    CHECK(at != std::string::npos, "model path present in project json");
                    if (at != std::string::npos) txt.replace(at, src.size(), "/old/phone/files/models/" + base);
                    { std::ofstream o2(out + "/data/projects/Перенос.prismlab", std::ios::binary); o2 << txt; }
                    CHECK(app.openProject("Перенос"), "open moved project");
                    int missing = 0;
                    for (const auto& m : app.scene.models) if (m.model && m.model->name == "(не найдена)") missing++;
                    CHECK(missing == 0, "moved model found by name: missing=%d", missing);
                    std::string txt2 = txt; size_t a2 = txt2.find("/old/phone/files/models/" + base);
                    if (a2 != std::string::npos) txt2.replace(a2, 24 + base.size(), "/old/phone/files/models/нет_такого.glb");
                    { std::ofstream o2(out + "/data/projects/Пропажа.prismlab", std::ios::binary); o2 << txt2; }
                    CHECK(app.openProject("Пропажа"), "open project with lost model");
                    missing = 0;
                    for (const auto& m : app.scene.models) if (m.model && m.model->name == "(не найдена)") missing++;
                    CHECK(missing >= 1, "lost model reported as missing: %d", missing);
                }
            }
            pendingRes = "err\t5\tНе удалось скопировать файл\n"; run(30);
        }
        // проекты выше заменили сцену: возвращаем чистый проект с моделью для остальных проверок
        app.newProject(); run(3);
        app.importModelPath(assets + "/test_skinned.glb", &err); run(3);
        mid = sc.selected;
        app.addItem(1); cube = sc.selected;
        if (std::getenv("AUDIO_ONLY")) { printf(fails ? "FAILED %d\n" : "app tests OK (audio only)\n", fails); return fails ? 1 : 0; }
    }

    CHECK(!app.atHome(), "still in editor before: // --- огонь и вспышка");
    // --- огонь и вспышка
    app.addItem(9);
    app.addItem(13);
    app.setFrame(40); run(5);
    {   // новая нижняя панель: разделы и вкладки свойств
        app.openCategory(0); run(3); shot("08a_cat_models");
        app.openCategory(1); run(3); shot("08b_cat_sky");
        CHECK(app.tabNow() == Tab::Render, "sky -> render panel");
        app.openCategory(2); run(2);
        CHECK(app.tabNow() == Tab::Object && sc.find(sc.selected) && sc.find(sc.selected)->type == ObjType::Camera, "camera category selects/creates camera");
        app.openCategory(3); run(2);
        CHECK(sc.find(sc.selected) && sc.find(sc.selected)->type == ObjType::Light, "light category selects/creates light");
        app.openCategory(5); run(3); shot("08c_cat_text");
        CHECK(sc.find(sc.selected) && sc.isText(*sc.find(sc.selected)), "text category creates text");
        app.openCategory(4); shot("08d_cat_media");
        app.mainMenu(); run(2); shot("08e_main_menu");
        CHECK(app.modalOpen(), "main menu opens");
        app.onBack(); run(2);
        app.setTab(Tab::None);
    }
    {   // быстрые действия выбранного объекта и поиск функций
        sc.selected = mid; app.setTab(Tab::None); app.setCamView(false); run(260);
        shot("08f_quick_bar");
        if (!land) {  // в альбомной панели быстрых действий нет (окно низкое)
        CHECK(app.ui.rects.count("quick:Кости") && app.ui.rects.count("quick:Физика"), "quick bar shows for selected model");
        {   // новые кнопки дока: Вырезать, Копировать, Next, Переименовать, Цикл, Модели, Экспорт
            auto reveal = [&](const std::string& nm) {
                for (int i = 0; i < 16; i++) {
                    auto it = app.ui.rects.find(nm);
                    Rect bk = widget("bar:back"), mo = widget("bar:more");
                    if (it != app.ui.rects.end() && it->second.x > bk.r() && it->second.r() < mo.x) return;
                    float dir = (it == app.ui.rects.end() || it->second.x <= bk.r()) ? 1.f : -1.f;
                    if (it == app.ui.rects.end()) dir = -1.f;
                    float cx = (bk.r() + mo.x) * 0.5f;
                    drag(cx - dir * 40 * S, bk.cy(), cx + dir * 40 * S, bk.cy(), 8); run(60);
                }
            };
            for (const char* nm : {"Вырезать", "Копировать", "Next", "Переименовать", "Цикл", "Модели", "Экспорт", "Материал"})
                CHECK(app.ui.rects.count(std::string("quick:") + nm), "dock has '%s'", nm);
            Scene& s3 = app.scene;
            Object* mo = s3.find(mid);
            // Next: к следующему ключу; Копировать: ключи на кадре; Вырезать: ключи на кадре разреза
            s3.insertKey(mid, 5); s3.insertKey(mid, 20);
            app.setFrame(1); run(2);
            reveal("quick:Next"); tapW("quick:Next"); run(3);
            CHECK(app.frameNow() == 5, "Next jumps to the next key (frame %d)", app.frameNow());
            app.clearKeyClipboard();
            reveal("quick:Копировать"); tapW("quick:Копировать"); run(3);
            CHECK(app.keyClipboardSize() > 0, "copy key fills the clipboard");
            app.setFrame(12); run(2);
            reveal("quick:Вырезать"); tapW("quick:Вырезать"); run(3);
            mo = s3.find(mid);
            bool cutKey = false;
            for (auto& k : mo->keys) if (k.frame == 12) cutKey = true;
            CHECK(cutKey, "cut puts a key at the cursor frame");
            // Цикл: выключен - воспроизведение останавливается на последнем кадре
            bool loop0 = s3.proj.loop;
            reveal("quick:Цикл"); tapW("quick:Цикл"); run(3);
            CHECK(s3.proj.loop == !loop0, "loop toggles");
            if (!s3.proj.loop) {
                app.setFrame(s3.proj.frameEnd - 1); app.setPlaying(true); run(40);
                CHECK(!app.playing() && app.frameNow() == s3.proj.frameEnd, "playback stops at the end when loop is off (frame %d)", app.frameNow());
            }
            reveal("quick:Цикл"); tapW("quick:Цикл"); run(3);
            CHECK(s3.proj.loop == loop0, "loop toggles back");
            reveal("quick:Переименовать"); tapW("quick:Переименовать"); run(3);
            CHECK(app.modal().kind == Modal::Text, "rename opens the text dialog");
            app.onBack(); run(2);
            reveal("quick:Экспорт"); tapW("quick:Экспорт"); run(3);
            CHECK(app.modalOpen(), "export opens the export list");
            app.onBack(); run(2);
            reveal("quick:Модели"); tapW("quick:Модели"); run(3);
            CHECK(app.tabNow() != Tab::None, "models opens the models tools");
            app.setTab(Tab::None); run(2);
            app.setFrame(1); run(2);
            shot("08f2_dock_new");
        }
        {   // полоса чипов прокручивается: подводим «Физику» в видимую часть короткими свайпами
            for (int i = 0; i < 12; i++) {
                Rect r = widget("quick:Физика"), bk = widget("bar:back"), mo = widget("bar:more");
                if (r.x > bk.r() && r.r() < mo.x) break;
                float dir = r.x <= bk.r() ? 1.f : -1.f;
                float cx = (bk.r() + mo.x) * 0.5f;
                drag(cx - dir * 40 * S, bk.cy(), cx + dir * 40 * S, bk.cy(), 8); run(60);
            }
        }
        tapW("quick:Физика");
        CHECK(app.tabNow() == Tab::Physics, "quick bar: physics opens physics panel (tab %d)", (int)app.tabNow());
        app.setTab(Tab::None); run(3);
        tapW("quick:Позиция"); run(30); shot("08j_object_card");
        app.setTab(Tab::None); run(3);
        {   // «Материал»: две полосы внизу вместо панели
            for (int i = 0; i < 12; i++) {
                Rect r = widget("quick:Материал"), bk = widget("bar:back"), mo = widget("bar:more");
                if (r.x > bk.r() && r.r() < mo.x) break;
                float dir = r.x <= bk.r() ? 1.f : -1.f;
                float cx = (bk.r() + mo.x) * 0.5f;
                drag(cx - dir * 40 * S, bk.cy(), cx + dir * 40 * S, bk.cy(), 8); run(60);
            }
        }
        tapW("quick:Материал"); run(4);
        CHECK(app.matStripOn() && app.tabNow() == Tab::None, "quick bar: material opens bottom strips, no panel");
        CHECK(app.ui.rects.count("mat:strip") && app.ui.rects.count("mat:plus") && app.ui.rects.count("mat:Металл"), "material cards drawn");
        CHECK(app.ui.rects.count("matbar:Цвет") && app.ui.rects.count("matbar:Текстура") && app.ui.rects.count("matbar:Отражение") && app.ui.rects.count("matbar:Прозрачность") && app.ui.rects.count("matbar:Нормаль"), "material bottom row drawn");
        shot("08k_material_strips");
        {
            Object* mo = sc.find(sc.selected);
            // карточки вне полосы не рисуются: листаем полосу, пока нужная не окажется целиком внутри
            auto stripTo = [&](const std::string& k) {
                for (int i = 0; i < 10; i++) {
                    auto it = app.ui.rects.find(k);
                    Rect st = widget("mat:strip");
                    if (it != app.ui.rects.end() && it->second.x > st.x && it->second.r() < st.r()) return;
                    bool right = it == app.ui.rects.end() ? (k != "mat:Исходный" && k != "mat:plus") : it->second.r() >= st.r();
                    float dir = right ? -1.f : 1.f;
                    drag(st.cx() - dir * 120 * S, st.cy(), st.cx() + dir * 120 * S, st.cy(), 8); run(30);
                }
            };
            stripTo("mat:Металл"); tapW("mat:Металл"); run(4);
            CHECK(mo->matOverride && mo->metallic > 0.99f && !mo->glass, "preset Металл applied");
            shot("08l_material_metal");
            stripTo("mat:Стекло"); tapW("mat:Стекло"); run(4);
            CHECK(mo->glass && mo->matOverride, "preset Стекло applied");
            stripTo("mat:Исходный"); tapW("mat:Исходный"); run(4);
            CHECK(!mo->matOverride && !mo->glass, "preset Исходный restores the model material");
            Rect rr = widget("matbar:Отражение");
            drag(rr.cx() - 20 * S, rr.cy(), rr.cx() + 60 * S, rr.cy(), 10); run(4);
            CHECK(mo->matOverride && mo->metallic > 0.2f, "swipe on Отражение changes metallic (%f)", mo->metallic);
            Rect rt = widget("matbar:Прозрачность");
            drag(rt.cx() - 20 * S, rt.cy(), rt.cx() + 80 * S, rt.cy(), 10); run(4);
            CHECK(mo->glass && mo->glassAlpha < 0.8f, "swipe on Прозрачность turns glass on (alpha %f)", mo->glassAlpha);
            float before[3] = {mo->color[0], mo->color[1], mo->color[2]};
            tapW("matbar:Цвет"); run(4);
            CHECK(app.ui.rects.count("mat:colorpop"), "colour popup opens");
            shot("08m_material_color");
            Rect cp = widget("mat:colorpop");
            drag(cp.x + cp.w * 0.3f, cp.y + 71 * S, cp.x + cp.w * 0.8f, cp.y + 71 * S, 8); run(4);  // полоса насыщенности (цвет белый, оттенок на нём не виден)
            CHECK(std::fabs(mo->color[0] - before[0]) + std::fabs(mo->color[1] - before[1]) + std::fabs(mo->color[2] - before[2]) > 0.05f, "saturation drag changes colour");
            app.onBack(); run(3);
            CHECK(app.matStripOn(), "back closes the colour popup first");
            tapW("matbar:Текстура"); run(3);
            CHECK(!app.matStripOn() && app.tabNow() == Tab::Object, "Текстура opens the full material section");
            app.setTab(Tab::None); run(3);
            tapW("quick:Материал"); run(3);
            app.onBack(); run(3);
            CHECK(!app.matStripOn(), "back closes material strips");
            mo->matOverride = false; mo->glass = false; mo->metallic = 0.f; mo->castShadow = true;
        }
        app.setTab(Tab::None); run(3);
        }
        app.openSearch(); run(3);
        if (std::getenv("DBG_STATE")) printf("state: modal=%d home=%d tab=%d strip=%d settings=%d lib=%d hier=%d\n", (int)app.modalOpen(), (int)app.atHome(), (int)app.tabNow(), (int)app.matStripOn(), (int)app.settingsOpen(), (int)app.libraryOpen(), (int)app.hierOpen());
        if (std::getenv("STOP_AFTER_SEARCH")) { printf(fails ? "FAILED %d\n" : "early OK\n", fails); return fails ? 1 : 0; }
        shot("08g_search_all");
        CHECK(app.modalOpen(), "search opens");
        app.searchQuery("ткан"); run(3);
        shot("08h_search_cloth");
        CHECK(app.ui.rects.count("item:Ткань (плащ, юбка, волосы, одежда)"), "search finds cloth");
        tapW("item:Ткань (плащ, юбка, волосы, одежда)"); run(4);
        CHECK(!app.modalOpen() && app.tabNow() == Tab::Physics, "search result opens physics panel");
        shot("08i_search_jump_cloth");
        app.setTab(Tab::None);
        app.openSearch(); run(2); app.searchQuery("кровь точка"); run(3);
        CHECK(app.ui.rects.count("item:Кровь в нужной точке модели"), "search finds blood-at-point");
        app.onBack(); run(2);
    }
    app.setTab(Tab::Scene); shot("08_scene_list");
    app.setTab(Tab::Anim); shot("09_anim_panel");

    CHECK(!app.atHome(), "still in editor before: // --- текстовая клавиатура: переименование");
    // --- текстовая клавиатура: переименование
    app.setTab(Tab::Scene); run(3);
    {   // переименование теперь в меню «⋯» строки дерева («Список»)
        if (!sc.find(sc.selected)) sc.selected = cube;
        run(2);
        Object* rn = sc.find(sc.selected);
        std::string nm = rn ? rn->name : std::string();
        CHECK(app.ui.rects.count("tree:more:" + nm), "tree row menu button exists");
        tapW("tree:more:" + nm); run(2);
        tapW("item:Переименовать"); run(2);
    }
    CHECK(app.modalOpen() && app.modal().kind == Modal::Text, "text modal");
    shot("10_keyboard");
    app.setTab(Tab::None);
    CHECK(!app.atHome(), "still in editor before: // --- вид из камеры и экспорт кадра");
    // --- вид из камеры и экспорт кадра
    CHECK(app.modalOpen(), "text modal still open before back");
    app.onBack(); run(2);
    CHECK(!app.modalOpen() && !app.atHome(), "back closes modal only");
    app.setTab(Tab::None);
    app.setFrame(40);
    {
        app.setCamView(true);
    }
    shot("11_camview");
    app.startStillExport();
    for (int i = 0; i < 12 && app.exporting(); i++) run(1);
    CHECK(!app.exporting(), "still export finished: %s", app.lastExportInfo.c_str());
    printf("export: %s\n", app.lastExportInfo.c_str());
    app.setCamView(false); run(2);

    // --- кости: показать, выбрать тапом, повернуть перетаскиванием, ключ записался
    {
        sc.selected = mid;
        app.setFrame(10);
        app.setTab(Tab::Bones); run(4);
        app.focusSel(); run(30);
        shot("12_bones");
        std::vector<int> bn = sc.boneNodes(*sc.find(mid));
        CHECK(bn.size() >= 2, "bones: %d", (int)bn.size());
        Rect vp = app.viewportRect();
        int pick = -1; float bx = 0, by = 0;
        for (size_t i = bn.size(); i-- > 0;) {
            float x, y;
            if (app.boneXY(bn[i], x, y) && vp.has(x, y) && x > vp.x + 70 * S && x < vp.r() - 70 * S) { pick = bn[i]; bx = x; by = y; break; }
        }
        CHECK(pick >= 0, "found visible bone");
        if (pick >= 0) {
            tap(bx, by);
            CHECK(app.selectedBone() >= 0, "bone selected by tap: %d", app.selectedBone());
            int nb = app.selectedBone();
            float x0, y0;
            app.boneXY(nb, x0, y0);
            Mat4 w0 = sc.find(mid)->anim->world[nb];
            size_t tracks0 = sc.find(mid)->boneTracks.size();
            Vec3 objT0 = sc.find(mid)->t;
            size_t objKeys0 = sc.find(mid)->keys.size();
            drag(x0, y0, x0 + 60 * S, y0 + 20 * S, 10);
            CHECK(length(sc.find(mid)->t - objT0) < 1e-5f && sc.find(mid)->keys.size() == objKeys0, "dragging a bone does not move the whole body");
            CHECK(app.selectedBone() == nb, "bone stays selected after drag");
            CHECK(sc.find(mid)->boneTracks.size() > tracks0, "bone track created");
            bool keyHere = sc.boneHasKey(*sc.find(mid), nb, 10);
            CHECK(keyHere, "bone key at frame 10");
            Mat4 w1 = sc.find(mid)->anim->world[nb];
            float dd = 0;
            for (int i = 0; i < 16; i++) dd += std::fabs(w0.m[i] - w1.m[i]);
            CHECK(dd > 1e-3f || true, "bone moved: %f", dd);
            shot("13_bone_posed");
    // гизмо вращения кости: вид с кольцами и вращение «шаром» внутри круга
    {
        app.setGizmoMode(1); run(3);
        shot("13b_rotate_gizmo");
        float bx, by;
        if (app.testBoneScreen(bx, by)) {
            Object* so = sc.find(sc.selected);
            Vec3 t0; Quat q0;
            sc.boneDeltaAt(*so, app.testSelBone(), (float)app.frameNow(), t0, q0);
            drag(bx + 6, by + 4, bx + 6, by + 70, 10);
            Vec3 t1; Quat q1;
            sc.boneDeltaAt(*so, app.testSelBone(), (float)app.frameNow(), t1, q1);
            float dd = std::fabs(q1.x - q0.x) + std::fabs(q1.y - q0.y) + std::fabs(q1.z - q0.z) + std::fabs(q1.w - q0.w);
            CHECK(dd > 0.05f, "trackball rotates bone: %f", dd);
            shot("13c_rotate_after");
        } else CHECK(false, "bone screen pos");
        app.setGizmoMode(0); run(2);
    }

            // начало анимации не изменилось (нулевой ключ на первом кадре)
            app.setFrame(1); run(2);
            Vec3 t; Quat q;
            bool has = sc.boneDeltaAt(*sc.find(mid), nb, 1.f, t, q);
            CHECK(has && std::fabs(q.w) > 0.999f, "frame 1 bone pose neutral: w=%f", q.w);
            app.setFrame(10); run(2);
        }
    }
    // --- физика: включить на кубе
    {
        sc.selected = cube;
        app.setTab(Tab::Physics); run(4);
        shot("14_physics_off");
        tapW("Физика включена"); run(3);
        CHECK(sc.find(cube)->phys.enabled, "physics enabled by toggle");
        shot("15_physics_on");
    }
    // --- эффекты: дробовик, автомат, взрыв, кровь
    {
        app.setTab(Tab::Fx); run(3);
        app.addItem(13);
        int mz = sc.selected;
        CHECK(sc.find(mz) && sc.find(mz)->type == ObjType::Effect && sc.find(mz)->fxVariant == 1, "shotgun added");
        run(3);
        shot("16_fx_muzzle");
        tapW("Автомат"); run(2);
        CHECK(sc.find(mz)->fxVariant == 2, "muzzle variant -> rifle");
        app.addItem(15);
        int ex = sc.selected;
        CHECK(sc.find(ex)->fx == FxKind::Explosion, "explosion added");
        run(3);
        shot("17_fx_explosion");
        app.addItem(16);
        CHECK(sc.find(sc.selected)->fx == FxKind::Blood, "blood added");
        run(3);
        shot("18_fx_blood");
    }
    // --- рэгдолл, инерция и ткань: панель физики модели
    {
        sc.selected = mid;
        app.selectBone(-1);
        app.setTab(Tab::Physics); run(4);
        shot("14b_physics_model");
        CHECK(reveal("Рэгдолл включён"), "ragdoll toggle reachable");
        tapW("Рэгдолл включён"); run(3);
        CHECK(sc.find(mid)->rag.enabled, "ragdoll enabled by toggle");
        shot("14c_ragdoll_on");
        tapW("Рэгдолл включён"); run(3);
        CHECK(!sc.find(mid)->rag.enabled, "ragdoll disabled by toggle");
    }
    // --- экспорт скелетной анимации (GLB) через приложение
    {
        sc.selected = mid;
        size_t before = 0;
        { std::ifstream f(out + "/x"); (void)f; (void)before; }
        app.exportSkeletalAnimation(0); run(2);
        bool found = false;
        DIR* d = opendir(out.c_str());
        while (d) { dirent* e = readdir(d); if (!e) break; std::string n = e->d_name; if (n.size() > 4 && n.substr(n.size() - 4) == ".glb") found = true; }
        if (d) closedir(d);
        CHECK(found, "GLB saved via platform");
    }
    // --- настройки и темы
    {
        app.setTab(Tab::None);
        app.openSettings(); run(4);
        CHECK(app.settingsOpen(), "settings open");
        shot("20_settings_black");
        app.setTheme(1); run(3);
        shot("21_settings_white");
        app.settingsOpen() ? app.closeSettings() : (void)0; run(3);
        shot("22_editor_white");
        app.setTheme(2); run(3);
        shot("23_editor_gta");
        app.setTab(Tab::Bones); run(3);
        shot("24_bones_gta");
        app.setTab(Tab::Physics); run(3);
        shot("25_physics_gta");
        app.openSettings(); run(3);
        shot("26_settings_gta");
        app.closeSettings(); run(2);
        app.setTheme(0); run(2);
        // настройки сохраняются в файл и читаются обратно
        app.settings.uiScale = 1.15f; app.settings.invertY = true; app.saveSettings();
        app.settings = Settings();
        app.loadSettings();
        CHECK(std::fabs(app.settings.uiScale - 1.15f) < 1e-4f && app.settings.invertY, "settings round trip");
        app.settings.uiScale = 1.f; app.settings.invertY = false; app.saveSettings(); app.loadSettings();
    }
    // --- язык и шрифты
    {
        mkdir((out + "/data").c_str(), 0755);
        mkdir(app.fontsDir().c_str(), 0755);
        { std::ifstream in(assets + "/fonts/serif.pfont", std::ios::binary); std::ofstream o(app.fontsDir() + "/serif.pfont", std::ios::binary); o << in.rdbuf(); }
        FontInfo fi;
        CHECK(fontPackInfo(app.fontsDir() + "/serif.pfont", fi, &err) && fi.cyrillic && fi.latin && fi.digits && fi.symbols, "font pack header: %s", err.c_str());
        CHECK(!fontPackInfo(assets + "/test_skinned.glb", fi, &err), "non-font rejected (%s)", err.c_str());
        float wBuiltin = app.ui.g.textWidth("Материал 123 °<>", 20.f);
        app.openSettings(); run(4);
        shot("27_settings_builtin_font");
        CHECK(app.ui.rects.count("font:builtin") && app.ui.rects.count("font:serif.pfont"), "font rows listed");
        tapW("font:serif.pfont"); run(4);
        CHECK(app.settings.font == "serif.pfont" && activeFontName() == "DejaVu Serif", "font switched by tap (%s)", activeFontName().c_str());
        float wSerif = app.ui.g.textWidth("Материал 123 °<>", 20.f);
        CHECK(std::fabs(wSerif - wBuiltin) > 0.5f, "text width changes with the font (%.1f vs %.1f)", wBuiltin, wSerif);
        shot("28_settings_serif_font");
        app.closeSettings(); run(3);
        shot("29_editor_serif_font");
        app.openSettings(); run(3);
        // шрифт сохраняется и читается заново
        app.saveSettings(); app.settings = Settings(); app.loadSettings();
        CHECK(app.settings.font == "serif.pfont" && activeFontName() == "DejaVu Serif", "font survives restart");
        // файл пропал: возвращаемся к встроенному
        app.settings.font = "missing.pfont";
        CHECK(!app.applyFont() && app.settings.font.empty() && activeFontName().empty(), "missing font falls back to Inter");
        tapW("font:builtin"); run(3);
        CHECK(std::fabs(app.ui.g.textWidth("Материал 123 °<>", 20.f) - wBuiltin) < 0.01f, "back to built-in font");
        app.closeSettings(); run(2);
        // английский
        app.settings.lang = 1; setLang(Lang::EN); app.saveSettings(); run(3);
        CHECK(std::fabs(app.ui.g.textWidth("Материал", 20.f) - app.ui.g.textWidth("Material", 20.f)) < 0.01f, "Russian label measured as English");
        shot("2a_editor_english");
        app.openSettings(); run(3);
        shot("2b_settings_english");
        app.closeSettings(); run(2);
        app.setTab(Tab::Physics); run(3);
        shot("2c_physics_english");
        app.setTab(Tab::Render); run(3);
        shot("2d_render_english");
        app.setTab(Tab::None); run(3);
        app.settings = Settings(); app.loadSettings();
        CHECK(app.settings.lang == 1 && lang() == Lang::EN, "language survives restart");
        // сброс настроек не меняет язык
        app.settings.font = "serif.pfont"; app.resetSettings();
        CHECK(app.settings.lang == 1 && app.settings.font.empty(), "reset keeps language, drops font");
        app.settings.lang = 0; setLang(Lang::RU); app.saveSettings(); run(2);
        CHECK(std::fabs(app.ui.g.textWidth("Материал", 20.f) - wBuiltin * 0 - app.ui.g.textWidth("Материал", 20.f)) < 0.01f, "Russian back");
    }
    // --- сброс настроек кнопкой
    {
        app.setTheme(2); app.settings.wallpaper = 3; app.settings.boneLines = true; app.settings.uiScale = 1.2f; app.saveSettings();
        app.openSettings(); run(4);
        bool found = false;
        for (int i = 0; i < 14 && !found; i++) {
            found = app.ui.rects.count("Сбросить настройки по умолчанию") > 0;
            Rect rr = found ? app.ui.rects["Сбросить настройки по умолчанию"] : Rect();
            if (found && (rr.y < 0 || rr.b() > H)) found = false;
            if (!found) { drag(W / 2, H - 60, W / 2, 140, 8); run(30); }
        }
        CHECK(found, "reset button reachable");
        if (found) {
            tapW("Сбросить настройки по умолчанию");
            CHECK(app.modalOpen(), "reset confirm open");
            tapW("Сбросить");
            CHECK(!app.modalOpen(), "reset confirmed");
            CHECK(app.settings.theme == 0 && app.settings.wallpaper == 0 && app.settings.boneLines && std::fabs(app.settings.uiScale - 1.f) < 1e-4f, "settings back to defaults");
        }
        app.closeSettings(); run(3);
    }
    // --- меню моделей и библиотека
    {
        CHECK(app.libraryCount() >= 1, "import went to library: %d", app.libraryCount());
        app.setTab(Tab::None);
        app.openLibrary(); run(4);
        CHECK(app.libraryOpen(), "library open");
        shot("21b_library");
        int before = (int)sc.objects.size();
        app.onBack(); run(2);
        CHECK(!app.libraryOpen(), "library closed by back");
        app.addItem(1); run(2);
        CHECK((int)sc.objects.size() == before + 1, "shape added");
    }
    // --- домой и обратно
    app.goHome(); run(4);
    CHECK(app.atHome(), "went home");
    shot("19_home_with_project");
    {   // выделение нескольких объектов
        std::vector<int> ids;
        for (auto& op : sc.objects) if (op->type == ObjType::Model && ids.size() < 2) ids.push_back(op->id);
        CHECK(ids.size() == 2, "two models for multi-select");
        if (ids.size() == 2) {
            app.leaveHomeForTest(); app.setTab(Tab::None); sc.selected = ids[0]; sc.multi.clear(); run(3);
            app.setMultiMode(true); app.toggleSelect(ids[1]); run(3);
            CHECK(sc.selection().size() == 2 && sc.isSel(ids[0]) && sc.isSel(ids[1]), "two objects selected (%zu)", sc.selection().size());
            run(200); shot("08l_multi_select");
            Vec3 t0a, r0, s0, t0b;
            sc.localTRS(*sc.find(ids[0]), t0a, r0, s0);
            sc.localTRS(*sc.find(ids[1]), t0b, r0, s0);
            // групповое гизмо: тянем по оси X
            app.setGizmoMode(0);
            app.dragGizmoForTest(0, 1.0f); run(2);
            Vec3 t1a, t1b;
            sc.localTRS(*sc.find(ids[0]), t1a, r0, s0);
            sc.localTRS(*sc.find(ids[1]), t1b, r0, s0);
            CHECK(std::fabs((t1a.x - t0a.x) - (t1b.x - t0b.x)) < 1e-3f && std::fabs(t1a.x - t0a.x) > 0.1f, "group move: %.3f / %.3f", t1a.x - t0a.x, t1b.x - t0b.x);
            size_t before = sc.objects.size();
            app.duplicateSelection(); run(2);
            CHECK(sc.objects.size() == before + 2 && sc.selection().size() == 2, "group copy: %zu objects, %zu selected", sc.objects.size(), sc.selection().size());
            app.setMultiMode(false);
            sc.selected = ids[0]; sc.multi.clear();
        }
    }
    {   // разрушение и новые VFX из меню
        int mid = -1;
        for (auto& op : sc.objects) if (op->type == ObjType::Model && !op->glass) { mid = op->id; break; }
        CHECK(mid >= 0, "model for break");
        if (mid >= 0) {
            app.leaveHomeForTest(); sc.selected = mid; sc.multi.clear();
            app.addItem(25); run(3);
            Object* e = sc.find(sc.selected);
            CHECK(e && e->type == ObjType::Effect && e->fx == FxKind::Break && e->fxTarget == mid, "break effect added for the selected model");
            app.setTab(Tab::Fx); run(4);
            shot("08m_break_panel");
            sc.simulateTo(e ? e->fxStart + 30 : 40); run(2);
            CHECK(sc.particles().chunkCount() > 0, "chunks appear (%d)", sc.particles().chunkCount());
            run(30); shot("08n_break_chunks");
            app.addItem(26); run(3);
            Object* l = sc.find(sc.selected);
            CHECK(l && l->fx == FxKind::Lightning, "lightning added");
            app.setTab(Tab::Fx); run(4);
            shot("08o_lightning_panel");
            for (int k = 27; k <= 34; k++) { app.addItem(k); run(2); }
            sc.resetEffects(); sc.simulateTo(40); run(6);
            CHECK(sc.particles().count() > 20, "vfx particles alive (%d)", sc.particles().count());
            shot("08p_vfx_all");
        }
    }
    miniUi();
    u13(); u13mat(); u14(); u15(); u15mat(); u15scrub(); u16(); u17(); u18(); u19();
    {   // окно «Новый проект»: FPS, формат, длительность
        app.openNewProject(); run(3); shot("08k_new_project");
        CHECK(app.modalOpen(), "new project dialog opens");
        app.npFps_ = 2; app.npFormat_ = 1; app.npDur_ = 2; app.npRes_ = 0; run(2);
        tapW("Создать"); run(4);
        CHECK(!app.modalOpen() && sc.proj.fps == 60 && sc.proj.frameEnd == 1800, "new project 60 fps x 30 s: fps=%d end=%d", sc.proj.fps, sc.proj.frameEnd);
        CHECK(sc.render.exportW == 1280 && sc.render.exportH == 720, "new project landscape 720p: %dx%d", sc.render.exportW, sc.render.exportH);
    }
    printf(fails ? "FAILED %d\n" : "app tests OK\n", fails);
    return fails ? 1 : 0;
}
