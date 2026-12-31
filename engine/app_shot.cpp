// Кинопроизводство: «Следующий шот», библиотека поз и клипов, диапазон рендера MP4 и очередь рендера нескольких проектов.
#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>

#include "actions.h"
#include "app.h"
#include "i18n.h"

namespace eng {

namespace {
bool fileExists(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0;
}
bool readText(const std::string& p, std::string& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), {});
    return true;
}
// «Fight_2» раньше «Fight_10»: числа в именах сравниваются как числа
bool naturalLess(const std::string& a, const std::string& b) {
    size_t i = 0, j = 0;
    auto digit = [](char c) { return c >= '0' && c <= '9'; };
    while (i < a.size() && j < b.size()) {
        if (digit(a[i]) && digit(b[j])) {
            unsigned long long x = 0, y = 0;
            while (i < a.size() && digit(a[i])) x = x * 10 + (unsigned)(a[i++] - '0');
            while (j < b.size() && digit(b[j])) y = y * 10 + (unsigned)(b[j++] - '0');
            if (x != y) return x < y;
        } else {
            if (a[i] != b[j]) return (unsigned char)a[i] < (unsigned char)b[j];
            i++; j++;
        }
    }
    return a.size() - i < b.size() - j;
}
std::string secText(double s) {
    char b[32];
    std::snprintf(b, sizeof b, "%.2f", s);
    std::string t = b;
    while (!t.empty() && t.back() == '0') t.pop_back();
    if (!t.empty() && t.back() == '.') t.pop_back();
    return t;
}
}  // namespace

// ---------------------------------------------------------------- следующий шот
void App::nextShot() {
    if (!home_ && !exporting()) nextShotPending_ = true;
}

void App::makeNextShot() {
    nextShotPending_ = false;
    if (home_ || exporting()) return;
    if (plat.dataDir.empty()) { toast("Не удалось сохранить проект"); return; }
    const std::string cur = (scene.name.empty() || scene.name == "Untitled") ? "Проект 1" : scene.name;
    const int at = curFrame();
    playing_ = false;
    modal_ = Modal();
    if (!saveProjectAs(cur, true)) return;   // прошлый шот лежит на диске целиком, дальше меняем только копию в памяти
    makeThumb(scene.name);
    std::string next = sanitizeName(nextShotName(scene.name));
    for (int i = 0; i < 1000 && fileExists(projectsDir() + "/" + next + ".prismlab"); i++) next = sanitizeName(nextShotName(next));
    scene.freezeForNextShot(at);
    scene.name = next;   // имя меняется сразу: даже при ошибке записи прошлый шот не будет перезаписан
    const bool ok = saveProjectAs(next, true);
    selBone_ = -1; fxSel_ = -1; fxLane_ = false; fxDrag_ = FxDrag();
    clipSel_ = -1; clipPick_ = -1; clipDragId_ = -1; tlSel_.clear(); tlZoom_ = 1.f; tlPan_ = 0.f;
    gotoFrame(scene.proj.frameStart);
    scene.resetEffects();
    scene.simulateTo(scene.proj.frameStart);
    autoSaveDirty_ = !ok;
    if (ok) {
        thumbPending_ = next;
        toast("Новый шот «" + next + "». Прошлый шот «" + cur + "» сохранён");
    }
}

// ---------------------------------------------------------------- библиотека поз и клипов
void App::refreshPresets() {
    presets_.clear();
    presetsDirty_ = false;
    DIR* d = opendir(posesDir().c_str());
    if (!d) return;
    while (dirent* e = readdir(d)) {
        std::string n = e->d_name;
        const std::string ext = ".pose";
        if (n.size() <= ext.size() || n.compare(n.size() - ext.size(), ext.size(), ext) != 0) continue;
        std::string txt;
        ActionPreset a;
        if (!readText(posesDir() + "/" + n, txt) || !readAction(txt, a)) continue;
        PresetInfo pi;
        pi.name = n.substr(0, n.size() - ext.size());
        pi.clip = a.clip;
        pi.seconds = (float)a.len / (float)std::max(1, a.fps);
        presets_.push_back(pi);
    }
    closedir(d);
    std::sort(presets_.begin(), presets_.end(), [](const PresetInfo& a, const PresetInfo& b) { return naturalLess(a.name, b.name); });
}

