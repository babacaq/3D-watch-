#include <functional>
#include "particles.h"

#include <algorithm>
#include <cmath>

#include "log.h"

namespace eng {

static const char* kVS = R"(#version 300 es
layout(location=0) in vec2 a_c;
layout(location=1) in vec4 i_ps;   // xyz, size
layout(location=2) in vec4 i_vr;   // vel xyz, rot
layout(location=3) in vec4 i_m;    // life01, type, seed, alpha
layout(location=4) in vec4 i_c;    // оттенок rgb
uniform mat4 u_vp; uniform vec3 u_right; uniform vec3 u_up; uniform vec3 u_cam;
out vec2 v_uv; out vec4 v_m; out vec4 v_c;
void main(){
  float sz = i_ps.w; vec3 p;
  float ty = i_m.y;
  bool seg = ty > 7.5 && ty < 8.5;                      // звено молнии / росчерка: вектор vel - полудлина
  bool jet = ty > 8.5 && ty < 9.5;                      // лепесток пламени: vel - ось (направление * длина), rot - угол вокруг оси
  bool ring = ty > 6.5 && ty < 7.5;                     // кольцо лежит на земле
  if (jet) {
    float len = max(length(i_vr.xyz), 1e-4);
    vec3 d = i_vr.xyz / len;
    vec3 ref = abs(d.y) < 0.95 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 u = normalize(cross(ref, d)), w = cross(d, u);
    vec3 side = u * cos(i_vr.w) + w * sin(i_vr.w);
    p = i_ps.xyz + d * (len * (a_c.y * 0.5 + 0.5)) + side * (a_c.x * sz);
  } else if (ring) {
    float c = cos(i_vr.w), s = sin(i_vr.w);
    vec2 q = vec2(c*a_c.x - s*a_c.y, s*a_c.x + c*a_c.y);
    p = i_ps.xyz + vec3(q.x, 0.0, q.y) * sz;
  } else if (seg) {
    vec3 v = i_vr.xyz; float sp = length(v);
    vec3 dir = sp > 1e-5 ? v / sp : u_up;
    vec3 vd = normalize(i_ps.xyz - u_cam + vec3(0.0, 1e-5, 0.0));
    vec3 side = cross(vd, dir);
    float sl = length(side);
    side = sl > 1e-4 ? side / sl : u_right;
    p = i_ps.xyz + side * a_c.x * sz + dir * a_c.y * (sp + sz * 0.5);
  } else if ((ty > 2.5 && ty < 3.5) || (ty > 4.5 && ty < 5.5)) {   // искра и капля: вытянуты вдоль скорости
    vec3 v = i_vr.xyz; float sp = length(v);
    vec3 dir = sp > 1e-3 ? v / sp : u_up;
    vec3 vd = normalize(i_ps.xyz - u_cam + vec3(0.0, 1e-5, 0.0));
    vec3 side = cross(vd, dir);
    float sl = length(side);
    side = sl > 1e-4 ? side / sl : u_right;
    float stretch = i_m.y > 4.5 ? 0.012 : 0.025;
    p = i_ps.xyz + side * a_c.x * sz * (i_m.y > 4.5 ? 1.0 : 0.5) + dir * a_c.y * (sz + sp * stretch);
  } else {
    float c = cos(i_vr.w), s = sin(i_vr.w);
    vec2 q = vec2(c*a_c.x - s*a_c.y, s*a_c.x + c*a_c.y);
    p = i_ps.xyz + (u_right*q.x + u_up*q.y) * sz;
  }
  gl_Position = u_vp * vec4(p, 1.0);
  v_uv = a_c; v_m = i_m; v_c = i_c;
}
)";

static const char* kFS = R"(#version 300 es
precision highp float;
in vec2 v_uv; in vec4 v_m; in vec4 v_c;
uniform float u_outScale; uniform float u_light;
out vec4 o;
float ss(float a, float b, float x){ float t = clamp((x - a) / (b - a), 0.0, 1.0); return t * t * (3.0 - 2.0 * t); }
float h(vec2 p){ vec3 q = fract(vec3(p.xyx) * 0.1031); q += dot(q, q.yzx + 33.33); return fract((q.x + q.y) * q.z); }
float vn(vec2 p){ vec2 i=floor(p), f=fract(p); f=f*f*(3.0-2.0*f);
  return mix(mix(h(i),h(i+vec2(1,0)),f.x), mix(h(i+vec2(0,1)),h(i+vec2(1,1)),f.x), f.y); }
float fbm(vec2 p){ return 0.5*vn(p) + 0.25*vn(p*2.03+7.1) + 0.125*vn(p*4.1+3.7) + 0.0625*vn(p*8.3+1.3); }
vec3 flame(float k){   // k: 0 тёмный .. 1 белый
  vec3 a = vec3(0.35,0.03,0.0), b = vec3(1.0,0.35,0.04), c = vec3(1.0,0.8,0.25), d = vec3(1.0,0.97,0.8);
  return k < 0.4 ? mix(a,b,k/0.4) : (k < 0.75 ? mix(b,c,(k-0.4)/0.35) : mix(c,d,(k-0.75)/0.25));
}
// температура пламени выстрела (линейные значения цветов #B31B00 -> #FF6A00 -> #FFF9D6)
vec3 gunFire(float k){
  vec3 edge = vec3(0.451, 0.011, 0.0), mid = vec3(1.0, 0.144, 0.0), core = vec3(1.0, 0.947, 0.672);
  return k < 0.5 ? mix(edge, mid, ss(0.0, 0.5, k)) : mix(mid, core, ss(0.5, 1.0, k));
}
void shade(){
  float t = v_m.x, type = v_m.y, seed = v_m.z, am = v_m.w;
  vec2 p = v_uv; float r = length(p);
  if (type > 10.5) {                                  // ФРОНТАЛЬНАЯ ЗВЕЗДА У СРЕЗА СТВОЛА
    if (r > 1.0) discard;
    float ang = atan(p.y, p.x + 1e-4);
    float n = fbm(p * 3.2 + vec2(seed * 11.0, seed * 5.0 - t * 3.0));
    float lobe = pow(abs(cos(ang * 2.5 + seed * 6.28 + (n - 0.5) * 2.0)), 5.0);   // рваные короткие языки
    float R = 0.34 + 0.6 * lobe * (0.45 + vn(vec2(ang * 2.3 + seed * 7.0, seed * 3.0)));
    float d = r / R + (n - 0.5) * 0.85;
    float fade = 1.0 - ss(0.3, 1.0, t);
    float a = ss(1.05, 0.45, d) * ss(1.0, 0.82, r);
    float heat = clamp(0.98 - d * 0.95 - t * 0.3 + exp(-r * r * 26.0) * 0.55, 0.0, 1.0);
    vec3 flameC = gunFire(heat) * (0.75 + 2.3 * heat * heat * heat) * a;
    float glow = exp(-r * r * 4.5) * 0.28 * ss(1.0, 0.6, r);
    float A = clamp(a + glow, 0.0, 1.0);
    if (A < 0.004) discard;
    o = vec4((flameC + gunFire(0.5) * glow) / max(A, 0.05), A * min(fade * am, 1.0));
    return;
  }
  if (type > 9.5) {                                   // ДЫМ ИЗ СТВОЛА: мягкий, растёт и поднимается (альфа)
    if (r > 1.0) discard;
    float n = fbm(p * 2.0 + vec2(seed * 10.0, t * 0.8));
    float d = r + (n - 0.5) * 1.25 + (vn(p * 5.0 + seed * 31.0) - 0.5) * 0.35;
    float a = ss(1.0, 0.05, d) * ss(1.0, 0.55, r) * ss(0.0, 0.25, t) * (1.0 - ss(0.35, 1.0, t)) * 0.42 * am;
    vec3 col = mix(vec3(0.3, 0.29, 0.29), vec3(0.62, 0.6, 0.58), n);
    col += vec3(0.5, 0.17, 0.02) * (1.0 - ss(0.0, 0.45, t)) * ss(0.9, 0.0, r);   // пока облачко молодое, его греет пламя
    o = vec4(col * u_light * a, a);
    return;
  }
  if (type > 8.5) {                                   // ЛЕПЕСТОК ПЛАМЕНИ вдоль ствола
    float along = p.y * 0.5 + 0.5;                    // 0 у дула .. 1 на конце
    float n = fbm(vec2(along * 4.2 - t * 5.0 + seed * 9.0, p.x * 2.6 + seed * 3.0));
    float n2 = vn(vec2(along * 11.0 - t * 9.0 + seed * 21.0, p.x * 7.0));
    float wdt = max((0.24 + 1.5 * along) * pow(max(1.0 - along, 0.0), 0.75) * 1.25, 0.02);
    float d = abs(p.x) / wdt + (n - 0.5) * 1.15 + (n2 - 0.5) * 0.45;
    float tipEnd = 0.62 + 0.38 * fbm(vec2(p.x * 3.0 + seed * 13.0, t * 3.0));   // конец рваный, не по линейке
    float a = ss(1.05, 0.4, d) * ss(tipEnd, tipEnd - 0.3, along) * ss(0.0, 0.06, along) * ss(1.0, 0.8, abs(p.x));
    if (a < 0.004) discard;
    float heat = clamp(1.02 - d * 0.8 - along * 0.85 - t * 0.25, 0.0, 1.0);
    float fade = 1.0 - ss(0.3, 1.0, t);
    o = vec4(gunFire(heat) * (0.7 + 2.0 * heat * heat * heat), a * min(fade * am, 1.0));
    return;
  }
  if (type > 7.5) {                                   // ЗВЕНО МОЛНИИ / РОСЧЕРКА (аддитивное)
    float core = exp(-p.x * p.x * 16.0), halo = exp(-p.x * p.x * 2.6);
    float ends = ss(1.0, 0.7, abs(p.y));
    float fl = 0.75 + 0.25 * sin(seed * 40.0 + t * 90.0);   // мерцание
    vec3 col = v_c.rgb * halo * 0.9 + vec3(1.0) * core * 1.2;
    o = vec4(col * ends * (1.0 - t * t) * fl * am * 1.3, 0.0);
    return;
  }
  if (r > 1.0) discard;
  if (type > 6.5) {                                   // КРУГ УДАРНОЙ ВОЛНЫ (на земле)
    float ring = ss(0.55, 0.88, r) * ss(1.0, 0.9, r);
    float inner = ss(0.9, 0.2, r) * 0.12;
    float a = (ring + inner) * (1.0 - t) * (1.0 - t);
    o = vec4(v_c.rgb * a * 0.95 * am, 0.0);
    return;
  }
  if (type > 5.5) {                                   // СВЕЧЕНИЕ (аура, лечение, портал)
    float a = exp(-r * r * 4.2);
    float core = exp(-r * r * 22.0);
    float life = pow(max(0.0, sin(3.14159 * t)), 0.7);
    o = vec4((v_c.rgb * a * 0.9 + vec3(1.0) * core * 0.45) * life * am, 0.0);
    return;
  }
  if (type < 0.5) {                                   // ОГОНЬ (аддитивный)
    float n = fbm(p*1.6 + vec2(seed*13.1, seed*7.0 - t*2.5));
    float d = r + (n - 0.5) * 0.9 + p.y * 0.15;
    float a = ss(1.0, 0.1, d);
    float heat = clamp(a * (1.15 - t) * (0.5 + n), 0.0, 1.0);
    o = vec4(flame(heat) * a * (1.0 - t*0.85) * 0.5 * am, 0.0);
  } else if (type > 4.5 && type < 5.5) {              // КРОВЬ (капля)
    float d = length(vec2(p.x, p.y * 0.75));
    float a = ss(1.0, 0.65, d);
    vec3 col = mix(vec3(0.42,0.015,0.02), vec3(0.16,0.0,0.01), clamp(d, 0.0, 1.0));
    float glint = pow(max(0.0, 1.0 - length(p - vec2(-0.3, 0.35)) * 1.7), 3.0) * 0.7;
    o = vec4((col + glint) * u_light * a, a);
  } else if (type < 1.5 || (type > 3.5 && type < 4.5)) {  // ДЫМ / ПЫЛЬ (альфа)
    float n = fbm(p*2.2 + vec2(seed*10.0, t*0.6));
    float d = r + (n - 0.5) * 0.85;
    float a = ss(1.0, 0.3, d) * ss(1.0, 0.7, r) * (1.0 - t) * (1.0 - t) * 0.75 * am;
    vec3 col = type < 1.5 ? mix(vec3(0.22,0.22,0.24), vec3(0.72,0.72,0.76), n * (1.0 - t*0.3)) : mix(vec3(0.35,0.28,0.2), vec3(0.62,0.55,0.45), n);
    o = vec4(col * u_light * a, a);
  } else if (type < 2.5) {                            // ВСПЫШКА ВЫСТРЕЛА (звезда)
    float ang = atan(p.y, p.x + 1e-4);
    float att = pow(1.0 - t, 2.2);                    // быстрый всплеск и резкий спад
    float pop = 1.0 + 0.8 * exp(-t * 14.0);           // первые кадры немного пережжены
    float turb = fbm(vec2(ang * 1.7 + seed * 9.0, r * 3.0 - t * 4.0));
    float spikes = pow(abs(cos(ang * 2.5 + seed * 6.28)), 10.0) + 0.6 * pow(abs(cos(ang * 4.0 + seed * 3.0)), 24.0)
                 + 0.35 * pow(abs(cos(ang * 7.0 + seed * 5.0)), 40.0);
    spikes *= 0.65 + 0.7 * turb;                      // лучи рваные, не идеально ровные
    float core = exp(-r * r * 9.0);
    float hot = exp(-r * r * 38.0);
    float ray = (1.0 - r) * (1.0 - r) * spikes * 1.7;
    float halo = exp(-r * r * 2.4) * 0.22;
    float ring = exp(-pow((r - (0.35 + 0.6 * t)) * 7.0, 2.0)) * (1.0 - t) * 0.35;   // тонкая ударная плёнка
    vec3 col = mix(mix(vec3(1.0,0.45,0.1), vec3(1.0,0.72,0.28), core), vec3(1.0,0.97,0.88), hot);
    col = mix(col, vec3(1.0,0.38,0.08), ss(0.2, 1.0, t) * 0.6);                       // остывает к оранжевому
    float fl = 0.88 + 0.12 * sin(seed * 50.0 + t * 70.0);
    o = vec4(col * ((core * 1.1 + hot * 1.8 + ray + halo + ring) * att * pop * am * fl), 0.0);
  } else {                                            // ИСКРА (штрих с горячей головкой)
    float w = exp(-p.x * p.x * 9.0);                  // тонкая ось штриха
    float tail = ss(-1.0, 0.6, p.y);                  // хвост тает, голова впереди по скорости
    float tip = exp(-pow((p.y - 0.55) * 3.2, 2.0)) * exp(-p.x * p.x * 5.0);
    vec3 hc = mix(vec3(1.0,0.35,0.05), vec3(1.0,0.92,0.65), ss(-0.6, 0.8, p.y));    // белая головка, оранжевый хвост
    hc = mix(hc, vec3(0.9,0.2,0.03), t);
    float a = w * tail * ss(1.0, 0.85, abs(p.y));
    o = vec4((hc * a * 1.6 + vec3(1.0,0.95,0.8) * tip * 1.4 * (1.0 - t)) * (1.0 - t * 0.6) * 1.6 * am, 0.0);
  }
}
void main(){ shade(); o.rgb = min(o.rgb * u_outScale, vec3(24.0)); if (isnan(o.r) || isnan(o.g) || isnan(o.b) || isnan(o.a)) o = vec4(0.0); }
)";

