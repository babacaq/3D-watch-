// Приложение PrismLab: экран, жесты, гизмо, панели, таймлайн, экспорт.
#pragma once
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "importer.h"
#include "renderer.h"
#include "scene.h"
#include "ui.h"

namespace eng {

// То, что приложению даёт платформа (Android / тест на ПК).
struct Platform {
    std::string dataDir;                                                                  // папка для проектов и моделей
    std::function<void()> importModels;                                                   // открыть выбор файлов
    std::function<bool(const std::string& name, const std::vector<uint8_t>& png)> savePng;  // сохранить в галерею
    std::function<bool(const std::string& name, const std::vector<uint8_t>& data, const std::string& mime)> saveFile;  // в «Загрузки/PrismLab»
    std::function<bool(int w, int h, int fps, int mbps, const std::string& name)> videoBegin;
    std::function<bool(const uint8_t* rgba, int w, int h, int index)> videoFrame;
    std::function<bool()> videoEnd;
    std::function<void(const std::string& wavPath)> videoAudio;  // звук сцены (WAV) для вклейки в видео; вызывается перед videoEnd
    std::function<void()> videoCancel;
    std::function<void(bool on)> keepScreenOn;   // не гасить экран, пока идёт рендер (необязательно)
    // фоновый рендер (необязательно): запуск сервиса, ход "run\t<готово>\t<всего>" / "ok\t<текст>" / "fail\t<текст>", отмена
    std::function<bool(const std::string& jobPath, int totalFrames, bool english)> bgStart;
    std::function<std::string()> bgStatus;
    std::function<void()> bgCancel;
    std::function<void(const std::string&)> toast;
    std::string appVersion;                               // версия сборки (из Android)
    std::function<void()> pickExportDir;                  // выбрать папку для экспорта (необязательно)
    std::function<void()> resetExportDir;                 // вернуть папку по умолчанию
    std::function<std::string()> exportDirName;           // как называется выбранная папка (пусто: по умолчанию)
    std::function<void(int purpose)> pickMedia;           // выбрать видеофайл: 0 - для экрана/ТВ, 1 - движения для R6
    std::function<std::string()> takeMediaResult;         // строки "prog|ok|err" от Java (разбор видео идёт в фоне)
};

enum class Tab { None, Scene, Object, Bones, Physics, Fx, Anim, Audio, Render, Graph };

void drawPrismLogo(Gfx& g, const Rect& r, float alpha);  // логотип PrismLab (app_home.cpp)

struct Modal {
    enum Kind { None, Keypad, Text, List, Confirm, Info, Progress, NewProject, Material, VideoRange } kind = None;
    std::string title, buf, msg;
    std::vector<std::string> items;
    std::vector<Icon> icons;
    std::vector<unsigned> pics;  // фото к строкам списка (GL-текстуры; 0 - без фото), строка становится карточкой
    std::vector<float> picAspect;  // ширина/высота фото
    std::vector<unsigned> swatch;  // окно материалов: цвет квадрата 0xRRGGBB, если у материала нет картинки
    std::function<void(const std::string&)> onText;
    std::function<void(int)> onPick;
    std::function<void()> onYes;
    std::function<void()> onCancel;   // ввод числа отменён: вернуться в окно, из которого он открыт
    ScrollState scroll;
    bool shift = false, ru = true, first = true;
    std::vector<int> hits;             // индексы найденных строк (поиск)
    bool search = false;               // поиск функций: клавиатура + список найденного над ней
    std::vector<std::string> keys;     // скрытые слова для поиска к каждой строке items
    std::string yesLabel = "Да";
};

struct Settings {
    int theme = 0;              // 0 чёрная, 1 белая, 2 GTA 6
    float uiScale = 1.f;        // масштаб интерфейса
    float orbitSens = 1.f;      // чувствительность вращения вида
    bool inertia = true;        // вид «доезжает» после броска
    bool invertY = false;       // инвертировать наклон вида
    bool doubleTapFocus = true; // двойной тап по сцене: показать выбранный объект
    int wallpaper = 0;          // обои главного экрана и настроек: 0 тема, 1 призмы, 2 звёзды, 3 закат, 4 сетка, 5 однотонный
    int timelineStyle = 0;      // 0 Prisma3D (синий клип), 1 Blender (ромбы и синий бегунок)
    int boneStyle = 2;          // вид костей: 0 пирамидки (Octahedral), 1 рамки (Custom Shapes), 2 линии (Stick), 3 скрыть
    bool boneLines = true;      // линии между костями (белые, X-Ray: видно сквозь меш)
    bool bgRender = true;       // рендерить MP4 в фоне (при сворачивании)
    int shadowCascades = 3;     // качество теней: 1 каскад (быстро) или 3 каскада CSM
    int lang = 0;               // язык интерфейса: 0 русский, 1 English
    std::string font;           // файл шрифта в папке fonts (.pfont); пусто - встроенный Inter
};

bool readWhole(const std::string& path, std::vector<uint8_t>& out);
std::string sanitizeName(const std::string& name);
bool isRobloxFile(const std::string& name);   // .rbxm / .rbxmx

class App {
public:
    // точки входа новых функций (меню и автотесты)
    void projectMenu();                               // меню проекта: сохранить, переименовать, в файл, из файла
    void exportMenu();           // «Экспорт»: тот же список, что и у кнопки «Поделиться»
    Platform plat;
    Settings settings;
    void loadSettings();
    void saveSettings() const;
    void openLibrary();
    bool libraryOpen() const { return libOpen_; }
    // sc/rot: сохранить размер (X,Y,Z) и поворот (радианы) - они применятся к модели один раз при добавлении из библиотеки
    bool libraryAdd(const std::string& file, const std::string& name = std::string(), const float* sc = nullptr, const float* rot = nullptr);
    int libraryCount() const { return (int)lib_.size(); }
    void openSettings() { settingsOpen_ = true; scrollSettings_.off = 0; fontsDirty_ = true; }
    std::string fontsDir() const { return plat.dataDir + "/fonts"; }
    bool applyFont(std::string* err = nullptr);  // включить шрифт из settings.font (без перезапуска)
    void closeSettings() { settingsOpen_ = false; }
    void resetSettings();
    void drawWallpaper(const Rect& r, int style = -1);
    bool settingsOpen() const { return settingsOpen_; }
    void setTheme(int id) { settings.theme = id; theme::apply(id); saveSettings(); }
    Scene scene;
    Renderer renderer;
    UI ui;

