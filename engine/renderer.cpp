#include "renderer.h"

#include <fstream>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "geometry.h"
#include "log.h"

namespace eng {

// ============================================================ шейдеры
static const char* kFullVS = R"(#version 300 es
out vec2 v_uv;
void main(){ vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)); v_uv = p; gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }
)";

static const char* kPbrVS = R"(#version 300 es
layout(location=0) in vec3 a_pos;
layout(location=1) in vec3 a_nrm;
layout(location=2) in vec4 a_col;
layout(location=3) in uvec4 a_j;
layout(location=4) in vec4 a_w;
layout(location=5) in vec2 a_uv;
uniform mat4 u_vp; uniform mat4 u_model; uniform mat3 u_nrm; uniform mat4 u_joints[64]; uniform int u_skinned;
out vec3 v_n; out vec3 v_w; out vec4 v_c; out vec2 v_uv;
void main(){
  vec4 p = vec4(a_pos, 1.0); vec3 n = a_nrm;
  if (u_skinned != 0) {
    mat4 s = a_w.x*u_joints[a_j.x] + a_w.y*u_joints[a_j.y] + a_w.z*u_joints[a_j.z] + a_w.w*u_joints[a_j.w];
    p = s * p; n = mat3(s) * n;
  }
  vec4 w = u_model * p;
  v_w = w.xyz; v_n = u_nrm * n; v_c = a_col; v_uv = a_uv;
  gl_Position = u_vp * w;
}
)";

static const char* kPbrFS = R"(#version 300 es
precision highp float; precision highp sampler2D; precision highp sampler2DArrayShadow; precision highp sampler2DArray;
in vec3 v_n; in vec3 v_w; in vec4 v_c; in vec2 v_uv;
uniform sampler2D u_tex; uniform sampler2D u_texMR; uniform sampler2D u_texN; uniform sampler2D u_texE; uniform sampler2D u_texO;
uniform sampler2DArrayShadow u_shadow; uniform sampler2DArray u_shadowRaw;
uniform float u_shRange; uniform vec3 u_casFar, u_casUv, u_camFwd; uniform int u_nCas;
uniform float u_wet, u_snow, u_fogDen; uniform vec3 u_fogCol;
uniform int u_hasTex, u_hasMR, u_hasN, u_hasE, u_hasO, u_alphaMode, u_shadowOn, u_useVC, u_nPl, u_isFloor;
uniform float u_cutoff, u_metal, u_rough, u_nScale, u_texel, u_shadowSoft, u_pass, u_skyBright, u_outScale;
uniform vec3 u_emis, u_cam, u_L, u_sunCol, u_skyTop, u_skyHor, u_skyGnd;
uniform vec4 u_tint; uniform mat4 u_lightVP[3];
uniform vec4 u_pl[8]; uniform vec3 u_plc[8]; uniform vec4 u_sp[8]; uniform float u_spIn[8]; uniform int u_glass;
uniform float u_rim, u_specK, u_dfogR, u_plk[8]; uniform vec4 u_dfog;   // контровой свет, блики, затухание ламп, атмосферный туман
uniform sampler2D u_texB; uniform int u_bloodMode; uniform vec4 u_blood; uniform vec3 u_bloodCol, u_bloodOrg;  // кровь: x прогресс, y масштаб, z зерно, w засохшесть; org: xy центр, z блеск
out vec4 o;
const float PI = 3.14159265;
const vec2 POIS[16] = vec2[](vec2(-0.94201624,-0.39906216), vec2(0.94558609,-0.76890725), vec2(-0.094184101,-0.92938870), vec2(0.34495938,0.29387760),
  vec2(-0.91588581,0.45771432), vec2(-0.81544232,-0.87912464), vec2(-0.38277543,0.27676845), vec2(0.97484398,0.75648379),
  vec2(0.44323325,-0.97511554), vec2(0.53742981,-0.47373420), vec2(-0.26496911,-0.41893023), vec2(0.79197514,0.19090188),
  vec2(-0.24188840,0.99706507), vec2(-0.81409955,0.91437590), vec2(0.19984126,0.78641367), vec2(0.14383161,-0.14100790));
float hash(vec2 p){ return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }
float h21(vec2 p){ p = fract(p * vec2(123.34, 456.21)); p += dot(p, p + 45.32); return fract(p.x * p.y); }
float vnoise(vec2 p){ vec2 i = floor(p), f = fract(p); f = f * f * (3.0 - 2.0 * f);
  return mix(mix(h21(i), h21(i + vec2(1.0, 0.0)), f.x), mix(h21(i + vec2(0.0, 1.0)), h21(i + vec2(1.0, 1.0)), f.x), f.y); }
float fbm(vec2 p){ float s = 0.0, a = 0.5; for (int i = 0; i < 4; i++) { s += a * vnoise(p); p = p * 2.03 + vec2(17.1, 9.2); a *= 0.5; } return s; }
// Процедурная кровь: пятно растекается от центра к краям (граница рваная) + капли и брызги, которые появляются по мере роста прогресса.
float bloodMaskProc(vec2 uv){
  float p = u_blood.x;
  vec2 off = vec2(u_blood.z * 13.7, u_blood.z * 7.3);
  vec2 q = uv * u_blood.y + off;
  float d = length(uv - u_bloodOrg.xy);
  float n = fbm(q * 1.6);
  float amp = smoothstep(0.0, 0.35, p);
  float R = p * 1.05;
  float edge = d - (n - 0.45) * 0.55 * amp;
  float stain = 1.0 - smoothstep(R - 0.10, R, edge);
  vec2 g = q * 2.2; vec2 ig = floor(g), fg = fract(g);
  float drops = 0.0;
  for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) {
    vec2 c = vec2(float(i), float(j)), id = ig + c;
    vec2 jit = vec2(h21(id + 3.1), h21(id + 7.7));
    float act = h21(id + 11.3), rad = 0.10 + 0.28 * h21(id + 5.5);
    vec2 uvc = ((id + jit) / 2.2 - off) / u_blood.y;
    float grow = smoothstep(act - 0.05, act + 0.15, p * 1.3 - length(uvc - u_bloodOrg.xy) * 0.8);
    drops = max(drops, (1.0 - smoothstep(rad * 0.6, rad, length(fg - c - jit))) * grow);
  }
  return max(stain, drops);
}
vec3 skyAt(vec3 d){
  float h = d.y;
  vec3 up = mix(u_skyHor, u_skyTop, pow(clamp(h, 0.0, 1.0), 0.6));
  vec3 dn = mix(u_skyHor, u_skyGnd, smoothstep(0.0, 0.25, -h));
  return (h >= 0.0 ? up : dn) * u_skyBright;
}
vec3 irradiance(vec3 n){
  vec3 up = mix(u_skyHor, u_skyTop, clamp(n.y, 0.0, 1.0));
  return mix(u_skyGnd, up, smoothstep(-0.4, 0.4, n.y)) * u_skyBright;
}
vec2 envBRDF(float r, float nv){
  const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
  const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
  vec4 rr = r * c0 + c1;
  float a004 = min(rr.x * rr.x, exp2(-9.28 * nv)) * rr.x + rr.y;
  return vec2(-1.04, 1.04) * a004 + rr.zw;
}
// Одна карта-каскад: мягкая тень PCSS (поиск перекрывающих + PCF по повёрнутому диску Пуассона).
// Смещение нормали и глубины считаются от размера текселя в метрах и от угла к свету - тень не отрывается от ног и нет полос.
float cascadeShadow(int k, vec3 wp, vec3 n, float ndl, mat2 R){
  float uvm = u_casUv[k];                       // uv на метр
  float texM = u_texel / uvm;                   // размер текселя в метрах
  float sinT = sqrt(max(1.0 - ndl * ndl, 0.0));
  float slope = clamp(sinT / max(ndl, 0.1), 0.0, 6.0);
  vec3 wo = wp + n * (texM * (0.8 + 1.8 * sinT));
  vec4 lp = u_lightVP[k] * vec4(wo, 1.0);
  vec3 c = lp.xyz / lp.w * 0.5 + 0.5;
  if (c.x < 0.002 || c.x > 0.998 || c.y < 0.002 || c.y > 0.998 || c.z > 1.0) return -1.0;
  float bias = texM * (0.5 + 0.7 * slope) / u_shRange;
  float layer = float(k);
  float searchR = u_texel * (4.0 + 5.0 * u_shadowSoft);
  float sum = 0.0, cnt = 0.0;
  for (int i = 0; i < 8; i++) {
    float d = texture(u_shadowRaw, vec3(c.xy + R * POIS[i] * searchR, layer)).r;
    if (d < c.z - bias * 1.5) { sum += d; cnt += 1.0; }
  }
  if (cnt < 0.5) return 1.0;
  float dist = (c.z - sum / cnt) * u_shRange;   // метры между предметом и тенью
  float rad = clamp(dist * 0.045 * u_shadowSoft * uvm, u_texel * 1.3, u_texel * 26.0);
  float s = 0.0;
  for (int i = 0; i < 16; i++) s += texture(u_shadow, vec4(c.xy + R * POIS[i] * rad, layer, c.z - bias));
  return s / 16.0;
}
float shadowAt(vec3 wp, vec3 n, float ndl){
  if (u_shadowOn == 0) return 1.0;
  float depth = dot(wp - u_cam, u_camFwd);
  int k = 0;
  if (u_nCas > 1 && depth > u_casFar.x) k = 1;
  if (u_nCas > 2 && depth > u_casFar.y) k = 2;
  float ang = hash(gl_FragCoord.xy + u_pass * 7.31) * 6.2831853;
  mat2 R = mat2(cos(ang), sin(ang), -sin(ang), cos(ang));
  float s = cascadeShadow(k, wp, n, ndl, R);
  if (s < 0.0 && k + 1 < u_nCas) { k++; s = cascadeShadow(k, wp, n, ndl, R); }
  if (s < 0.0) return 1.0;
  float farK = k == 0 ? u_casFar.x : (k == 1 ? u_casFar.y : u_casFar.z);
  float fade = clamp((farK - depth) / (0.14 * farK), 0.0, 1.0);
  if (fade < 1.0) {
    if (k + 1 < u_nCas) {   // плавный переход в следующий каскад
      float s2 = cascadeShadow(k + 1, wp, n, ndl, R);
      s = s2 >= 0.0 ? mix(s2, s, fade) : mix(1.0, s, fade);
    } else s = mix(1.0, s, fade);   // за последним каскадом тень растворяется
  }
  return s;
}
mat3 cotangentFrame(vec3 N, vec3 p, vec2 uv){
  vec3 dp1 = dFdx(p), dp2 = dFdy(p); vec2 duv1 = dFdx(uv), duv2 = dFdy(uv);
  vec3 dp2perp = cross(dp2, N), dp1perp = cross(N, dp1);
  vec3 T = dp2perp * duv1.x + dp1perp * duv2.x;
  vec3 B = dp2perp * duv1.y + dp1perp * duv2.y;
  float invmax = inversesqrt(max(max(dot(T, T), dot(B, B)), 1e-12));
  return mat3(T * invmax, B * invmax, N);
}
vec3 brdf(vec3 N, vec3 V, vec3 L, vec3 diff, vec3 F0, float a2, float NoV, vec3 ms){
  vec3 H = normalize(V + L + vec3(1e-5));
  float NoL = clamp(dot(N, L), 0.0, 1.0), NoH = clamp(dot(N, H), 0.0, 1.0), VoH = clamp(dot(V, H), 0.0, 1.0);
  float d = NoH * NoH * (a2 - 1.0) + 1.0;
  float D = a2 / (PI * d * d + 1e-6);
  float Vis = 0.5 / (NoL * sqrt(NoV * NoV * (1.0 - a2) + a2) + NoV * sqrt(NoL * NoL * (1.0 - a2) + a2) + 1e-4);
  vec3 F = F0 + (1.0 - F0) * pow(1.0 - VoH, 5.0);
  return diff / PI * (1.0 - F) + D * Vis * F * ms;   // ms: компенсация потерянной энергии многократного рассеяния
}
// блик от лампы как от маленькой светящейся сферы: пятно на глянце мягкое и крупное, а не точка
vec3 lampBrdf(vec3 N, vec3 V, vec3 Ld, vec3 toL, vec3 R, vec3 diff, vec3 F0, float a, float a2, float NoV, vec3 ms){
  const float SIZE = 0.16;                                    // радиус сферы лампы, м
  float dist = max(length(toL), 1e-3);
  vec3 c2r = dot(toL, R) * R - toL;
  vec3 Ls = normalize(toL + c2r * clamp(SIZE / max(length(c2r), 1e-4), 0.0, 1.0));
  float ap = clamp(sqrt(a2) + SIZE / (2.0 * dist), 0.0, 1.0);
  float norm = sqrt(a2) / max(ap, 1e-4); norm *= norm;          // сохранение энергии
  float a2s = max(ap * ap, a2);
  vec3 H = normalize(V + Ls + vec3(1e-5));
  float NoL = clamp(dot(N, Ls), 0.0, 1.0), NoH = clamp(dot(N, H), 0.0, 1.0), VoH = clamp(dot(V, H), 0.0, 1.0);
  float d = NoH * NoH * (a2s - 1.0) + 1.0;
  float D = a2s / (PI * d * d + 1e-6);
  float Vis = 0.5 / (NoL * sqrt(NoV * NoV * (1.0 - a2) + a2) + NoV * sqrt(NoL * NoL * (1.0 - a2) + a2) + 1e-4);
  vec3 F = F0 + (1.0 - F0) * pow(1.0 - VoH, 5.0);
  float nld = clamp(dot(N, Ld), 0.0, 1.0);
  float gain = mix(u_specK * 1.6, u_specK, smoothstep(0.3, 0.8, sqrt(a)));   // на глянце пятна ярче
  return diff / PI * (1.0 - F) * nld + min(D * Vis * norm, 24.0) * F * ms * gain * NoL;
}
float distFog(float dist){ return u_dfog.a * (1.0 - exp(-3.0 * dist * dist / max(u_dfogR * u_dfogR, 0.01))); }
void main(){
  vec3 Ng = normalize(v_n);
  vec3 N = Ng; if (!gl_FrontFacing) { N = -N; Ng = -Ng; }
  vec4 baseT = u_hasTex != 0 ? texture(u_tex, v_uv) : vec4(1.0);
  vec4 col = (u_useVC != 0 ? v_c : vec4(1.0)) * u_tint * baseT;
  if (u_alphaMode == 1 && col.a < u_cutoff) discard;
  if (u_hasN != 0) {
    vec3 m = texture(u_texN, v_uv).xyz * 2.0 - 1.0;
    m.xy *= u_nScale;
    N = normalize(cotangentFrame(N, v_w, v_uv) * m);
  }
  vec3 V = normalize(u_cam - v_w);
  float NoV = max(dot(N, V), 1e-3);
  float rough = u_rough, metal = u_metal;
  if (u_hasMR != 0) { vec3 mr = texture(u_texMR, v_uv).rgb; rough *= mr.g; metal *= mr.b; }
  vec3 albedo = col.rgb;
  if (u_glass == 0 && u_bloodMode != 0 && u_blood.x > 0.002) {   // кровь на одежде: цвет и блеск меняются, альфа одежды не трогается
    float m;
    if (u_bloodMode == 2) {
      float tv = texture(u_texB, v_uv * (u_blood.y / 3.0)).r;
      float thr = 1.0 - clamp(u_blood.x * 1.7 - length(v_uv - u_bloodOrg.xy) * 0.9, 0.0, 1.0);
      m = smoothstep(thr - 0.06, thr + 0.06, tv) * smoothstep(0.0, 0.04, u_blood.x);
    } else m = bloodMaskProc(v_uv);
    m *= baseT.a;
    vec3 bc = u_bloodCol * (0.7 + 0.6 * fbm(v_uv * u_blood.y * 6.0));
    bc = mix(bc, bc * vec3(0.55, 0.35, 0.3), u_blood.w);
    bc *= mix(1.0, 0.6, smoothstep(0.55, 1.0, m));
    albedo = mix(albedo, bc, m * 0.96);
    float fresh = 1.0 - u_blood.w;
    rough = mix(rough, mix(0.6, mix(0.5, 0.1, u_bloodOrg.z), fresh), m);
    metal *= 1.0 - m;
  }
  if (u_glass == 0) {   // погода: снег ложится на верхние грани, мокрое темнее и глянцевее
    float upF = smoothstep(0.55, 0.92, Ng.y);
    float sn = u_snow * upF;
    albedo = mix(albedo, vec3(0.93, 0.95, 1.0), sn);
    rough = mix(rough, 0.85, sn);
    metal *= 1.0 - sn;
    float wet = u_wet * (u_isFloor != 0 ? 1.0 : 0.65);
    albedo *= 1.0 - 0.3 * wet;
    rough = mix(rough, max(0.06, rough * 0.3), wet);
  }
  rough = clamp(rough, 0.045, 1.0);
  float a = rough * rough, a2 = a * a;
  {   // анти-алиасинг бликов: мелкие неровности нормали (карта нормалей, кривизна) расширяют блик вместо мерцающих искр
    vec3 dnx = dFdx(N), dny = dFdy(N);
    float variance = 0.25 * (dot(dnx, dnx) + dot(dny, dny));
    a2 = clamp(a2 + min(2.0 * variance, 0.18), 0.0, 1.0);
    rough = sqrt(sqrt(a2));
  }
  vec3 F0 = mix(vec3(0.04), albedo, metal);
  vec3 diff = albedo * (1.0 - metal);
  float ao = u_hasO != 0 ? texture(u_texO, v_uv).r : 1.0;
  vec2 ab = envBRDF(rough, NoV);
  vec3 ms = 1.0 + F0 * (1.0 / max(ab.x + ab.y, 0.05) - 1.0);   // многократное рассеяние: шероховатые металлы не темнеют
  float a2sun = a2 + 0.00006;                                   // у солнца есть угловой размер - блик не бывает точкой
  vec3 emis = u_emis;
  if (u_hasE != 0) emis *= texture(u_texE, v_uv).rgb;

  vec3 Lo = vec3(0.0);
  vec3 L = normalize(u_L);
  float NoLs = max(dot(N, L), 0.0);
  if (NoLs > 0.0 && dot(u_sunCol, vec3(1.0)) > 0.0) {
    float sh = shadowAt(v_w, Ng, max(dot(Ng, L), 0.0));
    Lo += brdf(N, V, L, diff, F0, a2sun, NoV, ms) * u_sunCol * NoLs * sh;
  }
  vec3 Rl = reflect(-V, N);
  vec3 rimAcc = vec3(0.0);
  for (int i = 0; i < 8; i++) {
    if (i >= u_nPl) break;
    vec3 d = u_pl[i].xyz - v_w; float r = u_pl[i].w;
    float d2 = dot(d, d);
    float w = clamp(1.0 - (d2 * d2) / (r * r * r * r), 0.0, 1.0);
    vec3 Lp = d * inversesqrt(max(d2, 1e-6));
    float cone = 1.0;
    if (u_sp[i].w > -1.5) { float cd = dot(-Lp, u_sp[i].xyz); cone = smoothstep(u_sp[i].w, u_spIn[i], cd); cone *= cone; }
    vec3 e = u_plc[i] * (w * w / (pow(max(d2, 1e-6), 0.5 * u_plk[i]) + 0.05)) * cone;
    if (dot(N, Lp) > -0.02) Lo += lampBrdf(N, V, Lp, d, Rl, diff, F0, a, a2, NoV, ms) * e;
    rimAcc += e * smoothstep(-0.45, 0.6, dot(N, Lp));   // чем ближе и ярче лампа, тем сильнее её цвет на краю
  }
  vec3 irr = irradiance(N);
  vec3 R = reflect(-V, N);
  vec3 env = mix(skyAt(R), irradiance(R), smoothstep(0.08, 0.85, rough));
  vec3 specE = F0 * ab.x + ab.y;
  // затенение бликов окружения: зажатое место не отражает небо (Lagarde) + отражение, уходящее под поверхность, гаснет
  float specOcc = clamp(pow(NoV + ao, exp2(-16.0 * rough - 1.0)) - 1.0 + ao, 0.0, 1.0);
  float hor = clamp(1.0 + 1.2 * min(dot(R, Ng), 0.0), 0.0, 1.0); hor *= hor;
  vec3 amb = diff * irr * (1.0 - specE) * ao + env * specE * ms * specOcc * hor;
  vec3 lit = Lo + amb + emis;
  if (u_rim > 0.001 && u_isFloor == 0 && u_glass == 0) {   // контровой свет по Френелю: края окрашиваются в цвет ближайших ламп
    float fr = pow(1.0 - max(dot(N, V), 0.0), 3.0);
    if (dot(u_sunCol, vec3(1.0)) > 0.0)   // солнце подсвечивает край только сзади
      rimAcc += u_sunCol * 0.6 * clamp(0.15 - dot(L, V) * 1.2, 0.0, 1.0) * smoothstep(-0.45, 0.6, dot(N, L));
    rimAcc /= 1.0 + 0.12 * max(rimAcc.r, max(rimAcc.g, rimAcc.b));
    lit += rimAcc * fr * u_rim * ao;
  }
  if (u_isFloor != 0) {
    float dist = length(v_w - u_cam);
    vec3 dir = normalize(v_w - u_cam);
    lit = mix(lit, skyAt(vec3(dir.x, 0.0, dir.z)), smoothstep(14.0, 36.0, dist));
  }
  float fogF = 1.0 - exp(-u_fogDen * length(v_w - u_cam));
  if (u_glass != 0) {
    // стекло: отражение неба и бликов поверх, прозрачность растёт на скользящем угле (Френель)
    float fr = pow(1.0 - NoV, 4.0);
    float F = mix(0.04, 1.0, fr);
    vec3 spec = Lo * 0.0;
    vec3 Lg = normalize(u_L);
    vec3 Hg = normalize(V + Lg);
    float nh = max(dot(N, Hg), 0.0);
    float sp = pow(nh, 180.0) * 2.5 + pow(nh, 28.0) * 0.12;
    vec3 sunc = dot(u_sunCol, vec3(1.0)) > 0.0 ? u_sunCol : vec3(0.0);
    spec += sunc * sp * max(dot(N, Lg), 0.0);
    vec3 envG = skyAt(R);
    spec += envG * (0.05 + F * 0.95);
    for (int i = 0; i < 8; i++) {
      if (i >= u_nPl) break;
      vec3 d = u_pl[i].xyz - v_w; float r = u_pl[i].w; float d2 = dot(d, d);
      float w = clamp(1.0 - (d2 * d2) / (r * r * r * r), 0.0, 1.0);
      vec3 Lp = d * inversesqrt(max(d2, 1e-6));
      float cone = 1.0;
      if (u_sp[i].w > -1.5) { float cd = dot(-Lp, u_sp[i].xyz); cone = smoothstep(u_sp[i].w, u_spIn[i], cd); cone *= cone; }
      float nhp = max(dot(N, normalize(V + Lp)), 0.0);
      spec += u_plc[i] * (w * w / (d2 + 0.05)) * (pow(nhp, 120.0) * 1.2 + 0.03 * max(dot(N, Lp), 0.0)) * cone;
    }
    float a = clamp(col.a + F * (1.0 - col.a), 0.0, 1.0);
    vec3 tintc = col.rgb * irr * col.a * 0.8;
    float cf = distFog(length(v_w - u_cam));
    vec3 gc = (spec + tintc) * (1.0 - fogF) + u_fogCol * fogF * a;
    o = vec4(mix(gc, u_dfog.rgb * a, cf) * u_outScale, a);
    return;
  }
  lit = mix(lit, u_fogCol, fogF);
  lit = mix(lit, u_dfog.rgb, distFog(length(v_w - u_cam)));
  o = vec4(lit * u_outScale, u_alphaMode == 2 ? col.a : 1.0);
}
)";

