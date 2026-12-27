// Поиск функций и панель быстрых действий выбранного объекта.
// Цель: любая функция - не дальше двух касаний (быстрая панель над сценой) или одного запроса в поиске.
#include "app.h"
#include "i18n.h"

#include <algorithm>
#include <memory>

namespace eng {

namespace {
uint32_t lowerCp(uint32_t c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0x410 && c <= 0x42F) return c + 0x20;
    if (c == 0x401) return 0x451;
    return c;
}
std::string lowerUtf8(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        uint32_t cp;
        size_t n;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c >> 5) == 6 && i + 1 < s.size()) { cp = ((c & 31) << 6) | (s[i + 1] & 63); n = 2; }
        else if ((c >> 4) == 14 && i + 2 < s.size()) { cp = ((c & 15) << 12) | ((s[i + 1] & 63) << 6) | (s[i + 2] & 63); n = 3; }
        else { out += s[i]; i++; continue; }
        i += n;
        cp = lowerCp(cp);
        if (cp < 0x80) out += (char)cp;
        else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 63)); }
        else { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 63)); out += (char)(0x80 | (cp & 63)); }
    }
    return out;
}

struct Cmd {
    std::string title, keys;
    Icon icon;
    std::function<void()> run;
};
}  // namespace

// ------------------------------------------------------------ поиск функций
void App::openSearch() {
    Object* sel = scene.find(scene.selected);
    auto needObj = [this]() -> Object* {
        Object* o = scene.find(scene.selected);
        if (!o) toast("Сначала выберите объект тапом по сцене");
        return o;
    };
    std::vector<Cmd> c;
    auto add = [&](const std::string& t, const std::string& k, Icon ic, std::function<void()> f) { c.push_back({t, lowerUtf8(k), ic, f}); };

    // --- положение и вид объекта
    add("Положение объекта (X Y Z)", "позиция координаты двигать перемещение переместить", Icon::Move, [=]() { if (needObj()) { gizmoMode_ = 0; goTo(Tab::Object, "Положение"); } });
    add("Поворот объекта", "вращение вращать повернуть градусы", Icon::Rotate, [=]() { if (needObj()) { gizmoMode_ = 1; goTo(Tab::Object, "Положение"); } });
    add("Масштаб объекта", "размер увеличить уменьшить", Icon::Scale, [=]() { if (needObj()) { gizmoMode_ = 2; goTo(Tab::Object, "Положение"); } });
    add("Материал и цвет", "текстура краска блеск металл прозрачность shader", Icon::Palette, [=]() { if (needObj()) goTo(Tab::Object, "Материал"); });
    add("Смена текстуры по ключам", "текстура ключи анимация картинка заменить", Icon::Image, [=]() { if (needObj()) goTo(Tab::Object, "Смена текстуры по ключам"); });
    add("Кровь на одежде", "кровь одежда пятна маска png прогресс", Icon::Drop, [=]() { if (needObj()) goTo(Tab::Object, "Кровь на одежде"); });
    add("Надпись (3D-текст)", "текст буквы слово заголовок", Icon::Image, [=]() { openCategory(5); });
    add("Список объектов сцены", "сцена слои объекты видимость скрыть показать", Icon::Layers, [=]() { goTo(Tab::Scene); });
    add("Копия объекта (всех выделенных)", "дублировать копировать клон", Icon::Copy, [=]() { if (needObj()) duplicateSelection(); });
    add("Удалить объект (все выделенные)", "убрать стереть удаление", Icon::Trash, [=]() { if (needObj()) deleteSelection(); });
    add("Выделить несколько объектов", "мульти группа выбрать вместе несколько толпа драка", Icon::Layers, [=]() { setMultiMode(true); goTo(Tab::Scene); });
    add("Выделить все объекты", "все выбрать всё", Icon::Layers, [=]() { selectAllObjects(); goTo(Tab::Scene); });
    add("Переименовать объект", "имя название", Icon::Dots3, [=]() {
        if (Object* o = needObj()) { int id = o->id; editText("Имя объекта", o->name, [this, id](const std::string& s) { scene.pushUndo(); scene.rename(id, s); }); }
    });

    // --- кости, прицепление, физика
    add("Кости и поза (скелет)", "скелет риг поза bone rig", Icon::Rig, [=]() { if (needObj()) goTo(Tab::Bones); });
    add("Показать скелет (X-Ray)", "кости белые сквозь модель", Icon::Rig, [=]() { showBones_ = !showBones_; toast(showBones_ ? "Скелет показан" : "Скелет скрыт"); });
    add("Прицепить к кости (Parent / Child Of)", "прицеп оружие пистолет предмет рука parent child связь привязать", Icon::Link, [=]() { if (Object* o = needObj()) attachFlow(o->id); });
    add("Отцепить / бросить предмет", "прицеп отпустить бросить parenting child of смещение", Icon::Unlink, [=]() { if (needObj()) goTo(Tab::Object, "Прицепление"); });
    add("Физика объекта", "гравитация падение столкновение твёрдое тело", Icon::Ball, [=]() { if (needObj()) goTo(Tab::Physics); });
    add("Рэгдолл (тело падает по костям)", "ragdoll смерть падение тряпичная кукла", Icon::Ball, [=]() { if (needObj()) goTo(Tab::Physics, "Рэгдолл"); });
    add("Ткань (плащ, юбка, волосы, одежда)", "cloth одежда плащ волосы юбка флаг", Icon::Ball, [=]() { if (needObj()) goTo(Tab::Physics, "Ткань"); });
    add("Инерция (оружие на спине, сумка)", "качается болтается предмет", Icon::Ball, [=]() { if (needObj()) goTo(Tab::Physics, "Предмет качается"); });
    add("Включить / выключить физику по ключам", "окно физики старт конец кадр ключи", Icon::Key, [=]() { if (needObj()) goTo(Tab::Physics, "Ключи"); });

    // --- эффекты
    add("Эффекты (панель)", "огонь дым взрыв", Icon::Flame, [=]() { goTo(Tab::Fx); });
    add("Кровь в нужной точке модели", "кровь точка место рана попадание брызги поставить", Icon::Drop, [=]() {
        Object* o = scene.find(scene.selected);
        if (!(o && o->type == ObjType::Effect)) addItem(16);
        goTo(Tab::Fx, "Точное место на модели");
    });
    static const char* addNames[] = {"", "Куб", "Сфера", "Цилиндр", "Конус", "Плоскость", "Солнце", "Лампа (точечный свет)", "Камера", "Огонь", "Дым", "Искры",
                                     "Выстрел: пистолет", "Выстрел: дробовик", "Выстрел: автомат", "Взрыв", "Кровь: брызги", "Кровь: течёт", "Разбить стекло (эффект)",
                                     "Прожектор / фонарик", "Стеклянная панель", "Телевизор", "Видео-экран", "Персонаж R6", "Надпись",
                                     "Разрушение предмета", "Молния с неба", "Электрическая дуга", "Ударная волна", "Магическая аура", "Исцеление", "Заряд энергии", "Росчерк оружия", "Портал", "Облако пыли"};
    static const Icon addIcons[] = {Icon::Plus, Icon::Cube, Icon::Ball, Icon::Cube, Icon::Cube, Icon::Layers, Icon::Sun, Icon::Bulb, Icon::Camera, Icon::Flame, Icon::Smoke, Icon::Sparks,
                                    Icon::Bolt, Icon::Bolt, Icon::Bolt, Icon::Flame, Icon::Drop, Icon::Drop, Icon::Glass, Icon::Bulb, Icon::Glass, Icon::Film, Icon::Film, Icon::Rig, Icon::Image,
                                    Icon::Cube, Icon::Bolt, Icon::Bolt, Icon::Sparks, Icon::Sparks, Icon::Sparks, Icon::Sparks, Icon::Sparks, Icon::Sparks, Icon::Smoke};
    static const char* addKeys[] = {"", "коробка", "шар", "труба", "пирамида", "пол земля", "свет", "свет лампочка", "съёмка кадр", "костёр пламя", "туман", "искра сварка",
                                    "вспышка ствол", "вспышка ствол", "вспышка ствол очередь", "бомба взрывчатка", "кровь рана", "кровь рана", "стекло осколки", "свет луч",
                                    "окно стекло", "тв экран кино", "видео экран кино", "человек герой roblox", "текст буквы",
                                    "ломать разбить крушить обломки куски destruction", "гроза удар электричество", "электричество разряд", "взрывная волна круг удар", "энергия свечение магия", "хил лечить зелёный", "энергия зарядка накопление",
                                    "меч удар взмах слэш", "дыра врата телепорт", "пыль песок облако"};
    for (int i = 1; i <= 34; i++) add(std::string("Добавить: ") + addNames[i], std::string("создать новый ") + addKeys[i], addIcons[i], [=]() { addItem(i); });
    add("Добавить модель из файла / библиотеки", "импорт glb gltf obj stl загрузить персонаж", Icon::Model, [=]() { openAddMenu(); });

    // --- анимация и время
    add("Анимация (панель)", "ключи шкала кадры клип", Icon::Film, [=]() { goTo(Tab::Anim); });
    add("Ключи положения", "keyframe поставить ключ кадр", Icon::Key, [=]() { if (needObj()) goTo(Tab::Anim, "Ключи положения"); });
    add("Анимация модели (клипы)", "клип проигрывать двигается walk", Icon::Film, [=]() { if (needObj()) goTo(Tab::Anim, "Анимация модели"); });
    add("Движения с видео (перенос на персонажа)", "видео mediapipe поза захват движения человек", Icon::Rig, [=]() { if (needObj()) goTo(Tab::Object, "Движения с видео"); });
    add("Видео на экране (телевизор)", "тв телевизор экран видео эффект", Icon::Film, [=]() { if (needObj()) goTo(Tab::Object, "Видео на экране"); });

    // --- окружение и рендер
    add("Небо и время суток", "солнце закат ночь утро день звёзды", Icon::Sun, [=]() { goTo(Tab::Render, "Небо и время суток"); });
    add("Погода (дождь, снег, туман, гроза)", "дождь снег туман гроза буря мокрый", Icon::Drop, [=]() { goTo(Tab::Render, "Погода"); });
    add("Свет и тени", "тень солнце качество каскады освещение", Icon::Bulb, [=]() { goTo(Tab::Render, "Свет и тени"); });
    add("Окружение и отражения", "hdr фон небо отражение", Icon::Image, [=]() { goTo(Tab::Render, "Окружение"); });
    add("Цвет и плёнка (постобработка)", "цветокоррекция контраст зерно виньетка bloom", Icon::Palette, [=]() { goTo(Tab::Render, "Цвет и плёнка"); });
    add("Формат кадра и качество видео", "вертикальное горизонтальное квадрат разрешение битрейт качество", Icon::Image, [=]() { goTo(Tab::Render, "Формат кадра и видео"); });
    add("Экспорт: кадр PNG", "картинка скриншот сохранить снимок", Icon::Save, [=]() { startStillExport(); });
    add("Экспорт: видео MP4", "рендер ролик сохранить видео начало конец диапазон", Icon::Save, [=]() { videoRangeDialog(); });
    add("Следующий шот (Next Shot)", "шот сцена кадр камера дальше заморозить позу", Icon::Next, [=]() { nextShot(); });
    add("Библиотека поз и клипов", "поза клип удар стойка бег пресет зеркало отразить", Icon::Rig, [=]() { if (needObj()) goTo(Tab::Anim, "Библиотека поз"); });
    add("Экспорт: Roblox .rbxm", "roblox rbxm роблокс анимация модель экспорт", Icon::Save, [=]() { robloxExportMenu(); });
    add("Экспорт: анимация скелета GLB (Godot)", "godot glb экспорт кости", Icon::Save, [=]() { goTo(Tab::Render, "Экспорт"); });
    add("Камера", "кадр съёмка вид", Icon::Camera, [=]() { openCategory(2); });
    add("Вид из камеры (вкл/выкл)", "камера режим кадра", Icon::Camera, [=]() { camView_ = !camView_; });
    add("Свет (лампа, солнце, прожектор)", "лампа освещение яркость цвет", Icon::Bulb, [=]() { openCategory(3); });
    add("Звук и музыка", "аудио музыка эффекты озвучка реверб", Icon::Sound, [=]() { goTo(Tab::Audio); });
    add("Реверберация (эхо)", "reverb эхо комната", Icon::Sound, [=]() { goTo(Tab::Audio, "Реверберация"); });

    // --- вид и проект
    add("Показать объект в центре", "найти фокус приблизить", Icon::Eye, [=]() { focusSelected(); });
    add("Привязка к сетке (магнит)", "snap шаг", Icon::Snap, [=]() { snap_ = !snap_; toast(snap_ ? "Привязка включена" : "Привязка выключена"); });
    add("Сохранить проект / переименовать", "файл prismpack копия открыть сохранение", Icon::Save, [=]() { projectMenu(); });
    add("Новый проект", "создать пустой сцена", Icon::Plus, [=]() { openNewProject(); });
    add("Настройки и темы", "тема обои интерфейс масштаб папка экспорта сброс", Icon::Gear, [=]() { openSettings(); });
    add("Главный экран", "домой список проектов", Icon::Home, [=]() { goHome(); });
    (void)sel;

    modal_ = Modal();
    modal_.kind = Modal::Text;
    modal_.search = true;
    modal_.ru = lang() == Lang::RU;
    modal_.title = "Поиск функций: например «ткань», «кровь», «экспорт»";
    modal_.first = false;
    for (auto& e : c) { modal_.items.push_back(e.title); modal_.keys.push_back(e.keys); modal_.icons.push_back(e.icon); }
    auto cmds = std::make_shared<std::vector<Cmd>>(std::move(c));
    modal_.onPick = [cmds](int i) { if (i >= 0 && i < (int)cmds->size()) (*cmds)[(size_t)i].run(); };
}

