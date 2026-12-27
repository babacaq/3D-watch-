// Сцена PrismLab: объекты, ключевые кадры, прицепление/отцепление, эффекты, сохранение проекта.
// Здесь нет OpenGL: сцену можно тестировать без графики.
#pragma once
#include <functional>
#include <map>
#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "audio.h"
#include "fracture.h"
#include "animator.h"
#include "math3d.h"
#include "model.h"
#include "particles.h"
#include "r6.h"
#include "video.h"

namespace eng {

struct Json;

enum class ObjType { Model = 0, Light = 1, Camera = 2, Effect = 3 };
enum class LightKind { Sun = 0, Point = 1, Spot = 2 };
enum class FxKind { Fire = 0, Smoke = 1, Muzzle = 2, Explosion = 3, Sparks = 4, Blood = 5, Glass = 6, Break = 7, Lightning = 8, Shockwave = 9, Aura = 10, Slash = 11, Portal = 12, Dust = 13 };
constexpr int kFxKinds = 14;
// Вспышка выстрела: 0 пистолет, 1 дробовик, 2 автомат. Кровь: 0 брызги (удар), 1 течёт (рана).
constexpr int kMuzzleVariants = 3;

// Кривая замедления сегмента между ключами: ease 0 линейная, 1 плавная, 2 ступенька, 3 кубическая Безье с
// касательными (x1,y1,x2,y2) как в CSS cubic-bezier: x - доля времени сегмента, y - доля значения (может выходить за 0..1).
inline float bezierEase(const float* bz, float t) {
    t = t < 0.f ? 0.f : (t > 1.f ? 1.f : t);
    const float x1 = bz[0], y1 = bz[1], x2 = bz[2], y2 = bz[3];
    auto X = [&](float s) { float a = 1.f - s; return 3.f * a * a * s * x1 + 3.f * a * s * s * x2 + s * s * s; };
    auto Y = [&](float s) { float a = 1.f - s; return 3.f * a * a * s * y1 + 3.f * a * s * s * y2 + s * s * s; };
    float lo = 0.f, hi = 1.f, s = t;
    for (int i = 0; i < 28; i++) {   // X(s) монотонна при x1,x2 в 0..1: делим отрезок пополам
        s = (lo + hi) * 0.5f;
        if (X(s) < t) lo = s; else hi = s;
    }
    return Y(s);
}
inline float easeCurve(int ease, const float* bz, float t) {
    if (ease == 2) return 0.f;
    if (ease == 1) return t * t * (3.f - 2.f * t);
    if (ease == 3 && bz) return bezierEase(bz, t);
    return t;
}
// Пресеты кривых для ключей (graph editor): линейная, плавная (Ease In-Out), резкий удар (Ease Out).
struct EasePreset { int ease; float bz[4]; };
inline EasePreset easePreset(int i) {
    switch (i) {
        case 0: return {0, {0.f, 0.f, 1.f, 1.f}};
        case 1: return {3, {0.42f, 0.f, 0.58f, 1.f}};
        case 2: return {3, {0.05f, 0.85f, 0.25f, 1.f}};
        default: return {2, {0.f, 0.f, 1.f, 1.f}};
    }
}

struct TKey {
    int frame = 1;
    Vec3 t, r, s{1, 1, 1};  // r - углы Эйлера XYZ в радианах (как в Blender)
    int ease = 1;           // интерполяция до следующего ключа: 0 линейная, 1 плавная, 2 ступенька, 3 Безье (см. bz)
    float bz[4] = {0.42f, 0.f, 0.58f, 1.f};
};
struct ParentKey {
    int frame = 1;
    int parent = -1;  // id объекта-родителя, -1 = отцеплен
    int node = -1;    // узел (кость) модели-родителя или -1
    Mat4 offset;      // положение относительно точки прицепления
};
struct ClipKey {
    int frame = 1;
    int clip = -1;  // -1 = поза покоя
    float speed = 1.f;
    bool loop = true;
};
struct VisKey {
    int frame = 1;
    bool visible = true;
};

// Поза кости: поправка к позе клипа (или позе покоя) в пространстве родителя кости.
struct BoneKey {
    int frame = 1;
    Vec3 t;
    Quat r;
    int ease = 1;
    float bz[4] = {0.42f, 0.f, 0.58f, 1.f};
};
struct BoneTrack {
    int node = -1;
    std::vector<BoneKey> keys;
};

// IK-контроллер кости. kind 0: двухзвенный (бедро-колено-стопа, плечо-локоть-кисть) с целью и полюсом (Pole Target);
// kind 1: Aim / Look-At - одна кость `root` разворачивается на цель. target и pole задаются в МИРОВЫХ координатах.
// Ключ материала объекта: цвет, металличность, шероховатость и прозрачность (0-100) меняются во времени вместе.
struct MatKey {
    int frame = 1;
    float color[3] = {1, 1, 1};
    float metallic = 0.f, roughness = 0.5f, transp = 0.f;
};
// Материал отдельного слота (меша): свои цвет/металличность/шероховатость/прозрачность и своя картинка вместо текстуры.
struct MeshMat {
    int mesh = 0;
    bool tint = false;                 // true: параметры ниже заменяют материал меша
    float color[3] = {1, 1, 1};
    float metallic = 0.f, roughness = 0.5f, transp = 0.f;
    std::string texPath;               // непустой: картинка вместо текстуры меша
};

struct IkKey {
    int frame = 1;
    Vec3 target, pole;
};
struct IkChain {
    bool enabled = false;
    int kind = 0;
    int root = -1, mid = -1, tip = -1;
    Vec3 target, pole;
    float weight = 1.f;
    std::vector<IkKey> keys;
};

// Именованный клип на дорожке персонажа (кадры включительно)
struct GameClip { int id = 0; std::string name; int start = 1, end = 1; };

// Эффективная IK-цепочка: только кости самой конечности (не корень, таз и торс).
struct IkLimb {
    bool ok = false;
    int root = -1, mid = -1;   // mid < 0 - конечность из одной кости
    int endNode = -1;          // кость, несущая конец цепочки
    Vec3 endLocal;             // конец цепочки в пространстве endNode
};

// Физика твёрдого тела: включается с выбранного кадра, до него объект идёт по ключам.
// Движение отдельного меша модели: ключи позиции/поворота/масштаба (TKey: t - смещение в мировых осях, r - Эйлер, s - масштаб) и упрощённая физика.
struct MeshPhys {
    bool enabled = false;
    int start = 1;          // кадр, с которого меш отпускается и падает
    int shape = 0;          // 0 коробка по габаритам меша, 1 шар
    float bounce = 0.3f, friction = 0.6f;
    bool inherit = true;    // подхватить скорость, с которой меш двигался по ключам/анимации
    bool collide = true;    // сталкиваться со статичными препятствиями (объекты с физикой «препятствие»)
    Vec3 vel;               // добавочная скорость, м/с
};
struct MeshXf {
    int mesh = 0;
    std::vector<TKey> keys;
    MeshPhys phys;
    int bakedFrom = 0;      // с какого кадра ключи созданы запеканием физики (0 - нет)
};

// Тело меша для физики «вживую» (при Play): коробка по габаритам. В проект не сохраняется и в ключи не пишется.
struct MeshBody {
    int obj = -1, mesh = -1;
    bool released = false;           // уже отпущен и падает
    bool rest = false;               // улёгся
    bool hasPrev = false;            // есть положение до отпускания (для скорости анимации)
    float lastFrame = -1e9f;         // последний просчитанный кадр: перемотка назад возвращает меш на место
    int startFrame = 1;
    Vec3 pos, vel, rot, spin, half;  // центр, скорость, поворот (Эйлер), вращение, полуразмеры коробки
    Vec3 scale{1, 1, 1};
    Vec3 prev;
    float prevDt = 0.f;
    std::vector<std::pair<Vec3, Vec3>> obst;   // AABB других объектов (min, max)
};
Vec3 skinVertex(const Vertex& v, const std::vector<Mat4>& jointMat);   // вершина в позе скелета
constexpr int kMeshBakeMaxFrames = 250;                  // «Запечь в ключи»: не длиннее
constexpr float kMeshMinHalf = 0.025f;                   // коробка не тоньше 0.05
void meshBodyStep(MeshBody& b, const MeshPhys& p, float h);   // один шаг: тяжесть, пол Y=0, AABB препятствий

struct PhysProps {
    bool enabled = false;
    int kind = 0;        // 0 падает и сталкивается, 1 неподвижное препятствие (пол, стена)
    int shape = 0;       // 0 коробка по габаритам модели, 1 шар
    float mass = 1.f, bounce = 0.3f, friction = 0.6f;
    int start = 1;       // кадр включения (ключ «вкл»)
    int end = 0;         // кадр выключения (ключ «выкл»); 0 - не выключать. После него объект снова идёт по ключам
    bool inherit = true; // подхватить скорость, с которой объект двигался по ключам
    Vec3 vel;            // добавочная начальная скорость, м/с
    Vec3 spin;           // добавочное вращение, рад/с
};

// Рэгдолл: кости скелета становятся твёрдыми телами на шарнирах и падают с выбранного кадра.
struct RagdollProps {
    bool enabled = false;
    int start = 1;          // кадр включения
    int end = 0;            // кадр выключения: после него тело снова идёт по анимации (0 - не выключать)
    float mass = 60.f;      // общая масса, кг
    float friction = 0.8f, bounce = 0.05f;
    float limit = 70.f;     // предел сгиба суставов, градусы
    float thick = 1.f;      // толщина тел-костей
    bool inherit = true;    // подхватить скорость, с которой шла анимация
    Vec3 push;              // добавочный толчок, м/с (мировые оси)
};

// Вторичная физика: предмет, прицепленный к кости (оружие на спине, сумка), качается по инерции.
struct SecondaryProps {
    bool enabled = false;
    int start = 0, end = 0;  // окно действия по кадрам (end 0 - до конца)
    float stiffness = 40.f;  // возвращающая сила
    float damping = 5.f;
    float gravity = 0.5f;    // провисание вниз
    float amount = 1.f;      // доля размаха
};

// Ткань / пружины вершин для меша без костей (плащ, волосы, флаг).
struct ClothProps {
    bool enabled = false;
    int start = 0, end = 0;  // окно действия по кадрам: вне него ткань - обычный неподвижный меш (end 0 - до конца)
    int pinSide = 0;         // 0 закреплена верхняя часть, 1 нижняя
    float pin = 0.12f;       // доля высоты, которая закреплена
    float stiffness = 0.8f;  // жёсткость связей 0..1
    float shape = 0.12f;     // возврат к исходной форме (пружины вершин)
    float damping = 0.03f;
    float gravity = 1.f;
    float wind = 0.f;        // м/с
    float windDir = 0.f;     // направление ветра, градусы вокруг Y
    bool collide = true;     // ткань не проходит сквозь тело (капсулы по костям персонажа)
    float margin = 0.008f;   // зазор между тканью и телом, м (толщина одежды)
    std::vector<int> meshes; // индексы мешей, на которые действует ткань; пусто = все части без скелета
};

// Деформированные копии мешей объекта (ткань); GL-буферы заводит и обновляет рендерер.
struct ClothRt {
    std::vector<MeshData> meshes;  // по индексу меша модели; без вершин = не ткань
    std::vector<std::vector<Vec3>> restPn;  // нормали сваренных частиц в исходной форме (чтобы сохранить жёсткие рёбра и блеск материала)
    bool dirty = false;
    ClothRt() = default;
    ClothRt(const ClothRt&) = delete;
    ClothRt& operator=(const ClothRt&) = delete;
    ~ClothRt() { for (auto& m : meshes) m.release(); }
};

// Видео на экране (телевизор, видео-панель). Кадры лежат в пакете .pvid в папке приложения.
struct VideoSettings {
    std::string path;     // пакет кадров; пусто - видео не выбрано
    std::string label;    // имя исходного файла для показа
    int start = 1;        // кадр анимации, с которого идёт видео (до него экран выключен)
    bool loop = true;
    float speed = 1.f;
    int fx = 1;           // VideoFx: экранный эффект
    float fxAmount = 0.7f;
    float glow = 1.6f;    // яркость свечения экрана
    bool spill = true;    // экран подсвечивает комнату цветом картинки
    bool audio = true;    // звук из видео (если он есть в файле) идёт из телевизора
    float audioVol = 1.f;
    float audioSend = 0.3f;     // сколько звука телевизора уходит в реверберацию
    bool audioSpatial = true;   // громкость и панорама зависят от положения телевизора относительно камеры
};

// Кровь на одежде: параметр bloodProgress (0..1) ставится ключами на шкале; шейдер смешивает текстуру одежды с маской крови.
struct BloodSettings {
    float progress = 0.f;      // значение, пока нет ключей
    float color[3] = {0.24f, 0.007f, 0.011f};
    float scale = 3.f;         // размер пятен
    float seed = 1.f;          // другой рисунок пятен
    float ox = 0.5f, oy = 0.5f;  // откуда расходится кровь (на развёртке текстуры)
    float dry = 0.1f;          // 0 - свежая, блестящая; 1 - тёмная, засохшая
    float gloss = 0.85f;       // блеск свежей крови
    std::string maskPath;      // PNG с брызгами (канал R); пусто - процедурная маска
    int target = -1;           // индекс текстуры модели, на которую ложится кровь; -1 - на все с текстурой
};
struct ScalarKey { int frame = 1; float v = 0.f; int ease = 1; };  // ease: 0 линейно, 1 плавно, 2 ступенькой
struct TexKey { int frame = 1; int slot = 0; };                    // slot 0 - исходная текстура, 1.. - из texSlots
// Ключ картинки из галереи (кнопка «Текстура»): ступенчатый. mesh -1 - весь объект; пустой path - исходная текстура модели.
struct TexPathKey { int frame = 1; int mesh = -1; std::string path; };

// Окно действия физики по ключам «вкл» / «выкл»: в кадре f система работает, если f >= start и (end == 0 или f < end).
inline bool physWindow(bool enabled, int start, int end, float f) { return enabled && f >= (float)start && (end <= 0 || f < (float)end); }

struct Object {
    int id = 0;
    std::string name;
    ObjType type = ObjType::Model;
    bool visible = true;
    bool locked = false;
    Vec3 t, r, s{1, 1, 1};  // базовое положение (если нет ключей)
    std::vector<TKey> keys;
    std::vector<ParentKey> parents;
    std::vector<ClipKey> clipKeys;
    std::vector<VisKey> visKeys;