static const char* kDepthVS = R"(#version 300 es
layout(location=0) in vec3 a_pos;
layout(location=2) in vec4 a_col;
layout(location=3) in uvec4 a_j;
layout(location=4) in vec4 a_w;
layout(location=5) in vec2 a_uv;
uniform mat4 u_vp; uniform mat4 u_model; uniform mat4 u_joints[64]; uniform int u_skinned;
out vec2 v_uv; out vec4 v_c;
void main(){
  vec4 p = vec4(a_pos, 1.0);
  if (u_skinned != 0) {
    mat4 s = a_w.x*u_joints[a_j.x] + a_w.y*u_joints[a_j.y] + a_w.z*u_joints[a_j.z] + a_w.w*u_joints[a_j.w];
    p = s * p;
  }
  v_uv = a_uv; v_c = a_col;
  gl_Position = u_vp * (u_model * p);
}
)";
static const char* kDepthFS = R"(#version 300 es
precision mediump float;
in vec2 v_uv; in vec4 v_c;
uniform sampler2D u_tex; uniform int u_hasTex; uniform int u_alphaMode; uniform float u_cutoff;
void main(){
  if (u_alphaMode == 1) { float a = v_c.a * (u_hasTex != 0 ? texture(u_tex, v_uv).a : 1.0); if (a < u_cutoff) discard; }
}
)";


static const char* kMaskVS = R"(#version 300 es
layout(location=0) in vec3 a_pos;
layout(location=2) in vec4 a_col;
layout(location=3) in uvec4 a_j;
layout(location=4) in vec4 a_w;
layout(location=5) in vec2 a_uv;
uniform mat4 u_vp; uniform mat4 u_model; uniform mat4 u_joints[64]; uniform int u_skinned;
uniform vec4 u_jsel[16]; uniform int u_useSel;   // u_jsel[j] = 1: кость j входит в выбранную часть тела
out vec2 v_uv; out vec4 v_c; out float v_sel;
void main(){
  vec4 p = vec4(a_pos, 1.0);
  v_sel = 1.0;
  if (u_skinned != 0) {
    mat4 s = a_w.x*u_joints[a_j.x] + a_w.y*u_joints[a_j.y] + a_w.z*u_joints[a_j.z] + a_w.w*u_joints[a_j.w];
    p = s * p;
    if (u_useSel != 0) v_sel = a_w.x*u_jsel[a_j.x>>2u][a_j.x&3u] + a_w.y*u_jsel[a_j.y>>2u][a_j.y&3u] + a_w.z*u_jsel[a_j.z>>2u][a_j.z&3u] + a_w.w*u_jsel[a_j.w>>2u][a_j.w&3u];
  }
  v_uv = a_uv; v_c = a_col;
  gl_Position = u_vp * (u_model * p);
}
)";
static const char* kMaskFS = R"(#version 300 es
precision mediump float;
in vec2 v_uv; in vec4 v_c; in float v_sel;
uniform highp int u_useSel;
uniform sampler2D u_tex; uniform int u_hasTex; uniform int u_alphaMode; uniform float u_cutoff;
out vec4 o;
void main(){
  if (u_useSel != 0 && v_sel < 0.5) discard;   // только полигоны выбранной кости и её потомков
  if (u_alphaMode == 1) { float a = v_c.a * (u_hasTex != 0 ? texture(u_tex, v_uv).a : 1.0); if (a < u_cutoff) discard; }
  o = vec4(1.0);
}
)";
// Контур выбранной модели по силуэту: только внешняя кромка, без внутренних линий.
static const char* kOutlineFS = R"(#version 300 es
precision highp float; precision highp sampler2D;
in vec2 v_uv; out vec4 o;
uniform sampler2D u_mask; uniform vec2 u_texel; uniform float u_rad; uniform vec3 u_col;
void main(){
  float c = texture(u_mask, v_uv).r;
  if (c > 0.97) discard;                       // внутри силуэта линий нет
  float m = 0.0;
  for (int k = 1; k <= 3; k++) {
    float r = u_rad * float(k) / 3.0;
    for (int i = 0; i < 12; i++) {
      float a = 6.2831853 * (float(i) + 0.5 * float(k & 1)) / 12.0;
      m = max(m, texture(u_mask, v_uv + vec2(cos(a), sin(a)) * u_texel * r).r);
    }
  }
  float al = clamp(m * 1.15 - c * 0.5, 0.0, 1.0);
  if (al < 0.01) discard;
  o = vec4(u_col, al);
}
)";

static const char* kWeatherVS = R"(#version 300 es
precision highp float;
uniform mat4 u_vp; uniform vec3 u_cam, u_right, u_up; uniform float u_time, u_wind; uniform int u_kind;
out vec2 v_uv; out float v_a; out float v_t;
vec3 hash3(float n){ return fract(sin(vec3(n * 12.9898, n * 78.233 + 1.7, n * 37.719 + 4.1)) * 43758.5453); }
void main(){
  int id = gl_VertexID / 6, c = gl_VertexID - id * 6;
  int idx = c == 0 ? 0 : (c == 1 ? 1 : (c == 2 ? 2 : (c == 3 ? 2 : (c == 4 ? 1 : 3))));
  float sx = float(idx & 1) * 2.0 - 1.0, ey = float(idx >> 1);
  vec3 h = hash3(float(id) + 0.5);
  vec3 box = vec3(26.0, 14.0, 26.0);
  vec3 vel; float len; float w;
  if (u_kind == 2) {          // снег: медленно падает и покачивается
    vel = vec3(u_wind * 0.35 + sin(u_time * 0.9 + h.x * 40.0) * 0.45, -(0.9 + h.z * 0.9), cos(u_time * 0.8 + h.y * 40.0) * 0.4);
    len = 0.0; w = 0.014 + 0.028 * h.z;
  } else if (u_kind == 5) {   // песок: летит почти горизонтально
    vel = vec3(u_wind * 2.2 + 3.0, -0.35 - h.z * 0.4, sin(u_time * 2.0 + h.x * 30.0) * 0.8);
    len = 0.055; w = 0.006 + 0.006 * h.z;
  } else {                    // дождь, гроза
    float sp = (u_kind == 4 ? 13.0 : 9.5) + h.z * 2.5;
    vel = vec3(u_wind * 0.55, -sp, u_wind * 0.08);
    len = 0.05; w = 0.0055 + 0.003 * h.z;
  }
  vec3 p0 = h * box;
  vec3 camq = u_cam + vec3(0.0, 2.0, 0.0);
  vec3 m = mod(p0 + vel * u_time - camq, box);
  vec3 wp = camq + m - box * 0.5;
  vec3 pos; v_t = ey;
  if (u_kind == 2) {
    pos = wp + (u_right * sx + u_up * (ey * 2.0 - 1.0)) * w;
    v_uv = vec2(sx, ey * 2.0 - 1.0);
  } else {
    vec3 dir = normalize(vel);
    vec3 view = normalize(u_cam - wp);
    vec3 perp = normalize(cross(dir, view));
    pos = wp - vel * len * ey + perp * sx * w;
    v_uv = vec2(sx, ey);
  }
  float dcam = length(wp - u_cam);
  v_a = smoothstep(0.35, 1.6, dcam) * (1.0 - smoothstep(14.0, 22.0, dcam));
  gl_Position = u_vp * vec4(pos, 1.0);
}
)";
static const char* kWeatherFS = R"(#version 300 es
precision highp float; precision highp int;
in vec2 v_uv; in float v_a; in float v_t;
uniform vec3 u_col; uniform float u_alpha, u_outScale; uniform int u_kind;
out vec4 o;
void main(){
  float a;
  if (u_kind == 2) { float r = length(v_uv); a = smoothstep(1.0, 0.35, r) * 0.9; }
  else { a = (1.0 - abs(v_uv.x)) * (0.35 + 0.65 * (1.0 - v_t)) * u_alpha; }
  a *= v_a;
  o = vec4(u_col * u_outScale, a);
}
)";

static const char* kSkyFS = R"(#version 300 es
precision highp float; precision highp sampler2D;
in vec2 v_uv; out vec4 o;
uniform mat4 u_invVP; uniform vec3 u_cam, u_L, u_sunCol, u_skyTop, u_skyHor, u_skyGnd; uniform float u_skyBright, u_outScale, u_stars, u_moon, u_fogDen; uniform vec3 u_fogCol; uniform vec4 u_dfog;
float h3(vec3 p){ return fract(sin(dot(p, vec3(12.9898, 78.233, 37.719))) * 43758.5453); }
void main(){
  vec2 ndc = v_uv * 2.0 - 1.0;
  vec4 w = u_invVP * vec4(ndc, 1.0, 1.0);
  vec3 d = normalize(w.xyz / w.w - u_cam);
  float h = d.y;
  vec3 up = mix(u_skyHor, u_skyTop, pow(clamp(h, 0.0, 1.0), 0.6));
  vec3 dn = mix(u_skyHor, u_skyGnd, smoothstep(0.0, 0.25, -h));
  vec3 c = (h >= 0.0 ? up : dn) * u_skyBright;
  float sd = max(dot(d, normalize(u_L)), 0.0);
  if (u_moon > 0.5) {
    c += vec3(0.85, 0.92, 1.1) * (smoothstep(0.99935, 0.99965, sd) * 1.1 + pow(sd, 400.0) * 0.06 + pow(sd, 40.0) * 0.015);
  } else {
    c += u_sunCol * (pow(sd, 1500.0) * 8.0 + pow(sd, 40.0) * 0.06);
  }
  if (u_stars > 0.001 && h > -0.02) {
    vec3 g = d * 150.0; vec3 id = floor(g); vec3 f = fract(g) - 0.5;
    float hv = h3(id);
    float st = step(0.985, hv) * smoothstep(0.42, 0.0, length(f)) * (0.35 + 0.65 * h3(id + 7.0));
    vec3 sc = mix(vec3(1.0, 0.85, 0.7), vec3(0.7, 0.8, 1.0), h3(id + 3.0));
    c += sc * st * u_stars * 3.0 * smoothstep(-0.02, 0.15, h);
  }
  float fogAmt = clamp(u_fogDen * 40.0, 0.0, 1.0);
  c = mix(c, u_fogCol, fogAmt * (1.0 - smoothstep(0.0, 0.35 + 0.65 * fogAmt, h)));
  c = mix(c, u_dfog.rgb, u_dfog.a * (1.0 - 0.3 * smoothstep(0.25, 1.0, h)));   // атмосферный туман уводит фон в темноту
  o = vec4(c * u_outScale, 1.0);
}
)";
static const char* kSkyVS = R"(#version 300 es
out vec2 v_uv;
void main(){ vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)); v_uv = p; gl_Position = vec4(p * 2.0 - 1.0, 1.0, 1.0); }
)";


static const char* kBeamVS = R"(#version 300 es
uniform mat4 u_vp; uniform vec3 u_pos, u_dir, u_rx, u_ry; uniform float u_len, u_tan;
out float v_t; out vec3 v_n; out vec3 v_w;
void main(){
  const int N = 28;
  int tri = gl_VertexID / 3, vi = gl_VertexID - tri * 3;
  float a0 = 6.2831853 * float(tri) / float(N), a1 = 6.2831853 * float(tri + 1) / float(N);
  float am = 0.5 * (a0 + a1);
  vec3 p; vec3 r;
  if (vi == 0) { r = u_rx * cos(am) + u_ry * sin(am); p = u_pos; v_t = 0.0; }
  else { float a = vi == 1 ? a0 : a1; r = u_rx * cos(a) + u_ry * sin(a); p = u_pos + u_dir * u_len + r * (u_len * u_tan); v_t = 1.0; }
  v_n = normalize(r - u_dir * u_tan);
  v_w = p;
  gl_Position = u_vp * vec4(p, 1.0);
}
)";
static const char* kBeamFS = R"(#version 300 es
precision highp float;
in float v_t; in vec3 v_n; in vec3 v_w;
uniform vec3 u_cam, u_col, u_dir; uniform float u_k, u_outScale;
out vec4 o;
void main(){
  vec3 V = normalize(u_cam - v_w);
  float f = abs(dot(normalize(v_n), V));
  float axl = abs(dot(V, u_dir));
  float a = u_k * (0.3 + 0.7 * pow(max(f, 0.0), 1.6) + 1.2 * pow(axl, 6.0)) * pow(max(1.0 - v_t, 0.0), 1.4) * smoothstep(0.0, 0.03, v_t);
  a = min(a, 0.35);
  o = vec4(u_col * a * u_outScale, 1.0);
}
)";