// Список найденного над клавиатурой. Возвращает: индекс первой найденной строки через modal_.scroll не нужен.
void App::drawSearchResults(float bottomY, float x0, float x1) {
    Gfx& g = ui.g;
    float S = ui.S;
    std::string q = lowerUtf8(modal_.buf);
    std::vector<std::string> tok;
    {
        std::string cur;
        for (char ch : q) { if (ch == ' ') { if (!cur.empty()) tok.push_back(cur); cur.clear(); } else cur += ch; }
        if (!cur.empty()) tok.push_back(cur);
    }
    std::vector<int> hits, weak;
    for (size_t i = 0; i < modal_.items.size(); i++) {
        std::string title = lowerUtf8(modal_.items[i]);
        std::string all = title + " " + (i < modal_.keys.size() ? modal_.keys[i] : std::string());
        if (lang() == Lang::EN) {  // ищем и по английским названиям
            title += " " + lowerUtf8(tr(modal_.items[i]));
            if (i < modal_.keys.size()) all += " " + lowerUtf8(tr(modal_.keys[i]));
            all += " " + title;
        }
        bool ok = true, inTitle = true;
        for (auto& t : tok) {
            if (all.find(t) == std::string::npos) { ok = false; break; }
            if (title.find(t) == std::string::npos) inTitle = false;
        }
        if (!ok) continue;
        (inTitle ? hits : weak).push_back((int)i);
    }
    hits.insert(hits.end(), weak.begin(), weak.end());
    modal_.hits = hits;
    float top = rTop_.y + 10 * S;
    // карточка прижата к клавиатуре (достаёт большой палец) и по высоте равна содержимому
    float want = 44 * S + hits.size() * (46 * S + 3 * S) + 8 * S;
    float ch = std::max(70.f * S, std::min(bottomY - 10 * S - top, want));
    Rect card(x0, bottomY - 8 * S - ch, x1 - x0, ch);
    g.rect(card, theme::panel, 16 * S);
    g.stroke(card, theme::line, 16 * S, 1.5f * S);
    ui.zone(card);
    {
        Rect hd(card.x + 14 * S, card.y + 6 * S, card.w - 28 * S, 28 * S);
        std::string t = tok.empty() ? "Все функции — выберите или начните вводить" : (hits.empty() ? "Ничего не найдено" : "Найдено: " + std::to_string(hits.size()));
        ui.label(hd, t, 12.5f, theme::textDim, 0);
    }
    float rowH = 46 * S;
    Rect view(card.x + 8 * S, card.y + 36 * S, card.w - 16 * S, card.h - 44 * S);
    float contentH = hits.size() * (rowH + 3 * S);
    ui.beginScroll(view, modal_.scroll, contentH);
    int pick = -1;
    for (size_t k = 0; k < hits.size(); k++) {
        int i = hits[k];
        Rect rr(view.x, view.y + k * (rowH + 3 * S) - modal_.scroll.off, view.w - 6 * S, rowH);
        bool tap = false;
        ui.listRow(rr, k == 0 && !tok.empty(), &tap);
        if (ui.record) ui.rects.emplace("item:" + modal_.items[(size_t)i], rr);
        if ((size_t)i < modal_.icons.size()) g.icon(modal_.icons[(size_t)i], Rect(rr.x + 10 * S, rr.y + 9 * S, 28 * S, 28 * S), theme::accent2);
        ui.label(Rect(rr.x + 50 * S, rr.y, rr.r() - rr.x - 58 * S, rr.h), modal_.items[(size_t)i], 14.5f, theme::text, 0);
        if (tap) pick = i;
    }
    ui.endScroll();
    if (pick >= 0) {
        auto cb = modal_.onPick;
        modal_ = Modal();
        if (cb) cb(pick);
    }
}

