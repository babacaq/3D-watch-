// Редактор кривых (Graph Editor): каналы выбранного объекта или кости, касательные Безье, пресеты, Auto-Fit.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "app.h"

namespace eng {

namespace {
struct GKey {
    int frame = 1;
    float v[3] = {0, 0, 0};
    int ease = 1;
    float bz[4] = {0.42f, 0.f, 0.58f, 1.f};
};
const float kAxisCol[3][3] = {{0.851f, 0.306f, 0.306f}, {0.408f, 0.702f, 0.212f}, {0.239f, 0.502f, 0.851f}};   // X #D94E4E, Y #68B336, Z #3D80D9
const float kDeg = 180.f / 3.14159265f;
}  // namespace

// Ключи канала: 0 позиция, 1 поворот (градусы), 2 масштаб (объект), 3 поворот выбранной кости (эйлер, градусы).
static std::vector<GKey> gatherKeys(const Object& o, int chan, int bone) {
    std::vector<GKey> out;
    if (chan <= 2) {
        for (const TKey& k : o.keys) {
            GKey g;
            g.frame = k.frame; g.ease = k.ease;
            std::copy(k.bz, k.bz + 4, g.bz);
            Vec3 v = chan == 0 ? k.t : (chan == 1 ? Vec3(k.r.x * kDeg, k.r.y * kDeg, k.r.z * kDeg) : k.s);
            g.v[0] = v.x; g.v[1] = v.y; g.v[2] = v.z;
            out.push_back(g);
        }
    } else {
        for (const BoneTrack& tr : o.boneTracks) {
            if (tr.node != bone) continue;
            for (const BoneKey& k : tr.keys) {
                GKey g;
                g.frame = k.frame; g.ease = k.ease;
                std::copy(k.bz, k.bz + 4, g.bz);
                Vec3 e = Scene::eulerFromMat(fromQuat(k.r));
                g.v[0] = e.x * kDeg; g.v[1] = e.y * kDeg; g.v[2] = e.z * kDeg;
                out.push_back(g);
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const GKey& a, const GKey& b) { return a.frame < b.frame; });
    return out;
}

static float segValue(const GKey& a, const GKey& b, int ax, float f) {
    float u = (f - a.frame) / std::max(1.f, (float)(b.frame - a.frame));
    u = easeCurve(a.ease, a.bz, u);
    return a.v[ax] + (b.v[ax] - a.v[ax]) * u;
}

static float curveAt(const std::vector<GKey>& k, int ax, float f) {
    if (k.empty()) return 0.f;
    if (f <= k.front().frame) return k.front().v[ax];
    if (f >= k.back().frame) return k.back().v[ax];
    size_t i = 0;
    while (i + 1 < k.size() && k[i + 1].frame <= f) i++;
    return segValue(k[i], k[i + 1], ax, f);
}

void App::graphFit() {
    gFit_ = true;
}

void App::graphEditKey(int chan, int bone, int frame, int axis, bool setVal, float val, bool setEase, int ease, const float* bz, int newFrame) {
    Object* o = scene.find(scene.selected);
    if (!o) return;
    auto apply = [&](auto& key) {
        if (setEase) { key.ease = ease; if (bz) std::copy(bz, bz + 4, key.bz); }
    };
    if (chan <= 2) {
        for (TKey& k : o->keys) {
            if (k.frame != frame) continue;
            apply(k);
            if (setVal) {
                Vec3& v = chan == 0 ? k.t : (chan == 1 ? k.r : k.s);
                float nv = chan == 1 ? val / kDeg : val;
                if (axis == 0) v.x = nv; else if (axis == 1) v.y = nv; else v.z = nv;
            }
            if (newFrame != frame) {
                bool clash = false;
                for (const TKey& q : o->keys) if (q.frame == newFrame) clash = true;
                if (!clash) k.frame = newFrame;
            }
            break;
        }
        std::sort(o->keys.begin(), o->keys.end(), [](const TKey& a, const TKey& b) { return a.frame < b.frame; });
    } else {
        for (BoneTrack& tr : o->boneTracks) {
            if (tr.node != bone) continue;
            for (BoneKey& k : tr.keys) {
                if (k.frame != frame) continue;
                apply(k);
                if (setVal) {
                    Vec3 e = Scene::eulerFromMat(fromQuat(k.r));
                    float nv = val / kDeg;
                    if (axis == 0) e.x = nv; else if (axis == 1) e.y = nv; else e.z = nv;
                    k.r = normalize(quatEuler(e.x, e.y, e.z));
                }
                if (newFrame != frame) {
                    bool clash = false;
                    for (const BoneKey& q : tr.keys) if (q.frame == newFrame) clash = true;
                    if (!clash) k.frame = newFrame;
                }
                break;
            }
            std::sort(tr.keys.begin(), tr.keys.end(), [](const BoneKey& a, const BoneKey& b) { return a.frame < b.frame; });
        }
    }
    scene.evaluate(frameF_);
}

void App::panelGraph(const Rect& r) {
    float S = ui.S;
    Gfx& g = ui.g;
    Object* o = scene.find(scene.selected);
    Rect inner(r.x + 8 * S, r.y + 4 * S, r.w - 16 * S, r.h - 8 * S);
    if (!o || o->type == ObjType::Effect) {
        ui.label(inner, "Выберите объект с ключами: кривые покажут его движение", 13, theme::textDim, 1);
        return;
    }
    const bool bonesOk = o->type == ObjType::Model && selBone_ >= 0;
    if (graphChan_ == 3 && !bonesOk) graphChan_ = 0;
    // --- верхняя панель: канал ---
    float y = inner.y;
    Rect row1(inner.x, y, inner.w, 34 * S);
    y += 38 * S;
    if (ui.record) for (int q = 0; q < 4; q++) ui.rects["gr:chan" + std::to_string(q)] = cell(row1, q, 4, 4.f);
    int kc = ui.segmented(row1, {"Позиция", "Поворот", "Масштаб", "Кость"}, graphChan_);
    if (kc >= 0 && (kc != 3 || bonesOk)) { graphChan_ = kc; gFit_ = true; gSel_ = -1; }
    else if (kc == 3 && !bonesOk) toast("Сначала выберите кость во вкладке «Кости»");
    // --- ось и вписать ---
    Rect row2(inner.x, y, inner.w, 32 * S);
    y += 36 * S;
    const char* an[3] = {"X", "Y", "Z"};
    float cw = 44 * S;
    for (int q = 0; q < 3; q++) {
        Rect c(row2.x + q * (cw + 6 * S), row2.y, cw, row2.h);
        if (ui.record) ui.rects[std::string("gr:ax") + an[q]] = c;
        bool tap = false;
        ui.listRow(c, false, &tap);
        Col col(kAxisCol[q][0], kAxisCol[q][1], kAxisCol[q][2], 1.f);
        g.rect(c, graphAxis_ == q ? col.alpha(0.35f) : theme::widget, 8 * S);
        g.stroke(c, graphAxis_ == q ? col : col.alpha(0.5f), 8 * S, graphAxis_ == q ? 2.f * S : 1.f * S);
        g.textIn(c, an[q], 14 * S, theme::text, 1);
        if (tap) graphAxis_ = q;
    }
    {
        float bx = row2.x + 3 * (cw + 6 * S) + 6 * S;
        float bw = (row2.r() - bx - 12 * S) / 3.f;
        Rect fit(bx, row2.y, bw, row2.h), zo(bx + bw + 6 * S, row2.y, bw, row2.h), zi(bx + 2 * (bw + 6 * S), row2.y, bw, row2.h);
        if (ui.record) { ui.rects["gr:fit"] = fit; ui.rects["gr:zoomOut"] = zo; ui.rects["gr:zoomIn"] = zi; }
        if (ui.button(fit, "Вписать", 0, 12)) gFit_ = true;
        float mid = (gx0_ + gx1_) * 0.5f, half = (gx1_ - gx0_) * 0.5f;
        if (ui.button(zo, "−", 0, 16)) { gx0_ = mid - half * 1.4f; gx1_ = mid + half * 1.4f; }
        if (ui.button(zi, "+", 0, 16)) { gx0_ = mid - half * 0.7f; gx1_ = mid + half * 0.7f; }
    }
    // --- пресеты: одно касание ---
    Rect pre(inner.x, y, inner.w, 30 * S);
    y += 34 * S;
    static const char* pn[4] = {"Линейная", "Плавная", "Резкий удар", "Ступенька"};
    static const char* ph[4] = {"Линейная", "Плавная (Ease In-Out)", "Резкий удар (Ease Out)", "Ступенька (Constant)"};
    for (int q = 0; q < 4; q++) {
        Rect b = cell(pre, q, 4, 4.f);
        if (ui.record) ui.rects[std::string("gr:preset") + std::to_string(q)] = b;
        if (ui.button(b, pn[q], 0, 11)) {
            std::vector<GKey> ks = gatherKeys(*o, graphChan_, selBone_);
            bool has = false;
            for (const GKey& k : ks) if (k.frame == gSel_) has = true;
            if (!has) toast("Тапните ключ на кривой — пресет применится к участку после него");
            else {
                EasePreset p = easePreset(q);
                beginEdit();
                graphEditKey(graphChan_, selBone_, gSel_, 0, false, 0.f, true, p.ease, p.bz, gSel_);
                editStarted_ = false;
                toast(std::string("Кривая: ") + ph[q]);
            }
        }
    }
    Rect cv(inner.x, y, inner.w, inner.b() - y);
    if (cv.h < 60 * S) return;
    if (ui.record) ui.rects["gr:canvas"] = cv;
    std::vector<GKey> ks = gatherKeys(*o, graphChan_, selBone_);
    // --- Auto-Fit ---
    if (gFit_) {
        gFit_ = false;
        if (ks.empty()) { gx0_ = (float)scene.proj.frameStart; gx1_ = (float)scene.proj.frameEnd; gy0_ = -1.f; gy1_ = 1.f; }
        else {
            float fx0 = (float)ks.front().frame, fx1 = (float)ks.back().frame;
            float pad = std::max(2.f, (fx1 - fx0) * 0.1f);
            gx0_ = fx0 - pad; gx1_ = fx1 + pad;
            float lo = 1e30f, hi = -1e30f;
            for (int ax = 0; ax < 3; ax++)
                for (int s = 0; s <= 60; s++) {
                    float v = curveAt(ks, ax, fx0 + (fx1 - fx0) * s / 60.f);
                    lo = std::min(lo, v); hi = std::max(hi, v);
                }
            float sp = hi - lo;
            if (sp < 1e-3f) { lo -= 0.5f; hi += 0.5f; sp = hi - lo; }
            gy0_ = lo - sp * 0.12f; gy1_ = hi + sp * 0.12f;
        }
    }
    if (gx1_ - gx0_ < 2.f) { float m = (gx0_ + gx1_) * 0.5f; gx0_ = m - 1.f; gx1_ = m + 1.f; }
    auto X = [&](float f) { return cv.x + (f - gx0_) / (gx1_ - gx0_) * cv.w; };
    auto Y = [&](float v) { return cv.b() - (v - gy0_) / (gy1_ - gy0_) * cv.h; };
    auto Fx = [&](float sx) { return gx0_ + (sx - cv.x) / cv.w * (gx1_ - gx0_); };
    auto Vy = [&](float sy) { return gy0_ + (cv.b() - sy) / cv.h * (gy1_ - gy0_); };
    // --- ввод: одна зона на всё поле, что захвачено - решает расстояние от точки касания ---
    // Порядок: сначала касательные выбранного ключа, потом ромбы, пустое место двигает поле.
    uint32_t zCv = ui.zone(cv);
    const float handleR = std::max(36.f, 22 * S);   // радиус захвата кружка касательной
    const float keyR = std::max(32.f, 16 * S);      // половина стороны квадрата захвата ромба
    const float coreR = 10 * S;                     // прямо по ромбу: берётся ключ, даже если кружок рядом
    struct HP { float x, y; };
    auto segBz = [&](const GKey& a, float* bz) {
        std::copy(a.bz, a.bz + 4, bz);
        if (a.ease != 3) { EasePreset pr = easePreset(a.ease == 0 ? 0 : 1); std::copy(pr.bz, pr.bz + 4, bz); }
    };
    auto segDv = [&](const GKey& a, const GKey& b) {
        float dv = b.v[graphAxis_] - a.v[graphAxis_];
        return std::fabs(dv) < 1e-4f ? (gy1_ - gy0_) * 0.25f : dv;
    };
    auto handlePos = [&](size_t seg, bool out) {   // кружок сегмента (seg, seg+1): out - у левого ключа, иначе у правого
        const GKey &a = ks[seg], &b = ks[seg + 1];
        float bz[4];
        segBz(a, bz);
        const int o2 = out ? 0 : 2;
        return HP{X(a.frame + bz[o2] * (b.frame - a.frame)), Y(a.v[graphAxis_] + bz[o2 + 1] * segDv(a, b))};
    };
    int selIdx = -1;
    for (size_t i = 0; i < ks.size(); i++) if (ks[i].frame == gSel_) selIdx = (int)i;
    const bool hasOut = selIdx >= 0 && (size_t)selIdx + 1 < ks.size() && ks[(size_t)selIdx].ease != 2;
    const bool hasIn = selIdx > 0 && ks[(size_t)selIdx - 1].ease != 2;
    auto pickAt = [&](float x, float y, int& kind, int& frame, HP& at) {
        kind = 4; frame = -1; at = {x, y};
        float best = handleR, hd = 1e9f;
        int hk = 0;
        HP hp{0, 0};
        for (int q = 0; q < 2; q++) {
            if (q == 0 ? !hasOut : !hasIn) continue;
            const HP p = handlePos((size_t)(q == 0 ? selIdx : selIdx - 1), q == 0);
            const float d = std::hypot(p.x - x, p.y - y);
            if (d <= best) { best = d; hd = d; hk = q == 0 ? 2 : 3; hp = p; }
        }
        float kbest = 1e9f;
        int kf = -1;
        HP kp{0, 0};
        for (const GKey& k : ks) {
            const float kx = X((float)k.frame), ky = Y(k.v[graphAxis_]);
            if (std::fabs(kx - x) > keyR || std::fabs(ky - y) > keyR) continue;
            const float d = std::hypot(kx - x, ky - y);
            if (d < kbest) { kbest = d; kf = k.frame; kp = {kx, ky}; }
        }
        const bool core = kf >= 0 && kbest <= coreR && kbest < hd;
        if (hk && !core) { kind = hk; frame = gSel_; at = hp; }
        else if (kf >= 0) { kind = 1; frame = kf; at = kp; }
    };
    bool pointer = ui.pointerDown() && !ui.blocked;
    if (!ui.pointerDown()) gDrag_ = 0;
    if (pointer && gDrag_ == 0 && ui.pressedId(zCv)) {
        int kind, frame;
        HP at;
        pickAt(ui.downX(), ui.downY(), kind, frame, at);
        gDrag_ = kind; gDragFrame_ = frame;
        gGrabX_ = at.x - ui.downX(); gGrabY_ = at.y - ui.downY();   // палец не обязан быть по центру: без скачка
        if (kind == 1) { gSel_ = frame; selIdx = -1; for (size_t i = 0; i < ks.size(); i++) if (ks[i].frame == gSel_) selIdx = (int)i; }
        ui.takeOwner(zCv);
    }
    if (pointer && gDrag_ != 0 && ui.moved()) {
        const float mx = ui.px() + gGrabX_, my = ui.py() + gGrabY_;
        if (gDrag_ == 4) {
            float dxf = -ui.dragDx() / cv.w * (gx1_ - gx0_), dyv = ui.dragDy() / cv.h * (gy1_ - gy0_);
            gx0_ += dxf; gx1_ += dxf; gy0_ += dyv; gy1_ += dyv;
        } else if (gDrag_ == 1) {
            beginEdit();
            int nf = std::max(scene.proj.frameStart, (int)std::lround(Fx(mx)));   // только целые кадры
            float nv = Vy(my);
            int idx = -1;
            for (size_t i = 0; i < ks.size(); i++) if (ks[i].frame == gDragFrame_) idx = (int)i;
            if (idx > 0) nf = std::max(nf, ks[(size_t)idx - 1].frame + 1);
            if (idx >= 0 && (size_t)idx + 1 < ks.size()) nf = std::min(nf, ks[(size_t)idx + 1].frame - 1);
            const bool follow = curFrame() == gDragFrame_ && nf != gDragFrame_;
            graphEditKey(graphChan_, selBone_, gDragFrame_, graphAxis_, true, nv, false, 0, nullptr, nf);
            gDragFrame_ = nf; gSel_ = nf;
            if (follow) { playing_ = false; gotoFrame(nf); }   // курсор стоял на ключе - едет вместе с ним
        } else if (selIdx >= 0) {
            beginEdit();
            const size_t si = gDrag_ == 2 ? (size_t)selIdx : (size_t)selIdx - 1;   // сегмент, который меняем
            if (si + 1 < ks.size()) {
                const GKey &a = ks[si], &b = ks[si + 1];
                float bz[4];
                segBz(a, bz);
                const float hx = clampf((Fx(mx) - a.frame) / std::max(1.f, (float)(b.frame - a.frame)), 0.f, 1.f);
                const float hy = clampf((Vy(my) - a.v[graphAxis_]) / segDv(a, b), -2.f, 3.f);
                if (gDrag_ == 2) { bz[0] = hx; bz[1] = hy; } else { bz[2] = hx; bz[3] = hy; }
                graphEditKey(graphChan_, selBone_, a.frame, 0, false, 0.f, true, 3, bz, a.frame);
            }
        }
        ks = gatherKeys(*o, graphChan_, selBone_);   // кривая перерисовывается в этом же кадре
    }
    if (ui.tapOn(zCv, cv)) {
        int kind, frame;
        HP at;
        pickAt(ui.px(), ui.py(), kind, frame, at);
        if (kind == 1) { gSel_ = frame; if (curFrame() != frame) { playing_ = false; gotoFrame(frame); } }
        else if (kind == 4) gSel_ = -1;
    }
    if (!ui.pointerDown()) editStarted_ = false;
    selIdx = -1;
    for (size_t i = 0; i < ks.size(); i++) if (ks[i].frame == gSel_) selIdx = (int)i;
    // --- рисование ---
    g.pushClip(cv);
    g.rect(cv, Col(0.075f, 0.078f, 0.088f, 1.f), 10 * S);
    auto niceStep = [](float span, int target) {
        float raw = span / std::max(1, target), p = std::pow(10.f, std::floor(std::log10(std::max(1e-6f, raw))));
        float n = raw / p;
        return (n < 1.5f ? 1.f : n < 3.5f ? 2.f : n < 7.5f ? 5.f : 10.f) * p;
    };
    {
        float sx = std::max(1.f, niceStep(gx1_ - gx0_, std::max(3, (int)(cv.w / (60 * S)))));
        const float ly = niceStep(gy1_ - gy0_, std::max(3, (int)(cv.h / (46 * S))));
        float labW = 0;   // ширина колонки подписей значений
        for (float v = std::ceil(gy0_ / ly) * ly; v <= gy1_; v += ly) {
            char b[24]; std::snprintf(b, sizeof b, "%.4g", v);
            labW = std::max(labW, g.textWidth(b, 10 * S));
        }
        const float labX = cv.x + 4 * S + labW + 6 * S;
        for (float f = std::ceil(gx0_ / sx) * sx; f <= gx1_; f += sx) {
            float x = X(f);
            g.line(x, cv.y, x, cv.b(), 1.f * S, Col(1.f, 1.f, 1.f, 0.07f));
            char b[16]; std::snprintf(b, sizeof b, "%d", (int)std::lround(f));
            const float tx = std::max(x + 3 * S, labX), tw = g.textWidth(b, 10 * S);
            if (tx > x + 3 * S && tx + tw + 4 * S > X(f + sx)) continue;   // сдвинутая подпись не должна наехать на следующую
            g.text(b, tx, cv.b() - 4 * S, 10 * S, Col(1.f, 1.f, 1.f, 0.38f));
        }
        float sy = niceStep(gy1_ - gy0_, std::max(3, (int)(cv.h / (46 * S))));
        for (float v = std::ceil(gy0_ / sy) * sy; v <= gy1_; v += sy) {
            float yy = Y(v);
            bool zero = std::fabs(v) < sy * 0.01f;
            g.line(cv.x, yy, cv.r(), yy, (zero ? 1.6f : 1.f) * S, Col(1.f, 1.f, 1.f, zero ? 0.2f : 0.07f));
            char b[24]; std::snprintf(b, sizeof b, "%.4g", v);
            g.text(b, cv.x + 4 * S, yy - 3 * S, 10 * S, Col(1.f, 1.f, 1.f, 0.38f));
        }
    }
    {   // курсор времени
        float x = X(frameF_);
        g.line(x, cv.y, x, cv.b(), 1.6f * S, theme::accent.alpha(0.85f));
    }
    if (ks.empty()) g.textIn(cv, "Нет ключей. Поставьте ключ на таймлайне, кривые появятся здесь.", 12 * S, theme::textDim, 1);
    // кривые: сначала неактивные оси, потом активная поверх
    for (int pass = 0; pass < 2 && !ks.empty(); pass++)
        for (int ax = 0; ax < 3; ax++) {
            if ((ax == graphAxis_) != (pass == 1)) continue;
            Col col(kAxisCol[ax][0], kAxisCol[ax][1], kAxisCol[ax][2], ax == graphAxis_ ? 1.f : 0.55f);
            float lw = (ax == graphAxis_ ? 2.4f : 1.5f) * S;
            int N = std::max(16, (int)(cv.w / (4 * S)));
            float px = cv.x, py = Y(curveAt(ks, ax, gx0_));
            for (int s = 1; s <= N; s++) {
                float x = cv.x + cv.w * s / N;
                float yy = Y(curveAt(ks, ax, Fx(x)));
                g.line(px, py, x, yy, lw, col);
                px = x; py = yy;
            }
        }
    // касательные выбранного ключа
    if (selIdx >= 0) {
        const GKey& sk = ks[(size_t)selIdx];
        float kx = X((float)sk.frame), ky = Y(sk.v[graphAxis_]);
        const Col hc(1.f, 1.f, 1.f, 0.55f);
        auto knob = [&](const HP& p, const Col& c, bool held) {
            g.line(kx, ky, p.x, p.y, 1.4f * S, hc);
            g.circle(p.x, p.y, (held ? 11.f : 8.f) * S, Col(0.f, 0.f, 0.f, 0.5f));
            g.circle(p.x, p.y, (held ? 9.f : 6.5f) * S, c);
            if (ui.record) ui.rects[c.r > 0.8f ? "gr:hOut" : "gr:hIn"] = Rect(p.x - 6 * S, p.y - 6 * S, 12 * S, 12 * S);
        };
        if ((size_t)selIdx + 1 < ks.size() && sk.ease != 2) knob(handlePos((size_t)selIdx, true), theme::orange, gDrag_ == 2);
        if (selIdx > 0 && ks[(size_t)selIdx - 1].ease != 2) knob(handlePos((size_t)selIdx - 1, false), Col(0.55f, 0.85f, 1.f, 1.f), gDrag_ == 3);
    }
    // ключи
    for (const GKey& k : ks) {
        float kx = X((float)k.frame), ky = Y(k.v[graphAxis_]);
        bool sel = k.frame == gSel_;
        float rr = (sel ? 8.f : 6.f) * S;
        Col c = sel ? theme::orange : Col(1.f, 1.f, 1.f, 0.95f);
        g.tri(kx, ky - rr, kx + rr, ky, kx, ky + rr, Col(0.f, 0.f, 0.f, 0.6f));
        g.tri(kx, ky - rr, kx - rr, ky, kx, ky + rr, Col(0.f, 0.f, 0.f, 0.6f));
        if (ui.record) ui.rects["gr:key" + std::to_string(k.frame)] = Rect(kx - 6 * S, ky - 6 * S, 12 * S, 12 * S);
        float r2 = rr - 1.6f * S;
        g.tri(kx, ky - r2, kx + r2, ky, kx, ky + r2, c);
        g.tri(kx, ky - r2, kx - r2, ky, kx, ky + r2, c);
    }
    g.popClip();
    g.stroke(cv, theme::line, 10 * S, 1.f * S);
}

}  // namespace eng
