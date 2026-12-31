// Экраны PrismLab: верхняя панель, таймлайн, вкладки, панели свойств, окна ввода.
#include <cmath>
#include <cstdio>

#include "app.h"
#include "i18n.h"
#include "image.h"
#include "log.h"

namespace eng {

static const char* kFxNames[] = {"Огонь", "Дым", "Вспышка выстрела", "Взрыв", "Искры", "Кровь", "Разбитое стекло"};

Icon typeIcon(const Object& o) {
    switch (o.type) {
        case ObjType::Model: return Icon::Cube;
        case ObjType::Light: return o.light == LightKind::Sun ? Icon::Sun : (o.light == LightKind::Spot ? Icon::Bolt : Icon::Bulb);
        case ObjType::Camera: return Icon::Camera;
        case ObjType::Effect:
            switch (o.fx) {
                case FxKind::Fire: return Icon::Flame;
                case FxKind::Smoke: return Icon::Smoke;
                case FxKind::Muzzle: return Icon::Bolt;
                case FxKind::Explosion: return Icon::Flame;
                case FxKind::Blood: return Icon::Drop;
                case FxKind::Glass: return Icon::Glass;
                case FxKind::Break: return Icon::Cube;
                case FxKind::Lightning: return Icon::Bolt;
                case FxKind::Dust: return Icon::Smoke;
                default: return Icon::Sparks;
            }
    }
    return Icon::Cube;
}

static std::string fmtNum(float v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.4f", v);
    std::string s = b;
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    if (s.empty() || s == "-") s = "0";
    return s;
}

static uint32_t upperCp(uint32_t c) {
    if (c >= 'a' && c <= 'z') return c - 32;
    if (c >= 0x430 && c <= 0x44F) return c - 0x20;
    if (c == 0x451) return 0x401;
    return c;
}
static std::string utf8(uint32_t c) {
    std::string s;
    if (c < 0x80) s += (char)c;
    else if (c < 0x800) { s += (char)(0xC0 | (c >> 6)); s += (char)(0x80 | (c & 63)); }
    else { s += (char)(0xE0 | (c >> 12)); s += (char)(0x80 | ((c >> 6) & 63)); s += (char)(0x80 | (c & 63)); }
    return s;
}
static void popUtf8(std::string& s) {
    while (!s.empty() && (((unsigned char)s.back()) & 0xC0) == 0x80) s.pop_back();
    if (!s.empty()) s.pop_back();
}

// ============================================================ формы
Rect App::row(float hDp) {
    Rect r(form_.x, form_.y, form_.w, ui.dp(hDp));
    form_.y += ui.dp(hDp + 6.f);
    return r;
}

Rect App::cell(const Rect& r, int i, int n, float gapDp) {
    float g = ui.dp(gapDp), w = (r.w - g * (n - 1)) / n;
    return Rect(r.x + i * (w + g), r.y, w, r.h);
}

ScrollState& App::scrollOf(Tab t) {
    switch (t) {
        case Tab::Scene: return scrollScene_;
        case Tab::Object: return scrollObj_;
        case Tab::Bones: return scrollBones_;
        case Tab::Physics: return scrollPhys_;
        case Tab::Fx: return scrollFx_;
        case Tab::Anim: return scrollAnim_;
        case Tab::Audio: return scrollAudio_;
        default: return scrollRender_;
    }
}

void App::sectionLabel(const std::string& s) {
    form_.y += ui.dp(4);
    if (!jumpTo_.empty() && s.compare(0, jumpTo_.size(), jumpTo_) == 0) {  // переход из нижней панели к нужному разделу
        ScrollState& sc = scrollOf(tab_);
        float want = rPanel_.y + 44 * ui.S + 6 * ui.S;
        sc.off = std::max(0.f, sc.off + (form_.y - want));
        sc.vel = 0.f;
        jumpHit_ = true;
    }
    Rect r = row(22);
    ui.label(r, s, 12, theme::accent2, 0);
    ui.g.rect(Rect(r.x, r.b() + ui.dp(1), r.w, ui.dp(1)), theme::line, 0);
    form_.y += ui.dp(2);
}

void App::beginEdit() {
    if (!editStarted_) { scene.pushUndo(); editStarted_ = true; }
    autoSaveDirty_ = true;
}

bool App::slide(const Rect& r, const std::string& label, float& v, float lo, float hi, const char* fmt, float perDp, std::function<void(float)> apply) {
    WRes res = ui.slider(r, label, v, lo, hi, fmt, hi > lo, perDp / std::max(0.1f, ui.S));
    if (res == WRes::Tapped) { editNumber(label, v, apply); return false; }
    return res == WRes::Changed;
}

void App::propF(Object& o, const std::string& label, std::function<float&(Object&)> ref, float lo, float hi, const char* fmt, float perDp) {
    float v = ref(o);
    int id = o.id;
    auto apply = [this, id, ref, lo, hi](float nv) {
        Object* ob = scene.find(id);
        if (!ob) return;
        beginEdit();
        if (hi > lo) nv = clampf(nv, lo, hi);
        ref(*ob) = nv;
    };
    Rect r = row(38);
    float rng = hi > lo ? (hi - lo) : 0.f;
    if (slide(r, label, v, lo, hi, fmt, perDp > 0 ? perDp : rng / std::max(1.f, r.w / ui.S), apply)) apply(v);
}

void App::editNumber(const std::string& title, float cur, std::function<void(float)> cb) {
    modal_ = Modal();
    modal_.kind = Modal::Keypad;
    modal_.title = title;
    modal_.buf = fmtNum(cur);
    modal_.first = true;
    modal_.onText = [cb](const std::string& s) { cb((float)std::atof(s.c_str())); };
}

void App::editText(const std::string& title, const std::string& cur, std::function<void(const std::string&)> cb) {
    modal_ = Modal();
    modal_.kind = Modal::Text;
    modal_.ru = lang() == Lang::RU;  // раскладка клавиатуры по языку интерфейса
    modal_.title = title;
    modal_.buf = cur;
    modal_.first = true;
    modal_.onText = cb;
}

void App::pickList(const std::string& title, const std::vector<std::string>& items, std::function<void(int)> cb, const std::vector<Icon>& icons) {
    modal_ = Modal();
    modal_.kind = Modal::List;
    modal_.title = title;
    modal_.items = items;
    modal_.icons = icons;
    modal_.onPick = cb;
}

void App::confirm(const std::string& title, const std::string& msg, std::function<void()> yes, const std::string& yesLabel) {
    modal_ = Modal();
    modal_.kind = Modal::Confirm;
    modal_.title = title;
    modal_.msg = msg;
    modal_.onYes = yes;
    modal_.yesLabel = yesLabel;
}

// ============================================================ меню
void App::openMainMenu() {
    pickList("PrismLab", {"Новый проект", "Импортировать модель…", "Открыть проект из файла…", "Настройки и темы…", "О PrismLab"},
             [this](int i) {
                 switch (i) {
                     case 0: openNewProject(); break;
                     case 1: if (plat.importModels) { newProject(); plat.importModels(); } else toast("Импорт недоступен"); break;
                     case 2: openProjectFilePicker(); break;
                     case 3: openSettings(); break;
                     default:
                         modal_ = Modal();
                         modal_.kind = Modal::Info;
                         modal_.title = "PrismLab";
                         modal_.msg = "Сцены и анимация на телефоне: импорт моделей OBJ, GLB/glTF и STL, ключевые кадры, кости и позы, физика, огонь, дым, кровь, вспышки выстрелов и взрывы, экспорт PNG и MP4.\nПроект .proj из Prisma 3D не открывается напрямую: в Prisma 3D выберите экспорт glTF (.gltf вместе с .bin и текстурами) или OBJ и импортируйте сюда.";
                         break;
                 }
             },
             {Icon::Plus, Icon::Model, Icon::Folder, Icon::Palette, Icon::Gear});
}

void App::openAddMenu() { openLibrary(); }

void App::addFxMenu() {
    pickList("Добавить эффект",
             {"Огонь", "Дым", "Искры", "Выстрел: пистолет", "Выстрел: дробовик", "Выстрел: автомат (очередь)", "Взрыв", "Кровь: брызги", "Кровь: течёт", "Разбить стекло",
              "Разрушение предмета", "Молния с неба", "Электрическая дуга", "Ударная волна", "Магическая аура", "Исцеление", "Заряд энергии", "Росчерк оружия", "Портал", "Облако пыли"},
             [this](int k) { addItem(k < 10 ? 9 + k : 25 + (k - 10)); },
             {Icon::Flame, Icon::Smoke, Icon::Sparks, Icon::Bolt, Icon::Bolt, Icon::Bolt, Icon::Flame, Icon::Drop, Icon::Drop, Icon::Glass,
              Icon::Cube, Icon::Bolt, Icon::Bolt, Icon::Sparks, Icon::Sparks, Icon::Sparks, Icon::Sparks, Icon::Sparks, Icon::Sparks, Icon::Smoke});
}

void App::addItem(int i) {
    scene.pushUndo();
    autoSaveDirty_ = true;
    int id = -1;
    switch (i) {
        case 0: if (plat.importModels) plat.importModels(); else toast("Импорт недоступен"); return;
        case 1: id = scene.addPrimitive("cube"); break;
        case 2: id = scene.addPrimitive("sphere"); break;
        case 3: id = scene.addPrimitive("cylinder"); break;
        case 4: id = scene.addPrimitive("cone"); break;
        case 5: id = scene.addPrimitive("plane"); break;
        case 6: id = scene.addLight(LightKind::Sun); break;
        case 7: id = scene.addLight(LightKind::Point); break;
        case 8: id = scene.addCamera(); break;
        case 9: id = scene.addEffect(FxKind::Fire); break;
        case 10: id = scene.addEffect(FxKind::Smoke); break;
        case 11: id = scene.addEffect(FxKind::Sparks); break;
        case 12: case 13: case 14: {
            id = scene.addEffect(FxKind::Muzzle);
            if (Object* e = scene.find(id)) {
                e->fxVariant = i - 12;
                e->fxRate = i == 14 ? 3 : 0;
                e->fxEnd = e->fxStart + (i == 14 ? 18 : 8);
            }
            break;
        }
        case 15: id = scene.addEffect(FxKind::Explosion); break;
        case 16: case 17: {
            id = scene.addEffect(FxKind::Blood);
            if (Object* e = scene.find(id)) {
                e->fxVariant = i - 16;
                e->fxEnd = e->fxStart + (i == 17 ? 36 : 14);
            }
            break;
        }
        case 18: id = scene.addEffect(FxKind::Glass); break;
        case 19: id = scene.addLight(LightKind::Spot); break;
        case 20: id = scene.addGlass(); break;
        case 21: id = scene.addVideoScreen(true); break;
        case 22: id = scene.addVideoScreen(false); break;
        case 23: id = scene.addPrimitive("r6"); break;
        case 24: id = scene.addText("Текст", 0xFFFFFF); break;
        case 25: id = scene.addEffect(FxKind::Break); break;
        case 26: case 27: { id = scene.addEffect(FxKind::Lightning); if (Object* e = scene.find(id)) e->fxVariant = i - 26; break; }
        case 28: id = scene.addEffect(FxKind::Shockwave); break;
        case 29: case 30: case 31: { id = scene.addEffect(FxKind::Aura); if (Object* e = scene.find(id)) { e->fxVariant = i - 29; if (i == 30) { e->fxColor[0] = 0.4f; e->fxColor[1] = 1.f; e->fxColor[2] = 0.55f; } if (i == 31) { e->fxColor[0] = 1.f; e->fxColor[1] = 0.82f; e->fxColor[2] = 0.35f; } } break; }
        case 32: id = scene.addEffect(FxKind::Slash); break;
        case 33: id = scene.addEffect(FxKind::Portal); break;
        case 34: id = scene.addEffect(FxKind::Dust); break;
    }
    uploadPending();
    if (id >= 0) {
        // новые объекты появляются в точке, на которую смотрит камера вида
        Object* o = scene.find(id);
        if (o && i != 8 && i != 6 && i != 18 && i != 25) {
            Vec3 t, r, s;
            scene.localTRS(*o, t, r, s);
            if (o->type == ObjType::Model || o->type == ObjType::Effect || o->type == ObjType::Light) {
                t.x = target_.x; t.z = target_.z;
                if (o->type == ObjType::Light) t.y = target_.y + 2.f;
                scene.setLocal(id, t, r, s);
            }
        }
        scene.selected = id;
        scene.resetEffects();
        scene.simulateTo(curFrame());
        if (i == 8) { Object* c = scene.find(id); if (c) { View v = currentView(1.f); scene.setWorld(id, inverse(v.view)); } }
        if (o && o->type == ObjType::Effect) tab_ = Tab::Fx;
    }
}

// ============================================================ верх, вьюпорт
void App::drawTopBar() {
    // Плавающие кнопки поверх сцены: слева «Домой», справа «Сбросить вид» и «Экспорт». Остальное - в пилюле объекта, нижней панели и «Ещё».
    Gfx& g = ui.g;
    float S = ui.S;
    float bs = (land_ ? 40 : 44) * S, m = 8 * S;
    auto back = [&](const Rect& r) { g.rect(r, theme::overlay, 12 * S); g.stroke(r, theme::line, 12 * S, 1.f * S); };
    Rect home(rVP_.x + m, rVP_.y + m, bs, bs);
    Rect share(rVP_.r() - m - bs, rVP_.y + m, bs, bs);
    Rect reset(share.x - 6 * S - bs, rVP_.y + m, bs, bs);
    if (ui.record) { ui.rects.emplace("top:home", home); ui.rects.emplace("top:reset", reset); ui.rects.emplace("top:share", share); }
    back(home); back(reset); back(share);
    if (ui.iconBtn(home, Icon::Home, false, nullptr, false)) { goHome(); return; }
    if (ui.iconBtn(reset, Icon::Refresh, false, nullptr, false)) { camView_ = false; viewPreset(5); toast("Вид сброшен"); }
    if (ui.iconBtn(share, Icon::Share, false, nullptr, false)) exportMenu();
    drawObjectPill();
}

void App::exportMenu() {
    int n = scene.proj.frameEnd - scene.proj.frameStart + 1;
    pickList("Экспорт из камеры",
             {"Кадр PNG (текущий)", "Видео MP4 (" + std::to_string(n) + " кадров)", "Анимация скелета GLB (для Godot)…", "Roblox (.rbxm)…", "Настройки рендера…"},
             [this](int i) {
                 if (i == 0) startStillExport();
                 else if (i == 1) videoRangeDialog();
                 else if (i == 2) skeletalExportMenu();
                 else if (i == 3) robloxExportMenu();
                 else tab_ = Tab::Render;
             },
             {Icon::Image, Icon::Film, Icon::Rig, Icon::Model, Icon::Gear});
}

bool App::boneScreenPos(const Object& o, int node, float& sx, float& sy) const {
    if (!o.anim || node < 0 || node >= (int)o.anim->world.size()) return false;
    return project(transformPoint(o.world * o.fit * o.anim->world[node], {0, 0, 0}), sx, sy);
}

bool App::boneAtScreen(float x, float y, int& node) const {
    const Object* o = scene.find(scene.selected);
    if (!o || o->type != ObjType::Model || !o->anim) return false;
    const bool ctl = settings.boneStyle == 1;
    float best = ui.dp(30);
    node = -1;
    for (int n : scene.boneNodes(*o)) {
        if (ctl && n != selBone_ && scene.isTrunkBone(*o, n) && !scene.boneHasVerts(*o, n)) continue;   // технический узел не рисуется
        float sx, sy;
        if (!boneScreenPos(*o, n, sx, sy)) continue;
        float d = std::hypot(sx - x, sy - y);
        if (d < best) { best = d; node = n; }
    }
    if (ctl) {   // ленты-контроллеры: касание контура тоже выбирает кость
        float bestR = best < ui.dp(16) ? best : ui.dp(16);
        std::vector<Vec3> la, lb;
        for (int n : scene.boneNodes(*o)) {
            if (!scene.boneController(*o, n, la, lb)) continue;
            for (const std::vector<Vec3>* loop : {&la, &lb})
                for (size_t i = 0; i < loop->size(); i++) {
                    float ax, ay, bx, by;
                    if (!project((*loop)[i], ax, ay) || !project((*loop)[(i + 1) % loop->size()], bx, by)) continue;
                    const float dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
                    const float t = l2 > 1e-6f ? std::max(0.f, std::min(1.f, ((x - ax) * dx + (y - ay) * dy) / l2)) : 0.f;
                    const float d = std::hypot(ax + dx * t - x, ay + dy * t - y);
                    if (d < bestR) { bestR = d; node = n; }
                }
        }
    }
    return node >= 0;
}

Col App::controllerColor(const Object& o, int node) const {
    if (node == selBone_) return Col(1.f, 0.596f, 0.f, 1.f);                    // #FF9800
    const int side = scene.boneSide(o, node);
    if (side == 1) return Col(0.878f, 0.235f, 0.235f, 1.f);                     // правая #E03C3C
    if (side == 2) return Col(0.176f, 0.478f, 0.898f, 1.f);                     // левая #2D7AE5
    return Col(0.910f, 0.910f, 0.910f, 1.f);                                    // центр #E8E8E8
}

void App::drawBoneOverlay() {
    const Object* o = scene.find(scene.selected);
    if (!o || o->type != ObjType::Model || !o->anim || !o->visibleNow) return;
    if (!showBones_ && tab_ != Tab::Bones) return;
    const Model& m = *scene.models[o->model].model;
    std::vector<int> bones = scene.boneNodes(*o);
    if (bones.empty()) return;
    Gfx& g = ui.g;
    float S = ui.S;
    g.pushClip(viewRect_);
    std::vector<char> isBone(m.nodes.size(), 0);
    for (int n : bones) isBone[n] = 1;
    int cf = curFrame();
    const int style = settings.boneStyle;   // 0 пирамидки, 1 рамки, 2 линии, 3 скрыть
    auto wpos = [&](int n) { return transformPoint(o->world * o->fit * o->anim->world[(size_t)n], {0, 0, 0}); };
    auto parentBone = [&](int n) {
        int p = m.nodes[n].parent;
        while (p >= 0 && !isBone[p]) p = m.nodes[p].parent;
        return p;
    };
    const Col boxLine(0.278f, 0.447f, 0.702f, 1.f);   // #4772B3
    const Col boxSel(0.910f, 0.490f, 0.051f, 1.f);    // #E87D0D
    if (style == 2) {
        // линии: по умолчанию только точки; линии к родителю включаются в настройках, у выбранной кости линия есть всегда
        for (int n : bones) {
            if (!settings.boneLines && n != selBone_) continue;
            float sx, sy;
            if (!boneScreenPos(*o, n, sx, sy)) continue;
            int p = parentBone(n);
            if (p >= 0) {
                float px, py;
                if (boneScreenPos(*o, p, px, py)) {
                    float dx = sx - px, dy = sy - py, len = std::hypot(dx, dy);
                    if (len > 1.f) {
                        bool selB = n == selBone_;
                        Col c = selB ? theme::orange : Col(1.f, 1.f, 1.f, 1.f);
                        g.line(px, py, sx, sy, (selB ? 2.4f : 1.6f) * S, Col(0.f, 0.f, 0.f, 0.35f));   // тёмная подложка: белая линия читается на любом фоне
                        g.line(px, py, sx, sy, (selB ? 1.8f : 1.1f) * S, c.alpha(selB ? 0.95f : 0.9f));
                    }
                }
            }
        }
    } else if (style == 0) {
        // пирамидки (октаэдр): от сустава кости к дочерней кости, внутри своей части тела; половинки разной яркости дают объём
        for (int n : bones) {
            Vec3 hw, tw;
            if (!scene.boneSegment(*o, n, hw, tw)) continue;   // корень и технические узлы без вершин пирамидок не имеют
            float sx, sy, px, py;
            if (!project(tw, sx, sy) || !project(hw, px, py)) continue;
            float dx = sx - px, dy = sy - py, len = std::hypot(dx, dy);
            if (len < 3.f * S) continue;
            float nx = -dy / len, ny = dx / len;
            float w = std::max(2.5f * S, std::min(len * 0.16f, 13.f * S));
            float mx = px + dx * 0.18f, my = py + dy * 0.18f;
            bool selB = n == selBone_;
            Col base = selB ? theme::orange : Col(0.62f, 0.72f, 0.88f, 1.f);
            g.tri(px, py, mx + nx * w, my + ny * w, sx, sy, base.alpha(selB ? 0.78f : 0.5f));
            g.tri(px, py, mx - nx * w, my - ny * w, sx, sy, Col(base.r * 0.55f, base.g * 0.55f, base.b * 0.55f, selB ? 0.78f : 0.5f));
            Col ln = selB ? Col(1.f, 0.85f, 0.55f, 0.95f) : Col(0.08f, 0.1f, 0.16f, 0.8f);
            float lw = (selB ? 1.6f : 1.1f) * S;
            g.line(px, py, mx + nx * w, my + ny * w, lw, ln); g.line(px, py, mx - nx * w, my - ny * w, lw, ln);
            g.line(mx + nx * w, my + ny * w, sx, sy, lw, ln); g.line(mx - nx * w, my - ny * w, sx, sy, lw, ln);
            g.line(mx + nx * w, my + ny * w, mx - nx * w, my - ny * w, lw * 0.8f, ln);
        }
    } else if (style == 1) {
        // контроллеры: горизонтальные ленты вокруг конечностей и торса, нимб над головой, плашки под стопами
        std::vector<Vec3> la, lb;
        for (int pass = 0; pass < 2; pass++)   // выбранная рисуется поверх остальных
            for (int n : bones) {
                if ((n == selBone_) != (pass == 1) || !scene.boneController(*o, n, la, lb)) continue;
                const Col col = controllerColor(*o, n);
                const bool selB = n == selBone_;
                const size_t cnt = la.size();
                std::vector<float> ax(cnt), ay(cnt), bx(cnt), by(cnt);
                bool ok = true;
                for (size_t i = 0; i < cnt; i++) ok = ok && project(la[i], ax[i], ay[i]) && project(lb[i], bx[i], by[i]);
                if (!ok) continue;
                for (size_t i = 0; i < cnt; i++) {
                    const size_t j = (i + 1) % cnt;
                    g.quadFill(ax[i], ay[i], ax[j], ay[j], bx[j], by[j], bx[i], by[i], col.alpha(selB ? 0.55f : 0.34f));
                }
                const float lw = (selB ? 2.2f : 1.4f) * S;
                for (size_t i = 0; i < cnt; i++) {
                    const size_t j = (i + 1) % cnt;
                    g.line(ax[i], ay[i], ax[j], ay[j], lw, col.alpha(0.97f));
                    g.line(bx[i], by[i], bx[j], by[j], lw, col.alpha(0.97f));
                }
                for (size_t q = 0; q < 4; q++) {   // четыре вертикальных ребра, без диагоналей
                    const size_t i = q * cnt / 4;
                    g.line(ax[i], ay[i], bx[i], by[i], lw, col.alpha(0.97f));
                }
            }
        for (const IkChain& c : o->ik) {   // IK стопы: плоская прямоугольная пластина на уровне подошвы
            if (!c.enabled || c.kind != 0) continue;
            Vec3 T, P, q[4];
            scene.ikTargetsAt(c, (float)cf, T, P);
            if (!scene.footPlate(*o, c, T, q)) continue;
            const Col col = c.tip == selBone_ ? Col(1.f, 0.596f, 0.f, 1.f) : controllerColor(*o, c.tip);
            float x[4], y[4];
            bool ok = true;
            for (int i = 0; i < 4; i++) ok = ok && project(q[i], x[i], y[i]);
            if (!ok) continue;
            g.quadFill(x[0], y[0], x[1], y[1], x[2], y[2], x[3], y[3], col.alpha(0.3f));
            for (int i = 0; i < 4; i++) g.line(x[i], y[i], x[(i + 1) % 4], y[(i + 1) % 4], 2.f * S, col.alpha(0.97f));
        }
    }
    for (int n : bones) {
        if (style == 3 || style == 1) break;   // в режиме «Контроллеры» точки суставов не рисуются: только ленты и нимб
        float sx, sy;
        if (!boneScreenPos(*o, n, sx, sy)) continue;
        bool sel = n == selBone_;
        bool keyed = scene.boneHasKey(*o, n, cf);
        bool any = false;
        for (auto& tr : o->boneTracks) if (tr.node == n && !tr.keys.empty()) any = true;
        float r = (sel ? 8.f : (style == 0 ? 5.2f : 4.2f)) * S;
        Col fill = sel ? theme::orange : (keyed ? theme::keyCol : (any ? Col(1.f, 0.85f, 0.4f, 0.95f) : (style == 0 ? Col(0.78f, 0.86f, 1.f, 0.98f) : Col(1.f, 1.f, 1.f, 0.98f))));
        g.circle(sx, sy, r + 1.2f * S, Col(0.02f, 0.02f, 0.03f, sel ? 0.85f : 0.55f));
        g.circle(sx, sy, r, sel ? fill : fill.alpha(0.8f));
        if (style == 0) g.circle(sx - r * 0.3f, sy - r * 0.3f, r * 0.35f, Col(1.f, 1.f, 1.f, 0.55f));   // блик шара сустава
        if (sel) g.ring(sx, sy, r + 6 * S, 1.8f * S, theme::orange.alpha(0.9f));
    }
    drawIkHandles(*o);
    // подпись выбранной кости
    if (selBone_ >= 0 && selBone_ < (int)m.nodes.size()) {
        float sx, sy;
        if (boneScreenPos(*o, selBone_, sx, sy)) {
            std::string nm = m.nodes[selBone_].name.empty() ? "кость " + std::to_string(selBone_) : m.nodes[selBone_].name;
            float fs = 12 * S, w = g.textWidth(nm, fs) + 16 * S;
            Rect r(std::min(std::max(viewRect_.x + 4 * S, sx - w * 0.5f), viewRect_.r() - w - 4 * S), sy - 40 * S, w, 22 * S);
            g.rect(r, theme::overlay.alpha(1.2f), 11 * S);
            g.textIn(r, nm, fs, theme::text, 1);
        }
    }
    g.popClip();
}

// Цель и полюс IK: цель - кольцо с крестом (жёлтое, если на кадре есть ключ), полюс - сфера с линией от колена/локтя.
void App::drawIkHandles(const Object& o) {
    if (o.ik.empty()) return;
    Gfx& g = ui.g;
    float S = ui.S;
    int cf = curFrame();
    for (size_t i = 0; i < o.ik.size(); i++) {
        const IkChain& c = o.ik[i];
        if (!c.enabled) continue;
        Vec3 T, P;
        scene.ikTargetsAt(c, (float)cf, T, P);
        bool key = scene.ikKeyAt(o, (int)i, cf);
        float tx, ty;
        if (project(T, tx, ty)) {
            Col col = key ? Col(0.898f, 0.722f, 0.133f, 1.f) : Col(0.35f, 0.95f, 0.75f, 1.f);   // ключ - #E5B822
            g.circle(tx, ty, 12 * S, Col(0.f, 0.f, 0.f, 0.35f));
            g.ring(tx, ty, 11 * S, 2.2f * S, col);
            g.line(tx - 16 * S, ty, tx + 16 * S, ty, 1.4f * S, col.alpha(0.9f));
            g.line(tx, ty - 16 * S, tx, ty + 16 * S, 1.4f * S, col.alpha(0.9f));
        }
        if (scene.ikHasPole(o, c)) {
            float px, py, bx, by;
            if (project(P, px, py)) {
                int mid = scene.ikLimb(o, c.tip).mid;
                if (boneScreenPos(o, mid, bx, by)) {
                    float dx = px - bx, dy = py - by, len = std::max(1.f, std::hypot(dx, dy));
                    for (float d = 0; d < len; d += 12 * S) g.line(bx + dx / len * d, by + dy / len * d, bx + dx / len * std::min(len, d + 6 * S), by + dy / len * std::min(len, d + 6 * S), 1.3f * S, Col(0.85f, 0.4f, 0.95f, 0.8f));
                }
                g.circle(px, py, 9 * S, Col(0.f, 0.f, 0.f, 0.35f));
                g.circle(px, py, 7.5f * S, Col(0.85f, 0.4f, 0.95f, 0.95f));
                g.circle(px - 2.2f * S, py - 2.2f * S, 2.6f * S, Col(1.f, 1.f, 1.f, 0.6f));
            }
        }
    }
}

bool App::ikHandleAt(float x, float y, int& chain, int& which) const {
    const Object* o = scene.find(scene.selected);
    if (!o || o->type != ObjType::Model || camView_) return false;
    float best = ui.dp(30);
    bool hit = false;
    int cf = curFrame();
    for (size_t i = 0; i < o->ik.size(); i++) {
        const IkChain& c = o->ik[i];
        if (!c.enabled) continue;
        Vec3 T, P;
        scene.ikTargetsAt(c, (float)cf, T, P);
        float sx, sy;
        if (project(T, sx, sy)) { float d = std::hypot(sx - x, sy - y); if (d < best) { best = d; chain = (int)i; which = 1; hit = true; } }
        if (scene.ikHasPole(*o, c) && project(P, sx, sy)) { float d = std::hypot(sx - x, sy - y); if (d < best) { best = d; chain = (int)i; which = 2; hit = true; } }
    }
    return hit;
}

void App::drawViewportOverlay() {
    Gfx& g = ui.g;
    float S = ui.S;
    if (camView_) {
        Rect cv = cameraViewRect();
        g.rect(Rect(rVP_.x, rVP_.y, rVP_.w, cv.y - rVP_.y), theme::bg, 0);
        g.rect(Rect(rVP_.x, cv.b(), rVP_.w, rVP_.b() - cv.b()), theme::bg, 0);
        g.rect(Rect(rVP_.x, cv.y, cv.x - rVP_.x, cv.h), theme::bg, 0);
        g.rect(Rect(cv.r(), cv.y, rVP_.r() - cv.r(), cv.h), theme::bg, 0);
        g.stroke(cv, theme::accent2.alpha(0.7f), 0, 1.5f * S);
    } else {
        drawBoneOverlay();
    }
    if (placeFx_ >= 0) {  // подсказка режима установки эффекта
        const Object* fx = scene.find(placeFx_);
        if (!fx) placeFx_ = -1;
        else {
            std::string msg = "Коснитесь модели — сюда встанет «" + fx->name + "»";
            float fs = 13 * S, w = g.textWidth(msg, fs) + 100 * S, h = 38 * S;
            Rect r(rVP_.x + (rVP_.w - w) * 0.5f, rVP_.y + 64 * S, w, h);
            g.rect(r, theme::popup, 12 * S);
            g.stroke(r, theme::accent, 12 * S, 1.5f * S);
            g.text(msg, r.x + 14 * S, r.y + 24 * S, fs, theme::text);
            Rect cb(r.r() - 78 * S, r.y + 4 * S, 72 * S, h - 8 * S);
            if (ui.button(cb, "Отмена", 0, 12)) placeFx_ = -1;
        }
    }
    drawMultiChip();
    const Object* sel = scene.find(scene.selected);
    if (sel && sel->type == ObjType::Camera) {
        float w = 150 * S;
        Rect r(rVP_.r() - 8 * S - w, rVP_.b() - 100 * S, w, 40 * S);
        if (ui.button(r, "Камера = вид", 0, 12.5f)) alignCameraToView();
        if (sel->id != scene.activeCamera) {
            Rect r2(r.x, r.y + 46 * S, w, 40 * S);
            if (ui.button(r2, "Сделать активной", 1, 12.5f)) { scene.pushUndo(); scene.activeCamera = sel->id; }
        }
    }
    // подпись внизу: подсказка режима «вид из камеры» (имя объекта теперь в пилюле сверху)
    if (camView_) {
        std::string cap = "Вид из камеры · тяните: поворот, щипок: приближение";
        float fs = 13 * S, w = std::min(rVP_.w - 16 * S, g.textWidth(cap, fs) + 24 * S);
        Rect r(rVP_.cx() - w * 0.5f, rVP_.b() - 36 * S, w, 28 * S);
        g.rect(r, theme::overlay, 14 * S);
        g.textIn(r, g.fit(cap, fs, w - 14 * S), fs, theme::text, 1);
    }
}

// ============================================================ таймлайн
// Дорожки: «Положение тела» (ключи объекта целиком), «Кости» (по дорожке на каждую кость), события, эффект.
// Ключи: выбрать (тап), выбрать несколько (режим «Выбор» или рамка), перенести, копировать/вставить, дублировать,
// сменить плавность, удалить. Масштаб щипком, сдвиг двумя пальцами.
namespace {
struct TLRow {
    int kind = 0;  // 0 тело, 1 свёртка костей, 2 кость, 3 эффект, 4 события (прицепы, клипы, видимость)
    int node = -1;
    std::string name;
    std::vector<int> fr;
    bool dim = false;
};

struct KeyData {
    int kind = 0, node = -1, frame = 1;
    TKey tk;
    BoneKey bk;
};

BoneTrack* trackOf(Object& o, int node, bool create) {
    for (auto& tr : o.boneTracks) if (tr.node == node) return &tr;
    if (!create) return nullptr;
    o.boneTracks.push_back(BoneTrack());
    o.boneTracks.back().node = node;
    return &o.boneTracks.back();
}

bool peekKey(Object& o, int kind, int node, int frame, KeyData& out) {
    out.kind = kind; out.node = node; out.frame = frame;
    if (kind == 0) {
        for (auto& k : o.keys) if (k.frame == frame) { out.tk = k; return true; }
    } else if (kind == 1) {
        for (auto& x : o.meshXf) if (x.mesh == node) for (auto& k : x.keys) if (k.frame == frame) { out.tk = k; return true; }
    } else if (kind == 2) {
        if (BoneTrack* tr = trackOf(o, node, false))
            for (auto& k : tr->keys) if (k.frame == frame) { out.bk = k; return true; }
    }
    return false;
}

bool takeKey(Object& o, int kind, int node, int frame, KeyData& out) {
    if (!peekKey(o, kind, node, frame, out)) return false;
    if (kind == 0) {
        o.keys.erase(std::remove_if(o.keys.begin(), o.keys.end(), [&](const TKey& k) { return k.frame == frame; }), o.keys.end());
    } else if (kind == 1) {
        for (auto& x : o.meshXf) if (x.mesh == node) x.keys.erase(std::remove_if(x.keys.begin(), x.keys.end(), [&](const TKey& k) { return k.frame == frame; }), x.keys.end());
    } else {
        BoneTrack* tr = trackOf(o, node, false);
        tr->keys.erase(std::remove_if(tr->keys.begin(), tr->keys.end(), [&](const BoneKey& k) { return k.frame == frame; }), tr->keys.end());
    }
    return true;
}

void putKey(Object& o, const KeyData& kd, int frame) {
    if (kd.kind == 0) {
        o.keys.erase(std::remove_if(o.keys.begin(), o.keys.end(), [&](const TKey& k) { return k.frame == frame; }), o.keys.end());
        TKey k = kd.tk;
        k.frame = frame;
        o.keys.push_back(k);
        std::sort(o.keys.begin(), o.keys.end(), [](const TKey& a, const TKey& b) { return a.frame < b.frame; });
    } else if (kd.kind == 1) {
        for (auto& x : o.meshXf)
            if (x.mesh == kd.node) {
                x.keys.erase(std::remove_if(x.keys.begin(), x.keys.end(), [&](const TKey& k) { return k.frame == frame; }), x.keys.end());
                TKey k = kd.tk;
                k.frame = frame;
                x.keys.push_back(k);
                std::sort(x.keys.begin(), x.keys.end(), [](const TKey& a, const TKey& b) { return a.frame < b.frame; });
            }
    } else {
        BoneTrack* tr = trackOf(o, kd.node, true);
        tr->keys.erase(std::remove_if(tr->keys.begin(), tr->keys.end(), [&](const BoneKey& k) { return k.frame == frame; }), tr->keys.end());
        BoneKey k = kd.bk;
        k.frame = frame;
        tr->keys.push_back(k);
        std::sort(tr->keys.begin(), tr->keys.end(), [](const BoneKey& a, const BoneKey& b) { return a.frame < b.frame; });
    }
}
}  // namespace

bool App::tlIsSel(int kind, int node, int frame) const {
    for (const KeyRef& r : tlSel_) if (r.kind == kind && r.node == node && r.frame == frame) return true;
    return false;
}

void App::tlCopy() {
    Object* o = scene.find(scene.selected);
    if (!o || tlSel_.empty()) { toast("Сначала выберите ключи"); return; }
    int lo = 1 << 30;
    for (const KeyRef& r : tlSel_) lo = std::min(lo, r.frame);
    tlClip_.clear();
    for (const KeyRef& r : tlSel_) {
        KeyData kd;
        if (!peekKey(*o, r.kind, r.node, r.frame, kd)) continue;
        tlClip_.push_back({r.kind, r.node, r.frame - lo, kd.tk, kd.bk});
    }
    toast(tlClip_.empty() ? "Нечего копировать" : "Скопировано ключей: " + std::to_string(tlClip_.size()) + ". Выберите кадр и нажмите «Встав.»");
}

void App::tlPaste(int frame) {
    Object* o = scene.find(scene.selected);
    if (!o) return;
    if (tlClip_.empty()) { toast("Буфер пуст: выберите ключи и нажмите «Копир.»"); return; }
    bool isModel = o->type == ObjType::Model && o->model >= 0 && o->model < (int)scene.models.size() && scene.models[o->model].model;
    int nodes = isModel ? (int)scene.models[o->model].model->nodes.size() : 0;
    // ключи одной кости можно вставить на другую выбранную кость
    bool singleBone = true;
    int srcNode = -2;
    for (const TlClipItem& it : tlClip_) {
        if (it.kind != 2) { singleBone = false; break; }
        if (srcNode == -2) srcNode = it.node; else if (srcNode != it.node) singleBone = false;
    }
    int a = scene.proj.frameStart, b = scene.proj.frameEnd;
    beginEdit();
    tlSel_.clear();
    int done = 0, skipped = 0;
    for (const TlClipItem& it : tlClip_) {
        int f = frame + it.df;
        if (f < a || f > b) { skipped++; continue; }
        KeyData kd;
        kd.kind = it.kind; kd.node = it.node; kd.tk = it.tk; kd.bk = it.bk;
        if (it.kind == 2) {
            if (!isModel) { skipped++; continue; }
            if (singleBone && selBone_ >= 0) kd.node = selBone_;
            if (kd.node < 0 || kd.node >= nodes) { skipped++; continue; }
            // у кости ещё не было дорожки: нулевая поза на первом кадре, чтобы поза не «протекала» назад
            BoneTrack* tr = trackOf(*o, kd.node, false);
            if ((!tr || tr->keys.empty()) && f > a) {
                KeyData z; z.kind = 2; z.node = kd.node; z.bk.frame = a; z.bk.ease = 1;
                putKey(*o, z, a);
            }
        }
        putKey(*o, kd, f);
        tlSel_.push_back({kd.kind, kd.node, f});
        done++;
    }
    scene.evaluate(scene.frame());
    editStarted_ = false;
    scene.resetEffects(); scene.simulateTo(curFrame());
    toast(skipped ? "Вставлено: " + std::to_string(done) + ", за пределами шкалы: " + std::to_string(skipped) : "Вставлено ключей: " + std::to_string(done));
}

void App::tlDuplicate() {
    if (tlSel_.empty()) { toast("Сначала выберите ключи"); return; }
    int hi = -(1 << 30);
    for (const KeyRef& r : tlSel_) hi = std::max(hi, r.frame);
    tlCopy();
    tlPaste(hi + 1);
}

void App::tlDeleteSel() {
    Object* o = scene.find(scene.selected);
    if (!o || tlSel_.empty()) return;
    beginEdit();
    int n = 0;
    for (const KeyRef& r : tlSel_) { KeyData kd; if (takeKey(*o, r.kind, r.node, r.frame, kd)) n++; }
    tlSel_.clear();
    scene.evaluate(scene.frame());
    editStarted_ = false;
    scene.resetEffects(); scene.simulateTo(curFrame());
    toast("Удалено ключей: " + std::to_string(n));
}

int App::tlMoveSel(int delta) {
    Object* o = scene.find(scene.selected);
    if (!o || tlSel_.empty() || delta == 0) return 0;
    int a = scene.proj.frameStart, b = scene.proj.frameEnd;
    int lo = 1 << 30, hi = -(1 << 30);
    for (const KeyRef& r : tlSel_) { lo = std::min(lo, r.frame); hi = std::max(hi, r.frame); }
    delta = std::max(a - lo, std::min(b - hi, delta));
    if (delta == 0) return 0;
    std::vector<KeyData> taken;
    for (const KeyRef& r : tlSel_) { KeyData kd; if (takeKey(*o, r.kind, r.node, r.frame, kd)) taken.push_back(kd); }
    tlSel_.clear();
    for (const KeyData& kd : taken) {
        putKey(*o, kd, kd.frame + delta);
        tlSel_.push_back({kd.kind, kd.node, kd.frame + delta});
    }
    scene.evaluate(scene.frame());
    return delta;
}

void App::tlCycleEase() {
    Object* o = scene.find(scene.selected);
    if (!o || tlSel_.empty()) { toast("Сначала выберите ключи"); return; }
    int cur = 1;
    {
        KeyData kd;
        const KeyRef& r = tlSel_[0];
        if (peekKey(*o, r.kind, r.node, r.frame, kd)) cur = r.kind == 0 ? kd.tk.ease : kd.bk.ease;
    }
    int nx = (cur + 1) % 3;
    beginEdit();
    for (const KeyRef& r : tlSel_) {
        if (r.kind == 0) { for (auto& k : o->keys) if (k.frame == r.frame) k.ease = nx; }
        else if (BoneTrack* tr = trackOf(*o, r.node, false)) { for (auto& k : tr->keys) if (k.frame == r.frame) k.ease = nx; }
    }
    scene.evaluate(scene.frame());
    editStarted_ = false;
    static const char* nm[3] = {"Линейная: ровное движение", "Плавная: разгон и торможение", "Ступенька: скачок на следующий ключ"};
    toast(nm[nx]);
}

void App::tlSelectAll() {
    Object* o = scene.find(scene.selected);
    if (!o) return;
    tlSel_.clear();
    bool isModel = o->type == ObjType::Model;
    if (!(isModel && selBone_ >= 0)) for (auto& k : o->keys) tlSel_.push_back({0, -1, k.frame});
    if (isModel) for (auto& tr : o->boneTracks) for (auto& k : tr.keys) tlSel_.push_back({2, tr.node, k.frame});
}

void App::tlJumpKey(int dir) {
    Object* o = scene.find(scene.selected);
    if (!o) return;
    std::vector<int> fr;
    bool boneMode = o->type == ObjType::Model && selBone_ >= 0;
    if (boneMode) { for (auto& tr : o->boneTracks) if (tr.node == selBone_) for (auto& k : tr.keys) fr.push_back(k.frame); }
    else for (auto& k : o->keys) fr.push_back(k.frame);
    int cf = curFrame(), best = -1;
    for (int f : fr) {
        if (dir < 0 && f < cf && (best < 0 || f > best)) best = f;
        if (dir > 0 && f > cf && (best < 0 || f < best)) best = f;
    }
    if (best < 0) { toast(dir < 0 ? "Ключей слева нет" : "Ключей справа нет"); return; }
    playing_ = false;
    gotoFrame(best);
}

void App::drawTimeline() {
    Gfx& g = ui.g;
    float S = ui.S;
    g.rect(rTL_, theme::bg, 0);
    {   // шкала времени - скруглённая карточка с тонкой рамкой
        Rect card(rTL_.x + 3 * S, rTL_.y + 2 * S, rTL_.w - 6 * S, rTL_.h - 2 * S);
        g.rect(card, theme::panel, 16 * S);
        g.stroke(card, theme::line, 16 * S, 1.f * S);
    }
    float pad = 8 * S, bs = 34 * S, y = rTL_.y + 5 * S, x = rTL_.x + pad;
    bool wide = rTL_.w > 560 * S;
    int cf = curFrame();
    int a = scene.proj.frameStart, b = scene.proj.frameEnd;
    int fps = std::max(1, scene.proj.fps);
    float span = (float)std::max(1, b - a);
    Object* sel = scene.find(scene.selected);
    bool isModel = sel && sel->type == ObjType::Model && sel->anim;
    bool boneMode = isModel && selBone_ >= 0;  // выбрана кость: ключ ставится ей, а не всему телу
    const Model* mdl = (isModel && sel->model >= 0 && sel->model < (int)scene.models.size()) ? scene.models[sel->model].model.get() : nullptr;
    auto boneName = [&](int n) {
        if (mdl && n >= 0 && n < (int)mdl->nodes.size() && !mdl->nodes[n].name.empty()) return mdl->nodes[n].name;
        return "кость " + std::to_string(n);
    };

    // выбор ключей относится к одному объекту; пропавшие ключи (отмена, удаление) убираем
    if ((sel ? sel->id : -1) != tlSelObj_) { tlSel_.clear(); tlSelObj_ = sel ? sel->id : -1; }
    if (sel) {
        KeyData tmp;
        tlSel_.erase(std::remove_if(tlSel_.begin(), tlSel_.end(), [&](const KeyRef& r) { return !peekKey(*sel, r.kind, r.node, r.frame, tmp); }), tlSel_.end());
    } else tlSel_.clear();
    const bool ctxShown = tlCtxBar_;

    // ---- слева: управление временем ----
    if (wide) {
        if (ui.iconBtn(Rect(x, y, bs, bs), Icon::ToStart, false, nullptr, false)) { playing_ = false; gotoFrame(a); }
        x += bs + 2 * S;
    }
    if (ui.iconBtn(Rect(x, y, bs, bs), Icon::Prev, false, nullptr, false)) { playing_ = false; gotoFrame(cf - 1); }
    x += bs + 2 * S;
    if (ui.iconBtn(Rect(x, y, bs + 8 * S, bs), playing_ ? Icon::Pause : Icon::Play, true, nullptr, true)) {
        playing_ = !playing_;
        if (playing_ && cf >= b) gotoFrame(a);
        lastSimFrame_ = curFrame();
    }
    x += bs + 10 * S;
    if (ui.iconBtn(Rect(x, y, bs, bs), Icon::Next, false, nullptr, false)) { playing_ = false; gotoFrame(cf + 1); }
    x += bs + 2 * S;
    if (wide) {
        if (ui.iconBtn(Rect(x, y, bs, bs), Icon::ToEnd, false, nullptr, false)) { playing_ = false; gotoFrame(b); }
        x += bs + 2 * S;
    }
    // ---- справа: ключи ----
    float rx = rTL_.r() - pad;
    Rect tallR(rx - 28 * S, y, 28 * S, bs);
    if (ui.iconBtn(tallR, tlTall_ ? Icon::ChevDown : Icon::ChevUp, false, nullptr, false)) tlTall_ = !tlTall_;
    Rect autoR(tallR.x - 48 * S - 2 * S, y, 48 * S, bs);
    if (ui.button(autoR, "Авто", scene.autoKey ? 1 : 0, 12)) scene.autoKey = !scene.autoKey;
    Rect delR(autoR.x - bs - 2 * S, y, bs, bs), addR(delR.x - bs - 2 * S, y, bs, bs);
    Rect nkR(addR.x - bs - 6 * S, y, bs, bs), pkR(nkR.x - bs - 2 * S, y, bs, bs);
    keyButton(addR, true, nullptr);
    const bool diamondSel = sel && !tlSel_.empty() && tlSelObj_ == sel->id;
    const bool delTap = ui.iconBtn(delR, Icon::Trash, false, nullptr, true);
    if (diamondSel) {   // выбран ромб: красная «Удалить ключ»
        ui.g.rect(delR, theme::danger, 8 * ui.S);
        ui.g.icon(Icon::Trash, delR.inset(std::min(delR.w, delR.h) * 0.2f), Col(1, 1, 1, 1));
    }
    if (delTap && sel) {
        if (!tlSel_.empty()) tlDeleteSel();
        else {
            beginEdit();
            bool ok = boneMode ? scene.deleteBoneKey(sel->id, selBone_, cf) : (isModel && selMesh_ >= 0) ? scene.deleteMeshKey(sel->id, selMesh_, cf) : scene.deleteKey(sel->id, cf);
            if (!ok) toast("На этом кадре нет ключа");
            editStarted_ = false;
        }
    }
    if (pkR.x > x + 56 * S) {
        if (ui.iconBtn(pkR, Icon::PrevKey, false, nullptr, false)) tlJumpKey(-1);
        if (ui.iconBtn(nkR, Icon::NextKey, false, nullptr, false)) tlJumpKey(+1);
    }

    // ---- линейка ----
    float labW = (land_ ? 104 : 86) * S;
    float rulerY = y + bs + 4 * S, rulerH = 22 * S;
    float zbw = 24 * S;
    Rect zP(rTL_.r() - pad - zbw, rulerY, zbw, rulerH), zM(zP.x - zbw - 3 * S, rulerY, zbw, rulerH);
    Rect rulerL(rTL_.x + pad, rulerY, labW, rulerH);
    float trackX = rTL_.x + pad + labW + 4 * S;
    Rect track(trackX, rulerY, zM.x - 4 * S - trackX, rulerH);
    Rect ctxR(rTL_.x + pad, rulerY + rulerH + 3 * S, rTL_.w - 2 * pad, 28 * S);
    float rowsTop = rulerY + rulerH + 2 * S + (ctxShown ? 31 * S : 0.f);
    float rowH = 26 * S;
    Rect rowsView(rTL_.x + pad, rowsTop, rTL_.w - 2 * pad, std::max(rowH, rTL_.b() - 4 * S - rowsTop));
    float inL = track.x + 10 * S, inW = std::max(1.f, track.w - 20 * S);
    const float maxZoom = std::max(1.f, span / 8.f);
    auto clampPan = [&]() {
        tlZoom_ = clampf(tlZoom_, 1.f, maxZoom);
        float vs = span / tlZoom_;
        tlPan_ = tlZoom_ <= 1.001f ? 0.f : clampf(tlPan_, 0.f, span - vs);
    };
    clampPan();

    // щипок двумя пальцами в области таймлайна: масштаб; сдвиг пальцев: прокрутка
    bool ignore = tlIgnore_;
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
            tlPan_ = tlPinchAnchor_ - a - clampf((mid - inL) / inW, 0.f, 1.f) * vs;
            clampPan();
            tlIgnore_ = true; ignore = true;
            tlDrag_ = TlDrag();
        } else tlPinching_ = false;
        if (!ui.pointerDown()) tlIgnore_ = false;
    }
    float visSpan = span / tlZoom_;
    // при масштабе кадр воспроизведения всегда в окне
    if (tlZoom_ > 1.001f && !tlPinching_ && tlDrag_.state == 0) {
        float lo = a + tlPan_, hi = lo + visSpan;
        if (cf < lo + visSpan * 0.04f) tlPan_ = (float)(cf - a) - visSpan * 0.04f;
        else if (cf > hi - visSpan * 0.04f) tlPan_ = (float)(cf - a) - visSpan * 0.96f;
        clampPan();
    }
    float vis0 = a + tlPan_;
    auto fxp = [&](float f) { return inL + (f - vis0) / visSpan * inW; };
    auto frameAt = [&](float xx) { return std::max(a, std::min(b, (int)std::lround(vis0 + (xx - inL) / inW * visSpan))); };
    float pxPer = inW / visSpan;
    auto edgePan = [&](float xx) {
        if (tlZoom_ <= 1.001f) return;
        float e = 30 * S;
        float v = 0.f;
        if (xx < inL + e) v = -(inL + e - xx) / e; else if (xx > inL + inW - e) v = (xx - (inL + inW - e)) / e;
        if (v != 0.f) { tlPan_ += v * visSpan * 1.2f * dt_; clampPan(); }
    };

    // кадр / время
    {
        char buf[48];
        std::snprintf(buf, sizeof buf, "%d · %.1f с", cf, (float)(cf - a) / (float)fps);
        g.rect(rulerL, theme::widget, 6 * S);
        g.textIn(rulerL, buf, 11.5f * S, theme::text, 1);
    }
    if (ui.button(zM, "−", 0, 15)) { float c = a + tlPan_ + visSpan * 0.5f; tlZoom_ /= 1.6f; clampPan(); tlPan_ = c - a - span / tlZoom_ * 0.5f; clampPan(); }
    if (ui.button(zP, "+", 0, 15)) { float c = a + tlPan_ + visSpan * 0.5f; tlZoom_ *= 1.6f; clampPan(); tlPan_ = c - a - span / tlZoom_ * 0.5f; clampPan(); }
    g.rect(track, theme::widget, 6 * S);
    g.pushClip(track);
    {
        bool bySec = pxPer * (float)fps >= 40 * S;
        int steps[] = {1, 2, 5, 10, 20, 25, 50, 100, 200, 500, 1000};
        int step = 1000;
        for (int s : steps) if (pxPer * s >= 34 * S) { step = s; break; }
        int f0 = std::max(a, (int)std::floor(vis0)), f1 = std::min(b, (int)std::ceil(vis0 + visSpan));
        for (int f = f0; f <= f1; f++) {
            bool major = bySec ? ((f - a) % fps) == 0 : ((f - a) % step) == 0;
            if (!major && pxPer < 6 * S) continue;
            if (!major && bySec && pxPer < 9 * S && ((f - a) % std::max(1, fps / 4)) != 0) continue;
            float xx = fxp((float)f);
            g.rect(Rect(xx - 0.5f * S, track.y + (major ? 3 : 14) * S, 1.f * S, (major ? 9 : 5) * S), theme::textDim.alpha(major ? 0.7f : 0.35f), 0);
            if (major) {
                std::string lab = bySec ? std::to_string((f - a) / fps) + " с" : std::to_string(f);
                g.textIn(Rect(xx - 18 * S, track.y + 11 * S, 36 * S, 11 * S), lab, 9.5f * S, theme::textDim, 1);
            }
        }
    }
    g.popClip();
    uint32_t rulerZ = ui.zone(track);
    if (!ignore && ui.pointerDown() && ui.pressedId(rulerZ) && !ui.blocked) {
        ui.takeOwner(rulerZ);
        if (ui.moved()) tlScrubEdge(ui.px(), inL, inW);
        int f = frameAt(ui.px());
        if (f != cf) { playing_ = false; gotoFrame(f); }
    }

    // ---- панель действий над выбранными ключами ----
    if (ctxShown) {
        g.rect(ctxR, theme::widget.alpha(0.6f), 6 * S);
        const int N = 7;
        std::string selLab = "Выбор";
        if (ui.button(cell(ctxR, 0, N, 2), selLab, tlSelectMode_ ? 1 : 0, 11)) tlSelectMode_ = !tlSelectMode_;
        if (ui.button(cell(ctxR, 1, N, 2), "Копир.", 0, 11)) tlCopy();
        if (ui.button(cell(ctxR, 2, N, 2), "Встав.", tlClip_.empty() ? 0 : 1, 11)) tlPaste(cf);
        if (ui.button(cell(ctxR, 3, N, 2), "Дубл.", 0, 11)) tlDuplicate();
        if (ui.button(cell(ctxR, 4, N, 2), "Плавн.", 0, 11)) tlCycleEase();
        if (ui.button(cell(ctxR, 5, N, 2), "Все", 0, 11)) tlSelectAll();
        if (ui.button(cell(ctxR, 6, N, 2), "Убрать", 2, 11)) tlDeleteSel();
    }

    // ---- строки ----
    std::vector<TLRow> rows;
    if (sel) {
        TLRow body;
        body.kind = 0;
        body.name = isModel ? "Всё тело" : "Положение";
        for (auto& k : sel->keys) body.fr.push_back(k.frame);
        body.dim = boneMode;
        if (sel->type != ObjType::Effect || !sel->keys.empty()) if (!(isModel && sel->keys.empty() && boneMode)) rows.push_back(body);
        if (isModel) {
            std::vector<int> nodes;
            for (auto& tr : sel->boneTracks) if (!tr.keys.empty()) nodes.push_back(tr.node);
            if (boneMode && std::find(nodes.begin(), nodes.end(), selBone_) == nodes.end()) nodes.push_back(selBone_);
            std::sort(nodes.begin(), nodes.end());
            if (!nodes.empty()) {
                bool open = tlBonesOpen_;
                TLRow hdr;
                hdr.kind = 1;
                hdr.name = "Кости (" + std::to_string(nodes.size()) + ")";
                hdr.dim = !open;
                for (auto& tr : sel->boneTracks) for (auto& k : tr.keys) hdr.fr.push_back(k.frame);
                rows.push_back(hdr);
                if (open)
                    for (int n : nodes) {
                        TLRow br;
                        br.kind = 2; br.node = n; br.name = boneName(n);
                        for (auto& tr : sel->boneTracks) if (tr.node == n) for (auto& k : tr.keys) br.fr.push_back(k.frame);
                        rows.push_back(br);
                    }
            }
        }
        if (!sel->parents.empty() || !sel->clipKeys.empty() || !sel->visKeys.empty()) {
            TLRow ev;
            ev.kind = 4; ev.name = "События";
            rows.push_back(ev);
        }
        if (sel->type == ObjType::Effect) { TLRow fr; fr.kind = 3; fr.name = "Эффект"; rows.push_back(fr); }
    }
    if (sel && sel->type == ObjType::Model && !sel->bloodKeys.empty()) {
        TLRow br; br.kind = 7; br.name = "Кровь";
        for (auto& k : sel->bloodKeys) br.fr.push_back(k.frame);
        rows.push_back(br);
    }
    if (sel && sel->type == ObjType::Camera && !sel->fovKeys.empty()) {
        TLRow fr; fr.kind = 11; fr.name = "Угол обзора";
        for (auto& k : sel->fovKeys) fr.fr.push_back(k.frame);
        rows.push_back(fr);
    }
    if (sel && sel->type == ObjType::Model && !sel->texKeys.empty()) {
        TLRow xr; xr.kind = 8; xr.name = "Текстура";
        for (auto& k : sel->texKeys) xr.fr.push_back(k.frame);
        rows.push_back(xr);
    }
    if (sel && sel->type == ObjType::Model && !sel->texPathKeys.empty()) {
        TLRow xr; xr.kind = 12; xr.name = "Картинка";
        for (auto& k : sel->texPathKeys) xr.fr.push_back(k.frame);
        rows.push_back(xr);
    }
    if (scene.render.todOn && !scene.render.todKeys.empty()) {
        TLRow tr; tr.kind = 5; tr.name = "Время суток";
        for (auto& k : scene.render.todKeys) tr.fr.push_back(k.frame);
        rows.push_back(tr);
    }
    if (scene.render.weather != 0 && !scene.render.weatherKeys.empty()) {
        TLRow wr; wr.kind = 6; wr.name = "Погода";
        for (auto& k : scene.render.weatherKeys) wr.fr.push_back(k.frame);
        rows.push_back(wr);
    }
    if (sel && sel->type == ObjType::Model) {   // окна физики по ключам вкл/выкл
        static const char* nm[4] = {"Физика: тело", "Физика: рэгдолл", "Физика: ткань", "Физика: инерция"};
        bool on[4] = {sel->phys.enabled && sel->phys.kind == 0, sel->rag.enabled, sel->cloth.enabled, sel->sec.enabled};
        for (int q = 0; q < 4; q++) if (on[q]) { TLRow pr; pr.kind = 10; pr.node = q; pr.name = nm[q]; rows.push_back(pr); }
    }
    for (const SoundClip& sk : scene.sounds) { TLRow ar; ar.kind = 9; ar.node = sk.id; ar.name = "Звук: " + sk.name; rows.push_back(ar); }
    float contentH = rows.size() * rowH;
    g.rect(rowsView, theme::widget.alpha(0.45f), 6 * S);
    ui.beginScroll(rowsView, scrollTL_, contentH);
    uint32_t rowsZ = ui.zone(rowsView);
    float ry0 = rowsView.y - scrollTL_.off;
    float ks = 6.f * S;
    auto diamond = [&](float xx, float yy, const Col& c, float k) {
        g.tri(xx, yy - k, xx + k, yy, xx, yy + k, c);
        g.tri(xx, yy - k, xx, yy + k, xx - k, yy, c);
    };
    if (rows.empty()) g.textIn(rowsView, "Выберите объект, чтобы увидеть его ключи", 12 * S, theme::textDim, 1);
    Rect barR, handleL, handleR;
    struct AudBar { int id; Rect bar, hl, hr; bool trimR; };
    std::vector<AudBar> audBars;
    bool haveBar = false;
    Rect keysClip(track.x, rowsView.y, track.w, rowsView.h);
    for (size_t i = 0; i < rows.size(); i++) {
        const TLRow& r = rows[i];
        Rect rr(rowsView.x, ry0 + i * rowH, rowsView.w, rowH);
        if (rr.b() < rowsView.y || rr.y > rowsView.b()) continue;
        bool isSelRow = (r.kind == 2 && r.node == selBone_) || (r.kind == 0 && !boneMode);
        if (i & 1) g.rect(rr, Col(1, 1, 1, 0.025f), 0);
        if (isSelRow) g.rect(rr, theme::accent.alpha(0.14f), 0);
        Rect lab(rr.x + 4 * S, rr.y, labW - 4 * S, rr.h);
        Col tc = r.dim ? theme::textDim : (isSelRow ? theme::text : theme::text.alpha(0.88f));
        float indent = r.kind == 2 ? 10.f * S : 0.f;
        if (r.kind == 1) {
            g.icon(tlBonesOpen_ ? Icon::ChevDown : Icon::ChevUp, Rect(lab.x - 2 * S, lab.cy() - 7 * S, 14 * S, 14 * S), theme::textDim);
            indent = 12 * S;
        }
        g.textIn(Rect(lab.x + indent, lab.y, lab.w - indent, lab.h), g.fit(r.name, 11.5f * S, lab.w - indent - 2 * S), 11.5f * S, tc, 0);
        g.rect(Rect(rr.x + labW + 2 * S, rr.y + 3 * S, 1, rr.h - 6 * S), theme::line, 0);
        float cy = rr.cy();
        g.pushClip(keysClip.intersect(rowsView));
        g.rect(Rect(track.x + 4 * S, cy - 0.5f * S, track.w - 8 * S, 1.f * S), theme::line.alpha(r.dim ? 0.3f : 0.6f), 0);
        if (r.kind == 4) {
            for (auto& k : sel->parents) g.circle(fxp((float)k.frame), cy, 4 * S, k.parent >= 0 ? theme::accent2 : Col(1, 0.5f, 0.3f, 1));
            for (auto& k : sel->clipKeys) g.rect(Rect(fxp((float)k.frame) - 3 * S, cy - 5 * S, 6 * S, 10 * S), theme::ok, 2 * S);
            for (auto& k : sel->visKeys) g.rect(Rect(fxp((float)k.frame) - 3 * S, cy - 5 * S, 6 * S, 10 * S), k.visible ? theme::text : theme::danger, 2 * S);
        } else if (r.kind == 9) {
            const SoundClip* sk = scene.findSound(r.node);
            if (sk) {
                double durS = scene.soundSeconds(*sk);
                float x0 = fxp((float)sk->start), x1 = fxp((float)sk->start + (float)(durS * fps));
                Rect bar(x0, cy - 9 * S, std::max(8.f * S, x1 - x0), 18 * S);
                bool selc = sk->id == selSound_;
                Col bc = sk->mute ? Col(0.5f, 0.5f, 0.55f, 1.f) : Col(0.3f, 0.62f, 0.95f, 1.f);
                g.rect(bar, bc.alpha(selc ? 0.95f : 0.6f), 4 * S);
                if (auto dat = loadAudio(sk->path)) {
                    // огибающая звука: по одному столбику на ~2 пикселя
                    float colW = 2.f * S;
                    float xa = std::max(bar.x, track.x), xb = std::min(bar.r(), track.r());
                    double pxSec = (double)pxPer * fps;
                    double period = std::max(0.01, (sk->trimOut > 0.f ? std::min<double>(sk->trimOut, dat->seconds()) : dat->seconds()) - sk->trimIn);
                    for (float xx = xa; xx < xb; xx += colW) {
                        double loc = (xx - x0) / pxSec, span = colW / pxSec;
                        if (sk->loop) loc = std::fmod(loc, period);
                        double t0 = sk->trimIn + loc;
                        float pk = 0.f;
                        for (int q = 0; q < 6; q++) {
                            long idx = (long)((t0 + span * q / 6.0) * kAudioRate);
                            if (idx >= 0 && idx < dat->frames()) pk = std::max(pk, std::fabs((float)dat->pcm[(size_t)idx * 2]) / 32768.f);
                        }
                        float hh = std::max(1.f * S, pk * (bar.h - 4 * S));
                        g.rect(Rect(xx, bar.cy() - hh * 0.5f, std::max(1.f, colW - 0.6f * S), hh), Col(1, 1, 1, selc ? 0.85f : 0.55f), 0);
                    }
                }
                g.textIn(Rect(std::max(bar.x, track.x) + 4 * S, bar.y, std::max(0.f, std::min(bar.r(), track.r()) - std::max(bar.x, track.x) - 6 * S), bar.h), g.fit(sk->name, 10.5f * S, std::max(10.f, bar.w - 8 * S)), 10.5f * S, Col(1, 1, 1, 1), 0);
                if (selc) { g.rect(Rect(bar.x, bar.y, 3 * S, bar.h), Col(1, 1, 1, 0.95f), 1 * S); if (!sk->loop) g.rect(Rect(bar.r() - 3 * S, bar.y, 3 * S, bar.h), Col(1, 1, 1, 0.95f), 1 * S); }
                audBars.push_back({sk->id, bar, Rect(bar.x - 8 * S, bar.y - 4 * S, 22 * S, bar.h + 8 * S), Rect(bar.r() - 14 * S, bar.y - 4 * S, 22 * S, bar.h + 8 * S), !sk->loop});
            }
        } else if (r.kind == 10) {
            int st = r.node == 0 ? sel->phys.start : r.node == 1 ? sel->rag.start : r.node == 2 ? sel->cloth.start : sel->sec.start;
            int en = r.node == 0 ? sel->phys.end : r.node == 1 ? sel->rag.end : r.node == 2 ? sel->cloth.end : sel->sec.end;
            static const Col pc[4] = {Col(0.95f, 0.6f, 0.2f, 1.f), Col(0.8f, 0.4f, 0.95f, 1.f), Col(0.3f, 0.85f, 0.8f, 1.f), Col(0.9f, 0.85f, 0.3f, 1.f)};
            float x0 = fxp((float)st), x1 = fxp((float)(en > 0 ? en : scene.proj.frameEnd));
            Rect pb(x0, cy - 6 * S, std::max(6.f * S, x1 - x0), 12 * S);
            g.rect(pb, pc[r.node].alpha(0.55f), 4 * S);
            g.rect(Rect(x0 - 1.5f * S, cy - 9 * S, 3 * S, 18 * S), Col(0.4f, 1.f, 0.5f, 1.f), 1 * S);            // ключ «вкл»
            if (en > 0) g.rect(Rect(x1 - 1.5f * S, cy - 9 * S, 3 * S, 18 * S), Col(1.f, 0.4f, 0.4f, 1.f), 1 * S);  // ключ «выкл»
        } else if (r.kind == 3) {
            float x0 = fxp((float)sel->fxStart), x1 = fxp((float)sel->fxEnd);
            barR = Rect(x0, cy - 7 * S, std::max(10.f * S, x1 - x0), 14 * S);
            handleL = Rect(x0 - 16 * S, barR.y - 6 * S, 32 * S, barR.h + 12 * S);
            handleR = Rect(barR.r() - 16 * S, barR.y - 6 * S, 32 * S, barR.h + 12 * S);
            haveBar = true;
            g.rect(barR, theme::orange.alpha(0.85f), 5 * S);
            g.rect(Rect(barR.x, barR.y, 4 * S, barR.h), Col(1, 1, 1, 0.9f), 2 * S);
            g.rect(Rect(barR.r() - 4 * S, barR.y, 4 * S, barR.h), Col(1, 1, 1, 0.9f), 2 * S);
        } else {
            // отрезок между соседними ключами: видно, где идёт движение
            for (size_t q = 0; q + 1 < r.fr.size(); q++) {
                std::vector<int> s = r.fr;
                std::sort(s.begin(), s.end());
                if (q + 1 >= s.size()) break;
                float xa = fxp((float)s[q]), xb = fxp((float)s[q + 1]);
                g.rect(Rect(xa, cy - 2 * S, std::max(0.f, xb - xa), 4 * S), (r.kind == 2 ? Col(0.3f, 0.9f, 1.f, 1.f) : theme::keyCol).alpha(r.dim ? 0.1f : 0.22f), 2 * S);
            }
            Col base = r.kind == 2 ? Col(0.3f, 0.9f, 1.f, 1.f) : (r.kind == 1 ? Col(0.55f, 0.6f, 0.7f, 0.9f) : (r.kind == 5 ? Col(0.55f, 0.75f, 1.f, 1.f) : (r.kind == 6 ? Col(0.5f, 0.9f, 0.7f, 1.f) : (r.kind == 7 ? Col(0.95f, 0.25f, 0.25f, 1.f) : (r.kind == 8 || r.kind == 12 ? Col(0.95f, 0.7f, 0.3f, 1.f) : theme::keyCol)))));
            if (r.dim) base = base.alpha(0.45f);
            for (int f : r.fr) {
                float xx = fxp((float)f);
                if (xx < track.x - 10 * S || xx > track.r() + 10 * S) continue;
                bool on = f == cf;
                bool chosen = (r.kind == 0 || r.kind == 2) && tlIsSel(r.kind, r.node, f);
                if (chosen) {
                    diamond(xx, cy, Col(1, 1, 1, 1), ks * 1.45f);
                    diamond(xx, cy, theme::accent, ks * 1.05f);
                } else diamond(xx, cy, on ? theme::text : base, on ? ks * 1.25f : ks);
            }
        }
        g.popClip();
    }

    // ---- касания таблицы ----
    {
        if (ui.pressedNow()) tlDrag_ = TlDrag();
        auto rowAt = [&](float yy) { return (int)std::floor((yy - ry0) / rowH); };
        auto keyNear = [&](int ri, float xx, int& frame) {
            if (ri < 0 || ri >= (int)rows.size()) return false;
            float best = 15 * S;
            bool ok = false;
            for (int f : rows[ri].fr) {
                float d = std::fabs(fxp((float)f) - xx);
                if (d <= best) { best = d; frame = f; ok = true; }
            }
            return ok;
        };
        auto selectOnly = [&](int kind, int node, int f) { tlSel_.clear(); tlSel_.push_back({kind, node, f}); };
        // подписи: раскрытие и выбор кости
        Rect labZone(rowsView.x, rowsView.y, labW, rowsView.h);
        uint32_t labZ = ui.zone(labZone);
        if (!ignore && ui.tapOn(labZ, labZone)) {
            int ri = rowAt(ui.py());
            if (ri >= 0 && ri < (int)rows.size()) {
                const TLRow& r = rows[ri];
                if (r.kind == 1) tlBonesOpen_ = !tlBonesOpen_;
                else if (r.kind == 0) selBone_ = -1;
                else if (r.kind == 2) selBone_ = r.node;
                else if (r.kind == 9) { selSound_ = r.node; tab_ = Tab::Audio; }
                else if (r.kind == 10) tab_ = Tab::Physics;
            }
        }
        bool bar = haveBar && sel;
        uint32_t idM = 0, idL = 0, idR = 0;
        if (bar) { idM = ui.zone(barR.inset(0, -3 * S)); idL = ui.zone(handleL); idR = ui.zone(handleR); }
        struct AZ { int id; uint32_t m, l, r; Rect bar; };
        std::vector<AZ> azs;
        bool onAudio = false;
        for (auto& ab : audBars) {
            AZ z{ab.id, ui.zone(ab.bar.inset(0, -3 * S)), ui.zone(ab.hl), ab.trimR ? ui.zone(ab.hr) : 0u, ab.bar};
            azs.push_back(z);
            if (ui.pressedId(z.m) || ui.pressedId(z.l) || (z.r && ui.pressedId(z.r))) onAudio = true;
        }
        bool onBar = (bar && (ui.pressedId(idM) || ui.pressedId(idL) || ui.pressedId(idR))) || onAudio;
        if (!ignore && !ui.blocked && ui.pointerDown() && ui.pressedId(rowsZ) && !onBar) {
            if (ui.moved() && ui.axis() == 1 && tlDrag_.state == 0) {
                int ri = rowAt(ui.downY()), kf = 0;
                if (keyNear(ri, ui.downX(), kf) && (rows[ri].kind == 0 || rows[ri].kind == 2)) {
                    int kind = rows[ri].kind, node = rows[ri].node;
                    if (!tlIsSel(kind, node, kf)) { if (tlSelectMode_) tlSel_.push_back({kind, node, kf}); else selectOnly(kind, node, kf); }
                    tlDrag_.state = 1; tlDrag_.kind = kind; tlDrag_.node = node; tlDrag_.frame = kf;
                    tlDrag_.grab = kf - frameAt(ui.downX());
                    if (kind == 2) selBone_ = node; else selBone_ = -1;
                } else if (tlSelectMode_) {
                    tlDrag_.state = 3;
                } else tlDrag_.state = 2;
                ui.takeOwner(rowsZ);
            }
            if (ui.owner() == rowsZ) {
                edgePan(ui.px());
                if (tlDrag_.state == 1) {
                    int to = frameAt(ui.px()) + tlDrag_.grab;
                    if (to != tlDrag_.frame) {
                        beginEdit();
                        tlDrag_.frame += tlMoveSel(to - tlDrag_.frame);
                    }
                } else if (tlDrag_.state == 2) {
                    int f = frameAt(ui.px());
                    if (f != cf) { playing_ = false; gotoFrame(f); }
                } else if (tlDrag_.state == 3) {
                    tlBoxX1_ = ui.px(); tlBoxY1_ = ui.py();
                    Rect bx(std::min(ui.downX(), tlBoxX1_), std::min(ui.downY(), tlBoxY1_), std::fabs(tlBoxX1_ - ui.downX()), std::fabs(tlBoxY1_ - ui.downY()));
                    g.rect(bx, theme::accent.alpha(0.18f), 2 * S);
                    g.stroke(bx, theme::accent.alpha(0.9f), 2 * S, 1.2f * S);
                }
            }
        }
        // отпустили рамку: выбрать ключи внутри
        if (tlDrag_.state == 3 && !ui.pointerDown()) {
            Rect bx(std::min(ui.downX(), tlBoxX1_), std::min(ui.downY(), tlBoxY1_), std::fabs(tlBoxX1_ - ui.downX()), std::fabs(tlBoxY1_ - ui.downY()));
            for (size_t i = 0; i < rows.size(); i++) {
                if (rows[i].kind != 0 && rows[i].kind != 2) continue;
                float cy = ry0 + i * rowH + rowH * 0.5f;
                if (cy < bx.y - rowH * 0.5f || cy > bx.b() + rowH * 0.5f) continue;
                for (int f : rows[i].fr) {
                    float xx = fxp((float)f);
                    if (xx >= bx.x - 6 * S && xx <= bx.r() + 6 * S && !tlIsSel(rows[i].kind, rows[i].node, f)) tlSel_.push_back({rows[i].kind, rows[i].node, f});
                }
            }
            tlDrag_ = TlDrag();
        }
        if (!ignore && ui.tapOn(rowsZ, rowsView) && !onBar) {
            int ri = rowAt(ui.py()), kf = 0;
            bool hit = keyNear(ri, ui.px(), kf);
            bool editable = hit && (rows[ri].kind == 0 || rows[ri].kind == 2);
            if (ri >= 0 && ri < (int)rows.size()) {
                if (rows[ri].kind == 2) selBone_ = rows[ri].node;
                else if (rows[ri].kind == 0) selBone_ = -1;
            }
            if (editable) {
                int kind = rows[ri].kind, node = rows[ri].node;
                if (tlSelectMode_) {
                    if (tlIsSel(kind, node, kf)) tlSel_.erase(std::remove_if(tlSel_.begin(), tlSel_.end(), [&](const KeyRef& r) { return r.kind == kind && r.node == node && r.frame == kf; }), tlSel_.end());
                    else tlSel_.push_back({kind, node, kf});
                } else selectOnly(kind, node, kf);
            } else if (!tlSelectMode_) tlSel_.clear();
            playing_ = false;
            gotoFrame(hit ? kf : frameAt(ui.px()));
        }
        if (!ui.pointerDown()) { editStarted_ = false; if (tlDrag_.state != 3) tlDrag_ = TlDrag(); }
        // полоса эффекта: тянуть за края - длительность, за середину - сдвиг по времени
        if (bar && !ignore) {
            static float acc = 0;
            if (ui.pressedNow()) acc = 0;
            bool changed = false;
            if (!ui.blocked && ui.pointerDown()) {
                if (ui.pressedId(idL) && ui.moved()) {
                    ui.takeOwner(idL); beginEdit();
                    sel->fxStart = std::min(frameAt(ui.px()), sel->fxEnd - 1); changed = true;
                } else if (ui.pressedId(idR) && ui.moved()) {
                    ui.takeOwner(idR); beginEdit();
                    sel->fxEnd = std::max(frameAt(ui.px()), sel->fxStart + 1); changed = true;
                } else if (ui.pressedId(idM) && ui.moved()) {
                    ui.takeOwner(idM); beginEdit();
                    acc += ui.dragDx() / std::max(0.1f, pxPer);
                    int d = (int)std::lround(acc);
                    if (d != 0) { acc -= d; sel->fxStart += d; sel->fxEnd += d; if (sel->fxStart < 0) { sel->fxEnd -= sel->fxStart; sel->fxStart = 0; } changed = true; }
                }
            }
            if (changed) { scene.resetEffects(); scene.simulateTo(curFrame()); }
        }
        // полосы звука: середина - сдвиг, края - обрезка (содержимое остаётся на своих местах), тап - выбрать
        if (!ignore) {
            static float accA = 0;
            if (ui.pressedNow()) accA = 0;
            for (auto& z : azs) {
                SoundClip* sk = scene.findSound(z.id);
                if (!sk) continue;
                if (!ui.blocked && ui.pointerDown()) {
                    double fileLen = scene.fileSeconds(*sk);
                    if (ui.pressedId(z.l) && ui.moved()) {
                        ui.takeOwner(z.l); beginEdit(); selSound_ = z.id;
                        int d = frameAt(ui.px()) - sk->start;
                        float newIn = sk->trimIn + (float)d / (float)fps;
                        float endLim = (sk->trimOut > 0.f ? sk->trimOut : (float)fileLen) - 0.05f;
                        if (newIn < 0.f) d = (int)std::lround(-sk->trimIn * fps);
                        else if (newIn > endLim) d = (int)std::floor((endLim - sk->trimIn) * fps);
                        if (d != 0) { sk->trimIn = std::max(0.f, sk->trimIn + (float)d / (float)fps); sk->start += d; }
                    } else if (z.r && ui.pressedId(z.r) && ui.moved()) {
                        ui.takeOwner(z.r); beginEdit(); selSound_ = z.id;
                        float endSec = (float)(frameAt(ui.px()) - sk->start) / (float)fps + sk->trimIn;
                        sk->trimOut = std::max(sk->trimIn + 0.05f, std::min(endSec, (float)fileLen));
                        if (sk->trimOut >= (float)fileLen - 0.01f) sk->trimOut = 0.f;
                    } else if (ui.pressedId(z.m) && ui.moved()) {
                        ui.takeOwner(z.m); beginEdit(); selSound_ = z.id;
                        accA += ui.dragDx() / std::max(0.1f, pxPer);
                        int d = (int)std::lround(accA);
                        if (d != 0) { accA -= d; sk->start = std::max(0, sk->start + d); }
                    }
                }
                if (ui.tapOn(z.m, z.bar)) selSound_ = z.id;
            }
        }
    }
    ui.endScroll();

    // линия текущего кадра поверх всего
    float px = fxp((float)cf);
    if (px >= track.x - 2 * S && px <= track.r() + 2 * S) {
        g.pushClip(Rect(track.x - 6 * S, track.y, track.w + 12 * S, rowsView.b() - track.y));
        g.rect(Rect(px - 1 * S, track.y + 1 * S, 2 * S, rowsView.b() - track.y - 2 * S), theme::accent2.alpha(0.9f), 0);
        g.circle(px, track.y + 5 * S, 5 * S, theme::accent2);
        g.popClip();
    }
    // индикатор масштаба: тонкая полоса сверху линейки
    if (tlZoom_ > 1.001f) {
        float tw = track.w * (1.f / tlZoom_), tx = track.x + track.w * (tlPan_ / span);
        g.rect(Rect(tx, track.y - 2 * S, tw, 2 * S), theme::accent.alpha(0.8f), 1 * S);
    }
    tlCtxBar_ = tlSelectMode_ || !tlSel_.empty();
}