static GLuint compileShader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char buf[1024]; GLsizei n = 0; glGetShaderInfoLog(s, 1024, &n, buf); ENG_LOG("particle shader error: %s", buf); glDeleteShader(s); return 0; }
    return s;
}

bool Particles::init() {
    GLuint vs = compileShader(GL_VERTEX_SHADER, kVS), fs = compileShader(GL_FRAGMENT_SHADER, kFS);
    if (!vs || !fs) return false;
    prog_ = glCreateProgram();
    glAttachShader(prog_, vs); glAttachShader(prog_, fs);
    glLinkProgram(prog_);
    glDeleteShader(vs); glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(prog_, GL_LINK_STATUS, &ok);
    if (!ok) { ENG_LOG("particle program link failed"); return false; }
    uVP_ = glGetUniformLocation(prog_, "u_vp"); uRight_ = glGetUniformLocation(prog_, "u_right");
    uUp_ = glGetUniformLocation(prog_, "u_up"); uCam_ = glGetUniformLocation(prog_, "u_cam");
    uOut_ = glGetUniformLocation(prog_, "u_outScale"); uLight_ = glGetUniformLocation(prog_, "u_light");
    glGenVertexArrays(1, &vao_);
    glBindVertexArray(vao_);
    const float quad[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    glGenBuffers(1, &quad_);
    glBindBuffer(GL_ARRAY_BUFFER, quad_);
    glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, nullptr);
    glGenBuffers(1, &ibuf_);
    glBindBuffer(GL_ARRAY_BUFFER, ibuf_);
    ibufCap_ = 0;
    for (int i = 0; i < 4; i++) {
        glEnableVertexAttribArray(1 + i);
        glVertexAttribPointer(1 + i, 4, GL_FLOAT, GL_FALSE, 64, (const void*)(size_t)(i * 16));
        glVertexAttribDivisor(1 + i, 1);
    }
    glBindVertexArray(0);

    static const char* svs = R"(#version 300 es
layout(location=0) in vec2 a_c;
layout(location=1) in vec4 i_s;     // x, z, радиус, seed
uniform mat4 u_vp; uniform float u_y;
out vec2 v_uv; out float v_seed;
void main(){
  vec3 p = vec3(i_s.x + a_c.x * i_s.z, u_y, i_s.y + a_c.y * i_s.z);
  gl_Position = u_vp * vec4(p, 1.0);
  v_uv = a_c; v_seed = i_s.w;
})";
    static const char* sfs = R"(#version 300 es
precision highp float;
in vec2 v_uv; in float v_seed;
uniform float u_light; uniform float u_outScale;
out vec4 o;
float h(vec2 p){ vec3 q = fract(vec3(p.xyx) * 0.1031); q += dot(q, q.yzx + 33.33); return fract((q.x + q.y) * q.z); }
float vn(vec2 p){ vec2 i=floor(p), f=fract(p); f=f*f*(3.0-2.0*f);
  return mix(mix(h(i),h(i+vec2(1,0)),f.x), mix(h(i+vec2(0,1)),h(i+vec2(1,1)),f.x), f.y); }
void main(){
  vec2 p = v_uv; float r = length(p);
  if (r > 1.0) discard;
  float ang = atan(p.y, p.x);
  float n = vn(p * 3.0 + v_seed * 17.0) * 0.6 + vn(p * 7.0 + v_seed * 5.0) * 0.4;
  float rays = pow(abs(sin(ang * (2.0 + floor(v_seed * 3.0)) + v_seed * 6.28 + n * 4.0)), 3.0);
  float d = r * (1.0 + (n - 0.5) * 0.9) - rays * 0.22 * smoothstep(0.25, 0.9, r);
  float a = 1.0 - smoothstep(0.7, 0.95, d);
  vec3 col = mix(vec3(0.34, 0.01, 0.015), vec3(0.12, 0.0, 0.01), n);
  float glint = pow(max(0.0, 1.0 - length(p - vec2(-0.25, 0.3)) * 1.5), 4.0) * 0.3;
  o = vec4((col + glint) * u_light * a * 0.97, a * 0.97);
  o.rgb *= u_outScale;
})";
    GLuint v2 = compileShader(GL_VERTEX_SHADER, svs), f2 = compileShader(GL_FRAGMENT_SHADER, sfs);
    if (v2 && f2) {
        splatProg_ = glCreateProgram();
        glAttachShader(splatProg_, v2); glAttachShader(splatProg_, f2);
        glLinkProgram(splatProg_);
        GLint ok2 = 0;
        glGetProgramiv(splatProg_, GL_LINK_STATUS, &ok2);
        if (!ok2) { glDeleteProgram(splatProg_); splatProg_ = 0; }
    }
    if (v2) glDeleteShader(v2);
    if (f2) glDeleteShader(f2);
    if (splatProg_) {
        sVP_ = glGetUniformLocation(splatProg_, "u_vp"); sLight_ = glGetUniformLocation(splatProg_, "u_light");
        sOut_ = glGetUniformLocation(splatProg_, "u_outScale"); sY_ = glGetUniformLocation(splatProg_, "u_y");
        glGenVertexArrays(1, &splatVao_);
        glBindVertexArray(splatVao_);
        glBindBuffer(GL_ARRAY_BUFFER, quad_);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, nullptr);
        glGenBuffers(1, &splatBuf_);
        glBindBuffer(GL_ARRAY_BUFFER, splatBuf_);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 16, nullptr);
        glVertexAttribDivisor(1, 1);
        glBindVertexArray(0);
    }

    static const char* gvs = R"(#version 300 es
layout(location=0) in vec3 a_p; layout(location=1) in vec3 a_n; layout(location=2) in vec3 a_b; layout(location=3) in float a_s;
uniform mat4 u_vp;
out vec3 v_w; out vec3 v_n; out vec3 v_b; out float v_s;
void main(){ v_w = a_p; v_n = a_n; v_b = a_b; v_s = a_s; gl_Position = u_vp * vec4(a_p, 1.0); }
)";
    static const char* gfs = R"(#version 300 es