// ------------------------------------------------------------ быстрые действия
// Полоса контекста внизу: что можно сделать с выбранным объектом. Позиция/Вращение/Масштаб переключают гизмо прямо на модели,
// повторное касание активной кнопки открывает числовую панель. У камеры: Поле зрения (число меняется свайпом), Фон, Войти.
void App::drawQuickBar(const Rect& view) {
    Object* sel = scene.find(scene.selected);
    if (!sel || placeFx_ >= 0 || home_) return;
    Gfx& g = ui.g;
    float S = ui.S;
    struct Q { std::string name; Icon icon; std::function<void()> run; bool act; int kind; int tint = 0; };  // tint: 0 обычный, 1 затемнён (#666666), 2 голубой (#5BA4CF)  // kind: 0 обычная, 1 поле зрения, 2 фон неба
    int id = sel->id;
    std::vector<Q> q;
    const bool model = sel->type == ObjType::Model;
    const bool cam = sel->type == ObjType::Camera;
    auto gz = [this](int k) {
        return [this, k]() {
            if (gizmoEff() == k) { if (tab_ == Tab::Object) tab_ = Tab::None; else goTo(Tab::Object, "Положение"); }
            else gizmoMode_ = k;
        };
    };
    // у камеры первыми идут Вращение, Поле зр., Фон, Войти; «Позиция» после них (ряд прокручивается)
    if (!cam) q.push_back({"Позиция", Icon::Move, gz(0), gizmoEff() == 0, 0});
    q.push_back({"Вращение", Icon::Rotate, gz(1), gizmoEff() == 1, 0});
    if (!cam && sel->type != ObjType::Light) q.push_back({"Масштаб", Icon::Scale, gz(2), gizmoEff() == 2, 0});
    if (cam) {
        q.push_back({"Поле зр.", Icon::Camera, [this]() { goTo(Tab::Object, "Камера"); }, false, 1});
        q.push_back({"Фон", Icon::Sun, [this]() { openSub(1, 0); }, false, 2});
        q.push_back({"Войти", Icon::Eye, [this, id]() {
            if (scene.activeCamera != id) { scene.pushUndo(); scene.activeCamera = id; }
            camView_ = !camView_;
        }, camView_, 0});
        q.push_back({"Позиция", Icon::Move, gz(0), gizmoEff() == 0, 0});
    }
    // Материал: у модели открывает две полосы; у остальных объектов затемнён (материала нет)
    if (!cam) {
        if (model) q.push_back({"Материал", Icon::Sphere, [this]() { matStrip_ = true; matPop_ = 0; moreOpen_ = addGridOpen_ = objPanelOpen_ = false; tab_ = Tab::None; }, false, 0});
        else q.push_back({"Материал", Icon::Sphere, [this]() { toast("У этого объекта нет материала"); }, false, 0, 1});
    }
    // инструменты клипа и проекта
    q.push_back({"Вырезать", Icon::Cut, [this]() { cutClipAtCursor(); }, false, 0});
    q.push_back({"Копировать", Icon::Key, [this]() { copyKeyAtCursor(); }, false, 0, 2});
    q.push_back({"Next", Icon::NextKey, [this]() { gotoNextKey(); }, false, 0});
    q.push_back({"Переименовать", Icon::Pencil, [this]() { renameSelected(); }, false, 0});
    q.push_back({"Цикл", Icon::Loop, [this]() {
        scene.pushUndo();
        scene.proj.loop = !scene.proj.loop;
        toast(scene.proj.loop ? "Цикл включён: воспроизведение идёт по кругу" : "Цикл выключен: остановка на последнем кадре");
    }, scene.proj.loop, 0});
    q.push_back({"Модели", Icon::Wire, [this]() { openCategory(0); }, false, 0});
    q.push_back({"Экспорт", Icon::Export, [this]() { exportMenu(); }, false, 0});
    if (!tlClip_.empty()) q.push_back({"Встав.", Icon::Copy, [this]() { tlPaste(curFrame()); }, false, 0});
    if (model) {
        q.push_back({"Кости", Icon::Rig, [this]() { showBones_ = true; goTo(Tab::Bones); }, false, 0});
        q.push_back({"Физика", Icon::Ball, [this]() { goTo(Tab::Physics); }, false, 0});
    }
    if (sel->type == ObjType::Effect) q.push_back({"Эффект", Icon::Flame, [this]() { goTo(Tab::Fx); }, false, 0});
    if (model && !scene.isText(*sel)) q.push_back({"Эффекты", Icon::Flame, [this]() { goTo(Tab::Fx); }, false, 0});
    if (sel->type == ObjType::Light) q.push_back({"Свет", Icon::Bulb, [this]() { goTo(Tab::Object, "Свет"); }, false, 0});
    if (cam) q.push_back({"Камера", Icon::Camera, [this]() { goTo(Tab::Object, "Камера"); }, false, 0});
    if (scene.isText(*sel)) q.push_back({"Текст", Icon::Image, [this]() { goTo(Tab::Object, "Надпись"); }, false, 0});
    q.push_back({"Анимация", Icon::Film, [this]() { goTo(Tab::Anim); }, false, 0});
    q.push_back({"Прицепить", Icon::Link, [this, id]() { attachFlow(id); }, false, 0});
    q.push_back({"Несколько", Icon::Layers, [this]() { setMultiMode(!multiMode_); }, multiMode_, 0});
    q.push_back({"Копия", Icon::Copy, [this]() { duplicateSelection(); }, false, 0});
    q.push_back({"Удалить", Icon::Trash, [this]() { deleteSelection(); }, false, 0});

    float cw = 68 * S;
    float total = q.size() * cw + 8 * S;
    ui.beginScroll(view, scrollQuick_, total, true);
    std::function<void()> fire;
    for (size_t i = 0; i < q.size(); i++) {
        Rect r(view.x + 4 * S + i * cw - scrollQuick_.off, view.y + 2 * S, cw, view.h - 4 * S);
        if (ui.record) ui.rects.emplace("quick:" + q[i].name, r);
        if (r.r() < view.x || r.x > view.r()) continue;
        if (q[i].act) g.rect(r.inset(2 * S), theme::accent.alpha(0.22f), 12 * S);
        if (q[i].kind == 0 && q[i].tint == 0) {
            if (ui.iconLabelBtn(r, q[i].icon, q[i].name, q[i].act, 11.f)) fire = q[i].run;
            continue;
        }
        if (q[i].kind == 0) {   // окрашенная кнопка: значок 20 + подпись 11, длинные слова обрезаются
            Col tc = q[i].tint == 1 ? Col::hex(0x666666) : Col::hex(0x5BA4CF);
            uint32_t zt = ui.zone(r);
            g.icon(q[i].icon, Rect(r.cx() - 10 * S, r.y + r.h * 0.12f, 20 * S, 20 * S), tc);
            g.textIn(Rect(r.x, r.y + r.h * 0.62f, r.w, r.h * 0.3f), g.fit(q[i].name, 11.f * S, r.w - 4 * S), 11.f * S, q[i].tint == 1 ? tc : theme::textDim, 1);
            if (ui.tapOn(zt, r)) fire = q[i].run;
            continue;
        }
        // кнопки с «живым» значением: сверху число или цвет, снизу подпись
        uint32_t zid = ui.zone(r);
        bool swipe = false;
        if (q[i].kind == 1) {
            if (!ui.blocked && ui.pointerDown() && ui.pressedId(zid) && ui.moved() && ui.axis() == 1) {
                ui.takeOwner(zid);
                swipe = ui.owner() == zid;
            }
            if (swipe) {
                beginEdit();
                float nv = clampf(sel->fovNow + ui.dragDx() / S * 0.25f, 8.f, 140.f);
                int cf = curFrame();
                sel->fovDeg = nv;
                if (!sel->fovKeys.empty()) {
                    bool found = false;
                    for (auto& k : sel->fovKeys) if (k.frame == cf) { k.v = nv; found = true; }
                    if (!found) { ScalarKey k; k.frame = cf; k.v = nv; sel->fovKeys.push_back(k); std::sort(sel->fovKeys.begin(), sel->fovKeys.end(), [](const ScalarKey& a, const ScalarKey& b) { return a.frame < b.frame; }); }
                }
                scene.evalCameras((float)cf);
            }
            char nb[16];
            std::snprintf(nb, sizeof nb, "%.0f°", sel->fovNow);
            g.textIn(Rect(r.x, r.y + r.h * 0.08f, r.w, r.h * 0.46f), nb, 17 * S, swipe ? theme::accent2 : theme::text, 1);
        } else {
            Rect sw(r.cx() - 11 * S, r.y + r.h * 0.12f, 22 * S, 22 * S);
            Col c(scene.render.skyTop[0], scene.render.skyTop[1], scene.render.skyTop[2], 1.f);
            g.rect(sw, c, 6 * S);
            g.stroke(sw, theme::line, 6 * S, 1.2f * S);
        }
        g.textIn(Rect(r.x, r.y + r.h * 0.62f, r.w, r.h * 0.3f), q[i].name, 11.f * S, theme::textDim, 1);
        if (!swipe && ui.tapOn(zid, r)) fire = q[i].run;
    }
    ui.endScroll();
    if (fire) fire();
}

