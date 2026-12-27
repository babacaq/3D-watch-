// Roblox .rbxm: кнопки экспорта и разбор импортируемых файлов.
#include <algorithm>
#include <cctype>
#include <ctime>

#include "app.h"
#include "importer.h"
#include "rbxm_scene.h"

namespace eng {

static std::string robloxFileName(const std::string& base) {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_r(&t, &tm);
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y%m%d_%H%M%S", &tm);
    return sanitizeName(base) + "_" + buf + ".rbxm";
}

bool isRobloxFile(const std::string& name) {
    const size_t dot = name.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string e = name.substr(dot + 1);
    for (char& c : e) c = (char)std::tolower((unsigned char)c);
    return e == "rbxm" || e == "rbxmx";
}

bool App::importRoblox(const std::string& path, const std::string& displayName, const uint8_t* d, size_t n, std::string* err, bool addToLibrary) {
    auto doc = std::make_shared<RbxDoc>();
    std::string e;
    if (!parseRbx(d, n, *doc, &e)) { if (err) *err = e; return false; }
    const std::vector<int> seqs = rbxSequences(*doc);
    const bool parts = rbxHasParts(*doc);
    if (seqs.empty() && !parts) {
        if (err) *err = doc->has("CurveAnimation") ? "это CurveAnimation: в Roblox Studio сохраните анимацию как KeyframeSequence" : "в файле нет ни частей, ни анимации";
        return false;
    }
    int added = -1;
    if (parts) {
        const size_t dot = displayName.find_last_of('.');
        const std::string stem = dot == std::string::npos ? displayName : displayName.substr(0, dot);
        auto m = rbxToModel(*doc, stem, &e);
        if (m) {
            added = scene.addModel(std::move(m), path, stem);
            if (addToLibrary) libraryAdd(path);
            uploadPending();
        } else if (seqs.empty()) { if (err) *err = e; return false; }
    }
    scene.evaluate((float)frameF_);
    if (added >= 0) {
        scene.selected = added;
        focusSelected();
        autoSaveDirty_ = true;
    }
    if (!seqs.empty()) {
        if (seqs.size() == 1) applyRobloxSequence(doc, seqs[0], added);
        else {
            std::vector<std::string> names;
            std::vector<Icon> icons;
            for (int s : seqs) { names.push_back(doc->inst[(size_t)s].name()); icons.push_back(Icon::Film); }
            importNote_ = "В файле несколько анимаций: выберите одну";
            pickList("Анимация из файла Roblox", names, [this, doc, seqs, added](int i) {
                applyRobloxSequence(doc, seqs[(size_t)i], added);
                toast(takeImportNote());
            }, icons);
        }
    }
    return true;
}

// Переносит KeyframeSequence на персонажа: только что загруженного, выбранного, первого в сцене или на новый R6.
void App::applyRobloxSequence(std::shared_ptr<RbxDoc> doc, int seq, int preferred) {
    auto isChar = [this](int id) {
        const Object* o = scene.find(id);
        return o && o->type == ObjType::Model && scene.boneCount(*o) >= 2;
    };
    const int was = scene.selected;
    scene.pushUndo();
    int target = isChar(preferred) ? preferred : isChar(was) ? was : -1;
    if (target < 0)
        for (auto& o : scene.objects)
            if (o->type == ObjType::Model && o->visible && isChar(o->id)) { target = o->id; break; }
    if (target < 0) {
        target = scene.addPrimitive("r6");
        uploadPending();
    }
    std::string e;
    const int start = std::max(scene.proj.frameStart, curFrame());
    const int keys = applyRbxAnimation(scene, target, *doc, seq, start, e);
    if (keys <= 0) {
        scene.dropUndo();
        scene.selected = was;
        importNote_ = "Анимация не перенесена: " + e;
        toast(importNote_);
        return;
    }
    scene.selected = target;
    selBone_ = -1;
    scene.evaluate((float)frameF_);
    autoSaveDirty_ = true;
    const Object* o = scene.find(target);
    importNote_ = "Анимация «" + doc->inst[(size_t)seq].name() + "» → «" + (o ? o->name : std::string()) + "»: кадров с ключами " +
                  std::to_string(keys) + ", с кадра " + std::to_string(start);
    toast(importNote_);
}

void App::robloxExportMenu() {
    bool anyModel = false;
    for (auto& o : scene.objects) anyModel |= o->type == ObjType::Model;
    if (!anyModel) { toast("В сцене нет объектов для экспорта"); return; }
    pickList("Экспорт для Roblox (.rbxm)", {"Анимация персонажа (.rbxm)", "Модель / Сцена (.rbxm)"},
             [this](int i) {
                 if (i == 1) { exportRobloxScene(); return; }
                 std::vector<int> chars;
                 std::vector<std::string> names;
                 std::vector<Icon> icons;
                 for (auto& o : scene.objects)
                     if (o->type == ObjType::Model && scene.boneCount(*o) >= 2) { chars.push_back(o->id); names.push_back(o->name); icons.push_back(Icon::Rig); }
                 const Object* s = scene.find(scene.selected);
                 if (s && s->type == ObjType::Model && scene.boneCount(*s) >= 2) exportRobloxAnimation(s->id);
                 else if (chars.size() == 1) exportRobloxAnimation(chars[0]);
                 else if (chars.empty()) toast("Нет персонажа со скелетом");
                 else pickList("Чью анимацию сохранить", names, [this, chars](int k) { exportRobloxAnimation(chars[(size_t)k]); }, icons);
             },
             {Icon::Rig, Icon::Model});
}

void App::exportRobloxAnimation(int objId) {
    if (!plat.saveFile) { toast("Сохранение файлов недоступно на этом устройстве"); return; }
    playing_ = false;
    scene.resetLivePhysics();
    std::vector<uint8_t> data;
    std::string err;
    int frames = 0;
    const bool ok = exportRbxAnimation(scene, objId, scene.proj.frameStart, scene.proj.frameEnd, scene.proj.fps, scene.proj.loop, data, &frames, err);
    scene.resetEffects();
    scene.evaluate((float)frameF_);
    scene.simulateTo(curFrame());
    if (!ok) { toast("Не удалось экспортировать: " + err); return; }
    const Object* o = scene.find(objId);
    const std::string file = robloxFileName(o ? o->name : "Animation");
    if (plat.saveFile(file, data, "application/octet-stream")) toast("Сохранено: Загрузки/PrismLab/" + file + " (кадров: " + std::to_string(frames) + ")");
    else toast("Не удалось сохранить файл");
}

void App::exportRobloxScene() {
    if (!plat.saveFile) { toast("Сохранение файлов недоступно на этом устройстве"); return; }
    playing_ = false;
    scene.resetLivePhysics();
    std::vector<uint8_t> data;
    std::string err;
    int parts = 0;
    const bool ok = exportRbxScene(scene, curFrame(), data, &parts, err);
    scene.evaluate((float)frameF_);
    scene.simulateTo(curFrame());
    if (!ok) { toast("Не удалось экспортировать: " + err); return; }
    const std::string file = robloxFileName("Scene");
    if (plat.saveFile(file, data, "application/octet-stream")) toast("Сохранено: Загрузки/PrismLab/" + file + " (частей: " + std::to_string(parts) + ")");
    else toast("Не удалось сохранить файл");
}

}  // namespace eng