precision highp float;
in vec3 v_w; in vec3 v_n; in vec3 v_b; in float v_s;
uniform vec3 u_cam, u_sun; uniform float u_light, u_outScale;
out vec4 o;
void main(){
  vec3 N = normalize(v_n); if (!gl_FrontFacing) N = -N;
  N = normalize(N + (vec3(fract(v_s * 7.13), fract(v_s * 3.71), fract(v_s * 11.9)) - 0.5) * 0.35);  // у каждого осколка своя «огранка»
  vec3 V = normalize(u_cam - v_w);
  float nv = abs(dot(N, V));
  float F = 0.06 + 0.94 * pow(1.0 - nv, 4.0);
  vec3 H = normalize(V + normalize(u_sun));
  float nh = max(dot(N, H), 0.0);
  float sp = pow(nh, 90.0) * 3.0 + pow(nh, 14.0) * 0.22;
  float eb = min(v_b.x, min(v_b.y, v_b.z));
  float edge = 1.0 - smoothstep(0.0, 0.09, eb);
  vec3 base = vec3(0.62, 0.84, 0.9) * u_light * (0.18 + 0.28 * v_s);
  vec3 sky = vec3(0.7, 0.85, 1.0) * u_light * 0.7;
  vec3 c = base + sky * F + vec3(1.0) * sp * (0.5 + 0.5 * v_s) + vec3(0.8, 0.95, 1.0) * edge * 0.55 * u_light;
  float a = clamp(0.2 + F * 0.65 + sp * 0.25 + edge * 0.35, 0.0, 0.92);
  o = vec4(c * a * u_outScale, a);
}
)";
    GLuint gv = compileShader(GL_VERTEX_SHADER, gvs), gf = compileShader(GL_FRAGMENT_SHADER, gfs);
    if (gv && gf) {
        shProg_ = glCreateProgram();
        glAttachShader(shProg_, gv); glAttachShader(shProg_, gf);
        glLinkProgram(shProg_);
        GLint ok3 = 0;
        glGetProgramiv(shProg_, GL_LINK_STATUS, &ok3);
        if (!ok3) { glDeleteProgram(shProg_); shProg_ = 0; }
    }
    if (gv) glDeleteShader(gv);
    if (gf) glDeleteShader(gf);
    if (shProg_) {
        shVP_ = glGetUniformLocation(shProg_, "u_vp"); shCam_ = glGetUniformLocation(shProg_, "u_cam"); shSun_ = glGetUniformLocation(shProg_, "u_sun");
        shLight_ = glGetUniformLocation(shProg_, "u_light"); shOut_ = glGetUniformLocation(shProg_, "u_outScale");
        glGenVertexArrays(1, &shVao_);
        glBindVertexArray(shVao_);
        glGenBuffers(1, &shBuf_);
        glBindBuffer(GL_ARRAY_BUFFER, shBuf_);
        glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 40, nullptr);
        glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 40, (const void*)12);
        glEnableVertexAttribArray(2); glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, 40, (const void*)24);
        glEnableVertexAttribArray(3); glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, 40, (const void*)36);
        glBindVertexArray(0);
    }

    static const char* cvs = R"(#version 300 es
layout(location=0) in vec3 a_p; layout(location=1) in vec3 a_n; layout(location=2) in vec3 a_c;
uniform mat4 u_vp;
out vec3 v_n; out vec3 v_c;
void main(){ v_n = a_n; v_c = a_c; gl_Position = u_vp * vec4(a_p, 1.0); }
)";
    static const char* cfs = R"(#version 300 es
precision highp float;
in vec3 v_n; in vec3 v_c;
uniform vec3 u_sun; uniform float u_light, u_outScale;
out vec4 o;
void main(){
  vec3 N = normalize(v_n);
  bool back = !gl_FrontFacing;
  if (back) N = -N;
  float hemi = 0.34 + 0.22 * N.y;
  float diff = max(dot(N, normalize(u_sun)), 0.0);
  vec3 c = v_c * (hemi + 0.85 * diff) * u_light;
  if (back) c = vec3(0.46, 0.42, 0.38) * (hemi + 0.45 * diff) * u_light * 0.55;   // излом внутри куска
  o = vec4(min(c * u_outScale, vec3(24.0)), 1.0);
}
)";
    GLuint cv = compileShader(GL_VERTEX_SHADER, cvs), cf = compileShader(GL_FRAGMENT_SHADER, cfs);
    if (cv && cf) {
        chProg_ = glCreateProgram();
        glAttachShader(chProg_, cv); glAttachShader(chProg_, cf);
        glLinkProgram(chProg_);
        GLint okc = 0;
        glGetProgramiv(chProg_, GL_LINK_STATUS, &okc);
        if (!okc) { glDeleteProgram(chProg_); chProg_ = 0; }
    }
    if (cv) glDeleteShader(cv);
    if (cf) glDeleteShader(cf);
    if (chProg_) {
        chVP_ = glGetUniformLocation(chProg_, "u_vp"); chSun_ = glGetUniformLocation(chProg_, "u_sun");
        chLight_ = glGetUniformLocation(chProg_, "u_light"); chOut_ = glGetUniformLocation(chProg_, "u_outScale");
        glGenVertexArrays(1, &chVao_);
        glBindVertexArray(chVao_);
        glGenBuffers(1, &chBuf_);
        glBindBuffer(GL_ARRAY_BUFFER, chBuf_);
        for (int i = 0; i < 3; i++) { glEnableVertexAttribArray(i); glVertexAttribPointer(i, 3, GL_FLOAT, GL_FALSE, 36, (const void*)(size_t)(i * 12)); }
        glBindVertexArray(0);
    }
    return true;
}

void Particles::release() {
    if (prog_) glDeleteProgram(prog_);
    if (vao_) glDeleteVertexArrays(1, &vao_);
    if (quad_) glDeleteBuffers(1, &quad_);
    if (ibuf_) glDeleteBuffers(1, &ibuf_);
    if (splatProg_) glDeleteProgram(splatProg_);
    if (splatVao_) glDeleteVertexArrays(1, &splatVao_);
    if (splatBuf_) glDeleteBuffers(1, &splatBuf_);
    if (chProg_) glDeleteProgram(chProg_);
    if (chVao_) glDeleteVertexArrays(1, &chVao_);
    if (chBuf_) glDeleteBuffers(1, &chBuf_);
    chProg_ = chVao_ = chBuf_ = 0;
    if (shProg_) glDeleteProgram(shProg_);
    if (shVao_) glDeleteVertexArrays(1, &shVao_);
    if (shBuf_) glDeleteBuffers(1, &shBuf_);
    shProg_ = shVao_ = shBuf_ = 0;
    prog_ = vao_ = quad_ = ibuf_ = 0;
    splatProg_ = splatVao_ = splatBuf_ = 0;
    ibufCap_ = 0;
}

void Particles::clear() { ps_.clear(); chunks_.clear(); shards_.clear(); splats_.clear(); emitters_.clear(); lights_.clear(); steady_.clear(); time_ = 0; }

void Particles::emitFire(Vec3 pos, float s, float dt, float* acc) {
    acc[0] += dt * 70.f * s;
    while (acc[0] >= 1.f) {
        acc[0] -= 1.f;
        Particle p; p.type = P_FIRE; p.pos = pos + Vec3(rr(-0.09f, 0.09f), rr(0, 0.05f), rr(-0.09f, 0.09f)) * s;
        p.vel = Vec3(rr(-0.15f, 0.15f), rr(0.9f, 1.8f), rr(-0.15f, 0.15f)) * s;
        p.maxLife = rr(0.55f, 1.0f); p.size0 = rr(0.22f, 0.34f) * s; p.size1 = 0.06f * s; p.drag = 0.6f; p.rotVel = rr(-1, 1); p.seed = rnd();
        add(p);
    }
}
void Particles::emitSmoke(Vec3 pos, float s, float dt, float* acc) {
    acc[1] += dt * 14.f * s;
    while (acc[1] >= 1.f) {
        acc[1] -= 1.f;
        smokePuff(pos + Vec3(rr(-0.05f, 0.05f), 0, rr(-0.05f, 0.05f)) * s, rr(0.8f, 1.2f) * s, rr(2.5f, 3.8f));
    }
}
void Particles::emitSparks(Vec3 pos, Vec3 dir, float s, float dt, float* acc) {
    acc[2] += dt * 18.f * s;
    dir = normalize(dir);
    while (acc[2] >= 1.f) {
        acc[2] -= 1.f;
        Particle p; p.type = P_SPARK; p.pos = pos;
        p.vel = normalize(dir + rndDir() * 0.7f) * rr(1.5f, 5.f) * s; p.maxLife = rr(0.5f, 1.4f); p.size0 = 0.02f * s; p.drag = 0.2f; p.seed = rnd();
        add(p);
    }
}
void Particles::fireLight(Vec3 pos, float s, float phase) {
    float fl = 1.f + 0.3f * std::sin(phase * 23.f + pos.x * 5.f) + 0.2f * std::sin(phase * 37.f + pos.z * 3.f);
    PointLight l; l.pos = pos + Vec3(0, 0.35f * s, 0); l.color = {1.f, 0.5f, 0.15f}; l.radius = 5.f * s; l.maxLife = 1; l.life = 0; l.intensity = 2.6f * fl * s;
    steady_.push_back(l);
}

void Particles::addLight(Vec3 pos, Vec3 color, float radius, float life, float intensity, float hold) {
    PointLight l;
    l.pos = pos; l.color = color; l.radius = radius; l.life = 0; l.maxLife = life; l.intensity = intensity; l.hold = hold;
    if (lights_.size() >= 8) lights_.erase(lights_.begin());
    lights_.push_back(l);
}

int Particles::lights(PointLight* out, int maxN) const {
    // самые яркие источники
    std::vector<PointLight> v = lights_;
    v.insert(v.end(), steady_.begin(), steady_.end());
    for (const Emitter& e : emitters_) {
        PointLight l;
        float fl = 1.f + 0.35f * std::sin(time_ * 23.f + e.pos.x * 5.f) + 0.25f * std::sin(time_ * 37.f + e.pos.z * 3.f);
        l.pos = e.pos + Vec3(0, 0.35f, 0); l.color = {1.f, 0.5f, 0.15f}; l.radius = 5.f; l.maxLife = 1; l.life = 0;
        l.intensity = e.kind == 0 ? 2.6f * fl : 0.f;
        if (l.intensity > 0) v.push_back(l);
    }
    auto power = [](const PointLight& l) {
        float k = 1.f - std::max(0.f, l.life - l.hold) / std::max(l.maxLife - l.hold, 1e-3f);
        k = clampf(k, 0.f, 1.f);
        return l.intensity * k * k;
    };
    std::sort(v.begin(), v.end(), [&](const PointLight& a, const PointLight& b) { return power(a) > power(b); });
    int n = 0;
    for (auto& l : v) {
        if (n >= maxN) break;
        PointLight o = l;
        o.intensity = power(l);
        if (o.intensity < 0.02f) continue;
        out[n++] = o;
    }
    return n;
}

int Particles::addEmitter(Vec3 pos, int kind) {
    if (emitters_.size() >= 8) emitters_.erase(emitters_.begin());
    Emitter e; e.pos = pos; e.kind = kind;
    emitters_.push_back(e);
    return (int)emitters_.size() - 1;
}

