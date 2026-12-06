// Звук: WAV-клипы, микшер, реверберация и вывод на устройство.
// Все клипы хранятся в памяти как стерео int16, 44100 Гц (Java переводит mp3/m4a/ogg/wav в WAV, здесь WAV дополнительно
// приводится к этому формату). Микшер один и тот же для проигрывания и для экспорта: так звук в видео совпадает с тем, что слышно в приложении.
#pragma once
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace eng {

constexpr int kAudioRate = 44100;

struct AudioData {
    std::vector<int16_t> pcm;  // чередующиеся L R
    int frames() const { return (int)(pcm.size() / 2); }
    double seconds() const { return frames() / (double)kAudioRate; }
};

// WAV (PCM 8/16/24/32 бит или float32, 1-8 каналов, любая частота) -> стерео 44100.
bool decodeWav(const std::vector<uint8_t>& bytes, AudioData& out, std::string* err = nullptr);
// Загрузка с кэшем (по пути и времени изменения). nullptr, если файла нет или он не читается.
std::shared_ptr<const AudioData> loadAudio(const std::string& path);
void clearAudioCache();

// Запись WAV по частям (экспорт звука сцены).
class WavWriter {
public:
    ~WavWriter() { close(); }
    bool open(const std::string& path);
    bool write(const float* stereo, int frames);  // float -1..1, чередующиеся L R
    bool close();
    int64_t frames() const { return frames_; }

private:
    std::string path_;
    FILE* f_ = nullptr;
    int64_t frames_ = 0;
};

// Реверберация: итоговые значения (динамический режим уже посчитан сценой).
struct ReverbParams {
    bool on = false;
    float rt60 = 1.5f;      // время затухания, с
    float size = 1.f;       // масштаб комнаты 0.4..2.5 (длины линий задержки)
    float damping = 0.5f;   // 0..1: чем больше, тем быстрее глохнут высокие
    float wet = 0.3f;       // громкость отражений
    float predelay = 0.02f; // с
    float width = 1.f;      // стерео-ширина 0..1
    bool operator==(const ReverbParams& o) const {
        return on == o.on && rt60 == o.rt60 && size == o.size && damping == o.damping && wet == o.wet && predelay == o.predelay && width == o.width;
    }
};

class Reverb {
public:
    Reverb();
    void configure(const ReverbParams& p);
    void clear();
    void process(const float* inL, const float* inR, float* outL, float* outR, int n);
    static constexpr int kCombs = 8, kAll = 4;

private:
    struct Comb { std::vector<float> buf; int len = 1, idx = 0; float fb = 0.8f, store = 0.f; };
    struct Allpass { std::vector<float> buf; int len = 1, idx = 0; };
    Comb cl_[kCombs], cr_[kCombs];
    Allpass al_[kAll], ar_[kAll];
    std::vector<float> pre_;
    int preLen_ = 1, preIdx_ = 0;
    float damp_ = 0.3f, width_ = 1.f;
    ReverbParams cur_;
    bool configured_ = false;
};

// Один источник звука на момент кадра.
struct MixSource {
    int id = 0;
    std::shared_ptr<const AudioData> data;
    double start = 0;      // когда начинается на шкале, с
    double in = 0;         // с какого места файла (обрезка слева), с
    double period = 0;     // сколько секунд файла играть (после обрезки), для цикла - длина куска
    double end = 1e9;      // когда замолкает на шкале (для цикла - конец сцены), с
    float rate = 1.f;      // скорость воспроизведения
    float volume = 1.f;
    float fadeIn = 0.f, fadeOut = 0.f;  // с
    bool loop = false;
    float pan = 0.f;       // -1 слева .. +1 справа
    float gain3d = 1.f;    // затухание с расстоянием
    float send = 0.f;      // сколько звука уходит в реверберацию 0..1
};

struct MixState {
    std::vector<MixSource> src;
    ReverbParams rv;
    float master = 1.f;
    bool empty() const { return src.empty(); }
};

class AudioMixer {
public:
    void reset();
    // Смешивает n кадров начиная со времени t0 (с). out - чередующиеся L R, n*2 float.
    void render(const MixState& st, double t0, int n, float* out);

private:
    Reverb rv_;
    ReverbParams rvCur_;
    std::vector<float> sendL_, sendR_, wetL_, wetR_;
    struct G { int id; float l, r, s; };
    std::vector<G> gains_;
};

// Вывод звука на устройство (AAudio на Android; на ПК - заглушка, но вся логика та же и проверяется тестами).
class AudioOutput {
public:
    AudioOutput();
    ~AudioOutput();
    bool start();            // открыть поток; true, если звук реально пойдёт на динамики
    void stop();
    bool running() const;
    // Каждый кадр интерфейса: что играть, текущее время шкалы (с) и идёт ли воспроизведение.
    void update(const MixState& st, double timeSec, bool playing);
    // Для тестов и заглушки: то же, что делает поток устройства.
    void pull(float* out, int frames);
    double clock() const;
    struct Impl;

private:
    std::unique_ptr<Impl> p_;
};

}  // namespace eng
