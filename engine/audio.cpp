#include "audio.h"

#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>

#if defined(__ANDROID__)
#include <aaudio/AAudio.h>
#endif

namespace eng {

// ============================================================ WAV
static uint32_t rd32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

bool decodeWav(const std::vector<uint8_t>& b, AudioData& out, std::string* err) {
    auto fail = [&](const char* m) { if (err) *err = m; return false; };
    out.pcm.clear();
    if (b.size() < 44 || std::memcmp(b.data(), "RIFF", 4) != 0 || std::memcmp(b.data() + 8, "WAVE", 4) != 0) return fail("не WAV-файл");
    int fmtTag = 0, ch = 0, bits = 0, rate = 0;
    const uint8_t* data = nullptr;
    size_t dataLen = 0;
    size_t p = 12;
    while (p + 8 <= b.size()) {
        uint32_t sz = rd32(&b[p + 4]);
        const uint8_t* body = &b[p + 8];
        size_t avail = b.size() - (p + 8);
        if (std::memcmp(&b[p], "fmt ", 4) == 0 && sz >= 16 && avail >= 16) {
            fmtTag = rd16(body);
            ch = rd16(body + 2);
            rate = (int)rd32(body + 4);
            bits = rd16(body + 14);
            if (fmtTag == 0xFFFE && sz >= 26 && avail >= 26) fmtTag = rd16(body + 24);
        } else if (std::memcmp(&b[p], "data", 4) == 0) {
            data = body;
            dataLen = (sz == 0 || sz == 0xFFFFFFFFu || sz > avail) ? avail : sz;
            break;
        }
        size_t adv = (size_t)sz + (sz & 1);
        if (adv > avail) break;
        p += 8 + adv;
    }
    if (!data || ch < 1 || ch > 8 || rate < 1000 || rate > 400000) return fail("неподдерживаемый WAV");
    bool isFloat = fmtTag == 3;
    if (!(fmtTag == 1 || isFloat) || !((!isFloat && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) || (isFloat && (bits == 32 || bits == 64)))) return fail("формат WAV не поддерживается");
    const int bps = bits / 8;
    const size_t frames = dataLen / ((size_t)bps * ch);
    if (frames < 1) return fail("пустой звук");
    auto sample = [&](size_t fr, int c) -> float {
        const uint8_t* s = data + (fr * ch + c) * bps;
        if (isFloat) {
            if (bits == 32) { float f; std::memcpy(&f, s, 4); return f; }
            double d; std::memcpy(&d, s, 8); return (float)d;
        }
        switch (bits) {
            case 8: return ((int)s[0] - 128) / 128.f;
            case 16: return (int16_t)rd16(s) / 32768.f;
            case 24: return (int32_t)((uint32_t)s[0] << 8 | (uint32_t)s[1] << 16 | (uint32_t)s[2] << 24) / 2147483648.f;
            default: return (int32_t)rd32(s) / 2147483648.f;
        }
    };
    auto toI16 = [](float v) { v = std::max(-1.f, std::min(1.f, v)); return (int16_t)std::lround(v * 32767.f); };
    const int c1 = ch > 1 ? 1 : 0;
    if (rate == kAudioRate) {
        out.pcm.resize(frames * 2);
        for (size_t i = 0; i < frames; i++) { out.pcm[i * 2] = toI16(sample(i, 0)); out.pcm[i * 2 + 1] = toI16(sample(i, c1)); }
        return true;
    }
    const double ratio = (double)rate / kAudioRate;
    const size_t nOut = (size_t)std::floor((double)frames / ratio);
    if (nOut < 1) return fail("слишком короткий звук");
    out.pcm.resize(nOut * 2);
    for (size_t i = 0; i < nOut; i++) {
        double pos = i * ratio;
        size_t i0 = (size_t)pos;
        float f = (float)(pos - (double)i0);
        size_t i1 = std::min(frames - 1, i0 + 1);
        float l = sample(i0, 0) * (1 - f) + sample(i1, 0) * f;
        float r = sample(i0, c1) * (1 - f) + sample(i1, c1) * f;
        out.pcm[i * 2] = toI16(l);
        out.pcm[i * 2 + 1] = toI16(r);
    }
    return true;
}

namespace {
struct CacheEntry {
    long long mtime = 0, size = 0;
    std::shared_ptr<const AudioData> data;
    unsigned long long used = 0;
};
std::mutex g_cacheMu;
std::map<std::string, CacheEntry> g_cache;
unsigned long long g_tick = 0;
}  // namespace

std::shared_ptr<const AudioData> loadAudio(const std::string& path) {
    if (path.empty()) return nullptr;
    struct stat st;
    if (stat(path.c_str(), &st) != 0) return nullptr;
    std::lock_guard<std::mutex> lk(g_cacheMu);
    auto it = g_cache.find(path);
    if (it != g_cache.end() && it->second.mtime == (long long)st.st_mtime && it->second.size == (long long)st.st_size) {
        it->second.used = ++g_tick;
        return it->second.data;
    }
    std::ifstream f(path, std::ios::binary);
    if (!f) return nullptr;
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    auto d = std::make_shared<AudioData>();
    if (!decodeWav(bytes, *d)) return nullptr;
    // не держим в памяти лишнее: если кэш больше ~200 МБ, выкидываем то, что давно не нужно
    size_t total = d->pcm.size() * 2;
    for (auto& e : g_cache) if (e.second.data) total += e.second.data->pcm.size() * 2;
    while (total > (size_t)200 * 1024 * 1024) {
        auto victim = g_cache.end();
        for (auto q = g_cache.begin(); q != g_cache.end(); ++q)
            if (q->second.data.use_count() == 1 && (victim == g_cache.end() || q->second.used < victim->second.used)) victim = q;
        if (victim == g_cache.end()) break;
        total -= victim->second.data->pcm.size() * 2;
        g_cache.erase(victim);
    }
    CacheEntry e;
    e.mtime = (long long)st.st_mtime;
    e.size = (long long)st.st_size;
    e.data = d;
    e.used = ++g_tick;
    g_cache[path] = e;
    return d;
}

void clearAudioCache() {
    std::lock_guard<std::mutex> lk(g_cacheMu);
    g_cache.clear();
}

// ---- запись WAV ----
static void put32(uint8_t* p, uint32_t v) { p[0] = v & 255; p[1] = (v >> 8) & 255; p[2] = (v >> 16) & 255; p[3] = (v >> 24) & 255; }
static void put16(uint8_t* p, uint32_t v) { p[0] = v & 255; p[1] = (v >> 8) & 255; }

bool WavWriter::open(const std::string& path) {
    close();
    path_ = path;
    f_ = std::fopen(path.c_str(), "wb");
    if (!f_) return false;
    uint8_t h[44] = {0};
    std::memcpy(h, "RIFF", 4); std::memcpy(h + 8, "WAVEfmt ", 8);
    put32(h + 16, 16); put16(h + 20, 1); put16(h + 22, 2); put32(h + 24, kAudioRate); put32(h + 28, kAudioRate * 4); put16(h + 32, 4); put16(h + 34, 16);
    std::memcpy(h + 36, "data", 4);
    frames_ = 0;
    return std::fwrite(h, 1, 44, f_) == 44;
}

bool WavWriter::write(const float* s, int n) {
    if (!f_) return false;
    std::vector<uint8_t> buf((size_t)n * 4);
    for (int i = 0; i < n * 2; i++) {
        float v = std::max(-1.f, std::min(1.f, s[i]));
        put16(&buf[(size_t)i * 2], (uint16_t)(int16_t)std::lround(v * 32767.f));
    }
    if (std::fwrite(buf.data(), 1, buf.size(), f_) != buf.size()) return false;
    frames_ += n;
    return true;
}

bool WavWriter::close() {
    if (!f_) return true;
    uint8_t h[8];
    uint32_t bytes = (uint32_t)std::min<int64_t>(frames_ * 4, 0xFFFFFF00LL);
    bool ok = true;
    put32(h, 36 + bytes);
    ok &= std::fseek(f_, 4, SEEK_SET) == 0 && std::fwrite(h, 1, 4, f_) == 4;
    put32(h, bytes);
    ok &= std::fseek(f_, 40, SEEK_SET) == 0 && std::fwrite(h, 1, 4, f_) == 4;
    ok &= std::fclose(f_) == 0;
    f_ = nullptr;
    return ok;
}

// ============================================================ реверберация (схема Шрёдера-Фривёрба)
namespace {
const int kCombTune[Reverb::kCombs] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
const int kAllTune[Reverb::kAll] = {556, 441, 341, 225};
const int kSpread = 23;
const float kMaxSize = 2.6f;
const float kIn = 0.012f;  // входной уровень (подобран тестом, чтобы хвост при wet=1 был сравним по громкости с прямым звуком)
}  // namespace

Reverb::Reverb() {
    for (int i = 0; i < kCombs; i++) {
        cl_[i].buf.assign((size_t)(kCombTune[i] * kMaxSize) + 8, 0.f);
        cr_[i].buf.assign((size_t)((kCombTune[i] + kSpread) * kMaxSize) + 8, 0.f);
    }
    for (int i = 0; i < kAll; i++) {
        al_[i].buf.assign((size_t)(kAllTune[i] * 1.7f) + 8, 0.f);
        ar_[i].buf.assign((size_t)((kAllTune[i] + kSpread) * 1.7f) + 8, 0.f);
    }
    pre_.assign((size_t)(kAudioRate * 0.3f) + 8, 0.f);
    configure(ReverbParams());
}

void Reverb::clear() {
    for (int i = 0; i < kCombs; i++) {
        std::fill(cl_[i].buf.begin(), cl_[i].buf.end(), 0.f); cl_[i].store = 0.f;
        std::fill(cr_[i].buf.begin(), cr_[i].buf.end(), 0.f); cr_[i].store = 0.f;
    }
    for (int i = 0; i < kAll; i++) { std::fill(al_[i].buf.begin(), al_[i].buf.end(), 0.f); std::fill(ar_[i].buf.begin(), ar_[i].buf.end(), 0.f); }
    std::fill(pre_.begin(), pre_.end(), 0.f);
}

void Reverb::configure(const ReverbParams& p) {
    if (configured_ && p == cur_) return;
    cur_ = p;
    configured_ = true;
    float size = std::max(0.4f, std::min(kMaxSize, p.size));
    float rt = std::max(0.1f, std::min(12.f, p.rt60));
    auto setComb = [&](Comb& c, int tune) {
        c.len = std::max(8, std::min((int)c.buf.size() - 1, (int)std::lround(tune * size)));
        c.fb = std::pow(10.f, -3.f * (float)c.len / (rt * (float)kAudioRate));
        if (c.idx >= c.len) c.idx = 0;
    };
    for (int i = 0; i < kCombs; i++) { setComb(cl_[i], kCombTune[i]); setComb(cr_[i], kCombTune[i] + kSpread); }
    float as = std::max(0.5f, std::min(1.6f, std::sqrt(size)));
    for (int i = 0; i < kAll; i++) {
        al_[i].len = std::max(4, std::min((int)al_[i].buf.size() - 1, (int)std::lround(kAllTune[i] * as)));
        ar_[i].len = std::max(4, std::min((int)ar_[i].buf.size() - 1, (int)std::lround((kAllTune[i] + kSpread) * as)));
        if (al_[i].idx >= al_[i].len) al_[i].idx = 0;
        if (ar_[i].idx >= ar_[i].len) ar_[i].idx = 0;
    }
    int pd = (int)std::lround(std::max(0.f, std::min(0.28f, p.predelay)) * kAudioRate);
    preLen_ = pd;
    if (preIdx_ >= std::max(1, preLen_)) preIdx_ = 0;
    damp_ = std::max(0.f, std::min(1.f, p.damping)) * 0.75f;
    width_ = std::max(0.f, std::min(1.f, p.width));
}

void Reverb::process(const float* inL, const float* inR, float* outL, float* outR, int n) {
    const float w1 = width_ * 0.5f + 0.5f, w2 = (1.f - width_) * 0.5f;
    const float d = damp_;
    for (int i = 0; i < n; i++) {
        float x = (inL[i] + inR[i]) * kIn;
        if (preLen_ > 0) {
            float y = pre_[(size_t)preIdx_];
            pre_[(size_t)preIdx_] = x;
            if (++preIdx_ >= preLen_) preIdx_ = 0;
            x = y;
        }
        float l = 0.f, r = 0.f;
        for (int c = 0; c < kCombs; c++) {
            Comb& a = cl_[c];
            float o = a.buf[(size_t)a.idx];
            a.store = o * (1.f - d) + a.store * d;
            a.buf[(size_t)a.idx] = x + a.store * a.fb;
            if (++a.idx >= a.len) a.idx = 0;
            l += o;
            Comb& b = cr_[c];
            o = b.buf[(size_t)b.idx];
            b.store = o * (1.f - d) + b.store * d;
            b.buf[(size_t)b.idx] = x + b.store * b.fb;
            if (++b.idx >= b.len) b.idx = 0;
            r += o;
        }
        for (int a = 0; a < kAll; a++) {
            Allpass& pl = al_[a];
            float bo = pl.buf[(size_t)pl.idx];
            float o = -l + bo;
            pl.buf[(size_t)pl.idx] = l + bo * 0.5f;
            if (++pl.idx >= pl.len) pl.idx = 0;
            l = o;
            Allpass& pr = ar_[a];
            bo = pr.buf[(size_t)pr.idx];
            o = -r + bo;
            pr.buf[(size_t)pr.idx] = r + bo * 0.5f;
            if (++pr.idx >= pr.len) pr.idx = 0;
            r = o;
        }
        outL[i] = l * w1 + r * w2;
        outR[i] = r * w1 + l * w2;
    }
}

// ============================================================ микшер
void AudioMixer::reset() {
    rv_.clear();
    gains_.clear();
}

static inline float softClip(float x) {
    float a = std::fabs(x);
    if (a <= 0.85f) return x;
    float s = x < 0 ? -1.f : 1.f;
    return s * (0.85f + 0.15f * std::tanh((a - 0.85f) / 0.15f));
}

void AudioMixer::render(const MixState& st, double t0, int n, float* out) {
    if (n <= 0) return;
    std::fill(out, out + (size_t)n * 2, 0.f);
    sendL_.assign((size_t)n, 0.f);
    sendR_.assign((size_t)n, 0.f);
    const double inv = 1.0 / kAudioRate;
    const double tEnd = t0 + n * inv;
    for (const MixSource& s : st.src) {
        if (!s.data || s.data->frames() < 1 || s.period <= 0 || s.rate <= 0.f) continue;
        if (t0 >= s.end || tEnd <= s.start) continue;
        // громкость и панорама -> усиления левого/правого и в реверберацию (мягкий переход внутри блока: без щелчков)
        float v = std::max(0.f, s.volume) * st.master * s.gain3d;
        float pan = std::max(-1.f, std::min(1.f, s.pan));
        float ang = (pan * 0.5f + 0.5f) * 1.5707963f;
        const float tl = std::cos(ang) * 1.41421356f, tr = std::sin(ang) * 1.41421356f;  // равная мощность, в центре усиление 1
        float tL = v * tl, tR = v * tr, tS = v * (st.rv.on ? std::max(0.f, std::min(1.f, s.send)) : 0.f);
        G* g = nullptr;
        for (auto& q : gains_) if (q.id == s.id) { g = &q; break; }
        if (!g) { gains_.push_back({s.id, tL, tR, tS}); g = &gains_.back(); }
        const float l0 = g->l, r0 = g->r, s0 = g->s;
        const int16_t* pcm = s.data->pcm.data();
        const int nfr = s.data->frames();
        for (int i = 0; i < n; i++) {
            double t = t0 + i * inv;
            double local = t - s.start;
            if (local < 0) continue;
            if (t >= s.end) break;
            double sp = local * s.rate;
            if (s.loop) sp = std::fmod(sp, s.period);
            else if (sp >= s.period) break;
            double pos = (s.in + sp) * kAudioRate;
            long i0 = (long)pos;
            if (i0 < 0 || i0 >= nfr) continue;
            float f = (float)(pos - (double)i0);
            long i1 = i0 + 1 < nfr ? i0 + 1 : i0;
            float L = (pcm[i0 * 2] * (1.f - f) + pcm[i1 * 2] * f) * (1.f / 32768.f);
            float R = (pcm[i0 * 2 + 1] * (1.f - f) + pcm[i1 * 2 + 1] * f) * (1.f / 32768.f);
            float env = 1.f;
            if (s.fadeIn > 0.f && local < s.fadeIn) env *= (float)(local / s.fadeIn);
            if (s.fadeOut > 0.f && s.end - t < s.fadeOut) env *= (float)((s.end - t) / s.fadeOut);
            float k = (float)(i + 1) / (float)n;
            float gl = l0 + (tL - l0) * k, gr = r0 + (tR - r0) * k, gs = s0 + (tS - s0) * k;
            // моно-центр: источник в панораме делит оба канала; для стерео-файлов сохраняем их ширину
            float oL = L * gl * env, oR = R * gr * env;
            out[i * 2] += oL;
            out[i * 2 + 1] += oR;
            float m = (L + R) * 0.5f * gs * env;
            sendL_[(size_t)i] += m;
            sendR_[(size_t)i] += m;
        }
        g->l = tL; g->r = tR; g->s = tS;
    }
    if (st.rv.on) {
        if (!(st.rv == rvCur_)) { rv_.configure(st.rv); rvCur_ = st.rv; }
        wetL_.resize((size_t)n);
        wetR_.resize((size_t)n);
        rv_.process(sendL_.data(), sendR_.data(), wetL_.data(), wetR_.data(), n);
        const float w = std::max(0.f, st.rv.wet) * 3.f;
        for (int i = 0; i < n; i++) {
            out[i * 2] += wetL_[(size_t)i] * w;
            out[i * 2 + 1] += wetR_[(size_t)i] * w;
        }
    }
    for (int i = 0; i < n * 2; i++) out[i] = softClip(out[i]);
}

// ============================================================ вывод на устройство
struct AudioOutput::Impl {
    std::mutex m;
    MixState st;
    AudioMixer mixer;
    double target = 0, clock = 0;
    bool playing = false, playingPrev = false, seek = true;
    std::atomic<bool> running{false}, dead{false};
#if defined(__ANDROID__)
    AAudioStream* stream = nullptr;
#endif
    void render(float* out, int n) {
        std::lock_guard<std::mutex> lk(m);
        if (!playing || st.empty()) {
            std::fill(out, out + (size_t)n * 2, 0.f);
            playingPrev = false;
            return;
        }
        if (!playingPrev || seek) {
            clock = target;
            mixer.reset();
            seek = false;
        }
        playingPrev = true;
        mixer.render(st, clock, n, out);
        clock += n / (double)kAudioRate;
    }
};

AudioOutput::AudioOutput() : p_(new Impl) {}
AudioOutput::~AudioOutput() { stop(); }

#if defined(__ANDROID__)
static aaudio_data_callback_result_t aaData(AAudioStream*, void* user, void* data, int32_t n) {
    static_cast<AudioOutput::Impl*>(user)->render(static_cast<float*>(data), n);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}
static void aaError(AAudioStream*, void* user, aaudio_result_t) { static_cast<AudioOutput::Impl*>(user)->dead = true; }
#endif

bool AudioOutput::start() {
#if defined(__ANDROID__)
    if (p_->stream && !p_->dead) return true;
    stop();
    AAudioStreamBuilder* b = nullptr;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK || !b) return false;
    AAudioStreamBuilder_setDirection(b, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setChannelCount(b, 2);
    AAudioStreamBuilder_setSampleRate(b, kAudioRate);
    AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_NONE);
    AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_MEDIA);
    AAudioStreamBuilder_setContentType(b, AAUDIO_CONTENT_TYPE_MUSIC);
    AAudioStreamBuilder_setDataCallback(b, aaData, p_.get());
    AAudioStreamBuilder_setErrorCallback(b, aaError, p_.get());
    AAudioStream* s = nullptr;
    aaudio_result_t r = AAudioStreamBuilder_openStream(b, &s);
    AAudioStreamBuilder_delete(b);
    if (r != AAUDIO_OK || !s) return false;
    p_->dead = false;
    if (AAudioStream_requestStart(s) != AAUDIO_OK) { AAudioStream_close(s); return false; }
    p_->stream = s;
    p_->running = true;
    return true;
#else
    return false;
#endif
}

void AudioOutput::stop() {
#if defined(__ANDROID__)
    if (p_->stream) {
        AAudioStream_requestStop(p_->stream);
        AAudioStream_close(p_->stream);
        p_->stream = nullptr;
    }
#endif
    p_->running = false;
}

bool AudioOutput::running() const { return p_->running && !p_->dead; }

void AudioOutput::update(const MixState& st, double t, bool playing) {
    std::lock_guard<std::mutex> lk(p_->m);
    p_->st = st;
    if (playing) {
        // звук идёт сам по себе; подстраиваем только если он заметно разошёлся с кадром (перемотка, зацикливание)
        if (!p_->playing || std::fabs(p_->clock - t) > 0.2) { p_->target = t; p_->seek = true; }
    }
    p_->playing = playing;
}

void AudioOutput::pull(float* out, int frames) { p_->render(out, frames); }
double AudioOutput::clock() const { std::lock_guard<std::mutex> lk(p_->m); return p_->clock; }

}  // namespace eng