    // Model
    int model = -1;
    Mat4 fit;  // нормализация модели (2 м по наибольшему размеру, ноги на земле)
    bool matOverride = false;
    std::vector<MeshXf> meshXf;  // движение отдельных мешей (ключи + физика меша)
    std::vector<Mat4> meshM;     // рантайм: мировая поправка каждого меша на текущем кадре (пусто - нет смещений); не сохраняется
    std::vector<int> hideMesh;  // индексы мешей модели, скрытых глазком в списке (на объект не влияет)
    bool meshHidden(int mi) const { return std::find(hideMesh.begin(), hideMesh.end(), mi) != hideMesh.end(); }
    float color[3] = {0.8f, 0.8f, 0.8f};
    float metallic = 0.f, roughness = 0.5f, emission = 0.f;
    bool castShadow = true;
    bool glass = false;         // стекло: прозрачное, с отражениями; цвет — оттенок
    float glassAlpha = 0.16f;   // прозрачность стекла (0 — почти невидимое)
    float normalMul = 1.f;      // сила карты нормалей модели (1 - как в файле)
    VideoSettings video;        // у телевизора / видео-экрана
    float videoAvg[3] = {0, 0, 0};  // средний цвет кадра (для подсветки); не сохраняется
    BloodSettings blood;
    std::vector<ScalarKey> bloodKeys;
    float bloodNow = 0.f;       // значение bloodProgress на текущем кадре
    std::vector<std::string> texSlots;  // картинки для смены текстуры (PNG/JPG)
    std::vector<TexKey> texKeys;
    int swapTex = -1;           // какая текстура модели заменяется
    int texNow = 0;             // выбранный слот на текущем кадре
    float videoOn = 0.f;        // экран включён на этом кадре
    long long videoSig = -2;    // что сейчас залито в текстуру