// ============================================================ нижняя панель инструментов
namespace {
struct SubTab { const char* name; Tab tab; const char* anchor; Icon icon; };
struct Category { const char* name; Icon icon; std::vector<SubTab> subs; };
const std::vector<Category>& categories() {
    static const std::vector<Category> c = {
        {"Модели", Icon::Cube, {{"Список", Tab::Scene, "", Icon::Layers}, {"Объект", Tab::Object, "Положение", Icon::Move}, {"Материал", Tab::Object, "Материал", Icon::Palette},
                                {"Кости", Tab::Bones, "", Icon::Rig}, {"Физика", Tab::Physics, "", Icon::Ball}, {"Эффекты", Tab::Fx, "", Icon::Flame}, {"Анимация", Tab::Anim, "", Icon::Film}, {"Кривые", Tab::Graph, "", Icon::Wire}}},
        {"Небо", Icon::Sun, {{"Небо", Tab::Render, "Небо и время суток", Icon::Sun}, {"Погода", Tab::Render, "Погода", Icon::Drop}, {"Свет и тени", Tab::Render, "Свет и тени", Icon::Bulb},
                             {"Окружение", Tab::Render, "Окружение", Icon::Image}, {"Цвет", Tab::Render, "Цвет и плёнка", Icon::Palette}, {"Экспорт", Tab::Render, "Формат кадра и видео", Icon::Save}}},
        {"Камера", Icon::Camera, {{"Камера", Tab::Object, "Камера", Icon::Camera}, {"Положение", Tab::Object, "Положение", Icon::Move}, {"Анимация", Tab::Anim, "", Icon::Film}, {"Кадр", Tab::Render, "Формат кадра и видео", Icon::Image}}},
        {"Свет", Icon::Bulb, {{"Свет", Tab::Object, "Свет", Icon::Bulb}, {"Положение", Tab::Object, "Положение", Icon::Move}, {"Тени", Tab::Render, "Свет и тени", Icon::Moon}, {"Анимация", Tab::Anim, "", Icon::Film}}},
        {"Медиа", Icon::Film, {{"Звук", Tab::Audio, "", Icon::Sound}, {"Видео на экране", Tab::Object, "Видео на экране", Icon::Film}, {"Движения с видео", Tab::Object, "Движения с видео", Icon::Rig}}},
        {"Текст", Icon::Image, {{"Надпись", Tab::Object, "Надпись", Icon::Image}, {"Положение", Tab::Object, "Положение", Icon::Move}, {"Анимация", Tab::Anim, "", Icon::Film}}},
    };
    return c;
}
}  // namespace