// Подсказка в сцене, пока включён режим «несколько»: сколько выбрано и кнопка «Готово».
void App::drawMultiChip() {
    if (!multiMode_ && scene.multi.empty()) return;
    if (camView_ || placeFx_ >= 0 || home_) return;
    Gfx& g = ui.g;
    float S = ui.S;
    size_t n = scene.selection().size();
    std::string t = multiMode_ ? "Выбрано: " + std::to_string(n) + " · касайтесь объектов" : "Выбрано: " + std::to_string(n);
    float w = std::min(rVP_.w - 130 * S, (multiMode_ ? 330.f : 150.f) * S);
    if (w < 120 * S) return;
    float x = rVP_.cx() - w * 0.5f, y = rVP_.y + 64 * S;
    Rect chip(x, y, w, 36 * S);
    g.rect(chip, theme::popup, 18 * S);
    g.stroke(chip, theme::accent, 18 * S, 1.5f * S);
    ui.zone(chip);
    float bw = 76 * S;
    g.textIn(Rect(chip.x + 10 * S, chip.y, chip.w - bw - 14 * S, chip.h), g.fit(t, 12.5f * S, chip.w - bw - 20 * S), 12.5f * S, theme::text, 0);
    Rect b(chip.r() - bw - 3 * S, chip.y + 3 * S, bw, chip.h - 6 * S);
    if (ui.button(b, multiMode_ ? "Готово" : "Снять", 1, 12.5f)) {
        if (multiMode_) setMultiMode(false);
        else { scene.selected = -1; scene.multi.clear(); }
    }
}

}  // namespace eng
