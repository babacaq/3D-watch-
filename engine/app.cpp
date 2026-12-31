#include <cstdlib>
#include "app.h"
#include "i18n.h"
#include "glb_export.h"

#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>

#include "log.h"
#include "png_writer.h"

namespace eng {

bool readWhole(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), {});
    return true;
}
static std::string dirOf(const std::string& p) { size_t i = p.find_last_of('/'); return i == std::string::npos ? "" : p.substr(0, i + 1); }
static std::string baseOf(const std::string& p) { size_t i = p.find_last_of('/'); return i == std::string::npos ? p : p.substr(i + 1); }

// Поиск файла по имени в папке (на глубину depth): нужен, когда проект переехал и абсолютные пути моделей устарели.
static std::string findByName(const std::string& dir, const std::string& base, int depth) {
    DIR* d = opendir(dir.c_str());
    if (!d) return "";
    std::string found;
    std::vector<std::string> subs;
    while (dirent* e = readdir(d)) {
        std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        if (n == base) { found = dir + "/" + n; break; }
        if (depth > 0) subs.push_back(n);
    }
    closedir(d);
    if (!found.empty()) return found;
    for (const std::string& n : subs) {
        struct stat st;
        std::string sub = dir + "/" + n;
        if (stat(sub.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            found = findByName(sub, base, depth - 1);
            if (!found.empty()) return found;
        }
    }
    return "";
}
static std::string stemOf(const std::string& p) { std::string b = baseOf(p); size_t i = b.find_last_of('.'); return i == std::string::npos ? b : b.substr(0, i); }

static Mat4 axisAngle(Vec3 n, float a) {
    n = normalize(n);
    float s = std::sin(a * 0.5f);
    return fromQuat(Quat(n.x * s, n.y * s, n.z * s, std::cos(a * 0.5f)));
}
static Mat4 translation(Vec3 t) {
    Mat4 m;
    m.m[12] = t.x; m.m[13] = t.y; m.m[14] = t.z;
    return m;
}
static float distPointSeg(float px, float py, float ax, float ay, float bx, float by) {
    float dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
    float t = l2 > 1e-6f ? clampf(((px - ax) * dx + (py - ay) * dy) / l2, 0.f, 1.f) : 0.f;
    float cx = ax + dx * t - px, cy = ay + dy * t - py;
    return std::sqrt(cx * cx + cy * cy);
}

static std::string urlDecode(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size() && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) {
            o += (char)strtol(s.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        } else o += s[i];
    }
    return o;
}

// Читатель файлов рядом с моделью: допускает обратные слэши, %-кодировку и «плоскую» копию из выбора файлов.
static FileReader makeReader(const std::string& dir) {
    return [dir](const std::string& rel, std::vector<uint8_t>& o) {
        std::string r = rel;
        for (char& c : r) if (c == '\\') c = '/';
        if (readWhole(dir + r, o)) return true;
        std::string d = urlDecode(r);
        if (readWhole(dir + d, o)) return true;
        return readWhole(dir + baseOf(d), o);
    };
}

// ============================================================ инициализация
bool App::initGL(int w, int h, float density) {
    W_ = w; H_ = h; density_ = density;
    loadSettings();
    if (!renderer.init()) { ENG_LOG("renderer init failed"); return false; }
    if (!ui.g.init()) { ENG_LOG("ui init failed"); return false; }
    scene.modelLoader = [this](const std::string& src) -> std::unique_ptr<Model> {
        std::vector<uint8_t> data;
        std::string path = src;
        if (!readWhole(path, data)) {
            // файла нет по старому пути (проект перенесли с другой версии/телефона): ищем такой же по имени рядом
            std::string base = baseOf(src), hit;
            const std::string roots[] = {plat.dataDir + "/models", plat.dataDir + "/imported", plat.dataDir,
                                         "/storage/emulated/0/Download/PrismLab", "/storage/emulated/0/Download", "/storage/emulated/0/3D"};
            for (const std::string& r : roots) {
                if (r.empty()) continue;
                hit = findByName(r, base, r == plat.dataDir ? 3 : 2);
                if (!hit.empty() && readWhole(hit, data)) { path = hit; break; }
                hit.clear();
            }
            if (hit.empty()) return nullptr;
        }
        std::string err;
        return importModel(baseOf(path), data.data(), data.size(), makeReader(dirOf(path)), &err);
    };
    scene.evaluate(1.f);
    gl_ = true;
    return true;
}

void App::shutdown() {
    if (!gl_) return;
    for (auto& m : scene.models) if (m.model) m.model->release();
    scene.releaseGL();
    scene.particles().release();
    renderer.release();
    ui.g.release();
    gl_ = false;
}

void App::resize(int w, int h, float density) { W_ = w; H_ = h; density_ = density; }

void App::toast(const std::string& s) {
    toastMsg_ = s;
    toastT_ = 3.0f;
    if (plat.toast) plat.toast(tr(s));
}

void App::uploadPending() {
    for (auto& m : scene.models) if (m.model && !m.model->uploaded) m.model->upload();
}

// ============================================================ импорт и проекты
bool App::importModelData(const std::string& displayName, const uint8_t* d, size_t n, const FileReader& rd, std::string* err) {
    if (isRobloxFile(displayName)) return importRoblox(plat.dataDir + "/" + displayName, displayName, d, n, err, false);
    std::string e;
    auto m = importModel(displayName, d, n, rd, &e);
    if (!m) { if (err) *err = e; return false; }
    float maxDur = 0;
    for (auto& c : m->clips) maxDur = std::max(maxDur, c.duration);
    std::string nm = stemOf(displayName);
    int id = scene.addModel(std::move(m), plat.dataDir + "/" + displayName, nm);
    uploadPending();
    if (maxDur > 0) {
        int need = (int)std::ceil(maxDur * scene.proj.fps) + scene.proj.frameStart;
        if (need > scene.proj.frameEnd) scene.proj.frameEnd = std::min(need, 3000);
    }
    scene.evaluate((float)frameF_);
    scene.selected = id;
    focusSelected();
    autoSaveDirty_ = true;
    return true;
}

bool App::importModelPath(const std::string& path, std::string* err) {
    std::vector<uint8_t> data;
    if (!readWhole(path, data)) { if (err) *err = "не удалось прочитать файл"; return false; }
    if (isRobloxFile(path)) return importRoblox(path, baseOf(path), data.data(), data.size(), err, true);
    std::string e;
    auto m = importModel(baseOf(path), data.data(), data.size(), makeReader(dirOf(path)), &e);
    if (!m) { if (err) *err = e; return false; }
    float maxDur = 0;
    for (auto& c : m->clips) maxDur = std::max(maxDur, c.duration);
    int id = scene.addModel(std::move(m), path, stemOf(path));
    libraryAdd(path);
    uploadPending();
    if (maxDur > 0) {
        int need = (int)std::ceil(maxDur * scene.proj.fps) + scene.proj.frameStart;
        if (need > scene.proj.frameEnd) scene.proj.frameEnd = std::min(need, 3000);
    }
    scene.evaluate((float)frameF_);
    scene.selected = id;
    focusSelected();
    autoSaveDirty_ = true;
    return true;
}

std::vector<std::string> App::listProjects() const {
    std::vector<std::string> out;
    DIR* d = opendir(projectsDir().c_str());
    if (!d) return out;
    while (dirent* e = readdir(d)) {
        std::string n = e->d_name;
        const std::string ext = ".prismlab";
        if (n.size() > ext.size() && n.compare(n.size() - ext.size(), ext.size(), ext) == 0) out.push_back(n.substr(0, n.size() - ext.size()));
    }
    closedir(d);
    std::sort(out.begin(), out.end());
    return out;
}

std::string sanitizeName(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') o += '_';
        else o += c;
    }
    while (!o.empty() && (o.back() == ' ' || o.back() == '.')) o.pop_back();
    return o.empty() ? "Project" : o;
}

bool App::saveProjectAs(const std::string& nameIn, bool quiet) {
    std::string name = sanitizeName(nameIn);
    mkdir(plat.dataDir.c_str(), 0755);
    mkdir(projectsDir().c_str(), 0755);
    std::string path = projectsDir() + "/" + name + ".prismlab";
    std::ofstream f(path, std::ios::binary);
    if (!f) { toast("Не удалось сохранить проект"); return false; }
    scene.name = name;
    std::string s = scene.saveProject();
    f.write(s.data(), (std::streamsize)s.size());
    if (!quiet) { toast("Проект «" + name + "» сохранён"); thumbPending_ = name; }
    homeDirty_ = true;
    return true;
}

bool App::openProject(const std::string& name) {
    std::vector<uint8_t> data;
    if (!readWhole(projectsDir() + "/" + name + ".prismlab", data)) { toast("Проект не найден"); return false; }
    std::string txt((const char*)data.data(), data.size()), err;
    for (auto& m : scene.models) if (m.model) m.model->release();
    if (!scene.loadProject(txt, &err)) { toast("Ошибка проекта: " + err); return false; }
    scene.name = name;
    uploadPending();
    playing_ = false;
    selBone_ = -1;
    tab_ = Tab::None;
    home_ = false;
    gotoFrame(scene.proj.frameStart);
    scene.resetEffects();
    scene.simulateTo(scene.proj.frameStart);
    target_ = {0, 0.9f, 0}; yaw_ = 0.55f; pitch_ = 0.32f; dist_ = 7.5f;
    {   // сообщаем, каких моделей не хватает, чтобы было понятно, что докопировать
        std::string miss; int nm = 0;
        for (const auto& m : scene.models) {
            if (m.source.rfind("prim:", 0) == 0 || (m.model && m.model->name != "(не найдена)")) continue;
            if (nm++ < 3) miss += (miss.empty() ? "" : ", ") + baseOf(m.source);
        }
        if (nm > 0) {
            toast("Открыт «" + name + "», но не найдены модели (" + std::to_string(nm) + "): " + miss + ". Скопируйте их в папку приложения");
            return true;
        }
    }
    toast("Открыт проект «" + name + "»");
    return true;
}

void App::newProject() {
    if (!plat.dataDir.empty() && !home_ && !scene.name.empty() && scene.name != "Untitled") saveProjectAs(scene.name, true);
    for (auto& m : scene.models) if (m.model) m.model->release();
    scene.clear();
    playing_ = false;
    selBone_ = -1; selMesh_ = -1; selMeshObj_ = -1;   // номера объектов в новом проекте начинаются заново
    fxSel_ = -1; fxLane_ = false; fxDrag_ = FxDrag();
    multiMode_ = false; showBones_ = false;
    tab_ = Tab::None;
    tlZoom_ = 1.f; tlPan_ = 0.f; clipSel_ = -1; objPanelOpen_ = addGridOpen_ = moreOpen_ = false;
    frameF_ = 1.0;
    scene.evaluate(1.f);
    target_ = {0, 0.9f, 0}; yaw_ = 0.55f; pitch_ = 0.32f; dist_ = 7.5f;
    home_ = false;
    if (!plat.dataDir.empty()) {
        std::string nn;
        for (int i = 1; i < 1000; i++) {
            nn = "Проект " + std::to_string(i);
            struct stat st;
            if (stat((projectsDir() + "/" + nn + ".prismlab").c_str(), &st) != 0) break;
        }
        scene.name = nn;
        saveProjectAs(nn, true);
        thumbPending_ = nn;
    }
}

void App::loadAutosave() {
    std::vector<uint8_t> data;
    if (!readWhole(plat.dataDir + "/autosave.prismlab", data)) return;
    std::string txt((const char*)data.data(), data.size()), err;
    if (scene.loadProject(txt, &err)) {
        uploadPending();
        frameF_ = scene.proj.frameStart;
        scene.evaluate((float)frameF_);
        scene.simulateTo((int)frameF_);
    }
}

void App::onPause() {
    if (plat.dataDir.empty() || !gl_) return;
    if (!home_ && autoSaveDirty_ && !scene.name.empty() && scene.name != "Untitled") { saveProjectAs(scene.name, true); autoSaveDirty_ = false; }
    mkdir(plat.dataDir.c_str(), 0755);
    std::ofstream f(plat.dataDir + "/autosave.prismlab", std::ios::binary);
    if (f) { std::string s = scene.saveProject(); f.write(s.data(), (std::streamsize)s.size()); }
}