    bool initGL(int w, int h, float density);
    void shutdown();
    void resize(int w, int h, float density);
    void touch(int action, int id, float x, float y);  // 0 вниз, 1 движение, 2 вверх, 3 отмена
    void frame(double nowSec);
    bool onBack();
    void onPause();
    void stopAudio() { audio_.stop(); audioWantOpen_ = false; playing_ = false; }  // приложение ушло в фон
    void setTargetFbo(GLuint f) { targetFbo_ = f; }

    bool importModelData(const std::string& displayName, const uint8_t* d, size_t n, const FileReader& rd, std::string* err);
    bool importModelPath(const std::string& path, std::string* err = nullptr);
    void loadAutosave();
    bool saveProjectAs(const std::string& name, bool quiet = false);
    bool openProject(const std::string& name);
    void newProject();
    void toast(const std::string& s);

    // для тестов
    void setTab(Tab t) { tab_ = t; if (t != Tab::None) scrollOf(t).off = 0; }
    Tab tabNow() const { return tab_; }
    void openCategory(int c);
    void searchQuery(const std::string& q) { if (modal_.search) { modal_.buf = q; modal_.first = false; } }  // для тестов
    // ---- выделение нескольких объектов ----
    bool multiMode_ = false;           // режим «несколько»: касание добавляет/убирает объект из выделения
    void leaveHomeForTest() { home_ = false; }
    void setMultiMode(bool on);
    void dragGizmoForTest(int axis, float dist) {  // тест: сдвиг основного объекта вдоль оси и перенос группы
        Object* o = scene.find(scene.selected);
        if (!o) return;
        Mat4 W0 = o->world, W = translate(Vec3(axis == 0 ? dist : 0, axis == 1 ? dist : 0, axis == 2 ? dist : 0)) * W0;
        scene.setWorld(o->id, W);
        applyGroupDelta(o->id, W, W0);
        gOthersInit_ = false;
    }
    void toggleSelect(int id);         // добавить или убрать из выделения
    void selectAllObjects();
    void syncMulti();                  // дополнительное выделение сбрасывается, если основной выбор сменили в другом месте
    void deleteSelection();            // удалить все выделенные (с вопросом)
    void duplicateSelection();
    void openNewProject();             // окно «Новый проект»: FPS, формат кадра, длительность
    int npFps_ = 1, npFormat_ = 0, npDur_ = 1, npRes_ = 1;  // выбор в окне (индексы)
    void openSearch();                 // поиск функций по названию («ткань», «кровь», «экспорт»…)
    void goTo(Tab t, const std::string& anchor = "");  // открыть панель и прокрутить к разделу
    void mainMenu();
    void setPlaying(bool p) { playing_ = p; }
    bool playing() const { return playing_; }
    void setSelBone(int n) { selBone_ = n; }
    void afterAddForTest() { uploadPending(); }
    void openSubForTest(int c, int i) { openSub(c, i); }
    int selBoneNow() const { return selBone_; }
    bool vpSolidNow() const { return vpSolid_; }
    bool fxLaneNow() const { return fxLane_; }
    int fxSelNow() const { return fxSel_; }
    int selMeshNow() const { return selMesh_; }
    void meshKeyNowTest() { meshKeyNow(); }
    void setSelMesh(int n) { selMesh_ = n; selMeshObj_ = scene.selected; if (n >= 0) selBone_ = -1; }
    void setTlZoom(float z, float pan) { tlZoom_ = z; tlPan_ = pan; }
    float tlPanNow() const { return tlPan_; }
    int bloodPickNow() const { return bloodPick_; }
    int clipDragState() const { return clipDrag_.state; }   // 4 - ключ захвачен удержанием
    size_t keyClipboardSize() const { return tlClip_.size(); }
    void clearKeyClipboard() { tlClip_.clear(); }
    void openProjectMenu() { projectMenu(); }
    bool buildAudioMix(MixState& st) const { scene.buildMix(st, audioListener()); return !st.empty(); }
    const AudioOutput& audioOut() const { return audio_; }
    void startEditor() { home_ = false; }
    bool atHome() const { return home_; }
    bool landscape() const { return land_; }
    int selectedBone() const { return selBone_; }
    void selectBone(int n) { selBone_ = n; }
    void enableBones(bool b) { showBones_ = b; }
    Rect toolbarRect() const { return rTab_; }
    bool hierOpen() const { return objPanelOpen_; }
    void setTlFull(bool v) { tlFull_ = v; }
    bool tlFullNow() const { return tlFull_; }
    bool addGridOpen() const { return addGridOpen_; }
    bool moreOpen() const { return moreOpen_; }
    bool matStripOn() const { return matStrip_; }
    void setMatStrip(bool v) { matStrip_ = v; matPop_ = 0; }
    bool camViewOn() const { return camView_; }
    bool bonesOn() const { return showBones_; }
    void goHome();
    void addItem(int i);
    void focusSel() { focusSelected(); }
    void setCamView(bool b) { camView_ = b; }
    bool boneXY(int node, float& x, float& y) const { const Object* o = scene.find(scene.selected); return o && boneScreenPos(*o, node, x, y); }
    void setFrame(int f);
    Tab tab() const { return tab_; }
    void openAddMenu();
    void openMainMenu();
    void startStillExport();
    void exportSkeletalAnimation(int mode);  // 0 всё, 1 на месте, 2 только скелет
    void skeletalExportMenu();
    // Roblox .rbxm: анимация персонажа (KeyframeSequence) и модель/сцена (Part)
    void robloxExportMenu();
    void exportRobloxAnimation(int objId);
    void exportRobloxScene();
    bool importRoblox(const std::string& path, const std::string& displayName, const uint8_t* d, size_t n, std::string* err, bool addToLibrary);
    void applyRobloxSequence(std::shared_ptr<struct RbxDoc> doc, int seq, int preferred);
    std::string importNote_;   // что сообщить после импорта вместо «Модель добавлена»
    std::string takeImportNote() { std::string s; s.swap(importNote_); return s; }
    void startVideoExport();
    bool exporting() const { return exp_.kind != Export::None || bgActive_; }
    // ---- фоновый рендер (app_bg.cpp) ----
    bool exportVideo(int first, int last);            // в фоне или на экране, по настройке
    bool backgroundActive() const { return bgActive_; }
    void cancelBackgroundRender();
    bool headlessOpen(const std::string& jobPath, std::string* err);  // фоновый процесс: открыть задание после initGL
    bool headlessStep();                              // один кадр; false - рендер окончен
    void headlessCancel();
    void headlessProgress(int& done, int& total) const;
    bool lastExportOk() const { return lastExportOk_; }
    Rect viewportRect() const { return rVP_; }
    int gizmoMode() const { return gizmoMode_; }
    std::string lastExportInfo;
    bool project(const Vec3& w, float& sx, float& sy) const;
    Rect timelineRect() const { return rTL_; }
    void setGizmoMode(int m) { gizmoMode_ = m; }
    bool testBoneScreen(float& x, float& y) { Object* o = scene.find(scene.selected); return o && selBone_ >= 0 && boneScreenPos(*o, selBone_, x, y); }
    int testSelBone() const { return selBone_; }
    // для автотестов таймлайна
    int tlSelCount() const { return (int)tlSel_.size(); }
    float tlZoomNow() const { return tlZoom_; }
    void tlTestSelect(int kind, int node, int frame) { tlSel_.push_back({kind, node, frame}); tlSelObj_ = scene.selected; }
    void tlTestCopy() { tlCopy(); }
    void tlTestPaste(int f) { tlPaste(f); }
    int tlTestMove(int d) { return tlMoveSel(d); }
    void tlTestDelete() { tlDeleteSel(); }
    Rect panelRect() const { return rPanel_; }
    int frameNow() const { return (int)std::lround(frameF_); }
    bool modalOpen() const { return modal_.kind != Modal::None; }
    const Modal& modal() const { return modal_; }

private:
    // ---- раскладка и кадр ----
    void layout();
    void renderViewport();
    View currentView(float aspect) const;
    Rect cameraViewRect() const;

