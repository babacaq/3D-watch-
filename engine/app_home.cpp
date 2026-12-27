// Стартовый экран PrismLab: список проектов с превью, создание, переименование, копия, удаление.
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>

#include "app.h"
#include "log.h"

namespace eng {

static bool readAll(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), {});
    return true;
}
static bool writeAll(const std::string& path, const void* d, size_t n) {
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    f.write((const char*)d, (std::streamsize)n);
    return (bool)f;
}

static std::string cleanName(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') o += '_';
        else o += c;
    }
    while (!o.empty() && (o.back() == ' ' || o.back() == '.')) o.pop_back();
    return o.empty() ? "Проект" : o;
}

static std::string dateText(long long t) {
    static const char* mon[12] = {"янв", "фев", "мар", "апр", "мая", "июн", "июл", "авг", "сен", "окт", "ноя", "дек"};
    time_t tt = (time_t)t;
    struct tm lt;
    localtime_r(&tt, &lt);
    char b[48];
    std::snprintf(b, sizeof b, "%d %s %d, %02d:%02d", lt.tm_mday, mon[lt.tm_mon % 12], lt.tm_year + 1900, lt.tm_hour, lt.tm_min);
    return b;
}

static std::string sizeText(long long n) {
    char b[32];
    if (n < 1024) std::snprintf(b, sizeof b, "%lld Б", n);
    else if (n < 1024 * 1024) std::snprintf(b, sizeof b, "%.0f КБ", n / 1024.0);
    else std::snprintf(b, sizeof b, "%.1f МБ", n / 1048576.0);
    return b;
}

void App::freeThumbs() {
    for (auto& p : homeList_) if (p.tex) { glDeleteTextures(1, &p.tex); p.tex = 0; }
    homeList_.clear();
}

void App::refreshHome() {
    freeThumbs();
    for (const std::string& n : listProjects()) {
        ProjInfo pi;
        pi.name = n;
        struct stat st;
        if (stat((projectsDir() + "/" + n + ".prismlab").c_str(), &st) == 0) { pi.mtime = (long long)st.st_mtime; pi.size = (long long)st.st_size; }
        std::string th = projectsDir() + "/" + n + ".thm";
        if (stat(th.c_str(), &st) == 0) pi.size += (long long)st.st_size;
        homeList_.push_back(pi);
    }
    std::sort(homeList_.begin(), homeList_.end(), [](const ProjInfo& a, const ProjInfo& b) { return a.mtime > b.mtime; });
    struct stat st;
    hasAutosave_ = !plat.dataDir.empty() && stat((plat.dataDir + "/autosave.prismlab").c_str(), &st) == 0 && st.st_size > 20;
    homeDirty_ = false;
}

void App::makeThumb(const std::string& name) {
    if (plat.dataDir.empty() || !renderer.ready()) return;
    const int w = 320, h = 180;
    View v;
    const Object* cam = scene.find(scene.activeCamera);
    if (cam) v = Renderer::cameraView(*cam, (float)w / h);
    else v = currentView((float)w / h);
    std::vector<uint8_t> rgba;
    if (!renderer.renderStill(scene, v, w, h, 1, rgba) || rgba.size() < (size_t)w * h * 4) return;
    renderer.freeStillTargets();
    std::vector<uint8_t> out(8 + (size_t)w * h * 3);
    out[0] = 'T'; out[1] = 'H'; out[2] = 'M'; out[3] = '1';
    out[4] = w & 255; out[5] = w >> 8; out[6] = h & 255; out[7] = h >> 8;
    for (int i = 0; i < w * h; i++) { out[8 + i * 3] = rgba[i * 4]; out[9 + i * 3] = rgba[i * 4 + 1]; out[10 + i * 3] = rgba[i * 4 + 2]; }
    writeAll(projectsDir() + "/" + name + ".thm", out.data(), out.size());
    homeDirty_ = true;
}

