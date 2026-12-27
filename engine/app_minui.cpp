// Минималистичный интерфейс (Update10): пилюля объекта со списком сцены и сеткой «+», компактный таймлайн с блоком анимации.
// Старые панели и полный таймлайн остаются: их открывают кнопки нижней полосы, «Ещё» и стрелка у таймлайна.
#include <cstdlib>
#include "app.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>

namespace eng {

Icon typeIcon(const Object& o);

// имя меша: своё, иначе имя узла, иначе «Меш N»
std::string App::meshLabelOf(const Object& o, int mi) const {
    if (o.model < 0 || o.model >= (int)scene.models.size() || !scene.models[o.model].model) return "Меш " + std::to_string(mi + 1);
    const Model& mm = *scene.models[o.model].model;
    if (mi < 0 || mi >= (int)mm.meshes.size()) return "Меш " + std::to_string(mi + 1);
    if (!mm.meshes[(size_t)mi].name.empty()) return mm.meshes[(size_t)mi].name;
    for (auto& nd : mm.nodes) for (int q : nd.meshes) if (q == mi && !nd.name.empty()) return nd.name;
    return "Меш " + std::to_string(mi + 1);
}

// ============================================================ пилюля объекта, список сцены, сетка «+»
void App::drawObjectPill() {
    Gfx& g = ui.g;
    float S = ui.S;
    float m = 8 * S, bs = (land_ ? 40 : 44) * S;
    float y = rVP_.y + m + bs + 8 * S;
    float ph = 40 * S;
    Object* sel = scene.find(scene.selected);
    float pw = std::min(rVP_.w * 0.5f, 210.f * S);
    Rect arrow(rVP_.r() - m - ph, y, ph, ph);
    Rect pill(arrow.x - 6 * S - pw, y, pw, ph);
    Rect plus(pill.x - 6 * S - ph, y, ph, ph);
    if (ui.record) { ui.rects.emplace("pill", pill); ui.rects.emplace("pill:expand", arrow); ui.rects.emplace("pill:add", plus); }

    auto back = [&](const Rect& r, bool act) {
        g.rect(r, act ? theme::accent.alpha(0.30f) : theme::overlay, 12 * S);
        g.stroke(r, act ? theme::accent : theme::line, 12 * S, 1.f * S);
    };
    back(plus, addGridOpen_);
    if (ui.iconBtn(plus, Icon::Plus, false, nullptr, false)) { addGridOpen_ = !addGridOpen_; if (addGridOpen_) { objPanelOpen_ = false; moreOpen_ = false; } }
    back(pill, false);
    {
        Rect eye(pill.r() - 38 * S, pill.y + 2 * S, 36 * S, ph - 4 * S);
        Rect body(pill.x, pill.y, pill.w - (sel ? 38 * S : 0.f), ph);
        std::string nm = sel ? sel->name : (scene.objects.empty() ? "Сцена пуста" : "Объект не выбран");
        if (sel && sel->type == ObjType::Model && sel->model >= 0 && sel->model < (int)scene.models.size() && scene.models[sel->model].model) {   // выбрана часть тела: её имя в пилюле
            const Model& pm = *scene.models[sel->model].model;
            if (selBone_ >= 0 && selBone_ < (int)pm.nodes.size()) nm = sel->name + " > " + (pm.nodes[(size_t)selBone_].name.empty() ? "кость " + std::to_string(selBone_) : pm.nodes[(size_t)selBone_].name);
            else if (selMesh_ >= 0 && selMesh_ < (int)pm.meshes.size()) nm = sel->name + " > " + meshLabelOf(*sel, selMesh_);
        }
        float tx = body.x + 12 * S;
        if (sel) { g.icon(typeIcon(*sel), Rect(body.x + 8 * S, body.cy() - 11 * S, 22 * S, 22 * S), theme::text); tx = body.x + 38 * S; }
        float fs = 14 * S;
        g.text(g.fit(nm, fs, body.r() - tx - 4 * S), tx, body.cy() + fs * 0.36f, fs, sel ? theme::text : theme::textDim);
        if (sel) {
            int sid = sel->id;
            std::string nmc = sel->name;
            if (ui.button(body, "", 3, 14)) editText("Имя объекта", nmc, [this, sid](const std::string& s) { scene.pushUndo(); scene.rename(sid, s); });
            Col dim = theme::textDim;
            if (ui.record) ui.rects.emplace("pill:eye", eye);
            if (ui.iconBtn(eye, sel->visible ? Icon::Eye : Icon::EyeOff, false, sel->visible ? nullptr : &dim, false)) { scene.pushUndo(); sel->visible = !sel->visible; scene.evaluate(frameF_); }
        }
    }
    back(arrow, objPanelOpen_);
    if (ui.iconBtn(arrow, objPanelOpen_ ? Icon::ChevDown : Icon::ChevRight, false, nullptr, false)) { objPanelOpen_ = !objPanelOpen_; if (objPanelOpen_) { addGridOpen_ = false; moreOpen_ = false; } }

    // ---- иерархия сцены ----
    if (!objPanelOpen_) { dndActive_ = false; dndHoldId_ = -1; }
    if (objPanelOpen_) {
        float hw = std::min(rVP_.w * 0.45f, 270.f * S);
        float top = pill.b() + 6 * S;
        float rowH = 34 * S, addH = 44 * S;
        const int cf = curFrame();
        auto parentOf = [&](Object* o) -> int {
            const ParentKey* pk = scene.activeParent(*o, (float)cf);
            return pk && scene.find(pk->parent) ? pk->parent : -1;
        };
        // строки: объект, под выбранной моделью - её меши и ветка скелета; при перетаскивании под целью - её кости
        struct HRow { int kind; Object* o; int depth; int idx; };   // kind: 0 объект, 1 меш, 2 скелет, 3 кость
        std::vector<HRow> rows;
        {
            std::vector<Object*> all;
            for (auto& op : scene.objects) all.push_back(op.get());
            std::vector<char> used(all.size(), 0);
            std::vector<std::pair<Object*, int>> order;
            std::function<void(int, int, int)> walk = [&](int pid, int depth, int guard) {
                if (guard > 12) return;
                for (size_t i = 0; i < all.size(); i++) {
                    if (used[i] || parentOf(all[i]) != pid) continue;
                    used[i] = 1;
                    order.push_back({all[i], depth});
                    walk(all[i]->id, depth + 1, guard + 1);
                }
            };
            walk(-1, 0, 0);
            for (size_t i = 0; i < all.size(); i++) if (!used[i]) order.push_back({all[i], 0});  // защита от циклов
            for (auto& po : order) {
                Object* o = po.first;
                rows.push_back({0, o, po.second, -1});
                if (o->type != ObjType::Model || o->model < 0 || o->model >= (int)scene.models.size() || !scene.models[o->model].model) continue;
                const Model& m = *scene.models[o->model].model;
                std::vector<int> bones = scene.boneNodes(*o);
                if (hierOpenNow(o->id)) {   // меши и ветка скелета: у выбранного раскрыты сами, у остальных - по «>»
                    std::vector<char> seenMesh(m.meshes.size(), 0);
                    if (m.meshes.size() > 1 || !bones.empty())
                        for (size_t ni = 0; ni < m.nodes.size(); ni++)
                            for (int mi : m.nodes[ni].meshes)
                                if (mi >= 0 && mi < (int)m.meshes.size() && !seenMesh[(size_t)mi]) { seenMesh[(size_t)mi] = 1; rows.push_back({1, o, po.second + 1, mi}); }
                    if (!bones.empty()) rows.push_back({2, o, po.second + 1, (int)bones.size()});
                }
                if (dndActive_ && dndExpand_ == o->id) for (int n : bones) rows.push_back({3, o, po.second + 1, n});
            }
        }
        float contentH = rows.size() * rowH + 4 * S;
        float avail = rVP_.b() - top - 8 * S - addH - 8 * S;
        float listH = std::max(rowH, std::min(contentH, avail));
        Rect hp(rVP_.r() - m - hw, top, hw, listH + addH + 14 * S);
        g.rect(hp, theme::popup.alpha(0.9f), 16 * S);
        g.stroke(hp, theme::line, 16 * S, 1.f * S);
        ui.zone(hp);
        if (ui.record) ui.rects.emplace("hier", hp);
        Rect view(hp.x + 4 * S, hp.y + 6 * S, hp.w - 8 * S, listH);
        ui.beginScroll(view, scrollHier_, contentH);
        int pickId = -1, pickMeshIdx = -1;
        std::vector<Rect> rowR(rows.size());
        auto meshLabel = [&](const Object& o, int mi) {
            const Model& mm = *scene.models[o.model].model;
            if (!mm.meshes[(size_t)mi].name.empty()) return mm.meshes[(size_t)mi].name;
            for (auto& nd : mm.nodes) for (int q : nd.meshes) if (q == mi && !nd.name.empty()) return nd.name;
            return std::string("Меш ") + std::to_string(mi + 1);
        };
        auto triIcon = [&](const Rect& r, const Col& c) {   // значок меша: контур треугольника
            float x0 = r.x + 3 * S, x1 = r.r() - 3 * S, y0 = r.y + 3 * S, y1 = r.b() - 3 * S, xm = r.cx();
            g.line(xm, y0, x1, y1, 1.5f * S, c); g.line(x1, y1, x0, y1, 1.5f * S, c); g.line(x0, y1, xm, y0, 1.5f * S, c);
        };
        for (size_t i = 0; i < rows.size(); i++) {
            Object& o = *rows[i].o;
            Rect rr(view.x, view.y + i * rowH - scrollHier_.off, view.w, rowH);
            rowR[i] = rr;
            if (rr.b() < view.y || rr.y > view.b()) continue;
            const int kind = rows[i].kind;
            float ind = std::min(rows[i].depth, 4) * 14 * S;
            float fs = 13.f * S;
            Col dim = theme::textDim;
            if (kind == 0) {
                bool selected = scene.isSel(o.id);
                bool tap = false;
                const bool att = parentOf(&o) >= 0;
                Rect body(rr.x, rr.y, rr.w - (att ? 76 : 38) * S, rr.h);
                ui.listRow(body, selected, &tap);
                if (ui.record) ui.rects.emplace("hier:" + o.name, rr);
                Col ic = o.visible ? theme::text : theme::textDim;
                if (dndActive_ && dndId_ == o.id) ic = theme::textDim;
                float shift = 0.f;
                const bool hasKids = o.type == ObjType::Model && o.model >= 0 && o.model < (int)scene.models.size() && scene.models[o.model].model &&
                                     (scene.models[o.model].model->meshes.size() > 1 || !scene.boneNodes(o).empty());
                if (hasKids) {   // «>»: раскрыть вложенные меши и скелет
                    const bool opened = hierOpenNow(o.id);
                    Rect cr(rr.x + 2 * S + ind, rr.y + 2 * S, 26 * S, rr.h - 4 * S);
                    if (ui.record) ui.rects.emplace("hier:chev:" + o.name, cr);
                    if (ui.iconBtn(cr, opened ? Icon::ChevDown : Icon::ChevRight, false, nullptr, false)) {
                        if (opened) { hierOpen_.erase(o.id); hierClosed_.insert(o.id); }
                        else { hierClosed_.erase(o.id); hierOpen_.insert(o.id); }
                        tap = false;
                    }
                    shift = 20 * S;
                }
                g.icon(typeIcon(o), Rect(rr.x + 8 * S + ind + shift, rr.cy() - 10 * S, 20 * S, 20 * S), selected ? theme::accent2 : ic);
                float tx = rr.x + 36 * S + ind + shift;
                g.text(g.fit(o.name, fs, body.r() - tx - 4 * S), tx, rr.cy() + fs * 0.36f, fs, ic);
                Rect eye(rr.r() - 36 * S, rr.y + 1 * S, 34 * S, rr.h - 2 * S);
                if (att) {
                    Rect unl(eye.x - 36 * S, eye.y, 34 * S, eye.h);
                    if (ui.record) ui.rects.emplace("hier:unlink:" + o.name, unl);
                    if (ui.iconBtn(unl, Icon::Unlink, false, nullptr, false)) {
                        scene.pushUndo();
                        scene.detach(o.id, cf);
                        scene.evaluate(frameF_);
                        toast("Отцеплено");
                    }
                }
                if (ui.iconBtn(eye, o.visible ? Icon::Eye : Icon::EyeOff, false, o.visible ? nullptr : &dim, false)) { scene.pushUndo(); o.visible = !o.visible; scene.evaluate(frameF_); }
                if (tap) pickId = o.id;
                // долгое нажатие (~0.25 с) на строке: строка «отрывается» и её можно бросить на другого персонажа
                if (!dndActive_ && !ui.blocked && ui.pointerDown() && !ui.moved() && body.has(ui.downX(), ui.downY()) && view.has(ui.downX(), ui.downY())) {
                    if (dndHoldId_ != o.id) { dndHoldId_ = o.id; dndT0_ = now_; }
                    else if (now_ - dndT0_ >= 0.25) {
                        dndActive_ = true; dndId_ = o.id; dndHover_ = -1; dndBone_ = -1; dndExpand_ = -1;
                        ui.takeOwner(ui.newId());
                    }
                }
            } else if (kind == 1) {
                bool hidden = o.meshHidden(rows[i].idx);
                Rect body(rr.x, rr.y, rr.w - 38 * S, rr.h);
                bool tap = false;
                ui.listRow(body, false, &tap);
                std::string lab = meshLabel(o, rows[i].idx);
                if (ui.record) ui.rects.emplace("hier:mesh:" + lab, rr);
                Col ic = hidden ? theme::textDim : theme::text;
                triIcon(Rect(rr.x + 8 * S + ind, rr.cy() - 8 * S, 16 * S, 16 * S), ic);
                float tx = rr.x + 32 * S + ind;
                g.text(g.fit(lab, fs, body.r() - tx - 4 * S), tx, rr.cy() + fs * 0.36f, fs, ic);
                Rect eye(rr.r() - 36 * S, rr.y + 1 * S, 34 * S, rr.h - 2 * S);
                if (ui.record) ui.rects.emplace("hier:meshEye:" + lab, eye);
                if (ui.iconBtn(eye, hidden ? Icon::EyeOff : Icon::Eye, false, hidden ? &dim : nullptr, false)) {
                    scene.pushUndo();
                    auto& hm = o.hideMesh;
                    if (hidden) hm.erase(std::remove(hm.begin(), hm.end(), rows[i].idx), hm.end()); else hm.push_back(rows[i].idx);
                }
                if (tap) { pickId = o.id; pickMeshIdx = rows[i].idx; }
            } else if (kind == 2) {
                Rect body(rr.x, rr.y, rr.w, rr.h);
                bool tap = false;
                ui.listRow(body, false, &tap);
                if (ui.record) ui.rects.emplace("hier:skeleton:" + o.name, rr);
                g.icon(Icon::Bone, Rect(rr.x + 8 * S + ind, rr.cy() - 9 * S, 18 * S, 18 * S), theme::accent2);
                g.text("Скелет: " + std::to_string(rows[i].idx), rr.x + 32 * S + ind, rr.cy() + fs * 0.36f, fs, theme::text);
                if (tap) { scene.selected = o.id; scene.multi.clear(); goTo(Tab::Bones); }
            } else {
                const Model& mm = *scene.models[o.model].model;
                bool hot = dndActive_ && dndBone_ == rows[i].idx && dndHover_ == o.id;
                g.rect(rr, hot ? Col::hex(0xE87D0D).alpha(0.35f) : theme::panel2, 8 * S);
                if (ui.record) ui.rects.emplace("hier:bone:" + std::to_string(rows[i].idx), rr);
                int d = 0;
                for (int p = mm.nodes[(size_t)rows[i].idx].parent; p >= 0 && d < 6; p = mm.nodes[(size_t)p].parent) d++;
                g.icon(Icon::Bone, Rect(rr.x + 8 * S + ind + d * 8 * S, rr.cy() - 8 * S, 16 * S, 16 * S), theme::accent2);
                std::string bn = mm.nodes[(size_t)rows[i].idx].name.empty() ? "кость " + std::to_string(rows[i].idx) : mm.nodes[(size_t)rows[i].idx].name;
                float tx = rr.x + 30 * S + ind + d * 8 * S;
                g.text(g.fit(bn, fs, rr.r() - tx - 4 * S), tx, rr.cy() + fs * 0.36f, fs, theme::text);
            }
        }
        ui.endScroll();
        if (!ui.pointerDown()) dndHoldId_ = -1;
        // перетаскивание: цель подсвечивается оранжевой рамкой, через 0.3 с над ней раскрываются кости
        if (dndActive_) {
            int hov = -1, hovBone = -1;
            if (view.has(ui.px(), ui.py()))
                for (size_t i = 0; i < rows.size(); i++)
                    if (rowR[i].has(ui.px(), ui.py())) {
                        int k = rows[i].kind;
                        Object* t = rows[i].o;
                        if ((k == 0 || k == 3) && t->id != dndId_ && !scene.wouldCycle(dndId_, t->id)) { hov = t->id; if (k == 3) hovBone = rows[i].idx; }
                        break;
                    }
            if (hov != dndHover_) { dndHover_ = hov; dndHoverT0_ = now_; if (hov != dndExpand_) dndExpand_ = -1; }
            dndBone_ = hovBone;
            if (hov >= 0 && dndExpand_ != hov && now_ - dndHoverT0_ >= 0.3) dndExpand_ = hov;
            if (dndHover_ >= 0)
                for (size_t i = 0; i < rows.size(); i++)
                    if (rows[i].kind == 0 && rows[i].o->id == dndHover_ && rowR[i].b() > view.y && rowR[i].y < view.b())
                        g.stroke(rowR[i], Col::hex(0xE87D0D), 8 * S, 2.f * S);
            if (ui.pointerDown()) {
                Object* dr = scene.find(dndId_);
                Rect gh(ui.px() - 80 * S, ui.py() - 40 * S, 160 * S, 34 * S);
                g.rect(gh, theme::popup.alpha(0.96f), 10 * S);
                g.stroke(gh, theme::accent, 10 * S, 1.5f * S);
                if (dr) { g.icon(typeIcon(*dr), Rect(gh.x + 8 * S, gh.cy() - 9 * S, 18 * S, 18 * S), theme::text); g.text(g.fit(dr->name, 13.f * S, gh.w - 40 * S), gh.x + 32 * S, gh.cy() + 13.f * S * 0.36f, 13.f * S, theme::text); }
            } else {
                // палец отпущен: прицепить с сохранением мирового положения (смещение = inverse(мир родителя) * мир предмета)
                if (dndHover_ >= 0 && scene.find(dndId_) && scene.find(dndHover_)) {
                    std::string cn = scene.find(dndId_)->name, tn = scene.find(dndHover_)->name;
                    beginEdit();
                    if (scene.attach(dndId_, dndHover_, dndBone_, cf, false, scene.proj.frameStart)) toast("Прицеплено: " + cn + " → " + tn);
                    editStarted_ = false;
                    pickId = -1;
                }
                dndActive_ = false; dndId_ = -1; dndHover_ = -1; dndBone_ = -1; dndExpand_ = -1; dndHoldId_ = -1;
            }
        }
        if (pickId >= 0) {
            if (multiMode_) toggleSelect(pickId);
            else {
                scene.selected = pickId; scene.multi.clear();
                selMeshObj_ = pickId; selMesh_ = pickMeshIdx; if (pickMeshIdx >= 0) selBone_ = -1;   // строка меша выбирает именно меш
            }
        }
        Rect ab(hp.x + 8 * S, hp.b() - addH - 4 * S, hp.w - 16 * S, addH);
        if (ui.button(ab, "+ Добавить объект", 0, 13.5f)) { objPanelOpen_ = false; addGridOpen_ = true; }
        if (ui.pressedNow() && !hp.has(ui.px(), ui.py()) && !pill.has(ui.px(), ui.py()) && !arrow.has(ui.px(), ui.py()) && !plus.has(ui.px(), ui.py())) objPanelOpen_ = false;
    }

    // ---- сетка «+» ----
    if (addGridOpen_) {
        struct Cell { const char* name; Icon icon; int item; };  // item: >= 0 - addItem, -1 эффекты, -2 библиотека
        static const Cell cells[8] = {
            {"Куб", Icon::Cube, 1}, {"Сфера", Icon::Sphere, 2}, {"Свет", Icon::Bulb, 6}, {"Камера", Icon::Camera, 8},
            {"Текст", Icon::Text, 24}, {"Импорт", Icon::Import, 0}, {"Эффект", Icon::Flame, -1}, {"Ещё…", Icon::Layers, -2},
        };
        float cw = std::min(70.f * S, (rVP_.w - 32 * S) / 4), ch = 66 * S;
        Rect gr(rVP_.r() - m - (cw * 4 + 16 * S), pill.b() + 6 * S, cw * 4 + 16 * S, ch * 2 + 16 * S);
        g.rect(gr, theme::popup.alpha(0.92f), 16 * S);
        g.stroke(gr, theme::line, 16 * S, 1.f * S);
        ui.zone(gr);
        if (ui.record) ui.rects.emplace("addgrid", gr);
        int pick = -99;
        for (int i = 0; i < 8; i++) {
            Rect r(gr.x + 8 * S + (i % 4) * cw, gr.y + 8 * S + (i / 4) * ch, cw, ch);
            if (ui.record) ui.rects.emplace(std::string("add:") + cells[i].name, r);
            if (ui.iconLabelBtn(r, cells[i].icon, cells[i].name, false, 11.f)) pick = cells[i].item;
        }
        if (ui.pressedNow() && !gr.has(ui.px(), ui.py()) && !plus.has(ui.px(), ui.py())) addGridOpen_ = false;
        if (pick != -99) {
            addGridOpen_ = false;
            if (pick >= 0) addItem(pick);
            else if (pick == -1) addFxMenu();
            else openAddMenu();
        }
    }
}

// ============================================================ компактный таймлайн с блоком анимации
void App::drawTlCollapse() {
    float S = ui.S;
    Rect h(rTL_.r() - 52 * S, rTL_.y - 13 * S, 44 * S, 26 * S);
    ui.g.rect(h, theme::overlay, 13 * S);
    ui.g.stroke(h, theme::line, 13 * S, 1.f * S);
    if (ui.record) ui.rects.emplace("tl:collapse", h);
    if (ui.iconBtn(h, Icon::ChevDown, false, nullptr, false)) tlFull_ = false;
}

namespace {
// кадры ключей объекта: положение тела и позы костей
// bone >= 0: только ключи этой кости; -1: сумма ключей тела и всех костей (один ромб на кадр)
// mesh >= 0: только ключи этого меша (движение меша)
std::vector<int> keyFrames(const Object& o, int bone = -1, int mesh = -1) {
    std::vector<int> f;
    if (mesh >= 0) {
        for (auto& x : o.meshXf) if (x.mesh == mesh) for (auto& k : x.keys) f.push_back(k.frame);
        std::sort(f.begin(), f.end());
        f.erase(std::unique(f.begin(), f.end()), f.end());
        return f;
    }
    if (bone < 0) for (auto& k : o.keys) f.push_back(k.frame);
    for (auto& tr : o.boneTracks) if (bone < 0 || tr.node == bone) for (auto& k : tr.keys) f.push_back(k.frame);
    if (bone < 0) for (auto& k : o.parents) if (k.parent >= 0) f.push_back(k.frame);   // ключи предмета на кости
    if (bone < 0) for (auto& x : o.meshXf) for (auto& k : x.keys) f.push_back(k.frame);   // движение мешей
    std::sort(f.begin(), f.end());
    f.erase(std::unique(f.begin(), f.end()), f.end());
    return f;
}

// границы блока: у эффекта - его полоса, у остальных - от первого до последнего ключа
bool clipSpan(const Object& o, int& s, int& e, int bone = -1) {
    if (o.type == ObjType::Effect) { s = o.fxStart; e = o.fxEnd; return true; }
    auto f = keyFrames(o, bone);
    if (f.empty()) return false;
    s = f.front(); e = f.back();
    return true;
}

template <class K>
void remapKeys(std::vector<K>& dst, const std::vector<K>& src, const std::function<int(int)>& m) {
    dst = src;
    for (auto& k : dst) k.frame = m(k.frame);
    std::stable_sort(dst.begin(), dst.end(), [](const K& a, const K& b) { return a.frame < b.frame; });
    // при совпадении кадров остаётся последний ключ
    std::vector<K> out;
    for (auto& k : dst) { if (!out.empty() && out.back().frame == k.frame) out.back() = k; else out.push_back(k); }
    dst.swap(out);
}

// bone >= 0: сдвигается только дорожка этой кости, остальное остаётся как было
void remapObject(Object& o, const std::vector<TKey>& keys0, const std::vector<BoneTrack>& tr0, const std::function<int(int)>& m, int bone = -1,
                 const std::vector<ParentKey>* par0 = nullptr, const std::vector<MeshXf>* mx0 = nullptr) {
    if (mx0 && bone < 0) {
        o.meshXf = *mx0;
        for (size_t i = 0; i < o.meshXf.size(); i++) {
            remapKeys(o.meshXf[i].keys, (*mx0)[i].keys, m);
            if ((*mx0)[i].bakedFrom > 0) o.meshXf[i].bakedFrom = m((*mx0)[i].bakedFrom);
        }
    }
    if (bone < 0) remapKeys(o.keys, keys0, m); else o.keys = keys0;
    if (par0 && bone < 0) remapKeys(o.parents, *par0, m);
    o.boneTracks = tr0;
    for (size_t i = 0; i < o.boneTracks.size(); i++)
        if (bone < 0 || o.boneTracks[i].node == bone) remapKeys(o.boneTracks[i].keys, tr0[i].keys, m);
}

void moveKeyFrameImpl(Object& o, int from, int to, int bone = -1, int mesh = -1) {
    if (from == to) return;
    auto mv = [&](auto& v) {
        bool has = false;
        for (auto& k : v) if (k.frame == from) has = true;
        if (!has) return;
        v.erase(std::remove_if(v.begin(), v.end(), [&](const auto& k) { return k.frame == to; }), v.end());
        for (auto& k : v) if (k.frame == from) k.frame = to;
        std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.frame < b.frame; });
    };
    if (mesh >= 0) { for (auto& x : o.meshXf) if (x.mesh == mesh) mv(x.keys); return; }
    if (bone < 0) { mv(o.keys); mv(o.parents); for (auto& x : o.meshXf) mv(x.keys); }
    for (auto& tr : o.boneTracks) if (bone < 0 || tr.node == bone) mv(tr.keys);
}