    // ---- интерфейс ----
    void drawHome();
    void refreshHome();
    void freeThumbs();
    void makeThumb(const std::string& name);
    void deleteProject(const std::string& name);
    void duplicateProject(const std::string& name);
    void renameProject(const std::string& from, const std::string& to);
    void drawTopBar();
    void drawBoneOverlay();
    Col controllerColor(const Object& o, int node) const;
    void drawIkHandles(const Object& o);
    void tlScrubEdge(float x, float inL, float inW);   // курсор у края шкалы: листание, у правого края проект удлиняется
    float tlExtAcc_ = 0.f;
    // ---- FX-клипы на таймлайне («FX+»)
    struct FxLaneGeo { float areaX, areaR, trackY, trackH, inL, inW, vis0, pxPer, handleW; int a, b, cf; bool ignore; };
    struct FxDrag { int id = -1, mode = 0, s0 = 0, e0 = 0; bool began = false; };
    bool fxLane_ = false;
    int fxSel_ = -1;
    FxDrag fxDrag_;
    void fxLaneDraw(const FxLaneGeo& q);
    void clipsLaneDraw(const FxLaneGeo& q, Object& sel, int kb, int km);   // именованные игровые клипы (app_clips.cpp)
    void newGameClip(int objId);
    void gameClipMenu(int objId, int clipId);
    bool blockDoubleTap(int kind, int id);               // второй быстрый тап по тому же блоку
    void objectBlockMenu(int objId, int ks, int ke);     // меню блока объекта/эффекта
    void duplicateBlockKeys(int objId, int ks, int ke);
    void keyScope(int& bone, int& mesh) const;           // чьи ключи: кости, меша или всего объекта
    bool keyAtCursor() const;
    void addKeyHere();
    void deleteKeysHere(int frame);
    void keyButton(const Rect& r, bool filled, const Col* tint);
    void drawDelKeyButton();
    void gameClipRename(int objId, int clipId);
    int clipPick_ = -1;                  // выбранный клип (id внутри объекта)
    int clipDragId_ = -1;                // какой клип тянут
    ObjKeys clipSnap_;                   // ключи на момент касания
    void fxAddMenu();
    void fxClipMenu(int id);
    void fxAddClip(int kind);
    int separateMeshNow(bool keepOriginal);   // выбранный меш -> самостоятельный объект; возвращает id или -1
    int sepCounter_ = 0;
    void panelGraph(const Rect& r);
    void graphFit();
    void graphEditKey(int chan, int bone, int frame, int axis, bool setVal, float val, bool setEase, int ease, const float* bz, int newFrame);
    bool ikHandleAt(float x, float y, int& chain, int& which) const;   // which: 1 цель, 2 полюс
    bool boneAtScreen(float x, float y, int& node) const;
    bool boneScreenPos(const Object& o, int node, float& sx, float& sy) const;
    void boneDrag(float dx, float dy);
    void panelSimExtras(Object& o);
    void physWindowUI(Object& o, int which);   // ключи «вкл/выкл» физики: 0 твёрдое тело, 1 рэгдолл, 2 ткань, 3 инерция
    void boneKeyNow();
    void cutClipAtCursor();      // «Вырезать»: фиксирует позу на текущем кадре у тела и всех костей
    void copyKeyAtCursor();      // «Копиров.»: копирует ключи на текущем кадре (или выбранные)
    void gotoNextKey();          // «Next»: к следующему ключу выбранного объекта
    void renameSelected();       // «Переим.»: имя объекта
    void panelBones(const Rect& r);
    void panelPhysics(const Rect& r);
    void panelFx(const Rect& r);
    void fxColorRow(Object& o);
    void addFxMenu();
    void propSim(Object& o, const std::string& label, std::function<float&(Object&)> ref, float lo, float hi, const char* fmt, float perDp);
    void drawViewportOverlay();
    void drawTimeline();
    void applyCineLight();
    void attachFlow(int id);
    void parentKeyDiamond(const Rect& r, int id);
    int multiPrimary_ = -1;
    std::map<int, Mat4> gOthers0_;
    bool gOthersInit_ = false;
    void applyGroupDelta(int primary, const Mat4& W, const Mat4& W0);
    void drawMultiChip();               // быстрые действия выбранного объекта над сценой
    void drawSearchResults(float bottomY, float x0, float x1);
    ScrollState scrollQuick_;
    void tlJumpKey(int dir);
    void drawTabs();
    // ---- минималистичный интерфейс (Update10) ----
    void drawBottomBar();                // нижняя панель контекста вместо вкладок
    void drawMoreSheet();                // «Ещё»: остальные разделы и инструменты, без затемнения
    void drawObjectPill();               // пилюля объекта, список сцены и сетка «+»
    void drawTlCollapse();               // ручка «свернуть» у полного таймлайна
    void drawMiniTimeline();             // полоса анимации + линейка + дорожка с синим блоком
    void drawBlenderTimeline();          // тот же таймлайн в стиле Blender (настройка «Стиль таймлайна»)
    void tlPinch(float inL, float inW, float span, float maxZoom);
    void drawQuickBar(const Rect& view);
    void drawMaterialBar(const Rect& view);  // нижний ряд материала: Цвет, Текстура, Отражение, Прозрачность, Нормаль
    void drawMaterialStrip();                // верхняя полоса: «+» и карточки-шары
    bool objPanelOpen_ = false, addGridOpen_ = false, moreOpen_ = false, tlFull_ = false;
    bool matStrip_ = false;              // режим «Материал»: полосы внизу вместо ползунков на пол-экрана
    int matPop_ = 0;                     // 1 - выбор цвета
    ScrollState scrollMat_;
    float matHue_ = 0.f, matSat_ = 0.f, matVal_ = 0.8f;  // HSV для окна цвета
    ScrollState scrollHier_;
    int matFlashObj_ = -1, matFlashTex_ = -1;   // подсветка полигонов выбранного материала на 0.5 с
    double matFlashT0_ = 0;
    // перетаскивание строки списка на другой объект (прицепление)
    bool dndActive_ = false;
    int dndId_ = -1, dndHoldId_ = -1, dndHover_ = -1, dndBone_ = -1, dndExpand_ = -1;
    double dndT0_ = 0, dndHoverT0_ = 0;
    int quickSel_ = -2;                  // для чипов нижней полосы: при смене выбора ряд возвращается к началу
    struct ClipDrag { int state = 0; int a0 = 0, b0 = 0; int objId = -1; std::vector<TKey> keys; std::vector<BoneTrack> tracks; std::vector<ParentKey> parents; std::vector<MeshXf> meshes; int fs0 = 0, fe0 = 0; float acc = 0; };
    ClipDrag clipDrag_;
    // перенос ключа удержанием: ключ захватывается, если палец стоит на ромбе >= 0.28 с
    int keyHoldF_ = -1;                  // кадр ромба, на котором стоит палец
    double keyHoldT0_ = 0;               // момент касания
    bool keyHoldMoved_ = false;          // палец ушёл раньше срока: это обычная перемотка
    int clipSel_ = -1;                   // объект, чей блок выбран
    void drawPanel();
    void panelScene(const Rect& r);
    void panelObject(const Rect& r);
    void panelAnim(const Rect& r);
    void panelRender(const Rect& r);
    void drawModal();
    void drawToast();
    void drawKeypad(const Rect& card);
    void drawKeyboard();
    void sectionLabel(const std::string& s);

