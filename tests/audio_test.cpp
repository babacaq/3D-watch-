// Проверка звука на ПК: WAV, обрезка/цикл/фейды, реверберация (время затухания), вывод.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>

#include "audio.h"

using namespace eng;

static int fails = 0;
#define CHECK(c, msg) do { if (!(c)) { std::printf("FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); fails++; } } while (0)

static void put32(std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; i++) v.push_back((x >> (8 * i)) & 255); }
static void put16(std::vector<uint8_t>& v, uint32_t x) { v.push_back(x & 255); v.push_back((x >> 8) & 255); }

static std::vector<uint8_t> makeWav(int rate, int ch, const std::vector<float>& mono, int bits = 16) {
    std::vector<uint8_t> v;
    int bps = bits / 8;
    uint32_t data = (uint32_t)(mono.size() * ch * bps);
    v.insert(v.end(), {'R', 'I', 'F', 'F'}); put32(v, 36 + data); v.insert(v.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
    put32(v, 16); put16(v, 1); put16(v, ch); put32(v, rate); put32(v, rate * ch * bps); put16(v, ch * bps); put16(v, bits);
    v.insert(v.end(), {'d', 'a', 't', 'a'}); put32(v, data);
    for (float f : mono)
        for (int c = 0; c < ch; c++) {
            if (bits == 16) put16(v, (uint16_t)(int16_t)std::lround(f * 32767));
            else if (bits == 8) v.push_back((uint8_t)(128 + std::lround(f * 127)));
            else { int32_t x = (int32_t)std::lround(f * 8388607.0); v.push_back(x & 255); v.push_back((x >> 8) & 255); v.push_back((x >> 16) & 255); }
        }
    return v;
}

static std::shared_ptr<AudioData> sine(double sec, double hz, float amp = 0.5f) {
    auto d = std::make_shared<AudioData>();
    int n = (int)(sec * kAudioRate);
    d->pcm.resize((size_t)n * 2);
    for (int i = 0; i < n; i++) { int16_t s = (int16_t)std::lround(amp * 32767 * std::sin(2 * M_PI * hz * i / kAudioRate)); d->pcm[(size_t)i * 2] = s; d->pcm[(size_t)i * 2 + 1] = s; }
    return d;
}

static double rms(const std::vector<float>& o, double t0, double t1, int ch = -1) {
    size_t a = (size_t)(t0 * kAudioRate), b = std::min((size_t)(t1 * kAudioRate), o.size() / 2);
    double s = 0; size_t c = 0;
    for (size_t i = a; i < b; i++) {
        if (ch < 0) { s += (double)o[i * 2] * o[i * 2] + (double)o[i * 2 + 1] * o[i * 2 + 1]; c += 2; }
        else { s += (double)o[i * 2 + ch] * o[i * 2 + ch]; c++; }
    }
    return c ? std::sqrt(s / c) : 0.0;
}

static std::vector<float> renderAll(const MixState& st, double sec, int block = 512) {
    AudioMixer mx;
    int total = (int)(sec * kAudioRate);
    std::vector<float> out((size_t)total * 2);
    for (int pos = 0; pos < total; pos += block) {
        int n = std::min(block, total - pos);
        mx.render(st, (double)pos / kAudioRate, n, &out[(size_t)pos * 2]);
    }
    return out;
}

int main() {
    // ---- WAV: 22050 Гц моно 16 бит -> 44100 стерео, частота сохраняется
    {
        std::vector<float> m;
        for (int i = 0; i < 22050; i++) m.push_back(0.5f * std::sin(2 * M_PI * 441 * i / 22050.0));
        AudioData d;
        std::string err;
        CHECK(decodeWav(makeWav(22050, 1, m), d, &err), "decode 22k mono");
        CHECK(std::abs(d.frames() - 44100) <= 2, "длина после смены частоты");
        int zc = 0;
        for (int i = 1; i < d.frames(); i++) if ((d.pcm[(size_t)(i - 1) * 2] < 0) != (d.pcm[(size_t)i * 2] < 0)) zc++;
        CHECK(std::abs(zc - 882) <= 4, "частота 441 Гц сохранилась");
        CHECK(d.pcm[2000] == d.pcm[2001], "моно -> оба канала");
        AudioData d8, d24, bad;
        CHECK(decodeWav(makeWav(44100, 2, m, 8), d8), "8 бит");
        CHECK(decodeWav(makeWav(44100, 2, m, 24), d24), "24 бита");
        CHECK(!decodeWav({1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45}, bad), "мусор отвергается");
    }
    // ---- запись WAV и чтение обратно через loadAudio
    {
        std::string path = "/tmp/claude-0/-home-claude/35af6dff-12da-5602-9a8b-10d9e76e5847/scratchpad/t_audio.wav";
        WavWriter w;
        CHECK(w.open(path), "open writer");
        std::vector<float> blk(2 * 1000);
        for (int i = 0; i < 1000; i++) { blk[(size_t)i * 2] = 0.25f; blk[(size_t)i * 2 + 1] = -0.25f; }
        w.write(blk.data(), 1000); w.write(blk.data(), 1000);
        CHECK(w.close(), "close writer");
        auto a = loadAudio(path);
        CHECK(a && a->frames() == 2000, "прочитали то, что записали");
        if (a) CHECK(std::abs(a->pcm[10] - 8192) <= 2 && std::abs(a->pcm[11] + 8192) <= 2, "значения");
    }
    // ---- обрезка, сдвиг, фейды, цикл
    {
        MixState st;
        MixSource s;
        s.id = 1; s.data = sine(1.0, 440); s.start = 0.5; s.in = 0.25; s.period = 0.5; s.end = 1.0; s.fadeIn = 0.1; s.fadeOut = 0.1;
        st.src.push_back(s);
        auto o = renderAll(st, 2.0);
        CHECK(rms(o, 0, 0.49) < 1e-6, "до старта тишина");
        CHECK(rms(o, 1.01, 2.0) < 1e-6, "после конца тишина");
        double mid = rms(o, 0.65, 0.85), fi = rms(o, 0.5, 0.52), fo = rms(o, 0.98, 1.0);
        CHECK(mid > 0.3 && mid < 0.4, "середина полной громкости (0.5/√2 ≈ 0.35)");
        CHECK(fi < mid * 0.35, "плавное появление");
        CHECK(fo < mid * 0.35, "плавное затухание");
        // обрезка слева: в начале клипа фаза синуса соответствует in=0.25 с
        s.fadeIn = s.fadeOut = 0; st.src[0] = s;
        auto o2 = renderAll(st, 1.2);
        double expect = 0.5 * std::sin(2 * M_PI * 440 * (0.25 + 1.0 / kAudioRate));
        size_t i0 = (size_t)(0.5 * kAudioRate) + 1;
        CHECK(std::fabs(o2[i0 * 2] - expect * 1.0) < 0.02, "обрезка слева: звук начинается с 0.25 с файла");
        // громкость
        s.volume = 0.5f; st.src[0] = s;
        auto o3 = renderAll(st, 1.2);
        CHECK(std::fabs(rms(o3, 0.6, 0.9) / rms(o2, 0.6, 0.9) - 0.5) < 0.02, "громкость");
        // цикл
        s.volume = 1; s.loop = true; s.period = 0.2; s.end = 1.9; st.src[0] = s;
        auto o4 = renderAll(st, 2.0);
        CHECK(rms(o4, 1.5, 1.8) > 0.3, "цикл играет до конца");
        CHECK(rms(o4, 1.92, 2.0) < 1e-6, "цикл замолкает в конце");
        // панорама
        s.loop = false; s.period = 0.5; s.end = 1.0; s.pan = 1.f; st.src[0] = s;
        auto o5 = renderAll(st, 1.2);
        CHECK(rms(o5, 0.6, 0.9, 0) < 0.02 && rms(o5, 0.6, 0.9, 1) > 0.4, "панорама вправо");
        // скорость 2x - вдвое быстрее (частота выше)
        s.pan = 0; s.rate = 2.f; s.period = 0.5; st.src[0] = s;
        auto o6 = renderAll(st, 1.2);
        int zc = 0;
        size_t a = (size_t)(0.6 * kAudioRate), b = (size_t)(0.7 * kAudioRate);
        for (size_t i = a + 1; i < b; i++) if ((o6[(i - 1) * 2] < 0) != (o6[i * 2] < 0)) zc++;
        CHECK(std::abs(zc - 176) <= 4, "скорость 2x поднимает частоту");
        // блоки разного размера дают тот же звук
        s.rate = 1.f; st.src[0] = s;
        auto o7 = renderAll(st, 1.2, 512), o8 = renderAll(st, 1.2, 137);
        double dmax = 0;
        for (size_t i = 0; i < o7.size(); i++) dmax = std::max(dmax, (double)std::fabs(o7[i] - o8[i]));
        CHECK(dmax < 1e-4, "результат не зависит от размера блока");
    }
    // ---- реверберация: время затухания
    {
        std::mt19937 rng(7);
        std::uniform_real_distribution<float> U(-1.f, 1.f);
        auto burst = std::make_shared<AudioData>();
        burst->pcm.resize((size_t)(0.05 * kAudioRate) * 2);
        for (size_t i = 0; i < burst->pcm.size(); i++) burst->pcm[i] = (int16_t)(U(rng) * 12000);
        auto tail = [&](float rt60, float size, double t0, double t1) {
            MixState st;
            MixSource s; s.id = 1; s.data = burst; s.start = 0; s.period = 0.05; s.end = 0.05; s.send = 1.f; s.volume = 1.f;
            st.src.push_back(s);
            st.rv.on = true; st.rv.rt60 = rt60; st.rv.size = size; st.rv.wet = 1.f; st.rv.damping = 0.2f; st.rv.predelay = 0.f;
            auto o = renderAll(st, 4.0);
            return rms(o, t0, t1);
        };
        double a = tail(1.5f, 1.f, 0.30, 0.40), b = tail(1.5f, 1.f, 1.20, 1.30);
        double dB = 20 * std::log10(a / b);
        std::printf("реверб RT60=1.5: спад между 0.35 с и 1.25 с = %.1f дБ (идеал для 0.9 с: 36 дБ)\n", dB);
        CHECK(dB > 24 && dB < 50, "время затухания близко к заданному");
        double s1 = tail(0.4f, 1.f, 0.8, 0.9), s2 = tail(3.f, 1.f, 0.8, 0.9);
        CHECK(s2 > s1 * 10, "длинная реверберация держит хвост намного дольше короткой");
        double w0 = tail(1.5f, 1.f, 0.05, 0.12), none;
        (void)w0; (void)none;
        // выключена - хвоста нет
        MixState st;
        MixSource s; s.id = 1; s.data = burst; s.start = 0; s.period = 0.05; s.end = 0.05; s.send = 1.f;
        st.src.push_back(s);
        st.rv.on = false;
        CHECK(rms(renderAll(st, 1.0), 0.2, 1.0) < 1e-6, "выключенная реверберация хвоста не даёт");
        // предзадержка: до неё отражений нет
        st.rv.on = true; st.rv.rt60 = 1.5f; st.rv.wet = 1.f; st.rv.predelay = 0.2f;
        auto o = renderAll(st, 1.0);
        double pre = rms(o, 0.06, 0.19), post = rms(o, 0.25, 0.45);
        CHECK(pre < 1e-6 && post > 1e-4, "предзадержка");
        // громкость хвоста при wet=1: сравнима с прямым звуком (не взрывается и не пропадает)
        auto noise = std::make_shared<AudioData>();
        noise->pcm.resize((size_t)(3 * kAudioRate) * 2);
        for (size_t i = 0; i < noise->pcm.size(); i++) noise->pcm[i] = (int16_t)(U(rng) * 9000);
        MixState sn;
        MixSource m; m.id = 1; m.data = noise; m.start = 0; m.period = 3; m.end = 3; m.send = 1.f; m.volume = 0.f;  // только отражения
        sn.src.push_back(m);
        sn.rv.on = true; sn.rv.rt60 = 1.5f; sn.rv.wet = 1.f; sn.rv.predelay = 0.f;
        // volume 0 обнулит и отправку, поэтому отправку проверяем отдельным прогоном с громкостью 1 и вычитанием
        m.volume = 1.f; sn.src[0] = m;
        auto wetOn = renderAll(sn, 3.0);
        sn.rv.on = false;
        auto dry = renderAll(sn, 3.0);
        double rw = 0, rd = rms(dry, 1.0, 3.0);
        {
            double s = 0; size_t c = 0;
            for (size_t i = (size_t)kAudioRate; i < (size_t)(3 * kAudioRate) * 2; i++) { double d = wetOn[i] - dry[i]; s += d * d; c++; }
            rw = std::sqrt(s / c);
        }
        std::printf("реверб при wet=1: громкость отражений / прямой = %.2f\n", rw / rd);
        CHECK(rw / rd > 0.25 && rw / rd < 2.5, "уровень отражений разумный");
        // нет NaN и выбросов
        bool ok = true;
        for (float v : wetOn) if (!std::isfinite(v) || std::fabs(v) > 1.01f) ok = false;
        CHECK(ok, "нет NaN, нет перегруза выше 1");
    }
    // ---- вывод: подстройка времени
    {
        AudioOutput out;
        MixState st;
        MixSource s; s.id = 1; s.data = sine(3.0, 440); s.start = 0; s.period = 3; s.end = 3;
        st.src.push_back(s);
        std::vector<float> buf(2 * 441);
        out.update(st, 1.0, true);
        out.pull(buf.data(), 441);
        CHECK(std::fabs(out.clock() - 1.01) < 1e-6, "поток стартует с текущего времени шкалы");
        out.update(st, 1.01, true);  // всё в порядке: не дёргаем
        out.pull(buf.data(), 441);
        CHECK(std::fabs(out.clock() - 1.02) < 1e-6, "ровный ход без рывков");
        out.update(st, 2.5, true);   // перемотка
        out.pull(buf.data(), 441);
        CHECK(std::fabs(out.clock() - 2.51) < 1e-6, "перемотка подхватывается");
        out.update(st, 2.5, false);
        out.pull(buf.data(), 441);
        bool silent = true;
        for (float v : buf) if (v != 0.f) silent = false;
        CHECK(silent, "на паузе тишина");
    }
    if (fails) { std::printf("audio tests: %d failed\n", fails); return 1; }
    std::printf("audio tests OK\n");
    return 0;
}
