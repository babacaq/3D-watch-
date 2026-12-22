// Меню «Выберите модель»: поиск, формы, свет и эффекты, «Пользовательский» (ваши импортированные модели).
// Библиотека хранится в library.txt в папке данных: имя и путь к файлу модели. Сами файлы остаются там, куда их скопировал импорт,
// поэтому удаление из библиотеки не ломает проекты, где модель уже используется.
#include <algorithm>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <sys/stat.h>

#include "app.h"

namespace eng {

namespace {
std::string baseName(const std::string& p) { size_t i = p.find_last_of('/'); return i == std::string::npos ? p : p.substr(i + 1); }
std::string stemName(const std::string& p) { std::string b = baseName(p); size_t i = b.find_last_of('.'); return i == std::string::npos ? b : b.substr(0, i); }

// нижний регистр для латиницы и кириллицы (UTF-8), для поиска без учёта регистра
std::string lower8(const std::string& s) {
    std::string o;
    o.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) { o += (char)std::tolower(c); continue; }
        if (c == 0xD0 && i + 1 < s.size()) {
            unsigned char d = (unsigned char)s[i + 1];
            if (d >= 0x90 && d <= 0x9F) { o += (char)0xD0; o += (char)(d + 0x20); i++; continue; }   // А-П -> а-п
            if (d >= 0xA0 && d <= 0xAF) { o += (char)0xD1; o += (char)(d - 0x20); i++; continue; }   // Р-Я -> р-я
            if (d == 0x81) { o += (char)0xD1; o += (char)0x91; i++; continue; }                      // Ё -> ё
        }
        o += (char)c;
    }
    return o;
}

std::string cleanField(std::string s) {
    for (char& c : s) if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    return s;
}
}  // namespace

std::string App::libraryPath() const { return plat.dataDir.empty() ? std::string() : plat.dataDir + "/library.txt"; }

void App::loadLibrary() {
    lib_.clear();
    libLoaded_ = true;
    std::string path = libraryPath();
    if (path.empty()) return;
    std::ifstream f(path);
    std::string line;
    while (f && std::getline(f, line)) {
        size_t t = line.find('\t');
        if (t == std::string::npos || t == 0) continue;
        LibEntry e;
        e.name = line.substr(0, t);
        std::string rest = line.substr(t + 1);
        size_t t2 = rest.find('\t');
        e.file = rest.substr(0, t2);
        if (t2 != std::string::npos) {   // необязательный хвост: размер XYZ и поворот XYZ
            float v[6];
            if (std::sscanf(rest.c_str() + t2 + 1, "%f\t%f\t%f\t%f\t%f\t%f", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) == 6) {
                e.hasXf = true;
                for (int i = 0; i < 3; i++) { e.s[i] = v[i]; e.r[i] = v[3 + i]; }
            }
        }
        struct stat st;
        if (stat(e.file.c_str(), &st) != 0) continue;  // файла больше нет
        lib_.push_back(e);
    }
}

void App::saveLibrary() const {
    std::string path = libraryPath();
    if (path.empty()) return;
    std::ofstream f(path, std::ios::trunc);
    for (const LibEntry& e : lib_) {
        f << cleanField(e.name) << '\t' << cleanField(e.file);
        if (e.hasXf) { char b[160]; std::snprintf(b, sizeof b, "\t%.5f\t%.5f\t%.5f\t%.5f\t%.5f\t%.5f", e.s[0], e.s[1], e.s[2], e.r[0], e.r[1], e.r[2]); f << b; }
        f << '\n';
    }
}

bool App::libraryAdd(const std::string& file, const std::string& name, const float* sc, const float* rot) {
    if (file.empty() || file.compare(0, 5, "prim:") == 0) return false;
    if (!libLoaded_) loadLibrary();
    std::string nm = name.empty() ? stemName(file) : name;
    auto setXf = [&](LibEntry& e) {
        if (!sc && !rot) return;
        e.hasXf = true;
        for (int i = 0; i < 3; i++) { e.s[i] = sc ? sc[i] : 1.f; e.r[i] = rot ? rot[i] : 0.f; }
    };
    for (LibEntry& e : lib_) if (e.file == file) { if (!name.empty()) e.name = nm; setXf(e); saveLibrary(); return true; }
    LibEntry ne;
    ne.name = nm; ne.file = file;
    setXf(ne);
    lib_.push_back(ne);
    saveLibrary();
    return true;
}

void App::openLibrary() {
    if (!libLoaded_) loadLibrary();
    libOpen_ = true;
    scrollLib_.off = 0;
    libQuery_.clear();
}