    // ---- форма внутри прокрутки ----
    struct Form {
        float x = 0, y = 0, w = 0, y0 = 0;
    };
    Rect row(float hDp = 40.f);
    Rect cell(const Rect& r, int i, int n, float gapDp = 6.f);
    void space(float dpv) { form_.y += ui.dp(dpv); }
    bool slide(const Rect& r, const std::string& label, float& v, float lo, float hi, const char* fmt, float perDp, std::function<void(float)> apply);
    void propF(Object& o, const std::string& label, std::function<float&(Object&)> ref, float lo, float hi, const char* fmt, float perDp);
    void transformRows(Object& o);
    void videoSection(Object& o);
    void exportProjectPack();
    bool importProjectPack(const std::string& path);
    void openProjectFilePicker();
    int importCounter_ = 0;
    void audioVideoSection(Object& o);               // звук телевизора
    void panelAudio(const Rect& r);                  // вкладка «Звук»
    void audioTick();                                // каждый кадр: что играть сейчас
    AudioListener audioListener() const;             // слушатель = активная камера
    int audioExportBegin();                          // 1 - звук будет в видео
    void audioExportFrame(int index);
    void audioExportEnd(bool ok);                    // свойства видео у телевизора / экрана
    void poseSection(Object& o);
    void openMaterialPicker(Object& o, const std::string& title, bool withAll, bool openGallery, std::function<void(int)> cb);  // окно выбора материала
    void materialQuick(Object& o);                   // компактный материал: весь объект / слот, текстура, ползунки с ключами
    int matScope_ = 0, matSlot_ = 0;
    std::set<int> hierOpen_, hierClosed_;   // «Список»: раскрытые и свёрнутые пользователем объекты
    bool hierOpenNow(int id) const { return hierOpen_.count(id) || (scene.isSel(id) && !hierClosed_.count(id)); }
    std::set<int> treeOpen_;           // раскрытые ветки списка: объект*4 - меши/скелет, объект*4+1 - кости
    bool texDirect_ = false; int texTargetMesh_ = -1;   // выбор картинки из галереи напрямую в материал
    void materialSection(Object& o);                 // кровь на одежде и смена текстуры по ключам                     // перенос движений с видео на R6
    void pollVideoJobs(double now);                  // результаты фоновой работы Java с видео
    void applyPoseFile(int objId, const std::string& path, const std::string& label);
    std::vector<unsigned> personTex_;  // фото людей из видео для окна выбора
    void freePersonTex();
    int curFrame() const { return (int)std::lround(frameF_); }
    void editNumber(const std::string& title, float cur, std::function<void(float)> cb);
    void editText(const std::string& title, const std::string& cur, std::function<void(const std::string&)> cb);
    void pickList(const std::string& title, const std::vector<std::string>& items, std::function<void(int)> cb, const std::vector<Icon>& icons = {});
    void confirm(const std::string& title, const std::string& msg, std::function<void()> yes, const std::string& yesLabel = "Да");
    void beginEdit();