static const char* kSsaoFS = R"(#version 300 es
precision highp float; precision highp sampler2D;
in vec2 v_uv; out vec4 o;
uniform sampler2D u_depth; uniform mat4 u_invProj; uniform mat4 u_proj; uniform vec2 u_texel; uniform float u_radius, u_pass, u_strength, u_contact; uniform vec3 u_sunV;
vec3 viewPos(vec2 uv){
  vec2 ts = vec2(textureSize(u_depth, 0));
  uv = (floor(uv * ts) + 0.5) / ts;   // точно центр текселя, иначе дальний пол «затеняет сам себя» полосами
  float d = texture(u_depth, uv).r;
  vec4 p = u_invProj * vec4(uv * 2.0 - 1.0, d * 2.0 - 1.0, 1.0);
  return p.xyz / p.w;
}
float hash(vec2 p){ return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }
void main(){
  float d0 = texture(u_depth, v_uv).r;
  if (d0 >= 0.99999) { o = vec4(1.0); return; }
  vec3 P = viewPos(v_uv);
  vec3 Pr = viewPos(v_uv + vec2(u_texel.x, 0.0)), Pl = viewPos(v_uv - vec2(u_texel.x, 0.0));
  vec3 Pu = viewPos(v_uv + vec2(0.0, u_texel.y)), Pd = viewPos(v_uv - vec2(0.0, u_texel.y));
  vec3 dx = abs(Pr.z - P.z) < abs(P.z - Pl.z) ? Pr - P : P - Pl;
  vec3 dy = abs(Pu.z - P.z) < abs(P.z - Pd.z) ? Pu - P : P - Pd;
  vec3 N = normalize(cross(dx, dy));
  if (dot(N, P) > 0.0) N = -N;
  vec3 T = normalize(cross(N, abs(N.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
  vec3 B = cross(N, T);
  float ang = hash(gl_FragCoord.xy + u_pass * 13.1) * 6.2831853;
  float occ = 0.0;
  for (int i = 0; i < 12; i++) {
    float fi = float(i) + 0.5;
    float r = sqrt(fi / 12.0), th = fi * 2.39996 + ang;
    vec3 s = vec3(cos(th) * r, sin(th) * r, sqrt(max(0.0, 1.0 - r * r)));
    float sc = mix(0.25, 1.0, fract(fi * 0.618 + u_pass * 0.37));
    vec3 sp = P + (T * s.x + B * s.y + N * s.z) * u_radius * sc;
    vec4 pp = u_proj * vec4(sp, 1.0);
    vec2 suv = pp.xy / pp.w * 0.5 + 0.5;
    vec3 S = viewPos(suv);
    float sd = S.z;
    float range = smoothstep(0.0, 1.0, u_radius / max(abs(P.z - sd), 1e-4));
    bool above = dot(S - P, N) > 0.02 * u_radius + 0.001 * (-P.z);   // затеняет только то, что выше самой поверхности
    occ += (above && sd >= sp.z + (0.03 * u_radius + 0.002 * (-P.z)) ? 1.0 : 0.0) * range;
  }
  float fade = 1.0 - smoothstep(10.0, 28.0, -P.z);
  // контактная тень: короткий луч к солнцу по буферу глубины
  float contact = 0.0;
  if (u_contact > 0.0 && dot(N, u_sunV) > 0.05) {
    float jit = hash(gl_FragCoord.xy * 1.7 + u_pass * 3.1);
    for (int i = 0; i < 10; i++) {
      float t = (float(i) + 0.5 + jit * 0.7) / 10.0;
      vec3 sp = P + u_sunV * (0.6 * t * t + 0.02) + N * 0.008;
      vec4 pp = u_proj * vec4(sp, 1.0);
      vec2 suv = pp.xy / pp.w * 0.5 + 0.5;
      if (suv.x < 0.0 || suv.x > 1.0 || suv.y < 0.0 || suv.y > 1.0) break;
      float diff = viewPos(suv).z - sp.z;
      if (diff > 0.012 + 0.004 * (-P.z) && diff < 0.35) { contact = 1.0; break; }
    }
  }
  float ao = 1.0 - occ / 12.0 * u_strength * fade;
  ao *= 1.0 - contact * u_contact * 0.6 * fade;
  o = vec4(ao);
}
)";

static const char* kBlurFS = R"(#version 300 es
precision highp float; precision highp sampler2D;
in vec2 v_uv; out vec4 o;
uniform sampler2D u_ao; uniform sampler2D u_depth; uniform mat4 u_invProj; uniform vec2 u_texel;
float lin(vec2 uv){
  float d = texture(u_depth, uv).r;
  vec4 p = u_invProj * vec4(uv * 2.0 - 1.0, d * 2.0 - 1.0, 1.0);
  return -p.z / p.w;
}
void main(){
  float zc = lin(v_uv);
  float sum = 0.0, wsum = 0.0;
  for (int y = -2; y <= 2; y++) for (int x = -2; x <= 2; x++) {
    vec2 uv = v_uv + vec2(float(x), float(y)) * u_texel;
    float z = lin(uv);
    float w = exp(-abs(z - zc) / (0.04 * zc + 0.02));
    sum += texture(u_ao, uv).r * w; wsum += w;
  }
  o = vec4(sum / max(wsum, 1e-4));
}
)";

static const char* kDownFS = R"(#version 300 es
precision highp float; precision highp sampler2D;
in vec2 v_uv; out vec4 o;
uniform sampler2D u_src; uniform vec2 u_texel; uniform float u_thresh, u_inScale; uniform int u_first;
vec3 s(vec2 d){ return texture(u_src, v_uv + d * u_texel).rgb * u_inScale; }
void main(){
  vec3 c = s(vec2(0.0)) * 0.5 + (s(vec2(-1.0,-1.0)) + s(vec2(1.0,-1.0)) + s(vec2(-1.0,1.0)) + s(vec2(1.0,1.0))) * 0.125;
  if (!(c.r < 1e6 && c.g < 1e6 && c.b < 1e6)) c = vec3(0.0);   // NaN/Inf не должны расползаться по мипам
  if (u_first != 0) {
    float l = max(c.r, max(c.g, c.b));
    c *= clamp(l - u_thresh, 0.0, 2.5) / max(l, 1e-4);
  }
  o = vec4(c, 1.0);
}
)";

static const char* kUpFS = R"(#version 300 es
precision highp float; precision highp sampler2D;
in vec2 v_uv; out vec4 o;
uniform sampler2D u_src; uniform vec2 u_texel;
vec3 s(vec2 d){ return texture(u_src, v_uv + d * u_texel).rgb; }
void main(){
  vec3 c = s(vec2(0.0)) * 4.0 + (s(vec2(-1.0,0.0)) + s(vec2(1.0,0.0)) + s(vec2(0.0,-1.0)) + s(vec2(0.0,1.0))) * 2.0
         + s(vec2(-1.0,-1.0)) + s(vec2(1.0,-1.0)) + s(vec2(-1.0,1.0)) + s(vec2(1.0,1.0));
  o = vec4(c / 16.0, 1.0);
}
)";

static const char* kToneFS = R"(#version 300 es
precision highp float; precision highp sampler2D;
in vec2 v_uv; out vec4 o;
uniform sampler2D u_hdr; uniform sampler2D u_ao; uniform sampler2D u_bloom;
uniform int u_useAo, u_useBloom;
uniform float u_exposure, u_bloomStr, u_contrast, u_sat, u_vig, u_inScale;
uniform float u_flash, u_dirt, u_fade;
vec3 aces(vec3 x){ return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0); }
float hash(vec2 p){ return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }
void main(){
  vec3 c = texture(u_hdr, v_uv).rgb * u_inScale;
  if (!(c.r < 1e6 && c.g < 1e6 && c.b < 1e6)) c = vec3(0.0);
  if (u_useAo != 0) c *= texture(u_ao, v_uv).r;
  if (u_useBloom != 0) c += texture(u_bloom, v_uv).rgb * u_bloomStr;
  c *= u_exposure;
  c = aces(c * 0.62);
  float l = dot(c, vec3(0.2126, 0.7152, 0.0722));
  c = mix(vec3(l), c, u_sat);
  c = mix(c * 12.92, 1.055 * pow(max(c, 0.0), vec3(1.0 / 2.4)) - 0.055, step(0.0031308, c));
  c = (c - 0.5) * u_contrast + 0.5;
  vec2 q = v_uv - 0.5;
  c *= 1.0 - u_vig * smoothstep(0.25, 0.95, length(q) * 1.15);
  if (u_dirt > 0.001) {   // FX «Пятна на объективе»: мягкие тёмные и матовые пятна, сильнее по краям кадра
    float d = 0.0;
    for (int i = 0; i < 9; i++) {
      float fi = float(i);
      vec2 cc = vec2(fract(sin(fi * 12.9898 + 1.7) * 43758.5453), fract(sin(fi * 78.233 + 4.1) * 24634.6345)) - 0.5;
      cc *= 1.3;
      float rr = 0.06 + 0.09 * fract(sin(fi * 39.3468) * 9137.13);
      d += (1.0 - smoothstep(rr * 0.35, rr, length(q - cc)));
    }
    float edge = 0.55 + 0.9 * smoothstep(0.2, 0.7, length(q));
    d = clamp(d, 0.0, 1.0) * edge;
    c = mix(c, c * 0.55 + vec3(0.06, 0.05, 0.04) * 0.5, clamp(d * u_dirt, 0.0, 0.85));
  }
  c = mix(c, vec3(1.0), clamp(u_flash, 0.0, 1.0));   // FX «Вспышка света»
  c *= 1.0 - clamp(u_fade, 0.0, 1.0);                // FX «Затемнение»
  c += (hash(gl_FragCoord.xy) - 0.5) / 255.0;
  o = vec4(clamp(c, 0.0, 1.0), 1.0);
}
)";

static const char* kFxaaFS = R"(#version 300 es
precision highp float; precision highp sampler2D;
in vec2 v_uv; out vec4 o;
uniform sampler2D u_src; uniform vec2 u_texel;
float luma(vec3 c){ return dot(c, vec3(0.299, 0.587, 0.114)); }
vec3 t(vec2 uv){ return texture(u_src, uv).rgb; }
void main(){
  vec3 rgbNW = t(v_uv + vec2(-1.0,-1.0) * u_texel), rgbNE = t(v_uv + vec2(1.0,-1.0) * u_texel);
  vec3 rgbSW = t(v_uv + vec2(-1.0,1.0) * u_texel), rgbSE = t(v_uv + vec2(1.0,1.0) * u_texel);
  vec3 rgbM = t(v_uv);
  float lNW = luma(rgbNW), lNE = luma(rgbNE), lSW = luma(rgbSW), lSE = luma(rgbSE), lM = luma(rgbM);
  float lMin = min(lM, min(min(lNW, lNE), min(lSW, lSE))), lMax = max(lM, max(max(lNW, lNE), max(lSW, lSE)));
  vec2 dir = vec2(-((lNW + lNE) - (lSW + lSE)), ((lNW + lSW) - (lNE + lSE)));
  float dirReduce = max((lNW + lNE + lSW + lSE) * 0.25 * 0.125, 1.0 / 128.0);
  float rcp = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);
  dir = clamp(dir * rcp, vec2(-8.0), vec2(8.0)) * u_texel;
  vec3 rgbA = 0.5 * (t(v_uv + dir * (1.0 / 3.0 - 0.5)) + t(v_uv + dir * (2.0 / 3.0 - 0.5)));
  vec3 rgbB = rgbA * 0.5 + 0.25 * (t(v_uv + dir * -0.5) + t(v_uv + dir * 0.5));
  float lB = luma(rgbB);
  o = vec4((lB < lMin || lB > lMax) ? rgbA : rgbB, 1.0);
}
)";

static const char* kAccFS = R"(#version 300 es
precision highp float; precision highp sampler2D;
in vec2 v_uv; out vec4 o;
uniform sampler2D u_hdr; uniform sampler2D u_ao; uniform float u_weight, u_inScale; uniform int u_useAo;
void main(){
  vec3 c = texture(u_hdr, v_uv).rgb * u_inScale;
  if (!(c.r < 1e6 && c.g < 1e6 && c.b < 1e6)) c = vec3(0.0);   // защита от NaN/Inf в одном проходе
  if (u_useAo != 0) c *= texture(u_ao, v_uv).r;
  o = vec4(c * u_weight, 1.0);
}
)";

static const char* kLineVS = R"(#version 300 es
layout(location=0) in vec3 a_p0;
layout(location=1) in vec3 a_p1;
layout(location=2) in vec2 a_corner;   // x: 0/1 вдоль отрезка, y: -1/+1 в сторону
layout(location=3) in vec4 a_col;
layout(location=4) in float a_w;
uniform mat4 u_vp; uniform vec2 u_res;
out vec4 v_c;
void main(){
  vec4 c0 = u_vp * vec4(a_p0, 1.0), c1 = u_vp * vec4(a_p1, 1.0);
  const float nearW = 0.02;
  v_c = a_col;
  if (c0.w < nearW && c1.w < nearW) { gl_Position = vec4(2.0, 2.0, 2.0, 1.0); return; }
  if (c0.w < nearW) { float t = (nearW - c0.w) / (c1.w - c0.w); c0 = mix(c0, c1, t); }
  if (c1.w < nearW) { float t = (nearW - c1.w) / (c0.w - c1.w); c1 = mix(c1, c0, t); }
  vec2 s0 = c0.xy / c0.w * u_res * 0.5, s1 = c1.xy / c1.w * u_res * 0.5;
  vec2 d = s1 - s0; float len = length(d);
  d = len > 1e-4 ? d / len : vec2(1.0, 0.0);
  vec2 n = vec2(-d.y, d.x);
  vec2 s = mix(s0, s1, a_corner.x) + n * a_corner.y * a_w * 0.5 + d * (a_corner.x * 2.0 - 1.0) * a_w * 0.25;
  vec4 c = mix(c0, c1, a_corner.x);
  float z = c.z / c.w;
  gl_Position = vec4(s / (u_res * 0.5), z, 1.0);
}
)";
static const char* kLineFS = R"(#version 300 es
precision mediump float;
in vec4 v_c; uniform float u_outScale; out vec4 o;
void main(){ o = vec4(v_c.rgb * u_outScale * v_c.a, v_c.a); }
)";

// ============================================================ LineBatch
bool LineBatch::init() {
    GLuint vs = glCreateShader(GL_VERTEX_SHADER), fs = glCreateShader(GL_FRAGMENT_SHADER);
    const char* v = kLineVS; const char* f = kLineFS;
    glShaderSource(vs, 1, &v, nullptr); glCompileShader(vs);
    glShaderSource(fs, 1, &f, nullptr); glCompileShader(fs);
    GLint ok = 0, ok2 = 0;
    glGetShaderiv(vs, GL_COMPILE_STATUS, &ok); glGetShaderiv(fs, GL_COMPILE_STATUS, &ok2);
    if (!ok || !ok2) {
        char b[1024]; GLsizei n = 0;
        glGetShaderInfoLog(ok ? fs : vs, 1024, &n, b);
        ENG_LOG("line shader error: %s", b);
        return false;
    }
    prog_ = glCreateProgram();
    glAttachShader(prog_, vs); glAttachShader(prog_, fs); glLinkProgram(prog_);
    glDeleteShader(vs); glDeleteShader(fs);
    glGetProgramiv(prog_, GL_LINK_STATUS, &ok);
    if (!ok) return false;
    uVP_ = glGetUniformLocation(prog_, "u_vp"); uRes_ = glGetUniformLocation(prog_, "u_res"); uOut_ = glGetUniformLocation(prog_, "u_outScale");
    glGenVertexArrays(1, &vao_); glGenBuffers(1, &vbo_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    const GLsizei stride = 13 * 4;
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (const void*)0);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, (const void*)12);
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, (const void*)24);
    glEnableVertexAttribArray(3); glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride, (const void*)32);
    glEnableVertexAttribArray(4); glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, stride, (const void*)48);
    glBindVertexArray(0);
    return true;
}

void LineBatch::release() {
    if (prog_) glDeleteProgram(prog_);
    if (vao_) glDeleteVertexArrays(1, &vao_);
    if (vbo_) glDeleteBuffers(1, &vbo_);
    prog_ = vao_ = vbo_ = 0;
    cap_ = 0;
}

void LineBatch::add(Vec3 a, Vec3 b, const float* c, float w) {
    static const float cx[6] = {0, 1, 1, 0, 1, 0}, cy[6] = {-1, -1, 1, -1, 1, 1};
    for (int i = 0; i < 6; i++) {
        float vtx[13] = {a.x, a.y, a.z, b.x, b.y, b.z, cx[i], cy[i], c[0], c[1], c[2], c[3], w};
        v_.insert(v_.end(), vtx, vtx + 13);
    }
}

void LineBatch::flush(const Mat4& vp, int w, int h, float outScale, bool depthTest) {
    if (v_.empty() || !prog_) { v_.clear(); return; }
    glUseProgram(prog_);
    glUniformMatrix4fv(uVP_, 1, GL_FALSE, vp.m);
    glUniform2f(uRes_, (float)w, (float)h);
    glUniform1f(uOut_, outScale);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    size_t bytes = v_.size() * sizeof(float);
    if (bytes > cap_) { cap_ = bytes * 2; glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)cap_, nullptr, GL_STREAM_DRAW); }
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)bytes, v_.data(), GL_STREAM_DRAW);
    if (depthTest) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)(v_.size() / 13));
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    glBindVertexArray(0);
    v_.clear();
}

// ============================================================ Renderer: инициализация
const char* Renderer::fullVS() { return kFullVS; }

GLuint Renderer::compile(const char* vs, const char* fs, const char* tag) {
    auto sh = [&](GLenum t, const char* src) {
        GLuint s = glCreateShader(t);
        glShaderSource(s, 1, &src, nullptr);
        glCompileShader(s);
        GLint ok = 0;
        glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) { char b[2048]; GLsizei n = 0; glGetShaderInfoLog(s, 2048, &n, b); ENG_LOG("shader %s error: %s", tag, b); glDeleteShader(s); return (GLuint)0; }
        return s;
    };
    GLuint v = sh(GL_VERTEX_SHADER, vs), f = sh(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) return 0;
    GLuint p = glCreateProgram();
    glAttachShader(p, v); glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v); glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { char b[2048]; GLsizei n = 0; glGetProgramInfoLog(p, 2048, &n, b); ENG_LOG("link %s error: %s", tag, b); glDeleteProgram(p); return 0; }
    return p;
}

