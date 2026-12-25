// 3D-эффекты: огонь, дым, вспышка выстрела, искры, пыль, взрыв. Процедурные шейдеры, текстуры не нужны.
#pragma once
#include <vector>

#include "fracture.h"
#include "gl_api.h"
#include "math3d.h"

namespace eng {

enum PType { P_FIRE = 0, P_SMOKE = 1, P_FLASH = 2, P_SPARK = 3, P_DUST = 4, P_BLOOD = 5, P_GLOW = 6, P_RING = 7, P_SEG = 8, P_JET = 9, P_GUNSMOKE = 10, P_STAR = 11 };

struct Particle {
    Vec3 pos, vel;
    float life = 0, maxLife = 1;
    float size0 = 0.1f, size1 = 0.1f;
    float rot = 0, rotVel = 0;
    float seed = 0, drag = 0, buoy = 0, alpha = 1;
    int type = P_FIRE;
    float col[3] = {1, 1, 1};  // оттенок (свечение, кольцо, молния)
};

struct Shard {
    Vec3 pos, vel, spin, v[3];
    Quat q;
    float seed = 0;
    float th = 0.005f;  // толщина стекла, м
    bool rest = false;
};

// Кусок разрушенного предмета: твёрдое тело (вершины относительно центра), падает и катится по земле.
struct Chunk {
    Vec3 pos, vel, spin;
    Quat q;
    std::vector<FracVert> v;
    std::vector<Vec3> contact;  // крайние точки для столкновения с землёй
    float radius = 0.1f;
    int still = 0;
    bool rest = false;
};

struct PointLight {
    Vec3 pos, color;
    float radius = 5, life = 0, maxLife = 0.1f, intensity = 5, hold = 0;   // hold - сколько секунд свет горит в полную силу
};

struct Emitter {
    Vec3 pos;
    int kind = 0;  // 0 огонь (+дым+искры), 1 только дым
    float accFire = 0, accSmoke = 0, accSpark = 0;
};

class Particles {
public:
    bool init();
    void release();
    void clear();
    void seed(uint32_t s) { seed_ = s * 2654435761u + 12345u; rnd(); rnd(); }
    // Эффекты сцены (вызываются каждый шаг симуляции). acc - накопители частиц эффекта (3 числа).
    void emitFire(Vec3 pos, float scale, float dt, float* acc);
    void emitSmoke(Vec3 pos, float scale, float dt, float* acc);
    void emitSparks(Vec3 pos, Vec3 dir, float scale, float dt, float* acc);
    void fireLight(Vec3 pos, float scale, float phase);  // постоянный свет костра на этот кадр
    void beginStep() { steady_.clear(); }
    void update(float dt, float groundY);
    void setOutputScale(float s) { outScale_ = s; }  // множитель яркости (запас для LDR-буфера)
    void setLightScale(float s) { lightScale_ = s; }  // освещённость дыма и пыли
    void render(const Mat4& vp, Vec3 camRight, Vec3 camUp, Vec3 camPos);

