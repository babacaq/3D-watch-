// Рендерер PrismLab: HDR, PBR, мягкие тени, SSAO, bloom, киношный тон-маппинг, накопление для финального кадра.
#pragma once
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "gl_api.h"
#include "scene.h"
#include "videoref.h"

namespace eng {

struct View {
    Mat4 view, proj;
    Vec3 eye;
};

struct RectI {
    int x = 0, y = 0, w = 1, h = 1;
};

struct Overlay {
    bool grid = true, icons = true, selection = true, bones = false;
};

// Поза объектов на кадре: нужна для карты скоростей (размытие в движении).
struct PoseSnap {
    int id = 0;
    Mat4 world;
    std::vector<Mat4> nodeWorld;
    std::vector<std::vector<Mat4>> joints;
};
// Состояние предыдущего кадра для размытия движения.
struct MotionPrev {
    bool valid = false, cam = false;  // valid: есть предыдущий кадр; cam: двигалась ли камера
    Mat4 prevView, prevProj;
    std::vector<PoseSnap> poses;
    // служебное: хранилище трекера вьюпорта
    float lastFrame = -1e9f;
    double lastChange = 0;
    Mat4 lastView, lastProj;
    std::vector<PoseSnap> lastPoses;
};
// Что включено в постобработке на этот кадр. Всё выключено = ни одного лишнего прохода, ни одного FBO.
struct PostFx {
    bool mb = false, dof = false;
    float shutter = 0.5f, mbStrength = 1.f;
    int mbSamples = 8;
    float fstop = 2.8f, focus = 5.f;
    int dofSamples = 10;
    bool any() const { return mb || dof; }
};

// Линии постоянной толщины в пикселях (сетка, значки, рамки, гизмо).
class LineBatch {
public:
    bool init();
    void release();
    void clear() { v_.clear(); }
    void add(Vec3 a, Vec3 b, const float* rgba, float widthPx);
    void flush(const Mat4& vp, int w, int h, float outScale, bool depthTest);
    size_t count() const { return v_.size() / (13 * 6); }

private:
    std::vector<float> v_;
    GLuint prog_ = 0, vao_ = 0, vbo_ = 0;
    GLint uVP_ = -1, uRes_ = -1, uOut_ = -1;
    size_t cap_ = 0;
};

class Renderer {
public:
    bool init();
    void release();
    bool ready() const { return ready_; }
    bool hdrFloat() const { return hdrFloat_; }

    // Реалтайм: рисует сцену в targetFbo внутри прямоугольника r (GL-координаты, начало слева снизу).
    void renderView(Scene& sc, const View& v, GLuint targetFbo, RectI r, const Overlay& ov, float scale = 1.f, const PostFx* fx = nullptr, const MotionPrev* mp = nullptr);
    // Финальный кадр в память (RGBA8, строки сверху вниз). samples - число проходов накопления.
    bool renderStill(Scene& sc, const View& v, int w, int h, int samples, std::vector<uint8_t>& rgba, const PostFx* fx = nullptr, const MotionPrev* mp = nullptr);
    // Размытие движения и глубина резкости
    static void snapPoses(const Scene& sc, std::vector<PoseSnap>& out);
    static void trackMotion(Scene& sc, const View& v, bool camMode, MotionPrev& m);  // вьюпорт: вызывать перед renderView
    static PostFx postFromSettings(Scene& sc, const View& v, bool exportMode);
    static bool autofocusDistance(Scene& sc, const View& v, float& dist);  // расстояние до выбранного объекта/кости
    bool postFailed() const { return postBad_; }
    void freeStillTargets();

