// Панели PrismLab: кости и позы, физика, эффекты.
#include <cmath>
#include <cstdio>

#include "app.h"
#include "log.h"

namespace eng {

static Quat conj(const Quat& q) { return Quat(-q.x, -q.y, -q.z, q.w); }

static Quat worldRotOf(const Mat4& m) {
    Vec3 t, s;
    Quat q;
    decompose(m, t, q, s);
    return normalize(q);
}

static std::string boneName(const Model& m, int n) {
    if (n < 0 || n >= (int)m.nodes.size()) return "?";
    return m.nodes[n].name.empty() ? "кость " + std::to_string(n) : m.nodes[n].name;
}

// Поза кости на кадре. Если дорожки ещё не было, а кадр не первый, сначала ставим нулевую позу на первом кадре,
// чтобы поза не «протекала» назад на всю анимацию.
void writeBonePose(Scene& sc, Object& o, int node, int frame, const Vec3& t, const Quat& r) {
    bool has = false;
    for (auto& tr : o.boneTracks) if (tr.node == node && !tr.keys.empty()) has = true;
    if (!has && frame > sc.proj.frameStart) sc.setBoneKey(o.id, node, sc.proj.frameStart, Vec3(), Quat());
    sc.setBoneKey(o.id, node, frame, t, r);
}

void App::boneKeyNow() {
    Object* o = scene.find(scene.selected);
    if (!o || selBone_ < 0) return;
    Vec3 t;
    Quat r;
    if (!scene.boneDeltaAt(*o, selBone_, (float)curFrame(), t, r)) { t = Vec3(); r = Quat(); }
    writeBonePose(scene, *o, selBone_, curFrame(), t, r);
}

// «Вырезать»: клип делится на текущем кадре. Модель клипа - один блок от первого до последнего ключа, поэтому разрез
// фиксирует позу ключами у тела и у всех костей на этом кадре: левую и правую части дальше можно двигать и менять независимо.
void App::cutClipAtCursor() {
    Object* o = scene.find(scene.selected);
    if (!o) { toast("Выберите объект"); return; }
    int lo = 1 << 30, hi = -(1 << 30);
    for (auto& k : o->keys) { lo = std::min(lo, k.frame); hi = std::max(hi, k.frame); }
    for (auto& tr : o->boneTracks) for (auto& k : tr.keys) { lo = std::min(lo, k.frame); hi = std::max(hi, k.frame); }
    int cf = curFrame();
    if (lo > hi) { toast("У объекта нет анимации: сначала поставьте ключи"); return; }
    if (cf <= lo || cf >= hi) { toast("Поставьте курсор внутрь клипа, между первым и последним ключом"); return; }
    beginEdit();
    int n = 0;
    bool bodyHas = false;
    for (auto& k : o->keys) if (k.frame == cf) bodyHas = true;
    if (!bodyHas && !o->keys.empty() && scene.insertKey(o->id, cf)) n++;
    std::vector<int> nodes;
    for (auto& tr : o->boneTracks) nodes.push_back(tr.node);
    for (int node : nodes) {
        bool has = false;
        for (auto& tr : o->boneTracks) if (tr.node == node) for (auto& k : tr.keys) if (k.frame == cf) has = true;
        if (has) continue;
        Vec3 t;
        Quat r;
        if (!scene.boneDeltaAt(*o, node, (float)cf, t, r)) continue;
        writeBonePose(scene, *o, node, cf, t, r);
        n++;
    }
    editStarted_ = false;
    clipSel_ = o->id;
    scene.evaluate(frameF_);
    toast(n ? "Разрез на кадре " + std::to_string(cf) + ": поза зафиксирована (" + std::to_string(n) + ")" : "На кадре " + std::to_string(cf) + " ключи уже есть");
}

void App::copyKeyAtCursor() {
    Object* o = scene.find(scene.selected);
    if (!o) { toast("Выберите объект"); return; }
    if (tlSelObj_ != o->id) tlSel_.clear();
    if (tlSel_.empty()) {
        int cf = curFrame();
        for (auto& k : o->keys) if (k.frame == cf) tlSel_.push_back({0, -1, cf});
        for (auto& tr : o->boneTracks) for (auto& k : tr.keys) if (k.frame == cf) tlSel_.push_back({2, tr.node, cf});
        tlSelObj_ = o->id;
        if (tlSel_.empty()) { toast("На этом кадре нет ключей: встаньте на ключ или выберите его"); return; }
    }
    tlCopy();
}

void App::renameSelected() {
    Object* o = scene.find(scene.selected);
    if (!o) { toast("Выберите объект"); return; }
    int id = o->id;
    editText("Имя объекта", o->name, [this, id](const std::string& s) { scene.pushUndo(); scene.rename(id, s); });
}

// Поворот выбранной кости перетаскиванием: как «трекбол» относительно камеры вида.
void App::boneDrag(float dx, float dy) {
    Object* o = scene.find(scene.selected);
    if (!o || o->type != ObjType::Model || !o->anim || selBone_ < 0) return;
    const Model& m = *scene.models[o->model].model;
    if (selBone_ >= (int)m.nodes.size()) return;
    Vec3 right(view_.view.m[0], view_.view.m[4], view_.view.m[8]), up(view_.view.m[1], view_.view.m[5], view_.view.m[9]);
    float k = 0.012f / std::max(0.5f, ui.S);
    Quat rw = quatAxisAngle(up, dx * k * ui.S) * quatAxisAngle(right, dy * k * ui.S);
    int p = m.nodes[selBone_].parent;
    Mat4 pw = o->world * o->fit;
    if (p >= 0 && p < (int)o->anim->world.size()) pw = pw * o->anim->world[p];
    Quat pq = worldRotOf(pw);
    Vec3 t;
    Quat d;
    if (!scene.boneDeltaAt(*o, selBone_, (float)curFrame(), t, d)) { t = Vec3(); d = Quat(); }
    Quat nd = normalize(conj(pq) * rw * pq * d);
    beginEdit();
    writeBonePose(scene, *o, selBone_, curFrame(), t, nd);
}

// ============================================================ панель «Кости»
void App::panelBones(const Rect& r) {
    float S = ui.S;
    ScrollState& sc = scrollBones_;
    form_.x = r.x + 12 * S; form_.w = r.w - 24 * S; form_.y = r.y + 4 * S - sc.off;
    float top = r.y - sc.off;
    ui.beginScroll(r, sc, contentBones_);
    Object* o = scene.find(scene.selected);
    bool isModel = o && o->type == ObjType::Model && o->model >= 0 && o->model < (int)scene.models.size() && scene.models[o->model].model;
    std::vector<int> bones;
    if (isModel) bones = scene.boneNodes(*o);
    if (!isModel) {
        Rect l = row(70);
        ui.label(l, "Выберите модель с костями: тапом по ней или в списке «Сцена»", 13, theme::textDim, 1);
    } else if (bones.empty()) {
        Rect l = row(70);
        ui.label(l, "У этой модели нет скелета. Двигайте её целиком или импортируйте glTF с костями.", 13, theme::textDim, 1);
    } else {
        const Model& m = *scene.models[o->model].model;
        int cf = curFrame();
        Rect hint = row(36);
        ui.label(hint, "Тап по точке кости — выбрать. Потяните выбранную кость пальцем — повернуть, поза запишется ключом.", 11, theme::textDim, 0);
        bool valid = selBone_ >= 0 && std::find(bones.begin(), bones.end(), selBone_) != bones.end();
        if (!valid) selBone_ = -1;
        {   // вид костей во вьюпорте (рисуются поверх модели, X-Ray)
            Rect bs = row(40);
            if (ui.record) { ui.rects["bs:row"] = bs; for (int q = 0; q < 4; q++) ui.rects["bs:" + std::to_string(q)] = cell(bs, q, 4); }
            int k = ui.segmented(bs, {"Пирамидки", "Контроллеры", "Линии", "Скрыть"}, settings.boneStyle);
            if (k >= 0 && k != settings.boneStyle) { settings.boneStyle = k; saveSettings(); }
            Rect bh = row(30);
            static const char* kHint[4] = {"Пирамидки (Octahedral): кость внутри своей части тела", "Контроллеры: ленты на конечностях и торсе, нимб над головой. Красный - правая, синий - левая", "Линии (Stick): тонкие линии между суставами", "Кости скрыты (IK-цель и полюс остаются видны)"};
            ui.label(bh, kHint[std::max(0, std::min(3, settings.boneStyle))], 11, theme::textDim, 0);
        }
        if (selBone_ >= 0) {
            int id = o->id, node = selBone_;
            sectionLabel("Кость: " + boneName(m, node));
            Vec3 t;
            Quat q;
            if (!scene.boneDeltaAt(*o, node, (float)cf, t, q)) { t = Vec3(); q = Quat(); }
            Vec3 e = Scene::eulerFromMat(fromQuat(q));
            Rect line = row(38);
            const char* ax[3] = {"X°", "Y°", "Z°"};
            for (int i = 0; i < 3; i++) {
                float v = (i == 0 ? e.x : (i == 1 ? e.y : e.z)) * 180.f / kPi;
                auto apply = [this, id, node, i](float nv) {
                    Object* ob = scene.find(id);
                    if (!ob) return;
                    beginEdit();
                    Vec3 tt;
                    Quat qq;
                    if (!scene.boneDeltaAt(*ob, node, (float)curFrame(), tt, qq)) { tt = Vec3(); qq = Quat(); }
                    Vec3 ee = Scene::eulerFromMat(fromQuat(qq));
                    float rad = nv * kPi / 180.f;
                    if (i == 0) ee.x = rad; else if (i == 1) ee.y = rad; else ee.z = rad;
                    writeBonePose(scene, *ob, node, curFrame(), tt, quatEuler(ee.x, ee.y, ee.z));
                };
                if (slide(cell(line, i, 3, 4), ax[i], v, 0, 0, "%.1f", 0.6f, apply)) apply(v);
            }
            Rect b1 = row(42);
            bool keyed = scene.boneHasKey(*o, node, cf);
            if (ui.button(cell(b1, 0, 3), keyed ? "Обновить ключ" : "Ключ позы", 1, 12.5f)) { beginEdit(); boneKeyNow(); editStarted_ = false; }
            if (ui.button(cell(b1, 1, 3), "Сбросить ключ", 0, 12.5f)) {
                beginEdit();
                writeBonePose(scene, *o, node, cf, Vec3(), Quat());
                editStarted_ = false;
            }
            if (ui.button(cell(b1, 2, 3), "Убрать кость", 2, 12.5f)) {
                scene.pushUndo();
                scene.clearBone(id, node);
                scene.evaluate((float)frameF_);
            }
            // ---- IK / FK ----
            sectionLabel("IK / FK");
            Rect kr = row(38);
            if (ui.record) { ui.rects["ik:kind0"] = cell(kr, 0, 2); ui.rects["ik:kind1"] = cell(kr, 1, 2); }
            int kk = ui.segmented(kr, {"Нога/рука (2 кости)", "Взгляд (Aim)"}, ikKindUi_);
            if (kk >= 0) ikKindUi_ = kk;
            int ci = -1;
            for (size_t q = 0; q < o->ik.size(); q++) {
                const IkChain& cq = o->ik[q];
                if (cq.kind == ikKindUi_ && ((cq.kind == 0 && cq.tip == node) || (cq.kind == 1 && cq.root == node))) ci = (int)q;
            }
            bool on = ci >= 0 && o->ik[(size_t)ci].enabled;
            Rect tr = row(40);
            const float kb = 32 * S;
            Rect tg(tr.x, tr.y, tr.w - kb - 8 * S, tr.h);
            if (ui.record) ui.rects["ik:toggle"] = tg;
            bool v = on;
            if (ui.toggle(tg, on ? "IK-контроль: Вкл" : "IK-контроль: Выкл", v)) {
                scene.pushUndo();
                if (v) {
                    if (scene.ikEnable(id, node, ikKindUi_)) toast(ikKindUi_ == 0 ? "IK включён: цель на кисти/стопе, полюс задаёт сгиб" : "Aim включён: кость смотрит на цель");
                    else toast("IK ставится на кости рук и ног: корень, таз и торс не двигаются");
                } else if (ci >= 0) {
                    scene.ikDisable(id, ci, cf);
                    toast("IK выключен: позы костей записаны в FK-ключи");
                }
                ci = scene.ikIndex(*o, node);
            }
            if (on && ci >= 0) {
                Rect key(tr.r() - kb, tr.cy() - kb * 0.5f, kb, kb);
                if (ui.record) ui.rects["ik:key"] = key;
                bool hk = scene.ikKeyAt(*o, ci, cf);
                if (ui.iconBtn(key, Icon::Key, hk, nullptr, false)) {
                    scene.pushUndo();
                    if (hk) scene.ikDeleteKey(id, ci, cf); else scene.ikSetKey(id, ci, cf);
                }
                float wv = o->ik[(size_t)ci].weight;
                Rect wr = row(38);
                if (slide(wr, "Влияние IK", wv, 0.f, 1.f, "%.2f", 0.005f, [this, id, ci](float nv) {
                        Object* ob = scene.find(id);
                        if (!ob || ci >= (int)ob->ik.size()) return;
                        beginEdit();
                        ob->ik[(size_t)ci].weight = clampf(nv, 0.f, 1.f);
                        scene.evaluate((float)frameF_);
                    })) { Object* ob = scene.find(id); if (ob && ci < (int)ob->ik.size()) { beginEdit(); ob->ik[(size_t)ci].weight = clampf(wv, 0.f, 1.f); scene.evaluate((float)frameF_); } }
                Rect ih = row(48);
                ui.label(ih, ikKindUi_ == 0 ? "Тяните кольцо (цель). Фиолетовая сфера (полюс колена/локтя) есть у конечности из двух костей. Ромб — ключ IK." : "Тяните кольцо: кость развернётся на цель. Ромб справа — ключ на этом кадре.", 11, theme::textDim, 0);
            }
        }
        sectionLabel("Все кости (" + std::to_string(bones.size()) + ")");
        // глубина для отступа
        auto depth = [&](int n) {
            int d = 0;
            for (int p = m.nodes[n].parent; p >= 0 && d < 12; p = m.nodes[p].parent) d++;
            return d;
        };
        for (int n : bones) {
            Rect rr = row(40);
            bool tap = false;
            ui.listRow(rr, n == selBone_, &tap);
            if (tap) selBone_ = n;
            float ind = std::min(depth(n), 6) * 12.f * S;
            bool any = false;
            for (auto& tr : o->boneTracks) if (tr.node == n && !tr.keys.empty()) any = true;
            ui.g.circle(rr.x + 14 * S + ind, rr.cy(), 5 * S, any ? theme::keyCol : theme::accent2);
            ui.g.text(ui.g.fit(boneName(m, n), 13.5f * S, rr.w - 50 * S - ind), rr.x + 28 * S + ind, rr.cy() + 5 * S, 13.5f * S, n == selBone_ ? theme::accent2 : theme::text);
        }
        if (!o->boneTracks.empty()) {
            sectionLabel("Анимация костей");
            Rect b = row(42);
            if (ui.button(b, "Удалить все позы костей", 2, 13)) {
                int id = o->id;
                confirm("Удалить позы", "Все ключи костей этой модели будут удалены.", [this, id]() {
                    Object* ob = scene.find(id);
                    if (!ob) return;
                    scene.pushUndo();
                    ob->boneTracks.clear();
                    scene.evaluate((float)frameF_);
                }, "Удалить");
            }
        }
    }
    {
        Rect gb = row(44);
        if (ui.button(gb, "Экспорт анимации скелета (GLB)", 0, 14)) skeletalExportMenu();
    }
    contentBones_ = form_.y - top + 24 * S;
    ui.endScroll();
}

// ============================================================ общая строка-ползунок с пересчётом эффектов/физики
void App::propSim(Object& o, const std::string& label, std::function<float&(Object&)> ref, float lo, float hi, const char* fmt, float perDp) {
    float v = ref(o);
    int id = o.id;
    auto apply = [this, id, ref, lo, hi](float nv) {
        Object* ob = scene.find(id);
        if (!ob) return;
        beginEdit();
        ref(*ob) = clampf(nv, lo, hi);
        scene.resetEffects();
        scene.evaluate((float)frameF_);
        scene.simulateTo(curFrame());
    };
    Rect r = row(38);
    if (slide(r, label, v, lo, hi, fmt, perDp > 0 ? perDp : (hi - lo) / std::max(1.f, r.w / ui.S), apply)) apply(v);
}

// ============================================================ панель «Физика»
void App::panelPhysics(const Rect& r) {
    float S = ui.S;
    ScrollState& sc = scrollPhys_;
    form_.x = r.x + 12 * S; form_.w = r.w - 24 * S; form_.y = r.y + 4 * S - sc.off;
    float top = r.y - sc.off;
    ui.beginScroll(r, sc, contentPhys_);
    Object* o = scene.find(scene.selected);
    if (!o || o->type != ObjType::Model) {
        Rect l = row(80);
        ui.label(l, "Выберите модель или фигуру: физику можно включить любому предмету. Взрывы и кровь настраиваются во вкладке «Эффекты».", 13, theme::textDim, 1);
    } else {
        int id = o->id;
        int cf = curFrame();
        PhysProps& ph = o->phys;
        auto refresh = [this]() { scene.resetEffects(); scene.evaluate((float)frameF_); scene.simulateTo(curFrame()); };
        if (selMesh_ >= 0 && selMesh_ < scene.modelMeshCount(*o) && selBone_ < 0) {
            // ---- физика выбранного меша: падение, пол, статичные препятствия; результат запекается в ключи меша ----
            const int mi = selMesh_;
            sectionLabel("Физика меша: " + meshLabelOf(*o, mi));
            const MeshXf* mx = scene.meshXfOf(*o, mi);
            MeshPhys mp = mx ? mx->phys : MeshPhys();
            auto setPhys = [this, id, mi](const std::function<void(MeshPhys&)>& fn) {
                Object* ob = scene.find(id);
                if (!ob) return;
                beginEdit();
                MeshXf* x = scene.meshXfOf(*ob, mi, true);
                fn(x->phys);
                scene.clearMeshBake(id, mi);   // параметры изменились: старое запекание больше не соответствует
                // никаких расчётов в обработчике: только флаг, нулевая скорость и коробка по габаритам
                if (x->phys.enabled) scene.initMeshBody(id, mi); else scene.resetMeshBody(id, mi);
                scene.evaluate((float)frameF_);
                editStarted_ = false;
            };
            {
                Rect t = row(42);
                bool v = mp.enabled;
                if (ui.toggle(t, "Физика меша включена", v)) setPhys([&](MeshPhys& q) {
                    q.enabled = v;
                    if (v) { q.vel = Vec3(); if (q.start <= scene.proj.frameStart) q.start = std::max(cf, scene.proj.frameStart); }
                });
            }
            if (mp.enabled) {
                Rect seg2 = row(40);
                int k2 = ui.segmented(seg2, {"Коробка", "Шар"}, mp.shape);
                if (k2 >= 0 && k2 != mp.shape) setPhys([&](MeshPhys& q) { q.shape = k2; });
                Rect b = row(44);
                if (ui.button(b, "Начать с текущего кадра (" + std::to_string(cf) + ")", 1, 13.5f)) setPhys([&](MeshPhys& q) { q.start = cf; });
                {
                    float st = (float)mp.start;
                    Rect line = row(38);
                    auto ap = [setPhys](float nv) { setPhys([&](MeshPhys& q) { q.start = std::max(0, (int)std::lround(nv)); }); };
                    if (slide(line, "Кадр включения", st, 0, 0, "%.0f", 0.2f, ap)) ap(st);
                }
                auto mprop = [&](const char* lab, float MeshPhys::*fld, float lo, float hi) {
                    float v = mp.*fld;
                    Rect line = row(38);
                    auto ap = [setPhys, fld, lo, hi](float nv) { setPhys([&](MeshPhys& q) { q.*fld = clampf(nv, lo, hi); }); };
                    if (slide(line, lab, v, lo, hi, "%.2f", (hi - lo) / std::max(1.f, line.w / ui.S), ap)) ap(v);
                };
                mprop("Упругость (отскок)", &MeshPhys::bounce, 0.f, 1.f);
                mprop("Трение", &MeshPhys::friction, 0.f, 1.5f);
                {
                    Rect t = row(40);
                    bool v = mp.inherit;
                    if (ui.toggle(t, "Сохранить скорость движения", v)) setPhys([&](MeshPhys& q) { q.inherit = v; });
                }
                {
                    Rect t = row(40);
                    bool v = mp.collide;
                    if (ui.toggle(t, "Сталкиваться с препятствиями", v)) setPhys([&](MeshPhys& q) { q.collide = v; });
                }
                float vy = mp.vel.y;
                Rect line = row(38);
                auto apv = [setPhys](float nv) { setPhys([&](MeshPhys& q) { q.vel.y = clampf(nv, -25.f, 25.f); }); };
                if (slide(line, "Толчок вверх (Y), м/с", vy, -25.f, 25.f, "%.1f", 50.f / std::max(1.f, line.w / ui.S), apv)) apv(vy);
                Rect b2 = row(42);
                if (ui.button(b2, "Запечь в ключи", 0, 13.5f)) {
                    beginEdit();
                    const int n = scene.bakeMeshPhysics(id, mi);
                    scene.evaluate((float)frameF_);
                    editStarted_ = false;
                    toast(n > 0 ? "Падение запечено в ключи: " + std::to_string(n) : "Не удалось запечь физику меша");
                }
                mx = scene.meshXfOf(*o, mi);
                Rect hint = row(70);
                ui.label(hint, mx && mx->bakedFrom > 0 ? "Падение запечено в ключи меша (не длиннее 250 кадров): они видны на шкале времени." : "Нажмите Play: меш падает вживую. Пол на высоте 0, препятствия - коробки других объектов. В видео и GLB падение попадёт только после «Запечь в ключи».", 11, theme::textDim, 0);
            } else {
                Rect hint = row(54);
                ui.label(hint, "Меш будет падать во время Play с выбранного кадра и отскакивать от пола и других предметов. Для видео и GLB есть кнопка «Запечь в ключи».", 11.5f, theme::textDim, 0);
            }
            sectionLabel("Физика всего объекта");
        }
        {
            Rect t = row(42);
            bool v = ph.enabled;
            if (ui.toggle(t, "Физика включена", v)) {
                beginEdit();
                ph.enabled = v;
                if (v && ph.kind == 0 && ph.start <= scene.proj.frameStart) ph.start = std::max(cf, scene.proj.frameStart);
                refresh();
                editStarted_ = false;
            }
        }
        if (!ph.enabled) {
            Rect hint = row(60);
            ui.label(hint, "Включите физику, затем выберите кадр, с которого предмет начнёт падать и сталкиваться. До этого кадра он идёт по ключам.", 11.5f, theme::textDim, 0);
            Rect b = row(44);
            if (ui.button(b, "Включить с кадра " + std::to_string(cf), 1, 14)) {
                beginEdit();
                ph.enabled = true; ph.kind = 0; ph.start = cf;
                refresh();
                editStarted_ = false;
            }
        } else {
            Rect seg = row(40);
            int k = ui.segmented(seg, {"Падает и сталкивается", "Неподвижный (пол, стена)"}, ph.kind);
            if (k >= 0 && k != ph.kind) { beginEdit(); ph.kind = k; refresh(); editStarted_ = false; }
            Rect seg2 = row(40);
            int k2 = ui.segmented(seg2, {"Коробка", "Шар"}, ph.shape);
            if (k2 >= 0 && k2 != ph.shape) { beginEdit(); ph.shape = k2; refresh(); editStarted_ = false; }
            if (ph.kind == 0) {
                sectionLabel("Когда включить");
                Rect b = row(44);
                if (ui.button(b, "Начать с текущего кадра (" + std::to_string(cf) + ")", 1, 13.5f)) { beginEdit(); ph.start = cf; refresh(); editStarted_ = false; }
                {
                    float st = (float)ph.start;
                    Rect line = row(38);
                    auto ap = [this, id, refresh](float nv) { Object* ob = scene.find(id); if (!ob) return; beginEdit(); ob->phys.start = std::max(0, (int)std::lround(nv)); scene.resetEffects(); scene.evaluate((float)frameF_); scene.simulateTo(curFrame()); };
                    if (slide(line, "Кадр включения", st, 0, 0, "%.0f", 0.2f, ap)) ap(st);
                }
                physWindowUI(*o, 0);
                sectionLabel("Свойства");
                propSim(*o, "Масса", [](Object& x) -> float& { return x.phys.mass; }, 0.1f, 100.f, "%.1f", 0);
                propSim(*o, "Упругость (отскок)", [](Object& x) -> float& { return x.phys.bounce; }, 0.f, 1.f, "%.2f", 0);
                propSim(*o, "Трение", [](Object& x) -> float& { return x.phys.friction; }, 0.f, 1.5f, "%.2f", 0);
                {
                    Rect t = row(40);
                    bool v = ph.inherit;
                    if (ui.toggle(t, "Сохранить скорость движения", v)) { beginEdit(); ph.inherit = v; refresh(); editStarted_ = false; }
                }
                sectionLabel("Толчок в момент включения");
                propSim(*o, "Вперёд-назад (Z), м/с", [](Object& x) -> float& { return x.phys.vel.z; }, -25.f, 25.f, "%.1f", 0);
                propSim(*o, "Вбок (X), м/с", [](Object& x) -> float& { return x.phys.vel.x; }, -25.f, 25.f, "%.1f", 0);
                propSim(*o, "Вверх (Y), м/с", [](Object& x) -> float& { return x.phys.vel.y; }, -25.f, 25.f, "%.1f", 0);
                propSim(*o, "Вращение вокруг Y, рад/с", [](Object& x) -> float& { return x.phys.spin.y; }, -20.f, 20.f, "%.1f", 0);
                Rect hint = row(40);
                ui.label(hint, "Земля на высоте 0. Неподвижные предметы с включённой физикой работают как препятствия для падающих.", 11, theme::textDim, 0);
            } else {
                Rect hint = row(50);
                ui.label(hint, "Этот предмет не двигается и держит падающие: поставьте его как пол, стену или стол. Размер берётся по габаритам модели.", 11.5f, theme::textDim, 0);
            }
            Rect b = row(44);
            if (ui.button(b, "Смотреть с начала", 0, 14)) { playing_ = true; gotoFrame(scene.proj.frameStart); lastSimFrame_ = curFrame(); }
            Rect b2 = row(42);
            if (ui.button(b2, "Выключить физику", 2, 13.5f)) { beginEdit(); ph.enabled = false; refresh(); editStarted_ = false; }
        }
        panelSimExtras(*o);
    }
    contentPhys_ = form_.y - top + 24 * S;
    ui.endScroll();
}


// Ключи «вкл» и «выкл» физики: система работает в окне кадров [начало, конец). Вне окна объект идёт по обычным ключам.
void App::physWindowUI(Object& o, int which) {
    int id = o.id;
    int cf = curFrame();
    auto refresh = [this]() { scene.resetEffects(); scene.evaluate((float)frameF_); scene.simulateTo(curFrame()); };
    auto st = [which](Object& x) -> int& { return which == 0 ? x.phys.start : which == 1 ? x.rag.start : which == 2 ? x.cloth.start : x.sec.start; };
    auto en = [which](Object& x) -> int& { return which == 0 ? x.phys.end : which == 1 ? x.rag.end : which == 2 ? x.cloth.end : x.sec.end; };
    sectionLabel("Ключи: включить и выключить");
    int s0 = st(o), e0 = en(o);
    {
        Rect info = row(34);
        std::string t = "Работает с кадра " + std::to_string(s0) + (e0 > 0 ? " до кадра " + std::to_string(e0) + ", потом объект снова идёт по ключам" : " и до конца сцены");
        ui.label(info, t, 11.5f, theme::text, 0);
    }
    Rect b = row(44);
    if (ui.button(cell(b, 0, 2), "Вкл. на кадре " + std::to_string(cf), 1, 12.5f)) {
        beginEdit(); Object* ob = scene.find(id); if (ob) { st(*ob) = cf; if (en(*ob) > 0 && en(*ob) <= cf) en(*ob) = 0; } refresh(); editStarted_ = false;
    }
    if (ui.button(cell(b, 1, 2), "Выкл. на кадре " + std::to_string(cf), e0 > 0 ? 0 : 2, 12.5f)) {
        beginEdit(); Object* ob = scene.find(id); if (ob && cf > st(*ob)) en(*ob) = cf; refresh(); editStarted_ = false;
    }
    if (e0 > 0) {
        Rect b2 = row(38);
        if (ui.button(b2, "Убрать ключ «выкл» (до конца сцены)", 0, 12.5f)) { beginEdit(); Object* ob = scene.find(id); if (ob) en(*ob) = 0; refresh(); editStarted_ = false; }
        float ev = (float)e0;
        Rect line = row(38);
        auto ap = [this, id, en](float nv) { Object* ob = scene.find(id); if (!ob) return; beginEdit(); en(*ob) = std::max(1, (int)std::lround(nv)); scene.resetEffects(); scene.evaluate((float)frameF_); scene.simulateTo(curFrame()); };
        if (slide(line, "Кадр выключения", ev, 1, (float)std::max(scene.proj.frameEnd, e0), "%.0f", 0.2f, ap)) ap(ev);
    }
}

// Рэгдолл по костям, инерция предмета на кости и ткань: общие переключатели и ползунки.
void App::panelSimExtras(Object& o) {
    int id = o.id;
    int cf = curFrame();
    auto refresh = [this]() { scene.resetEffects(); scene.evaluate((float)frameF_); scene.simulateTo(curFrame()); };
    auto intSlider = [this, id](const std::string& label, int cur, float lo, float hi, std::function<void(Object&, int)> set) {
        float v = (float)cur;
        Rect line = row(38);
        auto ap = [this, id, set, lo, hi](float nv) {
            Object* ob = scene.find(id);
            if (!ob) return;
            beginEdit();
            set(*ob, (int)std::lround(clampf(nv, lo, hi)));
            scene.resetEffects(); scene.evaluate((float)frameF_); scene.simulateTo(curFrame());
        };
        if (slide(line, label, v, lo, hi, "%.0f", 0.2f, ap)) ap(v);
    };

    // ---------- рэгдолл ----------
    sectionLabel("Рэгдолл: тело падает по костям");
    {
        bool rigged = scene.boneCount(o) >= 2;
        if (!rigged) {
            Rect hint = row(44);
            ui.label(hint, "У этой модели нет скелета, рэгдолл недоступен. Для обычных предметов включите физику выше.", 11.5f, theme::textDim, 0);
        } else {
            RagdollProps& rg = o.rag;
            Rect t = row(42);
            bool v = rg.enabled;
            if (ui.toggle(t, "Рэгдолл включён", v)) {
                beginEdit();
                rg.enabled = v;
                if (v) rg.start = std::max(cf, scene.proj.frameStart);
                refresh();
                editStarted_ = false;
            }
            if (rg.enabled) {
                Rect b = row(44);
                if (ui.button(b, "Начать с текущего кадра (" + std::to_string(cf) + ")", 1, 13.5f)) { beginEdit(); rg.start = cf; refresh(); editStarted_ = false; }
                intSlider("Кадр включения", rg.start, 0, 100000, [](Object& x, int n) { x.rag.start = n; });
                physWindowUI(o, 1);
                propSim(o, "Масса тела, кг", [](Object& x) -> float& { return x.rag.mass; }, 5.f, 200.f, "%.0f", 0);
                propSim(o, "Трение", [](Object& x) -> float& { return x.rag.friction; }, 0.f, 1.5f, "%.2f", 0);
                propSim(o, "Упругость", [](Object& x) -> float& { return x.rag.bounce; }, 0.f, 0.8f, "%.2f", 0);
                propSim(o, "Предел сгиба суставов, °", [](Object& x) -> float& { return x.rag.limit; }, 10.f, 150.f, "%.0f", 0);
                propSim(o, "Толщина тела", [](Object& x) -> float& { return x.rag.thick; }, 0.4f, 2.5f, "%.2f", 0);
                Rect tt = row(40);
                bool inh = rg.inherit;
                if (ui.toggle(tt, "Сохранить скорость анимации", inh)) { beginEdit(); rg.inherit = inh; refresh(); editStarted_ = false; }
                propSim(o, "Толчок вперёд (Z), м/с", [](Object& x) -> float& { return x.rag.push.z; }, -20.f, 20.f, "%.1f", 0);
                propSim(o, "Толчок вбок (X), м/с", [](Object& x) -> float& { return x.rag.push.x; }, -20.f, 20.f, "%.1f", 0);
                propSim(o, "Толчок вверх (Y), м/с", [](Object& x) -> float& { return x.rag.push.y; }, -10.f, 20.f, "%.1f", 0);
                Rect hint = row(54);
                ui.label(hint, std::string(scene.ragdollBaked(id) ? "Расчёт готов: " : "Расчёт ещё не готов: ") + "до кадра включения тело идёт по анимации, затем падает и ложится на пол. Ключи костей после этого кадра не действуют.", 11, theme::textDim, 0);
            }
        }
    }

    // ---------- инерция предмета ----------
    sectionLabel("Предмет качается (оружие на спине, сумка)");
    {
        SecondaryProps& sp = o.sec;
        Rect t = row(42);
        bool v = sp.enabled;
        if (ui.toggle(t, "Инерция включена", v)) { beginEdit(); sp.enabled = v; refresh(); editStarted_ = false; }
        if (sp.enabled) {
            physWindowUI(o, 3);
            propSim(o, "Жёсткость крепления", [](Object& x) -> float& { return x.sec.stiffness; }, 4.f, 150.f, "%.0f", 0);
            propSim(o, "Затухание", [](Object& x) -> float& { return x.sec.damping; }, 0.2f, 20.f, "%.1f", 0);
            propSim(o, "Вес (провисание)", [](Object& x) -> float& { return x.sec.gravity; }, 0.f, 2.f, "%.2f", 0);
            propSim(o, "Сила качания", [](Object& x) -> float& { return x.sec.amount; }, 0.f, 3.f, "%.2f", 0);
        }
        Rect hint = row(54);
        ui.label(hint, "Сначала прицепите предмет к кости персонажа (вкладка «Объект» → «Прицепить»). Когда персонаж двигается, предмет запаздывает и качается.", 11, theme::textDim, 0);
    }

    // ---------- ткань ----------
    sectionLabel("Ткань: плащ, юбка, волосы");
    {
        // выбор частей: ткань действует только на отмеченные меши, остальное тело остаётся как есть
        std::vector<int> cand = scene.clothCandidates(o);
        if (!cand.empty()) {
            const Model& mm = *scene.models[o.model].model;
            Rect hl = row(34);
            ui.label(hl, "Части модели с тканью (отметьте нужные):", 12, theme::textDim, 0);
            for (int mi : cand) {
                const MeshData& md = mm.meshes[(size_t)mi];
                std::string nm = md.name;
                if (nm.empty()) for (size_t ni = 0; ni < mm.nodes.size(); ni++) for (int q : mm.nodes[ni].meshes) if (q == mi && !mm.nodes[ni].name.empty()) nm = mm.nodes[ni].name;
                if (nm.empty()) nm = "часть " + std::to_string(mi);
                nm += md.skin >= 0 ? "  · на скелете" : "  · жёсткая";
                Rect tr = row(38);
                bool on = scene.clothMeshOn(o, mi);
                if (ui.toggle(tr, nm, on)) {
                    beginEdit();
                    std::vector<int> sel;
                    for (int c : cand) {
                        bool cur = scene.clothMeshOn(o, c);
                        if (c == mi) cur = !cur;
                        if (cur) sel.push_back(c);
                    }
                    if (sel.empty()) sel.push_back(-1);  // -1: ни одной части
                    o.cloth.meshes = sel;
                    refresh();
                    editStarted_ = false;
                }
            }
            Rect bb = row(38);
            if (ui.button(cell(bb, 0, 2), "Все части", 0, 12.5f)) { beginEdit(); o.cloth.meshes = cand; refresh(); editStarted_ = false; }
            if (ui.button(cell(bb, 1, 2), "Сбросить выбор", 0, 12.5f)) { beginEdit(); o.cloth.meshes.clear(); refresh(); editStarted_ = false; }
        }
    }
    {
        std::string why;
        if (!scene.clothSupported(o, &why)) {
            Rect hint = row(54);
            ui.label(hint, why.empty() ? "Для этой модели ткань недоступна." : why, 11.5f, theme::textDim, 0);
        } else {
            ClothProps& cl = o.cloth;
            Rect t = row(42);
            bool v = cl.enabled;
            if (ui.toggle(t, "Ткань включена", v)) { beginEdit(); cl.enabled = v; refresh(); editStarted_ = false; }
            if (cl.enabled) {
                Rect seg = row(40);
                int k = ui.segmented(seg, {"Закреплён верх", "Закреплён низ"}, cl.pinSide);
                if (k >= 0 && k != cl.pinSide) { beginEdit(); cl.pinSide = k; refresh(); editStarted_ = false; }
                {
                    Rect pr = row(40);
                    struct P { float st, sh, dm; };
                    static const P pre[3] = {{0.55f, 0.04f, 0.04f}, {0.8f, 0.12f, 0.05f}, {1.f, 0.3f, 0.08f}};
                    int cur = -1;
                    for (int i = 0; i < 3; i++)
                        if (std::fabs(cl.stiffness - pre[i].st) < 0.02f && std::fabs(cl.shape - pre[i].sh) < 0.02f) cur = i;
                    int k = ui.segmented(pr, {"Лёгкая", "Обычная", "Плотная"}, cur);
                    if (k >= 0) { beginEdit(); cl.stiffness = pre[k].st; cl.shape = pre[k].sh; cl.damping = pre[k].dm; refresh(); editStarted_ = false; }
                }
                physWindowUI(o, 2);
                {
                    Rect ct = row(42);
                    bool cv = cl.collide;
                    if (ui.toggle(ct, "Не проходит сквозь тело (столкновение)", cv)) { beginEdit(); cl.collide = cv; refresh(); editStarted_ = false; }
                    if (cl.collide) propSim(o, "Зазор до тела (толщина), м", [](Object& x) -> float& { return x.cloth.margin; }, 0.f, 0.05f, "%.3f", 0);
                }
                propSim(o, "Закреплённая доля", [](Object& x) -> float& { return x.cloth.pin; }, 0.f, 0.8f, "%.2f", 0);
                propSim(o, "Жёсткость ткани", [](Object& x) -> float& { return x.cloth.stiffness; }, 0.1f, 1.f, "%.2f", 0);
                propSim(o, "Возврат к форме", [](Object& x) -> float& { return x.cloth.shape; }, 0.f, 1.f, "%.2f", 0);
                propSim(o, "Затухание", [](Object& x) -> float& { return x.cloth.damping; }, 0.f, 0.3f, "%.3f", 0);
                propSim(o, "Гравитация", [](Object& x) -> float& { return x.cloth.gravity; }, 0.f, 2.f, "%.2f", 0);
                propSim(o, "Ветер, м/с", [](Object& x) -> float& { return x.cloth.wind; }, 0.f, 15.f, "%.1f", 0);
                propSim(o, "Направление ветра, °", [](Object& x) -> float& { return x.cloth.windDir; }, 0.f, 360.f, "%.0f", 0);
                Rect hint = row(54);
                ui.label(hint, std::string(scene.clothBaked(id) ? "Расчёт готов. " : "Расчёт ещё не готов. ") + "Ткань считается по кадрам от начала проекта; выше закреплённый край остаётся на месте.", 11, theme::textDim, 0);
            }
        }
    }
}

// ============================================================ панель «Эффекты»
void App::fxColorRow(Object& o) {
    static const char* nm[] = {"Голубой", "Фиолетовый", "Зелёный", "Красный", "Золотой", "Белый", "Оранжевый", "Розовый"};
    static const float col[8][3] = {{0.45f, 0.75f, 1.f}, {0.6f, 0.35f, 1.f}, {0.4f, 1.f, 0.55f}, {1.f, 0.25f, 0.2f}, {1.f, 0.82f, 0.35f}, {1.f, 1.f, 1.f}, {1.f, 0.55f, 0.15f}, {1.f, 0.4f, 0.8f}};
    int cur = -1;
    for (int i = 0; i < 8; i++) if (std::fabs(col[i][0] - o.fxColor[0]) + std::fabs(col[i][1] - o.fxColor[1]) + std::fabs(col[i][2] - o.fxColor[2]) < 0.02f) cur = i;
    int id = o.id;
    Rect b = row(42);
    if (ui.button(b, std::string("Цвет: ") + (cur >= 0 ? nm[cur] : "свой"), 0, 13.5f)) {
        pickList("Цвет эффекта", {nm[0], nm[1], nm[2], nm[3], nm[4], nm[5], nm[6], nm[7]}, [this, id](int k) {
            Object* ob = scene.find(id);
            if (!ob || k < 0 || k > 7) return;
            beginEdit();
            for (int c = 0; c < 3; c++) ob->fxColor[c] = col[k][c];
            scene.resetEffects(); scene.simulateTo(curFrame()); editStarted_ = false;
        });
    }
}

void App::panelFx(const Rect& r) {
    float S = ui.S;
    ScrollState& sc = scrollFx_;
    form_.x = r.x + 12 * S; form_.w = r.w - 24 * S; form_.y = r.y + 4 * S - sc.off;
    float top = r.y - sc.off;
    ui.beginScroll(r, sc, contentFx_);
    Object* o = scene.find(scene.selected);
    {
        Rect b = row(46);
        if (ui.button(b, "Добавить эффект…", 1, 14.5f)) addFxMenu();
    }
    if (!o || o->type != ObjType::Effect) {
        Rect l = row(70);
        ui.label(l, "Выберите эффект в списке «Сцена» или тапом по значку в окне, чтобы настроить его: силу, время, положение.", 12.5f, theme::textDim, 1);
    } else {
        int id = o->id;
        static const char* names[] = {"Огонь", "Дым", "Вспышка выстрела", "Взрыв", "Искры", "Кровь", "Разбитое стекло", "Разрушение", "Молния", "Ударная волна", "Аура", "Росчерк", "Портал", "Облако пыли"};
        sectionLabel(std::string(names[std::min(13, (int)o->fx)]) + " — " + o->name);
        auto resim = [this]() { scene.resetEffects(); scene.simulateTo(curFrame()); };
        if (o->fx == FxKind::Muzzle) {
            Rect seg = row(42);
            int k = ui.segmented(seg, {"Пистолет", "Дробовик", "Автомат"}, o->fxVariant);
            if (k >= 0 && k != o->fxVariant) { beginEdit(); o->fxVariant = k; resim(); editStarted_ = false; }
            propSim(*o, "Яркость вспышки", [](Object& x) -> float& { return x.fxPower; }, 0.3f, 3.f, "%.2f", 0);
            float rate = (float)o->fxRate;
            Rect l2 = row(38);
            auto ap = [this, id](float nv) { Object* ob = scene.find(id); if (!ob) return; beginEdit(); ob->fxRate = std::max(0, (int)std::lround(nv)); scene.resetEffects(); scene.simulateTo(curFrame()); };
            if (slide(l2, "Очередь: каждые N кадров (0 — один выстрел)", rate, 0, 24, "%.0f", 0.05f, ap)) ap(rate);
        } else if (o->fx == FxKind::Explosion) {
            propSim(*o, "Сила взрыва", [](Object& x) -> float& { return x.fxPower; }, 0.3f, 5.f, "%.2f", 0);
            Rect t = row(40);
            bool v = o->fxPush;
            if (ui.toggle(t, "Толкает предметы с физикой", v)) { beginEdit(); o->fxPush = v; scene.evaluate((float)frameF_); resim(); editStarted_ = false; }
            Rect hint = row(40);
            ui.label(hint, "Чем больше сила, тем крупнее огонь, выше столб дыма и дальше летят осколки и предметы.", 11, theme::textDim, 0);
        } else if (o->fx == FxKind::Glass) {
            Rect tb = row(42);
            const Object* tg = scene.find(o->fxTarget);
            std::string tl = tg ? "Стекло: " + tg->name : "Стекло: не выбрано (условная панель)";
            if (ui.button(tb, tl, 0, 13)) {
                std::vector<std::string> names2{"Не выбрано (условная панель)"};
                std::vector<int> ids{-1};
                for (auto& q : scene.objects) if (q->glass) { names2.push_back(q->name); ids.push_back(q->id); }
                pickList("Какое стекло разбить", names2, [this, id, ids](int k) {
                    Object* ob = scene.find(id);
                    if (!ob || k < 0 || k >= (int)ids.size()) return;
                    beginEdit(); ob->fxTarget = ids[k]; scene.resetEffects(); scene.simulateTo(curFrame()); editStarted_ = false;
                });
            }
            propSim(*o, "Сила удара", [](Object& x) -> float& { return x.fxPower; }, 0.2f, 4.f, "%.2f", 0);
            Rect hint = row(60);
            ui.label(hint, "Точка удара — положение эффекта, направление удара — ось Z (синяя). Чем сильнее удар, тем дальше летят осколки. Размер — крупность осколков: меньше значение — больше мелких.", 11, theme::textDim, 0);
        } else if (o->fx == FxKind::Break) {
            Rect tb = row(42);
            const Object* tg = scene.find(o->fxTarget);
            if (ui.button(tb, tg ? "Что ломаем: " + tg->name : "Что ломаем: не выбрано", 0, 13)) {
                std::vector<std::string> names2;
                std::vector<int> ids;
                for (auto& q : scene.objects) if (q->type == ObjType::Model && !q->glass) { names2.push_back(q->name); ids.push_back(q->id); }
                if (ids.empty()) toast("В сцене нет моделей");
                else pickList("Какой предмет разрушить", names2, [this, id, ids](int k) {
                    Object* ob = scene.find(id);
                    if (!ob || k < 0 || k >= (int)ids.size()) return;
                    beginEdit(); ob->fxTarget = ids[k]; scene.resetEffects(); scene.simulateTo(curFrame()); editStarted_ = false;
                });
            }
            Rect fb = row(46);
            if (ui.button(fb, "Найти кадр удара автоматически", 1, 13.5f)) {
                int fr = 0; Vec3 wh, dr; float sp = 0;
                if (!tg) toast("Сначала выберите предмет");
                else if (scene.findImpactFrame(tg->id, fr, &wh, &dr, &sp)) {
                    scene.pushUndo();
                    o->fxStart = fr; o->fxEnd = std::max(o->fxEnd, fr + 12);
                    o->fxPower = clampf(sp / 6.f, 0.3f, 3.5f);
                    Vec3 z = normalize(dr), x = cross(Vec3(0, 1, 0), z);
                    if (length(x) < 1e-3f) x = Vec3(1, 0, 0);
                    x = normalize(x);
                    Vec3 y = cross(z, x);
                    Mat4 W;
                    W.m[0] = x.x; W.m[1] = x.y; W.m[2] = x.z; W.m[4] = y.x; W.m[5] = y.y; W.m[6] = y.z; W.m[8] = z.x; W.m[9] = z.y; W.m[10] = z.z;
                    W.m[12] = wh.x; W.m[13] = wh.y; W.m[14] = wh.z;
                    scene.setWorld(id, W);
                    scene.resetEffects(); scene.simulateTo(curFrame());
                    autoSaveDirty_ = true;
                    char b[96]; std::snprintf(b, sizeof b, "Удар на кадре %d, скорость %.1f м/с", fr, sp);
                    toast(b);
                } else toast("Удара не найдено: предмет не падает и в него ничего не врезается");
            }
            {
                float cnt = (float)o->fxCount;
                Rect l2 = row(38);
                auto ap = [this, id](float nv) { Object* ob = scene.find(id); if (!ob) return; beginEdit(); ob->fxCount = std::max(2, std::min(400, (int)std::lround(nv))); scene.resetEffects(); scene.simulateTo(curFrame()); };
                if (slide(l2, "Число кусков", cnt, 2, 150, "%.0f", 0.1f, ap)) ap(cnt);
            }
            propSim(*o, "Сила удара", [](Object& x) -> float& { return x.fxPower; }, 0.2f, 4.f, "%.2f", 0);
            propSim(*o, "У удара куски мельче", [](Object& x) -> float& { return x.fxFocus; }, 0.f, 1.f, "%.2f", 0);
            propSim(*o, "Упругость кусков", [](Object& x) -> float& { return x.fxBounce; }, 0.f, 0.8f, "%.2f", 0);
            propSim(*o, "Трение кусков", [](Object& x) -> float& { return x.fxFriction; }, 0.f, 1.2f, "%.2f", 0);
            Rect hint = row(78);
            ui.label(hint, "На кадре начала предмет раскалывается на куски по текущей позе и цвету модели; куски падают по физике и лежат на полу. Точка удара — положение эффекта, направление — ось Z (синяя). Куски — оболочки без заполнения; друг с другом не сталкиваются, только с полом.", 11, theme::textDim, 0);
        } else if (o->fx == FxKind::Lightning) {
            Rect seg = row(42);
            int k = ui.segmented(seg, {"С неба в точку", "Дуга по оси Z"}, o->fxVariant);
            if (k >= 0 && k != o->fxVariant) { beginEdit(); o->fxVariant = k; resim(); editStarted_ = false; }
            propSim(*o, "Яркость и толщина", [](Object& x) -> float& { return x.fxPower; }, 0.3f, 3.5f, "%.2f", 0);
            float rate = (float)o->fxRate;
            Rect l2 = row(38);
            auto ap = [this, id](float nv) { Object* ob = scene.find(id); if (!ob) return; beginEdit(); ob->fxRate = std::max(0, (int)std::lround(nv)); scene.resetEffects(); scene.simulateTo(curFrame()); };
            if (slide(l2, "Повтор: каждые N кадров (0 — один удар)", rate, 0, 24, "%.0f", 0.05f, ap)) ap(rate);
            fxColorRow(*o);
        } else if (o->fx == FxKind::Shockwave) {
            propSim(*o, "Сила волны", [](Object& x) -> float& { return x.fxPower; }, 0.3f, 4.f, "%.2f", 0);
            fxColorRow(*o);
        } else if (o->fx == FxKind::Aura) {
            Rect seg = row(42);
            int k = ui.segmented(seg, {"Аура", "Исцеление", "Заряд"}, o->fxVariant);
            if (k >= 0 && k != o->fxVariant) { beginEdit(); o->fxVariant = k; resim(); editStarted_ = false; }
            fxColorRow(*o);
        } else if (o->fx == FxKind::Slash) {
            Rect seg = row(42);
            int k = ui.segmented(seg, {"Горизонталь", "Вертикаль", "Наискось"}, o->fxVariant);
            if (k >= 0 && k != o->fxVariant) { beginEdit(); o->fxVariant = k; resim(); editStarted_ = false; }
            fxColorRow(*o);
            Rect hint = row(40);
            ui.label(hint, "Дуга замаха рисуется за 5 кадров от кадра начала вокруг точки эффекта; ось X — начало дуги, ось Z — куда уходит удар.", 11, theme::textDim, 0);
        } else if (o->fx == FxKind::Portal) {
            fxColorRow(*o);
            Rect hint = row(40);
            ui.label(hint, "Кольцо стоит в плоскости осей X и Y эффекта; поверните эффект, чтобы повернуть портал.", 11, theme::textDim, 0);
        } else if (o->fx == FxKind::Dust) {
            propSim(*o, "Сила облака", [](Object& x) -> float& { return x.fxPower; }, 0.3f, 4.f, "%.2f", 0);
        } else if (o->fx == FxKind::Blood) {
            Rect seg = row(42);
            int k = ui.segmented(seg, {"Брызги", "Течёт"}, o->fxVariant);
            if (k >= 0 && k != o->fxVariant) { beginEdit(); o->fxVariant = k; resim(); editStarted_ = false; }
            propSim(*o, "Сила (давление)", [](Object& x) -> float& { return x.fxPower; }, 0.3f, 3.f, "%.2f", 0);
            Rect hint = row(40);
            ui.label(hint, "Капли падают по физике и оставляют пятна на полу. Направление — вдоль оси Z эффекта.", 11, theme::textDim, 0);
        }
        if (o->fx == FxKind::Blood || o->fx == FxKind::Sparks || o->fx == FxKind::Muzzle) {
            sectionLabel("Точное место на модели");
            Rect pb = row(46);
            if (ui.button(pb, placeFx_ == id ? "Коснитесь тела модели… (отмена)" : "Поставить на модель касанием", placeFx_ == id ? 1 : 0, 13)) {
                if (placeFx_ == id) placeFx_ = -1;
                else {
                    bool anyModel = false;
                    for (auto& q : scene.objects) if (q->type == ObjType::Model && q->visibleNow) anyModel = true;
                    if (!anyModel) toast("Нет моделей, на которые можно поставить");
                    else { placeFx_ = id; toast("Коснитесь того места на модели, куда нужен эффект"); }
                }
            }
            Rect ft = row(40);
            bool fl = placeFollow_;
            if (ui.toggle(ft, "Следует за костью (рана двигается с телом)", fl)) placeFollow_ = fl;
            Rect hint = row(48);
            ui.label(hint, "Точка берётся с поверхности сетки в текущей позе, направление — по нормали наружу (как струя из раны). Потом можно подвинуть эффект гизмо или изменить кадр начала.", 11, theme::textDim, 0);
        }
        if (o->fx != FxKind::Break) propSim(*o, "Размер", [](Object& x) -> float& { return x.fxScale; }, 0.1f, 6.f, "%.2f", 0);
        sectionLabel("Время");
        {
            float st = (float)o->fxStart, en = (float)o->fxEnd;
            Rect line = row(38);
            auto aS = [this, id](float nv) { Object* ob = scene.find(id); if (!ob) return; beginEdit(); ob->fxStart = std::max(0, std::min((int)std::lround(nv), ob->fxEnd - 1)); scene.resetEffects(); scene.simulateTo(curFrame()); };
            auto aE = [this, id](float nv) { Object* ob = scene.find(id); if (!ob) return; beginEdit(); ob->fxEnd = std::max(ob->fxStart + 1, (int)std::lround(nv)); scene.resetEffects(); scene.simulateTo(curFrame()); };
            if (slide(cell(line, 0, 2), "Начало, кадр", st, 0, 0, "%.0f", 0.15f, aS)) aS(st);
            if (slide(cell(line, 1, 2), "Конец, кадр", en, 0, 0, "%.0f", 0.15f, aE)) aE(en);
            Rect b = row(42);
            if (ui.button(cell(b, 0, 2), "Начать здесь", 0, 13)) { beginEdit(); int len = o->fxEnd - o->fxStart; o->fxStart = curFrame(); o->fxEnd = o->fxStart + std::max(1, len); resim(); editStarted_ = false; }
            if (ui.button(cell(b, 1, 2), "Смотреть", 1, 13)) { playing_ = true; gotoFrame(std::max(scene.proj.frameStart, o->fxStart - 6)); scene.resetEffects(); lastSimFrame_ = curFrame(); }
            Rect hint = row(34);
            ui.label(hint, "Оранжевую полосу в таймлайне можно тянуть: за края — длительность, за середину — сдвиг.", 11, theme::textDim, 0);
        }
        sectionLabel("Положение");
        {
            Rect b = row(42);
            if (ui.button(cell(b, 0, 2), "В центр вида", 0, 13)) {
                scene.pushUndo();
                Vec3 t, rr, ss;
                scene.localTRS(*o, t, rr, ss);
                t.x = target_.x; t.z = target_.z;
                scene.setLocal(id, t, rr, ss);
                resim();
            }
            if (ui.button(cell(b, 1, 2), "Прицепить…", 0, 13)) tab_ = Tab::Object;
            Rect hint = row(50);
            ui.label(hint, "Двигайте эффект гизмо в окне. Чтобы он следовал за оружием или рукой — «Прицепить»; чтобы лететь самому — ключи положения на таймлайне.", 11, theme::textDim, 0);
        }
    }
    contentFx_ = form_.y - top + 24 * S;
    ui.endScroll();
}

}  // namespace eng
