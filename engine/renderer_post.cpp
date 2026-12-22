// Постобработка рендерера: размытие в движении по объектам (карта скоростей, в т.ч. со скелетной анимацией)
// и глубина резкости с боке в половинном разрешении. Всё выключено по умолчанию: пока флаги не включены,
// ни один FBO, шейдер или проход не создаётся.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include "log.h"
#include "renderer.h"

namespace eng {

// ---------------------------------------------------------------- шейдеры
// Карта скоростей: (currNDC - prevNDC) * 0.5 = смещение в UV за кадр. Позиции в clip-пространстве в highp.
static const char* kVelVSBody = R"(
layout(location=0) in vec3 a_pos;
layout(location=2) in vec4 a_col;
layout(location=3) in uvec4 a_j;
layout(location=4) in vec4 a_w;
layout(location=5) in vec2 a_uv;
uniform highp mat4 u_vp;
uniform highp mat4 u_pvp;
uniform highp mat4 u_model;
uniform highp mat4 u_pmodel;
uniform highp mat4 u_joints[64];
#if PREV_JOINTS
uniform highp mat4 u_pjoints[64];
#endif
uniform int u_skinned;
out vec2 v_uv;
out vec4 v_c;
out highp vec4 v_cur;
out highp vec4 v_prev;
void main(){
  highp vec4 p = vec4(a_pos, 1.0);
  highp vec4 pp = p;
  if (u_skinned != 0) {
    highp mat4 s = a_w.x*u_joints[a_j.x] + a_w.y*u_joints[a_j.y] + a_w.z*u_joints[a_j.z] + a_w.w*u_joints[a_j.w];
    p = s * p;
#if PREV_JOINTS
    highp mat4 ps = a_w.x*u_pjoints[a_j.x] + a_w.y*u_pjoints[a_j.y] + a_w.z*u_pjoints[a_j.z] + a_w.w*u_pjoints[a_j.w];
    pp = ps * pp;
#else
    pp = p;
#endif
  }
  v_uv = a_uv; v_c = a_col;
  v_cur = u_vp * (u_model * p);
  v_prev = u_pvp * (u_pmodel * pp);
  gl_Position = v_cur;
}
)";
static const char* kVelFS = R"(#version 300 es
precision highp float;
in vec2 v_uv; in vec4 v_c; in highp vec4 v_cur; in highp vec4 v_prev;
uniform sampler2D u_tex; uniform int u_hasTex; uniform int u_alphaMode; uniform float u_cutoff;
out vec4 o;
void main(){
  if (u_alphaMode == 1) { float a = v_c.a * (u_hasTex != 0 ? texture(u_tex, v_uv).a : 1.0); if (a < u_cutoff) discard; }
  highp vec2 c = v_cur.xy / v_cur.w;
  highp vec2 p = v_prev.w > 0.0001 ? v_prev.xy / v_prev.w : c;
  o = vec4((c - p) * 0.5, 0.0, 0.0);
}
)";

// Размытие по скорости: 6-8 выборок вдоль вектора скорости, глубина решает, кто на кого может «налезть»
// (по McGuire и др.): фон не размывается поверх неподвижного переднего плана, а быстрый предмет
// оставляет шлейф и на неподвижном фоне.
static const char* kMbFS = R"(#version 300 es
precision highp float;
uniform sampler2D u_src; uniform sampler2D u_vel; uniform sampler2D u_depth;
uniform vec2 u_size; uniform vec2 u_pz; uniform float u_scale; uniform int u_n; uniform float u_maxLen;
uniform mat4 u_sky; uniform int u_skyOn;
in vec2 v_uv; out vec4 o;
float linz(float d){ return u_pz.y / (d * 2.0 - 1.0 + u_pz.x); }
vec2 velAt(vec2 uv, float d){
  vec2 v = texture(u_vel, uv).rg;
  if (u_skyOn != 0 && d >= 0.99999) {
    vec4 c = u_sky * vec4(uv * 2.0 - 1.0, 1.0, 1.0);
    v = (uv * 2.0 - 1.0 - c.xy / c.w) * 0.5;
  }
  v *= u_scale;
  float l = length(v);
  return l > u_maxLen ? v * (u_maxLen / l) : v;
}
float cone(float dist, float len){ return clamp(1.0 - dist / max(len, 0.0001), 0.0, 1.0); }
void main(){
  vec4 c0 = texture(u_src, v_uv);
  float d0 = texture(u_depth, v_uv).r;
  float zX = linz(d0);
  vec2 vX = velAt(v_uv, d0);
  // самая быстрая скорость поблизости: неподвижный пиксель рядом с летящим предметом тоже получает шлейф
  vec2 vg = vX;
  float lg = length(vX);
  const vec2 dirs[8] = vec2[8](vec2(1,0), vec2(-1,0), vec2(0,1), vec2(0,-1), vec2(.7,.7), vec2(-.7,.7), vec2(.7,-.7), vec2(-.7,-.7));
  for (int k = 0; k < 8; k++) {
    vec2 uv2 = v_uv + dirs[k] * u_maxLen * 0.5;
    float d2 = texture(u_depth, uv2).r;
    vec2 v2 = velAt(uv2, d2);
    float l2 = length(v2);
    if (l2 > lg) { lg = l2; vg = v2; }
  }
  float lenPx = length(vg * u_size);
  if (lenPx < 1.0) { o = c0; return; }
  float lenX = length(vX * u_size);
  float j = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
  float ze = 0.12 * zX + 0.05;
  float wsum = float(u_n) / max(1.0, lenPx);
  vec3 sum = c0.rgb * wsum;
  for (int i = 0; i < u_n; i++) {
    float t = (float(i) + j) / float(u_n) - 0.5;
    vec2 uvY = v_uv + vg * t;
    float dY = texture(u_depth, uvY).r;
    float zY = linz(dY);
    vec2 vY = velAt(uvY, dY);
    float dist = abs(t) * lenPx;
    float front = clamp(1.0 - (zY - zX) / ze, 0.0, 1.0);   // сэмпл ближе центра или вровень
    float back = clamp(1.0 - (zX - zY) / ze, 0.0, 1.0);    // сэмпл дальше центра или вровень
    float w = front * cone(dist, 0.5 * length(vY * u_size)) + back * cone(dist, 0.5 * lenX);
    sum += texture(u_src, uvY).rgb * w;
    wsum += w;
  }
  o = vec4(sum / max(wsum, 0.0001), c0.a);
}
)";