void App::libraryEntryMenu(int idx) {
    if (idx < 0 || idx >= (int)lib_.size()) return;
    std::string file = lib_[idx].file, name = lib_[idx].name;
    pickList(name, {"Добавить в сцену", "Переименовать", "Убрать из библиотеки"},
             [this, file, name](int k) {
                 if (k == 0) { addLibraryModel(file); }
                 else if (k == 1) {
                     editText("Имя модели", name, [this, file](const std::string& nn) {
                         if (nn.empty()) return;
                         for (LibEntry& e : lib_) if (e.file == file) e.name = nn;
                         saveLibrary();
                     });
                 } else {
                     confirm("Убрать из библиотеки?", "Модель исчезнет из списка. Проекты, где она уже используется, не пострадают.", [this, file]() {
                         lib_.erase(std::remove_if(lib_.begin(), lib_.end(), [&](const LibEntry& e) { return e.file == file; }), lib_.end());
                         saveLibrary();
                     }, "Убрать");
                 }
             },
             {Icon::Plus, Icon::Gear, Icon::Trash});
}

void App::addLibraryModel(const std::string& file) {
    scene.pushUndo();
    std::string err;
    if (importModelPath(file, &err)) {
        libOpen_ = false;
        // размер и поворот, сохранённые вместе с моделью, применяются к новому объекту один раз
        for (const LibEntry& e : lib_)
            if (e.file == file && e.hasXf) {
                if (Object* n = scene.find(scene.selected)) {
                    n->s = Vec3(e.s[0], e.s[1], e.s[2]); n->r = Vec3(e.r[0], e.r[1], e.r[2]);
                    scene.evaluate((float)frameF_);
                    focusSelected();
                }
            }
        toast("Модель добавлена");
    }
    else toast("Не удалось открыть модель: " + err);
}