    LineBatch& lines() { return lines_; }
    void setPixelScale(float s) { pixelScale_ = s; }
    static View cameraView(const Object& cam, float aspect);
    static int maxExportSide();
    // Каскадные карты теней (CSM): 1..3 каскада по 2048x2048
    void setShadowCascades(int n) { casWanted_ = n < 1 ? 1 : (n > 3 ? 3 : n); }
    int shadowCascades() const { return casWanted_; }

private:
    struct Target {
        GLuint fbo = 0, color = 0, depth = 0;
        int w = 0, h = 0;
    };
    struct TargetSet {
        Target hdr, accum, ldr;
        Target ao[2];
        std::vector<Target> bloom;
        bool hasAccum = false;
    };
    struct PostSet {
        Target a, b, vel, half[2];
        bool alive() const { return a.fbo != 0; }
    };
    struct Locs {
        GLint vp = -1, model = -1, nrm = -1, joints = -1, skinned = -1;
        GLint tex = -1, texMR = -1, texN = -1, texE = -1, texO = -1, shadow = -1;
        GLint hasTex = -1, hasMR = -1, hasN = -1, hasE = -1, hasO = -1, alphaMode = -1, cutoff = -1;
        GLint metal = -1, rough = -1, nScale = -1, emis = -1, tint = -1, useVC = -1;
        GLint cam = -1, L = -1, sunCol = -1, lightVP = -1, texel = -1, shadowSoft = -1, shadowOn = -1, pass = -1;
        GLint shadowRaw = -1, uvPerM = -1, shRange = -1, contact = -1, casFar = -1, casUv = -1, nCas = -1, camFwd = -1;
        GLint sp = -1, spIn = -1, glass = -1;
        GLint texB = -1, bloodMode = -1, blood = -1, bloodCol = -1, bloodOrg = -1;
        GLint wet = -1, snow = -1, fogDen = -1, skyTop = -1, skyHor = -1, skyGnd = -1, skyBright = -1, pl = -1, plc = -1, nPl = -1, outScale = -1, isFloor = -1, fogCol = -1, rim = -1, specK = -1, plk = -1, dfog = -1, dfogR = -1;
    };
    struct FrameLights {
        bool hasSun = false;
        float sunBase = 0.f;
        Vec3 sunDir{0.4f, 0.8f, 0.4f}, sunCol{0, 0, 0};
        float pl[32] = {0}, plc[24] = {0};
        float plk[8] = {2, 2, 2, 2, 2, 2, 2, 2};   // показатель затухания каждой лампы
        float sp[32] = {0}, spIn[8] = {0};  // фонарики: направление и cos внешнего угла (-2 = точечный), cos внутреннего
        int n = 0;
        struct Beam { Vec3 pos, dir, col; float len, ang, k; };
        std::vector<Beam> beams;
        float skyTop[3] = {0.22f, 0.42f, 0.85f}, skyHor[3] = {0.78f, 0.84f, 0.92f}, skyGnd[3] = {0.2f, 0.19f, 0.18f};
        float skyBright = 0.6f, stars = 0.f, moon = 0.f;
        float fogCol[3] = {0.7f, 0.75f, 0.8f}, fogDen = 0.f;  // туман: цвет и плотность
        float wet = 0.f, snow = 0.f, flash = 0.f;               // мокрые поверхности, снег на верхних гранях, вспышка молнии
        int weather = 0;
        float weatherAmt = 0.f, wind = 0.f, litLevel = 1.f;
    };

    bool buildPrograms();
    GLuint compile(const char* vs, const char* fs, const char* tag);
    bool makeTarget(Target& t, int w, int h, GLenum colorFmt, bool depthTex, bool filter);
    void freeTarget(Target& t);
    void ensureSet(TargetSet& s, int w, int h, bool accum);
    void freeSet(TargetSet& s);
    bool testFloatTargets();
    static const char* fullVS();
    // видео-референс: подготовка кадра (exact - для экспорта: ждёт точный кадр) и рисование
    bool prepareVideoRef(Scene& sc, bool exact);
    void drawVideoRef(Scene& sc, bool background, int dstW, int dstH);
    void releaseVideoRef();
    bool ensurePostPrograms();
    void ensurePost(PostSet& p, int w, int h, bool needVel, bool needHalf);
    void freePost(PostSet& p);
    void drawVelocity(Scene& sc, PostSet& ps, const Mat4& vp, const Mat4& pvp, const MotionPrev& mp);
    // Возвращает текстуру с результатом (или src, если ничего не включено)
    GLuint postProcess(Scene& sc, TargetSet& s, PostSet& ps, GLuint src, bool srcUnscaled, const View& v, const PostFx& fx, const MotionPrev* mp);
    void overlayAfterPost(Scene& sc, TargetSet& s, const View& v, const Overlay& ov);

    static void applyTimeOfDay(const RenderSettings& r, FrameLights& fl, bool sunObjExists);
    static void applyWeather(const RenderSettings& r, FrameLights& fl, float seconds);
    void drawWeather(const View& v, const FrameLights& fl, float seconds);
    void gatherLights(Scene& sc, FrameLights& fl);
    void shadowPass(Scene& sc, const FrameLights& fl, int pass, Mat4& lightVP, float softness, const View* cam = nullptr);
    void scenePass(Scene& sc, TargetSet& s, const View& v, const Mat4& lightVP, const FrameLights& fl, int pass, bool realtime, const Overlay* ov);
    void drawModels(Scene& sc, int pass, const Locs& L, const Vec3& eye);  // 0 тень, 1 непрозрачное, 2 прозрачное
    void drawFloor(Scene& sc, const Locs& L);
    void drawSky(Scene& sc, const View& v, const FrameLights& fl);
    void drawBeams(const FrameLights& fl, const View& v);
    void buildOverlay(Scene& sc, const View& v, const Overlay& ov);
    void outlinePass(Scene& sc, const View& v, int rw, int rh, GLuint targetFbo, RectI r, float scale, Object* o);
    void ssaoPass(TargetSet& s, const View& v, int pass, float strength);
    void bloomPass(TargetSet& s, GLuint srcTex, float threshold);
    void tonemap(TargetSet& s, GLuint hdrTex, bool useAo, GLuint dstFbo, RectI r, Scene& sc, bool fxaa);
    void accumulate(TargetSet& s, float weight, bool useAo);
    void fullscreen();