// DoF, проход A: полное разрешение -> половинное, цвет + знаковый CoC (в пикселях полного кадра; ближе фокуса < 0)
static const char* kDofAFS = R"(#version 300 es
precision highp float;
uniform sampler2D u_src; uniform sampler2D u_depth;
uniform vec2 u_texel; uniform vec2 u_pz; uniform float u_fd; uniform float u_k; uniform float u_maxCoc; uniform int u_skipSky;
in vec2 v_uv; out vec4 o;
float linz(float d){ return u_pz.y / (d * 2.0 - 1.0 + u_pz.x); }
float cocAt(vec2 uv){
  float d = texture(u_depth, uv).r;
  if (u_skipSky != 0 && d >= 0.99999) return 0.0;  // видео-подложка не размывается
  float z = linz(d);
  return clamp(u_k * (z - u_fd) / z, -u_maxCoc, u_maxCoc);
}
void main(){
  vec3 acc = vec3(0.0); float ws = 0.0; float cs = 0.0; float cmin = 1e9;
  for (int i = 0; i < 4; i++) {
    vec2 off = vec2(float(i & 1) * 2.0 - 1.0, float(i >> 1) * 2.0 - 1.0) * 0.5 * u_texel;
    vec3 c = texture(u_src, v_uv + off).rgb;
    float w = 1.0 / (1.0 + 0.25 * max(max(c.r, c.g), c.b));
    acc += c * w; ws += w;
    float k = cocAt(v_uv + off);
    cs += k; cmin = min(cmin, k);
  }
  float coc = cmin < -1.0 ? cmin : cs * 0.25;
  o = vec4(acc / ws, coc * 0.5);
}
)";

// Проход B: сбор по спирали Vogel в половинном разрешении, проверка CoC соседей (глубина через знак CoC)
static const char* kDofBFS = R"(#version 300 es
precision highp float;
uniform sampler2D u_half; uniform vec2 u_texel; uniform float u_maxHalf; uniform int u_n;
in vec2 v_uv; out vec4 o;
void main(){
  vec4 c0 = texture(u_half, v_uv);
  float cc = c0.a;
  float nearC = 0.0;
  const vec2 dirs[4] = vec2[4](vec2(1,0), vec2(-1,0), vec2(0,1), vec2(0,-1));
  for (int k = 0; k < 4; k++) {
    float pc = texture(u_half, v_uv + dirs[k] * u_maxHalf * 0.5 * u_texel).a;
    if (pc < 0.0) nearC = max(nearC, -pc);
  }
  float R = max(abs(cc), 0.6 * nearC);
  if (R < 0.5) { o = vec4(c0.rgb, abs(cc)); return; }
  float ang0 = 6.2831853 * fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
  vec3 acc = c0.rgb; float wsum = 1.0;
  float nearW = 0.0, nearEff = 0.0;
  for (int i = 0; i < u_n; i++) {
    float r = sqrt((float(i) + 0.5) / float(u_n));
    float a = float(i) * 2.39996323 + ang0;
    float dist = r * R;
    vec4 s = texture(u_half, v_uv + vec2(cos(a), sin(a)) * dist * u_texel);
    float sc = s.a;
    float eff = abs(sc);
    if (sc > cc + 0.5) eff = min(eff, max(abs(cc), 1.0));  // дальний сэмпл не размывается поверх ближнего
    float w = clamp(eff - dist + 1.0, 0.0, 1.0);
    acc += s.rgb * w; wsum += w;
    if (sc < cc - 0.5) { nearW += w; nearEff = max(nearEff, eff); }
  }
  float spill = min(1.0, 2.0 * nearW / wsum) * nearEff;
  o = vec4(acc / wsum, max(abs(cc), spill));
}
)";