void App::deleteProject(const std::string& name) {
    std::remove((projectsDir() + "/" + name + ".prismlab").c_str());
    std::remove((projectsDir() + "/" + name + ".thm").c_str());
    homeDirty_ = true;
}

void App::duplicateProject(const std::string& name) {
    std::vector<uint8_t> d;
    if (!readAll(projectsDir() + "/" + name + ".prismlab", d)) { toast("Не удалось скопировать"); return; }
    std::string nn = name + " копия";
    for (int i = 2; i < 100; i++) {
        struct stat st;
        if (stat((projectsDir() + "/" + nn + ".prismlab").c_str(), &st) != 0) break;
        nn = name + " копия " + std::to_string(i);
    }
    writeAll(projectsDir() + "/" + nn + ".prismlab", d.data(), d.size());
    std::vector<uint8_t> t;
    if (readAll(projectsDir() + "/" + name + ".thm", t)) writeAll(projectsDir() + "/" + nn + ".thm", t.data(), t.size());
    homeDirty_ = true;
}

void App::renameProject(const std::string& from, const std::string& toRaw) {
    std::string to = cleanName(toRaw);
    if (to == from) return;
    struct stat st;
    if (stat((projectsDir() + "/" + to + ".prismlab").c_str(), &st) == 0) { toast("Проект с таким именем уже есть"); return; }
    std::rename((projectsDir() + "/" + from + ".prismlab").c_str(), (projectsDir() + "/" + to + ".prismlab").c_str());
    std::rename((projectsDir() + "/" + from + ".thm").c_str(), (projectsDir() + "/" + to + ".thm").c_str());
    homeDirty_ = true;
}

void App::goHome() {
    playing_ = false;
    modal_ = Modal();
    tab_ = Tab::None;
    selBone_ = -1;
    if (!plat.dataDir.empty()) {
        if (scene.name.empty() || scene.name == "Untitled") {
            std::string nn;
            for (int i = 1; i < 1000; i++) {
                nn = "Проект " + std::to_string(i);
                struct stat st;
                if (stat((projectsDir() + "/" + nn + ".prismlab").c_str(), &st) != 0) break;
            }
            scene.name = nn;
        }
        saveProjectAs(scene.name, true);
        thumbPending_ = scene.name;
        onPause();
    }
    home_ = true;
    homeDirty_ = true;
}

// ---------------------------------------------------------------- экран
// Логотип PrismLab: три грани призмы (рисуется треугольниками, без картинок)
void drawPrismLogo(Gfx& g, const Rect& r, float alpha) {
    auto P = [&](float u, float v, float& x, float& y) { x = r.x + r.w * u; y = r.y + r.h * v; };
    auto tri = [&](float u0, float v0, float u1, float v1, float u2, float v2, const Col& c) {
        float x0, y0, x1, y1, x2, y2;
        P(u0, v0, x0, y0); P(u1, v1, x1, y1); P(u2, v2, x2, y2);
        g.tri(x0, y0, x1, y1, x2, y2, c.alpha(alpha));
    };
    const Col violet = Col::hex(0x9a4dff), indigo = Col::hex(0x5b4bff), blue = Col::hex(0x3d7bff), cyan = Col::hex(0x45c8ff), lilac = Col::hex(0xb58bff);
    tri(0.46f, 0.00f, 0.50f, 0.50f, 0.06f, 0.70f, violet);          // левая верхняя грань
    tri(0.46f, 0.00f, 0.19f, 0.36f, 0.06f, 0.70f, lilac);
    tri(0.54f, 0.00f, 1.00f, 0.70f, 0.54f, 0.50f, cyan);            // правая верхняя грань
    tri(0.54f, 0.00f, 0.54f, 0.50f, 0.78f, 0.34f, blue);
    tri(0.00f, 0.77f, 0.52f, 0.60f, 0.52f, 1.00f, lilac);           // нижние грани
    tri(0.52f, 0.60f, 1.00f, 0.75f, 0.52f, 1.00f, indigo);
}