void App::openSub(int c, int s) {
    const auto& cats = categories();
    if (c < 0 || c >= (int)cats.size() || s < 0 || s >= (int)cats[(size_t)c].subs.size()) return;
    cat_ = c; sub_ = s;
    const SubTab& st = cats[(size_t)c].subs[(size_t)s];
    tab_ = st.tab;
    jumpTo_ = st.anchor;
    jumpTries_ = 4; jumpHit_ = false;
    if (tab_ == Tab::Bones) showBones_ = true;
    if (jumpTo_.empty()) scrollOf(tab_).off = 0;
}

// Меню ☰: быстрый переход к разделам и добавление объектов
void App::mainMenu() {
    pickList("Меню",
             {"Поиск функций", "Добавить объект", "Модели и объекты", "Материалы", "Текстуры по ключам", "Физика", "Рендер и экспорт", "Настройки сцены", "Главное меню"},
             [this](int i) {
                 switch (i) {
                     case 0: openSearch(); break;
                     case 1: openAddMenu(); break;
                     case 2: openSub(0, 0); break;
                     case 3: openSub(0, 2); break;
                     case 4: goTo(Tab::Object, "Смена текстуры по ключам"); break;
                     case 5: openSub(0, 4); break;
                     case 6: openSub(1, 5); break;
                     case 7: openSub(1, 3); break;
                     case 8: goHome(); break;
                     default: break;
                 }
             },
             {Icon::Search, Icon::Plus, Icon::Layers, Icon::Palette, Icon::Image, Icon::Ball, Icon::Film, Icon::Gear, Icon::Home});
}

void App::openNewProject() {
    modal_ = Modal();
    modal_.kind = Modal::NewProject;
}

void App::goTo(Tab t, const std::string& anchor) {
    const auto& cats = categories();
    int bc = -1, bs = -1;
    for (size_t c = 0; c < cats.size() && bc < 0; c++)
        for (size_t k = 0; k < cats[c].subs.size(); k++)
            if (cats[c].subs[k].tab == t && anchor == cats[c].subs[k].anchor) { bc = (int)c; bs = (int)k; break; }
    if (bc < 0)
        for (size_t c = 0; c < cats.size() && bc < 0; c++)
            for (size_t k = 0; k < cats[c].subs.size(); k++)
                if (cats[c].subs[k].tab == t) { bc = (int)c; bs = (int)k; break; }
    if (bc >= 0) openSub(bc, bs); else tab_ = t;
    if (!anchor.empty()) { jumpTo_ = anchor; jumpTries_ = 4; jumpHit_ = false; }
}

void App::openCategory(int c) {
    const auto& cats = categories();
    if (c < 0 || c >= (int)cats.size()) return;
    // повторное касание раздела закрывает панель
    if (cat_ == c && tab_ != Tab::None) { tab_ = Tab::None; return; }
    cat_ = c; sub_ = 0;
    if (c == 2 || c == 3) {  // камера и свет: выбрать существующую или создать новую
        Object* sel = scene.find(scene.selected);
        bool ok = sel && sel->type == (c == 2 ? ObjType::Camera : ObjType::Light);
        if (!ok) {
            int found = -1;
            if (c == 2 && scene.find(scene.activeCamera)) found = scene.activeCamera;
            for (auto& op : scene.objects) if (found < 0 && op->type == (c == 2 ? ObjType::Camera : ObjType::Light)) found = op->id;
            if (found >= 0) scene.selected = found;
            else addItem(c == 2 ? 8 : 6);
        }
    }
    if (c == 5) {  // текст: выбрать надпись или создать новую
        Object* sel = scene.find(scene.selected);
        if (!(sel && scene.isText(*sel))) {
            int found = -1;
            for (auto& op : scene.objects) if (found < 0 && scene.isText(*op)) found = op->id;
            if (found >= 0) scene.selected = found;
            else addItem(24);
        }
    }
    openSub(c, 0);
}

void App::drawTabs() {
    Gfx& g = ui.g;
    float S = ui.S;
    g.rect(rTab_, theme::bg, 0);
    {   // нижняя панель разделов - отдельная скруглённая карточка
        Rect card = rTab_.inset(3 * S, 3 * S);
        g.rect(card, theme::panel, 18 * S);
        g.stroke(card, theme::line, 18 * S, 1.f * S);
    }
    const auto& cats = categories();
    const int N = (int)cats.size();
    float iw = land_ ? rTab_.w : rTab_.w / N, ih = land_ ? rTab_.h / N : rTab_.h;
    ui.zone(rTab_);
    for (int i = 0; i < N; i++) {
        Rect r = land_ ? Rect(rTab_.x, rTab_.y + i * ih, iw, ih) : Rect(rTab_.x + i * iw, rTab_.y, iw, ih);
        bool act = tab_ != Tab::None && cat_ == i;
        if (act) g.rect(r.inset(5 * S, 6 * S), theme::accent.alpha(0.20f), 14 * S);  // активный раздел - мягкая «таблетка»
        if (i == 5) {  // «Текст»: крупная буква вместо значка
            bool tap = false;
            ui.listRow(r, false, &tap);
            Col c = act ? theme::accent2 : theme::textDim;
            g.textIn(Rect(r.x, r.y + r.h * 0.14f, r.w, r.h * 0.5f), "T", 27 * S, c, 1);
            g.textIn(Rect(r.x, r.y + r.h * 0.62f, r.w, r.h * 0.3f), cats[(size_t)i].name, 11.5f * S, c, 1);
            if (act) g.rect(Rect(r.cx() - 24 * S, land_ ? r.y + 4 * S : r.y, 48 * S, 3 * S), theme::accent2, 1.5f * S);
            if (tap) openCategory(i);
            continue;
        }
        if (ui.iconLabelBtn(r, cats[(size_t)i].icon, cats[(size_t)i].name, act, 11.5f)) openCategory(i);
        if (act) g.rect(Rect(r.cx() - 24 * S, land_ ? r.y + 4 * S : r.y, 48 * S, 3 * S), theme::accent2, 1.5f * S);
    }
    contentBar_ = 0;
}

// ============================================================ нижняя панель контекста и «Ещё»
void App::drawBottomBar() {
    Gfx& g = ui.g;
    float S = ui.S;
    g.rect(rTab_, theme::bg, 0);
    Rect card = rTab_.inset(3 * S, 3 * S);
    g.rect(card, theme::panel, 18 * S);
    g.stroke(card, theme::line, 18 * S, 1.f * S);
    ui.zone(rTab_);
    float bh = card.h - 10 * S;
    Rect back(card.x + 6 * S, card.y + 5 * S, bh, bh);
    Rect more(card.r() - 6 * S - 62 * S, card.y + 2 * S, 62 * S, card.h - 4 * S);
    if (ui.record) { ui.rects.emplace("bar:back", back); ui.rects.emplace("bar:more", more); }
    g.rect(back, theme::widget, 12 * S);
    if (ui.iconBtn(back, Icon::Back, false, nullptr, false)) {
        if (matPop_) matPop_ = 0;
        else if (matStrip_) matStrip_ = false;
        else if (moreOpen_) moreOpen_ = false;
        else if (addGridOpen_ || objPanelOpen_) addGridOpen_ = objPanelOpen_ = false;
        else if (tab_ != Tab::None) tab_ = Tab::None;
        else if (camView_) camView_ = false;
        else if (scene.selected >= 0) { scene.selected = -1; scene.multi.clear(); }
    }
    Rect view(back.r() + 6 * S, card.y, more.x - back.r() - 10 * S, card.h);
    if (quickSel_ != scene.selected) { quickSel_ = scene.selected; scrollQuick_.off = 0; scrollQuick_.vel = 0; }
    {
        Object* so = scene.find(scene.selected);
        if (matStrip_ && !(so && so->type == ObjType::Model)) { matStrip_ = false; matPop_ = 0; }
        if (matStrip_) drawMaterialBar(view);
        else if (so) drawQuickBar(view);
        else ui.label(view, "Выберите объект в сцене", 13.f, theme::textDim, 1);
    }
    if (moreOpen_) g.rect(more.inset(2 * S), theme::accent.alpha(0.22f), 12 * S);
    if (ui.iconLabelBtn(more, Icon::Dots3, "Ещё", moreOpen_, 11.f)) { moreOpen_ = !moreOpen_; if (moreOpen_) addGridOpen_ = objPanelOpen_ = false; }
    contentBar_ = 0;
    if (matStrip_) drawMaterialStrip();
    if (moreOpen_) drawMoreSheet();
}