// Проход C: полное разрешение, смесь резкого и размытого по CoC
static const char* kDofCFS = R"(#version 300 es
precision highp float;
uniform sampler2D u_src; uniform sampler2D u_depth; uniform sampler2D u_blur;
uniform vec2 u_pz; uniform float u_fd; uniform float u_k; uniform float u_maxCoc; uniform int u_skipSky;
in vec2 v_uv; out vec4 o;
float linz(float d){ return u_pz.y / (d * 2.0 - 1.0 + u_pz.x); }
void main(){
  vec4 sharp = texture(u_src, v_uv);
  float d0 = texture(u_depth, v_uv).r;
  float z = linz(d0);
  float a = (u_skipSky != 0 && d0 >= 0.99999) ? 0.0 : abs(clamp(u_k * (z - u_fd) / z, -u_maxCoc, u_maxCoc));
  vec3 bl = texture(u_blur, v_uv).rgb;
  float ba = texelFetch(u_blur, ivec2(gl_FragCoord.xy * 0.5), 0).a * 2.0;
  float m = smoothstep(0.5, 2.0, max(a, ba));
  o = vec4(mix(sharp.rgb, bl, m), sharp.a);
}
)";

// ---------------------------------------------------------------- программы и цели
bool Renderer::ensurePostPrograms() {
    if (postProgs_) return !postBad_;
    postProgs_ = true;
    GLint maxV = 0;
    glGetIntegerv(GL_MAX_VERTEX_UNIFORM_VECTORS, &maxV);
    // 64 + 64 матрицы костей = 512 векторов: на слабых GPU скорости костей прошлого кадра не используем
    prevJoints_ = maxV >= 900;
    std::string vs = std::string("#version 300 es\n#define PREV_JOINTS ") + (prevJoints_ ? "1" : "0") + "\n" + kVelVSBody;
    velP_ = compile(vs.c_str(), kVelFS, "velocity");
    mbP_ = compile(fullVS(), kMbFS, "motionblur");
    dofA_ = compile(fullVS(), kDofAFS, "dofA");
    dofB_ = compile(fullVS(), kDofBFS, "dofB");
    dofC_ = compile(fullVS(), kDofCFS, "dofC");
    if (!velP_ || !mbP_ || !dofA_ || !dofB_ || !dofC_) postBad_ = true;
    // формат карты скоростей: RG16F, а если он не рисуется - RGBA16F
    Target t;
    velFmt_ = GL_RG16F;
    if (!makeTarget(t, 4, 4, GL_RG16F, false, false)) velFmt_ = GL_RGBA16F;
    freeTarget(t);
    while (glGetError() != GL_NO_ERROR) {}
    if (velFmt_ == GL_RGBA16F) {
        Target t2;
        if (!makeTarget(t2, 4, 4, GL_RGBA16F, false, false)) postBad_ = true;
        freeTarget(t2);
        while (glGetError() != GL_NO_ERROR) {}
    }
    if (postBad_) ENG_LOG("post effects unavailable on this GPU");
    return !postBad_;
}

void Renderer::freePost(PostSet& p) {
    freeTarget(p.a); freeTarget(p.b); freeTarget(p.vel);
    freeTarget(p.half[0]); freeTarget(p.half[1]);
}

void Renderer::ensurePost(PostSet& p, int w, int h, bool needVel, bool needHalf) {
    GLenum hf = hdrFloat_ ? GL_RGBA16F : GL_RGBA8;
    if (p.a.w != w || p.a.h != h) {
        freePost(p);
        makeTarget(p.a, w, h, hf, false, true);
        makeTarget(p.b, w, h, hf, false, true);
    }
    if (needVel && (p.vel.w != w || p.vel.h != h)) { freeTarget(p.vel); makeTarget(p.vel, w, h, velFmt_, true, false); }
    if (!needVel && p.vel.fbo) freeTarget(p.vel);
    int hw = std::max(1, w / 2), hh = std::max(1, h / 2);
    if (needHalf && (p.half[0].w != hw || p.half[0].h != hh)) {
        freeTarget(p.half[0]); freeTarget(p.half[1]);
        makeTarget(p.half[0], hw, hh, hf, false, true);
        makeTarget(p.half[1], hw, hh, hf, false, true);
    }
    if (!needHalf && p.half[0].fbo) { freeTarget(p.half[0]); freeTarget(p.half[1]); }
}

