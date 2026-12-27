// FX-клипы на таймлайне: меню «FX+», дорожка клипов (перенос, обрезка ручками «<» «>», касание - меню клипа).
#include "app.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace eng {

static Col fxColor(int kind) {
    static const uint32_t c[FXC_COUNT] = {0x3D80D9, 0x68B336, 0xE87D0D, 0xE5B822, 0x8E8E93, 0xA0522D, 0x7B5EA7, 0x2AA9A0, 0x6C7A89, 0x444B57};
    return Col::hex(c[std::max(0, std::min(kind, (int)FXC_COUNT - 1))]);
}

void App::fxAddClip(int kind) {
    const int a = scene.proj.frameStart, b = scene.proj.frameEnd, fps = std::max(1, scene.proj.fps);
    int len = kind == FXC_FLASH ? std::max(4, fps / 2) : fps;
    int s = curFrame(), e = s + len - 1;
    if (e > b) { e = b; s = std::max(a, e - len + 1); }
    beginEdit();
    int id = scene.addFxClip(kind, s, e);
    editStarted_ = false;
    fxSel_ = id; fxLane_ = true;
    scene.evaluate(frameF_);
    toast(std::string("Добавлен клип: ") + Scene::fxClipName(kind));
}

void App::fxAddMenu() {
    std::vector<std::string> items;
    items.push_back(fxLane_ ? "Закрыть дорожку FX" : "Открыть дорожку FX (" + std::to_string(scene.render.fxClips.size()) + ")");
    for (int k = 0; k < FXC_COUNT; k++) items.push_back(std::string("+ ") + Scene::fxClipName(k));
    pickList("FX-клип на месте курсора", items, [this](int i) {
        if (i == 0) { fxLane_ = !fxLane_; return; }
        fxAddClip(i - 1);
    });
}

void App::fxClipMenu(int id) {
    FxClip* c = scene.fxClipById(id);
    if (!c) return;
    char b0[64], b1[64], b2[64];
    std::snprintf(b0, sizeof b0, "Сила: %d%%", (int)std::lround(c->strength * 100.f));
    std::snprintf(b1, sizeof b1, "Fade In: %d кадр.", c->fadeIn);
    std::snprintf(b2, sizeof b2, "Fade Out: %d кадр.", c->fadeOut);
    std::vector<std::string> items = {b0, b1, b2, "Начало на курсор", "Дублировать", "Удалить", "Переименовать", "Снять выделение"};
    pickList(c->name.empty() ? std::string(Scene::fxClipName(c->kind)) : c->name, items, [this, id](int i) {
        FxClip* c = scene.fxClipById(id);
        if (!c) return;
        auto apply = [this]() { editStarted_ = false; scene.evaluate(frameF_); };
        if (i == 0) editNumber("Сила, %", c->strength * 100.f, [this, id, apply](float v) { if (FxClip* k = scene.fxClipById(id)) { beginEdit(); k->strength = std::max(0.f, std::min(1.f, v / 100.f)); apply(); } });
        else if (i == 1) editNumber("Fade In, кадры", (float)c->fadeIn, [this, id, apply](float v) { if (FxClip* k = scene.fxClipById(id)) { beginEdit(); k->fadeIn = std::max(0, std::min((int)std::lround(v), k->end - k->start)); apply(); } });
        else if (i == 2) editNumber("Fade Out, кадры", (float)c->fadeOut, [this, id, apply](float v) { if (FxClip* k = scene.fxClipById(id)) { beginEdit(); k->fadeOut = std::max(0, std::min((int)std::lround(v), k->end - k->start)); apply(); } });
        else if (i == 3) {
            beginEdit();
            int len = c->end - c->start, s = std::max(scene.proj.frameStart, curFrame());
            c->start = s; c->end = s + len;
            apply();
        } else if (i == 4) {
            beginEdit();
            FxClip cp = *c; cp.id = scene.render.fxClipNext++;
            int len = cp.end - cp.start; cp.start = c->end + 1; cp.end = cp.start + len;
            scene.render.fxClips.push_back(cp);
            fxSel_ = cp.id;
            apply();
        } else if (i == 5) {
            beginEdit();
            scene.removeFxClip(id);
            if (fxSel_ == id) fxSel_ = -1;
            apply();
        } else if (i == 6) {
            editText("Имя блока эффекта", c->name.empty() ? std::string(Scene::fxClipName(c->kind)) : c->name, [this, id, apply](const std::string& n) {
                if (FxClip* k = scene.fxClipById(id)) { beginEdit(); k->name = n; apply(); }
            });
        } else fxSel_ = -1;
    });
}