void App::drawMoreSheet() {
    Gfx& g = ui.g;
    float S = ui.S;
    const auto& cats = categories();
    struct Cell { std::string name; Icon icon; bool act; std::function<void()> run; };
    std::vector<Cell> cells;
    for (size_t i = 0; i < cats.size(); i++) {
        int ci = (int)i;
        cells.push_back({cats[i].name, i == 5 ? Icon::Text : cats[i].icon, tab_ != Tab::None && cat_ == ci, [this, ci]() { openCategory(ci); }});
    }
    cells.push_back({"Привязка", Icon::Snap, snap_, [this]() { snap_ = !snap_; moreOpen_ = false; }});
    cells.push_back({"Кости", Icon::Rig, showBones_ || tab_ == Tab::Bones, [this]() {
        showBones_ = !showBones_;
        if (!showBones_ && tab_ == Tab::Bones) tab_ = Tab::None;
        moreOpen_ = false;
    }});
    cells.push_back({"Фокус", Icon::Eye, false, [this]() { focusSelected(); }});
    cells.push_back({"Виды", Icon::Layers, false, [this]() { viewPresetMenu(); }});
    cells.push_back({"Вид камеры", Icon::Camera, camView_, [this]() { camView_ = !camView_; moreOpen_ = false; }});
    cells.push_back({"Поиск", Icon::Search, false, [this]() { openSearch(); }});
    cells.push_back({"Эффект", Icon::Flame, false, [this]() { addFxMenu(); }});
    cells.push_back({"Звук", Icon::Sound, false, [this]() { goTo(Tab::Audio); moreOpen_ = false; }});
    cells.push_back({"Рендер", Icon::Film, false, [this]() { openSub(1, 5); moreOpen_ = false; }});
    cells.push_back({"Проект", Icon::Save, false, [this]() { projectMenu(); }});
    cells.push_back({"Меню", Icon::Menu, false, [this]() { mainMenu(); }});
    cells.push_back({"Настройки", Icon::Gear, false, [this]() { openSettings(); }});
    int cols = land_ ? 6 : 4;
    int rows = ((int)cells.size() + cols - 1) / cols;
    float cw = std::min(82.f * S, (std::min((float)W_, 520.f * S) - 24 * S) / cols), ch = 62 * S;
    float w = cols * cw + 16 * S, h = rows * ch + 16 * S;
    Rect sh(rTab_.r() - 8 * S - w, rTab_.y - 6 * S - h, w, h);
    g.rect(sh, theme::popup, 18 * S);
    g.stroke(sh, theme::line, 18 * S, 1.f * S);
    ui.zone(sh);
    if (ui.record) ui.rects.emplace("more:sheet", sh);
    std::function<void()> fire;
    for (size_t i = 0; i < cells.size(); i++) {
        Rect r(sh.x + 8 * S + (int)(i % cols) * cw, sh.y + 8 * S + (int)(i / cols) * ch, cw, ch);
        if (ui.record) ui.rects.emplace("more:" + cells[i].name, r);
        if (cells[i].act) g.rect(r.inset(2 * S), theme::accent.alpha(0.22f), 12 * S);
        if (ui.iconLabelBtn(r, cells[i].icon, cells[i].name, cells[i].act, 11.f)) fire = cells[i].run;
    }
    // касание мимо листа закрывает его (сцена под ним остаётся доступной)
    if (ui.pressedNow() && !sh.has(ui.px(), ui.py()) && !rTab_.has(ui.px(), ui.py())) moreOpen_ = false;
    if (fire) fire();
}

static const char* tabTitle(Tab t) {
    switch (t) {
        case Tab::Scene: return "Сцена";
        case Tab::Object: return "Объект";
        case Tab::Bones: return "Кости";
        case Tab::Physics: return "Физика";
        case Tab::Fx: return "Эффекты";
        case Tab::Anim: return "Анимация";
        case Tab::Audio: return "Звук и музыка";
        case Tab::Render: return "Рендер и экспорт";
        case Tab::Graph: return "Кривые";
        default: return "";
    }
}

void App::drawPanel() {
    if (tab_ == Tab::None) return;
    Gfx& g = ui.g;
    float S = ui.S;
    g.rect(rPanel_, theme::bg, 0);
    {   // панель свойств - карточка с рамкой, как в Prisma 3D
        Rect card = rPanel_.inset(3 * S, 3 * S);
        g.rect(card, theme::panel, 18 * S);
        g.stroke(card, theme::line, 18 * S, 1.f * S);
    }
    ui.zone(rPanel_);  // панель перекрывает вьюпорт
    float hh = 44 * S;
    if (ui.iconBtn(Rect(rPanel_.r() - 44 * S, rPanel_.y + 2 * S, 40 * S, 40 * S), Icon::ChevDown, false, nullptr, false)) { tab_ = Tab::None; return; }
    {   // вкладки свойств выбранного раздела: «Объект · Материал · Кости · Физика …» (листаются вбок)
        const auto& cats = categories();
        const Category& cat = cats[(size_t)std::max(0, std::min(cat_, (int)cats.size() - 1))];
        // вкладка подсвечивается по текущей панели, если раздел и панель разошлись (меню ☰, переход из других мест)
        int act = -1;
        for (size_t i = 0; i < cat.subs.size(); i++) if (cat.subs[i].tab == tab_ && (int)i == sub_) act = (int)i;
        if (act < 0) for (size_t i = 0; i < cat.subs.size(); i++) if (cat.subs[i].tab == tab_) { act = (int)i; break; }
        if (ui.iconBtn(Rect(rPanel_.r() - 88 * S, rPanel_.y + 2 * S, 40 * S, 40 * S), Icon::Search, false, nullptr, false)) { openSearch(); return; }
        Rect strip(rPanel_.x, rPanel_.y + 3 * S, rPanel_.w - 94 * S, hh - 6 * S);   // до лупы остаётся 6px
        float x = 0, gap = 6 * S;
        std::vector<float> wd;
        float total = 8 * S;
        for (const SubTab& st : cat.subs) { float w = g.textWidth(st.name, 14 * S) + 24 * S + (st.icon == Icon::Plus ? 0 : 20 * S); wd.push_back(w); total += w + gap; }
        ScrollState& ss = scrollSub_;
        ui.beginScroll(strip, ss, total, true);
        x = strip.x + 8 * S - ss.off;
        for (size_t i = 0; i < cat.subs.size(); i++) {
            Rect b(x, strip.y + 2 * S, wd[i], strip.h - 4 * S);
            x += wd[i] + gap;
            bool a = (int)i == act, tap = false;
            ui.listRow(b, false, &tap);
            g.rect(b, a ? theme::accent.alpha(0.30f) : theme::widget.alpha(0.0f), 12 * S);
            g.stroke(b, a ? theme::accent : theme::line, 12 * S, a ? 1.5f * S : 1.f * S);
            g.icon(cat.subs[i].icon, Rect(b.x + 8 * S, b.cy() - 8 * S, 16 * S, 16 * S), a ? theme::accent2 : theme::textDim);
            g.text(cat.subs[i].name, b.x + 30 * S, b.cy() + 5 * S, 14 * S, a ? theme::text : theme::textDim);
            if (tap) openSub(cat_, (int)i);
        }
        ui.endScroll();
    }
    Rect content(rPanel_.x, rPanel_.y + hh, rPanel_.w, rPanel_.h - hh);
    switch (tab_) {
        case Tab::Scene: panelScene(content); break;
        case Tab::Object: panelObject(content); break;
        case Tab::Bones: panelBones(content); break;
        case Tab::Physics: panelPhysics(content); break;
        case Tab::Fx: panelFx(content); break;
        case Tab::Anim: panelAnim(content); break;
        case Tab::Audio: panelAudio(content); break;
        case Tab::Render: panelRender(content); break;
        case Tab::Graph: panelGraph(content); break;
        default: break;
    }
    // раздела нет в панели - не переносим на другую; найденный повторяем несколько кадров, пока известна высота содержимого
    if (!jumpHit_ || --jumpTries_ <= 0) { jumpTo_.clear(); jumpTries_ = 0; }
    jumpHit_ = false;
}

// ============================================================ панель «Сцена»
void App::panelScene(const Rect& r) {
    // Компактное дерево сцены: строки 38 px, шевроны для вложенных мешей и костей, глаз и «⋯» с действиями.
    float S = ui.S;
    ScrollState& sc = scrollScene_;
    form_.x = r.x + 12 * S; form_.w = r.w - 24 * S; form_.y = r.y + 6 * S - sc.off;
    float top = r.y - sc.off;
    ui.beginScroll(r, sc, contentScene_);
    const int cf = curFrame();
    {   // тонкая шапка вместо панелей кнопок: счётчик и две иконки
        Rect hdr = row(36);
        ui.g.text("Объекты: " + std::to_string(scene.objects.size()) + (multiMode_ ? "   · выбор нескольких" : ""), hdr.x + 2 * S, hdr.cy() + 5 * S, 13 * S, theme::textDim);
        Rect more(hdr.r() - 36 * S, hdr.y, 36 * S, 36 * S), add(more.x - 40 * S, hdr.y, 36 * S, 36 * S);
        if (ui.record) { ui.rects["tree:add"] = add; ui.rects["tree:menu"] = more; }
        if (ui.iconBtn(add, Icon::Plus, false, nullptr, false)) openAddMenu();
        if (ui.iconBtn(more, Icon::Dots3, false, nullptr, false)) {
            pickList("Выбор объектов", {multiMode_ ? "Несколько: выключить" : "Выбрать несколько", "Выбрать все", "Снять выбор"}, [this](int i) {
                if (i == 0) setMultiMode(!multiMode_);
                else if (i == 1) selectAllObjects();
                else { scene.selected = -1; scene.multi.clear(); }
            });
        }
        if (scene.selection().size() > 1) {
            Rect ir = row(22);
            ui.label(ir, "Выбрано: " + std::to_string(scene.selection().size()) + ". Копия и удаление применяются ко всем.", 11, theme::textDim, 0);
        }
    }
    auto parentOf = [&](Object* o) -> int {
        const ParentKey* pk = scene.activeParent(*o, (float)cf);
        return pk && scene.find(pk->parent) ? pk->parent : -1;
    };
    std::vector<std::pair<Object*, int>> order;   // объект и глубина вложенности (прицеплен к другому объекту)
    {
        std::vector<Object*> all;
        for (auto& op : scene.objects) all.push_back(op.get());
        std::vector<char> used(all.size(), 0);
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
        for (size_t i = 0; i < all.size(); i++) if (!used[i]) order.push_back({all[i], 0});
    }
    const float rowH = 38 * S, fs = 13.5f * S, btn = 34 * S;
    auto chev = [&](const Rect& cr, bool open, const std::string& tag) {
        if (ui.record) ui.rects["tree:chev:" + tag] = cr;
        return ui.iconBtn(cr, open ? Icon::ChevDown : Icon::ChevRight, false, nullptr, false);
    };
    for (auto& po : order) {
        Object& o = *po.first;
        const int oid = o.id;
        const float ind = std::min(po.second, 4) * 14 * S;
        const bool isModel = o.type == ObjType::Model && o.model >= 0 && o.model < (int)scene.models.size() && scene.models[(size_t)o.model].model;
        const Model* mdl = isModel ? scene.models[(size_t)o.model].model.get() : nullptr;
        std::vector<int> bones = isModel ? scene.boneNodes(o) : std::vector<int>();
        int visMeshes = 0;
        if (mdl) visMeshes = (int)mdl->meshes.size();
        const bool expandable = isModel && (visMeshes > 1 || !bones.empty());
        const bool open = expandable && treeOpen_.count(oid * 4);
        Rect rr = row(38);
        bool tap = false;
        const bool selected = scene.isSel(oid);
        Rect body(rr.x, rr.y, rr.w - 2 * btn - 2 * S, rr.h);
        ui.listRow(body, selected, &tap);
        if (ui.record) ui.rects["tree:" + o.name] = rr;
        float x = rr.x + 2 * S + ind;
        if (expandable) { if (chev(Rect(x, rr.cy() - 14 * S, 28 * S, 28 * S), open, o.name)) { if (open) treeOpen_.erase(oid * 4); else treeOpen_.insert(oid * 4); } }
        x += 30 * S;
        Col ic = o.visible ? theme::text : theme::textDim;
        ui.g.icon(typeIcon(o), Rect(x, rr.cy() - 10 * S, 20 * S, 20 * S), selected ? theme::accent2 : ic);
        x += 28 * S;
        std::string sub;
        if (const ParentKey* pk = scene.activeParent(o, (float)cf)) { const Object* p = scene.find(pk->parent); sub = "→ " + (p ? p->name : std::string("?")); }
        if (oid == scene.activeCamera) sub += (sub.empty() ? "" : "  ") + std::string("активная камера");
        float tw = body.r() - x - 4 * S;
        if (!sub.empty()) {
            ui.g.text(ui.g.fit(o.name, fs, tw), x, rr.y + 16 * S, fs, ic);
            ui.g.text(ui.g.fit(sub, 10.5f * S, tw), x, rr.y + 30 * S, 10.5f * S, theme::textDim);
        } else ui.g.text(ui.g.fit(o.name, fs, tw), x, rr.cy() + fs * 0.36f, fs, ic);
        if (tap) { if (multiMode_) toggleSelect(oid); else { scene.selected = oid; scene.multi.clear(); selMesh_ = -1; selBone_ = -1; } }
        Rect eye(rr.r() - 2 * btn - 2 * S, rr.cy() - btn * 0.5f, btn, btn), mb(rr.r() - btn, rr.cy() - btn * 0.5f, btn, btn);
        Col dimc = theme::textDim;
        if (ui.record) { ui.rects["tree:eye:" + o.name] = eye; ui.rects["tree:more:" + o.name] = mb; }
        if (ui.iconBtn(eye, o.visible ? Icon::Eye : Icon::EyeOff, false, o.visible ? nullptr : &dimc, false)) { scene.pushUndo(); o.visible = !o.visible; scene.evaluate(frameF_); }
        if (ui.iconBtn(mb, Icon::Dots3, false, nullptr, false)) {
            if (!scene.isSel(oid)) { scene.selected = oid; scene.multi.clear(); }
            pickList("«" + o.name + "»", {"Копировать", "Переименовать", "Удалить"}, [this, oid](int i) {
                Object* ob = scene.find(oid);
                if (!ob) return;
                if (i == 0) { scene.selected = oid; duplicateSelection(); }
                else if (i == 1) editText("Имя объекта", ob->name, [this, oid](const std::string& s) { scene.pushUndo(); scene.rename(oid, s); });
                else { scene.selected = oid; deleteSelection(); }
            });
        }
        if (!open) continue;
        // ---- вложенные меши ----
        const float ind2 = ind + 24 * S;
        if (visMeshes > 1 || (visMeshes == 1 && !bones.empty())) {
            std::vector<char> seen((size_t)visMeshes, 0);
            for (size_t ni = 0; ni < mdl->nodes.size(); ni++)
                for (int mi : mdl->nodes[ni].meshes) {
                    if (mi < 0 || mi >= visMeshes || seen[(size_t)mi]) continue;
                    seen[(size_t)mi] = 1;
                    Rect mr = row(36);
                    bool mtap = false;
                    Rect mbody(mr.x, mr.y, mr.w - 2 * btn - 2 * S, mr.h);
                    bool msel = selected && selMesh_ == mi && selMeshObj_ == oid;
                    ui.listRow(mbody, msel, &mtap);
                    std::string lab = meshLabelOf(o, mi);
                    bool hidden = o.meshHidden(mi);
                    Col mc = hidden ? theme::textDim : theme::text;
                    if (ui.record) ui.rects["tree:mesh:" + o.name + ":" + lab] = mr;
                    ui.g.line(mr.x + ind + 14 * S, mr.y, mr.x + ind + 14 * S, mr.cy(), 1.f * S, theme::line);
                    ui.g.line(mr.x + ind + 14 * S, mr.cy(), mr.x + ind2 + 6 * S, mr.cy(), 1.f * S, theme::line);
                    float tx = mr.x + ind2 + 12 * S;
                    float ax = tx, ay = mr.cy() - 7 * S;   // значок меша: контур треугольника
                    ui.g.line(ax + 7 * S, ay, ax + 14 * S, ay + 14 * S, 1.5f * S, mc); ui.g.line(ax + 14 * S, ay + 14 * S, ax, ay + 14 * S, 1.5f * S, mc); ui.g.line(ax, ay + 14 * S, ax + 7 * S, ay, 1.5f * S, mc);
                    tx += 22 * S;
                    ui.g.text(ui.g.fit(lab, 12.5f * S, mbody.r() - tx - 4 * S), tx, mr.cy() + 12.5f * S * 0.36f, 12.5f * S, mc);
                    if (mtap) { scene.selected = oid; scene.multi.clear(); selBone_ = -1; setSelMesh(mi); }
                    Rect me(mr.r() - 2 * btn - 2 * S, mr.cy() - btn * 0.5f, btn, btn), mm(mr.r() - btn, mr.cy() - btn * 0.5f, btn, btn);
                    if (ui.record) { ui.rects["tree:meshEye:" + o.name + ":" + lab] = me; ui.rects["tree:meshMore:" + o.name + ":" + lab] = mm; }
                    if (ui.iconBtn(me, hidden ? Icon::EyeOff : Icon::Eye, false, hidden ? &dimc : nullptr, false)) {
                        scene.pushUndo();
                        auto& hm = o.hideMesh;
                        if (hidden) hm.erase(std::remove(hm.begin(), hm.end(), mi), hm.end()); else hm.push_back(mi);
                    }
                    if (ui.iconBtn(mm, Icon::Dots3, false, nullptr, false)) {
                        scene.selected = oid; scene.multi.clear(); selBone_ = -1; setSelMesh(mi);
                        pickList("Меш: " + lab, {"Отсоединить меш", "Копировать меш", hidden ? "Показать" : "Скрыть"}, [this, oid, mi](int i) {
                            Object* ob = scene.find(oid);
                            if (!ob) return;
                            scene.selected = oid; selBone_ = -1; setSelMesh(mi);
                            if (i == 0) { if (separateMeshNow(false) >= 0) toast("Меш стал отдельным объектом"); }
                            else if (i == 1) { if (separateMeshNow(true) >= 0) toast("Скопирован только этот меш"); }
                            else {
                                scene.pushUndo();
                                auto& hm = ob->hideMesh;
                                if (ob->meshHidden(mi)) hm.erase(std::remove(hm.begin(), hm.end(), mi), hm.end()); else hm.push_back(mi);
                            }
                        });
                    }
                }
        }
        // ---- скелет: ветка костей ----
        if (!bones.empty()) {
            Rect kr = row(36);
            bool ktap = false;
            ui.listRow(kr, false, &ktap);
            const bool kopen = treeOpen_.count(oid * 4 + 1) > 0;
            if (ui.record) ui.rects["tree:skel:" + o.name] = kr;
            if (chev(Rect(kr.x + ind2 - 10 * S, kr.cy() - 14 * S, 28 * S, 28 * S), kopen, o.name + ":skel") || ktap) { if (kopen) treeOpen_.erase(oid * 4 + 1); else treeOpen_.insert(oid * 4 + 1); }
            ui.g.icon(Icon::Bone, Rect(kr.x + ind2 + 20 * S, kr.cy() - 9 * S, 18 * S, 18 * S), theme::accent2);
            ui.g.text("Скелет: " + std::to_string(bones.size()), kr.x + ind2 + 44 * S, kr.cy() + 12.5f * S * 0.36f, 12.5f * S, theme::text);
            if (kopen) {
                auto depthOf = [&](int n) { int d = 0; for (int p = mdl->nodes[(size_t)n].parent; p >= 0 && d < 12; p = mdl->nodes[(size_t)p].parent) if (std::find(bones.begin(), bones.end(), p) != bones.end()) d++; return d; };
                for (int n : bones) {
                    Rect br = row(32);
                    bool btap = false;
                    bool bsel = selected && selBone_ == n;
                    ui.listRow(br, bsel, &btap);
                    std::string bn = mdl->nodes[(size_t)n].name.empty() ? "кость " + std::to_string(n) : mdl->nodes[(size_t)n].name;
                    if (ui.record) ui.rects["tree:bone:" + o.name + ":" + bn] = br;
                    float bx = br.x + ind2 + 20 * S + std::min(depthOf(n), 8) * 10 * S;
                    bool keyed = scene.boneHasKey(o, n, cf);
                    ui.g.circle(bx + 4 * S, br.cy(), 3.5f * S, bsel ? theme::orange : (keyed ? theme::keyCol : theme::textDim));
                    ui.g.text(ui.g.fit(bn, 12.f * S, br.r() - bx - 20 * S), bx + 14 * S, br.cy() + 12.f * S * 0.36f, 12.f * S, bsel ? theme::accent2 : theme::text);
                    if (btap) { scene.selected = oid; scene.multi.clear(); selMesh_ = -1; selBone_ = n; }
                }
            }
        }
    }
    contentScene_ = form_.y - top + 16 * S;
    ui.endScroll();
}

// ============================================================ панель «Объект»
void App::transformRows(Object& o) {
    Vec3 t, rr, s;
    scene.localTRS(o, t, rr, s);
    float S = ui.S;
    bool attached = scene.isAttached(o, (float)curFrame());
    sectionLabel(attached ? "Смещение относительно родителя" : "Положение");
    int id = o.id;
    const char* ax[3] = {"X", "Y", "Z"};
    const char* names[3] = {attached ? "Смещение" : "Позиция", "Поворот", "Масштаб"};
    auto setComp = [](Vec3& v, int i, float x) { if (i == 0) v.x = x; else if (i == 1) v.y = x; else v.z = x; };
    auto getComp = [](const Vec3& v, int i) { return i == 0 ? v.x : (i == 1 ? v.y : v.z); };
    const int groups = (o.type == ObjType::Light || o.type == ObjType::Camera) ? 2 : 3;
    const float rowH = 38 * S, rowGap = 4 * S;
    float blockH = groups * rowH + (groups - 1) * rowGap;
    // слева карточка-превью объекта, справа три строки: Положение / Поворот / Масштаб (как в Prisma 3D)
    float tw = std::min(blockH, 84 * S);
    Rect thumb(form_.x, form_.y, tw, blockH);
    ui.g.rectGrad(thumb, theme::widget.mix(theme::accent, 0.12f), theme::bg, 12 * S);
    ui.g.stroke(thumb, theme::line, 12 * S, 1.f * S);
    float isz = std::min(tw, blockH) * 0.5f;
    ui.g.icon(typeIcon(o), Rect(thumb.cx() - isz * 0.5f, thumb.cy() - isz * 0.5f, isz, isz), theme::accent2);
    float lx = thumb.r() + 10 * S, labW = 66 * S;
    for (int group = 0; group < groups; group++) {
        float y = form_.y + group * (rowH + rowGap);
        ui.g.text(ui.g.fit(names[group], 12.5f * S, labW), lx, y + rowH * 0.5f + 4.5f * S, 12.5f * S, theme::textDim);
        Rect line(lx + labW, y, form_.x + form_.w - lx - labW, rowH);
        for (int i = 0; i < 3; i++) {
            Rect c = cell(line, i, 3, 4);
            Vec3 cur = group == 0 ? t : (group == 1 ? rr : s);
            float v = getComp(cur, i);
            if (group == 1) v *= 180.f / kPi;
            auto apply = [this, id, i, group, setComp](float nv) {
                Object* ob = scene.find(id);
                if (!ob) return;
                beginEdit();
                Vec3 tt, r2, ss;
                scene.localTRS(*ob, tt, r2, ss);
                if (group == 0) setComp(tt, i, nv);
                else if (group == 1) setComp(r2, i, nv * kPi / 180.f);
                else setComp(ss, i, std::max(0.01f, nv));
                scene.setLocal(id, tt, r2, ss);
                scene.resetEffects();
                scene.simulateTo(curFrame());
            };
            const char* fmt = group == 1 ? "%.1f" : "%.2f";
            if (slide(c, ax[i], v, 0, 0, fmt, group == 0 ? 0.02f : (group == 1 ? 0.6f : 0.01f), apply)) apply(v);
        }
    }
    form_.y += blockH + 8 * S;
}

