// Видео-референс вьюпорта (плоскость камеры): весь пакет кадров лежит в RAM в сжатом виде (загрузка в фоне,
// интерфейс не ждёт), а распакованное скользящее окно ±15 кадров вокруг текущего (до 720p) держат рабочие потоки.
// Всё, что вышло из окна, выбрасывается, поэтому память не растёт при перемотке.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "image.h"

namespace eng {

class VideoRef {
public:
    VideoRef() = default;
    ~VideoRef() { close(); }
    VideoRef(const VideoRef&) = delete;
    VideoRef& operator=(const VideoRef&) = delete;

    bool open(const std::string& path);
    void close();
    bool isOpen() const { return count_ > 0; }
    const std::string& path() const { return path_; }
    int count() const { return count_; }
    float fps() const { return fps_; }
    int width() const { return w_; }
    int height() const { return h_; }
    int loadedFrames() const { return loaded_.load(std::memory_order_acquire); }  // сколько кадров уже прочитано в RAM

    // Номер кадра видео по кадру таймлайна: (кадр - 1 - сдвиг) * (fps видео / fps сцены), с зажимом в 0..count-1.
    // Кадр таймлайна 1 соответствует кадру видео 0 при нулевом сдвиге.
    int targetFrame(float timelineFrame, float frameOffset, float sceneFps) const;

    // Не блокирует: возвращает точный кадр, если он уже распакован, иначе ближайший из окна (или nullptr).
    std::shared_ptr<const Image> get(int idx, int* actual);
    // Для экспорта: ждёт и возвращает именно этот кадр (распаковывает сам, если рабочие потоки не успели).
    std::shared_ptr<const Image> getExact(int idx);

    void setWindow(int radius) { radius_ = radius < 1 ? 1 : radius; }
    size_t cachedFrames();
    // Для тестов: ждать, пока окно вокруг idx не заполнится
    bool waitWindow(int idx, int ms);

private:
    void preloadMain();
    void workerMain();
    bool blob(int idx, std::vector<uint8_t>& out);
    std::shared_ptr<Image> decode(int idx);
    void wantLocked(int idx);

    std::string path_;
    int count_ = 0, w_ = 0, h_ = 0, codec_ = 1;
    float fps_ = 30.f;
    std::vector<uint64_t> off_;
    std::vector<std::vector<uint8_t>> blobs_;
    std::atomic<int> loaded_{0};
    std::atomic<bool> stop_{false};
    int radius_ = 15;
    int maxDim_ = 1280;  // 720p

    std::mutex mu_;
    std::condition_variable cv_;
    int center_ = 0;
    std::map<int, std::shared_ptr<Image>> cache_;
    std::vector<int> busy_;  // кадры, которые сейчас распаковываются
    std::thread preload_;
    std::vector<std::thread> workers_;
    std::mutex fileMu_;
};

}  // namespace eng