// ============================================================ время
void App::setFrame(int f) { gotoFrame(f); }

void App::gotoFrame(int f) {
    f = std::max(scene.proj.frameStart, std::min(f, scene.proj.frameEnd));
    frameF_ = f;
    scene.simulateTo(f);
    lastSimFrame_ = f;
}

void App::advancePlayback(double dt) {
    if (!playing_) return;
    double fps = std::max(1, scene.proj.fps);
    frameF_ += dt * fps;
    int a = scene.proj.frameStart, b = scene.proj.frameEnd;
    if (frameF_ > b + 0.999 && !scene.proj.loop) {  // «Цикл» выключен: стоп на последнем кадре
        frameF_ = b;
        playing_ = false;
        scene.simulateTo(b);
        lastSimFrame_ = b;
        return;
    }
    if (frameF_ > b + 0.999) {
        frameF_ = a + std::fmod(frameF_ - a, (double)(b - a + 1));
        scene.resetEffects();
        lastSimFrame_ = -1000;
    }
    int f = (int)std::floor(frameF_);
    if (f != lastSimFrame_) {
        scene.simulateTo(f);
        lastSimFrame_ = f;
    }
}

// ============================================================ касания
void App::touch(int action, int id, float x, float y) { events_.push_back({action, id, x, y}); }

bool App::onBack() {
    if (settingsOpen_ && modal_.kind == Modal::None) { settingsOpen_ = false; return true; }
    if (libOpen_ && modal_.kind == Modal::None) { libOpen_ = false; return true; }
    if (modal_.kind != Modal::None) {
        if (exp_.kind == Export::None && !bgActive_) modal_ = Modal();
        return true;
    }
    if (home_) return false;
    if (matPop_) { matPop_ = 0; return true; }
    if (matStrip_) { matStrip_ = false; return true; }
    if (moreOpen_ || addGridOpen_ || objPanelOpen_) { moreOpen_ = addGridOpen_ = objPanelOpen_ = false; return true; }
    if (tab_ != Tab::None) { tab_ = Tab::None; return true; }
    if (camView_) { camView_ = false; return true; }
    goHome();
    return true;
}

// ============================================================ раскладка
void App::layout() {
    float S = ui.S;
    land_ = W_ > H_ * 1.15f;
    if (home_) {
        rTop_ = Rect(0, 0, (float)W_, 0);
        rVP_ = Rect(0, 0, (float)W_, (float)H_);
        rTab_ = rTL_ = rPanel_ = Rect();
        return;
    }
    // Минимализм: верх сцены занимают плавающие кнопки, внизу - таймлайн и одна полоса контекста
    rTop_ = Rect(0, 0, (float)W_, 0);
    bool open = tab_ != Tab::None;
    float barH = (land_ ? 50 : 62) * S;
    if (!land_) {
        float tlH = (tlFull_ ? ((open ? 150 : 164) + (tlTall_ ? 104 : 0) + (tlCtxBar_ ? 31 : 0)) : (settings.timelineStyle == 1 ? 160 : 136)) * S;
        float panelH = open ? std::min(H_ * 0.36f, 330.f * S) : 0.f;
        rTab_ = Rect(0, H_ - barH, (float)W_, barH);
        rTL_ = Rect(0, rTab_.y - tlH, (float)W_, tlH);
        rPanel_ = Rect(0, rTL_.y - panelH, (float)W_, panelH);
        rVP_ = Rect(0, 0, (float)W_, rPanel_.y);
    } else {
        float tlH = (tlFull_ ? (140 + (tlTall_ ? 100 : 0) + (tlCtxBar_ ? 31 : 0)) : (settings.timelineStyle == 1 ? 120 : 102)) * S;
        float panelW = open ? std::min(W_ * 0.42f, 380.f * S) : 0.f;
        rTab_ = Rect(0, H_ - barH, (float)W_, barH);
        rPanel_ = Rect(W_ - panelW, 0, panelW, rTab_.y);
        float mainW = rPanel_.x;
        rTL_ = Rect(0, rTab_.y - tlH, mainW, tlH);
        rVP_ = Rect(0, 0, mainW, rTL_.y);
    }
}

Rect App::cameraViewRect() const {
    float asp = (float)scene.render.exportW / std::max(1, scene.render.exportH);
    float w = rVP_.w, h = w / asp;
    if (h > rVP_.h) { h = rVP_.h; w = h * asp; }
    return Rect(rVP_.cx() - w * 0.5f, rVP_.cy() - h * 0.5f, w, h);
}

View App::currentView(float aspect) const {
    View v;
    Vec3 e = target_ + Vec3(std::cos(pitch_) * std::sin(yaw_), std::sin(pitch_), std::cos(pitch_) * std::cos(yaw_)) * dist_;
    v.eye = e;
    v.view = lookAt(e, target_, {0, 1, 0});
    // ближняя и дальняя плоскости следуют за расстоянием: вблизи без «срезания», вдали без обрезки сцены
    float nearP = clampf(dist_ * 0.015f, 0.03f, 0.5f), farP = std::max(150.f, dist_ * 40.f);
    v.proj = perspective(fov_ * kPi / 180.f, aspect, nearP, farP);
    return v;
}