[[maybe_unused]] std::string durText(int frames, int fps) {
    char b[32];
    if (frames % fps == 0) std::snprintf(b, sizeof b, "%dс", frames / fps);
    else std::snprintf(b, sizeof b, "%.1fс", (double)frames / fps);
    return b;
}
}  // namespace

std::vector<int> tlKeyFrames(const Object& o, int bone, int mesh) { return keyFrames(o, bone, mesh); }
void tlMoveKeyFrame(Object& o, int from, int to, int bone, int mesh) { moveKeyFrameImpl(o, from, to, bone, mesh); }

// Палец ведёт курсор к краю шкалы: она листается сама; у правого края конец проекта отодвигается (предел - 20000 кадров).
void App::tlScrubEdge(float x, float inL, float inW) {
    const float S = ui.S, e = 36 * S;
    float v = 0.f;
    if (x < inL + e) v = -(inL + e - x) / e; else if (x > inL + inW - e) v = (x - (inL + inW - e)) / e;
    v = clampf(v, -1.f, 1.f);
    if (v == 0.f) return;
    const int a = scene.proj.frameStart, b = scene.proj.frameEnd;
    const float span = (float)std::max(1, b - a);
    const float vs = span / std::max(1.f, tlZoom_);
    const float step = v * 120.f * std::min(dt_, 0.05f);   // до 120 кадров в секунду у самого края
    if (v < 0.f) { tlPan_ = std::max(0.f, tlPan_ + step); return; }
    float room = (span - vs) - tlPan_;
    if (step <= room) { tlPan_ += step; return; }
    tlExtAcc_ += step - room;
    tlPan_ = span - vs;
    int add = (int)tlExtAcc_;
    if (add <= 0) return;
    tlExtAcc_ -= (float)add;
    int nb = std::min(20000, b + add);
    if (nb <= b) return;
    scene.proj.frameEnd = nb;
    if (tlZoom_ <= 1.001f) { tlZoom_ = 1.f; tlPan_ = 0.f; return; }   // шкала не увеличена: просто вмещает больше кадров (иначе включился бы режим прокрутки)
    float ns = (float)(nb - a);
    tlZoom_ = ns / vs;   // окно того же размера, сдвинуто к новому концу
    tlPan_ = ns - vs;
}