void App::fxLaneDraw(const FxLaneGeo& q) {
    Gfx& g = ui.g;
    const float S = ui.S;
    auto& clips = scene.render.fxClips;
    const float visSpan = q.inW / std::max(0.0001f, q.pxPer);
    auto fx = [&](float f) { return q.inL + (f - q.vis0) * q.pxPer; };
    // дорожки: клипы, что пересекаются по времени, ложатся друг под друга (до двух строк)
    std::vector<size_t> ord(clips.size());
    for (size_t i = 0; i < ord.size(); i++) ord[i] = i;
    std::sort(ord.begin(), ord.end(), [&](size_t x, size_t y) { return clips[x].start < clips[y].start; });
    std::vector<int> row(clips.size(), 0);
    int rowEnd[2] = {-1000000, -1000000};
    for (size_t oi : ord) {
        int r = clips[oi].start > rowEnd[0] ? 0 : 1;
        if (r == 1 && clips[oi].start <= rowEnd[1]) r = rowEnd[0] <= rowEnd[1] ? 0 : 1;
        row[oi] = r; rowEnd[r] = std::max(rowEnd[r], clips[oi].end);
    }
    bool two = false;
    for (int r : row) two |= r == 1;
    const float by0 = q.trackY + 6 * S, bhAll = q.trackH - 12 * S;
    const float rh = two ? (bhAll - 3 * S) * 0.5f : bhAll;
    if (clips.empty()) {
        g.text("Нет клипов. Нажмите «FX +» и выберите эффект", q.areaX + 12 * S, q.trackY + q.trackH * 0.5f + 4 * S, 12.f * S, theme::textDim);
        if (ui.record) ui.rects.emplace("fx:empty", Rect(q.areaX, q.trackY, q.areaR - q.areaX, q.trackH));
    }
    g.pushClip(Rect(q.areaX, q.trackY, q.areaR - q.areaX, q.trackH));
    struct Z { int id; uint32_t m, l, r; Rect bar; };
    std::vector<Z> zs;
    const float hw = std::max(q.handleW, 28 * S);   // зона ручки не меньше 28 px
    for (size_t i = 0; i < clips.size(); i++) {
        const FxClip& c = clips[i];
        float x0 = fx((float)c.start), x1 = fx((float)c.end + 1.f);
        if (x1 - x0 < 14 * S) x1 = x0 + 14 * S;
        if (x1 < q.areaX - hw || x0 > q.areaR + hw) continue;
        Rect bar(x0, by0 + row[i] * (rh + 3 * S), x1 - x0, rh);
        bool sel = c.id == fxSel_;
        Col col = fxColor(c.kind);
        if (sel) g.stroke(bar.inset(-3 * S, -3 * S), Col(1, 1, 1, 0.30f), 9 * S, 1.4f * S);
        g.rect(bar, Col(col.r, col.g, col.b, 0.85f), 6 * S);
        // огибающая: Fade In / Fade Out и сила
        {
            float fi = std::min((float)c.fadeIn, (float)(c.end - c.start)) * q.pxPer, fo = std::min((float)c.fadeOut, (float)(c.end - c.start)) * q.pxPer;
            float top = bar.y + (1.f - std::max(0.15f, c.strength)) * bar.h * 0.6f;
            Col lc(1, 1, 1, 0.55f);
            g.line(bar.x, bar.b() - 2 * S, bar.x + fi, top, 1.4f * S, lc);
            g.line(bar.x + fi, top, bar.r() - fo, top, 1.4f * S, lc);
            g.line(bar.r() - fo, top, bar.r(), bar.b() - 2 * S, 1.4f * S, lc);
        }
        float fs = std::min(11.5f * S, bar.h * 0.45f);
        g.pushClip(bar);
        g.text(g.fit(c.name.empty() ? std::string(Scene::fxClipName(c.kind)) : c.name, fs, std::max(10.f, bar.w - 8 * S)), bar.x + 5 * S, bar.cy() + fs * 0.36f, fs, Col(1, 1, 1, 1));
        g.popClip();
        g.stroke(bar, sel ? Col(1, 1, 1, 1) : Col(1, 1, 1, 0.5f), 6 * S, (sel ? 1.8f : 1.f) * S);
        if (sel) {   // ручки «<» «>» снаружи клипа
            Col dk(0, 0, 0, 1), wh(1, 1, 1, 1);
            float hh = std::min(bar.h, std::max(24 * S, bar.h * 0.8f));
            Rect pl(bar.x - q.handleW, bar.cy() - hh * 0.5f, q.handleW, hh), pr(bar.r(), bar.cy() - hh * 0.5f, q.handleW, hh);
            g.rect(pl, wh, 6 * S); g.rect(pr, wh, 6 * S);
            float d = 5.f * S;
            g.line(pl.cx() + d * 0.5f, pl.cy() - d, pl.cx() - d * 0.5f, pl.cy(), 2.f * S, dk); g.line(pl.cx() - d * 0.5f, pl.cy(), pl.cx() + d * 0.5f, pl.cy() + d, 2.f * S, dk);
            g.line(pr.cx() - d * 0.5f, pr.cy() - d, pr.cx() + d * 0.5f, pr.cy(), 2.f * S, dk); g.line(pr.cx() + d * 0.5f, pr.cy(), pr.cx() - d * 0.5f, pr.cy() + d, 2.f * S, dk);
        }
        Z z; z.id = c.id; z.bar = bar; z.m = z.l = z.r = 0;
        z.m = ui.zone(bar);
        if (sel) {
            z.l = ui.zone(Rect(bar.x - hw, bar.y, hw, bar.h));
            z.r = ui.zone(Rect(bar.r(), bar.y, hw, bar.h));
        }
        zs.push_back(z);
        if (ui.record) {
            ui.rects["fx:clip" + std::to_string(c.id)] = bar;
            if (sel) { ui.rects["fx:left"] = Rect(bar.x - hw, bar.y, hw, bar.h); ui.rects["fx:right"] = Rect(bar.r(), bar.y, hw, bar.h); }
        }
    }
    g.popClip();
    (void)visSpan;

    // ---- перетаскивание ----
    if (fxDrag_.id >= 0 && !ui.pointerDown()) {
        if (fxDrag_.began) { editStarted_ = false; scene.evaluate(frameF_); }
        fxDrag_ = FxDrag();
    }
    if (!q.ignore && !ui.blocked && ui.pointerDown()) {
        if (fxDrag_.id < 0) {
            for (const Z& z : zs) {
                int mode = ui.pressedId(z.l) && z.l ? 2 : ui.pressedId(z.r) && z.r ? 3 : ui.pressedId(z.m) ? 1 : 0;
                if (!mode) continue;
                if (const FxClip* c = scene.fxClipById(z.id)) { fxDrag_.id = z.id; fxDrag_.mode = mode; fxDrag_.s0 = c->start; fxDrag_.e0 = c->end; fxDrag_.began = false; }
                break;
            }
        }
        if (fxDrag_.id >= 0 && ui.moved()) {
            if (FxClip* c = scene.fxClipById(fxDrag_.id)) {
                for (const Z& z : zs) if (z.id == c->id) ui.takeOwner(fxDrag_.mode == 2 ? z.l : fxDrag_.mode == 3 ? z.r : z.m);
                int d = (int)std::lround((ui.px() - ui.downX()) / std::max(0.01f, q.pxPer));
                if (!fxDrag_.began && d != 0) { beginEdit(); fxDrag_.began = true; fxSel_ = c->id; }
                if (fxDrag_.began) {
                    const int lo = q.a, hi = 20000;
                    if (fxDrag_.mode == 1) {
                        int len = fxDrag_.e0 - fxDrag_.s0;
                        int ns = std::max(lo, std::min(hi - len, fxDrag_.s0 + d));
                        c->start = ns; c->end = ns + len;
                    } else if (fxDrag_.mode == 2) c->start = std::max(lo, std::min(fxDrag_.e0, fxDrag_.s0 + d));
                    else c->end = std::max(fxDrag_.s0, std::min(hi, fxDrag_.e0 + d));
                    c->fadeIn = std::min(c->fadeIn, c->end - c->start); c->fadeOut = std::min(c->fadeOut, c->end - c->start);
                    scene.evaluate(frameF_);
                }
            }
        }
    }
    // один тап - только выбрать; двойной тап - меню клипа
    if (!q.ignore)
        for (const Z& z : zs)
            if (ui.tapOn(z.m, z.bar)) {
                const bool dbl = blockDoubleTap(2, z.id);
                fxSel_ = z.id;
                if (dbl) fxClipMenu(z.id);
            }
}

}  // namespace eng