    // ---- шоты, библиотека поз, диапазон и очередь рендера (app_shot.cpp) ----
    void nextShot();           // выполняется в конце кадра: миниатюра рисуется вне интерфейса
    void makeNextShot();
    bool nextShotPending_ = false;
    struct PresetInfo { std::string name; bool clip = false; float seconds = 0.f; };
    std::string posesDir() const { return plat.dataDir + "/poses"; }
    void refreshPresets();
    void librarySave(int objId, bool clip, int frame);
    bool libraryApply(int objId, const std::string& name, bool mirror);
    void libraryMenu(int objId, const std::string& name);
    void libraryPanel();
    void videoRangeDialog();
    void showRangeDialog();
    void editRangeField(bool first);
    void drawRangeDialog(bool dimTap);
    bool startVideoRange(int first, int last, const std::string& name);
    void batchStart();
    void batchNext();
    void batchEnd(bool cancelled);
    std::vector<PresetInfo> presets_;
    bool presetsDirty_ = true, libMirror_ = false;
    int rangeFirst_ = 1, rangeLast_ = 1;
    bool rangeSec_ = false;
    bool batchPick_ = false;            // главный экран: режим отметки проектов
    std::set<std::string> batchSel_;
    std::vector<std::string> batch_, batchFailed_;
    int batchAt_ = -1, batchOk_ = 0;    // -1: очередь не идёт