bool Renderer::buildPrograms() {
    pbr_ = compile(kPbrVS, kPbrFS, "pbr");
    depthP_ = compile(kDepthVS, kDepthFS, "depth");
    sky_ = compile(kSkyVS, kSkyFS, "sky");
    beam_ = compile(kBeamVS, kBeamFS, "beam");
    weatherP_ = compile(kWeatherVS, kWeatherFS, "weather");
    ssao_ = compile(kFullVS, kSsaoFS, "ssao");
    blur_ = compile(kFullVS, kBlurFS, "blur");
    down_ = compile(kFullVS, kDownFS, "down");
    up_ = compile(kFullVS, kUpFS, "up");
    tone_ = compile(kFullVS, kToneFS, "tone");
    fxaa_ = compile(kFullVS, kFxaaFS, "fxaa");
    acc_ = compile(kFullVS, kAccFS, "acc");
    maskP_ = compile(kMaskVS, kMaskFS, "mask");
    outlineP_ = compile(kFullVS, kOutlineFS, "outline");
    if (!maskP_ || !outlineP_) return false;
    if (!pbr_ || !depthP_ || !sky_ || !ssao_ || !blur_ || !down_ || !up_ || !tone_ || !fxaa_ || !acc_) return false;
    auto locs = [](GLuint p) {
        Locs L;
        auto u = [&](const char* n) { return glGetUniformLocation(p, n); };
        L.vp = u("u_vp"); L.model = u("u_model"); L.nrm = u("u_nrm"); L.joints = u("u_joints"); L.skinned = u("u_skinned");
        L.tex = u("u_tex"); L.texMR = u("u_texMR"); L.texN = u("u_texN"); L.texE = u("u_texE"); L.texO = u("u_texO"); L.shadow = u("u_shadow"); L.shadowRaw = u("u_shadowRaw"); L.casFar = u("u_casFar"); L.casUv = u("u_casUv"); L.nCas = u("u_nCas"); L.camFwd = u("u_camFwd"); L.shRange = u("u_shRange");
        L.texB = u("u_texB"); L.bloodMode = u("u_bloodMode"); L.blood = u("u_blood"); L.bloodCol = u("u_bloodCol"); L.bloodOrg = u("u_bloodOrg");
        L.hasTex = u("u_hasTex"); L.hasMR = u("u_hasMR"); L.hasN = u("u_hasN"); L.hasE = u("u_hasE"); L.hasO = u("u_hasO");
        L.alphaMode = u("u_alphaMode"); L.cutoff = u("u_cutoff"); L.metal = u("u_metal"); L.rough = u("u_rough"); L.nScale = u("u_nScale");
        L.emis = u("u_emis"); L.tint = u("u_tint"); L.useVC = u("u_useVC");
        L.cam = u("u_cam"); L.L = u("u_L"); L.sunCol = u("u_sunCol"); L.lightVP = u("u_lightVP[0]"); L.texel = u("u_texel");
        L.shadowSoft = u("u_shadowSoft"); L.shadowOn = u("u_shadowOn"); L.pass = u("u_pass");
        L.skyTop = u("u_skyTop"); L.skyHor = u("u_skyHor"); L.skyGnd = u("u_skyGnd"); L.skyBright = u("u_skyBright");
        L.sp = u("u_sp"); L.spIn = u("u_spIn"); L.glass = u("u_glass"); L.pl = u("u_pl"); L.plc = u("u_plc"); L.nPl = u("u_nPl"); L.outScale = u("u_outScale"); L.isFloor = u("u_isFloor"); L.wet = u("u_wet"); L.snow = u("u_snow"); L.fogDen = u("u_fogDen"); L.fogCol = u("u_fogCol");
        L.rim = u("u_rim"); L.specK = u("u_specK"); L.plk = u("u_plk"); L.dfog = u("u_dfog"); L.dfogR = u("u_dfogR");
        return L;
    };
    L_ = locs(pbr_);
    dL_ = locs(depthP_);
    mL_ = locs(maskP_);
    maskJsel_ = glGetUniformLocation(maskP_, "u_jsel");
    maskUseSel_ = glGetUniformLocation(maskP_, "u_useSel");
    return true;
}

bool Renderer::makeTarget(Target& t, int w, int h, GLenum fmt, bool depthTex, bool filter) {
    t.w = w; t.h = h;
    GLenum format = GL_RGBA, type = GL_UNSIGNED_BYTE;
    if (fmt == GL_RGBA16F) type = GL_HALF_FLOAT;
    else if (fmt == GL_RG16F) { format = GL_RG; type = GL_HALF_FLOAT; }
    else if (fmt == GL_R8) format = GL_RED;
    glGenTextures(1, &t.color);
    glBindTexture(GL_TEXTURE_2D, t.color);
    glTexImage2D(GL_TEXTURE_2D, 0, (GLint)fmt, w, h, 0, format, type, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &t.fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.color, 0);
    if (depthTex) {
        glGenTextures(1, &t.depth);
        glBindTexture(GL_TEXTURE_2D, t.depth);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, w, h, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, t.depth, 0);
    }
    bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return ok;
}

void Renderer::freeTarget(Target& t) {
    if (t.fbo) glDeleteFramebuffers(1, &t.fbo);
    if (t.color) glDeleteTextures(1, &t.color);
    if (t.depth) glDeleteTextures(1, &t.depth);
    t = Target();
}

bool Renderer::testFloatTargets() {
    Target t;
    bool ok = makeTarget(t, 4, 4, GL_RGBA16F, false, true);
    freeTarget(t);
    while (glGetError() != GL_NO_ERROR) {}
    return ok;
}

void Renderer::freeSet(TargetSet& s) {
    freeTarget(s.hdr); freeTarget(s.accum); freeTarget(s.ldr);
    freeTarget(s.ao[0]); freeTarget(s.ao[1]);
    for (auto& b : s.bloom) freeTarget(b);
    s.bloom.clear();
    s.hasAccum = false;
}

void Renderer::ensureSet(TargetSet& s, int w, int h, bool accum) {
    if (s.hdr.w == w && s.hdr.h == h && (!accum || s.hasAccum)) return;
    freeSet(s);
    GLenum hf = hdrFloat_ ? GL_RGBA16F : GL_RGBA8;
    makeTarget(s.hdr, w, h, hf, true, true);
    makeTarget(s.ldr, w, h, GL_RGBA8, false, true);
    int aw = std::max(1, w / 2), ah = std::max(1, h / 2);
    makeTarget(s.ao[0], aw, ah, GL_R8, false, true);
    makeTarget(s.ao[1], aw, ah, GL_R8, false, true);
    int bw = w / 2, bh = h / 2;
    for (int i = 0; i < 5 && bw >= 2 && bh >= 2; i++) {
        Target b;
        makeTarget(b, bw, bh, hf, false, true);
        s.bloom.push_back(b);
        bw /= 2; bh /= 2;
    }
    if (accum) { makeTarget(s.accum, w, h, hdrFloat_ ? GL_RGBA16F : GL_RGBA8, false, true); s.hasAccum = true; }
}

int Renderer::maxExportSide() { GLint m = 4096; glGetIntegerv(GL_MAX_TEXTURE_SIZE, &m); return std::min<int>(m, 4096); }