// ---------------------------------------------------------------- позы
void Renderer::snapPoses(const Scene& sc, std::vector<PoseSnap>& out) {
    out.clear();
    for (auto& op : sc.objects) {
        const Object& o = *op;
        if (o.type != ObjType::Model || !o.anim) continue;
        PoseSnap s;
        s.id = o.id;
        s.world = o.world;
        s.nodeWorld = o.anim->world;
        s.joints = o.anim->jointMat;
        out.push_back(std::move(s));
    }
}

static double nowSec() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Вьюпорт: хранит позу предыдущего кадра сцены. Если кадр сцены не менялся дольше 0.25 с (пауза) или
// прыгнул больше чем на 2 кадра (перемотка) - скорость равна нулю, размытия нет.
void Renderer::trackMotion(Scene& sc, const View& v, bool camMode, MotionPrev& m) {
    float f = sc.frame();
    double now = nowSec();
    if (f != m.lastFrame) {
        if (std::fabs(f - m.lastFrame) <= 2.01f && !m.lastPoses.empty()) {
            m.poses = m.lastPoses;
            m.prevView = m.lastView; m.prevProj = m.lastProj;
            m.valid = true;
        } else m.valid = false;
        snapPoses(sc, m.lastPoses);
        m.lastView = v.view; m.lastProj = v.proj;
        m.lastFrame = f;
        m.lastChange = now;
    } else if (now - m.lastChange > 0.25) {
        m.valid = false;
    }
    m.cam = camMode && m.valid;
}

// ---------------------------------------------------------------- настройки и автофокус
bool Renderer::autofocusDistance(Scene& sc, const View& v, float& dist) {
    const RenderSettings& r = sc.render;
    Object* o = sc.find(r.dofTarget);
    if (!o) return false;
    Vec3 p;
    if (r.dofBone >= 0 && sc.boneWorldPos(*o, r.dofBone, p)) {
    } else {
        Vec3 lo, hi;
        if (o->type == ObjType::Model && sc.localBox(*o, lo, hi)) p = transformPoint(o->world * o->fit, (lo + hi) * 0.5f);
        else p = {o->world.m[12], o->world.m[13], o->world.m[14]};
    }
    Vec3 fwd = normalize(-Vec3(v.view.m[2], v.view.m[6], v.view.m[10]));
    float d = dot(p - v.eye, fwd);
    if (d < 0.1f) return false;
    dist = d;
    return true;
}

PostFx Renderer::postFromSettings(Scene& sc, const View& v, bool exportMode) {
    const RenderSettings& r = sc.render;
    PostFx fx;
    const float mbSt = Scene::sampleScalarKeys(r.mbKeys, sc.frame(), r.mbStrength);   // ключи силы: на воспроизведении и в экспорте
    fx.mb = (exportMode ? r.mbExport : r.mbView) && r.mbShutter > 0.001f && mbSt > 0.001f;
    fx.dof = exportMode ? r.dofExport : r.dofView;
    fx.shutter = r.mbShutter; fx.mbStrength = mbSt;
    const FxNow& cn = sc.fxNow;   // FX-клипы включают эффект на время клипа, даже если он выключен в «Рендер»
    if (cn.v[FXC_MOTION_BLUR] > 0.001f) {
        fx.mb = true; fx.shutter = std::max(0.5f, r.mbShutter);
        fx.mbStrength = (exportMode ? r.mbExport : r.mbView) ? std::max(mbSt, cn.v[FXC_MOTION_BLUR]) : cn.v[FXC_MOTION_BLUR];
    }
    fx.mbSamples = clampf((float)r.mbSamples, 6.f, 8.f);
    fx.fstop = std::max(0.7f, r.dofFStop);
    fx.focus = std::max(0.2f, r.dofFocus);
    fx.dofSamples = (int)clampf((float)r.dofSamples, 8.f, 12.f);
    if (cn.v[FXC_DOF] > 0.001f) {
        float fs = 16.f / (1.f + 5.f * cn.v[FXC_DOF]);
        fx.fstop = fx.dof ? std::min(std::max(0.7f, r.dofFStop), fs) : fs;
        fx.dof = true;
    }
    float d = 0;
    if (fx.dof && r.dofAuto && autofocusDistance(sc, v, d)) fx.focus = d;
    return fx;
}

