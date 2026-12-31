// Настройки приложения: темы, масштаб интерфейса, управление видом. Хранятся в settings.cfg в папке данных.
#include <dirent.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <fstream>
#include <sstream>

#include "app.h"
#include "i18n.h"

namespace eng {

static std::string settingsPath(const Platform& p) { return p.dataDir.empty() ? std::string() : p.dataDir + "/settings.cfg"; }

void App::loadSettings() {
    Settings s;
    std::string path = settingsPath(plat);
    std::ifstream f(path);
    std::string line;
    while (path.size() && f && std::getline(f, line)) {
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        double d = std::atof(v.c_str());
        if (k == "theme") s.theme = (int)d;
        else if (k == "uiScale") s.uiScale = (float)d;
        else if (k == "orbitSens") s.orbitSens = (float)d;
        else if (k == "inertia") s.inertia = d != 0;
        else if (k == "invertY") s.invertY = d != 0;
        else if (k == "doubleTapFocus") s.doubleTapFocus = d != 0;
        else if (k == "wallpaper") s.wallpaper = (int)d;
        else if (k == "boneLines2") s.boneLines = d != 0;
        else if (k == "boneStyle") s.boneStyle = (int)d;
        else if (k == "timeline") s.timelineStyle = d != 0 ? 1 : 0;
        else if (k == "shadowCascades") s.shadowCascades = (int)d;
        else if (k == "bgRender") s.bgRender = d != 0;
        else if (k == "lang") s.lang = d >= 1 ? 1 : 0;
        else if (k == "font") s.font = v;
    }
    s.theme = std::max(0, std::min(theme::kCount - 1, s.theme));
    s.wallpaper = std::max(0, std::min(5, s.wallpaper));
    s.boneStyle = std::max(0, std::min(3, s.boneStyle));
    s.shadowCascades = s.shadowCascades <= 1 ? 1 : 3;
    s.uiScale = clampf(s.uiScale, 0.8f, 1.4f);
    s.orbitSens = clampf(s.orbitSens, 0.3f, 3.f);
    settings = s;
    setLang(settings.lang == 1 ? Lang::EN : Lang::RU);
    applyFont();
    theme::apply(settings.theme);
    renderer.setShadowCascades(settings.shadowCascades);
}

void App::saveSettings() const {
    std::string path = settingsPath(plat);
    if (path.empty()) return;
    std::ofstream f(path, std::ios::trunc);
    if (!f) return;
    f << "theme=" << settings.theme << "\nuiScale=" << settings.uiScale << "\norbitSens=" << settings.orbitSens << "\ninertia=" << (settings.inertia ? 1 : 0)
      << "\ninvertY=" << (settings.invertY ? 1 : 0) << "\ndoubleTapFocus=" << (settings.doubleTapFocus ? 1 : 0) << "\nwallpaper=" << settings.wallpaper << "\nboneLines2=" << (settings.boneLines ? 1 : 0) << "\nboneStyle=" << settings.boneStyle << "\ntimeline=" << settings.timelineStyle << "\nshadowCascades=" << settings.shadowCascades << "\nlang=" << settings.lang << "\nfont=" << settings.font << "\nbgRender=" << (settings.bgRender ? 1 : 0) << "\n";
}

// Полноэкранные настройки поверх главного экрана или редактора.
void App::drawSettings() {
    if (!settingsOpen_) return;
    Gfx& g = ui.g;
    float S = ui.S;
    Rect full(0, 0, (float)W_, (float)H_);
    drawWallpaper(full);
    ui.zone(full);

    float cw = std::min((float)W_ - 16 * S, 640 * S);
    float x0 = ((float)W_ - cw) * 0.5f;
    float topH = 56 * S + (home_ ? 0.f : 0.f);
    g.rect(Rect(0, 0, (float)W_, topH), theme::panel, 0);
    g.rect(Rect(0, topH - 1, (float)W_, 1), theme::line, 0);
    if (ui.iconBtn(Rect(x0, 6 * S, 44 * S, 44 * S), Icon::Back, false, nullptr, true)) { settingsOpen_ = false; return; }
    g.text("Настройки", x0 + 56 * S, 34 * S, 20 * S, theme::text);

    Rect view(0, topH, (float)W_, (float)H_ - topH);
    g.rect(Rect(x0 - 4 * S, topH, cw + 8 * S, view.h), theme::bg.alpha(0.86f), 0);
    ScrollState& sc = scrollSettings_;
    form_.x = x0 + 4 * S; form_.w = cw - 8 * S; form_.y = view.y + 8 * S - sc.off;
    float top = view.y - sc.off;
    ui.beginScroll(view, sc, contentSettings_);

    // ---- тема ----
    sectionLabel("Язык / Language");
    {
        int cur = settings.lang == 1 ? 1 : 0;
        int k = ui.segmented(row(40), {"Русский", "English"}, cur);
        if (k >= 0 && k != cur) { settings.lang = k; setLang(k == 1 ? Lang::EN : Lang::RU); saveSettings(); }
    }

    sectionLabel("Шрифт");
    {
        if (fontsDirty_) refreshFonts();
        auto fontRow = [&](const std::string& title, const std::string& sub, bool sel, const std::string& file, bool deletable) {
            Rect r = row(46);
            uint32_t id = ui.zone(r);
            if (ui.record) ui.rects.emplace(file.empty() ? "font:builtin" : "font:" + file, r);
            g.rect(r, sel ? theme::accent.alpha(0.16f) : theme::widget, 12 * S);
            g.stroke(r, sel ? theme::accent : theme::line, 12 * S, (sel ? 2.f : 1.f) * S);
            float rx = r.r() - (deletable ? 84 * S : 12 * S);
            g.text(g.fit(title, 14 * S, rx - r.x - 40 * S), r.x + 14 * S, r.y + 19 * S, 14 * S, theme::text);
            g.text(g.fit(sub, 10.5f * S, rx - r.x - 40 * S), r.x + 14 * S, r.y + 36 * S, 10.5f * S, theme::textDim);
            if (sel) g.icon(Icon::Check, Rect(rx - 26 * S, r.cy() - 9 * S, 18 * S, 18 * S), theme::accent);
            Rect del(r.r() - 76 * S, r.y + 7 * S, 68 * S, r.h - 14 * S);
            uint32_t did = deletable ? ui.zone(del) : 0;
            if (deletable) {
                g.rect(del, theme::danger.alpha(0.18f), 10 * S);
                g.textIn(del, "Удалить", 11.5f * S, theme::danger, 1);
                if (ui.tapOn(did, del)) {
                    confirm("Удалить шрифт?", title, [this, file]() {
                        std::remove((fontsDir() + "/" + file).c_str());
                        if (settings.font == file) { settings.font.clear(); applyFont(); saveSettings(); }
                        fontsDirty_ = true;
                    }, "Удалить");
                    return;
                }
            }
            if (ui.tapOn(id, r) && !sel) {
                std::string prev = settings.font;
                settings.font = file;
                std::string err;
                if (applyFont(&err)) { saveSettings(); }
                else { settings.font = prev; applyFont(); toast("Не удалось включить шрифт: " + err); }
            }
        };
        fontRow("Inter (встроенный)", "кириллица · латиница · цифры · ° < >", settings.font.empty(), "", false);
        for (const FontEntry& fe : fonts_) {
            std::string sub = std::string(fe.cyr ? "кириллица" : "нет кириллицы") + " · латиница · цифры" + (fe.sym ? " · ° < >" : " · нет ° < >");
            fontRow(fe.name, sub, settings.font == fe.file, fe.file, true);
        }
        Rect ab = row(44);
        if (ui.button(ab, "Добавить шрифт (.ttf / .otf)…", 1, 13)) {
            if (!plat.pickMedia) toast("Выбор файла недоступен на этом устройстве");
            else { jobPurpose_ = 7; jobTarget_ = -1; plat.pickMedia(7); }
        }
        Rect hint = row(74);
        ui.label(hint, "Выберите файл шрифта: он превратится в пакет и сразу включится, перезапуск не нужен. Нужны кириллица, латиница, цифры и знаки ° < >. Если в шрифте нет русских букв, вместо них будет «?». Пакеты лежат в папке fonts приложения.", 11, theme::textDim, 0);
    }

    sectionLabel("Тема оформления");
    {
        Rect r = row(86);
        for (int i = 0; i < theme::kCount; i++) {
            Rect c = cell(r, i, theme::kCount, 8);
            bool sel = settings.theme == i;
            // превью: рисуем цвета темы, не меняя текущую
            theme::apply(i);
            Col pbg = theme::bg, ppanel = theme::panel, pwid = theme::widget, pacc = theme::accent, pacc2 = theme::accentEnd, ptext = theme::text, pdim = theme::textDim,
                pline = theme::line, ptop = theme::homeTop, pa2 = theme::accent2;
            theme::apply(settings.theme);
            uint32_t id = ui.zone(c);
            g.rectGrad(c, ptop, pbg, 10 * S);
            g.rect(Rect(c.x + 8 * S, c.y + 8 * S, c.w - 16 * S, 14 * S), ppanel, 4 * S);
            g.rect(Rect(c.x + 8 * S, c.y + 28 * S, (c.w - 16 * S) * 0.55f, 10 * S), pwid, 4 * S);
            if (i == 2) g.rectGrad(Rect(c.x + 8 * S, c.y + 44 * S, c.w - 16 * S, 14 * S), pacc, pacc2, 5 * S);
            else g.rect(Rect(c.x + 8 * S, c.y + 44 * S, c.w - 16 * S, 14 * S), pacc, 5 * S);
            g.circle(c.r() - 14 * S, c.y + 33 * S, 4 * S, pa2);
            g.textIn(Rect(c.x, c.b() - 24 * S, c.w, 22 * S), theme::name(i), 13 * S, ptext, 1);
            (void)pdim;
            g.stroke(c, sel ? theme::accent : pline, 10 * S, (sel ? 2.5f : 1.f) * S);
            if (ui.tapOn(id, c) && !sel) {
                settings.theme = i;
                theme::apply(i);
                saveSettings();
            }
        }
    }

    // ---- обои ----
    sectionLabel("Обои главного экрана");
    {
        static const char* wn[6] = {"Как тема", "Призмы", "Звёзды", "Закат", "Сетка", "Простой"};
        for (int rw = 0; rw < 2; rw++) {
            Rect r = row(70);
            for (int c3 = 0; c3 < 3; c3++) {
                int i = rw * 3 + c3;
                Rect c = cell(r, c3, 3, 8);
                bool sel = settings.wallpaper == i;
                uint32_t id = ui.zone(c);
                drawWallpaper(c, i);
                g.rect(Rect(c.x, c.b() - 22 * S, c.w, 22 * S), Col(0, 0, 0, 0.45f), 0);
                g.textIn(Rect(c.x, c.b() - 22 * S, c.w, 22 * S), wn[i], 12.5f * S, Col(1, 1, 1, 1), 1);
                g.stroke(c, sel ? theme::accent : theme::line, 8 * S, (sel ? 2.5f : 1.f) * S);
                if (ui.tapOn(id, c) && !sel) { settings.wallpaper = i; saveSettings(); }
            }
            space(6);
        }
    }

    // ---- интерфейс ----
    sectionLabel("Интерфейс");
    {
        float v = settings.uiScale * 100.f;
        Rect r = row(40);
        auto ap = [this](float nv) { settings.uiScale = clampf(nv / 100.f, 0.8f, 1.4f); saveSettings(); };
        if (slide(r, "Размер элементов, %", v, 80, 140, "%.0f", 0.5f, ap)) ap(v);
        Rect hint = row(30);
        ui.label(hint, "Если кнопки мелкие или крупные для вашего экрана, измените размер.", 11, theme::textDim, 0);
    }

    // ---- управление видом ----
    sectionLabel("Стиль таймлайна");
    {
        Rect seg = row(40);
        if (ui.record) ui.rects.emplace("set:timeline", seg);
        const int k = ui.segmented(seg, {"Prisma3D", "Blender"}, settings.timelineStyle);
        if (k >= 0 && k != settings.timelineStyle) { settings.timelineStyle = k; saveSettings(); }
    }

    sectionLabel("Камера в окне (вид)");
    {
        float v = settings.orbitSens;
        Rect r = row(40);
        auto ap = [this](float nv) { settings.orbitSens = clampf(nv, 0.3f, 3.f); saveSettings(); };
        if (slide(r, "Чувствительность вращения", v, 0.3f, 3.f, "%.2f", 0.01f, ap)) ap(v);
        bool in = settings.inertia;
        if (ui.toggle(row(40), "Плавная инерция после броска", in)) { settings.inertia = in; saveSettings(); }
        bool iy = settings.invertY;
        if (ui.toggle(row(40), "Инвертировать наклон", iy)) { settings.invertY = iy; saveSettings(); }
        bool dt = settings.doubleTapFocus;
        if (ui.toggle(row(40), "Двойной тап: показать выбранное", dt)) { settings.doubleTapFocus = dt; saveSettings(); }
        Rect hint = row(60);
        ui.label(hint, "Кнопка с глазом показывает выбранный объект, кнопка со слоями открывает виды: спереди, сзади, слева, справа, сверху.", 11, theme::textDim, 0);
    }

    sectionLabel("Скелет в окне");
    {
        bool bl = settings.boneLines;
        if (ui.toggle(row(40), "Показывать линии костей", bl)) { settings.boneLines = bl; saveSettings(); }
        Rect hint = row(44);
        ui.label(hint, "Выключено: видны только точки суставов, они не закрывают модель. У выбранной кости линия к родителю есть всегда.", 11, theme::textDim, 0);
    }

    sectionLabel("Качество теней");
    {
        int cur = settings.shadowCascades <= 1 ? 0 : 1;
        int k = ui.segmented(row(40), {"Быстро (1 карта)", "Высокое (3 каскада)"}, cur);
        if (k >= 0 && k != cur) { settings.shadowCascades = k == 0 ? 1 : 3; renderer.setShadowCascades(settings.shadowCascades); saveSettings(); }
        Rect hint = row(44);
        ui.label(hint, "Высокое: тени в нескольких слоях с картой 2048×2048 на каждый, вблизи резкие, вдали мягкие. На слабом телефоне выберите «Быстро».", 11, theme::textDim, 0);
    }

    sectionLabel("Папка экспорта");
    {
        std::string cur = plat.exportDirName ? plat.exportDirName() : std::string();
        Rect r0 = row(34);
        ui.label(r0, cur.empty() ? "Сейчас: Загрузки/PrismLab (по умолчанию); картинки в Pictures/PrismLab" : "Сейчас: " + cur, 12.5f, theme::text, 0);
        Rect r = row(44);
        if (ui.button(cell(r, 0, 2), "Выбрать папку", 1)) {
            if (plat.pickExportDir) plat.pickExportDir(); else toast("Выбор папки недоступен на этом устройстве");
        }
        if (ui.button(cell(r, 1, 2), "По умолчанию", 0)) {
            if (plat.resetExportDir) plat.resetExportDir();
            toast("Папка экспорта: по умолчанию");
        }
        Rect hint = row(44);
        ui.label(hint, "Картинки PNG, видео MP4 и модели GLB сохраняются в выбранную папку. Если папка недоступна, файл попадёт в стандартное место.", 11, theme::textDim, 0);
    }

    sectionLabel("Сброс");
    {
        Rect r = row(44);
        if (ui.button(r, "Сбросить настройки по умолчанию", 2)) {
            confirm("Сбросить настройки?", "Тема, обои, размер элементов, камера и скелет вернутся к значениям по умолчанию. Проекты не затрагиваются.", [this]() { resetSettings(); toast("Настройки сброшены"); }, "Сбросить");
        }
    }

    sectionLabel("О приложении");
    {
        Rect v = row(30);
        ui.label(v, "Версия " + (plat.appVersion.empty() ? std::string("разработка") : plat.appVersion), 14, theme::text, 0);
        Rect hint = row(60);
        ui.label(hint, "PrismLab: сцены и анимация на телефоне. Настройки хранятся на устройстве и не требуют сети.", 12, theme::textDim, 0);
    }
    contentSettings_ = form_.y - top + 24 * S;
    ui.endScroll();
}


bool App::applyFont(std::string* err) {
    if (!settings.font.empty() && settings.font.find('/') == std::string::npos && loadFontPack(fontsDir() + "/" + settings.font, err)) return true;
    bool bad = !settings.font.empty();
    settings.font.clear();
    useBuiltinFont();
    return !bad;
}

void App::refreshFonts() {
    fontsDirty_ = false;
    fonts_.clear();
    std::string dir = fontsDir();
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d)) {
            std::string n = e->d_name;
            if (n.size() < 7 || n.compare(n.size() - 6, 6, ".pfont") != 0) continue;
            FontInfo fi;
            if (!fontPackInfo(dir + "/" + n, fi) || !fi.ok()) continue;
            FontEntry fe;
            fe.file = n; fe.name = fi.name; fe.cyr = fi.cyrillic; fe.sym = fi.symbols;
            fonts_.push_back(fe);
        }
        closedir(d);
    }
    std::sort(fonts_.begin(), fonts_.end(), [](const FontEntry& a, const FontEntry& b) { return a.name < b.name; });
}