bool Renderer::init() {
    if (!buildPrograms()) return false;
    hdrFloat_ = testFloatTargets();
    outScale_ = hdrFloat_ ? 1.f : 0.25f;
    inScale_ = 1.f / outScale_;
    if (!hdrFloat_) ENG_LOG("RGBA16F render targets unavailable: using RGBA8 fallback");
    glGenVertexArrays(1, &emptyVao_);
    // карты теней: массив глубины, по слою на каскад
    for (GLenum fmt : {(GLenum)GL_DEPTH_COMPONENT24, (GLenum)GL_DEPTH_COMPONENT16}) {
        glGenTextures(1, &shadowTex_);
        glBindTexture(GL_TEXTURE_2D_ARRAY, shadowTex_);
        glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, (GLint)fmt, shadowSize_, shadowSize_, 3, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
        bool ok = true;
        for (int k = 0; k < 3; k++) {
            glGenFramebuffers(1, &shadowFboL_[k]);
            glBindFramebuffer(GL_FRAMEBUFFER, shadowFboL_[k]);
            glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, shadowTex_, 0, k);
            const GLenum none = GL_NONE;
            glDrawBuffers(1, &none);
            glReadBuffer(GL_NONE);
            ok = ok && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        if (ok) { shadowFbo_ = shadowFboL_[0]; break; }
        for (int k = 0; k < 3; k++) { if (shadowFboL_[k]) glDeleteFramebuffers(1, &shadowFboL_[k]); shadowFboL_[k] = 0; }
        glDeleteTextures(1, &shadowTex_);
        shadowFbo_ = shadowTex_ = 0;
    }
    if (shadowTex_) {  // тот же буфер глубины без сравнения: для поиска перекрывающих
        glGenSamplers(1, &rawSampler_);
        glSamplerParameteri(rawSampler_, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glSamplerParameteri(rawSampler_, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glSamplerParameteri(rawSampler_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(rawSampler_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(rawSampler_, GL_TEXTURE_COMPARE_MODE, GL_NONE);
    }
    uint8_t white[4] = {255, 255, 255, 255};
    glGenTextures(1, &whiteTex_);
    glBindTexture(GL_TEXTURE_2D, whiteTex_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    floorMesh_ = MeshData();
    // пол из мелких плиток: огромные треугольники дают ступеньки глубины
    for (int ix = 0; ix < 20; ix++)
        for (int iz = 0; iz < 20; iz++)
            addBox(floorMesh_, {(ix - 9.5f) * 4.f, -0.05f, (iz - 9.5f) * 4.f}, {2.f, 0.05f, 2.f}, Color(1, 1, 1), -1);
    floorMesh_.skin = -1;
    floorMesh_.upload();
    if (!lines_.init()) return false;
    ready_ = true;
    return true;
}

void Renderer::release() {
    fxScene_ = nullptr;
    freeSet(rt_); freeSet(st_);
    freePost(rtP_); freePost(stP_);
    releaseVideoRef();
    if (vrP_) glDeleteProgram(vrP_);
    vrP_ = 0;
    if (ovFbo_) glDeleteFramebuffers(1, &ovFbo_);
    ovFbo_ = 0;
    GLuint pp[] = {velP_, mbP_, dofA_, dofB_, dofC_};
    for (GLuint p : pp) if (p) glDeleteProgram(p);
    velP_ = mbP_ = dofA_ = dofB_ = dofC_ = 0;
    postProgs_ = postBad_ = false;
    floorMesh_.release();
    lines_.release();
    GLuint progs[] = {pbr_, depthP_, beam_, weatherP_, sky_, ssao_, blur_, down_, up_, tone_, fxaa_, acc_, maskP_, outlineP_};
    for (GLuint p : progs) if (p) glDeleteProgram(p);
    pbr_ = depthP_ = beam_ = weatherP_ = sky_ = ssao_ = blur_ = down_ = up_ = tone_ = fxaa_ = acc_ = maskP_ = outlineP_ = 0;
    freeTarget(mask_);
    if (rawSampler_) glDeleteSamplers(1, &rawSampler_);
    rawSampler_ = 0;
    for (int k = 0; k < 3; k++) { if (shadowFboL_[k]) glDeleteFramebuffers(1, &shadowFboL_[k]); shadowFboL_[k] = 0; }
    if (shadowTex_) glDeleteTextures(1, &shadowTex_);
    for (auto& kv : imgCache_) kv.second.release();
    imgCache_.clear();
    if (whiteTex_) glDeleteTextures(1, &whiteTex_);
    if (emptyVao_) glDeleteVertexArrays(1, &emptyVao_);
    shadowFbo_ = shadowTex_ = whiteTex_ = emptyVao_ = 0;
    ready_ = false;
}

void Renderer::freeStillTargets() { freeSet(st_); freePost(stP_); }

void Renderer::fullscreen() {
    glBindVertexArray(emptyVao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
}

// ============================================================ свет и тени
View Renderer::cameraView(const Object& cam, float aspect) {
    View v;
    Mat4 w = cam.world;
    // убрать масштаб из матрицы камеры
    Vec3 c0{w.m[0], w.m[1], w.m[2]}, c1{w.m[4], w.m[5], w.m[6]}, c2{w.m[8], w.m[9], w.m[10]};
    c0 = normalize(c0); c1 = normalize(c1); c2 = normalize(c2);
    Mat4 r;
    r.m[0] = c0.x; r.m[1] = c0.y; r.m[2] = c0.z; r.m[4] = c1.x; r.m[5] = c1.y; r.m[6] = c1.z; r.m[8] = c2.x; r.m[9] = c2.y; r.m[10] = c2.z;
    r.m[12] = w.m[12]; r.m[13] = w.m[13]; r.m[14] = w.m[14];
    v.view = inverse(r);
    v.proj = perspective(cam.fovNow * kPi / 180.f, aspect, 0.1f, 150.f);
    v.eye = {w.m[12], w.m[13], w.m[14]};
    return v;
}

// Небо и солнце по времени суток: полдень, закат и ночь с луной и звёздами.
void Renderer::applyTimeOfDay(const RenderSettings& r, FrameLights& fl, bool sunObjExists) {
    float t = std::fmod(std::max(0.f, r.todNow), 24.f);
    float s = std::sin(3.14159265f * (t - 6.f) / 12.f);  // -1 ночь, 0 горизонт, 1 полдень
    struct K { float s; float top[3], hor[3], gnd[3], br; float sun[3]; float sunK; };
    static const K ks[] = {
        {-0.35f, {0.008f, 0.012f, 0.05f}, {0.03f, 0.045f, 0.11f}, {0.015f, 0.018f, 0.03f}, 0.55f, {0.5f, 0.62f, 1.0f}, 0.f},
        {-0.10f, {0.05f, 0.06f, 0.20f}, {0.40f, 0.22f, 0.32f}, {0.05f, 0.04f, 0.06f}, 0.45f, {1.0f, 0.45f, 0.25f}, 0.f},
        {0.05f, {0.22f, 0.26f, 0.52f}, {1.00f, 0.50f, 0.28f}, {0.16f, 0.11f, 0.09f}, 0.55f, {1.0f, 0.5f, 0.25f}, 0.55f},
        {0.30f, {0.24f, 0.36f, 0.72f}, {0.95f, 0.78f, 0.62f}, {0.19f, 0.17f, 0.15f}, 0.6f, {1.0f, 0.82f, 0.6f}, 0.85f},
        {0.65f, {0.22f, 0.42f, 0.85f}, {0.78f, 0.84f, 0.92f}, {0.20f, 0.19f, 0.18f}, 0.6f, {1.0f, 0.95f, 0.9f}, 1.f},
    };
    const int n = (int)(sizeof ks / sizeof ks[0]);
    int i = 0;
    while (i < n - 2 && s > ks[i + 1].s) i++;
    float u = clampf((s - ks[i].s) / (ks[i + 1].s - ks[i].s), 0.f, 1.f);
    auto mx = [&](float a, float b) { return a + (b - a) * u; };
    for (int c = 0; c < 3; c++) {
        fl.skyTop[c] = mx(ks[i].top[c], ks[i + 1].top[c]);
        fl.skyHor[c] = mx(ks[i].hor[c], ks[i + 1].hor[c]);
        fl.skyGnd[c] = mx(ks[i].gnd[c], ks[i + 1].gnd[c]);
    }
    fl.skyBright = mx(ks[i].br, ks[i + 1].br) * r.skyBrightness / 0.6f;
    float sunK = mx(ks[i].sunK, ks[i + 1].sunK);
    Vec3 sunC(mx(ks[i].sun[0], ks[i + 1].sun[0]), mx(ks[i].sun[1], ks[i + 1].sun[1]), mx(ks[i].sun[2], ks[i + 1].sun[2]));
    fl.stars = clampf((-s - 0.06f) / 0.3f, 0.f, 1.f);
    // направление: азимут берём у солнца сцены, высота идёт по времени
    float az = std::atan2(fl.sunDir.z, fl.sunDir.x);
    if (!sunObjExists) az = 0.8f;
    float el = s * 1.05f;  // до 60 градусов в полдень
    bool night = s < 0.0f;
    const float energy = 3.5f;
    if (night) {
        el = std::max(0.35f, -s * 1.1f);
        az += 3.14159265f;
        fl.moon = 1.f;
        fl.hasSun = true;
        fl.sunCol = Vec3(0.45f, 0.55f, 0.95f) * (0.45f * clampf(-s * 3.f, 0.f, 1.f));
    } else {
        el = std::max(0.04f, el);
        fl.hasSun = true;
        fl.sunCol = sunC * ((sunObjExists ? fl.sunBase : energy) * sunK);
    }
    fl.sunDir = normalize(Vec3(std::cos(el) * std::cos(az), std::sin(el), std::cos(el) * std::sin(az)));
}

// Погода: тон неба, туман, мокрые поверхности, снег, молнии. Всё считается по времени кадра (одинаково в просмотре и в экспорте).
void Renderer::applyWeather(const RenderSettings& r, FrameLights& fl, float sec) {
    fl.weather = r.weather;
    fl.weatherAmt = r.weather ? clampf(r.weatherNow, 0.f, 1.f) : 0.f;
    fl.wind = r.weatherWind;
    const float a = fl.weatherAmt;
    if (r.weather == 0 || a <= 0.001f) return;
    auto toward = [&](float* c, float tr, float tg, float tb, float k) { c[0] += (tr - c[0]) * k; c[1] += (tg - c[1]) * k; c[2] += (tb - c[2]) * k; };
    float lum = clampf(fl.skyBright / 0.6f, 0.15f, 1.4f);  // ночью облака темнее
    float sunMul = 1.f, fog = 0.f, wetK = 0.f, snowK = 0.f;
    switch ((Weather)r.weather) {
        case Weather::Rain:
            toward(fl.skyTop, 0.36f * lum, 0.39f * lum, 0.44f * lum, 0.7f * a); toward(fl.skyHor, 0.52f * lum, 0.55f * lum, 0.6f * lum, 0.7f * a);
            toward(fl.skyGnd, 0.14f * lum, 0.15f * lum, 0.17f * lum, 0.5f * a);
            sunMul = 1.f - 0.7f * a; fog = 0.006f + 0.014f * a; wetK = a; fl.skyBright *= 1.f - 0.2f * a; break;
        case Weather::Storm: {
            toward(fl.skyTop, 0.10f * lum, 0.11f * lum, 0.14f * lum, 0.85f * a); toward(fl.skyHor, 0.22f * lum, 0.24f * lum, 0.28f * lum, 0.85f * a);
            toward(fl.skyGnd, 0.07f * lum, 0.075f * lum, 0.09f * lum, 0.6f * a);
            sunMul = 1.f - 0.9f * a; fog = 0.008f + 0.02f * a; wetK = a; fl.skyBright *= 1.f - 0.35f * a;
            // молнии: в каждом 4.5-секундном окне с вероятностью 70% двойная вспышка в случайный момент
            float cyc = std::floor(sec / 4.5f), within = sec - cyc * 4.5f;
            auto h1 = [](float x) { float v = std::sin(x * 12.9898f + 3.1f) * 43758.5453f; return v - std::floor(v); };
            if (h1(cyc) < 0.7f) {
                float st = 0.4f + h1(cyc + 17.f) * 3.2f, dt = within - st;
                float f = 0.f;
                if (dt > 0.f) f = std::max(std::exp(-dt * 16.f), 0.75f * std::exp(-std::max(0.f, dt - 0.22f) * 12.f) * (dt > 0.22f ? 1.f : 0.f));
                fl.flash = f * a;
            }
            break;
        }
        case Weather::Snow:
            toward(fl.skyTop, 0.62f * lum, 0.66f * lum, 0.72f * lum, 0.65f * a); toward(fl.skyHor, 0.78f * lum, 0.80f * lum, 0.84f * lum, 0.75f * a);
            toward(fl.skyGnd, 0.5f * lum, 0.52f * lum, 0.56f * lum, 0.6f * a);
            sunMul = 1.f - 0.45f * a; fog = 0.008f + 0.02f * a; snowK = a; break;
        case Weather::Fog:
            toward(fl.skyTop, 0.62f * lum, 0.66f * lum, 0.70f * lum, 0.6f * a); toward(fl.skyHor, 0.72f * lum, 0.75f * lum, 0.78f * lum, 0.9f * a);
            toward(fl.skyGnd, 0.45f * lum, 0.47f * lum, 0.50f * lum, 0.7f * a);
            sunMul = 1.f - 0.5f * a; fog = 0.012f + 0.085f * a; break;
        case Weather::Sand:
            toward(fl.skyTop, 0.62f * lum, 0.44f * lum, 0.26f * lum, 0.7f * a); toward(fl.skyHor, 0.78f * lum, 0.58f * lum, 0.34f * lum, 0.85f * a);
            toward(fl.skyGnd, 0.4f * lum, 0.3f * lum, 0.18f * lum, 0.6f * a);
            sunMul = 1.f - 0.45f * a; fog = 0.01f + 0.05f * a; break;
        default: break;
    }
    fl.sunCol = fl.sunCol * sunMul;
    fl.wet = wetK;
    fl.snow = snowK;
    fl.fogDen = fog;
    for (int c = 0; c < 3; c++) fl.fogCol[c] = fl.skyHor[c] * fl.skyBright;
    if (fl.flash > 0.001f) {  // вспышка молнии: небо и окружающий свет вспыхивают
        float f = fl.flash;
        toward(fl.skyTop, 0.85f, 0.9f, 1.f, 0.6f * f); toward(fl.skyHor, 0.9f, 0.93f, 1.f, 0.7f * f);
        fl.skyBright += 1.6f * f;
        for (int c = 0; c < 3; c++) fl.fogCol[c] = fl.skyHor[c] * fl.skyBright;
    }
    fl.litLevel = clampf(0.25f + 0.6f * fl.skyBright + 0.12f * (fl.sunCol.x + fl.sunCol.y + fl.sunCol.z), 0.15f, 1.6f);
}

void Renderer::drawWeather(const View& v, const FrameLights& fl, float sec) {
    if (!weatherP_ || fl.weather == 0 || fl.weatherAmt <= 0.01f || fl.weather == (int)Weather::Fog) return;
    int kind = fl.weather;  // 1 дождь, 2 снег, 4 гроза, 5 песок
    int count = 0;
    Vec3 col(0.78f, 0.84f, 0.95f);
    float alpha = 0.32f;
    switch (kind) {
        case 1: count = (int)(11000 * fl.weatherAmt); break;
        case 4: count = (int)(16000 * fl.weatherAmt); alpha = 0.4f; break;
        case 2: count = (int)(16000 * fl.weatherAmt); col = Vec3(0.95f, 0.97f, 1.f); break;
        case 5: count = (int)(9000 * fl.weatherAmt); col = Vec3(0.86f, 0.68f, 0.42f); alpha = 0.3f; break;
        default: return;
    }
    if (count <= 0) return;
    glUseProgram(weatherP_);
    Mat4 vp = v.proj * v.view;
    glUniformMatrix4fv(glGetUniformLocation(weatherP_, "u_vp"), 1, GL_FALSE, vp.m);
    glUniform3f(glGetUniformLocation(weatherP_, "u_cam"), v.eye.x, v.eye.y, v.eye.z);
    glUniform3f(glGetUniformLocation(weatherP_, "u_right"), v.view.m[0], v.view.m[4], v.view.m[8]);
    glUniform3f(glGetUniformLocation(weatherP_, "u_up"), v.view.m[1], v.view.m[5], v.view.m[9]);
    glUniform1f(glGetUniformLocation(weatherP_, "u_time"), sec);
    glUniform1f(glGetUniformLocation(weatherP_, "u_wind"), fl.wind);
    glUniform1i(glGetUniformLocation(weatherP_, "u_kind"), kind);
    glUniform3f(glGetUniformLocation(weatherP_, "u_col"), col.x * fl.litLevel, col.y * fl.litLevel, col.z * fl.litLevel);
    glUniform1f(glGetUniformLocation(weatherP_, "u_alpha"), alpha);
    glUniform1f(glGetUniformLocation(weatherP_, "u_outScale"), outScale_);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glBindVertexArray(emptyVao_ ? emptyVao_ : 0);
    glDrawArrays(GL_TRIANGLES, 0, count * 6);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glBindVertexArray(0);
}

void Renderer::gatherLights(Scene& sc, FrameLights& fl) {
    fl = FrameLights();
    const RenderSettings& rs = sc.render;
    std::memcpy(fl.skyTop, rs.skyTop, sizeof fl.skyTop);
    std::memcpy(fl.skyHor, rs.skyHorizon, sizeof fl.skyHor);
    std::memcpy(fl.skyGnd, rs.skyGround, sizeof fl.skyGnd);
    fl.skyBright = rs.skyBrightness;
    for (int i = 0; i < 8; i++) { fl.sp[i * 4 + 3] = -2.f; fl.plk[i] = 2.f; }
    for (auto& op : sc.objects) {
        const Object& o = *op;
        if (o.type != ObjType::Light || !o.visibleNow) continue;
        if (o.light == LightKind::Sun) {
            if (fl.hasSun) continue;
            fl.hasSun = true;
            fl.sunDir = normalize(transformDir(o.world, {0, 0, 1}));
            fl.sunCol = Vec3(o.lcolor[0], o.lcolor[1], o.lcolor[2]) * o.energy;
            fl.sunBase = o.energy;
        } else if (fl.n < 6) {
            Vec3 p = transformPoint(o.world, {0, 0, 0});
            fl.pl[fl.n * 4] = p.x; fl.pl[fl.n * 4 + 1] = p.y; fl.pl[fl.n * 4 + 2] = p.z; fl.pl[fl.n * 4 + 3] = std::max(0.5f, o.lradius);
            fl.plc[fl.n * 3] = o.lcolor[0] * o.energy; fl.plc[fl.n * 3 + 1] = o.lcolor[1] * o.energy; fl.plc[fl.n * 3 + 2] = o.lcolor[2] * o.energy;
            fl.plk[fl.n] = clampf(o.lfall, 0.3f, 4.f);
            if (o.light == LightKind::Spot) {
                Vec3 d = normalize(transformDir(o.world, {0, 0, -1}));
                float ang = clampf(o.spotAngle, 5.f, 85.f) * 3.14159265f / 180.f;
                float inner = ang * (1.f - clampf(o.spotSoft, 0.f, 0.95f));
                fl.sp[fl.n * 4] = d.x; fl.sp[fl.n * 4 + 1] = d.y; fl.sp[fl.n * 4 + 2] = d.z; fl.sp[fl.n * 4 + 3] = std::cos(ang);
                fl.spIn[fl.n] = std::cos(inner);
                if (o.beam > 0.01f) fl.beams.push_back({p, d, Vec3(o.lcolor[0], o.lcolor[1], o.lcolor[2]), std::max(1.f, o.lradius * 0.8f), std::tan(ang), o.beam});
            }
            fl.n++;
        }
    }
    if (rs.todOn) applyTimeOfDay(rs, fl, fl.sunBase > 0.f);
    applyWeather(rs, fl, sc.frame() / (float)std::max(1, sc.proj.fps));
    // экран телевизора подсвечивает комнату цветом картинки
    for (auto& op : sc.objects) {
        const Object& o = *op;
        if (fl.n >= 6) break;
        if (o.type != ObjType::Model || !o.visibleNow || o.videoOn < 0.5f || !o.video.spill) continue;
        Vec3 bl, bh;
        if (!sc.localBox(o, bl, bh)) continue;
        Mat4 M = o.world * o.fit;
        Vec3 c = transformPoint(M, {(bl.x + bh.x) * 0.5f, (bl.y + bh.y) * 0.5f, bh.z});
        Vec3 n = normalize(transformDir(M, {0, 0, 1}));
        Vec3 p = c + n * 0.35f;
        float k = 1.4f * o.video.glow / 1.6f;
        fl.pl[fl.n * 4] = p.x; fl.pl[fl.n * 4 + 1] = p.y; fl.pl[fl.n * 4 + 2] = p.z; fl.pl[fl.n * 4 + 3] = 3.2f;
        fl.plc[fl.n * 3] = o.videoAvg[0] * k; fl.plc[fl.n * 3 + 1] = o.videoAvg[1] * k; fl.plc[fl.n * 3 + 2] = o.videoAvg[2] * k;
        fl.n++;
    }
    PointLight fx[8];
    int nf = sc.particles().lights(fx, 8 - fl.n);
    for (int i = 0; i < nf && fl.n < 8; i++) {
        fl.pl[fl.n * 4] = fx[i].pos.x; fl.pl[fl.n * 4 + 1] = fx[i].pos.y; fl.pl[fl.n * 4 + 2] = fx[i].pos.z; fl.pl[fl.n * 4 + 3] = fx[i].radius;
        fl.plc[fl.n * 3] = fx[i].color.x * fx[i].intensity; fl.plc[fl.n * 3 + 1] = fx[i].color.y * fx[i].intensity; fl.plc[fl.n * 3 + 2] = fx[i].color.z * fx[i].intensity;
        fl.n++;
    }
    // границы видимых моделей: для карты теней
    Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    bool any = false;
    for (auto& op : sc.objects) {
        const Object& o = *op;
        Vec3 bl, bh;
        if (!o.visibleNow || !o.castShadow || !sc.localBox(o, bl, bh)) continue;
        Mat4 M = o.world * o.fit;
        for (int i = 0; i < 8; i++) {
            Vec3 p = transformPoint(M, {(i & 1) ? bh.x : bl.x, (i & 2) ? bh.y : bl.y, (i & 4) ? bh.z : bl.z});
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
            any = true;
        }
    }
    if (any) {
        sceneCenter_ = (lo + hi) * 0.5f;
        sceneRadius_ = std::max(2.5f, length(hi - lo) * 0.5f * 1.08f);
    } else { sceneCenter_ = {0, 0.5f, 0}; sceneRadius_ = 4.f; }
}

void Renderer::shadowPass(Scene& sc, const FrameLights& fl, int pass, Mat4& lightVP, float jitterCone, const View* cam) {
    Vec3 L = fl.sunDir;
    if (jitterCone > 0.f) {
        // сдвиг направления света внутри конуса: мягкие тени при накоплении
        auto halton = [](int i, int b) { float f = 1.f, r = 0.f; while (i > 0) { f /= b; r += f * (i % b); i /= b; } return r; };
        float a = halton(pass + 1, 2) * 6.2831853f, rr = std::sqrt(halton(pass + 1, 3)) * jitterCone;
        Vec3 up = std::fabs(L.y) > 0.95f ? Vec3(1, 0, 0) : Vec3(0, 1, 0);
        Vec3 t = normalize(cross(up, L)), b = cross(L, t);
        L = normalize(L + (t * std::cos(a) + b * std::sin(a)) * rr);
    }
    const float R = sceneRadius_;
    Vec3 up = std::fabs(L.y) > 0.95f ? Vec3(1, 0, 0) : Vec3(0, 1, 0);
    const float D = R * 3.f;
    const Mat4 lv = lookAt(sceneCenter_ + L * D, sceneCenter_, up);
    const float zn = D - R - 0.1f, zf = D + R + 0.1f;
    shDepth_ = zf - zn;

    // Каскады (CSM): кадр камеры режется по глубине на части; для каждой строится своя ортографическая карта по описанному шару,
    // поэтому ближе к камере тексель мельче, а переход между каскадами не мерцает при повороте камеры.
    nCas_ = 1;
    float half[3] = {R, R, R}, cx[3] = {0, 0, 0}, cy[3] = {0, 0, 0};
    bool fitted = false;
    if (cam) {
        Mat4 inv = inverse(cam->proj * cam->view);
        auto unproject = [&](float x, float y, float z, Vec3& out) {
            const float q[4] = {x, y, z, 1.f};
            float w = inv.m[3] * q[0] + inv.m[7] * q[1] + inv.m[11] * q[2] + inv.m[15] * q[3];
            if (std::fabs(w) < 1e-12f) return false;
            out = Vec3((inv.m[0] * q[0] + inv.m[4] * q[1] + inv.m[8] * q[2] + inv.m[12] * q[3]) / w,
                       (inv.m[1] * q[0] + inv.m[5] * q[1] + inv.m[9] * q[2] + inv.m[13] * q[3]) / w,
                       (inv.m[2] * q[0] + inv.m[6] * q[1] + inv.m[10] * q[2] + inv.m[14] * q[3]) / w);
            return true;
        };
        Vec3 fwd = normalize(-Vec3(cam->view.m[2], cam->view.m[6], cam->view.m[10]));
        Vec3 na[4], fa[4];
        bool ok = true;
        for (int i = 0; i < 4 && ok; i++) {
            float x = (i & 1) ? 1.f : -1.f, y = (i & 2) ? 1.f : -1.f;
            ok = unproject(x, y, -1.f, na[i]) && unproject(x, y, 1.f, fa[i]);
        }
        if (ok) {
            const float maxDist = length(cam->eye - sceneCenter_) + R;
            float dn = dot(na[0] - cam->eye, fwd);
            float dfFull = dot(fa[0] - cam->eye, fwd);
            float dFar = std::min(dfFull, maxDist);
            float dNear = std::max(0.05f, dn);
            if (dFar > dNear + 0.05f) {
                const int C = casWanted_;
                float splits[4];
                splits[0] = dNear;
                for (int i = 1; i <= C; i++) {
                    float u = (float)i / (float)C;
                    float logD = dNear * std::pow(dFar / dNear, u), linD = dNear + (dFar - dNear) * u;
                    splits[i] = 0.6f * logD + 0.4f * linD;
                }
                splits[C] = dFar;
                auto pointAt = [&](int i, float d) {  // точка на ребре усечённой пирамиды на планарной глубине d
                    float d0 = dot(na[i] - cam->eye, fwd), d1 = dot(fa[i] - cam->eye, fwd);
                    float t = std::fabs(d1 - d0) < 1e-6f ? 0.f : (d - d0) / (d1 - d0);
                    return na[i] + (fa[i] - na[i]) * t;
                };
                for (int k = 0; k < C; k++) {
                    Vec3 pts[8];
                    Vec3 c(0, 0, 0);
                    for (int i = 0; i < 4; i++) { pts[i] = pointAt(i, splits[k]); pts[4 + i] = pointAt(i, splits[k + 1]); }
                    for (int i = 0; i < 8; i++) c = c + pts[i] * 0.125f;
                    float rad = 0.f;
                    for (int i = 0; i < 8; i++) rad = std::max(rad, length(pts[i] - c));
                    // ступенчатый радиус: при плавном зуме тени не «плывут»
                    float w = std::max(rad * 1.03f, 0.15f);
                    w = std::pow(1.12f, std::ceil(std::log(w) / std::log(1.12f)));
                    Vec3 lc = transformPoint(lv, c);
                    if (w >= R) { half[k] = R; cx[k] = cy[k] = 0.f; }
                    else {
                        float texel = 2.f * w / (float)shadowSize_;
                        half[k] = w;
                        cx[k] = std::floor(lc.x / texel + 0.5f) * texel;  // привязка к текселям: нет мерцания краёв
                        cy[k] = std::floor(lc.y / texel + 0.5f) * texel;
                    }
                    casFar_[k] = splits[k + 1];
                }
                for (int k = C; k < 3; k++) casFar_[k] = splits[C];
                nCas_ = C;
                fitted = true;
            }
        }
    }
    if (!fitted) { half[0] = R; cx[0] = cy[0] = 0.f; casFar_[0] = casFar_[1] = casFar_[2] = 1e9f; }
    for (int k = 0; k < 3; k++) {
        int kk = std::min(k, nCas_ - 1);
        casUv_[k] = 1.f / (2.f * std::max(0.1f, half[kk]));
        casVP_[k] = ortho(cx[kk] - half[kk], cx[kk] + half[kk], cy[kk] - half[kk], cy[kk] + half[kk], zn, zf) * lv;
    }
    lightVP = casVP_[0];
    lastLightVP_ = lightVP;

    glViewport(0, 0, shadowSize_, shadowSize_);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_CULL_FACE);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(1.5f, 2.f);  // основное смещение делает шейдер (по текселю и углу); здесь только небольшая страховка
    glUseProgram(depthP_);
    glUniform1i(dL_.tex, 0);
    for (int k = 0; k < nCas_; k++) {
        glBindFramebuffer(GL_FRAMEBUFFER, shadowFboL_[k]);
        glClear(GL_DEPTH_BUFFER_BIT);
        glUniformMatrix4fv(dL_.vp, 1, GL_FALSE, casVP_[k].m);
        drawModels(sc, 0, dL_, sceneCenter_);
    }
    glDisable(GL_POLYGON_OFFSET_FILL);
}

// Картинки с диска (маска крови, сменные текстуры): декодируются один раз, неудача тоже запоминается.
GLuint Renderer::imageTexture(const std::string& path, bool srgb) {
    auto it = imgCache_.find(path);
    if (it != imgCache_.end()) return it->second.id;
    Texture t;
    t.srgb = srgb;
    {
        std::ifstream f(path, std::ios::binary);
        std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        Image im;
        std::string err;
        if (!data.empty() && decodeImage(data.data(), data.size(), im, &err) && im.w > 0 && im.h > 0 && im.w <= 8192 && im.h <= 8192) {
            t.w = im.w; t.h = im.h; t.rgba = std::move(im.rgba);
            t.upload();
            t.rgba.clear(); t.rgba.shrink_to_fit();
        }
    }
    GLuint id = t.id;
    imgCache_[path] = std::move(t);
    return id;
}

// ============================================================ отрисовка объектов
void Renderer::drawModels(Scene& sc, int pass, const Locs& L, const Vec3& eye) {
    // порядок для прозрачных: дальние сначала
    std::vector<Object*> list;
    for (auto& op : sc.objects) {
        Object& o = *op;
        if (o.type != ObjType::Model || !o.visibleNow || o.model < 0 || o.model >= (int)sc.models.size() || !sc.models[o.model].model || !o.anim) continue;
        if (pass == 0 && (!o.castShadow || o.glass)) continue;
        if (pass == 1 && o.glass) { bool anyOpaque = false; (void)anyOpaque; }
        list.push_back(&o);
    }
    if (pass == 2)
        std::sort(list.begin(), list.end(), [&](Object* a, Object* b) {
            return length(transformPoint(a->world, {0, 0, 0}) - eye) > length(transformPoint(b->world, {0, 0, 0}) - eye);
        });
    // Отсечение по пирамиде видимости: только основные проходы вьюпорта (тени и экспорт рисуют всё)
    float fp[6][4];
    const bool cull = cullOn_ && pass != 0;
    if (cull) {
        const float* q = cullVP_.m;
        for (int i = 0; i < 6; i++) {
            int ax = i >> 1;
            float sgn = (i & 1) ? -1.f : 1.f;
            for (int c = 0; c < 4; c++) fp[i][c] = q[c * 4 + 3] + sgn * q[c * 4 + ax];
            float n = std::sqrt(fp[i][0] * fp[i][0] + fp[i][1] * fp[i][1] + fp[i][2] * fp[i][2]);
            if (n > 1e-8f) for (int c = 0; c < 4; c++) fp[i][c] /= n;
        }
    }
    auto sphereVisible = [&](const Vec3& c, float rad) {
        for (int i = 0; i < 6; i++) if (fp[i][0] * c.x + fp[i][1] * c.y + fp[i][2] * c.z + fp[i][3] < -rad) return false;
        return true;
    };
    for (Object* op : list) {
        Object& o = *op;
        const Model& m = *sc.models[o.model].model;
        Mat4 base = o.world * o.fit;
        int lastSkin = -2;
        bool objCull = false;
        if (cull && !o.clothRt) {   // объект целиком: габарит всех узлов скелета с запасом на деформацию мешей
            Vec3 lo, hi;
            if (sc.localBox(o, lo, hi)) {
                Vec3 mn(1e30f, 1e30f, 1e30f), mx(-1e30f, -1e30f, -1e30f);
                for (size_t ni = 0; ni < o.anim->world.size(); ni++) {
                    Vec3 p = transformPoint(base * o.anim->world[ni], {0, 0, 0});
                    mn = {std::min(mn.x, p.x), std::min(mn.y, p.y), std::min(mn.z, p.z)};
                    mx = {std::max(mx.x, p.x), std::max(mx.y, p.y), std::max(mx.z, p.z)};
                }
                Mat4 bm = o.world * o.fit;
                float diag = 0.f;
                for (int k = 0; k < 8; k++) {
                    Vec3 p = transformPoint(bm, {(k & 1) ? hi.x : lo.x, (k & 2) ? hi.y : lo.y, (k & 4) ? hi.z : lo.z});
                    mn = {std::min(mn.x, p.x), std::min(mn.y, p.y), std::min(mn.z, p.z)};
                    mx = {std::max(mx.x, p.x), std::max(mx.y, p.y), std::max(mx.z, p.z)};
                }
                diag = length(mx - mn);
                float rad = diag * 0.5f * 1.25f + 0.5f;   // запас на анимацию, смещения мешей и тонкие детали
                if (!o.meshM.empty()) rad += diag;         // смещённые меши могут улетать далеко
                if (!sphereVisible((mn + mx) * 0.5f, rad)) { objCull = true; cullStat_ += (int)m.meshes.size(); }
            }
        }
        if (objCull) continue;
        // Порядок отрисовки мешей: непрозрачные и тени сортируются по скину и текстуре (меньше переключений
        // uniform-массива костей и glBindTexture); прозрачные идут в исходном порядке узлов.
        std::vector<std::pair<int, int>> items;
        for (int ni : m.order) for (int mi : m.nodes[ni].meshes) items.push_back({ni, mi});
        if (pass != 2 && items.size() > 2 && !o.clothRt)
            std::stable_sort(items.begin(), items.end(), [&](const std::pair<int, int>& a, const std::pair<int, int>& b) {
                const MeshData& x = m.meshes[a.second];
                const MeshData& y = m.meshes[b.second];
                if (x.skin != y.skin) return x.skin < y.skin;
                return x.texture < y.texture;
            });
        for (const auto& it : items) {
            const int ni = it.first, mi = it.second;
            {
                if (o.meshHidden(mi)) continue;
                const MeshData* mp = &m.meshes[mi];
                if (cull && !o.clothRt && (size_t)mi >= o.meshM.size() && !(mp->skin >= 0 && mp->skin < (int)o.anim->jointMat.size()) && !mp->verts.empty()) {
                    mp->bounds();   // статичный меш: точная сфера по его габаритам
                    Vec3 c((mp->bbMin[0] + mp->bbMax[0]) * 0.5f, (mp->bbMin[1] + mp->bbMax[1]) * 0.5f, (mp->bbMin[2] + mp->bbMax[2]) * 0.5f);
                    float lr = length(Vec3(mp->bbMax[0] - mp->bbMin[0], mp->bbMax[1] - mp->bbMin[1], mp->bbMax[2] - mp->bbMin[2])) * 0.5f;
                    Mat4 W = mp->modelSpace ? base : base * o.anim->world[ni];
                    float sc3 = std::max(length(Vec3(W.m[0], W.m[1], W.m[2])), std::max(length(Vec3(W.m[4], W.m[5], W.m[6])), length(Vec3(W.m[8], W.m[9], W.m[10]))));
                    if (!sphereVisible(transformPoint(W, c), lr * sc3 * 1.02f + 0.01f)) { cullStat_++; continue; }
                }
                drawStat_++;
                if (o.clothRt && (size_t)mi < o.clothRt->meshes.size() && !o.clothRt->meshes[(size_t)mi].verts.empty()) {
                    MeshData& cm = o.clothRt->meshes[(size_t)mi];  // ткань: деформированная копия меша
                    if (!cm.vao) cm.upload(); else if (cm.stale) cm.updateVerts();
                    mp = &cm;
                }
                const MeshData& md = *mp;
                const MeshMat* mm = o.meshMatFor(mi);
                const bool slotTint = mm && mm->tint && !o.glass;
                const bool glassNow = o.glass || (slotTint && mm->transp > 0.5f);
                const float glassA = o.glass ? o.glassAlpha : (slotTint ? 0.8f * (1.f - mm->transp / 100.f) : 0.f);
                bool blend = md.alphaMode == 2 || glassNow;
                if ((pass == 2) != blend && pass != 0) continue;
                Mat4 M;
                bool skinned = md.skin >= 0 && md.skin < (int)o.anim->jointMat.size();
                if (skinned) {
                    M = base;
                    if (lastSkin != md.skin) {
                        const auto& jm = o.anim->jointMat[md.skin];
                        glUniformMatrix4fv(L.joints, (GLsizei)std::min<size_t>(jm.size(), kMaxJoints), GL_FALSE, jm[0].m);
                        lastSkin = md.skin;
                    }
                } else M = md.modelSpace ? base : base * o.anim->world[ni];
                if ((size_t)mi < o.meshM.size()) M = o.meshM[(size_t)mi] * M;   // смещение отдельного меша (ключи / физика меша)
                glUniformMatrix4fv(L.model, 1, GL_FALSE, M.m);
                glUniform1i(L.skinned, skinned ? 1 : 0);
                bool tex = md.texture >= 0 && md.texture < (int)m.textures.size() && m.textures[md.texture].id;
                GLuint baseId = tex ? m.textures[md.texture].id : 0;
                {   // картинка из галереи вместо текстуры: для слота или для всего объекта
                    const std::string tp = o.texPathFor(mi);
                    if (!tp.empty() && pass != 0) {
                        GLuint alt = imageTexture(tp, true);
                        if (alt) { baseId = alt; tex = true; }
                    }
                }
                if (tex && o.swapTex >= 0 && md.texture == o.swapTex && o.texNow >= 1 && o.texNow <= (int)o.texSlots.size()) {
                    GLuint alt = imageTexture(o.texSlots[(size_t)o.texNow - 1], true);  // смена текстуры по ключу
                    if (alt) baseId = alt;
                }
                glUniform1i(L.hasTex, tex ? 1 : 0);
                glUniform1i(L.alphaMode, md.alphaMode);
                glUniform1f(L.cutoff, md.alphaCutoff);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, tex ? baseId : whiteTex_);
                if (pass != 0) {
                    Mat4 inv = inverse(M);
                    float n3[9];
                    for (int c = 0; c < 3; c++) for (int r = 0; r < 3; r++) n3[c * 3 + r] = inv.m[r * 4 + c];
                    glUniformMatrix3fv(L.nrm, 1, GL_FALSE, n3);
                    auto bind = [&](int unit, int idx, GLint has) {
                        bool ok = idx >= 0 && idx < (int)m.textures.size() && m.textures[idx].id;
                        glUniform1i(has, ok ? 1 : 0);
                        glActiveTexture(GL_TEXTURE0 + unit);
                        glBindTexture(GL_TEXTURE_2D, ok ? m.textures[idx].id : whiteTex_);
                    };
                    bind(1, md.texMR, L.hasMR); bind(2, md.texNormal, L.hasN); bind(3, md.texEmissive, L.hasE); bind(4, md.texOcclusion, L.hasO);
                    glActiveTexture(GL_TEXTURE0);
                    if (slotTint) {
                        glUniform4f(L.tint, mm->color[0], mm->color[1], mm->color[2], 1.f);
                        glUniform1i(L.useVC, 0);
                        glUniform1f(L.metal, mm->metallic); glUniform1f(L.rough, mm->roughness);
                        glUniform3f(L.emis, 0.f, 0.f, 0.f);
                    } else if (o.matOverride) {
                        glUniform4f(L.tint, o.color[0], o.color[1], o.color[2], 1.f);
                        glUniform1i(L.useVC, 0);
                        glUniform1f(L.metal, o.metallic); glUniform1f(L.rough, o.roughness);
                        glUniform3f(L.emis, o.color[0] * o.emission, o.color[1] * o.emission, o.color[2] * o.emission);
                    } else {
                        glUniform4f(L.tint, 1.f, 1.f, 1.f, 1.f);
                        glUniform1i(L.useVC, 1);
                        glUniform1f(L.metal, md.metallic); glUniform1f(L.rough, md.roughness);
                        glUniform3f(L.emis, md.emissive[0], md.emissive[1], md.emissive[2]);
                    }
                    if (sc.hlAmt > 0.f && o.id == sc.hlObj && md.texture == sc.hlTex)   // подсветка выбранного материала
                        glUniform3f(L.emis, 1.8f * sc.hlAmt, 0.8f * sc.hlAmt, 0.05f * sc.hlAmt);
                    glUniform1f(L.nScale, md.normalScale * o.normalMul);
                    {   // кровь на одежде
                        const BloodSettings& bl = o.blood;
                        int mode = 0;
                        if (!glassNow && tex && o.bloodNow > 0.002f && (bl.target < 0 || bl.target == md.texture)) mode = 1;
                        GLuint maskId = 0;
                        if (mode && !bl.maskPath.empty()) { maskId = imageTexture(bl.maskPath, false); if (maskId) mode = 2; }
                        glUniform1i(L.bloodMode, mode);
                        if (mode) {
                            glUniform4f(L.blood, o.bloodNow, bl.scale, bl.seed, bl.dry);
                            glUniform3f(L.bloodCol, bl.color[0], bl.color[1], bl.color[2]);
                            glUniform3f(L.bloodOrg, bl.ox, bl.oy, bl.gloss);
                        }
                        glActiveTexture(GL_TEXTURE7);
                        glBindTexture(GL_TEXTURE_2D, maskId ? maskId : whiteTex_);
                        glActiveTexture(GL_TEXTURE0);
                    }
                    glUniform1i(L.glass, glassNow ? 1 : 0);
                    if (glassNow) {
                        const float* gc = slotTint ? mm->color : o.color;
                        glUniform4f(L.tint, gc[0], gc[1], gc[2], glassA);
                        glUniform1i(L.useVC, 0);
                        glUniform1f(L.metal, 0.f); glUniform1f(L.rough, 0.03f);
                        glUniform3f(L.emis, 0.f, 0.f, 0.f);
                    }
                    if (pass == 2) glBlendFunc(glassNow ? GL_ONE : GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                    if (md.doubleSided || glassNow) glDisable(GL_CULL_FACE); else glEnable(GL_CULL_FACE);
                }
                md.draw();
            }
        }
    }
}

void Renderer::drawFloor(Scene& sc, const Locs& L) {
    const RenderSettings& r = sc.render;
    Mat4 I;
    glUniformMatrix4fv(L.model, 1, GL_FALSE, I.m);
    float n3[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    glUniformMatrix3fv(L.nrm, 1, GL_FALSE, n3);
    glUniform1i(L.skinned, 0); glUniform1i(L.hasTex, 0); glUniform1i(L.hasMR, 0); glUniform1i(L.hasN, 0); glUniform1i(L.hasE, 0); glUniform1i(L.hasO, 0);
    glUniform1i(L.alphaMode, 0); glUniform1i(L.useVC, 0);
    glUniform4f(L.tint, r.floorColor[0], r.floorColor[1], r.floorColor[2], 1.f);
    glUniform1f(L.metal, 0.f); glUniform1f(L.rough, r.floorRoughness); glUniform3f(L.emis, 0, 0, 0);
    glUniform1i(L.isFloor, 1);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, whiteTex_);
    glEnable(GL_CULL_FACE); glCullFace(GL_BACK);
    floorMesh_.draw();
    glUniform1i(L.isFloor, 0);
}

void Renderer::drawSky(Scene& sc, const View& v, const FrameLights& fl) {
    glUseProgram(sky_);
    Mat4 inv = inverse(v.proj * v.view);
    glUniformMatrix4fv(glGetUniformLocation(sky_, "u_invVP"), 1, GL_FALSE, inv.m);
    glUniform3f(glGetUniformLocation(sky_, "u_cam"), v.eye.x, v.eye.y, v.eye.z);
    glUniform3f(glGetUniformLocation(sky_, "u_L"), fl.sunDir.x, fl.sunDir.y, fl.sunDir.z);
    glUniform3f(glGetUniformLocation(sky_, "u_sunCol"), fl.sunCol.x * 0.15f, fl.sunCol.y * 0.15f, fl.sunCol.z * 0.15f);
    glUniform3f(glGetUniformLocation(sky_, "u_skyTop"), fl.skyTop[0], fl.skyTop[1], fl.skyTop[2]);
    glUniform3f(glGetUniformLocation(sky_, "u_skyHor"), fl.skyHor[0], fl.skyHor[1], fl.skyHor[2]);
    glUniform3f(glGetUniformLocation(sky_, "u_skyGnd"), fl.skyGnd[0], fl.skyGnd[1], fl.skyGnd[2]);
    glUniform1f(glGetUniformLocation(sky_, "u_skyBright"), fl.skyBright);
    glUniform1f(glGetUniformLocation(sky_, "u_stars"), fl.stars);
    glUniform1f(glGetUniformLocation(sky_, "u_moon"), fl.moon);
    glUniform1f(glGetUniformLocation(sky_, "u_fogDen"), fl.fogDen);
    glUniform3f(glGetUniformLocation(sky_, "u_fogCol"), fl.fogCol[0], fl.fogCol[1], fl.fogCol[2]);
    {
        const RenderSettings& rr = sc.render;
        glUniform4f(glGetUniformLocation(sky_, "u_dfog"), rr.dfogColor[0], rr.dfogColor[1], rr.dfogColor[2], rr.dfog ? rr.dfogDensity : 0.f);
    }
    glUniform1f(glGetUniformLocation(sky_, "u_outScale"), outScale_);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    fullscreen();
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
}


// Видимый луч фонарика: прозрачный конус, ярче по краям вдоль луча и тает к концу.
void Renderer::drawBeams(const FrameLights& fl, const View& v) {
    if (fl.beams.empty() || !beam_) return;
    glUseProgram(beam_);
    Mat4 vp = v.proj * v.view;
    glUniformMatrix4fv(glGetUniformLocation(beam_, "u_vp"), 1, GL_FALSE, vp.m);
    glUniform3f(glGetUniformLocation(beam_, "u_cam"), v.eye.x, v.eye.y, v.eye.z);
    glUniform1f(glGetUniformLocation(beam_, "u_outScale"), outScale_);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glBindVertexArray(emptyVao_ ? emptyVao_ : 0);
    for (auto& b : fl.beams) {
        Vec3 up = std::fabs(b.dir.y) > 0.95f ? Vec3(1, 0, 0) : Vec3(0, 1, 0);
        Vec3 rx = normalize(cross(b.dir, up)), ry = cross(b.dir, rx);
        glUniform3f(glGetUniformLocation(beam_, "u_pos"), b.pos.x, b.pos.y, b.pos.z);
        glUniform3f(glGetUniformLocation(beam_, "u_dir"), b.dir.x, b.dir.y, b.dir.z);
        glUniform3f(glGetUniformLocation(beam_, "u_rx"), rx.x, rx.y, rx.z);
        glUniform3f(glGetUniformLocation(beam_, "u_ry"), ry.x, ry.y, ry.z);
        glUniform3f(glGetUniformLocation(beam_, "u_col"), b.col.x, b.col.y, b.col.z);
        glUniform1f(glGetUniformLocation(beam_, "u_len"), b.len);
        glUniform1f(glGetUniformLocation(beam_, "u_tan"), b.ang);
        glUniform1f(glGetUniformLocation(beam_, "u_k"), b.k * 0.5f);
        glDrawArrays(GL_TRIANGLES, 0, 28 * 3);
    }
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glBindVertexArray(0);
}

void Renderer::scenePass(Scene& sc, TargetSet& s, const View& v, const Mat4& lightVP, const FrameLights& fl, int pass, bool realtime, const Overlay* ov) {
    const RenderSettings& r = sc.render;
    glBindFramebuffer(GL_FRAMEBUFFER, s.hdr.fbo);
    glViewport(0, 0, s.hdr.w, s.hdr.h);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (vrBg_) drawVideoRef(sc, true, s.hdr.w, s.hdr.h);  // видео-референс вместо неба (и без пола)
    else drawSky(sc, v, fl);
    glEnable(GL_DEPTH_TEST);

    Mat4 vp = v.proj * v.view;
    glUseProgram(pbr_);
    glUniformMatrix4fv(L_.vp, 1, GL_FALSE, vp.m);
    (void)lightVP;
    {
        float vps[48];
        for (int k = 0; k < 3; k++) std::memcpy(vps + 16 * k, casVP_[k].m, sizeof(float) * 16);
        glUniformMatrix4fv(L_.lightVP, 3, GL_FALSE, vps);
        Vec3 cf = normalize(-Vec3(v.view.m[2], v.view.m[6], v.view.m[10]));
        glUniform3f(L_.camFwd, cf.x, cf.y, cf.z);
        glUniform3f(L_.casFar, casFar_[0], casFar_[1], casFar_[2]);
        glUniform3f(L_.casUv, casUv_[0], casUv_[1], casUv_[2]);
        glUniform1i(L_.nCas, nCas_);
    }
    glUniform3f(L_.cam, v.eye.x, v.eye.y, v.eye.z);
    glUniform3f(L_.L, fl.sunDir.x, fl.sunDir.y, fl.sunDir.z);
    glUniform3f(L_.sunCol, fl.sunCol.x, fl.sunCol.y, fl.sunCol.z);
    glUniform3f(L_.skyTop, fl.skyTop[0], fl.skyTop[1], fl.skyTop[2]);
    glUniform3f(L_.skyHor, fl.skyHor[0], fl.skyHor[1], fl.skyHor[2]);
    glUniform3f(L_.skyGnd, fl.skyGnd[0], fl.skyGnd[1], fl.skyGnd[2]);
    glUniform1f(L_.skyBright, fl.skyBright);
    glUniform1f(L_.wet, fl.wet);
    glUniform1f(L_.snow, fl.snow);
    glUniform1f(L_.fogDen, fl.fogDen);
    glUniform3f(L_.fogCol, fl.fogCol[0], fl.fogCol[1], fl.fogCol[2]);
    glUniform1f(L_.rim, r.rim);
    glUniform1f(L_.specK, r.specGain);
    glUniform1fv(L_.plk, 8, fl.plk);
    glUniform4f(L_.dfog, r.dfogColor[0], r.dfogColor[1], r.dfogColor[2], r.dfog ? r.dfogDensity : 0.f);
    glUniform1f(L_.dfogR, r.dfogRange);
    glUniform1i(L_.glass, 0);
    glUniform1i(L_.shadowOn, (r.shadows && fl.hasSun && shadowFbo_ && !vpSolid_) ? 1 : 0);
    glUniform1f(L_.texel, 1.f / shadowSize_);
    glUniform1f(L_.shadowSoft, r.shadowSoft);
    glUniform1f(L_.pass, (float)pass);
    glUniform1f(L_.outScale, outScale_);
    glUniform1i(L_.tex, 0); glUniform1i(L_.texMR, 1); glUniform1i(L_.texN, 2); glUniform1i(L_.texE, 3); glUniform1i(L_.texO, 4); glUniform1i(L_.shadow, 5); glUniform1i(L_.texB, 7);
    glActiveTexture(GL_TEXTURE5);
    glBindTexture(GL_TEXTURE_2D_ARRAY, shadowTex_);
    glActiveTexture(GL_TEXTURE6);
    glBindTexture(GL_TEXTURE_2D_ARRAY, shadowTex_);
    if (rawSampler_) glBindSampler(6, rawSampler_);
    glUniform1i(L_.shadowRaw, 6);
    glUniform1f(L_.shRange, std::max(1.f, shDepth_));
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(L_.nPl, fl.n);
    float pl[32], plc[24];
    std::memcpy(pl, fl.pl, sizeof pl);
    std::memcpy(plc, fl.plc, sizeof plc);
    for (int i = fl.n; i < 8; i++) { pl[i * 4 + 3] = 1.f; }
    glUniform4fv(L_.pl, 8, pl);
    glUniform3fv(L_.plc, 8, plc);
    {
        float spA[32], spI[8];
        std::memcpy(spA, fl.sp, sizeof spA);
        std::memcpy(spI, fl.spIn, sizeof spI);
        for (int i = fl.n; i < 8; i++) spA[i * 4 + 3] = -2.f;
        glUniform4fv(L_.sp, 8, spA);
        glUniform1fv(L_.spIn, 8, spI);
    }
    glUniform1i(L_.isFloor, 0);

    if (r.floor && !vrBg_) drawFloor(sc, L_);
    drawModels(sc, 1, L_, v.eye);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    drawModels(sc, 2, L_, v.eye);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glBindVertexArray(0);

    drawBeams(fl, v);
    drawWeather(v, fl, sc.frame() / (float)std::max(1, sc.proj.fps));

    // эффекты
    Vec3 right(v.view.m[0], v.view.m[4], v.view.m[8]), up(v.view.m[1], v.view.m[5], v.view.m[9]);
    sc.particles().setOutputScale(outScale_);
    float skyL = 0.35f + 0.25f * (fl.sunCol.x + fl.sunCol.y + fl.sunCol.z) / 3.f + 0.4f * fl.skyBright;
    sc.particles().setLightScale(skyL);
    sc.particles().setSun(fl.sunDir);
    sc.particles().render(vp, right, up, v.eye);

    if (realtime && ov) {
        buildOverlay(sc, v, *ov);
        lines_.flush(vp, s.hdr.w, s.hdr.h, outScale_, true);
    }
}

// ============================================================ значки и рамки
void Renderer::buildOverlay(Scene& sc, const View& v, const Overlay& ov) {
    (void)v;
    LineBatch& L = lines_;
    const float gray[4] = {0.55f, 0.57f, 0.62f, 0.22f}, axX[4] = {0.9f, 0.25f, 0.25f, 0.8f}, axZ[4] = {0.3f, 0.5f, 0.95f, 0.8f};
    const float orange[4] = {1.f, 0.55f, 0.1f, 1.f}, white[4] = {0.85f, 0.85f, 0.88f, 0.9f}, dim[4] = {0.6f, 0.6f, 0.65f, 0.75f};
    float px = pixelScale_;
    if (ov.grid && sc.render.floor) {
        for (int i = -10; i <= 10; i++) {
            if (i != 0) {
                L.add({(float)i, 0.002f, -10}, {(float)i, 0.002f, 10}, gray, 1.2f * px);
                L.add({-10, 0.002f, (float)i}, {10, 0.002f, (float)i}, gray, 1.2f * px);
            }
        }
        L.add({-10, 0.003f, 0}, {10, 0.003f, 0}, axX, 1.8f * px);
        L.add({0, 0.003f, -10}, {0, 0.003f, 10}, axZ, 1.8f * px);
    }
    auto circle = [&](Vec3 c, Vec3 a, Vec3 b, float r, const float* col, float w) {
        const int N = 20;
        for (int i = 0; i < N; i++) {
            float t0 = 6.2831853f * i / N, t1 = 6.2831853f * (i + 1) / N;
            L.add(c + a * (std::cos(t0) * r) + b * (std::sin(t0) * r), c + a * (std::cos(t1) * r) + b * (std::sin(t1) * r), col, w);
        }
    };
    auto box = [&](const Mat4& M, Vec3 lo, Vec3 hi, const float* col, float w) {
        Vec3 p[8];
        for (int i = 0; i < 8; i++) p[i] = transformPoint(M, {(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z});
        static const int e[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
        for (auto& ed : e) L.add(p[ed[0]], p[ed[1]], col, w);
    };
    for (auto& op : sc.objects) {
        const Object& o = *op;
        if (!o.visibleNow) continue;
        bool sel = sc.isSel(o.id);
        const float* col = sel ? orange : (o.type == ObjType::Model ? dim : white);
        Vec3 pos = transformPoint(o.world, {0, 0, 0});
        Vec3 ax = normalize(transformDir(o.world, {1, 0, 0})), ay = normalize(transformDir(o.world, {0, 1, 0})), az = normalize(transformDir(o.world, {0, 0, 1}));
        if (o.type == ObjType::Model) {
            (void)box;   // обводка модели теперь по силуэту (outlinePass), а не рамкой
            if (sel && ov.bones && o.anim) {
                const Model& m = *sc.models[o.model].model;
                const float cyan[4] = {0.25f, 0.9f, 1.f, 0.95f};
                for (const Skin& sk : m.skins)
                    for (int j : sk.joints) {
                        Vec3 pj = transformPoint(o.world * o.fit * o.anim->world[j], {0, 0, 0});
                        int par = m.nodes[j].parent;
                        if (par >= 0) L.add(transformPoint(o.world * o.fit * o.anim->world[par], {0, 0, 0}), pj, cyan, 2.f * px);
                        float k = 0.03f;
                        L.add(pj - ax * k, pj + ax * k, orange, 2.f * px); L.add(pj - ay * k, pj + ay * k, orange, 2.f * px); L.add(pj - az * k, pj + az * k, orange, 2.f * px);
                    }
            }
            continue;
        }
        if (!ov.icons) continue;
        float lw = (sel ? 2.4f : 1.6f) * px;
        if (o.type == ObjType::Camera) {
            float asp = (float)sc.render.exportW / std::max(1, sc.render.exportH);
            float hh = std::tan(o.fovNow * kPi / 360.f) * 0.8f, hw = hh * asp;
            Vec3 c = pos - az * 0.8f;
            Vec3 q[4] = {c + ax * hw + ay * hh, c - ax * hw + ay * hh, c - ax * hw - ay * hh, c + ax * hw - ay * hh};
            for (int i = 0; i < 4; i++) { L.add(pos, q[i], col, lw); L.add(q[i], q[(i + 1) % 4], col, lw); }
            Vec3 t0 = c + ay * (hh * 1.25f), tl = c + ax * (-hw * 0.5f) + ay * (hh * 1.05f), tr = c + ax * (hw * 0.5f) + ay * (hh * 1.05f);
            L.add(tl, t0, col, lw); L.add(t0, tr, col, lw); L.add(tr, tl, col, lw);
            if (o.id == sc.activeCamera) { L.add(q[0], q[2], col, lw * 0.6f); L.add(q[1], q[3], col, lw * 0.6f); }
        } else if (o.type == ObjType::Light) {
            circle(pos, ax, ay, 0.22f, col, lw); circle(pos, ay, az, 0.22f, col, lw);
            if (o.light == LightKind::Sun) {
                for (int i = 0; i < 8; i++) {
                    float a = 6.2831853f * i / 8;
                    Vec3 d = ax * std::cos(a) + ay * std::sin(a);
                    L.add(pos + d * 0.3f, pos + d * 0.5f, col, lw);
                }
                L.add(pos, pos - az * 2.2f, col, lw);
            } else if (o.light == LightKind::Spot) {
                Vec3 fwd = az * -1.f;
                float ang = clampf(o.spotAngle, 5.f, 85.f) * 3.14159265f / 180.f, len = 1.4f, rr = len * std::tan(ang);
                Vec3 c = pos + fwd * len;
                circle(c, ax, ay, rr, col, lw);
                for (int i = 0; i < 4; i++) {
                    float a = 1.5707963f * i;
                    L.add(pos, c + ax * (std::cos(a) * rr) + ay * (std::sin(a) * rr), col, lw);
                }
            } else {
                circle(pos, ax, az, 0.22f, col, lw);
                L.add(pos, {pos.x, 0.f, pos.z}, dim, 1.f * px);
            }
        } else if (o.type == ObjType::Effect) {
            static const float fxc[14][4] = {{1.f, 0.5f, 0.1f, 1.f}, {0.7f, 0.7f, 0.75f, 1.f}, {1.f, 0.9f, 0.3f, 1.f}, {1.f, 0.3f, 0.2f, 1.f}, {1.f, 0.85f, 0.5f, 1.f}, {0.8f, 0.05f, 0.1f, 1.f}, {0.6f, 0.9f, 1.f, 1.f}, {0.85f, 0.7f, 0.5f, 1.f}, {0.6f, 0.75f, 1.f, 1.f}, {1.f, 0.85f, 0.6f, 1.f}, {0.6f, 0.4f, 1.f, 1.f}, {0.8f, 0.9f, 1.f, 1.f}, {0.4f, 0.8f, 1.f, 1.f}, {0.75f, 0.65f, 0.5f, 1.f}};
            const float* c2 = sel ? orange : fxc[(int)o.fx];
            float k = 0.2f;
            L.add(pos - ax * k, pos + ax * k, c2, lw); L.add(pos - ay * k, pos + ay * k, c2, lw); L.add(pos - az * k, pos + az * k, c2, lw);
            circle(pos, ax, ay, k, c2, lw);
            if (o.fx == FxKind::Muzzle || o.fx == FxKind::Sparks) {
                Vec3 tip = pos + az * 0.7f;
                L.add(pos, tip, c2, lw); L.add(tip, tip - az * 0.15f + ax * 0.08f, c2, lw); L.add(tip, tip - az * 0.15f - ax * 0.08f, c2, lw);
            }
        }
        // связь с родителем
        if (const ParentKey* pk = sc.activeParent(o, sc.frame())) {
            if (const Object* p = sc.find(pk->parent)) {
                const float blue[4] = {0.4f, 0.6f, 1.f, 0.8f};
                L.add(pos, transformPoint(p->world, {0, 0, 0}), blue, 1.f * px);
            }
        }
    }
    // связь с родителем для моделей
    for (auto& op : sc.objects) {
        const Object& o = *op;
        if (o.type != ObjType::Model || !o.visibleNow) continue;
        if (const ParentKey* pk = sc.activeParent(o, sc.frame())) {
            if (const Object* p = sc.find(pk->parent)) {
                const float blue[4] = {0.4f, 0.6f, 1.f, 0.8f};
                Vec3 pp = transformPoint(p->world, {0, 0, 0});
                if (pk->node >= 0 && p->anim && pk->node < (int)p->anim->world.size()) pp = transformPoint(p->world * p->fit * p->anim->world[pk->node], {0, 0, 0});
                L.add(transformPoint(o.world, {0, 0, 0}), pp, blue, 1.f * px);
            }
        }
    }
}

// ============================================================ постобработка
void Renderer::ssaoPass(TargetSet& s, const View& v, int pass, float strength) {
    Mat4 invP = inverse(v.proj);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glBindFramebuffer(GL_FRAMEBUFFER, s.ao[0].fbo);
    glViewport(0, 0, s.ao[0].w, s.ao[0].h);
    glUseProgram(ssao_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s.hdr.depth);
    glUniform1i(glGetUniformLocation(ssao_, "u_depth"), 0);
    glUniformMatrix4fv(glGetUniformLocation(ssao_, "u_invProj"), 1, GL_FALSE, invP.m);
    glUniformMatrix4fv(glGetUniformLocation(ssao_, "u_proj"), 1, GL_FALSE, v.proj.m);
    glUniform2f(glGetUniformLocation(ssao_, "u_texel"), 1.f / s.hdr.w, 1.f / s.hdr.h);
    glUniform1f(glGetUniformLocation(ssao_, "u_radius"), 0.6f);
    glUniform1f(glGetUniformLocation(ssao_, "u_pass"), (float)pass);
    glUniform1f(glGetUniformLocation(ssao_, "u_strength"), strength);
    {
        Vec3 sv = hasSun_ && contactOn_ ? normalize(transformDir(v.view, sunDir_)) : Vec3(0, 1, 0);
        glUniform1f(glGetUniformLocation(ssao_, "u_contact"), hasSun_ && contactOn_ ? 1.f : 0.f);
        glUniform3f(glGetUniformLocation(ssao_, "u_sunV"), sv.x, sv.y, sv.z);
    }
    fullscreen();
    // размытие с учётом глубины
    glBindFramebuffer(GL_FRAMEBUFFER, s.ao[1].fbo);
    glUseProgram(blur_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s.ao[0].color);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, s.hdr.depth);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(glGetUniformLocation(blur_, "u_ao"), 0);
    glUniform1i(glGetUniformLocation(blur_, "u_depth"), 1);
    glUniformMatrix4fv(glGetUniformLocation(blur_, "u_invProj"), 1, GL_FALSE, invP.m);
    glUniform2f(glGetUniformLocation(blur_, "u_texel"), 1.f / s.ao[0].w, 1.f / s.ao[0].h);
    fullscreen();
}

void Renderer::bloomPass(TargetSet& s, GLuint src, float threshold) {
    if (s.bloom.empty()) return;
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glActiveTexture(GL_TEXTURE0);
    glUseProgram(down_);
    glUniform1i(glGetUniformLocation(down_, "u_src"), 0);
    GLint uTex = glGetUniformLocation(down_, "u_texel"), uTh = glGetUniformLocation(down_, "u_thresh"), uIn = glGetUniformLocation(down_, "u_inScale"), uFirst = glGetUniformLocation(down_, "u_first");
    GLuint from = src;
    int fw = s.hdr.w, fh = s.hdr.h;
    if (s.hasAccum && (src == s.accum.color || (unscaledTex_ && src == unscaledTex_))) { fw = s.accum.w; fh = s.accum.h; }
    for (size_t i = 0; i < s.bloom.size(); i++) {
        Target& t = s.bloom[i];
        glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
        glViewport(0, 0, t.w, t.h);
        glBindTexture(GL_TEXTURE_2D, from);
        glUniform2f(uTex, 1.f / fw, 1.f / fh);
        glUniform1f(uTh, threshold);
        glUniform1f(uIn, i == 0 ? ((src == s.accum.color || (unscaledTex_ && src == unscaledTex_)) ? 1.f : inScale_) : 1.f);
        glUniform1i(uFirst, i == 0 ? 1 : 0);
        fullscreen();
        from = t.color;
        fw = t.w; fh = t.h;
    }
    glUseProgram(up_);
    glUniform1i(glGetUniformLocation(up_, "u_src"), 0);
    GLint uT2 = glGetUniformLocation(up_, "u_texel");
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    for (int i = (int)s.bloom.size() - 1; i > 0; i--) {
        Target& small = s.bloom[i];
        Target& big = s.bloom[i - 1];
        glBindFramebuffer(GL_FRAMEBUFFER, big.fbo);
        glViewport(0, 0, big.w, big.h);
        glBindTexture(GL_TEXTURE_2D, small.color);
        glUniform2f(uT2, 1.f / small.w, 1.f / small.h);
        fullscreen();
    }
    glDisable(GL_BLEND);
}

void Renderer::tonemap(TargetSet& s, GLuint hdrTex, bool useAo, GLuint dstFbo, RectI r, Scene& sc, bool fxaa) {
    (void)fxaa;
    const RenderSettings& rs = sc.render;
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glBindFramebuffer(GL_FRAMEBUFFER, dstFbo);
    glViewport(r.x, r.y, r.w, r.h);
    glUseProgram(tone_);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, hdrTex);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, s.ao[1].color);
    glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, s.bloom.empty() ? whiteTex_ : s.bloom[0].color);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(glGetUniformLocation(tone_, "u_hdr"), 0);
    glUniform1i(glGetUniformLocation(tone_, "u_ao"), 1);
    glUniform1i(glGetUniformLocation(tone_, "u_bloom"), 2);
    glUniform1i(glGetUniformLocation(tone_, "u_useAo"), useAo ? 1 : 0);
    const FxNow& fxn = sc.fxNow;
    glUniform1i(glGetUniformLocation(tone_, "u_useBloom"), (((rs.bloom && !vpSolid_) || fxn.v[FXC_GLOW] > 0.001f) && !vrBg_ && !s.bloom.empty()) ? 1 : 0);
    glUniform1f(glGetUniformLocation(tone_, "u_exposure"), std::pow(2.f, rs.exposure));
    glUniform1f(glGetUniformLocation(tone_, "u_bloomStr"), rs.bloomStrength + fxn.v[FXC_GLOW] * 0.9f);
    glUniform1f(glGetUniformLocation(tone_, "u_contrast"), rs.contrast);
    glUniform1f(glGetUniformLocation(tone_, "u_sat"), rs.saturation * (1.f - 0.95f * fxn.v[FXC_DESAT]));
    glUniform1f(glGetUniformLocation(tone_, "u_vig"), std::min(0.95f, (rs.vignette ? 0.35f : 0.f) + 0.6f * fxn.v[FXC_VIGNETTE]));
    glUniform1f(glGetUniformLocation(tone_, "u_flash"), fxn.v[FXC_FLASH]);
    glUniform1f(glGetUniformLocation(tone_, "u_dirt"), fxn.v[FXC_STAINS]);
    glUniform1f(glGetUniformLocation(tone_, "u_fade"), fxn.v[FXC_FADE]);
    glUniform1f(glGetUniformLocation(tone_, "u_inScale"), ((hdrTex == s.accum.color && s.accum.color) || (unscaledTex_ && hdrTex == unscaledTex_)) ? 1.f : inScale_);
    fullscreen();
}

void Renderer::accumulate(TargetSet& s, float weight, bool useAo) {
    glDisable(GL_DEPTH_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, s.accum.fbo);
    glViewport(0, 0, s.accum.w, s.accum.h);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glUseProgram(acc_);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, s.hdr.color);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, s.ao[1].color);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(glGetUniformLocation(acc_, "u_hdr"), 0);
    glUniform1i(glGetUniformLocation(acc_, "u_ao"), 1);
    glUniform1f(glGetUniformLocation(acc_, "u_weight"), weight);
    glUniform1f(glGetUniformLocation(acc_, "u_inScale"), inScale_);
    glUniform1i(glGetUniformLocation(acc_, "u_useAo"), useAo ? 1 : 0);
    fullscreen();
    glDisable(GL_BLEND);
}

// ============================================================ точки входа
void Renderer::renderView(Scene& sc, const View& v, GLuint targetFbo, RectI r, const Overlay& ov, float scale, const PostFx* fx, const MotionPrev* mp) {
    if (!ready_ || r.w < 4 || r.h < 4) return;
    if (fxScene_ != &sc) { sc.particles().init(); fxScene_ = &sc; }
    glDisable(GL_SCISSOR_TEST);
    scale = clampf(scale, 0.25f, 1.f);
    int rw = std::max(4, (int)(r.w * scale)), rh = std::max(4, (int)(r.h * scale));
    FrameLights fl;
    gatherLights(sc, fl);
    hasSun_ = fl.hasSun; sunDir_ = fl.sunDir; contactOn_ = sc.render.contactShadows;
    Mat4 lvp;
    bool sh = sc.render.shadows && fl.hasSun && shadowFbo_ && !vpSolid_;   // «Быстрый» вьюпорт: тени не считаются
    if (sh) shadowPass(sc, fl, 0, lvp, 0.f, &v);
    ensureSet(rt_, rw, rh, false);
    prepareVideoRef(sc, false);
    bool post = fx && fx->any();
    cullOn_ = true; cullVP_ = v.proj * v.view; cullStat_ = drawStat_ = 0;   // только вьюпорт: экспорт рисует всё
    scenePass(sc, rt_, v, sh ? lvp : Mat4(), fl, 0, true, post ? nullptr : &ov);
    cullOn_ = false;
    bool useAo = sc.render.ao;
    if (useAo) ssaoPass(rt_, v, 0, sc.render.aoStrength);
    GLuint colorTex = rt_.hdr.color;
    unscaledTex_ = 0;
    if (post) {
        colorTex = postProcess(sc, rt_, rtP_, colorTex, false, v, *fx, mp);
        post = true;
    } else if (rtP_.alive()) freePost(rtP_);  // выключено: ни памяти, ни проходов
    if (((sc.render.bloom && !vpSolid_) || sc.fxNow.v[FXC_GLOW] > 0.001f) && !vrBg_) bloomPass(rt_, colorTex, 1.05f);  // с видео-подложкой свечение выключено: иначе светлые места видео светятся
    tonemap(rt_, colorTex, useAo, rt_.ldr.fbo, RectI{0, 0, rw, rh}, sc, false);
    if (post) overlayAfterPost(sc, rt_, v, ov);
    unscaledTex_ = 0;
    glBindFramebuffer(GL_FRAMEBUFFER, targetFbo);
    glViewport(r.x, r.y, r.w, r.h);
    glUseProgram(fxaa_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, rt_.ldr.color);
    glUniform1i(glGetUniformLocation(fxaa_, "u_src"), 0);
    glUniform2f(glGetUniformLocation(fxaa_, "u_texel"), 1.f / rw, 1.f / rh);
    glDisable(GL_DEPTH_TEST);
    fullscreen();
    if (vrFg_) drawVideoRef(sc, false, r.w, r.h);  // видео поверх сцены, после всех эффектов
    glEnable(GL_DEPTH_TEST);
    if (ov.selection) {
        for (int id : sc.selection()) outlinePass(sc, v, rw, rh, targetFbo, r, scale, sc.find(id));
    }
    glBindFramebuffer(GL_FRAMEBUFFER, targetFbo);
}

// Оранжевая обводка выбранной 3D-модели по силуэту: маска (белый силуэт) -> внешняя кромка шейдером.
void Renderer::outlinePass(Scene& sc, const View& v, int rw, int rh, GLuint targetFbo, RectI r, float scale, Object* o) {
    if (!o || o->type != ObjType::Model || !o->visibleNow || o->model < 0 || o->model >= (int)sc.models.size() || !sc.models[o->model].model || !o->anim) return;
    Mat4 vp = v.proj * v.view;
    // экранный прямоугольник модели: обводку и маску считаем только в нём
    int sx0 = 0, sy0 = 0, sx1 = r.w, sy1 = r.h;
    float rad = std::max(1.6f, 2.3f * pixelScale_ * scale);
    {
        Vec3 lo, hi;
        if (sc.localBox(*o, lo, hi)) {
            float mnx = 1e9f, mny = 1e9f, mxx = -1e9f, mxy = -1e9f;
            bool ok = true;
            Mat4 M = o->world * o->fit;
            for (int i = 0; i < 8 && ok; i++) {
                Vec3 p = transformPoint(M, {(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z});
                float cx = vp.m[0] * p.x + vp.m[4] * p.y + vp.m[8] * p.z + vp.m[12];
                float cy = vp.m[1] * p.x + vp.m[5] * p.y + vp.m[9] * p.z + vp.m[13];
                float cw = vp.m[3] * p.x + vp.m[7] * p.y + vp.m[11] * p.z + vp.m[15];
                if (cw < 0.05f) { ok = false; break; }
                float nx = (cx / cw * 0.5f + 0.5f) * r.w, ny = (cy / cw * 0.5f + 0.5f) * r.h;
                mnx = std::min(mnx, nx); mxx = std::max(mxx, nx); mny = std::min(mny, ny); mxy = std::max(mxy, ny);
            }
            if (ok) {
                float mg = rad / scale + 6.f;
                sx0 = std::max(0, (int)std::floor(mnx - mg)); sy0 = std::max(0, (int)std::floor(mny - mg));
                sx1 = std::min(r.w, (int)std::ceil(mxx + mg)); sy1 = std::min(r.h, (int)std::ceil(mxy + mg));
                if (sx1 <= sx0 || sy1 <= sy0) return;   // модель целиком вне кадра
            }
        }
    }
    if (mask_.w != rw || mask_.h != rh || !mask_.fbo) {
        freeTarget(mask_);
        if (!makeTarget(mask_, rw, rh, GL_RGBA8, false, true)) { freeTarget(mask_); return; }
    }
    // 1) маска силуэта
    glBindFramebuffer(GL_FRAMEBUFFER, mask_.fbo);
    glViewport(0, 0, rw, rh);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE);
    glUseProgram(maskP_);
    glUniformMatrix4fv(mL_.vp, 1, GL_FALSE, vp.m);
    glUniform1i(mL_.tex, 0);
    const Model& m = *sc.models[o->model].model;
    Mat4 base = o->world * o->fit;
    int lastSkin = -2;
    // выбрана кость: обводим только полигоны с весами этой кости и её потомков (джоинты скина -> 1.0 в u_jsel)
    const int ob = sc.outBone >= 0 && sc.outBone < (int)m.nodes.size() ? sc.outBone : -1;
    auto underBone = [&](int n) {
        for (int guard = 0; n >= 0 && n < (int)m.nodes.size() && guard < 4096; guard++) { if (n == ob) return true; n = m.nodes[n].parent; }
        return false;
    };
    glUniform1i(maskUseSel_, 0);
    for (int ni : m.order)
        for (int mi : m.nodes[ni].meshes) {
            if (o->meshHidden(mi)) continue;
            if (sc.outMesh >= 0 && mi != sc.outMesh) continue;   // выбран один меш: остальные не входят в обводку
            const MeshData* mp = &m.meshes[mi];
            if (o->clothRt && (size_t)mi < o->clothRt->meshes.size() && !o->clothRt->meshes[(size_t)mi].verts.empty()) {
                MeshData& cm = o->clothRt->meshes[(size_t)mi];
                if (!cm.vao) cm.upload(); else if (cm.stale) cm.updateVerts();
                mp = &cm;
            }
            const MeshData& md = *mp;
            Mat4 M;
            bool skinned = md.skin >= 0 && md.skin < (int)o->anim->jointMat.size();
            if (skinned) {
                M = base;
                if (lastSkin != md.skin) {
                    const auto& jm = o->anim->jointMat[md.skin];
                    glUniformMatrix4fv(mL_.joints, (GLsizei)std::min<size_t>(jm.size(), kMaxJoints), GL_FALSE, jm[0].m);
                    lastSkin = md.skin;
                    if (ob >= 0 && md.skin < (int)m.skins.size()) {
                        float js[kMaxJoints] = {0};
                        const auto& jn = m.skins[md.skin].joints;
                        for (size_t j = 0; j < jn.size() && j < (size_t)kMaxJoints; j++) js[j] = underBone(jn[j]) ? 1.f : 0.f;
                        glUniform4fv(maskJsel_, 16, js);
                    }
                }
                glUniform1i(maskUseSel_, ob >= 0 ? 1 : 0);
            } else {
                M = md.modelSpace ? base : base * o->anim->world[ni];
                glUniform1i(maskUseSel_, 0);
                if (ob >= 0 && !underBone(ni)) continue;   // несвязанный с костью меш в обводку не входит
            }
            if ((size_t)mi < o->meshM.size()) M = o->meshM[(size_t)mi] * M;
            glUniformMatrix4fv(mL_.model, 1, GL_FALSE, M.m);
            glUniform1i(mL_.skinned, skinned ? 1 : 0);
            bool tex = md.texture >= 0 && md.texture < (int)m.textures.size() && m.textures[md.texture].id;
            glUniform1i(mL_.hasTex, tex ? 1 : 0);
            glUniform1i(mL_.alphaMode, md.alphaMode);
            glUniform1f(mL_.cutoff, md.alphaCutoff);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, tex ? m.textures[md.texture].id : whiteTex_);
            md.draw();
        }
    // 2) внешняя кромка поверх готового кадра
    glBindFramebuffer(GL_FRAMEBUFFER, targetFbo);
    glViewport(r.x, r.y, r.w, r.h);
    glEnable(GL_SCISSOR_TEST);
    glScissor(r.x + sx0, r.y + sy0, sx1 - sx0, sy1 - sy0);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(outlineP_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, mask_.color);
    glUniform1i(glGetUniformLocation(outlineP_, "u_mask"), 0);
    glUniform2f(glGetUniformLocation(outlineP_, "u_texel"), 1.f / rw, 1.f / rh);
    glUniform1f(glGetUniformLocation(outlineP_, "u_rad"), rad);
    glUniform3f(glGetUniformLocation(outlineP_, "u_col"), 1.f, 0.55f, 0.08f);
    fullscreen();
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glEnable(GL_DEPTH_TEST);
}