// Вспышка выстрела: три лепестка пламени крест-накрест вдоль ствола (через 60°), звезда у среза, тёплый свет
// на 1-2 кадра и мягкое облачко дыма, которое появляется следом, растёт и поднимается. frameDt - длительность кадра.
void Particles::muzzleFlash(Vec3 pos, Vec3 dir, float s, int variant, float power, float frameDt) {
    dir = normalize(dir);
    const float P = clampf(power, 0.2f, 4.f), k = std::sqrt(P), fd = clampf(frameDt, 1.f / 120.f, 1.f / 8.f);
    variant = std::max(0, std::min(2, variant));
    const Vec3 tip = pos + dir * (0.02f * s);
    struct Shape { float len, width, star, light, radius; int smoke; float smokeSize, smokeLife; };
    static const Shape kShapes[3] = {
        {0.40f, 0.075f, 0.17f, 3.0f, 4.5f, 5, 0.30f, 6.f},    // пистолет
        {0.70f, 0.20f, 0.34f, 7.0f, 7.5f, 8, 0.62f, 14.f},    // дробовик: широкий конус и густой дым
        {0.62f, 0.07f, 0.15f, 3.5f, 5.0f, 4, 0.26f, 6.f}};    // автомат: узкий и длинный язык
    const Shape& sh = kShapes[variant];
    const float roll = rr(0.f, 6.2831853f);
    for (int i = 0; i < 3; i++) {
        Particle p; p.type = P_JET; p.pos = tip;
        p.vel = dir * (sh.len * s * k * rr(0.85f, 1.15f));
        p.rot = roll + (float)i * 1.0471976f;   // 60°
        p.size0 = sh.width * s * k * rr(0.85f, 1.15f); p.size1 = p.size0 * 1.25f;
        p.maxLife = 2.6f * fd; p.seed = rnd(); p.alpha = std::min(1.5f, P);
        add(p);
    }
    {
        Particle p; p.type = P_STAR; p.pos = tip + dir * (0.015f * s);
        p.size0 = sh.star * s * k; p.size1 = p.size0 * 1.3f; p.rot = rr(0.f, 6.2831853f);
        p.maxLife = 2.6f * fd; p.seed = rnd(); p.alpha = std::min(1.5f, P);
        add(p);
    }
    if (variant == 1) {   // у дробовика - горящие крупинки пороха (короткие, оранжевые)
        for (int i = 0; i < 14; i++) {
            Particle p; p.type = P_FIRE; p.pos = tip + dir * rr(0.0f, 0.12f) * s;
            p.vel = normalize(dir + rndDir() * 0.3f) * rr(3.f, 9.f) * s;
            p.maxLife = rr(0.08f, 0.18f); p.size0 = rr(0.04f, 0.09f) * s; p.size1 = p.size0 * 0.6f; p.drag = 4.f; p.rotVel = rr(-3, 3); p.seed = rnd(); p.alpha = 0.9f * P;
            add(p);
        }
    }
    for (int i = 0; i < sh.smoke; i++) {
        Particle p; p.type = P_GUNSMOKE; p.pos = tip + dir * rr(0.01f, 0.2f) * s + rndDir() * (0.05f * s);
        p.vel = dir * rr(0.25f, 0.9f) * s + rndDir() * (0.08f * s) + Vec3(0, rr(0.35f, 0.7f) * s, 0);
        p.life = -(1.f + 0.2f * (float)i) * fd;          // появляется, когда пламя уже гаснет
        p.maxLife = sh.smokeLife * rr(0.8f, 1.1f) * fd;
        p.size0 = 0.05f * s; p.size1 = sh.smokeSize * rr(0.8f, 1.15f) * s; p.drag = 1.6f; p.buoy = 0.45f;
        p.rot = rr(0.f, 6.2831853f); p.rotVel = rr(-0.9f, 0.9f); p.seed = rnd(); p.alpha = variant == 1 ? 1.f : 0.85f;
        add(p);
    }
    // тёплый точечный свет у дула: полный на кадре вспышки, слабый на следующем, затем гаснет
    addLight(tip + dir * (0.08f * s), {1.f, 0.46f, 0.13f}, sh.radius * std::max(0.5f, s), 2.6f * fd, sh.light * P, 1.05f * fd);
}

void Particles::explosion(Vec3 pos, float s0, float power) {
    float P = clampf(power, 0.2f, 5.f);
    float sz = s0 * (0.55f + 0.45f * std::sqrt(P));       // размер растёт с силой
    float sp = std::pow(P, 0.7f);                           // скорость разлёта
    int nFire = (int)(46 * std::pow(P, 0.8f)), nSmoke = (int)(22 * std::pow(P, 0.9f)), nSpark = (int)(70 * std::pow(P, 0.8f));
    nFire = std::min(nFire, 200); nSmoke = std::min(nSmoke, 110); nSpark = std::min(nSpark, 260);
    float s = sz;
    for (int i = 0; i < nFire; i++) {
        Particle p; p.type = P_FIRE; Vec3 d = rndDir();
        p.pos = pos + d * rr(0, 0.25f) * s; p.vel = (d + Vec3(0, 0.3f, 0)) * rr(1.5f, 6.5f) * s0 * sp;
        p.maxLife = rr(0.45f, 1.0f) * (0.8f + 0.2f * P); p.size0 = rr(0.5f, 0.9f) * s; p.size1 = rr(1.1f, 1.7f) * s;
        p.drag = 2.2f; p.buoy = 1.5f; p.rotVel = rr(-2, 2); p.seed = rnd();
        add(p);
    }
    for (int i = 0; i < nSmoke; i++) {
        Particle p; p.type = P_SMOKE; Vec3 d = rndDir();
        p.pos = pos + d * rr(0.1f, 0.5f) * s; p.vel = (d * rr(0.6f, 3.0f) + Vec3(0, 1.3f, 0)) * s0 * sp;
        p.maxLife = rr(2.2f, 4.2f) * (0.8f + 0.25f * P); p.size0 = rr(0.5f, 0.8f) * s; p.size1 = rr(1.8f, 2.8f) * s;
        p.drag = 1.1f; p.buoy = 0.5f; p.rotVel = rr(-0.5f, 0.5f); p.seed = rnd(); p.alpha = 0.95f;
        add(p);
    }
    if (P > 1.3f) {  // мощный взрыв: столб дыма вверх
        int nc = std::min(40, (int)(14 * (P - 1.f)));
        for (int i = 0; i < nc; i++) {
            Particle p; p.type = P_SMOKE; p.pos = pos + Vec3(rr(-0.3f, 0.3f), rr(0.0f, 0.6f), rr(-0.3f, 0.3f)) * s;
            p.vel = Vec3(rr(-0.5f, 0.5f), rr(2.5f, 5.5f) * sp, rr(-0.5f, 0.5f)) * s0;
            p.maxLife = rr(3.f, 5.5f); p.size0 = rr(0.6f, 1.0f) * s; p.size1 = rr(2.2f, 3.4f) * s;
            p.drag = 0.9f; p.buoy = 0.6f; p.rotVel = rr(-0.4f, 0.4f); p.seed = rnd(); p.alpha = 0.9f;
            add(p);
        }
    }
    for (int i = 0; i < nSpark; i++) {
        Particle p; p.type = P_SPARK; p.pos = pos; p.vel = (rndDir() + Vec3(0, 0.6f, 0)) * rr(5, 18) * s0 * sp;
        p.maxLife = rr(0.5f, 1.4f); p.size0 = 0.03f * s0; p.drag = 0.25f; p.seed = rnd();
        add(p);
    }
    int nDust = std::min(60, (int)(18 * P));
    for (int i = 0; i < nDust; i++) {
        float a = rr(0, 6.28f);
        Particle p; p.type = P_DUST; p.pos = pos + Vec3(0, 0.05f, 0);
        p.vel = Vec3(std::cos(a), 0.05f, std::sin(a)) * rr(2, 6) * s0 * sp;
        p.maxLife = rr(1.2f, 2.4f); p.size0 = 0.3f * s; p.size1 = rr(0.9f, 1.5f) * s; p.drag = 2.f; p.seed = rnd(); p.alpha = 0.7f;
        add(p);
    }
    Particle fl; fl.type = P_FLASH; fl.pos = pos; fl.maxLife = 0.14f + 0.03f * P; fl.size0 = 2.2f * s; fl.size1 = 3.f * s; fl.seed = rnd();
    add(fl);
    addLight(pos + Vec3(0, 0.4f, 0), {1.f, 0.6f, 0.25f}, 9.f * s * std::pow(P, 0.3f), 0.6f + 0.1f * P, 14.f * std::sqrt(P));
}

void Particles::bloodBurst(Vec3 pos, Vec3 dir, float s, float power) {
    dir = normalize(dir);
    float P = clampf(power, 0.2f, 4.f);
    int n = std::min(380, (int)(110 * s * (0.6f + 0.4f * P)));
    for (int i = 0; i < n; i++) {
        Particle p; p.type = P_BLOOD;
        float cone = rr(0.1f, 0.8f);
        p.pos = pos + rndDir() * 0.02f * s;
        p.vel = normalize(dir + rndDir() * cone) * rr(1.2f, 7.5f) * P;
        p.maxLife = 4.f; p.size0 = rr(0.010f, 0.034f) * std::sqrt(s); p.size1 = p.size0; p.drag = 0.15f; p.seed = rnd(); p.alpha = 1.f;
        add(p);
    }
    for (int i = 0; i < 26; i++) {  // мелкая кровавая взвесь
        Particle p; p.type = P_BLOOD; p.pos = pos;
        p.vel = normalize(dir + rndDir() * 0.9f) * rr(0.8f, 3.5f) * P;
        p.maxLife = 1.0f; p.size0 = rr(0.006f, 0.012f); p.size1 = p.size0; p.drag = 2.5f; p.seed = rnd(); p.alpha = 1.f;
        add(p);
    }
}

void Particles::bloodFlow(Vec3 pos, Vec3 dir, float s, float power, float dt, float* acc) {
    dir = normalize(dir);
    float P = clampf(power, 0.2f, 4.f);
    acc[0] += dt * 55.f * s * P;
    while (acc[0] >= 1.f) {
        acc[0] -= 1.f;
        Particle p; p.type = P_BLOOD; p.pos = pos + rndDir() * 0.015f * s;
        p.vel = normalize(dir + rndDir() * 0.35f) * rr(0.4f, 2.4f) * P;
        p.maxLife = 4.f; p.size0 = rr(0.012f, 0.03f) * std::sqrt(s); p.size1 = p.size0; p.drag = 0.2f; p.seed = rnd(); p.alpha = 1.f;
        add(p);
    }
}

void Particles::impact(Vec3 pos, Vec3 n, float speed, bool dust) {
    int ns = std::min(10, (int)(speed * 0.6f));
    for (int i = 0; i < ns; i++) {
        Particle p; p.type = P_SPARK; p.pos = pos;
        p.vel = normalize(n + rndDir() * 0.8f) * rr(1.5f, 0.55f * speed + 2.f);
        p.maxLife = rr(0.25f, 0.7f); p.size0 = 0.018f; p.drag = 0.3f; p.seed = rnd();
        add(p);
    }
    if (dust && speed > 4.f) {
        for (int i = 0; i < 3; i++) {
            Particle p; p.type = P_DUST; p.pos = pos + n * 0.02f; p.vel = n * rr(0.3f, 1.0f) + rndDir() * 0.5f;
            p.maxLife = rr(0.8f, 1.5f); p.size0 = 0.08f; p.size1 = rr(0.3f, 0.55f); p.drag = 2.f; p.seed = rnd(); p.alpha = 0.55f;
            add(p);
        }
    }
}