void App::panelObject(const Rect& r) {
    float S = ui.S;
    ScrollState& sc = scrollObj_;
    form_.x = r.x + 12 * S; form_.w = r.w - 24 * S; form_.y = r.y + 8 * S - sc.off;
    float top = r.y - sc.off;
    ui.beginScroll(r, sc, contentObj_);
    Object* o = scene.find(scene.selected);
    if (!o) {
        Rect l = row(60);
        ui.label(l, "Выберите объект в списке «Сцена» или тапом по экрану", 13, theme::textDim, 1);
    } else {
        int id = o->id;
        Rect h = row(30);
        ui.g.icon(typeIcon(*o), Rect(h.x, h.y + 2 * S, 26 * S, 26 * S), theme::accent2);
        ui.g.text(ui.g.fit(o->name, 17 * S, h.w - 40 * S), h.x + 36 * S, h.cy() + 6 * S, 17 * S, theme::text);

        if (scene.isText(*o)) {
            sectionLabel("Надпись");
            Rect tb = row(46);
            std::string cur = scene.textOf(*o);
            if (ui.button(tb, "Текст: " + ui.g.fit(cur, 14 * S, tb.w - 130 * S), 1, 14)) {
                editText("Текст надписи", cur, [this, id](const std::string& t) {
                    Object* ob = scene.find(id);
                    if (!ob || t.empty()) return;
                    scene.pushUndo();
                    scene.setText(id, t, scene.textColor(*ob));
                    uploadPending();
                });
            }
            static const uint32_t cols[8] = {0xFFFFFF, 0xFFD23D, 0xFF5A4D, 0xFF3E8A, 0x4DA3FF, 0x2DE2E6, 0x4DF0A8, 0x111111};
            Rect cr = row(44);
            float cw = cr.w / 8.f;
            uint32_t curC = scene.textColor(*o);
            for (int i = 0; i < 8; i++) {
                Rect c(cr.x + i * cw + 3 * S, cr.y + 3 * S, cw - 6 * S, cr.h - 6 * S);
                bool tap = false;
                ui.listRow(c, false, &tap);
                ui.g.rect(c, Col::hex(cols[i]), 10 * S);
                ui.g.stroke(c, curC == cols[i] ? theme::accent2 : theme::line, 10 * S, (curC == cols[i] ? 3.f : 1.f) * S);
                if (tap) { scene.pushUndo(); scene.setText(id, scene.textOf(*o), cols[i]); uploadPending(); }
            }
            Rect hint = row(34);
            ui.label(hint, "Надпись — плоскость с текстом: её можно двигать, вращать, масштабировать, прицеплять к костям и анимировать ключами.", 11, theme::textDim, 0);
        }
        if (o->type == ObjType::Model && selMesh_ >= 0 && selMeshObj_ == o->id && selMesh_ < scene.modelMeshCount(*o)) {
            sectionLabel("Часть модели: " + meshLabelOf(*o, selMesh_));
            Rect pb = row(42);
            Rect b0 = cell(pb, 0, 2), b1 = cell(pb, 1, 2);
            if (ui.record) { ui.rects["mesh:separate"] = b0; ui.rects["mesh:copy"] = b1; }
            if (ui.button(b0, "Отсоединить меш", 1, 13)) { if (separateMeshNow(false) >= 0) toast("Меш стал отдельным объектом: его можно двигать, анимировать, цеплять к кости и включать физику"); }
            if (ui.button(b1, "Копия меша", 0, 13)) { if (separateMeshNow(true) >= 0) toast("Скопирован только этот меш: новый объект на том же месте"); }
            Rect pc = row(42);
            Rect b2 = cell(pc, 0, 2), b3 = cell(pc, 1, 2);
            if (ui.record) { ui.rects["mesh:attach"] = b2; ui.rects["mesh:physics"] = b3; }
            if (ui.button(b2, "Прицепить к…", 1, 13)) {   // меш сначала становится самостоятельным объектом на том же месте
                const int nid = separateMeshNow(false);
                if (nid >= 0) { scene.selected = nid; attachFlow(nid); return; }
            }
            if (ui.button(b3, "Физика меша", 0, 13)) { goTo(Tab::Physics); return; }
            if (scene.activeParent(*o, (float)curFrame())) {
                Rect pd = row(42);
                if (ui.record) ui.rects["mesh:detach"] = pd;
                if (ui.button(pd, "Отцепить объект", 2, 13)) {
                    const int oid = o->id, f = curFrame();
                    scene.pushUndo();
                    autoSaveDirty_ = true;
                    if (scene.detach(oid, f)) toast("Отцеплено: предмет останется на месте и продолжит двигаться сам");
                    scene.resetEffects(); scene.simulateTo(f);
                }
            }
            Rect ph = row(44);
            ui.label(ph, "Меш запекается в текущей позе без костей, начало координат — в центре его габаритов.", 11, theme::textDim, 0);
        }
        transformRows(*o);

        if (o->type == ObjType::Model && o->model >= 0 && o->model < (int)scene.models.size() && scene.models[o->model].source.compare(0, 5, "prim:") != 0) {
            Rect sv = row(40);
            if (ui.button(sv, "Сохранить модель в библиотеку…", 0, 13)) {
                std::string src = scene.models[o->model].source;
                float sv3[3] = {o->s.x, o->s.y, o->s.z}, rv3[3] = {o->r.x, o->r.y, o->r.z};   // изменённые размер и поворот сохраняются вместе с моделью
                editText("Имя модели в библиотеке", o->name, [this, src, sv3, rv3](const std::string& nm) {
                    if (libraryAdd(src, nm, sv3, rv3)) toast("Модель сохранена в библиотеку вместе с размером и поворотом: «Добавить» → «Пользовательский»");
                    else toast("Эту модель нельзя сохранить");
                });
            }
        }
        if (o->type == ObjType::Model) {
            sectionLabel("Материал");
            materialQuick(*o);
            Rect tg = row(38);
            bool gl = o->glass;
            if (ui.toggle(tg, "Стекло (прозрачный материал)", gl)) {
                beginEdit(); o->glass = gl;
                if (gl) { o->matOverride = true; o->castShadow = false; o->roughness = std::min(o->roughness, 0.05f); }
                else o->castShadow = true;
            }
            if (o->glass) {
                propF(*o, "Оттенок: красный", [](Object& x) -> float& { return x.color[0]; }, 0, 1, "%.2f", 0);
                propF(*o, "Оттенок: зелёный", [](Object& x) -> float& { return x.color[1]; }, 0, 1, "%.2f", 0);
                propF(*o, "Оттенок: синий", [](Object& x) -> float& { return x.color[2]; }, 0, 1, "%.2f", 0);
                propF(*o, "Прозрачность (больше — мутнее)", [](Object& x) -> float& { return x.glassAlpha; }, 0.f, 0.8f, "%.2f", 0);
                Rect hint = row(44);
                ui.label(hint, "Чтобы разбить: добавьте «Разбить стекло (эффект)» и поставьте на нужный кадр. Стекло исчезнет, осколки разлетятся и упадут на пол.", 11, theme::textDim, 0);
            }
            Rect t1 = row(38);
            bool mo = o->matOverride;
            if (!o->glass && ui.toggle(t1, "Свой материал (вместо модели)", mo)) { beginEdit(); o->matOverride = mo; }
            if (o->matOverride && !o->glass) {
                propF(*o, "Красный", [](Object& x) -> float& { return x.color[0]; }, 0, 1, "%.2f", 0);
                propF(*o, "Зелёный", [](Object& x) -> float& { return x.color[1]; }, 0, 1, "%.2f", 0);
                propF(*o, "Синий", [](Object& x) -> float& { return x.color[2]; }, 0, 1, "%.2f", 0);
                propF(*o, "Металличность", [](Object& x) -> float& { return x.metallic; }, 0, 1, "%.2f", 0);
                propF(*o, "Шероховатость", [](Object& x) -> float& { return x.roughness; }, 0, 1, "%.2f", 0);
                propF(*o, "Свечение", [](Object& x) -> float& { return x.emission; }, 0, 10, "%.1f", 0);
            }
            videoSection(*o);
            poseSection(*o);
            materialSection(*o);
            Rect t2 = row(38);
            bool cs = o->castShadow;
            if (ui.toggle(t2, "Отбрасывает тень", cs)) { beginEdit(); o->castShadow = cs; }
        } else if (o->type == ObjType::Light) {
            sectionLabel("Свет");
            Rect seg = row(38);
            int k = ui.segmented(seg, {"Солнце", "Точечный", "Фонарик"}, o->light == LightKind::Sun ? 0 : (o->light == LightKind::Spot ? 2 : 1));
            if (k >= 0) { beginEdit(); o->light = k == 0 ? LightKind::Sun : (k == 2 ? LightKind::Spot : LightKind::Point); }
            propF(*o, "Красный", [](Object& x) -> float& { return x.lcolor[0]; }, 0, 1, "%.2f", 0);
            propF(*o, "Зелёный", [](Object& x) -> float& { return x.lcolor[1]; }, 0, 1, "%.2f", 0);
            propF(*o, "Синий", [](Object& x) -> float& { return x.lcolor[2]; }, 0, 1, "%.2f", 0);
            propF(*o, "Сила", [](Object& x) -> float& { return x.energy; }, 0, o->light == LightKind::Sun ? 15.f : 200.f, "%.1f", 0);
            if (o->light != LightKind::Sun) propF(*o, "Радиус действия", [](Object& x) -> float& { return x.lradius; }, 0.5f, 40.f, "%.1f", 0);
            if (o->light != LightKind::Sun) propF(*o, "Затухание", [](Object& x) -> float& { return x.lfall; }, 0.5f, 3.f, "%.2f", 0);
            if (o->light == LightKind::Spot) {
                propF(*o, "Угол луча, °", [](Object& x) -> float& { return x.spotAngle; }, 5.f, 80.f, "%.0f", 0);
                propF(*o, "Мягкость края", [](Object& x) -> float& { return x.spotSoft; }, 0.f, 0.95f, "%.2f", 0);
                propF(*o, "Видимый луч", [](Object& x) -> float& { return x.beam; }, 0.f, 1.f, "%.2f", 0);
                Rect hint = row(44);
                ui.label(hint, "Фонарик светит по направлению конуса на значке. Вращайте его гизмо, чтобы навести луч. Можно прицепить к руке или голове.", 11, theme::textDim, 0);
            }
        } else if (o->type == ObjType::Camera) {
            sectionLabel("Камера");
            const int cf = curFrame();
            {   // угол обзора: ползунок меняет значение; если есть ключи - ключ на этом кадре
                const bool keyed = !o->fovKeys.empty();
                char lab[80];
                if (keyed) std::snprintf(lab, sizeof lab, "Угол обзора на кадре %d: %.0f°", cf, o->fovNow); else std::snprintf(lab, sizeof lab, "Угол обзора: %.0f°", o->fovNow);
                Rect sr = row(38);
                float v = o->fovNow;
                auto ap = [this, id, cf](float nv) {
                    Object* ob = scene.find(id);
                    if (!ob) return;
                    beginEdit();
                    nv = clampf(nv, 8.f, 140.f);
                    ob->fovDeg = nv;
                    if (!ob->fovKeys.empty()) {
                        bool found = false;
                        for (auto& k : ob->fovKeys) if (k.frame == cf) { k.v = nv; found = true; }
                        if (!found) { ScalarKey k; k.frame = cf; k.v = nv; ob->fovKeys.push_back(k); std::sort(ob->fovKeys.begin(), ob->fovKeys.end(), [](const ScalarKey& a, const ScalarKey& b) { return a.frame < b.frame; }); }
                    }
                    scene.evalCameras((float)cf);
                };
                if (slide(sr, lab, v, 8.f, 140.f, "", 100.f / std::max(1.f, sr.w / S), ap)) ap(v);
                Rect pr = row(36);
                static const float presets[4] = {75.f, 40.f, 25.f, 12.f};
                static const char* pn[4] = {"Широкий", "Обычный", "Портрет", "Телефото"};
                for (int i = 0; i < 4; i++) if (ui.button(cell(pr, i, 4, 4), pn[i], 0, 11.5f)) ap(presets[i]);
                Rect kr = row(42);
                bool has = false;
                for (auto& k : o->fovKeys) if (k.frame == cf) has = true;
                if (ui.button(cell(kr, 0, 2, 4), has ? "Обновить ключ (кадр " + std::to_string(cf) + ")" : "Ключ угла (кадр " + std::to_string(cf) + ")", 1, 12.5f)) {
                    beginEdit();
                    bool found = false;
                    for (auto& k : o->fovKeys) if (k.frame == cf) { k.v = o->fovNow; found = true; }
                    if (!found) { ScalarKey k; k.frame = cf; k.v = o->fovNow; o->fovKeys.push_back(k); std::sort(o->fovKeys.begin(), o->fovKeys.end(), [](const ScalarKey& a, const ScalarKey& b) { return a.frame < b.frame; }); }
                    scene.evalCameras((float)cf);
                    toast("Ключ угла обзора на кадре " + std::to_string(cf));
                }
                if (ui.button(cell(kr, 1, 2, 4), has ? "Убрать ключ здесь" : (keyed ? "Убрать все ключи" : "Нет ключей"), 0, 12.5f)) {
                    beginEdit();
                    if (has) o->fovKeys.erase(std::remove_if(o->fovKeys.begin(), o->fovKeys.end(), [cf](const ScalarKey& k) { return k.frame == cf; }), o->fovKeys.end());
                    else o->fovKeys.clear();
                    scene.evalCameras((float)cf);
                }
                Rect hint = row(44);
                ui.label(hint, "Зум по ключам: поставьте ключ в начале с одним углом и в конце с другим - камера плавно наезжает или отъезжает без движения.", 11, theme::textDim, 0);
            }
            {   // кинополосы: формат, паспарту (затемнение краёв во вьюпорте), ключ появления/исчезновения
                sectionLabel("Кинополосы (Letterbox)");
                Rect t = row(40);
                bool on = o->lbOn;
                if (ui.toggle(t, "Кинополосы (Letterbox)", on)) { beginEdit(); o->lbOn = on; scene.evalCameras((float)cf); editStarted_ = false; }
                if (ui.record) ui.rects.emplace("lb:toggle", t);
                if (o->lbOn) {
                    Rect fr = row(38);
                    int fk = ui.segmented(fr, {"16:9", "2.39:1", "4:3"}, o->lbFormat);
                    if (fk >= 0 && fk != o->lbFormat) { beginEdit(); o->lbFormat = fk; editStarted_ = false; }
                    if (ui.record) { ui.rects.emplace("lb:f0", cell(fr, 0, 3)); ui.rects.emplace("lb:f1", cell(fr, 1, 3)); ui.rects.emplace("lb:f2", cell(fr, 2, 3)); }
                    float pv = o->lbPass * 100.f;
                    Rect pr = row(38);
                    char pl[64];
                    std::snprintf(pl, sizeof pl, "Паспарту: %.0f%%", pv);
                    auto ap = [this, id](float nv) { Object* ob = scene.find(id); if (!ob) return; beginEdit(); ob->lbPass = clampf(nv, 50.f, 100.f) / 100.f; };
                    if (slide(pr, pl, pv, 50.f, 100.f, "", 50.f / std::max(1.f, pr.w / S), ap)) ap(pv);
                    if (ui.record) ui.rects.emplace("lb:pass", pr);
                    // ромб 32x32: ключ появления/исчезновения полос на текущем кадре (повторное нажатие меняет значение ключа)
                    Rect kr = row(36);
                    const float kb = 32 * S;
                    Rect key(kr.r() - kb, kr.cy() - kb * 0.5f, kb, kb);
                    bool has = false;
                    for (auto& k : o->lbKeys) if (k.frame == cf) has = true;
                    char ml[96];
                    std::snprintf(ml, sizeof ml, "Полосы на кадре %d: %s", cf, o->lbNow > 0.5f ? "есть" : "нет");
                    ui.label(Rect(kr.x, kr.y, kr.w - kb - 8 * S, kr.h), ml, 12.5f, theme::text, 0);
                    if (ui.record) ui.rects.emplace("lb:key", key);
                    if (ui.iconBtn(key, Icon::Key, has, nullptr, false)) {
                        beginEdit();
                        const float cur = o->lbNow > 0.5f ? 1.f : 0.f;
                        if (o->lbKeys.empty() && cf > scene.proj.frameStart) { ScalarKey k0; k0.frame = scene.proj.frameStart; k0.v = cur; k0.ease = 1; o->lbKeys.push_back(k0); }
                        bool found = false;
                        for (auto& k : o->lbKeys) if (k.frame == cf) { k.v = k.v > 0.5f ? 0.f : 1.f; found = true; }
                        if (!found) { ScalarKey k; k.frame = cf; k.v = cur > 0.5f ? 0.f : 1.f; k.ease = 1; o->lbKeys.push_back(k); std::sort(o->lbKeys.begin(), o->lbKeys.end(), [](const ScalarKey& a, const ScalarKey& b) { return a.frame < b.frame; }); }
                        scene.evalCameras((float)cf);
                        editStarted_ = false;
                    }
                    if (!o->lbKeys.empty()) {
                        Rect cr = row(36);
                        if (ui.button(cr, "Убрать ключи полос", 0, 12.5f)) { beginEdit(); o->lbKeys.clear(); scene.evalCameras((float)cf); editStarted_ = false; }
                    }
                    Rect hint = row(54);
                    ui.label(hint, "Полосы видны в виде из камеры поверх сцены, но под интерфейсом, и не мешают касаниям. В PNG и MP4 они чисто чёрные по пропорциям выходного кадра. Ключ: полосы плавно выезжают или исчезают.", 11, theme::textDim, 0);
                }
            }
            propF(*o, "Тряска камеры", [](Object& x) -> float& { return x.shake; }, 0.f, 1.f, "%.2f", 0);
            if (o->shake > 0.f) propF(*o, "Скорость тряски", [](Object& x) -> float& { return x.shakeSpeed; }, 0.2f, 4.f, "%.1f", 0);
            {
                const Object* lk = scene.find(o->lookAtId);
                Rect lr = row(40);
                if (ui.button(lr, std::string("Смотреть на: ") + (lk ? lk->name : std::string("нет (камера свободна)")), 0, 12.5f)) {
                    std::vector<std::string> items = {"Нет (камера свободна)"};
                    std::vector<int> ids = {-1};
                    for (auto& op2 : scene.objects) if (op2->id != id && op2->type != ObjType::Camera) { items.push_back(op2->name); ids.push_back(op2->id); }
                    pickList("Камера следит за", items, [this, id, ids](int i) {
                        if (Object* ob = scene.find(id)) { beginEdit(); ob->lookAtId = ids[(size_t)i]; scene.evalCameras((float)curFrame()); }
                    });
                }
            }
            Rect b1 = row(40);
            if (ui.button(cell(b1, 0, 2), "Камера = вид", 0, 13)) alignCameraToView();
            if (ui.button(cell(b1, 1, 2), o->id == scene.activeCamera ? "Активная ✓" : "Сделать активной", o->id == scene.activeCamera ? 0 : 1, 13)) { scene.pushUndo(); scene.activeCamera = id; }
        } else if (o->type == ObjType::Effect) {
            sectionLabel(std::string("Эффект: ") + kFxNames[(int)o->fx]);
            Rect bb = row(44);
            if (ui.button(bb, "Настройки эффекта…", 1, 14)) tab_ = Tab::Fx;
            Rect hint = row(34);
            ui.label(hint, "Эффект можно двигать как обычный объект и прицеплять к оружию, руке или кости.", 11, theme::textDim, 0);
        }

        // ----- прицепление -----
        sectionLabel("Прицепление");
        int cf = curFrame();
        const ParentKey* pk = scene.activeParent(*o, (float)cf);
        if (pk) {
            const Object* p = scene.find(pk->parent);
            std::string desc = "Прицеплён к: " + (p ? p->name : std::string("?"));
            if (p && pk->node >= 0 && p->type == ObjType::Model && p->model >= 0 && p->model < (int)scene.models.size() && scene.models[p->model].model) {
                const Model& m = *scene.models[p->model].model;
                if (pk->node < (int)m.nodes.size()) desc += " · " + (m.nodes[pk->node].name.empty() ? "кость " + std::to_string(pk->node) : m.nodes[pk->node].name);
            }
            Rect l = row(24);
            ui.g.icon(Icon::Link, Rect(l.x, l.y, 22 * S, 22 * S), theme::accent2);
            ui.g.text(ui.g.fit(desc, 13 * S, l.w - 30 * S), l.x + 28 * S, l.cy() + 5 * S, 13 * S, theme::text);
            {
                int nAtt = 0, nDet = 0;
                for (auto& k : o->parents) { if (k.parent >= 0) nAtt++; else nDet++; }
                bool permanent = nDet == 0 && nAtt == 1 && o->parents.front().frame <= scene.proj.frameStart;
                Rect ml = row(34);
                ui.label(ml, permanent ? "Режим: Parent — предмет приклеен на всю сцену. Чтобы он отпускался, нажмите «Бросить / отцепить» на нужном кадре." :
                                         "Режим: Child Of — связь включается и выключается по кадрам (события ниже).", 11.5f, theme::textDim, 0);
            }
            Rect b0 = row(42);
            parentKeyDiamond(Rect(b0.r() - 32 * S, b0.cy() - 16 * S, 32 * S, 32 * S), id);
            Rect b(b0.x, b0.y, b0.w - 38 * S, b0.h);
            if (ui.button(cell(b, 0, 2), "Отцепить (кадр " + std::to_string(cf) + ")", 2, 13)) {
                scene.pushUndo();
                if (scene.detach(id, cf)) toast("Отцеплено: предмет останется на месте и продолжит двигаться сам");
                scene.resetEffects(); scene.simulateTo(cf);
            }
            if (o->type == ObjType::Model) {
                Rect bt = row(40);
                if (ui.button(bt, "Бросить: отцепить + физика с этого кадра", 0, 12.5f)) {
                    scene.pushUndo();
                    if (scene.detach(id, cf)) {
                        o->phys.enabled = true; o->phys.kind = 0; o->phys.start = cf; o->phys.end = 0;
                        scene.bakePhysics();
                        toast("Брошено: с кадра " + std::to_string(cf) + " предмет падает по физике");
                    }
                    scene.resetEffects(); scene.simulateTo(cf);
                }
            }
            if (ui.button(cell(b, 1, 2), "Сменить цель…", 0, 13)) attachFlow(id);
            Rect b2 = row(38);
            if (ui.button(b2, "Поставить в точку кости (сброс смещения)", 0, 12.5f) && p) {
                scene.pushUndo();
                int nd = pk->node, pid = pk->parent;
                scene.attach(id, pid, nd, cf, true);
                scene.resetEffects(); scene.simulateTo(cf);
                toast("Предмет перенесён в точку кости");
            }
        } else {
            if (!o->parents.empty()) {
                int first = 1 << 30;
                for (auto& k : o->parents) if (k.parent >= 0) first = std::min(first, k.frame);
                Rect l = row(34);
                if (first < (1 << 30) && cf < first)
                    ui.label(l, "Сейчас кадр " + std::to_string(cf) + ": предмет ещё не прицеплен (прицеп с кадра " + std::to_string(first) + "). Перейдите дальше по шкале или прицепите заново «с начала».", 11.5f, theme::orange, 0);
                else
                    ui.label(l, "На этом кадре предмет отцеплен (см. события ниже).", 11.5f, theme::orange, 0);
                // последний родитель: «взять снова» с текущего кадра, не выбирая заново
                int lastPar = -1, lastNode = -1;
                for (auto& k : o->parents) if (k.parent >= 0 && k.frame <= cf) { lastPar = k.parent; lastNode = k.node; }
                if (lastPar < 0) for (auto& k : o->parents) if (k.parent >= 0) { lastPar = k.parent; lastNode = k.node; break; }
                if (lastPar >= 0 && scene.find(lastPar)) {
                    Rect bt = row(40);
                    if (ui.button(bt, "Взять снова (Child Of с кадра " + std::to_string(cf) + ")", 1, 12.5f)) {
                        scene.pushUndo();
                        int pid2 = lastPar, nd2 = lastNode;
                        if (scene.attach(id, pid2, nd2, cf, false, -1)) toast("Связь включена с кадра " + std::to_string(cf));
                        scene.resetEffects(); scene.simulateTo(cf);
                    }
                }
            }
            Rect b = row(42);
            parentKeyDiamond(Rect(b.r() - 32 * S, b.cy() - 16 * S, 32 * S, 32 * S), id);
            if (ui.button(Rect(b.x, b.y, b.w - 38 * S, b.h), "Прицепить к кости…", 1, 14)) attachFlow(id);
        }
        if (!o->parents.empty()) {
            Rect l = row(20);
            ui.label(l, "События прицепления", 11.5f, theme::textDim, 0);
            for (size_t i = 0; i < o->parents.size(); i++) {
                const ParentKey& k = o->parents[i];
                Rect rr = row(34);
                ui.g.rect(rr, theme::panel2, 8 * S);
                const Object* p = scene.find(k.parent);
                std::string t = "кадр " + std::to_string(k.frame) + (k.parent >= 0 ? " → " + (p ? p->name : std::string("?")) : std::string(": отцеплен"));
                ui.g.text(ui.g.fit(t, 13 * S, rr.w - 60 * S), rr.x + 10 * S, rr.cy() + 5 * S, 13 * S, k.parent >= 0 ? theme::accent2 : theme::orange);
                if (ui.iconBtn(Rect(rr.r() - 36 * S, rr.y + 2 * S, 30 * S, 30 * S), Icon::Close, false, nullptr, false)) {
                    scene.pushUndo();
                    o->parents.erase(o->parents.begin() + i);
                    scene.evaluate(frameF_);
                    scene.resetEffects(); scene.simulateTo(curFrame());
                    break;
                }
            }
        }
    }
    contentObj_ = form_.y - top + 24 * S;
    ui.endScroll();
}

// Ромб 32x32: ключ привязки на текущем кадре. Жёлтый - ключ есть.
void App::parentKeyDiamond(const Rect& r, int id) {
    const Object* o = scene.find(id);
    if (!o) return;
    const float S = ui.S;
    const int cf = curFrame();
    bool has = false;
    for (auto& k : o->parents) has |= k.frame == cf;
    const bool tap = ui.button(r, "", 0, 12.f);
    if (ui.record) ui.rects.emplace("parentKey", r);
    const float cx = r.cx(), cy = r.cy(), d = 9.f * S;
    const Col col = has ? Col::hex(0xE5B822) : theme::textDim;
    if (has) ui.g.quadFill(cx, cy - d, cx + d, cy, cx, cy + d, cx - d, cy, col);
    ui.g.line(cx, cy - d, cx + d, cy, 2.f * S, col);
    ui.g.line(cx + d, cy, cx, cy + d, 2.f * S, col);
    ui.g.line(cx, cy + d, cx - d, cy, 2.f * S, col);
    ui.g.line(cx - d, cy, cx, cy - d, 2.f * S, col);
    if (tap) {
        scene.pushUndo();
        const int res = scene.toggleParentKey(id, cf);
        toast(res > 0 ? "Ключ привязки записан на кадре " + std::to_string(cf) : "Ключ привязки на кадре " + std::to_string(cf) + " убран");
        scene.resetEffects(); scene.simulateTo(cf);
    }
}

// Прицепление: выбрать объект, затем кость, затем «оставить на месте» или «поставить в точку кости».
void App::attachFlow(int id) {
    std::vector<std::string> names;
    std::vector<int> ids;
    std::vector<Icon> icons;
    for (auto& op : scene.objects) {
        if (op->id == id || scene.wouldCycle(id, op->id)) continue;   // себя и свои дочерние предлагать нельзя
        names.push_back(op->name);
        ids.push_back(op->id);
        icons.push_back(typeIcon(*op));
    }
    if (ids.empty()) { toast("Нет объектов, к которым можно прицепить"); return; }
    pickList("Прицепить к объекту", names, [this, id, ids](int k) {
        int pid = ids[k];
        Object* p = scene.find(pid);
        std::vector<int> nodes;
        std::vector<std::string> nn;
        if (p && p->type == ObjType::Model && p->model >= 0 && p->model < (int)scene.models.size() && scene.models[p->model].model) {
            const Model& m = *scene.models[p->model].model;
            nodes = scene.boneNodes(*p);  // только настоящие суставы
            for (int j : nodes) nn.push_back("Кость: " + (m.nodes[j].name.empty() ? std::to_string(j) : m.nodes[j].name));
        }
        nn.push_back(nodes.empty() ? "Объект целиком" : "Весь объект (предмет не будет следовать за рукой)");
        const int bodyIdx = (int)nodes.size();
        auto doAttach = [this, id, pid](int node, bool snap, int from) {
            scene.pushUndo();
            int f = curFrame();
            if (scene.attach(id, pid, node, f, snap, from)) {
                int af = from >= 0 && from < f ? from : f;
                toast("Прицеплено с кадра " + std::to_string(af) + ". Двигайте кость — предмет следует за ней");
            } else toast("Нельзя прицепить: получится замкнутая цепочка");
            scene.resetEffects(); scene.simulateTo(f);
        };
        // Два режима, как в Blender: Parent (намертво на всю сцену) и Child Of (связь включается и выключается в нужный момент).
        auto askMode = [this, doAttach](int node, bool snap) {
            int f = curFrame(), f0 = scene.proj.frameStart;
            if (f <= f0) { doAttach(node, snap, -1); return; }
            pickList("Режим прицепа",
                     {"Parent — намертво, на всю сцену (с кадра " + std::to_string(f0) + ")",
                      "Child Of — только с кадра " + std::to_string(f) + " (потом можно отцепить: взял со стола → выстрел → бросил)"},
                     [doAttach, node, snap, f0](int q) { doAttach(node, snap, q == 0 ? f0 : -1); }, {Icon::Link, Icon::Key});
        };
        auto askSnap = [this, askMode](int node) {
            pickList("Где будет предмет", {"Оставить как сейчас (смещение сохранится)", "Поставить точно в точку кости"},
                     [askMode, node](int q) { askMode(node, q == 1); }, {Icon::Link, Icon::Bone});
        };
        if (nodes.empty()) askSnap(-1);
        else pickList("К какой кости прицепить", nn, [askSnap, nodes, bodyIdx](int q) { askSnap(q == bodyIdx ? -1 : nodes[q]); });
    }, icons);
}

// ============================================================ панель «Анимация»
// Готовая постановка «кино-свет»: тёмный фон, глянцевый пол, красный контровой слева и голубой справа.
void App::applyCineLight() {
    scene.pushUndo();
    RenderSettings& rs = scene.render;
    Vec3 c{0, 0, 0};
    const Object* who = scene.find(scene.selected);
    if (!who || who->type != ObjType::Model) {
        who = nullptr;
        for (auto& o : scene.objects) if (o->type == ObjType::Model && o->visibleNow) { who = o.get(); break; }
    }
    if (who) { c = transformPoint(who->world, Vec3()); c.y = 0.f; }
    const int keep = scene.selected;
    rs.skyBrightness = 0.12f; rs.floor = true; rs.floorRoughness = 0.28f;
    rs.floorColor[0] = rs.floorColor[1] = 0.16f; rs.floorColor[2] = 0.167f;
    rs.dfog = true; rs.dfogDensity = 0.92f; rs.dfogRange = 16.f;
    rs.dfogColor[0] = 0.008f; rs.dfogColor[1] = 0.011f; rs.dfogColor[2] = 0.022f;
    rs.bloom = true; rs.bloomStrength = 0.45f; rs.vignette = true; rs.rim = 1.1f; rs.specGain = 1.2f; rs.contrast = 1.1f;
    for (auto& o : scene.objects) if (o->type == ObjType::Light && o->light == LightKind::Sun) o->energy = std::min(o->energy, 0.5f);
    auto lamp = [&](Vec3 at, float r, float g, float b, float energy) {
        const int id = scene.addLight(LightKind::Point);
        if (Object* l = scene.find(id)) {
            l->t = c + at; l->lcolor[0] = r; l->lcolor[1] = g; l->lcolor[2] = b; l->energy = energy; l->lradius = 9.f;
        }
    };
    lamp({-1.9f, 1.9f, -1.1f}, 1.f, 0.08f, 0.05f, 38.f);
    lamp({2.0f, 1.6f, -0.7f}, 0.08f, 0.38f, 1.f, 34.f);
    scene.selected = keep;
    scene.evaluate(frameF_);
    autoSaveDirty_ = true;
    toast("Кино-свет включён. Лампы можно двигать и перекрашивать");
}

