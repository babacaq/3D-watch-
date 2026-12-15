// Минималистичный интерфейс (Update10): пилюля объекта со списком сцены и сеткой «+», компактный таймлайн с блоком анимации.
// Старые панели и полный таймлайн остаются: их открывают кнопки нижней полосы, «Ещё» и стрелка у таймлайна.
#include "app.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>

namespace eng {

Icon typeIcon(const Object& o);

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
    if (objPanelOpen_) {
        float hw = std::min(rVP_.w * 0.45f, 270.f * S);
        float top = pill.b() + 6 * S;
        float rowH = 38 * S, addH = 44 * S;
        // порядок: корни, под каждым - его дети (прицепленные в текущем кадре)
        std::vector<std::pair<Object*, int>> order;
        {
            int cf = curFrame();
            std::vector<Object*> all;
            for (auto& op : scene.objects) all.push_back(op.get());
            auto parentOf = [&](Object* o) -> int {
                const ParentKey* pk = scene.activeParent(*o, (float)cf);
                return pk && scene.find(pk->parent) ? pk->parent : -1;
            };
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
            for (size_t i = 0; i < all.size(); i++) if (!used[i]) order.push_back({all[i], 0});  // защита от циклов
        }
        float contentH = order.size() * rowH + 4 * S;
        float avail = rVP_.b() - top - 8 * S - addH - 8 * S;
        float listH = std::max(rowH, std::min(contentH, avail));
        Rect hp(rVP_.r() - m - hw, top, hw, listH + addH + 14 * S);
        g.rect(hp, theme::popup.alpha(0.9f), 16 * S);
        g.stroke(hp, theme::line, 16 * S, 1.f * S);
        ui.zone(hp);
        if (ui.record) ui.rects.emplace("hier", hp);
        Rect view(hp.x + 4 * S, hp.y + 6 * S, hp.w - 8 * S, listH);
        ui.beginScroll(view, scrollHier_, contentH);
        int pickId = -1;
        for (size_t i = 0; i < order.size(); i++) {
            Object& o = *order[i].first;
            Rect rr(view.x, view.y + i * rowH - scrollHier_.off, view.w, rowH);
            if (rr.b() < view.y || rr.y > view.b()) continue;
            bool selected = scene.isSel(o.id);
            bool tap = false;
            Rect body(rr.x, rr.y, rr.w - 38 * S, rr.h);
            ui.listRow(body, selected, &tap);
            if (ui.record) ui.rects.emplace("hier:" + o.name, rr);
            float ind = std::min(order[i].second, 4) * 14 * S;
            Col ic = o.visible ? theme::text : theme::textDim;
            g.icon(typeIcon(o), Rect(rr.x + 8 * S + ind, rr.cy() - 10 * S, 20 * S, 20 * S), selected ? theme::accent2 : ic);
            float fs = 13.5f * S, tx = rr.x + 36 * S + ind;
            g.text(g.fit(o.name, fs, body.r() - tx - 4 * S), tx, rr.cy() + fs * 0.36f, fs, ic);
            Rect eye(rr.r() - 36 * S, rr.y + 1 * S, 34 * S, rr.h - 2 * S);
            Col dim = theme::textDim;
            if (ui.iconBtn(eye, o.visible ? Icon::Eye : Icon::EyeOff, false, o.visible ? nullptr : &dim, false)) { scene.pushUndo(); o.visible = !o.visible; scene.evaluate(frameF_); }
            if (tap) pickId = o.id;
        }
        ui.endScroll();
        if (pickId >= 0) { if (multiMode_) toggleSelect(pickId); else { scene.selected = pickId; scene.multi.clear(); } }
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
std::vector<int> keyFrames(const Object& o) {
    std::vector<int> f;
    for (auto& k : o.keys) f.push_back(k.frame);
    for (auto& tr : o.boneTracks) for (auto& k : tr.keys) f.push_back(k.frame);
    std::sort(f.begin(), f.end());
    f.erase(std::unique(f.begin(), f.end()), f.end());
    return f;
}

// границы блока: у эффекта - его полоса, у остальных - от первого до последнего ключа
bool clipSpan(const Object& o, int& s, int& e) {
    if (o.type == ObjType::Effect) { s = o.fxStart; e = o.fxEnd; return true; }
    auto f = keyFrames(o);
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

void remapObject(Object& o, const std::vector<TKey>& keys0, const std::vector<BoneTrack>& tr0, const std::function<int(int)>& m) {
    remapKeys(o.keys, keys0, m);
    o.boneTracks = tr0;
    for (size_t i = 0; i < o.boneTracks.size(); i++) remapKeys(o.boneTracks[i].keys, tr0[i].keys, m);
}

void moveKeyFrame(Object& o, int from, int to) {
    if (from == to) return;
    auto mv = [&](auto& v) {
        bool has = false;
        for (auto& k : v) if (k.frame == from) has = true;
        if (!has) return;
        v.erase(std::remove_if(v.begin(), v.end(), [&](const auto& k) { return k.frame == to; }), v.end());
        for (auto& k : v) if (k.frame == from) k.frame = to;
        std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.frame < b.frame; });
    };
    mv(o.keys);
    for (auto& tr : o.boneTracks) mv(tr.keys);
}

std::string durText(int frames, int fps) {
    char b[32];
    if (frames % fps == 0) std::snprintf(b, sizeof b, "%dс", frames / fps);
    else std::snprintf(b, sizeof b, "%.1fс", (double)frames / fps);
    return b;
}
}  // namespace