    // ---- жесты и гизмо ----
    void viewportGestures();
    void pickAt(float x, float y);
    void gizmoGeometry(Vec3& origin, float& L, Vec3 axes[3]) const;
    int gizmoHit(float x, float y);
    void gizmoDrag(float x, float y);
    void drawGizmo();
    bool boneGizmo() const;
    int gizmoEff() const;
    void cameraGesture(float dyaw, float dpitch, float dolly, float panX, float panY);
    void orbitGesture(float dx, float dy, float zoomRatio, float panX, float panY);
    void focusSelected();
    void alignCameraToView();
    void rayFromScreen(float x, float y, Vec3& ro, Vec3& rd) const;

    // ---- время ----
    void advancePlayback(double dt);
    void gotoFrame(int f);

    // ---- экспорт ----
    void stepExport();
    void finishExport(bool ok, const std::string& msg);
    std::string projectsDir() const { return plat.dataDir + "/projects"; }
    std::vector<std::string> listProjects() const;
    void uploadPending();

    // ---- состояние ----
    GLuint targetFbo_ = 0;
    bool gl_ = false;
    int W_ = 1, H_ = 1;
    float density_ = 1.f;
    double lastTime_ = -1;
    float dt_ = 1.f / 60;
    double now_ = 0;
    // настройки и камера
    // библиотека моделей и меню «Выберите модель»
    struct LibEntry { std::string name, file; bool hasXf = false; float s[3] = {1, 1, 1}, r[3] = {0, 0, 0}; };
    std::vector<LibEntry> lib_;
    bool libOpen_ = false, libLoaded_ = false;
    std::string libQuery_;
    ScrollState scrollLib_;
    float contentLib_ = 0;
    std::string libraryPath() const;
    void loadLibrary();
    void saveLibrary() const;
    void libraryEntryMenu(int idx);
    void addLibraryModel(const std::string& file);
    void drawLibrary();
    bool settingsOpen_ = false;
    ScrollState scrollSettings_;
    struct FontEntry { std::string file, name; bool cyr = false, sym = false; };
    std::vector<FontEntry> fonts_;
    bool fontsDirty_ = true;
    void refreshFonts();
    float contentSettings_ = 0;
    void drawSettings();
    float oVelX_ = 0, oVelY_ = 0;                   // скорость вращения вида (пикс/с) для инерции
    bool goalOn_ = false, goalAng_ = false;         // плавный переход камеры к цели
    Vec3 goalTarget_;
    float goalDist_ = 7.5f, goalYaw_ = 0, goalPitch_ = 0;
    struct DTap { uint64_t key = 0; double t = -10; float x = 0, y = 0; } dtap_;
    double lastTapT_ = -10;
    float lastTapX_ = 0, lastTapY_ = 0;
    void updateCameraMotion();
    void viewPresetMenu();
    void viewPreset(int i);
    Rect rTop_, rVP_, rTL_, rPanel_, rTab_;
    Tab tab_ = Tab::None;
    int cat_ = 0, sub_ = 0;          // нижняя панель: раздел (Модели/Небо/Камера/Свет/Медиа/Текст) и вкладка свойств
    int jumpTries_ = 0;             // сколько кадров повторять прокрутку (высота панели при первом показе ещё неизвестна)
    bool jumpHit_ = false;
    std::string jumpTo_;             // прокрутить открытую панель к разделу с таким началом названия
    bool mainMenuOpen_ = false;      // всплывающее меню ☰
    void openSub(int c, int s);
    ScrollState& scrollOf(Tab t);
    ScrollState scrollAudio_, scrollScene_, scrollObj_, scrollAnim_, scrollRender_, scrollBones_, scrollPhys_, scrollFx_, scrollBar_, scrollHome_, scrollSub_;
    float contentAudio_ = 0, contentScene_ = 0, contentObj_ = 0, contentAnim_ = 0, contentRender_ = 0, contentBones_ = 0, contentPhys_ = 0, contentFx_ = 0, contentBar_ = 0, contentHome_ = 0;
    bool land_ = false;

