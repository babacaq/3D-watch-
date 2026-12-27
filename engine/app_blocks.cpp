// Блоки таймлайна (двойной тап и меню) и кнопка ключа «добавить / удалить».
#include <algorithm>
#include <cmath>

#include "app.h"

namespace eng {

// Два тапа по одному и тому же блоку: не дольше 300 мс и не дальше 24 dp. Любое перетаскивание сбрасывает счётчик (App::update).
bool App::blockDoubleTap(int kind, int id) {
    const uint64_t key = ((uint64_t)(uint32_t)kind << 32) | (uint32_t)id;
    const float x = ui.px(), y = ui.py();
    if (dtap_.key == key && now_ - dtap_.t <= 0.30 && std::hypot(x - dtap_.x, y - dtap_.y) <= ui.dp(24)) {
        dtap_.key = 0;
        return true;
    }
    dtap_.key = key; dtap_.t = now_; dtap_.x = x; dtap_.y = y;
    return false;
}

// ---------------------------------------------------------------- ключи выбранного (объект, кость или меш)
void App::keyScope(int& kb, int& km) const {
    kb = -1; km = -1;
    const Object* o = scene.find(scene.selected);
    if (!o || o->type != ObjType::Model || !o->anim) return;
    if (selBone_ >= 0) kb = selBone_;
    else if (selMesh_ >= 0 && selMesh_ < scene.modelMeshCount(*o)) km = selMesh_;
}

bool App::keyAtCursor() const {
    const Object* o = scene.find(scene.selected);
    if (!o) return false;
    int kb, km;
    keyScope(kb, km);
    return scene.hasAnyKeyAt(*o, curFrame(), kb, km);
}

// Удаляет все ключи выбранного на кадре (с шагом отмены). Ключ самого прицепления - только после подтверждения.
void App::deleteKeysHere(int frame) {
    const Object* o = scene.find(scene.selected);
    if (!o) return;
    int kb, km;
    keyScope(kb, km);
    if (!scene.hasAnyKeyAt(*o, frame, kb, km)) { toast("На этом кадре нет ключа"); return; }
    const int id = o->id;
    auto run = [this, id, frame, kb, km](bool attach) {
        playing_ = false;
        scene.pushUndo();
        autoSaveDirty_ = true;
        const bool ok = scene.deleteKeysAt(id, frame, kb, km, attach);
        tlSel_.clear();
        scene.resetEffects();
        scene.evaluate((float)frameF_);
        scene.simulateTo(curFrame());
        toast(ok ? "Ключ удалён" : "На этом кадре нет ключа");
    };
    if (kb < 0 && km < 0 && scene.hasAttachKeyAt(*o, frame))
        confirm("Удалить ключ прицепления?", "На этом кадре предмет прицепляется. Без ключа он станет свободным (можно вернуть отменой).", [run]() { run(true); }, "Удалить");
    else run(false);
}

void App::addKeyHere() {
    Object* o = scene.find(scene.selected);
    if (!o) return;
    int kb, km;
    keyScope(kb, km);
    const int cf = curFrame();
    beginEdit();
    if (kb >= 0) {
        boneKeyNow();
        std::string bn = "кость " + std::to_string(kb);
        if (o->model >= 0 && o->model < (int)scene.models.size() && scene.models[o->model].model) {
            const Model& m = *scene.models[o->model].model;
            if (kb < (int)m.nodes.size() && !m.nodes[(size_t)kb].name.empty()) bn = m.nodes[(size_t)kb].name;
        }
        toast("Ключ позы: " + bn);
    }
    else if (km >= 0) meshKeyNow();
    else if (scene.insertKey(o->id, cf)) toast(o->type == ObjType::Model && o->anim ? "Ключ положения всего тела (чтобы ключить кость, выберите её точкой)" : "Ключ положения");
    else toast("Ключ не создан");
    editStarted_ = false;
}

// «◆+» когда ключа на кадре нет; жёлтый «◆−», когда есть (тап удаляет)
void App::keyButton(const Rect& r, bool filled, const Col* tint) {
    const bool has = keyAtCursor();
    const bool tap = ui.iconBtn(r, Icon::KeyAdd, false, tint, filled);
    if (has) {
        Gfx& g = ui.g;
        const float S = ui.S;
        g.rect(r, Col::hex(0xE5B822), 8 * S);
        const float h = std::min(r.w, r.h) * 0.22f, cx = r.cx() - h * 0.55f, cy = r.cy();
        const Col dk(0.08f, 0.07f, 0.02f, 1.f);
        g.quadFill(cx, cy - h, cx + h, cy, cx, cy + h, cx - h, cy, dk);
        g.line(cx + h * 1.35f, cy, cx + h * 2.45f, cy, 2.4f * S, dk);
        if (ui.record) ui.rects["tl:delhere"] = r;
    }
    if (!tap || !scene.find(scene.selected)) return;
    if (has) deleteKeysHere(curFrame());
    else addKeyHere();
}

// Выбран ромб на дорожке: красная кнопка удаляет именно его.
void App::drawDelKeyButton() {
    const Object* o = scene.find(scene.selected);
    if (!o || tlSel_.empty() || tlSelObj_ != o->id) return;
    int kb, km;
    keyScope(kb, km);
    const int frame = tlSel_.front().frame;
    if (!scene.hasAnyKeyAt(*o, frame, kb, km)) return;
    const float S = ui.S;
    Rect r(rTL_.cx() - 92 * S, rTL_.y - 44 * S, 184 * S, 38 * S);
    ui.zone(r);
    if (ui.record) ui.rects["tl:delkey"] = r;
    if (ui.button(r, "Удалить ключ", 2, 13.5f)) deleteKeysHere(frame);
    ui.g.icon(Icon::Trash, Rect(r.x + 8 * S, r.cy() - 10 * S, 20 * S, 20 * S), Col(1, 1, 1, 1));
}

// ---------------------------------------------------------------- меню блока объекта или эффекта
void App::duplicateBlockKeys(int objId, int ks, int ke) {
    Object* o = scene.find(objId);
    if (!o) return;
    const int off = std::max(1, ke - ks) + 1;
    if (ke + off > 20000) { toast("Дальше нет места"); return; }
    auto dup = [&](auto& v) {
        const auto src = v;
        for (auto k : src) {
            if (k.frame < ks || k.frame > ke) continue;
            k.frame += off;
            bool done = false;
            for (auto& e : v) if (e.frame == k.frame) { e = k; done = true; break; }
            if (!done) v.push_back(k);
        }
        std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.frame < b.frame; });
    };
    scene.pushUndo();
    autoSaveDirty_ = true;
    dup(o->keys);
    for (auto& t : o->boneTracks) dup(t.keys);
    for (auto& x : o->meshXf) if (x.bakedFrom <= 0) dup(x.keys);
    if (ke + off > scene.proj.frameEnd) scene.proj.frameEnd = ke + off;
    scene.evaluate((float)frameF_);
}