void Particles::smokePuff(Vec3 pos, float size, float life) {
    Particle p; p.type = P_SMOKE; p.pos = pos; p.vel = Vec3(rr(-0.1f, 0.1f), rr(0.3f, 0.8f), rr(-0.1f, 0.1f));
    p.maxLife = life; p.size0 = size * 0.4f; p.size1 = size; p.drag = 1.f; p.buoy = 0.3f; p.seed = rnd(); p.alpha = 0.7f; p.rotVel = rr(-0.5f, 0.5f);
    add(p);
}

void Particles::trail(Vec3 pos, Vec3 vel) {
    Particle p; p.type = P_SPARK; p.pos = pos; p.vel = vel * 0.15f; p.maxLife = 0.12f; p.size0 = 0.02f; p.seed = rnd();
    add(p);
    if (rnd() < 0.35f) smokePuff(pos, 0.12f, 0.8f);
}


// ---------------------------------------------------------------- стекло
static Quat quatBasis(Vec3 u, Vec3 v, Vec3 n) {
    Mat4 m;
    m.m[0] = u.x; m.m[1] = u.y; m.m[2] = u.z;
    m.m[4] = v.x; m.m[5] = v.y; m.m[6] = v.z;
    m.m[8] = n.x; m.m[9] = n.y; m.m[10] = n.z;
    Vec3 t, sc;
    Quat q;
    decompose(m, t, q, sc);
    return normalize(q);
}

// Трещины расходятся лучами от места удара, а кольца делят стекло на осколки: мелкие у удара, крупные у краёв.
void Particles::glassBreak(Vec3 c, Vec3 u, Vec3 v, Vec3 n, float hu, float hv, Vec3 impact, Vec3 push, float power, float shardScale) {
    u = normalize(u); v = normalize(v); n = normalize(n);
    const float sc = std::max(0.5f, std::min(2.2f, shardScale));
    float ia = dot(impact - c, u), ib = dot(impact - c, v);
    ia = std::max(-hu * 0.85f, std::min(hu * 0.85f, ia));
    ib = std::max(-hv * 0.85f, std::min(hv * 0.85f, ib));
    auto edgeDist = [&](float dx, float dy) {
        float t = 1e9f;
        if (dx > 1e-6f) t = std::min(t, (hu - ia) / dx); else if (dx < -1e-6f) t = std::min(t, (-hu - ia) / dx);
        if (dy > 1e-6f) t = std::min(t, (hv - ib) / dy); else if (dy < -1e-6f) t = std::min(t, (-hv - ib) / dy);
        return t;
    };
    // лучи: четыре на углы стекла (чтобы края оставались ровными) и случайные между ними
    std::vector<float> ang;
    for (int sx = -1; sx <= 1; sx += 2)
        for (int sy = -1; sy <= 1; sy += 2) ang.push_back(std::atan2(sy * hv - ib, sx * hu - ia));
    int extra = std::max(7, std::min(20, (int)std::lround(11.f / sc)));
    for (int k = 0; k < extra; k++) ang.push_back(rr(-3.14159f, 3.14159f));
    std::sort(ang.begin(), ang.end());
    // слишком близкие лучи дают щепки; убираем
    std::vector<float> a2;
    for (float a : ang) if (a2.empty() || a - a2.back() > 0.09f) a2.push_back(a);
    if (a2.size() > 2 && (a2.front() + 6.2831853f) - a2.back() < 0.09f) a2.pop_back();
    const int K = (int)a2.size();
    const int M = std::max(4, std::min(10, (int)std::lround(7.f / sc)));
    float rmax = 0.f;
    for (int sx = -1; sx <= 1; sx += 2) for (int sy = -1; sy <= 1; sy += 2) rmax = std::max(rmax, std::hypot(sx * hu - ia, sy * hv - ib));
    std::vector<float> te((size_t)K);
    for (int k = 0; k < K; k++) te[k] = edgeDist(std::cos(a2[k]), std::sin(a2[k]));
    // точки (a, b) в плоскости стекла: P[m][k]
    std::vector<Vec3> P((size_t)(M + 1) * K);  // z не используется
    auto PP = [&](int m, int k) -> Vec3& { return P[(size_t)m * K + k]; };
    for (int k = 0; k < K; k++) {
        float dx = std::cos(a2[k]), dy = std::sin(a2[k]);
        for (int m = 0; m <= M; m++) {
            float r = m == 0 ? 0.f : rmax * std::pow((float)m / (float)M, 1.7f) * (m < M ? rr(0.88f, 1.12f) : 1.f);
            r = std::min(r, te[k]);
            if (m == M) r = te[k];
            PP(m, k) = Vec3(ia + dx * r, ib + dy * r, 0.f);
        }
    }
    float glassArea = 4.f * hu * hv;
    float maxArea = glassArea / 34.f * sc;
    Quat q0 = quatBasis(u, v, n);
    Vec3 pd = length(push) > 1e-4f ? normalize(push) : n * -1.f;
    float pw = std::max(0.1f, power);
    float thick = 0.0055f * std::max(0.7f, std::min(1.6f, sc));
    const size_t kMaxShards = 900;
    std::function<void(Vec3, Vec3, Vec3, int)> addTri = [&](Vec3 a, Vec3 b, Vec3 cc, int depth) {
        float area = 0.5f * std::fabs((b.x - a.x) * (cc.y - a.y) - (cc.x - a.x) * (b.y - a.y));
        if (area < 2e-6f) return;
        if (area > maxArea && depth < 3) {
            // делим по длинной стороне
            Vec3 e[3] = {a, b, cc};
            int li = 0;
            float bl = -1;
            for (int q = 0; q < 3; q++) { float l = length(e[(q + 1) % 3] - e[q]); if (l > bl) { bl = l; li = q; } }
            Vec3 p0 = e[li], p1 = e[(li + 1) % 3], p2 = e[(li + 2) % 3];
            Vec3 mid = lerp(p0, p1, rr(0.38f, 0.62f));
            addTri(p0, mid, p2, depth + 1);
            addTri(mid, p1, p2, depth + 1);
            return;
        }
        if (shards_.size() >= kMaxShards) return;
        Vec3 tri3[3] = {a, b, cc};
        Vec3 cen2 = (a + b + cc) * (1.f / 3.f);
        Vec3 cenW = c + u * cen2.x + v * cen2.y;
        Shard s;
        for (int k = 0; k < 3; k++) {
            Vec3 d = tri3[k] - cen2;
            s.v[k] = Vec3(d.x, d.y, 0.f) * 0.985f;  // чуть уже, чтобы между осколками была щель
        }
        s.th = thick;
        s.pos = cenW; s.q = q0; s.seed = rnd();
        Vec3 rel = cenW - impact;
        rel = rel - n * dot(rel, n);
        float d = length(rel);
        Vec3 dirIn = d > 1e-3f ? rel * (1.f / d) : rndDir();
        float sIn = std::min(6.f, pw * 1.4f / (0.3f + d));
        float sPush = pw * 2.4f / (1.f + d * 3.5f);
        // мелкие осколки летят быстрее и дальше
        float lite = 1.f + 0.9f * std::max(0.f, 1.f - area / std::max(1e-5f, maxArea));
        s.vel = (dirIn * (sIn * 0.5f) + pd * sPush) * lite + Vec3(rr(-0.3f, 0.3f), rr(-0.1f, 0.6f), rr(-0.3f, 0.3f));
        s.spin = rndDir() * (rr(2.f, 11.f) / (0.6f + d * 0.6f)) * std::min(1.f, 0.4f + pw * 0.3f) * lite;
        shards_.push_back(s);
    };
    for (int k = 0; k < K; k++) {
        int k1 = (k + 1) % K;
        addTri(PP(0, k), PP(1, k), PP(1, k1), 0);
        for (int m = 1; m < M; m++) {
            Vec3 a = PP(m, k), b = PP(m, k1), cc = PP(m + 1, k1), d = PP(m + 1, k);
            if (rnd() < 0.5f) { addTri(a, b, cc, 0); addTri(a, cc, d, 0); }
            else { addTri(a, b, d, 0); addTri(b, cc, d, 0); }
        }
    }
    // мелкая крошка у места удара
    int dust = 70;
    for (int i = 0; i < dust && shards_.size() < kMaxShards; i++) {
        float a = rr(0.f, 6.2831853f), r = rr(0.f, std::min(hu, hv) * 0.35f);
        float cx = std::max(-hu, std::min(hu, ia + std::cos(a) * r)), cy = std::max(-hv, std::min(hv, ib + std::sin(a) * r));
        float s0 = rr(0.006f, 0.02f), ra = rr(0.f, 6.2831853f);
        Vec3 t0(cx + std::cos(ra) * s0, cy + std::sin(ra) * s0, 0), t1(cx + std::cos(ra + 2.1f) * s0 * rr(0.6f, 1.1f), cy + std::sin(ra + 2.1f) * s0, 0), t2(cx + std::cos(ra + 4.3f) * s0 * rr(0.6f, 1.1f), cy + std::sin(ra + 4.3f) * s0, 0);
        float save = maxArea;
        maxArea = 1e9f;
        addTri(t0, t1, t2, 0);
        maxArea = save;
        if (!shards_.empty()) { Shard& s = shards_.back(); s.vel = s.vel * 1.6f + rndDir() * 0.8f; s.th = 0.002f; }
    }
}

void Particles::updateShards(float dt, float groundY) {
    for (Shard& s : shards_) {
        if (s.rest) continue;
        s.vel.y -= 9.81f * dt;
        s.vel = s.vel * (1.f / (1.f + 0.08f * dt));
        s.pos += s.vel * dt;
        float sp = length(s.spin);
        if (sp > 1e-4f) s.q = normalize(quatAxisAngle(s.spin * (1.f / sp), sp * dt) * s.q);
        Mat4 R = fromQuat(s.q);
        float minY = 1e9f;
        for (int k = 0; k < 3; k++) minY = std::min(minY, s.pos.y + transformDir(R, s.v[k]).y);
        if (minY < groundY + 0.002f) {
            s.pos.y += groundY + 0.002f - minY;
            if (s.vel.y < 0) s.vel.y = -s.vel.y * 0.22f;
            if (std::fabs(s.vel.y) < 0.7f) s.vel.y = 0;
            s.vel.x *= 0.65f; s.vel.z *= 0.65f;
            s.spin = s.spin * 0.55f;
            // ложится плашмя
            Vec3 n0 = transformDir(R, Vec3(0, 0, 1));
            Vec3 target = n0.y >= 0 ? Vec3(0, 1, 0) : Vec3(0, -1, 0);
            Vec3 ax = cross(n0, target);
            float al = length(ax);
            if (al > 1e-4f) {
                float ang = std::asin(std::min(1.f, al));
                Quat dq = quatAxisAngle(ax * (1.f / al), ang * 0.35f);
                s.q = normalize(dq * s.q);
            }
            if (length(s.vel) < 0.12f && length(s.spin) < 0.4f && al < 0.05f) { s.rest = true; s.vel = Vec3(); s.spin = Vec3(); }
        }
    }
}