    // стартовый экран
    bool home_ = true;
    struct ProjInfo {
        std::string name;
        long long mtime = 0, size = 0;
        GLuint tex = 0;
        bool thumbTried = false;
    };
    std::vector<ProjInfo> homeList_;
    bool homeDirty_ = true;
    std::string thumbPending_;
    bool hasAutosave_ = false;
    int homeTab_ = 0;               // нижняя навигация: 0 Главная, 1 Проекты, 2 Библиотека, 3 Инструменты, 4 Профиль
    std::string homeQuery_;         // поиск по проектам
    int homeSort_ = 0;              // 0 по дате (новые сверху), 1 по имени, 2 по размеру

    // таймлайн
    ScrollState scrollTL_;
    bool tlTall_ = false, tlBonesOpen_ = true;
    struct KeyRef { int kind, node, frame; };  // kind: 0 тело, 1 меш, 2 кость
    std::vector<KeyRef> tlSel_;                // выбранные ключи (у объекта tlSelObj_)
    int tlSelObj_ = -1;
    bool tlSelectMode_ = false, tlCtxBar_ = false;
    struct TlClipItem { int kind, node, df; TKey tk; BoneKey bk; };
    std::vector<TlClipItem> tlClip_;           // буфер обмена ключей
    float tlZoom_ = 1.f, tlPan_ = 0.f, tlPan0_ = 0.f;         // масштаб и сдвиг (в кадрах от начала)
    bool tlPinching_ = false, tlIgnore_ = false;
    float tlPinchD0_ = 1.f, tlPinchZ0_ = 1.f, tlPinchAnchor_ = 0.f;
    float tlBoxX1_ = 0, tlBoxY1_ = 0;
    struct TlDrag { int state = 0, kind = -1, node = -1, frame = 0, grab = 0; } tlDrag_;  // state: 1 перенос ключей, 2 перемотка, 3 рамка
    bool tlIsSel(int kind, int node, int frame) const;
    void tlCopy();
    void tlPaste(int frame);
    void tlDuplicate();
    void tlDeleteSel();
    int tlMoveSel(int delta);  // возвращает реальный сдвиг (с учётом границ шкалы)
    void tlCycleEase();
    void tlSelectAll();

    // кости
    int selBone_ = -1;
    int selMesh_ = -1;          // выбранный меш модели (-1 - выбран весь объект или кость)
    int selMeshObj_ = -1;       // объект, которому принадлежит selMesh_
    bool meshGizmo() const;
    void meshKeyNow();          // ключ позы выбранного меша на текущем кадре
    std::string meshLabelOf(const Object& o, int mi) const;
    Mat4 gMeshW0_;
    TKey gMeshPose0_;
    int bloodPick_ = -1;        // объект, на котором касанием по модели выбирают центр пятна (-1 - выключено)
    int placeFx_ = -1;          // эффект, который сейчас ставят касанием по модели (-1 - режим выключен)
    bool placeFollow_ = true;   // после установки эффект едет вместе с ближайшей костью
    int jobStart_ = 1;                               // с какого кадра ставить движения
    int jobPurpose_ = -1, jobTarget_ = -1;           // что сейчас разбирает Java: 0 видео для экрана, 1 движения
    float jobFrac_ = 0.f;
    double jobPollAt_ = -10;
    bool boneDrag_ = false;
    Form form_;

    // события касаний
    struct Ev { int action, id; float x, y; };
    std::deque<Ev> events_;
    struct Ptr { int id; float x, y; };
    std::vector<Ptr> ptrs_;
    PointerState primary_;
    int primaryId_ = -1;