    // Light
    LightKind light = LightKind::Point;
    float lcolor[3] = {1.f, 0.95f, 0.9f};
    float energy = 20.f;
    float lradius = 8.f;
    float lfall = 2.f;       // затухание с расстоянием: 2 - физическое, меньше - свет уходит дальше, больше - быстрее гаснет
    float spotAngle = 30.f;  // фонарик: половина угла конуса, градусы
    float spotSoft = 0.3f;   // мягкость края 0..1
    float beam = 0.25f;      // фонарик: видимость луча в воздухе 0..1

    // Camera
    float fovDeg = 40.f;
    std::vector<ScalarKey> fovKeys;   // угол обзора по ключам (наезд/отъезд зумом)
    float fovNow = 40.f;              // значение на текущем кадре (вычисляется)
    // кинополосы (letterbox): формат 0 - 16:9, 1 - 2.39:1, 2 - 4:3; lbPass - непрозрачность полос во вьюпорте (паспарту 0.5..1);
    // lbKeys - появление/исчезновение полос по ключам (0 - нет полос, 1 - полные), без ключей полосы всегда полные
    bool lbOn = false;
    int lbFormat = 0;
    float lbPass = 0.85f;
    std::vector<ScalarKey> lbKeys;
    float lbNow = 0.f;                // степень полос на текущем кадре 0..1 (вычисляется)
    int lookAtId = -1;                // камера всегда смотрит на этот объект (-1 - нет)
    float shake = 0.f;                // тряска камеры 0..1 (кадры, взрывы, бег с рук)
    float shakeSpeed = 1.f;           // скорость тряски

    // Effect
    FxKind fx = FxKind::Fire;
    int fxStart = 1, fxEnd = 120;
    float fxScale = 1.f;
    int fxRate = 0;  // вспышка: интервал между выстрелами в кадрах (0 = один выстрел)
    int fxVariant = 0;    // вспышка: пистолет/дробовик/автомат; кровь: брызги/течёт
    float fxPower = 1.f;  // сила взрыва, давление крови, яркость вспышки
    bool fxPush = true;   // взрыв толкает объекты с физикой
    int fxTarget = -1;    // стекло / разрушение: объект, который разбивается (-1 — условная панель в точке эффекта)
    int fxCount = 24;     // разрушение: на сколько кусков
    float fxFocus = 0.7f; // разрушение: у точки удара куски мельче (0..1)
    float fxBounce = 0.25f, fxFriction = 0.6f;  // разрушение: упругость и трение кусков
    float fxColor[3] = {0.5f, 0.75f, 1.f};      // цвет VFX (молния, волна, аура, росчерк, портал)