// Щипок двумя пальцами по таймлайну: масштаб и сдвиг шкалы (общий для стилей Prisma3D и Blender).
void App::tlPinch(float inL, float inW, float span, float maxZoom) {
    const int a = scene.proj.frameStart;
    {
        bool two = ptrs_.size() >= 2 && rTL_.has(ptrs_[0].x, ptrs_[0].y) && rTL_.has(ptrs_[1].x, ptrs_[1].y);
        if (two) {
            float dx = ptrs_[1].x - ptrs_[0].x, dy = ptrs_[1].y - ptrs_[0].y;
            float d = std::max(12.f, std::hypot(dx, dy));
            float mid = (ptrs_[0].x + ptrs_[1].x) * 0.5f;
            if (!tlPinching_) {
                tlPinching_ = true;
                tlPinchD0_ = d; tlPinchZ0_ = tlZoom_;
                tlPinchAnchor_ = a + tlPan_ + clampf((mid - inL) / inW, 0.f, 1.f) * (span / tlZoom_);
            }
            tlZoom_ = clampf(tlPinchZ0_ * d / tlPinchD0_, 1.f, maxZoom);
            float vs = span / tlZoom_;
            tlPan_ = tlZoom_ <= 1.001f ? 0.f : clampf(tlPinchAnchor_ - a - clampf((mid - inL) / inW, 0.f, 1.f) * vs, 0.f, span - vs);
            tlIgnore_ = true;
            clipDrag_ = ClipDrag();
        } else tlPinching_ = false;
        if (!ui.pointerDown()) tlIgnore_ = false;
    }
}