void App::librarySave(int objId, bool clip, int frame) {
    if (plat.dataDir.empty()) { toast("Библиотека недоступна"); return; }
    ActionPreset a;
    std::string err;
    if (!captureAction(scene, objId, frame, clip, a, err)) { toast(err); return; }
    scene.evaluate((float)frameF_);
    std::string cur = clip ? "Бег" : "Стойка";
    if (const Object* o = scene.find(objId)) {
        if (clip) if (const GameClip* c = o->clipAt((float)frame)) cur = c->name;
    }
    auto store = [this, a](const std::string& nameIn) {
        if (nameIn.empty()) return;
        mkdir(plat.dataDir.c_str(), 0755);
        mkdir(posesDir().c_str(), 0755);
        const std::string base = sanitizeName(nameIn);
        std::string name = base;
        for (int i = 2; i < 1000 && fileExists(posesDir() + "/" + name + ".pose"); i++) name = base + " " + std::to_string(i);
        ActionPreset p = a;
        p.name = name;
        std::ofstream f(posesDir() + "/" + name + ".pose", std::ios::binary);
        const std::string s = writeAction(p);
        if (f) f.write(s.data(), (std::streamsize)s.size());
        f.close();
        if (!f) { toast("Не удалось сохранить в библиотеку"); return; }
        presetsDirty_ = true;
        toast("В библиотеке: «" + name + "»");
    };
    const std::vector<std::string> quick = {"Удар правой", "Стойка", "Бег"};
    std::vector<std::string> items = quick;
    items.push_back("Своё имя...");
    pickList(clip ? "Сохранить клип как" : "Сохранить позу как", items, [this, quick, cur, store](int i) {
        if (i >= 0 && i < (int)quick.size()) store(tr(quick[(size_t)i]));   // имя файла - на языке интерфейса
        else editText("Имя в библиотеке", cur, store);
    });
}

bool App::libraryApply(int objId, const std::string& name, bool mirror) {
    std::string txt, err;
    ActionPreset a;
    if (!readText(posesDir() + "/" + name + ".pose", txt) || !readAction(txt, a)) { toast("Не удалось прочитать пресет"); presetsDirty_ = true; return false; }
    const int f = curFrame();
    playing_ = false;
    scene.pushUndo();
    if (!applyAction(scene, objId, f, a, mirror, err)) { scene.dropUndo(); toast(err); return false; }
    autoSaveDirty_ = true;
    scene.resetEffects();
    gotoFrame(f);
    std::string msg = a.clip ? "Клип «" + name + "» вставлен с кадра " + std::to_string(f) : "Поза «" + name + "» применена на кадре " + std::to_string(f);
    if (mirror) msg += " (зеркально)";
    toast(msg);
    return true;
}

void App::libraryMenu(int objId, const std::string& name) {
    pickList(name, {"Применить", "Применить зеркально (влево-вправо)", "Переименовать", "Удалить из библиотеки"}, [this, objId, name](int i) {
        if (i == 0) libraryApply(objId, name, false);
        else if (i == 1) libraryApply(objId, name, true);
        else if (i == 2) {
            editText("Новое имя", name, [this, name](const std::string& s) {
                const std::string to = sanitizeName(s);
                if (to == name) return;
                if (fileExists(posesDir() + "/" + to + ".pose")) { toast("Такое имя уже есть в библиотеке"); return; }
                std::rename((posesDir() + "/" + name + ".pose").c_str(), (posesDir() + "/" + to + ".pose").c_str());
                presetsDirty_ = true;
            });
        } else if (i == 3) {
            confirm("Удалить из библиотеки?", "«" + name + "» будет удалён. Уже вставленная в проекты анимация останется.", [this, name]() {
                std::remove((posesDir() + "/" + name + ".pose").c_str());
                presetsDirty_ = true;
            }, "Удалить");
        }
    }, {Icon::Check, Icon::Refresh, Icon::Pencil, Icon::Trash});
}