    // Физика и кости
    PhysProps phys;
    RagdollProps rag;
    SecondaryProps sec;
    ClothProps cloth;
    std::vector<BoneTrack> boneTracks;
    std::vector<IkChain> ik;
    std::vector<MatKey> matKeys;       // ключи материала всего объекта
    std::vector<MeshMat> meshMat;      // материалы отдельных слотов
    std::string texOverride;           // картинка вместо текстур всех мешей (напрямую из галереи)
    const MeshMat* meshMatFor(int mi) const { for (const auto& m : meshMat) if (m.mesh == mi) return &m; return nullptr; }
    std::vector<TexPathKey> texPathKeys;                     // ключи картинки по кадрам
    std::vector<GameClip> gameClips;                         // именованные клипы (пусто - один общий блок)
    int gameClipNext = 1;
    const GameClip* clipAt(float f) const {
        for (const auto& c : gameClips) if (f >= (float)c.start - 0.001f && f <= (float)c.end + 0.001f) return &c;
        return nullptr;
    }
    // часть дорожки, принадлежащая клипу кадра f; false - внутри клипа у дорожки нет ключей
    template <class K> bool keyWindow(const std::vector<K>& k, float f, size_t& lo, size_t& hi) const {
        lo = 0; hi = k.size();
        const GameClip* c = clipAt(f);
        if (!c) return true;
        size_t a = 0;
        while (a < k.size() && k[a].frame < c->start) a++;
        size_t b = a;
        while (b < k.size() && k[b].frame <= c->end) b++;
        if (a == b) return false;
        lo = a; hi = b;
        return true;
    }
    std::vector<std::pair<int, std::string>> texNowPath;     // что показывают ключи на текущем кадре (mesh, path)
    int texPendMesh = -2, texPendFrame = 0;                  // картинка загружена при ключах, но ромбиком ещё не записана
    std::string texPendPath;
    bool hasTexPathKeys(int target) const { for (const auto& k : texPathKeys) if (k.mesh == target) return true; return false; }
    std::string texTargetPath(int target) const;             // картинка цели (слот или весь объект) сейчас
    std::string texPathFor(int mi) const { std::string p = texTargetPath(mi); return p.empty() ? texTargetPath(-1) : p; }