    bool ready_ = false, hdrFloat_ = true;
    float outScale_ = 1.f, inScale_ = 1.f;
    GLuint pbr_ = 0, depthP_ = 0, beam_ = 0, sky_ = 0, ssao_ = 0, blur_ = 0, down_ = 0, up_ = 0, tone_ = 0, fxaa_ = 0, acc_ = 0;
    Locs L_, dL_, mL_;
    GLuint maskP_ = 0, outlineP_ = 0;
    GLint maskJsel_ = -1, maskUseSel_ = -1;
    bool vpSolid_ = false;                 // быстрый вьюпорт (Solid): без теневых проходов, DoF и Motion Blur
    bool cullOn_ = false; Mat4 cullVP_;    // отсечение по пирамиде видимости в основных проходах вьюпорта
    int cullStat_ = 0, drawStat_ = 0;      // сколько мешей отсечено / нарисовано в последнем кадре (для проверки)
    Target mask_;
    GLuint emptyVao_ = 0;
    GLuint weatherP_ = 0;
    GLuint shadowTex_ = 0, shadowFbo_ = 0, rawSampler_ = 0;  // shadowTex_ - массив глубины (слой на каскад)
    GLuint shadowFboL_[3] = {0, 0, 0};
    int casWanted_ = 3, nCas_ = 1;
    Mat4 casVP_[3];
    float casFar_[3] = {1e9f, 1e9f, 1e9f}, casUv_[3] = {0.1f, 0.1f, 0.1f};
    int shadowSize_ = 2048;
    GLuint whiteTex_ = 0;
    std::map<std::string, Texture> imgCache_;
    GLuint imageTexture(const std::string& path, bool srgb);
    MeshData floorMesh_;
    TargetSet rt_, st_;
    LineBatch lines_;
    PostSet rtP_, stP_;
    GLuint velP_ = 0, mbP_ = 0, dofA_ = 0, dofB_ = 0, dofC_ = 0, ovFbo_ = 0;
    bool postBad_ = false, postProgs_ = false, prevJoints_ = true;
    GLenum velFmt_ = GL_RG16F;
    VideoRef vref_;
    GLuint vrP_ = 0, vrTex_ = 0;
    int vrTexW_ = 0, vrTexH_ = 0, vrIdx_ = -1;
public:
    GLuint previewTexture(const std::string& path) { return imageTexture(path, true); }   // миниатюра картинки материала в интерфейсе
    void setViewportSolid(bool b) { vpSolid_ = b; }
    bool viewportSolid() const { return vpSolid_; }
    int cullSkipped() const { return cullStat_; }
    int meshesDrawn() const { return drawStat_; }
    float videoRefAspect() const { return vrTexH_ > 0 ? (float)vrTexW_ / (float)vrTexH_ : 0.f; }   // 0 - видео не загружено
private:
    bool vrBg_ = false, vrFg_ = false;   // в этом кадре видео рисуется за сценой / поверх
    GLuint unscaledTex_ = 0;  // результат постобработки из накопителя (без масштаба вывода)
    Mat4 lastLightVP_;
    Vec3 sceneCenter_{0, 1, 0};
    float sceneRadius_ = 4.f;
    float shHalf_ = 4.f, shDepth_ = 24.f;  // размер карты теней в метрах (по ширине/глубине) для расчёта мягкости
    float pixelScale_ = 1.f;
    Scene* fxScene_ = nullptr;
    Vec3 sunDir_{0, 1, 0};
    bool hasSun_ = false, contactOn_ = true;
    GLint uSky_[8] = {0};
    // uniform-локации постобработки
    GLint tU_[24] = {0}, sU_[16] = {0}, bU_[8] = {0}, dU_[8] = {0}, uU_[8] = {0}, fU_[4] = {0}, aU_[4] = {0}, skU_[12] = {0};
};

}  // namespace eng