void App::drawMiniTimeline() {
    if (settings.timelineStyle == 1) { drawBlenderTimeline(); return; }
    Gfx& g = ui.g;
    float S = ui.S;
    g.rect(rTL_, theme::bg, 0);
    Rect card(rTL_.x + 3 * S, rTL_.y + 2 * S, rTL_.w - 6 * S, rTL_.h - 2 * S);
    g.rect(card, theme::panel, 16 * S);
    g.stroke(card, theme::line, 16 * S, 1.f * S);
    ui.zone(rTL_);

    const int a = scene.proj.frameStart, b = scene.proj.frameEnd;
    const int fps = std::max(1, scene.proj.fps);
    const float span = (float)std::max(1, b - a);
    const int cf = curFrame();
    Object* sel = scene.find(scene.selected);
    const bool isModel = sel && sel->type == ObjType::Model && sel->anim;
    const bool boneMode = isModel && selBone_ >= 0;
    const bool meshMode = isModel && !boneMode && selMesh_ >= 0 && selMesh_ < scene.modelMeshCount(*sel);   // выбран один меш
    if ((sel ? sel->id : -1) != clipSel_) { if (!sel || clipSel_ != sel->id) clipSel_ = -1; }

    // ---- полоса действий: отмена/повтор слева, пуск по центру, ключ справа ----
    float pad = 8 * S, sh = (land_ ? 36 : 40) * S, y0 = card.y + 4 * S;
    Col dim = theme::textDim;
    Rect ur(card.x + pad, y0, sh, sh), rr(ur.r() + 4 * S, y0, sh, sh);
    if (ui.record) { ui.rects.emplace("tl:undo", ur); ui.rects.emplace("tl:redo", rr); }
    Col off = theme::textDim; off.a *= 0.35f;   // шагов больше нет: кнопка погашена и не нажимается
    if (ui.iconBtn(ur, Icon::Undo, false, scene.canUndo() ? nullptr : &off, false) && scene.canUndo()) historyReq_ = -1;
    if (ui.iconBtn(rr, Icon::Redo, false, scene.canRedo() ? nullptr : &off, false) && scene.canRedo()) historyReq_ = 1;
    Rect pl(card.cx() - 26 * S, y0, 52 * S, sh);
    if (ui.record) ui.rects.emplace("tl:play", pl);
    if (ui.iconBtn(pl, playing_ ? Icon::Pause : Icon::Play, true, nullptr, true)) {
        playing_ = !playing_;
        if (playing_ && cf >= b) gotoFrame(a);
        lastSimFrame_ = curFrame();
    }
    Rect ex(card.r() - pad - sh, y0, sh, sh), ak(ex.x - 4 * S - sh, y0, sh, sh);
    if (ui.record) { ui.rects.emplace("tl:expand", ex); ui.rects.emplace("tl:addkey", ak); }
    {   // «FX+»: меню всех эффектов движка; клип создаётся на месте курсора
        Rect fb(ak.x - 4 * S - sh * 1.35f, y0, sh * 1.35f, sh);
        if (fb.x > pl.r() + 4 * S) {
            if (ui.record) ui.rects.emplace("tl:fx", fb);
            if (ui.button(fb, fxLane_ ? "FX ON" : "FX +", fxLane_ ? 1 : 0, 12)) fxAddMenu();
        }
    }
    if (ui.iconBtn(ex, Icon::ChevUp, false, nullptr, false)) { tlFull_ = true; return; }
    keyButton(ak, false, nullptr);

    // ---- геометрия: линейка и дорожка ----
    float labW = (land_ ? 96 : 84) * S;
    float rulerY = y0 + sh + 3 * S, rulerH = 24 * S;
    float trackY = rulerY + rulerH + 3 * S, trackH = std::max(34 * S, card.b() - 6 * S - trackY);
    float areaX = card.x + pad + labW + 4 * S, areaR = card.r() - pad;
    const float handleW = 20 * S;                       // белые ручки обрезки выступают за края клипа
    float inL = areaX + handleW + 6 * S, inW = std::max(1.f, areaR - areaX - 2 * (handleW + 6 * S));
    {   // именованные клипы: справа остаётся место под «+»
        const Object* so = fxLane_ ? nullptr : scene.find(scene.selected);
        if (so && so->type != ObjType::Effect && !so->gameClips.empty()) inW = std::max(1.f, inW - 30 * S);
    }
    const float maxZoom = std::max(1.f, span / 8.f);
    tlZoom_ = clampf(tlZoom_, 1.f, maxZoom);
    {
        float vs = span / tlZoom_;
        tlPan_ = tlZoom_ <= 1.001f ? 0.f : clampf(tlPan_, 0.f, span - vs);
    }
    tlPinch(inL, inW, span, maxZoom);   // щипок двумя пальцами: масштаб и сдвиг шкалы
    const bool ignore = tlIgnore_;
    const float visSpan = span / tlZoom_, vis0 = a + tlPan_;
    const float pxPer = inW / visSpan;
    auto fx = [&](float f) { return inL + (f - vis0) * pxPer; };
    auto frameAt = [&](float xx) { return std::max(a, std::min(b, (int)std::lround(vis0 + (xx - inL) / inW * visSpan))); };
    // при увеличении кадр воспроизведения держится в окне
    if (tlZoom_ > 1.001f && !tlPinching_ && clipDrag_.state == 0 && playing_) {
        float vs = span / tlZoom_;
        if (cf < vis0 || cf > vis0 + vs) tlPan_ = clampf(cf - a - vs * 0.2f, 0.f, span - vs);
    }

    if (fxLane_) sel = nullptr;   // дорожка FX-клипов занимает место блока выбранного объекта
    // ---- левая колонка: время, имя объекта ----
    {
        int t = cf - a;
        char tc[40];
        std::snprintf(tc, sizeof tc, "%02d:%02d %dк", t / fps / 60, (t / fps) % 60, t % fps);
        g.text(tc, card.x + pad + 4 * S, rulerY + rulerH * 0.5f + 4.f * S, 11.f * S, Col::hex(0x9E9E9E));
    }
    Rect nameR(card.x + pad, trackY, labW, trackH);
    g.rect(Rect(card.x + pad, trackY, areaR - card.x - pad, trackH), theme::bg, 12 * S);  // дорожка #141414
    if (sel) {
        g.icon(Icon::Pencil, Rect(nameR.x + 6 * S, nameR.cy() - 9 * S, 18 * S, 18 * S), Col::hex(0x9E9E9E));
        float fs = 12.f * S;
        // слева - имя выбранной части (кость или меш); сам блок клипа от выбора не зависит
        std::string partNm = sel->name;
        if (boneMode && sel->model >= 0 && sel->model < (int)scene.models.size() && scene.models[sel->model].model) {
            const Model& pm = *scene.models[sel->model].model;
            if (selBone_ < (int)pm.nodes.size() && !pm.nodes[(size_t)selBone_].name.empty()) partNm = pm.nodes[(size_t)selBone_].name; else partNm = "кость " + std::to_string(selBone_);
        } else if (meshMode) partNm = meshLabelOf(*sel, selMesh_);
        g.text(g.fit(partNm, fs, nameR.w - 34 * S), nameR.x + 28 * S, nameR.cy() + fs * 0.36f, fs, Col::hex(0xE0E0E0));
        if (ui.record) ui.rects.emplace("tl:name", nameR);
        if (ui.button(nameR, "", 3, 12)) goTo(Tab::Anim);
    }

    if (fxLane_) {
        float fs = 12.f * S;
        g.text("FX-клипы", nameR.x + 8 * S, nameR.cy() - 2 * S, fs, Col::hex(0xE0E0E0));
        g.text("к объекту", nameR.x + 8 * S, nameR.cy() + 12 * S, 10.f * S, Col::hex(0x9E9E9E));
        if (ui.record) ui.rects.emplace("tl:name", nameR);
        if (ui.button(nameR, "", 3, 12)) fxLane_ = false;
    }

    // ---- линейка ----
    g.pushClip(Rect(areaX, rulerY, areaR - areaX, rulerH));
    {
        float pxFrame = pxPer;
        int f0 = std::max(a, (int)std::floor(vis0)), f1 = std::min(b, (int)std::ceil(vis0 + visSpan));
        // мелкие точки кадров: радиус 1.5, равный шаг (при мелком масштабе - через несколько кадров)
        int dotStep = std::max(1, (int)std::ceil(6.f * S / std::max(0.01f, pxFrame)));
        for (int f = f0 + ((dotStep - (f0 - a) % dotStep) % dotStep); f <= f1; f += dotStep)
            g.circle(fx((float)f), rulerY + rulerH * 0.66f, 1.5f * S, Col::hex(0x6E6E73));
        float labStepSec = 1;
        float secPx = pxPer * fps;
        while (secPx * labStepSec < 44 * S && labStepSec < 3600) labStepSec = labStepSec < 5 ? labStepSec + 1 : labStepSec * 2;
        int firstSec = (f0 - a) / fps;
        for (int s = firstSec; a + s * fps <= f1; s++) {
            float xx = fx((float)(a + s * fps));
            if (s % (int)labStepSec != 0 && secPx < 44 * S) continue;
            g.line(xx, rulerY + rulerH * 0.46f, xx, rulerY + rulerH * 0.86f, 1.2f * S, theme::textDim);
            g.text(std::to_string(s) + "с", xx + 3 * S, rulerY + rulerH * 0.46f, 10.5f * S, Col::hex(0x9E9E9E));
        }
    }
    g.popClip();

    // ---- зона прокрутки по времени: ведение пальцем по линейке и дорожке ----
    Rect scrub(areaX, rulerY, areaR - areaX, trackY + trackH - rulerY);
    uint32_t scrubZ = ui.zone(scrub);
    if (ui.record) ui.rects.emplace("tl:scrub", scrub);
    // при увеличении шкалы свайп по пустому месту листает её, касание без движения переставляет курсор;
    // у самого курсора и при масштабе 1 (листать нечего) палец по-прежнему ведёт курсор
    const bool tlZoomed = tlZoom_ > 1.001f;
    const bool scrollSwipe = tlZoomed && std::fabs(ui.downX() - fx((float)cf)) > 22 * S;
    if (!ignore && ui.pointerDown() && ui.pressedId(scrubZ) && !ui.blocked) {
        if (scrollSwipe) {
            if (!ui.moved()) tlPan0_ = tlPan_;
            else {
                ui.takeOwner(scrubZ);
                float vs = span / tlZoom_;
                tlPan_ = clampf(tlPan0_ - (ui.px() - ui.downX()) / std::max(0.01f, pxPer), 0.f, std::max(0.f, span - vs));
            }
        } else {
            ui.takeOwner(scrubZ);
            if (ui.moved()) tlScrubEdge(ui.px(), inL, inW);
            int f = frameAt(ui.px());
            if (f != cf) { playing_ = false; gotoFrame(f); }
        }
    }
    if (!ignore && scrollSwipe && ui.tapOn(scrubZ, scrub)) {
        int f = frameAt(ui.px());
        if (f != cf) { playing_ = false; gotoFrame(f); }
    }

    if (fxLane_) fxLaneDraw(FxLaneGeo{areaX, areaR, trackY, trackH, inL, inW, vis0, pxPer, handleW, a, b, cf, ignore});

    // ---- блок анимации ----
    const bool clipsMode = !fxLane_ && sel && sel->type != ObjType::Effect && !sel->gameClips.empty();
    int ks = 0, ke = 0;
    const int kb = boneMode ? selBone_ : -1;   // выбрана одна кость: только её ключи
    const int km = meshMode ? selMesh_ : -1;   // выбран один меш: только его ключи
    // блок клипа ОДИН на весь персонаж/сцену: границы считаются по всем ключам корня и не зависят от выбранной кости.
    // Выбранная кость/меш влияет только на фильтр ромбов ключей и на перенос одиночного ключа.
    bool has = sel && clipSpan(*sel, ks, ke, -1);
    float by0 = trackY + 6 * S, bh = trackH - 12 * S;
    bool selected = sel && clipSel_ == sel->id;
    if (clipsMode) {
        clipsLaneDraw(FxLaneGeo{areaX, areaR, trackY, trackH, inL, inW, vis0, pxPer, handleW, a, b, cf, ignore}, *sel, kb, km);
    } else if (sel && has) {
        bool fxObj = sel->type == ObjType::Effect;
        float x0 = fx((float)ks), x1 = fx((float)ke);
        if (tlZoom_ <= 1.001f) x0 = std::max(x0, areaX + handleW + 2 * S);   // клип у 0с не подпирает левую колонку
        float minW = 12 * S;
        if (x1 - x0 < minW) x1 = x0 + minW;
        Rect blk(x0, by0, x1 - x0, bh);
        if (ui.record) ui.rects["tl:block"] = blk;
        std::vector<int> kf = fxObj ? std::vector<int>() : keyFrames(*sel, kb, km);
        // блок: тёмно-синий #1D4E7A, белая рамка 1.5, скругление 6, без надписей
        g.pushClip(Rect(areaX, trackY, areaR - areaX, trackH));
        if (selected) g.stroke(blk.inset(-3 * S, -3 * S), Col(1, 1, 1, 0.30f), 9 * S, 1.4f * S);
        g.rect(blk, Col::hex(0x1D4E7A), 6 * S);
        // вертикальные риски кадров
        {
            g.pushClip(blk);
            int tickStep = std::max(1, (int)std::ceil(5.f * S / std::max(0.01f, pxPer)));
            int t0 = std::max(ks, (int)std::floor(vis0)), t1 = std::min(ke, (int)std::ceil(vis0 + visSpan));
            for (int f = t0 + ((tickStep - (t0 - ks) % tickStep) % tickStep); f <= t1; f += tickStep)
                g.line(fx((float)f), blk.y + 6 * S, fx((float)f), blk.b() - 6 * S, 1.f * S, Col(1, 1, 1, 0.18f));
            g.popClip();
        }
        const bool moving = clipDrag_.state == 1 && clipDrag_.objId == sel->id;
        if (moving) g.stroke(blk.inset(-1.5f * S, -1.5f * S), Col::hex(0xE87D0D), 7 * S, 3.f * S);
        else g.stroke(blk, Col(1, 1, 1, 1), 6 * S, 1.5f * S);
        if (scene.isCharacter(*sel)) {   // имя и длительность единственного клипа персонажа
            char nb[48];
            std::snprintf(nb, sizeof nb, "Clip_1 %.1fс", (double)(ke - ks) / fps);
            g.pushClip(blk.inset(3 * S, 0));
            g.text(nb, blk.x + 5 * S, blk.y + 13 * S, 11.f * S, Col(1, 1, 1, 0.9f));
            g.popClip();
        }
        // ключи: полупрозрачные ромбы внутри клипа
        auto diamond = [&](float cx, float cy, float h, const Col& c) {
            g.tri(cx, cy - h, cx + h, cy, cx, cy + h, c);
            g.tri(cx, cy - h, cx - h, cy, cx, cy + h, c);
        };
        for (int f : kf) {
            float xx = fx((float)f);
            if (xx < areaX || xx > areaR) continue;
            bool grabbed = clipDrag_.state == 4 && clipDrag_.objId == sel->id && f == clipDrag_.fe0;
            bool picked = km >= 0 ? tlIsSel(1, km, f) : kb >= 0 ? tlIsSel(2, kb, f) : tlIsSel(0, -1, f);
            if (grabbed) {
                diamond(xx, blk.cy(), 11.f * S, Col(1, 1, 1, 1));
                diamond(xx, blk.cy(), 9.f * S, Col::hex(0xE87D0D));
            } else {
                diamond(xx, blk.cy(), picked ? 8.f * S : 7.f * S, picked ? Col::hex(0xE87D0D) : f == cf ? Col(1, 1, 1, 0.6f) : Col(1, 1, 1, 0.35f));
            }
        }
        g.popClip();
        // ручки обрезки снаружи клипа: белые плашки с чёрной стрелкой, скруглены только внешние углы
        Rect earL(blk.x - handleW, blk.y, handleW, blk.h), earR(blk.r(), blk.y, handleW, blk.h);
        auto ear = [&](const Rect& r, bool left) {
            float ph = std::min(blk.h, std::max(24 * S, blk.h * 0.7f));
            Rect p(r.x, r.cy() - ph * 0.5f, r.w, ph);
            g.rect(p, Col(1, 1, 1, 1), 6 * S);
            if (left) g.rect(Rect(p.x + p.w * 0.5f, p.y, p.w * 0.5f, p.h), Col(1, 1, 1, 1), 0);
            else g.rect(Rect(p.x, p.y, p.w * 0.5f, p.h), Col(1, 1, 1, 1), 0);
            float cx = p.cx(), cy = p.cy(), d = 5.f * S;
            Col dk(0, 0, 0, 1);
            if (left) { g.line(cx + d * 0.5f, cy - d, cx - d * 0.5f, cy, 2.f * S, dk); g.line(cx - d * 0.5f, cy, cx + d * 0.5f, cy + d, 2.f * S, dk); }
            else { g.line(cx - d * 0.5f, cy - d, cx + d * 0.5f, cy, 2.f * S, dk); g.line(cx + d * 0.5f, cy, cx - d * 0.5f, cy + d, 2.f * S, dk); }
        };
        {   // ручки рисуются только в пределах дорожки и не наезжают на имя объекта в левой колонке
            g.pushClip(Rect(areaX, trackY, areaR - areaX, trackH));
            ear(earL, true); ear(earR, false);
            g.popClip();
        }
        // при переносе всего клипа над ним показывается время начала
        if (moving) {
            char tb[32];
            std::snprintf(tb, sizeof tb, "%.1fс", (double)(ks - a) / fps);
            float fs = 11.f * S, tw = g.textWidth(tb, fs) + 14 * S;
            Rect bub(clampf(blk.x, areaX, areaR - tw), rulerY + 2 * S, tw, rulerH - 4 * S);
            if (ui.record) ui.rects["tl:moveTip"] = bub;
            g.rect(bub, Col::hex(0x1E1E20), 6 * S);
            g.stroke(bub, Col::hex(0xE87D0D), 6 * S, 1.2f * S);
            g.text(tb, bub.x + 7 * S, bub.cy() + fs * 0.36f, fs, Col(1, 1, 1, 1));
        }
        earL = Rect(earL.x - 6 * S, earL.y, earL.w + 6 * S, earL.h);   // зона касания шире рисунка
        earR = Rect(earR.x, earR.y, earR.w + 6 * S, earR.h);
        earL = earL.intersect(Rect(areaX, trackY, areaR - areaX, trackH));
        earR = earR.intersect(Rect(areaX, trackY, areaR - areaX, trackH));
        if (ui.record) { ui.rects.emplace("tl:block", blk); ui.rects.emplace("tl:earL", earL); ui.rects.emplace("tl:earR", earR); }
        // «+» сразу после блока: продолжить анимацию на секунду
        float ps = std::min(bh, 40 * S);
        Rect plusR(std::min(blk.r() + handleW + 8 * S, areaR - ps - 4 * S), blk.cy() - ps * 0.5f, ps, ps);
        bool plusOverlap = plusR.x < blk.r() + handleW + 2 * S;
        if (!plusOverlap) {
            g.rect(plusR, Col::hex(0x5BA4CF), 6 * S);
            float pc = ps * 0.5f, pl = ps * 0.24f;
            g.line(plusR.x + pc - pl, plusR.cy(), plusR.x + pc + pl, plusR.cy(), 3.2f * S, Col(1, 1, 1, 1));
            g.line(plusR.cx(), plusR.y + pc - pl, plusR.cx(), plusR.y + pc + pl, 3.2f * S, Col(1, 1, 1, 1));
            if (ui.record) ui.rects.emplace("tl:plus", plusR);
        }
        // зоны (регистрируются после дорожки - перекрывают прокрутку)
        uint32_t zM = ui.zone(blk), zL = ui.zone(earL), zR = ui.zone(earR);
        uint32_t zP = plusOverlap ? 0u : ui.zone(plusR);
        std::vector<std::pair<int, uint32_t>> zDots;
        auto keyHit = [&](int f) {   // невидимая зона касания вокруг ромба: не меньше 28x28
            float hh = std::max(14 * S, blk.h * 0.5f);
            float x0 = std::max(fx((float)f) - 14 * S, blk.x), x1 = std::min(fx((float)f) + 14 * S, blk.r());   // у края клипа остаётся место ручке
            return Rect(x0, blk.cy() - hh, x1 - x0, hh * 2);
        };
        if (!fxObj) for (int f : kf) { float xx = fx((float)f); if (xx >= areaX && xx <= areaR) zDots.push_back({f, ui.zone(keyHit(f))}); }

        // что можно двигать: снимок на момент нажатия
        if (!ui.pointerDown()) { if (clipDrag_.state != 0) { clipDrag_ = ClipDrag(); scene.resetEffects(); scene.simulateTo(curFrame()); } editStarted_ = false; }
        if (!ignore && !ui.blocked && ui.pointerDown() && ui.moved() && ui.axis() == 1 && clipDrag_.state == 0) {
            int st = 0, dotF = 0;
            if (ui.pressedId(zL)) st = 2;
            else if (ui.pressedId(zR)) st = 3;
            else if (ui.pressedId(zM)) st = 1;
            if (st) {
                clipDrag_ = ClipDrag();
                clipDrag_.state = st; clipDrag_.objId = sel->id;
                clipDrag_.a0 = ks; clipDrag_.b0 = ke;
                clipDrag_.fs0 = dotF; clipDrag_.fe0 = dotF;
                clipDrag_.keys = sel->keys; clipDrag_.tracks = sel->boneTracks; clipDrag_.parents = sel->parents; clipDrag_.meshes = sel->meshXf;
                clipSel_ = sel->id;
                beginEdit();
                uint32_t zz = st == 2 ? zL : st == 3 ? zR : st == 1 ? zM : 0;
                for (auto& d : zDots) if (st == 4 && d.first == dotF) zz = d.second;
                ui.takeOwner(zz);
            }
        }
        // удержание на ромбе ~0.28 с захватывает ключ; уход пальца раньше срока - обычная перемотка
        {
            int heldF = -1;
            uint32_t heldZ = 0;
            if (!ignore && !ui.blocked && ui.pointerDown() && clipDrag_.state == 0)
                for (auto& d : zDots) if (ui.pressedId(d.second)) { heldF = d.first; heldZ = d.second; }
            if (heldF < 0) { if (!ui.pointerDown() || clipDrag_.state == 0) { keyHoldF_ = -1; keyHoldMoved_ = false; } }
            else if (ui.moved()) keyHoldMoved_ = true;
            else if (keyHoldF_ != heldF) { keyHoldF_ = heldF; keyHoldT0_ = now_; keyHoldMoved_ = false; }
            else if (!keyHoldMoved_ && now_ - keyHoldT0_ >= 0.28) {
                clipDrag_ = ClipDrag();
                clipDrag_.state = 4; clipDrag_.objId = sel->id;
                clipDrag_.a0 = ks; clipDrag_.b0 = ke;
                clipDrag_.fs0 = heldF; clipDrag_.fe0 = heldF;
                clipDrag_.keys = sel->keys; clipDrag_.tracks = sel->boneTracks; clipDrag_.parents = sel->parents; clipDrag_.meshes = sel->meshXf;
                clipSel_ = sel->id;
                playing_ = false;
                beginEdit();
                ui.takeOwner(heldZ);
            }
            // палец сошёл с ромба до захвата: двигаем курсор по кадрам, как по линейке
            if (!ignore && keyHoldMoved_ && heldF >= 0 && clipDrag_.state == 0 && ui.pointerDown()) {
                ui.takeOwner(heldZ);
                int f = frameAt(ui.px());
                if (f != cf) { playing_ = false; gotoFrame(f); }
            }
        }
        if (clipDrag_.state != 0 && clipDrag_.objId == sel->id && ui.pointerDown() && !ignore) {
            ClipDrag& cd = clipDrag_;
            // кадры, к которым прилипает блок: курсор и границы чужих блоков
            std::vector<int> snapF;
            snapF.push_back(cf);
            for (auto& op : scene.objects) {
                if (op->id == sel->id) continue;
                int s2, e2;
                if (clipSpan(*op, s2, e2)) { snapF.push_back(s2); snapF.push_back(e2); }
            }
            int thr = std::max(1, (int)std::lround(8 * S / std::max(0.01f, pxPer)));
            auto snapTo = [&](int f) {
                int best = f, bd = thr + 1;
                for (int sf : snapF) if (std::abs(sf - f) <= thr && std::abs(sf - f) < bd) { bd = std::abs(sf - f); best = sf; }
                return best;
            };
            int len0 = std::max(1, cd.b0 - cd.a0);
            if (cd.state == 4) {   // перенос одного ключа
                int to = frameAt(ui.px());
                if (to != cd.fe0) { moveKeyFrameImpl(*sel, cd.fe0, to, kb, km); cd.fe0 = to; scene.evaluate(frameF_); }
            } else if (sel->type == ObjType::Effect) {
                int ns = sel->fxStart, ne = sel->fxEnd;
                if (cd.state == 1) {
                    int d = (int)std::lround((ui.px() - ui.downX()) / pxPer);
                    int s2 = snapTo(cd.a0 + d), e2 = snapTo(cd.b0 + d);
                    if (s2 != cd.a0 + d) d = s2 - cd.a0; else if (e2 != cd.b0 + d) d = e2 - cd.b0;
                    d = std::max(d, a - cd.a0);
                    ns = cd.a0 + d; ne = cd.b0 + d;
                } else if (cd.state == 2) { ns = std::min(snapTo(frameAt(ui.px())), cd.b0 - 1); ne = cd.b0; }
                else { ne = std::max(snapTo(frameAt(ui.px())), cd.a0 + 1); ns = cd.a0; }
                if (ns != sel->fxStart || ne != sel->fxEnd) { sel->fxStart = ns; sel->fxEnd = ne; scene.resetEffects(); scene.simulateTo(curFrame()); }
            } else {
                std::function<int(int)> mp;
                if (cd.state == 1) {
                    int d = (int)std::lround((ui.px() - ui.downX()) / pxPer);
                    int s2 = snapTo(cd.a0 + d), e2 = snapTo(cd.b0 + d);
                    if (s2 != cd.a0 + d) d = s2 - cd.a0; else if (e2 != cd.b0 + d) d = e2 - cd.b0;
                    d = std::max(a - cd.a0, std::min(d, b - cd.b0));
                    mp = [d](int f) { return f + d; };
                } else if (cd.state == 2) {
                    int ns = std::max(a, std::min(snapTo(frameAt(ui.px())), cd.b0 - 1));
                    int a0 = cd.a0, b0 = cd.b0;
                    float k = (float)(b0 - ns) / len0;
                    mp = [=](int f) { return b0 - (int)std::lround((b0 - f) * k); };
                    (void)a0;
                } else {
                    int ne = std::min(b, std::max(snapTo(frameAt(ui.px())), cd.a0 + 1));
                    int a0 = cd.a0;
                    float k = (float)(ne - a0) / len0;
                    mp = [=](int f) { return a0 + (int)std::lround((f - a0) * k); };
                }
                remapObject(*sel, cd.keys, cd.tracks, mp, -1, &cd.parents, &cd.meshes);   // перенос/обрезка блока двигает всё тело целиком
                scene.evaluate(frameF_);
            }
        }
        // касания (без перетаскивания)
        if (!ignore && ui.tapOn(zM, blk)) {   // один тап - выбрать, двойной - меню
            const bool dbl = blockDoubleTap(1, sel->id);
            clipSel_ = sel->id;
            if (dbl) { if (scene.isCharacter(*sel)) gameClipMenu(sel->id, -1); else objectBlockMenu(sel->id, ks, ke); }
        }
        if (!ignore && zP && ui.tapOn(zP, plusR)) {
            beginEdit();
            if (fxObj) { sel->fxEnd += fps; scene.resetEffects(); scene.simulateTo(curFrame()); }
            else if (scene.isCharacter(*sel)) { editStarted_ = false; newGameClip(sel->id); }   // у персонажа «+» - новый клип
            else {
                int nf = std::min(b, ke + fps);
                if (nf <= ke) toast("Это конец проекта: продлите диапазон кадров в «Рендер»");
                else {
                    gotoFrame(ke);
                    if (!scene.insertKey(sel->id, nf)) toast("Ключ не создан");
                    gotoFrame(nf);
                }
            }
            editStarted_ = false;
        }
        for (auto& d : zDots)
            if (!ignore && ui.tapOn(d.second, keyHit(d.first))) {
                playing_ = false; gotoFrame(d.first);
                tlSel_.clear(); tlSel_.push_back(km >= 0 ? KeyRef{1, km, d.first} : KeyRef{kb >= 0 ? 2 : 0, kb, d.first}); tlSelObj_ = sel->id;
            }
        if (ui.record) for (auto& d : zDots) ui.rects.emplace("tl:key" + std::to_string(d.first), keyHit(d.first));
    } else if (sel && !has) {
        // клипа нет: синий «+» создаёт двухсекундный блок на месте курсора
        float ps = std::min(bh, 44 * S);
        Rect pr(std::max(areaX + 6 * S, std::min(fx((float)cf) + 8 * S, areaR - ps - 6 * S)), trackY + (trackH - ps) * 0.5f, ps, ps);
        g.rect(pr, Col::hex(0x5BA4CF), 6 * S);
        {
            float pl = ps * 0.24f;
            g.line(pr.cx() - pl, pr.cy(), pr.cx() + pl, pr.cy(), 3.2f * S, Col(1, 1, 1, 1));
            g.line(pr.cx(), pr.cy() - pl, pr.cx(), pr.cy() + pl, 3.2f * S, Col(1, 1, 1, 1));
        }
        if (ui.record) ui.rects.emplace("tl:empty", pr);
        if (ui.button(pr, "", 3, 12) && !ignore) {
            beginEdit();
            int f2 = std::min(b, cf + 2 * fps), f1 = cf;
            if (f2 - f1 < fps) f1 = std::max(a, f2 - 2 * fps);
            if (!scene.insertKey(sel->id, f1)) toast("Ключ не создан");
            else {
                scene.insertKey(sel->id, f2);
                clipSel_ = sel->id;
                scene.evaluate(frameF_);
            }
            editStarted_ = false;
        }
    }

    // ---- курсор: тонкая сплошная белая линия 1.5 через линейку и дорожку ----
    {
        float xx = fx((float)cf);
        if (xx >= areaX - 2 * S && xx <= areaR + 2 * S) g.line(xx, rulerY - 2 * S, xx, trackY + trackH + 1 * S, 1.5f * S, Col(1, 1, 1, 1));
    }
}