    // ---- вычисляется при evaluate() ----
    Mat4 world;
    bool visibleNow = true;
    std::unique_ptr<Animator> anim;
    std::unique_ptr<ClothRt> clothRt;
    float fxAcc[3] = {0, 0, 0};
};

// Погода: сила (0..1) можно менять по ключам, например дождь начинается на 30-м кадре.
enum class Weather { None = 0, Rain = 1, Snow = 2, Fog = 3, Storm = 4, Sand = 5 };
struct WeatherKey { int frame = 1; float amount = 1.f; };
// ---- FX-клипы на таймлайне: временные эффекты движка с началом/концом, силой и плавным появлением/затуханием
enum FxClipKind { FXC_MOTION_BLUR = 0, FXC_DOF, FXC_SHAKE, FXC_FLASH, FXC_BARS, FXC_STAINS, FXC_VIGNETTE, FXC_GLOW, FXC_DESAT, FXC_FADE, FXC_COUNT };
struct FxClip {
    int id = 0, kind = 0;
    int start = 1, end = 24;         // кадры (включительно)
    float strength = 1.f;            // 0..1
    int fadeIn = 4, fadeOut = 4;     // кадры плавного нарастания и затухания
    std::string name;                // своё имя блока (пусто - по виду эффекта)
};
// Сила клипа на кадре f (0, если клип не активен): ступенька с линейными краями Fade In / Fade Out, умноженная на strength.
inline float fxClipEnv(const FxClip& c, float f) {
    if (f < (float)c.start || f > (float)c.end) return 0.f;
    float w = 1.f;
    if (c.fadeIn > 0) w = std::min(w, (f - (float)c.start + 1.f) / (float)(c.fadeIn + 1));
    if (c.fadeOut > 0) w = std::min(w, ((float)c.end - f + 1.f) / (float)(c.fadeOut + 1));
    return std::max(0.f, std::min(1.f, w)) * std::max(0.f, std::min(1.f, c.strength));
}
// Суммарное действие клипов на текущем кадре (вычисляется в Scene::evaluate, не сохраняется)
struct FxNow { float v[FXC_COUNT] = {0}; bool any() const { for (float x : v) if (x > 0.001f) return true; return false; } };

struct TodKey { int frame = 1; float hours = 12.f; };  // время суток, часы; между ключами время идёт вперёд (18 -> 6 через ночь)

// Звуковая дорожка: файл (WAV, Java переводит mp3/m4a/ogg), положение на шкале, обрезка, громкость, фейды.
struct SoundClip {
    int id = 0;
    std::string name, path;
    int start = 1;                  // кадр, с которого звучит
    float trimIn = 0.f;             // обрезка слева, с файла
    float trimOut = 0.f;            // конец куска, с файла; 0 - до конца файла
    float volume = 1.f, fadeIn = 0.f, fadeOut = 0.f;
    bool loop = false;              // повторять до конца сцены
    bool mute = false;
    float send = 0.3f;              // сколько звука уходит в реверберацию
    bool spatial = false;           // звук «из точки»: объект object (громкость и панорама относительно камеры)
    int object = -1;
};

// Реверберация проекта. dynamic: размер и время затухания берутся из размеров сцены, а доля отражений растёт с расстоянием до источника.
struct ReverbSettings {
    bool on = false;
    bool dynamic = true;
    float room = 0.5f;      // 0..1 размер комнаты (если не dynamic)
    float decay = 1.6f;     // время затухания, с (если не dynamic)
    float damping = 0.5f;
    float wet = 0.35f;
    float predelay = 0.02f;
    float width = 1.f;
};

struct AudioListener {
    Vec3 pos{0, 1.5f, 5.f};
    Vec3 right{1, 0, 0};
};

struct RenderSettings {
    float exposure = 0.f;  // EV
    float contrast = 1.05f, saturation = 1.08f;
    bool ao = true;
    float aoStrength = 1.f;
    bool bloom = true;
    float bloomStrength = 0.25f;
    bool shadows = true;
    float shadowSoft = 1.f;
    bool contactShadows = true;  // мелкие тени у самой земли и в щелях
    int shadowRes = 2048;
    float skyBrightness = 0.6f;
    bool todOn = false;      // небо и свет по времени суток
    float tod = 12.f;        // время суток, часы 0..24 (значение без ключей)
    std::vector<TodKey> todKeys;
    int weather = 0;         // Weather
    float weatherAmount = 0.7f, weatherWind = 3.f;  // сила 0..1; ветер, м/с (направление - по оси X)
    std::vector<WeatherKey> weatherKeys;
    float todNow = 12.f, weatherNow = 0.f;  // значения на текущем кадре (не сохраняются)
    float skyTop[3] = {0.22f, 0.42f, 0.85f};
    float skyHorizon[3] = {0.78f, 0.84f, 0.92f};
    float skyGround[3] = {0.20f, 0.19f, 0.18f};
    bool floor = true;
    float floorColor[3] = {0.36f, 0.36f, 0.38f};
    float floorRoughness = 0.7f;
    bool vignette = true;
    float rim = 0.5f;        // контровой свет по краям в цвет ближайших ламп, 0 - выключен
    float specGain = 1.f;    // яркость бликов от ламп
    bool dfog = false;       // атмосферный туман (по расстоянию)
    float dfogColor[3] = {0.015f, 0.02f, 0.035f};
    float dfogDensity = 0.9f, dfogRange = 14.f;   // плотность 0..1; дальность, м
    int exportW = 1080, exportH = 1920;  // формат кадра: вертикальный по умолчанию, можно горизонтальный
    int stillSamples = 24;  // проходов накопления для скриншота
    int videoSamples = 3;   // проходов накопления на кадр видео
    int videoBitrateMbps = 16;
    // ---- постобработка. Размытие движения и глубина резкости: отдельные переключатели для вьюпорта (выкл. - экономия батареи) и экспорта
    bool mbView = false, dofView = false;
    bool mbExport = true, dofExport = true;
    float mbShutter = 0.5f;      // угол затвора / 360: доля кадра, за которую «открыт» затвор
    float mbStrength = 1.f;
    std::vector<ScalarKey> mbKeys;   // ключи силы размытия по кадрам; 0 - эффект полностью выключен на этом кадре
    int mbSamples = 8;           // 6..8 выборок вдоль вектора скорости
    float dofFStop = 2.8f;       // диафрагма (чем меньше число, тем сильнее размытие)
    float dofFocus = 5.f;        // дистанция фокуса, м (когда нет автофокуса)
    bool dofAuto = false;        // автофокус на объекте или кости (dofTarget/dofBone)
    int dofTarget = -1, dofBone = -1;
    int dofSamples = 10;         // 8..12 точек по спирали
    // ---- видео-референс: картинка камеры из видеофайла позади сцены или поверх неё
    bool vrShow = false;
    std::string vrPath;          // пакет кадров .pvid
    std::string vrLabel;
    float vrOffset = 0;          // сдвиг по таймлайну, кадры
    float vrOpacity = 1.f;
    int vrMode = 0;              // 0 фон (позади сцены), 1 поверх сцены
    bool vrFit = true;           // true - вписать с сохранением пропорций, false - заполнить
    // положение видео в кадре (жесты во вьюпорте в режиме «Поверх сцены»): сдвиг в долях кадра, масштаб, поворот
    float vrOffX = 0.f, vrOffY = 0.f;   // от центра, доли ширины/высоты кадра; Y растёт вниз
    float vrScale = 1.f;
    float vrRot = 0.f;                  // радианы, по часовой стрелке
    bool vrFlipX = false, vrFlipY = false;
    int vrRot90 = 0;                    // поворот кнопкой «Поворот 90°», 0..3
    bool vrLocked = false;              // «Зафиксировать видео»: касания проходят сквозь него в 3D-сцену
    // FX-клипы («+» на таймлайне)
    std::vector<FxClip> fxClips;
    int fxClipNext = 1;
};

struct ProjectSettings {
    int fps = 24;
    int frameStart = 1, frameEnd = 120;
    bool loop = true;  // воспроизведение по кругу (кнопка «Цикл»); выключено - останавливается на последнем кадре
};

// Копия всех ключей объекта (для перетаскивания клипа: каждый шаг считается от исходного состояния)
struct ObjKeys {
    bool valid = false;
    int frameEnd = 0;
    std::vector<TKey> keys; std::vector<BoneTrack> boneTracks; std::vector<IkChain> ik; std::vector<MeshXf> meshXf; std::vector<MatKey> matKeys;
    std::vector<TexPathKey> texPathKeys; std::vector<TexKey> texKeys; std::vector<ClipKey> clipKeys; std::vector<ScalarKey> bloodKeys, fovKeys, lbKeys;
    std::vector<ParentKey> parents; std::vector<VisKey> visKeys; std::vector<GameClip> gameClips;
};

class Scene {
public:
    Scene();

    // ---- данные ----
    struct ModelEntry {
        std::unique_ptr<Model> model;
        std::string source;  // путь к файлу или "prim:cube"
    };
    std::vector<ModelEntry> models;
    std::vector<std::unique_ptr<Object>> objects;
    ProjectSettings proj;
    RenderSettings render;
    int selected = -1;
    std::vector<int> multi;  // дополнительно выделенные объекты (основной - selected); в проект не сохраняется
    bool isSel(int id) const { return id >= 0 && (id == selected || std::find(multi.begin(), multi.end(), id) != multi.end()); }
    std::vector<int> selection() const {  // все выделенные: основной первым
        std::vector<int> v;
        if (selected >= 0 && find(selected)) v.push_back(selected);
        for (int id : multi) if (id != selected && find(id) && std::find(v.begin(), v.end(), id) == v.end()) v.push_back(id);
        return v;
    }
    int activeCamera = -1;
    std::string name = "Untitled";
    std::vector<SoundClip> sounds;
    ReverbSettings reverb;
    float masterVolume = 1.f;
    bool autoKey = false;
    std::function<std::unique_ptr<Model>(const std::string& source)> modelLoader;  // для загрузки проекта

    Object* find(int id);
    const Object* find(int id) const;
    int indexOf(int id) const;