bool Renderer::renderStill(Scene& sc, const View& v, int w, int h, int samples, std::vector<uint8_t>& rgba, const PostFx* fx, const MotionPrev* mp) {
    if (!ready_) return false;
    struct SolidGuard { bool& r; bool old; ~SolidGuard() { r = old; } } solidGuard{vpSolid_, vpSolid_};
    vpSolid_ = false; cullOn_ = false;   // экспорт: всегда полное качество, тени и все эффекты
    if (fxScene_ != &sc) { sc.particles().init(); fxScene_ = &sc; }
    w = std::max(16, std::min(w, maxExportSide()));
    h = std::max(16, std::min(h, maxExportSide()));
    samples = std::max(1, samples);
    glDisable(GL_SCISSOR_TEST);
    ensureSet(st_, w, h, true);
    prepareVideoRef(sc, true);
    if (!st_.hdr.fbo || !st_.accum.fbo || !st_.ldr.fbo) return false;
    glBindFramebuffer(GL_FRAMEBUFFER, st_.accum.fbo);
    glViewport(0, 0, w, h);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    FrameLights fl;
    gatherLights(sc, fl);
    hasSun_ = fl.hasSun; sunDir_ = fl.sunDir; contactOn_ = sc.render.contactShadows;
    bool sh = sc.render.shadows && fl.hasSun && shadowFbo_;
    auto halton = [](int i, int b) { float f = 1.f, r = 0.f; while (i > 0) { f /= b; r += f * (i % b); i /= b; } return r; };
    for (int i = 0; i < samples; i++) {
        View jv = v;
        float jx = (halton(i + 1, 2) - 0.5f) * (samples > 1 ? 1.f : 0.f), jy = (halton(i + 1, 3) - 0.5f) * (samples > 1 ? 1.f : 0.f);
        jv.proj.m[8] += jx * 2.f / w;
        jv.proj.m[9] += jy * 2.f / h;
        Mat4 lvp;
        if (sh) shadowPass(sc, fl, i, lvp, samples > 1 ? 0.02f * std::max(0.2f, sc.render.shadowSoft) : 0.f, &v);
        scenePass(sc, st_, jv, sh ? lvp : Mat4(), fl, i, false, nullptr);
        if (sc.render.ao) ssaoPass(st_, jv, i, sc.render.aoStrength);
        accumulate(st_, 1.f / samples, sc.render.ao);
    }
    GLuint colorTex = st_.accum.color;
    unscaledTex_ = 0;
    if (fx && fx->any()) colorTex = postProcess(sc, st_, stP_, colorTex, true, v, *fx, mp);
    else if (stP_.alive()) freePost(stP_);
    if ((sc.render.bloom || sc.fxNow.v[FXC_GLOW] > 0.001f) && !vrBg_) bloomPass(st_, colorTex, 1.05f);
    tonemap(st_, colorTex, false, st_.ldr.fbo, RectI{0, 0, w, h}, sc, false);
    unscaledTex_ = 0;
    if (vrFg_) {
        glBindFramebuffer(GL_FRAMEBUFFER, st_.ldr.fbo);
        glViewport(0, 0, w, h);
        drawVideoRef(sc, false, w, h);
    }
    rgba.assign((size_t)w * h * 4, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, st_.ldr.fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    // перевернуть строки (GL: снизу вверх)
    std::vector<uint8_t> row((size_t)w * 4);
    for (int y = 0; y < h / 2; y++) {
        uint8_t* a = &rgba[(size_t)y * w * 4];
        uint8_t* b = &rgba[(size_t)(h - 1 - y) * w * 4];
        std::memcpy(row.data(), a, row.size());
        std::memcpy(a, b, row.size());
        std::memcpy(b, row.data(), row.size());
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    {   // кинополосы камеры: сплошной чёрный #000000 по пропорциям выходного кадра (PNG и MP4)
        float bv, bh, pass;
        if (sc.letterboxFor((float)w / (float)h, bv, bh, pass)) {
            int top = (int)std::lround(bv * h), side = (int)std::lround(bh * w);
            for (int y = 0; y < h; y++) {
                uint8_t* rowp = &rgba[(size_t)y * w * 4];
                const bool full = y < top || y >= h - top;
                for (int x = 0; x < w; x++)
                    if (full || x < side || x >= w - side) { rowp[x * 4] = 0; rowp[x * 4 + 1] = 0; rowp[x * 4 + 2] = 0; rowp[x * 4 + 3] = 255; }
            }
        }
    }
    return true;
}

}  // namespace eng