void App::resetSettings() {
    int keepLang = settings.lang;  // язык не сбрасываем: иначе англоязычный пользователь внезапно получит русский
    settings = Settings();
    settings.lang = keepLang;
    applyFont();
    theme::apply(settings.theme);
    renderer.setShadowCascades(settings.shadowCascades);
    if (plat.resetExportDir) plat.resetExportDir();
    saveSettings();
}

// Обои: рисуются в заданном прямоугольнике (в списке выбора - маленькие превью).
void App::drawWallpaper(const Rect& r, int style) {
    Gfx& g = ui.g;
    if (style < 0) style = settings.wallpaper;
    bool dark = (theme::bg.r + theme::bg.g + theme::bg.b) < 1.5f;
    float t = (float)now_;
    float u = std::min(r.w, r.h);
    auto hs = [](int i) {
        uint32_t x = (uint32_t)i * 2654435761u + 12345u;
        x ^= x >> 15; x *= 2246822519u; x ^= x >> 13; x *= 3266489917u; x ^= x >> 16;
        return (float)(x & 0xffff) / 65535.f;
    };
    g.pushClip(r);
    if (style == 5) {
        g.rect(r, theme::bg, 0);
    } else if (style == 0) {
        g.rectGrad(r, theme::homeTop, theme::bg, 0);
    } else if (style == 1) {  // призмы
        g.rectGrad(r, theme::homeTop, theme::bg, 0);
        for (int i = 0; i < 11; i++) {
            float sz = u * (0.07f + 0.13f * hs(i + 100));
            float sp = 0.012f + 0.02f * hs(i + 200);
            float cx = r.x + hs(i) * r.w;
            float cy = r.y + std::fmod(hs(i + 50) + t * sp, 1.f) * (r.h + sz * 2) - sz;
            float a = t * (0.15f + 0.2f * hs(i + 300)) * (i & 1 ? 1.f : -1.f) + hs(i + 400) * 6.28f;
            float x0 = cx + std::cos(a) * sz, y0 = cy + std::sin(a) * sz;
            float x1 = cx + std::cos(a + 2.094f) * sz, y1 = cy + std::sin(a + 2.094f) * sz;
            float x2 = cx + std::cos(a + 4.189f) * sz, y2 = cy + std::sin(a + 4.189f) * sz;
            Col c = (i % 3 == 0 ? theme::accent2 : theme::accent).alpha(dark ? 0.16f : 0.14f);
            g.tri(x0, y0, x1, y1, x2, y2, c);
            g.tri(x0, y0, x1, y1, cx, cy, c.alpha(1.6f));
        }
    } else if (style == 2) {  // звёзды
        Col top = dark ? Col(0.01f, 0.01f, 0.06f) : Col(0.72f, 0.82f, 0.95f);
        Col bot = dark ? theme::bg.mix(Col(0.05f, 0.03f, 0.14f), 0.7f) : Col(0.93f, 0.95f, 1.f);
        g.rectGrad(r, top, bot, 0);
        for (int i = 0; i < 110; i++) {
            float x = r.x + hs(i) * r.w, y = r.y + hs(i + 500) * r.h;
            float sz = (0.5f + 1.4f * hs(i + 900)) * std::max(0.6f, u / 400.f);
            float tw = 0.55f + 0.45f * std::sin(t * (0.6f + 2.f * hs(i + 700)) + hs(i + 800) * 6.28f);
            g.circle(x, y, sz, (dark ? Col(1, 1, 1, 1) : Col(0.2f, 0.3f, 0.6f, 1)).alpha(tw * 0.9f));
        }
    } else if (style == 3) {  // закат
        Col a = dark ? Col(0.10f, 0.06f, 0.26f) : Col(0.55f, 0.6f, 0.9f);
        Col b = Col(0.95f, 0.42f, 0.35f);
        Col c = dark ? Col(0.04f, 0.02f, 0.08f) : Col(0.3f, 0.2f, 0.4f);
        float hz = r.y + r.h * 0.62f;
        g.rectGrad(Rect(r.x, r.y, r.w, hz - r.y), a, b, 0);
        g.rectGrad(Rect(r.x, hz, r.w, r.b() - hz), c.mix(b, 0.25f), c, 0);
        float sr = u * 0.16f;
        g.circle(r.cx(), hz - sr * 0.15f, sr, Col(1.f, 0.78f, 0.45f, 0.85f));
        g.rect(Rect(r.x, hz, r.w, std::max(1.f, u * 0.004f)), Col(1.f, 0.7f, 0.5f, 0.6f), 0);
    } else if (style == 4) {  // сетка
        g.rectGrad(r, theme::homeTop, theme::bg, 0);
        float hz = r.y + r.h * 0.5f;
        Col lc = theme::accent2.alpha(dark ? 0.35f : 0.3f);
        float lw = std::max(1.f, u / 300.f);
        for (int k = -10; k <= 10; k++) g.line(r.cx() + k * u * 0.03f, hz, r.cx() + k * r.w * 0.16f, r.b(), lw, lc);
        float ph = std::fmod(t * 0.15f, 1.f);
        for (int i = 0; i < 9; i++) {
            float q = (i + ph) / 9.f;
            float y = hz + (r.b() - hz) * q * q;
            g.line(r.x, y, r.r(), y, lw, lc.alpha(0.4f + q * 0.8f));
        }
        g.rect(Rect(r.x, hz, r.w, std::max(1.f, u * 0.004f)), theme::accent.alpha(0.6f), 0);
    }
    g.popClip();
}

}  // namespace eng