    // ---- создание ----
    void clear();         // новая сцена: солнце + камера
    void initDefault();
    int addModel(std::unique_ptr<Model> m, const std::string& source, const std::string& name);
    int addText(const std::string& text, uint32_t rgb);  // 3D-надпись: плоскость с текстом
    bool setText(int id, const std::string& text, uint32_t rgb);
    bool isText(const Object& o) const;
    uint32_t textColor(const Object& o) const;
    std::string textOf(const Object& o) const;
    int addPrimitive(const std::string& kind);  // cube, sphere, plane, cylinder, cone, r6
    // Видео -> R6: ключи костей из точек позы (pose_world_landmarks). Возвращает число ключевых кадров, 0 при ошибке.
    void evalMaterialKeys(float f);
    void evalCameras(float f);
    void evalFxClips(float f);
    // полосы активной камеры для кадра с пропорциями outAspect (ширина/высота): доля высоты сверху и снизу, доля ширины по бокам, паспарту
    bool letterboxFor(float outAspect, float& barV, float& barH, float& pass) const;
    static float letterboxAspect(int format) { return format == 1 ? 2.39f : format == 2 ? 4.f / 3.f : 16.f / 9.f; }
    static float sampleScalarKeys(const std::vector<ScalarKey>& k, float f, float def);   // bloodProgress и смена текстуры на кадре f
    int applyPoseToR6(int id, const PoseClip& clip, int startFrame, std::string* err = nullptr, float follow = 0.8f);  // follow 1 = без сглаживания
    static std::unique_ptr<Model> primitiveModel(const std::string& kind, std::string* title = nullptr);
    void setWorld(int id, const Mat4& W);       // положение в мире (с учётом родителя), с ключами
    int addLight(LightKind k);
    int addCamera();
    int addEffect(FxKind k);
    FxNow fxNow;   // FX-клипы на текущем кадре
    int addFxClip(int kind, int start, int end);             // id нового клипа
    FxClip* fxClipById(int id);
    bool removeFxClip(int id);
    static const char* fxClipName(int kind);
    static float fxClipDefaultStrength(int kind);
    int addGlass();
    int addVideoScreen(bool tv);  // телевизор или тонкая видео-панель
    bool setVideo(int id, const std::string& packPath, const std::string& label, std::string* err = nullptr);
    void updateVideos(float frame);  // кадр видео и экранный эффект на текущем кадре
    // разрушение: все треугольники модели в мировых координатах в текущей позе (цвет из материала и текстуры)
    bool fractureSource(const Object& target, std::vector<FracTri>& out) const;
    // кадр первого удара по объекту: он сам или другой предмет рядом резко теряет скорость (падение, удар об стену). Возвращает точку, направление и скорость удара; сцена возвращается на текущий кадр
    bool findImpactFrame(int objId, int& frame, Vec3* where = nullptr, Vec3* dir = nullptr, float* speed = nullptr);
    bool glassPane(const Object& e, Vec3& c, Vec3& u, Vec3& v, Vec3& n, float& hu, float& hv) const;
    int duplicate(int id);
    void remove(int id);
    void rename(int id, const std::string& name);

    // ---- звук ----
    int addSound(const std::string& path, const std::string& name);
    SoundClip* findSound(int id);
    const SoundClip* findSound(int id) const;
    void removeSound(int id);
    int splitSound(int id, int frame);                 // разрезать дорожку на кадре; возвращает id второй половины или -1
    double soundSeconds(const SoundClip& c) const;     // длительность куска на шкале (для цикла - до конца сцены)
    double fileSeconds(const SoundClip& c) const;      // длина файла
    bool hasAudio() const;                             // есть ли что слушать (дорожки или звук телевизоров)
    void buildMix(MixState& st, const AudioListener& l) const;  // положение источников берётся с текущего вычисленного кадра
    void roomEstimate(float& rt60, float& size) const;  // динамическая реверберация: по габаритам сцены
    double frameSeconds(float frame) const { return (frame - 1.f) / (double)std::max(1, proj.fps); }

    // ---- вычисление кадра ----
    void evaluate(float frame);
    void evalEnvironment(float frame);  // время суток и сила погоды на кадре  // положения, позы скелетов, видимость
    float frame() const { return frame_; }
    const Mat4& modelMatrix(const Object& o, Mat4& tmp) const { tmp = o.world * o.fit; return tmp; }

    // ---- ключи и прицепление ----
    bool insertKey(int id, int frame);
    bool deleteKey(int id, int frame);
    bool hasKeyAt(const Object& o, int frame) const;
    // любые ключи на кадре в области выбора: bone >= 0 - только кость, mesh >= 0 - только меш, иначе всё у объекта
    bool hasAnyKeyAt(const Object& o, int frame, int bone, int mesh) const;
    bool hasAttachKeyAt(const Object& o, int frame) const;       // на кадре ключ самого прицепления
    bool deleteKeysAt(int id, int frame, int bone, int mesh, bool includeAttach);
    void setLocal(int id, Vec3 t, Vec3 r, Vec3 s);  // правка с авто-ключом; для прицеплённых - смещение относительно родителя
    void localTRS(const Object& o, Vec3& t, Vec3& r, Vec3& s) const;  // то, что показывается в панели
    // snap: в точку кости, поворот и размер прежние. activeFrom < frame: прицеп действует уже с этого кадра (с тем же смещением),
    // как будто предмет с самого начала в руке.
    bool attach(int child, int parent, int node, int frame, bool snap = false, int activeFrom = -1);
    bool attachPointWorld(const Object& o, Vec3& p) const;  // точка прицепления на текущем кадре (если прицеплен)
    bool detach(int child, int frame);
    int toggleParentKey(int child, int frame);   // 1 - ключ привязки записан, -1 - убран, 0 - нет объекта
    bool isAttached(const Object& o, float frame) const;
    const ParentKey* activeParent(const Object& o, float frame) const;
    void setClip(int id, int frame, int clip, float speed, bool loop);

    // ---- кости ----
    bool boneDeltaAt(const Object& o, int node, float f, Vec3& t, Quat& r) const;
    bool boneHasKey(const Object& o, int node, int frame) const;
    bool setBoneKey(int id, int node, int frame, Vec3 t, Quat r);
    bool deleteBoneKey(int id, int node, int frame);
    void clearBone(int id, int node);
    int boneCount(const Object& o) const;                        // сколько костей в скелете модели
    std::vector<int> boneNodes(const Object& o) const;           // только настоящие суставы: узлы с геометрией не считаются
    int boneParent(const Object& o, int node) const;             // ближайший предок-сустав или -1
    // Поза кости по движению гизмо в мировых осях: вращение rw и сдвиг worldMove относительно позы (t0, d0) в момент нажатия.
    bool boneFromWorld(const Object& o, int node, const Quat& rw, const Vec3& worldMove, const Vec3& t0, const Quat& d0, Vec3& tOut, Quat& dOut) const;
    bool boneWorldPos(const Object& o, int node, Vec3& p) const;  // положение сустава в мире