void Particles::drawShards(const Mat4& vp, Vec3 cam) {
    if (!shProg_ || shards_.empty()) return;
    std::vector<float> buf;
    buf.reserve(shards_.size() * 24 * 10);
    auto put = [&](Vec3 w, Vec3 nn, float b0, float b1, float b2, float sd) {
        float vtx[10] = {w.x, w.y, w.z, nn.x, nn.y, nn.z, b0, b1, b2, sd};
        buf.insert(buf.end(), vtx, vtx + 10);
    };
    for (const Shard& s : shards_) {
        Mat4 R = fromQuat(s.q);
        Vec3 n = transformDir(R, Vec3(0, 0, 1));
        static const float bc[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        Vec3 w[3], wb[3];
        for (int k = 0; k < 3; k++) {
            w[k] = s.pos + transformDir(R, s.v[k]) + n * (s.th * 0.5f);
            wb[k] = w[k] - n * s.th;
        }
        for (int k = 0; k < 3; k++) put(w[k], n, bc[k][0], bc[k][1], bc[k][2], s.seed);       // лицевая сторона
        for (int k = 0; k < 3; k++) put(wb[k], n * -1.f, bc[k][0], bc[k][1], bc[k][2], s.seed);  // обратная
        for (int k = 0; k < 3; k++) {                                                       // торцы: яркие грани
            int k1 = (k + 1) % 3;
            Vec3 en = normalize(cross(w[k1] - w[k], n));
            put(w[k], en, 0, 0, 1, s.seed); put(w[k1], en, 0, 0, 1, s.seed); put(wb[k1], en, 0, 0, 1, s.seed);
            put(w[k], en, 0, 0, 1, s.seed); put(wb[k1], en, 0, 0, 1, s.seed); put(wb[k], en, 0, 0, 1, s.seed);
        }
    }
    glUseProgram(shProg_);
    glUniformMatrix4fv(shVP_, 1, GL_FALSE, vp.m);
    glUniform3f(shCam_, cam.x, cam.y, cam.z);
    Vec3 sd = normalize(sun_);
    glUniform3f(shSun_, sd.x, sd.y, sd.z);
    glUniform1f(shLight_, lightScale_);
    glUniform1f(shOut_, outScale_);
    glBindVertexArray(shVao_);
    glBindBuffer(GL_ARRAY_BUFFER, shBuf_);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(buf.size() * sizeof(float)), buf.data(), GL_STREAM_DRAW);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)(buf.size() / 10));
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glBindVertexArray(0);
}

void Particles::update(float dt, float groundY) {
    time_ += dt;
    updateShards(dt, groundY);
    updateChunks(dt, groundY);
    for (auto& l : lights_) l.life += dt;
    lights_.erase(std::remove_if(lights_.begin(), lights_.end(), [](const PointLight& l) { return l.life >= l.maxLife; }), lights_.end());

    for (Emitter& e : emitters_) {
        if (e.kind == 0) {
            e.accFire += dt * 70.f; e.accSmoke += dt * 16.f; e.accSpark += dt * 4.f;
            while (e.accFire >= 1.f) {
                e.accFire -= 1.f;
                Particle p; p.type = P_FIRE; p.pos = e.pos + Vec3(rr(-0.09f, 0.09f), rr(0, 0.05f), rr(-0.09f, 0.09f));
                p.vel = Vec3(rr(-0.15f, 0.15f), rr(0.9f, 1.8f), rr(-0.15f, 0.15f));
                p.maxLife = rr(0.55f, 1.0f); p.size0 = rr(0.22f, 0.34f); p.size1 = 0.06f; p.drag = 0.6f; p.rotVel = rr(-1, 1); p.seed = rnd();
                add(p);
            }
            while (e.accSmoke >= 1.f) {
                e.accSmoke -= 1.f;
                Particle p; p.type = P_SMOKE; p.pos = e.pos + Vec3(rr(-0.06f, 0.06f), 0.45f, rr(-0.06f, 0.06f));
                p.vel = Vec3(0.25f + rr(-0.1f, 0.1f), rr(0.5f, 0.9f), 0.1f + rr(-0.1f, 0.1f));
                p.maxLife = rr(2.4f, 3.8f); p.size0 = 0.14f; p.size1 = rr(0.7f, 1.0f); p.drag = 0.4f; p.buoy = 0.15f; p.rotVel = rr(-0.4f, 0.4f); p.seed = rnd(); p.alpha = 0.65f;
                add(p);
            }
            while (e.accSpark >= 1.f) {
                e.accSpark -= 1.f;
                Particle p; p.type = P_SPARK; p.pos = e.pos + Vec3(0, 0.1f, 0);
                p.vel = Vec3(rr(-1.2f, 1.2f), rr(2.f, 4.5f), rr(-1.2f, 1.2f)); p.maxLife = rr(0.7f, 1.6f); p.size0 = 0.02f; p.drag = 0.2f; p.seed = rnd();
                add(p);
            }
        } else {
            e.accSmoke += dt * 14.f;
            while (e.accSmoke >= 1.f) { e.accSmoke -= 1.f; smokePuff(e.pos + Vec3(rr(-0.05f, 0.05f), 0, rr(-0.05f, 0.05f)), rr(0.8f, 1.2f), rr(2.5f, 3.8f)); }
        }
    }

    for (Particle& p : ps_) {
        p.life += dt;
        if (p.life < 0.f) continue;   // ещё не родилась (дым после вспышки)
        if (p.type == P_SEG || p.type == P_RING || p.type == P_JET) { p.rot += p.rotVel * dt; continue; }
        if (p.type == P_SPARK || p.type == P_BLOOD) p.vel += Vec3(0, -9.81f, 0) * dt;
        p.vel.y += p.buoy * dt;
        float d = 1.f / (1.f + p.drag * dt);
        p.vel = p.vel * d;
        p.pos += p.vel * dt;
        p.rot += p.rotVel * dt;
        if (p.type == P_SPARK && p.pos.y < groundY + 0.01f) { p.pos.y = groundY + 0.01f; p.vel.y = -p.vel.y * 0.4f; p.vel.x *= 0.7f; p.vel.z *= 0.7f; }
        if (p.type == P_BLOOD && p.pos.y <= groundY + 0.004f) {
            if (splats_.size() < 900 && p.size0 > 0.008f) {
                float sp = length(p.vel);
                float rad = p.size0 * (3.5f + std::min(7.f, sp * 0.6f)) * (0.7f + 0.6f * rnd());
                splats_.push_back({p.pos.x, p.pos.z, rad, rnd()});
            }
            p.life = p.maxLife;
        }
        if (p.type == P_DUST && p.pos.y < groundY + 0.03f) { p.pos.y = groundY + 0.03f; p.vel.y = 0; }
    }
    ps_.erase(std::remove_if(ps_.begin(), ps_.end(), [](const Particle& p) { return p.life >= p.maxLife; }), ps_.end());
}

void Particles::drawSplats(const Mat4& vp) {
    if (!splatProg_ || splats_.empty()) return;
    std::vector<float> buf;
    buf.reserve(splats_.size() * 4);
    for (const Splat& sp : splats_) { buf.push_back(sp.x); buf.push_back(sp.z); buf.push_back(sp.r); buf.push_back(sp.seed); }
    glUseProgram(splatProg_);
    glUniformMatrix4fv(sVP_, 1, GL_FALSE, vp.m);
    glUniform1f(sY_, 0.004f);
    glUniform1f(sLight_, lightScale_);
    glUniform1f(sOut_, outScale_);
    glBindVertexArray(splatVao_);
    glBindBuffer(GL_ARRAY_BUFFER, splatBuf_);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(buf.size() * sizeof(float)), buf.data(), GL_STREAM_DRAW);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, (GLsizei)splats_.size());
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glBindVertexArray(0);
}

void Particles::render(const Mat4& vp, Vec3 camRight, Vec3 camUp, Vec3 camPos) {
    if (!prog_) return;
    drawSplats(vp);
    drawChunks(vp);
    drawShards(vp, camPos);
    if (ps_.empty()) return;
    std::vector<const Particle*> alpha, add, flash;
    for (const Particle& p : ps_) {
        if (p.life < 0.f) continue;
        if (p.type == P_SMOKE || p.type == P_DUST || p.type == P_BLOOD || p.type == P_GUNSMOKE) alpha.push_back(&p);
        else if (p.type == P_JET || p.type == P_STAR) flash.push_back(&p);
        else add.push_back(&p);
    }
    Vec3 fwd = normalize(cross(camRight, camUp)) * -1.f;
    std::sort(alpha.begin(), alpha.end(), [&](const Particle* a, const Particle* b) { return dot(a->pos - camPos, fwd) > dot(b->pos - camPos, fwd); });

    glUseProgram(prog_);
    glUniformMatrix4fv(uVP_, 1, GL_FALSE, vp.m);
    glUniform3f(uRight_, camRight.x, camRight.y, camRight.z);
    glUniform3f(uUp_, camUp.x, camUp.y, camUp.z);
    glUniform3f(uCam_, camPos.x, camPos.y, camPos.z);
    glUniform1f(uOut_, outScale_);
    glUniform1f(uLight_, lightScale_);
    glBindVertexArray(vao_);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);

    auto draw = [&](const std::vector<const Particle*>& list, int blend) {   // 0 - альфа, 1 - сложение, 2 - пламя выстрела
        if (list.empty()) return;
        inst_.clear();
        for (const Particle* p : list) {
            float t = p->life / p->maxLife;
            float size = p->size0 + (p->size1 - p->size0) * t;
            if (p->type == P_FLASH || p->type == P_SPARK) size = p->size0 + (p->size1 > 0 ? (p->size1 - p->size0) * t : 0);
            if (p->type == P_BLOOD || p->type == P_SEG) size = p->size0;
            float v[16] = {p->pos.x, p->pos.y, p->pos.z, size, p->vel.x, p->vel.y, p->vel.z, p->rot, t, (float)p->type, p->seed, p->alpha, p->col[0], p->col[1], p->col[2], 1.f};
            inst_.insert(inst_.end(), v, v + 16);
        }
        glBindBuffer(GL_ARRAY_BUFFER, ibuf_);
        size_t bytes = inst_.size() * sizeof(float);
        if (bytes > ibufCap_) { ibufCap_ = bytes * 2; glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)ibufCap_, nullptr, GL_STREAM_DRAW); }
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)bytes, inst_.data(), GL_STREAM_DRAW);
        if (blend == 2) glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ZERO, GL_ONE);
        else glBlendFunc(GL_ONE, blend == 1 ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA);
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, (GLsizei)list.size());
    };
    draw(alpha, 0);
    draw(add, 1);
    draw(flash, 2);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glBindVertexArray(0);
}