// ---------------------------------------------------------------- проход скоростей
void Renderer::drawVelocity(Scene& sc, PostSet& ps, const Mat4& vp, const Mat4& pvp, const MotionPrev& mp) {
    Target& vt = ps.vel;
    glBindFramebuffer(GL_FRAMEBUFFER, vt.fbo);
    glViewport(0, 0, vt.w, vt.h);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glUseProgram(velP_);
    auto U = [&](const char* n) { return glGetUniformLocation(velP_, n); };
    GLint uVP = U("u_vp"), uPVP = U("u_pvp"), uM = U("u_model"), uPM = U("u_pmodel"), uJ = U("u_joints"), uPJ = U("u_pjoints"), uSk = U("u_skinned");
    GLint uTex = U("u_tex"), uHas = U("u_hasTex"), uAm = U("u_alphaMode"), uCut = U("u_cutoff");
    glUniformMatrix4fv(uVP, 1, GL_FALSE, vp.m);
    glUniformMatrix4fv(uPVP, 1, GL_FALSE, pvp.m);
    glUniform1i(uTex, 0);
    glActiveTexture(GL_TEXTURE0);
    glEnable(GL_CULL_FACE); glCullFace(GL_BACK);
    // пол: статичен, но закрывает глубину и несёт скорость камеры
    if (sc.render.floor && !vrBg_) {
        Mat4 I;
        glUniformMatrix4fv(uM, 1, GL_FALSE, I.m);
        glUniformMatrix4fv(uPM, 1, GL_FALSE, I.m);
        glUniform1i(uSk, 0); glUniform1i(uHas, 0); glUniform1i(uAm, 0); glUniform1f(uCut, 0.f);
        glBindTexture(GL_TEXTURE_2D, whiteTex_);
        floorMesh_.draw();
    }
    for (auto& op : sc.objects) {
        Object& o = *op;
        if (o.type != ObjType::Model || !o.visibleNow || o.glass || o.model < 0 || o.model >= (int)sc.models.size() || !sc.models[o.model].model || !o.anim) continue;
        const Model& m = *sc.models[o.model].model;
        const PoseSnap* ps0 = nullptr;
        for (const auto& s : mp.poses) if (s.id == o.id) { ps0 = &s; break; }
        bool havePrev = ps0 && ps0->nodeWorld.size() == o.anim->world.size();
        Mat4 base = o.world * o.fit;
        Mat4 pbase = havePrev ? ps0->world * o.fit : base;
        int lastSkin = -2;
        for (int ni : m.order) {
            for (int mi : m.nodes[ni].meshes) {
                if (o.meshHidden(mi)) continue;
                const MeshData* mptr = &m.meshes[mi];
                if (o.clothRt && (size_t)mi < o.clothRt->meshes.size() && !o.clothRt->meshes[(size_t)mi].verts.empty()) {
                    MeshData& cm = o.clothRt->meshes[(size_t)mi];
                    if (!cm.vao) cm.upload(); else if (cm.stale) cm.updateVerts();
                    mptr = &cm;
                }
                const MeshData& md = *mptr;
                if (md.alphaMode == 2) continue;
                bool skinned = md.skin >= 0 && md.skin < (int)o.anim->jointMat.size();
                Mat4 M, PM;
                if (skinned) {
                    M = base; PM = pbase;
                    if (lastSkin != md.skin) {
                        const auto& jm = o.anim->jointMat[md.skin];
                        glUniformMatrix4fv(uJ, (GLsizei)std::min<size_t>(jm.size(), kMaxJoints), GL_FALSE, jm[0].m);
                        if (prevJoints_ && uPJ >= 0) {
                            const std::vector<Mat4>* pj = (havePrev && md.skin < (int)ps0->joints.size() && ps0->joints[md.skin].size() == jm.size()) ? &ps0->joints[md.skin] : &jm;
                            glUniformMatrix4fv(uPJ, (GLsizei)std::min<size_t>(pj->size(), kMaxJoints), GL_FALSE, (*pj)[0].m);
                        }
                        lastSkin = md.skin;
                    }
                } else if (md.modelSpace) { M = base; PM = pbase; }
                else {
                    M = base * o.anim->world[ni];
                    PM = pbase * (havePrev ? ps0->nodeWorld[ni] : o.anim->world[ni]);
                }
                if ((size_t)mi < o.meshM.size()) { M = o.meshM[(size_t)mi] * M; PM = o.meshM[(size_t)mi] * PM; }
                glUniformMatrix4fv(uM, 1, GL_FALSE, M.m);
                glUniformMatrix4fv(uPM, 1, GL_FALSE, PM.m);
                glUniform1i(uSk, skinned ? 1 : 0);
                bool tex = md.texture >= 0 && md.texture < (int)m.textures.size() && m.textures[md.texture].id;
                glUniform1i(uHas, tex ? 1 : 0);
                glUniform1i(uAm, md.alphaMode);
                glUniform1f(uCut, md.alphaCutoff);
                glBindTexture(GL_TEXTURE_2D, tex ? m.textures[md.texture].id : whiteTex_);
                if (md.doubleSided) glDisable(GL_CULL_FACE); else glEnable(GL_CULL_FACE);
                md.draw();
            }
        }
    }
    glEnable(GL_CULL_FACE);
    glBindVertexArray(0);
}