void App::panelAnim(const Rect& r) {
    float S = ui.S;
    ScrollState& sc = scrollAnim_;
    form_.x = r.x + 12 * S; form_.w = r.w - 24 * S; form_.y = r.y + 8 * S - sc.off;
    float top = r.y - sc.off;
    ui.beginScroll(r, sc, contentAnim_);
    sectionLabel("Проект");
    {
        Rect seg = row(38);
        int fpsv[4] = {12, 24, 30, 60};
        int cur = -1;
        for (int i = 0; i < 4; i++) if (scene.proj.fps == fpsv[i]) cur = i;
        int k = ui.segmented(seg, {"12 к/с", "24 к/с", "30 к/с", "60 к/с"}, cur);
        if (k >= 0) { scene.pushUndo(); scene.proj.fps = fpsv[k]; scene.resetEffects(); scene.simulateTo(curFrame()); }
        Rect line = row(38);
        float a = (float)scene.proj.frameStart, b = (float)scene.proj.frameEnd;
        auto applyA = [this](float nv) { beginEdit(); scene.proj.frameStart = std::max(0, std::min((int)std::lround(nv), scene.proj.frameEnd - 1)); };
        auto applyB = [this](float nv) { beginEdit(); scene.proj.frameEnd = std::max(scene.proj.frameStart + 1, std::min((int)std::lround(nv), 20000)); };
        if (slide(cell(line, 0, 2), "Первый кадр", a, 0, 0, "%.0f", 0.15f, applyA)) applyA(a);
        if (slide(cell(line, 1, 2), "Последний кадр", b, 0, 0, "%.0f", 0.3f, applyB)) applyB(b);
    }
    Object* o = scene.find(scene.selected);
    int cf = curFrame();
    if (o && scene.isCharacter(*o)) {   // именованные клипы: каждый уйдёт в GLB отдельной анимацией
        sectionLabel("Игровые клипы (Godot)");
        for (const auto& c : o->gameClips) {
            Rect rr = row(40);
            const bool on = cf >= c.start && cf <= c.end;
            if (ui.record) ui.rects["clip:row" + std::to_string(c.id)] = rr;
            if (ui.listRow(rr, on)) {
                if (on) gameClipMenu(o->id, c.id);
                else { clipPick_ = c.id; clipSel_ = o->id; playing_ = false; gotoFrame(c.start); }
            }
            char d[48];
            std::snprintf(d, sizeof d, "%.1f с  |  %d-%d", (double)(c.end - c.start) / std::max(1, scene.proj.fps), c.start, c.end);
            ui.g.text(ui.g.fit(c.name, 14 * S, rr.w - 140 * S), rr.x + 12 * S, rr.cy() + 5 * S, 14 * S, theme::text);
            ui.g.textIn(Rect(rr.r() - 130 * S, rr.y, 120 * S, rr.h), d, 12 * S, theme::textDim, 2);
        }
        Rect nr = row(40);
        if (ui.record) ui.rects["clip:new"] = nr;
        if (ui.button(nr, "Новый клип анимации", 1, 14)) newGameClip(o->id);
    }
    libraryPanel();
    o = scene.find(scene.selected);
    if (o && o->type == ObjType::Model && o->model >= 0 && o->model < (int)scene.models.size() && scene.models[o->model].model) {
        const Model& m = *scene.models[o->model].model;
        sectionLabel("Анимация модели «" + o->name + "»");
        if (m.clips.empty()) {
            Rect l = row(30);
            ui.label(l, "В этой модели нет анимаций. Двигайте её ключами.", 12, theme::textDim, 0);
        } else {
            Rect l = row(20);
            ui.label(l, "Тап: включить клип с текущего кадра (с плавным переходом)", 11, theme::textDim, 0);
            int activeClip = -2;
            for (auto& k : o->clipKeys) if (k.frame <= cf) activeClip = k.clip;
            {
                Rect rr = row(40);
                if (ui.listRow(rr, activeClip == -1)) { scene.pushUndo(); scene.setClip(o->id, cf, -1, 1.f, true); }
                ui.g.text("Поза покоя", rr.x + 12 * S, rr.cy() + 5 * S, 14 * S, theme::text);
            }
            for (size_t i = 0; i < m.clips.size(); i++) {
                Rect rr = row(40);
                if (ui.listRow(rr, activeClip == (int)i)) { scene.pushUndo(); scene.setClip(o->id, cf, (int)i, 1.f, true); scene.resetEffects(); scene.simulateTo(cf); }
                std::string nm = m.clips[i].name.empty() ? "Клип " + std::to_string(i + 1) : m.clips[i].name;
                char d[32];
                std::snprintf(d, sizeof d, "%.1f с", m.clips[i].duration);
                ui.g.text(ui.g.fit(nm, 14 * S, rr.w - 90 * S), rr.x + 12 * S, rr.cy() + 5 * S, 14 * S, theme::text);
                ui.g.textIn(Rect(rr.r() - 80 * S, rr.y, 70 * S, rr.h), d, 12 * S, theme::textDim, 2);
            }
            // ключи клипов
            if (!o->clipKeys.empty()) {
                Rect l2 = row(20);
                ui.label(l2, "Ключи клипов", 11.5f, theme::textDim, 0);
                for (size_t i = 0; i < o->clipKeys.size(); i++) {
                    ClipKey& k = o->clipKeys[i];
                    Rect rr = row(40);
                    ui.g.rect(rr, theme::panel2, 8 * S);
                    std::string cn = k.clip < 0 ? "поза покоя" : (k.clip < (int)m.clips.size() ? (m.clips[k.clip].name.empty() ? "клип " + std::to_string(k.clip + 1) : m.clips[k.clip].name) : "?");
                    ui.g.text(ui.g.fit("кадр " + std::to_string(k.frame) + ": " + cn, 13 * S, rr.w * 0.45f), rr.x + 10 * S, rr.cy() + 5 * S, 13 * S, theme::text);
                    Rect sp(rr.x + rr.w * 0.5f, rr.y + 4 * S, rr.w * 0.34f, rr.h - 8 * S);
                    float spd = k.speed;
                    int idx = (int)i, oid = o->id;
                    auto ap = [this, oid, idx](float nv) { Object* ob = scene.find(oid); if (!ob || idx >= (int)ob->clipKeys.size()) return; beginEdit(); ob->clipKeys[idx].speed = clampf(nv, 0.1f, 4.f); };
                    if (slide(sp, "×", spd, 0.1f, 4.f, "%.2f", 0.01f, ap)) ap(spd);
                    if (ui.iconBtn(Rect(rr.r() - 36 * S, rr.y + 5 * S, 30 * S, 30 * S), Icon::Close, false, nullptr, false)) {
                        scene.pushUndo();
                        o->clipKeys.erase(o->clipKeys.begin() + i);
                        scene.evaluate(frameF_);
                        break;
                    }
                }
            }
        }
    }
    if (o) {
        sectionLabel("Видимость");
        Rect b = row(40);
        if (ui.button(cell(b, 0, 2), "Показать на кадре " + std::to_string(cf), 0, 12.5f)) {
            scene.pushUndo();
            bool done = false;
            for (auto& k : o->visKeys) if (k.frame == cf) { k.visible = true; done = true; }
            if (!done) { VisKey k; k.frame = cf; k.visible = true; o->visKeys.push_back(k); }
            std::sort(o->visKeys.begin(), o->visKeys.end(), [](const VisKey& a, const VisKey& c) { return a.frame < c.frame; });
            scene.evaluate(frameF_);
        }
        if (ui.button(cell(b, 1, 2), "Скрыть на кадре " + std::to_string(cf), 0, 12.5f)) {
            scene.pushUndo();
            bool done = false;
            for (auto& k : o->visKeys) if (k.frame == cf) { k.visible = false; done = true; }
            if (!done) { VisKey k; k.frame = cf; k.visible = false; o->visKeys.push_back(k); }
            std::sort(o->visKeys.begin(), o->visKeys.end(), [](const VisKey& a, const VisKey& c) { return a.frame < c.frame; });
            scene.evaluate(frameF_);
        }
        if (!o->visKeys.empty()) {
            for (size_t i = 0; i < o->visKeys.size(); i++) {
                Rect rr = row(34);
                ui.g.rect(rr, theme::panel2, 8 * S);
                ui.g.text("кадр " + std::to_string(o->visKeys[i].frame) + (o->visKeys[i].visible ? ": показан" : ": скрыт"), rr.x + 10 * S, rr.cy() + 5 * S, 13 * S, theme::text);
                if (ui.iconBtn(Rect(rr.r() - 36 * S, rr.y + 2 * S, 30 * S, 30 * S), Icon::Close, false, nullptr, false)) {
                    scene.pushUndo();
                    o->visKeys.erase(o->visKeys.begin() + i);
                    scene.evaluate(frameF_);
                    break;
                }
            }
        }
        if (!o->keys.empty()) {
            sectionLabel("Ключи положения");
            for (size_t i = 0; i < o->keys.size(); i++) {
                TKey& k = o->keys[i];
                Rect rr = row(40);
                ui.g.rect(rr, theme::panel2, 8 * S);
                ui.g.text("кадр " + std::to_string(k.frame), rr.x + 10 * S, rr.cy() + 5 * S, 14 * S, theme::text);
                static const char* en[3] = {"линейно", "плавно", "ступенька"};
                Rect eb(rr.x + rr.w * 0.38f, rr.y + 4 * S, rr.w * 0.46f, rr.h - 8 * S);
                if (ui.button(eb, en[std::max(0, std::min(2, k.ease))], 0, 12)) { scene.pushUndo(); k.ease = (k.ease + 1) % 3; scene.evaluate(frameF_); }
                if (ui.iconBtn(Rect(rr.r() - 36 * S, rr.y + 5 * S, 30 * S, 30 * S), Icon::Close, false, nullptr, false)) {
                    scene.pushUndo();
                    o->keys.erase(o->keys.begin() + i);
                    scene.evaluate(frameF_);
                    break;
                }
            }
        }
    }
    contentAnim_ = form_.y - top + 24 * S;
    ui.endScroll();
}

// ============================================================ панель «Рендер»
void App::panelRender(const Rect& r) {
    float S = ui.S;
    ScrollState& sc = scrollRender_;
    form_.x = r.x + 12 * S; form_.w = r.w - 24 * S; form_.y = r.y + 8 * S - sc.off;
    float top = r.y - sc.off;
    ui.beginScroll(r, sc, contentRender_);
    RenderSettings& rs = scene.render;
    auto sl = [&](const char* label, float& field, float lo, float hi, const char* fmt) {
        float v = field;
        Rect rr = row(38);
        float* fp = &field;
        auto apply = [this, fp, lo, hi](float nv) { beginEdit(); *fp = clampf(nv, lo, hi); };
        if (slide(rr, label, v, lo, hi, fmt, (hi - lo) / std::max(1.f, rr.w / S), apply)) apply(v);
    };
    sectionLabel("Экспорт");
    Rect eb = row(46);
    if (ui.button(cell(eb, 0, 2), "Кадр PNG", 1, 15)) startStillExport();
    if (ui.button(cell(eb, 1, 2), "Видео MP4", 1, 15)) startVideoExport();
    if (plat.bgStart) {
        Rect tg = row(40);
        if (ui.record) ui.rects["export:bg"] = tg;
        if (ui.toggle(tg, "Рендерить в фоне (при сворачивании)", settings.bgRender)) saveSettings();
    }
    {
        Rect gb = row(44);
        if (ui.button(gb, "Анимация скелета GLB (Godot 4)", 0, 14)) skeletalExportMenu();
        Rect gh = row(62);
        ui.label(gh, "Запекает движение костей по кадрам: клип, ключи, рэгдолл. Предметы в руках уходят в файл (брошенные - в мировых координатах), можно экспортировать сразу всех персонажей сцены. Файл появится в «Загрузки/PrismLab». Ткань в GLB не попадает.", 11, theme::textDim, 0);
        Rect rb = row(44);
        if (ui.record) ui.rects["export:roblox"] = rb;
        if (ui.button(rb, "Roblox: экспорт .rbxm", 0, 14)) robloxExportMenu();
        Rect rh = row(62);
        ui.label(rh, "Анимация персонажа (KeyframeSequence) или модель/сцена из блоков Part по габаритам мешей. Саму форму 3D-меша в .rbxm вложить нельзя: Roblox берёт её только со своих серверов.", 11, theme::textDim, 0);
    }
    {
        sectionLabel("Формат кадра и видео");
        Rect fr = row(40);
        int cur = rs.exportW == rs.exportH ? 2 : (rs.exportH > rs.exportW ? 0 : 1);
        int k = ui.segmented(fr, {"Вертикальный 9:16", "Горизонтальный 16:9", "Квадрат"}, cur);
        if (k >= 0 && k != cur) {
            scene.pushUndo();
            int longSide = std::max(rs.exportW, rs.exportH), shortSide = std::min(rs.exportW, rs.exportH);
            auto even = [](float v) { int n = (int)std::lround(v); return std::max(2, n - (n & 1)); };
            if (k == 0) { rs.exportH = longSide; rs.exportW = even(longSide * 9.f / 16.f); }
            else if (k == 1) { rs.exportW = longSide; rs.exportH = even(longSide * 9.f / 16.f); }
            else rs.exportW = rs.exportH = even((float)(cur == 0 ? shortSide : longSide * 9.f / 16.f));
            autoSaveDirty_ = true;
        }
        Rect sw = row(40);
        if (ui.button(sw, "Повернуть кадр (поменять ширину и высоту)", 0, 13)) { scene.pushUndo(); std::swap(rs.exportW, rs.exportH); autoSaveDirty_ = true; }
    }
    {
        Rect pr = row(40);
        char b[64];
        std::snprintf(b, sizeof b, "Размер: %d × %d", rs.exportW, rs.exportH);
        if (ui.button(pr, b, 0, 14)) {
            static const int pw[] = {720, 1080, 1080, 1280, 1920, 2160};
            static const int ph[] = {1280, 1920, 1080, 720, 1080, 3840};
            pickList("Размер кадра", {"720 × 1280 (9:16)", "1080 × 1920 (9:16)", "1080 × 1080 (1:1)", "1280 × 720 (16:9)", "1920 × 1080 (16:9)", "2160 × 3840 (4K, 9:16)"},
                     [this](int i) { scene.pushUndo(); scene.render.exportW = pw[i]; scene.render.exportH = ph[i]; });
        }
        Rect q1 = row(38);
        int sv[3] = {8, 24, 64}, cur = rs.stillSamples <= 8 ? 0 : (rs.stillSamples <= 24 ? 1 : 2);
        Rect l = q1;
        (void)l;
        int k = ui.segmented(q1, {"Кадр: быстро", "Кадр: хорошо", "Кадр: макс."}, cur);
        if (k >= 0) { beginEdit(); rs.stillSamples = sv[k]; editStarted_ = false; }
        Rect q2 = row(38);
        int vs[3] = {1, 3, 6}, curv = rs.videoSamples <= 1 ? 0 : (rs.videoSamples <= 3 ? 1 : 2);
        int k2 = ui.segmented(q2, {"Видео: быстро", "Видео: хорошо", "Видео: макс."}, curv);
        if (k2 >= 0) { beginEdit(); rs.videoSamples = vs[k2]; editStarted_ = false; }
        Rect q3 = row(38);
        int bv[3] = {8, 16, 30}, curb = rs.videoBitrateMbps <= 8 ? 0 : (rs.videoBitrateMbps <= 16 ? 1 : 2);
        int k3 = ui.segmented(q3, {"8 Мбит/с", "16 Мбит/с", "30 Мбит/с"}, curb);
        if (k3 >= 0) { beginEdit(); rs.videoBitrateMbps = bv[k3]; editStarted_ = false; }
    }
    sectionLabel("Видео-референс (плоскость камеры)");
    {
        Rect t1 = row(38);
        bool a = rs.vrShow;
        if (ui.toggle(t1, "Показывать видео", a)) { beginEdit(); rs.vrShow = a; editStarted_ = false; }
        Rect pb = row(44);
        std::string nm = rs.vrLabel.empty() ? std::string("Выбрать видео…") : (rs.vrLabel.size() > 26 ? rs.vrLabel.substr(0, 26) + "…" : rs.vrLabel);
        if (ui.button(cell(pb, 0, 2), nm.c_str(), rs.vrPath.empty() ? 1 : 0, 12.5f)) {
            if (!plat.pickMedia) toast("Выбор файла недоступен на этом устройстве");
            else { jobPurpose_ = 6; jobTarget_ = -1; plat.pickMedia(6); }
        }
        if (ui.button(cell(pb, 1, 2), "Убрать", 0, 12.5f)) { if (!rs.vrPath.empty()) { scene.pushUndo(); rs.vrPath.clear(); rs.vrLabel.clear(); rs.vrShow = false; autoSaveDirty_ = true; } }
        if (!rs.vrPath.empty()) {
            Rect q = row(38);
            int k = ui.segmented(q, {"За сценой", "Поверх сцены"}, rs.vrMode == 0 ? 0 : 1);
            if (k >= 0 && k != (rs.vrMode == 0 ? 0 : 1)) { beginEdit(); rs.vrMode = k; editStarted_ = false; }
            sl("Сдвиг видео, кадров", rs.vrOffset, -600.f, 600.f, "%.0f");
            if (rs.vrMode != 0) sl("Прозрачность", rs.vrOpacity, 0.05f, 1.f, "%.2f");
            Rect t2 = row(38);
            bool fit = rs.vrFit;
            if (ui.toggle(t2, "Вписать кадр целиком (без обрезки)", fit)) { beginEdit(); rs.vrFit = fit; editStarted_ = false; }
            if (rs.vrMode != 0) {   // положение видео: жестами во вьюпорте (1 палец - перенос, 2 - масштаб и поворот) или кнопками
                Rect fl = row(40);
                if (ui.button(cell(fl, 0, 2), "Отразить ↔", rs.vrFlipX ? 1 : 0, 12.5f)) { beginEdit(); rs.vrFlipX = !rs.vrFlipX; editStarted_ = false; }
                if (ui.button(cell(fl, 1, 2), "Отразить ↕", rs.vrFlipY ? 1 : 0, 12.5f)) { beginEdit(); rs.vrFlipY = !rs.vrFlipY; editStarted_ = false; }
                if (ui.record) { ui.rects.emplace("vr:flipX", cell(fl, 0, 2)); ui.rects.emplace("vr:flipY", cell(fl, 1, 2)); }
                Rect rr2 = row(40);
                if (ui.button(cell(rr2, 0, 2), "Поворот 90°", 0, 12.5f)) { beginEdit(); rs.vrRot90 = (rs.vrRot90 + 1) & 3; editStarted_ = false; }
                if (ui.button(cell(rr2, 1, 2), "Сбросить", 0, 12.5f)) {
                    beginEdit();
                    rs.vrOffX = rs.vrOffY = 0.f; rs.vrScale = 1.f; rs.vrRot = 0.f; rs.vrFlipX = rs.vrFlipY = false; rs.vrRot90 = 0;
                    editStarted_ = false;
                }
                if (ui.record) { ui.rects.emplace("vr:rot90", cell(rr2, 0, 2)); ui.rects.emplace("vr:reset", cell(rr2, 1, 2)); }
                Rect lk = row(38);
                bool locked = rs.vrLocked;
                if (ui.toggle(lk, "Зафиксировать видео", locked)) { beginEdit(); rs.vrLocked = locked; editStarted_ = false; }
                if (ui.record) ui.rects.emplace("vr:lockToggle", lk);
                Rect hint = row(40);
                ui.label(hint, "Один палец по видео двигает его, два пальца меняют размер и поворот. Замок на рамке или этот переключатель пропускает касания в 3D-сцену.", 11, theme::textDim, 0);
            }
        }
        Rect h = row(62);
        ui.label(h, "Кадр видео = (кадр таймлайна - 1 - сдвиг) × (fps видео / fps сцены). Режим «За сценой» заменяет небо и пол и отключает свечение, чтобы видео осталось точным. Видео разбирается аппаратным декодером в несколько потоков, до 720p и 60 секунд.", 11, theme::textDim, 0);
    }
    sectionLabel("Размытие в движении");
    {
        Rect t1 = row(38), t2 = row(38);
        bool a = rs.mbView, b = rs.mbExport;
        if (ui.toggle(t1, "Во вьюпорте (по умолчанию выкл.)", a)) { beginEdit(); rs.mbView = a; editStarted_ = false; }
        if (ui.toggle(t2, "В экспорте (кадр PNG и видео MP4)", b)) { beginEdit(); rs.mbExport = b; editStarted_ = false; }
        if (rs.mbView || rs.mbExport) {
            sl("Выдержка", rs.mbShutter, 0.05f, 1.f, "%.2f");
            {   // «Сила» с ромбом-ключом 32x32: ключ пишет силу на текущем кадре; 0 - эффект выключен
                Rect line = row(34);
                const float kb = 32 * S;
                Rect key(line.r() - kb, line.cy() - kb * 0.5f, kb, kb);
                Rect sr(line.x, line.cy() - 15 * S, key.x - 4 * S - line.x, 30 * S);
                const int cfm = curFrame();
                bool has = false;
                for (auto& k : rs.mbKeys) if (k.frame == cfm) has = true;
                float shown = rs.mbKeys.empty() ? rs.mbStrength : Scene::sampleScalarKeys(rs.mbKeys, (float)cfm, rs.mbStrength);
                auto apS = [this, cfm](float nv) {
                    beginEdit();
                    nv = clampf(nv, 0.f, 3.f);
                    scene.render.mbStrength = nv;
                    if (!scene.render.mbKeys.empty()) {   // есть ключи: ползунок меняет ключ на этом кадре
                        bool found = false;
                        for (auto& k : scene.render.mbKeys) if (k.frame == cfm) { k.v = nv; found = true; }
                        if (!found) { ScalarKey k; k.frame = cfm; k.v = nv; scene.render.mbKeys.push_back(k); std::sort(scene.render.mbKeys.begin(), scene.render.mbKeys.end(), [](const ScalarKey& a, const ScalarKey& b) { return a.frame < b.frame; }); }
                    }
                };
                if (ui.record) { ui.rects.emplace("mb:strength", sr); ui.rects.emplace("mb:key", key); }
                if (slide(sr, "Сила", shown, 0.f, 3.f, "%.2f", 3.f / std::max(1.f, sr.w / S), apS)) apS(shown);
                const Col yellow = Col::hex(0xE5B822);
                if (ui.iconBtn(key, Icon::Key, has, has ? &yellow : nullptr, false)) {
                    beginEdit();
                    auto& mk = scene.render.mbKeys;
                    if (has) mk.erase(std::remove_if(mk.begin(), mk.end(), [cfm](const ScalarKey& k) { return k.frame == cfm; }), mk.end());
                    else { ScalarKey k; k.frame = cfm; k.v = shown; mk.push_back(k); std::sort(mk.begin(), mk.end(), [](const ScalarKey& a, const ScalarKey& b) { return a.frame < b.frame; }); toast("Ключ размытия на кадре " + std::to_string(cfm)); }
                    editStarted_ = false;
                }
            }
            Rect q = row(38);
            int cur = rs.mbSamples <= 6 ? 0 : (rs.mbSamples <= 7 ? 1 : 2);
            int k = ui.segmented(q, {"6 выборок", "7 выборок", "8 выборок"}, cur);
            if (k >= 0) { beginEdit(); rs.mbSamples = 6 + k; editStarted_ = false; }
        }
        Rect h = row(48);
        ui.label(h, "Размытие по скорости каждого предмета и каждой кости скелета. Ромб рядом с «Сила» ставит ключ на текущем кадре, между ключами сила плавно меняется (0 - выключено). Выключено - никаких лишних проходов и памяти.", 11, theme::textDim, 0);
    }
    sectionLabel("Глубина резкости (DoF)");
    {
        Rect t1 = row(38), t2 = row(38);
        bool a = rs.dofView, b = rs.dofExport;
        if (ui.toggle(t1, "Во вьюпорте (по умолчанию выкл.)", a)) { beginEdit(); rs.dofView = a; editStarted_ = false; }
        if (ui.toggle(t2, "В экспорте (кадр PNG и видео MP4)", b)) { beginEdit(); rs.dofExport = b; editStarted_ = false; }
        if (rs.dofView || rs.dofExport) {
            sl("Диафрагма f/", rs.dofFStop, 0.95f, 22.f, "%.1f");
            if (!rs.dofAuto) sl("Дистанция фокуса, м", rs.dofFocus, 0.3f, 60.f, "%.1f");
            Rect ab = row(44);
            bool hasSel = scene.find(scene.selected) != nullptr;
            if (ui.button(cell(ab, 0, 2), "Автофокус на выбранном", rs.dofAuto ? 1 : 0, 12.5f)) {
                if (hasSel) {
                    scene.pushUndo();
                    rs.dofTarget = scene.selected;
                    rs.dofBone = (selBone_ >= 0 && scene.find(scene.selected) && scene.find(scene.selected)->type == ObjType::Model) ? selBone_ : -1;
                    rs.dofAuto = true;
                    float d = 0;
                    if (Renderer::autofocusDistance(scene, view_, d)) rs.dofFocus = d;
                    autoSaveDirty_ = true;
                } else toast("Сначала выберите предмет или кость");
            }
            if (ui.button(cell(ab, 1, 2), "Фокус вручную", rs.dofAuto ? 0 : 1, 12.5f)) {
                if (rs.dofAuto) { scene.pushUndo(); rs.dofAuto = false; autoSaveDirty_ = true; }
            }
            Rect q = row(38);
            int cur = rs.dofSamples <= 9 ? 0 : (rs.dofSamples <= 10 ? 1 : 2);
            int k = ui.segmented(q, {"8 выборок", "10 выборок", "12 выборок"}, cur);
            if (k >= 0) { beginEdit(); rs.dofSamples = k == 0 ? 8 : (k == 1 ? 10 : 12); editStarted_ = false; }
        }
        Rect h = row(48);
        ui.label(h, "Боке считается в половинном разрешении. Автофокус держит резкость на выбранном предмете или кости, пока он движется.", 11, theme::textDim, 0);
    }
    sectionLabel("Небо и время суток");
    {
        Rect t = row(38);
        bool v = rs.todOn;
        if (ui.toggle(t, "Небо и свет по времени суток", v)) { beginEdit(); rs.todOn = v; editStarted_ = false; }
        if (rs.todOn) {
            Rect pr = row(42);
            static const char* nm[4] = {"Утро", "День", "Закат", "Ночь"};
            static const float hrs[4] = {7.f, 12.f, 17.7f, 23.5f};
            for (int i = 0; i < 4; i++) {
                bool on = std::fabs(rs.tod - hrs[i]) < 0.75f;
                if (ui.button(cell(pr, i, 4, 4), nm[i], on ? 1 : 0, 12.5f)) { scene.pushUndo(); rs.tod = hrs[i]; autoSaveDirty_ = true; }
            }
            const bool keyed = !rs.todKeys.empty();
            float hh = keyed ? rs.todNow : rs.tod;
            Rect sr = row(38);
            char lab[64];
            int hi = (int)hh % 24, mi = (int)((hh - std::floor(hh)) * 60.f);
            if (keyed) std::snprintf(lab, sizeof lab, "Время на кадре %d: %02d:%02d", curFrame(), hi, mi);
            else std::snprintf(lab, sizeof lab, "Время: %02d:%02d", hi, mi);
            auto ap = [this](float nv) {
                beginEdit();
                nv = clampf(nv, 0.f, 24.f);
                scene.render.tod = nv;
                if (!scene.render.todKeys.empty()) {  // есть ключи: движение ползунка меняет ключ на этом кадре
                    int cf = curFrame();
                    bool found = false;
                    for (auto& k : scene.render.todKeys) if (k.frame == cf) { k.hours = nv; found = true; }
                    if (!found) { TodKey k; k.frame = cf; k.hours = nv; scene.render.todKeys.push_back(k); }
                    scene.evalEnvironment((float)cf);
                }
            };
            if (slide(sr, lab, hh, 0.f, 24.f, "", 24.f / std::max(1.f, sr.w / S), ap)) ap(hh);
            {
                Rect kr = row(42);
                int cf = curFrame();
                bool has = false;
                for (auto& k : rs.todKeys) if (k.frame == cf) has = true;
                if (ui.button(cell(kr, 0, 2, 4), has ? "Обновить ключ (кадр " + std::to_string(cf) + ")" : "Ключ времени (кадр " + std::to_string(cf) + ")", 1, 12.5f)) {
                    scene.pushUndo();
                    bool found = false;
                    for (auto& k : rs.todKeys) if (k.frame == cf) { k.hours = keyed ? rs.todNow : rs.tod; found = true; }
                    if (!found) { TodKey k; k.frame = cf; k.hours = keyed ? rs.todNow : rs.tod; rs.todKeys.push_back(k); }
                    scene.evalEnvironment((float)cf);
                    autoSaveDirty_ = true;
                    toast("Ключ времени поставлен на кадр " + std::to_string(cf));
                }
                if (ui.button(cell(kr, 1, 2, 4), has ? "Убрать ключ здесь" : (keyed ? "Убрать все ключи" : "Нет ключей"), 0, 12.5f)) {
                    scene.pushUndo();
                    if (has) rs.todKeys.erase(std::remove_if(rs.todKeys.begin(), rs.todKeys.end(), [cf](const TodKey& k) { return k.frame == cf; }), rs.todKeys.end());
                    else rs.todKeys.clear();
                    scene.evalEnvironment((float)cf);
                    autoSaveDirty_ = true;
                }
            }
            if (keyed) {
                Rect kh = row(44);
                ui.label(kh, "Время идёт по ключам: между ключами время плывёт вперёд (например 17:00 → 06:00 пройдёт через ночь). Ключи видны на шкале времени в строке «Время суток».", 11, theme::textDim, 0);
            }
            Rect hint = row(56);
            ui.label(hint, "Ночью появляются луна и звёзды, на закате небо оранжевое. Направление солнца берётся из объекта «Солнце» (по горизонтали), высота — по времени. Для ночных сцен добавьте «Фонарик».", 11, theme::textDim, 0);
        } else {
            Rect hint = row(40);
            ui.label(hint, "Выключено: цвета неба задаются вручную. Включите, чтобы выбрать утро, день, закат или ночь.", 11, theme::textDim, 0);
        }
    }
    sectionLabel("Погода");
    {
        static const char* wn[6] = {"Нет", "Дождь", "Снег", "Туман", "Гроза", "Песчаная буря"};
        Rect w1 = row(40), w2 = row(40);
        int cur = rs.weather;
        for (int i = 0; i < 6; i++) {
            Rect c = i < 3 ? cell(w1, i, 3, 4) : cell(w2, i - 3, 3, 4);
            if (ui.button(c, wn[i], cur == i ? 1 : 0, 12.5f)) {
                scene.pushUndo();
                rs.weather = i;
                if (i != 0 && rs.weatherAmount < 0.05f) rs.weatherAmount = 0.7f;
                scene.evalEnvironment((float)curFrame());
                autoSaveDirty_ = true;
            }
        }
        if (rs.weather != 0) {
            const bool keyed = !rs.weatherKeys.empty();
            char lab[64];
            std::snprintf(lab, sizeof lab, "Сила на кадре %d: %d%%", curFrame(), (int)std::lround((keyed ? rs.weatherNow : rs.weatherAmount) * 100.f));
            float amt = keyed ? rs.weatherNow : rs.weatherAmount;
            Rect sr = row(38);
            auto ap = [this](float nv) {
                beginEdit();
                nv = clampf(nv, 0.f, 1.f);
                scene.render.weatherAmount = nv;
                if (!scene.render.weatherKeys.empty()) {
                    int cf = curFrame();
                    bool found = false;
                    for (auto& k : scene.render.weatherKeys) if (k.frame == cf) { k.amount = nv; found = true; }
                    if (!found) { WeatherKey k; k.frame = cf; k.amount = nv; scene.render.weatherKeys.push_back(k); }
                }
                scene.evalEnvironment((float)curFrame());
            };
            if (slide(sr, lab, amt, 0.f, 1.f, "", 1.f / std::max(1.f, sr.w / S), ap)) ap(amt);
            float wind = rs.weatherWind;
            Rect wr = row(38);
            auto apw = [this](float nv) { beginEdit(); scene.render.weatherWind = clampf(nv, -12.f, 12.f); };
            if (slide(wr, "Ветер, м/с (минус: в другую сторону)", wind, -12.f, 12.f, "%.1f", 24.f / std::max(1.f, wr.w / S), apw)) apw(wind);
            Rect kr = row(42);
            int cf = curFrame();
            bool has = false;
            for (auto& k : rs.weatherKeys) if (k.frame == cf) has = true;
            if (ui.button(cell(kr, 0, 2, 4), has ? "Обновить ключ (кадр " + std::to_string(cf) + ")" : "Ключ силы (кадр " + std::to_string(cf) + ")", 1, 12.5f)) {
                scene.pushUndo();
                bool found = false;
                float v = keyed ? rs.weatherNow : rs.weatherAmount;
                for (auto& k : rs.weatherKeys) if (k.frame == cf) { k.amount = v; found = true; }
                if (!found) { WeatherKey k; k.frame = cf; k.amount = v; rs.weatherKeys.push_back(k); }
                scene.evalEnvironment((float)cf);
                autoSaveDirty_ = true;
                toast("Ключ погоды поставлен на кадр " + std::to_string(cf));
            }
            if (ui.button(cell(kr, 1, 2, 4), has ? "Убрать ключ здесь" : (keyed ? "Убрать все ключи" : "Нет ключей"), 0, 12.5f)) {
                scene.pushUndo();
                if (has) rs.weatherKeys.erase(std::remove_if(rs.weatherKeys.begin(), rs.weatherKeys.end(), [cf](const WeatherKey& k) { return k.frame == cf; }), rs.weatherKeys.end());
                else rs.weatherKeys.clear();
                scene.evalEnvironment((float)cf);
                autoSaveDirty_ = true;
            }
            Rect hint = row(72);
            ui.label(hint, "Чтобы дождь начался на 30-м кадре: на кадре 1 поставьте силу 0 и ключ, на кадре 30 силу 70% и ключ. Гроза: дождь, ветер, тёмное небо и молнии. Под дождём всё мокрое и блестит, при снеге верх предметов белеет.", 11, theme::textDim, 0);
        }
    }
    sectionLabel("Свет и тени");
    sl("Яркость неба", rs.skyBrightness, 0.f, 3.f, "%.2f");
    {
        Rect t = row(38);
        bool v = rs.shadows;
        if (ui.toggle(t, "Тени от солнца", v)) { beginEdit(); rs.shadows = v; editStarted_ = false; }
    }
    sl("Мягкость теней", rs.shadowSoft, 0.f, 3.f, "%.2f");
    {
        Rect t = row(38);
        bool v = rs.contactShadows;
        if (ui.toggle(t, "Контактные тени (у основания)", v)) { beginEdit(); rs.contactShadows = v; editStarted_ = false; }
    }
    {
        Rect t = row(38);
        bool v = rs.ao;
        if (ui.toggle(t, "Объёмное затенение (SSAO)", v)) { beginEdit(); rs.ao = v; editStarted_ = false; }
    }
    sl("Сила затенения", rs.aoStrength, 0.f, 2.f, "%.2f");
    sectionLabel("Цвет и плёнка");
    sl("Экспозиция (EV)", rs.exposure, -3.f, 3.f, "%.2f");
    sl("Контраст", rs.contrast, 0.6f, 1.6f, "%.2f");
    sl("Насыщенность", rs.saturation, 0.f, 2.f, "%.2f");
    {
        Rect t = row(38);
        bool v = rs.bloom;
        if (ui.toggle(t, "Свечение (bloom)", v)) { beginEdit(); rs.bloom = v; editStarted_ = false; }
    }
    sl("Сила свечения", rs.bloomStrength, 0.f, 1.5f, "%.2f");
    {
        Rect t = row(38);
        bool v = rs.vignette;
        if (ui.toggle(t, "Виньетка", v)) { beginEdit(); rs.vignette = v; editStarted_ = false; }
    }
    sl("Контровой свет (Rim)", rs.rim, 0.f, 2.f, "%.2f");
    sl("Яркость бликов от ламп", rs.specGain, 0.f, 3.f, "%.2f");
    {
        Rect pb = row(44);
        if (ui.record) ui.rects.emplace("render:cine", pb);
        if (ui.button(pb, "Кино-свет: красный и голубой", 1, 13.5f))
            confirm("Кино-свет", "Добавить красную и голубую лампы, затемнить небо и солнце, включить туман, свечение и глянцевый пол? Вернуть всё можно кнопкой «Отменить».",
                    [this]() { applyCineLight(); }, "Применить");
    }
    sectionLabel("Атмосферный туман");
    {
        Rect t = row(38);
        bool v = rs.dfog;
        if (ui.record) ui.rects.emplace("render:fog", t);
        if (ui.toggle(t, "Туман по расстоянию", v)) { beginEdit(); rs.dfog = v; editStarted_ = false; }
        if (rs.dfog) {
            sl("Плотность тумана", rs.dfogDensity, 0.f, 1.f, "%.2f");
            sl("Дальность тумана, м", rs.dfogRange, 2.f, 60.f, "%.1f");
            sl("Туман: красный", rs.dfogColor[0], 0.f, 1.f, "%.3f");
            sl("Туман: зелёный", rs.dfogColor[1], 0.f, 1.f, "%.3f");
            sl("Туман: синий", rs.dfogColor[2], 0.f, 1.f, "%.3f");
        }
    }
    sectionLabel("Окружение");
    {
        Rect t = row(38);
        bool v = rs.floor;
        if (ui.toggle(t, "Пол", v)) { beginEdit(); rs.floor = v; editStarted_ = false; }
    }
    sl("Яркость пола", rs.floorColor[0], 0.02f, 1.f, "%.2f");
    rs.floorColor[1] = rs.floorColor[0]; rs.floorColor[2] = rs.floorColor[0] * 1.04f;
    sl("Шероховатость пола", rs.floorRoughness, 0.05f, 1.f, "%.2f");
    sectionLabel("Редактор");
    {
        Rect seg = row(38);
        if (ui.record) ui.rects["render:timeline"] = seg;
        const int k = ui.segmented(seg, {"Таймлайн: Prisma3D", "Blender"}, settings.timelineStyle);
        if (k >= 0 && k != settings.timelineStyle) { settings.timelineStyle = k; saveSettings(); }
    }
    {
        Rect q = row(38);
        int cur = viewScale_ >= 0.99f ? 2 : (viewScale_ >= 0.7f ? 1 : 0);
        int k = ui.segmented(q, {"Вьюпорт 50%", "75%", "100%"}, cur);
        if (k >= 0) viewScale_ = k == 0 ? 0.5f : (k == 1 ? 0.75f : 1.f);
        Rect qm = row(38);
        if (ui.record) ui.rects["vp:mode"] = qm;
        int km = ui.segmented(qm, {"Быстрый (Solid)", "Полный (Preview)"}, vpSolid_ ? 0 : 1);
        if (km >= 0) vpSolid_ = km == 0;
        Rect hint = row(46);
        ui.label(hint, "Быстрый режим отключает тени, свечение, DoF и Motion Blur только во вьюпорте. Экспорт PNG/MP4 всегда 100% со всеми тенями и эффектами.", 11, theme::textDim, 0);
    }
    contentRender_ = form_.y - top + 24 * S;
    ui.endScroll();
}

