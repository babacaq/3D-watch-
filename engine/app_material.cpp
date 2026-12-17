// Режим «Материал»: вместо ползунков на пол-экрана - две полосы внизу.
// Сверху «+» и карточки-шары (готовые материалы), снизу ряд: назад, Цвет, Текстура, Отражение, Прозрачность, Нормаль.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "app.h"

namespace eng {

namespace {

struct Preset {
    const char* name;
    float r, g, b, metal, rough, emis;
    bool glass;
    bool original;
};

const Preset kPresets[] = {
    {"Исходный", 0.78f, 0.78f, 0.80f, 0.f, 0.5f, 0.f, false, true},
    {"Пластик", 0.85f, 0.18f, 0.16f, 0.f, 0.42f, 0.f, false, false},
    {"Матовый", 0.92f, 0.92f, 0.90f, 0.f, 0.85f, 0.f, false, false},
    {"Металл", 0.80f, 0.81f, 0.84f, 1.f, 0.22f, 0.f, false, false},
    {"Золото", 1.00f, 0.77f, 0.34f, 1.f, 0.28f, 0.f, false, false},
    {"Резина", 0.12f, 0.12f, 0.13f, 0.f, 0.92f, 0.f, false, false},
    {"Стекло", 0.85f, 0.95f, 1.00f, 0.f, 0.05f, 0.f, true, false},
    {"Свечение", 0.30f, 0.90f, 1.00f, 0.f, 0.5f, 3.f, false, false},
};
constexpr int kPresetCount = (int)(sizeof(kPresets) / sizeof(kPresets[0]));

void hsv2rgb(float h, float s, float v, float out[3]) {
    h = h - std::floor(h);
    float c = v * s, x = c * (1.f - std::fabs(std::fmod(h * 6.f, 2.f) - 1.f)), m = v - c;
    float r = 0, g = 0, b = 0;
    int k = (int)(h * 6.f) % 6;
    switch (k) {
        case 0: r = c; g = x; break;
        case 1: r = x; g = c; break;
        case 2: g = c; b = x; break;
        case 3: g = x; b = c; break;
        case 4: r = x; b = c; break;
        default: r = c; b = x; break;
    }
    out[0] = r + m; out[1] = g + m; out[2] = b + m;
}

void rgb2hsv(const float c[3], float& h, float& s, float& v) {
    float mx = std::max(c[0], std::max(c[1], c[2])), mn = std::min(c[0], std::min(c[1], c[2])), d = mx - mn;
    v = mx;
    s = mx > 1e-5f ? d / mx : 0.f;
    if (d < 1e-5f) { h = 0.f; return; }
    if (mx == c[0]) h = std::fmod((c[1] - c[2]) / d, 6.f);
    else if (mx == c[1]) h = (c[2] - c[0]) / d + 2.f;
    else h = (c[0] - c[1]) / d + 4.f;
    h /= 6.f;
    if (h < 0) h += 1.f;
}

// Какой из готовых материалов сейчас выбран (-1 - свой)
int currentPreset(const Object& o) {
    if (o.glass) return 6;
    if (!o.matOverride) return 0;
    for (int i = 1; i < kPresetCount; i++) {
        const Preset& p = kPresets[i];
        if (p.glass) continue;
        if (std::fabs(o.color[0] - p.r) < 0.02f && std::fabs(o.color[1] - p.g) < 0.02f && std::fabs(o.color[2] - p.b) < 0.02f &&
            std::fabs(o.metallic - p.metal) < 0.02f && std::fabs(o.roughness - p.rough) < 0.02f && std::fabs(o.emission - p.emis) < 0.05f)
            return i;
    }
    return -1;
}

}  // namespace

// Шар-превью: основа цвета материала, затемнённый низ и блик; у металла блик резче, у стекла только контур.
static void drawBall(Gfx& g, float cx, float cy, float rad, float cr, float cg, float cb, float metal, float rough, bool glass, float emis) {
    if (glass) {
        g.circle(cx, cy, rad, Col(cr, cg, cb, 0.28f));
        g.stroke(Rect(cx - rad, cy - rad, rad * 2, rad * 2), Col(cr, cg, cb, 0.9f), rad, 1.6f);
        g.circle(cx - rad * 0.32f, cy - rad * 0.38f, rad * 0.22f, Col(1, 1, 1, 0.8f));
        return;
    }
    float k = 1.f - 0.45f * metal;  // металл темнее в диффузе
    g.circle(cx, cy, rad, Col(cr * k * 0.45f, cg * k * 0.45f, cb * k * 0.45f, 1.f));
    g.circle(cx - rad * 0.08f, cy - rad * 0.1f, rad * 0.88f, Col(cr * k * 0.8f, cg * k * 0.8f, cb * k * 0.8f, 1.f));
    g.circle(cx - rad * 0.16f, cy - rad * 0.2f, rad * 0.6f, Col(std::min(1.f, cr * k + 0.1f), std::min(1.f, cg * k + 0.1f), std::min(1.f, cb * k + 0.1f), 1.f));
    float hl = 0.25f + 0.55f * (1.f - rough);
    g.circle(cx - rad * 0.35f, cy - rad * 0.4f, rad * (0.12f + 0.16f * rough), Col(1, 1, 1, hl));
    if (emis > 0.1f) g.stroke(Rect(cx - rad - 1, cy - rad - 1, rad * 2 + 2, rad * 2 + 2), Col(cr, cg, cb, 0.8f), rad, 2.f);
}

void App::drawMaterialStrip() {
    Object* o = scene.find(scene.selected);
    if (!o || o->type != ObjType::Model) return;
    Gfx& g = ui.g;
    float S = ui.S;
    float cardH = 92 * S;
    float x0 = 6 * S, w = (land_ ? rVP_.w : (float)W_) - 12 * S;
    Rect strip(x0, rTL_.y - cardH - 6 * S, w, cardH);
    if (land_) strip.y = std::min(strip.y, rTab_.y - cardH - 6 * S);
    g.rect(strip, theme::popup, 18 * S);
    g.stroke(strip, theme::line, 18 * S, 1.f * S);
    ui.zone(strip);
    if (ui.record) ui.rects.emplace("mat:strip", strip);

    float cw = 72 * S;
    int n = kPresetCount + 1;  // «+» и готовые
    float total = n * cw + 12 * S;
    ui.beginScroll(strip, scrollMat_, total, true);
    int cur = currentPreset(*o);
    std::function<void()> fire;
    for (int i = 0; i < n; i++) {
        Rect r(strip.x + 6 * S + i * cw - scrollMat_.off, strip.y + 4 * S, cw, strip.h - 8 * S);
        if (r.r() < strip.x || r.x > strip.r()) continue;
        Rect ballR(r.cx() - 24 * S, r.y + 6 * S, 48 * S, 48 * S);
        if (i == 0) {
            if (ui.record) ui.rects.emplace("mat:plus", r);
            g.rect(ballR, theme::widget, 24 * S);
            g.stroke(ballR, theme::line, 24 * S, 1.2f * S);
            g.icon(Icon::Plus, Rect(ballR.cx() - 11 * S, ballR.cy() - 11 * S, 22 * S, 22 * S), theme::text);
            g.textIn(Rect(r.x, r.y + 58 * S, r.w, 18 * S), "Новый", 11.f * S, theme::textDim, 1);
            uint32_t zid = ui.zone(r);
            if (ui.tapOn(zid, r)) fire = [this, o]() {
                beginEdit();
                if (!o->matOverride) { o->matOverride = true; o->glass = false; o->castShadow = true; }
                rgb2hsv(o->color, matHue_, matSat_, matVal_);
                matPop_ = 1;
            };
            continue;
        }
        const Preset& p = kPresets[i - 1];
        if (ui.record) ui.rects.emplace(std::string("mat:") + p.name, r);
        bool sel = cur == i - 1;
        if (sel) g.rect(r.inset(1 * S), theme::accent.alpha(0.16f), 14 * S);
        drawBall(g, ballR.cx(), ballR.cy(), 24 * S, p.r, p.g, p.b, p.metal, p.rough, p.glass, p.emis);
        if (sel) {
            g.stroke(ballR.inset(-2 * S), theme::accent, 26 * S, 2.f * S);
            Rect ck(ballR.r() - 14 * S, ballR.y - 2 * S, 17 * S, 17 * S);
            g.circle(ck.cx(), ck.cy(), 8.5f * S, theme::accent);
            g.icon(Icon::Check, ck.inset(3 * S), Col(1, 1, 1, 1));
        }
        g.textIn(Rect(r.x, r.y + 58 * S, r.w, 18 * S), g.fit(p.name, 11.f * S, r.w - 4 * S), 11.f * S, sel ? theme::text : theme::textDim, 1);
        uint32_t zid = ui.zone(r);
        if (ui.tapOn(zid, r)) {
            int pi = i - 1;
            fire = [this, o, pi]() {
                const Preset& q = kPresets[pi];
                beginEdit();
                if (q.original) { o->matOverride = false; o->glass = false; o->castShadow = true; }
                else {
                    o->matOverride = true;
                    o->color[0] = q.r; o->color[1] = q.g; o->color[2] = q.b;
                    o->metallic = q.metal; o->roughness = q.rough; o->emission = q.emis;
                    if (q.glass) { o->glass = true; o->castShadow = false; o->glassAlpha = 0.16f; }
                    else { o->glass = false; o->castShadow = true; }
                }
                matPop_ = 0;
            };
        }
    }
    ui.endScroll();
    if (fire) fire();
}

// Одна кнопка нижнего ряда с числом, которое меняется проведением пальца вбок. Возвращает true при касании.
static bool swipeCell(Gfx& g, UI& ui, const Rect& r, const char* label, const std::string& value, bool active, float& deltaDp) {
    float S = ui.S;
    deltaDp = 0.f;
    uint32_t zid = ui.zone(r);
    bool swipe = false;
    if (!ui.blocked && ui.pointerDown() && ui.pressedId(zid) && ui.moved() && ui.axis() == 1) {
        ui.takeOwner(zid);
        swipe = ui.owner() == zid;
    }
    if (swipe) deltaDp = ui.dragDx() / S;
    if (active || swipe) g.rect(r.inset(2 * S), theme::accent.alpha(swipe ? 0.28f : 0.16f), 12 * S);
    g.textIn(Rect(r.x, r.y + r.h * 0.08f, r.w, r.h * 0.46f), value, 17 * S, swipe ? theme::accent2 : theme::text, 1);
    float ls = 10.5f * S;
    while (ls > 8.f * S && g.textWidth(label, ls) > r.w - 2 * S) ls -= 0.5f * S;
    g.textIn(Rect(r.x, r.y + r.h * 0.62f, r.w, r.h * 0.3f), g.fit(label, ls, r.w - 2 * S), ls, theme::textDim, 1);
    return !swipe && ui.tapOn(zid, r);
}

void App::drawMaterialBar(const Rect& view) {
    Object* o = scene.find(scene.selected);
    if (!o) return;
    Gfx& g = ui.g;
    float S = ui.S;
    float cw = view.w / 5.f;
    auto cell = [&](int i) { return Rect(view.x + i * cw, view.y + 2 * S, cw, view.h - 4 * S); };
    for (int i = 0; i < 5; i++) {
        static const char* names[] = {"Цвет", "Текстура", "Отражение", "Прозрачность", "Нормаль"};
        if (ui.record) ui.rects.emplace(std::string("matbar:") + names[i], cell(i));
    }
    float d = 0.f;
    // 1. Цвет: круг текущего цвета, касание открывает выбор
    {
        Rect r = cell(0);
        uint32_t zid = ui.zone(r);
        if (matPop_ == 1) g.rect(r.inset(2 * S), theme::accent.alpha(0.16f), 12 * S);
        Rect dot(r.cx() - 11 * S, r.y + r.h * 0.12f, 22 * S, 22 * S);
        g.circle(dot.cx(), dot.cy(), 11 * S, Col(o->color[0], o->color[1], o->color[2], 1.f));
        g.stroke(dot, theme::line, 11 * S, 1.2f * S);
        g.textIn(Rect(r.x, r.y + r.h * 0.62f, r.w, r.h * 0.3f), "Цвет", 10.5f * S, theme::textDim, 1);
        if (ui.tapOn(zid, r)) {
            if (matPop_ == 1) matPop_ = 0;
            else {
                if (!o->matOverride) { beginEdit(); o->matOverride = true; o->glass = false; o->castShadow = true; }
                rgb2hsv(o->color, matHue_, matSat_, matVal_);
                matPop_ = 1;
            }
        }
    }
    // 2. Текстура: миниатюра (значок картинки и число слотов); касание открывает полный раздел с загрузкой и ключами
    {
        Rect r = cell(1);
        uint32_t zid = ui.zone(r);
        Rect th(r.cx() - 12 * S, r.y + r.h * 0.1f, 24 * S, 24 * S);
        g.rect(th, theme::widget, 6 * S);
        g.stroke(th, theme::line, 6 * S, 1.2f * S);
        g.icon(Icon::Image, th.inset(4 * S), theme::textDim);
        if (!o->texSlots.empty()) {
            char nb[8];
            std::snprintf(nb, sizeof nb, "%d", (int)o->texSlots.size());
            g.circle(th.r(), th.y, 7 * S, theme::accent);
            g.textIn(Rect(th.r() - 7 * S, th.y - 7 * S, 14 * S, 14 * S), nb, 9.f * S, Col(1, 1, 1, 1), 1);
        }
        g.textIn(Rect(r.x, r.y + r.h * 0.62f, r.w, r.h * 0.3f), "Текстура", 10.5f * S, theme::textDim, 1);
        if (ui.tapOn(zid, r)) { matStrip_ = false; matPop_ = 0; goTo(Tab::Object, "Материал"); }
    }
    char nb[24];
    // 3. Отражение = металличность, 0..100
    {
        std::snprintf(nb, sizeof nb, "%d", (int)std::lround(o->matOverride ? o->metallic * 100.f : 0.f));
        bool tap = swipeCell(g, ui, cell(2), "Отражение", nb, false, d);
        if (d != 0.f) {
            beginEdit();
            if (!o->matOverride) { o->matOverride = true; o->color[0] = o->color[1] = o->color[2] = 1.f; o->glass = false; o->castShadow = true; }
            o->metallic = clampf(o->metallic + d * 0.006f, 0.f, 1.f);
        }
        if (tap) editNumber("Отражение, 0-100", std::round(o->matOverride ? o->metallic * 100.f : 0.f), [this, id = o->id](float v) {
            Object* q = scene.find(id);
            if (!q) return;
            beginEdit();
            if (!q->matOverride) { q->matOverride = true; q->color[0] = q->color[1] = q->color[2] = 1.f; q->glass = false; q->castShadow = true; }
            q->metallic = clampf(v / 100.f, 0.f, 1.f);
        });
    }
    // 4. Прозрачность 0..100 (0 - непрозрачный; больше 0 включает стекло)
    {
        float t = o->glass ? clampf(100.f * (1.f - o->glassAlpha / 0.8f), 0.f, 100.f) : 0.f;
        std::snprintf(nb, sizeof nb, "%d", (int)std::lround(t));
        bool tap = swipeCell(g, ui, cell(3), "Прозрачность", nb, false, d);
        auto setT = [](Object& q, float nt) {
            nt = clampf(nt, 0.f, 100.f);
            if (nt <= 0.5f) { if (q.glass) { q.glass = false; q.castShadow = true; } return; }
            if (!q.glass) { q.glass = true; q.matOverride = true; q.castShadow = false; q.roughness = std::min(q.roughness, 0.05f); }
            q.glassAlpha = 0.8f * (1.f - nt / 100.f);
        };
        if (d != 0.f) { beginEdit(); setT(*o, t + d * 0.45f); }
        if (tap) editNumber("Прозрачность, 0-100", std::round(t), [this, id = o->id, setT](float v) {
            Object* q = scene.find(id);
            if (!q) return;
            beginEdit();
            setT(*q, v);
        });
    }
    // 5. Нормаль: сила карты нормалей, 0..200 %
    {
        std::snprintf(nb, sizeof nb, "%d", (int)std::lround(o->normalMul * 100.f));
        bool tap = swipeCell(g, ui, cell(4), "Нормаль", nb, false, d);
        if (d != 0.f) { beginEdit(); o->normalMul = clampf(o->normalMul + d * 0.01f, 0.f, 2.f); }
        if (tap) editNumber("Сила нормалей, % (100 - как в файле)", std::round(o->normalMul * 100.f), [this, id = o->id](float v) {
            Object* q = scene.find(id);
            if (!q) return;
            beginEdit();
            q->normalMul = clampf(v / 100.f, 0.f, 2.f);
        });
    }

    // окно выбора цвета: оттенок, насыщенность, яркость
    if (matPop_ == 1) {
        float pw = std::min(rVP_.w - 12 * S, 330.f * S), ph = 140 * S;
        float py = (matStrip_ ? rTL_.y - 92 * S - 6 * S : rTab_.y) - ph - 6 * S;
        Rect pop(land_ ? rVP_.cx() - pw * 0.5f : (W_ - pw) * 0.5f, py - 6 * S, pw, ph);
        g.rect(pop, theme::popup, 18 * S);
        g.stroke(pop, theme::line, 18 * S, 1.f * S);
        ui.zone(pop);
        if (ui.record) ui.rects.emplace("mat:colorpop", pop);
        struct Bar { const char* name; float* v; int mode; };
        Bar bars[3] = {{"Оттенок", &matHue_, 0}, {"Насыщ.", &matSat_, 1}, {"Яркость", &matVal_, 2}};
        bool changed = false;
        for (int b = 0; b < 3; b++) {
            Rect row(pop.x + 12 * S, pop.y + 10 * S + b * 42 * S, pop.w - 24 * S, 38 * S);
            g.textIn(Rect(row.x, row.y, 58 * S, row.h), bars[b].name, 11.f * S, theme::textDim, 0);
            Rect bar(row.x + 62 * S, row.y + 8 * S, row.w - 62 * S, row.h - 16 * S);
            const int segs = 24;
            for (int k = 0; k < segs; k++) {
                float t = (k + 0.5f) / segs, c3[3];
                if (b == 0) hsv2rgb(t, 1.f, 1.f, c3);
                else if (b == 1) hsv2rgb(matHue_, t, std::max(0.35f, matVal_), c3);
                else hsv2rgb(matHue_, matSat_, t, c3);
                Rect sg(bar.x + bar.w * k / segs, bar.y, bar.w / segs + 1.f, bar.h);
                g.rect(sg, Col(c3[0], c3[1], c3[2], 1.f), k == 0 || k == segs - 1 ? 6 * S : 0.f);
            }
            uint32_t zid = ui.zone(row);
            if (!ui.blocked && ui.pointerDown() && ui.pressedId(zid)) {
                ui.takeOwner(zid);
                if (ui.owner() == zid) {
                    *bars[b].v = clampf((ui.px() - bar.x) / bar.w, 0.f, 1.f);
                    changed = true;
                }
            }
            float kx = bar.x + bar.w * clampf(*bars[b].v, 0.f, 1.f);
            g.circle(kx, bar.cy(), 9 * S, Col(1, 1, 1, 1));
            g.stroke(Rect(kx - 9 * S, bar.cy() - 9 * S, 18 * S, 18 * S), theme::line, 9 * S, 1.5f * S);
        }
        if (changed) {
            beginEdit();
            float c3[3];
            hsv2rgb(matHue_, matSat_, matVal_, c3);
            o->color[0] = c3[0]; o->color[1] = c3[1]; o->color[2] = c3[2];
            o->matOverride = true;
            if (o->glass) {} else o->castShadow = true;
        }
    }
}

}  // namespace eng