void App::libraryPanel() {
    float S = ui.S;
    sectionLabel("Библиотека поз и клипов");
    const Object* o = scene.find(scene.selected);
    if (!o || !scene.isCharacter(*o)) {
        Rect l = row(30);
        ui.label(l, "Выберите персонажа со скелетом, чтобы сохранять и вставлять позы.", 12, theme::textDim, 0);
        return;
    }
    const int objId = o->id;
    if (presetsDirty_) refreshPresets();
    Rect br = row(40);
    Rect b0 = cell(br, 0, 2), b1 = cell(br, 1, 2);
    if (ui.record) { ui.rects["lib:pose"] = b0; ui.rects["lib:clip"] = b1; }
    if (ui.button(b0, "Сохранить позу", 0, 13)) { librarySave(objId, false, curFrame()); return; }
    if (ui.button(b1, "Сохранить клип", 0, 13)) { librarySave(objId, true, curFrame()); return; }
    Rect mr = row(40);
    if (ui.record) ui.rects["lib:mirror"] = mr;
    if (ui.button(mr, libMirror_ ? "Отразить влево-вправо: ДА" : "Отразить влево-вправо: нет", libMirror_ ? 1 : 0, 13)) libMirror_ = !libMirror_;
    if (presets_.empty()) {
        Rect l = row(30);
        ui.label(l, "Пока пусто. Сохраните позу или синий клип.", 12, theme::textDim, 0);
        return;
    }
    Rect hint = row(20);
    ui.label(hint, "Тап: вставить персонажу с белой линии", 11, theme::textDim, 0);
    std::string tapped, menu;
    for (size_t i = 0; i < presets_.size(); i++) {
        const PresetInfo& p = presets_[i];
        Rect rr = row(44);
        bool tap = false;
        ui.listRow(rr, false, &tap);
        ui.g.rect(rr, theme::panel2, 10 * S);
        ui.g.icon(p.clip ? Icon::Film : Icon::Rig, Rect(rr.x + 10 * S, rr.cy() - 11 * S, 22 * S, 22 * S), theme::accent2);
        ui.g.text(ui.g.fit(p.name, 14 * S, rr.w - 160 * S), rr.x + 40 * S, rr.cy() + 5 * S, 14 * S, theme::text);
        const std::string kind = p.clip ? "клип " + secText(p.seconds) + " с" : std::string("поза");
        ui.g.textIn(Rect(rr.r() - 140 * S, rr.y, 92 * S, rr.h), kind, 12 * S, theme::textDim, 2);
        Rect dots(rr.r() - 44 * S, rr.y, 44 * S, rr.h);
        if (ui.record) { ui.rects["lib:row" + std::to_string(i)] = rr; ui.rects["lib:dots" + std::to_string(i)] = dots; }
        if (ui.iconBtn(dots, Icon::Dots3, false, nullptr, false)) menu = p.name;
        else if (tap) tapped = p.name;
    }
    if (!menu.empty()) libraryMenu(objId, menu);
    else if (!tapped.empty()) libraryApply(objId, tapped, libMirror_);
}

// ---------------------------------------------------------------- диапазон рендера MP4
void App::videoRangeDialog() {
    if (exporting()) return;
    if (!scene.find(scene.activeCamera)) { toast("Нет камеры: добавьте камеру"); return; }
    rangeFirst_ = scene.proj.frameStart;
    rangeLast_ = scene.proj.frameEnd;
    showRangeDialog();
}

void App::showRangeDialog() {
    modal_ = Modal();
    modal_.kind = Modal::VideoRange;
    modal_.title = "Видео MP4";
}

void App::editRangeField(bool first) {
    const int fps = std::max(1, scene.proj.fps), a = scene.proj.frameStart;
    float cur = (float)(first ? rangeFirst_ : rangeLast_);
    if (rangeSec_) cur = first ? (float)(rangeFirst_ - a) / fps : (float)(rangeLast_ - a + 1) / fps;
    std::string title = first ? "Начало" : "Конец";
    title += rangeSec_ ? " (секунды)" : " (кадр)";
    editNumber(title, cur, [this, first](float v) {
        const int rate = std::max(1, scene.proj.fps), s = scene.proj.frameStart, e = scene.proj.frameEnd;
        v = clampf(v, -100000.f, 100000.f);
        int f = (int)std::lround(v);
        if (rangeSec_) f = s + (int)std::lround(v * rate) - (first ? 0 : 1);
        f = std::max(s, std::min(f, e));
        if (first) { rangeFirst_ = f; if (rangeLast_ < f) rangeLast_ = e; }
        else { rangeLast_ = f; if (rangeFirst_ > f) rangeFirst_ = s; }
        showRangeDialog();
    });
    modal_.onCancel = [this]() { showRangeDialog(); };
}

