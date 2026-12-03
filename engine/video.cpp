#include "video.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "geometry.h"

namespace eng {

namespace {

template <class T>
bool rd(std::ifstream& f, T& v) {
    f.read(reinterpret_cast<char*>(&v), sizeof(T));
    return (bool)f;
}
template <class T>
void wr(std::ofstream& f, T v) {
    f.write(reinterpret_cast<const char*>(&v), sizeof(T));
}

constexpr uint32_t kMagic = 0x44495650;  // "PVID"

float hash01(uint32_t x, uint32_t y, uint32_t t) {
    uint32_t h = x * 374761393u + y * 668265263u + t * 2147483647u + 0x9E3779B9u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return (float)(h & 0xFFFFFF) / 16777215.f;
}

struct Sampler {
    const Image& im;
    explicit Sampler(const Image& i) : im(i) {}
    void at(float x, float y, float out[3]) const {  // билинейно, края зажаты
        x = std::max(0.f, std::min((float)im.w - 1.001f, x));
        y = std::max(0.f, std::min((float)im.h - 1.001f, y));
        int x0 = (int)x, y0 = (int)y;
        float fx = x - x0, fy = y - y0;
        const uint8_t* a = &im.rgba[((size_t)y0 * im.w + x0) * 4];
        const uint8_t* b = a + 4;
        const uint8_t* c = a + (size_t)im.w * 4;
        const uint8_t* d = c + 4;
        for (int k = 0; k < 3; k++) out[k] = ((a[k] * (1 - fx) + b[k] * fx) * (1 - fy) + (c[k] * (1 - fx) + d[k] * fx) * fy) / 255.f;
    }
};

inline uint8_t to8(float v) { return (uint8_t)std::max(0.f, std::min(255.f, v * 255.f + 0.5f)); }

}  // namespace

bool VideoPack::open(const std::string& path) {
    path_ = path;
    f_.close();
    f_.clear();
    f_.open(path, std::ios::binary);
    cacheIdx_ = -1;
    off_.clear();
    if (!f_) return false;
    uint32_t magic = 0, ver = 0, codec = 0, count = 0, fpsm = 0, w = 0, h = 0;
    uint64_t idxOff = 0;
    if (!rd(f_, magic) || !rd(f_, ver) || !rd(f_, codec) || !rd(f_, count) || !rd(f_, fpsm) || !rd(f_, w) || !rd(f_, h) || !rd(f_, idxOff)) return false;
    if (magic != kMagic || ver != 1 || count == 0 || count > 200000 || w == 0 || h == 0 || w > 8192 || h > 8192 || codec > 1) return false;
    f_.seekg(0, std::ios::end);
    uint64_t sz = (uint64_t)f_.tellg();
    if (idxOff + (uint64_t)(count + 1) * 8 > sz) return false;
    f_.seekg((std::streamoff)idxOff);
    off_.resize((size_t)count + 1);
    for (auto& o : off_) if (!rd(f_, o)) return false;
    for (size_t i = 0; i + 1 < off_.size(); i++)
        if (off_[i + 1] < off_[i] || off_[i + 1] > idxOff) return false;
    count_ = (int)count; w_ = (int)w; h_ = (int)h; codec_ = (int)codec;
    fps_ = std::max(1.f, (float)fpsm / 1000.f);
    return true;
}

bool VideoPack::frame(int idx, Image& out) {
    if (idx < 0 || idx >= count_ || !f_) return false;
    if (idx == cacheIdx_) { out = cache_; return true; }
    uint64_t a = off_[(size_t)idx], b = off_[(size_t)idx + 1];
    if (b <= a || b - a > 64ull * 1024 * 1024) return false;
    std::vector<uint8_t> blob((size_t)(b - a));
    f_.clear();
    f_.seekg((std::streamoff)a);
    f_.read(reinterpret_cast<char*>(blob.data()), (std::streamsize)blob.size());
    if (!f_) return false;
    Image im;
    if (codec_ == 0) {
        if (blob.size() < (size_t)w_ * h_ * 4) return false;
        im.w = w_; im.h = h_;
        im.rgba.assign(blob.begin(), blob.begin() + (size_t)w_ * h_ * 4);
    } else if (!decodeImage(blob.data(), blob.size(), im) || im.w <= 0 || im.h <= 0 || im.rgba.size() < (size_t)im.w * im.h * 4) {
        return false;
    }
    cache_ = im;
    cacheIdx_ = idx;
    out = std::move(im);
    return true;
}

bool writeVideoPackRaw(const std::string& path, const std::vector<Image>& frames, float fps) {
    if (frames.empty()) return false;
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    const int w = frames[0].w, h = frames[0].h;
    wr<uint32_t>(f, kMagic); wr<uint32_t>(f, 1); wr<uint32_t>(f, 0); wr<uint32_t>(f, (uint32_t)frames.size());
    wr<uint32_t>(f, (uint32_t)(fps * 1000.f)); wr<uint32_t>(f, (uint32_t)w); wr<uint32_t>(f, (uint32_t)h);
    size_t idxPos = (size_t)f.tellp();
    wr<uint64_t>(f, 0);
    std::vector<uint64_t> off;
    for (auto& im : frames) {
        off.push_back((uint64_t)f.tellp());
        if (im.w != w || im.h != h) return false;
        f.write(reinterpret_cast<const char*>(im.rgba.data()), (std::streamsize)im.rgba.size());
    }
    uint64_t idx = (uint64_t)f.tellp();
    off.push_back(idx);
    for (uint64_t o : off) wr<uint64_t>(f, o);
    f.seekp((std::streamoff)idxPos);
    wr<uint64_t>(f, idx);
    return (bool)f;
}

const char* videoFxName(int fx) {
    switch (fx) {
        case VFX_CRT: return "Старый телевизор (ЭЛТ)";
        case VFX_LCD: return "Современный экран (ЖК)";
        case VFX_VHS: return "Кассета VHS";
        case VFX_CCTV: return "Камера наблюдения";
        default: return "Без эффекта";
    }
}

void averageColor(const Image& im, float out[3]) {
    double s[3] = {0, 0, 0};
    int n = 0;
    for (int y = 0; y < im.h; y += 6)
        for (int x = 0; x < im.w; x += 6) {
            const uint8_t* p = &im.rgba[((size_t)y * im.w + x) * 4];
            s[0] += p[0]; s[1] += p[1]; s[2] += p[2];
            n++;
        }
    for (int k = 0; k < 3; k++) out[k] = n ? (float)(s[k] / n / 255.0) : 0.f;
}

void applyScreenFx(Image& im, int fx, float amount, int tick) {
    if (fx <= VFX_NONE || fx >= VFX_COUNT || im.w < 8 || im.h < 8 || im.rgba.size() < (size_t)im.w * im.h * 4) return;
    const float k = std::max(0.f, std::min(1.f, amount));
    const Image src = im;
    Sampler S(src);
    const int W = im.w, H = im.h;
    const uint32_t tk = (uint32_t)std::max(0, tick);
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float u = ((x + 0.5f) / W) * 2.f - 1.f, v = ((y + 0.5f) / H) * 2.f - 1.f;
            float r2 = u * u + v * v;
            float c[3];
            float edge = 1.f;
            if (fx == VFX_CRT) {
                float d = 1.f + 0.10f * k * r2;  // выпуклое стекло
                float uu = u * d, vv = v * d;
                if (std::fabs(uu) > 1.f || std::fabs(vv) > 1.f) { c[0] = c[1] = c[2] = 0.f; edge = 0.f; }
                else {
                    float sx = (uu * 0.5f + 0.5f) * W - 0.5f, sy = (vv * 0.5f + 0.5f) * H - 0.5f;
                    float a[3], b[3], e[3];
                    S.at(sx - 0.8f, sy, a); S.at(sx, sy, b); S.at(sx + 0.8f, sy, e);  // лёгкая мягкость по горизонтали
                    for (int q = 0; q < 3; q++) c[q] = b[q] * (1.f - 0.5f * k) + (a[q] + e[q]) * 0.25f * k;
                    float scan = (y & 1) ? 1.f - 0.30f * k : 1.f;
                    int ch = x % 3;
                    for (int q = 0; q < 3; q++) c[q] *= scan * ((q == ch) ? 1.f + 0.10f * k : 1.f - 0.16f * k);
                    float vig = 1.f - 0.42f * k * r2;
                    float fl = 1.f + 0.025f * k * std::sin(tk * 2.1f) + 0.02f * k * std::sin(tk * 0.37f);
                    float nz = (hash01(x, y, tk) - 0.5f) * 0.06f * k;
                    for (int q = 0; q < 3; q++) c[q] = (c[q] * vig * fl * 1.10f) + nz;
                    // мягкий край скруглённого стекла
                    float ex = std::min(1.f, (1.f - std::fabs(uu)) * 18.f), ey = std::min(1.f, (1.f - std::fabs(vv)) * 18.f);
                    edge = std::min(ex, ey);
                    for (int q = 0; q < 3; q++) c[q] *= edge;
                }
            } else if (fx == VFX_LCD) {
                S.at((float)x, (float)y, c);
                int ch = x % 3;
                float rowDim = (y & 3) == 3 ? 1.f - 0.05f * k : 1.f;
                for (int q = 0; q < 3; q++) c[q] *= rowDim * ((q == ch) ? 1.f + 0.04f * k : 1.f - 0.06f * k);
                float vig = 1.f - 0.16f * k * r2;
                const float tint[3] = {0.98f, 1.0f, 1.03f};
                for (int q = 0; q < 3; q++) c[q] = c[q] * vig * (1.f + (tint[q] - 1.f) * k);
            } else if (fx == VFX_VHS) {
                int yy = y;
                float shift = 2.0f * k * std::sin(y * 0.15f + tk * 0.8f);          // лёгкая дрожь строк
                int yb = (int)((tk * 5u) % (uint32_t)H);                           // бегущая полоса сбоя
                if (y >= yb && y < yb + H / 12) shift += 10.f * k * std::sin((y - yb) * 0.5f + tk);
                bool noiseBand = y > (int)(H * 0.93f);
                if (noiseBand) shift += 24.f * k * (hash01(0, y, tk) - 0.5f);
                float sx = x + shift;
                float r[3], g[3], b[3];
                S.at(sx - 3.f * k, (float)yy, r); S.at(sx, (float)yy, g); S.at(sx + 3.f * k, (float)yy, b);  // цветовой сдвиг
                c[0] = r[0]; c[1] = g[1]; c[2] = b[2];
                float lum = 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2];
                for (int q = 0; q < 3; q++) c[q] = c[q] + (lum - c[q]) * 0.25f * k;
                float nz = (hash01(x, y, tk) - 0.5f) * 0.14f * k;
                float scan = (y & 1) ? 1.f - 0.14f * k : 1.f;
                for (int q = 0; q < 3; q++) c[q] = (c[q] * scan + nz + 0.03f * k) * (1.f - 0.2f * k * r2);
                if (noiseBand) for (int q = 0; q < 3; q++) c[q] = c[q] * (1.f - 0.8f * k) + (hash01(x, y, tk + 7) * 0.7f + 0.1f) * 0.8f * k;
            } else {  // VFX_CCTV
                S.at((float)x, (float)y, c);
                float lum = 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2];
                lum = (lum - 0.5f) * (1.f + 0.15f * k) + 0.5f;
                const float tint[3] = {0.72f, 1.0f, 0.78f};
                float nz = (hash01(x, y, tk) - 0.5f) * 0.12f * k;
                float scan = (y & 1) ? 1.f - 0.12f * k : 1.f;
                float vig = 1.f - 0.5f * k * r2;
                for (int q = 0; q < 3; q++) c[q] = (c[q] + (lum * tint[q] - c[q]) * std::min(1.f, 0.35f + 0.65f * k)) * scan * vig + nz;
                // красная точка записи, мигает
                float dx = x - 0.07f * W, dy = y - 0.09f * H, rr = 0.022f * H;
                if ((tk / 12u) % 2u == 0u && dx * dx + dy * dy < rr * rr) { c[0] = 1.f; c[1] = 0.12f; c[2] = 0.1f; }
            }
            uint8_t* o = &im.rgba[((size_t)y * W + x) * 4];
            o[0] = to8(c[0]); o[1] = to8(c[1]); o[2] = to8(c[2]); o[3] = 255;
        }
    }
}