// ============================================================ таймлайн в стиле Blender
namespace {
// Между двумя ключами ничего не меняется - рисуется полоса удержания, как в Blender.
bool tlHoldBetween(Scene& scene, const Object& o, int f0, int f1, int bone, int mesh) {
    auto samePose = [](const Vec3& a, const Vec3& b) { return length(a - b) < 1e-4f; };
    auto sameQ = [](const Quat& a, const Quat& b) { return std::fabs(dot(a, b)) > 0.999999f; };
    const float fm = 0.5f * (float)(f0 + f1);
    for (float f : {fm, (float)f1}) {
        auto boneSame = [&](int node) {
            Vec3 t0, t1; Quat r0, r1;
            const bool h0 = scene.boneDeltaAt(o, node, (float)f0, t0, r0), h1 = scene.boneDeltaAt(o, node, f, t1, r1);
            return h0 == h1 && (!h0 || (samePose(t0, t1) && sameQ(r0, r1)));
        };
        auto meshSame = [&](const MeshXf& x) {
            const TKey a = Scene::meshPoseAt(&x, (float)f0), b = Scene::meshPoseAt(&x, f);
            return samePose(a.t, b.t) && samePose(a.r, b.r) && samePose(a.s, b.s);
        };
        if (mesh >= 0) {
            for (auto& x : o.meshXf) if (x.mesh == mesh && !meshSame(x)) return false;
            continue;
        }
        if (bone >= 0) { if (!boneSame(bone)) return false; continue; }
        Vec3 ta, sa, tb, sb;
        const Quat qa = scene.localPoseQ(o, (float)f0, ta, sa), qb = scene.localPoseQ(o, f, tb, sb);
        if (!samePose(ta, tb) || !samePose(sa, sb) || !sameQ(qa, qb)) return false;
        for (auto& tr : o.boneTracks) if (!boneSame(tr.node)) return false;
        for (auto& x : o.meshXf) if (!meshSame(x)) return false;
        const ParentKey *p0 = scene.activeParent(o, (float)f0), *p1 = scene.activeParent(o, f);
        if ((p0 == nullptr) != (p1 == nullptr)) return false;
        if (p0 && p1) {
            if (p0->parent != p1->parent || p0->node != p1->node) return false;
            for (int i = 0; i < 16; i++) if (std::fabs(p0->offset.m[i] - p1->offset.m[i]) > 1e-4f) return false;
        }
    }
    return true;
}
}  // namespace