// ============================================================ окна
static std::vector<std::string> wrapText(const Gfx& g, const std::string& s, float size, float maxW) {
    std::vector<std::string> lines;
    std::string cur, word;
    auto flushWord = [&]() {
        if (word.empty()) return;
        std::string t = cur.empty() ? word : cur + " " + word;
        if (g.textWidth(t, size) > maxW && !cur.empty()) { lines.push_back(cur); cur = word; }
        else cur = t;
        word.clear();
    };
    for (char c : s) {
        if (c == '\n') { flushWord(); lines.push_back(cur); cur.clear(); }
        else if (c == ' ') flushWord();
        else word += c;
    }
    flushWord();
    if (!cur.empty()) lines.push_back(cur);
    return lines;
}

void App::drawKeypad(const Rect& card) {
    float S = ui.S;
    Gfx& g = ui.g;
    ui.label(Rect(card.x + 14 * S, card.y + 8 * S, card.w - 28 * S, 28 * S), modal_.title, 14, theme::textDim, 0);
    Rect disp(card.x + 14 * S, card.y + 40 * S, card.w - 28 * S, 52 * S);
    g.rect(disp, theme::bg, 10 * S);
    if (modal_.first) g.rect(disp.inset(3 * S), theme::accent.alpha(0.22f), 8 * S);
    ui.label(disp.inset(12 * S, 0), modal_.buf.empty() ? "0" : modal_.buf, 22, theme::text, 2);
    const char* keys[16] = {"7", "8", "9", "←", "4", "5", "6", "С", "1", "2", "3", "−", "0", ".", "Отмена", "OK"};
    float kw = (card.w - 28 * S - 3 * 6 * S) / 4, kh = 48 * S;
    for (int i = 0; i < 16; i++) {
        int rr = i / 4, cc = i % 4;
        Rect kr(card.x + 14 * S + cc * (kw + 6 * S), disp.b() + 10 * S + rr * (kh + 6 * S), kw, kh);
        std::string k = keys[i];
        int style = k == "OK" ? 1 : 0;
        if (ui.button(kr, k, style, k == "Отмена" ? 12.f : 18.f)) {
            if (k == "OK") {
                auto cb = modal_.onText;
                std::string v = modal_.buf;
                modal_ = Modal();
                if (cb) cb(v);
            } else if (k == "Отмена") { auto back = modal_.onCancel; modal_ = Modal(); if (back) back(); }
            else if (k == "←") { popUtf8(modal_.buf); modal_.first = false; }
            else if (k == "С") { modal_.buf.clear(); modal_.first = false; }
            else if (k == "−") {
                if (modal_.first) modal_.buf = "";
                modal_.first = false;
                if (!modal_.buf.empty() && modal_.buf[0] == '-') modal_.buf.erase(0, 1); else modal_.buf = "-" + modal_.buf;
            } else {
                if (modal_.first) { modal_.buf.clear(); modal_.first = false; }
                if (k == "." && modal_.buf.find('.') != std::string::npos) continue;
                if (modal_.buf.size() < 12) modal_.buf += k;
            }
        }
    }
}

void App::drawKeyboard() {
    float S = ui.S;
    Gfx& g = ui.g;
    float kh = (land_ ? 34 : 50) * S, gap = 5 * S;
    float sheetH = 56 * S + 52 * S + 5 * (kh + gap) + 14 * S;
    const float KW = (modal_.search && land_) ? W_ * 0.58f : (float)W_;  // в альбомной поиск: слева клавиатура, справа найденное
    Rect sheet(0, H_ - sheetH, KW, sheetH);
    g.rect(sheet, theme::panel, 0);
    ui.zone(sheet);
    ui.label(Rect(14 * S, sheet.y + 6 * S, KW - 28 * S, 24 * S), modal_.title, 12.5f, theme::textDim, 0);
    Rect field(12 * S, sheet.y + 30 * S, KW - 24 * S, 46 * S);
    g.rect(field, theme::bg, 10 * S);
    if (modal_.first) g.rect(field.inset(3 * S), theme::accent.alpha(0.2f), 8 * S);
    ui.label(field.inset(12 * S, 0), modal_.buf, 17, theme::text, 0);
    static const char* rowsRu[3] = {"йцукенгшщзхъ", "фывапролджэ", "ячсмитьбю"};
    static const char* rowsEn[3] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
    static const char* nums = "1234567890";
    auto splitCp = [](const std::string& s) {
        std::vector<std::string> out;
        for (size_t i = 0; i < s.size();) {
            unsigned char c = (unsigned char)s[i];
            size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : 3;
            out.push_back(s.substr(i, n));
            i += n;
        }
        return out;
    };
    float y = field.b() + 8 * S;
    auto drawRow = [&](const std::vector<std::string>& keys, float yy, float indent) {
        float kw = (KW - 12 * S - gap * 11) / 12.f;
        float total = keys.size() * kw + (keys.size() - 1) * gap;
        float x0 = (KW - total) * 0.5f + indent;
        for (size_t i = 0; i < keys.size(); i++) {
            Rect kr(x0 + i * (kw + gap), yy, kw, kh);
            std::string label = keys[i];
            if (modal_.shift) {
                size_t j = 0;
                unsigned char c = (unsigned char)label[0];
                uint32_t cp = c < 0x80 ? c : (c >> 5) == 6 ? (((c & 31) << 6) | (label[1] & 63)) : '?';
                (void)j;
                label = utf8(upperCp(cp));
            }
            if (ui.button(kr, label, 0, 18)) {
                if (modal_.first) { modal_.buf.clear(); modal_.first = false; }
                if (modal_.buf.size() < 60) modal_.buf += label;
                modal_.shift = false;
            }
        }
    };
    drawRow(splitCp(nums), y, 0); y += kh + gap;
    for (int r = 0; r < 3; r++) { drawRow(splitCp(modal_.ru ? rowsRu[r] : rowsEn[r]), y, 0); y += kh + gap; }
    float kw = (KW - 12 * S - gap * 11) / 12.f;
    float x0 = 6 * S;
    if (ui.button(Rect(x0, y, kw * 1.6f, kh), "Aa", modal_.shift ? 1 : 0, 18)) modal_.shift = !modal_.shift;
    if (ui.button(Rect(x0 + kw * 1.6f + gap, y, kw * 1.6f, kh), modal_.ru ? "RU" : "EN", 0, 15)) modal_.ru = !modal_.ru;
    float sx = x0 + (kw * 1.6f + gap) * 2;
    float spaceW = KW - 6 * S - sx - (kw * 1.6f + gap) * 2;
    if (ui.button(Rect(sx, y, spaceW, kh), "пробел", 0, 14)) { if (modal_.first) { modal_.buf.clear(); modal_.first = false; } modal_.buf += " "; }
    if (ui.button(Rect(sx + spaceW + gap, y, kw * 1.6f, kh), "⌫", 0, 18)) { popUtf8(modal_.buf); modal_.first = false; }
    if (ui.button(Rect(sx + spaceW + gap + kw * 1.6f + gap, y, kw * 1.6f, kh), "OK", 1, 15)) {
        if (modal_.search) {  // OK запускает первую найденную функцию
            if (!modal_.hits.empty()) {
                auto pick = modal_.onPick;
                int idx = modal_.hits[0];
                modal_ = Modal();
                if (pick) pick(idx);
            }
            return;
        }
        auto cb = modal_.onText;
        std::string v = modal_.buf;
        modal_ = Modal();
        if (cb && !v.empty()) cb(v);
    }
}

void App::drawModal() {
    if (modal_.kind == Modal::None) { if (!personTex_.empty()) freePersonTex(); return; }
    Gfx& g = ui.g;
    float S = ui.S;
    Rect full(0, 0, (float)W_, (float)H_);
    const bool compactList = modal_.kind == Modal::List && modal_.pics.empty();
    if (!compactList) g.rect(full, theme::shade, 0);  // обычный список - плашка без затемнения, сцена остаётся видна
    uint32_t dimId = ui.zone(full);
    bool dimTap = ui.tapOn(dimId, full);
    bool closable = modal_.kind != Modal::Progress;
    float cw = std::min(W_ - 32 * S, 380 * S);
    if (modal_.kind == Modal::Text) {
        if (dimTap) { modal_ = Modal(); return; }
        if (modal_.search) {
            float kh = (land_ ? 34 : 50) * S, gap = 5 * S;
            if (land_) drawSearchResults((float)H_, W_ * 0.58f + 8 * S, W_ - 8 * S);
            else drawSearchResults(H_ - (56 * S + 52 * S + 5 * (kh + gap) + 14 * S), 10 * S, W_ - 10 * S);
            if (modal_.kind != Modal::Text) return;  // выбрали функцию - поиск закрылся
        }
        drawKeyboard();
        return;
    }
    if (modal_.kind == Modal::NewProject) {
        const int fpsV[3] = {24, 30, 60};
        const int durV[4] = {5, 10, 30, 60};
        const int resV[2] = {720, 1080};
        const float k = std::min(1.f, (H_ - 16.f * S) / (470.f * S));  // в альбомной ориентации всё ужимается, чтобы кнопки были видны
        const float Sk = S * k;
        float ch = 470 * Sk;
        Rect card((W_ - cw) * 0.5f, std::max(8.f * S, (H_ - ch) * 0.5f), cw, ch);
        g.rect(card, theme::panel, 18 * Sk);
        g.stroke(card, theme::line, 18 * Sk, 1.5f * Sk);
        ui.zone(card);
        float y = card.y + 10 * Sk;
        float x = card.x + 16 * Sk, w = card.w - 32 * Sk;
        ui.label(Rect(x, y, w, 36 * Sk), "Новый проект", 18, theme::text, 0);
        y += 40 * Sk;
        auto sect = [&](const char* t) { ui.label(Rect(x, y, w, 22 * Sk), t, 12, theme::textDim, 0); y += 24 * Sk; };
        sect("Кадров в секунду (FPS)");
        { int r = ui.segmented(Rect(x, y, w, 40 * Sk), {"24 кино", "30", "60 плавно"}, npFps_); if (r >= 0) npFps_ = r; y += 48 * Sk; }
        sect("Формат кадра: 9:16 вертикальный, 16:9 горизонтальный, 1:1 квадрат");
        { int r = ui.segmented(Rect(x, y, w, 40 * Sk), {"9:16", "16:9", "1:1"}, npFormat_); if (r >= 0) npFormat_ = r; y += 48 * Sk; }
        sect("Размер кадра");
        { int r = ui.segmented(Rect(x, y, w, 40 * Sk), {"HD 720", "Full HD 1080"}, npRes_); if (r >= 0) npRes_ = r; y += 48 * Sk; }
        sect("Длительность");
        { int r = ui.segmented(Rect(x, y, w, 40 * Sk), {"5 с", "10 с", "30 с", "60 с"}, npDur_); if (r >= 0) npDur_ = r; y += 48 * Sk; }
        {
            int fps = fpsV[npFps_], res = resV[npRes_];
            int ew = npFormat_ == 0 ? res : (npFormat_ == 1 ? (int)(res * 16 / 9.f) : res), eh = npFormat_ == 0 ? (int)(res * 16 / 9.f) : res;
            ew &= ~1; eh &= ~1;
            char b[160];
            std::snprintf(b, sizeof b, "Всего %d кадров, кадр %dx%d. Всё можно поменять позже в «Рендер».", fps * durV[npDur_], ew, eh);
            ui.label(Rect(x, y, w, 40 * Sk), b, 11.5f, theme::textDim, 0);
        }
        Rect br(x, card.b() - 58 * Sk, w, 46 * Sk);
        if (ui.button(cell(br, 0, 2, 8), "Отмена", 0, 15)) modal_ = Modal();
        else if (ui.button(cell(br, 1, 2, 8), "Создать", 1, 15)) {
            modal_ = Modal();
            int fps = fpsV[npFps_], res = resV[npRes_];
            int ew = npFormat_ == 0 ? res : (npFormat_ == 1 ? (int)(res * 16 / 9.f) : res), eh = npFormat_ == 0 ? (int)(res * 16 / 9.f) : res;
            newProject();
            scene.proj.fps = fps;
            scene.proj.frameStart = 1;
            scene.proj.frameEnd = fps * durV[npDur_];
            scene.render.exportW = ew & ~1; scene.render.exportH = eh & ~1;
            scene.evaluate(1.f);
            home_ = false;
            if (!plat.dataDir.empty() && !scene.name.empty()) saveProjectAs(scene.name, true);
        }
        if (dimTap) modal_ = Modal();
        return;
    }
    if (modal_.kind == Modal::VideoRange) { drawRangeDialog(dimTap); return; }
    if (modal_.kind == Modal::Keypad) {
        Rect card((W_ - cw) * 0.5f, H_ * 0.5f - 190 * S, cw, 352 * S);
        g.rect(card, theme::panel, 16 * S);
        g.stroke(card, theme::line, 16 * S, 1.5f * S);
        ui.zone(card);
        drawKeypad(card);
        if (dimTap && closable) { auto back = modal_.onCancel; modal_ = Modal(); if (back) back(); }
        return;
    }
    if (compactList) {
        int n = (int)modal_.items.size();
        float rowH = 44 * S, gap = 2 * S;
        float w2 = std::min(W_ - 24 * S, 340.f * S);
        float baseY = home_ ? H_ - 24 * S : rTab_.y - 8 * S;
        float ch = std::min(std::min(H_ * (land_ ? 0.82f : 0.5f), baseY - 12 * S), 34 * S + n * (rowH + gap) + 10 * S);   // в альбомной половины экрана не хватало на 5 пунктов
        Rect card((W_ - w2) * 0.5f, baseY - ch, w2, ch);
        g.rect(card, theme::popup.alpha(0.96f), 18 * S);
        g.stroke(card, theme::line, 18 * S, 1.f * S);
        ui.zone(card);
        if (ui.record) ui.rects.emplace("list:card", card);
        g.text(g.fit(modal_.title, 12.5f * S, card.w - 28 * S), card.x + 16 * S, card.y + 22 * S, 12.5f * S, theme::textDim);
        Rect view(card.x + 6 * S, card.y + 32 * S, card.w - 12 * S, ch - 32 * S - 6 * S);
        float contentH = n * (rowH + gap);
        ui.beginScroll(view, modal_.scroll, contentH);
        int pick = -1;
        for (int i = 0; i < n; i++) {
            Rect rr(view.x, view.y + i * (rowH + gap) - modal_.scroll.off, view.w - 4 * S, rowH);
            if (rr.b() < view.y || rr.y > view.b()) { if (ui.record) ui.rects.emplace("item:" + modal_.items[i], rr); continue; }
            bool tap = false;
            ui.listRow(rr, false, &tap);
            if (ui.record) ui.rects.emplace("item:" + modal_.items[i], rr);
            float tx = rr.x + 12 * S;
            if (i < (int)modal_.icons.size()) { g.icon(modal_.icons[i], Rect(rr.x + 8 * S, rr.cy() - 11 * S, 22 * S, 22 * S), theme::accent2); tx = rr.x + 42 * S; }
            ui.label(Rect(tx, rr.y, rr.r() - tx - 8 * S, rr.h), modal_.items[i], 14.5f, theme::text, 0);
            if (tap) pick = i;
        }
        ui.endScroll();
        if (pick >= 0) {
            auto cb = modal_.onPick;
            modal_ = Modal();
            if (cb) cb(pick);
            return;
        }
        if (dimTap) modal_ = Modal();   // касание мимо плашки закрывает её
        return;
    }
    if (modal_.kind == Modal::List) {
        int n = (int)modal_.items.size();
        const bool withPics = !modal_.pics.empty();
        float rowH = (withPics ? 104 : 48) * S;
        float ch = std::min(H_ * 0.78f, 64 * S + n * (rowH + 4 * S) + 64 * S);
        Rect card((W_ - cw) * 0.5f, (H_ - ch) * 0.5f, cw, ch);
        g.rect(card, theme::panel, 16 * S);
        g.stroke(card, theme::line, 16 * S, 1.5f * S);
        ui.zone(card);
        ui.label(Rect(card.x + 16 * S, card.y + 8 * S, card.w - 32 * S, 40 * S), modal_.title, 16, theme::text, 0);
        Rect view(card.x + 8 * S, card.y + 52 * S, card.w - 16 * S, ch - 52 * S - 60 * S);
        float contentH = n * (rowH + 4 * S);
        ui.beginScroll(view, modal_.scroll, contentH);
        int pick = -1;
        for (int i = 0; i < n; i++) {
            Rect rr(view.x, view.y + i * (rowH + 4 * S) - modal_.scroll.off, view.w - 6 * S, rowH);
            bool tap = false;
            ui.listRow(rr, false, &tap);
            if (ui.record) ui.rects.emplace("item:" + modal_.items[i], rr);
            float tx = rr.x + 14 * S;
            if (withPics && i < (int)modal_.pics.size() && modal_.pics[(size_t)i]) {
                // фото человека: вписывается в рамку 88x88 без искажения
                Rect fr(rr.x + 8 * S, rr.y + 8 * S, 88 * S, rr.h - 16 * S);
                g.rect(fr, theme::thumb, 8 * S);
                float asp = i < (int)modal_.picAspect.size() && modal_.picAspect[(size_t)i] > 0.05f ? modal_.picAspect[(size_t)i] : 1.f;
                float iw = fr.w, ih = fr.w / asp;
                if (ih > fr.h) { ih = fr.h; iw = fr.h * asp; }
                g.image((GLuint)modal_.pics[(size_t)i], Rect(fr.x + (fr.w - iw) * 0.5f, fr.y + (fr.h - ih) * 0.5f, iw, ih), 1.f);
                g.stroke(fr, theme::line, 8 * S, 1.f * S);
                tx = fr.r() + 12 * S;
            } else
            if (i < (int)modal_.icons.size()) { g.icon(modal_.icons[i], Rect(rr.x + 10 * S, rr.y + 10 * S, 28 * S, 28 * S), theme::accent2); tx = rr.x + 50 * S; }
            if (withPics) {  // «Человек 2: …» - заголовок и пояснение в две строки
                std::string it = modal_.items[i];
                size_t cpos = it.find(": ");
                std::string head = cpos == std::string::npos ? it : it.substr(0, cpos);
                std::string rest = cpos == std::string::npos ? "" : it.substr(cpos + 2);
                g.text(g.fit(head, 16 * S, rr.r() - tx - 8 * S), tx, rr.y + 38 * S, 16 * S, theme::text);
                g.text(g.fit(rest, 12.5f * S, rr.r() - tx - 8 * S), tx, rr.y + 62 * S, 12.5f * S, theme::textDim);
            } else
            ui.label(Rect(tx, rr.y, rr.r() - tx - 8 * S, rr.h), modal_.items[i], 15, theme::text, 0);
            if (tap) pick = i;
        }
        ui.endScroll();
        if (ui.button(Rect(card.x + 12 * S, card.b() - 54 * S, card.w - 24 * S, 44 * S), "Отмена", 0, 14)) { modal_ = Modal(); return; }
        if (pick >= 0) {
            auto cb = modal_.onPick;
            modal_ = Modal();
            if (cb) cb(pick);
            return;
        }
        if (dimTap) modal_ = Modal();
        return;
    }
    if (modal_.kind == Modal::Material) {
        // компактное непрозрачное окно: #1E1E20, рамка #3A3A3E, радиус 8, не выше 35% экрана, ряды 38 с квадратом-превью
        int n = (int)modal_.items.size();
        float rowH = 38 * S, gap = 2 * S, headH = 34 * S;
        float ch = std::min(std::max(H_ * 0.35f, headH + 3 * (rowH + gap) + 8 * S), headH + n * (rowH + gap) + 8 * S);
        float mw = std::min(W_ - 32 * S, 340 * S);
        Rect card((W_ - mw) * 0.5f, (H_ - ch) * 0.5f, mw, ch);
        g.rect(card, Col::hex(0x1E1E20), 8 * S);
        g.stroke(card, Col::hex(0x3A3A3E), 8 * S, 1.f * S);
        ui.zone(card);
        if (ui.record) ui.rects.emplace("matpicker", card);
        ui.label(Rect(card.x + 12 * S, card.y + 2 * S, card.w - 24 * S, headH - 2 * S), modal_.title, 14, theme::text, 0);
        Rect view(card.x + 4 * S, card.y + headH, card.w - 8 * S, ch - headH - 4 * S);
        float contentH = n * (rowH + gap);
        ui.beginScroll(view, modal_.scroll, contentH);
        int pick = -1;
        for (int i = 0; i < n; i++) {
            Rect rr(view.x, view.y + i * (rowH + gap) - modal_.scroll.off, view.w - 6 * S, rowH);
            if (rr.b() < view.y || rr.y > view.b()) continue;
            bool tap = false;
            ui.listRow(rr, false, &tap);
            if (ui.record) ui.rects.emplace("item:" + modal_.items[i], rr);
            Rect pv(rr.x + 8 * S, rr.cy() - 14 * S, 28 * S, 28 * S);
            if (i < (int)modal_.pics.size() && modal_.pics[(size_t)i]) {
                g.rect(pv, Col::hex(0x2A2A2E), 4 * S);
                g.image((GLuint)modal_.pics[(size_t)i], pv, 1.f);
            } else {
                unsigned c = i < (int)modal_.swatch.size() ? modal_.swatch[(size_t)i] : 0x8A8A90;
                g.rect(pv, Col::hex(c), 4 * S);
            }
            g.stroke(pv, Col::hex(0x3A3A3E), 4 * S, 1.f * S);
            g.text(g.fit(modal_.items[i], 14 * S, rr.r() - pv.r() - 20 * S), pv.r() + 10 * S, rr.cy() + 14 * S * 0.36f, 14 * S, theme::text);
            if (tap) pick = i;
        }
        ui.endScroll();
        if (pick >= 0) {
            auto cb = modal_.onPick;
            modal_ = Modal();
            if (cb) cb(pick);
            return;
        }
        if (dimTap) modal_ = Modal();
        return;
    }
    if (modal_.kind == Modal::Confirm || modal_.kind == Modal::Info) {
        float fs = 14 * S;
        auto lines = wrapText(g, modal_.msg, fs, cw - 32 * S);
        float ch = 56 * S + lines.size() * 22 * S + 80 * S;
        Rect card((W_ - cw) * 0.5f, (H_ - ch) * 0.5f, cw, ch);
        g.rect(card, theme::panel, 16 * S);
        g.stroke(card, theme::line, 16 * S, 1.5f * S);
        ui.zone(card);
        ui.label(Rect(card.x + 16 * S, card.y + 10 * S, card.w - 32 * S, 36 * S), modal_.title, 17, theme::text, 0);
        for (size_t i = 0; i < lines.size(); i++) g.text(lines[i], card.x + 16 * S, card.y + 62 * S + i * 22 * S, fs, theme::textDim);
        float by = card.b() - 58 * S;
        if (modal_.kind == Modal::Info) {
            if (ui.button(Rect(card.x + 12 * S, by, card.w - 24 * S, 46 * S), "OK", 1, 15)) modal_ = Modal();
        } else {
            if (ui.button(Rect(card.x + 12 * S, by, card.w / 2 - 18 * S, 46 * S), "Отмена", 0, 15)) { modal_ = Modal(); return; }
            if (ui.button(Rect(card.x + card.w / 2 + 6 * S, by, card.w / 2 - 18 * S, 46 * S), modal_.yesLabel, 2, 15)) {
                auto cb = modal_.onYes;
                modal_ = Modal();
                if (cb) cb();
                return;
            }
        }
        if (dimTap && closable) modal_ = Modal();
        return;
    }
    if (modal_.kind == Modal::Progress) {
        const bool bg = bgActive_ && exp_.kind == Export::None;
        Rect card((W_ - cw) * 0.5f, H_ * 0.5f - 90 * S, cw, (bg ? 222 : 190) * S);
        g.rect(card, theme::panel, 16 * S);
        g.stroke(card, theme::accent, 16 * S, 1.5f * S);
        ui.zone(card);
        std::string m = modal_.msg, head = modal_.title;
        float frac = 0.f;
        if (exp_.kind == Export::Video) {
            int total = exp_.last - exp_.first + 1;
            frac = total > 0 ? clampf((float)exp_.index / total, 0.f, 1.f) : 0.f;
            m = "Кадр " + std::to_string(std::min(exp_.index + 1, total)) + " из " + std::to_string(total);
            if (batchAt_ >= 0 && batchAt_ < (int)batch_.size()) {
                head = "Шот " + std::to_string(batchAt_ + 1) + " из " + std::to_string(batch_.size()) + ": " + std::to_string((int)(frac * 100.f)) + "%";
                m = batch_[(size_t)batchAt_] + "  |  " + m;
            }
        } else if (bg) {
            frac = bgTotal_ > 0 ? clampf((float)bgDone_ / bgTotal_, 0.f, 1.f) : 0.f;
            head = "Фоновый рендер: " + std::to_string((int)(frac * 100.f)) + "%";
            m = bgCancelSent_ ? std::string("Останавливаю…") : "Кадр " + std::to_string(std::min(bgDone_ + 1, std::max(1, bgTotal_))) + " из " + std::to_string(bgTotal_);
        } else frac = jobPurpose_ >= 0 ? jobFrac_ : 0.5f;
        ui.label(Rect(card.x + 16 * S, card.y + 12 * S, card.w - 32 * S, 36 * S), head, 17, theme::text, 0);
        ui.label(Rect(card.x + 16 * S, card.y + 54 * S, card.w - 32 * S, 24 * S), m, 13, theme::textDim, 0);
        Rect bar(card.x + 16 * S, card.y + 88 * S, card.w - 32 * S, 12 * S);
        g.rect(bar, theme::widget, 6 * S);
        g.rect(Rect(bar.x, bar.y, bar.w * frac, bar.h), theme::accent, 6 * S);
        if (bg) {
            ui.label(Rect(card.x + 16 * S, card.y + 108 * S, card.w - 32 * S, 40 * S), "Можно свернуть приложение или выключить экран. Прогресс есть в уведомлении.", 11, theme::textDim, 0);
            Rect cb(card.x + 16 * S, card.b() - 56 * S, card.w - 32 * S, 44 * S);
            if (ui.record) ui.rects["bg:cancel"] = cb;
            if (ui.button(cb, "Отмена", 2, 14)) cancelBackgroundRender();
        }
        if (exp_.kind == Export::Video) {
            if (ui.button(Rect(card.x + 16 * S, card.b() - 56 * S, card.w - 32 * S, 44 * S), "Отмена", 2, 14)) {
                if (plat.videoCancel) plat.videoCancel();
                const bool queue = batchAt_ >= 0;
                const int done = batchAt_;
                batchAt_ = -1;   // отмена останавливает всю очередь
                finishExport(false, "Экспорт отменён");
                if (queue) { batchAt_ = done; batchEnd(true); }
            }
        }
    }
}

}  // namespace eng