// ---------------------------------------------------------------- главный проход
GLuint Renderer::postProcess(Scene& sc, TargetSet& s, PostSet& ps, GLuint src, bool srcUnscaled, const View& v, const PostFx& fx, const MotionPrev* mp) {
    (void)sc;
    unscaledTex_ = 0;
    if (!ensurePostPrograms()) return src;
    bool doMb = fx.mb && mp && mp->valid;
    bool doDof = fx.dof;
    if (!doMb && !doDof) {
        freePost(ps);
        return src;
    }
    int w = s.hdr.w, h = s.hdr.h;
    ensurePost(ps, w, h, doMb, doDof);
    if (!ps.a.fbo || (doMb && !ps.vel.fbo) || (doDof && !ps.half[0].fbo)) return src;
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    GLuint cur = src;
    Target* free0 = &ps.a;
    Target* free1 = &ps.b;
    float pz[2] = {v.proj.m[10], v.proj.m[14]};
    Mat4 vp = v.proj * v.view;

    if (doMb) {
        Mat4 pvp = mp->cam ? mp->prevProj * mp->prevView : vp;
        drawVelocity(sc, ps, vp, pvp, *mp);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glBindFramebuffer(GL_FRAMEBUFFER, free0->fbo);
        glViewport(0, 0, w, h);
        glUseProgram(mbP_);
        auto U = [&](const char* n) { return glGetUniformLocation(mbP_, n); };
        glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, cur);
        glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, ps.vel.color);
        glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, s.hdr.depth);
        glUniform1i(U("u_src"), 0); glUniform1i(U("u_vel"), 1); glUniform1i(U("u_depth"), 2);
        glUniform2f(U("u_size"), (float)w, (float)h);
        glUniform2f(U("u_pz"), pz[0], pz[1]);
        glUniform1f(U("u_scale"), fx.shutter * fx.mbStrength);
        glUniform1i(U("u_n"), fx.mbSamples);
        glUniform1f(U("u_maxLen"), 0.06f);
        // небо: скорость от поворота камеры
        bool sky = mp->cam && !vrBg_;  // видео-подложка привязана к кадру: от поворота камеры не размывается
        glUniform1i(U("u_skyOn"), sky ? 1 : 0);
        Mat4 vr = v.view, pr = mp->prevView;
        vr.m[12] = vr.m[13] = vr.m[14] = 0.f;
        pr.m[12] = pr.m[13] = pr.m[14] = 0.f;
        Mat4 sk = (mp->prevProj * pr) * inverse(v.proj * vr);
        glUniformMatrix4fv(U("u_sky"), 1, GL_FALSE, sk.m);
        fullscreen();
        cur = free0->color;
        std::swap(free0, free1);
    }

    if (doDof) {
        const float sensorH = 24.f;           // мм
        const float kBoost = 2.5f;            // художественное усиление: сцены телефона мелкие, физически честный DoF почти незаметен
        float fmm = sensorH * 0.5f * v.proj.m[5];
        float fd = std::max(fx.focus, fmm * 0.0011f);
        float cocMm = (fmm * fmm) / (fx.fstop * std::max(1.f, fd * 1000.f - fmm));
        float k = cocMm * (h / sensorH) * kBoost;  // пиксели полного кадра на единицу (z - fd)/z
        float maxCoc = clampf(h * 0.022f, 6.f, 40.f);
        Target& h0 = ps.half[0];
        Target& h1 = ps.half[1];
        glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, cur);
        glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, s.hdr.depth);
        // A
        glBindFramebuffer(GL_FRAMEBUFFER, h0.fbo);
        glViewport(0, 0, h0.w, h0.h);
        glUseProgram(dofA_);
        glUniform1i(glGetUniformLocation(dofA_, "u_src"), 0);
        glUniform1i(glGetUniformLocation(dofA_, "u_depth"), 1);
        glUniform2f(glGetUniformLocation(dofA_, "u_texel"), 1.f / w, 1.f / h);
        glUniform2f(glGetUniformLocation(dofA_, "u_pz"), pz[0], pz[1]);
        glUniform1f(glGetUniformLocation(dofA_, "u_fd"), fd);
        glUniform1f(glGetUniformLocation(dofA_, "u_k"), k);
        glUniform1f(glGetUniformLocation(dofA_, "u_maxCoc"), maxCoc);
        glUniform1i(glGetUniformLocation(dofA_, "u_skipSky"), vrBg_ ? 1 : 0);
        fullscreen();
        // B
        glBindFramebuffer(GL_FRAMEBUFFER, h1.fbo);
        glViewport(0, 0, h1.w, h1.h);
        glUseProgram(dofB_);
        glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, h0.color);
        glUniform1i(glGetUniformLocation(dofB_, "u_half"), 0);
        glUniform2f(glGetUniformLocation(dofB_, "u_texel"), 1.f / h0.w, 1.f / h0.h);
        glUniform1f(glGetUniformLocation(dofB_, "u_maxHalf"), maxCoc * 0.5f);
        glUniform1i(glGetUniformLocation(dofB_, "u_n"), fx.dofSamples);
        fullscreen();
        // C
        glBindFramebuffer(GL_FRAMEBUFFER, free0->fbo);
        glViewport(0, 0, w, h);
        glUseProgram(dofC_);
        glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, cur);
        glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, s.hdr.depth);
        glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, h1.color);
        glUniform1i(glGetUniformLocation(dofC_, "u_src"), 0);
        glUniform1i(glGetUniformLocation(dofC_, "u_depth"), 1);
        glUniform1i(glGetUniformLocation(dofC_, "u_blur"), 2);
        glUniform2f(glGetUniformLocation(dofC_, "u_pz"), pz[0], pz[1]);
        glUniform1f(glGetUniformLocation(dofC_, "u_fd"), fd);
        glUniform1f(glGetUniformLocation(dofC_, "u_k"), k);
        glUniform1f(glGetUniformLocation(dofC_, "u_maxCoc"), maxCoc);
        glUniform1i(glGetUniformLocation(dofC_, "u_skipSky"), vrBg_ ? 1 : 0);
        fullscreen();
        cur = free0->color;
    }
    glActiveTexture(GL_TEXTURE0);
    if (srcUnscaled) unscaledTex_ = cur;
    return cur;
}

