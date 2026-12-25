// Тест рендерера на ПК: EGL surfaceless (Mesa) -> PPM. Не часть APK.
// Использование: render_test <outdir> <assets>
#include <cstdio>
#include <cstdlib>
#include <fstream>

#include "importer.h"
#include <chrono>
#include <thread>

#include "video.h"
#include "videoref.h"
#define private public
#include "renderer.h"
#undef private

using namespace eng;

static std::unique_ptr<Model> loadFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
    std::string err, dir = path.substr(0, path.find_last_of('/') + 1);
    FileReader rd = [dir](const std::string& rel, std::vector<uint8_t>& o) {
        std::ifstream g(dir + rel, std::ios::binary);
        if (!g) return false;
        o.assign(std::istreambuf_iterator<char>(g), {});
        return true;
    };
    auto m = importModel(path.substr(path.find_last_of('/') + 1), d.data(), d.size(), rd, &err);
    if (m) m->upload();
    return m;
}
static void savePPM(const std::string& path, const std::vector<uint8_t>& px, int w, int h, bool flip) {
    FILE* f = fopen(path.c_str(), "wb");
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int y = 0; y < h; y++) {
        int yy = flip ? h - 1 - y : y;
        for (int x = 0; x < w; x++) fwrite(&px[((size_t)yy * w + x) * 4], 1, 3, f);
    }
    fclose(f);
}

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    std::string out = argv[1], assets = argv[2];
    const int W = 720, H = 1280;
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

    GLuint fbo, color;
    glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glGenTextures(1, &color); glBindTexture(GL_TEXTURE_2D, color);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);

    Renderer rd;
    if (!rd.init()) { fprintf(stderr, "renderer init failed\n"); return 1; }
    printf("hdrFloat=%d\n", rd.hdrFloat());

    Scene sc;
    auto prim = [&](const char* k, Vec3 t, Vec3 s, float r, float g, float bl, float met, float rough) {
        int id = sc.addPrimitive(k);
        for (auto& m : sc.models) if (m.model && !m.model->uploaded) m.model->upload();
        Object* o = sc.find(id);
        o->t = t; o->s = s; o->matOverride = true; o->color[0] = r; o->color[1] = g; o->color[2] = bl; o->metallic = met; o->roughness = rough;
        return id;
    };
    prim("cube", {-1.2f, 0.5f, 0}, {1, 1, 1}, 0.8f, 0.2f, 0.15f, 0.f, 0.5f);
    prim("sphere", {0.2f, 0.5f, 0.2f}, {1, 1, 1}, 0.9f, 0.8f, 0.3f, 1.f, 0.25f);
    prim("sphere", {1.5f, 0.5f, -0.3f}, {1, 1, 1}, 0.2f, 0.5f, 0.9f, 0.f, 0.15f);
    prim("cylinder", {0.f, 0.5f, -2.0f}, {1, 1, 1}, 0.3f, 0.8f, 0.4f, 0.f, 0.8f);
    int sk = sc.addModel(loadFile(assets + "/test_skinned.glb"), assets + "/test_skinned.glb", "skinned");
    if (sc.find(sk)) { sc.find(sk)->t = {-0.3f, 0, 1.6f}; }
    int fire = sc.addEffect(FxKind::Fire);
    sc.find(fire)->t = {2.2f, 0.f, 1.2f};
    int mz = sc.addEffect(FxKind::Muzzle);
    sc.find(mz)->t = {-2.f, 1.f, 1.5f};
    sc.find(mz)->r = {0, 1.2f, 0};
    sc.find(mz)->fxRate = 6;
    int light = sc.addLight(LightKind::Point);
    sc.find(light)->t = {-2.f, 2.f, 1.f};
    sc.find(light)->energy = 6.f;
    // камера
    Object* cam = sc.find(sc.activeCamera);
    cam->t = {4.5f, 3.2f, 6.f};
    Mat4 la = lookAt(cam->t, {0, 0.6f, 0}, {0, 1, 0});
    cam->r = Scene::eulerFromMat(inverse(la));

    sc.simulateTo(30);
    sc.evaluate(30);
    View v = Renderer::cameraView(*cam, (float)W / H);
    if (getenv("NOBLOOM")) sc.render.bloom = false;
    if (getenv("NOAO")) sc.render.ao = false;
    if (getenv("NOSH")) sc.render.shadows = false;
    Overlay ov; ov.grid = true; ov.icons = true;
    sc.selected = sk;
    rd.renderView(sc, v, fbo, RectI{0, 0, W, H}, ov, 1.f);
    std::vector<uint8_t> px((size_t)W * H * 4);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    savePPM(out + "/rt.ppm", px, W, H, true);
    GLenum er = glGetError(); if (er) fprintf(stderr, "GL error 0x%x after realtime\n", er);

    if (getenv("DUMPAO")) {
        glBindFramebuffer(GL_FRAMEBUFFER, rd.rt_.ao[1].fbo);
        int aw = rd.rt_.ao[1].w, ah = rd.rt_.ao[1].h;
        std::vector<uint8_t> ap((size_t)aw * ah * 4);
        glReadPixels(0, 0, aw, ah, GL_RGBA, GL_UNSIGNED_BYTE, ap.data());
        savePPM(out + "/ao.ppm", ap, aw, ah, true);
    }
    if (getenv("DUMPZ")) {
        glBindFramebuffer(GL_FRAMEBUFFER, rd.rt_.hdr.fbo);
        std::vector<float> z((size_t)W * H);
        glReadPixels(0, 0, W, H, GL_DEPTH_COMPONENT, GL_FLOAT, z.data());
        printf("glerr 0x%x\n", glGetError());
        for (int y = 100; y < 160; y++) printf("%d %.9f\n", y, z[(size_t)y * W + 360]);
    }
    if (getenv("DUMPZ")) {
        const char* fs = R"(#version 300 es
precision highp float;
in vec2 v_uv; out vec4 o; uniform sampler2D u_depth; uniform mat4 u_invProj;
void main(){ float d = texture(u_depth, v_uv).r; vec4 p = u_invProj * vec4(v_uv*2.0-1.0, d*2.0-1.0, 1.0); float z = -p.z/p.w; o = vec4(fract(z*4.0), d >= 0.99999 ? 1.0 : 0.0, 0.0, 1.0); })";
        const char* vs = "#version 300 es\nout vec2 v_uv;\nvoid main(){ vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)); v_uv = p; gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }";
        GLuint pr = rd.compile(vs, fs, "dbg");
        glBindFramebuffer(GL_FRAMEBUFFER, fbo); glViewport(0, 0, W, H);
        glUseProgram(pr); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, rd.rt_.hdr.depth);
        glUniform1i(glGetUniformLocation(pr, "u_depth"), 0);
        Mat4 ip = inverse(v.proj);
        glUniformMatrix4fv(glGetUniformLocation(pr, "u_invProj"), 1, GL_FALSE, ip.m);
        glDisable(GL_DEPTH_TEST);
        rd.fullscreen();
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        savePPM(out + "/z.ppm", px, W, H, true);
    }
    std::vector<uint8_t> still;
    sc.selected = -1;
    if (!rd.renderStill(sc, v, 540, 960, 16, still)) { fprintf(stderr, "still failed\n"); return 1; }
    savePPM(out + "/still.ppm", still, 540, 960, false);
    er = glGetError(); if (er) fprintf(stderr, "GL error 0x%x after still\n", er);
    if (getenv("WEATHER")) {  // погода: по кадру на каждый вид
        const char* wn[] = {"none", "rain", "snow", "fog", "storm", "sand"};
        for (int w = 0; w < 6; w++) {
            sc.render.weather = w; sc.render.weatherAmount = 0.85f; sc.render.weatherWind = 4.f;
            sc.render.todOn = true; sc.render.tod = (w == 4 ? 17.5f : 12.f);
            sc.evaluate(w == 4 ? 20.f : 12.f);
            std::vector<uint8_t> wp;
            if (!rd.renderStill(sc, v, 540, 960, 4, wp)) { fprintf(stderr, "weather still failed\n"); continue; }
            savePPM(out + "/wx_" + wn[w] + ".ppm", wp, 540, 960, false);
        }
        sc.render.weather = 0; sc.render.todOn = false;
        er = glGetError(); if (er) fprintf(stderr, "GL error 0x%x after weather\n", er);
    }
    if (getenv("VIDEO")) {  // телевизор: по кадру на каждый экранный эффект
        std::vector<Image> frs;
        for (int i = 0; i < 12; i++) {
            Image im; im.w = 320; im.h = 180; im.rgba.assign((size_t)320 * 180 * 4, 255);
            for (int y = 0; y < 180; y++) for (int x = 0; x < 320; x++) {
                uint8_t* p = &im.rgba[((size_t)y * 320 + x) * 4];
                int bar = ((x + i * 12) / 40) % 8;
                static const uint8_t cols[8][3] = {{235, 235, 235}, {235, 235, 20}, {20, 235, 235}, {20, 235, 20}, {235, 20, 235}, {235, 20, 20}, {20, 20, 235}, {20, 20, 20}};
                for (int c = 0; c < 3; c++) p[c] = y < 130 ? cols[bar][c] : (uint8_t)(x * 255 / 320);
                if (std::abs(y - 40 - (i * 9) % 90) < 6) p[0] = p[1] = p[2] = 255;
            }
            frs.push_back(im);
        }
        writeVideoPackRaw(out + "/v.pvid", frs, 12.f);
        int tv = sc.addVideoScreen(true);
        for (auto& m : sc.models) if (m.model && !m.model->uploaded) m.model->upload();
        Object* to = sc.find(tv);
        to->t = {1.2f, 0.f, 2.6f}; to->r = {0, -0.35f, 0};
        std::string err;
        if (!sc.setVideo(tv, out + "/v.pvid", "test", &err)) fprintf(stderr, "setVideo: %s\n", err.c_str());
        to->video.start = 1;
        const char* fn[] = {"none", "crt", "lcd", "vhs", "cctv"};
        for (int f = 0; f < 5; f++) {
            to->video.fx = f;
            sc.evaluate(30.f);
            std::vector<uint8_t> vp;
            if (!rd.renderStill(sc, v, 540, 960, 4, vp)) { fprintf(stderr, "video still failed\n"); continue; }
            savePPM(out + "/tv_" + fn[f] + ".ppm", vp, 540, 960, false);
        }
        er = glGetError(); if (er) fprintf(stderr, "GL error 0x%x after video\n", er);
    }
    if (getenv("R6")) {  // персонаж R6: покой и поза с поднятой рукой
        int ch = sc.addPrimitive("r6");
        for (auto& m : sc.models) if (m.model && !m.model->uploaded) m.model->upload();
        sc.find(ch)->t = {1.0f, 0.f, 1.8f};
        PoseFrame f; f.valid = true;
        auto P = [&](int i, float x, float y, float z) { f.lm[i].x = x; f.lm[i].y = y; f.lm[i].z = z; f.lm[i].vis = 1.f; };
        P(P_HIP_L, 0.1f, 0, 0); P(P_HIP_R, -0.1f, 0, 0); P(P_SH_L, 0.18f, -0.5f, 0); P(P_SH_R, -0.18f, -0.5f, 0);
        P(P_KN_L, 0.15f, 0.45f, 0); P(P_KN_R, -0.2f, 0.45f, 0); P(P_AN_L, 0.15f, 0.9f, 0); P(P_AN_R, -0.3f, 0.9f, 0);
        P(P_EL_L, 0.18f, -0.75f, 0); P(P_WR_L, 0.18f, -1.0f, 0); P(P_EL_R, -0.43f, -0.5f, 0); P(P_WR_R, -0.68f, -0.5f, 0);
        P(P_EAR_L, 0.08f, -0.68f, 0); P(P_EAR_R, -0.08f, -0.68f, 0); P(P_NOSE, 0.03f, -0.67f, -0.1f);
        PoseClip pc; pc.fps = 30; pc.frames.push_back(f);
        std::string err;
        if (!sc.applyPoseToR6(ch, pc, 1, &err)) fprintf(stderr, "R6: %s\n", err.c_str());
        sc.evaluate(1.f);
        std::vector<uint8_t> rp;
        if (rd.renderStill(sc, v, 540, 960, 4, rp)) savePPM(out + "/r6.ppm", rp, 540, 960, false);
    }
    if (getenv("ALLEN")) {  // чужой персонаж с костями R6 (путь в ALLEN): несколько поз
        std::string path = getenv("ALLEN");
        std::vector<uint8_t> data;
        { FILE* fp = fopen(path.c_str(), "rb"); if (!fp) { fprintf(stderr, "no file\n"); return 1; } fseek(fp, 0, SEEK_END); long n = ftell(fp); fseek(fp, 0, SEEK_SET); data.resize((size_t)n); if (fread(data.data(), 1, (size_t)n, fp) != (size_t)n) return 1; fclose(fp); }
        std::string e;
        auto mdl = importModel("char.gltf", data.data(), data.size(), nullptr, &e);
        if (!mdl) { fprintf(stderr, "import: %s\n", e.c_str()); return 1; }
        int ch = sc.addModel(std::move(mdl), "char.gltf", "char");
        for (auto& m : sc.models) if (m.model && !m.model->uploaded) m.model->upload();
        sc.find(ch)->t = {1.0f, 0.f, 1.8f};
        R6Bones rb = findR6Bones(*sc.models[(size_t)sc.find(ch)->model].model);
        fprintf(stderr, "allen bones ok=%d root=%d torso=%d chest=%d head=%d\n", (int)rb.ok(), rb.root, rb.torso, rb.chest, rb.head);
        auto mk = [&](int variant) {
            PoseFrame f; f.valid = true;
            auto P = [&](int i, float x, float y, float z) { f.lm[i].x = x; f.lm[i].y = y; f.lm[i].z = z; f.lm[i].vis = 1.f; };
            P(P_HIP_L, 0.1f, 0, 0); P(P_HIP_R, -0.1f, 0, 0); P(P_SH_L, 0.18f, -0.5f, 0); P(P_SH_R, -0.18f, -0.5f, 0);
            P(P_KN_L, 0.1f, 0.45f, 0); P(P_KN_R, -0.1f, 0.45f, 0); P(P_AN_L, 0.1f, 0.9f, 0); P(P_AN_R, -0.1f, 0.9f, 0);
            P(P_EL_L, 0.2f, -0.2f, 0); P(P_WR_L, 0.2f, 0.05f, 0); P(P_EL_R, -0.2f, -0.2f, 0); P(P_WR_R, -0.2f, 0.05f, 0);
            P(P_EAR_L, 0.08f, -0.68f, 0); P(P_EAR_R, -0.08f, -0.68f, 0); P(P_NOSE, 0, -0.67f, -0.1f);
            if (variant == 1) { P(P_EL_L, 0.18f, -0.75f, 0); P(P_WR_L, 0.18f, -1.0f, 0); P(P_EL_R, -0.43f, -0.5f, 0); P(P_WR_R, -0.68f, -0.5f, 0); }
            if (variant == 2) { P(P_EL_L, 0.2f, -0.5f, -0.25f); P(P_WR_L, 0.2f, -0.5f, -0.5f); P(P_KN_R, -0.1f, 0.4f, -0.3f); P(P_AN_R, -0.1f, 0.75f, -0.35f); }
            return f;
        };
        for (int var = 0; var < 3; var++) {
            PoseClip pc; pc.fps = 30; pc.frames.push_back(mk(var));
            std::string err;
            if (!sc.applyPoseToR6(ch, pc, 1, &err)) fprintf(stderr, "ALLEN: %s\n", err.c_str());
            sc.evaluate(1.f);
            std::vector<uint8_t> rp;
            if (rd.renderStill(sc, v, 540, 960, 4, rp)) savePPM(out + "/allen" + std::to_string(var) + ".ppm", rp, 540, 960, false);
        }
        if (getenv("BLOOD")) {  // кровь на одежде: прогресс 0..1 и смена текстуры по ключам
            Object* co = sc.find(ch);
            PoseClip idle; idle.fps = 30; idle.frames.push_back(mk(0));
            sc.applyPoseToR6(ch, idle, 1, nullptr);
            const float ps[] = {0.f, 0.25f, 0.5f, 0.8f, 1.f};
            for (int k = 0; k < 5; k++) {
                co->bloodKeys.clear();
                co->blood.progress = ps[k];
                sc.evaluate(1.f);
                std::vector<uint8_t> rp;
                if (rd.renderStill(sc, v, 540, 960, 4, rp)) savePPM(out + "/blood" + std::to_string(k) + ".ppm", rp, 540, 960, false);
            }
            if (getenv("MASK")) {
                co->blood.maskPath = getenv("MASK"); co->blood.progress = 0.6f; sc.evaluate(1.f);
                std::vector<uint8_t> rp;
                if (rd.renderStill(sc, v, 540, 960, 4, rp)) savePPM(out + "/blood_mask.ppm", rp, 540, 960, false);
                co->blood.maskPath.clear();
            }
            if (getenv("SWAP")) {
                co->blood.progress = 0.f;
                co->swapTex = -1;
                for (auto& mm : sc.models[(size_t)co->model].model->meshes) if (mm.texture >= 0) { co->swapTex = mm.texture; break; }
                co->texSlots.push_back(getenv("SWAP"));
                TexKey a; a.frame = 1; a.slot = 0; TexKey b2; b2.frame = 20; b2.slot = 1;
                co->texKeys = {a, b2};
                co->bloodKeys = {ScalarKey{1, 0.f, 1}, ScalarKey{40, 1.f, 1}};
                for (float fr : {10.f, 30.f}) {
                    sc.evaluate(fr);
                    std::vector<uint8_t> rp;
                    if (rd.renderStill(sc, v, 540, 960, 4, rp)) savePPM(out + "/swap_f" + std::to_string((int)fr) + ".ppm", rp, 540, 960, false);
                }
                fprintf(stderr, "swapTex=%d now(f30)=%d blood(f30)=%f\n", co->swapTex, co->texNow, co->bloodNow);
            }
        }
    }
    if (getenv("CINE")) {   // кино-свет: тёмный фон, глянцевый пол, красный контровой слева и голубой справа
        Scene c;
        rd.fxScene_ = nullptr;
        RenderSettings& rs = c.render;
        rs.skyBrightness = 0.12f; rs.floorRoughness = 0.28f; rs.floorColor[0] = rs.floorColor[1] = 0.16f; rs.floorColor[2] = 0.167f;
        rs.dfog = true; rs.dfogDensity = 0.92f; rs.dfogRange = 16.f; rs.dfogColor[0] = 0.008f; rs.dfogColor[1] = 0.011f; rs.dfogColor[2] = 0.022f;
        rs.bloomStrength = 0.45f; rs.rim = 1.1f; rs.specGain = 1.2f; rs.contrast = 1.1f;
        if (getenv("PLAIN")) { rs.rim = 0.f; rs.specGain = 0.f; rs.dfog = false; rs.bloom = false; }
        for (auto& o : c.objects) if (o->type == ObjType::Light) o->energy = 0.5f;
        auto add = [&](const char* k, Vec3 t, Vec3 sc, float col, float rough, float metal) {
            int id = c.addPrimitive(k); Object* o = c.find(id); o->t = t; o->s = sc; o->color[0] = o->color[1] = o->color[2] = col; o->roughness = rough; o->metallic = metal;
        };
        add("cylinder", {0, 0.75f, 0}, {0.7f, 1.5f, 0.5f}, 0.25f, 0.35f, 0.f);
        add("sphere", {0, 1.8f, 0}, {0.55f, 0.55f, 0.55f}, 0.7f, 0.3f, 0.f);
        add("cube", {1.4f, 0.4f, -1.2f}, {0.8f, 0.8f, 0.8f}, 0.5f, 0.25f, 0.6f);
        add("sphere", {-1.3f, 0.35f, 0.5f}, {0.7f, 0.7f, 0.7f}, 0.6f, 0.2f, 1.f);
        add("cube", {0, 1.f, -9.f}, {3.f, 2.f, 1.f}, 0.5f, 0.7f, 0.f);
        auto lamp = [&](Vec3 at, float r, float g, float b, float e) { int id = c.addLight(LightKind::Point); Object* l = c.find(id); l->t = at; l->lcolor[0] = r; l->lcolor[1] = g; l->lcolor[2] = b; l->energy = e; l->lradius = 9.f; };
        lamp({-1.9f, 1.9f, -1.1f}, 1.f, 0.08f, 0.05f, 38.f);
        lamp({2.0f, 1.6f, -0.7f}, 0.08f, 0.38f, 1.f, 34.f);
        Object* cc = c.find(c.activeCamera);
        cc->t = {0.6f, 1.8f, 4.6f};
        cc->r = Scene::eulerFromMat(inverse(lookAt(cc->t, {0.f, 0.9f, 0.f}, {0, 1, 0})));
        for (auto& m : c.models) if (m.model && !m.model->uploaded) m.model->upload();
        c.evaluate(1);
        View vc = Renderer::cameraView(*cc, 1.f);
        std::vector<uint8_t> pc;
        if (rd.renderStill(c, vc, 640, 640, 8, pc)) savePPM(out + (getenv("PLAIN") ? "/cine_plain.ppm" : "/cine.ppm"), pc, 640, 640, false);
        return 0;
    }
    if (getenv("FX")) {
        // кадры эффектов: вспышки, взрывы разной силы, кровь
        struct Shot { const char* name; FxKind k; int variant; float power; int frame; float rate; };
        const Shot shots[] = {
            {"fx_pistol", FxKind::Muzzle, 0, 1.f, 1, 0}, {"fx_pistol_f2", FxKind::Muzzle, 0, 1.f, 2, 0}, {"fx_pistol_f4", FxKind::Muzzle, 0, 1.f, 4, 0}, {"fx_pistol_f6", FxKind::Muzzle, 0, 1.f, 6, 0}, {"fx_shotgun", FxKind::Muzzle, 1, 1.f, 1, 0}, {"fx_rifle", FxKind::Muzzle, 2, 1.f, 4, 3},
            {"fx_boom_small", FxKind::Explosion, 0, 0.5f, 8, 0}, {"fx_boom_mid", FxKind::Explosion, 0, 1.f, 8, 0}, {"fx_boom_big", FxKind::Explosion, 0, 3.f, 8, 0},
            {"fx_boom_big_late", FxKind::Explosion, 0, 3.f, 30, 0}, {"fx_blood_burst", FxKind::Blood, 0, 1.f, 12, 0}, {"fx_blood_burst_late", FxKind::Blood, 0, 1.f, 60, 0},
            {"fx_blood_flow", FxKind::Blood, 1, 1.f, 50, 0}};
        for (const Shot& sh : shots) {
            Scene s2;
            rd.fxScene_ = nullptr;
            if (getenv("NOBLOOM")) s2.render.bloom = false;
            if (getenv("NOAO")) s2.render.ao = false;
            if (getenv("NOSH")) s2.render.shadows = false;
            if (getenv("NOCONTACT")) s2.render.contactShadows = false;
            Object* c2 = s2.find(s2.activeCamera);
            c2->t = {3.2f, 1.6f, 4.2f};
            if (getenv("DARK")) {   // тёмная сцена и камера ближе - чтобы оценить цвет пламени
                c2->t = {0.9f, 1.25f, 2.0f}; s2.render.skyBrightness = 0.08f;
            }
            Mat4 l2 = lookAt(c2->t, {0.f, getenv("DARK") ? 1.f : 0.8f, 0.f}, {0, 1, 0});
            c2->r = Scene::eulerFromMat(inverse(l2));
            int e = s2.addEffect(sh.k);
            Object* eo = s2.find(e);
            eo->t = {-0.6f, 1.0f, 0.f};
            eo->r = {0, 1.5708f, 0};  // ось Z смотрит вдоль +X
            eo->fxStart = 1; eo->fxEnd = sh.k == FxKind::Blood && sh.variant == 1 ? 90 : 24;
            eo->fxVariant = sh.variant; eo->fxPower = sh.power; eo->fxRate = (int)sh.rate;
            s2.evaluate(1);
            s2.simulateTo(sh.frame);
            s2.evaluate((float)sh.frame);
            View v2 = Renderer::cameraView(*s2.find(s2.activeCamera), 1.f);
            std::vector<uint8_t> px2;
            if (!rd.renderStill(s2, v2, 540, 540, 4, px2)) { fprintf(stderr, "fx still failed %s\n", sh.name); continue; }
            savePPM(out + "/" + sh.name + ".ppm", px2, 540, 540, false);
            if (getenv("DBGHDR")) {
                glBindFramebuffer(GL_FRAMEBUFFER, rd.st_.accum.fbo);
                int aw = rd.st_.accum.w, ah = rd.st_.accum.h;
                std::vector<float> f((size_t)aw * ah * 4);
                glReadPixels(0, 0, aw, ah, GL_RGBA, GL_FLOAT, f.data());
                int nn = 0, ni = 0; float mx = 0; int mxi = -1;
                for (size_t i = 0; i < f.size(); i += 4) {
                    for (int c = 0; c < 3; c++) { float x = f[i + c]; if (x != x) { if (nn < 3) printf("  nan at (%d,%d) ch %d\n", (int)(i / 4) % aw, (int)(i / 4) / aw, c); nn++; } else if (std::isinf(x)) ni++; else if (x > mx) { mx = x; mxi = (int)(i / 4); } }
                }
                printf("%s: nan=%d inf=%d max=%g at (%d,%d)\n", sh.name, nn, ni, mx, mxi % aw, mxi / aw);
            }
        }
    }
    {   // разрушение и VFX: стоп-кадры
        auto shotScene = [&](Scene& s3, const char* name, int frame, Vec3 camPos, Vec3 look) {
            Object* c3 = s3.find(s3.activeCamera);
            c3->t = camPos;
            Mat4 l3 = lookAt(camPos, look, {0, 1, 0});
            c3->r = Scene::eulerFromMat(inverse(l3));
            s3.resetEffects();
            for (int f = 1; f <= frame; f++) s3.simulateTo(f);
            s3.evaluate((float)frame);
            View v3 = Renderer::cameraView(*c3, 1.f);
            std::vector<uint8_t> px3;
            if (!rd.renderStill(s3, v3, 540, 540, 2, px3)) { fprintf(stderr, "still failed %s\n", name); return; }
            savePPM(out + "/" + name + ".ppm", px3, 540, 540, false);
        };
        {
            Scene s3;
            s3.proj.fps = 24; s3.proj.frameEnd = 80;
            int cube = s3.addPrimitive("cube");
            for (auto& m : s3.models) if (m.model && !m.model->uploaded) m.model->upload();
            Object* co = s3.find(cube);
            co->t = {0, 0.75f, 0}; co->s = {1.5f, 1.5f, 1.5f}; co->matOverride = true; co->color[0] = 0.8f; co->color[1] = 0.25f; co->color[2] = 0.15f; co->roughness = 0.5f;
            int e = s3.addEffect(FxKind::Break);
            Object* eo = s3.find(e);
            eo->fxTarget = cube; eo->fxStart = 5; eo->fxCount = 40; eo->fxPower = 1.6f; eo->t = {0.3f, 1.1f, 0.9f}; eo->r = {0, 3.14159f, 0};
            shotScene(s3, "break_a", 8, {3.2f, 2.2f, 4.5f}, {0, 0.7f, 0});
            shotScene(s3, "break_b", 14, {3.2f, 2.2f, 4.5f}, {0, 0.5f, 0});
            shotScene(s3, "break_c", 60, {3.2f, 2.2f, 4.5f}, {0, 0.3f, 0});
        }
        {
            Scene s4;
            s4.proj.fps = 24; s4.proj.frameEnd = 80;
            struct P { FxKind k; int var; Vec3 pos; } ps[] = {{FxKind::Lightning, 0, {-3.f, 0.02f, 0}}, {FxKind::Shockwave, 0, {-1.2f, 0.02f, 0}}, {FxKind::Aura, 0, {0.8f, 0.02f, 0}}, {FxKind::Portal, 0, {2.6f, 1.1f, 0}}, {FxKind::Slash, 0, {0.f, 1.f, 2.0f}}};
            for (auto& q : ps) {
                int id = s4.addEffect(q.k);
                Object* o = s4.find(id);
                o->t = q.pos; o->fxVariant = q.var; o->fxStart = 6; o->fxEnd = 80;
            }
            shotScene(s4, "vfx_a", 10, {0, 2.2f, 8.f}, {0, 1.0f, 0});
            shotScene(s4, "vfx_b", 16, {0, 2.2f, 8.f}, {0, 1.0f, 0});
            printf("vfx particles: %d\n", s4.particles().count());
            {
                Scene s5; s5.proj.fps = 24; s5.proj.frameEnd = 80;
                int id = s5.addEffect(FxKind::Aura); Object* o = s5.find(id); o->t = {0, 0.02f, 0}; o->fxStart = 1; o->fxEnd = 80; o->fxScale = 1.5f;
                shotScene(s5, "vfx_c", 30, {0, 1.2f, 3.5f}, {0, 1.0f, 0});
                printf("aura particles: %d err 0x%x\n", s5.particles().count(), glGetError());
                Scene s6; s6.proj.fps = 24; s6.proj.frameEnd = 80;
                id = s6.addEffect(FxKind::Shockwave); o = s6.find(id); o->t = {0, 0.02f, 0}; o->fxStart = 3; o->fxEnd = 60;
                shotScene(s6, "vfx_d", 8, {0, 3.f, 6.f}, {0, 0.f, 0});
                Scene s7; s7.proj.fps = 24; s7.proj.frameEnd = 80;
                id = s7.addEffect(FxKind::Lightning); o = s7.find(id); o->t = {0, 0.02f, 0}; o->fxStart = 3; o->fxEnd = 60;
                shotScene(s7, "vfx_e", 4, {0, 4.f, 9.f}, {0, 3.f, 0});
            }
        }
    }
    {   // ---- размытие движения и глубина резкости
        auto diffCount = [](const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, int th) {
            size_t n = 0;
            for (size_t i = 0; i + 3 < a.size() && i + 3 < b.size(); i += 4) {
                int d = std::abs((int)a[i] - b[i]) + std::abs((int)a[i + 1] - b[i + 1]) + std::abs((int)a[i + 2] - b[i + 2]);
                if (d > th) n++;
            }
            return n;
        };
        int bad = 0;
        // 1) без постобработки: ни одного FBO постпроцесса
        sc.evaluate(30);
        std::vector<uint8_t> base;
        rd.renderStill(sc, v, 540, 960, 2, base);
        if (rd.stP_.alive() || rd.rtP_.alive()) { printf("FAIL: post targets exist while disabled\n"); bad++; }
        // 2) MB: поза на предыдущем кадре + сдвиг сферы и скелетной модели
        MotionPrev mp;
        Renderer::snapPoses(sc, mp.poses);
        mp.valid = true;
        sc.evaluate(30);
        Object* sph = nullptr;
        for (auto& op : sc.objects) if (op->type == ObjType::Model && op->t.x > 0.1f && op->t.x < 0.3f) sph = op.get();
        if (!sph) { printf("FAIL: sphere not found\n"); bad++; }
        else {
            Vec3 t0 = sph->t;
            sph->t.x -= 0.6f;  // прошлый кадр: сфера была левее
            sc.evaluate(30);
            Renderer::snapPoses(sc, mp.poses);
            sph->t = t0;
            sc.evaluate(30);
            PostFx fx; fx.mb = true; fx.shutter = 1.f; fx.mbStrength = 1.f; fx.mbSamples = 8;
            std::vector<uint8_t> mb;
            if (!rd.renderStill(sc, v, 540, 960, 2, mb, &fx, &mp)) { printf("FAIL: MB still\n"); bad++; }
            else {
                savePPM(out + "/mb.ppm", mb, 540, 960, false);
                size_t d = diffCount(base, mb, 24);
                printf("MB: differing pixels %zu\n", d);
                if (d < 500) { printf("FAIL: motion blur has no effect\n"); bad++; }
                // пиксели далеко от движущейся сферы (верхний левый угол: небо) не меняются
                size_t dTop = 0;
                for (int y = 0; y < 60; y++) for (int x = 0; x < 100; x++) {
                    size_t i = ((size_t)y * 540 + x) * 4;
                    if (std::abs((int)base[i] - mb[i]) + std::abs((int)base[i + 1] - mb[i + 1]) > 6) dTop++;
                }
                if (dTop > 30) { printf("FAIL: MB touched static sky (%zu)\n", dTop); bad++; }
            }
            // нулевая скорость = картинка как без размытия
            MotionPrev still0; Renderer::snapPoses(sc, still0.poses); still0.valid = true;
            std::vector<uint8_t> z0;
            rd.renderStill(sc, v, 540, 960, 2, z0, &fx, &still0);
            size_t dz = diffCount(base, z0, 10);
            printf("MB zero velocity: differing %zu\n", dz);
            if (dz > 80) { printf("FAIL: zero velocity should not blur\n"); bad++; }
        }
        // 3) скелетная модель: поза с другого кадра
        {
            Scene s2;
            int skid = s2.addModel(loadFile(assets + "/test_skinned.glb"), assets + "/test_skinned.glb", "skinned");
            Object* so = s2.find(skid);
            if (so) {
                so->t = {0, 0, 0};
                Object* c2 = s2.find(s2.activeCamera);
                c2->t = {0.f, 1.2f, 3.5f};
                c2->r = Scene::eulerFromMat(inverse(lookAt(c2->t, {0, 0.9f, 0}, {0, 1, 0})));
                s2.evaluate(8);
                MotionPrev m2; Renderer::snapPoses(s2, m2.poses); m2.valid = true;
                s2.evaluate(16);
                View v2 = Renderer::cameraView(*s2.find(s2.activeCamera), 540.f / 960.f);
                std::vector<uint8_t> a, b;
                rd.renderStill(s2, v2, 540, 960, 2, a);
                PostFx f2; f2.mb = true; f2.shutter = 1.f; f2.mbStrength = 1.f;
                rd.renderStill(s2, v2, 540, 960, 2, b, &f2, &m2);
                savePPM(out + "/mb_skin.ppm", b, 540, 960, false);
                size_t d = diffCount(a, b, 20);
                printf("MB skinned: differing %zu\n", d);
                if (d < 100) { printf("FAIL: skinned motion blur has no effect (does the test model animate?)\n"); }
            }
        }
        // 4) камера: поворот между кадрами размывает небо и пол
        {
            MotionPrev mc;
            Renderer::snapPoses(sc, mc.poses); mc.valid = true; mc.cam = true;
            Object* c = sc.find(sc.activeCamera);
            Vec3 t0 = c->t, r0 = c->r;
            c->r.y += 0.05f; sc.evaluate(30);
            mc.prevView = Renderer::cameraView(*c, 540.f / 960.f).view; mc.prevProj = v.proj;
            c->t = t0; c->r = r0; sc.evaluate(30);
            PostFx f; f.mb = true; f.shutter = 1.f; f.mbStrength = 1.f;
            std::vector<uint8_t> cb;
            rd.renderStill(sc, v, 540, 960, 2, cb, &f, &mc);
            savePPM(out + "/mb_cam.ppm", cb, 540, 960, false);
            size_t d = diffCount(base, cb, 20);
            printf("MB camera: differing %zu\n", d);
            if (d < 500) { printf("FAIL: camera motion blur has no effect\n"); bad++; }
        }
        // 5) DoF: фокус на среднюю сферу, диафрагма открыта
        {
            PostFx f; f.dof = true; f.fstop = 1.4f; f.focus = 6.9f; f.dofSamples = 10;
            std::vector<uint8_t> dof, dofFar;
            if (!rd.renderStill(sc, v, 540, 960, 2, dof, &f)) { printf("FAIL: DoF still\n"); bad++; }
            else {
                savePPM(out + "/dof.ppm", dof, 540, 960, false);
                size_t d = diffCount(base, dof, 24);
                printf("DoF: differing pixels %zu\n", d);
                if (d < 2000) { printf("FAIL: DoF has no effect\n"); bad++; }
            }
            f.focus = 14.f;
            rd.renderStill(sc, v, 540, 960, 2, dofFar, &f);
            savePPM(out + "/dof_far.ppm", dofFar, 540, 960, false);
            // f/22: почти всё резко
            f.fstop = 22.f; f.focus = 6.9f;
            std::vector<uint8_t> small;
            rd.renderStill(sc, v, 540, 960, 2, small, &f);
            size_t ds = diffCount(base, small, 24);
            printf("DoF f/22: differing %zu\n", ds);
        }
        // 6) снова выключено: цели освобождены
        {
            std::vector<uint8_t> off;
            rd.renderStill(sc, v, 540, 960, 2, off);
            if (rd.stP_.alive()) { printf("FAIL: post targets not freed after disable\n"); bad++; }
        }
        // 7) вьюпорт с постобработкой: линии сетки поверх, без ошибок GL
        {
            PostFx f; f.dof = true; f.mb = true; f.fstop = 2.f; f.focus = 6.9f;
            MotionPrev mv; Renderer::snapPoses(sc, mv.poses); mv.valid = true;
            Overlay ov2; ov2.grid = true; ov2.icons = true;
            rd.renderView(sc, v, fbo, RectI{0, 0, W, H}, ov2, 1.f, &f, &mv);
            std::vector<uint8_t> pv((size_t)W * H * 4);
            glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pv.data());
            savePPM(out + "/rt_post.ppm", pv, W, H, true);
            GLenum e2 = glGetError(); if (e2) { printf("FAIL: GL error 0x%x in viewport post\n", e2); bad++; }
            rd.renderView(sc, v, fbo, RectI{0, 0, W, H}, ov2, 1.f);
            if (rd.rtP_.alive()) { printf("FAIL: viewport post targets not freed\n"); bad++; }
        }
        // 7) FX-клипы: вспышка засвечивает кадр, затемнение гасит, пятна и виньетка меняют картинку
        {
            auto meanLuma = [&](const std::vector<uint8_t>& im) { double t = 0; for (size_t i = 0; i < im.size(); i += 4) t += (im[i] + im[i + 1] + im[i + 2]) / 3.0; return t / (double)(im.size() / 4); };
            double l0 = meanLuma(base);
            struct Case { int kind; const char* name; int want; };   // want: 1 ярче, -1 темнее, 0 просто отличается
            const Case cs[] = {{FXC_FLASH, "flash", 1}, {FXC_FADE, "fade", -1}, {FXC_STAINS, "stains", 0}, {FXC_VIGNETTE, "vignette", -1}, {FXC_DESAT, "desat", 0}, {FXC_GLOW, "glow", 0}};
            for (const Case& cc : cs) {
                sc.render.fxClips.clear();
                int idc = sc.addFxClip(cc.kind, 1, 200);
                sc.fxClipById(idc)->fadeIn = 0; sc.fxClipById(idc)->fadeOut = 0; sc.fxClipById(idc)->strength = 1.f;
                sc.evaluate(30);
                std::vector<uint8_t> im;
                rd.renderStill(sc, v, 540, 960, 2, im);
                savePPM(out + "/fx_" + cc.name + ".ppm", im, 540, 960, false);
                double l1 = meanLuma(im);
                size_t dd = diffCount(base, im, 8);
                printf("FX %s: luma %.1f -> %.1f, differing %zu\n", cc.name, l0, l1, dd);
                if (dd < 200) { printf("FAIL: FX clip %s has no visible effect\n", cc.name); bad++; }
                if (cc.want == 1 && !(l1 > l0 + 20)) { printf("FAIL: flash does not brighten\n"); bad++; }
                if (cc.want == -1 && !(l1 < l0 - 3)) { printf("FAIL: FX %s does not darken\n", cc.name); bad++; }
            }
            sc.render.fxClips.clear(); sc.evaluate(30);
            std::vector<uint8_t> again;
            rd.renderStill(sc, v, 540, 960, 2, again);
            if (diffCount(base, again, 2) > 50) { printf("FAIL: image does not return to normal without clips\n"); bad++; }
        }
        GLenum eg = glGetError(); if (eg) { printf("FAIL: GL error 0x%x after post tests\n", eg); bad++; }
        printf(bad ? "POST TESTS FAILED (%d)\n" : "post tests OK\n", bad);
        if (bad) return 1;
    }
    {   // ---- видео-референс
        int bad = 0;
        const int N = 90, VW = 320, VH = 180;   // 90 кадров, 30 к/с видео
        std::vector<Image> frames;
        for (int i = 0; i < N; i++) {
            Image im; im.w = VW; im.h = VH; im.rgba.resize((size_t)VW * VH * 4);
            for (int y = 0; y < VH; y++) for (int x = 0; x < VW; x++) {
                uint8_t* p = &im.rgba[((size_t)y * VW + x) * 4];
                p[0] = (uint8_t)(i * 2); p[1] = (uint8_t)(y < VH / 2 ? 200 : 60); p[2] = (uint8_t)(x * 255 / VW); p[3] = 255;
            }
            frames.push_back(std::move(im));
        }
        std::string pk = out + "/vref.pvid";
        if (!writeVideoPackRaw(pk, frames, 30.f)) { printf("FAIL: writeVideoPackRaw\n"); bad++; }
        {
            VideoRef vr;
            if (!vr.open(pk)) { printf("FAIL: VideoRef open\n"); bad++; }
            else {
                // формула синхронизации: (кадр - 1 - сдвиг) * (fps видео / fps сцены)
                int a = vr.targetFrame(31.f, 0.f, 30.f), b = vr.targetFrame(31.f, 10.f, 30.f), c = vr.targetFrame(31.f, 0.f, 15.f), d = vr.targetFrame(1000.f, 0.f, 30.f), e = vr.targetFrame(-5.f, 0.f, 30.f);
                printf("sync: %d %d %d %d %d\n", a, b, c, d, e);
                if (a != 30 || b != 20 || c != 60 || d != N - 1 || e != 0) { printf("FAIL: sync formula\n"); bad++; }
                if (!vr.waitWindow(40, 5000)) { printf("FAIL: window not filled\n"); bad++; }
                size_t n1 = vr.cachedFrames();
                if (n1 > 31) { printf("FAIL: window too large %zu\n", n1); bad++; }
                vr.waitWindow(80, 5000);
                std::this_thread::sleep_for(std::chrono::milliseconds(150));
                size_t n2 = vr.cachedFrames();
                int act = -1; auto im = vr.get(80, &act);
                printf("window: %zu then %zu frames, frame 80 -> %d\n", n1, n2, act);
                if (n2 > 31 || act != 80 || !im) { printf("FAIL: sliding window eviction\n"); bad++; }
                int a0 = -1; vr.get(20, &a0);  // далеко от окна: отдаёт ближайший доступный, не блокируясь
                if (a0 < 0) { printf("FAIL: no nearest frame\n"); bad++; }
                auto ex = vr.getExact(5);
                if (!ex || ex->rgba[0] != 10) { printf("FAIL: exact frame content\n"); bad++; }
            }
        }
        sc.evaluate(1);
        std::vector<uint8_t> base;
        rd.renderStill(sc, v, 540, 960, 2, base);
        sc.render.vrShow = true; sc.render.vrPath = pk; sc.render.vrMode = 0; sc.render.vrOffset = 0; sc.render.vrFit = true;
        sc.evaluate(31);
        std::vector<uint8_t> bg;
        if (!rd.renderStill(sc, v, 540, 960, 2, bg)) { printf("FAIL: bg still\n"); bad++; }
        else {
            savePPM(out + "/vref_bg.ppm", bg, 540, 960, false);
            // 540x960 экран, видео 16:9 вписано по ширине: высота 303, по центру. Левый верх видео -> цвет кадра 30: R=60 G=200
            int cx = 270, cy = 960 / 2 - 303 / 2 + 8;
            const uint8_t* p = &bg[((size_t)cy * 540 + cx) * 4];
            int ef = (int)std::floor(30.f * 30.f / sc.proj.fps + 1e-4f);
            printf("bg pixel %d %d %d (ожидается около %d 200 127, fps сцены %d)\n", p[0], p[1], p[2], ef * 2, sc.proj.fps);
            if (std::abs((int)p[0] - ef * 2) > 6 || std::abs((int)p[1] - 200) > 14) { printf("FAIL: background colours do not match the video\n"); bad++; }
            const uint8_t* q = &bg[((size_t)10 * 540 + 270) * 4];  // чёрная полоса над видео
            if (q[0] + q[1] + q[2] > 30) { printf("FAIL: letterbox not black (%d %d %d)\n", q[0], q[1], q[2]); bad++; }
        }
        // тот же кадр, другая точка таймлайна => другой кадр видео
        sc.evaluate(61);
        std::vector<uint8_t> bg2;
        rd.renderStill(sc, v, 540, 960, 2, bg2);
        { const uint8_t* p = &bg2[((size_t)(960 / 2 - 303 / 2 + 8) * 540 + 270) * 4];
          int ef2 = (int)std::floor(60.f * 30.f / sc.proj.fps + 1e-4f);
          printf("bg2 pixel %d (ожидается около %d)\n", p[0], ef2 * 2);
          if (std::abs((int)p[0] - ef2 * 2) > 6) { printf("FAIL: frame follows timeline\n"); bad++; } }
        // поверх сцены с прозрачностью 0.5
        sc.render.vrMode = 1; sc.render.vrOpacity = 0.5f;
        sc.evaluate(31);
        std::vector<uint8_t> fg;
        rd.renderStill(sc, v, 540, 960, 2, fg);
        savePPM(out + "/vref_fg.ppm", fg, 540, 960, false);
        { size_t i = ((size_t)(960 / 2 - 303 / 2 + 8) * 540 + 270) * 4;
          int ef3 = (int)std::floor(30.f * 30.f / sc.proj.fps + 1e-4f); int expR = (base[i] + ef3 * 2) / 2;
          printf("fg pixel R %d (сцена %d, видео 60, ожидается %d)\n", fg[i], base[i], expR);
          if (std::abs((int)fg[i] - expR) > 10) { printf("FAIL: foreground blend\n"); bad++; } }
        // выключено: потоки остановлены, память освобождена
        sc.render.vrShow = false;
        std::vector<uint8_t> off;
        rd.renderStill(sc, v, 540, 960, 2, off);
        if (rd.vref_.isOpen()) { printf("FAIL: video ref still open after disable\n"); bad++; }
        // видео вместе с MB и DoF
        sc.render.vrShow = true; sc.render.vrMode = 0; sc.render.vrOpacity = 1.f; sc.evaluate(30);
        { PostFx f; f.dof = true; f.fstop = 1.4f; f.focus = 6.9f; std::vector<uint8_t> t; rd.renderStill(sc, v, 540, 960, 2, t, &f);
          savePPM(out + "/vref_dof.ppm", t, 540, 960, false);
          size_t i = ((size_t)(960 / 2 - 303 / 2 + 8) * 540 + 270) * 4;
          if (std::abs((int)t[i] - (int)std::floor(29.f * 30.f / sc.proj.fps + 1e-4f) * 2) > 8) { printf("FAIL: DoF blurred the video plate (%d)\n", t[i]); bad++; } }
        sc.render.vrShow = false;
        GLenum eg = glGetError(); if (eg) { printf("FAIL: GL error 0x%x after video ref\n", eg); bad++; }
        printf(bad ? "VIDEOREF TESTS FAILED (%d)\n" : "videoref tests OK\n", bad);
        if (bad) return 1;
    }
    printf("done\n");
    return 0;
}