// ---------------------------------------------------------------- разрушение
void Particles::spawnChunks(const std::vector<FracChunk>& cs, Vec3 impact, Vec3 push, float power, float bounce, float friction) {
    chunkBounce_ = clampf(bounce, 0.f, 0.9f);
    chunkFric_ = clampf(friction, 0.f, 1.5f);
    Vec3 pd = length(push) > 1e-4f ? normalize(push) : Vec3(0, 0, 0);
    float pw = std::max(0.05f, power);
    float maxArea = 1e-9f;
    for (auto& fc : cs) maxArea = std::max(maxArea, fc.area);
    static const int kDirs = 26;
    Vec3 dirs[kDirs];
    int nd = 0;
    for (int x = -1; x <= 1; x++) for (int y = -1; y <= 1; y++) for (int z = -1; z <= 1; z++) if (x || y || z) dirs[nd++] = normalize(Vec3((float)x, (float)y, (float)z));
    for (auto& fc : cs) {
        if (chunks_.size() >= 700 || fc.verts.empty()) break;
        Chunk c;
        c.pos = fc.center;
        c.v = fc.verts;
        float r2 = 0;
        for (auto& v : c.v) r2 += dot(v.p, v.p);
        c.radius = std::max(0.01f, std::sqrt(r2 / (float)c.v.size()));
        std::vector<int> used;
        for (int d = 0; d < nd; d++) {
            int bi = 0;
            float bd = -1e9f;
            for (size_t i = 0; i < c.v.size(); i++) { float k = dot(c.v[i].p, dirs[d]); if (k > bd) { bd = k; bi = (int)i; } }
            if (std::find(used.begin(), used.end(), bi) == used.end()) { used.push_back(bi); c.contact.push_back(c.v[(size_t)bi].p); }
        }
        {  // плюс равномерная выборка остальных вершин, чтобы рваный край не проваливался в пол
            size_t stride = std::max<size_t>(1, c.v.size() / 40);
            for (size_t i = 0; i < c.v.size(); i += stride) c.contact.push_back(c.v[i].p);
        }
        Vec3 rel = c.pos - impact;
        float d = length(rel);
        Vec3 out = d > 1e-4f ? rel * (1.f / d) : rndDir();
        float nearF = 1.f / (1.f + d * 2.5f);
        float lite = 1.f + 0.7f * (1.f - fc.area / maxArea);  // мелкие летят быстрее и дальше
        c.vel = (out * (pw * (0.5f + 2.6f * nearF)) + pd * (pw * 2.3f * nearF) + Vec3(0, pw * (0.35f + 1.2f * nearF), 0) + rndDir() * 0.3f) * lite;
        c.spin = rndDir() * (rr(2.f, 9.f) * std::min(1.5f, 0.4f + pw * 0.5f) / (0.6f + c.radius * 3.f));
        chunks_.push_back(std::move(c));
    }
}

void Particles::updateChunks(float dt, float groundY) {
    const float mu = chunkFric_, e = chunkBounce_;
    for (Chunk& c : chunks_) {
        if (c.rest) continue;
        c.vel.y -= 9.81f * dt;
        c.pos += c.vel * dt;
        float sp = length(c.spin);
        if (sp > 1e-4f) c.q = normalize(quatAxisAngle(c.spin * (1.f / sp), sp * dt) * c.q);
        Mat4 R = fromQuat(c.q);
        const float invI = 1.f / (0.5f * c.radius * c.radius);  // масса 1, момент как у шара-оболочки
        bool touch = false;
        float lift = 0.f;
        std::vector<Vec3> rw(c.contact.size());
        for (size_t i = 0; i < c.contact.size(); i++) {
            rw[i] = transformDir(R, c.contact[i]);
            lift = std::max(lift, groundY - (c.pos.y + rw[i].y));
        }
        if (lift > 0.f) { c.pos.y += lift; touch = true; }
        if (touch) {
            for (int iter = 0; iter < 3; iter++) {
                for (size_t i = 0; i < rw.size(); i++) {
                    if (c.pos.y + rw[i].y > groundY + 0.004f) continue;
                    Vec3 r = rw[i];
                    Vec3 vp = c.vel + cross(c.spin, r);
                    if (vp.y >= 0.f) continue;
                    Vec3 rn = cross(r, Vec3(0, 1, 0));
                    float den = 1.f + dot(cross(rn * invI, r), Vec3(0, 1, 0));
                    float ee = -vp.y > 1.2f ? e : 0.f;
                    float j = -(1.f + ee) * vp.y / den;
                    c.vel += Vec3(0, j, 0);
                    c.spin += cross(r, Vec3(0, j, 0)) * invI;
                    Vec3 vt = Vec3(vp.x, 0, vp.z);
                    float vl = length(vt);
                    if (vl > 1e-5f) {
                        Vec3 t = vt * (1.f / vl);
                        float dt2 = 1.f + dot(cross(cross(r, t) * invI, r), t);
                        float jt = std::min(mu * j, vl / dt2);
                        c.vel -= t * jt;
                        c.spin -= cross(r, t * jt) * invI;
                    }
                }
            }
            c.spin = c.spin * (1.f / (1.f + 3.0f * dt));
            c.vel.x *= 1.f / (1.f + 0.6f * dt); c.vel.z *= 1.f / (1.f + 0.6f * dt);
            if (length(c.vel) < 0.15f && length(c.spin) < 0.6f) { if (++c.still > 8) {
                    c.rest = true; c.vel = Vec3(); c.spin = Vec3();
                    float mn = 1e9f;  // точная посадка по всем вершинам
                    for (const FracVert& fv : c.v) mn = std::min(mn, c.pos.y + transformDir(R, fv.p).y);
                    c.pos.y += groundY - mn;
                } }
            else c.still = 0;
        }
        c.vel = c.vel * (1.f / (1.f + 0.04f * dt));
    }
}

void Particles::drawChunks(const Mat4& vp) {
    if (!chProg_ || chunks_.empty()) return;
    std::vector<float> buf;
    size_t total = 0;
    for (auto& c : chunks_) total += c.v.size();
    buf.reserve(total * 9);
    for (const Chunk& c : chunks_) {
        Mat4 R = fromQuat(c.q);
        for (const FracVert& v : c.v) {
            Vec3 w = c.pos + transformDir(R, v.p), n = transformDir(R, v.n);
            float f[9] = {w.x, w.y, w.z, n.x, n.y, n.z, v.c[0], v.c[1], v.c[2]};
            buf.insert(buf.end(), f, f + 9);
        }
    }
    glUseProgram(chProg_);
    glUniformMatrix4fv(chVP_, 1, GL_FALSE, vp.m);
    Vec3 sd = normalize(sun_);
    glUniform3f(chSun_, sd.x, sd.y, sd.z);
    glUniform1f(chLight_, lightScale_);
    glUniform1f(chOut_, outScale_);
    glBindVertexArray(chVao_);
    glBindBuffer(GL_ARRAY_BUFFER, chBuf_);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(buf.size() * sizeof(float)), buf.data(), GL_STREAM_DRAW);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)(buf.size() / 9));
    glBindVertexArray(0);
}

// ---------------------------------------------------------------- VFX
static Vec3 anyPerp(Vec3 d) {
    Vec3 a = std::fabs(d.y) < 0.9f ? Vec3(0, 1, 0) : Vec3(1, 0, 0);
    return normalize(cross(d, a));
}

void Particles::lightning(Vec3 pos, Vec3 dir, float scale, float power, const float* tint, int variant) {
    float sc = std::max(0.05f, scale), pw = clampf(power, 0.2f, 4.f);
    Vec3 start, end;
    if (variant == 0) {  // удар с неба в точку
        end = pos;
        start = pos + Vec3(rr(-1.2f, 1.2f), 9.f * sc, rr(-1.2f, 1.2f)) * (variant == 0 ? 1.f : 0.f);
        start.x = pos.x + rr(-1.2f, 1.2f) * sc; start.z = pos.z + rr(-1.2f, 1.2f) * sc;
    } else {             // дуга вдоль оси эффекта
        start = pos;
        end = pos + normalize(dir) * 3.2f * sc;
    }
    Vec3 axis = end - start;
    float len = length(axis);
    if (len < 1e-3f) return;
    Vec3 ad = axis * (1.f / len), p1 = anyPerp(ad), p2 = cross(ad, p1);
    auto jag = [&](Vec3 a, Vec3 b, int n, float amp, float width, float life, bool main) {
        Vec3 prev = a;
        Vec3 d = b - a;
        for (int i = 1; i <= n; i++) {
            float k = (float)i / (float)n;
            Vec3 pt = a + d * k;
            if (i < n) {
                float ph = std::sin(3.14159f * k) * amp;
                float ang = rr(0.f, 6.2831853f);
                pt = pt + (p1 * std::cos(ang) + p2 * std::sin(ang)) * rr(0.3f, 1.f) * ph;
            }
            Particle q; q.type = P_SEG; q.pos = (prev + pt) * 0.5f; q.vel = (pt - prev) * 0.5f;
            q.maxLife = life * rr(0.85f, 1.15f); q.size0 = width * (main ? 1.f : 0.6f); q.seed = rnd(); q.alpha = main ? 1.f : 0.7f;
            q.col[0] = tint[0]; q.col[1] = tint[1]; q.col[2] = tint[2];
            add(q);
            prev = pt;
        }
    };
    int segs = std::max(10, std::min(30, (int)(len * 3.2f)));
    float life = 0.16f + 0.05f * pw;
    float width = 0.05f * sc * (0.7f + 0.3f * pw);
    jag(start, end, segs, 0.16f * len * (variant == 0 ? 0.55f : 0.45f), width, life, true);
    int nb = 2 + (int)(2 * pw);
    for (int b = 0; b < nb; b++) {
        float k = rr(0.15f, 0.85f);
        Vec3 from = start + axis * k;
        Vec3 side = (p1 * rr(-1.f, 1.f) + p2 * rr(-1.f, 1.f));
        Vec3 to = from + (ad * rr(0.25f, 0.55f) + side * rr(0.4f, 0.8f)) * (len * rr(0.12f, 0.24f));
        jag(from, to, 6, 0.05f * len, width, life * 0.8f, false);
    }
    // вспышка в точке удара + искры
    Particle g; g.type = P_GLOW; g.pos = end; g.vel = Vec3(); g.maxLife = life * 1.6f; g.size0 = 0.5f * sc * pw; g.size1 = 0.9f * sc * pw; g.seed = rnd(); g.alpha = 1.2f;
    g.col[0] = tint[0]; g.col[1] = tint[1]; g.col[2] = tint[2];
    add(g);
    int ns = (int)(14 * pw);
    for (int i = 0; i < ns; i++) {
        Particle q; q.type = P_SPARK; q.pos = end; q.vel = (rndDir() + Vec3(0, 0.8f, 0)) * rr(2.f, 7.f) * sc;
        q.maxLife = rr(0.3f, 0.8f); q.size0 = 0.02f * sc; q.drag = 0.3f; q.seed = rnd();
        add(q);
    }
    addLight(end + Vec3(0, 0.6f * sc, 0), Vec3(0.55f + 0.45f * tint[0], 0.6f + 0.4f * tint[1], 0.7f + 0.3f * tint[2]), 9.f * sc, life * 1.4f, 16.f * pw);
}