// Линии вьюпорта (сетка, значки, кости) рисуются уже после постобработки, чтобы их не размывало.
void Renderer::overlayAfterPost(Scene& sc, TargetSet& s, const View& v, const Overlay& ov) {
    if (!ovFbo_) glGenFramebuffers(1, &ovFbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, ovFbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s.ldr.color, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, s.hdr.depth, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return;
    glViewport(0, 0, s.hdr.w, s.hdr.h);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_TRUE);
    buildOverlay(sc, v, ov);
    lines_.flush(v.proj * v.view, s.hdr.w, s.hdr.h, 1.f, true);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, 0, 0);
}

// ---------------------------------------------------------------- видео-референс
// Подложка (Background) рисуется в HDR-цель до сцены. Чтобы после тон-маппинга кадр видео выглядел как исходный,
// значения переводятся обратным преобразованием тон-маппера (ACES, насыщенность, sRGB, контраст). Foreground Overlay
// рисуется уже после всех эффектов обычной полупрозрачной плоскостью.
static const char* kVrFS = R"(#version 300 es
precision highp float;
uniform sampler2D u_tex;
uniform vec2 u_off; uniform vec2 u_scale; uniform float u_opacity; uniform int u_mode;
uniform float u_exposure, u_contrast, u_sat, u_vig, u_outScale;
uniform vec4 u_user;   // x,y - сдвиг центра (uv, Y вверх), z - масштаб, w - поворот по часовой
uniform float u_ad; uniform int u_rot90; uniform vec2 u_flip;
in vec2 v_uv; out vec4 o;
vec3 acesInv(vec3 y){
  vec3 a = 2.43 * y - 2.51, b = 0.59 * y - 0.03, c = 0.14 * y;
  vec3 d = sqrt(max(b * b - 4.0 * a * c, 0.0));
  return max((-b - d) / (2.0 * a), 0.0);
}
void main(){
  vec2 uvp = v_uv - 0.5 - u_user.xy;
  uvp.x *= u_ad;
  float cs = cos(u_user.w), sn = sin(u_user.w);
  uvp = vec2(cs * uvp.x - sn * uvp.y, sn * uvp.x + cs * uvp.y) / max(u_user.z, 0.01);
  uvp.x /= u_ad;
  vec2 q = (uvp + 0.5 - u_off) / u_scale;
  if (u_flip.x > 0.5) q.x = 1.0 - q.x;
  if (u_flip.y > 0.5) q.y = 1.0 - q.y;
  for (int i = 0; i < 3; i++) { if (i < u_rot90) { vec2 c = q - 0.5; q = vec2(-c.y, c.x) + 0.5; } }
  bool inside = q.x >= 0.0 && q.x <= 1.0 && q.y >= 0.0 && q.y <= 1.0;
  if (u_mode == 0) {
    if (!inside) { o = vec4(0.0); return; }
    o = vec4(texture(u_tex, vec2(q.x, 1.0 - q.y)).rgb, u_opacity);
    return;
  }
  vec3 y = inside ? texture(u_tex, vec2(q.x, 1.0 - q.y)).rgb : vec3(0.0);
  vec2 qq = v_uv - 0.5;
  y /= max(0.2, 1.0 - u_vig * smoothstep(0.25, 0.95, length(qq) * 1.15));
  y = clamp(y, 0.0, 0.96);
  y = clamp((y - 0.5) / max(u_contrast, 0.2) + 0.5, 0.0, 0.96);
  vec3 c = mix(y / 12.92, pow((y + 0.055) / 1.055, vec3(2.4)), step(0.04045, y));
  float l = dot(c, vec3(0.2126, 0.7152, 0.0722));
  c = max(vec3(l) + (c - vec3(l)) / max(u_sat, 0.2), 0.0);
  c = acesInv(c) / 0.62 / u_exposure;
  o = vec4(c * u_outScale, 1.0);
}
)";

