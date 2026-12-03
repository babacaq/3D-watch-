// Видео внутри сцены: пакет кадров (.pvid), экранные эффекты и модель экрана/телевизора.
// Видеофайл на телефоне разбирается на кадры Java-кодом (VideoPacker); здесь кадры читаются по номеру,
// поэтому показ и экспорт одинаковы и точно привязаны к кадру анимации.
#pragma once
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "image.h"
#include "model.h"

namespace eng {

// Формат .pvid (little-endian): "PVID", u32 версия=1, u32 codec (0 RGBA, 1 JPEG), u32 число кадров, u32 fps*1000, u32 w, u32 h,
// u64 смещение таблицы; далее блоки кадров; в конце таблица из count+1 смещений u64.
class VideoPack {
public:
    bool open(const std::string& path);
    bool frame(int idx, Image& out);  // кадр по номеру; повторный запрос того же кадра берётся из кэша
    int count() const { return count_; }
    float fps() const { return fps_; }
    int width() const { return w_; }
    int height() const { return h_; }
    const std::string& path() const { return path_; }

private:
    std::string path_;
    std::ifstream f_;
    std::vector<uint64_t> off_;
    int count_ = 0, w_ = 0, h_ = 0, codec_ = 1, cacheIdx_ = -1;
    float fps_ = 15.f;
    Image cache_;
};

// Для тестов и инструментов: пакет из несжатых кадров RGBA.
bool writeVideoPackRaw(const std::string& path, const std::vector<Image>& frames, float fps);

// Экранные эффекты, чтобы картинка казалась настоящим экраном. tick - номер кадра (шум и бегущие полосы повторяются в экспорте).
enum VideoFx { VFX_NONE = 0, VFX_CRT = 1, VFX_LCD = 2, VFX_VHS = 3, VFX_CCTV = 4, VFX_COUNT };
const char* videoFxName(int fx);
void applyScreenFx(Image& im, int fx, float amount, int tick);
void averageColor(const Image& im, float out[3]);

// Модель экрана: tv=true - телевизор на подставке (экран +Z), иначе тонкая панель. Текстура 0 - кадр видео.
std::unique_ptr<Model> makeVideoScreenModel(bool tv, std::string* title);

}  // namespace eng