void Particles::shockwave(Vec3 pos, float scale, float power, const float* tint) {
    float sc = std::max(0.05f, scale), pw = clampf(power, 0.2f, 4.f);
    float reach = (3.5f + 2.5f * pw) * sc;
    for (int k = 0; k < 2; k++) {
        Particle r; r.type = P_RING; r.pos = pos + Vec3(0, 0.03f + 0.01f * k, 0);
        r.maxLife = k == 0 ? 0.55f : 0.85f; r.size0 = 0.25f * sc; r.size1 = reach * (k == 0 ? 1.f : 0.65f); r.seed = rnd();
        r.col[0] = tint[0]; r.col[1] = tint[1]; r.col[2] = tint[2];
        r.alpha = k == 0 ? 1.f : 0.6f;
        add(r);
    }
    Particle g; g.type = P_GLOW; g.pos = pos + Vec3(0, 0.15f * sc, 0); g.maxLife = 0.3f; g.size0 = 0.5f * sc; g.size1 = 1.3f * sc * pw; g.seed = rnd(); g.alpha = 1.3f;
    g.col[0] = tint[0]; g.col[1] = tint[1]; g.col[2] = tint[2];
    add(g);
    int nd = std::min(60, (int)(22 * (0.6f + pw)));
    for (int i = 0; i < nd; i++) {
        float a = rr(0.f, 6.2831853f);
        Particle d; d.type = P_DUST; d.pos = pos + Vec3(std::cos(a), 0.04f, std::sin(a)) * 0.3f * sc;
        d.vel = Vec3(std::cos(a), 0.03f, std::sin(a)) * rr(0.7f, 1.f) * reach * 1.6f;
        d.maxLife = rr(0.9f, 1.8f); d.size0 = rr(0.18f, 0.3f) * sc; d.size1 = rr(0.6f, 1.0f) * sc; d.drag = 2.4f; d.rotVel = rr(-1.f, 1.f); d.seed = rnd(); d.alpha = 0.7f;
        add(d);
    }
    addLight(pos + Vec3(0, 0.5f * sc, 0), Vec3(tint[0], tint[1], tint[2]) * 0.8f + Vec3(0.2f, 0.2f, 0.2f), 6.f * sc, 0.35f, 7.f * pw);
}

void Particles::auraEmit(Vec3 pos, float scale, float dt, float* acc, int variant, const float* tint) {
    float sc = std::max(0.05f, scale);
    float rate = variant == 1 ? 34.f : 48.f;
    acc[0] += dt * rate * sc;
    while (acc[0] >= 1.f) {
        acc[0] -= 1.f;
        float a = rr(0.f, 6.2831853f);
        Vec3 rad(std::cos(a), 0, std::sin(a)), tan(-std::sin(a), 0, std::cos(a));
        Particle p; p.type = P_GLOW; p.seed = rnd(); p.rotVel = 0;
        p.col[0] = tint[0]; p.col[1] = tint[1]; p.col[2] = tint[2];
        if (variant == 2) {  // заряд: энергия слетается к центру
            float R = rr(1.1f, 1.8f) * sc;
            p.pos = pos + rad * R + Vec3(0, rr(0.1f, 1.7f) * sc, 0);
            Vec3 to = pos + Vec3(0, 0.9f * sc, 0) - p.pos;
            p.vel = to * (1.f / 0.7f);
            p.maxLife = 0.7f; p.size0 = rr(0.08f, 0.14f) * sc; p.size1 = 0.03f * sc;
        } else if (variant == 1) {  // исцеление: мягкие огоньки поднимаются
            p.pos = pos + rad * rr(0.1f, 0.7f) * sc + Vec3(0, rr(0.f, 0.3f) * sc, 0);
            p.vel = Vec3(0, rr(0.5f, 1.0f), 0) * sc + tan * 0.1f;
            p.maxLife = rr(1.1f, 1.8f); p.size0 = rr(0.07f, 0.13f) * sc; p.size1 = 0.05f * sc; p.drag = 0.3f;
        } else {  // аура: огни кружат вокруг и поднимаются
            p.pos = pos + rad * rr(0.45f, 0.65f) * sc + Vec3(0, rr(0.f, 0.2f) * sc, 0);
            p.vel = Vec3(0, rr(0.9f, 1.8f), 0) * sc + tan * rr(0.6f, 1.2f) * sc;
            p.maxLife = rr(0.8f, 1.4f); p.size0 = rr(0.1f, 0.2f) * sc; p.size1 = 0.05f * sc; p.drag = 0.2f;
        }
        p.alpha = 1.f;
        add(p);
    }
    acc[1] += dt * (variant == 1 ? 1.4f : (variant == 2 ? 2.2f : 1.1f));
    while (acc[1] >= 1.f) {  // кольцо у земли
        acc[1] -= 1.f;
        Particle r; r.type = P_RING; r.pos = pos + Vec3(0, 0.03f, 0); r.maxLife = 0.8f; r.size0 = (variant == 2 ? 1.6f : 0.25f) * sc; r.size1 = (variant == 2 ? 0.3f : 1.5f) * sc;
        r.seed = rnd(); r.alpha = 0.55f; r.col[0] = tint[0]; r.col[1] = tint[1]; r.col[2] = tint[2];
        add(r);
    }
}

void Particles::slashStep(Vec3 pos, Vec3 axisU, Vec3 axisV, float scale, float a0, float a1, const float* tint) {
    float sc = std::max(0.05f, scale);
    axisU = normalize(axisU); axisV = normalize(axisV);
    float R = 1.3f * sc;
    int n = std::max(1, (int)std::ceil(std::fabs(a1 - a0) / 0.12f));
    for (int i = 0; i < n; i++) {
        float t0 = a0 + (a1 - a0) * ((float)i / (float)n), t1 = a0 + (a1 - a0) * ((float)(i + 1) / (float)n);
        Vec3 pa = pos + (axisU * std::cos(t0) + axisV * std::sin(t0)) * R, pb = pos + (axisU * std::cos(t1) + axisV * std::sin(t1)) * R;
        Particle q; q.type = P_SEG; q.pos = (pa + pb) * 0.5f; q.vel = (pb - pa) * 0.5f;
        q.maxLife = rr(0.22f, 0.3f); q.size0 = 0.07f * sc; q.seed = rnd(); q.alpha = 1.f;
        q.col[0] = tint[0]; q.col[1] = tint[1]; q.col[2] = tint[2];
        add(q);
        Particle q2 = q; q2.size0 = 0.13f * sc; q2.alpha = 0.35f; q2.maxLife = q.maxLife * 1.3f;  // широкое мягкое свечение
        add(q2);
    }
    Vec3 tip = pos + (axisU * std::cos(a1) + axisV * std::sin(a1)) * R;
    Particle g; g.type = P_GLOW; g.pos = tip; g.maxLife = 0.16f; g.size0 = 0.22f * sc; g.size1 = 0.1f * sc; g.seed = rnd(); g.alpha = 1.f;
    g.col[0] = tint[0]; g.col[1] = tint[1]; g.col[2] = tint[2];
    add(g);
    for (int i = 0; i < 2; i++) {
        Particle sp; sp.type = P_SPARK; sp.pos = tip; sp.vel = (rndDir() + (pos - tip) * (-0.2f)) * rr(1.5f, 4.f) * sc;
        sp.maxLife = rr(0.25f, 0.6f); sp.size0 = 0.018f * sc; sp.drag = 0.4f; sp.seed = rnd();
        add(sp);
    }
}

void Particles::portalEmit(Vec3 pos, Vec3 axisU, Vec3 axisV, float scale, float dt, float* acc, const float* tint) {
    float sc = std::max(0.05f, scale);
    axisU = normalize(axisU); axisV = normalize(axisV);
    float R = 0.95f * sc;
    acc[0] += dt * 110.f * sc;
    while (acc[0] >= 1.f) {
        acc[0] -= 1.f;
        float a = rr(0.f, 6.2831853f);
        Vec3 rad = axisU * std::cos(a) + axisV * std::sin(a), tan = axisU * -std::sin(a) + axisV * std::cos(a);
        Particle p; p.type = P_GLOW; p.seed = rnd();
        p.pos = pos + rad * R * rr(0.92f, 1.05f);
        p.vel = tan * rr(1.4f, 2.2f) * sc - rad * rr(0.3f, 0.8f) * sc;
        p.maxLife = rr(0.3f, 0.55f); p.size0 = rr(0.06f, 0.11f) * sc; p.size1 = 0.03f * sc; p.drag = 0.5f; p.alpha = 1.f;
        p.col[0] = tint[0]; p.col[1] = tint[1]; p.col[2] = tint[2];
        add(p);
    }
    acc[1] += dt * 7.f;
    while (acc[1] >= 1.f) {  // мягкое свечение в центре
        acc[1] -= 1.f;
        Particle p; p.type = P_GLOW; p.pos = pos; p.vel = Vec3(); p.seed = rnd();
        p.maxLife = 0.55f; p.size0 = R * 1.5f; p.size1 = R * 1.9f; p.alpha = 0.32f;
        p.col[0] = tint[0] * 0.8f; p.col[1] = tint[1] * 0.8f; p.col[2] = tint[2] * 0.8f;
        add(p);
    }
    acc[2] += dt * 5.f;
    while (acc[2] >= 1.f) {
        acc[2] -= 1.f;
        Particle sp; sp.type = P_SPARK; float a = rr(0.f, 6.2831853f);
        sp.pos = pos + (axisU * std::cos(a) + axisV * std::sin(a)) * R; sp.vel = (rndDir() * 1.2f) * sc; sp.maxLife = rr(0.4f, 0.9f); sp.size0 = 0.016f * sc; sp.drag = 0.4f; sp.seed = rnd();
        add(sp);
    }
}

void Particles::dustBurst(Vec3 pos, float scale, float power) {
    float sc = std::max(0.05f, scale), pw = clampf(power, 0.2f, 4.f);
    int n = std::min(70, (int)(26 * pw));
    for (int i = 0; i < n; i++) {
        float a = rr(0.f, 6.2831853f);
        Particle d; d.type = P_DUST; d.pos = pos + Vec3(std::cos(a), 0.05f, std::sin(a)) * rr(0.f, 0.4f) * sc;
        d.vel = Vec3(std::cos(a) * rr(0.8f, 3.2f), rr(0.2f, 1.6f), std::sin(a) * rr(0.8f, 3.2f)) * sc * (0.6f + 0.4f * pw);
        d.maxLife = rr(1.3f, 2.8f); d.size0 = rr(0.2f, 0.35f) * sc; d.size1 = rr(0.9f, 1.5f) * sc; d.drag = 1.6f; d.buoy = 0.2f; d.rotVel = rr(-0.8f, 0.8f); d.seed = rnd(); d.alpha = 0.8f;
        add(d);
    }
}

void Particles::addImpactSparks(Vec3 pos, float scale, float power) {
    float sc = std::max(0.1f, scale), pw = clampf(power, 0.2f, 4.f);
    int n = std::min(90, (int)(26 * pw));
    for (int i = 0; i < n; i++) {
        Particle q; q.type = P_SPARK; q.pos = pos; q.vel = (rndDir() + Vec3(0, 0.5f, 0)) * rr(2.f, 8.f) * pw * 0.6f;
        q.maxLife = rr(0.3f, 0.9f); q.size0 = 0.02f * sc; q.drag = 0.3f; q.seed = rnd();
        add(q);
    }
    addLight(pos, Vec3(1.f, 0.8f, 0.5f), 5.f * sc, 0.16f, 6.f * pw);
}

}  // namespace eng