void App::drawRangeDialog(bool dimTap) {
    Gfx& g = ui.g;
    float S = ui.S;
    const float cw = std::min(W_ - 32 * S, 380 * S), ch = (plat.bgStart ? 338 : 290) * S;
    Rect card((W_ - cw) * 0.5f, std::max(8.f * S, (H_ - ch) * 0.5f), cw, ch);
    g.rect(card, theme::panel, 16 * S);
    g.stroke(card, theme::line, 16 * S, 1.5f * S);
    ui.zone(card);
    const float x = card.x + 16 * S, w = card.w - 32 * S;
    float y = card.y + 10 * S;
    ui.label(Rect(x, y, w, 34 * S), modal_.title, 17, theme::text, 0);
    y += 40 * S;
    {
        Rect seg(x, y, w, 38 * S);
        if (ui.record) ui.rects["range:unit"] = seg;
        const int k = ui.segmented(seg, {"Кадры", "Секунды"}, rangeSec_ ? 1 : 0);
        if (k >= 0) rangeSec_ = k == 1;
        y += 48 * S;
    }
    const int fps = std::max(1, scene.proj.fps), a = scene.proj.frameStart;
    Rect fr(x, y + 22 * S, w, 46 * S);
    Rect c0 = cell(fr, 0, 2, 10), c1 = cell(fr, 1, 2, 10);
    ui.label(Rect(c0.x, y, c0.w, 20 * S), "Начало (сек / кадр)", 11.5f, theme::textDim, 0);
    ui.label(Rect(c1.x, y, c1.w, 20 * S), "Конец (сек / кадр)", 11.5f, theme::textDim, 0);
    const std::string v0 = rangeSec_ ? secText((double)(rangeFirst_ - a) / fps) + " с" : std::to_string(rangeFirst_);
    const std::string v1 = rangeSec_ ? secText((double)(rangeLast_ - a + 1) / fps) + " с" : std::to_string(rangeLast_);
    if (ui.record) { ui.rects["range:first"] = c0; ui.rects["range:last"] = c1; ui.rects["range:card"] = card; }
    if (ui.button(c0, v0, 0, 16)) { editRangeField(true); return; }
    if (ui.button(c1, v1, 0, 16)) { editRangeField(false); return; }
    y = fr.b() + 10 * S;
    const int n = rangeLast_ - rangeFirst_ + 1;
    ui.label(Rect(x, y, w, 22 * S), "Кадров: " + std::to_string(n) + ", это " + secText((double)n / fps) + " с", 12, theme::textDim, 0);
    Rect br(x, card.b() - 58 * S, w, 46 * S);
    if (plat.bgStart) {
        Rect tg(x, br.y - 48 * S, w, 40 * S);
        if (ui.record) ui.rects["range:bg"] = tg;
        if (ui.toggle(tg, "Рендерить в фоне (при сворачивании)", settings.bgRender)) saveSettings();
    }
    Rect no = cell(br, 0, 2, 8), yes = cell(br, 1, 2, 8);
    if (ui.record) { ui.rects["range:cancel"] = no; ui.rects["range:render"] = yes; }
    if (ui.button(no, "Отмена", 0, 15)) { modal_ = Modal(); return; }
    if (ui.button(yes, "Рендер", 1, 15)) {
        modal_ = Modal();
        exportVideo(rangeFirst_, rangeLast_);
        return;
    }
    if (dimTap) modal_ = Modal();
}

// ---------------------------------------------------------------- очередь рендера
void App::batchStart() {
    if (exporting() || batchAt_ >= 0) return;
    if (batchSel_.empty()) { toast("Отметьте проекты галочками"); return; }
    if (!plat.videoBegin) { toast("Экспорт видео недоступен на этом устройстве"); return; }
    batch_.assign(batchSel_.begin(), batchSel_.end());
    std::sort(batch_.begin(), batch_.end(), naturalLess);
    batchAt_ = 0;
    batchOk_ = 0;
    batchFailed_.clear();   // первый проект откроется в конце кадра, когда интерфейс уже нарисован
}

// открыть очередной проект и запустить его рендер; проекты, которые не получилось, пропускаются с пометкой
void App::batchNext() {
    while (batchAt_ >= 0 && batchAt_ < (int)batch_.size()) {
        const std::string name = batch_[(size_t)batchAt_];
        if (!openProject(name)) {
            batchFailed_.push_back(name + ": не открылся");
        } else {
            autoSaveDirty_ = false;   // очередь только читает проекты
            if (!scene.find(scene.activeCamera)) batchFailed_.push_back(name + ": нет камеры");
            else if (startVideoRange(scene.proj.frameStart, scene.proj.frameEnd, sanitizeName(name) + ".mp4")) return;
            else batchFailed_.push_back(name + ": рендер не запустился");
        }
        batchAt_++;
    }
    batchEnd(false);
}

void App::batchEnd(bool cancelled) {
    const int total = (int)batch_.size();
    batchAt_ = -1;
    batch_.clear();
    batchSel_.clear();
    batchPick_ = false;
    autoSaveDirty_ = false;
    home_ = true;
    homeDirty_ = true;
    playing_ = false;
    tab_ = Tab::None;
    if (plat.keepScreenOn) plat.keepScreenOn(false);
    modal_ = Modal();
    modal_.kind = Modal::Info;
    modal_.title = cancelled ? "Очередь рендера остановлена" : "Очередь рендера завершена";
    modal_.msg = "Готово видео: " + std::to_string(batchOk_) + " из " + std::to_string(total) + ". Они лежат в Movies/PrismLab.";
    if (!batchFailed_.empty()) {
        modal_.msg += " Не получилось:";
        for (size_t i = 0; i < batchFailed_.size() && i < 6; i++) modal_.msg += (i ? "; " : " ") + batchFailed_[i];
        if (batchFailed_.size() > 6) modal_.msg += "; и ещё " + std::to_string(batchFailed_.size() - 6);
    }
    batchFailed_.clear();
}

}  // namespace eng