void App::drawBlenderTimeline() {
    Gfx& g = ui.g;
    const float S = ui.S;
    const Col cBg = Col::hex(0x232323), cGrid = Col::hex(0x3A3A3A), cGridMinor = Col::hex(0x2C2C2C), cBlue = Col::hex(0x3D80D9),
              cRed = Col::hex(0xD94E4E), cKey = Col::hex(0xDCDCDC), cKeySel = Col::hex(0xE89B25), cText = Col::hex(0xC8C8C8), cBtn = Col::hex(0x353535);
    auto textC = [&](const std::string& t, float cx, float y, float sz, const Col& c) { g.text(t, cx - g.textWidth(t, sz) * 0.5f, y, sz, c); };
    g.rect(rTL_, cBg, 0);
    g.line(rTL_.x, rTL_.y + 1 * S, rTL_.r(), rTL_.y + 1 * S, 1.f * S, Col::hex(0x111111));
    ui.zone(rTL_);

    const int a = scene.proj.frameStart, b = scene.proj.frameEnd;
    const int fps = std::max(1, scene.proj.fps);
    const float span = (float)std::max(1, b - a);
    const int cf = curFrame();
    Object* sel = scene.find(scene.selected);
    const bool isModel = sel && sel->type == ObjType::Model && sel->anim;
    const bool boneMode = isModel && selBone_ >= 0;
    const bool meshMode = isModel && !boneMode && selMesh_ >= 0 && selMesh_ < scene.modelMeshCount(*sel);
    if ((sel ? sel->id : -1) != clipSel_) { if (!sel || clipSel_ != sel->id) clipSel_ = -1; }
    const int kb = boneMode ? selBone_ : -1, km = meshMode ? selMesh_ : -1;
    const std::vector<int> kf = sel && sel->type != ObjType::Effect ? keyFrames(*sel, kb, km) : std::vector<int>();

    // ---- строка 1: авто-ключ | транспорт | диапазон ----
    const float pad = 6 * S, h1 = (land_ ? 30 : 36) * S, y1 = rTL_.y + 4 * S;
    Rect ak(rTL_.x + pad, y1, h1, h1);
    if (ui.record) ui.rects.emplace("tl:autokey", ak);
    if (ui.button(ak, "", scene.autoKey ? 0 : 0, 12)) { scene.autoKey = !scene.autoKey; toast(scene.autoKey ? "Авто-ключ включён: правки гизмо пишут ключ" : "Авто-ключ выключен"); }
    g.rect(ak, scene.autoKey ? cRed : cBtn, 6 * S);
    {
        const float cx = ak.cx(), cy = ak.cy();
        g.circle(cx, cy, 9.f * S, scene.autoKey ? Col(1, 1, 1, 1) : cText);
        g.circle(cx, cy, 7.f * S, scene.autoKey ? cRed : cBtn);
        g.circle(cx, cy, 3.5f * S, scene.autoKey ? Col(1, 1, 1, 1) : cText);
    }
    const float fieldW = 46 * S;
    Rect endR(rTL_.r() - pad - fieldW, y1, fieldW, h1), startR(endR.x - 3 * S - fieldW, y1, fieldW, h1);
    {
        const float left = ak.r() + 6 * S, right = startR.x - 6 * S;
        const float bw = std::min(36 * S, (right - left) / 5.f);
        float x = (left + right) * 0.5f - bw * 2.5f;
        auto btn = [&](const char* name, Icon ic, bool active) {
            Rect r(x, y1, bw - 1 * S, h1);
            x += bw;
            if (ui.record) ui.rects.emplace(name, r);
            g.rect(r, active ? cBlue : cBtn, 4 * S);
            return ui.iconBtn(r, ic, active, nullptr, false);
        };
        auto jump = [&](int dir) {
            std::vector<int> fr = kf;
            if (sel && sel->type == ObjType::Effect) fr = {sel->fxStart, sel->fxEnd};
            int best = -1;
            for (int f : fr) {
                if (dir < 0 && f < cf && (best < 0 || f > best)) best = f;
                if (dir > 0 && f > cf && (best < 0 || f < best)) best = f;
            }
            if (best < 0) { toast(dir < 0 ? "Ключей слева нет" : "Ключей справа нет"); return; }
            playing_ = false; gotoFrame(best);
        };
        if (btn("tl:tostart", Icon::ToStart, false)) { playing_ = false; gotoFrame(a); }
        if (btn("tl:prevkey", Icon::PrevKey, false)) jump(-1);
        if (btn("tl:play", playing_ ? Icon::Pause : Icon::Play, playing_)) {
            playing_ = !playing_;
            if (playing_ && cf >= b) gotoFrame(a);
            lastSimFrame_ = curFrame();
        }
        if (btn("tl:nextkey", Icon::NextKey, false)) jump(1);
        if (btn("tl:toend", Icon::ToEnd, false)) { playing_ = false; gotoFrame(b); }
    }
    auto field = [&](const Rect& r, const char* name, const char* title, int value, bool isStart) {
        if (ui.record) ui.rects.emplace(name, r);
        const bool tap = ui.button(r, "", 0, 12);
        g.rect(r, cBtn, 4 * S);
        textC(title, r.cx(), r.y + h1 * 0.4f, 9.f * S, Col::hex(0x9A9A9A));
        textC(std::to_string(value), r.cx(), r.y + h1 * 0.84f, 12.5f * S, Col(1, 1, 1, 1));
        if (!tap) return;
        editNumber(isStart ? "Начальный кадр" : "Конечный кадр", (float)value, [this, isStart](float nv) {
            const int v = (int)std::lround(nv);
            const int nextStart = isStart ? std::max(0, std::min(v, scene.proj.frameEnd - 1)) : scene.proj.frameStart;
            const int nextEnd = isStart ? scene.proj.frameEnd : std::max(scene.proj.frameStart + 1, std::min(v, 20000));
            if (nextStart == scene.proj.frameStart && nextEnd == scene.proj.frameEnd) return;
            scene.pushUndo();
            scene.proj.frameStart = nextStart; scene.proj.frameEnd = nextEnd;
            gotoFrame(std::max(nextStart, std::min(curFrame(), nextEnd)));
            autoSaveDirty_ = true;
        });
    };
    field(startR, "tl:start", "Start", a, true);
    field(endR, "tl:end", "End", b, false);

    // ---- строка 2: отмена/повтор, FX, имя, ключ, разворот ----
    const float h2 = (land_ ? 26 : 30) * S, y2 = y1 + h1 + 3 * S;
    Rect ur(rTL_.x + pad, y2, h2 + 4 * S, h2), rr(ur.r() + 2 * S, y2, h2 + 4 * S, h2);
    if (ui.record) { ui.rects.emplace("tl:undo", ur); ui.rects.emplace("tl:redo", rr); }
    Col off = theme::textDim; off.a *= 0.35f;
    if (ui.iconBtn(ur, Icon::Undo, false, scene.canUndo() ? &cText : &off, false) && scene.canUndo()) historyReq_ = -1;
    if (ui.iconBtn(rr, Icon::Redo, false, scene.canRedo() ? &cText : &off, false) && scene.canRedo()) historyReq_ = 1;
    Rect ex(rTL_.r() - pad - h2 - 4 * S, y2, h2 + 4 * S, h2), kr(ex.x - 4 * S - h2 - 8 * S, y2, h2 + 8 * S, h2);
    Rect fb(rr.r() + 4 * S, y2, 52 * S, h2);
    if (ui.record) { ui.rects.emplace("tl:expand", ex); ui.rects.emplace("tl:addkey", kr); ui.rects.emplace("tl:fx", fb); }
    if (ui.button(fb, fxLane_ ? "FX ON" : "FX +", fxLane_ ? 1 : 0, 11.5f)) fxAddMenu();
    if (ui.iconBtn(ex, Icon::ChevUp, false, &cText, false)) { tlFull_ = true; return; }
    keyButton(kr, false, &cText);
    {
        std::string partNm = sel ? sel->name : std::string("ничего не выбрано");
        if (boneMode && sel->model >= 0 && sel->model < (int)scene.models.size() && scene.models[sel->model].model) {
            const Model& pm = *scene.models[sel->model].model;
            if (selBone_ < (int)pm.nodes.size() && !pm.nodes[(size_t)selBone_].name.empty()) partNm = pm.nodes[(size_t)selBone_].name; else partNm = "кость " + std::to_string(selBone_);
        } else if (meshMode) partNm = meshLabelOf(*sel, selMesh_);
        if (fxLane_) partNm = "FX-клипы";
        Rect nameR(fb.r() + 6 * S, y2, std::max(10.f, kr.x - fb.r() - 12 * S), h2);
        if (ui.record) ui.rects.emplace("tl:name", nameR);
        const bool tap = ui.button(nameR, "", 3, 12);
        g.pushClip(nameR);
        textC(g.fit(partNm, 11.5f * S, nameR.w - 6 * S), nameR.cx(), nameR.cy() + 4.f * S, 11.5f * S, sel || fxLane_ ? cText : Col::hex(0x808080));
        g.popClip();
        if (tap) { if (fxLane_) fxLane_ = false; else if (sel) goTo(Tab::Anim); }
    }

    // ---- геометрия: шкала кадров и дорожка ----
    const float rulerY = y2 + h2 + 3 * S, rulerH = (land_ ? 20 : 24) * S;
    const float trackY = rulerY + rulerH, trackH = std::max(30 * S, rTL_.b() - trackY - 3 * S);
    const float areaX = rTL_.x + pad, areaR = rTL_.r() - pad;
    const float handleW = 20 * S;
    const float inL = areaX + 14 * S;
    float inW = std::max(1.f, areaR - areaX - 28 * S);
    if (!fxLane_ && sel && sel->type != ObjType::Effect && !sel->gameClips.empty()) inW = std::max(1.f, inW - 30 * S);
    const float maxZoom = std::max(1.f, span / 8.f);
    tlZoom_ = clampf(tlZoom_, 1.f, maxZoom);
    { const float vs = span / tlZoom_; tlPan_ = tlZoom_ <= 1.001f ? 0.f : clampf(tlPan_, 0.f, span - vs); }
    tlPinch(inL, inW, span, maxZoom);
    const bool ignore = tlIgnore_;
    const float visSpan = span / tlZoom_, vis0 = a + tlPan_;
    const float pxPer = inW / visSpan;
    auto fx = [&](float f) { return inL + (f - vis0) * pxPer; };
    auto frameAt = [&](float xx) { return std::max(a, std::min(b, (int)std::lround(vis0 + (xx - inL) / inW * visSpan))); };
    if (tlZoom_ > 1.001f && !tlPinching_ && clipDrag_.state == 0 && playing_) {
        const float vs = span / tlZoom_;
        if (cf < vis0 || cf > vis0 + vs) tlPan_ = clampf(cf - a - vs * 0.2f, 0.f, span - vs);
    }

    // фон дорожки, затенение вне диапазона, сетка кадров и цифры
    const Rect grid(areaX, rulerY, areaR - areaX, trackY + trackH - rulerY);
    g.pushClip(grid);
    g.rect(Rect(areaX, rulerY, areaR - areaX, rulerH), Col::hex(0x2B2B2B), 0);
    {
        const Col shade = Col::hex(0x1B1B1B);
        if (fx((float)a) > areaX) g.rect(Rect(areaX, trackY, fx((float)a) - areaX, trackH), shade, 0);
        if (fx((float)b) < areaR) g.rect(Rect(fx((float)b), trackY, areaR - fx((float)b), trackH), shade, 0);
        static const int kSteps[] = {1, 2, 5, 10, 15, 30, 60, 90, 150, 300, 600, 1500, 3000, 6000};
        int step = kSteps[13];
        for (int st : kSteps) if (st * pxPer >= 34 * S) { step = st; break; }
        const int minor = step >= 15 ? step / 3 : (step >= 5 ? 1 : 0);
        const int first = (int)std::floor((vis0 - (inL - areaX) / pxPer)), last = (int)std::ceil(vis0 + (areaR - inL) / pxPer);
        if (minor > 0 && minor * pxPer >= 6 * S)
            for (int f = (first / minor) * minor; f <= last; f += minor)
                if (f % step != 0) g.line(fx((float)f), trackY, fx((float)f), trackY + trackH, 1.f * S, cGridMinor);
        for (int f = (first / step) * step; f <= last; f += step) {
            if (f < 0) continue;
            g.line(fx((float)f), trackY, fx((float)f), trackY + trackH, 1.f * S, cGrid);
            textC(std::to_string(f), fx((float)f), rulerY + rulerH * 0.5f + 4.f * S, 10.5f * S, Col::hex(0x9A9A9A));
        }
    }
    g.popClip();

    // ---- зоны прокрутки: по шкале - перемотка, по сетке - листание при увеличении ----
    Rect ruler(areaX, rulerY, areaR - areaX, rulerH), track(areaX, trackY, areaR - areaX, trackH);
    const uint32_t zRuler = ui.zone(ruler), zTrack = ui.zone(track);
    if (ui.record) { ui.rects.emplace("tl:scrub", grid); ui.rects.emplace("tl:ruler", ruler); }
    const bool zoomed = tlZoom_ > 1.001f;
    if (!ignore && !ui.blocked && ui.pointerDown()) {
        const bool onRuler = ui.pressedId(zRuler), onTrack = ui.pressedId(zTrack);
        const bool pan = onTrack && zoomed && std::fabs(ui.downX() - fx((float)cf)) > 22 * S;
        if (pan) {
            if (!ui.moved()) tlPan0_ = tlPan_;
            else {
                ui.takeOwner(zTrack);
                tlPan_ = clampf(tlPan0_ - (ui.px() - ui.downX()) / std::max(0.01f, pxPer), 0.f, std::max(0.f, span - span / tlZoom_));
            }
        } else if (onRuler || onTrack) {
            ui.takeOwner(onRuler ? zRuler : zTrack);
            if (ui.moved()) tlScrubEdge(ui.px(), inL, inW);
            const int f = frameAt(ui.px());
            if (f != cf) { playing_ = false; gotoFrame(f); }
        }
    }
    if (!ignore && zoomed && ui.tapOn(zTrack, track)) { playing_ = false; gotoFrame(frameAt(ui.px())); }

    // ---- дорожка: FX-клипы, именованные клипы или ключи ----
    if (!ui.pointerDown()) { if (clipDrag_.state != 0) { clipDrag_ = ClipDrag(); scene.resetEffects(); scene.simulateTo(curFrame()); } editStarted_ = false; }
    const bool clipsMode = !fxLane_ && sel && sel->type != ObjType::Effect && !sel->gameClips.empty();
    auto diamond = [&](float cx, float cy, float h, const Col& c) { g.quadFill(cx, cy - h, cx + h, cy, cx, cy + h, cx - h, cy, c); };
    const float ky = trackY + trackH * 0.5f;
    if (fxLane_) {
        fxLaneDraw(FxLaneGeo{areaX, areaR, trackY + 1 * S, trackH - 2 * S, inL, inW, vis0, pxPer, handleW, a, b, cf, ignore});
    } else if (clipsMode) {
        clipsLaneDraw(FxLaneGeo{areaX, areaR, trackY + 1 * S, trackH - 2 * S, inL, inW, vis0, pxPer, handleW, a, b, cf, ignore}, *sel, kb, km);
    } else if (sel) {
        const bool fxObj = sel->type == ObjType::Effect;
        std::vector<int> keys = fxObj ? std::vector<int>{sel->fxStart, sel->fxEnd} : kf;
        g.pushClip(track);
        if (fxObj) g.rect(Rect(fx((float)sel->fxStart), ky - 3 * S, fx((float)sel->fxEnd) - fx((float)sel->fxStart), 6 * S), Col::hex(0x6A6A6A), 0);
        else
            for (size_t i = 0; i + 1 < keys.size(); i++) {
                const float x0 = fx((float)keys[i]), x1 = fx((float)keys[i + 1]);
                if (x1 < areaX || x0 > areaR) continue;
                if (tlHoldBetween(scene, *sel, keys[i], keys[i + 1], kb, km)) g.rect(Rect(x0, ky - 2.5f * S, x1 - x0, 5 * S), Col::hex(0x6E6E6E), 0);
            }
        for (int f : keys) {
            const float xx = fx((float)f);
            if (xx < areaX - 8 * S || xx > areaR + 8 * S) continue;
            const bool grabbed = clipDrag_.state != 0 && clipDrag_.objId == sel->id && f == clipDrag_.fe0 && clipDrag_.state == 4;
            const bool picked = grabbed || (km >= 0 ? (f == cf || tlIsSel(1, km, f)) : kb >= 0 ? tlIsSel(2, kb, f) : tlIsSel(0, -1, f));
            diamond(xx, ky, (grabbed ? 10.f : 8.f) * S, Col::hex(0x0F0F0F));
            diamond(xx, ky, (grabbed ? 8.5f : 6.5f) * S, picked ? cKeySel : cKey);
        }
        if (keys.empty()) textC("Ключей нет: поставьте позу и нажмите кнопку ключа", track.cx(), ky + 4 * S, 11.f * S, Col::hex(0x808080));
        g.popClip();

        auto keyHit = [&](int f) {
            const float x0 = std::max(fx((float)f) - 15 * S, areaX), x1 = std::min(fx((float)f) + 15 * S, areaR);
            return Rect(x0, ky - std::max(15 * S, trackH * 0.45f), std::max(0.f, x1 - x0), std::max(15 * S, trackH * 0.45f) * 2);
        };
        uint32_t zBar = 0;
        Rect bar(fx((float)sel->fxStart), ky - 12 * S, std::max(1.f, fx((float)sel->fxEnd) - fx((float)sel->fxStart)), 24 * S);
        if (fxObj) zBar = ui.zone(bar.intersect(track));
        std::vector<std::pair<int, uint32_t>> zDots;
        for (int f : keys) { const float xx = fx((float)f); if (xx >= areaX && xx <= areaR) zDots.push_back({f, ui.zone(keyHit(f))}); }

        // перетаскивание: ромб ключа (у эффекта - начало и конец, полоса двигает эффект целиком)
        if (!ignore && !ui.blocked && ui.pointerDown() && ui.moved() && ui.axis() == 1 && clipDrag_.state == 0) {
            int st = 0, dotF = 0;
            uint32_t zz = 0;
            for (auto& d : zDots) if (ui.pressedId(d.second)) { dotF = d.first; zz = d.second; st = fxObj ? (d.first == sel->fxStart ? 2 : 3) : 4; }
            if (!st && fxObj && ui.pressedId(zBar)) { st = 1; zz = zBar; }
            if (st) {
                clipDrag_ = ClipDrag();
                clipDrag_.state = st; clipDrag_.objId = sel->id;
                clipDrag_.a0 = fxObj ? sel->fxStart : 0; clipDrag_.b0 = fxObj ? sel->fxEnd : 0;
                clipDrag_.fs0 = dotF; clipDrag_.fe0 = dotF;
                clipSel_ = sel->id;
                playing_ = false;
                beginEdit();
                ui.takeOwner(zz);
            }
        }
        if (clipDrag_.state != 0 && clipDrag_.objId == sel->id && ui.pointerDown() && !ignore) {
            ClipDrag& cd = clipDrag_;
            if (cd.state == 4) {
                const int to = frameAt(ui.px());
                if (to != cd.fe0) { moveKeyFrameImpl(*sel, cd.fe0, to, kb, km); cd.fe0 = to; tlSel_.clear(); tlSel_.push_back(km >= 0 ? KeyRef{1, km, to} : KeyRef{kb >= 0 ? 2 : 0, kb, to}); tlSelObj_ = sel->id; scene.evaluate(frameF_); }
            } else if (fxObj) {
                int ns = sel->fxStart, ne = sel->fxEnd;
                if (cd.state == 1) {
                    const int d = std::max(a - cd.a0, (int)std::lround((ui.px() - ui.downX()) / pxPer));
                    ns = cd.a0 + d; ne = cd.b0 + d;
                } else if (cd.state == 2) { ns = std::min(frameAt(ui.px()), cd.b0 - 1); ne = cd.b0; }
                else { ne = std::max(frameAt(ui.px()), cd.a0 + 1); ns = cd.a0; }
                if (ns != sel->fxStart || ne != sel->fxEnd) { sel->fxStart = ns; sel->fxEnd = ne; scene.resetEffects(); scene.simulateTo(curFrame()); }
            }
        }
        if (fxObj && !ignore && ui.tapOn(zBar, bar.intersect(track))) {   // полоса эффекта: меню только по двойному тапу
            if (blockDoubleTap(1, sel->id)) objectBlockMenu(sel->id, sel->fxStart, sel->fxEnd);
        }
        for (auto& d : zDots)
            if (!ignore && ui.tapOn(d.second, keyHit(d.first))) {
                playing_ = false; gotoFrame(d.first);
                tlSel_.clear(); if (!fxObj) tlSel_.push_back(km >= 0 ? KeyRef{1, km, d.first} : KeyRef{kb >= 0 ? 2 : 0, kb, d.first}); tlSelObj_ = sel->id;
            }
        if (ui.record) for (auto& d : zDots) ui.rects.emplace("tl:key" + std::to_string(d.first), keyHit(d.first));
    }

    // ---- бегунок: синяя линия и флажок с номером кадра ----
    {
        const float xx = fx((float)cf);
        if (xx >= areaX - 2 * S && xx <= areaR + 2 * S) {
            g.line(xx, rulerY + rulerH - 3 * S, xx, trackY + trackH, 2.f * S, cBlue);
            const std::string num = std::to_string(cf);
            const float fw = std::max(28 * S, g.textWidth(num, 11.5f * S) + 12 * S);
            Rect flag(clampf(xx - fw * 0.5f, areaX, areaR - fw), rulerY + 2 * S, fw, rulerH - 4 * S);
            g.rect(flag, cBlue, 6 * S);
            textC(num, flag.cx(), flag.cy() + 4.f * S, 11.5f * S, Col(1, 1, 1, 1));
            if (ui.record) ui.rects["tl:flag"] = flag;
        }
    }
}

void App::gotoNextKey() {
    Object* o = scene.find(scene.selected);
    if (!o) { toast("Выберите объект"); return; }
    int cf = curFrame();
    for (int f : keyFrames(*o, o->type == ObjType::Model && o->anim && selBone_ >= 0 ? selBone_ : -1)) {
        if (f > cf) { playing_ = false; gotoFrame(f); clipSel_ = o->id; return; }
    }
    toast("Дальше ключей нет");
}

}  // namespace eng