namespace eng {
void App::drawToast() {
    if (toastT_ <= 0 || toastMsg_.empty()) return;
    Gfx& g = ui.g;
    float S = ui.S, fs = 13 * S, maxW = W_ - 40 * S;
    auto lines = wrapText(g, toastMsg_, fs, maxW - 28 * S);
    if (lines.size() > 3) lines.resize(3);
    float w = 0;
    for (auto& l : lines) w = std::max(w, g.textWidth(l, fs));
    w += 28 * S;
    float h = lines.size() * 19 * S + 18 * S;
    Rect r((W_ - w) * 0.5f, home_ ? H_ - h - 40 * S : std::max(rTop_.b() + 8 * S, rTL_.y - h - 10 * S), w, h);
    float a = std::min(1.f, toastT_ * 3.f);
    g.rect(r, theme::popup.alpha(a), 12 * S);
    g.stroke(r, theme::accent.alpha(a), 12 * S, 1.2f * S);
    for (size_t i = 0; i < lines.size(); i++) g.text(lines[i], r.x + 14 * S, r.y + 20 * S + i * 19 * S, fs, theme::text.alpha(a));
}
}  // namespace eng

// ---------- видео на экране ----------
namespace eng {

void App::videoSection(Object& o) {
    if (o.type != ObjType::Model || o.model < 0 || o.model >= (int)scene.models.size()) return;
    const Model* m = scene.models[(size_t)o.model].model.get();
    if (!m || m->textures.empty() || !m->textures[0].video) return;
    sectionLabel("Видео на экране");
    const int id = o.id;
    Rect pick = row(44);
    std::string cap = o.video.path.empty() ? "Выбрать видео…" : "Видео: " + o.video.label + " (сменить)";
    if (ui.button(pick, cap, 0, 13)) {
        if (!plat.pickMedia) toast("Выбор видео недоступен на этом устройстве");
        else { jobPurpose_ = 0; jobTarget_ = id; plat.pickMedia(0); }
    }
    if (o.video.path.empty()) {
        Rect hint = row(44);
        ui.label(hint, "Видео разбирается на кадры на телефоне (до 30 секунд); звук из видео тоже достаётся. Кадр видео привязан к кадру анимации, поэтому показ и экспорт совпадают.", 11, theme::textDim, 0);
        return;
    }
    Rect st = row(38);
    if (ui.button(st, "Начало видео: кадр " + std::to_string(o.video.start) + (curFrame() != o.video.start ? "  (нажмите: поставить на текущий)" : ""), 0, 12)) {
        beginEdit();
        o.video.start = curFrame();
        scene.evaluate(frameF_);
    }
    Rect lp = row(38);
    bool lo = o.video.loop;
    if (ui.toggle(lp, "Повторять по кругу", lo)) { beginEdit(); o.video.loop = lo; scene.evaluate(frameF_); }
    propF(o, "Скорость видео", [](Object& x) -> float& { return x.video.speed; }, 0.25f, 3.f, "%.2f", 0);
    Rect sg = row(40);
    int fx = ui.segmented(sg, {"Нет", "ЭЛТ", "ЖК", "VHS", "Камера"}, o.video.fx);
    if (fx >= 0 && fx != o.video.fx) { beginEdit(); o.video.fx = fx; scene.evaluate(frameF_); }  // segmented даёт -1, если не нажали
    if (o.video.fx != VFX_NONE) propF(o, "Сила эффекта", [](Object& x) -> float& { return x.video.fxAmount; }, 0.f, 1.f, "%.2f", 0);
    propF(o, "Яркость экрана", [](Object& x) -> float& { return x.video.glow; }, 0.2f, 5.f, "%.1f", 0);
    Rect sp = row(38);
    bool spl = o.video.spill;
    if (ui.toggle(sp, "Подсвечивает комнату", spl)) { beginEdit(); o.video.spill = spl; }
    scene.evaluate(frameF_);
    audioVideoSection(o);
    Rect rm = row(38);
    if (ui.button(rm, "Убрать видео", 0, 12)) {
        beginEdit();
        o.video.path.clear(); o.video.label.clear(); o.videoSig = -2;
        scene.evaluate(frameF_);
    }
}

void App::pollVideoJobs(double now) {
    if (!plat.takeMediaResult || now - jobPollAt_ < 0.2) return;
    jobPollAt_ = now;
    std::string all = plat.takeMediaResult();
    size_t pos = 0;
    while (pos < all.size()) {
        size_t nl = all.find('\n', pos);
        if (nl == std::string::npos) nl = all.size();
        std::string line = all.substr(pos, nl - pos);
        pos = nl + 1;
        std::vector<std::string> f;
        size_t a = 0;
        while (true) {
            size_t t = line.find('\t', a);
            if (t == std::string::npos) { f.push_back(line.substr(a)); break; }
            f.push_back(line.substr(a, t - a));
            a = t + 1;
        }
        if (f.size() < 3) continue;
        const int purpose = std::atoi(f[1].c_str());
        if (f[0] == "prog") {
            jobFrac_ = clampf((float)std::atof(f[2].c_str()) / 100.f, 0.f, 1.f);
            if (modal_.kind != Modal::Progress) {
                modal_ = Modal();
                modal_.kind = Modal::Progress;
            }
            modal_.title = purpose == 7 ? "Добавляю шрифт…" : purpose == 6 ? "Разбираю видео-референс…" : purpose == 1 ? "Ищу позу человека в видео…" : (purpose == 2 ? "Перевожу звук…" : (purpose == 5 ? "Читаю файл проекта…" : "Разбираю видео на кадры…"));
            modal_.msg = f.size() > 3 ? f[3] : "";
        } else if (f[0] == "ok" && f.size() >= 4) {
            if (modal_.kind == Modal::Progress && exp_.kind == Export::None) modal_ = Modal();
            if (purpose == 0) {
                Object* o = scene.find(jobTarget_);
                std::string err;
                if (o) {
                    beginEdit();
                    if (scene.setVideo(jobTarget_, f[2], f[3], &err)) toast("Видео добавлено: " + f[3]);
                    else toast("Не удалось открыть видео: " + err);
                }
            } else if (purpose == 7) {
                std::string file = f[2];
                size_t sl = file.find_last_of('/');
                if (sl != std::string::npos) file = file.substr(sl + 1);
                std::string prev = settings.font, err;
                settings.font = file;
                fontsDirty_ = true;
                if (applyFont(&err)) { saveSettings(); toast("Шрифт включён: " + f[3]); }
                else { settings.font = prev; applyFont(); toast("Не удалось включить шрифт: " + err); }
            } else if (purpose == 6) {
                beginEdit();
                scene.render.vrPath = f[2]; scene.render.vrLabel = f[3]; scene.render.vrShow = true;
                toast("Видео-референс добавлен: " + f[3]);
            } else if (purpose == 1) {
                applyPoseFile(jobTarget_, f[2], f[3]);
            } else if (purpose == 2) {
                beginEdit();
                std::string nm = f[3];
                size_t dot = nm.rfind('.');
                if (dot != std::string::npos && dot > 0) nm = nm.substr(0, dot);
                if (nm.size() > 40) nm = nm.substr(0, 40);
                int sid = scene.addSound(f[2], nm);
                SoundClip* sc = scene.findSound(sid);
                if (sc && scene.fileSeconds(*sc) <= 0.0) { scene.removeSound(sid); toast("Не удалось прочитать звук"); }
                else { selSound_ = sid; tab_ = Tab::Audio; toast("Звук добавлен: " + f[3]); }
            } else if (purpose == 5) {
                importProjectPack(f[2]);
                std::remove(f[2].c_str());  // временная копия из Java больше не нужна
            } else if (purpose == 3) {
                if (Object* o = scene.find(jobTarget_)) { beginEdit(); o->blood.maskPath = f[2]; toast("PNG-маска крови: " + f[3]); }
            } else if (purpose == 4) {
                if (texDirect_) {   // «Текстура» в материале: картинка сразу ложится на слот или на весь объект
                    texDirect_ = false;
                    if (Object* o = scene.find(jobTarget_)) {
                        beginEdit();
                        const bool keyed = o->hasTexPathKeys(texTargetMesh_ >= 0 ? texTargetMesh_ : -1);
                        scene.setTexture(o->id, texTargetMesh_ >= 0 ? texTargetMesh_ : -1, f[2], curFrame());
                        if (keyed) toast("Картинка загружена. Нажмите ромбик, чтобы записать её на кадр " + std::to_string(curFrame()));
                        else toast("Текстура заменена: " + f[3]);
                    }
                } else
                if (Object* o = scene.find(jobTarget_)) {
                    beginEdit();
                    o->texSlots.push_back(f[2]);
                    if (o->matOverride) o->color[0] = o->color[1] = o->color[2] = 1.f;   // baseColorFactor = белый, иначе новая картинка окрасится старым цветом
                    toast("Текстура добавлена: " + f[3] + ". Выберите её и поставьте ключ на нужном кадре");
                }
            }
            jobPurpose_ = jobTarget_ = -1;
        } else if (f[0] == "err") {
            if (modal_.kind == Modal::Progress && exp_.kind == Export::None) modal_ = Modal();
            toast(f[2]);
            jobPurpose_ = jobTarget_ = -1;
        }
    }
}

}  // namespace eng

// ---------- движения с видео на R6 ----------
namespace eng {

void App::poseSection(Object& o) {
    if (o.type != ObjType::Model || o.model < 0 || o.model >= (int)scene.models.size() || !scene.models[(size_t)o.model].model) return;
    if (!findR6Bones(*scene.models[(size_t)o.model].model).ok()) return;
    sectionLabel("Движения с видео (R6)");
    Rect pick = row(44);
    if (ui.button(pick, "Перенести движения с видео… (с кадра " + std::to_string(curFrame()) + ")", 0, 13)) {
        if (!plat.pickMedia) toast("Выбор видео недоступен на этом устройстве");
        else { jobPurpose_ = 1; jobTarget_ = o.id; jobStart_ = curFrame(); plat.pickMedia(1); }
    }
    Rect hint = row(84);
    ui.label(hint, "Нужен человек в кадре целиком, лицом к камере, лучше без резких поворотов. Видео до 20 секунд. Руки и ноги у R6 жёсткие, поэтому сгибы локтей и коленей не передаются; приседание и наклон тела передаются. Ключи ставятся на кости, их можно править вручную.", 11, theme::textDim, 0);
}

static bool readAllFile(const std::string& path, std::vector<uint8_t>& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (n <= 0 || n > 16 * 1024 * 1024) { std::fclose(f); return false; }
    out.resize((size_t)n);
    size_t got = std::fread(out.data(), 1, (size_t)n, f);
    std::fclose(f);
    return got == (size_t)n;
}

void App::applyPoseFile(int objId, const std::string& path, const std::string& label) {
    auto set = std::make_shared<PoseSet>();
    if (!loadPoseFile(path, *set)) { toast("Не удалось прочитать позы из видео"); return; }
    if (!scene.find(objId)) { toast("Персонаж удалён, движения не добавлены"); return; }
    const int startFrame = jobStart_;
    auto apply = [this, objId, set, label, startFrame](int person) {
        if (!scene.find(objId)) { toast("Персонаж удалён, движения не добавлены"); return; }
        std::string err;
        beginEdit();
        PoseClip clip = set->clip(person);
        int n = scene.applyPoseToR6(objId, clip, startFrame, &err);
        if (n <= 0) { toast(err.empty() ? "Движения не получились" : err); return; }
        gotoFrame(startFrame);
        toast("Движения перенесены: " + std::to_string(n) + " поз из «" + label + "»" + (set->count() > 1 ? " (человек " + std::to_string(person + 1) + ")" : ""));
    };
    if (set->count() <= 1) { apply(0); return; }
    // в видео несколько людей: даём выбрать, чьи движения брать
    std::vector<std::string> names;
    for (int t = 0; t < set->count(); t++) names.push_back(set->describe(t));
    // у каждого человека - фото (вырезка из кадра видео, её сохраняет разбор видео рядом с файлом поз: <файл>.p<N>.png)
    freePersonTex();
    std::vector<unsigned> pics(names.size(), 0);
    std::vector<float> asp(names.size(), 1.f);
    bool anyPic = false;
    for (size_t t = 0; t < names.size(); t++) {
        std::vector<uint8_t> d;
        if (!readAllFile(path + ".p" + std::to_string(t) + ".png", d)) continue;
        Image im;
        if (!decodeImage(d.data(), d.size(), im) || im.w < 8 || im.h < 8) continue;
        downscaleToMax(im, 256);
        std::vector<uint8_t> rgb((size_t)im.w * im.h * 3);
        for (int i = 0; i < im.w * im.h; i++) { rgb[(size_t)i * 3] = im.rgba[(size_t)i * 4]; rgb[(size_t)i * 3 + 1] = im.rgba[(size_t)i * 4 + 1]; rgb[(size_t)i * 3 + 2] = im.rgba[(size_t)i * 4 + 2]; }
        pics[t] = Gfx::makeTexture(rgb.data(), im.w, im.h);
        asp[t] = (float)im.w / (float)im.h;
        personTex_.push_back(pics[t]);
        anyPic = true;
    }
    pickList("В видео несколько людей. Кого перенести? Выберите по фото", names, [this, apply](int i) { freePersonTex(); if (i >= 0) apply(i); });
    if (anyPic) { modal_.pics = pics; modal_.picAspect = asp; }
}

void App::freePersonTex() {
    for (unsigned t : personTex_) { GLuint g = t; glDeleteTextures(1, &g); }
    personTex_.clear();
}

}  // namespace eng

// ---------- кровь на одежде и смена текстуры ----------
namespace eng {

// Названия материалов модели. Настоящее имя из glTF берётся как есть; пустое или шаблонное («Material.001», «Player1Mtl2»)
// заменяется частью тела по положению меша на скелетной модели: Голова, Торс, Ноги, Оружие. Дубли нумеруются.
static std::vector<std::string> materialLabels(const Object& o, const Model& m, const std::vector<int>& texIds) {
    auto isTemplate = [](std::string n) {
        for (auto& c : n) c = (char)std::tolower((unsigned char)c);
        if (n.empty()) return true;
        static const char* kw[] = {"material", "mtl", "default", "texture", "lambert", "standard", "untitled", "unnamed", "mat_", "mat.", "mat "};
        for (const char* k : kw) if (n.find(k) != std::string::npos) return true;
        bool plain = true;
        for (char c : n) if (!std::isdigit((unsigned char)c) && c != '.' && c != '_' && c != '-' && c != ' ') plain = false;
        return plain;
    };
    const bool humanoid = !m.skins.empty() && m.bmax.y - m.bmin.y > 1e-4f;
    std::vector<std::string> out;
    for (int tid : texIds) {
        std::string nm;
        const MeshData* first = nullptr;
        int firstNode = -1;
        for (size_t ni = 0; ni < m.nodes.size() && !first; ni++)
            for (int mi : m.nodes[ni].meshes)
                if (mi >= 0 && mi < (int)m.meshes.size() && m.meshes[(size_t)mi].texture == tid) { first = &m.meshes[(size_t)mi]; firstNode = (int)ni; break; }
        if (first && !isTemplate(first->name)) nm = first->name;
        else if (first && humanoid && !first->verts.empty()) {
            Mat4 M;
            if (first->skin < 0 && !first->modelSpace && o.anim && (size_t)firstNode < o.anim->world.size()) M = o.anim->world[(size_t)firstNode];
            Vec3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
            size_t step = std::max<size_t>(1, first->verts.size() / 1500);
            for (size_t i = 0; i < first->verts.size(); i += step) {
                const Vertex& v = first->verts[i];
                Vec3 p = transformPoint(M, Vec3(v.p[0], v.p[1], v.p[2]));
                lo = Vec3(std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z));
                hi = Vec3(std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z));
            }
            Vec3 c = (lo + hi) * 0.5f, mb = m.bmin, mx = m.bmax;
            float fy = (c.y - mb.y) / (mx.y - mb.y);
            float vol = std::max(1e-6f, (hi.x - lo.x)) * std::max(1e-6f, (hi.y - lo.y)) * std::max(1e-6f, (hi.z - lo.z));
            float mvol = std::max(1e-6f, (mx.x - mb.x)) * std::max(1e-6f, (mx.y - mb.y)) * std::max(1e-6f, (mx.z - mb.z));
            bool side = std::fabs(c.x - (mb.x + mx.x) * 0.5f) > 0.22f * (mx.x - mb.x);
            if (vol < 0.04f * mvol && side) nm = "Оружие";
            else if (fy > 0.82f) nm = "Голова";
            else if (fy > 0.45f) nm = "Торс";
            else nm = "Ноги";
        }
        if (nm.empty()) nm = "Материал " + std::to_string(out.size() + 1);
        out.push_back(nm);
    }
    for (size_t i = 0; i < out.size(); i++) {   // одинаковые имена: «Торс», «Торс 2»
        int dup = 0;
        for (size_t j = 0; j < i; j++) if (out[j].compare(0, out[i].size(), out[i]) == 0 && (out[j].size() == out[i].size() || out[j][out[i].size()] == ' ')) dup++;
        if (dup) out[i] += " " + std::to_string(dup + 1);
    }
    return out;
}

void App::openMaterialPicker(Object& o, const std::string& title, bool withAll, bool openGallery, std::function<void(int)> cb) {
    if (o.type != ObjType::Model || o.model < 0 || o.model >= (int)scene.models.size() || !scene.models[(size_t)o.model].model) return;
    const Model& m = *scene.models[(size_t)o.model].model;
    std::vector<int> texIds;
    for (const MeshData& md : m.meshes) {
        if (md.texture < 0 || md.texture >= (int)m.textures.size()) continue;
        if (std::find(texIds.begin(), texIds.end(), md.texture) == texIds.end()) texIds.push_back(md.texture);
    }
    std::vector<std::string> names = materialLabels(o, m, texIds);
    modal_ = Modal();
    modal_.kind = Modal::Material;
    modal_.title = title;
    if (withAll) { modal_.items.push_back("Вся одежда"); modal_.pics.push_back(0); modal_.swatch.push_back(0x8A8A90); }
    for (size_t i = 0; i < texIds.size(); i++) {
        modal_.items.push_back(names[i]);
        modal_.pics.push_back(m.textures[(size_t)texIds[i]].id);
        modal_.swatch.push_back(0x8A8A90);
    }
    const int id = o.id, off = withAll ? 1 : 0;
    modal_.onPick = [this, id, texIds, off, openGallery, cb](int i) {
        int tex = i - off >= 0 ? texIds[(size_t)(i - off)] : -1;
        if (tex >= 0) { matFlashObj_ = id; matFlashTex_ = tex; matFlashT0_ = now_; }   // полигоны материала мигают 0.5 с
        if (cb) cb(tex);
        if (openGallery && tex >= 0) {
            if (!plat.pickMedia) toast("Выбор файла недоступен на этом устройстве");
            else { jobPurpose_ = 4; jobTarget_ = id; plat.pickMedia(4); }   // галерея Android
        }
    };
}

void App::materialSection(Object& o) {
    const float S = ui.S;
    if (o.type != ObjType::Model || o.glass || o.model < 0 || o.model >= (int)scene.models.size() || !scene.models[(size_t)o.model].model) return;
    const Model& m = *scene.models[(size_t)o.model].model;
    std::vector<int> texIds;
    std::vector<std::string> texNames;
    for (const MeshData& md : m.meshes) {
        if (md.texture < 0 || md.texture >= (int)m.textures.size()) continue;
        if (std::find(texIds.begin(), texIds.end(), md.texture) != texIds.end()) continue;
        texIds.push_back(md.texture);
    }
    texNames = materialLabels(o, m, texIds);
    if (texIds.empty() || m.textures[(size_t)texIds[0]].video) return;
    const int id = o.id;
    const int cf = curFrame();
    BloodSettings& bl = o.blood;
    auto tname = [&](int t) -> std::string {
        for (size_t i = 0; i < texIds.size(); i++) if (texIds[i] == t) return texNames[i];
        return "не выбран";
    };

    sectionLabel("Кровь на одежде");
    {
        const bool keyed = !o.bloodKeys.empty();
        bool has = false;
        for (auto& k : o.bloodKeys) if (k.frame == cf) has = true;
        auto ap = [this, id, cf](float nv) {
            Object* ob = scene.find(id);
            if (!ob) return;
            beginEdit();
            nv = clampf(nv / 100.f, 0.f, 1.f);
            ob->blood.progress = nv;
            if (!ob->bloodKeys.empty()) {  // есть ключи: ползунок меняет ключ на этом кадре
                bool found = false;
                for (auto& k : ob->bloodKeys) if (k.frame == cf) { k.v = nv; found = true; }
                if (!found) { ScalarKey k; k.frame = cf; k.v = nv; ob->bloodKeys.push_back(k); std::sort(ob->bloodKeys.begin(), ob->bloodKeys.end(), [](const ScalarKey& a, const ScalarKey& b) { return a.frame < b.frame; }); }
            }
            scene.evalMaterialKeys((float)cf);
        };
        // строка: ползунок «Проявление» 0-100% (30), корзина (только если есть ключи) и ромб-ключ 32x32 справа
        Rect line = row(34);
        const float kb = 32 * S, gp = 4 * S;
        Rect key(line.r() - kb, line.cy() - kb * 0.5f, kb, kb);
        Rect trash(key.x - gp - kb, key.y, kb, kb);
        Rect sr(line.x, line.cy() - 15 * S, (keyed ? trash.x : key.x) - gp - line.x, 30 * S);
        float v = o.bloodNow * 100.f;
        if (ui.record) { ui.rects.emplace("blood:slider", sr); ui.rects.emplace("blood:key", key); if (keyed) ui.rects.emplace("blood:trash", trash); }
        if (slide(sr, "Проявление", v, 0.f, 100.f, "%.0f%%", 100.f / std::max(1.f, sr.w / S), ap)) ap(v);
        const Col yellow = Col::hex(0xE5B822);
        if (ui.iconBtn(key, Icon::Key, has, has ? &yellow : nullptr, false)) {
            beginEdit();
            if (has) o.bloodKeys.erase(std::remove_if(o.bloodKeys.begin(), o.bloodKeys.end(), [cf](const ScalarKey& k) { return k.frame == cf; }), o.bloodKeys.end());
            else { ScalarKey k; k.frame = cf; k.v = o.bloodNow; o.bloodKeys.push_back(k); std::sort(o.bloodKeys.begin(), o.bloodKeys.end(), [](const ScalarKey& a, const ScalarKey& b) { return a.frame < b.frame; }); toast("Ключ крови на кадре " + std::to_string(cf)); }
            scene.evalMaterialKeys((float)cf);
        }
        if (keyed && ui.iconBtn(trash, Icon::Trash, false, nullptr, false)) {   // убрать все ключи проявления
            beginEdit();
            o.bloodKeys.clear();
            scene.evalMaterialKeys((float)cf);
        }
        Rect tr = row(40);
        if (ui.button(tr, "Куда: " + (bl.target < 0 ? std::string("вся одежда с текстурой") : tname(bl.target)), 0, 12.5f)) {
            openMaterialPicker(o, "Куда ложится кровь", true, false, [this, id](int tex) {
                if (Object* ob = scene.find(id)) { beginEdit(); ob->blood.target = tex; }
            });
        }
        Rect mr = row(40);
        int mode = ui.segmented(mr, {"Процедурная", "PNG-маска"}, bl.maskPath.empty() ? 0 : 1);  // -1, если не нажали
        auto pickMask = [this, id]() {
            if (!plat.pickMedia) toast("Выбор файла недоступен на этом устройстве");
            else { jobPurpose_ = 3; jobTarget_ = id; plat.pickMedia(3); }
        };
        if (mode == 0 && !bl.maskPath.empty()) { beginEdit(); bl.maskPath.clear(); }
        else if (mode == 1 && bl.maskPath.empty()) pickMask();
        if (!bl.maskPath.empty()) {
            Rect pk = row(40);
            if (ui.button(pk, "PNG-маска выбрана (сменить…)", 0, 12.5f)) pickMask();
        }
        Rect cr = row(36);
        if (ui.record) ui.rects.emplace("blood:pickpoint", cr);
        if (ui.button(cr, "Указать точку на модели", bloodPick_ == id ? 1 : 0, 12.5f)) {
            bloodPick_ = bloodPick_ == id ? -1 : id;
            if (bloodPick_ >= 0) toast("Коснитесь тела персонажа: там будет центр пятна");
        }
        {   // значок-прицел слева в кнопке
            Gfx& gg = ui.g;
            float cx = cr.x + 18 * S, cy = cr.cy(), rr = 7 * S;
            Col cc = theme::text;
            for (int q = 0; q < 12; q++) {
                float a0 = q * 0.5236f, a1 = (q + 1) * 0.5236f;
                gg.line(cx + std::cos(a0) * rr, cy + std::sin(a0) * rr, cx + std::cos(a1) * rr, cy + std::sin(a1) * rr, 1.4f * S, cc);
            }
            gg.line(cx - rr - 3 * S, cy, cx + rr + 3 * S, cy, 1.4f * S, cc);
            gg.line(cx, cy - rr - 3 * S, cx, cy + rr + 3 * S, 1.4f * S, cc);
        }
        // шесть параметров: 3 строки по 2 ползунка (28-30)
        auto pair = [&](const char* l1, float BloodSettings::*f1, float lo1, float hi1, const char* fm1,
                        const char* l2, float BloodSettings::*f2, float lo2, float hi2, const char* fm2) {
            Rect rw = row(32);
            auto one = [&](const Rect& cellR, const char* lab, float BloodSettings::*fp, float lo, float hi, const char* fm) {
                Rect r(cellR.x, rw.cy() - 14 * S, cellR.w, 28 * S);
                float val = o.blood.*fp;
                auto apply = [this, id, fp, lo, hi](float nv) {
                    Object* ob = scene.find(id);
                    if (!ob) return;
                    beginEdit();
                    ob->blood.*fp = clampf(nv, lo, hi);
                };
                if (ui.record) ui.rects.emplace(std::string("blood:") + lab, r);
                if (slide(r, lab, val, lo, hi, fm, (hi - lo) / std::max(1.f, r.w / S), apply)) apply(val);
            };
            one(cell(rw, 0, 2, 6), l1, f1, lo1, hi1, fm1);
            one(cell(rw, 1, 2, 6), l2, f2, lo2, hi2, fm2);
        };
        pair("Размер", &BloodSettings::scale, 0.5f, 10.f, "%.1f", "Зерно", &BloodSettings::seed, 0.f, 20.f, "%.1f");
        pair("Центр X", &BloodSettings::ox, 0.f, 1.f, "%.2f", "Центр Y", &BloodSettings::oy, 0.f, 1.f, "%.2f");
        pair("Подсыхание", &BloodSettings::dry, 0.f, 1.f, "%.2f", "Блеск", &BloodSettings::gloss, 0.f, 1.f, "%.2f");
    }

    if (!o.texSlots.empty()) {   // только старые проекты с добавленными картинками: новые ключи ставит ромбик у кнопки «Текстура»
        sectionLabel("Смена текстуры по ключам");
        int curSlot = o.texNow;
        auto slotBtn = [&](int slot, const std::string& label) {
            Rect r = row(38);
            bool onKey = false;
            for (auto& k : o.texKeys) if (k.frame == cf && k.slot == slot) onKey = true;
            if (ui.button(r, std::string(curSlot == slot ? "● " : "○ ") + label + (onKey ? "  (ключ здесь)" : "  → ключ на кадр " + std::to_string(cf)), curSlot == slot ? 1 : 0, 12.f)) {
                beginEdit();
                if (o.swapTex < 0 && o.model >= 0 && o.model < (int)scene.models.size() && scene.models[(size_t)o.model].model)
                    for (const MeshData& md : scene.models[(size_t)o.model].model->meshes) if (md.texture >= 0) { o.swapTex = md.texture; break; }
                o.texKeys.erase(std::remove_if(o.texKeys.begin(), o.texKeys.end(), [cf](const TexKey& k) { return k.frame == cf; }), o.texKeys.end());
                TexKey k; k.frame = cf; k.slot = slot;
                o.texKeys.push_back(k);
                std::sort(o.texKeys.begin(), o.texKeys.end(), [](const TexKey& a, const TexKey& b) { return a.frame < b.frame; });
                scene.evalMaterialKeys((float)cf);
            }
        };
        if (!o.texSlots.empty()) {
            slotBtn(0, "Исходная");
            for (size_t i = 0; i < o.texSlots.size() && i < 12; i++) {
                std::string p = o.texSlots[i];
                size_t sl = p.find_last_of('/');
                slotBtn((int)i + 1, std::to_string(i + 1) + ": " + (sl == std::string::npos ? p : p.substr(sl + 1)));
            }
            Rect cl = row(38);
            if (ui.button(cl, o.texKeys.empty() ? "Убрать добавленные картинки" : "Убрать ключи текстуры", 0, 12.f)) {
                beginEdit();
                if (!o.texKeys.empty()) o.texKeys.clear(); else { o.texSlots.clear(); o.swapTex = -1; }
                scene.evalMaterialKeys((float)cf);
            }
            Rect hint = row(44);
            ui.label(hint, "Нажмите на текстуру — на текущем кадре встанет ключ, дальше она держится до следующего ключа. Ключи видны на шкале времени.", 11, theme::textDim, 0);
        }
    }
}

}  // namespace eng