namespace {
void drawSearchIcon(Gfx& g, const Rect& r, const Col& c, float S) {
    float cx = r.cx() - 2 * S, cy = r.cy() - 2 * S, rad = r.w * 0.24f;
    g.ring(cx, cy, rad, 2.2f * S, c);
    g.line(cx + rad * 0.72f, cy + rad * 0.72f, cx + rad * 1.6f, cy + rad * 1.6f, 2.4f * S, c);
}
void drawSortIcon(Gfx& g, const Rect& r, const Col& c, float S) {
    float w = r.w * 0.5f, x = r.cx() - w * 0.5f, y = r.cy() - 7 * S;
    g.rect(Rect(x, y, w, 2.2f * S), c, 1.1f * S);
    g.rect(Rect(x, y + 6 * S, w * 0.72f, 2.2f * S), c, 1.1f * S);
    g.rect(Rect(x, y + 12 * S, w * 0.44f, 2.2f * S), c, 1.1f * S);
}
}  // namespace

void App::drawHome() {
    Gfx& g = ui.g;
    float S = ui.S;
    if (homeDirty_) refreshHome();
    drawWallpaper(Rect(0, 0, (float)W_, (float)H_));

    const float navH = 72 * S;
    float cw = std::min((float)W_ - 28 * S, 680 * S);
    float x0 = (W_ - cw) * 0.5f;
    float topPad = 14 * S;

    // ---- шапка: логотип, имя, PRO, настройки
    {
        Rect lg(x0, topPad + 4 * S, 46 * S, 46 * S);
        drawPrismLogo(g, lg, 1.f);
        g.text("PrismLab", lg.r() + 12 * S, topPad + 38 * S, 27 * S, theme::text);
        float tw = g.textWidth("PrismLab", 27 * S);
        Rect pro(lg.r() + 12 * S + tw + 12 * S, topPad + 16 * S, 50 * S, 26 * S);
        g.rect(pro, theme::accent.alpha(0.22f), 8 * S);
        g.stroke(pro, theme::accent.alpha(0.5f), 8 * S, 1.f * S);
        g.textIn(pro, "PRO", 13.5f * S, theme::accent2, 1);
        Rect gear(x0 + cw - 52 * S, topPad + 2 * S, 52 * S, 52 * S);
        g.rect(gear, theme::panel.alpha(0.9f), 14 * S);
        g.stroke(gear, theme::line, 14 * S, 1.f * S);
        if (ui.iconBtn(gear.inset(4 * S), Icon::Gear, false, nullptr, true)) openSettings();
    }

    const bool pickBar = batchPick_ && homeTab_ <= 1;   // панель очереди рендера над нижней навигацией
    const float barH = pickBar ? 64 * S : 0.f;
    Rect list(0, topPad + 64 * S, (float)W_, H_ - (topPad + 64 * S) - navH - barH);
    ui.zone(list);
    float y = list.y - scrollHome_.off;
    const float top = y;
    ui.beginScroll(list, scrollHome_, contentHome_);

    auto sectionHead = [&](const std::string& title, const std::string& right, bool* rightTap) {
        g.text(title, x0 + 2 * S, y + 22 * S, 21 * S, theme::text);
        if (!right.empty()) {
            float rw = g.textWidth(right, 15 * S) + 26 * S;
            Rect rr(x0 + cw - rw, y, rw, 32 * S);
            bool tap = false;
            ui.listRow(rr, false, &tap);
            g.text(right, rr.x, y + 22 * S, 15 * S, theme::textDim);
            {   // стрелка вправо
                float cx = rr.r() - 9 * S, cy = y + 16 * S;
                g.line(cx - 4 * S, cy - 6 * S, cx + 2 * S, cy, 2.f * S, theme::textDim);
                g.line(cx + 2 * S, cy, cx - 4 * S, cy + 6 * S, 2.f * S, theme::textDim);
            }
            if (rightTap) *rightTap = tap;
        }
        y += 40 * S;
    };

    // ---- вкладки нижней навигации
    std::string actName, actKind;
    auto projectList = [&](bool withSearch) {
        // заголовок со значками поиска и сортировки
        g.text("Проекты", x0 + 2 * S, y + 24 * S, 21 * S, theme::text);
        Rect sb(x0 + cw - 96 * S, y - 2 * S, 44 * S, 44 * S), ob(x0 + cw - 48 * S, y - 2 * S, 44 * S, 44 * S);
        bool qTap = false, oTap = false;
        ui.listRow(sb, false, &qTap);
        ui.listRow(ob, false, &oTap);
        drawSearchIcon(g, sb, homeQuery_.empty() ? theme::text : theme::accent2, S);
        drawSortIcon(g, ob, theme::text, S);
        if (!homeList_.empty()) {   // отметить несколько проектов и отрендерить очередью
            Rect pk(sb.x - 98 * S, y + 1 * S, 92 * S, 38 * S);
            if (ui.record) ui.rects["home:pick"] = pk;
            if (ui.button(pk, batchPick_ ? "Готово" : "Выбрать", batchPick_ ? 1 : 0, 13)) { batchPick_ = !batchPick_; batchSel_.clear(); }
        }
        if (qTap) editText("Поиск проекта", homeQuery_, [this](const std::string& q) { homeQuery_ = q; scrollHome_.off = 0; });
        if (oTap) {
            pickList("Сортировка проектов", {"Сначала новые", "По имени", "По размеру"}, [this](int k) { if (k >= 0) homeSort_ = k; }, {Icon::Film, Icon::Menu, Icon::Save});
        }
        y += 48 * S;
        (void)withSearch;
        if (!homeQuery_.empty()) {
            Rect chip(x0, y - 4 * S, cw, 34 * S);
            g.rect(chip, theme::accent.alpha(0.14f), 10 * S);
            g.text(g.fit("Поиск: " + homeQuery_, 14 * S, cw - 70 * S), chip.x + 12 * S, chip.y + 23 * S, 14 * S, theme::text);
            Rect cl(chip.r() - 38 * S, chip.y, 34 * S, chip.h);
            if (ui.iconBtn(cl, Icon::Close, false, nullptr, false)) { homeQuery_.clear(); }
            y += 38 * S;
        }
        std::vector<int> idx;
        std::string q = homeQuery_;
        std::transform(q.begin(), q.end(), q.begin(), [](unsigned char c) { return (c < 128) ? (char)std::tolower(c) : (char)c; });
        for (size_t i = 0; i < homeList_.size(); i++) {
            std::string nm = homeList_[i].name;
            std::transform(nm.begin(), nm.end(), nm.begin(), [](unsigned char c) { return (c < 128) ? (char)std::tolower(c) : (char)c; });
            if (q.empty() || nm.find(q) != std::string::npos) idx.push_back((int)i);
        }
        std::stable_sort(idx.begin(), idx.end(), [&](int a, int b) {
            const ProjInfo &A = homeList_[(size_t)a], &B = homeList_[(size_t)b];
            if (homeSort_ == 1) return A.name < B.name;
            if (homeSort_ == 2) return A.size > B.size;
            return A.mtime > B.mtime;
        });
        if (idx.empty()) {
            g.textIn(Rect(x0, y, cw, 60 * S), homeList_.empty() ? "Сохранённых проектов пока нет" : "Ничего не найдено", 14 * S, theme::textDim, 1);
            y += 60 * S;
        }
        for (int ii : idx) {
            ProjInfo& p = homeList_[(size_t)ii];
            const float rh = 82 * S;
            Rect r(x0, y, cw, rh);
            y += rh + 10 * S;
            if (r.b() < list.y - 4 * S || r.y > list.b() + 4 * S) continue;
            bool tap = false;
            ui.listRow(r, false, &tap);
            g.rect(r, theme::panel2, 16 * S);
            g.stroke(r, theme::line, 16 * S, 1.f * S);
            Rect th(r.x + 6 * S, r.y + 6 * S, 118 * S, rh - 12 * S);
            g.rect(th, theme::thumb, 11 * S);
            if (!p.tex && !p.thumbTried) {
                p.thumbTried = true;
                std::vector<uint8_t> d;
                if (readAll(projectsDir() + "/" + p.name + ".thm", d) && d.size() > 8 && d[0] == 'T' && d[1] == 'H' && d[2] == 'M' && d[3] == '1') {
                    int tw = d[4] | (d[5] << 8), tht = d[6] | (d[7] << 8);
                    if (tw > 0 && tht > 0 && d.size() >= 8 + (size_t)tw * tht * 3) p.tex = Gfx::makeTexture(d.data() + 8, tw, tht);
                }
            }
            if (p.tex) g.image(p.tex, th.inset(1.f * S), 1.f);
            else g.icon(Icon::Cube, th.inset(22 * S), theme::textDim.alpha(0.6f));
            float tx = th.r() + 16 * S;
            float maxW = r.r() - tx - 56 * S;
            g.text(g.fit(p.name, 17.5f * S, maxW), tx, r.y + 34 * S, 17.5f * S, theme::text);
            std::string dt = dateText(p.mtime);
            size_t comma = dt.find(',');
            if (comma != std::string::npos) dt = dt.substr(0, comma);
            g.text(g.fit(dt + "  •  " + sizeText(p.size), 13 * S, maxW), tx, r.y + 58 * S, 13 * S, theme::textDim);
            Rect dots(r.r() - 52 * S, r.cy() - 24 * S, 48 * S, 48 * S);
            if (ui.record) ui.rects["home:row:" + p.name] = r;
            if (batchPick_) {   // галочка вместо меню; тап по всей строке переключает
                const bool on = batchSel_.count(p.name) > 0;
                Rect box(dots.cx() - 13 * S, dots.cy() - 13 * S, 26 * S, 26 * S);
                if (on) { g.rect(box, theme::accent, 7 * S); g.icon(Icon::Check, box.inset(4 * S), theme::onAccent); }
                else g.stroke(box, theme::textDim, 7 * S, 2.f * S);
                if (tap) { if (on) batchSel_.erase(p.name); else batchSel_.insert(p.name); }
            } else if (ui.iconBtn(dots, Icon::Dots3, false, nullptr, false)) { actName = p.name; actKind = "menu"; }
            else if (tap) { actName = p.name; actKind = "open"; }
        }
    };

    if (homeTab_ == 0) {
        // большая градиентная кнопка
        Rect r(x0, y, cw, 112 * S);
        y += 112 * S + 20 * S;
        bool tap = false;
        ui.zone(r);
        ui.listRow(r, false, &tap);
        g.rectGrad(r, Col::hex(0x8a5bff), Col::hex(0x2d7bff), 20 * S);
        {   // полупрозрачная призма справа, как на макете
            g.pushClip(r);
            Rect lg(r.r() - 150 * S, r.y - 10 * S, 150 * S, 140 * S);
            drawPrismLogo(g, lg, 0.22f);
            g.popClip();
        }
        g.icon(Icon::Plus, Rect(r.cx() - 17 * S, r.y + 14 * S, 34 * S, 34 * S), Col(1, 1, 1, 1));
        g.textIn(Rect(r.x, r.y + 56 * S, r.w, 34 * S), "Новый проект", 22 * S, Col(1, 1, 1, 1), 1);
        if (tap) openNewProject();
        if (hasAutosave_) {
            Rect rr(x0, y - 6 * S, cw, 52 * S);
            y += 52 * S + 12 * S;
            bool t2 = false;
            ui.listRow(rr, false, &t2);
            g.rect(rr, theme::panel2, 14 * S);
            g.stroke(rr, theme::line, 14 * S, 1.f * S);
            g.icon(Icon::Film, Rect(rr.x + 14 * S, rr.cy() - 14 * S, 28 * S, 28 * S), theme::accent2);
            g.text("Продолжить последнюю сессию", rr.x + 56 * S, rr.cy() + 6 * S, 16 * S, theme::text);
            if (t2) { loadAutosave(); home_ = false; }
        }
        // рекомендованное: готовые заготовки
        bool allTap = false;
        sectionHead("Рекомендовано для вас", "Все", &allTap);
        if (allTap) homeTab_ = 2;
        struct Rec { const char* name; Icon ic; int kind; Col a, b; };
        const Rec recs[3] = {{"Персонаж R6", Icon::Rig, 0, Col::hex(0x2c3144), Col::hex(0x171a24)},
                             {"Телевизор", Icon::Film, 1, Col::hex(0x2a3347), Col::hex(0x161b26)},
                             {"Своя модель", Icon::Model, 2, Col::hex(0x33304a), Col::hex(0x1a1826)}};
        float gap = 10 * S, cwid = (cw - 2 * gap) / 3.f, chh = 150 * S;
        for (int i = 0; i < 3; i++) {
            Rect c(x0 + i * (cwid + gap), y, cwid, chh);
            bool t3 = false;
            ui.listRow(c, false, &t3);
            g.rectGrad(c, recs[i].a, recs[i].b, 16 * S);
            g.stroke(c, theme::line, 16 * S, 1.f * S);
            g.icon(recs[i].ic, Rect(c.cx() - 30 * S, c.y + 22 * S, 60 * S, 60 * S), theme::accent2.alpha(0.9f));
            g.text(g.fit(recs[i].name, 14.5f * S, cwid - 22 * S), c.x + 12 * S, c.b() - 16 * S, 14.5f * S, theme::text);
            if (t3) {
                if (recs[i].kind == 2) {
                    if (plat.importModels) { newProject(); home_ = false; plat.importModels(); } else toast("Импорт недоступен");
                } else {
                    newProject(); home_ = false;
                    addItem(recs[i].kind == 0 ? 23 : 21);
                }
            }
        }
        y += chh + 24 * S;
        projectList(true);
    } else if (homeTab_ == 1) {
        projectList(true);
    } else if (homeTab_ == 2) {
        if (!libLoaded_) loadLibrary();
        g.text("Библиотека моделей", x0 + 2 * S, y + 24 * S, 21 * S, theme::text);
        y += 46 * S;
        Rect ib(x0, y, cw, 56 * S);
        y += 56 * S + 10 * S;
        bool it = false;
        ui.listRow(ib, false, &it);
        g.rectGrad(ib, theme::accent, theme::accentEnd, 14 * S);
        g.icon(Icon::Model, Rect(ib.x + 14 * S, ib.cy() - 14 * S, 28 * S, 28 * S), theme::onAccent);
        g.text("Импортировать модель (GLB, glTF, OBJ, STL, RBXM)", ib.x + 56 * S, ib.cy() + 6 * S, 15 * S, theme::onAccent);
        if (it) { if (plat.importModels) { newProject(); home_ = false; plat.importModels(); } else toast("Импорт недоступен"); }
        if (lib_.empty()) {
            g.textIn(Rect(x0, y, cw, 70 * S), "Здесь появятся модели, сохранённые в библиотеку из редактора", 13.5f * S, theme::textDim, 1);
            y += 70 * S;
        }
        std::string chosen;
        for (const LibEntry& e : lib_) {
            Rect r(x0, y, cw, 64 * S);
            y += 64 * S + 8 * S;
            bool tp = false;
            ui.listRow(r, false, &tp);
            g.rect(r, theme::panel2, 14 * S);
            g.stroke(r, theme::line, 14 * S, 1.f * S);
            g.icon(Icon::Model, Rect(r.x + 14 * S, r.cy() - 16 * S, 32 * S, 32 * S), theme::accent2);
            g.text(g.fit(e.name, 16 * S, r.w - 120 * S), r.x + 60 * S, r.cy() + 6 * S, 16 * S, theme::text);
            g.text("в новый проект", r.r() - g.textWidth("в новый проект", 12 * S) - 14 * S, r.cy() + 5 * S, 12 * S, theme::textDim);
            if (tp) chosen = e.file;
        }
        if (!chosen.empty()) { newProject(); home_ = false; addLibraryModel(chosen); }
    } else if (homeTab_ == 3) {
        g.text("Инструменты", x0 + 2 * S, y + 24 * S, 21 * S, theme::text);
        y += 50 * S;
        struct Tl { const char* t; const char* s; Icon ic; int id; };
        const Tl tl[] = {{"Открыть проект из файла", ".prismpack и .prismlab", Icon::Folder, 0},
                         {"Импортировать модель", "GLB, glTF, OBJ, STL, RBXM", Icon::Model, 1},
                         {"Движения из видео", "Перенос на персонажа R6 в редакторе (вкладка «Объект»)", Icon::Rig, 2},
                         {"Звук и музыка", "Дорожки, обрезка, реверберация (вкладка «Звук»)", Icon::Sound, 3},
                         {"Папка экспорта", "Куда сохраняются PNG, MP4 и GLB", Icon::Save, 4}};
        for (const Tl& t : tl) {
            Rect r(x0, y, cw, 72 * S);
            y += 72 * S + 10 * S;
            bool tp = false;
            ui.listRow(r, false, &tp);
            g.rect(r, theme::panel2, 16 * S);
            g.stroke(r, theme::line, 16 * S, 1.f * S);
            g.rect(Rect(r.x + 12 * S, r.cy() - 22 * S, 44 * S, 44 * S), theme::accent.alpha(0.16f), 12 * S);
            g.icon(t.ic, Rect(r.x + 12 * S, r.cy() - 22 * S, 44 * S, 44 * S).inset(10 * S), theme::accent2);
            g.text(t.t, r.x + 70 * S, r.cy() - 3 * S, 16.5f * S, theme::text);
            g.text(g.fit(t.s, 12.5f * S, r.w - 90 * S), r.x + 70 * S, r.cy() + 18 * S, 12.5f * S, theme::textDim);
            if (tp) {
                if (t.id == 0) openProjectFilePicker();
                else if (t.id == 1) { if (plat.importModels) { newProject(); home_ = false; plat.importModels(); } else toast("Импорт недоступен"); }
                else if (t.id == 2) toast("Создайте проект, добавьте персонажа R6 и откройте вкладку «Объект» → «Движения с видео»");
                else if (t.id == 3) toast("Звук добавляется в редакторе: вкладка «Звук»");
                else openSettings();
            }
        }
    } else {
        // профиль: версия и настройки
        Rect card(x0, y, cw, 150 * S);
        y += 150 * S + 14 * S;
        g.rectGrad(card, Col::hex(0x232338), Col::hex(0x151521), 20 * S);
        g.stroke(card, theme::line, 20 * S, 1.f * S);
        drawPrismLogo(g, Rect(card.x + 20 * S, card.y + 22 * S, 72 * S, 72 * S), 1.f);
        g.text("PrismLab", card.x + 110 * S, card.y + 54 * S, 26 * S, theme::text);
        g.text("3D Animation • Engine • Physics", card.x + 110 * S, card.y + 78 * S, 13 * S, theme::textDim);
        g.text("Версия " + (plat.appVersion.empty() ? std::string("2.0") : plat.appVersion), card.x + 110 * S, card.y + 102 * S, 14 * S, theme::accent2);
        g.text("Проектов: " + std::to_string(homeList_.size()), card.x + 20 * S, card.b() - 16 * S, 13 * S, theme::textDim);
        const char* items[3] = {"Настройки и темы", "О PrismLab", "Папка экспорта"};
        Icon ics[3] = {Icon::Palette, Icon::Bulb, Icon::Save};
        for (int i = 0; i < 3; i++) {
            Rect r(x0, y, cw, 62 * S);
            y += 62 * S + 8 * S;
            bool tp = false;
            ui.listRow(r, false, &tp);
            g.rect(r, theme::panel2, 14 * S);
            g.stroke(r, theme::line, 14 * S, 1.f * S);
            g.icon(ics[i], Rect(r.x + 14 * S, r.cy() - 14 * S, 28 * S, 28 * S), theme::accent2);
            g.text(items[i], r.x + 58 * S, r.cy() + 6 * S, 16 * S, theme::text);
            if (tp) {
                if (i == 1) {
                    modal_ = Modal();
                    modal_.kind = Modal::Info;
                    modal_.title = "PrismLab";
                    modal_.msg = "Сцены и анимация на телефоне: импорт моделей OBJ, GLB/glTF и STL, ключевые кадры, кости и позы, физика (ткань, инерция, ragdoll с включением по кадрам), огонь, дым, кровь в выбранной точке, вспышки выстрелов и взрывы, экспорт PNG и MP4.";
                } else openSettings();
            }
        }
    }
    contentHome_ = y - top + 40 * S;
    ui.endScroll();

    bool startQueue = false;
    if (pickBar) {
        Rect bar(0, H_ - navH - barH, (float)W_, barH);
        g.rect(bar, theme::panel, 0);
        g.rect(Rect(0, bar.y, (float)W_, 1.f * S), theme::line, 0);
        ui.zone(bar);
        Rect all(x0, bar.y + 10 * S, 92 * S, 44 * S), go(x0 + 100 * S, bar.y + 10 * S, cw - 100 * S, 44 * S);
        if (ui.record) { ui.rects["home:all"] = all; ui.rects["home:queue"] = go; }
        if (ui.button(all, "Все", 0, 14)) {
            if (batchSel_.size() >= homeList_.size()) batchSel_.clear();
            else for (const ProjInfo& p : homeList_) batchSel_.insert(p.name);
        }
        if (ui.button(go, "Рендер очереди (MP4): " + std::to_string(batchSel_.size()), batchSel_.empty() ? 0 : 1, 14)) startQueue = true;
    }

    // ---- нижняя навигация
    {
        Rect nav(0, H_ - navH, (float)W_, navH);
        g.rect(nav, theme::panel, 0);
        g.rect(Rect(0, nav.y, (float)W_, 1.f * S), theme::line, 0);
        ui.zone(nav);
        struct Nv { const char* n; Icon ic; };
        const Nv nv[5] = {{"Главная", Icon::Home}, {"Проекты", Icon::Cube}, {"Библиотека", Icon::Model}, {"Инструменты", Icon::Layers}, {"Профиль", Icon::Rig}};
        float iw = nav.w / 5.f;
        for (int i = 0; i < 5; i++) {
            Rect r(nav.x + i * iw, nav.y, iw, nav.h);
            bool act = homeTab_ == i;
            if (ui.iconLabelBtn(r, nv[i].ic, nv[i].n, act, 10.5f)) { homeTab_ = i; scrollHome_.off = 0; }
            if (act) g.rect(Rect(r.cx() - 26 * S, nav.y, 52 * S, 3 * S), theme::accent2, 1.5f * S);
        }
    }

    if (startQueue) { batchStart(); return; }
    if (actKind == "open") {
        if (openProject(actName)) home_ = false;
    } else if (actKind == "menu") {
        std::string nm = actName;
        pickList(nm, {"Открыть", "Переименовать", "Дублировать", "Удалить"},
                 [this, nm](int k) {
                     if (k == 0) { if (openProject(nm)) home_ = false; }
                     else if (k == 1) editText("Новое имя", nm, [this, nm](const std::string& s) { renameProject(nm, s); });
                     else if (k == 2) duplicateProject(nm);
                     else confirm("Удалить проект", "«" + nm + "» будет удалён без возможности восстановления.", [this, nm]() { deleteProject(nm); }, "Удалить");
                 },
                 {Icon::Folder, Icon::Save, Icon::Copy, Icon::Trash});
    }
}

}  // namespace eng