    // ---- IK / FK ----
    // Цепочка находится по кончику (two-bone: стопа/кисть) или по кости (aim). -1, если нет.
    int ikIndex(const Object& o, int node) const;
    // именованные клипы (scene_clips.cpp)
    bool isCharacter(const Object& o) const;
    bool keySpan(const Object& o, int& s, int& e) const;
    std::string uniqueClipName(const Object& o, const std::string& want, int skipId = -1) const;
    void sealClip(Object& o, const GameClip& c);
    int addGameClip(int id, int cursor, const std::string& name = std::string());   // id клипа или -1
    int nameSingleClip(int id, const std::string& name);                            // даёт имя единственному блоку
    bool renameGameClip(int id, int clip, const std::string& name);
    bool moveGameClip(int id, int clip, int newStart);
    bool retimeGameClip(int id, int clip, int ns, int ne);
    bool removeGameClip(int id, int clip);
    int duplicateGameClip(int id, int clip);
    void freezeForNextShot(int frame);                 // поза кадра становится стартовой, шкала очищается (scene_shot.cpp)
    Quat localPoseQ(const Object& o, float f, Vec3& t, Vec3& s) const { return evalLocalQ(o, f, t, s); }   // положение объекта по ключам
    TKey meshOffsetAt(const Object& o, const MeshXf& x, float f) const;   // смещение отдельного меша на кадре
    ObjKeys snapshotKeys(int id) const;
    void restoreKeys(int id, const ObjKeys& k);
    // картинка из галереи и её ключи (target: -1 весь объект, иначе номер меша)
    void setTexture(int id, int target, const std::string& path, int frame);
    void clearTexture(int id, int target);
    bool toggleTexKey(int id, int target, int frame);            // true - ключ записан, false - снят
    bool texKeyAt(const Object& o, int target, int frame) const;
    // разбор рига (scene_bones.cpp)
    bool isTrunkBone(const Object& o, int node) const;
    bool boneHasVerts(const Object& o, int node) const;
    IkLimb ikLimb(const Object& o, int node) const;
    bool ikHasPole(const Object& o, const IkChain& c) const;
    int boneSide(const Object& o, int node) const;                                   // 0 центр, 1 правая, 2 левая
    bool boneSegment(const Object& o, int node, Vec3& headW, Vec3& tailW) const;     // пирамидка: голова - хвост
    bool boneController(const Object& o, int node, std::vector<Vec3>& a, std::vector<Vec3>& b) const;   // две петли ленты
    bool footPlate(const Object& o, const IkChain& c, const Vec3& target, Vec3 corners[4]) const;
    // Включить IK на кости: поза не прыгает (цель и полюс берутся из текущего FK). kind: 0 двухзвенный, 1 aim.
    bool ikEnable(int id, int node, int kind);
    // Выключить IK: текущие повороты костей цепочки записываются в FK-ключи на кадре frame, поза остаётся прежней.
    bool ikDisable(int id, int chain, int frame);
    // Двигает цель/полюс: без ключей меняет статичные значения, с ключами - пишет ключ на кадре frame.
    bool ikSetTarget(int id, int chain, const Vec3& target, const Vec3* pole, int frame);
    bool ikKeyAt(const Object& o, int chain, int frame) const;
    bool ikSetKey(int id, int chain, int frame);   // ключ с тем, что показано сейчас
    bool ikDeleteKey(int id, int chain, int frame);
    void ikTargetsAt(const IkChain& c, float f, Vec3& target, Vec3& pole) const;
    // Решение IK для всех включённых цепочек объекта: поправки костей поверх FK, затем матрицы пересчитываются.
    void ikApply(Object& o, float f);

    // ---- физика ----
    void setPhysicsDeferred(bool d) { deferBake_ = d; }  // пока палец на экране (тянут гизмо, ползунок) физика не пересчитывается, это убирает лаги
    bool physicsStale() const { return deferBake_ && phys_.valid && phys_.sig != physSignature(); }
    void bakePhysics();                       // пересчитывается сама при изменении сцены (твёрдые тела, рэгдолл, маятник, ткань)
    bool ragdollBaked(int id) const { auto it = rag_.find(id); return it != rag_.end() && !it->second.mats.empty(); }
    bool clothBaked(int id) const { auto it = cloth_.find(id); return it != cloth_.end() && !it->second.meshes.empty(); }
    bool clothSupported(const Object& o, std::string* why = nullptr) const;
    std::vector<int> clothCandidates(const Object& o) const;       // меши, которые можно сделать тканью
    bool clothMeshOn(const Object& o, int mesh) const;             // действует ли ткань на этот меш  // есть меши без скелета и их не слишком много
    void releaseGL();                         // освободить GL-буферы ткани (до удаления контекста)
    bool physicsActive(const Object& o, float f) const;
    int physicsFrames() const { return phys_.last - phys_.first + 1; }

    // ---- эффекты ----
    Particles& particles() { return fx_; }
    void simulateTo(int frame);  // детерминированная симуляция частиц до кадра
    void resetEffects();