void App::renderViewport() {
    if (!renderer.ready() || rVP_.w < 8 || rVP_.h < 8) return;
    const Object* cam = camView_ ? scene.find(scene.activeCamera) : nullptr;
    if (camView_ && !cam) camView_ = false;
    Overlay ov;
    if (cam) {
        viewRect_ = cameraViewRect();
        view_ = Renderer::cameraView(*cam, viewRect_.w / viewRect_.h);
        ov.grid = false; ov.icons = false; ov.selection = true; ov.bones = false;
    } else {
        viewRect_ = rVP_;
        view_ = currentView(viewRect_.w / viewRect_.h);
        ov.grid = true; ov.icons = true; ov.selection = true; ov.bones = false;
    }
    eye_ = view_.eye;
    renderer.setPixelScale(ui.S * 0.8f * viewScale_);
    RectI r{(int)viewRect_.x, (int)(H_ - viewRect_.b()), (int)viewRect_.w, (int)viewRect_.h};
    glBindFramebuffer(GL_FRAMEBUFFER, targetFbo_);
    glViewport(0, 0, W_, H_);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(theme::bg.r, theme::bg.g, theme::bg.b, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    renderer.setViewportSolid(vpSolid_);
    PostFx fx = Renderer::postFromSettings(scene, view_, false);
    if (vpSolid_) { fx.mb = false; fx.dof = false; }
    if (fx.mb) Renderer::trackMotion(scene, view_, cam != nullptr, motion_);
    renderer.renderView(scene, view_, targetFbo_, r, ov, viewScale_, fx.any() ? &fx : nullptr, fx.mb ? &motion_ : nullptr);
}

bool App::project(const Vec3& w, float& sx, float& sy) const {
    Mat4 vp = view_.proj * view_.view;
    const float* m = vp.m;
    float cx = m[0] * w.x + m[4] * w.y + m[8] * w.z + m[12];
    float cy = m[1] * w.x + m[5] * w.y + m[9] * w.z + m[13];
    float cw = m[3] * w.x + m[7] * w.y + m[11] * w.z + m[15];
    if (cw < 0.02f) return false;
    sx = viewRect_.x + (cx / cw * 0.5f + 0.5f) * viewRect_.w;
    sy = viewRect_.y + (1.f - (cy / cw * 0.5f + 0.5f)) * viewRect_.h;
    return true;
}

void App::rayFromScreen(float x, float y, Vec3& ro, Vec3& rd) const {
    float nx = (x - viewRect_.x) / viewRect_.w * 2.f - 1.f, ny = 1.f - (y - viewRect_.y) / viewRect_.h * 2.f;
    Mat4 inv = inverse(view_.proj * view_.view);
    auto un = [&](float z) {
        const float* m = inv.m;
        float px = m[0] * nx + m[4] * ny + m[8] * z + m[12], py = m[1] * nx + m[5] * ny + m[9] * z + m[13];
        float pz = m[2] * nx + m[6] * ny + m[10] * z + m[14], pw = m[3] * nx + m[7] * ny + m[11] * z + m[15];
        return Vec3(px / pw, py / pw, pz / pw);
    };
    Vec3 a = un(-1.f), b = un(1.f);
    ro = view_.eye;
    rd = normalize(b - a);
}

// ============================================================ главный кадр
void App::frame(double now) {
    if (!gl_) return;
    now_ = now;
    dt_ = lastTime_ < 0 ? 1.f / 60 : (float)std::min(0.05, std::max(0.0, now - lastTime_));   // защита от «спирали смерти»: кадр дольше 50 мс не догоняем
    lastTime_ = now;
    if (toastT_ > 0) toastT_ -= dt_;
    {   // подсветка материала держится 0.5 с и плавно гаснет
        float k = matFlashObj_ >= 0 ? 1.f - (float)((now_ - matFlashT0_) / 0.5) : 0.f;
        if (k <= 0.f) { matFlashObj_ = -1; k = 0.f; }
        scene.hlObj = matFlashObj_; scene.hlTex = matFlashTex_; scene.hlAmt = k;
    }
    {   // выбор части тела: меш сбрасывается при смене объекта и при выборе кости; обводка берёт выбор отсюда
        const Object* so = scene.find(scene.selected);
        if (scene.selected != selMeshObj_) { selMeshObj_ = scene.selected; selMesh_ = -1; }
        if (selBone_ >= 0) selMesh_ = -1;
        if (!so || so->type != ObjType::Model || selMesh_ >= scene.modelMeshCount(*so)) selMesh_ = -1;
        scene.outBone = (so && so->type == ObjType::Model && selBone_ >= 0) ? selBone_ : -1;
        scene.outMesh = (selBone_ < 0) ? selMesh_ : -1;
    }
    pollVideoJobs(now);
    pollBackground(now);

    // события касаний: не больше одного фронта (нажатие/отпускание) за кадр
    while (!events_.empty()) {
        Ev e = events_.front();
        events_.pop_front();
        bool edge = false;
        if (e.action == 0) {
            ptrs_.push_back({e.id, e.x, e.y});
            if (primaryId_ < 0) { primaryId_ = e.id; primary_.down = true; primary_.x = e.x; primary_.y = e.y; edge = true; }
        } else if (e.action == 1) {
            for (auto& p : ptrs_) if (p.id == e.id) { p.x = e.x; p.y = e.y; }
            if (e.id == primaryId_) { primary_.x = e.x; primary_.y = e.y; }
        } else {
            ptrs_.erase(std::remove_if(ptrs_.begin(), ptrs_.end(), [&](const Ptr& p) { return p.id == e.id; }), ptrs_.end());
            if (e.id == primaryId_) { primary_.x = e.x; primary_.y = e.y; primary_.down = false; primaryId_ = -1; edge = true; }
        }
        if (edge) break;
    }

    // пока палец на экране физика не пересчитывается: перетаскивание гизмо/ползунка иначе запускало пересчёт каждый кадр
    scene.setPhysicsDeferred(primary_.down && !home_);
    uploadPending();
    ui.S = density_ * settings.uiScale;
    updateCameraMotion();
    if (!thumbPending_.empty()) { std::string n = thumbPending_; thumbPending_.clear(); if (!home_ || true) makeThumb(n); }
    layout();
    if (home_) {
        glBindFramebuffer(GL_FRAMEBUFFER, targetFbo_);
        glViewport(0, 0, W_, H_);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(theme::bg.r, theme::bg.g, theme::bg.b, 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        ui.begin(W_, H_, density_ * settings.uiScale, primary_, dt_);
        ui.blocked = modal_.kind != Modal::None || settingsOpen_;
        drawHome();
        ui.blocked = modal_.kind != Modal::None;
        glViewport(0, 0, W_, H_);
        drawSettings();
        ui.blocked = false;
        drawModal();
        drawToast();
        ui.end();
        if (batchAt_ >= 0 && exp_.kind == Export::None) batchNext();   // очередь запускается с главного экрана
        return;
    }
    advancePlayback(dt_);
    if (exp_.kind == Export::None) scene.stepLivePhysics((float)frameF_, playing_ ? dt_ : 0.f);   // физика мешей: один шаг за кадр
    audioTick();
    syncMulti();
    if (bgActive_) playing_ = false;
    if (!playing_ && exp_.kind == Export::None && scene.frame() != (float)(int)std::lround(frameF_)) scene.evaluate((float)(int)std::lround(frameF_));

    if (bgActive_) {   // пока идёт фоновый рендер, 3D-вид не рисуется: видеочип отдан рендеру
        glBindFramebuffer(GL_FRAMEBUFFER, targetFbo_);
        glViewport(0, 0, W_, H_);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(theme::bg.r, theme::bg.g, theme::bg.b, 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    } else renderViewport();

    ui.begin(W_, H_, density_ * settings.uiScale, primary_, dt_);
    ui.blocked = modal_.kind != Modal::None || settingsOpen_ || libOpen_;
    if (ui.pointerDown() && ui.moved()) dtap_.key = 0;   // перетаскивание не считается первым тапом
    vpId_ = ui.zone(rVP_);
    drawTopBar();
    drawViewportOverlay();
    if (tlFull_) { drawTimeline(); drawTlCollapse(); } else { drawMiniTimeline(); drawDelKeyButton(); }
    drawPanel();
    drawBottomBar();
    if (!ui.blocked) viewportGestures();
    ui.blocked = modal_.kind != Modal::None;
    glViewport(0, 0, W_, H_);
    drawLibrary();
    drawSettings();
    ui.blocked = false;
    drawModal();
    drawToast();
    bool rel = ui.releasedNow();
    ui.end();
    if (rel) editStarted_ = false;
    glBindFramebuffer(GL_FRAMEBUFFER, targetFbo_);
    stepExport();
    if (nextShotPending_) makeNextShot();
    if (historyReq_) applyHistory();
    if (batchAt_ >= 0 && exp_.kind == Export::None) batchNext();

    // автосохранение
    if (now - lastAutosave_ > 30.0) { lastAutosave_ = now; if (!plat.dataDir.empty()) onPause(); }
}

// ============================================================ жесты
void App::orbitGesture(float dx, float dy, float zoom, float panX, float panY) {
    float sens = zoom > 0.f || panX != 0.f || panY != 0.f ? 1.f : clampf(settings.orbitSens, 0.2f, 3.f);
    if (dx != 0.f || dy != 0.f) goalOn_ = false;
    yaw_ -= dx * 0.006f * sens;
    pitch_ = clampf(pitch_ + dy * 0.006f * sens * (settings.invertY ? -1.f : 1.f), -1.45f, 1.5f);
    if (zoom > 0.f) dist_ = clampf(dist_ * zoom, 0.4f, 80.f);
    if (panX != 0.f || panY != 0.f) {
        float k = dist_ * 2.f * std::tan(fov_ * kPi / 360.f) / std::max(1.f, viewRect_.h);
        Vec3 right(view_.view.m[0], view_.view.m[4], view_.view.m[8]), up(view_.view.m[1], view_.view.m[5], view_.view.m[9]);
        target_ = target_ - right * (panX * k) + up * (panY * k);
    }
}

void App::cameraGesture(float dyaw, float dpitch, float dolly, float panX, float panY) {
    Object* c = scene.find(scene.activeCamera);
    if (!c) return;
    Vec3 fwd = normalize(-Vec3(c->world.m[8], c->world.m[9], c->world.m[10]));
    Vec3 right = normalize(Vec3(c->world.m[0], c->world.m[1], c->world.m[2]));
    Vec3 up = normalize(Vec3(c->world.m[4], c->world.m[5], c->world.m[6]));
    float pitch = std::asin(clampf(fwd.y, -1.f, 1.f)), yaw = std::atan2(-fwd.x, -fwd.z);
    yaw += dyaw;
    pitch = clampf(pitch + dpitch, -1.5f, 1.5f);
    Vec3 pos(c->world.m[12], c->world.m[13], c->world.m[14]);
    Mat4 R = axisAngle({0, 1, 0}, yaw) * axisAngle({1, 0, 0}, pitch);
    Vec3 nf = normalize(-Vec3(R.m[8], R.m[9], R.m[10]));
    Vec3 nr = normalize(Vec3(R.m[0], R.m[1], R.m[2])), nu = normalize(Vec3(R.m[4], R.m[5], R.m[6]));
    (void)right; (void)up;
    pos = pos + nf * dolly + nr * panX + nu * panY;
    R.m[12] = pos.x; R.m[13] = pos.y; R.m[14] = pos.z;
    scene.setWorld(c->id, R);
}

void App::focusSelected() {
    const Object* o = scene.find(scene.selected);
    if (!o) return;
    Vec3 p = transformPoint(o->world, {0, 0, 0});
    float size = 1.5f;
    Vec3 lo, hi;
    if (scene.localBox(*o, lo, hi)) {
        Mat4 M = o->world * o->fit;
        Vec3 mn{1e30f, 1e30f, 1e30f}, mx{-1e30f, -1e30f, -1e30f};
        for (int i = 0; i < 8; i++) {
            Vec3 q = transformPoint(M, {(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z});
            mn = {std::min(mn.x, q.x), std::min(mn.y, q.y), std::min(mn.z, q.z)};
            mx = {std::max(mx.x, q.x), std::max(mx.y, q.y), std::max(mx.z, q.z)};
        }
        p = (mn + mx) * 0.5f;
        size = std::max(0.5f, length(mx - mn));
    }
    goalTarget_ = p;
    goalDist_ = clampf(size * 1.7f, 1.5f, 60.f);
    goalOn_ = true; goalAng_ = false;
}

void App::viewPreset(int i) {
    // 0 спереди, 1 сзади, 2 слева, 3 справа, 4 сверху, 5 перспектива
    static const float yaw[6] = {0.f, kPi, -kPi * 0.5f, kPi * 0.5f, 0.f, 0.55f};
    static const float pit[6] = {0.04f, 0.04f, 0.04f, 0.04f, 1.45f, 0.32f};
    i = std::max(0, std::min(5, i));
    // кратчайший путь по углу
    float d = yaw[i] - yaw_;
    while (d > kPi) d -= 2 * kPi;
    while (d < -kPi) d += 2 * kPi;
    goalYaw_ = yaw_ + d; goalPitch_ = pit[i];
    goalTarget_ = target_; goalDist_ = dist_;
    goalOn_ = true; goalAng_ = true;
    oVelX_ = oVelY_ = 0;
}

void App::viewPresetMenu() {
    pickList("Вид", {"Спереди", "Сзади", "Слева", "Справа", "Сверху", "Перспектива"}, [this](int i) { viewPreset(i); },
             {Icon::Camera, Icon::Camera, Icon::Camera, Icon::Camera, Icon::Camera, Icon::Cube});
}

// Плавный переход к цели и инерция после броска.
void App::updateCameraMotion() {
    if (goalOn_) {
        float k = 1.f - std::exp(-dt_ * 9.f);
        target_ = lerp(target_, goalTarget_, k);
        dist_ += (goalDist_ - dist_) * k;
        if (goalAng_) { yaw_ += (goalYaw_ - yaw_) * k; pitch_ += (goalPitch_ - pitch_) * k; }
        bool done = length(target_ - goalTarget_) < 1e-3f && std::fabs(dist_ - goalDist_) < 1e-3f &&
                    (!goalAng_ || (std::fabs(yaw_ - goalYaw_) < 2e-3f && std::fabs(pitch_ - goalPitch_) < 2e-3f));
        if (done) { target_ = goalTarget_; dist_ = goalDist_; if (goalAng_) { yaw_ = goalYaw_; pitch_ = goalPitch_; } goalOn_ = false; }
    }
    if ((oVelX_ != 0.f || oVelY_ != 0.f) && gest_ != Gest::Orbit && gest_ != Gest::Pinch && !camView_) {
        orbitGesture(oVelX_ * dt_, oVelY_ * dt_, 0, 0, 0);
        float damp = std::exp(-dt_ * 4.5f);
        oVelX_ *= damp; oVelY_ *= damp;
        if (std::hypot(oVelX_, oVelY_) < 12.f) oVelX_ = oVelY_ = 0.f;
    }
}

void App::setMultiMode(bool on) {
    multiMode_ = on;
    if (on) { multiPrimary_ = scene.selected; toast("Выбор нескольких: касайтесь объектов, чтобы добавлять и убирать их"); }
}

void App::toggleSelect(int id) {
    if (!scene.find(id)) return;
    selBone_ = -1;
    std::vector<int> cur = scene.selection();
    auto it = std::find(cur.begin(), cur.end(), id);
    if (it != cur.end()) cur.erase(it);
    else cur.push_back(id);
    if (cur.empty()) { scene.selected = -1; scene.multi.clear(); multiPrimary_ = -1; return; }
    // основным становится последний добавленный (к нему привязана панель свойств)
    scene.selected = (it == cur.end() || cur.empty()) ? id : cur.front();
    if (it == cur.end()) scene.selected = id;
    scene.multi.assign(cur.begin(), cur.end());
    scene.multi.erase(std::remove(scene.multi.begin(), scene.multi.end(), scene.selected), scene.multi.end());
    multiPrimary_ = scene.selected;
}

void App::selectAllObjects() {
    scene.multi.clear();
    for (auto& op : scene.objects) if (op->visible && op->id != scene.selected) scene.multi.push_back(op->id);
    if (scene.selected < 0 && !scene.multi.empty()) { scene.selected = scene.multi.back(); scene.multi.pop_back(); }
    multiPrimary_ = scene.selected;
}

void App::syncMulti() {
    if (scene.multi.empty()) return;
    if (scene.selected != multiPrimary_ && !multiMode_) scene.multi.clear();
    scene.multi.erase(std::remove_if(scene.multi.begin(), scene.multi.end(), [this](int id) { return !scene.find(id); }), scene.multi.end());
}

int App::separateMeshNow(bool keepOriginal) {
    Object* o = scene.find(scene.selected);
    if (!o || o->type != ObjType::Model || selMesh_ < 0 || selMeshObj_ != o->id || selMesh_ >= scene.modelMeshCount(*o)) return -1;
    const int mi = selMesh_, oid = o->id;
    std::string src = (plat.dataDir.empty() ? std::string("mesh") : plat.dataDir + "/models/mesh") + "_" + std::to_string((long long)std::time(nullptr)) + "_" + std::to_string(++sepCounter_) + ".glb";
    scene.pushUndo();
    int nid = scene.separateMesh(oid, mi, keepOriginal, src);
    if (nid < 0) { toast("Не удалось отделить меш"); return -1; }
    uploadPending();
    selMesh_ = -1; selMeshObj_ = -1; selBone_ = -1;
    // файл нужен проекту: при загрузке модель берётся из него
    if (!plat.dataDir.empty()) {
        mkdir(plat.dataDir.c_str(), 0755);
        mkdir((plat.dataDir + "/models").c_str(), 0755);
        GlbOptions op;
        op.f0 = op.f1 = curFrame(); op.mesh = true; op.rootMotion = false; op.gameClips = false;
        std::vector<uint8_t> bytes;
        std::string err;
        bool ok = exportSkeletalGlb(scene, nid, op, bytes, err);
        if (ok) { std::ofstream f(src, std::ios::binary); f.write((const char*)bytes.data(), (std::streamsize)bytes.size()); ok = (bool)f; }
        if (!ok) toast("Меш отделён, но файл модели не записан: после перезагрузки проекта он не восстановится");
    }
    scene.evaluate((float)frameF_);
    autoSaveDirty_ = true;
    return nid;
}

void App::duplicateSelection() {
    // умное копирование: выбран отдельный меш - копируем только его в новый самостоятельный объект на том же месте
    if (selMesh_ >= 0 && selMeshObj_ == scene.selected && scene.multi.empty()) {
        Object* so = scene.find(scene.selected);
        if (so && so->type == ObjType::Model && scene.modelMeshCount(*so) > 1) {
            if (separateMeshNow(true) >= 0) { toast("Скопирован только выбранный меш — новый объект на том же месте"); return; }
        }
    }
    std::vector<int> ids = scene.selection();
    if (ids.empty()) return;
    scene.pushUndo();
    std::vector<int> copies;
    for (int id : ids) { int c = scene.duplicate(id); if (c >= 0) copies.push_back(c); }
    if (!copies.empty()) {
        scene.selected = copies.back();
        scene.multi.assign(copies.begin(), copies.end() - 1);
        multiPrimary_ = scene.selected;
    }
    scene.resetEffects();
    scene.simulateTo(curFrame());
}

void App::deleteSelection() {
    std::vector<int> ids = scene.selection();
    if (ids.empty()) return;
    std::string what = ids.size() == 1 ? "«" + scene.find(ids[0])->name + "» будет удалён." : "Будет удалено объектов: " + std::to_string(ids.size()) + ".";
    confirm("Удалить выделенное", what, [this, ids]() {
        scene.pushUndo();
        for (int id : ids) scene.remove(id);
        scene.multi.clear();
        scene.resetEffects();
        scene.simulateTo(curFrame());
    }, "Удалить");
}

void App::alignCameraToView() {
    Object* c = scene.find(scene.selected);
    if (!c || c->type != ObjType::Camera) return;
    View v = currentView(1.f);
    beginEdit();
    scene.setWorld(c->id, inverse(v.view));
}

void App::pickAt(float x, float y) {
    if (bloodPick_ >= 0) {  // «Указать точку на модели»: касание по модели записывает UV точки в «Центр X / Центр Y»
        int id = bloodPick_;
        Vec3 ro, rd;
        rayFromScreen(x, y, ro, rd);
        Scene::SurfaceHit h;
        Object* o = scene.find(id);
        if (!o) { bloodPick_ = -1; return; }
        if (!scene.raycastModels(ro, rd, id, h) || !h.hasUV) { toast("Тут нет модели. Коснитесь тела персонажа"); return; }
        beginEdit();
        o->blood.ox = clampf(h.u - std::floor(h.u), 0.f, 1.f);
        o->blood.oy = clampf(h.v - std::floor(h.v), 0.f, 1.f);
        editStarted_ = false;
        bloodPick_ = -1;
        char cb[64];
        std::snprintf(cb, sizeof cb, "Центр пятна: %.2f / %.2f", o->blood.ox, o->blood.oy);
        toast(cb);
        return;
    }
    if (placeFx_ >= 0) {  // режим «поставить эффект на модель»: касание - точка попадания
        Object* fx = scene.find(placeFx_);
        Vec3 ro, rd;
        rayFromScreen(x, y, ro, rd);
        Scene::SurfaceHit h;
        if (!fx) { placeFx_ = -1; return; }
        if (!scene.raycastModels(ro, rd, -1, h)) { toast("Тут нет модели. Коснитесь тела персонажа или предмета"); return; }
        scene.pushUndo();
        int id = placeFx_;
        scene.placeEffectOnSurface(id, h, placeFollow_);
        placeFx_ = -1;
        scene.selected = id;
        scene.resetEffects();
        scene.simulateTo(curFrame());
        const Object* tg = scene.find(h.obj);
        std::string nm = tg ? tg->name : std::string("модель");
        toast("Поставлено на «" + nm + "». " + (placeFollow_ ? "Эффект следует за телом." : "Эффект остался на месте."));
        return;
    }
    {
        const Object* so = scene.find(scene.selected);
        if (!camView_ && so && so->type == ObjType::Model && (showBones_ || tab_ == Tab::Bones)) {
            int node;
            if (settings.boneStyle != 3 && boneAtScreen(x, y, node)) { selBone_ = node; return; }
            selBone_ = -1;  // нажали мимо костей - снимаем выбор кости
        }
    }
    Vec3 ro, rd;
    rayFromScreen(x, y, ro, rd);
    float mt = 1e30f;
    int mid = scene.pick(ro, rd, &mt);
    int best = -1;
    float bestD = ui.dp(34);
    for (auto& op : scene.objects) {
        const Object& o = *op;
        if (o.type == ObjType::Model || !o.visibleNow) continue;
        float sx, sy;
        if (!project(transformPoint(o.world, {0, 0, 0}), sx, sy)) continue;
        float d = std::hypot(sx - x, sy - y);
        if (d < bestD) { bestD = d; best = o.id; }
    }
    int sel = best >= 0 ? best : mid;
    if (!multiMode_ && !camView_ && best < 0) {
        // точный выбор меша: ближайший пересечённый треугольник среди видимых мешей всех моделей
        Scene::SurfaceHit h;
        if (scene.raycastModels(ro, rd, -1, h) && h.mesh >= 0) {
            const Object* ho = scene.find(h.obj);
            int visible = 0;
            if (ho) for (int mi = 0; mi < scene.modelMeshCount(*ho); mi++) if (!ho->meshHidden(mi)) visible++;
            if (ho && visible <= 1) sel = h.obj;   // один меш: выбирается объект, в который попали, а не его соседняя коробка
            if (ho && visible > 1) {
                if (h.obj == scene.selected && selMesh_ == h.mesh && selBone_ < 0) selMesh_ = -1;   // повторное касание снимает выбор меша
                else selMesh_ = h.mesh;
                selMeshObj_ = h.obj;
                selBone_ = -1;
                scene.selected = h.obj;
                scene.multi.clear();
                return;
            }
        }
    }
    if (multiMode_) {   // режим «несколько»: касание по объекту добавляет или убирает его; по пустому месту выделение не трогаем
        if (sel >= 0) toggleSelect(sel);
        return;
    }
    if (sel != scene.selected) selBone_ = -1;
    selMesh_ = -1;
    scene.selected = sel;
    scene.multi.clear();
    if (sel >= 0 && tab_ == Tab::None) {}
}

// ---------------- гизмо ----------------
// Гизмо работает на кости, если выбрана кость (иначе двигалось бы всё тело).
// Гизмо меша: выбран меш (не кость) модели с несколькими мешами.
bool App::meshGizmo() const {
    if (camView_ || selBone_ >= 0 || selMesh_ < 0) return false;
    const Object* o = scene.find(scene.selected);
    if (!o || o->type != ObjType::Model || !o->anim || !o->visibleNow || selMesh_ >= scene.modelMeshCount(*o)) return false;
    Vec3 p;
    return scene.meshPivot(*o, selMesh_, p);
}
bool App::boneGizmo() const {
    if (camView_ || selBone_ < 0) return false;
    if (!(showBones_ || tab_ == Tab::Bones)) return false;
    const Object* o = scene.find(scene.selected);
    if (!o || o->type != ObjType::Model || !o->anim || !o->visibleNow) return false;
    Vec3 p;
    return scene.boneWorldPos(*o, selBone_, p);
}
// Режим гизмо с учётом кости: у кости нет масштаба, поэтому «масштаб» там работает как поворот.
int App::gizmoEff() const { return boneGizmo() ? (gizmoMode_ == 0 ? 0 : 1) : gizmoMode_; }

void App::gizmoGeometry(Vec3& origin, float& L, Vec3 axes[3]) const {
    const Object* o = scene.find(scene.selected);
    const bool bone = boneGizmo();
    const bool meshG = meshGizmo();
    if (bone) scene.boneWorldPos(*o, selBone_, origin);
    else if (meshG) {
        Vec3 pw;
        scene.meshPivot(*o, selMesh_, pw);
        origin = (size_t)selMesh_ < o->meshM.size() ? transformPoint(o->meshM[(size_t)selMesh_], pw) : pw;   // центр меша вместе со смещением
    }
    else origin = transformPoint(o->world, {0, 0, 0});
    if (!bone && !meshG && gizmoMode_ == 2) {
        axes[0] = normalize(Vec3(o->world.m[0], o->world.m[1], o->world.m[2]));
        axes[1] = normalize(Vec3(o->world.m[4], o->world.m[5], o->world.m[6]));
        axes[2] = normalize(Vec3(o->world.m[8], o->world.m[9], o->world.m[10]));
    } else { axes[0] = {1, 0, 0}; axes[1] = {0, 1, 0}; axes[2] = {0, 0, 1}; }
    Vec3 f = normalize(-Vec3(view_.view.m[2], view_.view.m[6], view_.view.m[10]));
    float depth = std::max(0.2f, dot(origin - view_.eye, f));
    float pxPerUnit = viewRect_.h / (2.f * depth * std::tan(fov_ * kPi / 360.f));
    if (camView_) {
        const Object* c = scene.find(scene.activeCamera);
        if (c) pxPerUnit = viewRect_.h / (2.f * depth * std::tan(c->fovNow * kPi / 360.f));
    }
    L = ui.dp(88) / std::max(1e-3f, pxPerUnit);
}

int App::gizmoHit(float x, float y) {
    if (bloodPick_ >= 0 || placeFx_ >= 0) return -1;   // режим «коснитесь модели»: гизмо не перехватывает касание
    const Object* o = scene.find(scene.selected);
    if (!o || !o->visibleNow) return -1;
    const bool bone = boneGizmo();
    if (tab_ == Tab::Bones && !bone) return -1;
    const int gm = gizmoEff();
    if (gm == 2 && o->type != ObjType::Model && o->type != ObjType::Effect) return -1;
    Vec3 O, ax[3];
    float L;
    gizmoGeometry(O, L, ax);
    float ox, oy;
    if (!project(O, ox, oy)) return -1;
    float best = ui.dp(gm == 1 ? 28 : 24);
    int hitId = -1;
    Vec3 fwd = normalize(-Vec3(view_.view.m[2], view_.view.m[6], view_.view.m[10]));
    Vec3 camR(view_.view.m[0], view_.view.m[4], view_.view.m[8]), camU(view_.view.m[1], view_.view.m[5], view_.view.m[9]);
    float hitParam = 0.f;  // положение точки захвата на кольце (угол)
    Vec3 hitU, hitV;       // базис плоскости выбранного кольца
    float hitR = 0.f;
    if (std::hypot(ox - x, oy - y) < ui.dp(20) && gm != 1) { hitId = 3; best = std::hypot(ox - x, oy - y) - ui.dp(2); }
    for (int i = 0; i < 3; i++) {
        if (gm == 1) {
            // кольца: берём только половину, обращённую к камере (задняя половина рисуется бледно и не ловит касание)
            Vec3 u = ax[(i + 1) % 3], v = ax[(i + 2) % 3];
            float px0 = 0, py0 = 0, a0 = 0;
            bool have = false;
            for (int k = 0; k <= 72; k++) {
                float a = 6.2831853f * k / 72.f;
                Vec3 off = (u * std::cos(a) + v * std::sin(a)) * (L * 0.85f);
                float sx, sy;
                if (dot(off, fwd) > L * 0.12f || !project(O + off, sx, sy)) { have = false; continue; }
                if (have) {
                    float d = distPointSeg(x, y, px0, py0, sx, sy);
                    if (d < best) { best = d; hitId = i; hitParam = (a0 + a) * 0.5f; hitU = u; hitV = v; hitR = L * 0.85f; }
                }
                px0 = sx; py0 = sy; a0 = a; have = true;
            }
        } else {
            float sx, sy;
            if (!project(O + ax[i] * L, sx, sy)) continue;
            float d = distPointSeg(x, y, ox, oy, sx, sy);
            if (d < best) { best = d; hitId = i; }
        }
    }
    if (gm == 1) {
        // внешнее кольцо: вращение вокруг направления взгляда
        float px0 = 0, py0 = 0, a0 = 0;
        bool have = false;
        for (int k = 0; k <= 72; k++) {
            float a = 6.2831853f * k / 72.f;
            float sx, sy;
            if (!project(O + (camR * std::cos(a) + camU * std::sin(a)) * (L * 1.02f), sx, sy)) { have = false; continue; }
            if (have) {
                float d = distPointSeg(x, y, px0, py0, sx, sy);
                if (d < best - ui.dp(3)) { best = d; hitId = 3; hitParam = (a0 + a) * 0.5f; hitU = camR; hitV = camU; hitR = L * 1.02f; }
            }
            px0 = sx; py0 = sy; a0 = a; have = true;
        }
        // внутри круга: вращение «шаром»
        float rx, ry;
        float rpx = project(O + camR * (L * 0.85f), rx, ry) ? std::hypot(rx - ox, ry - oy) : ui.dp(70);
        if (hitId < 0 && std::hypot(ox - x, oy - y) < rpx) hitId = 4;
    }
    if (hitId < 0) return -1;
    // начало перетаскивания
    gW0_ = o->world;
    if (meshGizmo()) {
        gW0_ = Mat4();   // у меша дельта считается от единичной матрицы и складывается с позой меша
        gMeshPose0_ = Scene::meshPoseAt(scene.meshXfOf(*o, selMesh_), (float)curFrame());
        const MeshBody* fb = scene.meshBodyOf(o->id, selMesh_);
        if (const MeshXf* mx = scene.meshXfOf(*o, selMesh_))
            if ((mx->bakedFrom > 0 && curFrame() >= mx->bakedFrom) || (fb && fb->released)) {   // физика (запечённая или вживую): стартуем от текущего положения меша
                Vec3 pw;
                scene.meshPivot(*o, selMesh_, pw);
                gMeshPose0_ = TKey();
                if ((size_t)selMesh_ < o->meshM.size()) { gMeshPose0_.t = transformPoint(o->meshM[(size_t)selMesh_], pw) - pw; gMeshPose0_.r = Scene::eulerFromMat(o->meshM[(size_t)selMesh_]); }
            }
    }
    gO0_ = O;
    if (bone) {
        gBoneT0_ = Vec3(); gBoneD0_ = Quat();
        if (!scene.boneDeltaAt(*o, selBone_, (float)curFrame(), gBoneT0_, gBoneD0_)) { gBoneT0_ = Vec3(); gBoneD0_ = Quat(); }
    }
    gStartX_ = x; gStartY_ = y;
    Vec3 ro, rd;
    rayFromScreen(x, y, ro, rd);
    if (hitId < 3) gAxis_ = ax[hitId];
    if (gm == 1) {
        if (hitId == 3) gAxis_ = cross(camR, camU);  // «на нас»
        gAngAcc_ = 0;
        gAng0_ = hitParam;
        if (hitId <= 3) {
            // направление пальца по экрану, которое увеличивает угол: касательная к кольцу в точке захвата
            Vec3 p0 = O + (hitU * std::cos(hitParam) + hitV * std::sin(hitParam)) * hitR;
            Vec3 tg = (hitV * std::cos(hitParam) - hitU * std::sin(hitParam)) * hitR;
            float sx0, sy0, sx1, sy1;
            gTanX_ = 1; gTanY_ = 0;
            if (project(p0, sx0, sy0) && project(p0 + tg * 0.05f, sx1, sy1)) {
                float dx = sx1 - sx0, dy = sy1 - sy0, l = std::hypot(dx, dy);
                if (l > 1e-4f) { gTanX_ = dx / l; gTanY_ = dy / l; }
            }
            float rx, ry;
            gRingPx_ = project(O + hitU * hitR, rx, ry) ? std::max(ui.dp(40), std::hypot(rx - ox, ry - oy)) : ui.dp(70);
            if (hitId == 3) gRingPx_ = std::max(gRingPx_, ui.dp(70));
        }
    } else if (hitId < 3) {
        Vec3 a = gAxis_, w0 = O - ro;
        float b = dot(a, rd), d = dot(a, w0), e = dot(rd, w0), den = 1.f - b * b;
        gT0_ = std::fabs(den) > 1e-4f ? (b * e - d) / den : 0.f;
    } else {
        Vec3 f = normalize(-Vec3(view_.view.m[2], view_.view.m[6], view_.view.m[10]));
        Vec3 n = std::fabs(f.y) > 0.3f ? Vec3(0, 1, 0) : normalize(Vec3(f.x, 0, f.z));
        gAxis_ = n;
        float den = dot(n, rd);
        gHit0_ = std::fabs(den) > 1e-3f ? ro + rd * (dot(O - ro, n) / den) : O;
        gT0_ = y;
    }
    return hitId;
}

// Группа: остальные выделенные получают то же смещение/поворот, что и основной объект (из W0 в W).
void App::applyGroupDelta(int primary, const Mat4& W, const Mat4& W0) {
    if (scene.multi.empty()) return;
    if (!gOthersInit_) {
        gOthers0_.clear();
        for (int id : scene.multi) if (const Object* ob = scene.find(id)) gOthers0_[id] = ob->world;
        gOthersInit_ = true;
    }
    Mat4 D = W * inverse(W0);
    for (auto& kv : gOthers0_) if (scene.find(kv.first) && kv.first != primary) scene.setWorld(kv.first, D * kv.second);
}

void App::gizmoDrag(float x, float y) {
    Object* o = scene.find(scene.selected);
    if (!o || gizmoActive_ < 0) return;
    beginEdit();
    Vec3 ro, rd;
    rayFromScreen(x, y, ro, rd);
    Vec3 O = gO0_;
    Mat4 W;
    const bool bone = boneGizmo();
    const bool meshG = meshGizmo();
    const int gm = gizmoEff();
    Vec3 boneMove, meshSc(1, 1, 1);
    Quat boneRot;
    if (gm == 0) {
        Vec3 delta;
        if (gizmoActive_ < 3) {
            Vec3 a = gAxis_, w0 = O - ro;
            float b = dot(a, rd), d = dot(a, w0), e = dot(rd, w0), den = 1.f - b * b;
            if (std::fabs(den) < 1e-4f) return;
            float t = (b * e - d) / den - gT0_;
            if (snap_) t = std::round(t / 0.25f) * 0.25f;
            delta = a * t;
        } else {
            Vec3 n = gAxis_;
            float den = dot(n, rd);
            if (std::fabs(den) < 1e-3f) return;
            Vec3 h = ro + rd * (dot(O - ro, n) / den);
            delta = h - gHit0_;
            if (snap_) delta = {std::round(delta.x / 0.25f) * 0.25f, std::round(delta.y / 0.25f) * 0.25f, std::round(delta.z / 0.25f) * 0.25f};
            if (length(delta) > 200.f) return;
        }
        W = translation(delta) * gW0_;
        boneMove = delta;
    } else if (gm == 1) {
        float ang;
        Mat4 Rm;
        if (gizmoActive_ == 4) {
            // шар: сдвиг пальца вращает вокруг осей экрана
            Vec3 right(view_.view.m[0], view_.view.m[4], view_.view.m[8]), up(view_.view.m[1], view_.view.m[5], view_.view.m[9]);
            float k = 0.011f / std::max(0.5f, ui.S) * ui.S;
            Quat q = quatAxisAngle(up, (x - gStartX_) * k) * quatAxisAngle(right, (y - gStartY_) * k);
            W = translation(O) * fromQuat(q) * translation(-O) * gW0_;
            boneRot = q;
            gAngAcc_ = 0;
        } else {
            Vec3 n = gAxis_;
            ang = ((x - gStartX_) * gTanX_ + (y - gStartY_) * gTanY_) / std::max(1.f, gRingPx_);
            if (snap_) ang = std::round(ang / (kPi / 12.f)) * (kPi / 12.f);
            gAngAcc_ = ang;
            W = translation(O) * axisAngle(n, ang) * translation(-O) * gW0_;
            boneRot = quatAxisAngle(n, ang);
        }
    } else {
        float f;
        Mat4 S;
        if (gizmoActive_ < 3) {
            Vec3 a = gAxis_, w0 = O - ro;
            float b = dot(a, rd), d = dot(a, w0), e = dot(rd, w0), den = 1.f - b * b;
            if (std::fabs(den) < 1e-4f) return;
            float t = (b * e - d) / den;
            float Lw = 1.f;
            Vec3 oo, aa[3];
            gizmoGeometry(oo, Lw, aa);
            f = 1.f + (t - gT0_) / std::max(1e-3f, Lw);
        } else {
            f = std::exp((gT0_ - y) * 0.006f);
        }
        f = clampf(f, 0.02f, 50.f);
        if (snap_) f = std::max(0.1f, std::round(f * 10.f) / 10.f);
        float sx = 1, sy = 1, sz = 1;
        if (gizmoActive_ == 0) sx = f; else if (gizmoActive_ == 1) sy = f; else if (gizmoActive_ == 2) sz = f; else sx = sy = sz = f;
        S.m[0] = sx; S.m[5] = sy; S.m[10] = sz;
        meshSc = Vec3(sx, sy, sz);
        W = gW0_ * S;
    }
    if (bone) {
        Vec3 t;
        Quat d;
        if (scene.boneFromWorld(*o, selBone_, boneRot, boneMove, gBoneT0_, gBoneD0_, t, d)) writeBonePose(scene, *o, selBone_, curFrame(), t, d);
        return;
    }
    if (meshG) {   // меш: дельта жеста складывается с позой меша и пишется ключом на текущем кадре
        TKey k = gMeshPose0_;
        if (gm == 0) k.t = k.t + boneMove;
        else if (gm == 1) k.r = Scene::eulerFromMat(fromQuat(boneRot * quatEuler(k.r.x, k.r.y, k.r.z)));
        else k.s = Vec3(k.s.x * meshSc.x, k.s.y * meshSc.y, k.s.z * meshSc.z);
        scene.setMeshPose(o->id, selMesh_, curFrame(), k);
        return;
    }
    scene.setWorld(o->id, W);
    if (!scene.multi.empty() && (gm != 2 || gizmoActive_ >= 3)) applyGroupDelta(o->id, W, gW0_);
    scene.resetEffects();
}

void App::meshKeyNow() {
    Object* o = scene.find(scene.selected);
    if (!o || selMesh_ < 0) return;
    const MeshXf* mx = scene.meshXfOf(*o, selMesh_);
    if (mx && mx->bakedFrom > 0 && curFrame() >= mx->bakedFrom) { toast("Здесь играет запечённая физика меша. Уберите запекание в «Физика»"); return; }
    scene.setMeshPose(o->id, selMesh_, curFrame(), Scene::meshPoseAt(mx, (float)curFrame()));
    toast("Ключ меша: " + meshLabelOf(*o, selMesh_));
}

void App::drawGizmo() {
    const Object* o = scene.find(scene.selected);
    if (!o || !o->visibleNow || gest_ == Gest::Orbit || gest_ == Gest::Pinch) return;
    const bool bone = boneGizmo();
    if (tab_ == Tab::Bones && !bone) return;
    const int gm = gizmoEff();
    if (gm == 2 && o->type != ObjType::Model && o->type != ObjType::Effect) return;
    Vec3 O, ax[3];
    float L;
    gizmoGeometry(O, L, ax);
    LineBatch& lb = renderer.lines();
    {   // пунктир от предмета к точке прицепления: сразу видно, куда он прицеплен
        Vec3 ap;
        if (scene.attachPointWorld(*o, ap)) {
            Vec3 a = transformPoint(o->world, {0, 0, 0});
            const float lc[4] = {0.35f, 0.85f, 1.f, 1.f};
            const int n = 16;
            for (int i = 0; i < n; i += 2) lb.add(a + (ap - a) * (i / (float)n), a + (ap - a) * ((i + 1) / (float)n), lc, ui.dp(2.4f));
            float cs = std::max(0.02f, L * 0.07f);
            Vec3 cx(view_.view.m[0], view_.view.m[4], view_.view.m[8]), cy(view_.view.m[1], view_.view.m[5], view_.view.m[9]);
            lb.add(ap - cx * cs, ap + cx * cs, lc, ui.dp(3.f));
            lb.add(ap - cy * cs, ap + cy * cs, lc, ui.dp(3.f));
        }
    }
    const float cols[3][4] = {{0.95f, 0.3f, 0.3f, 1.f}, {0.4f, 0.9f, 0.35f, 1.f}, {0.35f, 0.55f, 1.f, 1.f}};
    const float act[4] = {1.f, 0.9f, 0.2f, 1.f}, white[4] = {1, 1, 1, 0.95f};
    float w = ui.dp(3.2f);
    Vec3 f = normalize(-Vec3(view_.view.m[2], view_.view.m[6], view_.view.m[10]));
    for (int i = 0; i < 3; i++) {
        const float* c = gizmoActive_ == i ? act : cols[i];
        if (gm == 1) {
            // кольцо: передняя половина яркая и толстая, задняя бледная и тонкая; активное подсвечено и показывает угол
            Vec3 u = ax[(i + 1) % 3], v = ax[(i + 2) % 3];
            bool dimOthers = gizmoActive_ >= 0 && gizmoActive_ != i;
            for (int k = 0; k < 64; k++) {
                float a0 = 6.2831853f * k / 64.f, a1 = 6.2831853f * (k + 1) / 64.f;
                Vec3 p0 = (u * std::cos(a0) + v * std::sin(a0)) * (L * 0.85f), p1 = (u * std::cos(a1) + v * std::sin(a1)) * (L * 0.85f);
                bool front = dot((p0 + p1) * 0.5f, f) <= L * 0.12f;
                float col4[4] = {c[0], c[1], c[2], front ? (dimOthers ? 0.35f : 1.f) : 0.22f};
                lb.add(O + p0, O + p1, col4, front ? w * (gizmoActive_ == i ? 1.5f : 1.f) : w * 0.45f);
            }
            if (gizmoActive_ == i && std::fabs(gAngAcc_) > 1e-3f) {
                // дуга от точки захвата до текущего угла
                int n = std::max(2, (int)(std::fabs(gAngAcc_) / 0.12f));
                for (int k = 0; k < n; k++) {
                    float t0 = gAng0_ + gAngAcc_ * k / n, t1 = gAng0_ + gAngAcc_ * (k + 1) / n;
                    lb.add(O + (u * std::cos(t0) + v * std::sin(t0)) * (L * 0.7f), O + (u * std::cos(t1) + v * std::sin(t1)) * (L * 0.7f), act, w * 1.2f);
                }
            }
        } else {
            Vec3 tip = O + ax[i] * L;
            lb.add(O, tip, c, w);
            if (gm == 0) {
                Vec3 s = normalize(cross(ax[i], f));
                Vec3 s2 = cross(ax[i], s);
                float h = L * 0.14f, r = L * 0.055f;
                Vec3 base = tip - ax[i] * h;
                lb.add(tip, base + s * r, c, w); lb.add(tip, base - s * r, c, w);
                lb.add(tip, base + s2 * r, c, w); lb.add(tip, base - s2 * r, c, w);
                lb.add(base + s * r, base + s2 * r, c, w * 0.7f); lb.add(base + s2 * r, base - s * r, c, w * 0.7f);
                lb.add(base - s * r, base - s2 * r, c, w * 0.7f); lb.add(base - s2 * r, base + s * r, c, w * 0.7f);
            } else {
                Vec3 s = normalize(cross(ax[i], f)), s2 = cross(ax[i], s);
                float r = L * 0.06f;
                Vec3 p0 = tip - ax[i] * r, p1 = tip + ax[i] * r;
                lb.add(p0 + s * r, p1 + s * r, c, w); lb.add(p0 - s * r, p1 - s * r, c, w);
                lb.add(p0 + s * r, p0 - s * r, c, w); lb.add(p1 + s * r, p1 - s * r, c, w);
                lb.add(p0 + s2 * r, p1 + s2 * r, c, w * 0.6f); lb.add(p0 - s2 * r, p1 - s2 * r, c, w * 0.6f);
            }
        }
    }
    if (gm == 1) {
        // внешнее кольцо: вращение вокруг направления взгляда
        Vec3 cr(view_.view.m[0], view_.view.m[4], view_.view.m[8]), cu(view_.view.m[1], view_.view.m[5], view_.view.m[9]);
        const float* c = gizmoActive_ == 3 ? act : white;
        float ca[4] = {c[0], c[1], c[2], gizmoActive_ == 3 ? 1.f : (gizmoActive_ >= 0 ? 0.25f : 0.7f)};
        for (int k = 0; k < 64; k++) {
            float a0 = 6.2831853f * k / 64.f, a1 = 6.2831853f * (k + 1) / 64.f;
            lb.add(O + (cr * std::cos(a0) + cu * std::sin(a0)) * (L * 1.02f), O + (cr * std::cos(a1) + cu * std::sin(a1)) * (L * 1.02f), ca, w * (gizmoActive_ == 3 ? 1.4f : 0.8f));
        }
        if (gizmoActive_ == 3 && std::fabs(gAngAcc_) > 1e-3f) {
            int n = std::max(2, (int)(std::fabs(gAngAcc_) / 0.12f));
            for (int k = 0; k < n; k++) {
                float t0 = gAng0_ + gAngAcc_ * k / n, t1 = gAng0_ + gAngAcc_ * (k + 1) / n;
                lb.add(O + (cr * std::cos(t0) + cu * std::sin(t0)) * (L * 0.9f), O + (cr * std::cos(t1) + cu * std::sin(t1)) * (L * 0.9f), act, w * 1.2f);
            }
        }
    }
    if (gm != 1) {
        const float* c = gizmoActive_ == 3 ? act : white;
        Vec3 r1 = Vec3(view_.view.m[0], view_.view.m[4], view_.view.m[8]) * (L * 0.1f), u1 = Vec3(view_.view.m[1], view_.view.m[5], view_.view.m[9]) * (L * 0.1f);
        lb.add(O - r1 - u1, O + r1 - u1, c, w); lb.add(O + r1 - u1, O + r1 + u1, c, w);
        lb.add(O + r1 + u1, O - r1 + u1, c, w); lb.add(O - r1 + u1, O - r1 - u1, c, w);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, targetFbo_);
    glViewport((GLint)viewRect_.x, (GLint)(H_ - viewRect_.b()), (GLsizei)viewRect_.w, (GLsizei)viewRect_.h);
    glEnable(GL_SCISSOR_TEST);
    glScissor((GLint)viewRect_.x, (GLint)(H_ - viewRect_.b()), (GLsizei)viewRect_.w, (GLsizei)viewRect_.h);
    lb.flush(view_.proj * view_.view, (int)viewRect_.w, (int)viewRect_.h, 1.f, false);
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, W_, H_);
    if (gm == 1) {
        float ox, oy;
        if (project(O, ox, oy)) {
            Vec3 cr(view_.view.m[0], view_.view.m[4], view_.view.m[8]);
            float rx, ry;
            float rpx = project(O + cr * (L * 0.85f), rx, ry) ? std::hypot(rx - ox, ry - oy) : ui.dp(70);
            // лёгкая подложка: внутри круга можно вращать «шаром»
            ui.g.circle(ox, oy, rpx, Col(1, 1, 1, gizmoActive_ == 4 ? 0.10f : 0.035f));
            if (gizmoActive_ >= 0 && gizmoActive_ <= 3 && std::fabs(gAngAcc_) > 1e-3f) {
                char buf[24];
                std::snprintf(buf, sizeof buf, "%+.0f°", gAngAcc_ * 180.f / kPi);
                float fs = 15 * ui.S, tw = ui.g.textWidth(buf, fs) + 18 * ui.S;
                Rect lr(ox - tw * 0.5f, oy - rpx - 34 * ui.S, tw, 26 * ui.S);
                ui.g.rect(lr, theme::overlay.alpha(1.2f), 13 * ui.S);
                ui.g.textIn(lr, buf, fs, theme::text, 1);
            }
        }
    }
}

// ---------------- видео-референс поверх сцены ----------------
bool App::videoQuad(float& cx, float& cy, float& hw, float& hh) const {
    const RenderSettings& rs = scene.render;
    if (!rs.vrShow || rs.vrPath.empty() || rs.vrMode == 0) return false;
    float av = renderer.videoRefAspect();
    if (av <= 0.f || viewRect_.w < 8 || viewRect_.h < 8) return false;
    if (rs.vrRot90 & 1) av = 1.f / av;
    float W = viewRect_.w, H = viewRect_.h, ad = W / H, sx = 1.f, sy = 1.f;
    if ((av > ad) == rs.vrFit) sy = ad / av; else sx = av / ad;
    cx = viewRect_.x + (0.5f + rs.vrOffX) * W;
    cy = viewRect_.y + (0.5f + rs.vrOffY) * H;
    hw = sx * W * rs.vrScale * 0.5f; hh = sy * H * rs.vrScale * 0.5f;
    return true;
}
bool App::videoHit(float x, float y) const {
    float cx, cy, hw, hh;
    if (!videoQuad(cx, cy, hw, hh)) return false;
    float a = scene.render.vrRot, c = std::cos(a), s = std::sin(a);
    float dx = x - cx, dy = y - cy;
    float lx = c * dx + s * dy, ly = -s * dx + c * dy;   // обратный поворот
    return std::fabs(lx) <= hw && std::fabs(ly) <= hh && viewRect_.has(x, y);
}
Rect App::videoLockRect() const {
    float cx, cy, hw, hh;
    if (!videoQuad(cx, cy, hw, hh)) return Rect();
    float a = scene.render.vrRot, c = std::cos(a), s = std::sin(a);
    float px = cx + c * hw - s * (-hh), py = cy + s * hw + c * (-hh);   // правый верхний угол рамки (с учётом поворота)
    float b = 28 * ui.S;
    float x = clampf(px - b - 2 * ui.S, viewRect_.x + 4 * ui.S, viewRect_.r() - b - 4 * ui.S);
    float y = clampf(py + 2 * ui.S, viewRect_.y + 4 * ui.S, viewRect_.b() - b - 4 * ui.S);
    return Rect(x, y, b, b);
}
void App::drawVideoLock() {
    float cx, cy, hw, hh;
    if (!videoQuad(cx, cy, hw, hh)) return;
    Rect r = videoLockRect();
    bool lk = scene.render.vrLocked;
    ui.g.rect(r, lk ? theme::accent.alpha(0.85f) : theme::overlay, 8 * ui.S);
    ui.g.stroke(r, lk ? theme::accent : theme::line, 8 * ui.S, 1.f * ui.S);
    ui.g.icon(Icon::Lock, r.inset(4 * ui.S, 4 * ui.S), lk ? Col(1, 1, 1, 1) : theme::textDim);
    if (ui.record) ui.rects["vr:lock"] = r;
}

void App::drawLetterbox() {
    if (!camView_ || viewRect_.w < 8 || viewRect_.h < 8) return;
    float bv, bh, pass;
    if (!scene.letterboxFor(viewRect_.w / viewRect_.h, bv, bh, pass)) return;
    Col c(0, 0, 0, pass);   // паспарту: 50..100% затемнения краёв во вьюпорте; в экспорте полосы всегда сплошные
    float tv = bv * viewRect_.h, th = bh * viewRect_.w;
    if (tv > 0.5f) {
        ui.g.rect(Rect(viewRect_.x, viewRect_.y, viewRect_.w, tv), c, 0);
        ui.g.rect(Rect(viewRect_.x, viewRect_.b() - tv, viewRect_.w, tv), c, 0);
    }
    if (th > 0.5f) {
        ui.g.rect(Rect(viewRect_.x, viewRect_.y, th, viewRect_.h), c, 0);
        ui.g.rect(Rect(viewRect_.r() - th, viewRect_.y, th, viewRect_.h), c, 0);
    }
    if (ui.record) ui.rects["lb:bars"] = Rect(viewRect_.x, viewRect_.y, std::max(th, 1.f), std::max(tv, 1.f));
}

void App::viewportGestures() {
    drawLetterbox();
    const Ptr* second = nullptr;
    for (auto& p : ptrs_) if (p.id != primaryId_) { second = &p; break; }
    {   // замок на рамке видео: свой тап, не отдаёт касание ни сцене, ни орбите
        float cx, cy, hw, hh;
        if (videoQuad(cx, cy, hw, hh)) {
            Rect lr = videoLockRect();
            if (ui.pressedNow() && ui.candidate() == vpId_ && lr.has(ui.downX(), ui.downY())) { vidLockPress_ = true; ui.claimPointer(); }
            if (vidLockPress_ && ui.releasedNow()) {
                if (lr.has(ui.px(), ui.py())) { beginEdit(); scene.render.vrLocked = !scene.render.vrLocked; editStarted_ = false; toast(scene.render.vrLocked ? "Видео зафиксировано" : "Видео можно двигать"); }
                vidLockPress_ = false;
            }
            if (!ui.pointerDown() && !ui.releasedNow()) vidLockPress_ = false;
        } else vidLockPress_ = false;
    }
    if (ui.pressedNow() && ui.candidate() == vpId_ && rVP_.has(ui.downX(), ui.downY()) && !vidLockPress_) {
        // Гизмо кости/объекта имеет приоритет. Если гизмо не задето, а палец у выбранной кости в режиме поворота —
        // вращаем кость «трекболом».
        oVelX_ = oVelY_ = 0.f;  // новое касание гасит инерцию вида
        int h = gizmoHit(ui.downX(), ui.downY());
        bool boneGrab = false;
        if (h < 0 && gizmoEff() == 1 && boneGizmo()) {
            const Object* so = scene.find(scene.selected);
            float bx, by;
            if (boneScreenPos(*so, selBone_, bx, by) && std::hypot(bx - ui.downX(), by - ui.downY()) < ui.dp(34)) boneGrab = true;
        }
        int ikC = -1, ikW = 0;
        const bool ikGrab = h < 0 && ikHandleAt(ui.downX(), ui.downY(), ikC, ikW);
        const bool vidGrab = h < 0 && !boneGrab && !ikGrab && !scene.render.vrLocked && videoHit(ui.downX(), ui.downY());
        if (ikGrab) { gest_ = Gest::Ik; ikChain_ = ikC; ikGrab_ = ikW; ui.claimPointer(); }
        else if (vidGrab) { gest_ = Gest::Video; vidTwo_ = false; vidLastX_ = ui.downX(); vidLastY_ = ui.downY(); ui.claimPointer(); }
        else if (boneGrab) { gest_ = Gest::Bone; ui.claimPointer(); }
        else if (h == 4) { gest_ = Gest::Armed; gizmoActive_ = 4; gTrackPending_ = true; }  // тап выберет, сдвиг повернёт
        else if (h >= 0) { gest_ = Gest::Gizmo; gizmoActive_ = h; ui.claimPointer(); gTrackPending_ = false; }
        else { gest_ = Gest::Armed; gTrackPending_ = false; }
    }
    if (gest_ == Gest::Video) {
        // один палец двигает видео, два - масштаб и поворот; камера сцены в это время не вращается
        RenderSettings& rs = scene.render;
        const float W = std::max(1.f, viewRect_.w), H = std::max(1.f, viewRect_.h);
        if (ui.pointerDown()) {
            if (second) {
                float dx = second->x - ui.px(), dy = second->y - ui.py();
                float d = std::max(12.f, std::hypot(dx, dy)), ang = std::atan2(dy, dx);
                float mx = (ui.px() + second->x) * 0.5f, my = (ui.py() + second->y) * 0.5f;
                if (!vidTwo_) { vidTwo_ = true; vidPrevD_ = d; vidPrevAng_ = ang; vidLastMx_ = mx; vidLastMy_ = my; }
                else {
                    beginEdit();
                    rs.vrScale = clampf(rs.vrScale * d / std::max(12.f, vidPrevD_), 0.05f, 20.f);
                    float da = ang - vidPrevAng_;
                    while (da > kPi) da -= 2 * kPi;
                    while (da < -kPi) da += 2 * kPi;
                    rs.vrRot += da;
                    rs.vrOffX += (mx - vidLastMx_) / W; rs.vrOffY += (my - vidLastMy_) / H;
                    vidPrevD_ = d; vidPrevAng_ = ang; vidLastMx_ = mx; vidLastMy_ = my;
                }
                vidLastX_ = ui.px(); vidLastY_ = ui.py();
            } else {
                vidTwo_ = false;
                float dx = ui.px() - vidLastX_, dy = ui.py() - vidLastY_;
                if (ui.moved() && (dx != 0.f || dy != 0.f)) { beginEdit(); rs.vrOffX += dx / W; rs.vrOffY += dy / H; }
                vidLastX_ = ui.px(); vidLastY_ = ui.py();
            }
            ui.claimPointer();
        }
    } else if (gest_ == Gest::Ik) {
        // цель/полюс едут по плоскости, перпендикулярной взгляду камеры, через их текущее положение
        if (ui.pointerDown() && ui.moved()) {
            ui.claimPointer();
            Object* so = scene.find(scene.selected);
            if (so && ikChain_ >= 0 && ikChain_ < (int)so->ik.size()) {
                const IkChain& c = so->ik[(size_t)ikChain_];
                Vec3 T, P;
                scene.ikTargetsAt(c, (float)curFrame(), T, P);
                Vec3 cur = ikGrab_ == 1 ? T : P;
                Vec3 ro, rd;
                rayFromScreen(ui.px(), ui.py(), ro, rd);
                Vec3 fwd = normalize(cur - eye_);
                Vec3 ctr, cd;
                rayFromScreen(viewRect_.cx(), viewRect_.cy(), ctr, cd);
                fwd = normalize(cd);
                float den = dot(rd, fwd);
                if (std::fabs(den) > 1e-5f) {
                    float t = dot(cur - ro, fwd) / den;
                    if (t > 0.f) {
                        Vec3 np = ro + rd * t;
                        beginEdit();
                        if (ikGrab_ == 1) scene.ikSetTarget(so->id, ikChain_, np, nullptr, curFrame());
                        else scene.ikSetTarget(so->id, ikChain_, T, &np, curFrame());
                    }
                }
            }
        }
    } else if (gest_ == Gest::Bone) {
        if (ui.pointerDown() && ui.moved()) { ui.claimPointer(); boneDrag(ui.dragDx(), ui.dragDy()); }
    } else if (gest_ == Gest::Gizmo) {
        if (ui.pointerDown()) gizmoDrag(ui.px(), ui.py());
    } else if (gest_ == Gest::Armed || gest_ == Gest::Orbit) {
        if (second && ui.pointerDown()) {
            gest_ = Gest::Pinch;
            pinchPrevD_ = std::hypot(ui.px() - second->x, ui.py() - second->y);
            pinchMx_ = (ui.px() + second->x) * 0.5f; pinchMy_ = (ui.py() + second->y) * 0.5f;
            ui.claimPointer();
        } else if (gTrackPending_ && gest_ == Gest::Armed && ui.pointerDown() && ui.moved()) {
            gest_ = Gest::Gizmo;  // начали тянуть внутри кольца: вращаем шаром
            gTrackPending_ = false;
            ui.claimPointer();
        } else if (ui.pointerDown() && ui.moved()) {
            if (gest_ == Gest::Armed) gest_ = Gest::Orbit;
            ui.claimPointer();
            float dx = ui.dragDx(), dy = ui.dragDy();
            if (camView_) cameraGesture(dx * 0.004f, dy * 0.004f, 0, 0, 0);
            else {
                orbitGesture(dx, dy, 0, 0, 0);
                float inv = 1.f / std::max(0.004f, dt_);
                oVelX_ = oVelX_ * 0.55f + dx * inv * 0.45f;
                oVelY_ = oVelY_ * 0.55f + dy * inv * 0.45f;
            }
            if (camView_) beginEdit();
        }
    } else if (gest_ == Gest::Pinch) {
        if (second && ui.pointerDown()) {
            float d = std::hypot(ui.px() - second->x, ui.py() - second->y);
            float mx = (ui.px() + second->x) * 0.5f, my = (ui.py() + second->y) * 0.5f;
            if (pinchPrevD_ > 10.f && d > 10.f) {
                if (camView_) {
                    float k = (pinchPrevD_ - d) * 0.01f;
                    cameraGesture(0, 0, -k * 0.5f, -(mx - pinchMx_) * 0.01f, (my - pinchMy_) * 0.01f);
                    beginEdit();
                } else orbitGesture(0, 0, pinchPrevD_ / d, mx - pinchMx_, my - pinchMy_);
            }
            pinchPrevD_ = d; pinchMx_ = mx; pinchMy_ = my;
        }
    }
    if (ui.releasedNow()) {
        if (gest_ == Gest::Orbit && (!settings.inertia || std::hypot(oVelX_, oVelY_) < ui.dp(90))) oVelX_ = oVelY_ = 0.f;
        if (gest_ == Gest::Armed && !ui.moved()) {
            pickAt(ui.px(), ui.py());
            if (settings.doubleTapFocus && !camView_ && now_ - lastTapT_ < 0.32 && std::hypot(ui.px() - lastTapX_, ui.py() - lastTapY_) < ui.dp(36)) {
                if (scene.selected >= 0) focusSelected();
                lastTapT_ = -10;
            } else { lastTapT_ = now_; lastTapX_ = ui.px(); lastTapY_ = ui.py(); }
        }
        if (gest_ == Gest::Gizmo || gest_ == Gest::Bone || gest_ == Gest::Ik) { scene.simulateTo((int)std::lround(frameF_)); }
        gest_ = Gest::None;
        gizmoActive_ = -1;
        gOthersInit_ = false;
        gTrackPending_ = false;
        editStarted_ = false;
    }
    if (!ui.pointerDown() && !ui.releasedNow()) { gest_ = Gest::None; gizmoActive_ = -1; gOthersInit_ = false; }
    if (!ui.blocked) drawGizmo();
    if (!ui.blocked) drawVideoLock();
}

// ============================================================ экспорт
static std::string stamp() {
    std::time_t t = std::time(nullptr);
    char b[32];
    std::strftime(b, sizeof b, "%Y%m%d_%H%M%S", std::localtime(&t));
    return b;
}

static std::string safeName(std::string s) {
    for (char& ch : s) if (!(std::isalnum((unsigned char)ch) || ch == '_' || ch == '-' || (unsigned char)ch >= 0x80)) ch = '_';
    return s.empty() ? "scene" : s;
}

void App::skeletalExportMenu() {
    std::vector<int> chars;
    for (auto& op : scene.objects) if (op->type == ObjType::Model && scene.boneCount(*op) >= 2) chars.push_back(op->id);
    const Object* o = scene.find(scene.selected);
    const bool selOk = o && o->type == ObjType::Model && scene.boneCount(*o) >= 2;
    bool anyModel = false;
    for (auto& op : scene.objects) anyModel |= op->type == ObjType::Model;
    if (!anyModel) { toast("В сцене нет объектов для экспорта"); return; }
    std::vector<std::string> items;
    std::vector<Icon> icons;
    std::vector<int> modes;
    if (selOk) {
        items.push_back("«" + o->name + "»: модель + скелет + анимация + предметы"); icons.push_back(Icon::Rig); modes.push_back(0);
        items.push_back("«" + o->name + "»: на месте (без движения по сцене)"); icons.push_back(Icon::Rig); modes.push_back(1);
        items.push_back("«" + o->name + "»: только скелет и анимация"); icons.push_back(Icon::Bone); modes.push_back(2);
    }
    if (chars.size() >= 2 || (!selOk && !chars.empty())) {
        items.push_back("Все персонажи (" + std::to_string(chars.size()) + ") в одном GLB: сцена с дракой"); icons.push_back(Icon::Layers); modes.push_back(3);
        items.push_back("Все персонажи отдельными файлами"); icons.push_back(Icon::Save); modes.push_back(4);
    }
    items.push_back("Вся сцена: все видимые объекты и анимация"); icons.push_back(Icon::Layers); modes.push_back(5);
    pickList("Экспорт анимации скелета (GLB для Godot)", items, [this, modes](int i) { exportSkeletalAnimation(modes[(size_t)i]); }, icons);
}

// Запекает позы всех костей по кадрам (клип, ключи костей, рэгдолл) и сохраняет GLB для Godot 4, Unity, Unreal, Blender.
// mode: 0 - выбранный с движением по сцене, 1 - на месте, 2 - без сетки, 3 - все персонажи в одном файле, 4 - все персонажи отдельными файлами.
void App::exportSkeletalAnimation(int mode) {
    if (!plat.saveFile) { toast("Сохранение файлов недоступно на этом устройстве"); return; }
    playing_ = false;
    scene.resetLivePhysics();
    GlbOptions op;
    op.f0 = scene.proj.frameStart; op.f1 = scene.proj.frameEnd; op.fps = scene.proj.fps;
    std::string err;
    auto finish = [this]() {
        scene.resetEffects();
        scene.evaluate((float)frameF_);
        scene.simulateTo(curFrame());
    };
    if (mode == 5) {
        std::vector<uint8_t> glb;
        const bool ok = exportSceneGlb(scene, op, glb, err);
        finish();
        if (!ok) { toast("Не удалось экспортировать: " + err); return; }
        const std::string file = "Scene_" + stamp() + ".glb";
        if (plat.saveFile(file, glb, "model/gltf-binary")) toast("Сохранено: Загрузки/PrismLab/" + file + " (" + std::to_string(glb.size() / 1024) + " КБ)");
        else toast("Не удалось сохранить файл");
        return;
    }
    std::vector<int> chars;
    bool multi = mode >= 3;
    if (multi) {
        for (auto& o2 : scene.objects) if (o2->type == ObjType::Model && scene.boneCount(*o2) >= 2) chars.push_back(o2->id);
    } else if (mode == 0) {
        // предмет со своими костями (пистолет: затвор, магазин) идёт отдельным скелетом с анимацией, иначе кости терялись бы
        const Object* so = scene.find(scene.selected);
        if (so && so->type == ObjType::Model && scene.boneCount(*so) >= 2) {
            std::vector<int> rigs = rigItemsOf(scene, so->id, op.f0, op.f1);
            if (!rigs.empty()) { chars.push_back(so->id); chars.insert(chars.end(), rigs.begin(), rigs.end()); multi = true; }
        }
    }
    if (multi) {
        std::vector<std::pair<std::string, std::vector<uint8_t>>> files;
        bool ok = exportCharactersGlb(scene, chars, op, mode == 4, files, err);
        finish();
        if (!ok) { toast("Не удалось экспортировать: " + err); return; }
        int saved = 0;
        size_t kb = 0;
        std::string stampStr = stamp(), last;
        for (auto& f : files) {
            std::string file = safeName(f.first) + "_" + stampStr + ".glb";
            if (plat.saveFile(file, f.second, "model/gltf-binary")) { saved++; kb += f.second.size() / 1024; last = file; }
        }
        if (saved == (int)files.size()) toast(saved == 1 ? "Сохранено: Загрузки/PrismLab/" + last + " (" + std::to_string(kb) + " КБ, " + std::to_string(chars.size()) + " персонажей)"
                                                          : "Сохранено файлов: " + std::to_string(saved) + " в Загрузки/PrismLab (" + std::to_string(kb) + " КБ)");
        else toast("Не удалось сохранить файл");
        return;
    }
    const Object* o = scene.find(scene.selected);
    if (!o || o->type != ObjType::Model || scene.boneCount(*o) < 2) { toast("Выберите модель со скелетом"); return; }
    op.mesh = mode != 2; op.rootMotion = mode == 0;
    op.animName = safeName(o->name);
    std::string nm = safeName(o->name);
    std::vector<uint8_t> glb;
    int id = o->id;
    if (!exportSkeletalGlb(scene, id, op, glb, err)) { toast("Не удалось экспортировать: " + err); return; }
    finish();
    std::string file = nm + "_" + stamp() + ".glb";
    if (plat.saveFile(file, glb, "model/gltf-binary")) toast("Сохранено: Загрузки/PrismLab/" + file + " (" + std::to_string(glb.size() / 1024) + " КБ)");
    else toast("Не удалось сохранить файл");
}

void App::startStillExport() {
    if (exp_.kind != Export::None) return;
    if (!scene.find(scene.activeCamera)) { toast("Нет камеры: добавьте камеру"); return; }
    exp_ = Export();
    exp_.kind = Export::Still;
    exp_.savedFrame = (int)std::lround(frameF_);
    exp_.name = "PrismLab_" + stamp() + ".png";
    playing_ = false;
    modal_ = Modal();
    modal_.kind = Modal::Progress;
    modal_.title = "Рендер кадра…";
    modal_.msg = std::to_string(scene.render.exportW) + "×" + std::to_string(scene.render.exportH) + ", проходов: " + std::to_string(scene.render.stillSamples);
}

void App::startVideoExport() { exportVideo(scene.proj.frameStart, scene.proj.frameEnd); }

// name пустой - «PrismLab_<время>.mp4»
bool App::startVideoRange(int first, int last, const std::string& name) {
    if (exp_.kind != Export::None) return false;
    if (!scene.find(scene.activeCamera)) { toast("Нет камеры: добавьте камеру"); return false; }
    if (!plat.videoBegin) { toast("Экспорт видео недоступен на этом устройстве"); return false; }
    exp_ = Export();
    exp_.kind = Export::Video;
    exp_.savedFrame = (int)std::lround(frameF_);
    exp_.first = first;
    exp_.last = std::max(first, last);
    exp_.frame = exp_.first;
    exp_.name = name.empty() ? "PrismLab_" + stamp() + ".mp4" : name;
    playing_ = false;
    scene.resetLivePhysics();
    modal_ = Modal();
    modal_.kind = Modal::Progress;
    modal_.title = "Рендер видео…";
    if (plat.keepScreenOn) plat.keepScreenOn(true);
    return true;
}

void App::finishExport(bool ok, const std::string& msg) {
    audioExportEnd(false);
    gotoFrame(exp_.savedFrame);
    scene.resetEffects();
    scene.simulateTo(exp_.savedFrame);
    const bool video = exp_.kind == Export::Video;
    exp_ = Export();
    modal_ = Modal();
    renderer.freeStillTargets();
    lastExportInfo = msg;
    lastExportOk_ = ok;
    toast(msg);
    if (video && batchAt_ >= 0 && batchAt_ < (int)batch_.size()) {   // очередь: следующий проект откроется в конце кадра
        if (ok) batchOk_++;
        else batchFailed_.push_back(batch_[(size_t)batchAt_] + ": " + msg);
        batchAt_++;
    } else if (video && plat.keepScreenOn) plat.keepScreenOn(false);
}

// ---------------------------------------------------------------- отмена / повтор
void App::applyHistory() {
    const int dir = historyReq_;
    historyReq_ = 0;
    if (dir == 0 || home_ || exporting()) return;
    // начатые жесты прерываются: они помнят номера из прежнего состояния
    gest_ = Gest::None; gizmoActive_ = -1; gOthersInit_ = false; gTrackPending_ = false; editStarted_ = false;
    if (!(dir < 0 ? scene.undo() : scene.redo())) return;
    scene.resetLivePhysics();
    sanitizeSelection();
    scene.resetEffects();
    scene.simulateTo(curFrame());
    autoSaveDirty_ = true;
}

void App::sanitizeSelection() {
    Object* sel = scene.find(scene.selected);
    if (!sel) scene.selected = -1;
    if (selBone_ >= 0) {
        const std::vector<int> bn = sel ? scene.boneNodes(*sel) : std::vector<int>();
        if (std::find(bn.begin(), bn.end(), selBone_) == bn.end()) selBone_ = -1;
    }
    if (selMesh_ >= 0) {
        if (!sel || sel->id != selMeshObj_ || selMesh_ >= scene.modelMeshCount(*sel)) { selMesh_ = -1; selMeshObj_ = -1; }
    }
    tlSel_.clear(); tlSelObj_ = -1; tlDrag_ = TlDrag(); tlCtxBar_ = false; keyHoldF_ = -1;
    clipSel_ = -1; clipPick_ = -1; clipDragId_ = -1; clipDrag_ = ClipDrag(); clipSnap_ = ObjKeys();
    fxDrag_ = FxDrag();
    bool fxThere = false;
    for (const FxClip& c : scene.render.fxClips) fxThere = fxThere || c.id == fxSel_;
    if (!fxThere) fxSel_ = -1;
    if (selSound_ >= 0) {
        bool there = false;
        for (const SoundClip& c : scene.sounds) there = there || c.id == selSound_;
        if (!there) selSound_ = -1;
    }
    ikGrab_ = 0;
    if (ikChain_ >= 0 && (!sel || ikChain_ >= (int)sel->ik.size())) ikChain_ = -1;
    gSel_ = -1; gDrag_ = 0; gDragFrame_ = -1;
    dndId_ = dndHoldId_ = dndHover_ = dndBone_ = dndExpand_ = -1;
    if (bloodPick_ >= 0 && !scene.find(bloodPick_)) bloodPick_ = -1;
    if (placeFx_ >= 0 && !scene.find(placeFx_)) placeFx_ = -1;
    if (multiPrimary_ >= 0 && !scene.find(multiPrimary_)) multiPrimary_ = -1;
    gOthers0_.clear();
    if (matFlashObj_ >= 0 && !scene.find(matFlashObj_)) matFlashObj_ = -1;
    matSlot_ = std::max(0, matSlot_);
}

void App::stepExport() {
    if (exp_.kind == Export::None) return;
    RenderSettings& rs = scene.render;
    int w = std::max(16, rs.exportW & ~1), h = std::max(16, rs.exportH & ~1);
    w = std::min(w, Renderer::maxExportSide()); h = std::min(h, Renderer::maxExportSide());
    exp_.ticks++;
    if (exp_.ticks < 3) return;  // сначала нарисуем окно прогресса
    const Object* cam = scene.find(scene.activeCamera);
    if (!cam) { finishExport(false, "Нет камеры"); return; }
    std::vector<uint8_t> rgba;
    if (exp_.kind == Export::Still) {
        scene.evaluate((float)exp_.savedFrame);
        scene.simulateTo(exp_.savedFrame);
        cam = scene.find(scene.activeCamera);
        View v = Renderer::cameraView(*cam, (float)w / h);
        PostFx fx = Renderer::postFromSettings(scene, v, true);
        MotionPrev mp;
        if (fx.mb && exp_.savedFrame > scene.proj.frameStart) {
            // прошлый кадр: поза и камера на кадр раньше, затем возвращаемся
            scene.evaluate((float)(exp_.savedFrame - 1));
            Renderer::snapPoses(scene, mp.poses);
            const Object* pc = scene.find(scene.activeCamera);
            if (pc) { View pv = Renderer::cameraView(*pc, (float)w / h); mp.prevView = pv.view; mp.prevProj = pv.proj; mp.cam = true; }
            mp.valid = true;
            scene.evaluate((float)exp_.savedFrame);
            cam = scene.find(scene.activeCamera);
            v = Renderer::cameraView(*cam, (float)w / h);
        }
        if (!renderer.renderStill(scene, v, w, h, rs.stillSamples, rgba, fx.any() ? &fx : nullptr, fx.mb ? &mp : nullptr)) { finishExport(false, "Не удалось отрисовать кадр"); return; }
        std::vector<uint8_t> png;
        if (!encodePNG(rgba.data(), w, h, png)) { finishExport(false, "Не удалось закодировать PNG"); return; }
        bool ok = plat.savePng ? plat.savePng(exp_.name, png) : false;
        finishExport(ok, ok ? "Кадр сохранён в галерею (Pictures/PrismLab)" : "Не удалось сохранить PNG");
        return;
    }
    // видео: по одному кадру за вызов
    if (!exp_.begun) {
        if (!plat.videoBegin(w, h, scene.proj.fps, rs.videoBitrateMbps, exp_.name)) { finishExport(false, "Кодер видео не запустился"); return; }
        exp_.begun = true;
        scene.resetEffects();
        scene.simulateTo(exp_.first);
        audioExportBegin();
    }
    if (exp_.frame > exp_.last) {
        audioExportEnd(true);
        bool ok = plat.videoEnd ? plat.videoEnd() : false;
        finishExport(ok, ok ? "Видео сохранено в галерею (Movies/PrismLab)" : "Не удалось завершить видео");
        return;
    }
    scene.simulateTo(exp_.frame);
    cam = scene.find(scene.activeCamera);
    View v = Renderer::cameraView(*cam, (float)w / h);
    PostFx fx = Renderer::postFromSettings(scene, v, true);
    if (fx.mb) {
        MotionPrev& mp = exp_.motion;
        if (exp_.index == 0) mp.valid = false;  // первый кадр: прошлого нет
        mp.cam = mp.valid;
        if (!renderer.renderStill(scene, v, w, h, rs.videoSamples, rgba, &fx, &mp)) { if (plat.videoCancel) plat.videoCancel(); finishExport(false, "Не удалось отрисовать кадр"); return; }
        // эта поза станет «прошлой» для следующего кадра
        Renderer::snapPoses(scene, mp.poses);
        mp.prevView = v.view; mp.prevProj = v.proj;
        mp.valid = true;
    } else if (!renderer.renderStill(scene, v, w, h, rs.videoSamples, rgba, fx.any() ? &fx : nullptr, nullptr)) { if (plat.videoCancel) plat.videoCancel(); finishExport(false, "Не удалось отрисовать кадр"); return; }
    if (!plat.videoFrame(rgba.data(), w, h, exp_.index)) { if (plat.videoCancel) plat.videoCancel(); finishExport(false, "Ошибка кодера видео"); return; }
    audioExportFrame(exp_.index);
    exp_.index++;
    exp_.frame++;
}

}  // namespace eng