void App::objectBlockMenu(int objId, int ks, int ke) {
    const Object* o = scene.find(objId);
    if (!o) return;
    const bool fx = o->type == ObjType::Effect;
    pickList("«" + o->name + "»", {"Переименовать", "Дублировать", fx ? "Настройки эффекта" : "Настройки объекта", fx ? "Удалить эффект" : "Удалить ключи блока", "Снять выделение"},
             [this, objId, ks, ke, fx](int i) {
                 Object* ob = scene.find(objId);
                 if (!ob) return;
                 if (i == 0) editText("Имя объекта", ob->name, [this, objId](const std::string& n) { scene.pushUndo(); autoSaveDirty_ = true; scene.rename(objId, n); });
                 else if (i == 1) {
                     if (!fx) { duplicateBlockKeys(objId, ks, ke); return; }
                     scene.pushUndo();
                     autoSaveDirty_ = true;
                     const int len = ob->fxEnd - ob->fxStart, from = ob->fxEnd + 1;
                     const int nid = scene.duplicate(objId);
                     if (Object* n = scene.find(nid)) {
                         n->fxStart = from; n->fxEnd = std::min(20000, from + len);
                         if (n->fxEnd > scene.proj.frameEnd) scene.proj.frameEnd = n->fxEnd;
                         scene.selected = nid;
                     }
                     scene.resetEffects();
                     scene.simulateTo(curFrame());
                 } else if (i == 2) {
                     scene.selected = objId;
                     goTo(fx ? Tab::Fx : Tab::Object);
                 } else if (i == 3) {
                     if (fx) { scene.selected = objId; scene.multi.clear(); deleteSelection(); return; }
                     confirm("Удалить ключи блока?", "Все ключи объекта внутри блока будут удалены (можно вернуть отменой).", [this, objId, ks, ke]() {
                         Object* t = scene.find(objId);
                         if (!t) return;
                         scene.pushUndo();
                         autoSaveDirty_ = true;
                         for (int f = ks; f <= ke; f++) if (scene.hasAnyKeyAt(*t, f, -1, -1)) scene.deleteKeysAt(objId, f, -1, -1, true);
                         clipSel_ = -1;
                         scene.resetEffects();
                         scene.evaluate((float)frameF_);
                         scene.simulateTo(curFrame());
                     }, "Удалить");
                 } else clipSel_ = -1;
             },
             {Icon::Pencil, Icon::Layers, Icon::Gear, Icon::Trash, Icon::Back});
}

}  // namespace eng