    // камера вьюпорта
    Vec3 target_{0, 0.9f, 0};
    float yaw_ = 0.55f, pitch_ = 0.32f, dist_ = 7.5f, fov_ = 45.f;
    bool camView_ = false, showBones_ = false;
    float viewScale_ = 1.f;
    bool vpSolid_ = false;   // «Быстрый (Solid)»: во вьюпорте без теней, DoF и Motion Blur (экспорт не затрагивает)
    Vec3 eye_;
    View view_;
    Rect viewRect_;  // область, куда реально рисуется 3D (с учётом полос вида из камеры)

    // звук
    AudioOutput audio_;
    int selSound_ = -1;
    double audioIdleAt_ = 0;
    bool audioWantOpen_ = false;
    WavWriter expWav_;
    AudioMixer expMixer_;
    std::string expWavPath_;
    bool expHasAudio_ = false;

    // воспроизведение
    bool playing_ = false;
    double frameF_ = 1.0;
    int lastSimFrame_ = -1;
    bool autoSaveDirty_ = false;
    double lastAutosave_ = 0;

    // жесты
    enum class Gest { None, Armed, Orbit, Pinch, Gizmo, Timeline, Bone, Video, Ik } gest_ = Gest::None;
    uint32_t vpId_ = 0, tlId_ = 0;
    int gizmoMode_ = 0;
    bool snap_ = false;
    int gizmoActive_ = -1;
    Mat4 gW0_;                 // матрица объекта в момент нажатия
    Vec3 gO0_, gAxis_;
    Vec3 gBoneT0_;             // поза кости в момент нажатия
    Quat gBoneD0_;
    float gT0_ = 0, gAng0_ = 0, gAngAcc_ = 0, gAngPrev_ = 0;
    Vec3 gHit0_;
    float gStartX_ = 0, gStartY_ = 0;
    float gTanX_ = 1, gTanY_ = 0, gRingPx_ = 60;  // вращение кольцом: направление пальца по экрану и радиус кольца в пикселях
    bool gTrackPending_ = false;                   // нажали внутри кольца: тап выберет объект, сдвиг начнёт вращение «шаром»
    float pinchD0_ = 0, pinchPrevD_ = 0;
    // видео-референс поверх сцены: перенос, масштаб, поворот, замок
    bool videoQuad(float& cx, float& cy, float& hw, float& hh) const;   // рамка видео на экране (центр и полуразмеры до поворота)
    bool videoHit(float x, float y) const;
    Rect videoLockRect() const;
    void drawVideoLock();
    void drawLetterbox();   // кинополосы камеры поверх 3D, но под интерфейсом; касания не перехватывают
    float vidLastX_ = 0, vidLastY_ = 0, vidPrevD_ = 0, vidPrevAng_ = 0, vidLastMx_ = 0, vidLastMy_ = 0;
    bool vidTwo_ = false, vidLockPress_ = false;
    // редактор кривых
    int graphChan_ = 0, graphAxis_ = 0, gSel_ = -1, gDrag_ = 0, gDragFrame_ = -1;
    float gGrabX_ = 0, gGrabY_ = 0;   // смещение захвата от точки касания
    float gx0_ = 1.f, gx1_ = 100.f, gy0_ = -1.f, gy1_ = 1.f;
    bool gFit_ = true;
    int ikKindUi_ = 0;                // вид IK в панели костей: 0 двухзвенный, 1 aim
    int ikGrab_ = 0, ikChain_ = -1;   // тянем цель (1) или полюс (2) IK-цепочки

    float pinchMx_ = 0, pinchMy_ = 0;
    bool editStarted_ = false;

    // отмена/повтор выполняются в конце кадра: интерфейс в этот момент уже не держит указатели на объекты сцены
    int historyReq_ = 0;       // -1 отменить, +1 повторить
    void applyHistory();
    void sanitizeSelection();  // выбранные кость, меш, ключи, клип, эффект должны существовать

    Modal modal_;
    std::string toastMsg_;
    float toastT_ = 0;

    bool startBackgroundRender(int first, int last);
    void showBackgroundModal();
    void pollBackground(double now);
    bool bgActive_ = false, bgCancelSent_ = false, lastExportOk_ = false;
    int bgDone_ = 0, bgTotal_ = 0;
    double bgPollAt_ = -10;

    struct Export {
        enum Kind { None, Still, Video } kind = None;
        int frame = 0, first = 1, last = 1, index = 0, ticks = 0;
        int savedFrame = 1;
        std::string name;
        bool begun = false;
        MotionPrev motion;  // поза предыдущего кадра для размытия движения
    } exp_;
    MotionPrev motion_;     // то же для вьюпорта
};

// Поза кости на кадре (создаёт нулевой ключ на первом кадре, чтобы поза не «протекала» назад).
void writeBonePose(Scene& sc, Object& o, int node, int frame, const Vec3& t, const Quat& r);

}  // namespace eng