    // ---- точное место на модели (кровь, искры, вспышка) ----
    struct SurfaceHit { int mesh = -1; int obj = -1; Vec3 p, n; int node = -1; float dist = 0.f; float u = 0.f, v = 0.f; bool hasUV = false; };
    // Луч по настоящей позе мешей (с костями). Если objId < 0 - по всем видимым моделям. node - ближайшая кость (-1, если скелета нет).
    bool raycastModels(const Vec3& origin, const Vec3& dir, int objId, SurfaceHit& out) const;
    // ---- отдельные меши модели ----
    // Мировая точка поворота меша (центр вершин в текущей позе, без смещения меша).
    bool meshPivot(const Object& o, int mi, Vec3& out) const;
    // Габариты меша в мировых осях (в текущей позе, без смещения меша).
    bool meshBounds(const Object& o, int mi, Vec3& lo, Vec3& hi) const;
    // Отсоединение меша: запекает меш в текущей позе (скиннинг и смещение меша учтены) в новую статичную модель,
    // вершины в мировых координатах относительно центра AABB (Origin to AABB Center). center - мировой центр.
    std::unique_ptr<Model> bakeMeshModel(const Object& o, int mi, Vec3& center) const;
    // Новый самостоятельный корневой объект на месте меша. keepOriginal=false: меш скрывается в исходной модели (Separate),
    // true: исходная модель не меняется (умное копирование). source - файл, из которого проект загрузит модель.
    int separateMesh(int id, int mi, bool keepOriginal, const std::string& source);
    static TKey meshPoseAt(const MeshXf* x, float f);        // поза по ключам (единичная, если ключей нет)
    MeshXf* meshXfOf(Object& o, int mi, bool create);
    const MeshXf* meshXfOf(const Object& o, int mi) const;
    void setMeshPose(int objId, int mi, int frame, const TKey& k);   // ставит ключ (первый ключ дополняется «покоем» на первом кадре)
    bool deleteMeshKey(int objId, int mi, int frame);
    void updateMeshMatrices(Object& o, float f);
    int bakeMeshPhysics(int objId, int mi);                  // запекает падение меша в ключи; возвращает число ключей (0 - нечего запекать)
    void clearMeshBake(int objId, int mi);                   // убирает запечённые ключи, возвращая меш на анимацию
    // ---- физика меша «вживую» ----
    void initMeshBody(int objId, int mi);                    // коробка по габаритам меша и нулевая скорость (мгновенно)
    void resetMeshBody(int objId, int mi);                   // меш снова на анимации
    void resetLivePhysics();
    void stepLivePhysics(float frame, float dt);             // один шаг за кадр отрисовки; dt = 0 - только сброс при перемотке назад
    const MeshBody* meshBodyOf(int objId, int mi) const;
    std::vector<std::pair<Vec3, Vec3>> meshObstacles(int objId, const Vec3& pos, const Vec3& half) const;
    int modelMeshCount(const Object& o) const;

    // Поставить эффект в точку поверхности: ось Z - по нормали (наружу), эффект цепляется к ближайшей кости и следует за телом.
    bool placeEffectOnSurface(int effectId, const SurfaceHit& h, bool followBone);

    // ---- выбор ----
    int pick(const Vec3& origin, const Vec3& dir, float* distOut = nullptr) const;  // по габаритным коробкам моделей
    bool localBox(const Object& o, Vec3& lo, Vec3& hi) const;

    // ---- проект и отмена ----
    std::string toJson() const;
    bool fromJson(const std::string& text, std::string* err = nullptr);  // объекты и настройки; модели берутся по индексам
    std::string saveProject() const;                                      // + список моделей
    bool loadProject(const std::string& text, std::string* err = nullptr);
    void pushUndo();
    static void trimHistory(std::vector<std::string>& h);   // лимит шагов и памяти истории
    size_t undoDepth() const { return undo_.size(); }
    void dropUndo() { if (!undo_.empty()) undo_.pop_back(); }   // действие не удалось: лишний шаг отмены не нужен
    bool undo();
    bool redo();
    bool canUndo() const { return !undo_.empty(); }
    bool canRedo() const { return !redo_.empty(); }

    static Vec3 eulerFromMat(const Mat4& m);
    static Mat4 eulerMat(Vec3 r) { return fromQuat(quatEuler(r.x, r.y, r.z)); }
    int hlObj = -1, hlTex = -1;   // подсветка полигонов материала (рисует рендерер, не сохраняется)
    float hlAmt = 0.f;
    int outBone = -1, outMesh = -1;   // что обводить у выбранной модели: одну кость (с потомками) или один меш (-1 = всё); ставит App каждый кадр
    bool wouldCycle(int child, int parent) const;  // прицепление child к parent создало бы цикл

private:
    bool applyScene(const Json& j, std::string* err);
    void evalLocal(const Object& o, float f, Vec3& t, Vec3& r, Vec3& s) const;
    Quat evalLocalQ(const Object& o, float f, Vec3& t, Vec3& s) const;  // поворот между ключами - SLERP кватернионов
    Mat4 attachFrom(const Object& parent, int node) const;
    Mat4 worldOf(Object& o, float f, std::vector<char>& state);
    void evalAnimation(Object& o, float f);
    void stepEffects(int frame);
    void insertKeyRaw(Object& o, int frame, Vec3 t, Vec3 r, Vec3 s);
    std::string uniqueName(const std::string& base) const;

    struct PhysBake {
        std::map<int, std::vector<Mat4>> mats;  // по id объекта: положение на каждом кадре first..last
        int first = 0, last = -1;
        uint64_t sig = 0;
        bool valid = false;
    } phys_;
    bool deferBake_ = false;
    bool physOff_ = false, baking_ = false, ragOff_ = false, secOff_ = false, clothOff_ = false;
    uint64_t physSignature() const;
    bool boxOfObject(const Object& o, Vec3& centerW, Quat& q, Vec3& half, Vec3& localC) const;
    void bakeRigid();
    void bakeRagdolls();
    void bakeSecondary();
    void bakeCloth();
    void applyCloth(Object& o, float f);

    // рэгдолл: на каждом кадре от first - матрицы узлов в пространстве модели (для костей-тел)
    struct RagBake {
        int first = 0, last = -1;
        std::vector<std::vector<Mat4>> mats;
        std::vector<char> has;
    };
    std::map<int, RagBake> rag_;
    struct SecBake {
        int first = 0;
        std::vector<Quat> q;
    };
    std::map<int, SecBake> sec_;
    struct ClothMeshBake {
        int mesh = 0;
        int particles = 0;
        std::vector<int> vmap;      // вершина меша -> частица
        std::vector<Vec3> pos;      // кадры × частицы, в пространстве узла меша
    };
    struct ClothBake {
        int first = 0, last = -1;
        std::vector<ClothMeshBake> meshes;
    };
    std::map<int, ClothBake> cloth_;

    float frame_ = 1.f;
    int nextId_ = 1;
    int nextSoundId_ = 1;
    Particles fx_;
    std::map<std::string, std::unique_ptr<VideoPack>> packs_;
    int simFrame_ = -1000000;
    std::vector<MeshBody> live_;   // физика мешей «вживую» (не сохраняется)
    std::vector<std::string> undo_, redo_;
};

}  // namespace eng