void App::drawLibrary() {
    if (!libOpen_) return;
    Gfx& g = ui.g;
    float S = ui.S;
    Rect full(0, 0, (float)W_, (float)H_);
    g.rect(full, theme::bg, 0);
    ui.zone(full);
    float cw = std::min((float)W_ - 16 * S, 760 * S);
    float x0 = ((float)W_ - cw) * 0.5f;
    float topH = 56 * S;
    g.rect(Rect(0, 0, (float)W_, topH), theme::panel, 0);
    g.rect(Rect(0, topH - 1, (float)W_, 1), theme::line, 0);
    if (ui.iconBtn(Rect(x0, 6 * S, 44 * S, 44 * S), Icon::Back, false, nullptr, true)) { libOpen_ = false; return; }
    g.text("Выберите модель", x0 + 56 * S, 34 * S, 20 * S, theme::text);

    Rect view(0, topH, (float)W_, (float)H_ - topH);
    ScrollState& sc = scrollLib_;
    form_.x = x0 + 4 * S; form_.w = cw - 8 * S; form_.y = view.y + 10 * S - sc.off;
    float top = view.y - sc.off;
    ui.beginScroll(view, sc, contentLib_);

    // поиск
    {
        Rect r = row(40);
        g.rect(r, theme::widget, 20 * S);
        uint32_t id = ui.zone(r);
        std::string shown = libQuery_.empty() ? "Поиск 3D-моделей" : libQuery_;
        g.textIn(Rect(r.x + 18 * S, r.y, r.w - 60 * S, r.h), g.fit(shown, 15 * S, r.w - 70 * S), 15 * S, libQuery_.empty() ? theme::textDim : theme::text, 0);
        if (ui.tapOn(id, r)) editText("Поиск", libQuery_, [this](const std::string& q) { libQuery_ = q; scrollLib_.off = 0; });
        if (!libQuery_.empty() && ui.iconBtn(Rect(r.r() - 38 * S, r.y + 4 * S, 32 * S, 32 * S), Icon::Close, false, nullptr, false)) libQuery_.clear();
    }
    const std::string q = lower8(libQuery_);
    auto match = [&](const std::string& n) { return q.empty() || lower8(n).find(q) != std::string::npos; };

    int cols = (int)std::max(3.f, std::min(6.f, std::floor(form_.w / (118 * S))));
    float gap = 8 * S, tw = (form_.w - gap * (cols - 1)) / cols, th = 98 * S;
    int pos = 0;
    float rowTop = 0;
    auto begin = [&]() { pos = 0; rowTop = form_.y; };
    auto end = [&]() { if (pos > 0) form_.y = rowTop + th + gap; };
    auto tile = [&](Icon ic, const std::string& label, bool accent, bool& tapped, bool* more) {
        int c = pos % cols;
        if (c == 0 && pos > 0) rowTop += th + gap;
        Rect r(form_.x + c * (tw + gap), rowTop, tw, th);
        pos++;
        form_.y = rowTop + th + gap;
        g.rect(r, accent ? theme::accent.alpha(0.20f) : theme::panel, 12 * S);
        g.stroke(r, theme::line, 12 * S, 1.f * S);
        uint32_t id = ui.zone(r);
        float is = 30 * S;
        g.icon(ic, Rect(r.cx() - is * 0.5f, r.y + 14 * S, is, is), accent ? theme::accent : theme::text.alpha(0.9f));
        g.textIn(Rect(r.x + 4 * S, r.y + 52 * S, r.w - 8 * S, 38 * S), g.fit(label, 12.5f * S, r.w - 12 * S), 12.5f * S, theme::text, 1);
        tapped = ui.tapOn(id, r);
        if (more) *more = ui.iconBtn(Rect(r.r() - 32 * S, r.y + 2 * S, 30 * S, 30 * S), Icon::Dots3, false, nullptr, false);
    };
    int chosen = -1;     // команда addItem
    int menuIdx = -1;    // меню записи библиотеки
    int addIdx = -1;     // добавить запись библиотеки
    bool doImport = false;

    // ---- пользовательский ----
    sectionLabel("Пользовательский");
    begin();
    {
        bool t = false;
        if (match("Импортировать модель файл obj glb gltf stl")) { tile(Icon::Folder, "Импортировать", true, t, nullptr); if (t) doImport = true; }
        for (int i = 0; i < (int)lib_.size(); i++) {
            if (!match(lib_[i].name)) continue;
            bool tp = false, mo = false;
            tile(Icon::Model, lib_[i].name, false, tp, &mo);
            if (mo) menuIdx = i; else if (tp) addIdx = i;
        }
    }
    end();
    if (lib_.empty() && q.empty()) {
        Rect h = row(34);
        ui.label(h, "Импортированные модели сохраняются здесь и остаются после перезапуска.", 11.5f, theme::textDim, 0);
    }
    struct Item { int cmd; Icon ic; const char* name; };
    auto section = [&](const char* title, const std::vector<Item>& items) {
        std::vector<const Item*> vis;
        for (const Item& it : items) if (match(it.name) || match(title)) vis.push_back(&it);
        if (vis.empty()) return;
        sectionLabel(title);
        begin();
        for (const Item* it : vis) { bool t = false; tile(it->ic, it->name, false, t, nullptr); if (t) chosen = it->cmd; }
        end();
    };
    section("Формы", {{1, Icon::Cube, "Куб"}, {2, Icon::Ball, "Сфера"}, {3, Icon::Cube, "Цилиндр"}, {4, Icon::Cube, "Конус"}, {5, Icon::Layers, "Плоскость"}, {20, Icon::Glass, "Стекло"}});
    section("Видео и персонажи", {{21, Icon::Film, "Телевизор"}, {22, Icon::Film, "Видео-экран"}, {23, Icon::Bone, "Персонаж R6"}});
    section("Свет и камера", {{6, Icon::Sun, "Солнце"}, {7, Icon::Bulb, "Точечный свет"}, {19, Icon::Bolt, "Фонарик"}, {8, Icon::Camera, "Камера"}});
    section("Эффекты", {{9, Icon::Flame, "Огонь"}, {10, Icon::Smoke, "Дым"}, {11, Icon::Sparks, "Искры"}, {12, Icon::Bolt, "Выстрел: пистолет"}, {13, Icon::Bolt, "Выстрел: дробовик"},
                        {14, Icon::Bolt, "Выстрел: автомат"}, {15, Icon::Flame, "Взрыв"}, {16, Icon::Drop, "Кровь: брызги"}, {17, Icon::Drop, "Кровь: течёт"}, {18, Icon::Glass, "Разбить стекло"}});
    contentLib_ = form_.y - top + 24 * S;
    ui.endScroll();

    if (doImport) { libOpen_ = false; addItem(0); }
    else if (addIdx >= 0 && addIdx < (int)lib_.size()) addLibraryModel(lib_[addIdx].file);
    else if (menuIdx >= 0) libraryEntryMenu(menuIdx);
    else if (chosen >= 0) { libOpen_ = false; addItem(chosen); }
}

}  // namespace eng