std::unique_ptr<Model> makeVideoScreenModel(bool tv, std::string* titleOut) {
    auto m = std::make_unique<Model>();
    std::string title = tv ? "Телевизор" : "Видео-экран";
    // корпус и подставка
    MeshData body;
    float hw = 0.8f, cy = 0.55f, hh = 0.45f, depth = 0.04f;
    if (tv) {
        addBox(body, {0, cy, 0}, {hw, hh, depth}, Color(0.025f, 0.025f, 0.03f, 1.f), -1);
        addBox(body, {0, 0.07f, 0}, {0.07f, 0.06f, 0.03f}, Color(0.04f, 0.04f, 0.045f, 1.f), -1);
        addBox(body, {0, 0.02f, 0}, {0.32f, 0.02f, 0.15f}, Color(0.04f, 0.04f, 0.045f, 1.f), -1);
        body.roughness = 0.35f;
        body.metallic = 0.15f;
    } else {
        cy = 0.5f; hh = 0.45f; hw = 0.8f; depth = 0.f;
    }
    // экран: прямоугольник с UV (v вниз)
    MeshData scr;
    float sw = tv ? 0.75f : hw, sh = tv ? 0.42f : hh, z = tv ? depth + 0.0008f : 0.f;
    float py[4] = {cy + sh, cy + sh, cy - sh, cy - sh}, px[4] = {-sw, sw, sw, -sw}, uu[4] = {0, 1, 1, 0}, vv[4] = {0, 0, 1, 1};
    for (int i = 0; i < 4; i++) {
        Vertex vx;
        std::memset(&vx, 0, sizeof vx);
        vx.p[0] = px[i]; vx.p[1] = py[i]; vx.p[2] = z;
        vx.n[2] = 1.f;
        vx.uv[0] = uu[i]; vx.uv[1] = vv[i];
        vx.c[0] = 8; vx.c[1] = 8; vx.c[2] = 10; vx.c[3] = 255;
        vx.w[0] = 1.f;
        scr.verts.push_back(vx);
    }
    scr.indices = {0, 2, 1, 0, 3, 2};  // против часовой, если смотреть с +Z
    scr.roughness = 0.07f;
    scr.metallic = 0.f;
    scr.doubleSided = true;
    scr.texEmissive = 0;
    scr.emissive[0] = scr.emissive[1] = scr.emissive[2] = 1.f;
    scr.name = "screen";
    Texture t;
    t.w = 2; t.h = 2;
    t.rgba.assign(16, 0);
    for (int i = 3; i < 16; i += 4) t.rgba[(size_t)i] = 255;
    t.srgb = true;
    t.video = true;
    m->textures.push_back(std::move(t));
    Node n;
    n.name = title;
    if (tv) { n.meshes.push_back((int)m->meshes.size()); m->meshes.push_back(std::move(body)); }
    n.meshes.push_back((int)m->meshes.size());
    m->meshes.push_back(std::move(scr));
    m->nodes.push_back(n);
    m->name = title;
    m->finalize();
    if (titleOut) *titleOut = title;
    return m;
}

}  // namespace eng