void App::drawMiniTimeline() {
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
    if ((sel ? sel->id : -1) != clipSel_) { if (!sel || clipSel_ != sel->id) clipSel_ = -1; }

    // ---- полоса действий: отмена/повтор слева, пуск по центру, ключ справа ----
    float pad = 8 * S, sh = (land_ ? 36 : 40) * S, y0 = card.y + 4 * S;
    Col dim = theme::textDim;
    Rect ur(card.x + pad, y0, sh, sh), rr(ur.r() + 4 * S, y0, sh, sh);
    if (ui.record) { ui.rects.emplace("tl:undo", ur); ui.rects.emplace("tl:redo", rr); }
    if (ui.iconBtn(ur, Icon::Undo, false, scene.canUndo() ? nullptr : &dim, false)) { if (scene.undo()) { scene.resetEffects(); scene.simulateTo(curFrame()); } }
    if (ui.iconBtn(rr, Icon::Redo, false, scene.canRedo() ? nullptr : &dim, false)) { if (scene.redo()) { scene.resetEffects(); scene.simulateTo(curFrame()); } }
    Rect pl(card.cx() - 26 * S, y0, 52 * S, sh);
    if (ui.record) ui.rects.emplace("tl:play", pl);
    if (ui.iconBtn(pl, playing_ ? Icon::Pause : Icon::Play, true, nullptr, true)) {
        playing_ = !playing_;
        if (playing_ && cf >= b) gotoFrame(a);
        lastSimFrame_ = curFrame();
    }
    Rect ex(card.r() - pad - sh, y0, sh, sh), ak(ex.x - 4 * S - sh, y0, sh, sh);
    if (ui.record) { ui.rects.emplace("tl:expand", ex); ui.rects.emplace("tl:addkey", ak); }
    if (ui.iconBtn(ex, Icon::ChevUp, false, nullptr, false)) { tlFull_ = true; return; }
    if (ui.iconBtn(ak, Icon::KeyAdd, false, nullptr, false) && sel) {
        beginEdit();
        if (boneMode) { boneKeyNow(); toast("Ключ позы"); }
        else if (scene.insertKey(sel->id, cf)) toast("Ключ положения");
        else toast("Объект прицеплен: его положение задаётся относительно родителя");
        editStarted_ = false;
    }

    // ---- геометрия: линейка и дорожка ----
    float labW = (land_ ? 96 : 84) * S;
    float rulerY = y0 + sh + 3 * S, rulerH = 24 * S;
    float trackY = rulerY + rulerH + 3 * S, trackH = std::max(34 * S, card.b() - 6 * S - trackY);
    float areaX = card.x + pad + labW + 4 * S, areaR = card.r() - pad;
    float inL = areaX + 10 * S, inW = std::max(1.f, areaR - areaX - 20 * S);
    const float maxZoom = std::max(1.f, span / 8.f);
    tlZoom_ = clampf(tlZoom_, 1.f, maxZoom);
    {
        float vs = span / tlZoom_;
        tlPan_ = tlZoom_ <= 1.001f ? 0.f : clampf(tlPan_, 0.f, span - vs);
    }
    // щипок двумя пальцами: масштаб и сдвиг шкалы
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

    // ---- левая колонка: время, имя объекта ----
    {
        int t = cf - a;
        char tc[40];
        std::snprintf(tc, sizeof tc, "%02d:%02d %dк", t / fps / 60, (t / fps) % 60, t % fps);
        g.text(tc, card.x + pad + 4 * S, rulerY + rulerH * 0.5f + 4.5f * S, 12.f * S, theme::text);
    }
    Rect nameR(card.x + pad, trackY, labW, trackH);
    g.rect(Rect(card.x + pad, trackY, areaR - card.x - pad, trackH), theme::bg, 12 * S);  // дорожка #141414
    if (sel) {
        g.icon(Icon::Pencil, Rect(nameR.x + 6 * S, nameR.cy() - 9 * S, 18 * S, 18 * S), theme::textDim);
        float fs = 12.f * S;
        g.text(g.fit(sel->name, fs, nameR.w - 34 * S), nameR.x + 28 * S, nameR.cy() + fs * 0.36f, fs, theme::text);
        if (ui.record) ui.rects.emplace("tl:name", nameR);
        if (ui.button(nameR, "", 3, 12)) goTo(Tab::Anim);
    }

    // ---- линейка ----
    g.pushClip(Rect(areaX, rulerY, areaR - areaX, rulerH));
    {
        float pxFrame = pxPer;
        int f0 = std::max(a, (int)std::floor(vis0)), f1 = std::min(b, (int)std::ceil(vis0 + visSpan));
        if (pxFrame >= 6.f * S) {
            for (int f = f0; f <= f1; f++) g.circle(fx((float)f), rulerY + rulerH * 0.66f, 1.1f * S, theme::textDim.alpha(0.55f));
        }
        float labStepSec = 1;
        float secPx = pxPer * fps;
        while (secPx * labStepSec < 44 * S && labStepSec < 3600) labStepSec = labStepSec < 5 ? labStepSec + 1 : labStepSec * 2;
        int firstSec = (f0 - a) / fps;
        for (int s = firstSec; a + s * fps <= f1; s++) {
            float xx = fx((float)(a + s * fps));
            if (s % (int)labStepSec != 0 && secPx < 44 * S) continue;
            g.line(xx, rulerY + rulerH * 0.46f, xx, rulerY + rulerH * 0.86f, 1.2f * S, theme::textDim);
            g.text(std::to_string(s) + "с", xx + 3 * S, rulerY + rulerH * 0.46f, 10.5f * S, theme::textDim);
        }
    }
    g.popClip();

    // ---- зона прокрутки по времени: ведение пальцем по линейке и дорожке ----
    Rect scrub(areaX, rulerY, areaR - areaX, trackY + trackH - rulerY);
    uint32_t scrubZ = ui.zone(scrub);
    if (!ignore && ui.pointerDown() && ui.pressedId(scrubZ) && !ui.blocked) {
        ui.takeOwner(scrubZ);
        int f = frameAt(ui.px());
        if (f != cf) { playing_ = false; gotoFrame(f); }
    }

    // ---- блок анимации ----
    int ks = 0, ke = 0;
    bool has = sel && clipSpan(*sel, ks, ke);
    float by0 = trackY + 6 * S, bh = trackH - 12 * S;
    const float earW = 22 * S;
    bool selected = sel && clipSel_ == sel->id;
    if (sel && has) {
        bool fxObj = sel->type == ObjType::Effect;
        float x0 = fx((float)ks), x1 = fx((float)ke);
        float minW = 3 * earW;
        if (x1 - x0 < minW) x1 = x0 + minW;
        Rect blk(x0, by0, x1 - x0, bh);
        // ключи на линейке, над блоком
        std::vector<int> kf = fxObj ? std::vector<int>() : keyFrames(*sel);
        Rect clipR(areaX, rulerY, areaR - areaX, rulerH);
        g.pushClip(clipR);
        for (int f : kf) {
            float xx = fx((float)f), yy = rulerY + rulerH * 0.5f;
            bool ks_ = tlIsSel(0, -1, f) || f == cf;
            g.circle(xx, yy, (ks_ ? 5.2f : 4.2f) * S, ks_ ? theme::accent2 : Col(1, 1, 1, 1));
        }
        g.popClip();
        // блок
        Col blue = theme::accent;
        g.rect(blk.inset(-2 * S, -2 * S), blue.alpha(selected ? 0.28f : 0.f), 14 * S);
        g.rect(blk, blue, 12 * S);
        if (selected) g.stroke(blk, Col(1, 1, 1, 0.9f), 12 * S, 1.6f * S);
        {
            float fs = 13 * S;
            std::string t1 = fxObj ? "Эффект" : "Анимация", t2 = durText(std::max(1, ke - ks), fps);
            float tx = blk.x + earW + 4 * S, tw = blk.w - 2 * earW - 8 * S;
            g.text(g.fit(t1, fs, tw), tx, blk.cy() - 1 * S, fs, Col(1, 1, 1, 1));
            g.text(g.fit(t2, 11 * S, tw), tx, blk.cy() + 14 * S, 11 * S, Col(1, 1, 1, 0.8f));
        }
        // «ушки»: тянуть за край - растянуть или обрезать
        Rect earL(blk.x, blk.y, earW, blk.h), earR(blk.r() - earW, blk.y, earW, blk.h);
        auto ear = [&](const Rect& r, bool left) {
            Rect p(r.x + (left ? 3 : 6) * S, r.cy() - blk.h * 0.28f, r.w - 9 * S, blk.h * 0.56f);
            g.rect(p, Col(1, 1, 1, 0.95f), 7 * S);
            float cx = p.cx(), cy = p.cy(), d = 4.5f * S;
            Col dk = Col::hex(0x20407A);
            if (left) { g.line(cx + d * 0.5f, cy - d, cx - d * 0.5f, cy, 1.8f * S, dk); g.line(cx - d * 0.5f, cy, cx + d * 0.5f, cy + d, 1.8f * S, dk); }
            else { g.line(cx - d * 0.5f, cy - d, cx + d * 0.5f, cy, 1.8f * S, dk); g.line(cx + d * 0.5f, cy, cx - d * 0.5f, cy + d, 1.8f * S, dk); }
        };
        ear(earL, true); ear(earR, false);
        if (ui.record) { ui.rects.emplace("tl:block", blk); ui.rects.emplace("tl:earL", earL); ui.rects.emplace("tl:earR", earR); }
        // «+» сразу после блока: продолжить анимацию на секунду
        float ps = std::min(bh, 40 * S);
        Rect plusR(std::min(blk.r() + 8 * S, areaR - ps - 4 * S), blk.cy() - ps * 0.5f, ps, ps);
        bool plusOverlap = plusR.x < blk.r();
        if (!plusOverlap) {
            g.rect(plusR, blue.alpha(0.18f), 11 * S);
            g.stroke(plusR, blue, 11 * S, 1.4f * S);
            g.icon(Icon::Plus, plusR.inset(ps * 0.26f), blue);
            if (ui.record) ui.rects.emplace("tl:plus", plusR);
        }
        // зоны (регистрируются после дорожки - перекрывают прокрутку)
        uint32_t zM = ui.zone(blk), zL = ui.zone(earL), zR = ui.zone(earR);
        uint32_t zP = plusOverlap ? 0u : ui.zone(plusR);
        std::vector<std::pair<int, uint32_t>> zDots;
        if (selected && !fxObj) for (int f : kf) zDots.push_back({f, ui.zone(Rect(fx((float)f) - 11 * S, rulerY, 22 * S, rulerH))});

        // что можно двигать: снимок на момент нажатия
        if (!ui.pointerDown()) { if (clipDrag_.state != 0) { clipDrag_ = ClipDrag(); scene.resetEffects(); scene.simulateTo(curFrame()); } editStarted_ = false; }
        if (!ignore && !ui.blocked && ui.pointerDown() && ui.moved() && ui.axis() == 1 && clipDrag_.state == 0) {
            int st = 0, dotF = 0;
            if (ui.pressedId(zL)) st = 2;
            else if (ui.pressedId(zR)) st = 3;
            else if (ui.pressedId(zM)) st = 1;
            else for (auto& d : zDots) if (ui.pressedId(d.second)) { st = 4; dotF = d.first; }
            if (st) {
                clipDrag_ = ClipDrag();
                clipDrag_.state = st; clipDrag_.objId = sel->id;
                clipDrag_.a0 = ks; clipDrag_.b0 = ke;
                clipDrag_.fs0 = dotF; clipDrag_.fe0 = dotF;
                clipDrag_.keys = sel->keys; clipDrag_.tracks = sel->boneTracks;
                clipSel_ = sel->id;
                beginEdit();
                uint32_t zz = st == 2 ? zL : st == 3 ? zR : st == 1 ? zM : 0;
                for (auto& d : zDots) if (st == 4 && d.first == dotF) zz = d.second;
                ui.takeOwner(zz);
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
                if (to != cd.fe0) { moveKeyFrame(*sel, cd.fe0, to); cd.fe0 = to; scene.evaluate(frameF_); }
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
                remapObject(*sel, cd.keys, cd.tracks, mp);
                scene.evaluate(frameF_);
            }
        }
        // касания (без перетаскивания)
        if (!ignore && ui.tapOn(zM, blk)) { clipSel_ = clipSel_ == sel->id ? -1 : sel->id; }
        if (!ignore && zP && ui.tapOn(zP, plusR)) {
            beginEdit();
            if (fxObj) { sel->fxEnd += fps; scene.resetEffects(); scene.simulateTo(curFrame()); }
            else {
                int nf = std::min(b, ke + fps);
                if (nf <= ke) toast("Это конец проекта: продлите диапазон кадров в «Рендер»");
                else {
                    gotoFrame(ke);
                    if (!scene.insertKey(sel->id, nf)) toast("Объект прицеплен: его положение задаётся относительно родителя");
                    gotoFrame(nf);
                }
            }
            editStarted_ = false;
        }
        for (auto& d : zDots)
            if (!ignore && ui.tapOn(d.second, Rect(fx((float)d.first) - 11 * S, rulerY, 22 * S, rulerH))) {
                playing_ = false; gotoFrame(d.first);
                tlSel_.clear(); tlSel_.push_back({0, -1, d.first}); tlSelObj_ = sel->id;
            }
        if (ui.record) for (auto& d : zDots) ui.rects.emplace("tl:key" + std::to_string(d.first), Rect(fx((float)d.first) - 11 * S, rulerY, 22 * S, rulerH));
    } else if (sel && !has) {
        // клипа нет: синий «+» создаёт двухсекундный блок на месте курсора
        float ps = std::min(bh, 44 * S);
        Rect pr(std::max(areaX + 6 * S, std::min(fx((float)cf) + 8 * S, areaR - ps - 6 * S)), trackY + (trackH - ps) * 0.5f, ps, ps);
        g.rect(pr, theme::accent, 12 * S);
        Col wh(1, 1, 1, 1);
        if (ui.record) ui.rects.emplace("tl:empty", pr);
        if (ui.iconBtn(pr, Icon::Plus, false, &wh, false) && !ignore) {
            beginEdit();
            int f2 = std::min(b, cf + 2 * fps), f1 = cf;
            if (f2 - f1 < fps) f1 = std::max(a, f2 - 2 * fps);
            if (!scene.insertKey(sel->id, f1)) toast("Объект прицеплен: его положение задаётся относительно родителя");
            else {
                scene.insertKey(sel->id, f2);
                clipSel_ = sel->id;
                scene.evaluate(frameF_);
            }
            editStarted_ = false;
        }
    }

    // ---- линия курсора: белая, 2px, мягкое свечение, через линейку и дорожку ----
    {
        float xx = fx((float)cf);
        if (xx >= areaX - 2 * S && xx <= areaR + 2 * S) {
            float ya = rulerY - 2 * S, yb = trackY + trackH + 1 * S;
            g.line(xx, ya, xx, yb, 9 * S, Col(1, 1, 1, 0.07f));
            g.line(xx, ya, xx, yb, 5 * S, Col(1, 1, 1, 0.13f));
            g.line(xx, ya, xx, yb, 2 * S, Col(1, 1, 1, 1));
        }
    }
}

}  // namespace eng