    // готовые эффекты
    // variant: 0 пистолет, 1 дробовик, 2 автомат; power - яркость и сила; frameDt - длительность кадра анимации
    void muzzleFlash(Vec3 pos, Vec3 dir, float scale = 1.f, int variant = 0, float power = 1.f, float frameDt = 1.f / 24.f);
    // power - сила взрыва: больше огня, дыма, осколков и дальше разлёт
    void explosion(Vec3 pos, float scale = 1.f, float power = 1.f);
    // кровь: брызги (один раз) и течение (каждый шаг); капли падают и оставляют пятна на земле
    void bloodBurst(Vec3 pos, Vec3 dir, float scale, float power);
    void bloodFlow(Vec3 pos, Vec3 dir, float scale, float power, float dt, float* acc);
    int splatCount() const { return (int)splats_.size(); }
    // стекло: осколки по плоскости (центр c, оси u, v, нормаль n, полуразмеры hu, hv); удар в точке impact толкает вдоль push
    void glassBreak(Vec3 c, Vec3 u, Vec3 v, Vec3 n, float hu, float hv, Vec3 impact, Vec3 push, float power, float shardScale);
    int shardCount() const { return (int)shards_.size(); }
    // разрушение: куски падают и катятся; impact - точка удара, push - направление удара
    void spawnChunks(const std::vector<FracChunk>& chunks, Vec3 impact, Vec3 push, float power, float bounce, float friction);
    int chunkCount() const { return (int)chunks_.size(); }
    const Chunk* chunk(int i) const { return i >= 0 && i < (int)chunks_.size() ? &chunks_[(size_t)i] : nullptr; }
    // VFX: tint - цвет (rgb)
    void lightning(Vec3 pos, Vec3 dir, float scale, float power, const float* tint, int variant);
    void shockwave(Vec3 pos, float scale, float power, const float* tint);
    void auraEmit(Vec3 pos, float scale, float dt, float* acc, int variant, const float* tint);
    void slashStep(Vec3 pos, Vec3 axisU, Vec3 axisV, float scale, float a0, float a1, const float* tint);
    void portalEmit(Vec3 pos, Vec3 axisU, Vec3 axisV, float scale, float dt, float* acc, const float* tint);
    void dustBurst(Vec3 pos, float scale, float power);
    void addImpactSparks(Vec3 pos, float scale, float power);
    void setSun(Vec3 d) { sun_ = d; }
    void impact(Vec3 pos, Vec3 normal, float speed, bool dust);
    void smokePuff(Vec3 pos, float size, float life);
    void trail(Vec3 pos, Vec3 vel);
    int addEmitter(Vec3 pos, int kind);
    void clearEmitters() { emitters_.clear(); }
    int emitterCount() const { return (int)emitters_.size(); }

    // динамические источники света от эффектов (вспышки, костры)
    int lights(PointLight* out, int maxN) const;
    int count() const { return (int)ps_.size(); }

private:
    float rnd() { seed_ = seed_ * 1664525u + 1013904223u; return (float)((seed_ >> 8) & 0xFFFF) / 65535.f; }
    float rr(float a, float b) { return a + (b - a) * rnd(); }
    Vec3 rndDir() {
        float z = rr(-1, 1), a = rr(0, 6.2831853f), r = std::sqrt(std::max(0.f, 1 - z * z));
        return {r * std::cos(a), z, r * std::sin(a)};
    }
    void add(const Particle& p) { if (ps_.size() < 4000) ps_.push_back(p); }
    void addLight(Vec3 pos, Vec3 color, float radius, float life, float intensity, float hold = 0.f);

    struct Splat { float x, z, r, seed; };
    std::vector<Shard> shards_;
    GLuint shProg_ = 0, shVao_ = 0, shBuf_ = 0;
    GLint shVP_ = -1, shCam_ = -1, shSun_ = -1, shLight_ = -1, shOut_ = -1;
    Vec3 sun_{0.4f, 0.8f, 0.4f};
    void drawShards(const Mat4& vp, Vec3 cam);
    std::vector<Chunk> chunks_;
    float chunkBounce_ = 0.25f, chunkFric_ = 0.6f;
    GLuint chProg_ = 0, chVao_ = 0, chBuf_ = 0;
    GLint chVP_ = -1, chSun_ = -1, chLight_ = -1, chOut_ = -1;
    void drawChunks(const Mat4& vp);
    void updateChunks(float dt, float groundY);
    void updateShards(float dt, float groundY);
    std::vector<Splat> splats_;
    GLuint splatProg_ = 0, splatVao_ = 0, splatBuf_ = 0;
    GLint sVP_ = -1, sLight_ = -1, sOut_ = -1, sY_ = -1;
    void drawSplats(const Mat4& vp);
    std::vector<Particle> ps_;
    std::vector<Emitter> emitters_;
    std::vector<PointLight> lights_;
    std::vector<PointLight> steady_;
    std::vector<float> inst_;
    uint32_t seed_ = 12345;
    float time_ = 0;
    GLuint prog_ = 0, vao_ = 0, quad_ = 0, ibuf_ = 0;
    GLint uVP_ = 0, uRight_ = 0, uUp_ = 0, uCam_ = 0, uOut_ = -1, uLight_ = -1;
    float outScale_ = 1.f, lightScale_ = 1.f;
    size_t ibufCap_ = 0;
};

}  // namespace eng