void Renderer::releaseVideoRef() {
    vref_.close();
    if (vrTex_) glDeleteTextures(1, &vrTex_);
    vrTex_ = 0; vrTexW_ = vrTexH_ = 0; vrIdx_ = -1;
    vrBg_ = vrFg_ = false;
}

bool Renderer::prepareVideoRef(Scene& sc, bool exact) {
    const RenderSettings& rs = sc.render;
    vrBg_ = vrFg_ = false;
    if (!rs.vrShow || rs.vrPath.empty()) {
        if (vref_.isOpen() || vrTex_) releaseVideoRef();  // выключено: ни потоков, ни памяти
        return false;
    }
    if (!vref_.isOpen() || vref_.path() != rs.vrPath) {
        if (vrTex_) { glDeleteTextures(1, &vrTex_); vrTex_ = 0; }
        vrTexW_ = vrTexH_ = 0; vrIdx_ = -1;
        if (!vref_.open(rs.vrPath)) return false;
    }
    if (!vrP_) {
        vrP_ = compile(fullVS(), kVrFS, "videoref");
        if (!vrP_) return false;
    }
    int idx = vref_.targetFrame(sc.frame(), rs.vrOffset, (float)std::max(1, sc.proj.fps));
    int actual = idx;
    std::shared_ptr<const Image> im = exact ? vref_.getExact(idx) : vref_.get(idx, &actual);
    if (exact) actual = idx;
    if (!im || im->w <= 0) return false;
    if (!vrTex_ || actual != vrIdx_ || im->w != vrTexW_ || im->h != vrTexH_) {
        if (!vrTex_ || im->w != vrTexW_ || im->h != vrTexH_) {
            if (vrTex_) glDeleteTextures(1, &vrTex_);
            glGenTextures(1, &vrTex_);
            glBindTexture(GL_TEXTURE_2D, vrTex_);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, im->w, im->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, im->rgba.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            vrTexW_ = im->w; vrTexH_ = im->h;
        } else {
            glBindTexture(GL_TEXTURE_2D, vrTex_);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, im->w, im->h, GL_RGBA, GL_UNSIGNED_BYTE, im->rgba.data());
        }
        vrIdx_ = actual;
    }
    vrBg_ = rs.vrMode == 0;
    vrFg_ = rs.vrMode != 0;
    return true;
}

void Renderer::drawVideoRef(Scene& sc, bool background, int dstW, int dstH) {
    const RenderSettings& rs = sc.render;
    if (!vrP_ || !vrTex_ || dstW < 1 || dstH < 1) return;
    float ad = (float)dstW / dstH, av = (float)vrTexW_ / std::max(1, vrTexH_);
    if (rs.vrRot90 & 1) av = 1.f / av;   // видео повёрнуто на 90°: меняются стороны
    float sx = 1.f, sy = 1.f;
    bool contain = rs.vrFit;
    if ((av > ad) == contain) sy = ad / av; else sx = av / ad;  // contain: вписать; иначе заполнить кадр с обрезкой
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glUseProgram(vrP_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, vrTex_);
    auto U = [&](const char* n) { return glGetUniformLocation(vrP_, n); };
    glUniform1i(U("u_tex"), 0);
    glUniform2f(U("u_off"), (1.f - sx) * 0.5f, (1.f - sy) * 0.5f);
    glUniform2f(U("u_scale"), sx, sy);
    glUniform4f(U("u_user"), rs.vrOffX, -rs.vrOffY, rs.vrScale, rs.vrRot);
    glUniform1f(U("u_ad"), ad);
    glUniform1i(U("u_rot90"), rs.vrRot90 & 3);
    glUniform2f(U("u_flip"), rs.vrFlipX ? 1.f : 0.f, rs.vrFlipY ? 1.f : 0.f);
    glUniform1f(U("u_opacity"), clampf(rs.vrOpacity, 0.f, 1.f));
    glUniform1i(U("u_mode"), background ? 1 : 0);
    glUniform1f(U("u_exposure"), std::pow(2.f, rs.exposure));
    glUniform1f(U("u_contrast"), rs.contrast);
    glUniform1f(U("u_sat"), rs.saturation);
    glUniform1f(U("u_vig"), rs.vignette ? 0.35f : 0.f);
    glUniform1f(U("u_outScale"), outScale_);
    if (background) glDisable(GL_BLEND);
    else { glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); }
    fullscreen();
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
}

}  // namespace eng
